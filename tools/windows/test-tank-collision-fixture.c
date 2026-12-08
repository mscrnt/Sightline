/*
 * Fixture for test-tank-collision.c, built with the game's headers and
 * flags so TankRecord, PropRecord, Model and the player record have the
 * layouts the game's objects were compiled with.
 *
 * TankRecord.collision (offset 0x80 in the setup file) is the edge count of
 * a collision_data that begins at that word: the tank render
 * (propobj.c, the PROPDEF_TANK arm) calls
 *     sub_GAME_7F03F540(bbox, mtx, &tank->rect, (collision_data *) &tank->collision)
 * and bondviewCalcUpdatePlayerCollision reads it back as
 * chrpropTestPointInPolygon's edge count. This fixture runs that writer on a
 * tank record placed high in the address space, then runs the game's
 * bondviewCalcUpdatePlayerCollision up to the entry decision
 * (g_BondCanEnterTank) and its early return.
 */
#include <ultra64.h>
#include <bondtypes.h>
#include <bondconstants.h>
#include "bondview.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

void sub_GAME_7F03F540(struct ModelRoData_BoundingBoxRecord *bbox, Mtxf *arg1, struct rect4f *arg2, struct collision_data *arg3);
void bondviewCalcUpdatePlayerCollision(struct coord3d *offset, s32 allow_scoot);

extern struct player *g_CurrentPlayer;
extern struct PropRecord *g_WorldTankProp;
extern struct PropRecord *g_PlayerTankProp;
extern s32 g_PlayerIsInTank;
extern s32 g_BondCanEnterTank;
extern f32 g_PlayerTankYOffset;
extern f32 g_GlobalTimerDelta;

#define TANK_X  1000.0f
#define TANK_Z  2000.0f
#define AMMO_SENTINEL 0x1E
#define FIRING_SENTINEL 0x5A5A

struct fx_arena {
    TankRecord tank;
    struct PropRecord prop;
    Model model;
    ModelFileHeader header;
    ModelNode nodes[8];
    ModelNode *switches[8];
    f32 arr5[8];
    f32 arr6[8];
    rect4f whole;
    struct ModelRoData_BoundingBoxRecord bbox;
    Mtxf mtx;
    struct player player;
};

static struct fx_arena *A;
static int fx_fail;

static void ck(int ok, const char *what, long long got, long long want)
{
    printf("  %s  %s", ok ? "ok  " : "FAIL", what);
    if (!ok) printf(" (got %lld, want %lld)", got, want);
    printf("\n");
    if (!ok) fx_fail++;
}
#define CKEQ(what, a, b) ck((long long) (a) == (long long) (b), what, (long long) (a), (long long) (b))

/* the whole tank's polygon (propobj.c's sub_GAME_7F04F244 for an object
 * prop): a square well around the tank, so the first test passes */
void sub_GAME_7F04F244(PropRecord *prop, rect4f **polygon, s32 *edges, f32 *top, f32 *bottom)
{
    (void) prop;
    *polygon = &A->whole;
    *edges = 4;
    *top = 1000.0f;
    *bottom = -1000.0f;
}
s32 chrobjTestPointPolygonCollision(struct coord3d *point, f32 radius, struct rect4f *polygon, s32 edges)
{
    (void) point; (void) radius; (void) polygon; (void) edges;
    return 0;
}

static void fx_set_whole(void)
{
    /* clockwise in (x,z), as the game's polygons are */
    A->whole.points[0].x = TANK_X - 400; A->whole.points[0].y = TANK_Z - 400;
    A->whole.points[1].x = TANK_X - 400; A->whole.points[1].y = TANK_Z + 400;
    A->whole.points[2].x = TANK_X + 400; A->whole.points[2].y = TANK_Z + 400;
    A->whole.points[3].x = TANK_X + 400; A->whole.points[3].y = TANK_Z - 400;
}

/* rotation about y by ry, then about x by rx, then translation to the tank */
static void fx_matrix(f32 ry, f32 rx)
{
    f32 cy = cosf(ry), sy = sinf(ry), cx = cosf(rx), sx = sinf(rx);
    memset(&A->mtx, 0, sizeof A->mtx);
    /* row-vector convention: m[row][col], translation in m[3] */
    A->mtx.m[0][0] = cy;       A->mtx.m[0][1] = 0;   A->mtx.m[0][2] = -sy;
    A->mtx.m[1][0] = sy * sx;  A->mtx.m[1][1] = cx;  A->mtx.m[1][2] = cy * sx;
    A->mtx.m[2][0] = sy * cx;  A->mtx.m[2][1] = -sx; A->mtx.m[2][2] = cy * cx;
    A->mtx.m[3][0] = TANK_X;   A->mtx.m[3][1] = 0;   A->mtx.m[3][2] = TANK_Z;
    A->mtx.m[3][3] = 1.0f;
}

static void fx_setup(void *base)
{
    int i;
    A = (struct fx_arena *) base;
    memset(A, 0, sizeof *A);
    A->tank.type = PROPDEF_TANK;
    A->tank.unkD8 = AMMO_SENTINEL;
    A->tank.is_firing_tank = FIRING_SENTINEL;
    A->tank.model = &A->model;
    A->model.obj = &A->header;
    A->model.scale = 1.0f;
    A->header.Switches = A->switches;
    for (i = 0; i < 8; i++) A->switches[i] = &A->nodes[i];
    A->nodes[5].Data = (union ModelRoData *) A->arr5;
    A->nodes[6].Data = (union ModelRoData *) A->arr6;
    A->arr5[3] = 0.0f; A->arr5[4] = 100.0f;     /* temp_f2 = 100 */
    A->arr6[3] = 0.0f; A->arr6[4] = 50.0f;      /* +50 on entry */
    A->prop.type = PROP_TYPE_OBJ;
    A->prop.obj = (ObjectRecord *) &A->tank;
    A->bbox.Bounds.xmin = -60.0f; A->bbox.Bounds.xmax = 60.0f;
    A->bbox.Bounds.ymin = 0.0f;   A->bbox.Bounds.ymax = 80.0f;
    A->bbox.Bounds.zmin = -40.0f; A->bbox.Bounds.zmax = 40.0f;
    fx_set_whole();
    g_CurrentPlayer = &A->player;
    g_WorldTankProp = &A->prop;
    g_PlayerTankProp = NULL;
    g_PlayerIsInTank = 0;
    g_BondCanEnterTank = 0;
    g_PlayerTankYOffset = 0.0f;
    g_GlobalTimerDelta = 1.0f;
}

/* rect and the eight words after it (unkA4..unkC0) hold up to 8 hull points */
#define FX_SENTINEL 0x7FC0DEADu
static int fx_emitted;

/* the tank render's call, propobj.c; fx_emitted = the points the writer
 * stored, counted from the sentinel, independently of the field */
static void fx_render_writer(void)
{
    TankRecord *tank_render = &A->tank;
    u32 *w = (u32 *) &tank_render->rect;
    int i;
    for (i = 0; i < 16; i++) w[i] = FX_SENTINEL;
    sub_GAME_7F03F540(&A->bbox, &A->mtx, &tank_render->rect, (struct collision_data *) (&tank_render->collision));
    for (fx_emitted = 0; fx_emitted < 8; fx_emitted++)
        if (w[fx_emitted * 2] == FX_SENTINEL && w[fx_emitted * 2 + 1] == FX_SENTINEL) break;
    printf("  the writer stored %d hull points\n", fx_emitted);
}

static void fx_enter(f32 px, f32 pz)
{
    struct coord3d offset = { { 0.0f, 0.0f, 0.0f } };
    A->player.field_488.collision_position.f[0] = px;
    A->player.field_488.collision_position.f[1] = 0.0f;
    A->player.field_488.collision_position.f[2] = pz;
    bondviewCalcUpdatePlayerCollision(&offset, 1);
}

static void fx_after(const char *label, int want_enter, int want_edges)
{
    char what[160];
    snprintf(what, sizeof what, "%s: the field holds the edge count %d", label, want_edges);
    CKEQ(what, (s32) A->tank.collision, want_edges);
    snprintf(what, sizeof what, "%s: g_BondCanEnterTank", label);
    CKEQ(what, g_BondCanEnterTank, want_enter);
    snprintf(what, sizeof what, "%s: the tank became the player's tank", label);
    CKEQ(what, g_PlayerTankProp == &A->prop, 1);
    snprintf(what, sizeof what, "%s: the rising Y offset returned early (20)", label);
    CKEQ(what, (long long) g_PlayerTankYOffset, 20);
    snprintf(what, sizeof what, "%s: ammo and firing words untouched", label);
    CKEQ(what, A->tank.unkD8 == AMMO_SENTINEL && A->tank.is_firing_tank == FIRING_SENTINEL, 1);
}

int fx_run(const char *scenario, void *base)
{
    fx_fail = 0;
    fx_setup(base);
    printf("  tank record at %p, prop at %p, player at %p\n",
           (void *) &A->tank, (void *) &A->prop, (void *) &A->player);
    printf("  layout: sizeof(collision) %u, rect - collision %u, rect at 0x%x\n",
           (unsigned) sizeof(A->tank.collision),
           (unsigned) (__builtin_offsetof(TankRecord, rect) - __builtin_offsetof(TankRecord, collision)),
           (unsigned) __builtin_offsetof(TankRecord, rect));

    if (strcmp(scenario, "layout") == 0) {
        CKEQ("the field is 4 bytes (an s32 edge count)", sizeof(A->tank.collision), 4);
        CKEQ("rect follows the field by 4 bytes (collision_data.polygon)",
             __builtin_offsetof(TankRecord, rect) - __builtin_offsetof(TankRecord, collision),
             __builtin_offsetof(collision_data, polygon));
        return fx_fail;
    }
    if (strcmp(scenario, "inside") == 0) {
        fx_matrix(0.0f, 0.0f);
        fx_render_writer();
        fx_enter(TANK_X + 50.0f, TANK_Z + 30.0f);
        fx_after("inside", 1, 4);
    } else if (strcmp(scenario, "outside") == 0) {
        fx_matrix(0.0f, 0.0f);
        fx_render_writer();
        fx_enter(TANK_X + 70.0f, TANK_Z);
        fx_after("outside", 0, 4);
    } else if (strcmp(scenario, "rotated") == 0) {
        /* 90 degrees: the entry box turns to 80 x 120; (x+50) is now out,
         * (z+50) is in */
        fx_matrix(1.5707964f, 0.0f);
        fx_render_writer();
        fx_enter(TANK_X + 10.0f, TANK_Z + 50.0f);
        fx_after("rotated in", 1, 4);
        g_BondCanEnterTank = 0; g_PlayerTankYOffset = 0.0f; g_PlayerTankProp = NULL;
        fx_enter(TANK_X + 50.0f, TANK_Z + 10.0f);
        fx_after("rotated out", 0, 4);
    } else if (strcmp(scenario, "tilted") == 0) {
        /* a pitched box projects to more than four points: the writer
         * stores them past rect's four, into the words after it, as on the
         * cartridge, and the field must count all of them */
        fx_matrix(0.5235988f, 0.6f);
        fx_render_writer();
        CKEQ("tilted: the writer stored more than rect's four points", fx_emitted > 4, 1);
        fx_enter(TANK_X, TANK_Z);
        fx_after("tilted", 1, fx_emitted);
    } else if (strcmp(scenario, "unset") == 0) {
        /* before the tank is first drawn the field is the file's zero: a
         * point inside the rect still does not enter */
        A->tank.rect = A->whole;
        fx_enter(TANK_X, TANK_Z);
        fx_after("unset", 0, 0);
    } else {
        printf("  unknown scenario %s\n", scenario);
        return 99;
    }
    return fx_fail;
}
