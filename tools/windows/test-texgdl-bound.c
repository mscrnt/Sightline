/*
 * Offline harness for texLoadFromGdlBounded (src/game/tex.c): the real writer,
 * compiled from source with the game's flags, driven with synthetic texture
 * packets. Nothing outside tex.c runs: the texture pool, light-fixture table
 * and water helpers are stubs, and the stubs follow their real counterparts'
 * record counts (sub_GAME_7F09343C / 7F09365C called with TRUE emit one
 * gSPDisplayList, src/game/unk_092E50.c; lightFixtureEntryBegin/End store a
 * pointer and emit nothing, src/game/lightfixture.c).
 *
 * build (from the repository root, MSYS2 mingw64 gcc):
 *   gcc -DVERSION_US -DLANG_US -DREFRESH_NTSC -DLEFTOVERDEBUG -DLEFTOVERSPECTRUM
 *       -DBUGFIX_R0 -DBYTEMATCH -DTARGET_N64 -D_LANGUAGE_C -m64 -mno-ms-bitfields
 *       -std=gnu89 -fms-extensions -fno-builtin -fno-common -w -O1
 *       -fno-strict-aliasing -I. -Iinclude -Iinclude/PR -Isrc -Isrc/game
 *       -Isrc/inflate -Isrc/libultra -o test-texgdl-bound.exe
 *       tools/windows/test-texgdl-bound.c
 *   Add -DTEX_C='"<path>"' to compile a different tex.c (for example the
 *   committed one) and -DNO_BOUNDED when that file has no bounded entry.
 *
 * usage:
 *   test-texgdl-bound dump   one line per scenario: unbounded output length,
 *                            FNV-1a of its bytes, light-fixture offsets. Run it
 *                            against two tex.c builds to compare them.
 *   test-texgdl-bound check  the bounded checks; exit 0 when all pass.
 */
#ifndef TEX_C
#define TEX_C "src/game/tex.c"
#endif
#include TEX_C

#include <stdio.h>
#include <string.h>

/* ---- stubs for the symbols tex.c takes from elsewhere ------------------- */
s32 D_800483C4 = -1;
struct LvlMpUnknown *D_800483C8 = NULL;
s32 g_TexCacheCount = 0;
struct texcacheitem g_TexCacheItems[1];
struct image_entry g_Textures[4096];
struct texpool *ptr_texture_alloc_start;

static struct tex h_tex[4096];
static int h_tex_ok[4096];
static u8 h_texdata[4096];

struct tex *texFindInPool(s32 texturenum, struct texpool *pool)
{
    (void) pool;
    return (texturenum >= 0 && texturenum < 4096 && h_tex_ok[texturenum])
         ? &h_tex[texturenum] : NULL;
}
void texLoadFromTextureNum(s32 texturenum, struct texpool *pool) { (void) texturenum; (void) pool; }

#define H_LIGHT_TEX 999
bool check_if_imageID_is_light(s32 id) { return id == H_LIGHT_TEX; }

static Gfx *h_light_begin[16], *h_light_end[16];
static int h_nbegin, h_nend;
void lightFixtureEntryBegin(Gfx *dl) { if (h_nbegin < 16) h_light_begin[h_nbegin++] = dl; }
void lightFixtureEntryEnd(Gfx *dl)   { if (h_nend < 16) h_light_end[h_nend++] = dl; }

static Gfx h_mipmap_dl[1];
Gfx *sub_GAME_7F09343C(Gfx *gdl, s32 arg1)
{
    if (arg1 != 0) { gSPDisplayList(gdl++, h_mipmap_dl); }
    return gdl;
}
Gfx *sub_GAME_7F09365C(Gfx *gdl, s32 arg1)
{
    if (arg1 != 0) { gSPDisplayList(gdl++, h_mipmap_dl); }
    return gdl;
}

/* ---- synthetic textures and packets ------------------------------------- */
static void h_def(int num, int w, int h, int maxlod, int fmt, int depth, int lut)
{
    struct tex *t = &h_tex[num];
    memset(t, 0, sizeof *t);
    t->texturenum = num;
    t->data = h_texdata;
    t->width = (u8) w;
    t->height = (u8) h;
    t->maxlod = maxlod;
    t->gbiformat = fmt;
    t->depth = depth;
    t->lutmodeindex = lut;
    t->unk0a = 16;
    h_tex_ok[num] = 1;
}

static void h_rec(Gfx *g, u32 w0, u32 w1) { memset(g, 0, sizeof *g); g->words.w0 = w0; g->words.w1 = w1; }
/* G_NOOP texture packet: w0 = G_NOOP<<24 | smode/tmode/offset/shifts | type,
 * w1 = min<<24 | texnum2<<12 | texnum (tex.c texLoadFromGdl). */
static void h_noop(Gfx *g, int type, int texnum, int texnum2)
{
    h_rec(g, ((u32) G_NOOP << 24) | (1u << 22) | (1u << 20) | (2u << 18) | (u32) type,
          (4u << 24) | ((u32) texnum2 << 12) | (u32) texnum);
}

#define H_MAX 1024
static Gfx h_in[H_MAX];
static int h_n;

static void scenario(int which)
{
    h_n = 0;
    if (which == 0) {
        /* the maximal expansion: detail texture with seven LODs and LUTs on
         * both, the Caverns water texture, after a pipe-sync reset */
        h_rec(&h_in[h_n++], 0xbf000000u, 0);
        h_noop(&h_in[h_n++], TEXTURETYPE_DETAIL, 1508, 11);
    } else {
        /* every packet kind, several of each, ending on texture packets so a
         * tight buffer is filled by buffered expansions */
        int r;
        for (r = 0; r < 6; r++) {
            h_rec(&h_in[h_n++], 0xbb000000u | r, 0xffffffffu);
            h_noop(&h_in[h_n++], TEXTURETYPE_TILE, 10, 0);
            h_rec(&h_in[h_n++], 0x04000000u | r, 0x12345678u);
            h_rec(&h_in[h_n++], 0xbf000000u, 0);
            h_noop(&h_in[h_n++], TEXTURETYPE_DETAIL, 1508, 11);
            h_noop(&h_in[h_n++], TEXTURETYPE_LOD, H_LIGHT_TEX, 0);
            h_rec(&h_in[h_n++], 0xba001000u, 0x1u);
            h_rec(&h_in[h_n++], (u32) G_RDPPIPESYNC << 24, 0);
            h_noop(&h_in[h_n++], TEXTURETYPE_MIPMAP, 12, 0);
            h_rec(&h_in[h_n++], 0xb1000000u, 0);
            h_noop(&h_in[h_n++], TEXTURETYPE_TILE_PRESWAPPED, 13, 0);
            h_noop(&h_in[h_n++], TEXTURETYPE_LOD, 1511, 0);
        }
        h_noop(&h_in[h_n++], TEXTURETYPE_DETAIL, 1508, 11);
        h_noop(&h_in[h_n++], TEXTURETYPE_LOD, H_LIGHT_TEX, 0);
    }
}

static void textures(void)
{
    h_def(10, 32, 32, 1, 0, 2, 0);
    h_def(11, 16, 16, 1, 2, 1, 1);
    h_def(12, 64, 32, 2, 0, 2, 0);
    h_def(13, 32, 32, 1, 2, 1, 2);
    h_def(1508, 64, 64, 7, 2, 1, 1);
    h_def(1511, 32, 32, 3, 2, 1, 1);
    h_def(H_LIGHT_TEX, 32, 32, 3, 0, 2, 0);
}

#define H_OUT 4096
static Gfx h_out[H_OUT];
static Gfx h_ref[H_OUT];
/* the reference run's light-fixture pointers, as record offsets into h_out */
static long h_ref_begin[16], h_ref_end[16];
static int h_ref_nbegin, h_ref_nend;

static void canary(void) { memset(h_out, 0xCD, sizeof h_out); }

static u32 fnv(const void *p, size_t n)
{
    const unsigned char *b = p;
    u32 h = 2166136261u;
    while (n--) { h ^= *b++; h *= 16777619u; }
    return h;
}

/* FNV-1a of the output with the two host addresses the stubs supply - the
 * texture data and the water display list - replaced by fixed tokens, so two
 * executables (with different link addresses) can be compared. */
static u32 fnv_normalized(const Gfx *g, int nrec)
{
    u32 h = 2166136261u;
    int i;
    for (i = 0; i < nrec; i++) {
        uintptr_t w[2];
        const unsigned char *b = (const unsigned char *) w;
        size_t k;
        w[0] = g[i].words.w0;
        w[1] = g[i].words.w1;
        if (w[1] >= (uintptr_t) h_texdata && w[1] < (uintptr_t) (h_texdata + sizeof h_texdata))
            w[1] = 0xD0000000u + (w[1] - (uintptr_t) h_texdata);
        else if (w[1] == (uintptr_t) h_mipmap_dl)
            w[1] = 0xD1000000u;
        for (k = 0; k < sizeof w; k++) { h ^= b[k]; h *= 16777619u; }
    }
    return h;
}

static s32 run_unbounded(void)
{
    canary();
    h_nbegin = h_nend = 0;
    return texLoadFromGdl(h_in, h_n * 8, h_out, NULL);
}

static int fails;
static void check(const char *name, int ok, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", name, ok ? "" : " - ", ok ? "" : detail);
    if (!ok) fails++;
}

static int light_offsets_match(void)
{
    int i;
    if (h_nbegin != h_ref_nbegin || h_nend != h_ref_nend) return 0;
    for (i = 0; i < h_nbegin; i++) if ((long) (h_light_begin[i] - h_out) != h_ref_begin[i]) return 0;
    for (i = 0; i < h_nend; i++) if ((long) (h_light_end[i] - h_out) != h_ref_end[i]) return 0;
    return 1;
}

static int canary_intact_from(size_t rec)
{
    const unsigned char *b = (const unsigned char *) &h_out[rec];
    size_t i, n = (H_OUT - rec) * sizeof(Gfx);
    for (i = 0; i < n; i++) if (b[i] != 0xCD) return 0;
    return 1;
}

int main(int argc, char **argv)
{
    int which;
    textures();
    if (argc == 2 && strcmp(argv[1], "dump") == 0) {
        for (which = 0; which < 2; which++) {
            s32 n;
            int i;
            scenario(which);
            n = run_unbounded();
            printf("scenario %d in %d out %d fnv %08x begin", which, h_n, (int) n,
                   (unsigned) fnv_normalized(h_out, n > 0 ? (int) (n / (s32) sizeof(Gfx)) : 0));
            for (i = 0; i < h_nbegin; i++) printf(" %d", (int) (h_light_begin[i] - h_out));
            printf(" end");
            for (i = 0; i < h_nend; i++) printf(" %d", (int) (h_light_end[i] - h_out));
            printf("\n");
        }
        return 0;
    }
#ifdef NO_BOUNDED
    printf("this build has no bounded entry; use dump\n");
    return 2;
#else
    if (argc != 2 || strcmp(argv[1], "check") != 0) {
        printf("usage: test-texgdl-bound dump|check\n");
        return 2;
    }
    printf("sizeof(Gfx) %u\n", (unsigned) sizeof(Gfx));
    for (which = 0; which < 2; which++) {
        s32 ref, cap;
        int nref, sweep_ok = 1, fail_ok = 1, ident_ok = 1, light_ok = 1, guard_ok = 1, tried = 0;
        char msg[200];

        scenario(which);
        ref = run_unbounded();
        nref = (int) (ref / (s32) sizeof(Gfx));
        memcpy(h_ref, h_out, sizeof h_out);
        {
            int i;
            for (i = 0; i < h_nbegin; i++) h_ref_begin[i] = (long) (h_light_begin[i] - h_out);
            for (i = 0; i < h_nend; i++) h_ref_end[i] = (long) (h_light_end[i] - h_out);
        }
        h_ref_nbegin = h_nbegin; h_ref_nend = h_nend;

        if (which == 0) {
            /* the texture packet's own records: everything after the one
             * copied 0xbf record */
            int expansion = nref - 1;
            snprintf(msg, sizeof msg, "%d records", expansion);
            check("maximal texture packet expands to at most 47 records", expansion <= 47 && expansion > 0, msg);
            printf("      maximal packet produced %d records (detail, 7 LODs, LUTs, water)\n", expansion);
        }
        snprintf(msg, sizeof msg, "scenario %d", which);
        check("unbounded run produced output", ref > 0 && (ref % (s32) sizeof(Gfx)) == 0, msg);

        /* every capacity from 70 records short to 64 records spare */
        for (cap = ref - 70 * (s32) sizeof(Gfx); cap <= ref + 64 * (s32) sizeof(Gfx); cap += (s32) sizeof(Gfx)) {
            s32 got;
            if (cap < 0) continue;
            tried++;
            canary();
            h_nbegin = h_nend = 0;
            got = texLoadFromGdlBounded(h_in, h_n * 8, h_out, cap, NULL);
            if (cap >= ref) {
                if (got != ref) sweep_ok = 0;
                if (memcmp(h_out, h_ref, (size_t) ref) != 0) ident_ok = 0;
                if (!light_offsets_match()) light_ok = 0;
                if (!canary_intact_from((size_t) ref / sizeof(Gfx))) guard_ok = 0;
            } else {
                if (got != -1) fail_ok = 0;
                if (!canary_intact_from((size_t) cap / sizeof(Gfx))) guard_ok = 0;
            }
        }
        snprintf(msg, sizeof msg, "scenario %d, %d capacities", which, tried);
        check("every capacity >= output returns the output size", sweep_ok, msg);
        check("bounded output bytes equal the unbounded output", ident_ok, msg);
        check("light-fixture pointers land at the same offsets", light_ok, msg);
        check("every capacity < output returns -1", fail_ok, msg);
        check("nothing written at or past the capacity, in any case", guard_ok, msg);

        /* an odd capacity rounds down to whole records */
        canary();
        check("capacity one byte short of the output is refused",
              texLoadFromGdlBounded(h_in, h_n * 8, h_out, ref - 1, NULL) == -1
              && canary_intact_from((size_t) (ref - 1) / sizeof(Gfx)), msg);
        canary();
        check("capacity zero is refused, nothing written",
              texLoadFromGdlBounded(h_in, h_n * 8, h_out, 0, NULL) == -1 && canary_intact_from(0), msg);
        check("negative capacity is refused",
              texLoadFromGdlBounded(h_in, h_n * 8, h_out, -16, NULL) == -1, msg);
        /* the unbounded entry after a bounded call is unaffected */
        check("unbounded entry unchanged after bounded calls",
              run_unbounded() == ref && memcmp(h_out, h_ref, (size_t) ref) == 0, msg);
    }
    printf(fails ? "\n%d check(s) failed\n" : "\nALL CHECKS PASSED\n", fails);
    return fails ? 1 : 0;
#endif
}
