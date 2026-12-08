/* The half of tools/windows/test-patrol-path.c that needs the game's own
 * struct layouts, built with the game's headers and flags by
 * test-patrol-path.ps1: the stage setup's patrol-path, waypoint and pad
 * tables (bondtypes.h, "Paths/path dissection.txt"), the character and prop
 * records, and an AI list in the game's command encoding (aicommands2.h).
 * chrprop.c, which owns g_CurrentSetup, is not linked: its storage is the
 * link's zeroed placeholder, filled here. */
#include <ultra64.h>
#include "bondconstants.h"
#include "bondtypes.h"
#include "bondaicommands.h"
#include "chrai.h"

#define NPATHS 3

/* the stage's patrol-path table built at `at` (NPATHS records then the
 * waypoints == NULL terminator, so record i lies at at + i * sizeof);
 * every path walks waypoints 0 then 1, which sit on pads 0 and 1 */
void *fx_setup(void *at, void *(*alloc)(unsigned int bytes))
{
    PathRecord *paths = at;
    s32 *ids = alloc(3 * sizeof(s32));
    int i;
    ids[0] = 0; ids[1] = 1; ids[2] = -1;
    for (i = 0; i < NPATHS; i++) {
        paths[i].waypoints = ids;
        paths[i].ID = (u8) i;
        paths[i].isLoop = 0;
        paths[i].len = 2;
    }
    paths[NPATHS].waypoints = NULL;
    g_CurrentSetup.patrolpaths = paths;
    g_CurrentSetup.pathwaypoints = alloc(2 * sizeof(waypoint));
    g_CurrentSetup.pathwaypoints[0].padID = 0;
    g_CurrentSetup.pathwaypoints[1].padID = 1;
    g_CurrentSetup.pads = alloc(2 * sizeof(PadRecord));
    g_CurrentSetup.pads[1].pos.f[0] = 100.0f;
    return paths;
}

unsigned int fx_path_bytes(void) { return sizeof(PathRecord); }
unsigned int fx_table_bytes(void) { return (NPATHS + 1) * sizeof(PathRecord); }
int fx_prop_type_chr(void) { return PROP_TYPE_CHR; }

/* a standing guard, on screen (so set_actor_on_path skips the room
 * search), whose AI list is: start patrol `path_id`, yield */
void *fx_guard(int path_id, void *(*alloc)(unsigned int bytes))
{
    ChrRecord *chr = alloc(sizeof(ChrRecord));
    u8 *list = alloc(16);
    chr->model = alloc(sizeof(Model));
    chr->prop = alloc(sizeof(PropRecord));
    chr->prop->type = PROP_TYPE_CHR;
    chr->prop->chr = chr;
    chr->prop->flags = PROPFLAG_ONSCREEN;
    chr->actiontype = ACT_STAND;
    list[0] = AI_StartPatrol;
    list[1] = (u8) path_id;
    list[2] = AI_Yield;
    chr->ailist = (void *) list;
    chr->aioffset = 0;
    return chr;
}

int fx_actiontype(void *c) { return ((ChrRecord *) c)->actiontype; }
int fx_act_patrol(void) { return ACT_PATROL; }
void *fx_patrol_path(void *c) { return ((ChrRecord *) c)->act_patrol.path; }
int fx_aioffset(void *c) { return ((ChrRecord *) c)->aioffset; }
