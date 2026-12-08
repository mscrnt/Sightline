/* The half of tools/windows/test-title-intro.c that needs the game's own struct
 * layouts, built with the game's headers and flags by test-title-intro.ps1:
 * the ModelAnimation frame count (bondtypes.h) and the two model instances
 * the gun-barrel intro sets up (Model, ModelFileHeader), which chr.c and the
 * model manager would supply. The animation table itself comes from the
 * game's own initanitable.o. */
#include <ultra64.h>
#include "bondconstants.h"
#include "bondtypes.h"

static Model *s_chr, *s_gun;

static Model *fake_model(void *(*alloc)(unsigned int bytes))
{
    Model *m = alloc(sizeof(Model));
    m->obj = alloc(sizeof(ModelFileHeader));
    m->obj->Switches = alloc(8 * sizeof(m->obj->Switches[0]));
    m->obj->numMatrices = 0;
    return m;
}

void fx_models(void *(*alloc)(unsigned int bytes))
{
    s_chr = fake_model(alloc);
    s_gun = fake_model(alloc);
}

void *fx_model(int gun) { return gun ? s_gun : s_chr; }
void *fx_attached(int gun) { return gun ? (void *) s_gun->attachedto : NULL; }
void *fx_attached_node(int gun) { return gun ? (void *) s_gun->attachedto_objinst : NULL; }
void *fx_switch(int gun, int i) { return (gun ? s_gun : s_chr)->obj->Switches[i]; }
void fx_set_switch(int gun, int i, void *node) { (gun ? s_gun : s_chr)->obj->Switches[i] = node; }
unsigned int fx_vtx_bytes(void) { return sizeof(struct s_display_list_something); }
unsigned int fx_anim_frames(void *anim) { return ((struct ModelAnimation *) anim)->unk04; }

/* chr.c and the model manager: the two instances initializeGunBarrelIntro asks for */
Model *setup_chr_instance(s32 body, s32 head, void *bodyheader, void *headheader, s32 arg4) { return s_chr; }
Model *modelmgrInstantiateModel(void *header) { return s_gun; }
