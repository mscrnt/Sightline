/*
 * test-chr-fade.c - THE GAME'S FADE on the character seam
 * (src/native/sl_chr_asset.c), run against the seam compiled as the game
 * compiles it. See test-chr-fade.ps1.
 *
 * chrRenderProp (src/game/chr.c) draws a character whose fade alpha is below
 * 255 as PropType 8, with the alpha in the low byte of the render data's env
 * colour, in the translucent walk only (flags 3). Under a world-asset set the
 * seam must keep drawing the SAME replacement through that fade - the body,
 * the worn head, and the weapon and hat the character carries - each record
 * carrying the game's alpha, and the game's own lists for the replaced parts
 * stay withheld. Where nothing is replaced (no world-asset set: ORIGINAL and
 * COMMUNITY HD; or a fallback the composition keeps as the game's), the game
 * draws, fade and all, exactly as before.
 *
 * Everything the seam reads from the game is a minimal synthetic model built
 * here; everything it asks of the provider and the renderer's derivations is
 * answered here. The two-piece composition rule is the real one, cut from
 * src/gfx/sl_gfx_charskin.c by the runner (sl_chr_compose.c). No game data.
 */
#include <ultra64.h>
#include <bondgame.h>
#include "chr.h"
#include "chrobjdata.h"
#include "../sl_chr_asset.h"

extern int   printf(const char *, ...);
extern void *memset(void *, int, unsigned);
extern int   strcmp(const char *, const char *);
extern void  sl_test_bind_stderr(void);    /* the runner's stderr-rt.c */

/* ---- the seam's entry points (src/native/sl_chr_asset.c) ---------------- */
void sl_chr_asset_begin(ChrRecord *chr, ModelRenderData *mr);
void sl_chr_asset_end(void);
int  sl_chr_asset_skip(const void *nodev);
void sl_chr_player_model(const void *model, const void *hdr, int body, int head);

/* ---- the provider and the derivations, answered here --------------------- */
static int g_set;                 /* a world-asset set is active (XBLA)       */
static int g_have_head;           /* the set carries the worn head's item      */
static int g_have_body = 1;       /* ... and the body's                        */
static int g_bond;                /* SL_BOND_ASSETS                            */
static char A_BODY, A_HEAD, A_OWN, A_GUN, A_HAT;   /* the items' identities   */

int sl_wa_active(void) { return g_set; }
const char *sl_wa_set(void) { return g_set ? "xbla" : ""; }
const void *sl_wa_lookup(unsigned asset_class, const char *path)
{
    if (!g_set) return NULL;
    if (asset_class == SL_CHR_CLASS_CHAR && strcmp(path, "testguard") == 0)
        return g_have_body ? &A_BODY : NULL;
    if (asset_class == SL_CHR_CLASS_CHAR && strcmp(path, "testown") == 0) return &A_OWN;
    if (asset_class == SL_CHR_CLASS_HEAD && strcmp(path, "testhead") == 0)
        return g_have_head ? &A_HEAD : NULL;
    if (asset_class == SL_CHR_CLASS_PROP && strcmp(path, "testgun") == 0) return &A_GUN;
    if (asset_class == SL_CHR_CLASS_PROP && strcmp(path, "testhat") == 0) return &A_HAT;
    return NULL;
}
int sl_presentation_prop_fit(const char *world_set, const char *item) { (void) world_set; (void) item; return 0; }
int sl_presentation_prop_rigid(const char *world_set, const char *item) { (void) world_set; (void) item; return 0; }
int sl_vm_asset_skip(const void *node) { (void) node; return 0; }
int sl_bond_assets_on(void) { return g_bond; }
int sl_chr_item_owns_head(const void *asset) { return asset == &A_OWN; }
int sl_chr_derive(const void *asset, const struct sl_chr_tree *tree, struct sl_chr_map *out, char *why)
{
    (void) asset; (void) why;
    memset(out, 0, sizeof *out);
    out->ok = 1;
    out->count = tree->count;
    out->scale = 1.0f;
    return 1;
}
int sl_prop_derive(const void *asset, const struct sl_prop_box *game, struct sl_chr_map *out, char *why)
{
    (void) asset; (void) game; (void) why;
    memset(out, 0, sizeof *out);
    out->ok = 1;
    out->count = 1;
    out->scale = 1.0f;
    return 1;
}
unsigned sl_prop_item_passes(const void *asset) { (void) asset; return SL_CHR_PASS_SOLID; }
int sl_prop_item_moves(const void *asset) { (void) asset; return 0; }
s32 objGetDestroyedLevel(ObjectRecord *obj) { (void) obj; return 0; }

/* ---- the synthetic game: one guard, its separate head, a gun and a hat ---- */
#define BODY_GUARD 2
#define HEAD_TEST  3
#define BODY_OWN   4
struct ChrModelFileRecord c_item_entries[8];
struct ItemModelFileRecord PitemZ_entries[4];

static union ModelRoData body_group, gun_group, gun_dl, hat_group, hat_dl;
static ModelNode body_root, body_dl, gun_root, gun_node, hat_root, hat_node;
static ModelFileHeader body_hdr, own_hdr, gun_hdr, hat_hdr;
static Vertex gun_v[2], hat_v[2];
static Model body_model, gun_model, hat_model;
static RenderPosView pos_body[2], pos_gun[2], pos_hat[2];
static ObjectRecord gun_obj, hat_obj;
static PropRecord chr_prop, gun_prop, hat_prop;
static ChrRecord guard;
static Gfx gdl[16];
static int g_carry = 1;           /* the guard carries the gun and the hat */

PropRecord *chrGetEquippedWeaponProp(ChrRecord *chr, GUNHAND hand)
{
    (void) chr;
    return (g_carry && hand == GUNRIGHT) ? &gun_prop : NULL;
}

static void one_group_model(ModelFileHeader *h, ModelNode *root, union ModelRoData *grp,
                            ModelNode *child, union ModelRoData *dl, Vertex *v)
{
    memset(root, 0, sizeof *root);
    memset(grp, 0, sizeof *grp);
    root->Opcode = MODELNODE_OPCODE_GROUP;
    root->Data = grp;
    grp->Group.MatrixID0 = 0;
    if (child != NULL) {
        memset(child, 0, sizeof *child);
        child->Opcode = MODELNODE_OPCODE_DL;
        child->Parent = root;
        root->Child = child;
        if (dl != NULL) {
            memset(dl, 0, sizeof *dl);
            dl->DisplayList.Vertices = v;
            dl->DisplayList.numVertices = 2;
            v[1].coord.AsArray[0] = 10;
            v[1].coord.AsArray[1] = 10;
            v[1].coord.AsArray[2] = 10;
            child->Data = dl;
        }
    }
    memset(h, 0, sizeof *h);
    h->RootNode = root;
    h->numMatrices = 1;
}

static void build(void)
{
    one_group_model(&body_hdr, &body_root, &body_group, &body_dl, NULL, NULL);
    own_hdr = body_hdr;
    one_group_model(&gun_hdr, &gun_root, &gun_group, &gun_node, &gun_dl, gun_v);
    one_group_model(&hat_hdr, &hat_root, &hat_group, &hat_node, &hat_dl, hat_v);
    c_item_entries[BODY_GUARD].header = &body_hdr;
    c_item_entries[BODY_GUARD].filename = "CtestguardZ";
    c_item_entries[BODY_GUARD].hasHead = 0;
    c_item_entries[HEAD_TEST].filename = "CtestheadZ";
    c_item_entries[BODY_OWN].header = &own_hdr;
    c_item_entries[BODY_OWN].filename = "CtestownZ";
    c_item_entries[BODY_OWN].hasHead = 0;
    PitemZ_entries[1].header = &gun_hdr;
    PitemZ_entries[1].filename = "PtestgunZ";
    PitemZ_entries[2].header = &hat_hdr;
    PitemZ_entries[2].filename = "PtesthatZ";

    body_model.obj = &body_hdr;
    body_model.render_pos = pos_body;
    gun_model.obj = &gun_hdr;
    gun_model.render_pos = pos_gun;
    hat_model.obj = &hat_hdr;
    hat_model.render_pos = pos_hat;
    gun_obj.model = &gun_model;
    gun_obj.obj = 1;
    gun_obj.type = SL_PROP_KIND_COLLECTABLE;
    hat_obj.model = &hat_model;
    hat_obj.obj = 2;
    gun_prop.obj = &gun_obj;
    hat_prop.obj = &hat_obj;
    chr_prop.type = PROP_TYPE_CHR;
    chr_prop.chr = &guard;
    guard.model = &body_model;
    guard.prop = &chr_prop;
    guard.bodynum = BODY_GUARD;
    guard.headnum = HEAD_TEST;
    guard.handle_positiondata_hat = &hat_prop;
    body_model.chr = &guard;
}

/* ---- one walk of the character, as chrRenderProp sets it up -------------- */
struct walk {
    int n;                                   /* records emitted             */
    const struct sl_chr_draw *body, *gun, *hat;
    int bad;                                 /* a slot that is not a record */
    int body_withheld;                       /* sl_chr_asset_skip(body list) */
    int gun_withheld, hat_withheld;
};

static struct walk walk(int prop_type, unsigned flags, unsigned alpha)
{
    ModelRenderData mr;
    struct walk w;
    Gfx *g;
    memset(&mr, 0, sizeof mr);
    memset(&w, 0, sizeof w);
    memset(gdl, 0, sizeof gdl);
    mr.flags = flags;
    mr.gdl = gdl;
    mr.zbufferenabled = 1;
    mr.PropType = prop_type;
    /* chr.c: the blood colour in the top bytes, the fade alpha OR'd into the
     * low byte for PropType 8 only */
    mr.envcolour.word = (0x40u << 24) | (0x10u << 16) | (0x08u << 8)
                      | (prop_type == 8 ? (alpha & 0xffu) : 0u);
    mr.fogcolour.word = 0x80808080u;
    sl_chr_asset_begin(&guard, &mr);
    for (g = gdl; g < mr.gdl && g < gdl + 16; g++) {
        const struct sl_chr_draw *r = (const struct sl_chr_draw *) (uintptr_t) g->words.w1;
        if (g->words.w0 != SL_CHR_DL_W0 || r == NULL || r->magic != SL_CHR_DRAW_MAGIC) { w.bad++; continue; }
        w.n++;
        if (r->asset[SL_CHR_PART_BODY] == &A_GUN) w.gun = r;
        else if (r->asset[SL_CHR_PART_BODY] == &A_HAT) w.hat = r;
        else w.body = r;
    }
    w.body_withheld = sl_chr_asset_skip(&body_dl);
    w.gun_withheld = sl_chr_asset_skip(&gun_node);
    w.hat_withheld = sl_chr_asset_skip(&hat_node);
    sl_chr_asset_end();
    return w;
}

static int t_pass, t_fail;
static void ck(int ok, const char *what, int got, int want)
{
    if (ok) { t_pass++; return; }
    t_fail++;
    printf("FAIL %s (got %d, want %d)\n", what, got, want);
}
#define CK_EQ(what, got, want) ck((got) == (want), what, (int) (got), (int) (want))

/* The full replacement - body and worn head from the set, the gun and the
 * hat it carries - checked at one alpha against the opaque walk's choice. */
static void full_case(const char *name, const struct walk *opaque, unsigned alpha)
{
    struct walk w = walk(8, 3u, alpha);
    unsigned want = alpha & 0xffu;
    printf("  %s: %d record(s)\n", name, w.n);
    ck(w.bad == 0, "no foreign slot", w.bad, 0);
    ck(w.body != NULL, "fading guard keeps its replacement body record", w.body != NULL, 1);
    if (w.body != NULL && opaque->body != NULL) {
        ck(w.body->asset[SL_CHR_PART_BODY] == opaque->body->asset[SL_CHR_PART_BODY],
           "same body item as opaque", 0, 0);
        ck(w.body->asset[SL_CHR_PART_HEAD] == opaque->body->asset[SL_CHR_PART_HEAD],
           "same head item as opaque", 0, 0);
        ck(w.body->map[SL_CHR_PART_BODY] == opaque->body->map[SL_CHR_PART_BODY]
           && w.body->map[SL_CHR_PART_HEAD] == opaque->body->map[SL_CHR_PART_HEAD],
           "same joint maps as opaque", 0, 0);
        CK_EQ("same worn-head flag as opaque", w.body->wears_head, opaque->body->wears_head);
        CK_EQ("body record fade = game alpha", w.body->fade, want);
    }
    ck(w.gun != NULL, "fading guard keeps its replacement gun record", w.gun != NULL, 1);
    if (w.gun != NULL) CK_EQ("gun record fade = game alpha", w.gun->fade, want);
    ck(w.hat != NULL, "fading guard keeps its replacement hat record", w.hat != NULL, 1);
    if (w.hat != NULL) CK_EQ("hat record fade = game alpha", w.hat->fade, want);
    CK_EQ("game body lists withheld while fading", w.body_withheld, 1);
    CK_EQ("game gun lists withheld while fading", w.gun_withheld, 1);
    CK_EQ("game hat lists withheld while fading", w.hat_withheld, 1);
}


int main(void)
{
    struct walk o, w, nset[4];
    static const unsigned alphas[] = { 254u, 128u, 1u };
    static const char *const names[] = { "fade 254 (just begun)", "fade 128 (mid)", "fade 1 (near zero)" };
    int i;

    sl_test_bind_stderr();
    build();
    printf("test-chr-fade: the character seam through the game's fade\n");

    /* 1. XBLA, the full replacement: opaque walks, then the fade */
    g_set = 1; g_have_head = 1;
    o = walk(7, 1u, 0u);
    printf("  opaque solid walk: %d record(s)\n", o.n);
    ck(o.body != NULL && o.body->asset[SL_CHR_PART_BODY] == &A_BODY
       && o.body->asset[SL_CHR_PART_HEAD] == &A_HEAD, "opaque: body and head replaced", o.body != NULL, 1);
    if (o.body != NULL) CK_EQ("opaque: body record fade 255", o.body->fade, 255);
    ck(o.gun != NULL && o.gun->fade == 255, "opaque: gun record, fade 255", o.gun != NULL ? o.gun->fade : -1, 255);
    ck(o.hat != NULL && o.hat->fade == 255, "opaque: hat record, fade 255", o.hat != NULL ? o.hat->fade : -1, 255);
    CK_EQ("opaque: game body lists withheld", o.body_withheld, 1);
    w = walk(7, 2u, 0u);
    CK_EQ("opaque translucent walk emits nothing", w.n, 0);
    CK_EQ("opaque translucent walk still withholds the body", w.body_withheld, 1);
    for (i = 0; i < 3; i++) full_case(names[i], &o, alphas[i]);

    /* 2. Fallback: the set has no item for the worn head, so the
     *    composition keeps the game's body (THE NECK); only the carried
     *    items are replaced, and they fade with the guard. */
    g_have_head = 0;
    o = walk(7, 1u, 0u);
    w = walk(8, 3u, 128u);
    CK_EQ("no head item, opaque: no body record", o.body != NULL, 0);
    CK_EQ("no head item, fading: no body record", w.body != NULL, 0);
    CK_EQ("no head item, opaque: game body lists drawn", o.body_withheld, 0);
    CK_EQ("no head item, fading: game body lists drawn", w.body_withheld, 0);
    ck(w.gun != NULL && w.gun->fade == 128, "no head item, fading: gun fades with the guard",
       w.gun != NULL ? w.gun->fade : -1, 128);

    /* 3. Head only: no body item, the head item replaces the worn head */
    g_have_head = 1; g_have_body = 0;
    o = walk(7, 1u, 0u);
    w = walk(8, 3u, 128u);
    ck(o.body != NULL && o.body->asset[SL_CHR_PART_BODY] == NULL && o.body->asset[SL_CHR_PART_HEAD] == &A_HEAD,
       "head only, opaque: the head item alone", o.body != NULL, 1);
    ck(w.body != NULL && w.body->asset[SL_CHR_PART_BODY] == NULL && w.body->asset[SL_CHR_PART_HEAD] == &A_HEAD
       && w.body->fade == 128, "head only, fading: the same head item at the game alpha",
       w.body != NULL ? w.body->fade : -1, 128);
    CK_EQ("head only, fading: game body lists drawn", w.body_withheld, 0);
    g_have_body = 1;

    /* 4. A body item that carries its own head */
    guard.bodynum = BODY_OWN;
    body_model.obj = &own_hdr;
    o = walk(7, 1u, 0u);
    w = walk(8, 3u, 64u);
    ck(o.body != NULL && o.body->asset[SL_CHR_PART_BODY] == &A_OWN, "own head, opaque: the item", o.body != NULL, 1);
    ck(w.body != NULL && w.body->asset[SL_CHR_PART_BODY] == &A_OWN && w.body->fade == 64,
       "own head, fading: the same item at the game alpha", w.body != NULL ? w.body->fade : -1, 64);
    guard.bodynum = BODY_GUARD;
    body_model.obj = &body_hdr;

    /* 5. No world-asset set (ORIGINAL, COMMUNITY HD): nothing is emitted or
     *    withheld at any alpha; the game draws and fades its own model. */
    g_set = 0;
    nset[0] = walk(7, 1u, 0u);
    nset[1] = walk(8, 3u, 254u);
    nset[2] = walk(8, 3u, 128u);
    nset[3] = walk(8, 3u, 1u);
    for (i = 0; i < 4; i++) {
        CK_EQ("no set: no record", nset[i].n, 0);
        CK_EQ("no set: game body lists drawn", nset[i].body_withheld, 0);
        CK_EQ("no set: game gun lists drawn", nset[i].gun_withheld, 0);
        CK_EQ("no set: game hat lists drawn", nset[i].hat_withheld, 0);
    }
    g_set = 1;

    /* 6. The player's external body (unchanged path): replaced through its
     *    fade, at the game alpha */
    chr_prop.type = PROP_TYPE_VIEWER;
    g_bond = 1; g_carry = 0;
    guard.handle_positiondata_hat = NULL;
    sl_chr_player_model(&body_model, &body_hdr, BODY_GUARD, HEAD_TEST);
    w = walk(8, 3u, 100u);
    ck(w.body != NULL && w.body->asset[SL_CHR_PART_BODY] == &A_BODY && w.body->fade == 100,
       "player body, fading: replaced at the game alpha", w.body != NULL ? w.body->fade : -1, 100);

    printf("test-chr-fade: %d passed, %d failed\n", t_pass, t_fail);
    return t_fail == 0 ? 0 : 1;
}
