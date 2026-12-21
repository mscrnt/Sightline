#include <ultra64.h>
#ifndef __sgi
/* sqrtf, for the native head-speed continuity rule below. The cartridge build
 * never sees this include and its translation unit is unchanged. */
#include <math.h>
#endif
#include <limits.h>
#include <assets/animationtable_data.h>
#include <random.h>
#include "bondview.h"
#include "chrai.h"
#include "initanitable.h"
#include "lv.h"
#include "matrixmath.h"
#include "objecthandler.h"
#include "player.h"
#include "bondhead.h"
#include "model.h"


/**
 * Address 0x80036AD0.
*/
struct init_bond_anim_unk g_BondMoveAnimationSetup[2] = {
    // address 0x80036AD0 = g_BondMoveAnimationSetup + 0
    {PTR_ANIM_bond_eye_walk, 9.5f, 27.0f, 0.0f, 0.0f, 1.5f},
    // address 0x80036AE8 = g_BondMoveAnimationSetup + 24
    {PTR_ANIM_sprinting, 7.5f, 17.0f, 0.0f, 1.5f, 100.0f}
};





// forward declarations

void bheadUpdatePos(coord3d *vel);
void bheadUpdateRot(coord3d *lookvel, coord3d *upvel);
void bheadSetdamp(f32 headdamp);

// end forward declarations





void bheadFlipAnimation()
{
    g_CurrentPlayer->animFlipFlag = !g_CurrentPlayer->animFlipFlag;
#if defined(_WIN64)
    /* On the original 32-bit player layout, animFlipFlag is the embedded
     * head model's gunhand byte.  The native Win64 model has separate storage. */
    PLAYER_HEAD_MODEL(g_CurrentPlayer)->gunhand = g_CurrentPlayer->animFlipFlag;
#endif
}

void bheadUpdateIdleRoll()
{
    f32 mult = 1.0f / UINT_MAX;

	g_CurrentPlayer->standlook[g_CurrentPlayer->standcnt].f[0] = ((f32)randomGetNext() * mult - 0.5f) * 0.02f;
	g_CurrentPlayer->standlook[g_CurrentPlayer->standcnt].f[2] = 1;
	g_CurrentPlayer->standup[g_CurrentPlayer->standcnt].f[0] = ((f32)randomGetNext() * mult - 0.5f) * 0.02f;
	g_CurrentPlayer->standup[g_CurrentPlayer->standcnt].f[1] = 1;

	if (g_CurrentPlayer->standcnt)
    {
		g_CurrentPlayer->standlook[g_CurrentPlayer->standcnt].f[1] = (f32)randomGetNext() * mult * 0.01f;
		g_CurrentPlayer->standup[g_CurrentPlayer->standcnt].f[2] = (f32)randomGetNext() * mult * -0.01f;
	}
    else
    {
		g_CurrentPlayer->standlook[g_CurrentPlayer->standcnt].f[1] = (f32)randomGetNext() * mult * -0.01f;
		g_CurrentPlayer->standup[g_CurrentPlayer->standcnt].f[2] = (f32)randomGetNext() * mult * 0.01f;
	}

	g_CurrentPlayer->standcnt = 1 - g_CurrentPlayer->standcnt;
}

#ifndef __sgi
/* NATIVE SPRINT (#42) - HEAD-SPEED CONTINUITY ACROSS A DIRECTION CHANGE.
 *
 * WHAT IS WRONG WITHOUT IT, measured. bheadUpdatePos low-passes each component
 * of the head velocity independently. Smoothing components on their own makes
 * the smoothed vector cross the CHORD between the old direction and the new
 * one instead of following the arc, so a direction change at constant speed
 * comes out SLOWER than either end of it. For two equal-length directions t
 * apart the chord is shortest at cos(t/2) of them - 0.9239 at 45 degrees.
 *
 * On Dam, sprinting W and then W+D (build/diag/r026-phys): the realised
 * horizontal step equals the horizontal length of headpos tick for tick; both
 * components ramp together over about twenty-five ticks with successive
 * deviations shrinking by 0.926 each, which is the pole; and the step troughs
 * at 10.665 against 11.585 before the turn, a ratio of 0.9205 where the chord
 * predicts 0.9239. Both ends of the turn settle near 11.8, so the shortfall is
 * the chord alone - not the speed cap, not the run-up timer, and not the
 * ground, which stays in one room for the whole window.
 *
 * WHAT THE RULE MUST NOT DO. The walk cycle swings the head velocity's own
 * DIRECTION by a couple of degrees running dead straight, and much more from a
 * standstill. That is a chord too, and it is Rare's: it is part of how running
 * feels and it is not to be flattened. So the rule has to separate the chord
 * the COMMAND caused from the chord the sway causes, and act only on the first.
 * Measured on a first attempt that did not (build/diag/r026-new-phys): a rule
 * driven by the low-passed speed alone reached 1.014 on a straight sprint and
 * 1.176 starting from standstill, and moved straight running on 126 ticks of
 * 949.
 *
 * THE RULE. Run the same filter - same pole, same iteration count - on the head
 * velocity DE-ROTATED by the direction the speed block capped: w = R(-theta) v,
 * where theta is that direction's angle. De-rotating takes the commanded turn
 * out of the sequence and changes nothing else, sway included, because a
 * rotation preserves length. The correction factor is then
 *
 *     |smoothed w|  /  |smoothed v, horizontal|
 *
 * and the horizontal part of the smoothed head position is scaled by it.
 *
 * Why that is the right factor, and why it is exact rather than tuned:
 *   - With the command steady, R is constant, so smoothed w is just smoothed v
 *     rotated. The two lengths are equal and the factor is exactly 1. Straight
 *     running, a steady diagonal, the run-up from standstill and the whole step
 *     cycle are therefore left byte for byte as they were - not approximately,
 *     identically, and with no threshold deciding it.
 *   - While the command turns, the factor is the ratio between the length the
 *     smoothing would have produced had the turn been taken out and the length
 *     it did produce. That is the commanded chord and nothing else: the sway's
 *     own chord is present in both lengths and cancels.
 *   - The result is bounded: scaling by it leaves the speed at |smoothed w|,
 *     and the length of a smoothed vector can never exceed the smoothed length
 *     of the same sequence - which is the low-passed speed the body actually
 *     had. So the rule can fill a shortfall and can never manufacture speed
 *     above what the same held input reaches once it settles. That bound is
 *     also taken explicitly below, as the smaller of the two, so the ceiling
 *     does not rest on the argument alone.
 *   - The direction the player asked for is untouched, so no steering response
 *     is traded away for the speed.
 * The engine's own filter state is never written, so the correction cannot
 * accumulate and Rare's smoothing is unchanged for every other purpose.
 *
 * SL_HEAD_CONTINUITY_DEADBAND is float slack on the identity above, not a
 * tuning knob: with the command steady the factor is 1.0 up to last-bit
 * rounding, and the deadband is what keeps that rounding from writing to
 * headpos at all. It is subtracted from the shortfall rather than compared
 * against it, so the correction stays continuous where it does act. Its size
 * is measured, not chosen: over 949 ticks of a steady sprint the largest
 * residue the two filters disagreed by was 1.00112 on a held diagonal and
 * exactly 1.000000 running straight (build/diag/r026-new4full), so 0.004
 * clears the observed residue by three and a half times. The residue cannot
 * grow with time - both filters share one pole, which forgets at 0.93 a tick.
 *
 * SL_HEAD_CONTINUITY_LIMIT bounds how much of a shortfall is restored. It does
 * NOT bound the speed - that is bounded by the low-passed length whatever this
 * is set to. 1.5 restores every direction change up to 96 degrees in full; a
 * reversal, whose chord passes through zero, is restored only in part.
 */
#define SL_HEAD_CONTINUITY_DEADBAND 0.004f
#define SL_HEAD_CONTINUITY_LIMIT    1.5f

static void sl_head_speed_continuity(coord3d *vel, s32 was_reset, f32 pole)
{
    extern s32 sl_bond_sprint_dir(f32 *dirx, f32 *dirz);
    extern int sl_sprint_probe_enabled(void);
    extern void sl_sprint_cont_probe(f32 target, f32 before, f32 kcmd,
                                     f32 kspeed, f32 factor);

    /* PER-PLAYER STATE in a native sidecar, not in the player struct, so the
     * cartridge's layout is left alone. Slot i belongs to g_playerPointers[i]
     * and to nothing else, so a split-screen pass cannot read another player's
     * history.
     *
     * EVERY RESET PATH, explicitly:
     *   - the owner pointer no longer matches g_playerPointers[i]: a stage
     *     load, a change of player count, or any re-allocation of the players
     *     zeroes that slot, so no state crosses a level boundary;
     *   - resetheadpos: the cartridge zeroes the horizontal sum on a spawn, a
     *     respawn or a teleport, and this zeroes the length beside it, so both
     *     filters restart from the same place;
     *   - a slot with no player stays at zero and is never read;
     *   - sprint released: the de-rotated filter is dropped on the spot, and
     *     re-seeded from the engine's own sum when sprint next engages, so it
     *     starts equal to it rather than carrying anything across the gap.
     * Of the two pieces of state here, the LENGTH filter runs on every call,
     * sprinting or not, exactly as the engine's vector filter does, so it is
     * never stale; the DE-ROTATED filter exists only while the rule may act,
     * and is seeded rather than carried, so it cannot be stale either.
     * Suspending the whole head update - the watch menu, a frozen pass - stops
     * both the length filter and the engine's together, which is why those two
     * cannot drift apart there. */
    static f32 sl_sum[4];
    static f32 sl_wx[4];
    static f32 sl_wz[4];
    static s32 sl_wlive[4];
    static struct player *sl_owner[4];

    s32 i;
    s32 slot = -1;
    f32 dirx = 0.0f;
    f32 dirz = 1.0f;
    f32 vmag, hmag, target, wmag, wx, wz, kcmd, kspeed, factor;

    for (i = 0; i < 4; i++)
    {
        if (sl_owner[i] != g_playerPointers[i])
        {
            sl_owner[i] = g_playerPointers[i];
            sl_sum[i] = 0.0f;
            sl_wlive[i] = 0;
        }
        if (g_playerPointers[i] == g_CurrentPlayer)
        {
            slot = i;
        }
    }
    if (slot < 0)
    {
        return;
    }
    if (was_reset)
    {
        sl_sum[slot] = 0.0f;
        sl_wlive[slot] = 0;
    }

    vmag = sqrtf((vel->f[0] * vel->f[0]) + (vel->f[2] * vel->f[2]));
    for (i = 0; i < g_ClockTimer; i++)
    {
        sl_sum[slot] = ((pole * sl_sum[slot]) + vmag);
    }
    target = (sl_sum[slot] * (1.0f - pole));

    /* Past here the rule acts. Everything above is bookkeeping that runs on
     * every call so that it cannot be stale; nothing above touches the player. */
    if (sl_bond_sprint_dir(&dirx, &dirz) == 0)
    {
        /* Not sprinting, so the commanded direction has no meaning. Dropping
         * the filter here is what makes the first sprinting tick after any gap
         * start from the direction then held, which is why engaging Sprint
         * mid-stride is not itself read as a turn. */
        sl_wlive[slot] = 0;
        return;
    }

    /* The head velocity with the commanded turn taken out: w = R(-theta) v,
     * built from the commanded direction's own cosine and sine, which is what
     * dirz and dirx are. */
    wx = ((dirz * vel->f[0]) - (dirx * vel->f[2]));
    wz = ((dirx * vel->f[0]) + (dirz * vel->f[2]));

    if (sl_wlive[slot] == 0)
    {
        /* Seeded as the engine's own sum de-rotated by today's direction, so
         * the two lengths start equal and the factor is exactly 1 until the
         * command actually moves. */
        sl_wx[slot] = ((dirz * g_CurrentPlayer->headpossum.f[0])
                     - (dirx * g_CurrentPlayer->headpossum.f[2]));
        sl_wz[slot] = ((dirx * g_CurrentPlayer->headpossum.f[0])
                     + (dirz * g_CurrentPlayer->headpossum.f[2]));
        sl_wlive[slot] = 1;
    }
    else
    {
        for (i = 0; i < g_ClockTimer; i++)
        {
            sl_wx[slot] = ((pole * sl_wx[slot]) + wx);
            sl_wz[slot] = ((pole * sl_wz[slot]) + wz);
        }
    }
    wmag = (1.0f - pole)
         * sqrtf((sl_wx[slot] * sl_wx[slot]) + (sl_wz[slot] * sl_wz[slot]));

    hmag = sqrtf((g_CurrentPlayer->headpos.f[0] * g_CurrentPlayer->headpos.f[0])
               + (g_CurrentPlayer->headpos.f[2] * g_CurrentPlayer->headpos.f[2]));
    kcmd = (hmag > 0.0001f) ? (wmag / hmag) : 1.0f;
    kspeed = (hmag > 0.0001f) ? (target / hmag) : 1.0f;
    factor = (kcmd < kspeed) ? kcmd : kspeed;
    factor = (factor - 1.0f) - SL_HEAD_CONTINUITY_DEADBAND;
    if (factor > 0.0f)
    {
        factor += 1.0f;
        if (factor > SL_HEAD_CONTINUITY_LIMIT)
        {
            factor = SL_HEAD_CONTINUITY_LIMIT;
        }
        g_CurrentPlayer->headpos.f[0] *= factor;
        g_CurrentPlayer->headpos.f[2] *= factor;
    }
    else
    {
        factor = 1.0f;
    }

    /* DIAGNOSTIC ONLY, and only when SL_SPRINT_DBG is set - the gate is cached
     * in sl_sprint_probe_enabled, so an ordinary run tests one integer. It is
     * reported on every tick the rule is REACHED, with both bounds and the
     * factor actually applied, so a tick it stood aside on is a measurement
     * too and which bound was binding is visible rather than argued. */
    if (sl_sprint_probe_enabled())
    {
        sl_sprint_cont_probe(target, hmag, kcmd, kspeed, factor);
    }
}
#endif

#ifndef __sgi
/* NATIVE SPRINT (#42) - HANDING BACK THE SPRINT'S OWN SHARE OF THE HEAD FILTER
 * WHEN THE PLAYER LETS GO OF SHIFT.
 *
 * WHAT IS WRONG WITHOUT IT, measured, and WHOSE BEHAVIOUR IT IS. The speed
 * block withdraws the sprint scale in ONE tick - measured on Dam's start
 * corridor with the fixture below, the animation drive falls 1.527 -> 1.080 on
 * the first released tick - but the displacement does not follow it, because
 * bheadUpdatePos low-passes the head velocity at a pole of 0.93 and that
 * filter still holds a sprint's worth of history. Measured on the pair-noshift
 * route (build/diag/r031-release-arms): the step falls 11.586 -> 8.389 over
 * about thirty retraces with successive residuals shrinking by 0.92-0.94 a
 * retrace, which is that pole and nothing else. Rare's own speed boost is not
 * involved - speedboost measured 1.000 and the run-up timer peaked at 80,
 * under the three-second threshold - and neither is the head-speed continuity
 * rule above: a binary built at the commit BEFORE that rule produces a
 * byte-identical series on all 949 retraces of this route, and the rule's own
 * factor is 1.0 on every one of them.
 *
 * So the DECAY PROFILE is Rare's, and it is preserved: the same filter, the
 * same pole, untouched. What is NOT Rare's is the velocity the filter is
 * remembering. Nothing in the cartridge ever asks it to carry a speed above
 * the walk cycle's own, so the half second of above-walk travel after the key
 * comes up is the sprint feature's residue in Rare's filter, not Rare's
 * behaviour. This rule removes exactly that residue and leaves the filter to
 * carry on with what the cartridge would have put in it.
 *
 * THE RULE, and why it is a SHADOW FILTER rather than a division. The speed
 * block multiplies both movement scalars by a factor r while sprint is
 * engaged. The obvious correction - divide the horizontal filter state by r
 * when the player lets go - is WRONG for any engagement shorter than the
 * filter's own memory: after five ticks of sprint the state is still mostly
 * walk-speed history, and dividing all of it by 1.41 would drop the player
 * BELOW walking speed, an artefact the fix would have introduced. So the
 * excess is tracked as its own quantity:
 *
 *   each tick, with the SAME recurrence and the SAME iteration count as the
 *   state it shadows:   ex = pole * ex + vel * (1 - 1/r)
 *
 * `vel * (1 - 1/r)` is the share of this tick's head velocity the factor put
 * there. Because the filter is linear and the shadow is driven by a share of
 * the same input, ex is at every tick exactly the part of headpossum that
 * exists because of the scale - for an engagement of any length, for an r that
 * changes during it, and from a standstill. Subtracting it leaves the state
 * the un-sprinted history would have produced, so there is no undershoot to
 * bound and no engagement-length case to handle.
 *
 * The shadow is a VECTOR in the same frame as the state it corrects, and it is
 * deliberately NOT de-rotated the way the continuity rule above is. That rule
 * has to separate a commanded turn from the walk cycle's sway, which is a
 * question about direction; this one only has to know how much of the state is
 * the scale's, and a turn rotates the excess and the state together. Checked
 * rather than assumed: the shadow accumulates the same per-tick vectors the
 * engine's own sum does, scaled by (1 - 1/r), so any rotation present in one
 * sequence is present in the other.
 *
 * WHAT IT IS EXACT TO, stated as a boundary rather than claimed away. The
 * share above assumes the realised head velocity scales with the factor the
 * speed block applied. It very nearly does and not exactly: measured on the
 * same run, steady sprint settles at 11.7618 units a tick against the walk
 * control's 8.3747 - a realised ratio of 1.4045 where r is 1.41421 - so the
 * share over-states the excess by 0.65 per cent of it, about 0.02 units a tick
 * out of a 3.39 unit excess. That is a quarter of the stride cycle's own
 * four-per-cent swing, which is the tolerance every figure here is measured
 * against anyway. The residue is bounded by the same linearity and cannot
 * accumulate: the shadow is consumed when it is handed back and restarts at
 * zero.
 *
 * WHEN IT ACTS: on a tick the SPRINT LEVEL is not held, with a non-zero
 * shadow. See sl_bond_sprint_scale (src/game/bondview2.c) for why the level
 * and not the engagement - in short, a tick with no movement command must not
 * cost the player the whole accumulated excess. While the level is held the
 * shadow grows or decays beside the engine's filter and nothing is written to
 * the player, so a sprinting turn, a held diagonal, aiming or crouching with
 * Shift still down all behave exactly as they did.
 *
 * WHAT IT CANNOT DO, by construction rather than by care:
 *   - it cannot raise a speed. r >= 1.0 wherever it is published, so the
 *     excess is in the direction of travel and subtracting it shortens the
 *     state. The two rails below refuse the other outcomes outright and are
 *     counted, so "they never fired" is a measurement.
 *   - it cannot touch the cartridge. The whole block is #ifndef __sgi.
 *   - it cannot touch a player who is not sprinting. With sprint_enabled 0 -
 *     the default, and the setting is "original movement" - the level is never
 *     held, so r is always 1.0, the shadow is always zero and nothing is
 *     written.
 *   - it cannot touch a controller. The speed block's channels gate means the
 *     pad never sprints, so the level never comes up for a pad-only player.
 *   - it cannot touch the vertical. Only f[0] and f[2] are read or written;
 *     the scale was never applied to f[1].
 *
 * HOW MUCH IS HANDED BACK PER TICK, and why not all of it. The subtraction is
 * exact whether it happens in one tick or over several: a share of the tracked
 * excess is handed back and the remainder stays tracked, decaying with the
 * same pole, so the total handed back is the same either way and no share can
 * undershoot. Handing it ALL back at once is exact and instant, and measured,
 * it is also a step no other part of this game makes - 3.3399 units of
 * horizontal displacement in one tick against the largest the game's own code
 * produces on the same ground, 0.8120 at a commanded stop out of a sprint. The
 * default share is therefore the largest one whose step stays inside that
 * figure, which measured as 0.20 (-0.8140 units, 1.00 times the game's own),
 * and it still removes the excess promptly: within 5 per cent of the walking
 * control 5 ticks after the release and within 1 per cent by 8, against 29
 * ticks with the rule off. The figures for every share measured, and the
 * alternative of handing it all back, are in docs/divergences.md.
 *
 * SL_SPRINT_RELEASE overrides that share, read once. 0 restores the behaviour
 * measured above, which is what the regression uses as its positive control
 * inside one binary, and 1.0 is the whole excess on the tick the key comes up.
 * It is not a tuning knob for the default path - the default comes from the
 * reader in src/native, and the variable's absence is what every shipped run
 * sees. */
static void sl_head_sprint_release(coord3d *vel, s32 was_reset, f32 pole)
{
    extern s32 sl_bond_sprint_scale(f32 *factor);
    extern f32 sl_sprint_release_share(void);
    extern int sl_sprint_probe_enabled(void);
    extern void sl_sprint_rel_probe(f32 ex_x, f32 ex_z, f32 before, f32 after,
                                    f32 factor, s32 handed, s32 railed);

    /* PER-PLAYER, in a native sidecar, so the cartridge's player layout is
     * left alone - the same arrangement, and the same reset paths, as the
     * continuity rule above. Slot i belongs to g_playerPointers[i]; a stage
     * load, a change of player count or any re-allocation changes that pointer
     * and zeroes the slot, so no excess crosses a level boundary. resetheadpos
     * zeroes it beside the engine's own horizontal sum, because both filters
     * have to restart from the same place. */
    static f32 sl_ex[4][2];
    static struct player *sl_owner[4];
    static int sl_share_init = -1;
    /* Overwritten from sl_sprint_release_share below before any use, so this
     * initialiser is not the default - that figure, and the measurement behind
     * it, live in the reader. It is 0 deliberately: 0 is the inert value, so an
     * edit that lost the read would stand the rule down rather than apply an
     * unmeasured share. */
    static f32 sl_share = 0.0f;

    s32 i;
    s32 slot = -1;
    s32 held;
    f32 factor = 1.0f;
    f32 in_x, in_z, sx, sz, cx, cz, before, after, hand;

    /* The control is READ IN src/native, not here, and cached here. This
     * translation unit is the cartridge's, and an environment read needs
     * stdlib declarations it does not carry - an implicitly declared getenv
     * returns int, which truncates a pointer on a 64-bit host and is a
     * measured trap in this tree. */
    if (sl_share_init < 0) {
        sl_share_init = 1;
        sl_share = sl_sprint_release_share();
    }

    for (i = 0; i < 4; i++) {
        if (sl_owner[i] != g_playerPointers[i]) {
            sl_owner[i] = g_playerPointers[i];
            sl_ex[i][0] = 0.0f;
            sl_ex[i][1] = 0.0f;
        }
        if (g_playerPointers[i] == g_CurrentPlayer) {
            slot = i;
        }
    }
    if (slot < 0) {
        return;
    }
    if (was_reset) {
        sl_ex[slot][0] = 0.0f;
        sl_ex[slot][1] = 0.0f;
    }

    held = sl_bond_sprint_scale(&factor);
    /* A FACTOR AT OR UNDER 1 CONTRIBUTED NOTHING, so the shadow takes no input
     * and simply decays. That is the ordinary case, and it covers more than it
     * looks: the published factor is reset to 1.0 at the top of every input
     * pass (src/game/bondview2.c), so a tick on which the speed block did not
     * scale - sprint released, aiming, crouched, no movement command, a held
     * diagonal whose request already equals the cap - publishes 1.0 and feeds
     * the shadow nothing, without this code having to repeat the block's gate
     * list. Checked rather than argued: an explicit `held &&` here, which is
     * what that reasoning would add, changed not one tick of any of the 16
     * routes (build/diag/r031-fixarms2/compare-gate-out.txt, two binaries,
     * 949 ticks each, 0 differing), so the reset is doing the work. */
    in_x = 0.0f;
    in_z = 0.0f;
    if (factor > 1.0f) {
        f32 part = 1.0f - (1.0f / factor);

        in_x = vel->f[0] * part;
        in_z = vel->f[2] * part;
    }
    /* THE SAME RECURRENCE AND THE SAME COUNT as the sum this shadows, taken
     * from the loop above rather than restated, so the two cannot drift. */
    for (i = 0; i < g_ClockTimer; i++) {
        sl_ex[slot][0] = ((pole * sl_ex[slot][0]) + in_x);
        sl_ex[slot][1] = ((pole * sl_ex[slot][1]) + in_z);
    }

    if (held || sl_share <= 0.0f) {
        return;                        /* nothing is written to the player */
    }
    if (sl_ex[slot][0] == 0.0f && sl_ex[slot][1] == 0.0f) {
        return;
    }

    sx = g_CurrentPlayer->headpossum.f[0];
    sz = g_CurrentPlayer->headpossum.f[2];
    hand = sl_share;
    cx = sx - (hand * sl_ex[slot][0]);
    cz = sz - (hand * sl_ex[slot][1]);
    before = sqrtf((sx * sx) + (sz * sz));
    after = sqrtf((cx * cx) + (cz * cz));

    /* THE TWO RAILS. Neither should ever fire - the excess is a share of the
     * same input the state is built from, so it is shorter than the state and
     * points the same way - and both are counted by the probe so that is a
     * measurement rather than an argument. A rail firing means the shadow and
     * the state have come apart, and standing aside is the only safe answer:
     * writing a longer state would manufacture speed, and writing a reversed
     * one would turn the player around. */
    {
        s32 railed = 0;

        if (after > before) {
            railed = 1;                /* refuse: this would add speed */
        } else if (((cx * sx) + (cz * sz)) < 0.0f) {
            railed = 2;                /* refuse: this would reverse travel */
        } else {
            g_CurrentPlayer->headpossum.f[0] = cx;
            g_CurrentPlayer->headpossum.f[2] = cz;
            sl_ex[slot][0] -= (hand * sl_ex[slot][0]);
            sl_ex[slot][1] -= (hand * sl_ex[slot][1]);
        }

        /* DIAGNOSTIC ONLY, and only when SL_SPRINT_DBG is set, with the gate
         * cached in sl_sprint_probe_enabled so an ordinary run tests one
         * integer. Reported on every tick the rule REACHES this point, with
         * both lengths and whether a rail fired, so a tick it stood aside on
         * is a measurement too. */
        if (sl_sprint_probe_enabled()) {
            sl_sprint_rel_probe(sl_ex[slot][0], sl_ex[slot][1], before, after,
                                factor, railed == 0 ? 1 : 0, railed);
        }
    }
}
#endif

void bheadUpdatePos(coord3d *vel)
{
#if defined(VERSION_EU)
#define CURRENTPLAYERUPDATEHEADPOS_SCALE 0.916599988937f
#else
#define CURRENTPLAYERUPDATEHEADPOS_SCALE 0.93f
#endif
    s32 i;
#ifndef __sgi
    /* Captured before the cartridge consumes it below: the continuity rule's
     * own filter has to restart on exactly the ticks this one does. */
    s32 sl_was_reset = g_CurrentPlayer->resetheadpos;
#endif

    if (g_CurrentPlayer->resetheadpos)
    {
        g_CurrentPlayer->headpossum.f[0] = 0.0f;
        g_CurrentPlayer->headpossum.f[1] = (vel->f[1] / (1.0f - CURRENTPLAYERUPDATEHEADPOS_SCALE));
        g_CurrentPlayer->headpossum.f[2] = 0.0f;

        g_CurrentPlayer->resetheadpos = FALSE;
    }

    for (i = 0; i < g_ClockTimer; i++)
    {
        g_CurrentPlayer->headpossum.f[0] = ((CURRENTPLAYERUPDATEHEADPOS_SCALE * g_CurrentPlayer->headpossum.f[0]) + vel->f[0]);
        g_CurrentPlayer->headpossum.f[1] = ((CURRENTPLAYERUPDATEHEADPOS_SCALE * g_CurrentPlayer->headpossum.f[1]) + vel->f[1]);
        g_CurrentPlayer->headpossum.f[2] = ((CURRENTPLAYERUPDATEHEADPOS_SCALE * g_CurrentPlayer->headpossum.f[2]) + vel->f[2]);
    }

#ifndef __sgi
    /* BEFORE headpos is taken from the sum, so the tick the player lets go of
     * Shift is already corrected rather than corrected one tick late, and
     * AFTER the loop above, so the shadow has seen exactly the input the sum
     * has. The pole is passed rather than re-declared for the same reason the
     * continuity rule's is. */
    sl_head_sprint_release(vel, sl_was_reset, CURRENTPLAYERUPDATEHEADPOS_SCALE);
#endif

    g_CurrentPlayer->headpos.f[0] = (g_CurrentPlayer->headpossum.f[0] * (1.0f - CURRENTPLAYERUPDATEHEADPOS_SCALE));
    g_CurrentPlayer->headpos.f[1] = (g_CurrentPlayer->headpossum.f[1] * (1.0f - CURRENTPLAYERUPDATEHEADPOS_SCALE));
    g_CurrentPlayer->headpos.f[2] = (g_CurrentPlayer->headpossum.f[2] * (1.0f - CURRENTPLAYERUPDATEHEADPOS_SCALE));
#ifndef __sgi
    /* The pole is passed rather than re-declared, so the continuity filter
     * cannot drift out of step with the one above it. */
    sl_head_speed_continuity(vel, sl_was_reset, CURRENTPLAYERUPDATEHEADPOS_SCALE);
#endif
#undef CURRENTPLAYERUPDATEHEADPOS_SCALE
}

void bheadUpdateRot(coord3d *lookvel, coord3d *upvel)
{
	s32 i;

	if (g_CurrentPlayer->resetheadrot)
    {
		g_CurrentPlayer->headlooksum.f[0] = lookvel->f[0] / (1.0f - g_CurrentPlayer->headdamp);
		g_CurrentPlayer->headlooksum.f[1] = lookvel->f[1] / (1.0f - g_CurrentPlayer->headdamp);
		g_CurrentPlayer->headlooksum.f[2] = lookvel->f[2] / (1.0f - g_CurrentPlayer->headdamp);

        g_CurrentPlayer->headupsum.f[0] = upvel->f[0] / (1.0f - g_CurrentPlayer->headdamp);
		g_CurrentPlayer->headupsum.f[1] = upvel->f[1] / (1.0f - g_CurrentPlayer->headdamp);
		g_CurrentPlayer->headupsum.f[2] = upvel->f[2] / (1.0f - g_CurrentPlayer->headdamp);

		g_CurrentPlayer->resetheadrot = FALSE;
	}

	for (i = 0; i < g_ClockTimer; i++)
    {
		g_CurrentPlayer->headlooksum.f[0] = g_CurrentPlayer->headdamp * g_CurrentPlayer->headlooksum.f[0] + lookvel->f[0];
		g_CurrentPlayer->headlooksum.f[1] = g_CurrentPlayer->headdamp * g_CurrentPlayer->headlooksum.f[1] + lookvel->f[1];
		g_CurrentPlayer->headlooksum.f[2] = g_CurrentPlayer->headdamp * g_CurrentPlayer->headlooksum.f[2] + lookvel->f[2];

        g_CurrentPlayer->headupsum.f[0] = g_CurrentPlayer->headdamp * g_CurrentPlayer->headupsum.f[0] + upvel->f[0];
		g_CurrentPlayer->headupsum.f[1] = g_CurrentPlayer->headdamp * g_CurrentPlayer->headupsum.f[1] + upvel->f[1];
		g_CurrentPlayer->headupsum.f[2] = g_CurrentPlayer->headdamp * g_CurrentPlayer->headupsum.f[2] + upvel->f[2];
	}

	g_CurrentPlayer->headlook.f[0] = g_CurrentPlayer->headlooksum.f[0] * (1.0f - g_CurrentPlayer->headdamp);
	g_CurrentPlayer->headlook.f[1] = g_CurrentPlayer->headlooksum.f[1] * (1.0f - g_CurrentPlayer->headdamp);
	g_CurrentPlayer->headlook.f[2] = g_CurrentPlayer->headlooksum.f[2] * (1.0f - g_CurrentPlayer->headdamp);

    g_CurrentPlayer->headup.f[0] = g_CurrentPlayer->headupsum.f[0] * (1.0f - g_CurrentPlayer->headdamp);
	g_CurrentPlayer->headup.f[1] = g_CurrentPlayer->headupsum.f[1] * (1.0f - g_CurrentPlayer->headdamp);
	g_CurrentPlayer->headup.f[2] = g_CurrentPlayer->headupsum.f[2] * (1.0f - g_CurrentPlayer->headdamp);
}

void bheadSetdamp(f32 headdamp)
{
	if (headdamp != g_CurrentPlayer->headdamp)
    {
		f32 divisor = 1.0f - headdamp;

        g_CurrentPlayer->headlooksum.f[0] = (g_CurrentPlayer->headlooksum.f[0] * (1.0f - g_CurrentPlayer->headdamp)) / divisor;
		g_CurrentPlayer->headlooksum.f[1] = (g_CurrentPlayer->headlooksum.f[1] * (1.0f - g_CurrentPlayer->headdamp)) / divisor;
		g_CurrentPlayer->headlooksum.f[2] = (g_CurrentPlayer->headlooksum.f[2] * (1.0f - g_CurrentPlayer->headdamp)) / divisor;

        g_CurrentPlayer->headupsum.f[0] = (g_CurrentPlayer->headupsum.f[0] * (1.0f - g_CurrentPlayer->headdamp)) / divisor;
		g_CurrentPlayer->headupsum.f[1] = (g_CurrentPlayer->headupsum.f[1] * (1.0f - g_CurrentPlayer->headdamp)) / divisor;
		g_CurrentPlayer->headupsum.f[2] = (g_CurrentPlayer->headupsum.f[2] * (1.0f - g_CurrentPlayer->headdamp)) / divisor;

        g_CurrentPlayer->headdamp = headdamp;
	}
}


/**
 * Address 0x80036B00.
*/
coord3d initialHeadPosition = { 0.0f, 0.0f, 0.0f };

/**
 * Address 0x80036B0C.
*/
coord3d headLookDirection = { 0.0f, 0.0f, 1.0f };

/**
 * Address 0x80036B18.
*/
coord3d headUpDirection = { 0.0f, 1.0f, 0.0f };

/**
 * Address 0x80036B24.
*/
ModelRenderData headModelRenderData = {NULL,
                              TRUE,
                              0x00000003,
                              NULL,
                              NULL,
                              0,
                              0,
                              0,
                              0,
                              0,
                              0,
                              0,
                              0,
                              {0, 0, 0, 0},
                              {0, 0, 0, 0},
                              CULLMODE_BOTH};
/**
 * Address 0x80036B64.
*/
coord3d D_80036B64 = { 0.0f, 0.0f, 0.0f };




/**
 * Updates the head movement based on the player's speed and animation state.
 */
void bheadUpdate(f32 percent_speed, f32 speedsideways)
{
    coord3d headpos;
    coord3d lookvel;
    coord3d upvel;
    f32 abs_anim_speed;
    ModelRenderData renderData;
    Mtxf sp40;
    coord3d offset;
    u32 isMergable;

    headpos = initialHeadPosition;
    lookvel = headLookDirection;
    upvel = headUpDirection;

    abs_anim_speed = modelGetAbsAnimSpeed(PLAYER_HEAD_MODEL(g_CurrentPlayer));

    if (g_CurrentPlayer->headanim == 0)
    {
        if (abs_anim_speed > 0.7f)
        {
            g_CurrentPlayer->headamplitude = 1.0f;
        }
        else if (abs_anim_speed > 0.1f)
        {
            g_CurrentPlayer->headamplitude = (((abs_anim_speed - 0.1f) * 0.6f) / 0.59999996f) + 0.4f;
        }
        else
        {
            g_CurrentPlayer->headamplitude = 0.4f;
        }

        g_CurrentPlayer->sideamplitude = g_CurrentPlayer->headamplitude;
    }
    else if (g_CurrentPlayer->headanim == 1)
    {
        g_CurrentPlayer->headamplitude = 0.9f;
        g_CurrentPlayer->sideamplitude = 0.5f;
    }
    else
    {
        g_CurrentPlayer->headamplitude = 1.0f;
        g_CurrentPlayer->sideamplitude = g_CurrentPlayer->headamplitude;
    }

    renderData = headModelRenderData;
    offset = D_80036B64;

    isMergable = modelIsAnimMergingEnabled();

    g_CurrentPlayer->resetheadtick = FALSE;

    modelSetAnimMergingEnabled(0);
    modelTickAnim(PLAYER_HEAD_MODEL(g_CurrentPlayer), g_ClockTimer, 1);
    modelSetAnimMergingEnabled((s32) isMergable);

    subcalcpos(PLAYER_HEAD_MODEL(g_CurrentPlayer));
    matrix_4x4_set_identity(&sp40);

    renderData.basemtx = &sp40;
    renderData.mtxlist = &g_CurrentPlayer->bondheadmatrices[0];

    subcalcmatrices(&renderData, PLAYER_HEAD_MODEL(g_CurrentPlayer));

    g_CurrentPlayer->headbodyoffset.f[0] = g_CurrentPlayer->standbodyoffset.x;
    g_CurrentPlayer->headbodyoffset.f[1] = g_CurrentPlayer->standbodyoffset.y;
    g_CurrentPlayer->headbodyoffset.f[2] = g_CurrentPlayer->standbodyoffset.z;

    getsuboffset(PLAYER_HEAD_MODEL(g_CurrentPlayer), (struct float3 *) &offset);

    offset.f[0] -= g_CurrentPlayer->bondheadmatrices[0].m[3][0];
    offset.f[2] -= g_CurrentPlayer->bondheadmatrices[0].m[3][2];

    setsuboffset(PLAYER_HEAD_MODEL(g_CurrentPlayer), (coord3d *) &offset);

    if (abs_anim_speed > 0.0f)
    {
        g_CurrentPlayer->bondheadmatrices[0].m[3][0] += speedsideways;
        g_CurrentPlayer->bondheadmatrices[0].m[3][2] *= percent_speed;

        if (g_ClockTimer > 0)
        {
            g_CurrentPlayer->bondheadmatrices[0].m[3][0] /= g_GlobalTimerDelta;
            g_CurrentPlayer->bondheadmatrices[0].m[3][2] /= g_GlobalTimerDelta;
        }

        headpos.f[0] =   g_CurrentPlayer->bondheadmatrices[0].m[3][0] * g_CurrentPlayer->headamplitude;
        headpos.f[1] = ((g_CurrentPlayer->bondheadmatrices[0].m[3][1] - g_CurrentPlayer->standheight) * g_CurrentPlayer->headamplitude) + g_CurrentPlayer->standheight;
        headpos.f[2] =   g_CurrentPlayer->bondheadmatrices[0].m[3][2] * g_CurrentPlayer->headamplitude;

        if (g_CurrentPlayer->headanim >= 0)
        {
            lookvel.f[0] = g_CurrentPlayer->bondheadmatrices[0].m[2][0] * g_CurrentPlayer->sideamplitude;
            lookvel.f[1] = g_CurrentPlayer->bondheadmatrices[0].m[2][1] * g_CurrentPlayer->headamplitude;
            lookvel.f[2] = ((g_CurrentPlayer->bondheadmatrices[0].m[2][2] - 1.0f) * g_CurrentPlayer->headamplitude) + 1.0f;

            upvel.f[0] = g_CurrentPlayer->bondheadmatrices[0].m[1][0] * g_CurrentPlayer->headamplitude;
            upvel.f[1] = ((g_CurrentPlayer->bondheadmatrices[0].m[1][1] - 1.0f) * g_CurrentPlayer->headamplitude) + 1.0f;
            upvel.f[2] = g_CurrentPlayer->bondheadmatrices[0].m[1][2] * g_CurrentPlayer->headamplitude;

            g_CurrentPlayer->headwalkingtime60 += g_ClockTimer;

#if defined(VERSION_EU)
            if (g_CurrentPlayer->headwalkingtime60 > TICKS_PER_SECOND)
            {
                bheadSetdamp(0.916599988937f);
            }
            else
            {
                bheadSetdamp(0.987999975681f);
            }
#else
            if (g_CurrentPlayer->headwalkingtime60 > TICKS_PER_SECOND)
            {
                bheadSetdamp(0.93f);
            }
            else
            {
                bheadSetdamp(0.99f);
            }
#endif
        }
        else
        {
            lookvel.f[0] = g_CurrentPlayer->bondheadmatrices[0].m[2][0];
            lookvel.f[1] = g_CurrentPlayer->bondheadmatrices[0].m[2][1];
            lookvel.f[2] = g_CurrentPlayer->bondheadmatrices[0].m[2][2];

            upvel.f[0] = g_CurrentPlayer->bondheadmatrices[0].m[1][0];
            upvel.f[1] = g_CurrentPlayer->bondheadmatrices[0].m[1][1];
            upvel.f[2] = g_CurrentPlayer->bondheadmatrices[0].m[1][2];

            bheadSetdamp(0.85f);
        }
    }
    else
    {
        g_CurrentPlayer->headbodyoffset.f[0] = g_CurrentPlayer->standbodyoffset.x;
        g_CurrentPlayer->headbodyoffset.f[1] = g_CurrentPlayer->standbodyoffset.y;
        g_CurrentPlayer->headbodyoffset.f[2] = g_CurrentPlayer->standbodyoffset.z;

        headpos.f[0] = 0.0f;
        headpos.f[1] = g_CurrentPlayer->standheight;
        headpos.f[2] = 0.0f;

        g_CurrentPlayer->headwalkingtime60 = 0;
#if defined(VERSION_EU)
        bheadSetdamp(0.987999975681f);
#else
        bheadSetdamp(0.99f);
#endif
        g_CurrentPlayer->standfrac += (0.008333334f + (0.025000002f * bondviewGetBondBreathing())) * g_GlobalTimerDelta;

        if (g_CurrentPlayer->standfrac >= 1.0f)
        {
            bheadUpdateIdleRoll();
            g_CurrentPlayer->standfrac -= 1.0f;
        }

        // result = x vector plus ((y - x vector) * scaler)
        // lookvel = ...
        vec3Lerp(
            &g_CurrentPlayer->standlook[g_CurrentPlayer->standcnt].f[0],
            &g_CurrentPlayer->standlook[1 - g_CurrentPlayer->standcnt].f[0],
            g_CurrentPlayer->standfrac,
            &lookvel);

        lookvel.f[0] *= (1.0f + (5.0f * bondviewGetBondBreathing()));
        lookvel.f[1] *= (1.0f + (5.0f * bondviewGetBondBreathing()));

        // result = x vector plus ((y - x vector) * scaler)
        // upvel = ...
        vec3Lerp(
            &g_CurrentPlayer->standup[g_CurrentPlayer->standcnt].f[0],
            &g_CurrentPlayer->standup[1 - g_CurrentPlayer->standcnt].f[0],
            g_CurrentPlayer->standfrac,
            &upvel);

        upvel.f[0] *= (1.0f + (5.0f * bondviewGetBondBreathing()));
        upvel.f[2] *= (1.0f + (5.0f * bondviewGetBondBreathing()));
    }

    bheadUpdatePos(&headpos);
    bheadUpdateRot(&lookvel, &upvel);
}



 // 0x7F08E8BC.
/**
 * Adjusts Bond's head animation based on movement speed.
 *
 * @param f32 speed: The movement speed to adjust the animation to.
 */
void bheadAdjustAnimation(f32 speed)
{
    s32 i;
    f32 startframe;

    speed *= g_BondMoveAnimationSetup[1].speedMultiplier;

    for (i=0; i<2; i++)
    {
        if (speed <= g_BondMoveAnimationSetup[i].unk14 * g_BondMoveAnimationSetup[i].speedMultiplier)
        {
            if (i != g_CurrentPlayer->headanim)
            {
                startframe = 0.0f;

                if (g_CurrentPlayer->headanim >= 0)
                {
                    startframe = (modelGetAnimFrame(PLAYER_HEAD_MODEL(g_CurrentPlayer)) - g_BondMoveAnimationSetup[g_CurrentPlayer->headanim].loopframe)
                        / (g_BondMoveAnimationSetup[g_CurrentPlayer->headanim].endframe - g_BondMoveAnimationSetup[g_CurrentPlayer->headanim].loopframe);

                    startframe = g_BondMoveAnimationSetup[i].loopframe + ((g_BondMoveAnimationSetup[i].endframe - g_BondMoveAnimationSetup[i].loopframe) * startframe);
                }

                modelSetAnimation(
                    PLAYER_HEAD_MODEL(g_CurrentPlayer),
#if defined(_WIN64)
                    sl_anim_from_offset((uintptr_t)g_BondMoveAnimationSetup[i].anim_id),
#else
                    // match hack: addu address backwards
                    (struct ModelAnimation *) ((s32)g_BondMoveAnimationSetup[i].anim_id + (s32)&ptr_animation_table->data),
#endif
                    (s32) g_CurrentPlayer->animFlipFlag,
                    startframe,
                    0.5f,
                    12.0f);

                modelSetAnimLooping(PLAYER_HEAD_MODEL(g_CurrentPlayer), g_BondMoveAnimationSetup[i].loopframe, 0.0f);
                modelSetAnimEndFrame(PLAYER_HEAD_MODEL(g_CurrentPlayer), g_BondMoveAnimationSetup[i].endframe);
                modelSetAnimFlipFunction(PLAYER_HEAD_MODEL(g_CurrentPlayer), bheadFlipAnimation);
                g_CurrentPlayer->headanim = i;
            }

            speed /= g_BondMoveAnimationSetup[i].speedMultiplier;

            modelSetAnimSpeed(PLAYER_HEAD_MODEL(g_CurrentPlayer), speed * 0.5f, 0.0f);
            return;
        }
    }
}


// 0x7F08EA48
/**
 * Starts a new death animation for Bond's head.
 * 
 * @param animNum The animation to play.
 * @param flip Whether to flip the animation.
 * @param startFrame The starting frame of the animation.
 * @param speed The speed of the animation.
 */
void bheadStartDeathAnimation(struct ModelAnimation *animnum, s32 flip, f32 fstarttime, f32 speed)
{
    modelSetAnimation(PLAYER_HEAD_MODEL(g_CurrentPlayer), animnum, flip, fstarttime, speed * 0.5f, 12.0f);
    g_CurrentPlayer->headanim = -1;
}

// 0x7F08EAB8
/**
 * Sets the speed of the current head animation.
 * 
 * @param speed The speed to set for the head animation.
 */
void bheadSetSpeed(f32 speed)
{
    modelSetAnimSpeed(PLAYER_HEAD_MODEL(g_CurrentPlayer), speed * 0.5f, 0.0f);
}


/**
 * Calculates the breathing value for Bond's head animation.
 * 
 * @return The calculated breathing value.
 */
f32 bheadGetBreathingValue(void)
{
	if (g_CurrentPlayer->headanim >= 0) {
        // bondviewGetBondBreathing() * (1/80) + (1/240)
		f32 baseBreathing = bondviewGetBondBreathing() * 0.012500001f + 0.004166667f;
		f32 animSpeed = modelGetAbsAnimSpeed(PLAYER_HEAD_MODEL(g_CurrentPlayer));

		if (animSpeed > 0) {
			f32 calculatedBreathing = animSpeed / (g_BondMoveAnimationSetup[g_CurrentPlayer->headanim].endframe - g_BondMoveAnimationSetup[g_CurrentPlayer->headanim].loopframe);

			if (calculatedBreathing < baseBreathing) {
				calculatedBreathing = baseBreathing;
			}

			return calculatedBreathing;
		}

		return baseBreathing;
	}

	return 0;
}

