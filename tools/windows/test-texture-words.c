/* Texture-address words, checked on the game's OWN compiled objects with every
 * texture pool, the global image bank and the image declarations in memory
 * committed ABOVE 4 GB on Win64 (tools/windows/test-texture-words.ps1 links
 * build\win64's or build\win32's src_game_image.o, src_game_image_bank.o,
 * src_game_othermodemicrocode.o, src_native_sl_texword.o,
 * src_native_sl_swap_model.o, segments.o and a copy of
 * src_gfx_sl_gfx_dl.o whose tex_operand is made global).
 *
 * texLoad (image.c) replaces a 32-bit ID word with "the texture's address"
 * ("images text and font/image declarations.txt"). Each scenario runs the
 * real producer and then every reader of the word it produced:
 *   load    texLoad on an sImageTableEntry, as texSelect calls it; texSelect;
 *           the renderer's G_SETTIMG operand resolution (tex_operand);
 *           texFreeBytesInBuffer
 *   oom     the same with a pool too small to hold the texture: the word
 *           names the pool's start (Rare's fallback)
 *   model   texLoadFromModelFileHeader on a model texture table, twice
 *   bank    texReset: the bank's own placement and segment-2 arithmetic, the
 *           seventeen wire lists' ABCD-tagged FD words (texLoadFromDisplayList),
 *           the declaration records it loads, and texSelect on one of them
 *   records texReset, then every record pointer image_bank.c sets (the 32
 *           globals) against its segment-2 symbol, the renderer's own
 *           segment-2 resolution (tex_operand on a segment-2 address, with
 *           segment 2 set the way explosion.c sets it:
 *           osVirtualToPhysical(pGlobalimagetable)) for
 *           every record and list, and texSelect on all 196 declarations, by
 *           consumer group (generic, the 20 impacts, the 6 smoke and 5
 *           scattered explosions, flares, ammo icons, crosshairs, glass,
 *           monitors, sky/water, folders, radar, MP portraits and stages)
 *   window  (Win64) where handles lie and that nothing else can lie there
 *   exhaust (Win64) a full handle table stops the process (exit 8)
 * One scenario per process: the .ps1 runs each, so a pre-change object that
 * faults on a truncated address fails its scenario instead of the run.
 *
 * Textures are a synthetic uncompressed RGBA16 stream per number and the bank
 * is a synthetic 0x1400-byte image in the documented layout; no game data is
 * read. Symbol ADDRESSES (segment 2's lists and declarations) come from
 * segments.o, generated from the tracked link map. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00             /* GetCurrentThreadStackLimits */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uintptr_t w0, w1; } gfx_t;                 /* native Gfx */
typedef struct { uint8_t *start; void *end; uint8_t *leftpos; void *rightpos; } texpool_t;
typedef struct {                                             /* sImageTableEntry */
    uint32_t index;
    uint8_t width, height, level, format, depth, flagsS, flagsT, pad;
} image_t;

/* the game (declared here, so the same program drives pre-change objects) */
void texInitPool(texpool_t *pool, uint8_t *buf, int32_t bytes);
void *texFindInPool(int32_t texnum, texpool_t *pool);
int32_t texFreeBytesInBuffer(texpool_t *pool);
void texLoad(int32_t *word, texpool_t *pool);
void texSelect(gfx_t **gdl, image_t *tconfig, uint32_t arg2, int32_t arg3, uint32_t ulst);
void texReset(void);
extern texpool_t ptr_texture_alloc_start;
extern image_t *genericimage, *explosion_smokeimages, *scattered_explosions;
extern int32_t *pGlobalimagetable;
extern intptr_t globalbank_rdram_offset;
extern char s_genericimage[], s_explosion_smokeimages[], s_scattered_explosions[];
extern char globalDL_0x000[], globalDL_0x078[], globalDL_0x120[], globalDL_0x1c8[],
            globalDL_0x270[], globalDL_0x318[], globalDL_0x3c0[], globalDL_0x468[],
            globalDL_0x510[], globalDL_0x5b8[], globalDL_0x660[], globalDL_0x708[],
            globalDL_0x7b0[], globalDL_0x858[], globalDL_0x900[], globalDL_0x9a8[],
            globalDL_0xa50[];
extern char _imagesSegmentRomStart[], _GlobalimagetableSegmentRomStart[];
/* every record pointer texReset sets, and its segment-2 symbol (the symbol's
 * ADDRESS is the segment-2 address: segments.o) */
extern image_t *impactimages, *flareimage1, *flareimage2, *flareimage3, *flareimage4,
    *flareimage5, *ammo9mmimage, *rifleammoimage, *shotgunammoimage, *knifeammoimage,
    *glaunchammoimage, *rocketammoimage, *genericmineammoimage, *grenadeammoimage,
    *magnumammoimage, *goldengunammoimage, *remotemineammoimage, *timedmineammoimage,
    *proxmineammoimage, *tankammoimage, *crosshairimage, *betacrosshairimage,
    *glassoverlayimage, *monitorimages, *skywaterimages, *mainfolderimages,
    *mpradarimages, *mpcharselimages, *mpstageselimages;
extern char s_impactimages[], s_flareimage1[], s_flareimage2[], s_flareimage3[],
    s_flareimage4[], s_flareimage5[], s_ammo9mmimage[], s_rifleammoimage[],
    s_shotgunammoimage[], s_knifeammoimage[], s_glammoimage[], s_rocketammoimage[],
    s_genericmineammoimage[], s_grenadeammoimage[], s_magnumammoimage[],
    s_goldengunammoimage[], s_remotemineammoimage[], s_timedmineammoimage[],
    s_proxmineammoimage[], s_tankammoimage[], s_crosshairimage[], s_betacrosshairimage[],
    s_glassoverlayimage[], s_monitorimages[], s_skywaterimages[], s_mainfolderimages[],
    s_mpradarimages[], s_mpcharselimages[], s_mpstageselimages[];
/* the renderer's own operand resolution and segment table (made global in a
 * copy; its seg_resolve is inlined, so it is reached through tex_operand).
 * Being static, the i386 compiler gives tex_operand a local register
 * convention (the operand arrives in %eax, which the .ps1 checks in the
 * object), so the call here has to match it. */
#if defined(__i386__)
__attribute__((regparm(3)))
#endif
const unsigned char *tex_operand(uintptr_t a);
extern uintptr_t g_seg[16];
/* the representation */
unsigned int sl_texword_encode(uintptr_t addr);
void *sl_texword_addr(unsigned int word);
int sl_texword_lookup(unsigned int word, uintptr_t *addr);
unsigned int sl_texword_count(void);
unsigned int sl_texword_capacity(void);
/* the fixture (test-texture-words-fixture.c, built with the game's headers) */
void fx_set_texture_offset(int texnum, unsigned int offset);
void *fx_tex_data(void *tex);
int fx_model_load(texpool_t *pool, const int *texnums, int n, uint32_t *words);

#define HEAP_BYTES  (16u << 20)
#define STREAM      0x40u            /* bytes of ROM per synthetic texture */
#define NTEX        0x500            /* numbers used here: all below this, and the game's table is longer */
#define BANK_BYTES  0x1400u          /* "load global image bank.txt" */

static uint8_t *g_heap, *g_bump;
static uint8_t g_rom_images[NTEX * STREAM + 0x40];
static uint8_t g_rom_bank[BANK_BYTES];
static int g_fail, g_checks;

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static int done(void)
{
    printf("texture words: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

static int in_heap(const void *p, size_t n)
{
    return (const uint8_t *) p >= g_heap && (const uint8_t *) p + n <= g_heap + HEAP_BYTES;
}

/* ---- what the game's platform layer would supply ---- */
uintptr_t osVirtualToPhysical(void *a) { return (uintptr_t) a; }   /* shim: identity */

void *mempAllocBytesInBank(uint32_t bytes, uint8_t bank)
{
    uint8_t *p = g_bump;
    (void) bank;
    g_bump += (bytes + 0xF) & ~0xFu;
    return p;
}

/* romCopy(target, rom offset as an address, size): the images segment and the
 * global image bank, from the synthetic ROM. texLoad copies into a buffer on
 * its own stack, texReset into the heap; any other target is a destination
 * that lost its upper half, and is refused, not written. */
void romCopy(void *dst, void *src, uint32_t size)
{
    uint32_t a = (uint32_t) (uintptr_t) src;
    uint32_t img = (uint32_t) (uintptr_t) _imagesSegmentRomStart;
    uint32_t bank = (uint32_t) (uintptr_t) _GlobalimagetableSegmentRomStart;
    ULONG_PTR lo = 0, hi = 0;
    volatile char here = 0;                 /* the live stack: this frame and its callers */
    GetCurrentThreadStackLimits(&lo, &hi);
    if (!in_heap(dst, size) && !((uintptr_t) dst > (uintptr_t) &here && (uintptr_t) dst + size <= hi)) {
        ck(0, "romCopy: the destination is a whole address inside the heap");
        exit(done());
    }
    if (a >= img && a - img + size <= sizeof g_rom_images) memcpy(dst, g_rom_images + (a - img), size);
    else if (a == bank && size <= BANK_BYTES) memcpy(dst, g_rom_bank, size);
    else { ck(0, "romCopy: a ROM range the test provides"); exit(done()); }
}

/* ---- synthetic data ---- */
static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) (v >> 24); p[1] = (uint8_t) (v >> 16); p[2] = (uint8_t) (v >> 8); p[3] = (uint8_t) v;
}

/* One uncompressed RGBA16 4x4 image per texture number (texInflateNonZlib):
 * header byte 0x01 (not zlib, one level), then format 1, width 4, height 4,
 * method 0 as 4/8/8/4 bits, then sixteen 16-bit texels. */
static void make_rom(void)
{
    int n, i;
    for (n = 0; n < NTEX; n++) {
        uint8_t *s = g_rom_images + (size_t) n * STREAM;
        s[0] = 0x01; s[1] = 0x10; s[2] = 0x40; s[3] = 0x40;
        for (i = 0; i < 16; i++) { s[4 + 2 * i] = (uint8_t) (n >> 4); s[5 + 2 * i] = (uint8_t) (n << 4 | i); }
        fx_set_texture_offset(n, (unsigned) n * STREAM);
    }
}

static uint8_t *alloc_high(void)
{
    uint8_t *h = NULL;
#if UINTPTR_MAX > 0xffffffffu
    size_t i;
    for (i = 0; i < 64 && h == NULL; i++)
        h = (uint8_t *) VirtualAlloc((void *) (uintptr_t) (0x700000000ull + i * 0x10000000ull),
                                     HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    h = (uint8_t *) VirtualAlloc(NULL, HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#endif
    return h;
}

static gfx_t *find_settimg(gfx_t *from, gfx_t *to)
{
    gfx_t *c, *last = NULL;
    for (c = from; c < to; c++)
        if (((c->w0 >> 24) & 0xffu) == 0xFD) last = c;
    return last;
}

/* The word must name `want` before any reader is given it: a word that lost
 * the address's upper half would fault the reader. */
static int word_names(uint32_t word, const void *want, const char *what)
{
    char msg[200];
    snprintf(msg, sizeof msg, "%s: the 32-bit word (%08x) names the whole address %p",
             what, (unsigned) word, want);
    ck(sl_texword_addr(word) == want, msg);
#if UINTPTR_MAX > 0xffffffffu
    {
        uintptr_t a;
        ck(sl_texword_lookup(word, &a) && (int32_t) word > 0 && word >= 0x10000000u
           && (word >> 16) != 0xABCDu,
           "  ... and is a handle: positive as s32, above every texture number and"
           " segment address, not ABCD-tagged");
    }
#else
    ck(word == (uint32_t) (uintptr_t) want, "  ... and is the address itself (pointers fit the word)");
#endif
    return sl_texword_addr(word) == want;
}

static void consumers(image_t *im, const void *data, const char *what)
{
    static gfx_t dl[256];
    gfx_t *g = dl, *c;
    char msg[200];
    memset(dl, 0, sizeof dl);
    texSelect(&g, im, 4, 1, 2);
    c = find_settimg(dl, g);
    snprintf(msg, sizeof msg, "%s: texSelect's G_SETTIMG carries the whole address", what);
    ck(c != NULL && c->w1 == (uintptr_t) data, msg);
    snprintf(msg, sizeof msg, "%s: the renderer resolves the word to the whole address", what);
    ck(tex_operand(im->index) == (const unsigned char *) data, msg);
    if (c != NULL) {
        snprintf(msg, sizeof msg, "%s: the renderer resolves texSelect's operand to it", what);
        ck(tex_operand(c->w1) == (const unsigned char *) data, msg);
    }
}

static int scen_load(int oom)
{
    texpool_t *pool = &ptr_texture_alloc_start;
    uint8_t *buf = g_heap + 0x100000;
    int32_t size = oom ? 0x800 : 0x40000;
    image_t *im = (image_t *) (g_heap + 0x80000);
    uint8_t *left;
    void *tex, *data;

    texInitPool(pool, buf, size);
    memset(im, 0, sizeof *im);
    im->index = 0x123; im->width = 4; im->height = 4; im->depth = 2;
    ck(texFreeBytesInBuffer(pool) == size,
       "texFreeBytesInBuffer: an empty pool's free bytes are its whole size");
    texLoad((int32_t *) im, NULL);                      /* texSelect's own call */
    tex = texFindInPool(0x123, NULL);
    if (oom) {
        ck(tex == NULL, "oom: the texture does not fit and is not loaded");
        data = buf;
    } else {
        ck(tex != NULL, "load: the texture is in the pool");
        if (tex == NULL) return done();
        data = fx_tex_data(tex);
        ck(in_heap(data, 32) && *(uint16_t *) ((uint8_t *) data - 8) == 0x123,
           "load: tex->data is a whole heap address with the texnum prefix 8 bytes ahead");
#if UINTPTR_MAX > 0xffffffffu
        ck((uintptr_t) data > 0xffffffffu, "load: the texture data lies above 4 GB");
#endif
        ck(texFreeBytesInBuffer(pool) == (int32_t) ((uint8_t *) pool->rightpos - pool->leftpos)
           && texFreeBytesInBuffer(pool) > 0 && texFreeBytesInBuffer(pool) < size,
           "texFreeBytesInBuffer: the distance between the pool's two whole positions");
    }
    if (!word_names(im->index, data, oom ? "oom (pool start)" : "load")) return done();
    consumers(im, data, oom ? "oom" : "load");
    left = pool->leftpos;
    consumers(im, data, oom ? "oom, again" : "load, again");
    ck(pool->leftpos == left && sl_texword_addr(im->index) == data,
       "a loaded word is not loaded again and keeps naming the same address");
    return done();
}

static int scen_model(void)
{
    static texpool_t pool;
    static const int nums[3] = { 0x200, 0x201, 0x202 };
    uint32_t words[3], again[3];
    uint8_t *left;
    int i, ok = 1;

    texInitPool(&pool, g_heap + 0x200000, 0x40000);
    ck(fx_model_load(&pool, nums, 3, words) == 3, "model: texLoadFromModelFileHeader ran over 3 records");
    for (i = 0; i < 3; i++) {
        void *tex = texFindInPool(nums[i], &pool);
        char what[64];
        snprintf(what, sizeof what, "model TextureID[%d]", i);
        ck(tex != NULL, "model: the texture is in the model's pool");
        if (tex == NULL || !word_names(words[i], fx_tex_data(tex), what)) { ok = 0; continue; }
        ck(tex_operand(words[i]) == (const unsigned char *) fx_tex_data(tex),
           "model: the renderer resolves the TextureID word");
    }
    if (!ok) return done();
    left = pool.leftpos;
    fx_model_load(&pool, nums, 3, again);
    ck(pool.leftpos == left && memcmp(words, again, sizeof words) == 0,
       "model: a second load sees loaded words (signed < MAX_TEXTURES test) and changes nothing");
    return done();
}

static const struct { char *sym; int texnum; } g_lists[17] = {
    { globalDL_0x000, 0x100 }, { globalDL_0x078, 0x101 }, { globalDL_0x120, 0x102 },
    { globalDL_0x1c8, 0x103 }, { globalDL_0x270, 0x104 }, { globalDL_0x318, 0x105 },
    { globalDL_0x3c0, 0x106 }, { globalDL_0x468, 0x107 }, { globalDL_0x510, 0x108 },
    { globalDL_0x5b8, 0x109 }, { globalDL_0x660, 0x10a }, { globalDL_0x708, 0x10b },
    { globalDL_0x7b0, 0x10c }, { globalDL_0x858, 0x10d }, { globalDL_0x900, 0x10e },
    { globalDL_0x9a8, 0x10f }, { globalDL_0xa50, 0x110 },
};

/* The bank as ROM holds it, big-endian: each list one ABCD-tagged FD (fmt
 * RGBA 16b) and an end; then 0xC-byte declarations to the end, the i-th
 * naming texture 0x300 + i, 4x4, 16-bit. */
static void make_bank(void)
{
    uint32_t decl = (uint32_t) (uintptr_t) s_genericimage - 0x02000000u, off;
    int i;

    memset(g_rom_bank, 0, sizeof g_rom_bank);
    for (i = 0; i < 17; i++) {
        uint8_t *l = g_rom_bank + ((uint32_t) (uintptr_t) g_lists[i].sym - 0x02000000u);
        be32(l, 0xFD100000u); be32(l + 4, 0xABCD0000u | (uint32_t) g_lists[i].texnum);
        be32(l + 8, 0xB8000000u); be32(l + 12, 0);
    }
    for (off = decl, i = 0; off + 12 <= BANK_BYTES; off += 12, i++) {
        be32(g_rom_bank + off, 0x300u + (uint32_t) i);
        g_rom_bank[off + 4] = 4; g_rom_bank[off + 5] = 4; g_rom_bank[off + 8] = 2;
    }
    texInitPool(&ptr_texture_alloc_start, g_heap + 0x100000, 0x40000);
    g_bump = g_heap + 0x400010;                         /* not 4 KB aligned */
}

static int scen_bank(void)
{
    uint32_t decl = (uint32_t) (uintptr_t) s_genericimage - 0x02000000u;
    uint8_t *bank;
    int i, ok;

    make_bank();
    texReset();
    bank = (uint8_t *) pGlobalimagetable;
    ck(in_heap(bank, BANK_BYTES) && ((uintptr_t) bank & 0xFFFu) == 0,
       "texReset: the bank is the whole allocation rounded up to 4 KB");
    if (!in_heap(bank, BANK_BYTES)) return done();
    ck(globalbank_rdram_offset == (intptr_t) bank - 0x02000000,
       "texReset: the segment-2 offset is the bank's whole address less 0x02000000");
    ck((uint8_t *) genericimage == bank + decl
       && (uint8_t *) explosion_smokeimages == bank + ((uint32_t) (uintptr_t) s_explosion_smokeimages - 0x02000000u)
       && (uint8_t *) scattered_explosions == bank + ((uint32_t) (uintptr_t) s_scattered_explosions - 0x02000000u),
       "texReset: the declaration pointers lie in the bank at full width");
    if ((uint8_t *) genericimage != bank + decl) return done();

    ok = 1;
    for (i = 0; i < 17; i++) {
        uint8_t *l = bank + ((uint32_t) (uintptr_t) g_lists[i].sym - 0x02000000u);
        uint32_t w1 = *(uint32_t *) (l + 4);            /* host order after the swap */
        void *tex = texFindInPool(g_lists[i].texnum, NULL);
        void *data = tex ? fx_tex_data(tex) : NULL;
        if (tex == NULL || sl_texword_addr(w1) != data || tex_operand(w1) != (const unsigned char *) data
            || (*(uint32_t *) l >> 24) != 0xFDu)
            ok = 0;
#if UINTPTR_MAX > 0xffffffffu
        { uintptr_t a; if (!sl_texword_lookup(w1, &a)) ok = 0; }
#endif
    }
    ck(ok, "texLoadFromDisplayList: all 17 wire lists' FD words name their textures; the renderer resolves each");

    ok = 1;
    for (i = 0; i < 12; i++) {
        image_t *im = i == 0 ? genericimage : i < 7 ? &explosion_smokeimages[i - 1] : &scattered_explosions[i - 7];
        int32_t texnum = 0x300 + (int32_t) (((uint8_t *) im - (bank + decl)) / 12);   /* as written above */
        void *tex = texFindInPool(texnum, NULL);
        if (tex == NULL || sl_texword_addr(im->index) != fx_tex_data(tex)) ok = 0;
    }
    ck(ok, "texReset: genericimage, 6 smoke and 5 scattered declarations hold words naming their loaded data");
    if (!ok) return done();
    consumers(genericimage, sl_texword_addr(genericimage->index), "bank genericimage");
    return done();
}

/* The record groups texReset points at, in bank order, with the number of
 * 0xC-byte declarations each spans (the distance to the next symbol). */
static const struct { const char *name; image_t **ptr; char *sym; int n; } g_groups[] = {
    { "genericimage", &genericimage, s_genericimage, 1 },
    { "impactimages", &impactimages, s_impactimages, 20 },
    { "explosion_smokeimages", &explosion_smokeimages, s_explosion_smokeimages, 6 },
    { "scattered_explosions", &scattered_explosions, s_scattered_explosions, 5 },
    { "flareimage1", &flareimage1, s_flareimage1, 1 }, { "flareimage2", &flareimage2, s_flareimage2, 1 },
    { "flareimage3", &flareimage3, s_flareimage3, 1 }, { "flareimage4", &flareimage4, s_flareimage4, 1 },
    { "flareimage5", &flareimage5, s_flareimage5, 1 },
    { "ammo9mmimage", &ammo9mmimage, s_ammo9mmimage, 1 }, { "rifleammoimage", &rifleammoimage, s_rifleammoimage, 1 },
    { "shotgunammoimage", &shotgunammoimage, s_shotgunammoimage, 1 }, { "knifeammoimage", &knifeammoimage, s_knifeammoimage, 1 },
    { "glaunchammoimage", &glaunchammoimage, s_glammoimage, 1 }, { "rocketammoimage", &rocketammoimage, s_rocketammoimage, 1 },
    { "genericmineammoimage", &genericmineammoimage, s_genericmineammoimage, 1 },
    { "grenadeammoimage", &grenadeammoimage, s_grenadeammoimage, 1 }, { "magnumammoimage", &magnumammoimage, s_magnumammoimage, 1 },
    { "goldengunammoimage", &goldengunammoimage, s_goldengunammoimage, 1 },
    { "remotemineammoimage", &remotemineammoimage, s_remotemineammoimage, 1 },
    { "timedmineammoimage", &timedmineammoimage, s_timedmineammoimage, 1 },
    { "proxmineammoimage", &proxmineammoimage, s_proxmineammoimage, 1 }, { "tankammoimage", &tankammoimage, s_tankammoimage, 1 },
    { "crosshairimage", &crosshairimage, s_crosshairimage, 1 }, { "betacrosshairimage", &betacrosshairimage, s_betacrosshairimage, 1 },
    { "glassoverlayimage", &glassoverlayimage, s_glassoverlayimage, 2 }, { "monitorimages", &monitorimages, s_monitorimages, 50 },
    { "skywaterimages", &skywaterimages, s_skywaterimages, 3 }, { "mainfolderimages", &mainfolderimages, s_mainfolderimages, 6 },
    { "mpradarimages", &mpradarimages, s_mpradarimages, 1 }, { "mpcharselimages", &mpcharselimages, s_mpcharselimages, 64 },
    { "mpstageselimages", &mpstageselimages, s_mpstageselimages, 17 },
};
#define NGROUPS ((int) (sizeof g_groups / sizeof g_groups[0]))

static int scen_records(void)
{
    uint32_t decl = (uint32_t) (uintptr_t) s_genericimage - 0x02000000u;
    uint8_t *bank;
    int g, i, ok, total = 0, next;
    char msg[240];

    make_bank();
    texReset();
    bank = (uint8_t *) pGlobalimagetable;
    if (!in_heap(bank, BANK_BYTES)) { ck(0, "records: texReset's bank lies in the heap"); return done(); }
#if UINTPTR_MAX > 0xffffffffu
    ck((uintptr_t) bank > 0xffffffffu, "records: the bank lies above 4 GB");
#endif

    /* every pointer texReset sets, against its own segment-2 symbol; the
     * groups tile the declaration region with no gap */
    ok = 1;
    next = (int) decl;
    for (g = 0; g < NGROUPS; g++) {
        uint32_t off = (uint32_t) (uintptr_t) g_groups[g].sym - 0x02000000u;
        if ((uint8_t *) *g_groups[g].ptr != bank + off || (int) off != next) {
            ok = 0;
            printf("    %s = %p, want bank + 0x%x = %p\n", g_groups[g].name,
                   (void *) *g_groups[g].ptr, (unsigned) off, (void *) (bank + off));
        }
        next = (int) off + 12 * g_groups[g].n;
        total += g_groups[g].n;
    }
    snprintf(msg, sizeof msg, "records: all %d record pointers are the bank's whole address plus their"
             " segment-2 offset; the %d declarations tile 0x%x..0x%x", NGROUPS, total, (unsigned) decl, (unsigned) next);
    /* the last group ends where no further 0xC record fits (the bank's 8
     * bytes of padding, "load global image bank.txt") */
    ck(ok && next <= (int) BANK_BYTES && next + 12 > (int) BANK_BYTES, msg);

    /* the renderer's segment 2, set from the bank's address as explosion.c's
     * gSPSegment(SPSEGMENT_GETITLE, osVirtualToPhysical(pGlobalimagetable))
     * sets it, resolves each segment-2 address to the game's own pointer */
    g_seg[2] = osVirtualToPhysical(pGlobalimagetable);
    ok = 1;
    for (g = 0; g < NGROUPS + 17; g++) {
        uint32_t a = (uint32_t) (uintptr_t) (g < NGROUPS ? g_groups[g].sym : g_lists[g - NGROUPS].sym);
        const unsigned char *want = g < NGROUPS ? (const unsigned char *) *g_groups[g].ptr
                                                : bank + (a - 0x02000000u);
        const unsigned char *got = tex_operand(a);
        if (got != want) {
            if (ok) printf("    tex_operand(%08x) = %p, want %p (segment 2 base %p, table at %p)\n", (unsigned) a,
                           (const void *) got, (const void *) want, (void *) g_seg[2], (void *) g_seg);
            ok = 0;
        }
    }
    ck(ok, "records: the renderer's segment 2 resolves every record and list address to the game's pointer");

    /* texSelect on every declaration through its group's pointer, as the
     * consumers call it; it loads an unloaded record itself */
    for (g = 0; g < NGROUPS; g++) {
        int bad = 0, dims = 0;
        for (i = 0; i < g_groups[g].n; i++) {
            static gfx_t dl[256];
            gfx_t *gp = dl, *c;
            image_t *im = &(*g_groups[g].ptr)[i];
            int32_t texnum = 0x300 + (int32_t) (((uint8_t *) im - (bank + decl)) / 12);
            void *tex, *data;
            if (im->width == 4 && im->height == 4 && im->level == 0) dims++;
            memset(dl, 0, sizeof dl);
            texSelect(&gp, im, 4, 1, 2);
            tex = texFindInPool(texnum, NULL);
            data = tex ? fx_tex_data(tex) : NULL;
            c = find_settimg(dl, gp);
            if (data == NULL || c == NULL || c->w1 != (uintptr_t) data
                || sl_texword_addr(im->index) != data || tex_operand(im->index) != (const unsigned char *) data
                || tex_operand(c->w1) != (const unsigned char *) data)
                bad++;
#if UINTPTR_MAX > 0xffffffffu
            { uintptr_t a; if (!sl_texword_lookup(im->index, &a) || (uintptr_t) data <= 0xffffffffu) bad++; }
#endif
        }
        snprintf(msg, sizeof msg, "records: %s (%d): fields read through the pointer; texSelect loads each,"
                 " its G_SETTIMG and the word name the data%s", g_groups[g].name, g_groups[g].n,
#if UINTPTR_MAX > 0xffffffffu
                 " above 4 GB through a handle"
#else
                 ""
#endif
                 );
        ck(bad == 0 && dims == g_groups[g].n, msg);
    }
    return done();
}

#if UINTPTR_MAX > 0xffffffffu
static int scen_window(void)
{
    uint32_t h1 = sl_texword_encode((uintptr_t) g_heap + 0x10), h2, base;
    MEMORY_BASIC_INFORMATION mbi;
    h2 = sl_texword_encode((uintptr_t) g_heap + 0x20);
    base = h2 - (sl_texword_count() - 1u);
    ck(sl_texword_encode((uintptr_t) g_heap + 0x10) == h1 && h1 != h2,
       "an address has one handle; different addresses have different handles");
    ck(VirtualQuery((void *) (uintptr_t) base, &mbi, sizeof mbi) == sizeof mbi
       && mbi.State == MEM_RESERVE && mbi.RegionSize >= sl_texword_capacity(),
       "the handle window is reserved address space: no object can lie in it");
    ck(base >= 0x10000000u && base + sl_texword_capacity() <= 0x7FFE0000u,
       "the window lies in [0x10000000, 0x7FFE0000)");
    ck(tex_operand(base + sl_texword_count()) == NULL,
       "the renderer resolves no value in the window that was never issued");
    ck(tex_operand(0) == NULL && tex_operand(0x123) == NULL,
       "the renderer still resolves 0 and texture numbers to nothing");
    return done();
}

static int scen_exhaust(void)
{
    unsigned int i;
    for (i = 0; i <= sl_texword_capacity(); i++) sl_texword_encode((uintptr_t) g_heap + i);
    ck(0, "a full handle table did not stop the process");
    return done();
}
#endif

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";
    setvbuf(stdout, NULL, _IONBF, 0);
    g_heap = alloc_high();
    if (g_heap == NULL) { printf("FAIL  could not commit the test heap\n"); return 2; }
    g_bump = g_heap + 0x400000;
    printf("  [%s] heap at %p\n", s, (void *) g_heap);
#if UINTPTR_MAX > 0xffffffffu
    ck((uintptr_t) g_heap > 0xffffffffu, "the heap lies above 4 GB");
#endif
    make_rom();
    if (!strcmp(s, "load")) return scen_load(0);
    if (!strcmp(s, "oom")) return scen_load(1);
    if (!strcmp(s, "model")) return scen_model();
    if (!strcmp(s, "bank")) return scen_bank();
    if (!strcmp(s, "records")) return scen_records();
#if UINTPTR_MAX > 0xffffffffu
    if (!strcmp(s, "window")) return scen_window();
    if (!strcmp(s, "exhaust")) return scen_exhaust();
#endif
    printf("FAIL  unknown scenario '%s'\n", s);
    return 2;
}
