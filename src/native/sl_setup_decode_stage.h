#ifndef SL_SETUP_DECODE_STAGE_H
#define SL_SETUP_DECODE_STAGE_H

#include "sl_setup_decode_paths.h"
#include "sl_setup_decode_refs.h"
#include "sl_setup_decode_pads.h"
#include "sl_setup_decode_intro.h"
#include "sl_setup_prop_sequence.h"

enum SlSetupStageCount {
    SL_STAGE_WAYPOINTS,
    SL_STAGE_WAYPOINT_IDS,
    SL_STAGE_WAYGROUPS,
    SL_STAGE_WAYGROUP_IDS,
    SL_STAGE_PATHS,
    SL_STAGE_PATH_IDS,
    SL_STAGE_AILISTS,
    SL_STAGE_PADS,
    SL_STAGE_BOUNDPADS,
    SL_STAGE_PADNAMES,
    SL_STAGE_BOUNDPADNAMES,
    SL_STAGE_INTRO,
    SL_STAGE_CREDITS,
    SL_STAGE_PROPS,
    SL_STAGE_COUNT
};

typedef struct SlSetupNativeStagePlan {
    size_t counts[SL_STAGE_COUNT];
    size_t arena_bytes;
} SlSetupNativeStagePlan;

typedef struct SlSetupNativeStage {
    SlSetupNativeStagePlan plan;
    unsigned char *file;
    size_t file_bytes;
    SlSetupHostWaypoint *waypoints;
    signed int *waypoint_ids;
    SlSetupHostWaygroup *waygroups;
    signed int *waygroup_ids;
    SlSetupHostPath *paths;
    signed int *path_ids;
    SlSetupHostAIList *ailists;
    SlSetupHostPad *pads;
    SlSetupHostBoundPad *boundpads;
    SlSetupHostName *padnames;
    SlSetupHostName *boundpadnames;
    SlSetupIntroSequence intro;
    SlSetupHostCredits *credits;
    SlSetupPropWireRef *prop_refs;
    SlSetupPropSequence props;
} SlSetupNativeStage;

/* The file must outlive the stage, because scripts, pad links, and names point
 * into it. No decoder writes to its file bytes. The arena is caller-owned and
 * pointer-aligned; on game builds it should come from the stage memory bank. */
int sl_setup_native_stage_plan(const unsigned char *data, size_t bytes,
                               SlSetupNativeStagePlan *plan);
int sl_setup_native_stage_decode(unsigned char *data, size_t bytes,
                                 void *arena, size_t arena_bytes,
                                 SlSetupNativeStage *stage);

#endif
