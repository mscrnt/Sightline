#ifndef SL_SETUP_DECODE_OBJECTS_H
#define SL_SETUP_DECODE_OBJECTS_H

#include "sl_setup_wire.h"

/* Native-width common prefix of ObjectRecord. Wire offsets are explicit in
 * sl_setup_decode_objects.c; runtime-only pointers and transforms start zero.
 * Subtype decoders may extend this after checking their own wire stride. */
typedef struct SlSetupHostObject {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed short obj;
    signed short pad;
    unsigned int flags;
    unsigned int flags2;
    void *prop;
    void *model;
    float mtx[16];
    float runtime_pos[3];
    unsigned int runtime_bitflags;
    void *collision;
    void *projectile;
    float maxdamage;
    float damage;
    unsigned char shadecol[4];
    unsigned char nextcol[4];
} SlSetupHostObject;

typedef struct SlSetupHostGuard {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    unsigned short chrnum;
    unsigned short pad_id;
    unsigned short body_id;
    unsigned short ai_list_id;
    unsigned short preset;
    unsigned short chrpreset1;
    unsigned short health;
    unsigned short reaction_time;
    unsigned short bitflags;
    signed short head_id;
    void *data;
} SlSetupHostGuard;

typedef struct SlSetupHostWeapon {
    SlSetupHostObject base;
    signed char weaponnum;
    signed char linked_weapon_type;
    signed short timer;
    void *dualweapon;
} SlSetupHostWeapon;

typedef struct SlSetupHostDoor {
    SlSetupHostObject base;
    signed int linked_door_offset;
    float max_frac;
    float perim_frac;
    float accel;
    float decel;
    float max_speed;
    unsigned short door_flags;
    unsigned short door_type;
    unsigned int keyflags;
    unsigned int auto_close_frames;
    unsigned int door_open_sound;
    float frac;
    float unkac;
    float unkb0;
    float open_position;
    float speed;
    signed char openstate;
    signed char unkbd;
    signed short calculated_opacity;
    signed int tint_dist;
    signed short cull_dist;
    signed char sound_type;
    signed char fade_time60;
    void *linked_door;
    void *unkcc;
    unsigned int bbox_model_number;
    float bbox[6];
    unsigned int opened_time;
    signed int portal_number;
    void *open_sound_state;
    void *close_sound_state;
    signed int lastcalc60i;
} SlSetupHostDoor;

typedef struct SlSetupHostTag {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    unsigned short id;
    signed short offset_to_obj;
    void *next_tag;
    void *tagged_object;
} SlSetupHostTag;

typedef struct SlSetupHostKey {
    SlSetupHostObject base;
    unsigned int keyflags;
} SlSetupHostKey;

typedef struct SlSetupHostAmmoCrate {
    SlSetupHostObject base;
    signed int ammo_type;
} SlSetupHostAmmoCrate;

typedef struct SlSetupHostArmour {
    SlSetupHostObject base;
    float initial_amount;
    float amount;
} SlSetupHostArmour;

typedef struct SlSetupHostTintedGlass {
    SlSetupHostObject base;
    signed int tint_dist;
    signed int cull_dist;
    signed int calculated_opacity;
    signed int portal_number;
    float unk90;
} SlSetupHostTintedGlass;

typedef struct SlSetupHostMultiAmmoSlot {
    unsigned short modelnum;
    unsigned short quantity;
} SlSetupHostMultiAmmoSlot;

typedef struct SlSetupHostMultiAmmo {
    SlSetupHostObject base;
    SlSetupHostMultiAmmoSlot slots[13];
} SlSetupHostMultiAmmo;

typedef struct SlSetupHostMonitor {
    void *cmdlist;
    unsigned short offset;
    signed short pause60;
    void *tconfig;
    float params[21];
    unsigned char colors[12];
    float colfrac;
    float colinc;
} SlSetupHostMonitor;

typedef struct SlSetupHostMonitorObj {
    SlSetupHostObject base;
    SlSetupHostMonitor monitor;
    signed int owner_offset;
    signed int owner_part;
    signed int image_num;
} SlSetupHostMonitorObj;

typedef struct SlSetupHostMultiMonitor {
    SlSetupHostObject base;
    SlSetupHostMonitor monitors[4];
    unsigned char image_nums[4];
} SlSetupHostMultiMonitor;

typedef struct SlSetupHostWatchText {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed int menu;
    unsigned short reserved;
    unsigned short text;
    void *next_entry;
} SlSetupHostWatchText;

typedef struct SlSetupHostDoorScale {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed int scale;
} SlSetupHostDoorScale;

typedef struct SlSetupHostGuardAttribute {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed int chrnum;
    signed short unk8;
    signed char unk_a;
    signed char grenade_prob;
} SlSetupHostGuardAttribute;

typedef struct SlSetupHostCutscene {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    float pos[3];
    float theta;
    float verta;
    signed int pad;
} SlSetupHostCutscene;

typedef struct SlSetupHostObjectiveStart {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed int menu;
    unsigned short reserved;
    unsigned short text;
    unsigned short unk_c;
    unsigned char unk_e;
    signed char difficulty;
} SlSetupHostObjectiveStart;

typedef struct SlSetupHostObjectiveValue {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed int value;
} SlSetupHostObjectiveValue;

typedef struct SlSetupHostObjectiveCriteria {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed int value;
    signed int flag;
    void *next;
} SlSetupHostObjectiveCriteria;

typedef struct SlSetupHostObjectiveDeposit {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed int weaponnum;
    signed int padid;
    signed int flag;
    void *next;
} SlSetupHostObjectiveDeposit;

typedef struct SlSetupHostLink {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    union { void *first; signed int index1; };
    union { void *second; signed int index2; };
    void *next;
} SlSetupHostLink;

typedef struct SlSetupHostSafeLink {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    union { void *item; signed int index1; };
    union { void *safe; signed int index2; };
    union { void *door; signed int index3; };
    void *next;
} SlSetupHostSafeLink;

typedef struct SlSetupHostRename {
    unsigned short extrascale;
    unsigned char state;
    unsigned char type;
    signed int tag_id;
    signed int texts[7];
    void *renamed_object;
} SlSetupHostRename;

typedef struct SlSetupHostCCTV {
    SlSetupHostObject base;
    signed int lookpad;
    float matrix[16];
    float c4, c8, cc, d0;
    signed int d4;
    float d8, dc;
    signed int timer, convert_to_f32;
    float e8;
    signed int ec, f0, f4, f8;
} SlSetupHostCCTV;

typedef struct SlSetupHostAutogun {
    SlSetupHostObject base;
    signed int pad_id;
    float angles[10];
    signed int unk_ac;
    float unk_b0, unk_b4;
    signed int unk_b8, unk_bc, unk_c0;
    void *sound_c4;
    void *sound_c8;
    void *beam;
    signed int is_active;
    float unk_d4;
} SlSetupHostAutogun;

typedef struct SlSetupHostVehicle {
    SlSetupHostObject base;
    void *ailist;
    unsigned short ai_offset;
    signed short ai_return_list;
    float motion[7];
    void *path;
    signed int next_step;
    void *sound;
} SlSetupHostVehicle;

typedef struct SlSetupHostAircraft {
    SlSetupHostObject base;
    void *ailist;
    unsigned short ai_offset;
    signed short ai_return_list;
    float motion[8];
    signed int next_step;
    void *path;
    void *sound;
} SlSetupHostAircraft;

typedef struct SlSetupHostTank {
    SlSetupHostObject base;
    /* TankRecord.collision: a runtime edge count (zero in the file), not
     * an address; rect follows it by 4 bytes. */
    signed int collision;
    float rect[8];
    signed int unknown[8];
    signed int is_firing;
    float turret_vertical, turret_orientation, unk_d0, stan_y;
    signed int ammo;
    float tank_orientation;
} SlSetupHostTank;

/* Requires 0x20 wire words (128 bytes). The function writes only the native
 * output and leaves the wire record untouched. A subtype may pass more bytes.
 */
int sl_setup_object_common_decode(const unsigned char *record,
                                   size_t record_bytes,
                                   SlSetupHostObject *out);
/* Type 09 is seven wire words. Its last word is a runtime Data pointer slot;
 * all supported USA records have it zero, and the native pointer starts null.
 */
int sl_setup_guard_decode(const unsigned char *record, size_t record_bytes,
                           SlSetupHostGuard *out);
/* Type 08 extends the common object by a weapon word and a runtime link. */
int sl_setup_weapon_decode(const unsigned char *record, size_t record_bytes,
                            SlSetupHostWeapon *out);
/* Type 01 is 0x40 wire words. Runtime pointer slots must be zero in the
 * supported source file; linked_door_offset remains an integer until linking.
 */
int sl_setup_door_decode(const unsigned char *record, size_t record_bytes,
                          SlSetupHostDoor *out);
int sl_setup_tag_decode(const unsigned char *record, size_t record_bytes,
                         SlSetupHostTag *out);
int sl_setup_key_decode(const unsigned char *record, size_t record_bytes,
                         SlSetupHostKey *out);
int sl_setup_ammo_crate_decode(const unsigned char *record, size_t record_bytes,
                                SlSetupHostAmmoCrate *out);
int sl_setup_armour_decode(const unsigned char *record, size_t record_bytes,
                            SlSetupHostArmour *out);
int sl_setup_tinted_glass_decode(const unsigned char *record,
                                  size_t record_bytes,
                                  SlSetupHostTintedGlass *out);
int sl_setup_multi_ammo_decode(const unsigned char *record,
                                size_t record_bytes,
                                SlSetupHostMultiAmmo *out);
int sl_setup_monitor_decode(const unsigned char *record,
                             size_t record_bytes,
                             SlSetupHostMonitorObj *out);
int sl_setup_multi_monitor_decode(const unsigned char *record,
                                   size_t record_bytes,
                                   SlSetupHostMultiMonitor *out);
int sl_setup_watch_text_decode(const unsigned char *record,
                                size_t record_bytes,
                                SlSetupHostWatchText *out);
int sl_setup_door_scale_decode(const unsigned char *record,
                               size_t record_bytes,
                               SlSetupHostDoorScale *out);
int sl_setup_guard_attribute_decode(const unsigned char *record,
                                     size_t record_bytes,
                                     SlSetupHostGuardAttribute *out);
int sl_setup_cutscene_decode(const unsigned char *record,
                             size_t record_bytes,
                             SlSetupHostCutscene *out);
int sl_setup_objective_start_decode(const unsigned char *record,
                                    size_t record_bytes,
                                    SlSetupHostObjectiveStart *out);
int sl_setup_objective_value_decode(const unsigned char *record,
                                    size_t record_bytes,
                                    SlSetupHostObjectiveValue *out);
int sl_setup_objective_criteria_decode(const unsigned char *record,
                                       size_t record_bytes,
                                       SlSetupHostObjectiveCriteria *out);
int sl_setup_objective_deposit_decode(const unsigned char *record,
                                      size_t record_bytes,
                                      SlSetupHostObjectiveDeposit *out);
int sl_setup_link_decode(const unsigned char *record, size_t record_bytes,
                          SlSetupHostLink *out);
int sl_setup_safe_link_decode(const unsigned char *record,
                              size_t record_bytes,
                              SlSetupHostSafeLink *out);
int sl_setup_rename_decode(const unsigned char *record, size_t record_bytes,
                            SlSetupHostRename *out);
int sl_setup_cctv_decode(const unsigned char *record, size_t record_bytes,
                          SlSetupHostCCTV *out);
int sl_setup_autogun_decode(const unsigned char *record,
                             size_t record_bytes,
                             SlSetupHostAutogun *out);
int sl_setup_vehicle_decode(const unsigned char *record,
                             size_t record_bytes,
                             SlSetupHostVehicle *out);
int sl_setup_aircraft_decode(const unsigned char *record,
                              size_t record_bytes,
                              SlSetupHostAircraft *out);
int sl_setup_tank_decode(const unsigned char *record,
                          size_t record_bytes,
                          SlSetupHostTank *out);

#endif
