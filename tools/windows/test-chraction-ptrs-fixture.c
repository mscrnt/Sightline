/* The half of tools/windows/test-chraction-ptrs.c that needs the game's own
 * struct layouts, built with the game's headers and flags by
 * test-chraction-ptrs.ps1: the character, prop and weapon records
 * (bondtypes.h), the hit-reaction table (chr.h) and the firing-animation
 * tables chraction.c indexes. chr.c, which owns g_HitReactionTable and
 * g_AiReactionSpeed, is not linked: they are defined here. The firing tables
 * D_80030078/D_80030660 are the link's zeroed placeholders. */
#include <ultra64.h>
#include "bondconstants.h"
#include "bondtypes.h"
#include "chr.h"

f32 g_AiReactionSpeed = 1.0f;

/* one flinch entry per row the scenarios hit; struck_anim is a marker the
 * driver recognises (row number + 1), never dereferenced: endframe >= 0
 * keeps triggered_on_shot_hit off the frame-count read */
static struct StruckAnim s_flinch[16];

struct ChrHitReaction g_HitReactionTable[] = {
    {0x0}, {0x1}, {0x2}, {0x3}, {0x4}, {0x5}, {0x6}, {0x7},
    {0x8}, {0x9}, {0xA}, {0xB}, {0xC}, {0xD}, {0xE}, {0xF},
    {-1},
};

void fx_hit_table(void)
{
    int i;
    for (i = 0; i < 16; i++) {
        s_flinch[i].struck_anim = (void *) (SL_HOST_ADDR) (i + 1);
        s_flinch[i].flip = 0;
        s_flinch[i].speed = 0.5f;
        s_flinch[i].endframe = 10.0f;
        g_HitReactionTable[i].flinchAnims = &s_flinch[i];
        g_HitReactionTable[i].flinchAnimCount = 1;
    }
}

/* the address of row `i`, as the game computes it */
void *fx_hit_row(int i) { return &g_HitReactionTable[i]; }

/* a character with a model and a non-viewer prop, alive (damage < maxdamage) */
void *fx_chr(void *(*alloc)(unsigned int bytes))
{
    ChrRecord *chr = alloc(sizeof(ChrRecord));
    chr->model = alloc(sizeof(Model));
    chr->prop = alloc(sizeof(PropRecord));
    chr->prop->type = PROP_TYPE_CHR;
    chr->prop->chr = chr;
    chr->damage = 0.0f;
    chr->maxdamage = 4.0f;
    chr->actiontype = ACT_STAND;
    return chr;
}

unsigned int fx_prop_bytes(void) { return sizeof(PropRecord); }

/* a weapon prop built at `at` (the driver chooses the address); the union
 * points at a record big enough to be read as the weapon (weaponIsOneHanded)
 * and as a ChrRecord (the attack-init loops read act_*.attack_item through
 * ->chr) */
void *fx_weapon_prop(void *at, void *(*alloc)(unsigned int bytes))
{
    PropRecord *p = at;
    unsigned int n = sizeof(ChrRecord) > sizeof(WeaponObjRecord) ? sizeof(ChrRecord) : sizeof(WeaponObjRecord);
    p->type = PROP_TYPE_WEAPON;
    p->voidp = alloc(n);
    return p;
}

int fx_actiontype(void *c) { return ((ChrRecord *) c)->actiontype; }
int fx_walk_side(void *c, int i) { return ((ChrRecord *) c)->act_attackwalk.unk48[i]; }
int fx_roll_side(void *c, int i) { return ((ChrRecord *) c)->act_attackroll.unk38[i]; }

/* index of the firing-animation entry the action chose, in its table */
int fx_walk_anim(void *c) { return (int) (((ChrRecord *) c)->act_attackwalk.animfloats - D_80030660); }
int fx_roll_anim(void *c) { return (int) (((ChrRecord *) c)->act_attackroll.animfloats - D_80030078); }
