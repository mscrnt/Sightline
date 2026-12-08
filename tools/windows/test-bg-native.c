/*
 * The game's background-file loader (load_bg_file) and its room and portal
 * tables on real objects: src/game/bg.c, src/native/sl_bg_wire.c, the room
 * display-list path (src/game/tex.c, src/game/decompress.c, src/inflate,
 * src/native/sl_gfx_wire.c) and the clipping loader (src/game/stan.c,
 * src/native/sl_stan_wire.c), as built by tools/windows/build.ps1 and linked
 * by tools/windows/test-bg-native.ps1 with placeholders for symbols the load
 * never reaches.
 *
 * For every level in bg.c's levelinfotable whose background and clipping
 * files are in the directory given on the command line, load_bg_file runs the
 * way the game runs it on this architecture:
 *   x64: the stage bank (the bg prefix, the native room list and portal
 *        table, the clipping pointer table) in an arena above 4 GB, and room
 *        blocks (mema) in a second arena above 4 GB; bg.c's _WIN64 path
 *        decodes the wire through sl_bg_wire and keeps full-width pointers;
 *   x86: both arenas in ordinary low memory; bg.c's Win32 path promotes the
 *        file in place (the cartridge's own BG_SEG_TO_PTR conversions).
 * Then every room is loaded with bgLoadRoomModelData and released with
 * delete_room_data, as the game's room streaming does.
 *
 * The transcript is written in file-relative and architecture-neutral terms:
 *   - the room list (wire offsets, positions), the compressed sizes derived
 *     from it, the bounds bgRoomCalcBB and sub_GAME_7F0B95D8 produce;
 *   - per loaded room: vertex bytes (FNV-1a), the display-list packet counts
 *     and an FNV-1a of each packet's first word, the vertex-batch bounds;
 *   - the portal table: polygon offset, rooms, control bytes, the
 *     D_800443C4 flag, the polygon points after bgOrderPortal, the plane
 *     metric (sub_GAME_7F0B96CC) and sub_GAME_7F0B9990;
 *   - the global visibility command list (header word 0xC) with portal
 *     references resolved to indices, and the header-0x10 float list;
 *   - per portal, the crossing queries between its two rooms' centres
 *     (sub_GAME_7F0B9F14 with D_80044900, bgGetPortalBetweenRooms,
 *     sub_GAME_7F0B9E04).
 * Floats are written as bit patterns. The x86 and x64 transcripts must be
 * identical: x86 is the low-address oracle.
 *
 * On x64 it also checks that every pointer the load produced lies inside its
 * arena above 4 GB: the room list, the portal table, every portal polygon,
 * the visibility list and the float list (stage arena), and each loaded
 * room's vertices, display lists and batch bounds (room arena).
 *
 * usage: test-bg-native.exe <transcript out> <directory of extracted files>
 * Exit 0 when every level loads and every x64 check holds.
 */
#include <ultra64.h>
#include "bondtypes.h"
#include <PR/gbi.h>
#include <gbi_extension.h>
#include "bg.h"
#include "image.h"
#include "lv.h"
#include "ob.h"
#include "stan.h"
#include "bondview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -Iinclude makes <stdlib.h> and <string.h> the game's own, which do not
 * declare these; implicitly declared, their pointer results would be cut to
 * 32 bits on x64 */
void *malloc(size_t size);
void free(void *p);
char *strrchr(const char *s, int c);
int strcmp(const char *a, const char *b);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);

__declspec(dllimport) void *__stdcall VirtualAlloc(void *address, size_t size,
                                                   unsigned long type, unsigned long protect);

#define NLEVELS 38   /* bg.c STAGES_MAX */

/* bg.c symbols the header does not declare */
extern struct levelentry levelinfotable[];
extern uintptr_t ptr_bg_data;
extern s32 levelentry_index;
extern s32 *dword_CODE_bss_8007FF90;
extern f32 *dword_CODE_bss_8007FF94;
extern u8 D_800443C4[];
extern f32 D_80044900;
extern f32 room_data_float1;
void bgLoadRoomModelData(s32 roomID);
void bgGetRoomCenter(s32 roomnum, coord3d *dst);
f32 sub_GAME_7F0B9990(s32 portalnum);
s32 sub_GAME_7F0B9F14(s32 portalnum, coord3d *pos1, coord3d *pos2);
extern u8 D_800442FC[];
extern s32 D_80044898;
extern s32 g_BgCurrentRoom;
void unload_rooms(void);
float sinf(float x);
float cosf(float x);

/* ---- the camera the room traversal reads ------------------------------------------
 * One player whose view is set per viewpoint: a 320x240 4:3 view, a 60-degree
 * vertical field of view, a world-to-camera matrix (camGetWorldToScreenMtxf;
 * Mtxf rows, translation in m[3], camera looking down -z), and the room and
 * positions bondview reports. transform3Dto2DWithZScaling is bondview.c's own
 * arithmetic. Identical on both architectures, so the transcripts compare bg.c
 * alone. */
static struct player g_player;
struct player *g_CurrentPlayer = &g_player;
static Mtxf g_view;
static coord3d g_view_pos, g_view_pos3;
static u8 g_view_room;

u8 bondviewGetCurrentPlayersRoom(void) { return g_view_room; }
coord3d *bondviewGetCurrentPlayersPosition(void) { return &g_view_pos; }
coord3d *bondviewGetCurrentPlayersPosition3(void) { return &g_view_pos3; }
Mtxf *camGetWorldToScreenMtxf(void) { return g_CurrentPlayer->field_10CC; }
s32 viGetX(void) { return 320; }
s32 viGetY(void) { return 240; }
s32 viGetViewLeft(void) { return 0; }
s32 viGetViewTop(void) { return 0; }
s32 viGetViewWidth(void) { return 320; }
s32 viGetViewHeight(void) { return 240; }
void viGetZRange(f32 *range) { range[0] = 10.0f; range[1] = 30000.0f; }
float sl_view_scale(void) { return 1.0f; }
float sl_view_scale_y(void) { return 1.0f; }

void transform3Dto2DWithZScaling(coord3d *in, coord3d *out)
{
    f32 inv_z;
    if (in->z == 0.0f)
        inv_z = -100000000000000000000.0f;
    else
        inv_z = 1.0f / in->z;
    out->y = in->y * inv_z * g_CurrentPlayer->c_recipscaley + (g_CurrentPlayer->c_screentop + g_CurrentPlayer->c_halfheight);
    out->x = (g_CurrentPlayer->c_screenleft + g_CurrentPlayer->c_halfwidth) - in->x * inv_z * g_CurrentPlayer->c_recipscalex;
}

/* eye at pos (world units), turned yaw radians about y */
static void set_view(const coord3d *pos, f32 yaw)
{
    f32 s = sinf(yaw), c = cosf(yaw);
    /* camera axes in world terms: right r, up (0,1,0), back b = -forward */
    f32 r[3] = { c, 0.0f, -s }, b[3] = { -s, 0.0f, -c };
    s32 i;
    memset(&g_view, 0, sizeof g_view);
    for (i = 0; i < 3; i++) {
        g_view.m[i][0] = r[i];
        g_view.m[i][1] = i == 1 ? 1.0f : 0.0f;
        g_view.m[i][2] = b[i];
    }
    g_view.m[3][0] = -(pos->x * r[0] + pos->z * r[2]);
    g_view.m[3][1] = -pos->y;
    g_view.m[3][2] = -(pos->x * b[0] + pos->z * b[2]);
    g_view.m[3][3] = 1.0f;
    g_player.field_10CC = &g_view;
    g_player.c_screenleft = 0.0f; g_player.c_screentop = 0.0f;
    g_player.c_halfwidth = 160.0f; g_player.c_halfheight = 120.0f;
    g_player.c_recipscalex = 207.846f; g_player.c_recipscaley = 207.846f;
}

/* The viewpoints come from the game's own RNG (randomGetNext,
 * src/game/sl_ported_asm.c), whose 64-bit state is the level seed: boss.c
 * seeds it at boot and every level-load draw hangs off it. The state is set
 * before each level's load_bg_file, to SL_RNG_SEED when given (the same
 * 64-bit hex state the game takes) and otherwise to the native deterministic
 * boot state 0x00000000000f4241 (randomSetSeed(1000000), see
 * sl_rng_seed_override in src/platform/sl_ultra_shim.c). Integer arithmetic,
 * so both architectures draw the same viewpoints. */
extern u64 g_randomSeed;
u32 randomGetNext(void);
char *getenv(const char *name);
unsigned long long strtoull(const char *s, char **end, int base);
static u64 g_level_seed = 0x00000000000f4241ull;
static u32 rng(void) { return randomGetNext(); }
static f32 rngf(void) { return (f32) (rng() >> 8) * (1.0f / 16777216.0f); }

#define VIEWS 96

/* ---- arenas ---------------------------------------------------------------- */
struct arena { u8 *base; size_t size, used; const char *name; };
static struct arena g_stage, g_room;
static int g_bad;
static int g_views, g_views_marked;
static FILE *g_out;

static void *arena_take(struct arena *a, size_t size)
{
    void *p;
    size = (size + 15u) & ~(size_t) 15u;
    if (a->used + size > a->size) return NULL;
    p = a->base + a->used;
    a->used += size;
    return p;
}

static void inside(const char *what, const void *p, size_t len, const struct arena *a)
{
#ifdef _WIN64
    if (p != NULL && ((const u8 *) p < a->base || (const u8 *) p + len > a->base + a->size)) {
        printf("  FAIL  %s at %p (+0x%lx) lies outside the %s arena [%p, +0x%lx)\n", what, p,
               (unsigned long) len, a->name, (void *) a->base, (unsigned long) a->size);
        g_bad++;
    }
#else
    (void) what; (void) p; (void) len; (void) a;
#endif
}

/* the stage bank (mempAllocBytesInBank): bg prefix, native tables, stan */
void *mempAllocBytesInBank(u32 size, u8 bank)
{
    (void) bank;
    return arena_take(&g_stage, size);
}

/* mema: one block per room, taken as the largest free block, then shrunk.
 * A stack: realloc and free act on the block most recently taken. */
static u8 *g_last_block;
s32 memaGetLongestFree(void)
{
    size_t left = g_room.size - g_room.used;
    return (s32) (left > 0x200000 ? 0x200000 : left & ~(size_t) 15u);
}
void *memaAlloc(u32 size)
{
    void *p = arena_take(&g_room, size);
    if (p != NULL) g_last_block = p;
    return p;
}
s32 memaRealloc(uintptr_t addr, u32 oldsize, u32 newsize)
{
    (void) oldsize;
    if ((u8 *) addr == g_last_block && newsize <= g_room.used - (size_t) (g_last_block - g_room.base))
        g_room.used = (size_t) (g_last_block - g_room.base) + ((newsize + 15u) & ~15u);
    return 1;
}
void memaFree(void *addr, s32 size)
{
    u8 *p = addr;
    if (p >= g_room.base && p + ((size + 15) & ~15) == g_room.base + g_room.used)
        g_room.used = (size_t) (p - g_room.base);
}

/* ---- the texture pool (tex.c) ----------------------------------------------------
 * Every texture number resolves to one 16x16 RGBA16 texture, so each texture
 * packet in a room list expands the way a loaded texture does. (With no
 * texture found the writer emits nothing for the packet, the list shrinks,
 * and a reload's cached block no longer covers the input.) The texture data
 * is not read for a room's display-list words. */
s32 D_800483C4 = -1;
struct LvlMpUnknown *D_800483C8 = NULL;
s32 g_TexCacheCount = 0;
struct texcacheitem g_TexCacheItems[1];
struct image_entry g_Textures[4096];
struct texpool *ptr_texture_alloc_start;
static struct tex g_tex;
static u8 g_texdata[16 * 16 * 2];
struct tex *texFindInPool(s32 n, struct texpool *p)
{
    (void) p;
    if (n < 0 || n >= 4096) return NULL;
    memset(&g_tex, 0, sizeof g_tex);
    g_tex.texturenum = n; g_tex.data = g_texdata; g_tex.width = 16; g_tex.height = 16;
    g_tex.maxlod = 1; g_tex.gbiformat = G_IM_FMT_RGBA; g_tex.depth = G_IM_SIZ_16b; g_tex.lutmodeindex = 0;
    g_tex.unk0a = 16;
    return &g_tex;
}
void texLoadFromTextureNum(s32 n, struct texpool *p) { (void) n; (void) p; }
static Gfx g_water[1];
Gfx *sub_GAME_7F09343C(Gfx *g, s32 a) { if (a) { gSPDisplayList(g++, g_water); } return g; }
Gfx *sub_GAME_7F09365C(Gfx *g, s32 a) { if (a) { gSPDisplayList(g++, g_water); } return g; }

/* ---- the level's files --------------------------------------------------------- */
static u8 *g_bg, *g_stanfile;
static size_t g_bg_bytes, g_stan_bytes;
static const char *g_dir;

resource_lookup_data_entry resource_lookup_data_array[2];

s32 fileGetIndex(char *name) { (void) name; return 1; }

void obLoadBGFileBytesAtOffset(u8 *name, u8 *target, s32 offset, s32 len)
{
    s32 i;
    (void) name;
    /* ob.c copies up to 15 bytes past the end (rom_size + 0xF); past the
     * file those bytes are zero here */
    for (i = 0; i < len; i++)
        target[i] = ((size_t) offset + i < g_bg_bytes) ? g_bg[offset + i] : 0;
}

void *_fileNameLoadToBank(char *filename, FILELOADMETHOD method, s32 size, u8 bank)
{
    u8 *p;
    (void) filename; (void) method; (void) size; (void) bank;
    p = arena_take(&g_stage, g_stan_bytes);
    if (p != NULL) memcpy(p, g_stanfile, g_stan_bytes);
    return p;
}

s32 get_pc_buffer_remaining_value(u8 *name) { (void) name; return (s32) g_stan_bytes; }

static u8 *read_file(const char *dir, const char *name, size_t *bytes)
{
    char path[1024];
    FILE *f;
    long n;
    u8 *p;
    snprintf(path, sizeof path, "%s\\%s.bin", dir, name);
    f = fopen(path, "rb");
    if (f == NULL) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    p = malloc((size_t) n + 16);
    if (p == NULL || fread(p, 1, (size_t) n, f) != (size_t) n) { fclose(f); free(p); return NULL; }
    fclose(f);
    *bytes = (size_t) n;
    return p;
}

/* ---- transcript helpers ---------------------------------------------------------- */
static unsigned bits(f32 f) { unsigned u; memcpy(&u, &f, 4); return u; }

static unsigned fnv(const void *p, size_t n, unsigned h)
{
    const u8 *b = p;
    size_t i;
    for (i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

static long stage_off(const void *p)
{
    if (p == NULL) return -1;
    return (long) ((const u8 *) p - (const u8 *) ptr_bg_data);
}

/* a room display list: packet count and FNV-1a of each packet's first word
 * (the opcode word; the second may be a host address) */
static void gdl(const char *what, s32 room, const void *dl, s32 bytes)
{
    s32 n = bytes / (s32) sizeof(Gfx), i;
    unsigned h = 2166136261u;
    inside(what, dl, (size_t) bytes, &g_room);
    for (i = 0; dl != NULL && i < n; i++) {
        u32 w0 = (u32) ((const Gfx *) dl)[i].words.w0;
        h = fnv(&w0, 4, h);
    }
    fprintf(g_out, "  %s room %d packets %d w0 %08x\n", what, room, dl ? n : -1, h);
}

static void level(s32 index)
{
    struct levelentry *e = &levelinfotable[index];
    const char *bgname = e->bg_seg_filename, *stanname = e->bg_stan_filename, *slash;
    char base[256];
    size_t len;
    s32 i, k, nportals;
    coord3d c1, c2;

    if (bgname == NULL || stanname == NULL) return;
    slash = strrchr(bgname, '/');
    snprintf(base, sizeof base, "%s", slash ? slash + 1 : bgname);
    len = strlen(base);
    if (len > 4 && strcmp(base + len - 4, ".seg") == 0) base[len - 4] = '\0';
    free(g_bg); free(g_stanfile);
    g_bg = read_file(g_dir, base, &g_bg_bytes);
    g_stanfile = read_file(g_dir, stanname, &g_stan_bytes);
    if (g_bg == NULL || g_stanfile == NULL || g_bg_bytes == 0) return;

    g_stage.used = 0;
    g_room.used = 0;
    resource_lookup_data_array[1].rom_size = (u32) g_bg_bytes;
    ptr_bgdata_room_fileposition_list = NULL;
    g_BgPortals = NULL;
    printf("[bg] level %d %s\n", index, base);
    g_randomSeed = g_level_seed;
    load_bg_file(e->levelID);
    if (ptr_bgdata_room_fileposition_list == NULL || g_BgPortals == NULL || levelentry_index != index) {
        printf("  FAIL  level %d (%s) did not load\n", index, base);
        g_bad++;
        return;
    }
    inside("bg prefix", (void *) ptr_bg_data, 0x40, &g_stage);

    fprintf(g_out, "level %d id %d %s bytes %lu rooms %d seed %016llx\n", index, e->levelID, base,
            (unsigned long) g_bg_bytes, g_MaxNumRooms, (unsigned long long) g_level_seed);

    /* the room list (the dummy entry after the last room included) */
    inside("room list", ptr_bgdata_room_fileposition_list, (size_t) (g_MaxNumRooms + 2) * sizeof(bg_room_data), &g_stage);
    for (i = 0; i <= g_MaxNumRooms + 1; i++) {
        bg_room_data *r = &ptr_bgdata_room_fileposition_list[i];
        s_room_info *ri = &g_BgRoomInfo[i];
        fprintf(g_out, " room %d point %08x pri %08x sec %08x pos %08x %08x %08x", i,
                (u32) (uintptr_t) r->pPointTableBin, (u32) (uintptr_t) r->pPriMappingBin,
                (u32) (uintptr_t) r->pSecMappingBin, bits(r->pos.x), bits(r->pos.y), bits(r->pos.z));
        if (i >= 1 && i < g_MaxNumRooms)
            fprintf(g_out, " csize %d %d %d bounds %08x %08x %08x %08x %08x %08x loaded %d f36 %d",
                    ri->csize_point_index_binary, ri->csize_primary_DL_binary, ri->csize_secondary_DL_binary,
                    bits(ri->minbounds.x), bits(ri->minbounds.y), bits(ri->minbounds.z),
                    bits(ri->maxbounds.x), bits(ri->maxbounds.y), bits(ri->maxbounds.z),
                    ri->model_bin_loaded, ri->field_36);
        fprintf(g_out, "\n");
    }

    /* the portal table */
    for (nportals = 0; g_BgPortals[nportals].offset_portal != NULL; nportals++) {}
    inside("portal table", g_BgPortals, (size_t) (nportals + 1) * sizeof(bg_portal_data_entry), &g_stage);
    fprintf(g_out, " portals %d\n", nportals);
    for (i = 0; i < nportals; i++) {
        bg_portal_data_entry *p = &g_BgPortals[i];
        bg_portal_entry *poly = p->offset_portal;
        f32 metric[5];
        inside("portal polygon", poly, 4 + (size_t) poly->numPoints * 12, &g_stage);
        sub_GAME_7F0B96CC(i, metric);
        fprintf(g_out, " portal %d poly %ld rooms %d %d cb %02x %02x flag %d n %d metric %08x %08x %08x %08x %08x scale %08x\n  pts",
                i, stage_off(poly), p->connectedRoom1, p->connectedRoom2, p->controlbytes1 & 0xff,
                p->controlbytes2 & 0xff, D_800443C4[i], poly->numPoints, bits(metric[0]), bits(metric[1]),
                bits(metric[2]), bits(metric[3]), bits(metric[4]), bits(sub_GAME_7F0B9990(i)));
        for (k = 0; k < poly->numPoints; k++)
            fprintf(g_out, " %08x %08x %08x", bits((&poly->point)[k].f[0]), bits((&poly->point)[k].f[1]),
                    bits((&poly->point)[k].f[2]));
        fprintf(g_out, "\n");
    }

    /* the global visibility commands (header 0xC), portal references now
     * indices; the header-0x10 float list */
    fprintf(g_out, " vis %ld floats %ld\n", stage_off(dword_CODE_bss_8007FF90), stage_off(dword_CODE_bss_8007FF94));
    if (dword_CODE_bss_8007FF90 != NULL) {
        u8 *c = (u8 *) dword_CODE_bss_8007FF90;
        unsigned h = 2166136261u;
        s32 n = 0, alt = 0;
        inside("visibility list", c, 8, &g_stage);
        for (; c[0] != 0; c += 8, n++) {
            inside("visibility command", c, 8, &g_stage);
            h = fnv(c, 8, h);
            if (c[0] == 100) {
                fprintf(g_out, "  alt %d -> portal %d\n", n, *(s32 *) (c + 4));
                alt++;
            }
        }
        fprintf(g_out, "  commands %d alt %d fnv %08x\n", n, alt, h);
    }
    if (dword_CODE_bss_8007FF94 != NULL) {
        inside("float list", dword_CODE_bss_8007FF94, 16, &g_stage);
        fprintf(g_out, "  floats %08x %08x %08x %08x\n", bits(dword_CODE_bss_8007FF94[0]),
                bits(dword_CODE_bss_8007FF94[1]), bits(dword_CODE_bss_8007FF94[2]), bits(dword_CODE_bss_8007FF94[3]));
    }

    /* crossings between each portal's two rooms */
    for (i = 0; i < nportals; i++) {
        s32 r1 = g_BgPortals[i].connectedRoom1, r2 = g_BgPortals[i].connectedRoom2, hit, between, best;
        bgGetRoomCenter(r1, &c1);
        bgGetRoomCenter(r2, &c2);
        c1.x /= room_data_float1; c1.y /= room_data_float1; c1.z /= room_data_float1;
        c2.x /= room_data_float1; c2.y /= room_data_float1; c2.z /= room_data_float1;
        D_80044900 = 0.0f;
        hit = sub_GAME_7F0B9F14(i, &c1, &c2);
        fprintf(g_out, " cross %d %d->%d hit %d d %08x", i, r1, r2, hit, bits(D_80044900));
        between = bgGetPortalBetweenRooms(r1, r2, &c1, &c2);
        best = sub_GAME_7F0B9E04(&c1, &c2);
        fprintf(g_out, " between %d best %d\n", between, best);
    }

    /* every room through the game's streaming load and release */
    for (i = 1; i < g_MaxNumRooms; i++) {
        s_room_info *ri = &g_BgRoomInfo[i];
        size_t mark = g_room.used;
        bgLoadRoomModelData(i);
        fprintf(g_out, " load %d loaded %d vtx %d", i, ri->model_bin_loaded, ri->usize_point_index_binary);
        if (ri->model_bin_loaded) {
            inside("room vertices", ri->vertices, (size_t) ri->usize_point_index_binary, &g_room);
            fprintf(g_out, " vfnv %08x batches %d", ri->vertices ? fnv(ri->vertices, (size_t) ri->usize_point_index_binary, 2166136261u) : 0,
                    ri->num_vtx_batch_bounds);
            if (ri->vtx_batch_bounds != NULL) {
                inside("vertex batch bounds", ri->vtx_batch_bounds,
                       (size_t) ri->num_vtx_batch_bounds * sizeof(RoomVtxBatchBounds), &g_room);
                /* the fields bgBuildRoomVtxBounds writes: the packet index and
                 * the six bounds (pad02 is never written) */
                unsigned h = 2166136261u;
                s32 b;
                for (b = 0; b < ri->num_vtx_batch_bounds; b++) {
                    h = fnv(&ri->vtx_batch_bounds[b].gdlindex, 2, h);
                    h = fnv(ri->vtx_batch_bounds[b].min, 12, h);
                    h = fnv(ri->vtx_batch_bounds[b].max, 12, h);
                }
                fprintf(g_out, " bfnv %08x", h);
            }
            fprintf(g_out, "\n");
            gdl("primary", i, ri->ptr_expanded_mapping_info, ri->usize_primary_DL_binary);
            gdl("secondary", i, ri->ptr_secondary_expanded_mapping_info,
                ri->ptr_secondary_expanded_mapping_info ? ri->usize_secondary_DL_binary : 0);
            delete_room_data(i);
        } else {
            fprintf(g_out, "\n");
        }
        if (ri->model_bin_loaded != 0 || ri->vertices != NULL || ri->vtx_batch_bounds != NULL) {
            printf("  FAIL  level %d room %d was not released\n", index, i);
            g_bad++;
        }
        g_room.used = mark;
    }

    /* the room traversal from seeded viewpoints: a room with bounds, a point
     * inside it, a heading; then a step toward one of the room's portals,
     * pushed through it, so the current-room walk crosses portals too */
    for (k = 0; k < VIEWS; k++) {
        s32 room = 1 + (s32) (rng() % (u32) (g_MaxNumRooms > 1 ? g_MaxNumRooms - 1 : 1));
        s_room_info *ri = &g_BgRoomInfo[room];
        f32 yaw = rngf() * 6.2831853f, inv = 1.0f / room_data_float1;
        s32 rooms[MAXROOMCOUNT], nvis, drawn = 0, p, choice, through = -1;
        unsigned hvis = 2166136261u, hdepth, hcache;
        g_view_pos.x = (ri->minbounds.x + (ri->maxbounds.x - ri->minbounds.x) * (0.2f + 0.6f * rngf())) * inv;
        g_view_pos.y = (ri->minbounds.y + (ri->maxbounds.y - ri->minbounds.y) * (0.2f + 0.6f * rngf())) * inv;
        g_view_pos.z = (ri->minbounds.z + (ri->maxbounds.z - ri->minbounds.z) * (0.2f + 0.6f * rngf())) * inv;
        g_view_pos3 = g_view_pos;
        choice = (s32) (rng() % 4u);
        for (p = 0; g_BgPortals[p].offset_portal != NULL; p++) {
            if (g_BgPortals[p].connectedRoom1 == room || g_BgPortals[p].connectedRoom2 == room) {
                through = p;
                if (choice-- == 0) break;
            }
        }
        if (through >= 0) {
            /* the polygon's centroid, then a quarter of the way again beyond it */
            bg_portal_entry *poly = g_BgPortals[through].offset_portal;
            coord3d c = { 0.0f, 0.0f, 0.0f };
            s32 q;
            for (q = 0; q < poly->numPoints; q++) {
                c.x += (&poly->point)[q].x; c.y += (&poly->point)[q].y; c.z += (&poly->point)[q].z;
            }
            c.x = c.x / poly->numPoints * inv; c.y = c.y / poly->numPoints * inv; c.z = c.z / poly->numPoints * inv;
            g_view_pos3.x = c.x + (c.x - g_view_pos.x) * 0.25f;
            g_view_pos3.y = c.y + (c.y - g_view_pos.y) * 0.25f;
            g_view_pos3.z = c.z + (c.z - g_view_pos.z) * 0.25f;
        }
        g_view_room = (u8) room;
        set_view(&g_view_pos3, yaw);
        bgRoomVisibilityRelated();

        for (i = 0; i < g_MaxNumRooms; i++) {
            if (g_BgRoomInfo[i].room_rendered) {
                drawn++;
                hvis = fnv(&i, 4, hvis);
                hvis = fnv(&g_BgRoomInfo[i].room_neighbor_to_rendered, 1, hvis);
                hvis = fnv(&g_BgRoomInfo[i].room_loaded_mask, 1, hvis);
            }
        }
        hdepth = fnv(D_800442FC, PORTMAX, 2166136261u);
        hcache = fnv(table_for_portals, sizeof(struct unk_portalstruct) * PORTMAX, 2166136261u);
        nvis = bgCopyVisibleRoomsToList(rooms, MAXROOMCOUNT);
        fprintf(g_out, " view %d room %d through %d pos %08x %08x %08x yaw %08x -> current %d marked %d"
                       " descents %d vis-list %d rfnv %08x depth %08x cache %08x",
                k, room, through, bits(g_view_pos3.x), bits(g_view_pos3.y), bits(g_view_pos3.z), bits(yaw),
                g_BgCurrentRoom, drawn, D_80044898, nvis, hvis, hdepth, hcache);
        for (i = 0; i < nvis && i < 8; i++) fprintf(g_out, " %d", rooms[i]);
        fprintf(g_out, "\n");
        if (drawn) g_views_marked++;
        g_views++;
    }
    unload_rooms();
    for (i = 1; i < g_MaxNumRooms; i++) {
        if (g_BgRoomInfo[i].model_bin_loaded) {
            printf("  FAIL  level %d room %d still loaded after unload_rooms\n", index, i);
            g_bad++;
        }
    }
}

/* a fault names its address, for addr2line against this executable */
struct fault_record { unsigned long code, flags; void *next; void *address; unsigned long nparams; uintptr_t info[15]; };
struct fault_pointers { struct fault_record *record; void *context; };
__declspec(dllimport) void *__stdcall SetUnhandledExceptionFilter(void *filter);
static long __stdcall on_fault(struct fault_pointers *p)
{
    printf("  FAIL  fault %08lx at %p (data %p)\n", p->record->code, p->record->address,
           p->record->nparams >= 2 ? (void *) p->record->info[1] : NULL);
    return 0;
}

/* the platform's BSD memory routines (src/platform/sl_win32_rt.c), which
 * zlib.c's table builder needs: a returning placeholder would leave its
 * counts uninitialised */
void bcopy(const void *src, void *dst, int n) { if (n > 0) memmove(dst, src, (size_t) n); }
void bzero(void *dst, int n) { if (n > 0) memset(dst, 0, (size_t) n); }

/* the platform's environment reader: every debug switch at its default */
float sl_env_f32(const char *name, float dflt) { (void) name; return dflt; }

static int make_arena(struct arena *a, const char *name, size_t size, uintptr_t from)
{
    a->name = name;
    a->size = size;
#ifdef _WIN64
    {
        uintptr_t at;
        for (at = from; at < (uintptr_t) 0x7f00000000ull && a->base == NULL; at += (uintptr_t) 1 << 32)
            a->base = VirtualAlloc((void *) at, size, 0x3000, 0x04);
    }
    printf("[bg] %s arena at %p\n", name, (void *) a->base);
    if (a->base == NULL || (uintptr_t) a->base <= 0xffffffffu) {
        printf("  FAIL  no %s arena above 4 GB\n", name);
        return -1;
    }
#else
    (void) from;
    a->base = malloc(size);
    printf("[bg] %s arena at %p\n", name, (void *) a->base);
    if (a->base == NULL) return -1;
#endif
    return 0;
}

int main(int argc, char **argv)
{
    s32 i;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 3) { printf("usage: test-bg-native <transcript> <directory>\n"); return 2; }
    g_dir = argv[2];
    SetUnhandledExceptionFilter((void *) on_fault);
    if (getenv("SL_RNG_SEED") != NULL)
        g_level_seed = strtoull(getenv("SL_RNG_SEED"), NULL, 16);
    printf("[bg] level seed (game RNG state) %016llx\n", (unsigned long long) g_level_seed);
    if (make_arena(&g_stage, "stage", 8u << 20, (uintptr_t) 0x700000000ull) < 0 ||
        make_arena(&g_room, "room", 32u << 20, (uintptr_t) 0x900000000ull) < 0)
        return 1;
    g_out = fopen(argv[1], "wb");
    if (g_out == NULL) return 1;
    {
        s32 loaded = 0;
        for (i = 0; i < NLEVELS; i++) {
            s32 bad = g_bad;
            long at = ftell(g_out);
            level(i);
            if (ftell(g_out) != at && bad == g_bad) loaded++;
        }
        fclose(g_out);
        printf("bg: %d level(s) loaded, %d viewpoint(s) traversed (%d with rooms marked visible), %d failure(s)\n",
               loaded, g_views, g_views_marked, g_bad);
        if (g_views == 0 || g_views_marked * 2 < g_views) {
            printf("  FAIL  the viewpoints left too few rooms marked visible to test the traversal\n");
            g_bad++;
        }
        if (loaded == 0) return 1;
    }
    return g_bad ? 1 : 0;
}

/* bg.c's native diagnostics write to the C runtime's stderr through a plain
 * pointer declaration */
#undef stderr
void *stderr;
__attribute__((constructor)) static void set_stderr(void) { stderr = (void *) __acrt_iob_func(2); }
