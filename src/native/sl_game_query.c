/**
 * Small read-only windows into game state, for the platform layer.
 *
 * Why this file exists. src/platform compiles against the HOST headers alone -
 * the N64 SDK include tree shadows them (its stdarg.h has no __gnuc_va_list),
 * so tools/native/build.sh gives src/platform and src/gfx a different command
 * line from everything else. That means the input layer physically cannot see
 * a game struct, and for a while it coped by GUESSING what the game was doing
 * and synthesising inputs to match.
 *
 * Guessing produced three wrong control mappings in a row, each of which
 * reached the player as "the controls are broken": forward on the wrong key,
 * look welded to movement, left and right reversed. The game knows its own
 * control style. It should be asked, not modelled.
 *
 * src/native IS compiled with the game include path, so it can read a struct
 * and hand back a plain integer. Keep everything here to that shape: read one
 * value, return a scalar, no writes, no pointers escaping. The layering rule
 * runs the other way (src/game must not reach into src/platform) and is
 * unaffected - nothing here is included by the game.
 */
#ifndef __sgi

#include <ultra64.h>
#include "sl_host_alloc.h"          /* getenv: the decomp stdlib.h omits it */
#include <bondgame.h>
#include <boss.h>
#include "bondview.h"
#include "player.h"
#include "joy.h"
#include "options.h"
#include "fr.h"
#include "propobj.h"
#include "bg.h"
#include "gun.h"
#include "lv.h"
#include "debugmenu_handler.h"
#include <math.h>

/**
 * The live control style for a player, as a CONTROLLER_CONFIG ordinal
 * (src/bondconstants.h: 0 = 1.1 Honey, 1 = 1.2 Solitaire, ...).
 *
 * Returns -1 before the player exists, which is the common case during boot -
 * callers must treat that as "not known yet" and not as a style.
 */
s32 sl_game_control_style(s32 player_num)
{
    if (player_num < 0 || player_num >= 4)
        return -1;
    if (g_playerPointers[player_num] == NULL)
        return -1;
    return (s32) g_playerPointers[player_num]->cur_player_control_type_0;
}

/**
 * Whether a player is currently in aim mode (the crosshair sight), 0 or 1,
 * or -1 before the player exists.
 *
 * The input layer needs this because aim mode changes which PHYSICAL AXIS the
 * game reads. bondviewProcessInput clears every can* flag while
 * insightaimmode is set and reads the raw stick instead (bondview2.c:5252 -
 * stick_y past +/-60 drives speedVerta, stick_x past +/-60 drives aimTurn).
 * Under a 1.1-like style that leaves the C-button pitch pair dead for exactly
 * as long as the player is aiming, so an input layer that encoded pitch to C
 * unconditionally would go silent at the moment aiming matters most.
 *
 * One frame stale by construction: insightaimmode is assigned inside
 * bondviewProcessInput from the buttons it was handed, so a caller sampling
 * before the tick sees the previous tick's value. Input is latched per frame
 * anyway, so this costs a frame of latency on the mode switch and nothing else.
 */
s32 sl_game_aim_mode(s32 player_num)
{
    if (player_num < 0 || player_num >= 4)
        return -1;
    if (g_playerPointers[player_num] == NULL)
        return -1;
    return g_playerPointers[player_num]->insightaimmode != 0;
}

/**
 * Whether the player is driving the tank right now, 0 or 1.
 *
 * The input layer needs this because the tank reads the SAME N64 d-pad / C
 * left-right pair as two different controls depending on where Bond is.
 * bondviewProcessInput derives rLeanLeft / rLeanRight from that pair while
 * aiming (bondview2.c:5624-5628), but the lean is CONSUMED only off the tank
 * (:6339-6350 sits in the else of the in-tank test at :6083), while
 * tankTurnLeftSpeed / tankTurnRightSpeed are derived from the same pair with
 * NO aim gate (:5509-5527) and are consumed only IN the tank (:6089-6096).
 * So in the tank that pair buys no lean and does turn the turret, which is
 * why the aim-lean emitter refuses to raise it there.
 *
 * Read-only and scalar like every other query here. g_PlayerIsInTank is a
 * single global rather than per-player state in the decomp, so there is no
 * player argument to take.
 */
s32 sl_game_in_tank(void)
{
    return g_PlayerIsInTank == 1;
}

/**
 * Set a player's control style. Returns 0 on success, -1 if there is no player.
 *
 * Needed because DIRECT BOOT never restores it. Measured: a 1200-frame run that
 * boots straight into a level performs ZERO osEepromRead and ZERO osEepromWrite
 * calls. The normal flow reaches fileLoadSettingsForFolder (file2.c:1283) via
 * file.c:68, and that is what applies the saved control type, invert-look,
 * autoaim and the rest; SL_BOOT_LEVEL jumps past it. So the style is neither
 * loaded at start nor written at exit, initBONDdataforPlayer forces
 * CONTROLLER_CONFIG_HONEY (player.c:502), and whatever the player picks in the
 * options menu is gone the moment the process ends.
 *
 * This is deliberately NOT a reimplementation of Rare's save format. It sets
 * the same value through the game's own setter (options.c:454). The value is
 * remembered across runs by the native settings store (src/platform/
 * sl_settings.c, #41), which applies it at every stage start through
 * sl_settings_apply.c rather than through this entry point; this one stays as
 * the read/write pair's writer for any platform caller. Nothing about the
 * game's behaviour changes - the player's own choice is simply still there
 * next time.
 */
s32 sl_game_set_control_style(s32 player_num, s32 style)
{
    if (player_num < 0 || player_num >= 4)
        return -1;
    if (g_playerPointers[player_num] == NULL)
        return -1;
    if (style < 0)
        return -1;
    cur_player_set_control_type((int) style);
    return 0;
}

/**
 * How many controllers the GAME believes are attached.
 *
 * Not a restatement of what the shim reports. joyCheckStatus (src/joy.c:203)
 * calls osContInit exactly once and rebuilds g_ConnectedControllers from
 * osContGetQuery on every later call, and joyGetStickX/joyGetButtons refuse to
 * read a pad whose bit is clear (:283, :312) - so what the platform intends and
 * what the game acts on are two different facts, and only this one decides
 * whether the 2.x styles work.
 *
 * It is also the measurement the second controller needs: presenting two pads
 * changes joyGetControllerCount, and that value is read by the front end
 * (front.c:2797, :4352) and the watch menu (options.c:1396). Reporting it makes
 * those consequences observable instead of assumed.
 */
s32 sl_game_controller_count(void)
{
    return (s32) joyGetControllerCount();
}

/**
 * Which INPUT MODE the game is in, as a small ordinal:
 *
 *   0  gameplay - the player is on foot with the watch closed
 *   1  the watch is open (GoldenEye's in-level pause and options menu)
 *   2  the front end - the title screen, or before a player exists
 *
 * Read-only and derived from two signals, both of which are the game's own:
 *
 *   g_StageNum vs LEVELID_TITLE (90)     src/boss.c:110, accessor at :724,
 *                                        the constant at src/bondconstants.h:1726
 *   watch_animation_state != WATCH_ANIMATION_0x0
 *                                        src/bondconstants.h:2876 - "watch
 *                                        closed, normal play" is the 0 case
 *
 * The platform layer needs this for three things and nothing else: whether to
 * hold the pointer grab, whether to discard mouse motion, and whether Escape
 * should read as N64 START (close the watch / open the pause menu) or as N64 B
 * (the front end's own cancel - front.c:2315, :2403, :3240). It is NOT a hook
 * for the mouse POINTER: that is a separate question with a separate answer
 * (sl_game_pointer_menu_active, src/native/sl_menu_pointer.c), because "release
 * the grab" is true of the watch too and the watch has no cursor for a pointer
 * to move. The keyboard and the wheel still drive the STICK, which is what both
 * menu systems already read (front.c:1148 frontUpdateControlStickPosition,
 * options.c:566-642), and no menu code changes for either.
 *
 * The player-pointer check has to come before the watch check: on the title
 * screen there is no player to ask, and reading through a NULL pointer to find
 * out whether a menu is up would be its own kind of funny.
 */
s32 sl_game_menu_mode(void)
{
    if (bossGetStageNum() == LEVELID_TITLE)
        return 2;
    if (g_playerPointers[0] == NULL)
        return 2;
    if (g_playerPointers[0]->watch_animation_state != WATCH_ANIMATION_0x0)
        return 1;
    return 0;
}


/**
 * How many players the game is running, 1..4 - the split-screen count the
 * viewport code lays the screen out for (fr.c viSetupScreensForNumPlayers,
 * bondview2.c bondviewGetCurrentPlayerViewportWidth). 1 before any player
 * exists and in the front end.
 *
 * The display shape (#45, src/platform/sl_display.c) asks this for ONE
 * decision: the selected aspect widens the 3D view only in single player.
 * The split-screen layout is per-player viewports across one 4:3 logical
 * framebuffer, and widening each about its own centre would overlap them;
 * that layout is left exactly as it is (recon recorded on #45) and the
 * content rect simply stays 4:3 while two or more players are in.
 */
s32 sl_game_player_count(void)
{
    s32 n = (s32) getPlayerCount();
    return n < 1 ? 1 : n;
}

/**
 * Is a LEVEL running - a stage other than the title, with a player - as
 * opposed to the front end? The display shape's FIELD OF VIEW (#45,
 * src/platform/sl_display.c) applies to the player's world view only; the
 * front end's screens keep their authored projection, so its 3D paper and
 * its 2D text cannot drift apart. Same two facts sl_game_menu_mode reads.
 */
s32 sl_game_in_level(void)
{
    if (bossGetStageNum() == LEVELID_TITLE)
        return 0;
    if (g_playerPointers[0] == NULL)
        return 0;
    return 1;
}

/**
 * The watch SIGHTLINE page's sub-menu stack (#45, options.c): is a child
 * view open, and the request to step one level back - the input layer's
 * Escape asks these so the key means "back" inside a sub-menu and "close
 * the watch" only on the page itself (sl_input_live_escape).
 */
s32 sl_game_watch_child_open(void)
{
    return sl_sightline_child_open();
}

void sl_game_watch_child_back(void)
{
    sl_sightline_request_back();
}

/**
 * Whether the player's Look Up/Down option is set to UPRIGHT, 0 or 1.
 *
 * The input layer needs this for ONE narrow purpose: the mouse must have
 * conventional PC pitch whatever this option says, while the PAD must keep
 * obeying it. Design decision, 2026-09-01 - the option is a CONTROLLER setting
 * and the mouse is a separate producer.
 *
 * The option reaches pitch through bondviewProcessInput:
 *   :4849  moveData.invertPitch = get_cur_player_look_vertical_inverted() == 0;
 *   :5579  if (moveData.invertPitch == 0) { negate controlStickYRaw and
 *          analogPitch, swap speedVertaDown/Up }
 * so the block runs when the getter returns NON-ZERO. options.c:133 declares
 * the option's labels in the order "reverse, upright" with a default
 * current_value of 0, and options.c:498 returns current_value unchanged, so
 * non-zero is UPRIGHT and 0 is REVERSE - GoldenEye's authentic default, under
 * which the block does NOT run.
 *
 * game_options_entries is a file-scope array that exists before any player
 * does, so unlike the other queries here this one is always answerable.
 */
s32 sl_game_look_upright(void)
{
    return get_cur_player_look_vertical_inverted() != 0;
}


/**
 * Whether ADJUSTABLE SCOPED AIMING is active for a player, 0 or 1, or -1
 * before the player exists. This is the wheel's context switch: while it is
 * 1 the wheel zooms the scope, otherwise it cycles weapons (sl_action.h,
 * SL_WHEEL_CTX_*).
 *
 * THE TEST IS THE GAME'S OWN, not a list of weapon ids. bondviewProcessInput
 * gates continuous zoom on exactly two things (bondview2.c:5359-5361 for the
 * 1.x styles, :5088-5089 for 2.x): insightaimmode, and the right-hand item's
 * WEAPONSTATBITFLAG_DISABLE_CROUCH stat bit - 0x8000 in the weapon statistics
 * bitflags, "can not crouch" per goldeneye_docs "Objects and Attributes/
 * weapons/weapon statistics bitflags.txt", which the sniper rifle
 * (0x00178A70) and the camera (0x0000A990) carry and nothing else does. Rare
 * used one bit for both "cannot crouch with this" and "this has a zoom you
 * can adjust", so asking that bit here is asking the same question the game
 * asks, and a future item with the bit set gets the wheel for free.
 *
 * One frame stale by construction, like sl_game_aim_mode above, and for the
 * same reason. The consequence is one notch at the aim transition landing in
 * the previous context, which the seam in bondviewProcessInput then refuses
 * with the same two-term test - so the worst case is a notch that does
 * nothing, never one that does the wrong thing.
 */
s32 sl_game_scoped_zoom_active(s32 player_num)
{
    struct player *pl;

    if (player_num < 0 || player_num >= 4)
        return -1;
    pl = g_playerPointers[player_num];
    if (pl == NULL)
        return -1;
    if (pl->insightaimmode == 0)
        return 0;
    return bondwalkItemCheckBitflags((ITEM_IDS) pl->hands[GUNRIGHT].weaponnum,
                                     WEAPONSTATBITFLAG_DISABLE_CROUCH) != 0;
}


/**
 * The action layer's WITNESS, for the SL_INPUT_DEBUG line and nothing else:
 * the game-side facts each native action is supposed to move, read once per
 * poll into one string. Read-only, like everything in this file; the platform
 * layer prints it beside the action states so that "E was pressed" and "the
 * door in front of Bond started opening" appear on one line of one log.
 *
 *   crouch    crouchpos (CROUCH_SQUAT 0 / HALF 1 / STAND 2)
 *   weap      right-hand weaponnum
 *   anim      hands[GUNRIGHT].weapon_action_state (9-12 is the reload
 *             sequence, GUN_ANIM_STATE_RELOAD_START..RAISE), and the pending
 *             weapon_current_animation request
 *   zoom      sniper_zoom / camera_zoom, whichever the right-hand item reads
 *             (get_item_in_hand_zoom, gun.c:1297)
 *   door      the NEAREST door prop within 400 units of the eye: its
 *             openstate (DOORSTATE 0 stationary, 1 opening, 2 closing, 3
 *             waiting) and openPosition, or "none"
 *   sprint    sl_bond_sprint_state (#42): 0 not held / setting off, 1 held
 *             but not applied, 2 the movement vector was scaled this tick
 *   spd       speedforwards / speedsideways as the physics step last saw
 *             them (crouch halving included) and speedboost - the three
 *             numbers the sprint rule reads and writes
 *
 * Returns the number of characters written; 0 with no player. Bounded: the
 * prop walk is capped like sl_cam_probe_frame's.
 */
extern s32 sl_bond_sprint_state(void);

s32 sl_game_action_witness(char *out, s32 n)
{
    extern int snprintf(char *, unsigned int, const char *, ...);
    struct player *pl = g_playerPointers[0];
    PropRecord *pr, *best = NULL;
    f32 bestd2 = 400.0f * 400.0f;
    s32 k, cnt = 0;

    if (out == NULL || n < 8)
        return 0;
    out[0] = '\0';
    if (pl == NULL || pl->viewtoworldmtxf == NULL)
        return 0;

    for (pr = g_ActivePropsTail; pr != NULL && cnt < 4096; pr = pr->prev, cnt++) {
        f32 dx, dy, dz, d2;
        if (pr->type != PROP_TYPE_DOOR || pr->door == NULL)
            continue;
        dx = pr->pos.f[0] - pl->viewtoworldmtxf->m[3][0];
        dy = pr->pos.f[1] - pl->viewtoworldmtxf->m[3][1];
        dz = pr->pos.f[2] - pl->viewtoworldmtxf->m[3][2];
        d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < bestd2) {
            bestd2 = d2;
            best = pr;
        }
    }

    k = snprintf(out, (unsigned int) n,
                 "crouch=%d weap=%d anim=%d/%d zoom=%.2f sprint=%d spd=%.3f/%.3f/%.2f door=",
                 (int) pl->crouchpos,
                 (int) pl->hands[GUNRIGHT].weaponnum,
                 (int) pl->hands[GUNRIGHT].weapon_action_state,
                 (int) pl->hands[GUNRIGHT].weapon_current_animation,
                 (double) ((pl->hands[GUNRIGHT].weaponnum == ITEM_SNIPERRIFLE)
                               ? pl->sniper_zoom
                           : (pl->hands[GUNRIGHT].weaponnum == ITEM_CAMERA)
                               ? pl->camera_zoom : 0.0f),
                 (int) sl_bond_sprint_state(),
                 (double) pl->speedforwards, (double) pl->speedsideways,
                 (double) pl->speedboost);
    if (k < 0 || k >= n)
        return k < 0 ? 0 : n - 1;
    if (best == NULL)
        snprintf(out + k, (unsigned int) (n - k), "none");
    else
        snprintf(out + k, (unsigned int) (n - k), "%d/%.3f@%.0f",
                 (int) best->door->openstate,
                 (double) best->door->openPosition, (double) sqrtf(bestd2));
    return (s32) k;
}



/* ---- B-100 PROBE: the intro camera path and what it passes through -------
 *
 * TEMPORARY, native-only, inert unless SL_CAM_DBG is set. Prints, once per
 * pumped frame, the state the intro camera is a function of - camera mode,
 * camera world position, and the projection's near/far planes (fr.c's
 * VideoSettings, which bgfog.c:301 loads from the level's environment row) -
 * plus every prop within SL_CAM_NEAR units of the camera.
 *
 * The point is to make the camera PATH and the projection separately
 * observable, because B-100's two candidate causes ("the camera goes deeper"
 * and "the near plane clips less") predict different things about which of
 * these two lines moves. The same quantities are readable from the cartridge
 * out of RDRAM at the matching build's symbols, so the two can be diffed.
 *
 * ---- `pos=` IS AN INTRO FIELD AND IS FROZEN IN GAMEPLAY -------------------
 *
 * MEASURED 2026-09-08 on the playtest marks run
 * (20260908-205947-lvl33/log): 6202 `sl_cam: f... pos=` lines carry 133
 * DISTINCT positions, all of them from the intro. From frame 531 - the frame
 * cameramode drops to 0 - to the end of the 12255-frame session, `pos=`
 * reports 16659.31,480.98,19463.86 UNCHANGED, including at all eight frames
 * marked in playtest, whose eyes are hundreds of units apart. Reading this line
 * to locate a player produces a confident, wrong answer.
 *
 * The `sl_eye:` line below therefore prints the field the F8 record itself
 * names as authoritative - viewtoworldmtxf m[3] (bondview.c:849) - so a live
 * run and a mark can be compared on the same quantity. `pos=` is kept because
 * B-100 is about the intro, where it IS the camera.
 */
static s32 sl_mark_player_room_safe(struct player *pl);

/* ---- THE SPRINT SEAM'S OWN NUMBERS, per tick ----------------------------
 *
 * WHY. A per-tick displacement series shows THAT a direction change costs
 * speed for a few dozen ticks; it cannot show why. The native sprint seam
 * (bondview2.c, see SL_SPRINT_Q) scales both movement scalars by cap/req
 * while the requested magnitude is under this tick's diagonal magnitude, and
 * leaves them alone once req reaches cap - so the proposed explanation, "the
 * scale is withdrawn in one tick while the sideways contribution ramps in
 * over tens of ticks", is a statement about req, cap and the applied factor.
 * Reading those off the source is exactly the kind of confident wrong answer
 * this project has paid for before; they are printed instead.
 *
 * HOW IT STAYS INERT AND CARTRIDGE-NEUTRAL. The seam calls sl_sprint_probe
 * from inside its existing `#ifndef __sgi` block, so the cartridge view of
 * bondview2.c is unchanged (romtree compares the preprocessed output). The
 * probe stores; the print happens in sl_cam_probe_frame below, which already
 * knows the authoritative frame number, so a `sl_sprint:` line and the
 * `sl_body:` line of the same tick carry the same f<n> by construction
 * instead of by assumption. Gated on SL_SPRINT_DBG, and it rides the camera
 * probe, so SL_CAM_DBG must be set too.
 *
 * `seq` and `fresh` exist because the seam does not run every tick: its gates
 * (Shift held, channels live, standing, not aiming) can all withhold it, and
 * a stale repeat of the last values would otherwise read as a measurement.
 * fresh=0 means THE SEAM DID NOT RUN on this tick - which is itself the
 * evidence for a no-Sprint arm.
 */
static struct {
    f32 f, s, fmax, req, cap, factor, boost;
    s32 t60;
    unsigned seq;
} sl_sprint_last;
static unsigned sl_sprint_seq_printed;
static int sl_sprint_dbg = -1;

/* The PHYSICAL side of the same tick, from the movement application site.
 *
 * The seam's scalars are not displacement. Between them and the ground lies
 * the walk animation: the drive handed to bheadAdjustAnimation is
 * max(|speedforwards|, 0.8|speedsideways|, 0.8|speedtheta|), the forward root
 * motion is scaled by speedforwards/drive, the sideways term is added into the
 * head matrix, and the whole thing is multiplied by headamplitude. Which of
 * those falls when a direction changes is a question about numbers, so they
 * are printed beside the scalars rather than reasoned about. Same gate, same
 * frame number, same rules as sl_sprint above.
 */
static struct {
    f32 drive, fwd, side, side_term, headx, headz, amp;
    s32 headanim;
    unsigned seq;
} sl_phys_last;
static unsigned sl_phys_seq_printed;

/* The head-speed continuity rule's own numbers (src/game/bondhead.c): the
 * low-passed length it aimed at, the smoothed length it found, its two bounds,
 * and the factor it applied. Written on every tick the rule is REACHED, with
 * the factor actually applied - 1.0 where it stood aside - so a tick it left
 * alone is a measurement too, and `cseq` not moving says the gates withheld it
 * entirely rather than that it chose not to act. */
static struct {
    f32 target, before, kcmd, kspeed, factor;
    unsigned seq;
} sl_cont_last;

/* The sprint RELEASE rule's own numbers (src/game/bondhead.c): the excess
 * shadow left after the hand-back, the horizontal filter length either side of
 * it, the factor that was published, whether it was written, and which of the
 * two rails fired if either did. Written on every tick the rule reaches its
 * hand-back, so a tick it stood aside on is a measurement too, and `rseq` not
 * moving says the player still holds the level or there was no excess to give
 * back - never that the rule chose not to act.
 *
 * `railed` is reported rather than only counted because the rails are the one
 * part of the rule whose never-firing is a claim: 0 means neither fired, 1
 * means the correction would have lengthened the state, 2 that it would have
 * reversed it. Both leave the player untouched. */
static struct {
    f32 ex_x, ex_z, before, after, factor;
    s32 handed, railed;
    unsigned seq, rails;
} sl_rel_last;
static unsigned sl_rel_seq_printed;

/* THE GATE, READ ONCE, so the seam does not call into here every tick.
 *
 * The caller caches this in a static of its own and branches on the cached
 * value, so with SL_SPRINT_DBG unset the cost at the seam is one integer test
 * per tick and no call at all. Evidence that the build is unchanged with the
 * variable unset: the native regression replays (state hashes against the
 * archived recordings) and the win64 parity run, neither of which sets it.
 */
int sl_sprint_probe_enabled(void)
{
    if (sl_sprint_dbg < 0) {
        const char *e = getenv("SL_SPRINT_DBG");
        sl_sprint_dbg = (e != NULL && *e != '\0' && *e != '0');
    }
    return sl_sprint_dbg;
}

void sl_sprint_probe(f32 f, f32 s, f32 fmax, f32 req, f32 cap, f32 factor,
                     f32 boost, s32 t60)
{
    if (sl_sprint_probe_enabled() == 0)
        return;
    sl_sprint_last.f = f;
    sl_sprint_last.s = s;
    sl_sprint_last.fmax = fmax;
    sl_sprint_last.req = req;
    sl_sprint_last.cap = cap;
    sl_sprint_last.factor = factor;
    sl_sprint_last.boost = boost;
    sl_sprint_last.t60 = t60;
    sl_sprint_last.seq++;
}

void sl_sprint_cont_probe(f32 target, f32 before, f32 kcmd, f32 kspeed,
                          f32 factor)
{
    if (sl_sprint_probe_enabled() == 0)
        return;
    sl_cont_last.target = target;
    sl_cont_last.before = before;
    sl_cont_last.kcmd = kcmd;
    sl_cont_last.kspeed = kspeed;
    sl_cont_last.factor = factor;
    sl_cont_last.seq++;
}

/* THE SPRINT RELEASE CONTROL, read once here so src/game needs no stdlib.
 *
 * WHY IT IS READ IN THIS FILE. bondhead.c is a cartridge translation unit and
 * carries no stdlib declarations; an implicitly declared getenv returns int,
 * which truncates a pointer on a 64-bit host, and that is a measured trap in
 * this tree rather than a theoretical one. The caller caches what this
 * returns in a static of its own, so the environment is read once per process
 * and the rule's hot path contains no call at all.
 *
 * THE VALUE is the SHARE of the accumulated sprint excess handed back per tick
 * once the player lets go of the sprint level. 1.0 hands it all back on that
 * tick, which is exact and instant; 0 restores the behaviour the fixture
 * measured before the rule existed, which is what the regression uses as its
 * positive control inside one binary; a value between the two spreads the
 * hand-back over several ticks. Clamped to [0, 1] here so the rule itself
 * cannot be handed a share that would overshoot or add speed.
 *
 * THE DEFAULT IS 0.20, AND THE FIGURE IS MEASURED, not chosen for feel. It is
 * the largest share whose resulting one-tick change in the player's own
 * horizontal step stays inside the largest the game's own code produces on the
 * same ground. Measured on Dam's start corridor (the arms in
 * build/diag/r031-fixarms2 and -fixarms3, one replay per arm, body XZ
 * displacement per tick): the game's own largest per-tick change there is
 * -0.8120 units at a commanded stop out of a sprint, -0.5951 out of a walk,
 * and +0.7523 at the walk onset from a standstill. Against those, the share
 * values measure -0.8140 (0.20), -0.8770 (0.22), -0.9720 (0.25), -1.2870
 * (0.35) and -3.3399 (1.0, the whole excess at once - 4.11 times the game's
 * own largest). The excess is still gone promptly at 0.20: the step comes
 * within 5 per cent of the walking control's and stays there 5 ticks after the
 * release and within 1 per cent by 8 ticks, against 29 ticks to within 5 per
 * cent with the rule off. So the default removes the persistence the player
 * reported without introducing a per-tick change the game does not already
 * make. */
f32 sl_sprint_release_share(void)
{
    static int init = -1;
    static f32 share = 0.20f;

    if (init < 0) {
        const char *e = getenv("SL_SPRINT_RELEASE");

        init = 1;
        if (e != NULL && *e != '\0') {
            share = (f32) atof(e);
            if (share < 0.0f)
                share = 0.0f;
            if (share > 1.0f)
                share = 1.0f;
        }
    }
    return share;
}

void sl_sprint_rel_probe(f32 ex_x, f32 ex_z, f32 before, f32 after, f32 factor,
                         s32 handed, s32 railed)
{
    if (sl_sprint_probe_enabled() == 0)
        return;
    sl_rel_last.ex_x = ex_x;
    sl_rel_last.ex_z = ex_z;
    sl_rel_last.before = before;
    sl_rel_last.after = after;
    sl_rel_last.factor = factor;
    sl_rel_last.handed = handed;
    sl_rel_last.railed = railed;
    if (railed != 0)
        sl_rel_last.rails++;
    sl_rel_last.seq++;
}

void sl_sprint_phys_probe(f32 drive, f32 fwd, f32 side, f32 side_term,
                          f32 headx, f32 headz, f32 amp, s32 headanim)
{
    if (sl_sprint_probe_enabled() == 0)
        return;
    sl_phys_last.drive = drive;
    sl_phys_last.fwd = fwd;
    sl_phys_last.side = side;
    sl_phys_last.side_term = side_term;
    sl_phys_last.headx = headx;
    sl_phys_last.headz = headz;
    sl_phys_last.amp = amp;
    sl_phys_last.headanim = headanim;
    sl_phys_last.seq++;
}

s32 sl_cam_probe_frame(s32 frame)
{
    extern int fprintf(void *, const char *, ...);
    extern void *stderr;
    extern VideoSettings *g_ViBackData;
    static int on = -1, nearlim = 0, every = 1, objonly = 0;
    static unsigned calls = 0;
    struct player *pl;
    PropRecord *pr;
    s32 n;

    if (on < 0) {
        const char *e = getenv("SL_CAM_DBG");
        on = (e != NULL && *e != '\0' && *e != '0');
        e = getenv("SL_CAM_NEAR");
        nearlim = (e != NULL) ? atoi(e) : 400;
        e = getenv("SL_CAM_EVERY");
        every = (e != NULL && atoi(e) > 0) ? atoi(e) : 1;
        e = getenv("SL_CAM_OBJONLY");
        objonly = (e != NULL && *e != '0');
    }
    /* THE STRIDE COUNTS THIS PROBE'S OWN CALLS, not the frame number.
     *
     * MEASURED 2026-09-08. It used to read `(frame % every) != 0`, and the
     * caller (src/platform/sl_ultra_shim.c:1081) only ever reaches here on
     * ODD values of sl_frame - one call per game frame against a counter that
     * advances twice. So every EVEN stride selected nothing at all:
     * SL_CAM_EVERY=100 produced ZERO lines over 3000 pumped frames where the
     * same run with the stride unset produced 1499. A probe whose stride can
     * never fire reads as "the code never ran", which is the exact silent
     * failure this project has now recorded nine times. */
    if (!on)
        return 0;
    if ((calls++ % every) != 0)
        return 0;
    pl = g_CurrentPlayer;
    if (pl == NULL)
        return 0;

    fprintf(stderr, "sl_cam: f%d mode=%d pos=%.2f,%.2f,%.2f "
                    "near=%.2f far=%.2f fovy=%.3f aspect=%.5f\n",
            (int) frame, (int) pl->cameramode,
            (double) pl->pos.f[0], (double) pl->pos.f[1], (double) pl->pos.f[2],
            (double) g_ViBackData->znear, (double) g_ViBackData->zfar,
            (double) g_ViBackData->fovy, (double) g_ViBackData->aspect);
    /* TEMPORARY: the EYE, from the same authority the F8 mark cites
     * (viewtoworldmtxf m[3]). pl->pos above is a cutscene-camera field and is
     * FROZEN during gameplay - measured constant across 6000 gameplay frames
     * of the playtest marks run - so it cannot be used to locate a replay. */
    if (pl->viewtoworldmtxf != NULL)
        fprintf(stderr, "sl_eye: f%d %.3f %.3f %.3f room=%d\n", (int) frame,
                (double) pl->viewtoworldmtxf->m[3][0],
                (double) pl->viewtoworldmtxf->m[3][1],
                (double) pl->viewtoworldmtxf->m[3][2],
                (int) sl_mark_player_room_safe(pl));
    /* THE BODY, beside the eye, because they are not the same motion.
     *
     * The eye above is viewtoworldmtxf's translation, and the camera build
     * ADDS the head animation to it (bondview2.c:7920 adds headpos into
     * move_offset), so a per-tick difference of the eye carries the walk
     * cycle's bob and lean as well as the player's travel. A speed measured
     * from it is a camera speed.
     *
     * field_488.collision_position (bondview.h:43, offset 0x04 of the
     * collision record) is the position the collision step maintains and the
     * one bondview2.c:942 copies into the prop - the player's own ground
     * position. Its XZ difference per tick is ground speed, and its Y is the
     * floor the route crossed, which is what separates a slope from a
     * slowdown. Both lines are printed so the two can be compared on the same
     * ticks instead of one standing in for the other.
     *
     * Native-only and inert unless SL_CAM_DBG is set, like every line in this
     * probe: this file is src/native, included by nothing in src/game, so the
     * cartridge view is byte-identical with or without it. */
    fprintf(stderr, "sl_body: f%d %.3f %.3f %.3f stan=%.3f\n", (int) frame,
            (double) pl->field_488.collision_position.f[0],
            (double) pl->field_488.collision_position.f[1],
            (double) pl->field_488.collision_position.f[2],
            (double) pl->stanHeight);
    /* THE LEAN, beside the two positions, because neither of them witnesses it
     * on its own.
     *
     * swaytarget is what the aim lean sets (bondview.c:1539, value * 75.0f,
     * from currentPlayerSetSwayTarget in bondview2.c:6339-6350), and it is
     * SIGNED: negative leaning left, positive leaning right, 0 re-centred.
     * swayoffset0 / swayoffset2 are the lateral displacement that target is
     * being lerped towards, in world x and z, and they advance only by the
     * FRACTION of the requested move the collision step allowed
     * (bondview2.c:8206-8215), so they are not a restatement of the target -
     * they say whether the lean actually moved the player where he stands.
     *
     * Printed because a lean is otherwise invisible to a position witness: the
     * eye and the collision position both move by less than a unit between a
     * left lean and a right one at a spot where the offset cannot grow, which
     * reads as "no lean" when the lean is in fact there. Native-only and inert
     * unless SL_CAM_DBG is set, like every line in this probe.
     *
     * The STIMULUS is printed on the same line, from the game's own reader
     * (joyGetButtons, src/joy.c, which is what bondviewProcessInput's
     * `buttons` comes from), so a run that produced no lean can be told apart
     * from a run whose buttons never arrived. */
    fprintf(stderr, "sl_sway: f%d target=%.4f off0=%.4f off2=%.4f "
                    "tx=%.4f tz=%.4f aim=%d btn=%04x\n",
            (int) frame, (double) pl->swaytarget,
            (double) pl->swayoffset0, (double) pl->swayoffset2,
            (double) pl->field_488.theta_transform.f[0],
            (double) pl->field_488.theta_transform.f[2],
            (int) pl->insightaimmode,
            (unsigned) joyGetButtons(0, 0xFFFF));

    /* The sprint seam's numbers for THIS tick, on the same frame number as
     * the body line above. See sl_sprint_probe for why fresh=0 matters. */
    if (sl_sprint_dbg > 0) {
        fprintf(stderr, "sl_sprint: f%d seq=%u fresh=%d fwd=%.4f side=%.4f "
                        "fmax=%.4f req=%.4f cap=%.4f factor=%.4f boost=%.4f "
                        "t60=%d\n",
                (int) frame, sl_sprint_last.seq,
                sl_sprint_last.seq != sl_sprint_seq_printed ? 1 : 0,
                (double) sl_sprint_last.f, (double) sl_sprint_last.s,
                (double) sl_sprint_last.fmax, (double) sl_sprint_last.req,
                (double) sl_sprint_last.cap, (double) sl_sprint_last.factor,
                (double) sl_sprint_last.boost, (int) sl_sprint_last.t60);
        sl_sprint_seq_printed = sl_sprint_last.seq;
        fprintf(stderr, "sl_phys: f%d seq=%u fresh=%d drive=%.4f fwd=%.4f "
                        "side=%.4f sideterm=%.4f headx=%.4f headz=%.4f "
                        "amp=%.4f anim=%d cseq=%u ctarget=%.4f cbefore=%.4f "
                        "ckcmd=%.5f ckspeed=%.5f cfactor=%.5f\n",
                (int) frame, sl_phys_last.seq,
                sl_phys_last.seq != sl_phys_seq_printed ? 1 : 0,
                (double) sl_phys_last.drive, (double) sl_phys_last.fwd,
                (double) sl_phys_last.side, (double) sl_phys_last.side_term,
                (double) sl_phys_last.headx, (double) sl_phys_last.headz,
                (double) sl_phys_last.amp, (int) sl_phys_last.headanim,
                sl_cont_last.seq, (double) sl_cont_last.target,
                (double) sl_cont_last.before, (double) sl_cont_last.kcmd,
                (double) sl_cont_last.kspeed, (double) sl_cont_last.factor);
        sl_phys_seq_printed = sl_phys_last.seq;
        /* ITS OWN LINE, not appended to sl_phys above, so a reader written for
         * the earlier format is unaffected and one parser can read a build
         * with the release rule and one without by treating this line as
         * optional. `rails` is cumulative, so any single line carries the
         * whole run's rail count. */
        fprintf(stderr, "sl_srel: f%d rseq=%u fresh=%d exx=%.4f exz=%.4f "
                        "before=%.4f after=%.4f factor=%.5f handed=%d "
                        "railed=%d rails=%u\n",
                (int) frame, sl_rel_last.seq,
                sl_rel_last.seq != sl_rel_seq_printed ? 1 : 0,
                (double) sl_rel_last.ex_x, (double) sl_rel_last.ex_z,
                (double) sl_rel_last.before, (double) sl_rel_last.after,
                (double) sl_rel_last.factor, (int) sl_rel_last.handed,
                (int) sl_rel_last.railed, sl_rel_last.rails);
        sl_rel_seq_printed = sl_rel_last.seq;
    }

    n = 0;
    for (pr = g_ActivePropsTail; pr != NULL && n < 4096; pr = pr->prev, n++) {
        f32 dx = pr->pos.f[0] - pl->pos.f[0];
        f32 dy = pr->pos.f[1] - pl->pos.f[1];
        f32 dz = pr->pos.f[2] - pl->pos.f[2];
        f32 d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > (f32) nearlim * (f32) nearlim)
            continue;
        if (objonly && pr->type != PROP_TYPE_OBJ)
            continue;
        fprintf(stderr, "sl_cam:   f%d prop type=%d obj=%d pos=%.2f,%.2f,%.2f"
                        " dist=%.2f zdepth=%.2f\n",
                (int) frame, (int) pr->type,
                (pr->type == PROP_TYPE_OBJ && pr->obj != NULL)
                    ? (int) ((ObjectRecord *) pr->obj)->obj : -1,
                (double) pr->pos.f[0], (double) pr->pos.f[1],
                (double) pr->pos.f[2], (double) sqrtf(d2),
                (double) pr->zDepth);
    }
    return 1;
}



/* ---- LIVE BUG MARK: the game's half of the record ------------------------
 *
 * F8 writes one file describing the moment a defect was on screen in play.
 * The renderer supplies what it drew (sl_mark_render in src/gfx/sl_gfx_dl.c);
 * this supplies what the SIMULATION believed - camera, rooms, projection -
 * because src/platform physically cannot see a game struct (see the header of
 * this file) and src/gfx must not.
 *
 * READ-ONLY, like everything else here. No writes, no pointers escaping, one
 * text buffer out. It runs once per mark, never per frame.
 *
 * THE ROOM NAMING IS THE POINT. The renderer records the depth-1 G_DL operand
 * a triangle came from and has no idea what a room is. bgRenderRoomPrimary
 * branches with OS_K0_TO_PHYSICAL(g_BgRoomInfo[room].ptr_expanded_mapping_info)
 * (src/game/bg.c:2947) and bgRenderRoomSecondary with the secondary pointer
 * (:3000), so the operand IS the room's identity - it just needs the table
 * only this side can read. Nothing in src/game changes to make that work.
 */
/* THE PLAYER'S ROOM, WITHOUT FAULTING WHEN THERE IS NO LEVEL.
 *
 * MEASURED CRASH, 2026-09-08. Pressing F8 on the boot/title screens took an
 * ACCESS VIOLATION reading address 0x00000003, resolved to
 * bondviewGetCurrentPlayersRoom+0x34 called from sl_mark_game_render. The
 * accessor (bondview2.c:9800) reads
 * g_CurrentPlayer->field_488.current_tile_ptr_for_portals->room with no null
 * check, and outside a level that pointer is null - 0x3 is `room`'s offset
 * within StandTile. g_CurrentPlayer itself is NON-null there, so the existing
 * `pl == NULL` guard never fired. The mark wrote its .bmp and then died before
 * its .txt, which is the worst possible failure for a facility whose entire
 * job is to be trustworthy on a single key press.
 *
 * THE GAME FUNCTION IS NOT TOUCHED: faulting there is Rare's
 * behaviour and every in-level caller satisfies its preconditions. The guard
 * belongs to the READER, so this restates the accessor's own two branches and
 * checks the pointer each one is about to follow. Returns -1 for "no tile to
 * ask", which the record prints as UNKNOWN rather than as a room number.
 *
 * NULL IS ONLY THE FIRST-BOOT CASE. MEASURED 2026-12-05 (B-B1RIM): a mark on
 * the title stage AFTER a mission had ended faulted reading
 * 0x0000003cffb1001a at sl_mark_player_room_safe+0x61, 3 of 3 times on the
 * v0.6.0 test binary and again on a build of c1d6f629, crash-stage 90. Every
 * stage load resets MEMPOOL_STAGE and then builds the player records in it
 * (boss.c:458-478); for LEVELID_TITLE that is ONE placeholder record
 * (init_player_data_ptrs_construct_viewports(0), player.c:99), and
 * initBONDdataforPlayer never writes field_488 (player.c:117-520), nor does
 * mempAllocBytesInBank clear what it hands out (memp.c:152). On a cold boot the
 * bank is still zero, so the tile reads NULL; after a level it holds whatever
 * that level left at the same offset. The title stage has no tile to ask, so
 * the stage is checked before the pointer, as sl_game_in_level and
 * sl_mission_dbg already do. */
static s32 sl_mark_player_room_safe(struct player *pl)
{
    if (pl == NULL || bossGetStageNum() == LEVELID_TITLE)
        return -1;
    if (pl->cameramode == 1 && pl->cameratile != NULL)
        return (s32) pl->cameratile->room;
    if (pl->field_488.current_tile_ptr_for_portals == NULL)
        return -1;
    return (s32) pl->field_488.current_tile_ptr_for_portals->room;
}

static u32 sl_mark_dl_room(u32 addr, const char **kind)
{
    s32 i;
    *kind = "";
    if (addr == 0) return (u32) -1;
    for (i = 0; i < g_MaxNumRooms; i++) {
        void *p = g_BgRoomInfo[i].ptr_expanded_mapping_info;
        void *q = g_BgRoomInfo[i].ptr_secondary_expanded_mapping_info;
        if (p != NULL && (u32) OS_K0_TO_PHYSICAL(p) == addr) {
            *kind = "primary";
            return (u32) i;
        }
        if (q != NULL && (u32) OS_K0_TO_PHYSICAL(q) == addr) {
            *kind = "secondary";
            return (u32) i;
        }
    }
    return (u32) -1;
}

/* Resolve one depth-1 list operand to a room, for the platform layer's mark
 * writer. Returns the room number, or -1 when the operand belongs to no room
 * (characters, props, the view model and the 2D passes all branch from lists
 * that are not in g_BgRoomInfo). kindout receives 0 for none, 1 for a room's
 * primary geometry, 2 for its secondary (transparent) geometry. */
s32 sl_mark_room_of_dl(u32 addr, s32 *kindout)
{
    const char *k;
    u32 r = sl_mark_dl_room(addr, &k);
    if (kindout != NULL)
        *kindout = (r == (u32) -1) ? 0 : (k[0] == 'p' ? 1 : 2);
    return (r == (u32) -1) ? -1 : (s32) r;
}

/* THE CRASH REPORT'S POSE. B-139.
 *
 * A playtest crash used to arrive as addresses and a frame number and nothing
 * that said WHERE in the level it happened - the Aztec crash of 2026-09-16
 * (run 20260916-074840-lvl28) came with a 13 KB log, an input recording that
 * does not reproduce the session, and no position at all. This writes the
 * same [teleport] section the F8 mark writes, so
 * `play.ps1 -Level <name> -TeleportMark <run>\crash.txt` puts the camera
 * where the crash was.
 *
 * Called from inside the fault handler, so every pointer is checked with
 * the caller's readability predicate before it is followed (NULL predicate
 * = trust the pointers, for a platform without one). The eye is
 * viewtoworldmtxf m[3], the authority the mark cites; the room is the same
 * two-branch accessor the mark uses. READ-ONLY, bounded, no allocation. */
s32 sl_crash_pose(char *out, s32 n, int (*readable)(const void *, unsigned long))
{
    extern int snprintf(char *, unsigned int, const char *, ...);
    struct player *pl;
    Mtxf *v2w;
    s32 at = 0;

    if (out == NULL || n < 64) return 0;
    out[0] = '\0';
#define PCAT(...)  do {                                                       \
        int k_;                                                               \
        if (at >= n - 1) break;                                               \
        k_ = snprintf(out + at, (unsigned int) (n - at), __VA_ARGS__);         \
        if (k_ > 0) at += k_;                                                 \
        if (at > n - 1) at = n - 1;                                            \
    } while (0)
#define POK(p, len) ((p) != NULL && (readable == NULL || readable((p), (len))))

    PCAT("\n[teleport]\n");
    PCAT("crash-stage         %d\n", (int) bossGetStageNum());
    pl = g_CurrentPlayer;
    if (!POK(pl, sizeof *pl)) {
        PCAT("teleport-pos        UNKNOWN - no readable current player\n");
        return at;
    }
    v2w = pl->viewtoworldmtxf;
    if (!POK(v2w, sizeof *v2w)) {
        PCAT("teleport-pos        UNKNOWN - viewtoworldmtxf not readable\n");
        return at;
    }
    {
        s32 room = -1;
        if (pl->cameramode == 1) {
            if (POK(pl->cameratile, sizeof *pl->cameratile))
                room = (s32) pl->cameratile->room;
        } else if (POK(pl->field_488.current_tile_ptr_for_portals,
                       sizeof *pl->field_488.current_tile_ptr_for_portals)) {
            room = (s32) pl->field_488.current_tile_ptr_for_portals->room;
        }
        PCAT("teleport-pos        %.3f %.3f %.3f\n"
             "teleport-theta      %.3f\n"
             "teleport-verta      %.3f\n"
             "teleport-room       %d\n"
             "crash-camera-mode   %d\n"
             "crash-tile-room     %d\n"
             "teleport-command    play.ps1 -Level <name> -TeleportMark <this file>\n",
             (double) v2w->m[3][0], (double) v2w->m[3][1], (double) v2w->m[3][2],
             (double) pl->vv_theta, (double) pl->vv_verta,
             (int) pl->registeredroom, (int) pl->cameramode, (int) room);
    }
#undef POK
#undef PCAT
    return at;
}

s32 sl_mark_game_render(char *out, s32 n)
{
    extern int snprintf(char *, unsigned int, const char *, ...);
    extern VideoSettings *g_ViBackData;
    struct player *pl;
    Mtxf *v2w;
    s32 at = 0, i, cnt;
    s32 rooms[64];

    if (out == NULL || n < 64) return 0;
    out[0] = '\0';

#define MCAT(...)  do {                                                       \
        int k_;                                                               \
        if (at >= n - 1) break;                                               \
        k_ = snprintf(out + at, (unsigned int) (n - at), __VA_ARGS__);         \
        if (k_ > 0) at += k_;                                                 \
        if (at > n - 1) at = n - 1;                                            \
    } while (0)

    pl = g_CurrentPlayer;
    if (pl == NULL) {
        MCAT("[camera]\nNO CURRENT PLAYER - the mark was taken outside a level.\n"
             "  Nothing below this line would be a position; none is invented.\n"
             "\n[projection]\nunavailable without a player.\n"
             "\n[rooms]\nunavailable without a player.\n");
        return at;
    }
    /* The title stage's record is the placeholder described at
     * sl_mark_player_room_safe: its tile, room and pose fields were never set
     * for this stage and may hold a previous level's bytes, so a mark there
     * reads none of them. */
    if (!sl_game_in_level()) {
        MCAT("[camera]\nNO LEVEL RUNNING - the mark was taken on stage %d, the"
             " title/front end.\n"
             "  Its player record is the front end's placeholder, whose room\n"
             "  and pose fields are not set there; none is read or invented.\n"
             "\n[projection]\nunavailable without a level.\n"
             "\n[rooms]\nunavailable without a level.\n",
             (int) bossGetStageNum());
        return at;
    }

    /* ---- [camera] --------------------------------------------------------
     *
     * ONE AUTHORITY, NAMED. viewtoworldmtxf is the transform the renderer was
     * actually handed, and its translation row is the eye in WORLD units -
     * established, not assumed: bondview.c:967-1002 builds every frustum
     * plane offset as a dot product of a basis row with m[3][], and
     * bondview.c:1092 then tests that offset against PROP WORLD POSITIONS.
     * A plane test only closes if both operands are in the same space, so
     * m[3] is world.
     *
     * WHAT WAS REMOVED AND WHY. This record used to print a field called
     * `camera-world-pos` taken from `pl->pos`, whose declaration in
     * bondview.h:305 is itself a guess ("canonical memcampos ?"). Measured
     * across three marks in one run it was byte-identical - 16011.993
     * 613.779 19719.410 every time - while the player plainly moved and this
     * matrix's translation row tracked the movement correctly on each mark.
     * A confidently-named stale value is worse than no value, so the field is
     * gone rather than renamed: nothing here now claims to be the camera
     * except the matrix that demonstrably is.
     */
    MCAT("[camera]\n"
         "authority           viewtoworldmtxf (bondview.c:849). Its translation\n"
         "                    row IS the eye, in world units - every frustum\n"
         "                    plane offset at bondview.c:967-1002 dots a basis\n"
         "                    row with it and bondview.c:1092 compares that to\n"
         "                    prop WORLD positions. There is no second position\n"
         "                    field in this record to disagree with it.\n"
         "camera-mode         %d\n",
         (int) pl->cameramode);

    v2w = pl->viewtoworldmtxf;
    if (v2w != NULL) {
        MCAT("eye-world-pos       %.3f %.3f %.3f   (viewtoworldmtxf m[3])\n"
             "basis-right         %.5f %.5f %.5f   (m[0])\n"
             "basis-up            %.5f %.5f %.5f   (m[1])\n"
             "basis-back          %.5f %.5f %.5f   (m[2]; forward is its negation)\n"
             "forward-from-mtxf   %.5f %.5f %.5f\n",
             (double) v2w->m[3][0], (double) v2w->m[3][1], (double) v2w->m[3][2],
             (double) v2w->m[0][0], (double) v2w->m[0][1], (double) v2w->m[0][2],
             (double) v2w->m[1][0], (double) v2w->m[1][1], (double) v2w->m[1][2],
             (double) v2w->m[2][0], (double) v2w->m[2][1], (double) v2w->m[2][2],
             -(double) v2w->m[2][0], -(double) v2w->m[2][1], -(double) v2w->m[2][2]);
        MCAT("viewtoworld-mtxf    %.5f %.5f %.5f %.5f\n"
             "                    %.5f %.5f %.5f %.5f\n"
             "                    %.5f %.5f %.5f %.5f\n"
             "                    %.5f %.5f %.5f %.5f\n",
             (double) v2w->m[0][0], (double) v2w->m[0][1],
             (double) v2w->m[0][2], (double) v2w->m[0][3],
             (double) v2w->m[1][0], (double) v2w->m[1][1],
             (double) v2w->m[1][2], (double) v2w->m[1][3],
             (double) v2w->m[2][0], (double) v2w->m[2][1],
             (double) v2w->m[2][2], (double) v2w->m[2][3],
             (double) v2w->m[3][0], (double) v2w->m[3][1],
             (double) v2w->m[3][2], (double) v2w->m[3][3]);
        /* WORLD-TO-VIEW, by inverting the rigid transform rather than reading
         * a second field that might be a different frame's. R is orthonormal
         * for a camera basis, so the inverse is R^T and -R^T t.
         *
         * THE VALIDITY CHECK IS PRINTED, not assumed: each basis row's dot
         * product with itself is 1.0 exactly when the row is a unit vector,
         * and if any of the three is not 1.0 the inversion above is wrong and
         * the reader can see that it is wrong.
         *
         * SQUARED LENGTHS, DELIBERATELY - and this is a trap worth recording.
         * The first version took a square root and printed 30680096.000000 for
         * a row whose three components were right there on the line above and
         * plainly unit length. Cause: include/math.h declares sqrtf(float) to
         * GCC but NOT sqrt(double) - `gcc -E -P -Iinclude` over a file calling
         * both emits the sqrtf prototype and no sqrt prototype - so sqrt() in
         * any translation unit built without __sgi is an implicit declaration
         * returning int, and the value it yields is nonsense. A tree-wide
         * `grep -rn "[^a-zA-Z_]sqrt(" src/ --include=*.c --include=*.h` finds
         * exactly one other occurrence and it is inside a comment, so nothing
         * that shipped was affected - but the next caller would be. The dot
         * product needs no library call and is exact. */
        {
            double r[3][3], t[3], d2[3];
            int a, b;
            for (a = 0; a < 3; a++) {
                for (b = 0; b < 3; b++) r[a][b] = (double) v2w->m[a][b];
                d2[a] = r[a][0]*r[a][0] + r[a][1]*r[a][1] + r[a][2]*r[a][2];
            }
            for (a = 0; a < 3; a++)
                t[a] = -( (double) v2w->m[3][0] * r[a][0]
                        + (double) v2w->m[3][1] * r[a][1]
                        + (double) v2w->m[3][2] * r[a][2]);
            MCAT("worldtoview-derived %.5f %.5f %.5f %.5f\n"
                 "  (R^T, -R^T t)     %.5f %.5f %.5f %.5f\n"
                 "                    %.5f %.5f %.5f %.5f\n"
                 "                    %.5f %.5f %.5f %.5f\n"
                 "basis-row-dots      %.6f %.6f %.6f  (row . itself; 1.0 each,\n"
                 "                    or the inversion above is NOT valid)\n",
                 r[0][0], r[1][0], r[2][0], 0.0,
                 r[0][1], r[1][1], r[2][1], 0.0,
                 r[0][2], r[1][2], r[2][2], 0.0,
                 t[0], t[1], t[2], 1.0,
                 d2[0], d2[1], d2[2]);
        }
    } else {
        MCAT("eye-world-pos       UNKNOWN - viewtoworldmtxf is NULL, and this\n"
             "                    record has no second source for it.\n");
    }

    /* The game's own look angles, kept beside the matrix on purpose. They are
     * a SECOND, INDEPENDENT source for orientation only - never for position.
     * If the derived forward here and forward-from-mtxf above ever disagree,
     * that disagreement is itself the finding. */
    MCAT("look-theta-deg      %.3f\n"
         "look-verta-deg      %.3f  (verta360 %.3f)\n",
         (double) pl->vv_theta, (double) pl->vv_verta,
         (double) pl->vv_verta360);
    {
        double th = (double) pl->vv_theta * 3.14159265358979 / 180.0;
        double vt = (double) pl->vv_verta360 * 3.14159265358979 / 180.0;
        double cv = cos(vt);
        MCAT("forward-from-angles %.5f %.5f %.5f  (independent of the matrix;\n"
             "                    a disagreement with forward-from-mtxf is\n"
             "                    itself a finding, not noise)\n",
             -sin(th) * cv, sin(vt), -cos(th) * cv);
    }

    /* RENDER-SPACE ORIGIN, under its real name.
     *
     * This record used to print current_model_pos as `player-model-pos`. It is
     * not the player and never was: bondview2.c:8380 assigns it from
     * getRoomPositionScaledByIndex(room), i.e. the ORIGIN of the player's
     * current room, scaled; bondview2.c:8381 then derives current_room_pos
     * from it by get_room_data_float1(). bgroomtrans.c:216 subtracts it from
     * each room's own scaled origin to build that room's transform, which is
     * what it is for - it is the offset world geometry is rendered relative
     * to. Measurement agreed: the value was exactly current_room_pos * 4.28008
     * on the frame it was checked, which is the scale factor and not a
     * coincidence. Named for what it is now. */
    MCAT("render-origin       %.3f %.3f %.3f  (current_model_pos: the scaled\n"
         "                    ORIGIN of the player's room, bondview2.c:8380 -\n"
         "                    the offset rooms are drawn relative to. NOT a\n"
         "                    player or camera position.)\n"
         "render-origin-unsc  %.3f %.3f %.3f  (current_room_pos, the same point\n"
         "                    through get_room_data_float1, bondview2.c:8381)\n",
         (double) pl->current_model_pos.f[0],
         (double) pl->current_model_pos.f[1],
         (double) pl->current_model_pos.f[2],
         (double) pl->current_room_pos.f[0],
         (double) pl->current_room_pos.f[1],
         (double) pl->current_room_pos.f[2]);

    /* ---- [teleport] ------------------------------------------------------
     *
     * The load-bearing viewpoint values, and ONLY those, in a compact
     * machine-parseable form so tools/windows/play.ps1 -TeleportMark can read
     * them without parsing the [camera] prose above. This is a
     * LOCATION/VIEWPOINT anchor - no AI, objectives, inventory, scripts, RNG
     * or player-struct dumps belong here.
     *
     * pos is the FP camera eye (viewtoworldmtxf m[3]); in FP that IS
     * field_488.pos, which the teleport reconstructs by standing Bond on the
     * stan floor at this XZ (src/native/sl_teleport.c explains the dataflow).
     * theta/verta are the game's own look angles, the authority for facing.
     * room is registeredroom, the ORACLE the teleport validates against - not
     * an input to it. eye-world-pos stays in [camera] as independent
     * validation; this section does not replace it.
     *
     * A legacy mark predating this section is still teleportable: play.ps1
     * falls back to [camera] eye-world-pos + look-theta/verta + [rooms]
     * player-room, which carry the same quantities. */
    if (v2w != NULL) {
        MCAT("\n[teleport]\n"
             "teleport-pos        %.3f %.3f %.3f\n"
             "teleport-theta      %.3f\n"
             "teleport-verta      %.3f\n"
             "teleport-room       %d\n"
             "teleport-command    play.ps1 -Level <name> -TeleportMark <this file>\n"
             "replay-navigation   NOT a navigation source; the mark is the anchor\n",
             (double) v2w->m[3][0], (double) v2w->m[3][1], (double) v2w->m[3][2],
             (double) pl->vv_theta, (double) pl->vv_verta,
             (int) pl->registeredroom);
    }

    /* ---- [projection] ---------------------------------------------------- */
    if (g_ViBackData != NULL) {
        MCAT("\n[projection]\n"
             "source              g_ViBackData (fr.c VideoSettings). The matrix\n"
             "                    the interpreter actually received is printed\n"
             "                    in [renderer]; compare the two.\n"
             "near                %.3f\n"
             "far                 %.3f\n"
             "fovy                %.4f\n"
             "aspect              %.6f\n"
             "framebuffer         %dx%d\n"
             "view                %dx%d at %d,%d\n",
             (double) g_ViBackData->znear, (double) g_ViBackData->zfar,
             (double) g_ViBackData->fovy, (double) g_ViBackData->aspect,
             (int) g_ViBackData->bufx, (int) g_ViBackData->bufy,
             (int) g_ViBackData->viewx, (int) g_ViBackData->viewy,
             (int) g_ViBackData->viewleft, (int) g_ViBackData->viewtop);
    } else {
        MCAT("\n[projection]\nUNKNOWN - g_ViBackData is NULL.\n");
    }

    /* ---- [rooms] ---------------------------------------------------------
     *
     * FOUR DIFFERENT FACTS, AND THEY ARE NOT INTERCHANGEABLE. This section
     * used to lead with bgCopyVisibleRoomsToList under the heading
     * "rooms-wanted", and it read 0 on a frame with six rooms loaded and four
     * of them drawing at the centre of the screen. Presented that way, one
     * number silently stood for all four of:
     *
     *   1  what the portal/visibility traversal last decided
     *   2  what bg.c asked the RSP to draw this frame
     *   3  what the display-list interpreter was actually handed
     *   4  what the interpreter actually drew
     *
     * 1 and 2 are here. 3 and 4 are the renderer's to answer and the platform
     * layer appends them below, because only the renderer knows which lists
     * were branched to and what came out of them. */
    {
        s32 proom = sl_mark_player_room_safe(pl);
        MCAT("\n[rooms]\n"
             "stage-id            %d   (lvlGetCurrentStageToLoad)\n"
             "player-room         %s%d   (bondviewGetCurrentPlayersRoom)\n"
             "registered-room     %d   (player->registeredroom)\n",
             (int) lvlGetCurrentStageToLoad(),
             proom < 0 ? "UNKNOWN, tile pointer is NULL: " : "", (int) proom,
             (int) pl->registeredroom);
    }

    /* These values are sampled at the frame boundary. They identify a
     * disabled world pass or debug room filter, but do not prove which value
     * was in force earlier while this frame's display list was assembled. */
    {
        extern s32 D_8004485C;
        extern s32 D_80044858;
        extern s32 dword_CODE_bss_8007FF88;
        extern s32 sl_room_want, sl_room_drew, sl_room_noload, sl_room_budget0;
        extern s32 sl_sec_want, sl_sec_drew, sl_sec_nogeom, sl_sec_noload;
        MCAT("room-draw-gates     bg-mode=%d world-pass=%d bg-debug=%d room-filter=%d selected-mod10=%d\n"
             "                    watch-state=%d pausing=%d (frame-boundary sample)\n"
             "                    bg-mode 1 uses a whole-level list; 2 walks visible rooms\n",
             (int) dword_CODE_bss_8007FF88,
             (int) sub_GAME_7F0BD8F0(), (int) get_debug_do_draw_bg(),
             (int) D_8004485C, (int) D_80044858,
             (int) pl->watch_animation_state, (int) pl->pausing_flag);
        MCAT("room-render-counts  primary want=%d drew=%d no-load=%d budget-0=%d\n"
             "                    secondary want=%d drew=%d no-geom=%d no-load=%d\n"
             "                    (current counters; compare with submitted lists)\n",
             (int) sl_room_want, (int) sl_room_drew,
             (int) sl_room_noload, (int) sl_room_budget0,
             (int) sl_sec_want, (int) sl_sec_drew,
             (int) sl_sec_nogeom, (int) sl_sec_noload);
    }

    /* THE ROOM PASS ITSELF (bg.c sub_GAME_7F0B3C8C), which the frame-boundary
     * sample above cannot supply: nothing there records whether the walk ran,
     * how far it got, or what its gates decided while the list was being
     * assembled.
     *
     * THREE DIFFERENT KINDS OF NUMBER, labelled apart on purpose.
     *   what the walk did     entered, rooms, draw-order, pass-1/pass-2 room
     *                         matches, words appended.
     *   entry snapshot        the three gates read ONCE at walk entry, before
     *                         either loop. NOT what any branch read.
     *   gate outcomes         counted at the branches themselves: evaluated
     *                         is how many times a branch reached that gate,
     *                         open how many of those returned true.
     *
     * HOW TO READ IT against the submitted lists below.
     *   entered=0                 the walk never ran; nothing downstream of it
     *                             can explain a missing room
     *   rooms=N pass-1=0          the walk ran and matched no draw-order band,
     *                             so no room and no prop was reached
     *   open below evaluated      that gate was closed for part of the walk;
     *                             the entry snapshot would have reported only
     *                             whichever value it happened to start with
     *   bg-debug open=0           room lists suppressed, prop lists not
     *   world-pass open=0         room AND prop lists both suppressed
     *   words=0 with rooms>0      the walk appended nothing whatsoever, which
     *                             no gate can cause: the matrices, fog and
     *                             scissor per room are unconditional
     *
     * The outcome counters cover the five room and prop branches inside the
     * two loops. The separate world-pass branch that guards the scorch and
     * impact buffers is outside them and is not counted. */
    {
        MCAT("room-pass           entered=%d rooms=%d draw-order=%d..%d"
             " pass-1-rooms=%d pass-2-rooms=%d\n"
             "                    words-appended=%d\n"
             "                    entry snapshot (sampled once at walk entry):"
             " world-pass=%d bg-debug=%d obj-debug=%d\n"
             "                    gate outcomes at the branches (open/evaluated):"
             " obj-debug=%d/%d bg-debug=%d/%d world-pass=%d/%d\n",
             (int) sl_rp_entered, (int) sl_rp_rooms, (int) sl_rp_bmin,
             (int) sl_rp_bmax, (int) sl_rp_iters, (int) sl_rp_iters2,
             (int) sl_rp_words,
             (int) sl_rp_worldpass, (int) sl_rp_bgdebug, (int) sl_rp_objdebug,
             (int) sl_rp_open_obj, (int) sl_rp_try_obj,
             (int) sl_rp_open_bg, (int) sl_rp_try_bg,
             (int) sl_rp_open_world, (int) sl_rp_try_world);
    }

    /* THE BACKGROUND-STATE JOURNAL (bg.c). Seven words that decide whether
     * room geometry is submitted, sampled once per frame, with the newest
     * SL_BGW_RING differences between consecutive samples retained.
     *
     * WHAT IT MEASURES. Four of the seven are not expected to change within a
     * level, and two have no writer any native input can reach, so a change
     * during play is worth investigating: a stray write is invisible in a
     * recorded input stream, survives no replay, and would make missing world
     * geometry depend on session length. It is NOT a proof instrument in
     * either direction. The sampler sees only values that differed between
     * two consecutive per-frame samples, so a change and a revert inside one
     * frame is never recorded, and an entry does not name its writer. Entries
     * are candidates, not proof, and an empty journal is not proof that
     * nothing wrote these words. */
    {
        s32 k, kept = sl_bgw_retained();
        MCAT("\nbg-state-journal    %d change(s) seen, newest %d retained,"
             " %d overwritten (ring %d), epoch %d\n"
             "                    a level load changes max-rooms and bg-mode and bumps\n"
             "                    the epoch; entries are per-frame sample differences,\n"
             "                    oldest retained first\n",
             (int) sl_bgw_total, (int) kept, (int) sl_bgw_overwritten(),
             (int) SL_BGW_RING, (int) sl_bgw_epoch);
        if (sl_bgw_total == 0)
        {
            MCAT("                    (no difference between consecutive samples"
                 " was recorded)\n");
        }
        for (k = 0; k < kept; k++)
        {
            struct sl_bgw_change *e = sl_bgw_chrono(k);
            MCAT("  epoch %-3d frame %-8d %-18s %d -> %d\n",
                 (int) e->epoch, (int) e->frame, sl_bgw_names[e->word],
                 (int) e->was, (int) e->now);
        }
        MCAT("  current state  ");
        for (k = 0; k < SL_BGW_N; k++)
            MCAT("%s=%d ", sl_bgw_names[k], (int) sl_bgw_last[k]);
        MCAT("\n");
    }

    /* 1. THE VISIBILITY PACKET - labelled for exactly what it is.
     *
     * bgCopyVisibleRoomsToList reads num_visible_rooms_in_cur_global_vis_packet
     * (bg.c:4569), which the portal traversal fills and then LEAVES at
     * whatever the last packet produced. A mark taken at a frame boundary
     * routinely finds it empty. It is reported because an empty packet next to
     * a full render list is itself information - but it is NOT the answer to
     * "which rooms did the game want", and it is no longer captioned as
     * though it were. */
    cnt = bgCopyVisibleRoomsToList(rooms, 64);
    MCAT("\nvisibility-snapshot %d room(s), read at the FRAME BOUNDARY from the\n"
         "                    current visibility packet (bgCopyVisibleRoomsToList,\n"
         "                    bg.c:4569). This packet is left over from the last\n"
         "                    portal traversal and is ROUTINELY EMPTY here - a 0\n"
         "                    is NOT evidence that no room was visible. Measured\n"
         "                    0 on a frame with six rooms loaded and four drawing\n"
         "                    at the centre of the screen.\n"
         "                    rooms:", (int) cnt);
    if (cnt <= 0)
        MCAT(" (none - see the caveat above)");
    for (i = 0; i < cnt; i++)
        MCAT(" %d", (int) rooms[i]);
    MCAT("\n");

    /* 2. THE RENDER REQUEST. dword_CODE_bss_8007FFA0[0 .. g_BgNumberOfRoomsDrawn)
     * is the array bg.c:671 iterates to call bgRenderRoomPrimary and bg.c:744
     * iterates again for bgRenderRoomSecondary - the SAME array for both
     * passes, so there is one requested set, not two. A room is in the
     * secondary pass only if it has a secondary list at all, which the room
     * table below shows. */
    {
        extern s32 g_BgNumberOfRoomsDrawn;
        extern s_bound_info dword_CODE_bss_8007FFA0[];
        s32 nd = g_BgNumberOfRoomsDrawn;
        s32 nsec = 0;
        MCAT("\nrequested-primary   %d candidate room(s) in the render list\n"
             "                    (bg.c:700; gates may skip bgRenderRoomPrimary)\n"
             "                    rooms:", (int) nd);
        if (nd <= 0) MCAT(" (none)");
        for (i = 0; i < nd && i < 64; i++)
            MCAT(" %d", (int) dword_CODE_bss_8007FFA0[i].roomid);
        MCAT("\n");

        /* THE PER-ROOM WINDOW. Each entry carries the screen rectangle the
         * portal traversal reached the room through, and bg.c:694 issues it
         * as the RDP scissor (bgScissorCurrentPlayerViewF) before the room's
         * list - on the cartridge nothing of the room is drawn outside it.
         * Printed in the same units the cartridge's table holds (framebuffer
         * pixels, top-left origin), so the two can be read side by side.
         * Measured 2026-09-17 at Dam mark 20260916-232914/mark-001: the
         * cartridge confines rooms 23/35/26-29/1/2 to [1,182]-[30,214] while
         * this build's window for the same rooms was the full view, which is
         * why room 1's authored sliver quad and fog wedge showed natively and
         * not on hardware. */
        MCAT("requested-windows   per entry: room, draw order, portal window\n"
             "                    [min.x,min.y]-[max.x,max.y] in framebuffer px\n");
        for (i = 0; i < nd && i < 64; i++)
            MCAT("                    room %-4d order %d  window [%.1f,%.1f]-[%.1f,%.1f]\n",
                 (int) dword_CODE_bss_8007FFA0[i].roomid,
                 (int) dword_CODE_bss_8007FFA0[i].unk1,
                 (double) dword_CODE_bss_8007FFA0[i].bbox.min.x,
                 (double) dword_CODE_bss_8007FFA0[i].bbox.min.y,
                 (double) dword_CODE_bss_8007FFA0[i].bbox.max.x,
                 (double) dword_CODE_bss_8007FFA0[i].bbox.max.y);

        MCAT("requested-secondary the SAME array is walked again at bg.c:762 for\n"
             "                    bgRenderRoomSecondary. Of the rooms above, the\n"
             "                    ones that own a secondary list are:");
        for (i = 0; i < nd && i < 64; i++) {
            s32 rid = dword_CODE_bss_8007FFA0[i].roomid;
            if (rid >= 0 && rid < g_MaxNumRooms
                && g_BgRoomInfo[rid].ptr_secondary_expanded_mapping_info != NULL) {
                MCAT(" %d", (int) rid);
                nsec++;
            }
        }
        if (nsec == 0) MCAT(" (none)");
        MCAT("\n");
    }

    MCAT("\nroom-table          loaded rooms and their display lists, so a dl=\n"
         "                    operand in [candidate-draws] can be resolved by eye\n"
         "                    as well as by the resolver. max=%d\n",
         (int) g_MaxNumRooms);
    for (i = 0; i < g_MaxNumRooms && i < 256; i++) {
        void *p = g_BgRoomInfo[i].ptr_expanded_mapping_info;
        void *q = g_BgRoomInfo[i].ptr_secondary_expanded_mapping_info;
        if (p == NULL && q == NULL) continue;
        if (g_BgRoomInfo[i].model_bin_loaded == 0) continue;
        MCAT("  room %-4d loaded=%d primary-dl=%08x secondary-dl=%08x\n",
             (int) i, (int) g_BgRoomInfo[i].model_bin_loaded,
             p != NULL ? (unsigned int) OS_K0_TO_PHYSICAL(p) : 0u,
             q != NULL ? (unsigned int) OS_K0_TO_PHYSICAL(q) : 0u);
    }
#undef MCAT
    return at;
}

#endif /* !__sgi */
