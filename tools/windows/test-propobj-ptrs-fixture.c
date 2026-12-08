/* The half of tools/windows/test-propobj-ptrs.c that needs the game's own
 * struct layouts and prototypes, built with the game's headers and flags by
 * test-propobj-ptrs.ps1: ShotData and its BulletHit array, ModelNode, and the
 * call into chrpropAddBulletHit.
 *
 * The call is made HERE, not in the driver, because the node argument's width
 * is the thing under test: this file sees chr.h's own prototype, so a tree
 * whose prototype says `s32` truncates in the caller exactly as the game would,
 * and a tree that says SL_HOST_ADDR passes the whole address. The .ps1's
 * -HeaderRoot builds this file against another tree's headers so a mutant's
 * caller and callee agree.
 *
 * fx_consumer_eq reproduces the shape of the two readers of the field
 * (propobj.c:10151 and :10175, the door's Switches[3] and the CCTV glass'
 * Switches[1]): a whole-pointer compare against a ModelNode the model owns. */
#include <ultra64.h>
#include "bondconstants.h"
#include "bondtypes.h"
#include "chr.h"

unsigned int fx_shotdata_bytes(void) { return sizeof(ShotData); }
unsigned int fx_node_bytes(void) { return sizeof(ModelNode); }
unsigned int fx_hit_slots(void) { return ARRAYCOUNT(((ShotData *) 0)->hits); }

/* a zeroed shot with no hits recorded and an unweighted penetration budget */
void *fx_shotdata(void *at)
{
    ShotData *s = at;
    bzero(s, sizeof(*s));
    s->weapon = ITEM_WPPK;
    s->maxdist = 1.0e9f;
    return s;
}

/* a ModelNode at an address the driver chooses */
void *fx_node(void *at)
{
    ModelNode *n = at;
    bzero(n, sizeof(*n));
    n->Opcode = 0x18;
    return n;
}

/* record one hit through the game's own object. node_in is the display-list
 * node the hit scan found - propobj.c:9959's `hitnode`. */
void fx_add_hit(void *shot, void *prop, f32 dist, s32 hitpart, void *node,
                s32 room, void *node_in, void *model)
{
    struct HitThing thing;

    bzero(&thing, sizeof(thing));
    chrpropAddBulletHit((ShotData *) shot, (PropRecord *) prop, dist, hitpart,
                        (ModelNode *) node, &thing, room,
                        (SL_HOST_ADDR) node_in, (Model *) model, FALSE, FALSE);
}

/* the field as stored, at the whole width the struct declares */
void *fx_hit_unk44(void *shot, s32 i) { return ((ShotData *) shot)->hits[i].unk44; }
void *fx_hit_node(void *shot, s32 i) { return ((ShotData *) shot)->hits[i].node; }
void *fx_hit_prop(void *shot, s32 i) { return ((ShotData *) shot)->hits[i].prop; }
void *fx_hit_model(void *shot, s32 i) { return ((ShotData *) shot)->hits[i].model; }
s32 fx_hit_room(void *shot, s32 i) { return ((ShotData *) shot)->hits[i].room; }
f32 fx_hit_dist(void *shot, s32 i) { return ((ShotData *) shot)->hits[i].dist; }
s32 fx_hit_part(void *shot, s32 i) { return ((ShotData *) shot)->hits[i].hitpart; }

/* propobj.c:10151 / :10175 - does this hit name the model's switch node? */
s32 fx_consumer_eq(void *shot, s32 i, void *switchnode)
{
    BulletHit *hit = &((ShotData *) shot)->hits[i];
    return hit->unk44 == (ModelNode *) switchnode;
}
