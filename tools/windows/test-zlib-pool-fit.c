/*
 * texLoad (src/game/image.c) placing zlib textures in a pool with little room
 * left, on the game's own compiled objects.
 *
 * texLoad admits a zlib texture once 0xA28 (2,600) bytes are free, then puts an
 * 8-byte prefix and a struct tex record in the pool before decoding. The video
 * and audio tape textures decode to more than that leaves: 386 to 2,696 bytes
 * (the largest zlib texture), 1405 to 2,608 and 392 to 2,592. With free space
 * from 2,600 up to 8 + bytes + sizeof(struct tex), the in-place decode wrote
 * over the new record and the older records at the pool's right end.
 *
 * Each case builds a pool of a real size - the Bunker 2 stage pool (-mt725,
 * 742,400 bytes) and the hand pool (0x14820 - 0x7530 = 54,000 bytes) - with
 * eight older records at its right end, exactly F bytes free (a multiple of 8,
 * as in every real pool), the free space and a guard past the pool's end
 * filled with patterns, and a marked texture cache entry. Then texLoad, and:
 *   F < 2,600         Rare's no-room path: pool positions unchanged, the word
 *                     is the pool start, no record for the texture
 *   2,600 <= F < need the same no-room path (the decode does not fit)
 *   F >= need         the texture is placed: record and decoded bytes equal
 *                     to a load into the same fill with ample room
 * and in every case the older records, the guard past the pool and the
 * texture cache entry texLoad does not add are unchanged. F covers the guard
 * threshold, every 8-byte step to the need and past it, and ample room (the
 * in-place decode).
 *
 * Prints FNV-1a digests only; the runner requires x86 and x64 to agree. The
 * decoded bytes are ROM-derived and are never written out.
 *
 * No standard headers: the decomp's include/ declares its own size_t, so the
 * C runtime and Win32 calls are declared here with explicit widths.
 *
 * usage: test-zlib-pool-fit.exe <rom>
 * Exit 0 when every check holds.
 */
#include <ultra64.h>
#include "image.h"

#ifdef _WIN64
typedef unsigned long long uptr;
#define ARCH "x64"
#else
typedef unsigned int uptr;
#define ARCH "x86"
#endif

int printf(const char *fmt, ...);
int fflush(void *stream);
__declspec(dllimport) void *__stdcall CreateFileA(const char *name, unsigned long access, unsigned long share,
                                                 void *security, unsigned long disposition,
                                                 unsigned long flags, void *templ);
__declspec(dllimport) int __stdcall ReadFile(void *h, void *buf, unsigned long n, unsigned long *got, void *ov);
__declspec(dllimport) unsigned long __stdcall GetFileSize(void *h, unsigned long *high);
__declspec(dllimport) int __stdcall CloseHandle(void *h);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *address, uptr size, unsigned long type, unsigned long protect);
__declspec(dllimport) void *__stdcall AddVectoredExceptionHandler(unsigned long first, long (__stdcall *fn)(void *));
__declspec(dllimport) void __stdcall ExitProcess(unsigned code);

void image_entries_load(void);
unsigned int sl_texword_encode(uptr addr);
extern u8 _imagesSegmentRomStart[];
extern struct texcacheitem g_TexCacheItems[];
extern s32 g_TexCacheCount;

#define ROM_BYTES     12582912u
#define NOLD          8
#define GUARD         0x1000
#define FILL_FREE     0x5A
#define FILL_GUARD    0xC3
#define GE_GUARD      0xA28
#define CACHE_SLOT    5
/* more free than these six-level textures' staging bound (6 * 5,760 + 520
 * bytes, image.c) plus the prefix and record, so they decode in place */
#define AMPLE         48000

static const s32 g_texnums[] = { 386, 1405, 392 };
static const unsigned g_pools[] = { 742400u, 54000u };

static u8 *g_rom;
static u8 *g_buf;
static struct texpool g_pool;
static const char *g_where = "setup";

/* ---- seams the texture path calls (the rest are placeholders) ---------------- */
void romCopy(void *target, void *source, u32 size)
{
    uptr off = (uptr) source & 0x0FFFFFFFu;
    u32 i;
    if (off > ROM_BYTES || size > ROM_BYTES - off) {
        printf("FAIL romCopy outside the ROM\n");
        fflush(0);
        ExitProcess(4);
    }
    for (i = 0; i < size; i++) ((u8 *) target)[i] = g_rom[off + i];
}
uptr osVirtualToPhysical(void *a) { return (uptr) a; }
void osWritebackDCacheAll(void) { }
void osInvalDCache(void *a, s32 n) { (void) a; (void) n; }
void sl_texprov_note_load(const void *data, unsigned bytes, int texnum, int w, int h)
{ (void) data; (void) bytes; (void) texnum; (void) w; (void) h; }
void sl_texprov_note_pool(const void *start, unsigned bytes) { (void) start; (void) bytes; }
/* src/platform/sl_win32_rt.c's definition */
void bzero(void *dst, int n) { int i; for (i = 0; i < n; i++) ((u8 *) dst)[i] = 0; }

struct exrec { unsigned long code; unsigned long flags; struct exrec *rec; void *addr;
               unsigned long nparams; uptr info[15]; };
struct exptrs { struct exrec *rec; void *ctx; };

static long __stdcall on_fault(void *p)
{
    struct exptrs *ep = (struct exptrs *) p;
    unsigned long code = ep->rec->code;
    if (code == 0xC0000005u || code == 0xC000001Du || code == 0xC0000096u || code == 0xC00000FDu) {
        printf("FAIL fault 0x%08lx during %s\n", code, g_where);
        fflush(0);
        ExitProcess(11);
    }
    return 0;
}

/* ---- helpers ----------------------------------------------------------------------- */
static unsigned long long fnv(const u8 *p, unsigned n, unsigned long long h)
{
    unsigned i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}
static unsigned long long recdigest(const struct tex *t)
{
    u8 rec[8];
    rec[0] = t->width; rec[1] = t->height; rec[2] = t->maxlod; rec[3] = t->gbiformat;
    rec[4] = t->depth; rec[5] = t->lutmodeindex; rec[6] = t->hasExplicitLods; rec[7] = t->unk0a;
    return fnv(rec, 8, 1469598103934665603ULL);
}
static void fill(u8 *p, uptr n, u8 v) { uptr i; for (i = 0; i < n; i++) p[i] = v; }
static int same(const u8 *a, const u8 *b, unsigned n) { unsigned i; for (i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }

static u8 *read_rom(const char *path)
{
    void *h = CreateFileA(path, 0x80000000u /* GENERIC_READ */, 1, 0, 3 /* OPEN_EXISTING */, 0, 0);
    unsigned long got = 0;
    u8 *p;
    if (h == (void *) (uptr) -1) return 0;
    if (GetFileSize(h, 0) != ROM_BYTES) { CloseHandle(h); return 0; }
    p = (u8 *) VirtualAlloc(0, ROM_BYTES, 0x3000, 4);
    if (p == 0 || !ReadFile(h, p, ROM_BYTES, &got, 0) || got != ROM_BYTES) { CloseHandle(h); return 0; }
    CloseHandle(h);
    return p;
}

/* an empty cache but for a marked entry at CACHE_SLOT, the next to be used */
static void cache_reset(void)
{
    unsigned i, k;
    for (i = 0; i < 150; i++) {
        g_TexCacheItems[i].texturenum = -1;
        for (k = 0; k < 7; k++) { g_TexCacheItems[i].widths[k] = 0; g_TexCacheItems[i].heights[k] = 0; }
    }
    g_TexCacheItems[CACHE_SLOT].texturenum = 0x777;
    for (k = 0; k < 7; k++) { g_TexCacheItems[CACHE_SLOT].widths[k] = 0x10 + k; g_TexCacheItems[CACHE_SLOT].heights[k] = 0x20 + k; }
    g_TexCacheCount = CACHE_SLOT;
}

struct outcome {
    int placed;
    unsigned bytes;
    unsigned long long data, rec;
    unsigned cachecount;
};

static u8 g_oldsnap[NOLD * 32];
static struct texcacheitem g_cachesnap;

/*
 * The pool: poolsize bytes at g_buf, NOLD older records at its right end, F
 * bytes free ending at them, the free space and a guard past the end filled.
 * Returns the number of checks that failed.
 */
static int run_case(s32 n, unsigned poolsize, unsigned F, unsigned need, struct outcome *o, int quiet)
{
    struct tex *t;
    unsigned i, oldbytes, oldchanged = 0, guardchanged = 0;
    u8 *left0;
    struct tex *right0;
    s32 word = n;
    int bad = 0, cache_ok;
    unsigned wantword;

    fill(g_buf, poolsize + GUARD, FILL_GUARD);
    texInitPool(&g_pool, g_buf, poolsize);
    for (i = 0; i < NOLD; i++) {
        g_pool.rightpos--;
        fill((u8 *) g_pool.rightpos, sizeof(struct tex), 0);
        g_pool.rightpos->texturenum = 3000 + i;
        g_pool.rightpos->data = g_pool.start + 8 + 64 * i;
        g_pool.rightpos->width = 32;
        g_pool.rightpos->height = 16 + i;
        g_pool.rightpos->unk0a = 0x77;
        g_pool.rightpos->maxlod = 1;
    }
    oldbytes = NOLD * (unsigned) sizeof(struct tex);
    for (i = 0; i < oldbytes; i++) g_oldsnap[i] = ((u8 *) g_pool.rightpos)[i];
    g_pool.leftpos = (u8 *) g_pool.rightpos - F;
    fill(g_pool.leftpos, F, FILL_FREE);
    left0 = g_pool.leftpos;
    right0 = g_pool.rightpos;
    cache_reset();
    g_cachesnap = g_TexCacheItems[CACHE_SLOT];

    g_where = "texLoad";
    texLoad(&word, &g_pool);
    g_where = "checks";

    for (i = 0; i < oldbytes; i++) if (((u8 *) right0)[i] != g_oldsnap[i]) oldchanged++;
    for (i = 0; i < GUARD; i++) if (g_buf[poolsize + i] != FILL_GUARD) guardchanged++;
    o->placed = !(g_pool.leftpos == left0 && g_pool.rightpos == right0);
    o->cachecount = (unsigned) g_TexCacheCount;
    t = texFindInPool(n, &g_pool);

    if (oldchanged) bad++;
    if (guardchanged) bad++;
    if (!o->placed) {
        /* Rare's no-room path */
        wantword = sl_texword_encode((uptr) g_pool.start);
        cache_ok = (g_TexCacheCount == CACHE_SLOT &&
                    same((const u8 *) &g_TexCacheItems[CACHE_SLOT], (const u8 *) &g_cachesnap, sizeof g_cachesnap));
        if ((unsigned) word != wantword) bad++;
        if (t != 0) bad++;
        if (!cache_ok) bad++;
        o->bytes = 0; o->data = 0; o->rec = 0;
        if (!quiet)
            printf("  %s  %s pool %u texture %d free %u (need %u): no room, word = pool start %s, "
                   "older records %u bytes changed, guard %u, cache %s\n",
                   bad ? "FAIL" : "ok  ", ARCH, poolsize, (int) n, F, need,
                   (unsigned) word == wantword ? "yes" : "NO", oldchanged, guardchanged, cache_ok ? "unchanged" : "CHANGED");
    } else {
        int rec_ok = (t == g_pool.rightpos && t == right0 - 1 && t->texturenum == (unsigned) n && t->data == left0 + 8);
        wantword = rec_ok ? sl_texword_encode((uptr) t->data) : 0;
        o->bytes = (unsigned) (g_pool.leftpos - (left0 + 8));
        o->data = fnv(left0 + 8, o->bytes, 1469598103934665603ULL);
        o->rec = rec_ok ? recdigest(t) : 0;
        if (!rec_ok) bad++;
        if ((unsigned) word != wantword) bad++;
        if (F < need) bad++;      /* placed without room: an overrun */
        if (!quiet)
            printf("  %s  %s pool %u texture %d free %u (need %u): placed %u bytes, record %s, "
                   "older records %u bytes changed, guard %u, data %016llx\n",
                   bad ? "FAIL" : "ok  ", ARCH, poolsize, (int) n, F, need, o->bytes,
                   rec_ok ? "ok" : "DAMAGED", oldchanged, guardchanged, o->data ^ o->rec);
    }
    fflush(0);
    return bad;
}

int main(int argc, char **argv)
{
    int bad = 0;
    unsigned ti, pi;
    unsigned long long all = 1469598103934665603ULL;

    if (argc < 2) { printf("usage: test-zlib-pool-fit <rom>\n"); return 2; }
    AddVectoredExceptionHandler(1, on_fault);
    g_rom = read_rom(argv[1]);
    if (g_rom == 0) { printf("FAIL cannot read the ROM\n"); return 2; }
    g_buf = (u8 *) VirtualAlloc(0, 742400u + GUARD, 0x3000, 4);
    if (g_buf == 0) return 2;
    image_entries_load();
    printf("== %s zlib pool fit: sizeof(struct tex) %u, guard %u bytes\n", ARCH, (unsigned) sizeof(struct tex), GE_GUARD);

    for (ti = 0; ti < sizeof g_texnums / sizeof g_texnums[0]; ti++) {
        s32 n = g_texnums[ti];
        const u8 *hdr = g_rom + (uptr) _imagesSegmentRomStart + g_Textures[n].dataoffset;
        struct outcome ref, o;
        unsigned need, F;

        if (!(hdr[0] & 0x40)) { printf("FAIL texture %d is not zlib\n", (int) n); bad++; continue; }
        /* the reference: the hand pool with ample room (the in-place decode) */
        bad += run_case(n, g_pools[1], AMPLE, 0, &ref, 1);
        if (!ref.placed || ref.bytes == 0) { printf("FAIL texture %d: no reference load\n", (int) n); bad++; continue; }
        need = 8 + ref.bytes + (unsigned) sizeof(struct tex);
        printf("  %s  texture %d: %u bytes, needs %u free, %d over the guard\n", need > GE_GUARD ? "ok  " : "FAIL",
               (int) n, ref.bytes, need, (int) need - GE_GUARD);
        if (need <= GE_GUARD) bad++;
        all = fnv((const u8 *) &ref.data, 8, fnv((const u8 *) &ref.rec, 8, all));

        for (pi = 0; pi < 2; pi++) {
            /* below the guard, every 8-byte step from the guard to past the
             * need, then ample room */
            for (F = GE_GUARD - 8; F <= need + 16; F += 8) {
                bad += run_case(n, g_pools[pi], F, need, &o, 0);
                if (F < need && o.placed) bad++;
                if (F >= need) {
                    if (!o.placed || o.bytes != ref.bytes || o.data != ref.data || o.rec != ref.rec ||
                        o.cachecount != ref.cachecount) {
                        printf("  FAIL  %s texture %d free %u: placed bytes, record or cache differ from the ample-room load\n",
                               ARCH, (int) n, F);
                        bad++;
                    }
                }
            }
            bad += run_case(n, g_pools[pi], AMPLE, need, &o, 0);
            if (!o.placed || o.data != ref.data || o.rec != ref.rec) bad++;
        }
    }
    printf("%s  %s: %d failed checks\n", bad ? "FAIL" : "ok  ", ARCH, bad);
    printf("digest %016llx\n", all);
    fflush(0);
    return bad ? 1 : 0;
}
