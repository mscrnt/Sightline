/* The half of tools/windows/test-monitor-image.c that needs the game's own
 * struct layouts and prototypes. test-monitor-image.ps1 builds it with the
 * game's headers and the decomp class's flags and links it against the
 * build's OWN src_game_propobj.o.
 *
 * THE SITE. MonitorRecord's 0x88 slot is a two-domain tag: an image number
 * into monitorimages[], or a host pointer to an image declaration.  The
 * notes are the authority on the wire side - "Objects and Attributes/Data
 * and Features/0A 0B Monitors/monitor animations.txt" gives the command as
 * `00000007 000000xx`, "xx is image number in global image list, starting
 * with 0=BOND", and "images text and font/image declarations.txt" gives the
 * 0xC-byte declaration the pointer domain points at.
 *
 * Its two writers are both exercised here through the build's own object:
 *   - the TVCMD_SETTEXTURE arm of process_monitor_animation_microcode's
 *     command loop, driven by a command list this file hands it, which is
 *     where the number-to-pointer conversion happens in the game's own code;
 *   - save_img_index_to_obj_ani_slot called with a real image declaration,
 *     which is gunfire.c's rocket-launcher arm (it passes crosshairimage).
 * The consumer, the discriminator, is the same real function in both cases.
 *
 * WHAT OBSERVES THE DECISION. texSelect is the first thing the function
 * hands the chosen declaration to, and it belongs to a translation unit that
 * is not linked, so this file supplies it and records the pointer that
 * actually crossed the call.  The numeric branch passes &monitorimages[n]
 * and the pointer branch passes the slot, and this file places the table far
 * from the declarations the driver allocates, so the recorded pointer names
 * the branch that ran - and its width and height name the index.
 *
 * monitorimages is defined HERE rather than left to the link's placeholders,
 * because the test needs to know where the table is and what is in it.
 * Nothing the test is about is mocked: the setter, the command loop and the
 * discriminator are the build's own code.
 *
 * The arena is reserved by the driver (which owns windows.h) and passed in,
 * so this file needs no platform header beside the game's. */
#include <ultra64.h>
#include <bondtypes.h>
#include <bondconstants.h>
#include "model.h"
#include "othermodemicrocode.h"

/* the object's own entries */
Gfx *process_monitor_animation_microcode(Model *model, ModelNode *node,
                                         MonitorRecord *screen, Gfx *gdl,
                                         s32 arg4, s32 arg5);
void save_img_index_to_obj_ani_slot(MonitorRecord *mon, void *unk88);

/* image_bank.c's table pointer: the numeric domain indexes through it */
struct sImageTableEntry *monitorimages;

#define TABLE_ENTRIES 100
#define GDL_WORDS     256

static struct sImageTableEntry s_table[TABLE_ENTRIES];
static Gfx                     s_gdl[GDL_WORDS];

/* ---- the arena ---- */

static u8 *s_arena;
static u8 *s_bump;
static u8 *s_arena_end;

static void *grab(u32 bytes)
{
    u8 *p = s_bump;
    u32 i;

    s_bump += (bytes + 0xFu) & ~0xFu;
    if (s_bump > s_arena_end) return NULL;
    for (i = 0; i < bytes; i++) p[i] = 0;
    return p;
}

/* ---- what the run uses ---- */

static MonitorRecord                     *s_record;
static struct object_animation_controller *s_twin;
static ModelNode                         *s_node;
static union ModelRoData                 *s_rodata;
static union ModelRwData                 *s_rwdata;
static Vertex                            *s_vertices;
static SlMonitorWord                     *s_cmds;
static struct Model                      *s_model;

/* ---- what the observers recorded ---- */

static s32   s_tex_calls;
static void *s_tex_tconfig;
static s32   s_tex_w;
static s32   s_tex_h;
static s32   s_dyn_calls;

/* ---- the entries propobj.o calls on this path ---- */

void *dynAllocate(s32 size)
{
    s_dyn_calls++;
    return grab((u32) size);
}

union ModelRwData *modelGetNodeRwData(Model *Objinst, ModelNode *root)
{
    (void) Objinst;
    (void) root;
    return s_rwdata;
}

void texSelect(Gfx **gdlptr, struct sImageTableEntry *tconfig, u32 arg2,
               s32 arg3, u32 ulst)
{
    (void) gdlptr;
    (void) arg2;
    (void) arg3;
    (void) ulst;
    s_tex_calls++;
    s_tex_tconfig = tconfig;
    s_tex_w = tconfig ? (s32) tconfig->width : -1;
    s_tex_h = tconfig ? (s32) tconfig->height : -1;
}

uintptr_t osVirtualToPhysical(void *p)
{
    return (uintptr_t) p;
}

/* ---- the layout the twin must share with MonitorRecord ---- */

unsigned long fx_record_bytes(void) { return (unsigned long) sizeof(MonitorRecord); }
unsigned long fx_twin_bytes(void) { return (unsigned long) sizeof(struct object_animation_controller); }
unsigned long fx_image_bytes(void) { return (unsigned long) sizeof(struct sImageTableEntry); }
unsigned long fx_table_entries(void) { return TABLE_ENTRIES; }

unsigned long fx_off_record(s32 f)
{
    switch (f) {
    case 0: return (unsigned long) __builtin_offsetof(MonitorRecord, cmdlist);
    case 1: return (unsigned long) __builtin_offsetof(MonitorRecord, offset);
    case 2: return (unsigned long) __builtin_offsetof(MonitorRecord, pause60);
    case 3: return (unsigned long) __builtin_offsetof(MonitorRecord, tconfig);
    case 4: return (unsigned long) __builtin_offsetof(MonitorRecord, rot);
    case 5: return (unsigned long) __builtin_offsetof(MonitorRecord, red);
    case 6: return (unsigned long) __builtin_offsetof(MonitorRecord, colfrac);
    default: return (unsigned long) -1;
    }
}

unsigned long fx_off_twin(s32 f)
{
    switch (f) {
    case 0: return (unsigned long) __builtin_offsetof(struct object_animation_controller, ptranimation);
    case 1: return (unsigned long) __builtin_offsetof(struct object_animation_controller, offsettocurcmd);
    case 2: return (unsigned long) __builtin_offsetof(struct object_animation_controller, waitcounter);
    case 3: return (unsigned long) __builtin_offsetof(struct object_animation_controller, imagenum);
    case 4: return (unsigned long) __builtin_offsetof(struct object_animation_controller, rotation);
    case 5: return (unsigned long) __builtin_offsetof(struct object_animation_controller, curredcomponant);
    case 6: return (unsigned long) __builtin_offsetof(struct object_animation_controller, startcolorshift);
    default: return (unsigned long) -1;
    }
}

/* ---- the table and the declarations ---- */

void fx_arena(void *base, unsigned long bytes)
{
    s_arena = base;
    s_bump = base;
    s_arena_end = (u8 *) base + bytes;
}

/* the table's entry n carries width n + 1 and height n + 101, so a recorded
 * declaration names the index that selected it */
void *fx_table_init(void)
{
    s32 i;

    for (i = 0; i < TABLE_ENTRIES; i++) {
        s_table[i].index = (u32) (0x1000 + i);
        s_table[i].width = (u8) (i + 1);
        s_table[i].height = (u8) (i + 101);
        s_table[i].level = 0;
        s_table[i].format = 0;
        s_table[i].depth = 3;
        s_table[i].flagsS = 0;
        s_table[i].flagsT = 0;
        s_table[i].pad = 0;
    }
    monitorimages = s_table;
    return s_table;
}

void *fx_table_entry(s32 n) { return &monitorimages[n]; }

/* an image declaration at an address the driver chooses */
void *fx_image_at(void *at, s32 w, s32 h)
{
    struct sImageTableEntry *e = at;

    e->index = 0x9000;
    e->width = (u8) w;
    e->height = (u8) h;
    e->level = 0;
    e->format = 0;
    e->depth = 3;
    e->flagsS = 0;
    e->flagsT = 0;
    e->pad = 0;
    return e;
}

/* ---- one run ---- */

/* a zeroed record, a DLCOLLISION node with four vertices, and a command list.
 * twin != 0 puts a struct object_animation_controller in the record's place,
 * which is what gunfire.c's two arms pass. */
s32 fx_reset(s32 twin)
{
    s32 i;

    s_tex_calls = 0;
    s_tex_tconfig = (void *) ~(uintptr_t) 0;
    s_tex_w = -2;
    s_tex_h = -2;
    s_dyn_calls = 0;
    s_bump = s_arena;

    s_twin = NULL;
    if (twin) {
        s_twin = grab((u32) sizeof(struct object_animation_controller));
        s_record = (MonitorRecord *) s_twin;
    } else {
        s_record = grab((u32) sizeof(MonitorRecord));
    }
    s_node = grab((u32) sizeof(ModelNode));
    s_rodata = grab((u32) sizeof(union ModelRoData));
    s_rwdata = grab((u32) sizeof(union ModelRwData));
    s_vertices = grab(4 * (u32) sizeof(Vertex));
    s_cmds = grab(8 * (u32) sizeof(SlMonitorWord));
    s_model = grab((u32) sizeof(struct Model));
    if (!s_record || !s_node || !s_rodata || !s_rwdata || !s_vertices ||
        !s_cmds || !s_model) {
        return 0;
    }

    s_node->Opcode = MODELNODE_OPCODE_DLCOLLISION;
    s_node->Data = s_rodata;
    s_rodata->DisplayListCollisions.Vertices = s_vertices;
    s_rodata->DisplayListCollisions.numVertices = 4;
    for (i = 0; i < 4; i++) {
        s_vertices[i].coord.x = (s16) i;
        s_vertices[i].coord.y = (s16) (i + 1);
        s_vertices[i].coord.z = (s16) (i + 2);
    }

    s_record->cmdlist = s_cmds;
    s_record->offset = 0;
    s_record->pause60 = 0;
    s_record->xscale = 1.0f;
    s_record->yscale = 1.0f;
    s_record->xmid = 0.5f;
    s_record->ymid = 0.5f;
    s_record->red = 0xFF;
    s_record->green = 0xFF;
    s_record->blue = 0xFF;
    s_record->alpha = 0xFF;
    s_cmds[0] = TVCMD_YIELD;
    return 1;
}

/* the command list the loop walks: TVCMD_SETTEXTURE n, then yield. This is
 * the numeric writer, and the conversion is the object's own. */
void fx_cmd_settexture(s32 n)
{
    s_cmds[0] = TVCMD_SETTEXTURE;
    s_cmds[1] = (SlMonitorWord) n;
    s_cmds[2] = TVCMD_YIELD;
    s_record->offset = 0;
}

/* the pointer writer: the object's own setter, called as gunfire.c calls it */
void fx_store_pointer(void *entry)
{
    save_img_index_to_obj_ani_slot(s_record, entry);
}

unsigned long long fx_slot_raw(void)
{
    return (unsigned long long) (uintptr_t) s_record->tconfig;
}

void *fx_record(void) { return s_record; }

/* the twin written through ITS OWN layout, as write_monitor_ani_control_blocks
 * writes the three standalone controllers, with a marker in every field the
 * MonitorRecord view reads back */
s32 fx_twin_write_markers(void *cmdlist)
{
    if (!s_twin) return 0;
    s_twin->ptranimation = cmdlist;
    s_twin->offsettocurcmd = 0x1234;
    s_twin->waitcounter = 0xFFFF;
    s_twin->imagenum = 0;
    s_twin->rotation = 2.5f;
    s_twin->curredcomponant = 0x11;
    s_twin->startcolorshift = 7.5f;
    return 1;
}

/* the same object read back through MonitorRecord *, which is how every
 * consumer of the three controllers reaches them */
s32 fx_twin_view(void **cmdlist, s32 *offset, s32 *pause60,
                 unsigned long long *slot, f32 *rot, s32 *red, f32 *colfrac)
{
    MonitorRecord *m = (MonitorRecord *) s_twin;

    if (!s_twin) return 0;
    *cmdlist = m->cmdlist;
    *offset = m->offset;
    *pause60 = m->pause60;
    *slot = (unsigned long long) (uintptr_t) m->tconfig;
    *rot = m->rot;
    *red = m->red;
    *colfrac = m->colfrac;
    return 1;
}

/* the real consumer */
s32 fx_run(void)
{
    Gfx *end;
    s32 i;

    for (i = 0; i < GDL_WORDS; i++) {
        s_gdl[i].words.w0 = 0;
        s_gdl[i].words.w1 = 0;
    }
    end = process_monitor_animation_microcode(s_model, s_node, s_record,
                                              s_gdl, 0, 1);
    return (s32) (end - s_gdl);
}

void *fx_seen_tconfig(void) { return s_tex_tconfig; }
s32 fx_seen_calls(void) { return s_tex_calls; }
s32 fx_seen_w(void) { return s_tex_w; }
s32 fx_seen_h(void) { return s_tex_h; }
s32 fx_dyn_calls(void) { return s_dyn_calls; }
