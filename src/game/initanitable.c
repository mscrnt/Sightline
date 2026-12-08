#include <ultra64.h>
#include <memp.h>
#include "initanitable.h"
#include "objecthandler.h"
#include "bondgame.h"
#if defined(_WIN64)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "native/sl_host_alloc.h"
extern void exit(int status);
#endif

//bss

// Where animation frames are saved. Can possibly hold as much as nine, but the game will ever store four at maximum.
char animations_frame_buffer[0x2D0];

// Msg Queue stuff (unused)
OSMesgQueue animMsgQ;
char dword_CODE_bss_80069458[0xC0]; // Unused. Possibly meant for unused message queue.
OSMesg animMesg[8];

// Animation table ptr
struct animation_table_data * ptr_animation_table;

//data
struct bondstruct_unk_animation_related D_80029D60 = {
    NULL,
    &animations_frame_buffer, // Two pointers. One always points to the start of the buffer, the other can be modified.
    &animations_frame_buffer
};

#if defined(_WIN64)
uintptr_t animation_table_ptrs1[] = {
#else
s32 animation_table_ptrs1[] = {
#endif
    PTR_ANIM_idle,
    PTR_ANIM_fire_standing,
    PTR_ANIM_fire_standing_fast,
    PTR_ANIM_fire_hip,
    PTR_ANIM_fire_shoulder_left,
    PTR_ANIM_fire_turn_right1,
    PTR_ANIM_fire_turn_right2,
    PTR_ANIM_fire_kneel_right_leg,
    PTR_ANIM_fire_kneel_left_leg,
    PTR_ANIM_fire_kneel_left,
    PTR_ANIM_fire_kneel_right,
    PTR_ANIM_fire_roll_left,
    PTR_ANIM_fire_roll_right1,
    PTR_ANIM_fire_roll_left_fast,
    PTR_ANIM_hit_left_shoulder,
    PTR_ANIM_hit_right_shoulder,
    PTR_ANIM_hit_left_arm,
    PTR_ANIM_hit_right_arm,
    PTR_ANIM_hit_left_hand,
    PTR_ANIM_hit_right_hand,
    PTR_ANIM_hit_left_leg,
    PTR_ANIM_hit_right_leg,
    PTR_ANIM_death_genitalia,
    PTR_ANIM_hit_neck,
    PTR_ANIM_death_neck,
    PTR_ANIM_death_stagger_back_to_wall,
    PTR_ANIM_death_forward_face_down,
    PTR_ANIM_death_forward_spin_face_up,
    PTR_ANIM_death_backward_fall_face_up1,
    PTR_ANIM_death_backward_spin_face_down_right,
    PTR_ANIM_death_backward_spin_face_up_right,
    PTR_ANIM_death_backward_spin_face_down_left,
    PTR_ANIM_death_backward_spin_face_up_left,
    PTR_ANIM_death_forward_face_down_hard,
    PTR_ANIM_death_forward_face_down_soft,
    PTR_ANIM_death_fetal_position_right,
    PTR_ANIM_death_fetal_position_left,
    PTR_ANIM_death_backward_fall_face_up2,
    PTR_ANIM_side_step_left,
    PTR_ANIM_fire_roll_right2,
    PTR_ANIM_walking,
    PTR_ANIM_sprinting,
    PTR_ANIM_running,
    PTR_ANIM_bond_eye_walk,
    PTR_ANIM_bond_eye_fire,
    PTR_ANIM_bond_watch,
    PTR_ANIM_surrendering_armed,
    PTR_ANIM_surrendering_armed_drop_weapon,
    PTR_ANIM_fire_walking,
    PTR_ANIM_fire_running,
    PTR_ANIM_null50,
    PTR_ANIM_null51,
    PTR_ANIM_fire_jump_to_side_left,
    PTR_ANIM_fire_jump_to_side_right,
    PTR_ANIM_hit_butt_long,
    PTR_ANIM_hit_butt_short,
    PTR_ANIM_death_head,
    PTR_ANIM_death_left_leg,
    PTR_ANIM_slide_right,
    PTR_ANIM_slide_left,
    PTR_ANIM_jump_backwards,
    PTR_ANIM_extending_left_hand,
    PTR_ANIM_fire_throw_grenade,
    PTR_ANIM_spotting_bond,
    PTR_ANIM_look_around,
    PTR_ANIM_fire_standing_one_handed_weapon,
    PTR_ANIM_fire_standing_draw_one_handed_weapon_fast,
    PTR_ANIM_fire_standing_draw_one_handed_weapon_slow,
    PTR_ANIM_fire_hip_one_handed_weapon_fast,
    PTR_ANIM_fire_hip_one_handed_weapon_slow,
    PTR_ANIM_fire_hip_forward_one_handed_weapon,
    PTR_ANIM_fire_standing_right_one_handed_weapon,
    PTR_ANIM_fire_step_right_one_handed_weapon,
    PTR_ANIM_fire_standing_left_one_handed_weapon_slow,
    PTR_ANIM_fire_standing_left_one_handed_weapon_fast,
    PTR_ANIM_fire_kneel_forward_one_handed_weapon_slow,
    PTR_ANIM_fire_kneel_forward_one_handed_weapon_fast,
    PTR_ANIM_fire_kneel_right_one_handed_weapon_slow,
    PTR_ANIM_fire_kneel_right_one_handed_weapon_fast,
    PTR_ANIM_fire_kneel_left_one_handed_weapon_slow,
    PTR_ANIM_fire_kneel_left_one_handed_weapon_fast,
    PTR_ANIM_fire_kneel_left_one_handed_weapon,
    PTR_ANIM_aim_walking_one_handed_weapon,
    PTR_ANIM_aim_walking_left_one_handed_weapon,
    PTR_ANIM_aim_walking_right_one_handed_weapon,
    PTR_ANIM_aim_running_one_handed_weapon,
    PTR_ANIM_aim_running_right_one_handed_weapon,
    PTR_ANIM_aim_running_left_one_handed_weapon,
    PTR_ANIM_aim_sprinting_one_handed_weapon,
    PTR_ANIM_running_one_handed_weapon,
    PTR_ANIM_sprinting_one_handed_weapon,
    PTR_ANIM_null91,
    PTR_ANIM_null92,
    PTR_ANIM_null93,
    PTR_ANIM_null94,
    PTR_ANIM_null95,
    PTR_ANIM_null96,
    PTR_ANIM_draw_one_handed_weapon_and_look_around,
    PTR_ANIM_draw_one_handed_weapon_and_stand_up,
    PTR_ANIM_aim_one_handed_weapon_left_right,
    PTR_ANIM_cock_one_handed_weapon_and_turn_around,
    PTR_ANIM_holster_one_handed_weapon_and_cross_arms,
    PTR_ANIM_cock_one_handed_weapon_turn_around_and_stand_up,
    PTR_ANIM_draw_one_handed_weapon_and_turn_around,
    PTR_ANIM_step_forward_and_hold_one_handed_weapon,
    PTR_ANIM_holster_one_handed_weapon_and_adjust_suit,
    PTR_ANIM_idle_unarmed,
    PTR_ANIM_walking_unarmed,
    PTR_ANIM_fire_walking_dual_wield,
    PTR_ANIM_fire_walking_dual_wield_hands_crossed,
    PTR_ANIM_fire_running_dual_wield,
    PTR_ANIM_fire_running_dual_wield_hands_crossed,
    PTR_ANIM_fire_sprinting_dual_wield,
    PTR_ANIM_fire_sprinting_dual_wield_hands_crossed,
    PTR_ANIM_walking_female,
    PTR_ANIM_running_female,
    PTR_ANIM_fire_kneel_dual_wield,
    PTR_ANIM_fire_kneel_dual_wield_left,
    PTR_ANIM_fire_kneel_dual_wield_right,
    PTR_ANIM_fire_kneel_dual_wield_hands_crossed,
    PTR_ANIM_fire_kneel_dual_wield_hands_crossed_left,
    PTR_ANIM_fire_kneel_dual_wield_hands_crossed_right,
    PTR_ANIM_fire_standing_dual_wield,
    PTR_ANIM_fire_standing_dual_wield_left,
    PTR_ANIM_fire_standing_dual_wield_right,
    PTR_ANIM_fire_standing_dual_wield_hands_crossed_left,
    PTR_ANIM_fire_standing_dual_wield_hands_crossed_right,
    PTR_ANIM_fire_standing_aiming_down_sights,
    PTR_ANIM_fire_kneel_aiming_down_sights,
    PTR_ANIM_hit_taser,
    PTR_ANIM_death_explosion_forward,
    PTR_ANIM_death_explosion_left1,
    PTR_ANIM_death_explosion_back_left,
    PTR_ANIM_death_explosion_back1,
    PTR_ANIM_death_explosion_right,
    PTR_ANIM_death_explosion_forward_right1,
    PTR_ANIM_death_explosion_back2,
    PTR_ANIM_death_explosion_forward_roll,
    PTR_ANIM_death_explosion_forward_face_down,
    PTR_ANIM_death_explosion_left2,
    PTR_ANIM_death_explosion_forward_right2,
    PTR_ANIM_death_explosion_forward_right2_alt,
    PTR_ANIM_death_explosion_forward_right3,
    PTR_ANIM_null143,
    PTR_ANIM_null144,
    PTR_ANIM_null145,
    PTR_ANIM_null146,
    PTR_ANIM_running_hands_up,
    PTR_ANIM_sprinting_hands_up,
    PTR_ANIM_aim_and_blow_one_handed_weapon,
    PTR_ANIM_aim_one_handed_weapon_left,
    PTR_ANIM_aim_one_handed_weapon_right,
    PTR_ANIM_conversation,
    PTR_ANIM_drop_weapon_and_show_fight_stance,
    PTR_ANIM_yawning,
    PTR_ANIM_swatting_flies,
    PTR_ANIM_scratching_leg,
    PTR_ANIM_scratching_butt,
    PTR_ANIM_adjusting_crotch,
    PTR_ANIM_sneeze,
    PTR_ANIM_conversation_cleaned,
    PTR_ANIM_conversation_listener,
    PTR_ANIM_startled_and_looking_around,
    PTR_ANIM_laughing_in_disbelief,
    PTR_ANIM_surrendering_unarmed,
    PTR_ANIM_coughing_standing,
    PTR_ANIM_coughing_kneel1,
    PTR_ANIM_coughing_kneel2,
    PTR_ANIM_standing_up,
    PTR_ANIM_null169,
    PTR_ANIM_dancing,
    PTR_ANIM_dancing_one_handed_weapon,
    PTR_ANIM_keyboard_right_hand1,
    PTR_ANIM_keyboard_right_hand2,
    PTR_ANIM_keyboard_left_hand,
    PTR_ANIM_keyboard_right_hand_tapping,
    PTR_ANIM_bond_eye_fire_alt,
    PTR_ANIM_dam_jump,
    PTR_ANIM_surface_vent_jump,
    PTR_ANIM_cradle_jump,
    PTR_ANIM_cradle_fall,
    PTR_ANIM_credits_bond_kissing,
    PTR_ANIM_credits_natalya_kissing,
    0
};

struct ModelAnimation *animation_table_ptrs2[] = {
    PTR_ANIM_helicopter_cradle,
    PTR_ANIM_plane_runway,
    PTR_ANIM_helicopter_takeoff,
    0
};


extern u32 _animation_entriesSegmentRomStart[];

struct anim_entry
{
    s32 unk00;
    s32 unk04;
    s32 unk08;
    s32 unk0C;
    s32 unk10;
};

#if defined(_WIN64)
/* The ROM table packs headers at 20-byte wire offsets. A native
 * ModelAnimation has 8-byte pointers and cannot be written over that table. */
static ModelAnimation **sl_native_anims;
static size_t sl_native_anim_slots;
static size_t sl_native_anim_bytes;
static uintptr_t sl_native_anim_base;

static u16 sl_anim_be16(const u8 *p)
{
    return (u16)(((u16)p[0] << 8) | p[1]);
}

static u32 sl_anim_be32(const u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | p[3];
}

static void sl_anim_bad_offset(const char *field, uintptr_t offset)
{
    fprintf(stderr, "sightline native: animation %s offset outside table: %llx\n",
            field, (unsigned long long)offset);
    exit(2);
}

ModelAnimation *sl_anim_from_offset(uintptr_t offset)
{
    const u8 *wire;
    ModelAnimation *host;
    u32 descriptor_offset, stream_offset, frame_offset;
    uintptr_t rom_base;
    size_t slot;

    if (sl_native_anims == NULL || (offset & 3) != 0 ||
        offset > sl_native_anim_bytes || sl_native_anim_bytes - offset < 0x14)
        sl_anim_bad_offset("header", offset);
    slot = offset / 4;
    if (slot >= sl_native_anim_slots)
        sl_anim_bad_offset("slot", offset);
    if (sl_native_anims[slot] != NULL)
        return sl_native_anims[slot];

    wire = ptr_animation_table->data + offset;
    descriptor_offset = sl_anim_be32(wire + 8);
    stream_offset = sl_anim_be32(wire + 0x10);
    frame_offset = sl_anim_be32(wire);
    if (descriptor_offset > sl_native_anim_bytes ||
        sl_native_anim_bytes - descriptor_offset < sizeof(ModelAnimBitField))
        sl_anim_bad_offset("descriptors", descriptor_offset);
    if (stream_offset >= sl_native_anim_bytes)
        sl_anim_bad_offset("bitstream", stream_offset);
    rom_base = (uintptr_t)&_animation_entriesSegmentRomStart;
    if (rom_base > INT32_MAX || frame_offset > INT32_MAX - rom_base)
        sl_anim_bad_offset("frame ROM", frame_offset);

    host = calloc(1, sizeof(*host));
    if (host == NULL) {
        fprintf(stderr, "sightline native: animation host allocation failed\n");
        exit(2);
    }
    host->address = (s32)(rom_base + frame_offset);
    host->unk04 = sl_anim_be16(wire + 4);
    host->unk06 = wire[6];
    host->unk07 = wire[7];
    host->bitDescriptors = (ModelAnimBitField *)(ptr_animation_table->data + descriptor_offset);
    host->unk0C = sl_anim_be16(wire + 0x0c);
    host->unk0E = sl_anim_be16(wire + 0x0e);
    host->bitStream = ptr_animation_table->data + stream_offset;
    sl_native_anims[slot] = host;
    return host;
}

ModelAnimation *sl_anim_resolve(const void *pointer)
{
    uintptr_t addr = (uintptr_t)pointer;
    size_t i;
    if (pointer == NULL || addr == 1)
        return (ModelAnimation *)pointer;
    if (addr >= sl_native_anim_base && addr - sl_native_anim_base < sl_native_anim_bytes)
        return sl_anim_from_offset(addr - sl_native_anim_base);
    for (i = 0; i < sl_native_anim_slots; ++i)
        if (sl_native_anims[i] == pointer)
            return sl_native_anims[i];
    fprintf(stderr, "sightline native: animation pointer outside decoded table: %p\n", pointer);
    exit(2);
}
#endif

void expand_ani_table_entries(s32** arg0)
{
    s32** var_v0;

    var_v0 = arg0;
    while (*var_v0 != 0) {
        if (*var_v0 != (s32*)1) {
            *var_v0 = (s32)((s32)*var_v0 + (s32)(&ptr_animation_table->data));
#ifndef __sgi
            /* Sightline native: the DMA'd header is big-endian; swap it once
             * here - the single point every animation passes through - so the
             * relocation below adds the base to real offsets instead of
             * byte-reversed ones. See sl_anim_header_swap. */
            {
                extern void sl_anim_header_swap(void *);
                sl_anim_header_swap((void *) *var_v0);
            }
#endif
            ((struct anim_entry *)*var_v0)->unk08 += (s32)&ptr_animation_table->data;
            ((struct anim_entry *)*var_v0)->unk10 += (s32)&ptr_animation_table->data;
        }
        var_v0++;
    }

    for (var_v0 = arg0; *var_v0 != 0; var_v0++) {
        if (*var_v0 != (s32*)1) {
            **var_v0 += (s32)&_animation_entriesSegmentRomStart;
        }
    }
}

void alloc_load_expand_ani_table(void)
{
    s32 animsDataSegmentSize;
    
    osCreateMesgQueue(&animMsgQ, animMesg, 8);
    initAnimationsBuffer(&D_80029D60, &animMsgQ, &dword_CODE_bss_80069458);
    
    animsDataSegmentSize = (s32)&_animation_dataSegmentEnd - (s32)&_animation_dataSegmentStart;
    
    ptr_animation_table = mempAllocBytesInBank(animsDataSegmentSize, MEMPOOL_PERMANENT);

    romCopy(ptr_animation_table, &_animation_dataSegmentRomStart, animsDataSegmentSize);
#if !defined(__sgi) && !defined(_WIN64)
    {
        extern void sl_anim_swap_region(void *base, u32 size);
        sl_anim_swap_region(ptr_animation_table, animsDataSegmentSize);
    }
#endif
#if defined(_WIN64)
    {
        size_t i;
        sl_native_anim_bytes = (size_t)animsDataSegmentSize;
        sl_native_anim_base = (uintptr_t)ptr_animation_table->data;
        sl_native_anim_slots = (sl_native_anim_bytes + 3) / 4;
        sl_native_anims = calloc(sl_native_anim_slots, sizeof(*sl_native_anims));
        if (sl_native_anims == NULL) {
            fprintf(stderr, "sightline native: animation index allocation failed\n");
            exit(2);
        }
        for (i = 0; animation_table_ptrs1[i] != 0; ++i) {
            if (animation_table_ptrs1[i] != 1)
                animation_table_ptrs1[i] = (uintptr_t)sl_anim_from_offset(animation_table_ptrs1[i]);
        }
        for (i = 0; animation_table_ptrs2[i] != NULL; ++i) {
            if (animation_table_ptrs2[i] != (ModelAnimation *)1)
                animation_table_ptrs2[i] = sl_anim_from_offset((uintptr_t)animation_table_ptrs2[i]);
        }
    }
#else
    expand_ani_table_entries((s32*)&animation_table_ptrs1);
    expand_ani_table_entries((s32*)&animation_table_ptrs2);
#endif
}
