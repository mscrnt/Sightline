/* Standalone check for the native common ObjectRecord prefix. */
#include "../../src/native/sl_setup_decode_objects.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "setup object check failed at line %d: %s\n", \
                __LINE__, #expr); \
        return 1; \
    } \
} while (0)

static void put32(unsigned char *p, unsigned int value)
{
    p[0] = (unsigned char) (value >> 24);
    p[1] = (unsigned char) (value >> 16);
    p[2] = (unsigned char) (value >> 8);
    p[3] = (unsigned char) value;
}

int main(void)
{
    unsigned char record[0x80];
    SlSetupHostObject object;
    SlSetupHostGuard guard;
    SlSetupHostWeapon weapon;
    SlSetupHostDoor door;
    SlSetupHostTag tag;
    SlSetupHostKey key;
    SlSetupHostAmmoCrate crate;
    SlSetupHostArmour armour;
    SlSetupHostTintedGlass glass;
    SlSetupHostMultiAmmo multi_ammo;
    SlSetupHostMonitorObj monitor;
    SlSetupHostMultiMonitor multi_monitor;
    SlSetupHostWatchText watch_text;
    SlSetupHostDoorScale door_scale;
    SlSetupHostGuardAttribute guard_attribute;
    SlSetupHostCutscene cutscene;
    SlSetupHostObjectiveStart objective_start;
    SlSetupHostObjectiveValue objective_value;
    SlSetupHostObjectiveCriteria objective_criteria;
    SlSetupHostObjectiveDeposit objective_deposit;
    SlSetupHostLink link;
    SlSetupHostSafeLink safe_link;
    SlSetupHostRename rename;
    SlSetupHostCCTV cctv;
    SlSetupHostAutogun autogun;
    SlSetupHostVehicle vehicle;
    SlSetupHostAircraft aircraft;
    SlSetupHostTank tank;

    memset(record, 0, sizeof(record));
    record[0] = 1;
    record[1] = 128;
    record[2] = 5;
    record[3] = 3;
    record[4] = 0xff;
    record[5] = 0xfe;
    record[7] = 8;
    put32(record + 8, 0x12345678);
    put32(record + 12, 0x87654321);
    put32(record + 0x70, 0x3f800000);
    put32(record + 0x74, 0x40000000);
    memcpy(record + 0x78, "ABCDWXYZ", 8);

    CHECK(sl_setup_object_common_decode(record, sizeof(record), &object) == 0);
    CHECK(object.extrascale == 0x180 && object.state == 5 && object.type == 3);
    CHECK(object.obj == -2 && object.pad == 8);
    CHECK(object.flags == 0x12345678 && object.flags2 == 0x87654321);
    CHECK(object.prop == 0 && object.model == 0 && object.projectile == 0);
    CHECK(object.runtime_bitflags == 0 && object.mtx[15] == 0.0f);
    CHECK(object.maxdamage == 1.0f && object.damage == 2.0f);
    CHECK(memcmp(object.shadecol, "ABCD", 4) == 0);
    CHECK(memcmp(object.nextcol, "WXYZ", 4) == 0);
    CHECK(sl_setup_object_common_decode(record, sizeof(record) - 1,
                                        &object) == -1);
    memset(record, 0, sizeof(record));
    record[3] = 9;
    record[4] = 0;
    record[5] = 7;
    record[22] = 0xff;
    record[23] = 0xfe;
    CHECK(sl_setup_guard_decode(record, 28, &guard) == 0);
    CHECK(guard.type == 9 && guard.chrnum == 7 && guard.head_id == -2 &&
          guard.data == 0);
    CHECK(sl_setup_guard_decode(record, 27, &guard) == -1);
    put32(record + 24, 1);
    CHECK(sl_setup_guard_decode(record, 28, &guard) == -1);
    memset(record, 0, sizeof(record));
    record[3] = 8;
    CHECK(sl_setup_weapon_decode(record, sizeof(record), &weapon) == -1);
    /* A weapon record owns eight more bytes than the common object. */
    {
        unsigned char long_record[0x88];
        memset(long_record, 0, sizeof(long_record));
        memcpy(long_record, record, sizeof(record));
        long_record[0x80] = 12;
        long_record[0x81] = 0xff;
        long_record[0x82] = 0xff;
        long_record[0x83] = 0xfe;
        CHECK(sl_setup_weapon_decode(long_record, sizeof(long_record),
                                     &weapon) == 0);
        CHECK(weapon.base.type == 8 && weapon.weaponnum == 12 &&
              weapon.linked_weapon_type == -1 && weapon.timer == -2 &&
              weapon.dualweapon == 0);
        put32(long_record + 0x84, 1);
        CHECK(sl_setup_weapon_decode(long_record, sizeof(long_record),
                                     &weapon) == -1);
    }
    {
        unsigned char door_record[0x100];
        memset(door_record, 0, sizeof(door_record));
        door_record[3] = 1;
        put32(door_record + 0x80, 0xfffffffe);
        put32(door_record + 0x84, 0x3f800000);
        door_record[0x98] = 0x12;
        door_record[0x99] = 0x34;
        put32(door_record + 0xd0, 7);
        put32(door_record + 0xd4, 0x40000000);
        put32(door_record + 0xfc, 42);
        CHECK(sl_setup_door_decode(door_record, sizeof(door_record),
                                   &door) == 0);
        CHECK(door.base.type == 1 && door.linked_door_offset == -2 &&
              door.max_frac == 1.0f && door.door_flags == 0x1234 &&
              door.linked_door == 0 && door.bbox_model_number == 7 &&
              door.bbox[0] == 2.0f && door.lastcalc60i == 42);
        CHECK(sl_setup_door_decode(door_record, sizeof(door_record) - 1,
                                   &door) == -1);
        put32(door_record + 0xf4, 1);
        CHECK(sl_setup_door_decode(door_record, sizeof(door_record),
                                   &door) == -1);
    }
    memset(record, 0, sizeof(record));
    record[3] = 22;
    record[4] = 0x12;
    record[5] = 0x34;
    record[6] = 0xff;
    record[7] = 0xfe;
    CHECK(sl_setup_tag_decode(record, 16, &tag) == 0);
    CHECK(tag.type == 22 && tag.id == 0x1234 && tag.offset_to_obj == -2 &&
          tag.next_tag == 0 && tag.tagged_object == 0);
    put32(record + 8, 1);
    CHECK(sl_setup_tag_decode(record, 16, &tag) == -1);
    {
        unsigned char extended[0x88] = {0};
        extended[3] = 4;
        put32(extended + 0x80, 0x12345678);
        CHECK(sl_setup_key_decode(extended, 0x84, &key) == 0);
        CHECK(key.base.type == 4 && key.keyflags == 0x12345678);
        CHECK(sl_setup_key_decode(extended, 0x83, &key) == -1);
        extended[3] = 7;
        put32(extended + 0x80, 5);
        CHECK(sl_setup_ammo_crate_decode(extended, 0x84, &crate) == 0);
        CHECK(crate.base.type == 7 && crate.ammo_type == 5);
        extended[3] = 21;
        put32(extended + 0x80, 0x40000000);
        put32(extended + 0x84, 0x3f800000);
        CHECK(sl_setup_armour_decode(extended, 0x88, &armour) == 0);
        CHECK(armour.base.type == 21 && armour.initial_amount == 2.0f &&
              armour.amount == 1.0f);
        CHECK(sl_setup_armour_decode(extended, 0x87, &armour) == -1);
    }
    {
        unsigned char extended[0x94] = {0};
        extended[3] = 47;
        put32(extended + 0x80, 400);
        put32(extended + 0x84, 600);
        put32(extended + 0x88, 128);
        put32(extended + 0x8c, 0xffffffff);
        put32(extended + 0x90, 0x3f800000);
        CHECK(sl_setup_tinted_glass_decode(extended, sizeof(extended),
                                            &glass) == 0);
        CHECK(glass.base.type == 47 && glass.tint_dist == 400 &&
              glass.cull_dist == 600 && glass.calculated_opacity == 128 &&
              glass.portal_number == -1 && glass.unk90 == 1.0f);
        CHECK(sl_setup_tinted_glass_decode(extended, sizeof(extended) - 1,
                                            &glass) == -1);
    }
    {
        unsigned char extended[0xb4] = {0};
        extended[3] = 20;
        extended[0x80] = 0xff;
        extended[0x81] = 0xff;
        extended[0x82] = 0x12;
        extended[0x83] = 0x34;
        extended[0xb0] = 0;
        extended[0xb1] = 3;
        CHECK(sl_setup_multi_ammo_decode(extended, sizeof(extended),
                                          &multi_ammo) == 0);
        CHECK(multi_ammo.base.type == 20 &&
              multi_ammo.slots[0].modelnum == 0xffff &&
              multi_ammo.slots[0].quantity == 0x1234 &&
              multi_ammo.slots[12].modelnum == 3);
        CHECK(sl_setup_multi_ammo_decode(extended, sizeof(extended) - 1,
                                          &multi_ammo) == -1);
    }
    {
        unsigned char extended[0x100] = {0};
        extended[3] = 10;
        put32(extended + 0x8c, 0x3f800000);
        extended[0xe0] = 0xaa;
        put32(extended + 0xf4, 0xffffffff);
        put32(extended + 0xfc, 16);
        CHECK(sl_setup_monitor_decode(extended, sizeof(extended),
                                       &monitor) == 0);
        CHECK(monitor.base.type == 10 && monitor.monitor.params[0] == 1.0f &&
              monitor.monitor.colors[0] == 0xaa &&
              monitor.owner_offset == -1 && monitor.image_num == 16);
        put32(extended + 0x80, 1);
        CHECK(sl_setup_monitor_decode(extended, sizeof(extended),
                                       &monitor) == -1);
    }
    {
        unsigned char extended[0x254] = {0};
        extended[3] = 11;
        extended[0x250] = 0x10;
        extended[0x251] = 0x14;
        CHECK(sl_setup_multi_monitor_decode(extended, sizeof(extended),
                                             &multi_monitor) == 0);
        CHECK(multi_monitor.base.type == 11 &&
              multi_monitor.image_nums[0] == 0x10 &&
              multi_monitor.image_nums[1] == 0x14);
        put32(extended + 0x80 + 0x74 + 8, 1);
        CHECK(sl_setup_multi_monitor_decode(extended, sizeof(extended),
                                             &multi_monitor) == -1);
    }
    memset(record, 0, sizeof(record));
    record[3] = 35;
    put32(record + 4, 2);
    record[8] = 0x12;
    record[9] = 0x34;
    record[10] = 0x56;
    record[11] = 0x78;
    CHECK(sl_setup_watch_text_decode(record, 16, &watch_text) == 0);
    CHECK(watch_text.type == 35 && watch_text.menu == 2 &&
          watch_text.reserved == 0x1234 && watch_text.text == 0x5678 &&
          watch_text.next_entry == 0);
    put32(record + 12, 1);
    CHECK(sl_setup_watch_text_decode(record, 16, &watch_text) == -1);
    memset(record, 0, sizeof(record));
    record[3] = 2;
    put32(record + 4, 0x00018000);
    CHECK(sl_setup_door_scale_decode(record, 8, &door_scale) == 0);
    CHECK(door_scale.type == 2 && door_scale.scale == 0x18000);
    CHECK(sl_setup_door_scale_decode(record, 7, &door_scale) == -1);

    memset(record, 0, sizeof(record));
    record[3] = 18;
    put32(record + 4, 7);
    record[8] = 0x12;
    record[9] = 0x34;
    record[10] = 0x56;
    record[11] = 0x78;
    CHECK(sl_setup_guard_attribute_decode(record, 12, &guard_attribute) == 0);
    CHECK(guard_attribute.type == 18 && guard_attribute.chrnum == 7 &&
          guard_attribute.unk8 == 0x1234 && guard_attribute.unk_a == 0x56 &&
          guard_attribute.grenade_prob == 0x78);
    CHECK(sl_setup_guard_attribute_decode(record, 11, &guard_attribute) == -1);

    memset(record, 0, sizeof(record));
    record[3] = 46;
    put32(record + 4, 0x3f800000);
    put32(record + 0x10, 0x40000000);
    put32(record + 0x18, 0xfffffffe);
    CHECK(sl_setup_cutscene_decode(record, 28, &cutscene) == 0);
    CHECK(cutscene.type == 46 && cutscene.pos[0] == 1.0f &&
          cutscene.theta == 2.0f && cutscene.pad == -2);
    CHECK(sl_setup_cutscene_decode(record, 27, &cutscene) == -1);
    memset(record, 0, sizeof(record));
    record[3] = 23;
    put32(record + 4, 3);
    record[10] = 0x12;
    record[11] = 0x34;
    record[15] = 2;
    CHECK(sl_setup_objective_start_decode(record, 16, &objective_start) == 0);
    CHECK(objective_start.type == 23 && objective_start.menu == 3 &&
          objective_start.text == 0x1234 && objective_start.difficulty == 2);
    record[3] = 25;
    put32(record + 4, 0x12345678);
    CHECK(sl_setup_objective_value_decode(record, 8, &objective_value) == 0);
    CHECK(objective_value.type == 25 && objective_value.value == 0x12345678);
    record[3] = 30;
    put32(record + 4, 9);
    put32(record + 8, 1);
    put32(record + 12, 0);
    CHECK(sl_setup_objective_criteria_decode(record, 16, &objective_criteria) == 0);
    CHECK(objective_criteria.type == 30 && objective_criteria.value == 9 &&
          objective_criteria.flag == 1 && !objective_criteria.next);
    put32(record + 12, 1);
    CHECK(sl_setup_objective_criteria_decode(record, 16, &objective_criteria) == -1);
    record[3] = 33;
    put32(record + 12, 3);
    put32(record + 16, 0);
    CHECK(sl_setup_objective_deposit_decode(record, 20, &objective_deposit) == 0);
    CHECK(objective_deposit.type == 33 && objective_deposit.weaponnum == 9 &&
          objective_deposit.padid == 1 && objective_deposit.flag == 3 &&
          !objective_deposit.next);
    memset(record, 0, sizeof(record));
    record[3] = 14;
    put32(record + 4, 0xffffffff);
    put32(record + 8, 2);
    CHECK(sl_setup_link_decode(record, 12, &link) == 0);
    CHECK(link.type == 14 && link.index1 == -1 && link.index2 == 2 && !link.next);
    CHECK(sl_setup_link_decode(record, 11, &link) == -1);
    record[3] = 38;
    CHECK(sl_setup_link_decode(record, 16, &link) == 0);
    put32(record + 12, 1);
    CHECK(sl_setup_link_decode(record, 16, &link) == -1);
    record[3] = 44;
    put32(record + 12, 3);
    put32(record + 16, 0);
    CHECK(sl_setup_safe_link_decode(record, 20, &safe_link) == 0);
    CHECK(safe_link.type == 44 && safe_link.index1 == -1 &&
          safe_link.index2 == 2 && safe_link.index3 == 3 && !safe_link.next);
    memset(record, 0, sizeof(record));
    record[3] = 37;
    put32(record + 4, 0xfffffffe);
    put32(record + 8, 0x1234);
    put32(record + 0x20, 0x5678);
    CHECK(sl_setup_rename_decode(record, 40, &rename) == 0);
    CHECK(rename.type == 37 && rename.tag_id == -2 &&
          rename.texts[0] == 0x1234 && rename.texts[6] == 0x5678 &&
          !rename.renamed_object);
    put32(record + 36, 1);
    CHECK(sl_setup_rename_decode(record, 40, &rename) == -1);
    {
        unsigned char extended[0xec] = {0};
        extended[3] = 6;
        put32(extended + 0x80, 12);
        put32(extended + 0x84, 0x3f800000);
        put32(extended + 0xe8, 0x40000000);
        CHECK(sl_setup_cctv_decode(extended, sizeof(extended), &cctv) == 0);
        CHECK(cctv.base.type == 6 && cctv.lookpad == 12 &&
              cctv.matrix[0] == 1.0f && cctv.e8 == 2.0f &&
              cctv.ec == 0 && cctv.f8 == 0);
        CHECK(sl_setup_cctv_decode(extended, sizeof(extended) - 1, &cctv) == -1);
    }
    {
        unsigned char extended[0xd8] = {0};
        extended[3] = 13;
        put32(extended + 0x80, 9);
        put32(extended + 0x84, 0x3f800000);
        put32(extended + 0xd0, 1);
        CHECK(sl_setup_autogun_decode(extended, sizeof(extended), &autogun) == 0);
        CHECK(autogun.base.type == 13 && autogun.pad_id == 9 &&
              autogun.angles[0] == 1.0f && autogun.is_active == 1 &&
              !autogun.beam);
        put32(extended + 0xcc, 1);
        CHECK(sl_setup_autogun_decode(extended, sizeof(extended), &autogun) == -1);
    }
    {
        unsigned char extended[0xb0] = {0};
        extended[3] = 39;
        put32(extended + 0x80, 0x40a);
        put32(extended + 0x88, 0x3f800000);
        CHECK(sl_setup_vehicle_decode(extended, sizeof(extended), &vehicle) == 0);
        CHECK(vehicle.base.type == 39 && (size_t) vehicle.ailist == 0x40a &&
              vehicle.motion[0] == 1.0f && !vehicle.path && !vehicle.sound);
        extended[3] = 40;
        CHECK(sl_setup_aircraft_decode(extended, sizeof(extended), &aircraft) == -1);
    }
    {
        unsigned char extended[0xb4] = {0};
        extended[3] = 40;
        put32(extended + 0x80, 0x42a);
        put32(extended + 0xa4, 0x40000000);
        CHECK(sl_setup_aircraft_decode(extended, sizeof(extended), &aircraft) == 0);
        CHECK(aircraft.base.type == 40 && (size_t) aircraft.ailist == 0x42a &&
              aircraft.motion[7] == 2.0f && !aircraft.path && !aircraft.sound);
        extended[3] = 39;
        CHECK(sl_setup_vehicle_decode(extended, sizeof(extended), &vehicle) == -1);
    }
    {
        unsigned char extended[0xe0] = {0};
        extended[3] = 45;
        put32(extended + 0x84, 0x3f800000);
        put32(extended + 0xd8, 30);
        CHECK(sl_setup_tank_decode(extended, sizeof(extended), &tank) == 0);
        CHECK(tank.base.type == 45 && tank.rect[0] == 1.0f &&
              tank.ammo == 30 && !tank.collision);
        put32(extended + 0x80, 1);
        CHECK(sl_setup_tank_decode(extended, sizeof(extended), &tank) == -1);
    }
    puts("setup common object decode: OK");
    return 0;
}
