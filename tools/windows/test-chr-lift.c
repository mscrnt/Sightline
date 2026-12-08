/*
 * test-chr-lift.c - THE STUCK ITEM'S LIFT and its TURN (src/sl_chr_asset.h),
 * run against the prop seam compiled as the game compiles it
 * (src/native/sl_chr_asset.c), the ray cast and the turn cut from
 * src/gfx/sl_gfx_charskin.c and the renderer's lift, lit-normal matrix and
 * vertex transform cut from src/gfx/sl_gfx_dl.c. See test-chr-fade.ps1
 * -Test lift.
 *
 * The scene: a parent prop (a gas tank's model file, PgastankZ) whose
 * ORIGINAL surface is an octagonal prism of apothem 100 about its y axis,
 * and an item for it whose octagon has apothem A = 102.26 and is turned
 * 10.5 degrees - the two numbers r262 measured on Facility's tank at a stuck
 * mine. Thrown mines (PchrremotemineZ, type 8) are stuck to ORIGINAL facets
 * the way sub_GAME_7F0439B8 and objEmbed leave them: the model's y axis
 * along the facet normal, the model point (0, ymin, 0) on the facet, the
 * matrix the parent's times a fixed embedment. Two facets (+x and +z) and two
 * twists about the normal are used, so the contacts differ in orientation.
 *
 * Each frame walks the parent and then its children through the seam, as
 * the object render does (propobj.c: the parent's seam, subdraw, the
 * children), reads the words the seam wrote, feeds the lift's words to the
 * renderer's own lift_word, and loads the mine's contact vertex and the rim
 * of its base (eight points at radius 8 in the plane y = ymin) through the
 * renderer's own vtx_transform under the mine's matrix. The drawn points are
 * measured against the item's face ANALYTICALLY (its plane n . p = A in the
 * parent's model space), not by the ray cast under test: contact and rim
 * must lie in the face where the turn applies, and the drawn mine's x axis
 * must be the original one turned by the shortest arc from the facet normal
 * to the face normal (computed here, independently) - the child's twist
 * kept.
 *
 * Everything the seam reads from the game is a minimal synthetic model built
 * here; the provider and the prop fit are answered here (the item rides the
 * parent's model space one to one). No game data.
 */
#include <ultra64.h>
#include <bondgame.h>
#include "chr.h"
#include "chrobjdata.h"
#include "../sl_chr_asset.h"
#include "gfx/sl_gfx_worldasset.h"

extern int   printf(const char *, ...);
extern void *memset(void *, int, unsigned);
extern void *memcpy(void *, const void *, unsigned);
extern int   strcmp(const char *, const char *);
extern void  sl_test_bind_stderr(void);    /* the runner's stderr-rt.c */
/* the decomp's headers (include/ultra64.h, PR/gu.h) declare sqrtf but no fabs
 * and no sqrt; an undeclared sqrt would return int */
extern double sqrt(double);
static double absd(double x) { return x < 0.0 ? -x : x; }
static unsigned fw(float f) { unsigned u; memcpy(&u, &f, sizeof u); return u; }   /* a float's word */

/* ---- the seam's entry points and the renderer's (dl_cut.c) ------------- */
void sl_chr_prop_begin(PropRecord *prop, ModelRenderData *mr);
void sl_chr_prop_end(ModelRenderData *mr);
void dl_lift_reset(void);
void dl_lift_word(unsigned k, unsigned bits);
int  dl_lift_on(void);
int  dl_lift_turned(void);
const float *dl_lift_normal_mtx(const float *m, float out[16]);
void dl_vertex(const float mv[16], const float proj[16], short x, short y, short z, float eye[3]);

/* ---- the scene ----------------------------------------------------------- */
#define ORIG_APOTHEM   100.0
#define ITEM_APOTHEM   102.26
#define ITEM_TURN_DEG  10.5
#define FAR_APOTHEM    150.0        /* an item past the mine's own size: no hit */
#define HALF_H         200.0
#define MINE_YMIN      (-1.0f)
#define RIM            8            /* the base's rim radius, mine model units */
#define PI_D           3.14159265358979323846

static int g_set = 1;               /* a world-asset set is active (XBLA)     */
static int g_no_item;               /* the set carries no gastank item        */
static int g_mine_item;             /* the set carries an item for the mine   */
static int g_destroyed;             /* the parent is drawn destroyed          */
static const struct sl_wa_asset *g_item;
static unsigned g_frame = 100;      /* the renderer's submitted-frame count   */
static unsigned g_passes = SL_CHR_PASS_SOLID;   /* the item's passes        */
static s32 g_free = 100000;         /* the display list's free commands       */
unsigned sl_gfx_dl_frame(void) { return g_frame; }
s32 dynGetFreeGfx(Gfx *g) { (void) g; return g_free; }

static struct sl_wa_vertex v_item[16], v_far[16], v_amb[6], v_two[6];
static unsigned i_item[48], i_far[48], i_bad[48], i_amb[6], i_two[6];
static struct sl_wa_asset a_item, a_far, a_bad, a_amb, a_two, a_mine;   /* a_mine: only its address is used */

int sl_wa_active(void) { return g_set; }
const char *sl_wa_set(void) { return g_set ? "xbla" : ""; }
const struct sl_wa_asset *sl_wa_lookup(unsigned asset_class, const char *path)
{
    if (!g_set || asset_class != SL_CHR_CLASS_PROP) return NULL;
    if (strcmp(path, "gastank") == 0) return g_no_item ? NULL : g_item;
    if (strcmp(path, "chrremotemine") == 0) return g_mine_item ? &a_mine : NULL;
    return NULL;
}
int sl_presentation_prop_fit(const char *world_set, const char *item) { (void) world_set; (void) item; return 0; }
int sl_presentation_prop_rigid(const char *world_set, const char *item) { (void) world_set; (void) item; return 0; }
int sl_prop_takes(int kind, int num_switches) { (void) kind; (void) num_switches; return 0; }
int sl_prop_keeps_gunfire(int kind) { (void) kind; return 0; }
int sl_prop_destroyed_keeps(int kind) { (void) kind; return 0; }
unsigned sl_prop_item_passes(const void *asset) { (void) asset; return g_passes; }
int sl_prop_item_moves(const void *asset) { (void) asset; return 0; }
/* the item rides the parent's model space one to one: matrix 0, scale 1 */
int sl_prop_derive(const void *asset, const struct sl_prop_box *game, struct sl_chr_map *out, char *why)
{
    (void) asset; (void) game; (void) why;
    memset(out, 0, sizeof *out);
    out->ok = 1;
    out->count = 1;
    out->mtx[0] = 0;
    out->mtx[1] = 0;
    out->scale = 1.0f;
    out->pivot_root = -1;
    return 1;
}

/* ---- the synthetic game -------------------------------------------------- */
#define N_SIB 16
struct ItemModelFileRecord PitemZ_entries[2];
static union ModelRoData par_group, par_dl, mine_group, mine_dl;
static ModelNode par_root, par_node, mine_root, mine_node;
static ModelFileHeader par_hdr, mine_hdr;
static Vertex par_v[2], mine_v[2];
static Model par_model, mine_model, mine2_model, sib_model[N_SIB];
static RenderPosView pos_par[1], pos_mine[1], pos_mine2[1], pos_sib[N_SIB][1];
static ObjectRecord par_obj, mine_obj, mine2_obj, sib_obj[N_SIB];
static PropRecord par_prop, mine_prop, mine2_prop, sib_prop[N_SIB];
static ModelRoData_BoundingBoxRecord mine_bbox;
static Gfx gdl[64];

s32 objGetDestroyedLevel(ObjectRecord *obj) { return (obj == &par_obj) ? g_destroyed : 0; }
ModelRoData_BoundingBoxRecord *chrobjGetBboxFromObjFile(ModelFileHeader *hdr)
{
    return (hdr == &mine_hdr) ? &mine_bbox : NULL;
}

static void one_group_model(ModelFileHeader *h, ModelNode *root, union ModelRoData *grp,
                            ModelNode *child, union ModelRoData *dl, Vertex *v, int ext)
{
    memset(root, 0, sizeof *root);
    memset(grp, 0, sizeof *grp);
    root->Opcode = MODELNODE_OPCODE_GROUP;
    root->Data = grp;
    memset(child, 0, sizeof *child);
    child->Opcode = MODELNODE_OPCODE_DL;
    child->Parent = root;
    root->Child = child;
    memset(dl, 0, sizeof *dl);
    dl->DisplayList.Vertices = v;
    dl->DisplayList.numVertices = 2;
    v[0].coord.AsArray[0] = (short) -ext; v[0].coord.AsArray[1] = (short) -ext; v[0].coord.AsArray[2] = (short) -ext;
    v[1].coord.AsArray[0] = (short) ext;  v[1].coord.AsArray[1] = (short) ext;  v[1].coord.AsArray[2] = (short) ext;
    child->Data = dl;
    memset(h, 0, sizeof *h);
    h->RootNode = root;
    h->numMatrices = 1;
}

static void one_mesh(struct sl_wa_asset *a, struct sl_wa_vertex *v, unsigned *ix, unsigned nv, unsigned ni)
{
    memset(a, 0, sizeof *a);
    a->asset_class = SL_CHR_CLASS_PROP;
    a->vertex_count = nv;
    a->index_count = ni;
    a->mesh_count = 1;
    a->meshes[0].first_index = 0;
    a->meshes[0].index_count = ni;
    a->vertices = v;
    a->indices = ix;
}

/* an octagonal prism about y, apothem `ap`, turned `turn` degrees: face k's
 * outward normal is at angle turn + 45 k from +x towards +z */
static void prism(struct sl_wa_asset *a, struct sl_wa_vertex *v, unsigned *ix, double ap, double turn)
{
    double r = ap / cos(PI_D / 8.0);
    int k;
    for (k = 0; k < 8; k++) {
        double ang = (turn + 22.5 + 45.0 * k) * PI_D / 180.0;   /* corners between faces */
        v[2 * k].x = v[2 * k + 1].x = (float) (r * cos(ang));
        v[2 * k].z = v[2 * k + 1].z = (float) (r * sin(ang));
        v[2 * k].y = (float) -HALF_H;
        v[2 * k + 1].y = (float) HALF_H;
    }
    for (k = 0; k < 8; k++) {
        unsigned a0 = 2u * (unsigned) k, a1 = a0 + 1u, b0 = (2u * (unsigned) k + 2u) % 16u, b1 = b0 + 1u;
        ix[6 * k + 0] = a0; ix[6 * k + 1] = b0; ix[6 * k + 2] = b1;
        ix[6 * k + 3] = a0; ix[6 * k + 4] = b1; ix[6 * k + 5] = a1;
    }
    one_mesh(a, v, ix, 16, 48);
}

/* a triangle in the plane through p with unit normal n, containing p well
 * inside: corners p + 60 (a t1 + b t2) for (a, b) = (-1,-1) (2,-1) (-1,2) */
static void tri_through(struct sl_wa_vertex *v, const double p[3], const double n[3])
{
    double t1[3], t2[3], l;
    static const double ab[3][2] = { { -1, -1 }, { 2, -1 }, { -1, 2 } };
    int i, k;
    t1[0] = -n[1]; t1[1] = n[0]; t1[2] = 0.0;          /* n has no large y here */
    if (absd(t1[0]) + absd(t1[1]) < 1e-6) { t1[0] = 0.0; t1[1] = -n[2]; t1[2] = n[1]; }
    l = sqrt(t1[0] * t1[0] + t1[1] * t1[1] + t1[2] * t1[2]);
    for (k = 0; k < 3; k++) t1[k] /= l;
    t2[0] = n[1] * t1[2] - n[2] * t1[1];
    t2[1] = n[2] * t1[0] - n[0] * t1[2];
    t2[2] = n[0] * t1[1] - n[1] * t1[0];
    for (i = 0; i < 3; i++) {
        v[i].x = (float) (p[0] + 60.0 * (ab[i][0] * t1[0] + ab[i][1] * t2[0]));
        v[i].y = (float) (p[1] + 60.0 * (ab[i][0] * t1[1] + ab[i][1] * t2[1]));
        v[i].z = (float) (p[2] + 60.0 * (ab[i][0] * t1[2] + ab[i][1] * t2[2]));
    }
}

/* row-vector 4x4: out = a * b */
static void mul4(const float *a, const float *b, float *out)
{
    float t[16];
    int r, c, k;
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++) {
            float s = 0.0f;
            for (k = 0; k < 4; k++) s += a[r * 4 + k] * b[k * 4 + c];
            t[r * 4 + c] = s;
        }
    memcpy(out, t, sizeof t);
}

/* The parent's matrix, model -> eye: scale 0.5, turned yaw about y and pitch
 * about x, moved by (tx, ty, tz). Its exact inverse is kept for measuring. */
static float g_P[16], g_Pinv_rot[9], g_Pt[3];
static void parent_frame(double yaw_deg, double pitch_deg, float tx, float ty, float tz)
{
    double ya = yaw_deg * PI_D / 180.0, pa = pitch_deg * PI_D / 180.0;
    double ry[9], rx[9], r[9];
    int i, j, k;
    /* row-vector rotations: rows are the images of the axes */
    ry[0] = cos(ya); ry[1] = 0; ry[2] = -sin(ya);
    ry[3] = 0;       ry[4] = 1; ry[5] = 0;
    ry[6] = sin(ya); ry[7] = 0; ry[8] = cos(ya);
    rx[0] = 1; rx[1] = 0;        rx[2] = 0;
    rx[3] = 0; rx[4] = cos(pa);  rx[5] = sin(pa);
    rx[6] = 0; rx[7] = -sin(pa); rx[8] = cos(pa);
    for (i = 0; i < 3; i++)
        for (j = 0; j < 3; j++) {
            double s = 0.0;
            for (k = 0; k < 3; k++) s += ry[i * 3 + k] * rx[k * 3 + j];
            r[i * 3 + j] = s;
        }
    memset(g_P, 0, sizeof g_P);
    for (i = 0; i < 3; i++)
        for (j = 0; j < 3; j++) {
            g_P[i * 4 + j] = (float) (0.5 * r[i * 3 + j]);
            g_Pinv_rot[j * 3 + i] = (float) r[i * 3 + j];    /* the transpose */
        }
    g_P[12] = tx; g_P[13] = ty; g_P[14] = tz; g_P[15] = 1.0f;
    g_Pt[0] = tx; g_Pt[1] = ty; g_Pt[2] = tz;
    memcpy(&pos_par[0], g_P, sizeof g_P);
}

/* eye -> the parent's model space */
static void to_model(const float e[3], double out[3])
{
    double d[3];
    int j, k;
    for (k = 0; k < 3; k++) d[k] = (double) e[k] - g_Pt[k];
    for (j = 0; j < 3; j++) {
        double s = 0.0;
        for (k = 0; k < 3; k++) s += d[k] * g_Pinv_rot[k * 3 + j];
        out[j] = s / 0.5;
    }
}

/* One stuck mine, as sub_GAME_7F0439B8 + objEmbed + sub_GAME_7F0442DC leave
 * it: on the ORIGINAL facet whose normal is at `phi` degrees (+x towards
 * +z), `along` model units across it, twisted `tw` degrees about the
 * normal. Its axes (model space) are kept for measuring. */
struct stuck { double phi, along, tw; double x[3], y[3], z[3], c[3]; };
static struct stuck g_st[2];
static void stick(int which, RenderPosView *pos, double phi, double along, double tw)
{
    struct stuck *m = &g_st[which];
    double ph = phi * PI_D / 180.0, t = tw * PI_D / 180.0, x0[3], z0[3];
    float cm[16], c[16];
    int k;
    m->phi = phi; m->along = along; m->tw = tw;
    m->y[0] = cos(ph); m->y[1] = 0.0; m->y[2] = sin(ph);          /* up: the facet normal */
    x0[0] = 0.0; x0[1] = 1.0; x0[2] = 0.0;
    z0[0] = m->y[2]; z0[1] = 0.0; z0[2] = -m->y[0];                /* x0 cross y */
    for (k = 0; k < 3; k++) {
        m->x[k] = cos(t) * x0[k] + sin(t) * z0[k];
        m->z[k] = -sin(t) * x0[k] + cos(t) * z0[k];
    }
    m->c[0] = ORIG_APOTHEM * m->y[0] - along * m->y[2];
    m->c[1] = 0.0;
    m->c[2] = ORIG_APOTHEM * m->y[2] + along * m->y[0];
    memset(cm, 0, sizeof cm);
    for (k = 0; k < 3; k++) {
        cm[k] = (float) m->x[k];
        cm[4 + k] = (float) m->y[k];
        cm[8 + k] = (float) m->z[k];
        cm[12 + k] = (float) (m->c[k] - MINE_YMIN * m->y[k]);
    }
    cm[15] = 1.0f;
    mul4(cm, g_P, c);
    memcpy(pos, c, sizeof c);
}

/* the item face the mine on original facet `phi` lands on: unit normal and
 * offset (n . p = ap), model space */
static void item_face(double phi, double n[3])
{
    double a = (phi + ITEM_TURN_DEG) * PI_D / 180.0;
    n[0] = cos(a); n[1] = 0.0; n[2] = sin(a);
}
static double plane_dist(const double p[3], double phi, double ap)
{
    double n[3];
    item_face(phi, n);
    return n[0] * p[0] + n[1] * p[1] + n[2] * p[2] - ap;
}

static void build(void)
{
    int i;
    double p[3], n[3];
    one_group_model(&par_hdr, &par_root, &par_group, &par_node, &par_dl, par_v, 100);
    one_group_model(&mine_hdr, &mine_root, &mine_group, &mine_node, &mine_dl, mine_v, 8);
    PitemZ_entries[0].header = &par_hdr;
    PitemZ_entries[0].filename = "PgastankZ";
    PitemZ_entries[1].header = &mine_hdr;
    PitemZ_entries[1].filename = "PchrremotemineZ";
    mine_bbox.Bounds.xmin = -8.6f; mine_bbox.Bounds.xmax = 8.6f;
    mine_bbox.Bounds.ymin = MINE_YMIN; mine_bbox.Bounds.ymax = 3.16f;
    mine_bbox.Bounds.zmin = -8.6f; mine_bbox.Bounds.zmax = 8.6f;

    prism(&a_item, v_item, i_item, ITEM_APOTHEM, ITEM_TURN_DEG);
    prism(&a_far, v_far, i_far, FAR_APOTHEM, ITEM_TURN_DEG);
    a_bad = a_item;
    memcpy(i_bad, i_item, sizeof i_bad);
    i_bad[40] = 99u;                     /* past the item's 16 vertices */
    a_bad.indices = i_bad;
    /* AMBIGUOUS: two faces through the same point on the +x ray, turned
     * +-20 degrees about z - equally near, normals 40 degrees apart */
    p[0] = ITEM_APOTHEM; p[1] = 0.0; p[2] = 0.0;
    n[0] = cos(20.0 * PI_D / 180.0); n[1] = sin(20.0 * PI_D / 180.0); n[2] = 0.0;
    tri_through(&v_amb[0], p, n);
    n[1] = -n[1];
    tri_through(&v_amb[3], p, n);
    for (i = 0; i < 6; i++) i_amb[i] = (unsigned) i;
    one_mesh(&a_amb, v_amb, i_amb, 6, 6);
    /* BOTH SIDES: two faces across the +x ray, 2 units in front of the
     * contact and 2 behind it */
    n[0] = 1.0; n[1] = 0.0; n[2] = 0.0;
    p[0] = ORIG_APOTHEM + 2.0;
    tri_through(&v_two[0], p, n);
    p[0] = ORIG_APOTHEM - 2.0;
    tri_through(&v_two[3], p, n);
    for (i = 0; i < 6; i++) i_two[i] = (unsigned) i;
    one_mesh(&a_two, v_two, i_two, 6, 6);
    g_item = &a_item;

    par_model.obj = &par_hdr;
    par_model.render_pos = pos_par;
    par_obj.model = &par_model;
    par_obj.type = SL_PROP_KIND_GAS;
    par_obj.obj = 0;
    par_prop.type = PROP_TYPE_OBJ;
    par_prop.obj = &par_obj;
    par_obj.prop = &par_prop;

    mine_model.obj = &mine_hdr;
    mine_model.render_pos = pos_mine;
    mine_model.attachedto = &par_model;
    mine_model.attachedto_objinst = &par_root;
    mine_obj.model = &mine_model;
    mine_obj.type = SL_PROP_KIND_COLLECTABLE;
    mine_obj.obj = 1;
    mine_obj.runtime_bitflags = RUNTIMEBITFLAG_EMBEDDED;
    mine_prop.type = PROP_TYPE_OBJ;
    mine_prop.obj = &mine_obj;
    mine_prop.parent = &par_prop;
    mine_obj.prop = &mine_prop;

    mine2_model = mine_model;
    mine2_model.render_pos = pos_mine2;
    mine2_obj = mine_obj;
    mine2_obj.model = &mine2_model;
    mine2_prop = mine_prop;
    mine2_prop.obj = &mine2_obj;
    mine2_obj.prop = &mine2_prop;
    mine_prop.prev = &mine2_prop;
    par_prop.child = &mine_prop;

    for (i = 0; i < N_SIB; i++) {
        sib_model[i] = par_model;
        sib_model[i].render_pos = pos_sib[i];
        sib_obj[i] = par_obj;
        sib_obj[i].model = &sib_model[i];
        sib_prop[i] = par_prop;
        sib_prop[i].obj = &sib_obj[i];
        sib_prop[i].child = NULL;
    }
}

static void render_data(ModelRenderData *mr, unsigned flags)
{
    memset(mr, 0, sizeof *mr);
    memset(gdl, 0, sizeof gdl);
    mr->flags = flags;
    mr->gdl = gdl;
    mr->zbufferenabled = 1;
    mr->PropType = 9;
    mr->fogcolour.word = 0x80808080u;
}

/* What one child's draw did: the lift words the seam wrote, the drawn
 * contact point's and rim's distances to the item face (model units), the
 * twist and the lit normal, and the renderer state after the seam's end. */
struct child_draw {
    int words, open, close, turn_words, other, replaced, turned;
    float lift[3];
    double gap;                      /* the contact, signed, to the face's plane */
    double rim_lo, rim_hi;           /* the base's rim, likewise */
    double twist_err;                /* degrees: drawn x axis vs the shortest-arc turn */
    double nrm_err;                  /* degrees: lit up-normal vs the face normal */
    int on_after;
    float after_shift;               /* a rim vertex drawn after the end, against no lift */
};

static const float g_proj[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, -1, 0, 0, -2, 0 };

static void feed(const Gfx *from, const Gfx *to, struct child_draw *d)
{
    const Gfx *g;
    for (g = from; g < to; g++) {
        unsigned w0 = (unsigned) g->words.w0, w1 = (unsigned) g->words.w1;
        /* the renderer's dispatch test (sl_gfx_dl.c, SL_AOV_DL_OP) */
        if ((w0 & SL_LIFT_DL_W0_MASK) == SL_LIFT_DL_W0 && (w0 & 0xffu) <= SL_LIFT_W_LAST) {
            unsigned k = w0 & 0xffu;
            d->words++;
            if (k >= 1u && k <= 3u) memcpy(&d->lift[k - 1u], &w1, sizeof w1);
            if (k >= 4u) d->turn_words++;
            if (k == 3u) d->open++;
            if (k == 0u) d->close++;
            dl_lift_word(k, w1);
        } else if (w0 == SL_CHR_DL_W0) {
            d->replaced++;
        } else if (w0 != 0u) {
            d->other++;
        }
    }
}

static const short rim_x[8] = { RIM, 6, 0, -6, -RIM, -6, 0, 6 };
static const short rim_z[8] = { 0, 6, RIM, 6, 0, -6, -RIM, -6 };

/* the angle between two directions, degrees, from the chord between their
 * unit vectors (2 asin(chord / 2), within 0.01% of the angle below 5
 * degrees; no inverse trigonometry is needed or linked) */
static double angle_deg(const double a[3], const double b[3])
{
    double la = sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    double lb = sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]), ch = 0.0, d;
    int k;
    if (!(la > 0.0) || !(lb > 0.0)) return 180.0;
    for (k = 0; k < 3; k++) { d = a[k] / la - b[k] / lb; ch += d * d; }
    return sqrt(ch) * 180.0 / PI_D;
}

/* the shortest-arc turn from unit u to unit n applied to v (column form) -
 * the test's own, independent of sl_prop_lift_turn */
static void arc_turn(const double u[3], const double n[3], const double v[3], double out[3])
{
    double k[3], s, c, kv[3], kd;
    int i;
    k[0] = u[1] * n[2] - u[2] * n[1];
    k[1] = u[2] * n[0] - u[0] * n[2];
    k[2] = u[0] * n[1] - u[1] * n[0];
    s = sqrt(k[0] * k[0] + k[1] * k[1] + k[2] * k[2]);
    c = u[0] * n[0] + u[1] * n[1] + u[2] * n[2];
    if (s < 1e-12) { for (i = 0; i < 3; i++) out[i] = v[i]; return; }
    for (i = 0; i < 3; i++) k[i] /= s;
    kv[0] = k[1] * v[2] - k[2] * v[1];
    kv[1] = k[2] * v[0] - k[0] * v[2];
    kv[2] = k[0] * v[1] - k[1] * v[0];
    kd = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
    for (i = 0; i < 3; i++) out[i] = v[i] * c + kv[i] * s + k[i] * kd * (1.0 - c);
}

/* One walk (`flags`: 1 opaque, 2 translucent, 3 a fading prop's one walk)
 * of the parent's object render: the parent's seam, its lists, its end;
 * then each child the same way. visit_parent 0 draws the children with no
 * parent seam before them - a walk the game cannot make, the stale case. */
static int g_parent_replaced;
static double g_ap = ITEM_APOTHEM;   /* the face offset the measurements use */
static void walk_in(unsigned flags, int visit_parent, int n_child, int sort, struct child_draw out[2])
{
    ModelRenderData mr;
    struct child_draw pd;
    Gfx *mark;
    int c, r;
    dl_lift_reset();
    render_data(&mr, flags);
    mr.unk18 = (u32) sort;
    memset(&pd, 0, sizeof pd);
    if (visit_parent) {
        sl_chr_prop_begin(&par_prop, &mr);
        sl_chr_prop_end(&mr);
    }
    feed(gdl, mr.gdl, &pd);
    g_parent_replaced = pd.replaced;
    for (c = 0; c < n_child; c++) {
        PropRecord *cp = (c == 0) ? &mine_prop : &mine2_prop;
        const float *cm = (const float *) ((c == 0) ? pos_mine : pos_mine2);
        const struct stuck *st = &g_st[c];
        float e[3], e0[3], e_raw[3], nm_buf[16];
        const float *nm;
        double pm[3], p0[3], dx[3], want_x[3], nf[3], eye_up[3], mup[3];
        int k;
        memset(&out[c], 0, sizeof out[c]);
        mark = mr.gdl;
        sl_chr_prop_begin(cp, &mr);
        feed(mark, mr.gdl, &out[c]);
        out[c].turned = dl_lift_turned();
        /* the child's lists: its contact vertex and its base's rim, loaded
         * under its matrix */
        dl_vertex(cm, g_proj, 0, (short) MINE_YMIN, 0, e0);
        to_model(e0, p0);
        out[c].gap = plane_dist(p0, st->phi, g_ap);
        out[c].rim_lo = 1e30; out[c].rim_hi = -1e30;
        for (r = 0; r < 8; r++) {
            double d;
            dl_vertex(cm, g_proj, rim_x[r], (short) MINE_YMIN, rim_z[r], e);
            to_model(e, pm);
            d = plane_dist(pm, st->phi, g_ap);
            if (d < out[c].rim_lo) out[c].rim_lo = d;
            if (d > out[c].rim_hi) out[c].rim_hi = d;
        }
        /* the twist: the drawn x axis against the shortest-arc turn of the
         * original one, facet normal onto face normal (model space) */
        dl_vertex(cm, g_proj, RIM, (short) MINE_YMIN, 0, e);
        to_model(e, pm);
        for (k = 0; k < 3; k++) dx[k] = pm[k] - p0[k];
        item_face(st->phi, nf);
        arc_turn(st->y, nf, st->x, want_x);
        out[c].twist_err = angle_deg(dx, want_x);
        /* the lit normal of the model's up axis, eye -> model */
        nm = dl_lift_normal_mtx(cm, nm_buf);
        for (k = 0; k < 3; k++) eye_up[k] = nm[4 + k];
        for (k = 0; k < 3; k++)
            mup[k] = eye_up[0] * g_Pinv_rot[0 * 3 + k] + eye_up[1] * g_Pinv_rot[1 * 3 + k]
                     + eye_up[2] * g_Pinv_rot[2 * 3 + k];
        out[c].nrm_err = angle_deg(mup, nf);
        mark = mr.gdl;
        sl_chr_prop_end(&mr);
        feed(mark, mr.gdl, &out[c]);
        out[c].on_after = dl_lift_on();
        /* the next draw's vertex: exactly the transform, nothing added */
        dl_vertex(cm, g_proj, RIM, (short) MINE_YMIN, RIM, e);
        for (k = 0; k < 3; k++)
            e_raw[k] = (float) RIM * cm[k] + MINE_YMIN * cm[4 + k] + (float) RIM * cm[8 + k] + cm[12 + k];
        out[c].after_shift = (float) (absd(e[0] - e_raw[0]) + absd(e[1] - e_raw[1]) + absd(e[2] - e_raw[2]));
    }
}

/* a new frame, its opaque walk */
static void walk(int n_child, int sort, struct child_draw out[2])
{
    g_frame++;
    walk_in(1u, 1, n_child, sort, out);
}

static int t_pass, t_fail;
static void ck(int ok, const char *what)
{
    if (ok) { t_pass++; return; }
    t_fail++;
    printf("FAIL %s\n", what);
}

#define FLUSH_TOL 0.01               /* model units: 0.005 eye units */
#define TWIST_TOL 0.05               /* degrees */

/* the game's own placement against the item face: the contact's distance */
static double game_gap(int which, double ap)
{
    return plane_dist(g_st[which].c, g_st[which].phi, ap);
}

/* a mine drawn turned onto the face: contact and rim in it, twist kept,
 * lit normal along the face's */
static int on_face(const struct child_draw *d)
{
    return d->open == 1 && d->close == 1 && d->turned && d->turn_words == 9 && d->words == 13
           && absd(d->gap) < FLUSH_TOL && absd(d->rim_lo) < FLUSH_TOL && absd(d->rim_hi) < FLUSH_TOL
           && d->twist_err < TWIST_TOL && d->nrm_err < TWIST_TOL;
}

static void show(const char *what, const struct child_draw *d)
{
    printf("  %s: words %d (turn %d), contact %+.5f, rim %+.4f .. %+.4f, twist %.4f deg, "
           "lit normal %.4f deg\n", what, d->words, d->turn_words, d->gap, d->rim_lo, d->rim_hi,
           d->twist_err, d->nrm_err);
}

int main(void)
{
    struct child_draw d[2];
    double want0, rim_game;
    int i;
    unsigned nan_bits = 0x7fc00000u, one = 0x3f800000u, zero = 0u, huge = 0x4f000000u;   /* NaN, 1, 0, 2^31 */
    unsigned two = 0x40000000u, neg1 = 0xbf800000u;

    sl_test_bind_stderr();
    build();
    printf("test-chr-lift: a thrown mine stuck to a prop drawn from an item\n");

    /* 1. one frame, two mines on two facets, twisted differently: each
     *    drawn with its base in the item's face */
    parent_frame(30.0, 20.0, 10.0f, -20.0f, -500.0f);
    stick(0, pos_mine, 0.0, 0.0, 0.0);           /* the +x facet */
    stick(1, pos_mine2, 90.0, 30.0, 35.0);       /* the +z facet, 30 across, twisted 35 */
    want0 = game_gap(0, ITEM_APOTHEM);
    rim_game = RIM * sin(ITEM_TURN_DEG * PI_D / 180.0);
    printf("  the game's contact against the item face: %.4f model units; a lift without a turn "
           "leaves the rim +-%.4f off it\n", want0, rim_game);
    walk(2, 0, d);
    show("frame 1, mine on +x", &d[0]);
    show("frame 1, mine on +z, twisted", &d[1]);
    ck(g_parent_replaced == 1, "the parent is drawn from the item");
    ck(d[0].other == 0 && on_face(&d[0]),
       "mine 1 (+x facet): one turned lift; contact and whole rim in the item's face; twist kept; lit normal turned");
    ck(on_face(&d[1]),
       "mine 2 (+z facet, twisted): its own turned lift; contact and whole rim in the face; twist kept");
    ck(absd(want0) > 0.5 && rim_game > 1.0, "the game's placement is off the face at contact and rim (the test can tell)");
    ck(d[0].on_after == 0 && d[1].on_after == 0 && d[0].after_shift < 1e-4f && d[1].after_shift < 1e-4f,
       "after each end the renderer draws the next vertex exactly where its matrix puts it, unturned");

    /* 2. the parent moved and turned, and the camera with it: a new frame */
    parent_frame(-75.0, -35.0, 300.0f, 40.0f, -900.0f);
    stick(0, pos_mine, 0.0, 0.0, 0.0);
    stick(1, pos_mine2, 90.0, 30.0, 35.0);
    walk(2, 0, d);
    show("frame 2 (parent turned and moved), +x", &d[0]);
    show("frame 2, +z", &d[1]);
    ck(on_face(&d[0]) && on_face(&d[1]), "a moved and turned parent: both mines still drawn in the face");

    /* 3. what must NOT lift: each leaves the game's placement */
    g_set = 0;
    walk(1, 0, d);
    ck(g_parent_replaced == 0 && d[0].words == 0 && absd(d[0].gap - want0) < 1e-3,
       "no world-asset set (ORIGINAL, COMMUNITY HD): no item, no lift, the game's placement");
    g_set = 1;
    g_no_item = 1;
    walk(1, 0, d);
    ck(g_parent_replaced == 0 && d[0].words == 0, "no item for the parent: no lift");
    g_no_item = 0;
    walk(1, 1, d);
    ck(d[0].words == 0, "a sorting walk emits nothing");
    g_destroyed = 1;
    walk(1, 0, d);
    ck(g_parent_replaced == 0 && d[0].words == 0,
       "a destroyed parent (the game's model) after a replaced frame: no lift from the old frame");
    g_destroyed = 0;
    g_item = &a_bad;
    walk(1, 0, d);
    ck(d[0].words == 0, "a malformed item (an index past its vertices): no lift");
    g_item = &a_far;
    g_ap = FAR_APOTHEM;
    walk(1, 0, d);
    ck(d[0].words == 0 && absd(d[0].gap - game_gap(0, FAR_APOTHEM)) < 1e-3,
       "an item surface past the mine's own size (no hit): no lift");
    g_ap = ITEM_APOTHEM;
    g_item = &a_two;
    walk(1, 0, d);
    ck(g_parent_replaced == 1 && d[0].words == 0,
       "faces as near on both sides of the contact (the side undecided): no lift");
    g_item = &a_amb;
    walk(1, 0, d);
    {   /* the contact lifted onto the shared point, no turn: the lift alone */
        double dgap;
        dgap = d[0].lift[0] * d[0].lift[0] + d[0].lift[1] * d[0].lift[1] + d[0].lift[2] * d[0].lift[2];
        ck(d[0].open == 1 && d[0].words == 4 && d[0].turn_words == 0 && !d[0].turned
           && absd(sqrt(dgap) - 0.5 * (ITEM_APOTHEM - ORIG_APOTHEM)) < 0.005,
           "equally near faces whose normals disagree (an edge): the lift without a turn");
    }
    g_item = &a_item;
    {   /* the ray cast itself: a map of two joints (a parted door, a vehicle)
         * refuses, and the same ray through one joint lands; the seam keeps
         * one derived map per model file, so this is asked of sl_prop_lift */
        struct sl_chr_map m2;
        float at[3], up[3], t = 1.0f, nrm[3];
        const float *cm = (const float *) pos_mine;
        int k;
        memset(&m2, 0, sizeof m2);
        m2.ok = 1; m2.count = 1; m2.scale = 1.0f; m2.pivot_root = -1;
        for (k = 0; k < 3; k++) {
            at[k] = MINE_YMIN * cm[4 + k] + cm[12 + k];
            up[k] = cm[4 + k] / 0.5f;
        }
        ck(sl_prop_lift(&a_item, &m2, (const float (*)[16]) pos_par, 1, at, up, 20.0f, &t, nrm) == 1
           && absd(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2] - 1.0) < 1e-5,
           "ray cast: one joint lands, with a unit face normal");
        m2.count = 2;
        ck(sl_prop_lift(&a_item, &m2, (const float (*)[16]) pos_par, 1, at, up, 20.0f, &t, nrm) == 0
           && t == 0.0f && nrm[0] == 0.0f && nrm[1] == 0.0f && nrm[2] == 0.0f,
           "ray cast: an item of two joints: no lift, no normal");
        m2.count = 1;
        ck(sl_prop_lift(&a_bad, &m2, (const float (*)[16]) pos_par, 1, at, up, 20.0f, &t, nrm) == 0,
           "ray cast: a malformed item: no lift");
        ck(sl_prop_lift(&a_amb, &m2, (const float (*)[16]) pos_par, 1, at, up, 20.0f, &t, nrm) == 2
           && t != 0.0f && nrm[0] == 0.0f && nrm[1] == 0.0f && nrm[2] == 0.0f,
           "ray cast: faces as near with normals apart: the lift, no normal (2)");
        ck(sl_prop_lift(&a_two, &m2, (const float (*)[16]) pos_par, 1, at, up, 20.0f, &t, nrm) == 0
           && t == 0.0f, "ray cast: faces as near on both sides: no lift");
    }
    g_mine_item = 1;
    walk(1, 0, d);
    ck(d[0].replaced == 1 && d[0].words == 0, "a mine drawn from its own item: no lift");
    g_mine_item = 0;
    mine_obj.type = SL_PROP_KIND_MONITOR;
    walk(1, 0, d);
    ck(d[0].words == 0, "an object the setup attached (a hanging monitor), not thrown: no lift");
    mine_obj.type = SL_PROP_KIND_COLLECTABLE;
    mine_obj.runtime_bitflags = 0;
    walk(1, 0, d);
    ck(d[0].words == 0, "a mine not embedded: no lift");
    mine_obj.runtime_bitflags = RUNTIMEBITFLAG_EMBEDDED;
    ((float *) pos_par)[15] = 0.5f;        /* not a float matrix: the RSP's fixed point */
    walk(1, 0, d);
    ck(d[0].words == 0, "a parent matrix already in fixed point: no lift");
    parent_frame(-75.0, -35.0, 300.0f, 40.0f, -900.0f);
    stick(0, pos_mine, 0.0, 0.0, 0.0);
    g_free = 13 + SL_LIFT_DL_RESERVE - 1;  /* one command short of a turned lift's room */
    walk(1, 0, d);
    ck(d[0].words == 0 && absd(d[0].gap - want0) < 1e-3,
       "a display list without room for the turned lift and the reserve: no lift, nothing written");
    g_item = &a_amb;
    walk(1, 0, d);
    ck(d[0].words == 4, "... while an unturned lift (four commands) still fits");
    g_item = &a_item;
    g_free = 100000;
    {   /* sixteen replaced siblings drawn between the parent and its child */
        ModelRenderData mr;
        struct child_draw c;
        Gfx *mark;
        g_frame++;
        dl_lift_reset();
        render_data(&mr, 1u);
        sl_chr_prop_begin(&par_prop, &mr);
        sl_chr_prop_end(&mr);
        for (i = 0; i < N_SIB; i++) {
            memcpy(&pos_sib[i][0], g_P, sizeof g_P);
            mr.gdl = gdl;
            sl_chr_prop_begin(&sib_prop[i], &mr);
            sl_chr_prop_end(&mr);
        }
        memset(&c, 0, sizeof c);
        mr.gdl = gdl;
        mark = mr.gdl;
        sl_chr_prop_begin(&mine_prop, &mr);
        sl_chr_prop_end(&mr);
        feed(mark, mr.gdl, &c);
        ck(c.words == 0, "a parent pushed out by sixteen later replaced siblings: no lift (never a wrong one)");
    }
    walk(1, 0, d);
    ck(on_face(&d[0]), "and the next ordinary frame lifts and turns again");

    /* 3b. THE PARENT'S ELIGIBILITY: the current frame, and its item on screen */
    walk(1, 0, d);
    ck(d[0].open == 1, "eligibility: a replaced parent drawn this frame lifts its child");
    g_frame++;                                   /* the next frame: the parent culled */
    walk_in(1u, 0, 1, 0, d);
    ck(d[0].words == 0 && absd(d[0].gap - want0) < 1e-3,
       "eligibility: a parent replaced last frame and not drawn this frame lifts nothing (stale entry)");
    walk(1, 0, d);
    g_frame++;
    g_destroyed = 1;                             /* destroyed, and not drawn */
    walk_in(1u, 0, 1, 0, d);
    g_destroyed = 0;
    ck(d[0].words == 0, "eligibility: a parent destroyed and not drawn since its replaced frame lifts nothing");
    walk(1, 0, d);                               /* the opaque walk emits the item ... */
    ck(g_parent_replaced == 1 && d[0].open == 1, "eligibility: the opaque walk emits the item and lifts");
    walk_in(1u, 1, 0, 1, d);                     /* ... a sorting walk between ... */
    walk_in(2u, 1, 1, 0, d);                     /* ... the translucent walk of the SAME frame emits nothing */
    ck(g_parent_replaced == 0 && on_face(&d[0]),
       "eligibility: a walk that emits no item record, after this frame's walk that did, keeps the lift and turn");
    g_passes = SL_CHR_PASS_TRANSLUCENT;          /* an item of translucent draws only */
    g_frame++;
    walk_in(1u, 1, 1, 0, d);
    ck(g_parent_replaced == 0 && d[0].words == 0,
       "eligibility: a walk that emits no item record, with none emitted yet this frame, lifts nothing");
    walk_in(2u, 1, 1, 0, d);
    ck(g_parent_replaced == 1 && on_face(&d[0]),
       "eligibility: the walk that emits that item lifts and turns");
    g_passes = 0u;                               /* an item drawn in no walk */
    g_frame++;
    walk_in(1u, 1, 1, 0, d);
    walk_in(2u, 1, 1, 0, d);
    ck(d[0].words == 0, "eligibility: an item emitted in no walk of the frame lifts nothing");
    g_passes = SL_CHR_PASS_SOLID;
    g_frame++;
    walk_in(3u, 1, 1, 0, d);                     /* a fading prop: its one walk, flags 3 */
    ck(g_parent_replaced == 1 && on_face(&d[0]),
       "eligibility: a fading parent's single walk emits the item, lifts and turns");
    g_frame++;                                   /* a walk with children skipped */
    walk_in(1u, 1, 0, 0, d);
    ck(dl_lift_on() == 0, "a walk whose children are skipped leaves no lift open");

    /* 4. the turn on its own (sl_prop_lift_turn) */
    {
        float up[3] = { 0.0f, 1.0f, 0.0f }, n[3], r[9], o[3];
        double c10 = cos(10.0 * PI_D / 180.0), s10 = sin(10.0 * PI_D / 180.0);
        int k;
        n[0] = (float) s10; n[1] = (float) c10; n[2] = 0.0f;
        ck(sl_prop_lift_turn(up, n, r) == 1, "turn: 10 degrees is drawn");
        for (k = 0; k < 3; k++) o[k] = up[0] * r[k] + up[1] * r[3 + k] + up[2] * r[6 + k];
        ck(absd(o[0] - n[0]) + absd(o[1] - n[1]) + absd(o[2] - n[2]) < 1e-6, "turn: up * r is the normal");
        ck(r[8] > 0.99999f && absd(r[2]) + absd(r[5]) + absd(r[6]) + absd(r[7]) < 1e-6,
           "turn: nothing turns about the common perpendicular's own axis (z, the twist kept)");
        ck(sl_prop_lift_turn(up, up, r) == 0 && r[0] == 1.0f && r[4] == 1.0f && r[8] == 1.0f,
           "turn: no turn for the same axis, the identity");
        n[0] = 0.9f; n[1] = 0.1f; n[2] = 0.0f;
        ck(sl_prop_lift_turn(up, n, r) == 0, "turn: a normal not of unit length is refused");
        n[0] = 1.0f; n[1] = 0.0f; n[2] = 0.0f;
        ck(sl_prop_lift_turn(up, n, r) == 0, "turn: more than 60 degrees is refused");
    }

    /* 5. the renderer's own guards */
    dl_lift_reset();
    dl_lift_word(3u, one);
    ck(dl_lift_on() == 0, "renderer: an open without its x and y words is refused");
    dl_lift_word(1u, one); dl_lift_word(2u, nan_bits); dl_lift_word(3u, one);
    ck(dl_lift_on() == 0, "renderer: a non-finite component is refused");
    dl_lift_word(1u, huge); dl_lift_word(2u, one); dl_lift_word(3u, one);
    ck(dl_lift_on() == 0, "renderer: a vector past SL_LIFT_MAX_EYE is refused");
    dl_lift_word(1u, one); dl_lift_word(2u, one); dl_lift_word(3u, one);
    ck(dl_lift_on() == 1 && dl_lift_turned() == 0, "renderer: a whole open lifts, unturned");
    dl_lift_word(0u, 0u);
    for (i = 4; i <= 11; i++) dl_lift_word((unsigned) i, (i == 4 || i == 8) ? one : zero);
    dl_lift_word(1u, one); dl_lift_word(2u, one); dl_lift_word(3u, one);
    ck(dl_lift_on() == 0, "renderer: eight of the turn's nine words refuse the open");
    for (i = 4; i <= 12; i++) dl_lift_word((unsigned) i, (i == 4 || i == 8 || i == 12) ? two : zero);
    dl_lift_word(1u, one); dl_lift_word(2u, one); dl_lift_word(3u, one);
    ck(dl_lift_on() == 0, "renderer: a turn that scales is refused");
    for (i = 4; i <= 12; i++) dl_lift_word((unsigned) i, (i == 4 || i == 8) ? one : (i == 12 ? neg1 : zero));
    dl_lift_word(1u, one); dl_lift_word(2u, one); dl_lift_word(3u, one);
    ck(dl_lift_on() == 0, "renderer: a turn that mirrors is refused");
    for (i = 4; i <= 12; i++) dl_lift_word((unsigned) i, (i == 4 || i == 8 || i == 12) ? one : zero);
    dl_lift_word(1u, one); dl_lift_word(2u, one); dl_lift_word(3u, one);
    ck(dl_lift_on() == 1 && dl_lift_turned() == 1, "renderer: nine words of a rotation and the vector: a turned lift");
    dl_lift_word(0u, 0u);
    ck(dl_lift_on() == 0 && dl_lift_turned() == 0, "renderer: the close ends the lift and its turn");
    dl_lift_word(1u, one); dl_lift_word(2u, one); dl_lift_word(3u, one);
    ck(dl_lift_on() == 1 && dl_lift_turned() == 0, "renderer: the next open carries no earlier turn");
    dl_lift_reset();
    ck(dl_lift_on() == 0 && dl_lift_turned() == 0, "renderer: a new walk closes any lift left open");

    /* 5b. the close restores the decoder: a bracket cut short (some words,
     * then the close) leaves nothing for the next open, and the vertex after
     * any close is drawn exactly where its matrix puts it. Identity modelview,
     * so a vertex's eye position is its model position. */
    {
        static const float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        /* a quarter turn about z, row-vector form: (x, y, z) R = (-y, x, z) */
        static const float quarter[9] = { 0, 1, 0, -1, 0, 0, 0, 0, 1 };
        float e[3];
        unsigned w;
        dl_lift_reset();
        /* a partial turn, closed: the next ordinary open lifts, unturned */
        for (i = 4; i <= 7; i++) dl_lift_word((unsigned) i, fw(quarter[i - 4]));
        dl_lift_word(0u, 0u);
        dl_lift_word(1u, fw(1.0f)); dl_lift_word(2u, fw(2.0f)); dl_lift_word(3u, fw(3.0f));
        ck(dl_lift_on() == 1 && dl_lift_turned() == 0,
           "close: a turn cut short and closed leaves nothing; the next ordinary open lifts, unturned");
        dl_vertex(ident, g_proj, 10, 20, 30, e);
        ck(e[0] == 11.0f && e[1] == 22.0f && e[2] == 33.0f,
           "close: ... and its vertex is moved by exactly the new step");
        dl_lift_word(0u, 0u);
        dl_vertex(ident, g_proj, 10, 20, 30, e);
        ck(dl_lift_on() == 0 && e[0] == 10.0f && e[1] == 20.0f && e[2] == 30.0f,
           "close: after an ordinary close the next vertex is unchanged");
        /* a partial turn, closed: the next turned open uses only its own words */
        for (i = 4; i <= 9; i++) dl_lift_word((unsigned) i, fw(i == 4 || i == 8 ? 1.0f : 0.0f));
        dl_lift_word(0u, 0u);
        for (i = 4; i <= 12; i++) dl_lift_word((unsigned) i, fw(quarter[i - 4]));
        dl_lift_word(1u, fw(1.0f)); dl_lift_word(2u, fw(2.0f)); dl_lift_word(3u, fw(3.0f));
        ck(dl_lift_on() == 1 && dl_lift_turned() == 1,
           "close: a turn cut short and closed; the next whole turned open is turned");
        dl_vertex(ident, g_proj, 10, 20, 30, e);
        ck(e[0] == -19.0f && e[1] == 12.0f && e[2] == 33.0f,
           "close: ... and its vertex is turned and moved by exactly the new words");
        dl_lift_word(0u, 0u);
        dl_vertex(ident, g_proj, 10, 20, 30, e);
        ck(dl_lift_on() == 0 && e[0] == 10.0f && e[1] == 20.0f && e[2] == 30.0f,
           "close: after a turned close the next vertex is unchanged");
        /* a partial vector, closed: a lone third word cannot open with the
         * stale x and y */
        dl_lift_word(1u, fw(5.0f)); dl_lift_word(2u, fw(5.0f));
        dl_lift_word(0u, 0u);
        w = fw(5.0f);
        dl_lift_word(3u, w);
        dl_vertex(ident, g_proj, 10, 20, 30, e);
        ck(dl_lift_on() == 0 && e[0] == 10.0f && e[1] == 20.0f && e[2] == 30.0f,
           "close: a vector cut short and closed; a lone third word is refused and the vertex is unchanged");
        dl_lift_reset();
    }

    printf("test-chr-lift: %d passed, %d failed\n", t_pass, t_fail);
    return t_fail == 0 ? 0 : 1;
}
