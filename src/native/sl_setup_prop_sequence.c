#include "sl_setup_prop_sequence.h"
#include "sl_setup_decode_objects.h"

#include <stdint.h>
#include <string.h>

typedef union SlSetupNativePropSlot {
    SlSetupHostObject object;
    SlSetupHostDoor door;
    SlSetupHostGuard guard;
    SlSetupHostWeapon weapon;
    SlSetupHostTag tag;
    SlSetupHostMultiMonitor multi_monitor;
    SlSetupHostCCTV cctv;
    SlSetupHostAutogun autogun;
    SlSetupHostVehicle vehicle;
    SlSetupHostAircraft aircraft;
    SlSetupHostTank tank;
    SlSetupHostRename rename;
    SlSetupHostSafeLink safe_link;
    SlSetupHostObjectiveDeposit objective_deposit;
} SlSetupNativePropSlot;

size_t sl_setup_prop_native_stride(void)
{
    return sizeof(SlSetupNativePropSlot);
}

int sl_setup_prop_wire_refs(const unsigned char *data, size_t bytes,
                            const SlSetupWireHeader *header,
                            SlSetupPropWireRef *refs, size_t capacity,
                            size_t *count)
{
    SlSetupWireCursor cursor;
    size_t start;
    size_t end;
    size_t n = 0;
    int present;

    if (!data || !header || !count || (!refs && capacity != 0)) {
        return -1;
    }
    present = sl_setup_wire_section_span(header, bytes, 3, &start, &end);
    if (present < 0) {
        return -1;
    }
    if (present == 0) {
        *count = 0;
        return 0;
    }
    cursor.data = data;
    cursor.bytes = end;
    cursor.offset = start;
    for (;;) {
        const unsigned char *record;
        unsigned int type;
        unsigned int words;
        size_t offset = cursor.offset;
        int result = sl_setup_wire_next(&cursor, &record, &type, &words);
        if (result < 0 || n == (size_t) -1) {
            return -1;
        }
        if (refs) {
            if (n >= capacity) {
                return -1;
            }
            refs[n].offset = offset;
            refs[n].type = result == 0 ? SL_SETUP_WIRE_END_TYPE : type;
            refs[n].words = result == 0 ? 1 : words;
        }
        n++;
        if (result == 0) {
            if (cursor.offset != end) {
                return -1;
            }
            *count = n;
            return 0;
        }
    }
}

int sl_setup_prop_sequence_bind(SlSetupPropSequence *sequence, void *records,
                                size_t stride, size_t count)
{
    if (!sequence || (count && (!records || stride < 4 ||
                                stride % sizeof(void *) != 0 ||
                                (uintptr_t) records % sizeof(void *) != 0 ||
                                count > (size_t) -1 / stride))) {
        return -1;
    }
    sequence->records = records;
    sequence->stride = stride;
    sequence->count = count;
    return 0;
}

void *sl_setup_prop_sequence_at(const SlSetupPropSequence *sequence,
                                size_t index)
{
    if (!sequence || index >= sequence->count) {
        return 0;
    }
    return sequence->records + index * sequence->stride;
}

size_t sl_setup_prop_sequence_index(const SlSetupPropSequence *sequence,
                                    const void *record)
{
    uintptr_t base;
    uintptr_t address;
    size_t delta;

    if (!sequence || !sequence->records || !record || !sequence->stride) {
        return sequence ? sequence->count : 0;
    }
    base = (uintptr_t) sequence->records;
    address = (uintptr_t) record;
    if (address < base) {
        return sequence->count;
    }
    delta = (size_t) (address - base);
    if (delta >= sequence->count * sequence->stride ||
        delta % sequence->stride != 0) {
        return sequence->count;
    }
    return delta / sequence->stride;
}

void *sl_setup_prop_sequence_next(const SlSetupPropSequence *sequence,
                                  const void *record)
{
    size_t index = sl_setup_prop_sequence_index(sequence, record);
    if (!sequence || index >= sequence->count ||
        index + 1 >= sequence->count) {
        return 0;
    }
    return sl_setup_prop_sequence_at(sequence, index + 1);
}

int sl_setup_prop_sequence_decode_known(const unsigned char *data,
                                         size_t bytes,
                                         const SlSetupPropWireRef *refs,
                                         size_t ref_count,
                                         const SlSetupPropSequence *sequence)
{
    size_t i;

    if (!data || !refs || !sequence || !sequence->records ||
        sequence->count != ref_count || ref_count == 0 ||
        refs[ref_count - 1].type != SL_SETUP_WIRE_END_TYPE) {
        return -1;
    }
    for (i = 0; i < ref_count; i++) {
        size_t need;
        switch (refs[i].type) {
            case 1: need = sizeof(SlSetupHostDoor); break;
            case 3: case 5: case 12: case 17: case 36: case 42: case 43:
                need = sizeof(SlSetupHostObject); break;
            case 8: need = sizeof(SlSetupHostWeapon); break;
            case 9: need = sizeof(SlSetupHostGuard); break;
            case 4: need = sizeof(SlSetupHostKey); break;
            case 7: need = sizeof(SlSetupHostAmmoCrate); break;
            case 21: need = sizeof(SlSetupHostArmour); break;
            case 47: need = sizeof(SlSetupHostTintedGlass); break;
            case 20: need = sizeof(SlSetupHostMultiAmmo); break;
            case 10: need = sizeof(SlSetupHostMonitorObj); break;
            case 11: need = sizeof(SlSetupHostMultiMonitor); break;
            case 35: need = sizeof(SlSetupHostWatchText); break;
            case 2: need = sizeof(SlSetupHostDoorScale); break;
            case 18: need = sizeof(SlSetupHostGuardAttribute); break;
            case 46: need = sizeof(SlSetupHostCutscene); break;
            case 23: need = sizeof(SlSetupHostObjectiveStart); break;
            case 25: case 26: case 27: case 28: case 29:
                need = sizeof(SlSetupHostObjectiveValue); break;
            case 30: case 32: need = sizeof(SlSetupHostObjectiveCriteria); break;
            case 33: need = sizeof(SlSetupHostObjectiveDeposit); break;
            case 24: case 31: case 34: need = 4; break;
            case 14: case 19: case 38: need = sizeof(SlSetupHostLink); break;
            case 44: need = sizeof(SlSetupHostSafeLink); break;
            case 37: need = sizeof(SlSetupHostRename); break;
            case 6: need = sizeof(SlSetupHostCCTV); break;
            case 13: need = sizeof(SlSetupHostAutogun); break;
            case 39: need = sizeof(SlSetupHostVehicle); break;
            case 40: need = sizeof(SlSetupHostAircraft); break;
            case 45: need = sizeof(SlSetupHostTank); break;
            case 22: need = sizeof(SlSetupHostTag); break;
            case SL_SETUP_WIRE_END_TYPE: need = 4; break;
            default: return -2;
        }
        if (sequence->stride < need || refs[i].offset > bytes ||
            refs[i].words != sl_setup_wire_record_words(refs[i].type) ||
            refs[i].words > (bytes - refs[i].offset) / 4 ||
            (i + 1 == ref_count) !=
                (refs[i].type == SL_SETUP_WIRE_END_TYPE)) {
            return -1;
        }
        if (i + 1 < ref_count &&
            refs[i + 1].offset != refs[i].offset + refs[i].words * 4) {
            return -1;
        }
    }
    for (i = 0; i < ref_count; i++) {
        unsigned char *slot = sl_setup_prop_sequence_at(sequence, i);
        const unsigned char *wire = data + refs[i].offset;
        size_t wire_bytes = refs[i].words * 4;
        int result = 0;
        memset(slot, 0, sequence->stride);
        switch (refs[i].type) {
            case 1:
                result = sl_setup_door_decode(wire, wire_bytes,
                                               (SlSetupHostDoor *) slot);
                break;
            case 3: case 5: case 12: case 17: case 36: case 42: case 43:
                if (wire[3] != refs[i].type) return -1;
                result = sl_setup_object_common_decode(wire, wire_bytes,
                                                       (SlSetupHostObject *) slot);
                break;
            case 8:
                result = sl_setup_weapon_decode(wire, wire_bytes,
                                                 (SlSetupHostWeapon *) slot);
                break;
            case 9:
                result = sl_setup_guard_decode(wire, wire_bytes,
                                                (SlSetupHostGuard *) slot);
                break;
            case 4:
                result = sl_setup_key_decode(wire, wire_bytes,
                                              (SlSetupHostKey *) slot);
                break;
            case 7:
                result = sl_setup_ammo_crate_decode(wire, wire_bytes,
                                                     (SlSetupHostAmmoCrate *) slot);
                break;
            case 21:
                result = sl_setup_armour_decode(wire, wire_bytes,
                                                 (SlSetupHostArmour *) slot);
                break;
            case 47:
                result = sl_setup_tinted_glass_decode(wire, wire_bytes,
                                                       (SlSetupHostTintedGlass *) slot);
                break;
            case 20:
                result = sl_setup_multi_ammo_decode(wire, wire_bytes,
                                                     (SlSetupHostMultiAmmo *) slot);
                break;
            case 10:
                result = sl_setup_monitor_decode(wire, wire_bytes,
                                                  (SlSetupHostMonitorObj *) slot);
                break;
            case 11:
                result = sl_setup_multi_monitor_decode(wire, wire_bytes,
                                                        (SlSetupHostMultiMonitor *) slot);
                break;
            case 35:
                result = sl_setup_watch_text_decode(wire, wire_bytes,
                                                     (SlSetupHostWatchText *) slot);
                break;
            case 2:
                result = sl_setup_door_scale_decode(wire, wire_bytes,
                                                     (SlSetupHostDoorScale *) slot);
                break;
            case 18:
                result = sl_setup_guard_attribute_decode(wire, wire_bytes,
                                                           (SlSetupHostGuardAttribute *) slot);
                break;
            case 46:
                result = sl_setup_cutscene_decode(wire, wire_bytes,
                                                   (SlSetupHostCutscene *) slot);
                break;
            case 23:
                result = sl_setup_objective_start_decode(wire, wire_bytes,
                                                          (SlSetupHostObjectiveStart *) slot);
                break;
            case 25: case 26: case 27: case 28: case 29:
                result = sl_setup_objective_value_decode(wire, wire_bytes,
                                                          (SlSetupHostObjectiveValue *) slot);
                break;
            case 30: case 32:
                result = sl_setup_objective_criteria_decode(wire, wire_bytes,
                                                             (SlSetupHostObjectiveCriteria *) slot);
                break;
            case 33:
                result = sl_setup_objective_deposit_decode(wire, wire_bytes,
                                                            (SlSetupHostObjectiveDeposit *) slot);
                break;
            case 24: case 31: case 34:
                if (wire[3] != refs[i].type) return -1;
                slot[0] = wire[0];
                slot[1] = wire[1];
                slot[2] = wire[2];
                slot[3] = wire[3];
                break;
            case 14: case 19: case 38:
                result = sl_setup_link_decode(wire, wire_bytes,
                                               (SlSetupHostLink *) slot);
                break;
            case 44:
                result = sl_setup_safe_link_decode(wire, wire_bytes,
                                                    (SlSetupHostSafeLink *) slot);
                break;
            case 37:
                result = sl_setup_rename_decode(wire, wire_bytes,
                                                 (SlSetupHostRename *) slot);
                break;
            case 6:
                result = sl_setup_cctv_decode(wire, wire_bytes,
                                               (SlSetupHostCCTV *) slot);
                break;
            case 13:
                result = sl_setup_autogun_decode(wire, wire_bytes,
                                                  (SlSetupHostAutogun *) slot);
                break;
            case 39:
                result = sl_setup_vehicle_decode(wire, wire_bytes,
                                                  (SlSetupHostVehicle *) slot);
                break;
            case 40:
                result = sl_setup_aircraft_decode(wire, wire_bytes,
                                                   (SlSetupHostAircraft *) slot);
                break;
            case 45:
                result = sl_setup_tank_decode(wire, wire_bytes,
                                               (SlSetupHostTank *) slot);
                break;
            case 22:
                result = sl_setup_tag_decode(wire, wire_bytes,
                                              (SlSetupHostTag *) slot);
                break;
            case SL_SETUP_WIRE_END_TYPE:
                if (wire[3] != SL_SETUP_WIRE_END_TYPE) return -1;
                slot[3] = SL_SETUP_WIRE_END_TYPE;
                break;
        }
        if (result < 0) {
            return -1;
        }
    }
    return 0;
}
