/*
 * test-chr-capacity.c - THE TABLES ARE THE SESSION'S, on the character,
 * prop and view-model seams (src/native/sl_chr_asset.c,
 * src/native/sl_vm_asset.c), run against the seams compiled as the game
 * compiles them. See test-chr-fade.ps1 -Test capacity.
 *
 * The seams derive a joint map per (model file, item) and a skeleton per
 * model file once, and keep them for the life of the process: nothing frees
 * them and no stage resets them. One session therefore accumulates every
 * key it draws across every stage it loads. A table that is full refuses
 * every NEW key, and that character, prop or weapon draws the game's own
 * model for the rest of the session.
 *
 * This walks one session through a campaign-sized population - the 24
 * bodies and 26 heads the 20 campaign stages' inventories name
 * (tools/worldasset/stagechars.py), every body wearing every head; a
 * character whose item carries its own head (as Valentin's does) drawn
 * after all of them; a carried prop for each of the 340 prop model files;
 * a view model for each of the 89 weapon items - and checks every one is
 * still replaced, a revisited key answers from its first map, and with no
 * world-asset set (ORIGINAL, COMMUNITY HD) nothing is replaced.
 *
 * Everything the seams read from the game is a minimal synthetic model built
 * here; everything they ask of the provider and the renderer's derivations
 * is answered here. The two-piece composition rule is the real one, cut from
 * src/gfx/sl_gfx_charskin.c by the runner (sl_chr_compose.c). No game data.
 */
#include <ultra64.h>
#include <bondgame.h>
#include "chr.h"
#include "chrobjdata.h"
#include "bondview.h"
#include "player.h"
#include "../sl_chr_asset.h"

extern int   printf(const char *, ...);
extern int   sprintf(char *, const char *, ...);
extern void *memset(void *, int, unsigned);
extern int   strcmp(const char *, const char *);
extern int   strncmp(const char *, const char *, unsigned);
extern void  sl_test_bind_stderr(void);    /* the runner's stderr-rt.c */

/* ---- the seams' entry points --------------------------------------------- */
void sl_chr_asset_begin(ChrRecord *chr, ModelRenderData *mr);
void sl_chr_asset_end(void);
int  sl_chr_asset_skip(const void *nodev);
void sl_vm_asset_begin(int hand, void *modelv, ModelRenderData *mr);
void sl_vm_asset_end(void);

/* ---- the population ------------------------------------------------------ */
#define N_BODY   24        /* bodies the campaign's stages name           */
#define N_HEAD   26        /* heads they name                              */
#define N_FILES  80        /* character model files (c_item_entries)       */
#define OWN_FILE (N_BODY + N_HEAD)   /* the body whose item has its own head */
#define N_PROP   340       /* prop model files (PitemZ_entries)            */
#define N_GUN    89        /* weapon items (ITEM_IDS_MAX)                  */

static int g_set = 1;      /* a world-asset set is active (XBLA)          */
static char A_BODY[N_BODY], A_HEAD[N_HEAD], A_OWN, A_PROP[N_PROP], A_GUN[N_GUN + 1];

/* "<stem>NNN" -> NNN, or -1 */
static int num_after(const char *path, const char *stem)
{
    unsigned n = 0;
    int v = 0;
    while (stem[n] != '\0') n++;
    if (strncmp(path, stem, n) != 0 || path[n] == '\0') return -1;
    for (path += n; *path != '\0'; path++) {
        if (*path < '0' || *path > '9') return -1;
        v = v * 10 + (*path - '0');
    }
    return v;
}

int sl_wa_active(void) { return g_set; }
const char *sl_wa_set(void) { return g_set ? "xbla" : ""; }
const void *sl_wa_lookup(unsigned asset_class, const char *path)
{
    int k;
    if (!g_set) return NULL;
    if (asset_class == SL_CHR_CLASS_CHAR && strcmp(path, "valentin") == 0) return &A_OWN;
    if (asset_class == SL_CHR_CLASS_CHAR && (k = num_after(path, "body")) >= 0 && k < N_BODY)
        return &A_BODY[k];
    if (asset_class == SL_CHR_CLASS_HEAD && (k = num_after(path, "head")) >= 0 && k < N_HEAD)
        return &A_HEAD[k];
    if (asset_class == SL_CHR_CLASS_PROP && (k = num_after(path, "prop")) >= 0 && k < N_PROP)
        return &A_PROP[k];
    if (asset_class == SL_CHR_CLASS_GUN && (k = num_after(path, "gun")) >= 1 && k <= N_GUN)
        return &A_GUN[k];
    return NULL;
}
int sl_presentation_prop_fit(const char *world_set, const char *item) { (void) world_set; (void) item; return 0; }
int sl_presentation_prop_rigid(const char *world_set, const char *item) { (void) world_set; (void) item; return 0; }
int sl_chr_item_owns_head(const void *asset) { return asset == &A_OWN; }
int sl_vm_item_static(const void *asset) { (void) asset; return 1; }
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

/* weapon item g's view model file: "GgunNNZ" */
static char g_gun_name[N_GUN + 1][16];
char *get_ptr_item_text_call_line(ITEM_IDS item)
{
    int k = (int) item;
    return (k >= 1 && k <= N_GUN) ? g_gun_name[k] : NULL;
}

/* ---- the synthetic game -------------------------------------------------- */
struct ChrModelFileRecord c_item_entries[N_FILES];
struct ItemModelFileRecord PitemZ_entries[N_PROP];
struct player *g_CurrentPlayer;
static struct player g_me;

static char g_file_name[N_FILES][16], g_prop_name[N_PROP][16];
static union ModelRoData body_group, prop_group, prop_dl, gun_group, gun_dl;
static ModelNode body_root, body_dl, prop_root, prop_node, gun_root, gun_node;
static ModelFileHeader body_hdr[N_BODY], own_hdr, prop_proto, prop_hdr[N_PROP], gun_hdr;
static Vertex prop_v[2], gun_v[2];
static Model body_model, prop_model, gun_model;
static RenderPosView pos_body[2], pos_prop[2], pos_gun[2];
static ObjectRecord prop_obj;
static PropRecord chr_prop, held_prop;
static ChrRecord guard;
static Gfx gdl[16];
static int g_carry;

PropRecord *chrGetEquippedWeaponProp(ChrRecord *chr, GUNHAND hand)
{
    (void) chr;
    return (g_carry && hand == GUNRIGHT) ? &held_prop : NULL;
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
    int i;
    /* every body file is its own header over one shared skeleton; each
     * header is a distinct file to the seam */
    one_group_model(&body_hdr[0], &body_root, &body_group, &body_dl, NULL, NULL);
    for (i = 0; i < N_BODY; i++) {
        body_hdr[i] = body_hdr[0];
        sprintf(g_file_name[i], "Cbody%dZ", i);
        c_item_entries[i].header = &body_hdr[i];
        c_item_entries[i].filename = g_file_name[i];
        c_item_entries[i].hasHead = 0;
    }
    for (i = 0; i < N_HEAD; i++) {
        sprintf(g_file_name[N_BODY + i], "Chead%dZ", i);
        c_item_entries[N_BODY + i].filename = g_file_name[N_BODY + i];
    }
    own_hdr = body_hdr[0];
    c_item_entries[OWN_FILE].header = &own_hdr;
    c_item_entries[OWN_FILE].filename = "CvalentinZ";
    c_item_entries[OWN_FILE].hasHead = 0;

    one_group_model(&prop_proto, &prop_root, &prop_group, &prop_node, &prop_dl, prop_v);
    for (i = 0; i < N_PROP; i++) {
        prop_hdr[i] = prop_proto;
        sprintf(g_prop_name[i], "Pprop%dZ", i);
        PitemZ_entries[i].header = &prop_hdr[i];
        PitemZ_entries[i].filename = g_prop_name[i];
    }
    one_group_model(&gun_hdr, &gun_root, &gun_group, &gun_node, &gun_dl, gun_v);
    for (i = 1; i <= N_GUN; i++) sprintf(g_gun_name[i], "Ggun%dZ", i);

    body_model.render_pos = pos_body;
    prop_model.obj = &prop_proto;
    prop_model.render_pos = pos_prop;
    gun_model.obj = &gun_hdr;
    gun_model.render_pos = pos_gun;
    prop_obj.model = &prop_model;
    prop_obj.type = SL_PROP_KIND_COLLECTABLE;
    held_prop.obj = &prop_obj;
    chr_prop.type = PROP_TYPE_CHR;
    chr_prop.chr = &guard;
    guard.model = &body_model;
    guard.prop = &chr_prop;
    body_model.chr = &guard;
    g_CurrentPlayer = &g_me;
}

static void render_data(ModelRenderData *mr)
{
    memset(mr, 0, sizeof *mr);
    memset(gdl, 0, sizeof gdl);
    mr->flags = 1u;
    mr->gdl = gdl;
    mr->zbufferenabled = 1;
    mr->PropType = 7;
    mr->fogcolour.word = 0x80808080u;
}

/* One opaque walk of the guard drawn from `file` wearing `head` (-1: none).
 * The body record and, when carried, the held-prop record. */
struct walk { const struct sl_chr_draw *body, *held; int bad; int withheld; };
static struct walk walk_chr(int file, int head)
{
    ModelRenderData mr;
    struct walk w;
    Gfx *g;
    memset(&w, 0, sizeof w);
    render_data(&mr);
    guard.bodynum = file;
    guard.headnum = head;
    body_model.obj = c_item_entries[file].header;
    sl_chr_asset_begin(&guard, &mr);
    for (g = gdl; g < mr.gdl && g < gdl + 16; g++) {
        const struct sl_chr_draw *r = (const struct sl_chr_draw *) (uintptr_t) g->words.w1;
        if (g->words.w0 != SL_CHR_DL_W0 || r == NULL || r->magic != SL_CHR_DRAW_MAGIC) { w.bad++; continue; }
        if (r->asset[SL_CHR_PART_BODY] >= (const void *) &A_PROP[0]
            && r->asset[SL_CHR_PART_BODY] < (const void *) &A_PROP[N_PROP]) w.held = r;
        else w.body = r;
    }
    w.withheld = sl_chr_asset_skip(&body_dl);
    sl_chr_asset_end();
    return w;
}

/* One first-person draw of weapon item `item` in the right hand. */
static const struct sl_vm_draw *walk_gun(int item)
{
    ModelRenderData mr;
    const struct sl_vm_draw *r = NULL;
    render_data(&mr);
    mr.PropType = 4;
    g_me.hand_item[0] = (ITEM_IDS) item;
    sl_vm_asset_begin(0, &gun_model, &mr);
    if (mr.gdl == gdl + 1 && gdl[0].words.w0 == SL_VM_DL_W0) {
        r = (const struct sl_vm_draw *) (uintptr_t) gdl[0].words.w1;
        if (r != NULL && r->magic != SL_VM_DRAW_MAGIC) r = NULL;
    }
    sl_vm_asset_end();
    return r;
}

static int t_pass, t_fail;
static void ck(int ok, const char *what, int got, int want)
{
    if (ok) { t_pass++; return; }
    t_fail++;
    printf("FAIL %s (got %d, want %d)\n", what, got, want);
}

int main(void)
{
    const struct sl_chr_map *first_body = NULL, *first_head = NULL;
    struct walk w;
    int b, h, k, missed, first_miss, n;

    sl_test_bind_stderr();
    build();
    printf("test-chr-capacity: one session through a campaign-sized population\n");

    /* 1. every body wearing every head, one after another, as stage after
     *    stage would draw them */
    missed = 0; first_miss = -1; n = 0;
    for (b = 0; b < N_BODY; b++)
        for (h = 0; h < N_HEAD; h++, n++) {
            w = walk_chr(b, N_BODY + h);
            if (w.bad != 0 || w.body == NULL || w.body->asset[SL_CHR_PART_BODY] != &A_BODY[b]
                || w.body->asset[SL_CHR_PART_HEAD] != &A_HEAD[h] || !w.withheld) {
                if (first_miss < 0) first_miss = n;
                missed++;
            } else if (b == 0 && h == 0) {
                first_body = w.body->map[SL_CHR_PART_BODY];
                first_head = w.body->map[SL_CHR_PART_HEAD];
            }
        }
    printf("  %d body/head pairs: %d replaced, %d drew the game's model (first at pair %d)\n",
           n, n - missed, missed, first_miss);
    ck(missed == 0, "every body/head pair of the campaign replaced in one session", missed, 0);

    /* 2. a character whose item carries its own head, first drawn after all
     *    of them (Valentin at Statue, nine stages in) */
    w = walk_chr(OWN_FILE, N_BODY + 3);
    printf("  own-head item after the population: %s\n",
           (w.body != NULL && w.body->asset[SL_CHR_PART_BODY] == &A_OWN) ? "replaced" : "the game's model");
    ck(w.body != NULL && w.body->asset[SL_CHR_PART_BODY] == &A_OWN && w.withheld,
       "own-head item first drawn late in the session is replaced", w.body != NULL, 1);

    /* 3. the first pair again answers from its first maps */
    w = walk_chr(0, N_BODY + 0);
    ck(w.body != NULL && first_body != NULL && w.body->map[SL_CHR_PART_BODY] == first_body
       && w.body->map[SL_CHR_PART_HEAD] == first_head,
       "a revisited pair answers from its first maps", w.body != NULL, 1);

    /* 4. a carried prop for every prop model file */
    g_carry = 1;
    missed = 0; first_miss = -1;
    for (k = 0; k < N_PROP; k++) {
        prop_obj.obj = k;
        prop_model.obj = &prop_proto;
        w = walk_chr(1, N_BODY + 1);
        if (w.held == NULL || w.held->asset[SL_CHR_PART_BODY] != &A_PROP[k]) {
            if (first_miss < 0) first_miss = k;
            missed++;
        }
    }
    g_carry = 0;
    printf("  %d prop files carried: %d replaced, %d drew the game's model (first at %d)\n",
           N_PROP, N_PROP - missed, missed, first_miss);
    ck(missed == 0, "every prop model file replaced in one session", missed, 0);

    /* 5. a view model for every weapon item */
    missed = 0; first_miss = -1;
    for (k = 1; k <= N_GUN; k++) {
        const struct sl_vm_draw *r = walk_gun(k);
        if (r == NULL || r->asset != &A_GUN[k]) {
            if (first_miss < 0) first_miss = k;
            missed++;
        }
    }
    printf("  %d weapon items held: %d replaced, %d drew the game's weapon (first at item %d)\n",
           N_GUN, N_GUN - missed, missed, first_miss);
    ck(missed == 0, "every weapon item's view model replaced in one session", missed, 0);

    /* 6. no world-asset set (ORIGINAL, COMMUNITY HD): nothing replaced */
    g_set = 0;
    w = walk_chr(0, N_BODY + 0);
    ck(w.body == NULL && !w.withheld, "no set: the game's body draws", w.body != NULL, 0);
    w = walk_chr(OWN_FILE, N_BODY + 3);
    ck(w.body == NULL && !w.withheld, "no set: the own-head body is the game's", w.body != NULL, 0);
    ck(walk_gun(1) == NULL, "no set: the game's weapon draws", 1, 0);
    g_set = 1;

    printf("test-chr-capacity: %d passed, %d failed\n", t_pass, t_fail);
    return t_fail == 0 ? 0 : 1;
}
