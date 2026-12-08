/*
 * texInflateNonZlib (src/game/image.c) on texture 0x9C0 (2496), on the game's
 * own compiled objects, with a guard frame above the decoder.
 *
 * Texture 0x9C0 is the one USA ROM texture whose decode needs more of the
 * inflater's stack scratch than the cartridge's 8 KiB: its first image is
 * format 6 (4-bit IA with a 1-bit alpha), 64 x 64, method 8 (HUFFMANBLUR)
 * ("Image Table Data/imageTypes.txt": 09C0 "W40 H40 ... 4-bit Greyscale
 * Transparent"). texReadAlphaBits then writes w*h bytes from
 * scratch[w*h*3], i.e. scratch[12288..16383]. With the 8 KiB array those
 * bytes land in the frames above the decoder - texLoad's saved registers and
 * return address among them.
 *
 * Two scenarios, each run beneath a GUARD_BYTES local array filled with a
 * pattern, in the frame of the function that starts the decode:
 *   load    texLoadFromTextureNum(0x9C0, pool) - the game's own load path,
 *           texLoad -> texInflateNonZlib;
 *   direct  texInflateNonZlib called with the texture's bytes and the record
 *           texLoad would have set up.
 * After each, the guard must be unchanged and the call must have returned.
 * A fault inside the decode is caught, reported with the number of guard
 * bytes it changed, and ends the test.
 *
 * Each scenario prints a digest (FNV-1a) of the decoded bytes and of the
 * record fields the inflater sets. Both scenarios must agree, and the runner
 * requires the same digest on x86 and x64. The bytes themselves are never
 * written out: they are ROM-derived.
 *
 * With "corpus" as the second argument it instead loads every texture in the
 * table through texLoad, one at a time into a fresh zeroed pool and after
 * zeroing the stack below the caller, and prints one digest line per
 * texture; 0x9C0 is skipped (the focused scenarios cover it), so the corpus
 * also runs on pre-change objects for an output comparison.
 *
 * No standard headers: the decomp's include/ declares its own size_t, so the
 * C runtime and Win32 calls are declared here with explicit widths.
 *
 * usage: test-texture-scratch.exe <rom> [corpus | direct]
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
extern u8 _imagesSegmentRomStart[];

#define TEXNUM        0x9C0
#define GUARD_BYTES   0x10000
#define GUARD_FILL    0xA5
#define POOL_BYTES    0x10000
#define ROM_BYTES     12582912u

static u8 *g_rom;
static volatile u8 *g_guard;        /* the active guard, for the fault handler */
static const char *g_scenario = "setup";

static void out(const char *fmt, unsigned a, unsigned b, unsigned c)
{
    printf(fmt, a, b, c);
    fflush(0);
}

/* ---- seams the texture path calls (the rest are placeholders) ---------------- */
void romCopy(void *target, void *source, u32 size)
{
    uptr off = (uptr) source & 0x0FFFFFFFu;
    u32 i;
    if (off > ROM_BYTES || size > ROM_BYTES - off) {
        out("FAIL romCopy outside the ROM (offset 0x%x, %u bytes)\n", (unsigned) off, size, 0);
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

/* ---- guard and fault reporting --------------------------------------------------- */
static unsigned guard_changed(volatile u8 *g)
{
    unsigned i, n = 0;
    for (i = 0; i < GUARD_BYTES; i++) if (g[i] != GUARD_FILL) n++;
    return n;
}

struct exrec { unsigned long code; unsigned long flags; struct exrec *rec; void *addr;
               unsigned long nparams; uptr info[15]; };
struct exptrs { struct exrec *rec; void *ctx; };

static long __stdcall on_fault(void *p)
{
    struct exptrs *ep = (struct exptrs *) p;
    unsigned long code = ep->rec->code;
    /* access violation, illegal instruction, privileged instruction, stack
     * overflow: what a decode through a damaged frame ends in */
    if (code == 0xC0000005u || code == 0xC000001Du || code == 0xC0000096u || code == 0xC00000FDu) {
        printf("FAIL %s: fault 0x%08lx during the decode; guard bytes changed: %u of %u\n",
               g_scenario, code, g_guard ? guard_changed(g_guard) : 0u, (unsigned) GUARD_BYTES);
        fflush(0);
        ExitProcess(11);
    }
    return 0;   /* EXCEPTION_CONTINUE_SEARCH */
}

/* ---- digests --------------------------------------------------------------------- */
static unsigned long long fnv(const u8 *p, unsigned n, unsigned long long h)
{
    unsigned i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}
static unsigned long long digest(const struct tex *t, const u8 *data, unsigned bytes)
{
    u8 rec[8];
    rec[0] = t->width; rec[1] = t->height; rec[2] = t->maxlod; rec[3] = t->gbiformat;
    rec[4] = t->depth; rec[5] = t->lutmodeindex; rec[6] = t->hasExplicitLods; rec[7] = 0;
    return fnv(data, bytes, fnv(rec, 8, 1469598103934665603ULL));
}
static void zero(u8 *p, unsigned n) { unsigned i; for (i = 0; i < n; i++) p[i] = 0; }

static u8 *g_poolbuf;
static struct texpool g_pool;

struct result { unsigned long long digest; unsigned bytes, changed; };

/* the game's load path, beneath the guard */
__attribute__((noinline)) static void run_load(struct result *r)
{
    volatile u8 guard[GUARD_BYTES];
    struct tex *t;
    unsigned i;
    for (i = 0; i < GUARD_BYTES; i++) guard[i] = GUARD_FILL;
    g_guard = guard;
    zero(g_poolbuf, POOL_BYTES);
    texInitPool(&g_pool, g_poolbuf, POOL_BYTES);
    texLoadFromTextureNum(TEXNUM, &g_pool);
    r->changed = guard_changed(guard);
    g_guard = 0;
    t = texFindInPool(TEXNUM, &g_pool);
    if (t == 0) { r->bytes = 0; r->digest = 0; return; }
    r->bytes = (unsigned) (g_pool.leftpos - t->data);
    r->digest = digest(t, t->data, r->bytes);
}

/* texInflateNonZlib directly, beneath the guard, with the input and the record
 * texLoad prepares: the header byte's top bit (explicit levels) and low six
 * bits (level count), the bytes after it, and a record at the pool's right end */
__attribute__((noinline)) static void run_direct(struct result *r)
{
    volatile u8 guard[GUARD_BYTES];
    const u8 *src = g_rom + (uptr) _imagesSegmentRomStart + g_Textures[TEXNUM].dataoffset;
    u8 *dst;
    unsigned i;
    s32 bytes;
    for (i = 0; i < GUARD_BYTES; i++) guard[i] = GUARD_FILL;
    g_guard = guard;
    zero(g_poolbuf, POOL_BYTES);
    texInitPool(&g_pool, g_poolbuf, POOL_BYTES);
    g_pool.leftpos += 8;
    g_pool.rightpos--;
    g_pool.rightpos->texturenum = TEXNUM;
    g_pool.rightpos->data = g_pool.leftpos;
    dst = g_pool.leftpos;
    bytes = texInflateNonZlib((u8 *) src + 1, dst, (src[0] & 0x80) >> 7, src[0] & 0x3f, &g_pool);
    r->changed = guard_changed(guard);
    g_guard = 0;
    r->bytes = (unsigned) bytes;
    r->digest = digest(g_pool.rightpos, dst, r->bytes);
}

/* every other texture through texLoad, each from a zeroed pool and a zeroed
 * stack, so bytes the inflaters read without writing are the same in any build */
__attribute__((noinline)) static void scrub_stack(void)
{
    volatile u8 area[0x40000];
    unsigned i;
    for (i = 0; i < sizeof area; i++) area[i] = 0;
}
__attribute__((noinline)) static void load_one(s32 n, struct result *r)
{
    struct tex *t;
    zero(g_poolbuf, POOL_BYTES);
    texInitPool(&g_pool, g_poolbuf, POOL_BYTES);
    texLoadFromTextureNum(n, &g_pool);
    t = texFindInPool(n, &g_pool);
    if (t == 0) { r->bytes = 0; r->digest = 0; return; }
    r->bytes = (unsigned) (g_pool.leftpos - t->data);
    r->digest = digest(t, t->data, r->bytes);
}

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

int main(int argc, char **argv)
{
    struct result a, b;
    int bad = 0, ntex;
    const u8 *hdr;

    if (argc < 2) { out("usage: test-texture-scratch <rom> [corpus]\n", 0, 0, 0); return 2; }
    AddVectoredExceptionHandler(1, on_fault);
    g_rom = read_rom(argv[1]);
    if (g_rom == 0) { out("FAIL cannot read the ROM\n", 0, 0, 0); return 2; }
    g_poolbuf = (u8 *) VirtualAlloc(0, POOL_BYTES, 0x3000, 4);
    if (g_poolbuf == 0) return 2;
    for (ntex = 0; g_Textures[ntex].dataoffset != 0xffff; ntex++)
        ;
    image_entries_load();

    if (argc >= 3 && argv[2][0] == 'c') {
        s32 n;
        unsigned long long all = 1469598103934665603ULL;
        printf("== %s texture corpus: %d textures (0x%x skipped)\n", ARCH, ntex, TEXNUM);
        for (n = 0; n < ntex; n++) {
            if (n == TEXNUM) continue;
            scrub_stack();
            g_scenario = "corpus";
            load_one(n, &a);
            printf("T %d bytes %u digest %016llx\n", n, a.bytes, a.digest);
            all = fnv((const u8 *) &a.digest, 8, all);
        }
        printf("corpus digest %016llx\n", all);
        fflush(0);
        return 0;
    }

    hdr = g_rom + (uptr) _imagesSegmentRomStart + g_Textures[TEXNUM].dataoffset;
    printf("== %s texture 0x%x: header %s, %u level(s); %u-byte guard above the decode\n", ARCH, TEXNUM,
           (hdr[0] & 0x40) ? "zlib" : "non-zlib", (unsigned) (hdr[0] & 0x3f), (unsigned) GUARD_BYTES);
    fflush(0);
    if (hdr[0] & 0x40) { out("FAIL texture 0x%x is not the non-zlib form this test covers\n", TEXNUM, 0, 0); return 1; }

    /* "direct" alone: on a decoder that overruns, the bytes past its scratch
     * land in this guard rather than a caller's frame when the frame layout
     * allows it, so the call returns and its output can be compared */
    if (argc >= 3 && argv[2][0] == 'd') {
        g_scenario = "direct";
        run_direct(&b);
        printf("  %s  direct: returned, %u guard bytes changed, %u bytes, digest %016llx\n",
               b.changed == 0 && b.bytes ? "ok  " : "FAIL", b.changed, b.bytes, b.digest);
        fflush(0);
        return b.changed != 0 || b.bytes == 0;
    }

    g_scenario = "load";
    run_load(&a);
    printf("  %s  load: returned, %u guard bytes changed, %u bytes, digest %016llx\n",
           a.changed == 0 && a.bytes ? "ok  " : "FAIL", a.changed, a.bytes, a.digest);
    if (a.changed != 0 || a.bytes == 0) bad++;

    g_scenario = "direct";
    run_direct(&b);
    printf("  %s  direct: returned, %u guard bytes changed, %u bytes, digest %016llx\n",
           b.changed == 0 && b.bytes ? "ok  " : "FAIL", b.changed, b.bytes, b.digest);
    if (b.changed != 0 || b.bytes == 0) bad++;

    if (a.digest != b.digest || a.bytes != b.bytes) bad++;
    printf("  %s  load and direct decode the same bytes and record\n",
           a.digest == b.digest && a.bytes == b.bytes ? "ok  " : "FAIL");
    printf("digest %016llx\n", a.digest);
    fflush(0);
    return bad ? 1 : 0;
}
