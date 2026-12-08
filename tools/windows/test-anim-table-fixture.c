/* The half of tools/windows/test-anim-table.c that needs the game's own struct
 * layouts, built with the game's headers and flags by test-anim-table.ps1:
 * the player record (struct player, bondview.h), the prop and character
 * records playerTick reads, the firing tables (chr.h), the Bond head setup
 * (bondhead.h), the ModelAnimation frame count (bondtypes.h). The objects
 * that own these globals (player.c, bondview.c, bondhead.c) are not linked:
 * their storage is the link's zeroed placeholders, filled here. */
#include <ultra64.h>
#include "bondconstants.h"
#include "bondtypes.h"
#include "bondview.h"
#include "chr.h"
#include "bondhead.h"
#include "player.h"

extern s32 g_PlayerTickCount;
extern s32 g_bondviewBondDeathAnimationsCount;
extern s32 g_bondviewBondDeathAnimations[];
extern struct firing_anim_struct firing_animation_groups[][6];

static PropRecord *s_prop;

static Model *fake_model(void *(*alloc)(unsigned int bytes))
{
    Model *m = alloc(sizeof(Model));
    m->obj = alloc(sizeof(ModelFileHeader));
    m->obj->Switches = alloc(8 * sizeof(m->obj->Switches[0]));
    return m;
}

/* two players: 0 is the viewer, 1 the remote body playerTick animates */
void *fx_players(void *(*alloc)(unsigned int bytes))
{
    int i;
    ChrRecord *chr;
    for (i = 0; i < 2; i++) {
        g_playerPointers[i] = alloc(sizeof(struct player));
        g_playerPointers[i]->bodyModel = fake_model(alloc);
        g_playerPointers[i]->cameramode = 0;
    }
    g_CurrentPlayer = g_playerPointers[0];
    s_prop = alloc(sizeof(PropRecord));
    chr = alloc(sizeof(ChrRecord));
    chr->model = fake_model(alloc);
    s_prop->chr = chr;
    g_PlayerTickCount = 5;
    return s_prop;
}

void fx_bonddead(int dead) { g_playerPointers[1]->bonddead = dead; }
intptr_t fx_cur_anim(void) { return (intptr_t) g_playerPointers[1]->players_cur_animation; }
void fx_set_cur_anim(intptr_t a) { g_playerPointers[1]->players_cur_animation = a; }
void *fx_head_model(void) { return PLAYER_HEAD_MODEL(g_CurrentPlayer); }
void *fx_body_model(void) { return g_playerPointers[1]->bodyModel; }

void fx_deaths(unsigned int off0, unsigned int off1)
{
    g_bondviewBondDeathAnimations[0] = off0;
    g_bondviewBondDeathAnimations[1] = off1;
    g_bondviewBondDeathAnimationsCount = 2;
}

/* firing_animation_groups[group][sub]: a firing table whose first entry's
 * anim union holds `resolved` (what initResolveAnimGroupTable stores), and
 * the group's own animation offset */
void *fx_firing(void *(*alloc)(unsigned int bytes), int group, int sub, void *resolved, unsigned int anim_off)
{
    struct weapon_firing_animation_table *t = NULL;
    if (resolved != NULL) {
        t = alloc(2 * sizeof(*t));
        t[0].anim.anim = resolved;
    }
    firing_animation_groups[group][sub].pointer = t;
    firing_animation_groups[group][sub].anim = anim_off;
    firing_animation_groups[group][sub].x = 1.0f;
    firing_animation_groups[group][sub].y = 0.0f;
    firing_animation_groups[group][sub].z = -1.0f;
    return t;
}

void fx_bond_moves(unsigned int off0, unsigned int off1)
{
    g_BondMoveAnimationSetup[0].anim_id = off0;
    g_BondMoveAnimationSetup[0].loopframe = 0.0f;
    g_BondMoveAnimationSetup[0].endframe = 1.0f;
    g_BondMoveAnimationSetup[1].anim_id = off1;
    g_BondMoveAnimationSetup[1].loopframe = 0.0f;
    g_BondMoveAnimationSetup[1].endframe = 1.0f;
}

unsigned int fx_anim_frames(void *anim) { return ((struct ModelAnimation *) anim)->unk04; }
void *fx_anim_bits(void *anim, int stream)
{
    struct ModelAnimation *a = anim;
    return stream ? (void *) a->bitStream : (void *) a->bitDescriptors;
}
