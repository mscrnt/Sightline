/*
 * Fixture for test-model-promotion.c, built with the game's headers and
 * flags so ModelFileHeader, ModelNode and ModelRoData have the layouts the
 * game's objects were compiled with.
 *
 * It writes a small model file in cartridge (big-endian) order into a buffer
 * the driver placed high in the address space, loads it through the game's
 * own load_object_fill_header, and checks what the loader produced and what
 * two downstream consumers read from it:
 *
 *   0x000  switch table, 1 entry  -> node B
 *   0x004  texture record         -> TextureID 0x050000D0, I8 32x32
 *   0x010  root node, GROUP (2)   Data 0x058, Child A
 *   0x028  node A, DL (4)         Data 0x074, Parent root, Next B
 *   0x040  node B, DL (4)         Data 0x088, Parent root, Prev A
 *   0x058  group record (28)      origin (1,2,3), ChildGroupNode A, radius 5
 *   0x074  A's DL record (20)     Primary 0x4D0, Vertices 0x0A0 x2, type 4
 *   0x088  B's DL record (20)     Primary 0x4E0, Secondary 0x4F0,
 *                                 Vertices 0x0C0 x1, type 3
 *   0x0A0  three render vertices  (1,2,3) (4,5,6) (7,8,9)
 *   0x0D0  1024 I8 texels
 *   0x4D0  three display lists, 16 bytes each: a pipe sync carrying the
 *          list's number, then G_ENDDL
 *   0x500  end of file
 *
 * Every reference is a segment-5 address (0x05000000 | offset), as the
 * notes' "Objects/Object headers.txt" and the decoder (sl_model_wire.h)
 * describe. Nothing here is game data.
 */
#include <ultra64.h>
#include <bondtypes.h>
#include <bondconstants.h>
#include <stdio.h>
#include <string.h>

#define FX_BYTES   0x500
#define FX_ROOT    0x010
#define FX_A       0x028
#define FX_B       0x040
#define FX_GROUP   0x058
#define FX_ADATA   0x074
#define FX_BDATA   0x088
#define FX_VTX     0x0A0
#define FX_PIX     0x0D0
#define FX_DL0     0x4D0
#define FX_DL1     0x4E0
#define FX_DL2     0x4F0

void load_object_fill_header(struct ModelFileHeader *objheader, u8 *name, u8 *dst, s32 size, struct texpool *buffer);
void modelIterateDisplayLists(ModelFileHeader *fileheader, ModelNode **nodeptr, Gfx **gdlptr);
int sl_texref_resolve(const char *name, unsigned int *w_out, unsigned int *h_out, unsigned char **rgba_out);
const char *sl_texref_why(void);
#ifdef _WIN64
int sl_model_runtime_gdl_contains(uintptr_t address, size_t bytes);
const void *sl_model_runtime_wire(const ModelFileHeader *header);
#endif

/* the stage's prop table: only the Nintendo logo slot is used */
struct ItemModelFileRecord PitemZ_entries[PROP_NINTENDOLOGO + 1];

static s32 fx_pc_bytes, fx_rom_bytes;
static int fx_loads, fx_texheader_loads, fx_setsize_calls;
static unsigned char fx_pristine[FX_BYTES];
static int fx_fail;

/* ---- the file layer and texture loader the loader calls ---------------- */

void *_fileNameLoadToAddr(char *filename, s32 method, u8 *dst, s32 size)
{
    (void) filename; (void) method; (void) size;
    fx_loads++;
    return dst;                 /* the driver already placed the file there */
}
s32 fileGetIndex(char *name) { (void) name; return 7; }
s32 get_pc_remaining_buffer_for_index(s32 index) { (void) index; return fx_pc_bytes; }
s32 get_rom_remaining_buffer_for_index(s32 index) { (void) index; return fx_rom_bytes; }
void fileSetSize(s32 filenum, u8 *ptr, u32 size, s32 reallocate)
{
    (void) filenum; (void) ptr; (void) size; (void) reallocate;
    fx_setsize_calls++;
}
void texLoadFromModelFileHeader(ModelFileHeader *h, struct texpool *pool)
{
    (void) h; (void) pool;
    fx_texheader_loads++;
}
void texCopyGdls(Gfx *src, Gfx *dst, s32 bytes) { memmove(dst, src, (size_t) bytes); }
/* libultra's bcopy(src, dst, n): the Win64 loader copies the file's
 * display-list region with it */
void bcopy(const void *src, void *dst, int n) { memmove(dst, src, (size_t) n); }
/* srcsize counts cartridge bytes (8 per packet) on both builds; the source
 * holds host Gfx records (16 bytes on Win64, 8 on x86). Copy them through. */
s32 texLoadFromGdl(Gfx *src, s32 srcsize, Gfx *dst, void *pool)
{
    size_t n = (size_t) srcsize / 8u;
    (void) pool;
    memmove(dst, src, n * sizeof(Gfx));
    return (s32) (n * sizeof(Gfx));
}

/* ---- building the file ------------------------------------------------- */

static void w32(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void w16(u8 *p, u32 v) { p[0] = v >> 8; p[1] = v; }
static void wref(u8 *p, u32 off) { w32(p, 0x05000000u | off); }
static void wflt(u8 *p, float f) { u32 v; memcpy(&v, &f, 4); w32(p, v); }

static unsigned char fx_texel(unsigned i) { return (unsigned char) (i * 37u + 11u); }

static void fx_node(u8 *f, u32 at, u32 opcode, u32 data, u32 parent, u32 next, u32 prev, u32 child)
{
    w16(f + at, opcode);
    if (data) wref(f + at + 4, data);
    if (parent) wref(f + at + 8, parent);
    if (next) wref(f + at + 12, next);
    if (prev) wref(f + at + 16, prev);
    if (child) wref(f + at + 20, child);
}

static void fx_build(u8 *f)
{
    unsigned i;
    memset(f, 0, FX_BYTES);
    wref(f + 0x000, FX_B);                              /* switch 0 */
    wref(f + 0x004, FX_PIX);                            /* texture 0 */
    f[0x008] = 32; f[0x009] = 32;
    fx_node(f, FX_ROOT, MODELNODE_OPCODE_GROUP, FX_GROUP, 0, 0, 0, FX_A);
    fx_node(f, FX_A, MODELNODE_OPCODE_DL, FX_ADATA, FX_ROOT, FX_B, 0, 0);
    fx_node(f, FX_B, MODELNODE_OPCODE_DL, FX_BDATA, FX_ROOT, 0, FX_A, 0);
    wflt(f + FX_GROUP + 0, 1.0f); wflt(f + FX_GROUP + 4, 2.0f); wflt(f + FX_GROUP + 8, 3.0f);
    wref(f + FX_GROUP + 20, FX_A);
    wflt(f + FX_GROUP + 24, 5.0f);
    wref(f + FX_ADATA + 0, FX_DL0);
    wref(f + FX_ADATA + 12, FX_VTX);
    w16(f + FX_ADATA + 16, 2); f[FX_ADATA + 18] = 4;
    wref(f + FX_BDATA + 0, FX_DL1);
    wref(f + FX_BDATA + 4, FX_DL2);
    wref(f + FX_BDATA + 12, FX_VTX + 32);
    w16(f + FX_BDATA + 16, 1); f[FX_BDATA + 18] = 3;
    for (i = 0; i < 9; i++)
        w16(f + FX_VTX + (i / 3) * 16 + (i % 3) * 2, i + 1);
    for (i = 0; i < 1024; i++)
        f[FX_PIX + i] = fx_texel(i);
    for (i = 0; i < 3; i++) {
        w32(f + FX_DL0 + i * 16 + 0, 0xE7000000u);       /* G_RDPPIPESYNC */
        w32(f + FX_DL0 + i * 16 + 4, 0x11110000u + i);
        w32(f + FX_DL0 + i * 16 + 8, 0xB8000000u);       /* G_ENDDL */
    }
}

/* ---- checks ------------------------------------------------------------ */

static void ck(int ok, const char *what, unsigned long long a, unsigned long long b)
{
    printf("  %s  %s", ok ? "ok  " : "FAIL", what);
    if (!ok) printf(" (got 0x%llx, want 0x%llx)", a, b);
    printf("\n");
    if (!ok) fx_fail++;
}
#define CKEQ(what, a, b) ck((unsigned long long) (uintptr_t) (a) == (unsigned long long) (uintptr_t) (b), what, (unsigned long long) (uintptr_t) (a), (unsigned long long) (uintptr_t) (b))
#define CK(what, c) ck((c) != 0, what, 0, 0)

static int fx_high(const void *p) { return ((unsigned long long) (uintptr_t) p >> 32) != 0; }

static ModelFileHeader fx_header;
static ModelFileHeader fx_copy;

static void fx_texref_check(ModelFileHeader *hd, int want_ok, const char *label)
{
    unsigned int w = 0, h = 0, i, bad = 0, first = 0;
    unsigned char *rgba = NULL;
    int rc;
    char what[160];

    PitemZ_entries[PROP_NINTENDOLOGO].header = hd;
    rc = sl_texref_resolve("nintendo.logo_i8", &w, &h, &rgba);
    snprintf(what, sizeof what, "%s: sl_texref_resolve returns %d (%s)", label, want_ok, sl_texref_why());
    CKEQ(what, rc, want_ok);
    if (!want_ok || rc != 1) return;
    CKEQ("texref size 32x32", (w << 8) | h, (32u << 8) | 32u);
    for (i = 0; i < 1024u; i++) {
        unsigned char v = fx_texel(i);
        if (rgba[i * 4] != v || rgba[i * 4 + 1] != v || rgba[i * 4 + 2] != v || rgba[i * 4 + 3] != 0xFF) {
            if (!bad) first = i;
            bad++;
        }
    }
    snprintf(what, sizeof what, "%s: all 1024 texels are the file's (first bad %u)", label, first);
    CKEQ(what, bad, 0);
}

int fx_run(const char *scenario, unsigned char *file, unsigned int capacity)
{
    ModelNode *root, *a, *b, *node = NULL;
    Gfx *gdl = NULL, *gdls[4];
    int n = 0, i;

    fx_fail = 0;
    fx_build(file);
    memcpy(fx_pristine, file, FX_BYTES);
    fx_pc_bytes = FX_BYTES;
    fx_rom_bytes = (s32) capacity;
    memset(&fx_header, 0, sizeof fx_header);
    fx_header.numSwitches = 1;
    fx_header.numtextures = 1;

    printf("  file at %p (%u bytes in a %u-byte buffer), header at %p\n",
           (void *) file, (unsigned) FX_BYTES, capacity, (void *) &fx_header);
    load_object_fill_header(&fx_header, (u8 *) "PtestZ", file, (s32) capacity, NULL);
    CKEQ("the file layer was asked once", fx_loads, 1);
    CKEQ("the texture header pass ran once", fx_texheader_loads, 1);
    CKEQ("the file size was settled once", fx_setsize_calls, 1);

    root = fx_header.RootNode;
    CK("RootNode set", root != NULL);
    if (!root) return fx_fail;
    a = root->Child;
    CK("root->Child set", a != NULL);
    if (!a) return fx_fail;
    b = a->Next;
    CK("A->Next set", b != NULL);
    if (!b) return fx_fail;

#ifdef _WIN64
    /* Win64: the decoder's host-width records; the file is never written */
    CK("RootNode is a host record above 4 GB, outside the file",
       fx_high(root) && ((u8 *) root < file || (u8 *) root >= file + capacity));
    CK("node A is a host record above 4 GB", fx_high(a));
    CK("node B is a host record above 4 GB", fx_high(b));
    CK("Switches is a host array above 4 GB", fx_high(fx_header.Switches));
    CK("Textures is a host array above 4 GB, outside the file",
       fx_high(fx_header.Textures) && ((u8 *) fx_header.Textures < file || (u8 *) fx_header.Textures >= file + capacity));
    CKEQ("sl_model_runtime_wire is the file", sl_model_runtime_wire(&fx_header), file);
    CK("the file bytes are unchanged", memcmp(file, fx_pristine, FX_BYTES) == 0);
#else
    /* x86: promoted in place */
    CKEQ("Switches is the file", fx_header.Switches, file);
    CKEQ("Textures is file + 4", fx_header.Textures, file + 4);
    CKEQ("RootNode is file + 0x10", root, file + FX_ROOT);
    CKEQ("node A is file + 0x28", a, file + FX_A);
    CKEQ("node B is file + 0x40", b, file + FX_B);
    CKEQ("root Data is file + 0x58", root->Data, file + FX_GROUP);
    CKEQ("A Vertices is file + 0xA0", a->Data->DisplayList.Vertices, file + FX_VTX);
    CKEQ("B Vertices is file + 0xC0", b->Data->DisplayList.Vertices, file + FX_VTX + 32);
#endif
    CKEQ("root opcode GROUP", root->Opcode & 0xff, MODELNODE_OPCODE_GROUP);
    CKEQ("A opcode DL", a->Opcode & 0xff, MODELNODE_OPCODE_DL);
    CKEQ("B opcode DL", b->Opcode & 0xff, MODELNODE_OPCODE_DL);
    CKEQ("A->Parent is root", a->Parent, root);
    CKEQ("B->Parent is root", b->Parent, root);
    CKEQ("B->Prev is A", b->Prev, a);
    CKEQ("B->Next is NULL", b->Next, 0);
    CKEQ("Switches[0] is B", fx_header.Switches[0], b);
    CKEQ("group ChildGroupNode is A", root->Data->Group.ChildGroupNode, a);
    CK("group origin (1,2,3), radius 5",
       root->Data->Group.Origin.f[0] == 1.0f && root->Data->Group.Origin.f[1] == 2.0f &&
       root->Data->Group.Origin.f[2] == 3.0f && root->Data->Group.BoundingVolumeRadius == 5.0f);
    CKEQ("A BaseAddr is the file", a->Data->DisplayList.BaseAddr, file);
    CKEQ("B BaseAddr is the file", b->Data->DisplayList.BaseAddr, file);
    CKEQ("A numVertices 2", a->Data->DisplayList.numVertices, 2);
    CKEQ("A ModelType 4", a->Data->DisplayList.ModelType, 4);
    CKEQ("B ModelType 3", b->Data->DisplayList.ModelType, 3);
    CK("A vertices (1,2,3) (4,5,6)",
       a->Data->DisplayList.Vertices &&
       a->Data->DisplayList.Vertices[0].coord.x == 1 && a->Data->DisplayList.Vertices[0].coord.y == 2 &&
       a->Data->DisplayList.Vertices[0].coord.z == 3 && a->Data->DisplayList.Vertices[1].coord.x == 4 &&
       a->Data->DisplayList.Vertices[1].coord.y == 5 && a->Data->DisplayList.Vertices[1].coord.z == 6);
    CK("B vertex (7,8,9)",
       b->Data->DisplayList.Vertices &&
       b->Data->DisplayList.Vertices[0].coord.x == 7 && b->Data->DisplayList.Vertices[0].coord.y == 8 &&
       b->Data->DisplayList.Vertices[0].coord.z == 9);
    CKEQ("texture 0 TextureID", fx_header.Textures[0].TextureID, 0x05000000u | FX_PIX);
    CKEQ("texture 0 32x32", (fx_header.Textures[0].Width << 8) | fx_header.Textures[0].Height, (32u << 8) | 32u);

    /* consumer 1: the game's display-list walk over the loaded graph */
    for (;;) {
        modelIterateDisplayLists(&fx_header, &node, &gdl);
        if (!gdl || n == 4) break;
        gdls[n++] = gdl;
    }
    CKEQ("modelIterateDisplayLists yields three lists", n, 3);
    for (i = 0; i < n && i < 3; i++) {
        char what[128];
#ifdef _WIN64
        const uintptr_t *w = (const uintptr_t *) gdls[i];
        snprintf(what, sizeof what, "list %d is a whole host pointer above 4 GB (%p)", i, (void *) gdls[i]);
        CK(what, fx_high(gdls[i]) && ((uintptr_t) gdls[i] >> 24) != 5);
        snprintf(what, sizeof what, "list %d lies in the model's own display-list storage", i);
        CKEQ(what, sl_model_runtime_gdl_contains((uintptr_t) gdls[i], 2 * sizeof(Gfx)), 1);
        snprintf(what, sizeof what, "list %d holds its own packets", i);
        CK(what, w[0] == 0xE7000000u && w[1] == 0x11110000u + (unsigned) i && w[2] == 0xB8000000u);
#else
        const u32 *w;
        snprintf(what, sizeof what, "list %d keeps its segment token", i);
        CKEQ(what, gdls[i], 0x05000000u | (FX_DL0 + 16u * (unsigned) i));
        w = (const u32 *) (file + ((uintptr_t) gdls[i] & 0x00FFFFFFu));
        snprintf(what, sizeof what, "list %d holds its own packets", i);
        CK(what, w[0] == 0xE7000000u && w[1] == 0x11110000u + (unsigned) i && w[2] == 0xB8000000u);
#endif
    }

    /* consumer 2: the texture reference resolver */
    if (strcmp(scenario, "load") == 0) {
        fx_texref_check(&fx_header, 1, "bound header");
    } else if (strcmp(scenario, "copy") == 0) {
        /* A copied header: Win64 binds by header address, so the copy has
         * no file and must refuse; x86's in-place file still serves it. */
        fx_copy = fx_header;
#ifdef _WIN64
        fx_texref_check(&fx_copy, 0, "unbound copy");
#else
        fx_texref_check(&fx_copy, 1, "copy of the in-place header");
#endif
    }
    return fx_fail;
}
