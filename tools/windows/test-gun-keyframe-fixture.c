/* The half of tools/windows/test-gun-keyframe.c that needs the game's own
 * struct layouts, enums and prototypes. test-gun-keyframe.ps1 builds it with
 * the game's headers and the decomp class's flags, and links it against the
 * game's OWN src_game_gunfire.o, src_game_gun.o, src_game_matrixmath.o,
 * src_game_matrixmath_misc.o, src_game_quaternion.o and
 * src_game_sl_ported_asm.o.
 *
 * THE SITE. gunTickHandState's knife-slash arm (gunfire.c, the
 * GUN_ANIM_STATE_KNIFE_SLASH* block) selects one of gun.c's two raw keyframe
 * tables, D_80034CA4 (slash 1) or D_80034E0C (slash 2), into the local
 * var_a0_2 and passes it to gunSample1PTransform, which DEREFERENCES it. The
 * tables are statics: in the Win64 image, whose base is 0x140000000 with no
 * DYNAMIC_BASE, they always sit above 4 GB, so a 32-bit local keeps only an
 * unmapped low half.
 *
 * Nothing is mocked here that the test is about: the tables, the sampler, the
 * matrix and quaternion maths, the RNG and the function under test are the
 * build's own objects. This file supplies only the two globals whose defining
 * translation units (player.c, lv.c) are not linked, the player record the
 * entry conditions need, and byte-loop bzero/bcopy.
 *
 * THE CONTROL PATH. gunTickHandState's punch arm reaches the same sampler
 * through sp74, which is declared Weapon1PTransformKeyframe * and so was never
 * narrowed. fx_tick on a PUNCH state exercises it, which separates "the
 * keyframe carry is broken" from "the harness is broken". */
#include <ultra64.h>
#include <bondtypes.h>
#include <bondconstants.h>
#include "bondview.h"

/* the game objects' own entries */
void gunTickHandState(enum GUNHAND hand, s32 triggerOn);
s32 gunSample1PTransform(Weapon1PTransformKeyframe *keyframes, f32 time, Mtxf *matrix, GUNHAND hand);
u32 randomGetNext(void);
extern u64 g_randomSeed;

/* gun.c's two raw knife-slash keyframe tables */
extern u32 D_80034CA4[];
extern u32 D_80034E0C[];

/* owned by player.c and lv.c, which are not linked here */
struct player *g_CurrentPlayer;
s32 g_ClockTimer = 0;

static struct player s_player;

/* real, not placeholders: the objects' bzero/bcopy, as include/PR/os.h
 * declares them. A placeholder that returned its first argument would leave
 * the player record uninitialised and the result would not be the game's. */
void bzero(void *s, int n)
{
    u8 *p = (u8 *) s;
    while (n-- > 0) *p++ = 0;
}

void bcopy(const void *src, void *dst, int n)
{
    const u8 *s = (const u8 *) src;
    u8 *d = (u8 *) dst;
    while (n-- > 0) *d++ = *s++;
}

/* ---- the tables, as the game's own type ---- */

unsigned int fx_kf_bytes(void) { return (unsigned int) sizeof(Weapon1PTransformKeyframe); }
unsigned int fx_player_bytes(void) { return (unsigned int) sizeof(struct player); }
unsigned int fx_mtxf_bytes(void) { return (unsigned int) sizeof(Mtxf); }

/* the table address at its whole width, with no integer in between */
void *fx_table(int which)
{
    return which ? (void *) D_80034E0C : (void *) D_80034CA4;
}

static Weapon1PTransformKeyframe *kf(int which)
{
    return (Weapon1PTransformKeyframe *) fx_table(which);
}

int fx_kf_final(int which, int i) { return (int) kf(which)[i].isFinalKey; }
float fx_kf_dur(int which, int i) { return kf(which)[i].duration; }
float fx_kf_interp(int which, int i) { return kf(which)[i].interpParam; }
float fx_kf_pos(int which, int i, int axis) { return kf(which)[i].pos.f[axis]; }
float fx_kf_rot(int which, int i, int axis) { return kf(which)[i].rot.f[axis]; }

/* ---- the entry conditions ---- */

void fx_player_init(void)
{
    s32 h;

    bzero(&s_player, (int) sizeof(s_player));
    g_CurrentPlayer = &s_player;
    g_ClockTimer = 0;                      /* so field_890 is exactly what is set */
    s_player.cur_item_weapon_getname = ITEM_KNIFE;
    for (h = 0; h < 2; h++)
    {
        s_player.hands[h].weaponnum = ITEM_KNIFE;
        s_player.hands[h].weaponnum_watchmenu = -1;   /* < 0: use weaponnum */
        s_player.hands[h].weapon_action_state = GUN_ANIM_STATE_IDLE;
    }
}

void fx_set_sniper(int on)
{
    s_player.cur_item_weapon_getname = on ? ITEM_SNIPERRIFLE : ITEM_KNIFE;
}

/* one hand put into an animation state at an exact time, with the destination
 * matrix zeroed so a comparison against a freshly zeroed reference is exact */
void fx_set_hand(int hand, int state, int time)
{
    struct hand *h = &s_player.hands[hand];

    h->weapon_action_state = state;
    h->field_890 = time;
    h->field_88C = 0;
    h->field_888 = 0;
    h->field_92C = 0;
    h->weapon_firing_status = 0;
    h->weapon_current_animation = 0;
    h->weapon_ammo_in_magazine = 0;
    bzero(&h->field_8EC, (int) sizeof(h->field_8EC));
}

/* the function under test, from the build's own gunfire.o */
void fx_tick(int hand, int trigger)
{
    gunTickHandState((enum GUNHAND) hand, trigger);
}

void fx_hand_matrix(int hand, float *out16)
{
    s32 i, j;

    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++)
            out16[i * 4 + j] = s_player.hands[hand].field_8EC.m[i][j];
}

int fx_hand_state(int hand) { return s_player.hands[hand].weapon_action_state; }
int fx_hand_time(int hand) { return s_player.hands[hand].field_890; }
int fx_hand_f92C(int hand) { return s_player.hands[hand].field_92C; }
int fx_hand_f88C(int hand) { return s_player.hands[hand].field_88C; }
int fx_hand_f884(int hand) { return s_player.hands[hand].field_884; }
int fx_hand_f888(int hand) { return s_player.hands[hand].field_888; }
int fx_hand_hold(int hand) { return s_player.hands[hand].weapon_hold_time; }
int fx_hand_firing(int hand) { return s_player.hands[hand].weapon_firing_status; }

/* THE REFERENCE: the same sampler, same table, called with the table as a
 * pointer throughout. This is what the carried value must reproduce. */
int fx_direct_sample(int which, float time, int hand, float *out16)
{
    Mtxf m;
    s32 r, i, j;

    bzero(&m, (int) sizeof(m));
    r = gunSample1PTransform(kf(which), time, &m, (GUNHAND) hand);
    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++)
            out16[i * 4 + j] = m.m[i][j];
    return r;
}

/* The animation-state ids the driver drives, taken from bondconstants.h's own
 * enum rather than written out as numbers, so a renumbering cannot make the
 * test drive a different arm than it reports. */
static const s32 s_states[] = {
    GUN_ANIM_STATE_IDLE,
    GUN_ANIM_STATE_KNIFE_SLASH1_BEGIN,
    GUN_ANIM_STATE_KNIFE_SLASH1_STRIKE,
    GUN_ANIM_STATE_KNIFE_SLASH1_RECOVER,
    GUN_ANIM_STATE_KNIFE_SLASH2_BEGIN,
    GUN_ANIM_STATE_KNIFE_SLASH2_STRIKE,
    GUN_ANIM_STATE_KNIFE_SLASH2_RECOVER,
    GUN_ANIM_STATE_PUNCH1_STRIKE,
    GUN_ANIM_STATE_PUNCH1_RECOVER,
    GUN_ANIM_STATE_PUNCH2_STRIKE,
    GUN_ANIM_STATE_PUNCH2_RECOVER
};

int fx_state(int sel) { return (int) s_states[sel]; }
int fx_state_count(void) { return (int) ARRAYCOUNT(s_states); }

/* gunfire.c's own thresholds for this block, #undef'd after the function, so
 * the driver can keep its times inside the arms it means to drive */
int fx_slash_sound_time(void) { return 0x10; }   /* WHEN_11_FLD890_1 (VERSION_US) */
int fx_slash_flip_time(void) { return 0x18; }    /* WHEN_11_FLD890_2 (VERSION_US) */
int fx_punch_flip_time(void) { return 0x1e; }    /* WHEN_1E_FLD890  (VERSION_US) */

/* ---- the game's own RNG, for the seeded sweep ---- */

void fx_rng_set(unsigned long long seed) { g_randomSeed = (u64) seed; }
unsigned long long fx_rng_get(void) { return (unsigned long long) g_randomSeed; }
unsigned int fx_rng_next(void) { return randomGetNext(); }
