#include "sl_setup_decode_objects.h"

#include <string.h>

typedef char sl_object_u16_is_halfword[sizeof(unsigned short) == 2 ? 1 : -1];
typedef char sl_object_u32_is_word[sizeof(unsigned int) == 4 ? 1 : -1];
typedef char sl_object_float_is_word[sizeof(float) == 4 ? 1 : -1];

static unsigned int sl_object_be32(const unsigned char *p)
{
    return ((unsigned int) p[0] << 24) |
           ((unsigned int) p[1] << 16) |
           ((unsigned int) p[2] << 8) |
           (unsigned int) p[3];
}

static unsigned short sl_object_be16(const unsigned char *p)
{
    return (unsigned short) (((unsigned int) p[0] << 8) | p[1]);
}

static float sl_object_befloat(const unsigned char *p)
{
    unsigned int bits = sl_object_be32(p);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

int sl_setup_object_common_decode(const unsigned char *record,
                                   size_t record_bytes,
                                   SlSetupHostObject *out)
{
    if (!record || !out || record_bytes < 0x80) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->obj = (signed short) sl_object_be16(record + 4);
    out->pad = (signed short) sl_object_be16(record + 6);
    out->flags = sl_object_be32(record + 8);
    out->flags2 = sl_object_be32(record + 12);
    out->maxdamage = sl_object_befloat(record + 0x70);
    out->damage = sl_object_befloat(record + 0x74);
    memcpy(out->shadecol, record + 0x78, 4);
    memcpy(out->nextcol, record + 0x7c, 4);
    return 0;
}

int sl_setup_guard_decode(const unsigned char *record, size_t record_bytes,
                           SlSetupHostGuard *out)
{
    if (!record || !out || record_bytes < 7 * 4 || record[3] != 9 ||
        sl_object_be32(record + 24) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->chrnum = sl_object_be16(record + 4);
    out->pad_id = sl_object_be16(record + 6);
    out->body_id = sl_object_be16(record + 8);
    out->ai_list_id = sl_object_be16(record + 10);
    out->preset = sl_object_be16(record + 12);
    out->chrpreset1 = sl_object_be16(record + 14);
    out->health = sl_object_be16(record + 16);
    out->reaction_time = sl_object_be16(record + 18);
    out->bitflags = sl_object_be16(record + 20);
    out->head_id = (signed short) sl_object_be16(record + 22);
    return 0;
}

int sl_setup_weapon_decode(const unsigned char *record, size_t record_bytes,
                            SlSetupHostWeapon *out)
{
    if (!record || !out || record_bytes < 0x22 * 4 || record[3] != 8 ||
        sl_object_be32(record + 0x84) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    out->weaponnum = (signed char) record[0x80];
    out->linked_weapon_type = (signed char) record[0x81];
    out->timer = (signed short) sl_object_be16(record + 0x82);
    return 0;
}

int sl_setup_door_decode(const unsigned char *record, size_t record_bytes,
                          SlSetupHostDoor *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 0x40 * 4 || record[3] != 1 ||
        sl_object_be32(record + 0xc8) != 0 ||
        sl_object_be32(record + 0xcc) != 0 ||
        sl_object_be32(record + 0xf4) != 0 ||
        sl_object_be32(record + 0xf8) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    out->linked_door_offset = (signed int) sl_object_be32(record + 0x80);
    out->max_frac = sl_object_befloat(record + 0x84);
    out->perim_frac = sl_object_befloat(record + 0x88);
    out->accel = sl_object_befloat(record + 0x8c);
    out->decel = sl_object_befloat(record + 0x90);
    out->max_speed = sl_object_befloat(record + 0x94);
    out->door_flags = sl_object_be16(record + 0x98);
    out->door_type = sl_object_be16(record + 0x9a);
    out->keyflags = sl_object_be32(record + 0x9c);
    out->auto_close_frames = sl_object_be32(record + 0xa0);
    out->door_open_sound = sl_object_be32(record + 0xa4);
    out->frac = sl_object_befloat(record + 0xa8);
    out->unkac = sl_object_befloat(record + 0xac);
    out->unkb0 = sl_object_befloat(record + 0xb0);
    out->open_position = sl_object_befloat(record + 0xb4);
    out->speed = sl_object_befloat(record + 0xb8);
    out->openstate = (signed char) record[0xbc];
    out->unkbd = (signed char) record[0xbd];
    out->calculated_opacity = (signed short) sl_object_be16(record + 0xbe);
    out->tint_dist = (signed int) sl_object_be32(record + 0xc0);
    out->cull_dist = (signed short) sl_object_be16(record + 0xc4);
    out->sound_type = (signed char) record[0xc6];
    out->fade_time60 = (signed char) record[0xc7];
    out->bbox_model_number = sl_object_be32(record + 0xd0);
    for (i = 0; i < 6; i++) {
        out->bbox[i] = sl_object_befloat(record + 0xd4 + i * 4);
    }
    out->opened_time = sl_object_be32(record + 0xec);
    out->portal_number = (signed int) sl_object_be32(record + 0xf0);
    out->lastcalc60i = (signed int) sl_object_be32(record + 0xfc);
    return 0;
}

int sl_setup_tag_decode(const unsigned char *record, size_t record_bytes,
                         SlSetupHostTag *out)
{
    if (!record || !out || record_bytes < 4 * 4 || record[3] != 22 ||
        sl_object_be32(record + 8) != 0 ||
        sl_object_be32(record + 12) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->id = sl_object_be16(record + 4);
    out->offset_to_obj = (signed short) sl_object_be16(record + 6);
    return 0;
}

int sl_setup_key_decode(const unsigned char *record, size_t record_bytes,
                         SlSetupHostKey *out)
{
    if (!record || !out || record_bytes < 0x21 * 4 || record[3] != 4) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    /* The note calls 0x80 a full 32-bit lock mask, not a byte key ID. */
    out->keyflags = sl_object_be32(record + 0x80);
    return 0;
}

int sl_setup_ammo_crate_decode(const unsigned char *record, size_t record_bytes,
                                SlSetupHostAmmoCrate *out)
{
    if (!record || !out || record_bytes < 0x21 * 4 || record[3] != 7) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    out->ammo_type = (signed int) sl_object_be32(record + 0x80);
    return 0;
}

int sl_setup_armour_decode(const unsigned char *record, size_t record_bytes,
                            SlSetupHostArmour *out)
{
    if (!record || !out || record_bytes < 0x22 * 4 || record[3] != 21) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    out->initial_amount = sl_object_befloat(record + 0x80);
    out->amount = sl_object_befloat(record + 0x84);
    return 0;
}

int sl_setup_tinted_glass_decode(const unsigned char *record,
                                  size_t record_bytes,
                                  SlSetupHostTintedGlass *out)
{
    if (!record || !out || record_bytes < 0x25 * 4 || record[3] != 47) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    out->tint_dist = (signed int) sl_object_be32(record + 0x80);
    out->cull_dist = (signed int) sl_object_be32(record + 0x84);
    out->calculated_opacity = (signed int) sl_object_be32(record + 0x88);
    out->portal_number = (signed int) sl_object_be32(record + 0x8c);
    out->unk90 = sl_object_befloat(record + 0x90);
    return 0;
}

int sl_setup_multi_ammo_decode(const unsigned char *record,
                                size_t record_bytes,
                                SlSetupHostMultiAmmo *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 0x2d * 4 || record[3] != 20) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    for (i = 0; i < 13; i++) {
        out->slots[i].modelnum = sl_object_be16(record + 0x80 + i * 4);
        out->slots[i].quantity = sl_object_be16(record + 0x82 + i * 4);
    }
    return 0;
}

static int sl_setup_monitor_fields_decode(const unsigned char *record,
                                           SlSetupHostMonitor *out)
{
    unsigned int i;
    if (sl_object_be32(record) != 0 || sl_object_be32(record + 8) != 0) {
        return -1;
    }
    out->offset = sl_object_be16(record + 4);
    out->pause60 = (signed short) sl_object_be16(record + 6);
    for (i = 0; i < 21; i++) {
        out->params[i] = sl_object_befloat(record + 0x0c + i * 4);
    }
    memcpy(out->colors, record + 0x60, 12);
    out->colfrac = sl_object_befloat(record + 0x6c);
    out->colinc = sl_object_befloat(record + 0x70);
    return 0;
}

int sl_setup_monitor_decode(const unsigned char *record,
                             size_t record_bytes,
                             SlSetupHostMonitorObj *out)
{
    if (!record || !out || record_bytes < 0x40 * 4 || record[3] != 10) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0 ||
        sl_setup_monitor_fields_decode(record + 0x80, &out->monitor) < 0) {
        return -1;
    }
    out->owner_offset = (signed int) sl_object_be32(record + 0xf4);
    out->owner_part = (signed int) sl_object_be32(record + 0xf8);
    out->image_num = (signed int) sl_object_be32(record + 0xfc);
    return 0;
}

int sl_setup_multi_monitor_decode(const unsigned char *record,
                                   size_t record_bytes,
                                   SlSetupHostMultiMonitor *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 0x95 * 4 || record[3] != 11) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    for (i = 0; i < 4; i++) {
        if (sl_setup_monitor_fields_decode(record + 0x80 + i * 0x74,
                                            &out->monitors[i]) < 0) {
            return -1;
        }
    }
    memcpy(out->image_nums, record + 0x250, 4);
    return 0;
}

int sl_setup_watch_text_decode(const unsigned char *record,
                                size_t record_bytes,
                                SlSetupHostWatchText *out)
{
    if (!record || !out || record_bytes < 16 || record[3] != 35 ||
        sl_object_be32(record + 12) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->menu = (signed int) sl_object_be32(record + 4);
    out->reserved = sl_object_be16(record + 8);
    out->text = sl_object_be16(record + 10);
    return 0;
}

int sl_setup_door_scale_decode(const unsigned char *record,
                               size_t record_bytes,
                               SlSetupHostDoorScale *out)
{
    if (!record || !out || record_bytes < 8 || record[3] != 2) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->scale = (signed int) sl_object_be32(record + 4);
    return 0;
}

int sl_setup_guard_attribute_decode(const unsigned char *record,
                                     size_t record_bytes,
                                     SlSetupHostGuardAttribute *out)
{
    if (!record || !out || record_bytes < 12 || record[3] != 18) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->chrnum = (signed int) sl_object_be32(record + 4);
    out->unk8 = (signed short) sl_object_be16(record + 8);
    out->unk_a = (signed char) record[10];
    out->grenade_prob = (signed char) record[11];
    return 0;
}

int sl_setup_cutscene_decode(const unsigned char *record,
                             size_t record_bytes,
                             SlSetupHostCutscene *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 28 || record[3] != 46) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    for (i = 0; i < 3; i++) {
        out->pos[i] = sl_object_befloat(record + 4 + i * 4);
    }
    out->theta = sl_object_befloat(record + 0x10);
    out->verta = sl_object_befloat(record + 0x14);
    out->pad = (signed int) sl_object_be32(record + 0x18);
    return 0;
}

int sl_setup_objective_start_decode(const unsigned char *record,
                                    size_t record_bytes,
                                    SlSetupHostObjectiveStart *out)
{
    if (!record || !out || record_bytes < 16 || record[3] != 23) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->menu = (signed int) sl_object_be32(record + 4);
    out->reserved = sl_object_be16(record + 8);
    out->text = sl_object_be16(record + 10);
    out->unk_c = sl_object_be16(record + 12);
    out->unk_e = record[14];
    out->difficulty = (signed char) record[15];
    return 0;
}

int sl_setup_objective_value_decode(const unsigned char *record,
                                    size_t record_bytes,
                                    SlSetupHostObjectiveValue *out)
{
    unsigned int type;
    if (!record || !out || record_bytes < 8) {
        return -1;
    }
    type = record[3];
    if (type != 25 && type != 26 && type != 27 && type != 28 && type != 29) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = (unsigned char) type;
    out->value = (signed int) sl_object_be32(record + 4);
    return 0;
}

int sl_setup_objective_criteria_decode(const unsigned char *record,
                                       size_t record_bytes,
                                       SlSetupHostObjectiveCriteria *out)
{
    unsigned int type;
    if (!record || !out || record_bytes < 16) {
        return -1;
    }
    type = record[3];
    if ((type != 30 && type != 32) || sl_object_be32(record + 12) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->value = (signed int) sl_object_be32(record + 4);
    out->flag = (signed int) sl_object_be32(record + 8);
    return 0;
}

int sl_setup_objective_deposit_decode(const unsigned char *record,
                                      size_t record_bytes,
                                      SlSetupHostObjectiveDeposit *out)
{
    if (!record || !out || record_bytes < 20 || record[3] != 33 ||
        sl_object_be32(record + 16) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->weaponnum = (signed int) sl_object_be32(record + 4);
    out->padid = (signed int) sl_object_be32(record + 8);
    out->flag = (signed int) sl_object_be32(record + 12);
    return 0;
}

int sl_setup_link_decode(const unsigned char *record, size_t record_bytes,
                          SlSetupHostLink *out)
{
    unsigned int type;
    if (!record || !out || record_bytes < 12) {
        return -1;
    }
    type = record[3];
    if ((type != 19 && type != 38 && type != 14) ||
        (type != 14 &&
         (record_bytes < 16 || sl_object_be32(record + 12) != 0))) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = (unsigned char) type;
    out->index1 = (signed int) sl_object_be32(record + 4);
    out->index2 = (signed int) sl_object_be32(record + 8);
    return 0;
}

int sl_setup_safe_link_decode(const unsigned char *record,
                              size_t record_bytes,
                              SlSetupHostSafeLink *out)
{
    if (!record || !out || record_bytes < 20 || record[3] != 44 ||
        sl_object_be32(record + 16) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->index1 = (signed int) sl_object_be32(record + 4);
    out->index2 = (signed int) sl_object_be32(record + 8);
    out->index3 = (signed int) sl_object_be32(record + 12);
    return 0;
}

int sl_setup_rename_decode(const unsigned char *record, size_t record_bytes,
                            SlSetupHostRename *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 40 || record[3] != 37 ||
        sl_object_be32(record + 36) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->extrascale = sl_object_be16(record);
    out->state = record[2];
    out->type = record[3];
    out->tag_id = (signed int) sl_object_be32(record + 4);
    for (i = 0; i < 7; i++) {
        out->texts[i] = (signed int) sl_object_be32(record + 8 + i * 4);
    }
    return 0;
}

int sl_setup_cctv_decode(const unsigned char *record, size_t record_bytes,
                          SlSetupHostCCTV *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 0x3b * 4 || record[3] != 6) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    out->lookpad = (signed int) sl_object_be32(record + 0x80);
    for (i = 0; i < 16; i++) {
        out->matrix[i] = sl_object_befloat(record + 0x84 + i * 4);
    }
    out->c4 = sl_object_befloat(record + 0xc4);
    out->c8 = sl_object_befloat(record + 0xc8);
    out->cc = sl_object_befloat(record + 0xcc);
    out->d0 = sl_object_befloat(record + 0xd0);
    out->d4 = (signed int) sl_object_be32(record + 0xd4);
    out->d8 = sl_object_befloat(record + 0xd8);
    out->dc = sl_object_befloat(record + 0xdc);
    out->timer = (signed int) sl_object_be32(record + 0xe0);
    out->convert_to_f32 = (signed int) sl_object_be32(record + 0xe4);
    out->e8 = sl_object_befloat(record + 0xe8);
    /* ec..f8 belong to the following wire record, never read them. */
    return 0;
}

int sl_setup_autogun_decode(const unsigned char *record,
                             size_t record_bytes,
                             SlSetupHostAutogun *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 0x36 * 4 || record[3] != 13 ||
        sl_object_be32(record + 0xc4) != 0 ||
        sl_object_be32(record + 0xc8) != 0 ||
        sl_object_be32(record + 0xcc) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    out->pad_id = (signed int) sl_object_be32(record + 0x80);
    for (i = 0; i < 10; i++) {
        out->angles[i] = sl_object_befloat(record + 0x84 + i * 4);
    }
    out->unk_ac = (signed int) sl_object_be32(record + 0xac);
    out->unk_b0 = sl_object_befloat(record + 0xb0);
    out->unk_b4 = sl_object_befloat(record + 0xb4);
    out->unk_b8 = (signed int) sl_object_be32(record + 0xb8);
    out->unk_bc = (signed int) sl_object_be32(record + 0xbc);
    out->unk_c0 = (signed int) sl_object_be32(record + 0xc0);
    out->is_active = (signed int) sl_object_be32(record + 0xd0);
    out->unk_d4 = sl_object_befloat(record + 0xd4);
    return 0;
}

int sl_setup_vehicle_decode(const unsigned char *record,
                             size_t record_bytes,
                             SlSetupHostVehicle *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 0x2c * 4 || record[3] != 39 ||
        sl_object_be32(record + 0xa4) != 0 ||
        sl_object_be32(record + 0xac) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    /* The file stores an AI list ID here; stage setup resolves it later. */
    out->ailist = (void *) (size_t) sl_object_be32(record + 0x80);
    out->ai_offset = sl_object_be16(record + 0x84);
    out->ai_return_list = (signed short) sl_object_be16(record + 0x86);
    for (i = 0; i < 7; i++) {
        out->motion[i] = sl_object_befloat(record + 0x88 + i * 4);
    }
    out->next_step = (signed int) sl_object_be32(record + 0xa8);
    return 0;
}

int sl_setup_aircraft_decode(const unsigned char *record,
                              size_t record_bytes,
                              SlSetupHostAircraft *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 0x2d * 4 || record[3] != 40 ||
        sl_object_be32(record + 0xac) != 0 ||
        sl_object_be32(record + 0xb0) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    out->ailist = (void *) (size_t) sl_object_be32(record + 0x80);
    out->ai_offset = sl_object_be16(record + 0x84);
    out->ai_return_list = (signed short) sl_object_be16(record + 0x86);
    for (i = 0; i < 8; i++) {
        out->motion[i] = sl_object_befloat(record + 0x88 + i * 4);
    }
    out->next_step = (signed int) sl_object_be32(record + 0xa8);
    return 0;
}

int sl_setup_tank_decode(const unsigned char *record,
                          size_t record_bytes,
                          SlSetupHostTank *out)
{
    unsigned int i;
    if (!record || !out || record_bytes < 0x38 * 4 || record[3] != 45 ||
        sl_object_be32(record + 0x80) != 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (sl_setup_object_common_decode(record, record_bytes, &out->base) < 0) {
        return -1;
    }
    for (i = 0; i < 8; i++) {
        out->rect[i] = sl_object_befloat(record + 0x84 + i * 4);
        out->unknown[i] = (signed int) sl_object_be32(record + 0xa4 + i * 4);
    }
    out->is_firing = (signed int) sl_object_be32(record + 0xc4);
    out->turret_vertical = sl_object_befloat(record + 0xc8);
    out->turret_orientation = sl_object_befloat(record + 0xcc);
    out->unk_d0 = sl_object_befloat(record + 0xd0);
    out->stan_y = sl_object_befloat(record + 0xd4);
    out->ammo = (signed int) sl_object_be32(record + 0xd8);
    out->tank_orientation = sl_object_befloat(record + 0xdc);
    return 0;
}
