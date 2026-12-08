#ifndef _LOADOBJECTMODEL_H_
#define _LOADOBJECTMODEL_H_
#include <ultra64.h>

s32                    getposstan(struct coord3d *arg0, StandTile *arg1, f32 arg2, struct coord3d *arg3, StandTile **arg4);
s32                    modelLoad(s32 modelid);
s32                    sizepropdef(struct PropDefHeaderRecord *pdef);
struct PropDefHeaderRecord *setupPropNext(struct PropDefHeaderRecord *pdef);
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8 && !defined(__sgi)
struct SlSetupPropSequence;
void                   setupPropBindSequence(const struct SlSetupPropSequence *sequence);
struct SlSetupIntroSequence;
struct SetupIntroEmpty;
void                   setupIntroBindSequence(const struct SlSetupIntroSequence *sequence,
                                              void *credits);
struct SetupIntroEmpty *setupIntroNext(struct SetupIntroEmpty *record);
void                  *setupIntroRelative(const void *record, s32 delta);
void                  *setupIntroCredits(void);
#define SL_SETUP_INTRO_ADVANCE(record, kind) setupIntroNext(record)
#else
#define SL_SETUP_INTRO_ADVANCE(record, kind) \
    ((struct SetupIntroEmpty *) ((s32) (record) + sizeof(struct kind)))
#endif
#ifndef __sgi
/* Natively declared so callers keep the whole returned pointer: called
 * without a declaration the result is an implicit int, and Win64 keeps only
 * its low half. Hidden from the cartridge build, whose source stays as it
 * was. */
struct ObjectRecord   *setupFindObjForReuse(s32 wanttype, struct ObjectRecord **offscreenobjptr,
                                            struct ObjectRecord **anyobjptr, bool musthaveprop,
                                            bool musthavemodel, struct ModelFileHeader *modeldef);
#endif
void                   setupUpdateObjectRoomPosition(struct ObjectRecord *);
struct ObjectRecord    *setupGetPtrToCommandByIndex(s32 index);
struct ObjectRecord    *setupCommandGetObject(s32 stageID, s32 index);
s32                    setupGetCommandIndexByProp(struct PropRecord *prop);
s32                    tagGetCommandIndex(struct ObjectRecord *arg0);

#endif
