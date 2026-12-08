#ifndef _BG_H_
#define _BG_H_
#include <ultra64.h>
#include <bondgame.h>
#include <bondtypes.h>
#include <bondconstants.h>

char *bgDebPrintROOMID(s32 roomId);

struct levelentry
{
    s32 levelID;
    void *bg_seg_filename;
    void *bg_stan_filename;
    f32 levelscale;
    f32 visibility;
    f32 unknownfloat;
};
// cannon definition
#define MAXPORTALSPERROOM 20

// cannonical name
#define PORTMAX 200

#ifdef _WIN64
#define BG_SEG_TO_PTR(base, off) ((void *) ((uintptr_t) (base) + ((u32) (uintptr_t) (off) & 0x00ffffff)))
#else
#define BG_SEG_TO_PTR(base, off) ((void *) (((u32) (base)) + (((u32) (off)) + 0xF1000000)))
#endif

typedef struct RoomVtxBatchBounds {
    s16 gdlindex;    // 0x00
    s16 pad02;       // 0x02

    union {
        struct {
            s32 xmin; // 0x04
            s32 ymin; // 0x08
            s32 zmin; // 0x0c
            s32 xmax; // 0x10
            s32 ymax; // 0x14
            s32 zmax; // 0x18
        };

        struct {
            s32 min[3]; // 0x04
            s32 max[3]; // 0x10
        };
    };
} RoomVtxBatchBounds; // size = 0x1c

typedef struct BoundVec { 
    s32 x, y, z; 
} BoundVec;

typedef struct s_room_info {
    // is room being rendered? boolean
    u8 room_rendered;                       // 0x00

    // is the room a neighbor to a room being rendered? boolean
    u8 room_neighbor_to_rendered;           // 0x01

    /**
     * Acts like a small room age counter.
     * 0 = unloaded
     * 1 = loaded/used recently
     * 2-3 = loaded but aging towards unload
     * 4 = unload on tick
     */
    u8 model_bin_loaded;                    // 0x02

    /**
     * Counts how often this room has been reached during the current portal
     * visibility traversal.
     */
    u8 portal_visit_count;                  // 0x03

    Vtx *vertices;                          // 0x04
    void *ptr_expanded_mapping_info;        // 0x08
    void *ptr_secondary_expanded_mapping_info; // 0x0c

    s32 csize_point_index_binary;           // 0x10
    s32 csize_primary_DL_binary;            // 0x14
    s32 csize_secondary_DL_binary;          // 0x18

    s32 usize_point_index_binary;           // 0x1c
    s32 usize_primary_DL_binary;            // 0x20
    s32 usize_secondary_DL_binary;          // 0x24

    s32 cur_room_totalsize;                 // 0x28
    RoomVtxBatchBounds *vtx_batch_bounds;   // 0x2c

    s16 num_vtx_batch_bounds;               // 0x30
    s16 field_32;                           // 0x32

    u8 room_loaded_mask;                    // 0x34
    u8 field_35;                            // 0x35
    s16 field_36;                           // 0x36

    coord3d minbounds;                      // 0x38
    coord3d maxbounds;                      // 0x44
} s_room_info; 

typedef struct s_bound_info
{
    #if defined(VERSION_EU)
    //eu is 0x18 total len
    u8 roomid;
    u8 pad1;
    // could be draw order?
    s16 unk1;
    u8 next;
    u8 pad2[3];
    struct bbox2d bbox;

    #else
    //us is 0x1C total len
    s32 roomid;
    // could be draw order?
    s32 unk1;
    struct bbox2d bbox;
    void* next;
    #endif


} s_bound_info;

typedef struct bg_portal_entry
{
    u8 numPoints;
    u8 padding[3];
    coord3d point;
} bg_portal_entry;

typedef struct bg_portal_data_entry
{
    bg_portal_entry *offset_portal;
    u8 connectedRoom1;
    u8 connectedRoom2;
    u8 controlbytes1;
    u8 controlbytes2;
} bg_portal_data_entry;

typedef struct bg_room_data
{
    void* pPointTableBin;
    void* pPriMappingBin;
    void* pSecMappingBin;
    coord3d pos;
} bg_room_data;

typedef struct s_specialportal
{
    u8 levelid;
#ifdef __sgi
    u8 portallist[];
#else
    /* Sightline native: a flexible array member cannot be initialised inside
     * an array of structs under a conforming compiler; IDO allowed it. The
     * longest initialiser in bg.c holds 15 entries (0xFF-terminated), so a
     * fixed bound is data-identical for every reader that walks to 0xFF. */
    u8 portallist[15];
#endif
} s_specialportal;

typedef struct unk_portalstruct
{
    s32 unk0;
    s32 unk4;
    s32 unk8;
    s32 unkC;
    s32 unk10;
} unk_portalstruct;

typedef struct PortalCache {
    s32 count;
    bbox2d bbox;
} PortalCache;

typedef struct bg_queued_portal_entry {

    #if defined(VERSION_EU)
    u8 arg0;           // 0x00
    u8 roomnum;        // 0x01
    s16 portalnum;     // 0x02
    f32 sp4[4];        // 0x04
    #else
    s32 arg0;          // 0x00
    s32 roomnum;       // 0x04
    s32 portalnum;     // 0x08
    s32 arg3;          // 0x0c
    f32 sp10[4];       // 0x10
    #endif
} bg_queued_portal_entry;

extern bg_portal_data_entry *g_BgPortals;
extern struct unk_portalstruct table_for_portals[PORTMAX];
extern s32 g_MaxNumRooms;
extern f32 room_data_float2;

extern bg_room_data * ptr_bgdata_room_fileposition_list;
extern s_room_info g_BgRoomInfo[];
extern Gfx *ptrDynamic_CC_RM_LUT[];
extern Gfx DL_LUT_PRIMARY_ADDFOG[];


void bgInit(void);

// sub_GAME_7F033B38 requres arg be s32
bool bgRoomsSharePortal(s32 roomA, s32 roomB);

//f32 sub_GAME_7F0B4F9C(s32 room); // u8 not s32 for sub_GAME_7F0B2FE0
s32 bgCopyVisibleRoomsToList(s32 *rooms, s32 max);
u32 bgDecompress(u8* source, u8 *target);
bool bgTestBulletHitBackground(coord3d *from, coord3d *to, s32 roomnum, struct HitThing *hit);
void delete_room_data(s32 roomID);
void load_bg_file(LEVEL_INDEX stagenum);

s32 bgDebugRemoved7F0B9DE4(s32 arg0, s32 arg1, s32 arg2);
void bgRemoved7F0B9DF4(s32 arg0);
s8 bgSwapConnectedRooms(s32 index);
s32 bgGetDataPortalsControlBytes1Bit1(s32 index);
void bgToggleDataPortalsContrlBytes1Bit1(s32 index, s32 toggle);
s32 bgGetDataPortalsControlBytes1Bit2(s32 arg0);
void bgClearDataPortalsControlBytes1Low2Bits(s32 index);
void bgSetDataPortalsControlBytes1Bit2(s32 index);
void sub_GAME_7F0B9A7C(s32 portalnum);
void sub_GAME_7F0B9A2C(s32 portalnum);
void bgRoomVisibilityRelated(void);
Gfx* bgLevelRender(Gfx *arg0);
Gfx *bgScissorCurrentPlayerView(Gfx *arg0, s32 left, s32 top, s32 width, s32 height);
Gfx* bgScissorCurrentPlayerViewDefault(Gfx* arg0);
Gfx* bgScissorCurrentPlayerViewF(Gfx* arg0, f32 arg1, f32 arg2, f32 arg3, f32 arg4);
f32 get_room_data_float1(void);
u8 getROOMID_isRendered(int roomID);
s32 bgGet2dBboxByRoomId(s32 room_id, struct bbox2d *result);
f32 bgGetLevelVisibilityScale(void);
void bgRectOutersect(struct bbox2d *a, struct bbox2d *b);
f32 get_room_data_float2(void);
s32 bgGetPortalBetweenRooms(s32 arg0, s32 arg1, struct coord3d *arg2, struct coord3d *arg3);
void sub_GAME_7F0B96CC(s32 portalnum, f32 *out);
void bgApplyDynamicCCRMLUT(Gfx *arg0, Gfx *arg1, enum CCRMLUT arg2);
void sub_GAME_7F0BA2D4(coord3d *, coord3d *, s32 *, s32 *, s32);
void bgFindRoomsAlongSegment(coord3d *pos1, coord3d *pos2, u8 *initialRooms, u8 *outRoomSet, s32 *outRoomNums, s32 *outRoomNumsCount, s32 outRoomNumsMax);
s32 sub_GAME_7F0B9E04(coord3d *arg0, coord3d *arg1);
void bgRoomCalcBB(s32 room);

#ifndef __sgi
/* #45 (bg.c): the 4:3-view tests for the scripting and spawn rules, kept
 * apart from the widened draw set. */
u8  sl_roomIsOnScreen43(s32 roomID);
s32 sl_clampBoxToView43(struct bbox2d *box);

/* BACKGROUND-STATE JOURNAL (bg.c bgDetermineVisibleRooms). The seven words
 * that decide whether room geometry is submitted, sampled once per frame,
 * with the differences between consecutive samples recorded.
 *
 * WHAT AN ENTRY IS, AND WHAT IT IS NOT. The sampler compares this frame's
 * sample against the previous one, so it records only values that DIFFERED
 * BETWEEN TWO CONSECUTIVE SAMPLES. A word that changes and changes back
 * inside one frame leaves no entry, and a legitimate transition not listed
 * below would leave one. Entries are candidates to investigate; neither an
 * entry nor an empty journal settles whether a write was stray.
 *
 * The storage is a true ring: the newest SL_BGW_RING changes are retained,
 * older ones are overwritten, and sl_bgw_overwritten() counts the discarded
 * ones exactly. sl_bgw_chrono() reads the retained ones in chronological
 * order, oldest first, and sl_bgw_last holds the current value of every word.
 *
 * The push and the readout live in this header rather than in bg.c so that an
 * offline test compiles the same bytes the game runs, which is the only way a
 * test of ring wrap-around cannot drift from the shipped logic. Read by the
 * bug-mark dump; nothing else consumes it. The order of the names is the
 * order of the samples. */
#define SL_BGW_N     7
#define SL_BGW_RING 16   /* power of two: the slot index masks with RING-1 */

struct sl_bgw_change {
    s32 epoch;   /* level-load generation; a load changes words 1 and 2 */
    s32 frame;
    s32 word;    /* index into sl_bgw_names */
    s32 was;
    s32 now;
};

extern const char *const sl_bgw_names[SL_BGW_N];
extern struct sl_bgw_change sl_bgw_ring[SL_BGW_RING];
extern s32 sl_bgw_last[SL_BGW_N];
extern s32 sl_bgw_total;   /* changes seen, including those overwritten */
extern s32 sl_bgw_epoch, sl_bgw_primed;

/* How many of the changes seen are still in the ring. */
static s32 sl_bgw_retained(void)
{
    return (sl_bgw_total < SL_BGW_RING) ? sl_bgw_total : SL_BGW_RING;
}

/* How many were pushed out of it, exactly. */
static s32 sl_bgw_overwritten(void)
{
    return sl_bgw_total - sl_bgw_retained();
}

/* The kth retained change in chronological order; k 0 is the oldest retained.
 * The oldest retained change occupies slot sl_bgw_total & (RING-1) once the
 * ring has wrapped, and slot 0 before it has. */
static struct sl_bgw_change *sl_bgw_chrono(s32 k)
{
    s32 base = sl_bgw_total - sl_bgw_retained();
    return &sl_bgw_ring[(base + k) & (SL_BGW_RING - 1)];
}

/* One per-frame sample of the seven words. Primes on the first call, treats a
 * changed room count as a level load and bumps the epoch, then appends one
 * entry per word that differs from the previous sample. Allocation-free: the
 * cost is seven compares per frame plus a five-word store per change.
 *
 * sl_bgw_total is exact up to 2^31 changes. Reaching that needs all seven
 * words to differ on every frame for over fifty days of continuous play; past
 * it the counter wraps negative and the retained/overwritten split is wrong. */
static void sl_bgw_observe(const s32 *now, s32 frame)
{
    struct sl_bgw_change *e;
    s32 w;

    if (!sl_bgw_primed)
    {
        sl_bgw_primed = 1;
        for (w = 0; w < SL_BGW_N; w++) sl_bgw_last[w] = now[w];
        return;
    }

    if (now[1] != sl_bgw_last[1]) sl_bgw_epoch++;   /* a level load */

    for (w = 0; w < SL_BGW_N; w++)
    {
        if (now[w] == sl_bgw_last[w]) continue;

        e = &sl_bgw_ring[sl_bgw_total & (SL_BGW_RING - 1)];
        e->epoch = sl_bgw_epoch;
        e->frame = frame;
        e->word  = w;
        e->was   = sl_bgw_last[w];
        e->now   = now[w];
        sl_bgw_total++;

        sl_bgw_last[w] = now[w];
    }
}

/* ROOM PASS (bg.c sub_GAME_7F0B3C8C). Three groups, deliberately separate.
 *
 *  - sl_rp_entered, rooms, bmin, bmax, iters, iters2, words: what the walk
 *    did. iters and iters2 count the room matches of the forward and the
 *    reverse loop.
 *  - sl_rp_worldpass, bgdebug, objdebug: one snapshot of the three gates,
 *    taken ONCE at walk entry. It is not what any individual branch read.
 *  - sl_rp_open_*, sl_rp_try_*: the OUTCOME of each gate at the branch that
 *    reads it, counted at the branch itself - open counts the evaluations
 *    that were true, try the evaluations reached. Equal counts mean every
 *    evaluation in the frame returned true; an open count below the try count
 *    locates a gate that was closed for part of the walk. */
extern s32 sl_rp_entered, sl_rp_rooms, sl_rp_bmin, sl_rp_bmax;
extern s32 sl_rp_iters, sl_rp_iters2, sl_rp_words;
extern s32 sl_rp_worldpass, sl_rp_bgdebug, sl_rp_objdebug;
extern s32 sl_rp_open_obj, sl_rp_open_bg, sl_rp_open_world;
extern s32 sl_rp_try_obj, sl_rp_try_bg, sl_rp_try_world;
#endif

#endif
