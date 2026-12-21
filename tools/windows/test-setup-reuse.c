#include <stdio.h>
#include <ultra64.h>
#include <bondtypes.h>
#include "chrai.h"
#include "loadobjectmodel.h"
#include "model.h"
#include "sl_setup_prop_sequence.h"

stagesetup g_CurrentSetup;

bool modelmgrCanSlotFitRwdata(Model *modelslot, ModelFileHeader *modeldef)
{
    return TRUE;
}

int main(void)
{
    union { void *align; unsigned char bytes[512]; } records[3] = {{0}};
    SlSetupPropSequence sequence;
    ObjectRecord *offscreen = NULL;
    ObjectRecord *any = NULL;

    ((PropDefHeaderRecord *)records[0].bytes)->type = PROPDEF_GUARD;
    ((PropDefHeaderRecord *)records[1].bytes)->type = PROPDEF_COLLECTABLE;
    ((PropDefHeaderRecord *)records[2].bytes)->type = PROPDEF_END;
    if (sl_setup_prop_sequence_bind(&sequence, records, sizeof(records[0]), 3) != 0)
        return 1;
    g_CurrentSetup.propDefs = (PropDefHeaderRecord *)records[0].bytes;
    setupPropBindSequence(&sequence);

    if (setupFindObjForReuse(PROPDEF_COLLECTABLE, &offscreen, &any,
                             FALSE, FALSE, NULL) != (ObjectRecord *)records[1].bytes)
        return 2;
    if (setupFindObjForReuse(PROPDEF_HAT, &offscreen, &any,
                             FALSE, FALSE, NULL) != NULL)
        return 3;
    if (offscreen != NULL || any != NULL)
        return 4;
    puts("setup reuse: OK");
    return 0;
}
