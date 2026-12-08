/*
 * Offline harness for the Win64 room-load failure path: the REAL
 * bgLoadRoomModelData, bgLoadRoomVtxData, bgLoadRoomPrimaryGdl,
 * bgLoadRoomSecondaryGdl and bgNativeProcessRoomGdl (src/game/bg.c), the real
 * bounded writer (src/game/tex.c) and the real wire expander
 * (src/native/sl_gfx_wire.c), with the file loader, decompressor, mema
 * allocator and light-fixture table replaced by stubs that follow their
 * contracts. Built and run by tools/windows/roomloadtest.py.
 *
 * It also drives bgRoomCalcBB for a room without a point table, whose bounds
 * come from the stan data when the room has a first stan tile, including a
 * tile placed at a multiple of 4 GB.
 *
 * Streams: obLoadBGFileBytesAtOffset writes a one-byte tag naming the stream
 * (taken from the room's file offset), and decompressdata expands the tag into
 * a synthetic vertex table or display list in the cartridge's big-endian
 * 8-byte packet format. Capacity is chosen through memaGetLongestFree, which a
 * first load allocates in full.
 */
#include <ultra64.h>
#include <PR/gbi.h>
#include <gbi_extension.h>
#include "bg.h"
#include "image.h"
#include "lv.h"
#include "stan.h"

#include <stdio.h>
#include <string.h>

/* kernel32, declared here: windows.h does not combine with the game headers */
__declspec(dllimport) void *__stdcall VirtualAlloc(void *address, size_t size,
                                                   unsigned long type, unsigned long protect);

/* ---- mema stubs: a bump arena that records every call ------------------- */
static u8 h_arena[1 << 20] __attribute__((aligned(16)));
static u32 h_arena_used;
static s32 h_longest = 0x10000;
static int h_allocs, h_frees, h_reallocs;
static void *h_last_alloc;
static s32 h_last_alloc_size, h_last_free_size;
static void *h_last_free;

s32 memaGetLongestFree(void) { return h_longest; }
void *memaAlloc(u32 size)
{
    void *p;
    if (h_arena_used + size > sizeof h_arena) return NULL;
    p = h_arena + h_arena_used;
    h_arena_used += (size + 15) & ~15u;
    h_allocs++;
    h_last_alloc = p;
    h_last_alloc_size = (s32) size;
    return p;
}
void memaFree(void *addr, s32 size) { h_frees++; h_last_free = addr; h_last_free_size = size; }
s32 memaRealloc(uintptr_t addr, u32 a, u32 b) { (void) addr; (void) a; (void) b; h_reallocs++; return 0; }

/* ---- light-fixture table stub with lightfixture.c's semantics ----------- */
#define H_FIX 100
static struct { s32 room; Gfx *start, *end; } h_fix[H_FIX];
static s32 h_cur_room, h_cur_slot = H_FIX;
static int h_fix_begins;    /* fixture entries the writer registered */
void clear_light_fixturetable_in_room(s32 room)
{
    int i;
    for (i = 0; i < H_FIX; i++) if (h_fix[i].room == room) h_fix[i].room = 0;
    h_cur_room = room;
}
void lightFixtureEntryBegin(Gfx *dl)
{
    int i;
    h_cur_slot = H_FIX;
    for (i = 0; i < H_FIX; i++) if (h_fix[i].room == 0) { h_cur_slot = i; break; }
    if (h_cur_slot != H_FIX) { h_fix[h_cur_slot].room = h_cur_room; h_fix[h_cur_slot].start = dl; }
    h_fix_begins++;
}
void lightFixtureEntryEnd(Gfx *dl) { if (h_cur_slot != H_FIX) h_fix[h_cur_slot].end = dl; }
bool check_if_imageID_is_light(s32 id) { return id == 999; }
void redarken_lights_in_room(s32 room) { (void) room; }

/* ---- texture pool stubs (tex.c) ----------------------------------------- */
s32 D_800483C4 = -1;
struct LvlMpUnknown *D_800483C8 = NULL;
s32 g_TexCacheCount = 0;
struct texcacheitem g_TexCacheItems[1];
struct image_entry g_Textures[4096];
struct texpool *ptr_texture_alloc_start;
static struct tex h_tex[4096];
static int h_tex_ok[4096];
static u8 h_texdata[4096];
struct tex *texFindInPool(s32 n, struct texpool *p) { (void) p; return (n >= 0 && n < 4096 && h_tex_ok[n]) ? &h_tex[n] : NULL; }
void texLoadFromTextureNum(s32 n, struct texpool *p) { (void) n; (void) p; }
static Gfx h_mm[1];
Gfx *sub_GAME_7F09343C(Gfx *g, s32 a) { if (a) { gSPDisplayList(g++, h_mm); } return g; }
Gfx *sub_GAME_7F09365C(Gfx *g, s32 a) { if (a) { gSPDisplayList(g++, h_mm); } return g; }

/* ---- stan (collision) room bounds, read by bgRoomCalcBB ------------------ */
StandTile *firststaninroom[139];
StanRoomBounds g_StanRoomBounds[139];
s32 dword_CODE_bss_8007B9DC = 0;
static StandTile h_stan_tile;

/* ---- other stubs on the load path --------------------------------------- */
s32 g_FogSkyIsEnabled = 0;
static int h_luts;
void bgApplyDynamicCCRMLUT(Gfx *a, Gfx *b, enum CCRMLUT c) { (void) a; (void) b; (void) c; h_luts++; }
s32 get_debug_joy2detailedit_flag(void) { return 0; }
s32 debugIsRoomStateDebugEnabled(void) { return 0; }
int sl_load_window_latch(void) { return 0; }
unsigned sl_load_window_open(int a, int b, int c, int d, unsigned e, void *f)
{ (void) a; (void) b; (void) c; (void) d; (void) e; (void) f; return 1; }
void sl_load_window_stream(unsigned a, const void *b) { (void) a; (void) b; }
void sl_load_window_close(unsigned a, int b) { (void) a; (void) b; }

/* ---- streams ------------------------------------------------------------- */
#define TAG_VTX 1
#define TAG_PRI 2
#define TAG_SEC 3
static u8 h_pri[4096], h_sec[4096];
static int h_pri_n, h_sec_n;
static int h_seen;          /* bit per stream decompressed during an attempt */

void obLoadBGFileBytesAtOffset(u8 *name, u8 *target, s32 offset, s32 len)
{
    (void) name;
    memset(target, 0, (size_t) len);
    target[0] = offset == 0x111110 ? TAG_VTX : offset == 0x222220 ? TAG_PRI : TAG_SEC;
}

u32 decompressdata(u8 *src, u8 *dst, struct huft *buf)
{
    (void) buf;
    h_seen |= 1 << src[0];
    switch (src[0]) {
    case TAG_VTX: {
        /* four 16-byte Vtx, big-endian s16 positions; extents
         * x -10..30, y -7..12, z -40..20 */
        static const s16 pos[4][3] = { { -10, 5, 20 }, { 30, -7, -40 }, { 0, 12, 0 }, { 4, 0, 4 } };
        int v, k;
        memset(dst, 0, 64);
        for (v = 0; v < 4; v++)
            for (k = 0; k < 3; k++) {
                dst[v * 16 + k * 2]     = (u8) ((u16) pos[v][k] >> 8);
                dst[v * 16 + k * 2 + 1] = (u8) pos[v][k];
            }
        return 64;
    }
    case TAG_PRI: memcpy(dst, h_pri, (size_t) h_pri_n); return (u32) h_pri_n;
    default:      memcpy(dst, h_sec, (size_t) h_sec_n); return (u32) h_sec_n;
    }
}

static void put_be(u8 *p, u32 w0, u32 w1)
{
    p[0] = (u8) (w0 >> 24); p[1] = (u8) (w0 >> 16); p[2] = (u8) (w0 >> 8); p[3] = (u8) w0;
    p[4] = (u8) (w1 >> 24); p[5] = (u8) (w1 >> 16); p[6] = (u8) (w1 >> 8); p[7] = (u8) w1;
}
/* A list of `reps` groups in cartridge wire format, each opened as the game's
 * room lists are: a G_TEXTURE (0xbb) record, which the writer keeps as `saved`
 * and edits for later texture packets, then a 0xbf, texture packets that
 * expand (detail with 7 LODs, a light texture) and a copied record. */
static int build_list(u8 *out, int reps)
{
    int n = 0, r;
    for (r = 0; r < reps; r++) {
        put_be(out + 8 * n++, 0xbb000000u, 0xffffffffu);
        put_be(out + 8 * n++, 0xbf000000u, 0);
        put_be(out + 8 * n++, ((u32) G_NOOP << 24) | (1u << 22) | (1u << 20) | (2u << 18) | TEXTURETYPE_DETAIL,
               (4u << 24) | (11u << 12) | 1508u);
        put_be(out + 8 * n++, ((u32) G_NOOP << 24) | TEXTURETYPE_LOD, 999u);
        /* a plain copied record: G_SETGEOMETRYMODE (0xb7) carries no address,
         * unlike G_VTX (0x04), which bgBuildRoomVtxBounds would follow */
        put_be(out + 8 * n++, 0xb7000000u, 0x00000200u | (u32) r);
    }
    /* every room list ends with G_ENDDL, which bgBuildRoomVtxBounds walks to */
    put_be(out + 8 * n++, (u32) G_ENDDL << 24, 0);
    return 8 * n;
}

static void h_def(int num, int w, int h, int maxlod, int fmt, int depth, int lut)
{
    struct tex *t = &h_tex[num];
    memset(t, 0, sizeof *t);
    t->texturenum = num; t->data = h_texdata; t->width = (u8) w; t->height = (u8) h;
    t->maxlod = maxlod; t->gbiformat = fmt; t->depth = depth; t->lutmodeindex = lut; t->unk0a = 16;
    h_tex_ok[num] = 1;
}

/* ---- the checks ---------------------------------------------------------- */
#define ROOM 5
static bg_room_data h_files[8];
static int fails;
static void check(const char *name, int ok, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", name, ok ? "" : " - ", ok ? "" : detail);
    if (!ok) fails++;
}

static void reset_room(void)
{
    memset(&g_BgRoomInfo[ROOM], 0, sizeof g_BgRoomInfo[ROOM]);
    g_BgRoomInfo[ROOM].csize_point_index_binary = 16;
    g_BgRoomInfo[ROOM].csize_primary_DL_binary = 16;
    g_BgRoomInfo[ROOM].csize_secondary_DL_binary = 16;
    h_arena_used = 0;
    h_allocs = h_frees = h_reallocs = h_luts = 0;
    h_seen = 0;
    h_fix_begins = 0;
    h_last_free = NULL;
    memset(h_fix, 0, sizeof h_fix);
}

static int fixtures_of_room(void)
{
    int i, n = 0;
    for (i = 0; i < H_FIX; i++) if (h_fix[i].room == ROOM) n++;
    return n;
}

static int room_cleared(void)
{
    s_room_info *r = &g_BgRoomInfo[ROOM];
    return r->model_bin_loaded == 0 && r->vertices == NULL && r->usize_point_index_binary == 0
        && r->ptr_expanded_mapping_info == NULL && r->usize_primary_DL_binary == 0
        && r->ptr_secondary_expanded_mapping_info == NULL && r->usize_secondary_DL_binary == 0
        && r->cur_room_totalsize == 0;
}

static void failure_case(const char *label, s32 longest, int want_seen)
{
    char msg[200];
    s_room_info *r = &g_BgRoomInfo[ROOM];
    reset_room();
    h_longest = longest;
    bgLoadRoomModelData(ROOM);
    snprintf(msg, sizeof msg, "%s: streams seen 0x%x (want 0x%x), fixture entries written %d",
             label, h_seen, want_seen, h_fix_begins);
    check("the failure happened in the intended list, after the writer had emitted output",
          h_seen == want_seen && h_fix_begins > 0, msg);
    snprintf(msg, sizeof msg, "%s: loaded=%d allocs=%d frees=%d free=%p/%d alloc=%p/%d luts=%d fix=%d total=%d",
             label, r->model_bin_loaded, h_allocs, h_frees, h_last_free, h_last_free_size,
             h_last_alloc, h_last_alloc_size, h_luts, fixtures_of_room(), r->cur_room_totalsize);
    check("failure leaves the room unloaded with pointers, sizes and cached size cleared", room_cleared(), msg);
    check("failure frees the whole block once, with its allocated size",
          h_allocs == 1 && h_frees == 1 && h_last_free == h_last_alloc && h_last_free_size == h_last_alloc_size, msg);
    check("failure does not shrink, apply the fog LUT or build bounds", h_reallocs == 0 && h_luts == 0, msg);
    check("failure leaves no light-fixture entry for the room", fixtures_of_room() == 0, msg);

    /* a retry with room to spare loads the same room normally */
    h_longest = 0x20000;
    h_allocs = h_frees = h_reallocs = h_luts = 0;
    bgLoadRoomModelData(ROOM);
    snprintf(msg, sizeof msg, "%s retry: loaded=%d total=%d pri=%d sec=%d", label,
             r->model_bin_loaded, r->cur_room_totalsize, r->usize_primary_DL_binary, r->usize_secondary_DL_binary);
    check("a retry with a large block loads the room", r->model_bin_loaded == 1 && r->usize_primary_DL_binary > 0
          && r->usize_secondary_DL_binary > 0 && r->cur_room_totalsize > 0 && h_reallocs == 1 && h_luts == 2, msg);
}

int main(void)
{
    char msg[200];
    s_room_info *r = &g_BgRoomInfo[ROOM];
    s32 ok_total, pri_bytes, sec_bytes;

    setvbuf(stdout, NULL, _IONBF, 0);
    h_def(11, 16, 16, 1, 2, 1, 1);
    h_def(1508, 64, 64, 7, 2, 1, 1);
    h_def(999, 32, 32, 3, 0, 2, 0);
    h_files[ROOM].pPointTableBin = (void *) (uintptr_t) 0x0F111110u;
    h_files[ROOM].pPriMappingBin = (void *) (uintptr_t) 0x0F222220u;
    h_files[ROOM].pSecMappingBin = (void *) (uintptr_t) 0x0F333330u;
    ptr_bgdata_room_fileposition_list = h_files;
    h_pri_n = build_list(h_pri, 12);
    h_sec_n = build_list(h_sec, 10);
    printf("sizeof(Gfx) %u, primary %d B in, secondary %d B in\n", (unsigned) sizeof(Gfx), h_pri_n, h_sec_n);

    /* 1. success: a first load into a large block */
    reset_room();
    h_longest = 0x20000;
    bgLoadRoomModelData(ROOM);
    ok_total = r->cur_room_totalsize;
    pri_bytes = r->usize_primary_DL_binary;
    sec_bytes = r->usize_secondary_DL_binary;
    snprintf(msg, sizeof msg, "loaded=%d total=%d vtx=%d pri=%d sec=%d reallocs=%d luts=%d fix=%d",
             r->model_bin_loaded, ok_total, r->usize_point_index_binary, pri_bytes, sec_bytes, h_reallocs, h_luts,
             fixtures_of_room());
    check("success: room loaded, sizes set, block shrunk, LUT applied, fixtures recorded",
          r->model_bin_loaded == 1 && r->usize_point_index_binary == 64 && pri_bytes > h_pri_n * 2
          && sec_bytes > h_sec_n * 2 && ok_total == ((64 + pri_bytes + sec_bytes + 0x20) & ~0xf)
          && h_reallocs == 1 && h_luts == 2 && h_frees == 0 && fixtures_of_room() > 0, msg);
    printf("      success: vtx 64 + primary %d + secondary %d -> cached %d\n", pri_bytes, sec_bytes, ok_total);
    {
        /* every recorded fixture pointer lies inside the room's display lists */
        int i, inside = 1;
        u8 *lo = (u8 *) r->ptr_expanded_mapping_info;
        u8 *hi = (u8 *) r->vertices + ok_total;
        for (i = 0; i < H_FIX; i++)
            if (h_fix[i].room == ROOM && ((u8 *) h_fix[i].start < lo || (u8 *) h_fix[i].end > hi)) inside = 0;
        check("success: fixture pointers lie inside the loaded room", inside, msg);
    }

    /* 1b. a reload into exactly the cached size: the tight case */
    {
        reset_room();
        r->cur_room_totalsize = ok_total;
        bgLoadRoomModelData(ROOM);
        snprintf(msg, sizeof msg, "loaded=%d pri=%d sec=%d total=%d", r->model_bin_loaded,
                 r->usize_primary_DL_binary, r->usize_secondary_DL_binary, r->cur_room_totalsize);
        check("reload into the exact cached size loads identically",
              r->model_bin_loaded == 1 && r->usize_primary_DL_binary == pri_bytes
              && r->usize_secondary_DL_binary == sec_bytes && r->cur_room_totalsize == ok_total, msg);
    }

    /* 2. primary fails after writing: room for the input, not the expansion */
    failure_case("primary", 64 + h_pri_n * 2 + 0x400, (1 << TAG_VTX) | (1 << TAG_PRI));
    /* 3. secondary fails after the primary succeeded and wrote fixtures */
    failure_case("secondary", 64 + pri_bytes + h_sec_n * 2 + 0x200,
                 (1 << TAG_VTX) | (1 << TAG_PRI) | (1 << TAG_SEC));

    /* 4. the same failure twice: no leak, still unloaded */
    reset_room();
    h_longest = 64 + h_pri_n * 2 + 0x400;
    bgLoadRoomModelData(ROOM);
    bgLoadRoomModelData(ROOM);
    snprintf(msg, sizeof msg, "allocs=%d frees=%d loaded=%d", h_allocs, h_frees, r->model_bin_loaded);
    check("a repeated failure allocates and frees once per attempt, room stays unloaded",
          h_allocs == 2 && h_frees == 2 && room_cleared(), msg);

    /* 5. stage-start bounds (bgRoomCalcBB, which load_bg_file runs for every
     * room): success, primary and secondary failure, with and without stan
     * data, and a retry */
    {
        s_room_info *ri = &g_BgRoomInfo[ROOM];
        h_files[ROOM].pos.x = 100.0f; h_files[ROOM].pos.y = 200.0f; h_files[ROOM].pos.z = 300.0f;

        reset_room();
        h_longest = 0x20000;
        bgRoomCalcBB(ROOM);
        snprintf(msg, sizeof msg, "min %g %g %g max %g %g %g loaded=%d frees=%d",
                 ri->minbounds.x, ri->minbounds.y, ri->minbounds.z,
                 ri->maxbounds.x, ri->maxbounds.y, ri->maxbounds.z, ri->model_bin_loaded, h_frees);
        check("bounds after a successful stage-start load are pos plus the vertex extents",
              ri->minbounds.x == 90.0f && ri->minbounds.y == 193.0f && ri->minbounds.z == 260.0f
              && ri->maxbounds.x == 130.0f && ri->maxbounds.y == 212.0f && ri->maxbounds.z == 320.0f
              /* delete_room_data frees the vertex-batch bounds and the room block */
              && ri->model_bin_loaded == 0 && h_frees == 2 && ri->vtx_batch_bounds == NULL, msg);

        /* collision data for the room: the failed room takes its stan bounds */
        dword_CODE_bss_8007B9DC = 139;
        firststaninroom[ROOM] = &h_stan_tile;
        g_StanRoomBounds[ROOM].minX = 50;  g_StanRoomBounds[ROOM].minY = 150; g_StanRoomBounds[ROOM].minZ = 250;
        g_StanRoomBounds[ROOM].maxX = 160; g_StanRoomBounds[ROOM].maxY = 260; g_StanRoomBounds[ROOM].maxZ = 360;
        {
            static const char *label[2] = { "primary", "secondary" };
            s32 longest[2];
            int k;
            longest[0] = 64 + h_pri_n * 2 + 0x400;
            longest[1] = 64 + pri_bytes + h_sec_n * 2 + 0x200;
            for (k = 0; k < 2; k++) {
                reset_room();
                ri->minbounds.x = ri->minbounds.y = ri->minbounds.z = -1.0f;
                ri->maxbounds.x = ri->maxbounds.y = ri->maxbounds.z = -1.0f;
                h_longest = longest[k];
                bgRoomCalcBB(ROOM);
                snprintf(msg, sizeof msg, "%s: min %g %g %g max %g %g %g pos %g %g %g frees=%d",
                         label[k], ri->minbounds.x, ri->minbounds.y, ri->minbounds.z,
                         ri->maxbounds.x, ri->maxbounds.y, ri->maxbounds.z,
                         h_files[ROOM].pos.x, h_files[ROOM].pos.y, h_files[ROOM].pos.z, h_frees);
                check("a room whose load failed at stage start takes its stan bounds, pos unchanged",
                      ri->minbounds.x == 50.0f && ri->minbounds.y == 150.0f && ri->minbounds.z == 250.0f
                      && ri->maxbounds.x == 160.0f && ri->maxbounds.y == 260.0f && ri->maxbounds.z == 360.0f
                      && h_files[ROOM].pos.x == 100.0f && h_files[ROOM].pos.y == 200.0f
                      && h_files[ROOM].pos.z == 300.0f, msg);
                check("the failed room is left unloaded, its block freed once", room_cleared() && h_frees == 1, msg);
            }
        }

        /* a writer failure, then an allocation failure: the allocation
         * failure is the original path (no room memory, the vertex walk is
         * empty and the seeds stay), so the earlier writer failure must not
         * carry over into it */
        reset_room();
        h_longest = 64 + h_pri_n * 2 + 0x400;
        bgRoomCalcBB(ROOM);
        reset_room();
        h_longest = (s32) sizeof h_arena + 0x1000;      /* memaAlloc returns NULL */
        bgRoomCalcBB(ROOM);
        snprintf(msg, sizeof msg, "min %g %g %g max %g %g %g allocs=%d", ri->minbounds.x,
                 ri->minbounds.y, ri->minbounds.z, ri->maxbounds.x, ri->maxbounds.y,
                 ri->maxbounds.z, h_allocs);
        check("an allocation failure after a writer failure keeps the original bounds path",
              h_allocs == 0 && ri->minbounds.x == 100.0f + 0x7fff && ri->maxbounds.x == 100.0f - 0x7fff, msg);

        /* no collision data: a zero-size box at pos, never an inverted one */
        firststaninroom[ROOM] = NULL;
        reset_room();
        h_longest = 64 + h_pri_n * 2 + 0x400;
        bgRoomCalcBB(ROOM);
        snprintf(msg, sizeof msg, "min %g %g %g max %g %g %g", ri->minbounds.x, ri->minbounds.y,
                 ri->minbounds.z, ri->maxbounds.x, ri->maxbounds.y, ri->maxbounds.z);
        check("without stan data a failed room gets a zero-size box at pos (min <= max)",
              ri->minbounds.x == 100.0f && ri->maxbounds.x == 100.0f && ri->minbounds.y == 200.0f
              && ri->maxbounds.y == 200.0f && ri->minbounds.z == 300.0f && ri->maxbounds.z == 300.0f, msg);

        /* retry: with a large block the same room computes its real bounds */
        reset_room();
        h_longest = 0x20000;
        bgRoomCalcBB(ROOM);
        snprintf(msg, sizeof msg, "min %g %g %g max %g %g %g", ri->minbounds.x, ri->minbounds.y,
                 ri->minbounds.z, ri->maxbounds.x, ri->maxbounds.y, ri->maxbounds.z);
        check("a later successful stage-start load restores the vertex bounds",
              ri->minbounds.x == 90.0f && ri->maxbounds.z == 320.0f, msg);
    }

    /* 6. a room with no point table (no graphics) takes its bounds from the
     * stan data whenever the room has a first stan tile. The test is a null
     * test of firststaninroom[room]; a tile whose address is a multiple of
     * 4 GB must count as present. */
    {
        s_room_info *ri = &g_BgRoomInfo[ROOM];
        void *saved = h_files[ROOM].pPointTableBin;
        StandTile *high = NULL;
        uintptr_t at;
        static const char *label[3] = { "NULL", "an ordinary tile", "a tile at a multiple of 4 GB" };
        StandTile *tiles[3];
        int k;

        /* a committed page whose low 32 bits are zero, holding one tile */
        for (at = (uintptr_t) 1 << 32; at < (uintptr_t) 0x8000000000ull && high == NULL; at += (uintptr_t) 1 << 32)
            high = (StandTile *) VirtualAlloc((void *) at, 4096, 0x3000 /* MEM_COMMIT | MEM_RESERVE */, 0x04 /* PAGE_READWRITE */);
        snprintf(msg, sizeof msg, "tile at %p", (void *) high);
        check("a stan tile page was placed at a multiple of 4 GB",
              high != NULL && ((uintptr_t) high & 0xffffffffu) == 0, msg);
        if (high != NULL)
            *high = h_stan_tile;

        tiles[0] = NULL;
        tiles[1] = &h_stan_tile;
        tiles[2] = high;
        h_files[ROOM].pPointTableBin = NULL;
        dword_CODE_bss_8007B9DC = 139;
        g_StanRoomBounds[ROOM].minX = 50;  g_StanRoomBounds[ROOM].minY = 150; g_StanRoomBounds[ROOM].minZ = 250;
        g_StanRoomBounds[ROOM].maxX = 160; g_StanRoomBounds[ROOM].maxY = 260; g_StanRoomBounds[ROOM].maxZ = 360;
        for (k = 0; k < 3; k++) {
            int took;
            if (k == 2 && high == NULL) break;
            reset_room();
            ri->minbounds.x = ri->minbounds.y = ri->minbounds.z = -1.0f;
            ri->maxbounds.x = ri->maxbounds.y = ri->maxbounds.z = -1.0f;
            firststaninroom[ROOM] = tiles[k];
            bgRoomCalcBB(ROOM);
            took = ri->minbounds.x == 50.0f && ri->minbounds.y == 150.0f && ri->minbounds.z == 250.0f
                && ri->maxbounds.x == 160.0f && ri->maxbounds.y == 260.0f && ri->maxbounds.z == 360.0f;
            snprintf(msg, sizeof msg, "%s at %p: min %g %g %g max %g %g %g allocs=%d", label[k], (void *) tiles[k],
                     ri->minbounds.x, ri->minbounds.y, ri->minbounds.z,
                     ri->maxbounds.x, ri->maxbounds.y, ri->maxbounds.z, h_allocs);
            if (k == 0)
                check("no point table and no stan tile: bounds untouched, nothing loaded",
                      !took && ri->minbounds.x == -1.0f && h_allocs == 0, msg);
            else
                check(k == 1 ? "no point table: the room takes its stan bounds (ordinary tile)"
                             : "no point table: the room takes its stan bounds (tile at a multiple of 4 GB)",
                      took && h_allocs == 0, msg);
        }
        firststaninroom[ROOM] = NULL;
        h_files[ROOM].pPointTableBin = saved;
    }

    printf(fails ? "\n%d check(s) failed\n" : "\nALL CHECKS PASSED\n", fails);
    return fails ? 1 : 0;
}
