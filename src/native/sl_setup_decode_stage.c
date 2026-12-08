#include "sl_setup_decode_stage.h"

#include <string.h>

/* Arena regions are pointer-aligned even when the underlying record is only
 * word-aligned. The same reserve order is used in plan and decode. */
static int sl_stage_reserve(size_t *used, size_t count, size_t item_size)
{
    size_t align = sizeof(void *);
    size_t pad;
    if (!count) {
        return 0;
    }
    pad = (align - (*used % align)) % align;
    if (*used > (size_t) -1 - pad ||
        count > ((size_t) -1 - *used - pad) / item_size) {
        return -1;
    }
    *used += pad + count * item_size;
    return 0;
}

static int sl_stage_layout(const SlSetupNativeStagePlan *plan,
                           SlSetupNativeStage *stage, unsigned char *arena)
{
    size_t used = 0;
    size_t count;
    size_t size;
    unsigned int kind;
    void *location;
    unsigned int i;

    for (i = 0; i < 15; i++) {
        kind = i == 14 ? SL_STAGE_PROPS : i;
        count = plan->counts[kind];
        switch (i) {
        case 0: size = sizeof(SlSetupHostWaypoint); break;
        case 1: case 3: case 5: size = sizeof(signed int); break;
        case 2: size = sizeof(SlSetupHostWaygroup); break;
        case 4: size = sizeof(SlSetupHostPath); break;
        case 6: size = sizeof(SlSetupHostAIList); break;
        case 7: size = sizeof(SlSetupHostPad); break;
        case 8: size = sizeof(SlSetupHostBoundPad); break;
        case 9: case 10: size = sizeof(SlSetupHostName); break;
        case 11: size = sl_setup_intro_native_stride(); break;
        case 12: size = sizeof(SlSetupHostCredits); break;
        case 13: size = sizeof(SlSetupPropWireRef); break;
        default: size = sl_setup_prop_native_stride(); break;
        }
        if (sl_stage_reserve(&used, count, size) < 0) {
            return -1;
        }
        location = count ? arena + used - count * size : 0;
        switch (i) {
        case 0: stage->waypoints = location; break;
        case 1: stage->waypoint_ids = location; break;
        case 2: stage->waygroups = location; break;
        case 3: stage->waygroup_ids = location; break;
        case 4: stage->paths = location; break;
        case 5: stage->path_ids = location; break;
        case 6: stage->ailists = location; break;
        case 7: stage->pads = location; break;
        case 8: stage->boundpads = location; break;
        case 9: stage->padnames = location; break;
        case 10: stage->boundpadnames = location; break;
        case 11: stage->intro.records = location; break;
        case 12: stage->credits = location; break;
        case 13: stage->prop_refs = location; break;
        case 14: stage->props.records = location; break;
        }
    }
    return used == plan->arena_bytes ? 0 : -1;
}

int sl_setup_native_stage_plan(const unsigned char *data, size_t bytes,
                               SlSetupNativeStagePlan *plan)
{
    SlSetupWireHeader header;
    size_t ignored_intro_words;
    size_t used = 0;
    unsigned int i;
    const size_t sizes[15] = {
        sizeof(SlSetupHostWaypoint), sizeof(signed int),
        sizeof(SlSetupHostWaygroup), sizeof(signed int),
        sizeof(SlSetupHostPath), sizeof(signed int),
        sizeof(SlSetupHostAIList), sizeof(SlSetupHostPad),
        sizeof(SlSetupHostBoundPad), sizeof(SlSetupHostName),
        sizeof(SlSetupHostName), 0, sizeof(SlSetupHostCredits),
        sizeof(SlSetupPropWireRef), 0
    };
    if (!plan || sl_setup_wire_header(data, bytes, &header) < 0) {
        return -1;
    }
    memset(plan, 0, sizeof(*plan));
    if (sl_setup_waypoints_measure(data, bytes, &header,
        &plan->counts[SL_STAGE_WAYPOINTS], &plan->counts[SL_STAGE_WAYPOINT_IDS]) < 0 ||
        sl_setup_waygroups_measure(data, bytes, &header,
        &plan->counts[SL_STAGE_WAYGROUPS], &plan->counts[SL_STAGE_WAYGROUP_IDS]) < 0 ||
        sl_setup_paths_measure(data, bytes, &header,
        &plan->counts[SL_STAGE_PATHS], &plan->counts[SL_STAGE_PATH_IDS]) < 0 ||
        sl_setup_ai_lists_measure(data, bytes, &header,
        &plan->counts[SL_STAGE_AILISTS]) < 0 ||
        sl_setup_pads_measure(data, bytes, &header, 6,
        &plan->counts[SL_STAGE_PADS]) < 0 ||
        sl_setup_pads_measure(data, bytes, &header, 7,
        &plan->counts[SL_STAGE_BOUNDPADS]) < 0 ||
        sl_setup_names_measure(data, bytes, &header, 8,
        &plan->counts[SL_STAGE_PADNAMES]) < 0 ||
        sl_setup_names_measure(data, bytes, &header, 9,
        &plan->counts[SL_STAGE_BOUNDPADNAMES]) < 0 ||
        sl_setup_intro_measure(data, bytes, &header,
        &plan->counts[SL_STAGE_INTRO], &ignored_intro_words) < 0 ||
        sl_setup_intro_credits_measure(data, bytes, &header,
        &plan->counts[SL_STAGE_CREDITS]) < 0 ||
        sl_setup_prop_wire_refs(data, bytes, &header, 0, 0,
        &plan->counts[SL_STAGE_PROPS]) < 0) {
        return -1;
    }
    for (i = 0; i < 15; i++) {
        unsigned int kind = i == 14 ? SL_STAGE_PROPS : i;
        size_t size = i == 11 ? sl_setup_intro_native_stride() :
                      i == 14 ? sl_setup_prop_native_stride() : sizes[i];
        if (sl_stage_reserve(&used, plan->counts[kind], size) < 0) {
            return -1;
        }
    }
    plan->arena_bytes = used;
    return 0;
}

int sl_setup_native_stage_decode(unsigned char *data, size_t bytes,
                                 void *arena, size_t arena_bytes,
                                 SlSetupNativeStage *stage)
{
    SlSetupNativeStagePlan plan;
    SlSetupWireHeader header;
    size_t count;
    if (!stage || !arena || ((size_t) arena % sizeof(void *)) != 0 ||
        sl_setup_native_stage_plan(data, bytes, &plan) < 0 ||
        arena_bytes < plan.arena_bytes ||
        sl_setup_wire_header(data, bytes, &header) < 0) {
        return -1;
    }
    memset(stage, 0, sizeof(*stage));
    stage->plan = plan;
    stage->file = data;
    stage->file_bytes = bytes;
    if (sl_stage_layout(&plan, stage, (unsigned char *) arena) < 0 ||
        sl_setup_waypoints_decode(data, bytes, &header, stage->waypoints,
            plan.counts[SL_STAGE_WAYPOINTS], stage->waypoint_ids,
            plan.counts[SL_STAGE_WAYPOINT_IDS]) < 0 ||
        sl_setup_waygroups_decode(data, bytes, &header, stage->waygroups,
            plan.counts[SL_STAGE_WAYGROUPS], stage->waygroup_ids,
            plan.counts[SL_STAGE_WAYGROUP_IDS]) < 0 ||
        sl_setup_paths_decode(data, bytes, &header, stage->paths,
            plan.counts[SL_STAGE_PATHS], stage->path_ids,
            plan.counts[SL_STAGE_PATH_IDS]) < 0 ||
        sl_setup_ai_lists_decode(data, bytes, &header, stage->ailists,
            plan.counts[SL_STAGE_AILISTS]) < 0 ||
        sl_setup_pads_decode(data, bytes, &header, stage->pads,
            plan.counts[SL_STAGE_PADS]) < 0 ||
        sl_setup_boundpads_decode(data, bytes, &header, stage->boundpads,
            plan.counts[SL_STAGE_BOUNDPADS]) < 0 ||
        sl_setup_names_decode(data, bytes, &header, 8, stage->padnames,
            plan.counts[SL_STAGE_PADNAMES]) < 0 ||
        sl_setup_names_decode(data, bytes, &header, 9, stage->boundpadnames,
            plan.counts[SL_STAGE_BOUNDPADNAMES]) < 0) {
        return -1;
    }
    if (plan.counts[SL_STAGE_INTRO] &&
        sl_setup_intro_sequence_decode(data, bytes, &header, &stage->intro,
            stage->intro.records, sl_setup_intro_native_stride(),
            plan.counts[SL_STAGE_INTRO]) < 0) {
        return -1;
    }
    if (sl_setup_intro_credits_decode(data, bytes, &header, stage->credits,
            plan.counts[SL_STAGE_CREDITS]) < 0) {
        return -1;
    }
    if (plan.counts[SL_STAGE_PROPS]) {
        if (sl_setup_prop_wire_refs(data, bytes, &header, stage->prop_refs,
                plan.counts[SL_STAGE_PROPS], &count) < 0 ||
            count != plan.counts[SL_STAGE_PROPS] ||
            sl_setup_prop_sequence_bind(&stage->props, stage->props.records,
                sl_setup_prop_native_stride(), count) < 0 ||
            sl_setup_prop_sequence_decode_known(data, bytes, stage->prop_refs,
                count, &stage->props) < 0) {
            return -1;
        }
    }
    return 0;
}
