/* The half of tools/windows/test-narrow-dest.c that needs the game's own
 * struct layouts and prototypes. test-narrow-dest.ps1 builds it with the
 * game's headers and the decomp class's flags, and links it against the
 * build's OWN src_game_chr_b.o, src_game_blood_decrypt.o, src_game_cobjdata.o
 * and src_game_sl_ported_asm.o.
 *
 * THE TWO SITES.
 *
 * chr_b.c makeonebody takes &bodyHeader->Switches[4]->Opcode - the ACTOR
 * body's head-position node, Switches index 4, per "GE Object Offsets.txt"
 * (ACTOR 0x10 = head position or placeholder) - null-tests it, and hands it to
 * modelAttachHead as a ModelNode *, which writes pnode->Child through it.
 * Natively Switches is the decoded graph's calloc'd ModelNode * array
 * (sl_model_runtime.c:107), so the value is a host address at host width.
 *
 * blood_decrypt.c bloodImgTranspose holds the walk's three BOUNDS - src plus
 * an offset - as integers and compares the source pointer against them. The
 * buffers come from dynAllocate (blood_animation.c:242-243), so those bounds
 * are host addresses too.
 *
 * Nothing the test is about is mocked here. The functions under test, the
 * c_item_entries table they read their scale, pov and hasHead from, and the
 * RNG that seeds the blood frame are the build's own objects. This file
 * supplies the structures in a caller-placed arena, and the eight game
 * entries chr_b.o calls that belong to translation units which are not
 * linked: those are what OBSERVE the carry rather than stand in for it -
 * modelAttachHead records the pointer that actually crossed the call.
 *
 * The arena itself is reserved by the driver (which owns windows.h) and
 * passed in, so this file needs no platform header beside the game's. */
#include <ultra64.h>
#include <bondtypes.h>
#include <bondconstants.h>
#include "model.h"
#include "cheat.h"
#include "objecthandler.h"
#include "chrobjdata.h"
#include "blood_decrypt.h"

/* the objects' own entries */
struct Model *makeonebody(s32 body, s32 head, struct ModelFileHeader *bodyHeader,
                          struct ModelFileHeader *headHeader, s32 sunglasses,
                          struct Model *model);
u32 randomGetNext(void);
extern u64 g_randomSeed;

/* cobjdata.c's two skeletons live in translation units that are not linked.
 * c_item_entries only stores their addresses; nothing here reads through
 * them, and the test asserts the record fields it uses instead. */
struct ModelSkeleton skeleton_guard;
struct ModelSkeleton skeleton_suit_lf_hand;

/* ---- what the arena holds ---- */

static struct ModelFileHeader *s_body;
static struct ModelFileHeader *s_head;
static ModelNode             **s_switches;
static struct Model           *s_model;

/* ---- what the observers recorded ---- */

static int       s_attach_calls;
static uintptr_t s_attach_seen;
static int       s_rwlen_body;
static int       s_rwlen_head;
static int       s_fileload;
static f32       s_scale;
static f32       s_pov;
static union ModelRwData *s_rwscratch;

/* ---- the eight entries chr_b.o calls ---- */

bool cheatIsActive(CHEAT_ID cheatindex)
{
    (void) cheatindex;
    return 0;
}

void fileLoad(ModelFileHeader *header, char *name)
{
    (void) header;
    (void) name;
    s_fileload++;
}

void modelCalculateRwDataLen(struct ModelFileHeader *objheader)
{
    if (objheader == s_head) s_rwlen_head++;
    else                     s_rwlen_body++;
}

/* THE OBSERVER. The second argument is the value the site carried: whatever
 * modelAttachHead receives here is what modelAttachPart would write
 * pnode->Child through in the game. Recorded at host width, uninterpreted. */
void modelAttachHead(Model *model, ModelNode *node, ModelFileHeader *head)
{
    (void) model;
    (void) head;
    s_attach_calls++;
    s_attach_seen = (uintptr_t) node;
}

union ModelRwData *modelGetNodeRwData(Model *Objinst, ModelNode *root)
{
    (void) Objinst;
    (void) root;
    return s_rwscratch;
}

Model *modelmgrInstantiateModelWithAnim(ModelFileHeader *header)
{
    (void) header;
    return s_model;
}

void modelSetScale(Model *objinst, f32 scale)
{
    (void) objinst;
    s_scale = scale;
}

void modelSetAnimTranslationScale(Model *model, f32 scale)
{
    (void) model;
    s_pov = scale;
}

/* ---- representation facts, read from the game's own types ---- */

unsigned int fx_node_bytes(void)   { return (unsigned int) sizeof(ModelNode); }
unsigned int fx_header_bytes(void) { return (unsigned int) sizeof(struct ModelFileHeader); }
unsigned int fx_model_bytes(void)  { return (unsigned int) sizeof(struct Model); }
unsigned int fx_rwdata_bytes(void) { return (unsigned int) sizeof(union ModelRwData); }
unsigned int fx_ptr_bytes(void)    { return (unsigned int) sizeof(void *); }

/* the premise of the site: Opcode is ModelNode's field at offset 0, so
 * &Switches[4]->Opcode IS the node's address and not an interior pointer */
unsigned int fx_opcode_offset(void)
{
    ModelNode n;
    return (unsigned int) ((char *) &n.Opcode - (char *) &n);
}

/* the real table's fields, which makeonebody branches on */
int   fx_item_hashead(int body) { return (int) c_item_entries[body].hasHead; }
int   fx_item_ismale(int body)  { return (int) c_item_entries[body].isMale; }
float fx_item_scale(int body)   { return c_item_entries[body].scale; }
float fx_item_pov(int body)     { return c_item_entries[body].pov; }

/* makeonebody's own first statement, computed here rather than in the driver.
 * The driver is built with the test's flags; this file carries the game's
 * (-msse2 -mfpmath=sse), and on Win32 the default x87 path keeps 80-bit
 * intermediates, so the same product taken in the driver differs in its last
 * bits and a bit-exact comparison against it fails for no reason of width. */
float fx_item_scale_tenth(int body)
{
    return c_item_entries[body].scale * 0.10000001f;
}

/* ---- the chr_b.c scenario ---- */

/* Lay the two headers, a Switches[] table and the surrounding nodes in the
 * caller's arena, with Switches[4] pointing at `headnode`, an address the
 * caller chose so the low 32 bits of the carried pointer can be made zero,
 * 0x80000000, or an ordinary value. */
void fx_head_build(void *arena, void *headnode, int bodyrecords, int headrecords)
{
    char *a = (char *) arena;
    int i;

    for (i = 0; i < 0x800; i++) a[i] = 0;
    s_switches  = (ModelNode **) (a + 0x100);
    s_body      = (struct ModelFileHeader *) (a + 0x200);
    s_head      = (struct ModelFileHeader *) (a + 0x300);
    s_model     = (struct Model *) (a + 0x1000);
    s_rwscratch = (union ModelRwData *) (a + 0x2000);
    for (i = 0; i < 0x400; i++) ((char *) s_model)[i] = 0;
    for (i = 0; i < 0x400; i++) ((char *) s_rwscratch)[i] = 0;

    for (i = 0; i < 8; i++) s_switches[i] = (ModelNode *) (a + 0x400 + i * 0x40);
    s_switches[4] = (ModelNode *) headnode;
    /* the head node must be readable and writable like the rest; the site
     * only takes its address, but nothing here may rely on that */
    for (i = 0; i < (int) sizeof(ModelNode); i++) ((char *) headnode)[i] = 0;

    s_body->RootNode    = s_switches[0];
    s_body->Switches    = s_switches;
    s_body->numSwitches = 8;
    s_body->numRecords  = (s16) bodyrecords;
    s_head->RootNode    = s_switches[1];
    s_head->Switches    = s_switches;
    s_head->numSwitches = 0;
    s_head->numRecords  = (s16) headrecords;

    s_attach_calls = 0;
    s_attach_seen  = 0;
    s_rwlen_body = s_rwlen_head = s_fileload = 0;
    s_scale = s_pov = 0.0f;
}

/* the value the site is supposed to carry, written exactly as the site
 * writes it, and never passed through an integer narrower than a pointer */
unsigned long long fx_head_expected(void)
{
    return (unsigned long long) (uintptr_t) &s_body->Switches[4]->Opcode;
}

int fx_head_records_before(void) { return (int) s_body->numRecords; }

int fx_head_run(int body, int head, int sunglasses)
{
    return makeonebody((s32) body, (s32) head, s_body, s_head,
                       (s32) sunglasses, s_model) == s_model;
}

unsigned long long fx_head_seen(void)   { return (unsigned long long) s_attach_seen; }
int   fx_head_attach_calls(void)        { return s_attach_calls; }
int   fx_head_records_after(void)       { return (int) s_body->numRecords; }
int   fx_head_rwlen_head(void)          { return s_rwlen_head; }
int   fx_head_rwlen_body(void)          { return s_rwlen_body; }
int   fx_head_fileload(void)            { return s_fileload; }
float fx_head_seen_scale(void)          { return s_scale; }
float fx_head_seen_pov(void)            { return s_pov; }

/* ---- the blood_decrypt.c scenario ---- */

/* seeded from the game's own RNG, through the game's own object, so the frame
 * is reproducible and the same on both architectures */
void fx_blood_fill(void *dst, int bytes, unsigned long long seed)
{
    u8 *p = (u8 *) dst;
    int i;

    g_randomSeed = (u64) seed;
    for (i = 0; i < bytes; i++) p[i] = (u8) (randomGetNext() & 0xffu);
}

void fx_blood_set(void *dst, int bytes, int value)
{
    u8 *p = (u8 *) dst;
    int i;

    for (i = 0; i < bytes; i++) p[i] = (u8) value;
}

/* the function under test, reached through its own header's prototype */
void fx_blood_run(void *src, int width, int height, void *dst)
{
    bloodImgTranspose((u8 *) src, (s32) width, (s32) height, (u8 *) dst);
}

unsigned long long fx_rng_get(void) { return (unsigned long long) g_randomSeed; }
