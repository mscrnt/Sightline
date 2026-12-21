/**
 * inputtest - the keyboard/mouse translation, asserted headless.
 *
 * WHY THIS EXISTS. The mirrored-mouse and dead-menu-navigation failures are
 * pure translation arithmetic:
 *
 *     key / dx / dy  ->  read_keyboard, read_mouse  ->  map_kbm
 *                    ->  the four movement channels, or the N64 stick
 *
 * None of that needs a window, a compositor or a real pointer, and every
 * attempt to drive it with a real one has produced contradictory readings:
 * SDL's own pointer warp fights xdotool, and SDL_PushEvent does not reach
 * SDL_GetRelativeMouseState at all. So this links the REAL src/platform/
 * sl_input.c - not a copy of its logic - against stub definitions of the
 * seventeen SDL entry points it uses, and drives those stubs directly.
 *
 * NOTHING IS ADDED TO PRODUCTION SOURCE for this. sl_input.c is compiled
 * unmodified; the substitution happens at the link, by not linking SDL. That
 * is deliberate: a test hook inside the shipping input path is a behaviour
 * difference waiting to be forgotten about, and this needs none.
 *
 * Build and run: tools/native/inputtest.sh
 */
#include <SDL2/SDL.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>   /* _getpid, for a scratch path that cannot collide */
#include "../../src/platform/sl_input.h"
#include "../../src/platform/sl_action.h"
#include "../../src/platform/sl_bindings.h"
#include "../../src/platform/sl_bindings_editor.h"
#include "../../src/platform/sl_settings.h"
#include "../../src/sl_asset_override.h"   /* SL_PART_* for the visual snapshot (#63) */

/* --------------------------------------------------------------------------
 * the stub devices - what the real sl_input.c reads instead of SDL
 * ----------------------------------------------------------------------- */
static Uint8    stub_keys[SDL_NUM_SCANCODES];
static int      stub_dx, stub_dy;
static Uint32   stub_buttons;
static int      stub_relmode, stub_wingrab, stub_cursor = 1;

const Uint8 *SDL_GetKeyboardState(int *numkeys)
{
    if (numkeys) *numkeys = SDL_NUM_SCANCODES;
    return stub_keys;
}

Uint32 SDL_GetRelativeMouseState(int *x, int *y)
{
    if (x) *x = stub_dx;
    if (y) *y = stub_dy;
    stub_dx = stub_dy = 0;             /* draining, exactly as SDL does */
    return stub_buttons;
}

int  SDL_SetRelativeMouseMode(SDL_bool on) { stub_relmode = (on != SDL_FALSE); return 0; }
SDL_bool SDL_GetRelativeMouseMode(void) { return stub_relmode ? SDL_TRUE : SDL_FALSE; }
/* The MOUSE-SPECIFIC grab, which is what set_grab now calls. The legacy
 * SDL_SetWindowGrab is no longer referenced anywhere in the input layer. */
void SDL_SetWindowMouseGrab(SDL_Window *w, SDL_bool on) { (void) w; stub_wingrab = (on != SDL_FALSE); }
SDL_bool SDL_GetWindowMouseGrab(SDL_Window *w) { (void) w; return stub_wingrab ? SDL_TRUE : SDL_FALSE; }

/* The confinement rectangle. The harness models it as a stored rect so the
 * arm/disarm ORDER can be asserted: the barrier must be cleared before the
 * grab is released, or a real desktop pointer could be stranded inside our
 * window. */
static SDL_Rect stub_rect;
static int      stub_rect_set;
int SDL_SetWindowMouseRect(SDL_Window *w, const SDL_Rect *r)
{
    (void) w;
    if (r == NULL) { stub_rect_set = 0; return 0; }
    stub_rect = *r; stub_rect_set = 1; return 0;
}
const SDL_Rect *SDL_GetWindowMouseRect(SDL_Window *w)
{ (void) w; return stub_rect_set ? &stub_rect : NULL; }
void SDL_GetWindowSize(SDL_Window *w, int *x, int *y)
{ (void) w; if (x) *x = 960; if (y) *y = 720; }

/* THE ABSOLUTE POINTER. SDL_GetMouseState reports the position the event pump
 * last recorded, which is what read_pointer samples; SDL_GetMouseFocus reports
 * which window the pointer is over, and read_pointer refuses to sample unless
 * it is ours. Both are stubbed as plain stored state so the test can move the
 * pointer without a compositor - the same reasoning as the relative stubs
 * above, and for the same measured reason: SDL_PushEvent does not reach these
 * getters either. */
static int stub_px, stub_py, stub_mousefocus = 1;
static SDL_Window *stub_win;
Uint32 SDL_GetMouseState(int *x, int *y)
{ if (x) *x = stub_px; if (y) *y = stub_py; return stub_buttons; }
SDL_Window *SDL_GetMouseFocus(void)
{ return stub_mousefocus ? stub_win : NULL; }
const char *SDL_GetCurrentVideoDriver(void) { return "x11"; }
int  SDL_ShowCursor(int toggle) { if (toggle >= 0) stub_cursor = toggle; return stub_cursor; }
SDL_bool SDL_SetHint(const char *n, const char *v) { (void) n; (void) v; return SDL_TRUE; }
const char *SDL_GetError(void) { return "stub"; }
/* "x11" so read_env takes the same branch it takes on the reference play machine -
 * the one that turns on warp-based relative mode. SDL_SetHint is stubbed, so
 * this only exercises the branch, it does not change any behaviour asserted
 * below. */


/* No gamepad in this harness BY DEFAULT: the pad path has its own
 * playtest-validated behaviour and this test is about the keyboard and mouse;
 * read_pad exits at the first of these. The #46 controller section flips
 * stub_pad_present and drives ONE synthetic pad through the same entry
 * points (a dummy handle, a button array, a trigger pair) so the BUTTON MODE
 * ORIGINAL / CUSTOM split can be asserted without hardware. */
static int    stub_pad_present;
static Uint8  stub_padb[SDL_CONTROLLER_BUTTON_MAX];
static Sint16 stub_pada[SDL_CONTROLLER_AXIS_MAX];
static int    stub_pad_dummy;
/* A SECOND synthetic pad (the controller weapon wheel's swap checks): absent
 * unless a case sets stub_pad2_present, so every other case sees exactly the
 * one pad it always did. Device index 0 is the first pad when it is present;
 * the second takes the next index. Its own handle, instance id (8) and state
 * arrays. */
static int    stub_pad2_present;
static Uint8  stub_pad2b[SDL_CONTROLLER_BUTTON_MAX];
static Sint16 stub_pad2a[SDL_CONTROLLER_AXIS_MAX];
static int    stub_pad2_dummy;
static int stub_is_pad2(const void *g) { return g == (const void *) &stub_pad2_dummy; }
static int stub_index_is_pad2(int i) { return !(stub_pad_present && i == 0); }
/* The subsystem, once initialised, STAYS initialised whether or not a pad is
 * attached - as the real SDL does. It used to answer "not initialised" while
 * no pad was present, which made a removal poll return before the rescan
 * could close the pad, so a re-attached pad was never re-opened (and, since
 * #63, never re-classified). Init always succeeds; presence is what
 * SDL_NumJoysticks / GetAttached report. */
static int    stub_sdl_inited;
int  SDL_InitSubSystem(Uint32 flags) { (void) flags; stub_sdl_inited = 1; return 0; }
int  SDL_NumJoysticks(void) { return (stub_pad_present ? 1 : 0) + (stub_pad2_present ? 1 : 0); }
SDL_bool SDL_IsGameController(int i) { return i >= 0 && i < SDL_NumJoysticks() ? SDL_TRUE : SDL_FALSE; }
SDL_GameController *SDL_GameControllerOpen(int i)
{
    if (i < 0 || i >= SDL_NumJoysticks()) return NULL;
    return stub_index_is_pad2(i) ? (SDL_GameController *) &stub_pad2_dummy
                                 : (SDL_GameController *) &stub_pad_dummy;
}
const char *SDL_GameControllerName(SDL_GameController *g)
{ return stub_is_pad2(g) ? "stub pad 2" : (stub_pad_present ? "stub pad" : "none"); }
SDL_bool SDL_GameControllerGetAttached(SDL_GameController *g)
{ return (stub_is_pad2(g) ? stub_pad2_present : stub_pad_present) ? SDL_TRUE : SDL_FALSE; }
Sint16 SDL_GameControllerGetAxis(SDL_GameController *g, SDL_GameControllerAxis a)
{
    if (a < 0 || a >= SDL_CONTROLLER_AXIS_MAX) return 0;
    if (stub_is_pad2(g)) return stub_pad2_present ? stub_pad2a[a] : 0;
    return stub_pad_present ? stub_pada[a] : 0;
}
Uint8 SDL_GameControllerGetButton(SDL_GameController *g, SDL_GameControllerButton b)
{
    if (b < 0 || b >= SDL_CONTROLLER_BUTTON_MAX) return 0;
    if (stub_is_pad2(g)) return stub_pad2_present ? stub_pad2b[b] : 0;
    return stub_pad_present ? stub_padb[b] : 0;
}
void SDL_GameControllerClose(SDL_GameController *g) { (void) g; }
/* Added by the multi-pad rescan (sl_input.c pad_rescan / read_pad). With no
 * pad present the list is empty and these are never reached with a device;
 * they exist so the link succeeds. Without them this harness had rotted out
 * of buildability against the shipping file it is supposed to be testing,
 * which is the one failure mode a link-the-real-thing test has. */
SDL_JoystickID SDL_JoystickGetDeviceInstanceID(int i)
{
    if (i < 0 || i >= SDL_NumJoysticks()) return -1;
    return stub_index_is_pad2(i) ? 8 : 7;
}
SDL_Joystick *SDL_GameControllerGetJoystick(SDL_GameController *g)
{
    if (stub_is_pad2(g)) return stub_pad2_present ? (SDL_Joystick *) &stub_pad2_dummy : NULL;
    return stub_pad_present ? (SDL_Joystick *) &stub_pad_dummy : NULL;
}
SDL_JoystickID SDL_JoystickInstanceID(SDL_Joystick *j)
{
    if (stub_is_pad2(j)) return stub_pad2_present ? 8 : -1;
    return stub_pad_present ? 7 : -1;
}
Uint32 SDL_WasInit(Uint32 flags) { return stub_sdl_inited ? flags : 0; }
/* #63: SDL's controller-type verdict, the ONE input to the family
 * classification. The stub answers whatever the case set; the default is
 * UNKNOWN, which the shipping file must classify GENERIC. */
static SDL_GameControllerType stub_pad_type = SDL_CONTROLLER_TYPE_UNKNOWN;
SDL_GameControllerType SDL_GameControllerGetType(SDL_GameController *g) { (void) g; return stub_pad_type; }
/* The SL_PAD_VIRTUAL developer seam's four calls: link stubs, never reached
 * here (the harness sets no SL_PAD_VIRTUAL). */
int SDL_JoystickAttachVirtualEx(const SDL_VirtualJoystickDesc *d) { (void) d; return -1; }
SDL_Joystick *SDL_JoystickOpen(int i) { (void) i; return NULL; }
int SDL_JoystickSetVirtualAxis(SDL_Joystick *j, int a, Sint16 v) { (void) j; (void) a; (void) v; return -1; }
int SDL_JoystickSetVirtualButton(SDL_Joystick *j, int b, Uint8 v) { (void) j; (void) b; (void) v; return -1; }

/* --------------------------------------------------------------------------
 * the stub game - the three read-only windows sl_input.c has into it
 * ----------------------------------------------------------------------- */
static int stub_menu, stub_aim, stub_style, stub_upright;
/* v0.6.1: the aim lean refuses in the tank, where the same d-pad pair turns
 * the turret and no lean is consumed. A stub flag like the others; 0 - on
 * foot - is what every case that does not set it sees. */
static int stub_in_tank;
int sl_game_control_style(int p) { (void) p; return stub_style; }
int sl_game_menu_mode(void) { return stub_menu; }
int sl_game_aim_mode(int p) { (void) p; return stub_aim; }
int sl_game_in_tank(void) { return stub_in_tank; }
int sl_game_look_upright(void) { return stub_upright; }
int sl_live_input_active(void) { return 1; }
/* The two front-end questions the pointer path asks. Separate flags because
 * they are separate questions in production too: the boot chain answers yes to
 * the second and no to the first. */
static int stub_ptrmenu, stub_clickadv;
int sl_game_pointer_menu_active(void) { return stub_ptrmenu; }
int sl_game_click_advance_active(void) { return stub_clickadv; }
/* The third (the widescreen cursor repair): "is the pointer over the menu's
 * image" - the safe rect - which a click into a CURSOR menu is gated on. 1
 * by default, the 4:3 state, where every pixel of the window is the image. */
static int stub_ptrover = 1;
int sl_game_pointer_over_menu(void) { return stub_ptrover; }
void sl_run_mark(unsigned n) { (void) n; }
unsigned sl_record_index(void) { return 0; }
/* Link stubs the shipping file grew after fbcc3a48 (the F8 live mark and the
 * two sidecar replay predicates); without them this harness did not link at
 * all against the file it tests. No replay is ever active here, which is the
 * point: every case drives the LIVE publish path. */
void sl_mark_request(void) { }
int  sl_move_replay_active(void) { return 0; }
int  sl_act_replay_active(void) { return 0; }
/* The watch's pointer consumer (#40, src/native/sl_watch_pointer.c): the left
 * button's edges while the watch is up. Link stubs only; no watch is up here. */
int  sl_watch_pointer_click(void) { return 0; }
void sl_watch_pointer_release(void) { }
/* #45: the SL_POINTER_PROBE developer witness stamps its lines with the VI
 * counter, and Escape inside a SIGHTLINE sub-menu steps back one level
 * (src/native/sl_game_query.c). Link stubs: no frames run and no sub-menu is
 * open here, so Escape keeps its watch-close meaning. */
unsigned sl_frames_completed(void) { return 0; }
int  sl_game_watch_child_open(void) { return 0; }
void sl_game_watch_child_back(void) { }
/* The settings store (#41, src/platform/sl_settings.c) is linked REAL since
 * #46 - the binding registry reads its "bind." lines and the pad BUTTON MODE
 * through it - and stays INACTIVE (no init), so gets answer the defaults and
 * sets change memory only: nothing is written by this harness. */

static int ch_on, ch_walk, ch_strafe, ch_turn, ch_pitch;
void sl_move_channels_set(int a, int w, int s, int t, int p)
{ ch_on = a; ch_walk = w; ch_strafe = s; ch_turn = t; ch_pitch = p; }

/* The LINEAR mouse look channel: the stub records each call so the shipping
 * sl_input.c resolves and the cases can read what it published - the INVERT
 * MOUSE Y, MOUSE SENSITIVITY / SCOPED SENSITIVITY and controller cases assert
 * ml_on / ml_yaw / ml_pitch directly. History: when this stub was added, the
 * main run carried the 14 B-096 failures, and asserting here was deferred
 * because it would have been a re-baseline. B-096 was resolved 2026-12-03
 * (docs/backlog.md). */
static int ml_on; static float ml_yaw, ml_pitch;
void sl_mouse_look_set(int a, float y, float p)
{ ml_on = a; ml_yaw = y; ml_pitch = p; }

/* THE ACTION CHANNELS (#38, src/native/sl_action_channels.c) and the two game
 * queries the action layer adds. Captured, not modelled: the harness records
 * what sl_input.c published this poll - the level mask and the per-action
 * edge counts - and the "is adjustable scoped aiming active" answer is a stub
 * flag like the others. The witness string is a diagnostic and returns
 * nothing here. Bit order = enum sl_action (sl_action.h). */
static int stub_scoped;
int sl_game_scoped_zoom_active(int p) { (void) p; return stub_scoped; }
int sl_game_action_witness(char *out, int n) { if (out && n > 0) out[0] = '\0'; return 0; }
static int      act_on;
static unsigned act_held;
static int      act_pulse[16];
void sl_action_channels_set(int active, unsigned held)
{ act_on = active; act_held = held; }
void sl_action_channels_pulse(int action, int count)
{ if (action >= 0 && action < 16) act_pulse[action] += count; }
#define ACT_INTERACT 0
#define ACT_RELOAD   1
#define ACT_CROUCH   2
#define ACT_WPREV    3
#define ACT_WNEXT    4
#define ACT_ZOOMIN   5
#define ACT_ZOOMOUT  6
#define ACT_SPRINT   7
/* #46: the six actions that used to be hard-wired scancodes / buttons. */
#define ACT_MOVE_F   8
#define ACT_MOVE_B   9
#define ACT_STRAFE_L 10
#define ACT_STRAFE_R 11
#define ACT_FIRE     12
#define ACT_AIM      13
/* #47: the texture-set cycle. It has NO action channel on purpose (the
 * setting is the renderer's, not the game's) - sl_input.c calls the native
 * consumer directly, so the harness captures THAT instead of a pulse. */
#define ACT_TEXCYCLE 14
static int tex_cycles;          /* #68: presentation cycles (the action F5 carries) */
void sl_presentation_cycle(void) { tex_cycles++; }
static void act_clear(void) { memset(act_pulse, 0, sizeof act_pulse); }

/* --------------------------------------------------------------------------
 * harness
 * ----------------------------------------------------------------------- */
#define SL_BTN_A     0x8000
#define SL_BTN_B     0x4000
#define SL_BTN_Z     0x2000
#define SL_BTN_START 0x1000
#define SL_BTN_DUP    0x0800
#define SL_BTN_DDOWN  0x0400
#define SL_BTN_DLEFT  0x0200
#define SL_BTN_DRIGHT 0x0100
#define SL_BTN_R      0x0010
/* The C pair, asserted NEGATIVELY by the aim-lean section: the keyboard must
 * raise no C button, which is the property that keeps the set of code paths a
 * keyboard can reach from growing. */
#define SL_BTN_CLEFT  0x0002
#define SL_BTN_CRIGHT 0x0001

/* The scratch config the #46 persistence section names through SL_CONFIG;
 * the store is a once-only singleton, so it stays active from then on and
 * the file is removed again at the end. Never the player's config. */
static char g_scratch_ini[512];

static int fails, checks;

static unsigned short out_b;
static signed char    out_x, out_y;

static void poll(void)
{
    sl_input_live_poll();
    sl_input_live_get(&out_b, &out_x, &out_y);
}

static void reset(void)
{
    memset(stub_keys, 0, sizeof stub_keys);
    stub_dx = stub_dy = 0;
    stub_buttons = 0;
}

static void ck(int cond, const char *what, const char *detail)
{
    checks++;
    if (!cond) {
        fails++;
        printf("  FAIL  %-46s %s\n", what, detail);
    } else {
        printf("  ok    %-46s %s\n", what, detail);
    }
}

static char buf[256];
static const char *st(void)
{
    snprintf(buf, sizeof buf,
             "button=%04x stick=(%d,%d) ch=%d walk=%d strafe=%d turn=%d pitch=%d",
             out_b, out_x, out_y, ch_on, ch_walk, ch_strafe, ch_turn, ch_pitch);
    return buf;
}

/* THE HOST'S PHYSICAL-TO-SDL MOUSE CONVENTION, mirrored from sl_input.c's own
 * per-host defaults (g_dx_sign / g_dy_sign, sl_input.c:510-515): +1/+1 under
 * _WIN32 (stock SDL2's nominal +dx right, +dy down), -1/-1 elsewhere. Each arm
 * carries its own host's evidence - docs/decisions/native-input-signs.md,
 * "The physical-to-SDL sign is a PROPERTY OF THE HOST" (B-071). Until B-071
 * the harness asserted -1/-1 unconditionally, which never held on Windows.
 * PHYS_DX / PHYS_DY give the SDL delta a PHYSICAL motion produces here. */
#ifdef _WIN32
#define HOST_DX_SIGN 1
#define HOST_DY_SIGN 1
#else
#define HOST_DX_SIGN (-1)
#define HOST_DY_SIGN (-1)
#endif
#define PHYS_DX(p) ((p) * HOST_DX_SIGN)
#define PHYS_DY(p) ((p) * HOST_DY_SIGN)
static int sgn(int v) { return (v > 0) - (v < 0); }

/* The game's menu modes as sl_input.c names them (sl_input.c:290-292); the
 * harness's stub_menu feeds sl_game_menu_mode(). */
#define H_MENU_NONE  0
#define H_MENU_WATCH 1
#define H_MENU_FRONT 2

/* One poll with a single key held, in the given game context. */
static void press(int scancode, int menu, int aim)
{
    reset();
    stub_menu = menu; stub_aim = aim;
    stub_keys[scancode] = 1;
    poll();
}

/* One poll with a mouse delta, in the given game context. */
static void motion(int dx, int dy, int menu, int aim)
{
    reset();
    stub_menu = menu; stub_aim = aim;
    stub_dx = dx; stub_dy = dy;
    poll();
}

/* INVERT MOUSE Y precedence (#46 playtest, 2026-09-18): SL_MOUSE_INVERT
 * against the settings store, at read_env's first poll. Two cases, each its
 * OWN PROCESS (INPUTTEST_CASE=mouse-invert-store / mouse-invert-nostore, run
 * by inputtest.ps1 / inputtest.sh before the main run): the store is a
 * once-only singleton and read_env runs once, so neither can share the run
 * in main below. Measured in the game first: with the variable left in the
 * shell, a config holding 0 loaded, the first poll read minv=1, the watch's
 * OFF wrote nothing (the store already held 0) and the next launch was ON
 * again. The contract asserted:
 *   store ACTIVE   (a player session) - the config's seed stands, the env is
 *                  ignored, and the setter still writes the store on change;
 *   store INACTIVE (replay, headless, this harness) - the env seeds the
 *                  state as it always did, an explicit set still wins. */
static int case_mouse_invert(int store_active)
{
    static char env_cfg[600];
    char path[512];
    const char *tmpdir = getenv("TEMP");
    FILE *f;
    char text[2048]; size_t n = 0;

    if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
    snprintf(path, sizeof path, "%s\\sl_inputtest_minv.ini", tmpdir);
    remove(path);
    snprintf(env_cfg, sizeof env_cfg, "SL_CONFIG=%s", path);
    putenv(env_cfg);
    putenv("SL_MOUSE_INVERT=1");

    printf("\n== INVERT MOUSE Y: SL_MOUSE_INVERT=1 with the store %s ==\n",
           store_active ? "ACTIVE (a player session)" : "INACTIVE (replay / harness)");
    if (store_active) {
        f = fopen(path, "w");
        if (f) { fputs("version=1\nmouse_invert_y=0\n", f); fclose(f); }
        sl_settings_init();
        ck(sl_settings_active() && sl_settings_get(SL_SET_MOUSE_INVERT_Y) == 0,
           "the store loaded mouse_invert_y=0", path);
    }
    /* what sl_settings_start does before the first poll, in both cases */
    sl_mouse_invert_y_seed(sl_settings_get(SL_SET_MOUSE_INVERT_Y));
    ck(sl_mouse_invert_y_get() == 0, "seeded 0 before the first poll", "");

    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;
    sl_input_live_focus(1);
    sl_input_live_click(SDL_BUTTON_LEFT, 1);
    stub_menu = 0; stub_aim = 0; stub_style = 0;
    poll();                                   /* read_env runs here, once */

    if (store_active) {
        ck(sl_mouse_invert_y_get() == 0,
           "first poll: the env does NOT displace the config (state stays 0)", "");
        sl_mouse_invert_y_set(1);
        f = fopen(path, "r"); n = 0;
        if (f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); }
        text[n] = '\0';
        ck(sl_mouse_invert_y_get() == 1 && strstr(text, "mouse_invert_y=1\n") != NULL,
           "the menus' ON -> state 1 AND the file says 1", "");
        sl_mouse_invert_y_set(0);
        f = fopen(path, "r"); n = 0;
        if (f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); }
        text[n] = '\0';
        ck(sl_mouse_invert_y_get() == 0 && strstr(text, "mouse_invert_y=0\n") != NULL,
           "the menus' OFF -> state 0 AND the file says 0 (store and state agree)", "");
        for (n = 0; n < 4; n++) poll();
        ck(sl_mouse_invert_y_get() == 0, "later polls never re-apply the env", "");
        /* The CONSUMER, at the one sign point: physical mouse UP (SDL dy < 0)
         * on the linear look channel is + (UP) with the state 0 and - (DOWN)
         * with it 1 - the same poll path the game's bondview2.c consumer
         * reads without inverting (#39). Relative to each other and to the
         * state, on this file's own Windows dy_sign default. */
        motion(0, -40, 0, 0);
        ck(ml_on && ml_pitch > 0.0f, "state 0: physical UP -> linear pitch + (UP)", "");
        sl_mouse_invert_y_set(1);
        motion(0, -40, 0, 0);
        ck(ml_on && ml_pitch < 0.0f, "state 1: physical UP -> linear pitch - (DOWN)", "");
        sl_mouse_invert_y_set(0);
        motion(0, -40, 0, 0);
        ck(ml_on && ml_pitch > 0.0f, "state 0 again: physical UP -> + (one sign point, no stacking)", "");
    } else {
        ck(!sl_settings_active(), "the store is inactive", "");
        ck(sl_mouse_invert_y_get() == 1,
           "first poll: the env seeds the state (no config governs)", "");
        sl_mouse_invert_y_set(0);
        ck(sl_mouse_invert_y_get() == 0, "an explicit set still wins over the env", "");
        f = fopen(path, "r");
        if (f) fclose(f);
        ck(f == NULL, "an inactive store writes no file", path);
    }
    remove(path);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
}

/* MOUSE SENSITIVITY / SCOPED SENSITIVITY (#50): the two percents at the one
 * gameplay mouse-look seam, asserted on the linear channel sl_mouse_look_set
 * receives (degrees) and, where the number matters, the +/-70 fallback
 * channel. Its OWN PROCESS (INPUTTEST_CASE=mouse-sens) for the reason the
 * invert cases give: the store is a once-only singleton. The identity
 * witness is the number the pre-#50 binary produced for the same injected
 * delta - dx 40 at SL_MOUSE_SENS 6 -> 6.000000 degrees (0.15 deg/count),
 * captured at cc3a418a before the seam existed - so "100 / 100 changes
 * nothing" is asserted against a measurement, not against this build. */
static int case_mouse_sens(void)
{
    static char env_cfg[600];
    char path[512];
    const char *tmpdir = getenv("TEMP");
    FILE *f;
    char text[2048]; size_t n = 0;
    int px0, py0, px1, py1, ww, wh; unsigned m;
    signed char pad_x_100, pad_y_100, pad_x_50, pad_y_50;

    if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
    snprintf(path, sizeof path, "%s\\sl_inputtest_msens.ini", tmpdir);
    remove(path);
    snprintf(env_cfg, sizeof env_cfg, "SL_CONFIG=%s", path);
    putenv(env_cfg);

    printf("\n== MOUSE SENSITIVITY / SCOPED SENSITIVITY (#50): the gameplay look seam ==\n");
    sl_settings_init();
    ck(sl_settings_active() && sl_mouse_sens_get(0) == 100 && sl_mouse_sens_get(1) == 100,
       "a missing config: 100 / 100", path);

    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;
    sl_input_live_focus(1);
    sl_input_live_click(SDL_BUTTON_LEFT, 1);
    stub_menu = 0; stub_aim = 0; stub_style = 0; stub_scoped = 0;
    poll(); poll();                           /* capture; the changed-grab frame discarded */

    /* DEFAULT IDENTITY, against the pre-#50 measurement. */
    motion(40, 0, 0, 0);
    ck(ml_on && ml_yaw == 6.0f && ml_pitch == 0.0f && ch_turn == 70,
       "100/100: dx 40 -> yaw 6.000000 deg, turn 70 (the cc3a418a number)", "");
    motion(0, -40, 0, 0);
    ck(ml_on && ml_pitch == 6.0f && ml_yaw == 0.0f && ch_pitch == -70,
       "100/100: physical up 40 -> pitch +6.000000 (one constant, both axes)", "");
    motion(1, 0, 0, 0);
    ck(ml_on && ml_yaw == 0.15f, "100/100: one count -> 0.15 deg", "");

    /* THE STEP API lands on the grid and clamps; the store follows. */
    sl_mouse_sens_step(0, -1);
    ck(sl_mouse_sens_get(0) == 90, "step -1 from 100 -> 90", "");
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 105);
    sl_mouse_sens_step(0, +1);
    ck(sl_mouse_sens_get(0) == 110, "step +1 from a hand-edited 105 -> 110 (the grid)", "");
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 10);
    sl_mouse_sens_step(0, -1);
    ck(sl_mouse_sens_get(0) == 10, "step -1 at 10 stays 10 (the floor; zero is never reachable)", "");
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 300);
    sl_mouse_sens_step(0, +1);
    ck(sl_mouse_sens_get(0) == 300, "step +1 at 300 stays 300 (the ceiling)", "");
    f = fopen(path, "r"); n = 0;
    if (f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); }
    text[n] = '\0';
    ck(strstr(text, "mouse_sensitivity=300\n") != NULL && strstr(text, "scoped_mouse_sensitivity=100\n") != NULL,
       "the step persisted through the store (the file says 300 / 100)", "");

    /* LOWER / HIGHER: proportional on both channels, both axes. */
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 50);
    motion(40, 0, 0, 0);
    ck(ml_on && ml_yaw == 3.0f, "50: dx 40 -> yaw 3.0 (half)", "");
    motion(0, -40, 0, 0);
    ck(ml_on && ml_pitch == 3.0f, "50: up 40 -> pitch +3.0 (half)", "");
    motion(13, -7, 0, 0);
    ck(ml_on && ml_yaw > 0.97499f && ml_yaw < 0.97501f && ml_pitch > 0.52499f && ml_pitch < 0.52501f
       && ch_turn == 34 && ch_pitch == -18,
       "50: diagonal (13,-7) -> 0.975 / 0.525 deg, fallback 34 / -18", "");
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 200);
    motion(40, 0, 0, 0);
    ck(ml_on && ml_yaw == 12.0f, "200: dx 40 -> yaw 12.0 (double)", "");
    motion(0, 40, 0, 0);
    ck(ml_on && ml_pitch == -12.0f, "200: down 40 -> pitch -12.0 (double)", "");
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 100);
    motion(40, 0, 0, 0);
    ck(ml_on && ml_yaw == 6.0f, "back to 100: 6.0 again", "");

    /* SCOPED: the second percent applies under the game's adjustable-scope
     * predicate only. Plain aim mode without such a scope is NOT scoped. */
    sl_settings_set(SL_SET_SCOPED_MOUSE_SENSITIVITY, 50);
    motion(40, 0, 0, 0);
    ck(ml_on && ml_yaw == 6.0f, "scoped 50, play: dx 40 -> 6.0 (normal look unchanged)", "");
    motion(40, 0, 0, 1);                      /* aim held, no adjustable scope */
    ck(ml_on && ml_yaw == 6.0f, "scoped 50, plain AIM (no scope): 6.0 - aiming is not scoped", "");
    stub_scoped = 1;
    motion(40, 0, 0, 1);
    ck(ml_on && ml_yaw == 3.0f, "scoped 50, in the scope: dx 40 -> 3.0", "");
    motion(0, -40, 0, 1);
    ck(ml_on && ml_pitch == 3.0f, "scoped 50, in the scope: up 40 -> pitch +3.0", "");
    stub_scoped = 0;
    motion(40, 0, 0, 0);
    ck(ml_on && ml_yaw == 6.0f, "out of the scope: 6.0 again", "");
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 200);
    motion(40, 0, 0, 0);
    stub_scoped = 1;
    { float play = ml_yaw; motion(40, 0, 0, 1);
      ck(play == 12.0f && ml_yaw == 6.0f, "base 200 / scoped 50: play 12.0, scope 6.0 (the base scales both)", ""); }
    stub_scoped = 0;
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 100);
    sl_settings_set(SL_SET_SCOPED_MOUSE_SENSITIVITY, 100);

    /* THE WHEEL keeps its context from the same predicate. */
    act_clear(); stub_scoped = 1; sl_input_live_wheel(1); motion(0, 0, 0, 1);
    ck(act_pulse[ACT_ZOOMIN] == 1 && act_pulse[ACT_WPREV] == 0, "wheel up in the scope -> ZOOM IN (unchanged)", "");
    act_clear(); stub_scoped = 0; sl_input_live_wheel(1); motion(0, 0, 0, 0);
    ck(act_pulse[ACT_WPREV] == 1 && act_pulse[ACT_ZOOMIN] == 0, "wheel up in play -> WEAPON PREVIOUS (unchanged)", "");
    act_clear();

    /* INVERT MOUSE Y composes independently: the sign is its, the gain ours. */
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 50);
    sl_mouse_invert_y_set(1);
    motion(0, -40, 0, 0);
    ck(ml_on && ml_pitch == -3.0f, "invert ON at 50: up 40 -> pitch -3.0 (sign flipped, half gain)", "");
    motion(40, 0, 0, 0);
    ck(ml_on && ml_yaw == 3.0f, "invert ON at 50: yaw untouched by the invert, half gain", "");
    sl_mouse_invert_y_set(0);
    motion(0, -40, 0, 0);
    ck(ml_on && ml_pitch == 3.0f, "invert OFF at 50: +3.0 again", "");
    f = fopen(path, "r"); n = 0;
    if (f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); }
    text[n] = '\0';
    ck(strstr(text, "mouse_invert_y=0\n") != NULL && strstr(text, "mouse_sensitivity=50\n") != NULL,
       "the file holds invert 0 beside sensitivity 50", "");

    /* THE WATCH POINTER (#40) does not read the gain: captured, the deltas are
     * the pointer, one window pixel per count at every percent. */
    stub_menu = 1; poll(); poll();
    sl_input_pointer_get(&px0, &py0, &ww, &wh, &m);
    stub_dx = 20; stub_dy = 10; poll();
    sl_input_pointer_get(&px1, &py1, &ww, &wh, &m);
    ck(px1 - px0 == 20 && py1 - py0 == 10 && !ml_on,
       "watch pointer at 50: (20,10) counts -> (20,10) pixels, no look published", "");
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 300);
    sl_settings_set(SL_SET_SCOPED_MOUSE_SENSITIVITY, 300);
    stub_scoped = 1;
    sl_input_pointer_get(&px0, &py0, &ww, &wh, &m);
    stub_dx = -20; stub_dy = -10; poll();
    sl_input_pointer_get(&px1, &py1, &ww, &wh, &m);
    ck(px1 - px0 == -20 && py1 - py0 == -10 && !ml_on,
       "watch pointer at 300/300: (-20,-10) counts -> (-20,-10) pixels", "");
    stub_scoped = 0; stub_menu = 0; poll();

    /* THE CONTROLLER STICKS never see either percent (they are the walk /
     * strafe channels since #63, and those carry no mouse gain). */
    stub_pad_present = 1;
    sl_input_live_device_change();
    memset(stub_padb, 0, sizeof stub_padb); memset(stub_pada, 0, sizeof stub_pada);
    reset(); stub_menu = 0; poll();
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 100);
    sl_settings_set(SL_SET_SCOPED_MOUSE_SENSITIVITY, 100);
    stub_pada[SDL_CONTROLLER_AXIS_LEFTX] = 20000; stub_pada[SDL_CONTROLLER_AXIS_LEFTY] = -24000; poll(); poll();
    pad_x_100 = ch_strafe; pad_y_100 = ch_walk;
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 50);
    sl_settings_set(SL_SET_SCOPED_MOUSE_SENSITIVITY, 50);
    poll(); poll();
    pad_x_50 = ch_strafe; pad_y_50 = ch_walk;
    ck(ch_on == 1 && pad_x_100 != 0 && pad_y_100 != 0 && pad_x_50 == pad_x_100 && pad_y_50 == pad_y_100 && !ml_on,
       "a pad stick deflection is the same walk / strafe channel at 100/100 and 50/50, no linear look", st());
    stub_pada[SDL_CONTROLLER_AXIS_LEFTX] = 0; stub_pada[SDL_CONTROLLER_AXIS_LEFTY] = 0; poll();
    stub_pad_present = 0;
    sl_input_live_device_change();
    reset(); poll();

    remove(path);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
}

/* THE MODERN PAD (#63): the synthetic pad through the one mapping that is
 * left, in its OWN PROCESS (INPUTTEST_CASE=modern-pad), store active on a
 * scratch config, for the reason the other cases give. What is asserted:
 *   - the family from SDL's controller type (Xbox / PlayStation / generic /
 *     none) and the labels the editors print for each - the token never
 *     moving;
 *   - the right stick as the continuous turn / pitch channels at 10 / 50 /
 *     100 percent, both axes, diagonal, a sweep round the gate; the C-BUTTON
 *     NEGATIVE CONTROL (no C bit on any deflection); the left stick as the
 *     continuous walk / strafe channels; aiming withholds walking;
 *   - the STICK LAYOUTS: each of the four routes the right axes to the right
 *     channels, SL_LOOK_INVERT-free here and the game's own Look Up/Down
 *     untouched (it is applied game-side, whichever stick carries pitch);
 *   - the BUTTON LAYOUTS: the DEFAULT preset IS the compiled table; each
 *     preset seeds the registry's PAD rows exactly (the layout_source table
 *     against the live table, and one behavioural probe per preset); editing
 *     a pad slot flips the row to CUSTOM; choosing the preset again re-seeds;
 *     RESET DEFAULTS reads DEFAULT; a recorded preset the lines contradict
 *     reads CUSTOM at load;
 *   - the LABEL RESOLVER: every action a control is bound to, from the live
 *     table, for both families' names;
 *   - the menu mapping; persistence (the file holds the two layout keys and
 *     none of the retired ones); no pad; the visual snapshot.
 * The raw values: pad_axis() takes the 5000-unit deadzone off and rescales,
 * so 10 / 50 / 100 percent of the remaining 27767 are raw 7777 / 18884 /
 * 32767 and land on channel 7 / 35 / 70. */
#define SL_BTN_CMASK  0x000F
#define SL_BTN_CDOWN  0x0004
#define SL_BTN_CRIGHT 0x0001
static void pad_axes(int lx, int ly, int rx, int ry)
{
    stub_pada[SDL_CONTROLLER_AXIS_LEFTX]  = (Sint16) lx;
    stub_pada[SDL_CONTROLLER_AXIS_LEFTY]  = (Sint16) ly;
    stub_pada[SDL_CONTROLLER_AXIS_RIGHTX] = (Sint16) rx;
    stub_pada[SDL_CONTROLLER_AXIS_RIGHTY] = (Sint16) ry;
}
static void pad_attach(SDL_GameControllerType type)
{
    stub_pad_present = 0; sl_input_live_device_change(); reset(); poll();
    stub_pad_type = type;
    stub_pad_present = 1; sl_input_live_device_change();
    memset(stub_padb, 0, sizeof stub_padb); memset(stub_pada, 0, sizeof stub_pada);
    reset(); poll(); act_clear();
}
/* Does the live PAD table equal a preset's rows, slot for slot? */
static int table_is_layout(int layout)
{
    int a, s;
    for (a = 0; a < SL_ACT_COUNT; a++)
        for (s = 0; s < SL_BIND_SLOTS; s++)
            if (!sl_bindings_source_equal(sl_bindings_get(a, 1, s), sl_bindings_layout_source(layout, a, s)))
                return 0;
    return 1;
}
/* One button held for a poll: which actions came up held? */
static unsigned held_after_button(SDL_GameControllerButton b)
{
    unsigned h;
    act_clear(); stub_padb[b] = 1; poll(); h = act_held;
    stub_padb[b] = 0; poll(); act_clear();
    return h;
}
static unsigned held_after_trigger(SDL_GameControllerAxis a)
{
    unsigned h;
    act_clear(); stub_pada[a] = 20000; poll(); h = act_held;
    stub_pada[a] = 0; poll(); act_clear();
    return h;
}
static int case_modern_pad(void)
{
    static char env_cfg[600];
    char path[512], t[32], l[32];
    const char *tmpdir = getenv("TEMP");
    FILE *f;
    char text[4096]; size_t n = 0;
    sl_bind_source s;
    sl_pad_visual v;
    int i, monotonic, acts[4], from;

    if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
    snprintf(path, sizeof path, "%s\\sl_inputtest_modern.ini", tmpdir);
    remove(path);
    snprintf(env_cfg, sizeof env_cfg, "SL_CONFIG=%s", path);
    putenv(env_cfg);

    printf("\n== THE MODERN PAD (#63): sticks, layouts, presets, labels on the synthetic pad ==\n");
    sl_settings_init();
    sl_bindings_reload();
    ck(sl_settings_active() && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT
       && sl_settings_get(SL_SET_PAD_STICK_LAYOUT) == SL_STICK_LAYOUT_DEFAULT,
       "a missing config: BUTTON LAYOUT DEFAULT, STICK LAYOUT DEFAULT", path);
    ck(table_is_layout(SL_BUTTON_LAYOUT_DEFAULT), "the compiled pad table IS the DEFAULT preset", "");

    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;
    sl_input_live_focus(1);
    stub_menu = 0; stub_aim = 0; stub_style = 0; stub_scoped = 0;
    poll();

    /* ---- family ---------------------------------------------------- */
    ck(sl_input_pad_family() == SL_PAD_FAMILY_NONE && !sl_input_pad_visual(&v),
       "no pad: family NONE, no visual", sl_input_pad_family_name(sl_input_pad_family()));
    pad_attach(SDL_CONTROLLER_TYPE_XBOXONE);
    ck(sl_input_pad_family() == SL_PAD_FAMILY_XBOX, "SDL type XBOXONE -> family XBOX", "");
    pad_attach(SDL_CONTROLLER_TYPE_XBOX360);
    ck(sl_input_pad_family() == SL_PAD_FAMILY_XBOX, "SDL type XBOX360 -> family XBOX", "");
    pad_attach(SDL_CONTROLLER_TYPE_PS5);
    ck(sl_input_pad_family() == SL_PAD_FAMILY_PLAYSTATION, "SDL type PS5 -> family PLAYSTATION", "");
    pad_attach(SDL_CONTROLLER_TYPE_PS4);
    ck(sl_input_pad_family() == SL_PAD_FAMILY_PLAYSTATION, "SDL type PS4 -> family PLAYSTATION", "");
    pad_attach(SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO);
    ck(sl_input_pad_family() == SL_PAD_FAMILY_GENERIC, "SDL type SWITCH PRO -> family GENERIC", "");
    pad_attach(SDL_CONTROLLER_TYPE_UNKNOWN);
    ck(sl_input_pad_family() == SL_PAD_FAMILY_GENERIC, "SDL type UNKNOWN -> family GENERIC", "");

    /* ---- labels: token fixed, display by family ---------------------- */
    sl_bindings_source_parse("pad:A", &s);
    ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_XBOX, l, 32), "A")
       && !strcmp(sl_bindings_source_token(&s, t, 32), "pad:A"),
       "pad:A labels A for XBOX, token pad:A", l);
    ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_PLAYSTATION, l, 32), "CROSS")
       && !strcmp(sl_bindings_source_token(&s, t, 32), "pad:A"),
       "pad:A labels CROSS for PLAYSTATION, token pad:A", l);
    ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_GENERIC, l, 32), "PAD A")
       && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_NONE, l, 32), "PAD A"),
       "pad:A labels PAD A for GENERIC and NONE", l);
    sl_bindings_source_parse("pad:RT", &s);
    ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_XBOX, l, 32), "RT")
       && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_PLAYSTATION, t, 32), "R2"),
       "pad:RT labels RT / R2", l);
    sl_bindings_source_parse("pad:LS", &s);
    ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_XBOX, l, 32), "LS")
       && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_PLAYSTATION, t, 32), "L3"),
       "pad:LS labels LS / L3", l);
    sl_bindings_source_parse("pad:Y", &s);
    ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_PLAYSTATION, l, 32), "TRIANGLE")
       && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_XBOX, t, 32), "Y"),
       "pad:Y labels TRIANGLE / Y", l);
    sl_bindings_source_parse("key:F", &s);
    ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_PLAYSTATION, l, 32), "F"),
       "a keyboard source ignores the family", l);
    pad_attach(SDL_CONTROLLER_TYPE_PS5);
    sl_bindings_source_parse("pad:B", &s);
    ck(!strcmp(sl_bindings_source_name(&s, l, 32), "CIRCLE"),
       "sl_bindings_source_name follows the ATTACHED family (PS5 -> CIRCLE)", l);
    pad_attach(SDL_CONTROLLER_TYPE_XBOXONE);
    ck(!strcmp(sl_bindings_source_name(&s, l, 32), "B"),
       "... and XBOX -> B, the same token", l);

    /* ---- the right stick: continuous look, never a C bit --------------- */
    pad_axes(0, 0, 7777, 0); poll();
    ck(ch_on == 1 && ch_turn == 7 && ch_pitch == 0 && ch_walk == 0 && ch_strafe == 0
       && out_x == 0 && out_y == 0 && (out_b & SL_BTN_CMASK) == 0 && !ml_on,
       "right X 10% -> turn 7, N64 stick neutral, no C bit, no mouse look", st());
    pad_axes(0, 0, 18884, 0); poll();
    ck(ch_on == 1 && ch_turn == 35 && (out_b & SL_BTN_CMASK) == 0, "right X 50% -> turn 35", st());
    pad_axes(0, 0, 32767, 0); poll();
    ck(ch_on == 1 && ch_turn == 70 && (out_b & SL_BTN_CMASK) == 0,
       "right X 100% -> turn 70 (the full native channel)", st());
    pad_axes(0, 0, -32767, 0); poll();
    ck(ch_turn == -70 && (out_b & SL_BTN_CMASK) == 0, "right X full left -> turn -70", st());
    pad_axes(0, 0, 0, -7777); poll();
    ck(ch_on == 1 && ch_pitch == -7 && ch_turn == 0 && (out_b & SL_BTN_CMASK) == 0,
       "right Y 10% up -> pitch -7 (channel + = down), no C bit", st());
    pad_axes(0, 0, 0, -18884); poll();
    ck(ch_pitch == -35, "right Y 50% up -> pitch -35", st());
    pad_axes(0, 0, 0, -32767); poll();
    ck(ch_pitch == -70 && (out_b & SL_BTN_CMASK) == 0, "right Y 100% up -> pitch -70", st());
    pad_axes(0, 0, 0, 32767); poll();
    ck(ch_pitch == 70 && (out_b & SL_BTN_CMASK) == 0, "right Y 100% down -> pitch +70", st());
    pad_axes(0, 0, 18884, -18884); poll();
    ck(ch_turn == 35 && ch_pitch == -35 && (out_b & SL_BTN_CMASK) == 0,
       "diagonal 50/50 -> turn 35 AND pitch -35 together", st());
    /* A sweep round the gate: twelve points on the full circle, every one
     * a smooth vector - turn follows cos, pitch follows -sin, no C bit. */
    monotonic = 1;
    {
        /* cos / sin of 0, 30, ... 330 degrees, in raw units (up = -y). */
        static const int cs[12][2] = {
            { 32767, 0 }, { 28377, -16383 }, { 16383, -28377 }, { 0, -32767 },
            { -16383, -28377 }, { -28377, -16383 }, { -32767, 0 },
            { -28377, 16383 }, { -16383, 28377 }, { 0, 32767 },
            { 16383, 28377 }, { 28377, 16383 }
        };
        int prev_turn = 0;
        for (i = 0; i < 12; i++) {
            pad_axes(0, 0, cs[i][0], cs[i][1]); poll();
            if ((out_b & SL_BTN_CMASK) != 0 || ch_on != 1) monotonic = 0;
            if (cs[i][0] > 6000 && ch_turn <= 0) monotonic = 0;
            if (cs[i][0] < -6000 && ch_turn >= 0) monotonic = 0;
            if (cs[i][1] < -6000 && ch_pitch >= 0) monotonic = 0;
            if (cs[i][1] > 6000 && ch_pitch <= 0) monotonic = 0;
            /* a 30-degree step moves turn by at most 35 (cos 60 -> cos 90) */
            if (i > 0 && (ch_turn - prev_turn > 40 || ch_turn - prev_turn < -40)) monotonic = 0;
            prev_turn = ch_turn;
        }
    }
    ck(monotonic, "twelve points round the gate - a smooth vector, never a C bit", st());
    pad_axes(0, 0, 0, 0); poll();
    ck(ch_turn == 0 && ch_pitch == 0, "right stick released -> 0 / 0", st());
    /* Aim mode: look stays live, walking withheld - the mouse's contract. */
    stub_aim = 1;
    pad_axes(32767, 0, 18884, 0); poll();
    ck(ch_on == 1 && ch_turn == 35 && ch_strafe == 0 && ch_walk == 0 && out_x == 0,
       "aiming: right stick turns (35), left stick withheld, N64 stick neutral", st());
    stub_aim = 0;
    pad_axes(0, 0, 0, 0); poll();

    /* ---- the left stick --------------------------------------------- */
    pad_axes(32767, 0, 0, 0); poll();
    ck(ch_on == 1 && ch_strafe == 70 && ch_walk == 0 && out_x == 0 && out_y == 0,
       "left X full -> strafe 70, N64 stick neutral", st());
    pad_axes(18884, 0, 0, 0); poll();
    ck(ch_strafe == 35, "left X 50% -> strafe 35 (proportional, never a W/A/S/D step)", st());
    pad_axes(0, -32767, 0, 0); poll();
    ck(ch_walk == 70 && ch_strafe == 0, "left Y full up -> walk 70", st());
    pad_axes(0, 7777, 0, 0); poll();
    ck(ch_walk == -7, "left Y 10% down -> walk -7", st());
    pad_axes(-18884, -18884, 0, 0); poll();
    ck(ch_walk == 35 && ch_strafe == -35, "left diagonal -> walk 35, strafe -35", st());
    pad_axes(0, 0, 0, 0); poll();

    /* ---- THE STICK LAYOUTS: one probe per axis per layout --------------- */
    printf("\n== STICK LAYOUTS (#63): which stick carries which channel pair ==\n");
    /* The probe: left X 50% right, left Y 100% up, right X 10% right, right Y
     * 100% down - four distinct magnitudes, so every channel names its axis. */
#define PROBE() do { pad_axes(18884, -32767, 7777, 32767); poll(); } while (0)
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT);
    PROBE();
    ck(ch_walk == 70 && ch_strafe == 35 && ch_turn == 7 && ch_pitch == 70,
       "DEFAULT: left = walk 70 / strafe 35, right = turn 7 / pitch +70", st());
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_SOUTHPAW);
    PROBE();
    ck(ch_walk == -70 && ch_strafe == 7 && ch_turn == 35 && ch_pitch == -70,
       "SOUTHPAW: right = walk -70 / strafe 7, left = turn 35 / pitch -70 (up)", st());
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_LEGACY);
    PROBE();
    ck(ch_walk == 70 && ch_turn == 35 && ch_pitch == 70 && ch_strafe == 7,
       "LEGACY: left = walk 70 / turn 35, right = pitch +70 / strafe 7", st());
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_LEGACY_SOUTHPAW);
    PROBE();
    ck(ch_walk == -70 && ch_turn == 7 && ch_pitch == -70 && ch_strafe == 35,
       "LEGACY SOUTHPAW: right = walk -70 / turn 7, left = pitch -70 / strafe 35", st());
    ck((out_b & SL_BTN_CMASK) == 0 && out_x == 0 && out_y == 0 && !ml_on,
       "under every layout: no C bit, the N64 stick neutral, no mouse look", st());
    /* A layout change is live on the next poll, no re-attach, and it is in
     * the file. */
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT);
    PROBE();
    ck(ch_walk == 70 && ch_turn == 7, "back to DEFAULT on the next poll", st());
    /* Aiming under SOUTHPAW: the look pair (now the left stick) stays live,
     * the move pair (the right stick) is withheld. */
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_SOUTHPAW);
    stub_aim = 1; PROBE();
    ck(ch_turn == 35 && ch_pitch == -70 && ch_walk == 0 && ch_strafe == 0,
       "SOUTHPAW aiming: the left stick still looks, the right stick is withheld", st());
    stub_aim = 0;
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT);
    pad_axes(0, 0, 0, 0); poll();
    /* Menus: the LEFT stick is the menu stick under every layout. */
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_SOUTHPAW);
    stub_menu = 2; poll();
    pad_axes(0, -32767, 0, 0); poll();
    ck(out_y == 80 && ch_on == 0, "SOUTHPAW menu: the LEFT stick still navigates (+80)", st());
    pad_axes(0, 0, 0, 32767); poll();
    ck(out_y == 0, "... and the right stick does not", st());
    pad_axes(0, 0, 0, 0); poll(); stub_menu = 0; poll();
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT);
#undef PROBE

    /* ---- the buttons through the DEFAULT preset ------------------------ */
    printf("\n== BUTTON LAYOUTS (#63): the DEFAULT preset on the buttons ==\n");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_A) == (1u << ACT_INTERACT), "DEFAULT: A -> INTERACT", "");
    act_clear(); stub_padb[SDL_CONTROLLER_BUTTON_A] = 1; poll();
    ck((out_b & (SL_BTN_A | SL_BTN_B)) == 0, "... and no N64 A / B in play", st());
    stub_padb[SDL_CONTROLLER_BUTTON_A] = 0; poll(); act_clear();
    ck(held_after_button(SDL_CONTROLLER_BUTTON_X) == (1u << ACT_RELOAD), "DEFAULT: X -> RELOAD", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_B) == (1u << ACT_CROUCH), "DEFAULT: B -> CROUCH", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_Y) == 0u, "DEFAULT: Y unbound (the page says UNBOUND; what it should do is an open design call, #64)", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) == (1u << ACT_FIRE), "DEFAULT: RB -> FIRE (2026-09-21: the bumpers mirror the triggers)", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == (1u << ACT_AIM), "DEFAULT: LB -> AIM", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_LEFTSTICK) == (1u << ACT_SPRINT), "DEFAULT: L3 -> SPRINT", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSTICK) == 0u, "DEFAULT: R3 unbound", "");
    /* THE D-PAD IN PLAY (round 6): four registry sources, no N64 d-pad bit. */
    ck(held_after_button(SDL_CONTROLLER_BUTTON_DPAD_UP) == (1u << ACT_ZOOMIN), "DEFAULT: d-pad up -> ZOOM IN", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_DPAD_DOWN) == (1u << ACT_ZOOMOUT), "DEFAULT: d-pad down -> ZOOM OUT", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_DPAD_LEFT) == (1u << ACT_WPREV), "DEFAULT: d-pad left -> PREVIOUS WEAPON", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) == (1u << ACT_WNEXT), "DEFAULT: d-pad right -> NEXT WEAPON", "");
    act_clear(); stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = 1; poll();
    ck((out_b & SL_BTN_DUP) == 0 && act_pulse[ACT_ZOOMIN] == 1 && (act_held & (1u << ACT_ZOOMIN)),
       "d-pad up in play: ZOOM IN edge + held, NO N64 D-UP (it would be C-up under Honey)", st());
    poll();
    ck(act_pulse[ACT_ZOOMIN] == 1 && (act_held & (1u << ACT_ZOOMIN)), "d-pad up held: still ONE edge, the level stays (a held zoom)", st());
    stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = 0; poll(); act_clear();
    stub_padb[SDL_CONTROLLER_BUTTON_DPAD_LEFT] = 1; poll();
    ck(sl_input_pad_visual(&v) && (v.held & (1u << SL_PART_DPAD_LEFT)) && (out_b & SL_BTN_DLEFT) == 0,
       "d-pad left held: the snapshot flags DPAD_LEFT (the page lights the d-pad), no N64 bit", st());
    stub_padb[SDL_CONTROLLER_BUTTON_DPAD_LEFT] = 0; poll(); act_clear();

    /* THE BUMPERS (design decision, 2026-09-21): RB and LB (R1 and L1) no
     * longer cycle the weapons; they mirror the triggers for aim and
     * shoot, and the d-pad handles weapons. So in every live preset a
     * bumper is a second FIRE / AIM, and FIRE and AIM are UNPAIRED actions
     * whose rows carry no context - the bumper therefore acts in every
     * context, scoped or not. The scope-aware MECHANISM is untouched and is
     * exercised further down against a hand binding. */
    printf("\n== THE BUMPERS (2026-09-21): they mirror the triggers - FIRE and AIM, in every context ==\n");
    stub_scoped = 0;
    act_clear(); stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = 1; poll();
    ck((act_held & (1u << ACT_FIRE)) && (out_b & SL_BTN_Z)
       && (act_held & (1u << ACT_WNEXT)) == 0 && (act_held & (1u << ACT_ZOOMIN)) == 0,
       "RB unscoped: FIRE (Z), no weapon cycle and no zoom", st());
    stub_scoped = 1; poll();
    ck((act_held & (1u << ACT_FIRE)) && (out_b & SL_BTN_Z) && (act_held & (1u << ACT_ZOOMIN)) == 0,
       "RB scoped: STILL FIRE - an unpaired action has no context", st());
    stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = 0; stub_scoped = 0; poll(); act_clear();
    stub_padb[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = 1; poll();
    ck((act_held & (1u << ACT_AIM)) && (out_b & SL_BTN_R)
       && (act_held & (1u << ACT_WPREV)) == 0 && (act_held & (1u << ACT_ZOOMOUT)) == 0,
       "LB unscoped: AIM (R), no weapon cycle and no zoom", st());
    stub_scoped = 1; poll();
    ck((act_held & (1u << ACT_AIM)) && (out_b & SL_BTN_R) && (act_held & (1u << ACT_ZOOMOUT)) == 0,
       "LB scoped: STILL AIM", st());
    stub_padb[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = 0; poll(); act_clear();
    /* The zoom is the d-pad's alone now, in the scope as on foot. */
    ck(held_after_button(SDL_CONTROLLER_BUTTON_DPAD_UP) == (1u << ACT_ZOOMIN)
       && held_after_button(SDL_CONTROLLER_BUTTON_DPAD_DOWN) == (1u << ACT_ZOOMOUT),
       "scoped: the zoom is the d-pad's - up ZOOM IN, down ZOOM OUT", "");
    act_clear(); stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = 1; poll();
    ck(act_pulse[ACT_ZOOMIN] == 1 && (act_held & (1u << ACT_ZOOMIN)), "scoped: d-pad up one edge + the held level (the held zoom is unchanged)", st());
    poll();
    ck(act_pulse[ACT_ZOOMIN] == 1 && (act_held & (1u << ACT_ZOOMIN)), "scoped: d-pad up HELD - still one edge, the level stays", st());
    stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = 0; poll(); act_clear();
    /* The d-pad's zoom rows are plain levels: up is ZOOM IN in either
     * context (the game's seam applies it only in the scope), right is NEXT
     * WEAPON in either. */
    ck(held_after_button(SDL_CONTROLLER_BUTTON_DPAD_UP) == (1u << ACT_ZOOMIN)
       && held_after_button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) == (1u << ACT_WNEXT),
       "scoped: d-pad up still ZOOM IN, d-pad right still NEXT WEAPON (not contextual)", "");
    /* The wheel is unchanged by the rule's generalisation. */
    act_clear(); sl_input_live_wheel(1); poll();
    ck(act_pulse[ACT_ZOOMIN] == 1 && act_pulse[ACT_WPREV] == 0, "wheel up scoped -> ZOOM IN (unchanged)", st());
    stub_scoped = 0; poll(); act_clear();
    sl_input_live_wheel(1); poll();
    ck(act_pulse[ACT_WPREV] == 1 && act_pulse[ACT_ZOOMIN] == 0, "wheel up unscoped -> PREVIOUS WEAPON (unchanged)", st());
    act_clear(); sl_input_live_wheel(-2); poll();
    ck(act_pulse[ACT_WNEXT] == 2 && act_pulse[ACT_ZOOMOUT] == 0, "wheel down x2 unscoped -> NEXT WEAPON x2 (unchanged)", st());
    act_clear();
    /* Number keys select their fixed class; they no longer pulse NEXT. */
    stub_scoped = 1; act_clear(); press(SDL_SCANCODE_2, 0, 0);
    ck(act_pulse[ACT_WNEXT] == 0,
       "key 2 scoped does not trigger legacy NEXT WEAPON", st());
    stub_scoped = 0; reset(); poll(); act_clear();
    /* THE SCOPE-AWARE MECHANISM IS UNCHANGED - no preset uses it on a
     * bumper any more, but the SOURCE flag still carries it, so a player
     * who binds the cycle and the zoom to one bumper by hand gets exactly
     * the round-6 behaviour. Built here as a CUSTOM binding, asserted, then
     * undone. */
    printf("\n== the scope-aware mechanism, on a HAND binding (the source flag is unchanged) ==\n");
    sl_bindings_source_parse("pad:RB", &s);
    sl_bindings_set(SL_ACT_WEAPON_NEXT, 1, 0, &s, &from);
    sl_bindings_set(SL_ACT_ZOOM_IN, 1, 0, &s, &from);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM
       && sl_bindings_source_ctx(sl_bindings_get(SL_ACT_WEAPON_NEXT, 1, 0), SL_ACT_WEAPON_NEXT) == SL_WHEEL_CTX_PLAY
       && sl_bindings_source_ctx(sl_bindings_get(SL_ACT_ZOOM_IN, 1, 0), SL_ACT_ZOOM_IN) == SL_WHEEL_CTX_SCOPED,
       "RB bound by hand to NEXT WEAPON and ZOOM IN: both rows coexist, one per context", "");
    stub_scoped = 0; act_clear(); stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = 1; poll();
    ck((act_held & (1u << ACT_WNEXT)) && act_pulse[ACT_WNEXT] == 1 && (act_held & (1u << ACT_ZOOMIN)) == 0,
       "the hand binding, unscoped: NEXT WEAPON edge, no ZOOM IN", st());
    act_clear();                      /* the press's own edge is counted; the stale rule is about what follows */
    stub_scoped = 1; poll();
    ck((act_held & (1u << ACT_ZOOMIN)) && act_pulse[ACT_WNEXT] == 0 && (act_held & (1u << ACT_WNEXT)) == 0,
       "the hand binding, scope raised with RB still down: ZOOM IN held, no stale cycle edge", st());
    stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = 0; stub_scoped = 0; poll(); act_clear();
    /* And the conflict policy is still the round-6 one: a third, contextless
     * use of RB steals BOTH rows. */
    sl_bindings_set(SL_ACT_RELOAD, 1, 1, &s, &from);
    ck(from >= 0 && sl_bindings_get(SL_ACT_WEAPON_NEXT, 1, 0)->kind == SL_SRC_NONE
       && sl_bindings_get(SL_ACT_ZOOM_IN, 1, 0)->kind == SL_SRC_NONE,
       "RB onto RELOAD (no context) steals it from NEXT WEAPON AND ZOOM IN", "");
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT);
    /* The live table's own contexts: a bumper on FIRE / AIM carries none,
     * and the d-pad's rows never did. */
    ck(sl_bindings_source_ctx(sl_bindings_get(SL_ACT_FIRE, 1, 1), SL_ACT_FIRE) == SL_CTX_NONE
       && sl_bindings_source_ctx(sl_bindings_get(SL_ACT_AIM, 1, 1), SL_ACT_AIM) == SL_CTX_NONE
       && sl_bindings_source_ctx(sl_bindings_get(SL_ACT_ZOOM_IN, 1, 0), SL_ACT_ZOOM_IN) == SL_CTX_NONE
       && sl_bindings_source_ctx(sl_bindings_get(SL_ACT_FIRE, 1, 0), SL_ACT_FIRE) == SL_CTX_NONE,
       "row contexts now: RB/FIRE none, LB/AIM none, d-pad up/ZOOM IN none, RT/FIRE none", "");
    ck(!strcmp(sl_bindings_pair_brief(SL_ACT_WEAPON_PREVIOUS, SL_ACT_WEAPON_NEXT), "WEAPONS")
       && !strcmp(sl_bindings_pair_brief(SL_ACT_ZOOM_OUT, SL_ACT_ZOOM_IN), "ZOOM")
       && sl_bindings_pair_brief(SL_ACT_ZOOM_IN, SL_ACT_WEAPON_NEXT) == NULL
       && sl_bindings_pair_brief(SL_ACT_FIRE, SL_ACT_AIM) == NULL,
       "pair briefs: WEAPONS, ZOOM, none across pairs or for unpaired actions", "");
    sl_bindings_source_parse("pad:DPAD_LEFT", &s);
    ck(!strcmp(sl_bindings_source_token(&s, t, 32), "pad:DPAD_LEFT")
       && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_XBOX, l, 32), "D-PAD LEFT")
       && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_PLAYSTATION, l, 32), "D-PAD LEFT")
       && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_NONE, l, 32), "PAD D-PAD LEFT"),
       "pad:DPAD_LEFT: token round-trips, D-PAD LEFT on both families, PAD D-PAD LEFT neutral", l);
    act_clear(); stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 20000; poll();
    ck((act_held & (1u << ACT_FIRE)) && (out_b & SL_BTN_Z), "DEFAULT: RT -> FIRE -> Z", st());
    stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 7000; poll();
    ck((act_held & (1u << ACT_FIRE)) == 0 && (out_b & SL_BTN_Z) == 0,
       "RT below the 8000 threshold -> nothing (threshold kept)", st());
    stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 0; poll(); act_clear();
    stub_pada[SDL_CONTROLLER_AXIS_TRIGGERLEFT] = 20000; poll();
    ck((act_held & (1u << ACT_AIM)) && (out_b & SL_BTN_R), "DEFAULT: LT -> AIM -> R", st());
    stub_pada[SDL_CONTROLLER_AXIS_TRIGGERLEFT] = 0; poll(); act_clear();
    stub_padb[SDL_CONTROLLER_BUTTON_START] = 1; poll();
    ck((out_b & SL_BTN_START) != 0, "Start -> START (the pause)", st());
    stub_padb[SDL_CONTROLLER_BUTTON_START] = 0;
    stub_menu = 1; poll();
    stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = 1; poll();
    ck((out_b & SL_BTN_DUP) != 0 && act_on == 0, "d-pad up in the WATCH -> N64 D-UP (the menus' navigation, round 6 unchanged)", st());
    stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = 0; poll(); stub_menu = 0; poll(); act_clear();

    /* ---- the presets: seeding, CUSTOM, re-seed, reset, load ------------ */
    printf("\n== BUTTON LAYOUTS (#63): seeding, CUSTOM, re-seed, reset, load ==\n");
    ck(!strcmp(sl_bindings_layout_name(SL_BUTTON_LAYOUT_DEFAULT), "DEFAULT")
       && !strcmp(sl_bindings_layout_name(SL_BUTTON_LAYOUT_SOUTHPAW), "SOUTHPAW")
       && !strcmp(sl_bindings_layout_name(SL_BUTTON_LAYOUT_BUMPER), "BUMPER")
       && !strcmp(sl_bindings_layout_name(SL_BUTTON_LAYOUT_GREEN_THUMB), "GREEN THUMB")
       && !strcmp(sl_bindings_layout_name(SL_BUTTON_LAYOUT_CUSTOM), "CUSTOM")
       && !strcmp(sl_bindings_layout_name(SL_BUTTON_LAYOUT_COUNT), "?"),
       "the five names, and ? out of range", "");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW) == 1
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW && table_is_layout(SL_BUTTON_LAYOUT_SOUTHPAW),
       "SOUTHPAW applied: the row says SOUTHPAW, every pad slot is the preset's", "");
    ck(held_after_trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT) == (1u << ACT_FIRE)
       && held_after_trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT) == (1u << ACT_AIM)
       && held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == (1u << ACT_FIRE)
       && held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) == (1u << ACT_AIM)
       && held_after_button(SDL_CONTROLLER_BUTTON_DPAD_UP) == (1u << ACT_ZOOMIN)
       && held_after_button(SDL_CONTROLLER_BUTTON_DPAD_LEFT) == (1u << ACT_WPREV),
       "SOUTHPAW: LT / LB fire, RT / RB aim (the bumpers mirror the swapped triggers), d-pad as DEFAULT", "");
    stub_scoped = 1;
    ck(held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == (1u << ACT_FIRE)
       && held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) == (1u << ACT_AIM),
       "SOUTHPAW scoped: the bumpers still fire and aim - no zoom on a bumper", "");
    stub_scoped = 0;
    /* BUMPER is RETIRED (design decision, 2026-09-21): its point was the triggers
     * cycling weapons. The id stays occupied - pad_button_layout is
     * persisted and its ids are append-only - but it is never offered,
     * never applied and never matched. */
    ck(sl_bindings_layout_selectable(SL_BUTTON_LAYOUT_DEFAULT)
       && sl_bindings_layout_selectable(SL_BUTTON_LAYOUT_SOUTHPAW)
       && sl_bindings_layout_selectable(SL_BUTTON_LAYOUT_GREEN_THUMB)
       && !sl_bindings_layout_selectable(SL_BUTTON_LAYOUT_BUMPER)
       && !sl_bindings_layout_selectable(SL_BUTTON_LAYOUT_CUSTOM)
       && !sl_bindings_layout_selectable(-1),
       "the three live presets are selectable; the retired BUMPER, CUSTOM and an out-of-range id are not", "");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_BUMPER) == 0
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW && table_is_layout(SL_BUTTON_LAYOUT_SOUTHPAW),
       "a retired preset cannot be applied - the table and the row are untouched", "");
    /* The editors' stepper walks the live presets only, and wraps. */
    ck(sl_bindings_layout_step(SL_BUTTON_LAYOUT_DEFAULT, +1) == SL_BUTTON_LAYOUT_SOUTHPAW
       && sl_bindings_layout_step(SL_BUTTON_LAYOUT_SOUTHPAW, +1) == SL_BUTTON_LAYOUT_GREEN_THUMB
       && sl_bindings_layout_step(SL_BUTTON_LAYOUT_GREEN_THUMB, +1) == SL_BUTTON_LAYOUT_DEFAULT,
       "stepping up: DEFAULT -> SOUTHPAW -> GREEN THUMB -> DEFAULT (BUMPER skipped)", "");
    ck(sl_bindings_layout_step(SL_BUTTON_LAYOUT_DEFAULT, -1) == SL_BUTTON_LAYOUT_GREEN_THUMB
       && sl_bindings_layout_step(SL_BUTTON_LAYOUT_GREEN_THUMB, -1) == SL_BUTTON_LAYOUT_SOUTHPAW
       && sl_bindings_layout_step(SL_BUTTON_LAYOUT_SOUTHPAW, -1) == SL_BUTTON_LAYOUT_DEFAULT,
       "stepping down: the same order backwards, BUMPER skipped", "");
    ck(sl_bindings_layout_step(SL_BUTTON_LAYOUT_CUSTOM, +1) == SL_BUTTON_LAYOUT_DEFAULT
       && sl_bindings_layout_step(SL_BUTTON_LAYOUT_CUSTOM, -1) == SL_BUTTON_LAYOUT_GREEN_THUMB
       && sl_bindings_layout_step(SL_BUTTON_LAYOUT_BUMPER, +1) == SL_BUTTON_LAYOUT_DEFAULT
       && sl_bindings_layout_step(SL_BUTTON_LAYOUT_DEFAULT, 0) == SL_BUTTON_LAYOUT_DEFAULT,
       "a step off CUSTOM or off the retired id lands on the first / last live preset; dir 0 stays", "");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_GREEN_THUMB) == 1 && table_is_layout(SL_BUTTON_LAYOUT_GREEN_THUMB)
       && held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSTICK) == (1u << ACT_AIM)
       && held_after_trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT) == (1u << ACT_AIM)
       && held_after_button(SDL_CONTROLLER_BUTTON_B) == (1u << ACT_CROUCH)
       && held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) == (1u << ACT_FIRE)
       && held_after_trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT) == (1u << ACT_FIRE)
       && held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == 0u,
       "GREEN THUMB: R3 and LT aim, RT / RB fire, B crouches; LB unbound - two slots, and R3 takes AIM's second", "");
    ck(sl_bindings_get(SL_ACT_CROUCH, 1, 0)->code == SDL_CONTROLLER_BUTTON_B,
       "GREEN THUMB: CROUCH has its pad source back (round 6 closed the flag)", "");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT) == 1 && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT)
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && sl_settings_ext_count() == 0,
       "DEFAULT applied again: the compiled table, no bind. line held", "");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT) == 0, "applying the layout in force changes nothing", "");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_CUSTOM) == 0 && sl_bindings_layout_apply(-1) == 0
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT,
       "CUSTOM and an out-of-range id cannot be applied", "");
    /* A hand edit flips the row to CUSTOM; the KBM column never does. */
    sl_bindings_source_parse("pad:B", &s);
    sl_bindings_set(SL_ACT_FIRE, 1, 1, &s, &from);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM && from == SL_ACT_CROUCH,
       "FIRE's pad secondary = B: the row flips to CUSTOM (B taken from CROUCH)", "");
    ck(held_after_button(SDL_CONTROLLER_BUTTON_B) == (1u << ACT_FIRE), "... and B fires (custom pad binding honoured)", "");
    sl_bindings_source_parse("key:G", &s);
    sl_bindings_set(SL_ACT_INTERACT, 0, 1, &s, &from);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM, "a KBM edit leaves the row where it was (CUSTOM)", "");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT) == 1 && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT)
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT
       && !strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_INTERACT, 0, 1), t, 32), "key:G"),
       "choosing DEFAULT again re-seeds the pad column and leaves the KBM edit alone", t);
    /* Undoing the edit by hand lands back on the preset it equals. FIRE's
     * pad secondary is RB in the table since 2026-09-21, so putting it back
     * is what restores DEFAULT (before that the slot was empty). */
    sl_bindings_source_parse("pad:B", &s);
    sl_bindings_set(SL_ACT_FIRE, 1, 1, &s, &from);
    sl_bindings_source_parse("pad:RB", &s);
    sl_bindings_set(SL_ACT_FIRE, 1, 1, &s, &from);
    sl_bindings_source_parse("pad:B", &s);
    sl_bindings_set(SL_ACT_CROUCH, 1, 0, &s, &from);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT),
       "hand-editing the table back to a preset reads as that preset again", "");
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW);
    sl_bindings_reset_defaults();
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT)
       && sl_bindings_get(SL_ACT_INTERACT, 0, 1)->kind == SL_SRC_NONE,
       "RESET DEFAULTS: DEFAULT, the compiled table, the KBM edit gone too", "");
    /* Load: a recorded preset the lines contradict reads CUSTOM. */
    sl_settings_set(SL_SET_PAD_BUTTON_LAYOUT, SL_BUTTON_LAYOUT_SOUTHPAW);
    sl_bindings_reload();
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT),
       "a stored SOUTHPAW with the DEFAULT table's lines loads as CUSTOM (the row never lies)", "");
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW);
    sl_bindings_reload();
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW && table_is_layout(SL_BUTTON_LAYOUT_SOUTHPAW),
       "a stored SOUTHPAW with SOUTHPAW's lines reloads as SOUTHPAW", "");
    /* THE RETIRED ID AT LOAD, both ways round (design decision, 2026-09-21). A config
     * that recorded BUMPER loads as CUSTOM whatever its lines say: with the
     * old preset's own lines it keeps them (nobody's controls change under
     * them), and with no pad lines at all it holds the new compiled
     * DEFAULT table - which is what a DEFAULT player gets with no manual
     * step, because their file records DEFAULT and has no pad lines. */
    sl_settings_set(SL_SET_PAD_BUTTON_LAYOUT, SL_BUTTON_LAYOUT_BUMPER);
    sl_bindings_reload();
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM && table_is_layout(SL_BUTTON_LAYOUT_SOUTHPAW),
       "a stored BUMPER loads as CUSTOM and keeps the file's own bind lines", "");
    sl_bindings_reset_defaults();
    sl_settings_set(SL_SET_PAD_BUTTON_LAYOUT, SL_BUTTON_LAYOUT_BUMPER);
    sl_bindings_reload();
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT)
       && held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) == (1u << ACT_FIRE),
       "a stored BUMPER with NO pad lines: CUSTOM over the new compiled table (RB fires)", "");
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT);
    /* The DEFAULT player's upgrade, stated as its own check: the recorded
     * preset is DEFAULT, there are no pad bind lines, so the new table is
     * simply in force. */
    sl_settings_set(SL_SET_PAD_BUTTON_LAYOUT, SL_BUTTON_LAYOUT_DEFAULT);
    sl_bindings_reload();
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT)
       && held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) == (1u << ACT_FIRE)
       && held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == (1u << ACT_AIM),
       "an existing DEFAULT config with no pad bind lines gets the new table: RB fires, LB aims", "");

    /* ---- THE LABEL RESOLVER ----------------------------------------- */
    printf("\n== THE LABEL RESOLVER (#63): actions per control, from the live table ==\n");
    sl_bindings_source_parse("pad:RT", &s);
    ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_FIRE
       && !strcmp(sl_bindings_action_label(acts[0]), "FIRE"),
       "pad:RT -> [FIRE]", "");
    sl_bindings_source_parse("pad:RB", &s);
    ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_FIRE
       && !strcmp(sl_bindings_action_label(acts[0]), "FIRE"),
       "pad:RB -> [FIRE] (2026-09-21: the page's row reads RB FIRE / R1 FIRE)", "");
    sl_bindings_source_parse("pad:DPAD_DOWN", &s);
    ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_ZOOM_OUT, "pad:DPAD_DOWN -> [ZOOM OUT]", "");
    sl_bindings_source_parse("pad:LS", &s);
    ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_SPRINT, "pad:LS -> [SPRINT]", "");
    sl_bindings_source_parse("pad:A", &s);
    sl_bindings_set(SL_ACT_FIRE, 1, 1, &s, &from);
    ck(from == SL_ACT_INTERACT && sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_FIRE,
       "pad:A moved onto FIRE: INTERACT lost it (the steal), the resolver says [FIRE] only", "");
    ck(sl_bindings_actions_for_source(&s, 1, acts, 0) == 1,
       "... the count is the truth even with no room in the buffer", "");
    sl_bindings_source_parse("pad:LB", &s);
    ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_AIM
       && sl_bindings_get(SL_ACT_INTERACT, 1, 0)->kind == SL_SRC_NONE,
       "pad:LB -> [AIM]; INTERACT now has no pad source (its row reads UNBOUND)", "");
    sl_bindings_set(SL_ACT_RELOAD, 1, 0, NULL, &from);
    sl_bindings_source_parse("pad:X", &s);
    ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 0, "pad:X unbound -> nothing (the page's row reads UNBOUND)", "");
    ck(sl_bindings_actions_for_source(&s, 0, acts, 4) == 0, "a pad source has no KBM actions", "");
    sl_bindings_source_parse("key:E", &s);
    ck(sl_bindings_actions_for_source(&s, 0, acts, 4) == 1 && acts[0] == SL_ACT_INTERACT
       && sl_bindings_actions_for_source(&s, 1, acts, 4) == 0,
       "key:E -> [INTERACT] on the KBM column, nothing on the PAD column", "");
    ck(sl_bindings_actions_for_source(NULL, 1, acts, 4) == 0, "NULL -> 0", "");

    /* THE NORTH FACE BUTTON, the omission observed in play (2026-09-20): the
     * watch's controller page dropped a control the resolver found no
     * action for, and pad:Y is bound by NONE of the four presets, so Xbox
     * Y / DualSense TRIANGLE was absent from the page on every one of them.
     * The page now prints the family's name with UNBOUND beside it; what
     * this harness can assert is the seam the page reads - the label from
     * the authoritative table, and the action count that decides the text -
     * for the four presets, for a hand binding and after a reset. No
     * binding for FACE_NORTH is invented anywhere: it is 0 in each preset
     * below, which is the point. */
    {
        int lay;
        sl_bindings_source_parse("pad:Y", &s);
        ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_XBOX, l, 32), "Y")
           && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_PLAYSTATION, t, 32), "TRIANGLE")
           && !strcmp(sl_bindings_source_token(&s, t, 32), "pad:Y"),
           "FACE_NORTH: Y on an Xbox pad, TRIANGLE on a DualSense, one token", "");
        for (lay = 0; lay < SL_BUTTON_LAYOUT_PRESETS; lay++) {
            sl_bindings_layout_apply(lay);
            sl_bindings_source_parse("pad:Y", &s);
            ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 0,
               "FACE_NORTH is unbound in every preset (the row reads UNBOUND)", sl_bindings_layout_name(lay));
        }
        sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT);
        /* Bound by hand: the row shows that action, with no special case. */
        sl_bindings_source_parse("pad:Y", &s);
        sl_bindings_set(SL_ACT_RELOAD, 1, 0, &s, &from);
        ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_RELOAD
           && !strcmp(sl_bindings_action_label(acts[0]), "RELOAD"),
           "FACE_NORTH bound to RELOAD -> [RELOAD] (the row shows the action)", "");
        ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM,
           "... and binding it is an ordinary edit: the layout row reads CUSTOM", "");
        sl_bindings_reset_defaults();
        sl_bindings_source_parse("pad:Y", &s);
        ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 0
           && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT,
           "RESET DEFAULTS puts FACE_NORTH back to unbound", "");
    }
    /* The two families name the same control differently, the action the same. */
    sl_bindings_source_parse("pad:RT", &s);
    ck(!strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_XBOX, l, 32), "RT")
       && !strcmp(sl_bindings_source_label(&s, SL_PAD_FAMILY_PLAYSTATION, t, 32), "R2")
       && sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_FIRE,
       "the page's line: RT FIRE on an Xbox pad, R2 FIRE on a DualSense", "");
    sl_bindings_reset_defaults(); poll(); act_clear();

    /* ---- the visual snapshot ------------------------------------------ */
    pad_axes(0, 0, 18884, 0); stub_padb[SDL_CONTROLLER_BUTTON_A] = 1;
    stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 20000; poll();
    ck(sl_input_pad_visual(&v) && v.right_x > 0.49f && v.right_x < 0.51f && v.left_x == 0.0f
       && (v.held & (1u << SL_PART_FACE_SOUTH)) && (v.held & (1u << SL_PART_RIGHT_TRIGGER))
       && (v.held & (1u << SL_PART_FACE_EAST)) == 0 && v.right_trigger > 0.6f,
       "visual: right stick 0.5, FACE_SOUTH and RIGHT_TRIGGER held, trigger 0.61", "");
    pad_axes(0, 0, 0, 0); stub_padb[SDL_CONTROLLER_BUTTON_A] = 0;
    stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 0; poll(); act_clear();
    ck(sl_input_pad_visual(&v) && v.held == 0u && v.right_x == 0.0f, "visual: released -> nothing held", "");
    /* The snapshot is PHYSICAL: SOUTHPAW does not move the sticks in it. */
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_SOUTHPAW);
    pad_axes(0, 0, 18884, 0); poll();
    ck(sl_input_pad_visual(&v) && v.right_x > 0.49f && v.left_x == 0.0f,
       "visual under SOUTHPAW: the right stick still reads as the right stick", "");
    pad_axes(0, 0, 0, 0); poll();
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT);

    /* ---- menus ------------------------------------------------------ */
    stub_menu = 2; poll();
    stub_padb[SDL_CONTROLLER_BUTTON_A] = 1; poll();
    ck((out_b & SL_BTN_A) && ch_on == 0 && act_on == 0, "menu: A -> N64 A (accept), channels off", st());
    stub_padb[SDL_CONTROLLER_BUTTON_A] = 0;
    stub_padb[SDL_CONTROLLER_BUTTON_B] = 1; poll();
    ck((out_b & SL_BTN_B) != 0, "menu: B -> N64 B (back)", st());
    stub_padb[SDL_CONTROLLER_BUTTON_B] = 0;
    pad_axes(0, -32767, 0, 0); poll();
    ck(out_y == 80 && ch_on == 0, "menu: left stick up -> the menu stick (+80)", st());
    pad_axes(0, 0, 0, 0); poll();
    stub_menu = 0; poll(); act_clear();

    /* ---- the keyboard still works ----------------------------------- */
    press(SDL_SCANCODE_W, 0, 0);
    ck(ch_on == 1 && ch_walk == 70, "W still walks 70 through the keyboard", st());
    reset(); poll();

    /* ---- persistence ----------------------------------------------- */
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_LEGACY);
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW);
    f = fopen(path, "r"); n = 0;
    if (f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); }
    text[n] = '\0';
    ck(strstr(text, "pad_button_layout=1\n") != NULL && strstr(text, "pad_stick_layout=2\n") != NULL
       && strstr(text, "bind.fire.pad.1=pad:LT\n") != NULL
       && strstr(text, "controller_profile=") == NULL && strstr(text, "pad_button_mode=") == NULL
       && strstr(text, "control_style=") == NULL,
       "the file holds pad_button_layout=1, pad_stick_layout=2, SOUTHPAW's lines, none of the retired keys", "");
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT);
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT);

    /* ---- no pad: nothing breaks, the keyboard is the owner ------------- */
    stub_pad_present = 0; sl_input_live_device_change(); reset(); poll();
    ck(sl_input_pad_family() == SL_PAD_FAMILY_NONE && !sl_input_pad_visual(&v),
       "pad removed: family NONE, no visual, poll survives", "");
    press(SDL_SCANCODE_W, 0, 0);
    ck(ch_on == 1 && ch_walk == 70, "... and W walks 70", st());
    reset(); poll();

    remove(path);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
}

/* CONTROLLER TUNING (#51, 2026-09-20): LOOK SENSITIVITY / LOOK DEADZONE /
 * MOVE DEADZONE on the synthetic pad, in its OWN PROCESS (INPUTTEST_CASE=
 * pad-tune; pad-tune-invert is the same with SL_LOOK_INVERT=1 in the
 * environment before the first poll), store active on a scratch config
 * written BEFORE init with a malformed line per key so the fallback is the
 * first thing asserted. What is pinned:
 *   - THE DEFAULT IDENTITY: at 100 / 15 / 15 every channel value below is
 *     the number the 04b92554 tree produced for the same raw axis - the
 *     scratch witness's table (the analog round's witness-pre.txt, 230
 *     lines, byte-identical to the post-edit run with no config) - on both
 *     sticks, both signs, the boundary raws 4999 / 5000 / 5001, the
 *     diagonals and the four layouts;
 *   - the tune accessors: get, the step grid (5 / 1), the clamps, the
 *     fraction and the set from one, the file lines;
 *   - sensitivity: 50 halves the look channel (35 at full stick), 200
 *     doubles it and clamps at 70 from half the remaining travel on, the
 *     sign kept, the move pair and the picture untouched;
 *   - deadzone: 30 percent (10000 raw) zeroes raw 10000 and wakes 10001,
 *     rescales the remainder (16384 -> 19), 0 wakes raw 5001 (-> 10), full
 *     stick 70 either way, the negative side mirrored; the move deadzone
 *     the same on its pair and not on the look pair;
 *   - the layouts: the look deadzone and the gain follow the look pair
 *     (SOUTHPAW's left stick, LEGACY's LX / RY, LEGACY SOUTHPAW's RX / LY),
 *     the move deadzone the other two, under each of the four;
 *   - the negative controls: the d-pad, the bumpers in and out of the
 *     scope, the mouse's look and its sensitivity, the keyboard's walk and
 *     the menu stick are what they were.
 * The raw arithmetic: dz raw = p x 5000 / 15; pad_axis = (raw - dz) /
 * (32767 - dz); channel = (int) (v x sens x 70). */
static int case_pad_tune(int invert)
{
    static char env_cfg[600];
    char path[512];
    const char *tmpdir = getenv("TEMP");
    FILE *f;
    char text[4096]; size_t n = 0;
    sl_pad_visual v;
    int i, ok, sgn = invert ? -1 : 1;
    /* The oracle rows (witness-pre.txt at 04b92554): raw -> channel on the
     * DEFAULT layout's right X (turn) - the same numbers for right Y
     * (pitch, + = SDL down), left X (strafe) and left Y (walk, negated). */
    static const struct { int raw, ch; } oracle[] = {
        { 0, 0 }, { 1, 0 }, { 100, 0 }, { 1000, 0 }, { 3277, 0 }, { 4999, 0 }, { 5000, 0 },
        { 5001, 0 }, { 5500, 1 }, { 7777, 7 }, { 8192, 8 }, { 10000, 12 }, { 12000, 17 },
        { 16384, 28 }, { 18884, 35 }, { 20000, 37 }, { 24576, 49 }, { 29490, 61 },
        { 32000, 68 }, { 32767, 70 }
    };
#define NORACLE ((int) (sizeof oracle / sizeof oracle[0]))

    if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
    snprintf(path, sizeof path, "%s\\sl_inputtest_padtune.ini", tmpdir);
    remove(path);
    f = fopen(path, "w");
    if (f) {
        fputs("version=1\npad_look_sensitivity=fast\npad_look_deadzone=1.5\npad_move_deadzone=\n"
              "mouse_sensitivity=50\n", f);
        fclose(f);
    }
    snprintf(env_cfg, sizeof env_cfg, "SL_CONFIG=%s", path);
    putenv(env_cfg);
    if (invert)
        putenv("SL_LOOK_INVERT=1");

    printf("\n== CONTROLLER TUNING (#51): look sensitivity, look / move deadzone on the synthetic pad%s ==\n",
           invert ? " (SL_LOOK_INVERT=1)" : "");
    sl_settings_init();
    sl_bindings_reload();
    ck(sl_settings_active() && sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 100
       && sl_pad_tune_get(SL_PAD_TUNE_LOOK_DEADZONE) == 15 && sl_pad_tune_get(SL_PAD_TUNE_MOVE_DEADZONE) == 15
       && sl_settings_get(SL_SET_MOUSE_SENSITIVITY) == 50,
       "malformed pad_look_sensitivity / deadzones -> 100 / 15 / 15, mouse_sensitivity=50 read beside them", path);
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 100);

    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;
    sl_input_live_focus(1);
    stub_menu = 0; stub_aim = 0; stub_style = 0; stub_scoped = 0;
    poll();
    pad_attach(SDL_CONTROLLER_TYPE_XBOXONE);

    /* ---- the default identity ---------------------------------------- */
    printf("\n== the default identity: 100 / 15 / 15 against the 04b92554 table ==\n");
    ok = 1;
    for (i = 0; i < NORACLE; i++) {
        pad_axes(0, 0, oracle[i].raw, 0); poll();
        if (ch_turn != oracle[i].ch || ch_pitch != 0) { ok = 0; printf("    RX+%d -> turn %d (oracle %d)\n", oracle[i].raw, ch_turn, oracle[i].ch); }
        pad_axes(0, 0, -oracle[i].raw, 0); poll();
        if (ch_turn != -oracle[i].ch) { ok = 0; printf("    RX-%d -> turn %d (oracle %d)\n", oracle[i].raw, ch_turn, -oracle[i].ch); }
        pad_axes(0, 0, 0, oracle[i].raw); poll();
        if (ch_pitch != sgn * oracle[i].ch || ch_turn != 0) { ok = 0; printf("    RY+%d -> pitch %d (oracle %d)\n", oracle[i].raw, ch_pitch, sgn * oracle[i].ch); }
        pad_axes(0, 0, 0, -oracle[i].raw); poll();
        if (ch_pitch != -sgn * oracle[i].ch) { ok = 0; printf("    RY-%d -> pitch %d (oracle %d)\n", oracle[i].raw, ch_pitch, -sgn * oracle[i].ch); }
        pad_axes(oracle[i].raw, 0, 0, 0); poll();
        if (ch_strafe != oracle[i].ch || ch_walk != 0) { ok = 0; printf("    LX+%d -> strafe %d (oracle %d)\n", oracle[i].raw, ch_strafe, oracle[i].ch); }
        pad_axes(0, -oracle[i].raw, 0, 0); poll();
        if (ch_walk != oracle[i].ch || ch_strafe != 0) { ok = 0; printf("    LY-%d -> walk %d (oracle %d)\n", oracle[i].raw, ch_walk, oracle[i].ch); }
        pad_axes(-oracle[i].raw, oracle[i].raw, 0, 0); poll();
        if (ch_walk != -oracle[i].ch || ch_strafe != -oracle[i].ch) { ok = 0; printf("    L(-%d,+%d) -> walk %d strafe %d (oracle %d)\n", oracle[i].raw, oracle[i].raw, ch_walk, ch_strafe, -oracle[i].ch); }
    }
    ck(ok, "default: every oracle raw on both sticks, both signs, matches the 04b92554 channel", "20 raws x 7 probes");
    pad_axes(0, 0, -32768, 32767); poll();
    ck(ch_turn == -70 && ch_pitch == sgn * 70, "default: raw -32768 / 32767 -> -70 / +70 (the ends)", st());
    pad_axes(0, 0, 16384, 16384); poll();
    ck(ch_turn == 28 && ch_pitch == sgn * 28, "default: right (50,50) -> turn 28, pitch 28 (the diagonal, per axis)", st());
    pad_axes(0, 0, 18884, -18884); poll();
    ck(ch_turn == 35 && ch_pitch == -sgn * 35, "default: right (r50,-r50) -> 35 / -35", st());
    pad_axes(0, 0, 5000, 5000); poll();
    ck(ch_turn == 0 && ch_pitch == 0 && sl_input_pad_visual(&v) && v.right_x == 0.0f && v.right_y == 0.0f,
       "default: (5000,5000) is dead on both axes, the picture neutral", st());
    pad_axes(0, 0, 5001, -5001); poll();
    ck(ch_turn == 0 && ch_pitch == 0 && sl_input_pad_visual(&v) && v.right_x > 0.0f && v.right_y < 0.0f,
       "default: (5001,-5001) is live (0.000036) but truncates to channel 0, as before", st());
    pad_axes(0, 0, 0, 0); poll();

    /* ---- the accessors ----------------------------------------------- */
    printf("\n== the tune accessors: grid, clamps, fraction, file ==\n");
    sl_pad_tune_step(SL_PAD_TUNE_LOOK_SENS, +1);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 105, "LOOK SENSITIVITY + -> 105 (step 5)", "");
    sl_pad_tune_step(SL_PAD_TUNE_LOOK_SENS, -1); sl_pad_tune_step(SL_PAD_TUNE_LOOK_SENS, -1);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 95, "- - -> 95", "");
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 103); sl_pad_tune_step(SL_PAD_TUNE_LOOK_SENS, +1);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 105, "a hand-edited 103 steps to 105 (the grid), not 108", "");
    for (i = 0; i < 40; i++) sl_pad_tune_step(SL_PAD_TUNE_LOOK_SENS, +1);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 200 && sl_pad_tune_fraction(SL_PAD_TUNE_LOOK_SENS) == 1.0f,
       "forty + -> 200 (the maximum), fraction 1.0", "");
    for (i = 0; i < 80; i++) sl_pad_tune_step(SL_PAD_TUNE_LOOK_SENS, -1);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 25 && sl_pad_tune_fraction(SL_PAD_TUNE_LOOK_SENS) == 0.0f,
       "eighty - -> 25 (the minimum, never 0), fraction 0.0", "");
    sl_pad_tune_set_fraction(SL_PAD_TUNE_LOOK_SENS, 0.5f);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 25 + 18 * 5, "a click at 0.5 -> 115 (18 of 35 grid points from 25)", "");
    sl_pad_tune_set_fraction(SL_PAD_TUNE_LOOK_SENS, 3.0f);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 200, "a fraction past 1 clamps to 200", "");
    sl_pad_tune_set_fraction(SL_PAD_TUNE_LOOK_SENS, -1.0f);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_SENS) == 25, "a fraction below 0 clamps to 25", "");
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 100);
    sl_pad_tune_step(SL_PAD_TUNE_LOOK_DEADZONE, +1);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_DEADZONE) == 16, "LOOK DEADZONE + -> 16 (step 1)", "");
    for (i = 0; i < 30; i++) sl_pad_tune_step(SL_PAD_TUNE_LOOK_DEADZONE, -1);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_DEADZONE) == 0 && sl_pad_tune_fraction(SL_PAD_TUNE_LOOK_DEADZONE) == 0.0f,
       "thirty - -> 0 (no deadzone is allowed), fraction 0.0", "");
    for (i = 0; i < 60; i++) sl_pad_tune_step(SL_PAD_TUNE_LOOK_DEADZONE, +1);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_DEADZONE) == 40 && sl_pad_tune_fraction(SL_PAD_TUNE_LOOK_DEADZONE) == 1.0f,
       "sixty + -> 40 (the maximum), fraction 1.0", "");
    sl_pad_tune_set_fraction(SL_PAD_TUNE_LOOK_DEADZONE, 0.5f);
    ck(sl_pad_tune_get(SL_PAD_TUNE_LOOK_DEADZONE) == 20, "a click at 0.5 -> 20", "");
    sl_pad_tune_set_fraction(SL_PAD_TUNE_MOVE_DEADZONE, 0.25f);
    ck(sl_pad_tune_get(SL_PAD_TUNE_MOVE_DEADZONE) == 10 && sl_pad_tune_get(SL_PAD_TUNE_LOOK_DEADZONE) == 20,
       "MOVE DEADZONE at 0.25 -> 10, LOOK DEADZONE still 20 (separate rows)", "");
    ck(sl_pad_tune_get(-1) == 0 && sl_pad_tune_get(SL_PAD_TUNE_COUNT) == 0 && sl_pad_tune_fraction(9) == 0.0f,
       "an out-of-range row reads 0 and cannot be stepped", "");
    f = fopen(path, "r"); n = 0;
    if (f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); }
    text[n] = '\0';
    ck(strstr(text, "pad_look_sensitivity=100\n") != NULL && strstr(text, "pad_look_deadzone=20\n") != NULL
       && strstr(text, "pad_move_deadzone=10\n") != NULL && strstr(text, "mouse_sensitivity=100\n") != NULL
       && strstr(text, "pad_stick_layout=0\n") != NULL,
       "the file holds pad_look_sensitivity=100, pad_look_deadzone=20, pad_move_deadzone=10 beside the mouse and layout keys", "");
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 15);
    sl_settings_set(SL_SET_PAD_MOVE_DEADZONE, 15);

    /* ---- LOOK SENSITIVITY -------------------------------------------- */
    printf("\n== LOOK SENSITIVITY: lower / default / higher, the sign, the clamp ==\n");
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 50);
    pad_axes(0, 0, 32767, 0); poll();
    ck(ch_turn == 35 && sl_input_pad_visual(&v) && v.right_x == 1.0f, "50%: full right X -> turn 35 (half), the picture still 1.0", st());
    pad_axes(0, 0, 16384, -16384); poll();
    ck(ch_turn == 14 && ch_pitch == -sgn * 14, "50%: (50,-50) -> 14 / -14 (28 x 0.5, the diagonal kept)", st());
    pad_axes(0, 0, -7777, 7777); poll();
    ck(ch_turn == -3 && ch_pitch == sgn * 3, "50%: -7777 / 7777 -> -3 / +3 (7 x 0.5 truncates, the sign kept)", st());
    pad_axes(0, 0, 5500, 0); poll();
    ck(ch_turn == 0, "50%: raw 5500 (1 at 100%) -> 0", st());
    pad_axes(32767, -32767, 0, 0); poll();
    ck(ch_strafe == 70 && ch_walk == 70 && ch_turn == 0, "50%: the move pair is NOT scaled (70 / 70)", st());
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 100);
    pad_axes(0, 0, 32767, 0); poll();
    ck(ch_turn == 70, "100%: full right X -> 70 again", st());
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 200);
    pad_axes(0, 0, 7777, 0); poll();
    ck(ch_turn == 14, "200%: raw 7777 (7 at 100%) -> 14", st());
    pad_axes(0, 0, 16384, 16384); poll();
    ck(ch_turn == 57 && ch_pitch == sgn * 57, "200%: (50,50) -> 57 / 57 (0.41 x 2 x 70)", st());
    pad_axes(0, 0, 18884, 0); poll();
    ck(ch_turn == 70, "200%: half the remaining travel -> 70 (the clamp, never past the game's full rate)", st());
    pad_axes(0, 0, -32767, 32767); poll();
    ck(ch_turn == -70 && ch_pitch == sgn * 70, "200%: full stick -> -70 / +70, stable, no overflow", st());
    pad_axes(0, 0, 5001, 0); poll();
    ck(ch_turn == 0, "200%: raw 5001 -> still 0 (the deadzone is before the gain)", st());
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 25);
    pad_axes(0, 0, 32767, 0); poll();
    ck(ch_turn == 17, "25%: full right X -> 17 (the floor is never 0)", st());
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 100);
    pad_axes(0, 0, 0, 0); poll();

    /* ---- LOOK DEADZONE ----------------------------------------------- */
    printf("\n== LOOK DEADZONE: below / at / above, both signs, larger kills, smaller wakes ==\n");
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 30);        /* 10000 raw */
    pad_axes(0, 0, 9999, 0); poll();  ok = ch_turn == 0;
    pad_axes(0, 0, 10000, 0); poll(); ok = ok && ch_turn == 0 && sl_input_pad_visual(&v) && v.right_x == 0.0f;
    pad_axes(0, 0, 10001, 0); poll(); ok = ok && ch_turn == 0 && sl_input_pad_visual(&v) && v.right_x > 0.0f;
    ck(ok, "30%: raw 9999 / 10000 dead (picture neutral), 10001 live (1 / 22767)", st());
    pad_axes(0, 0, 7777, 0); poll();
    ck(ch_turn == 0, "30%: raw 7777 (7 at 15%) -> 0 (a larger deadzone kills a previously live input)", st());
    pad_axes(0, 0, 16384, 0); poll();
    ck(ch_turn == 19, "30%: raw 16384 -> 19 ((16384 - 10000) / 22767 x 70, the remainder rescaled)", st());
    pad_axes(0, 0, -16384, 0); poll();
    ck(ch_turn == -19, "30%: raw -16384 -> -19 (mirrored)", st());
    pad_axes(0, 0, 0, -10001); poll(); ok = ch_pitch == 0 && sl_input_pad_visual(&v) && v.right_y < 0.0f;
    pad_axes(0, 0, 0, -10000); poll(); ok = ok && ch_pitch == 0 && sl_input_pad_visual(&v) && v.right_y == 0.0f;
    pad_axes(0, 0, 0, -16384); poll(); ok = ok && ch_pitch == -sgn * 19;
    ck(ok, "30%: right Y -10001 live / -10000 dead / -16384 -> -19", st());
    pad_axes(0, 0, 32767, -32768); poll();
    ck(ch_turn == 70 && ch_pitch == -sgn * 70, "30%: full stick -> 70 / -70 (max stable)", st());
    pad_axes(0, 0, 16384, 16384); poll();
    ck(ch_turn == 19 && ch_pitch == sgn * 19, "30%: (50,50) -> 19 / 19 (the direction kept: per-axis, no bias)", st());
    pad_axes(0, 0, 16384, 8000); poll();
    ck(ch_turn == 19 && ch_pitch == 0, "30%: (16384, 8000) -> 19 / 0 (the square zone: one axis dead does not kill the other)", st());
    pad_axes(16384, -7777, 0, 0); poll();
    ck(ch_strafe == 28 && ch_walk == 7, "30% look: the move pair keeps its 15% (28 / 7)", st());
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 0);
    pad_axes(0, 0, 5001, 0); poll();
    ck(ch_turn == 10, "0%: raw 5001 -> 10 (a smaller deadzone wakes a previously dead input: 5001 / 32767 x 70)", st());
    pad_axes(0, 0, 1, 0); poll(); ok = ch_turn == 0 && sl_input_pad_visual(&v) && v.right_x > 0.0f;
    pad_axes(0, 0, 0, 0); poll(); ok = ok && ch_turn == 0 && sl_input_pad_visual(&v) && v.right_x == 0.0f;
    ck(ok, "0%: raw 1 live (truncates to 0), raw 0 neutral", st());
    pad_axes(0, 0, 16384, -16384); poll();
    ck(ch_turn == 35 && ch_pitch == -sgn * 35, "0%: (50,-50) -> 35 / -35 (16384 / 32767 x 70)", st());
    pad_axes(0, 0, 32767, 0); poll();
    ck(ch_turn == 70, "0%: full stick -> 70", st());
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 40);       /* 13333 raw */
    pad_axes(0, 0, 13333, 0); poll(); ok = ch_turn == 0;
    pad_axes(0, 0, 13334, 0); poll(); ok = ok && ch_turn == 0 && sl_input_pad_visual(&v) && v.right_x > 0.0f;
    pad_axes(0, 0, 32767, 0); poll(); ok = ok && ch_turn == 70;
    ck(ok, "40%: 13333 dead, 13334 live, full stick still 70", st());
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 15);
    pad_axes(0, 0, 7777, 0); poll();
    ck(ch_turn == 7, "15% again: raw 7777 -> 7 (the default restored on the next poll)", st());
    pad_axes(0, 0, 0, 0); poll();

    /* ---- MOVE DEADZONE ----------------------------------------------- */
    printf("\n== MOVE DEADZONE: the move pair only ==\n");
    sl_settings_set(SL_SET_PAD_MOVE_DEADZONE, 30);
    pad_axes(10000, -10000, 0, 0); poll();
    ck(ch_strafe == 0 && ch_walk == 0 && sl_input_pad_visual(&v) && v.left_x == 0.0f, "30% move: raw 10000 dead on both move axes", st());
    pad_axes(16384, -16384, 0, 0); poll();
    ck(ch_strafe == 19 && ch_walk == 19, "30% move: raw 16384 -> 19 / 19", st());
    pad_axes(-32767, 32767, 0, 0); poll();
    ck(ch_strafe == -70 && ch_walk == -70, "30% move: full stick -> -70 / -70 (max deflection unchanged)", st());
    pad_axes(0, 0, 7777, -7777); poll();
    ck(ch_turn == 7 && ch_pitch == -sgn * 7, "30% move: the look pair keeps its 15% (7 / -7)", st());
    stub_menu = 2; poll();
    pad_axes(0, -32767, 0, 0); poll();
    ck(out_y == 80 && ch_on == 0, "30% move, in a menu: the left stick still navigates at full deflection (+80)", st());
    pad_axes(0, 0, 0, 0); poll(); stub_menu = 0; poll();
    sl_settings_set(SL_SET_PAD_MOVE_DEADZONE, 15);

    /* ---- the layouts ------------------------------------------------- */
    printf("\n== THE LAYOUTS: the look tuning follows the look pair, the move deadzone the other ==\n");
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 50);
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 30);
    sl_settings_set(SL_SET_PAD_MOVE_DEADZONE, 15);
    /* The probe: every axis at raw 16384 (right / down on SDL's y): under
     * 15% that is 28, under 30% + 50% it is 9 (0.2804 x 0.5 x 70 = 9.8). */
#define TPROBE() do { pad_axes(16384, 16384, 16384, 16384); poll(); } while (0)
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT);
    TPROBE();
    ck(ch_strafe == 28 && ch_walk == -28 && ch_turn == 9 && ch_pitch == sgn * 9,
       "DEFAULT: left = move 28 / -28 (15%), right = look 9 / 9 (30%, x0.5)", st());
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_SOUTHPAW);
    TPROBE();
    ck(ch_strafe == 28 && ch_walk == -28 && ch_turn == 9 && ch_pitch == sgn * 9,
       "SOUTHPAW: right = move 28 / -28 (15%), LEFT = look 9 / 9 (the left stick is the tuned one)", st());
    pad_axes(10000, -10000, 7777, 7777); poll();
    ck(ch_turn == 0 && ch_pitch == 0 && ch_strafe == 7 && ch_walk == -7,
       "SOUTHPAW: left 10000 dead (30% look), right 7777 live (15% move: 7 / -7)", st());
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_LEGACY);
    TPROBE();
    ck(ch_walk == -28 && ch_strafe == 28 && ch_turn == 9 && ch_pitch == sgn * 9,
       "LEGACY: LY walk -28 / RX strafe 28 (15%), LX turn 9 / RY pitch 9 (30%, x0.5)", st());
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_LEGACY_SOUTHPAW);
    TPROBE();
    ck(ch_walk == -28 && ch_strafe == 28 && ch_turn == 9 && ch_pitch == sgn * 9,
       "LEGACY SOUTHPAW: RY walk -28 / LX strafe 28 (15%), RX turn 9 / LY pitch 9 (30%, x0.5)", st());
    pad_axes(7777, 10000, 10000, 7777); poll();
    ck(ch_strafe == 7 && ch_pitch == 0 && ch_turn == 0 && ch_walk == -7,
       "LEGACY SOUTHPAW: LX 7777 strafe 7, LY 10000 pitch dead, RX 10000 turn dead, RY 7777 walk -7", st());
    stub_aim = 1; TPROBE();
    ck(ch_walk == 0 && ch_strafe == 0 && ch_turn == 9 && ch_pitch == sgn * 9,
       "LEGACY SOUTHPAW aiming: the tuned look pair stays live, the move pair withheld", st());
    stub_aim = 0;
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT);
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 100);
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 15);
    TPROBE();
    ck(ch_strafe == 28 && ch_walk == -28 && ch_turn == 28 && ch_pitch == sgn * 28,
       "defaults and DEFAULT restored: 28 on every channel again", st());
    ck((out_b & SL_BTN_CMASK) == 0 && out_x == 0 && out_y == 0 && !ml_on,
       "throughout: no C bit, the N64 stick neutral, no mouse look", st());
#undef TPROBE
    pad_axes(0, 0, 0, 0); poll();

    /* ---- the negative controls --------------------------------------- */
    printf("\n== NEGATIVE CONTROLS under a tuned pad: d-pad, bumpers, mouse, keyboard ==\n");
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 200);
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 30);
    sl_settings_set(SL_SET_PAD_MOVE_DEADZONE, 30);
    ck(held_after_button(SDL_CONTROLLER_BUTTON_DPAD_LEFT) == (1u << ACT_WPREV)
       && held_after_button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) == (1u << ACT_WNEXT)
       && held_after_button(SDL_CONTROLLER_BUTTON_DPAD_UP) == (1u << ACT_ZOOMIN)
       && held_after_button(SDL_CONTROLLER_BUTTON_DPAD_DOWN) == (1u << ACT_ZOOMOUT),
       "d-pad: left / right PREVIOUS / NEXT WEAPON, up / down ZOOM IN / OUT unchanged", "");
    act_clear(); stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = 1; poll();
    ck((out_b & SL_BTN_DUP) == 0 && act_pulse[ACT_ZOOMIN] == 1, "d-pad up in play: no N64 D-UP, one ZOOM IN edge", st());
    stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = 0; poll(); act_clear();
    stub_scoped = 0;
    ck(held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) == (1u << ACT_FIRE)
       && held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == (1u << ACT_AIM),
       "LB / RB unscoped: FIRE / AIM (2026-09-21: the bumpers mirror the triggers)", "");
    stub_scoped = 1; poll(); act_clear();
    ck(held_after_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) == (1u << ACT_FIRE)
       && held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == (1u << ACT_AIM),
       "LB / RB scoped: FIRE / AIM, the same (an unpaired action has no context)", "");
    pad_axes(0, 0, 16384, 0); poll();
    ck(ch_turn == 39, "scoped: the pad's look channel is the same number as unscoped (39 at 30% x2) - the game's fovy/60 is the only scope scaling", st());
    stub_scoped = 0; pad_axes(0, 0, 0, 0); poll(); act_clear();
    /* The mouse: captured, its look and its sensitivity are the mouse's. */
    sl_input_live_click(SDL_BUTTON_LEFT, 1); poll(); poll();
    motion(40, 0, 0, 0);
    ck(ml_on == 1 && ml_yaw > 5.99f && ml_yaw < 6.01f && ch_turn == 70,
       "mouse +40 counts -> 6.00 degrees of linear look, fallback turn 70 (the mouse-sens numbers; the pad's gain not applied)", st());
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 50);
    motion(40, 0, 0, 0);
    ck(ml_on == 1 && ml_yaw > 2.99f && ml_yaw < 3.01f, "mouse_sensitivity 50 -> 3.00 degrees (the mouse's own row, unchanged)", st());
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 100);
    press(SDL_SCANCODE_W, 0, 0);
    ck(ch_on == 1 && ch_walk == 70 && ch_turn == 0, "W walks 70 through the keyboard (no deadzone, no gain)", st());
    reset(); poll();
    pad_axes(0, 0, 18884, 0); poll();
    ck(ch_on == 1 && ch_turn == 54, "the pad takes the poll back: 18884 at 30% x2 -> 54", st());
    pad_axes(0, 0, 0, 0); poll();
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 100);
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 15);
    sl_settings_set(SL_SET_PAD_MOVE_DEADZONE, 15);

    /* ---- no pad ---------------------------------------------------- */
    stub_pad_present = 0; sl_input_live_device_change(); reset(); poll();
    press(SDL_SCANCODE_W, 0, 0);
    ck(ch_on == 1 && ch_walk == 70, "pad removed: W walks 70", st());
    reset(); poll();

    remove(path);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
#undef NORACLE
}

/* HOLD / TOGGLE (#56, 2026-09-20): the CROUCH and SPRINT modes at the
 * action layer (sl_action_modes_apply), in its OWN PROCESS (INPUTTEST_CASE=
 * hold-toggle), store active on a scratch config written BEFORE init with
 * a malformed line per key so the HOLD fallback is the first thing
 * asserted. What is pinned, against the 68fd4d1e table (the holdtoggle
 * round's witness-pre.txt, 92 rows, byte-identical to the post-edit run
 * with no config):
 *   - HOLD IDENTITY: under the default the published CROUCH / SPRINT level
 *     is the raw level poll for poll (press +P, held, release 0), the
 *     movement channels for W / W+Shift / W+D / W+D+Shift are 70/0, 70/0,
 *     70/70, 70/70, and a press in a menu is unpublished as before;
 *   - CROUCH TOGGLE: OFF, press ON (+P), hold ON ON ON, release ON, idle
 *     ON, press OFF, hold OFF, release OFF; a second bound source (pad B)
 *     flips the same latch; keyboard and pad are semantically identical;
 *   - SPRINT TOGGLE: press latches, release keeps, stopping and resuming
 *     movement keeps, the second press clears; W+D's channels are the same
 *     either way; SPRINT ENABLED off clears the latch and refuses a press,
 *     on again without a press is still off, a fresh press latches again;
 *   - MENU / WATCH ISOLATION: a press in the watch or the front end never
 *     flips; held into a menu and released there leaves the latch; pressed
 *     in a menu and closed held produces no edge until a release and a
 *     fresh press - both actions, both directions; pad B (the watch's
 *     BACK) in the watch never flips CROUCH;
 *   - MODE CHANGE: TOGGLE -> HOLD while latched follows the level; HOLD ->
 *     TOGGLE with the control held starts OFF and wants a release and a
 *     fresh press;
 *   - RESET: sl_action_latch_reset with both latched -> both off, a control
 *     held across it is not a fresh press; sl_action_reset (focus loss)
 *     likewise; the modes are read from the file at init with the latches
 *     off (a restart);
 *   - REMAP: CROUCH on C and SPRINT on pad X follow the action, the old
 *     sources do nothing, a rebind drops the latch (sl_bindings_generation),
 *     RESET DEFAULTS restores Ctrl / Shift / B / L3;
 *   - NEGATIVES: the pad's look channel under the tuning, the mouse's
 *     degrees, the d-pad's zoom level and the bumpers' scope context are
 *     what they were under both modes. */
static int case_hold_toggle(void)
{
    static char env_cfg[600];
    char path[512], t[32];
    const char *tmpdir = getenv("TEMP");
    FILE *f;
    sl_bind_source s;
    int from;
#define CR ((act_held >> ACT_CROUCH) & 1u)
#define SP ((act_held >> ACT_SPRINT) & 1u)
#define CRP (act_pulse[ACT_CROUCH])
#define SPP (act_pulse[ACT_SPRINT])
#define KEY(sc, v) (stub_keys[sc] = (Uint8) (v))
#define PADB(b, v) (stub_padb[b] = (Uint8) (v))
#define STEP() do { act_clear(); poll(); } while (0)

    if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
    snprintf(path, sizeof path, "%s\\sl_inputtest_holdtoggle.ini", tmpdir);
    remove(path);
    f = fopen(path, "w");
    if (f) {
        fputs("version=1\ncrouch_mode=toggle\nsprint_mode=\nsprint_enabled=1\n", f);
        fclose(f);
    }
    snprintf(env_cfg, sizeof env_cfg, "SL_CONFIG=%s", path);
    putenv(env_cfg);

    printf("\n== HOLD / TOGGLE (#56): the CROUCH and SPRINT modes at the action layer ==\n");
    sl_settings_init();
    sl_bindings_reload();
    ck(sl_settings_active() && sl_settings_get(SL_SET_CROUCH_MODE) == SL_ACTION_MODE_HOLD
       && sl_settings_get(SL_SET_SPRINT_MODE) == SL_ACTION_MODE_HOLD && sl_settings_get(SL_SET_SPRINT_ENABLED) == 1,
       "malformed crouch_mode / sprint_mode -> HOLD / HOLD, sprint_enabled=1 read beside them", path);

    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;
    sl_input_live_focus(1);
    sl_input_live_click(SDL_BUTTON_LEFT, 1);
    stub_menu = 0; stub_aim = 0; stub_style = 0; stub_scoped = 0;
    reset(); poll();
    pad_attach(SDL_CONTROLLER_TYPE_XBOXONE);
    memset(stub_keys, 0, sizeof stub_keys);
    STEP();

    /* ---- HOLD identity (the 68fd4d1e table) ---------------------------- */
    printf("\n== HOLD (the default): the published level is the raw level, poll for poll ==\n");
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(act_on == 1 && CR == 1 && CRP == 1 && sl_action_latched(SL_ACT_CROUCH) == 0, "HOLD: Ctrl down -> CROUCH held, one edge, no latch", st());
    STEP(); ck(CR == 1 && CRP == 0, "HOLD: Ctrl held -> held, no edge", st());
    STEP(); ck(CR == 1 && CRP == 0, "HOLD: Ctrl held -> held (x2)", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 0 && CRP == 0, "HOLD: Ctrl up -> CROUCH not held (the level)", st());
    STEP(); ck(CR == 0, "HOLD: idle -> not held", st());
    KEY(SDL_SCANCODE_SPACE, 1); STEP();
    ck(CR == 1 && CRP == 1 && (out_b & SL_BTN_B) == 0,
       "HOLD: Space -> CROUCH edge and level, never gameplay B", st());
    STEP(); ck(CR == 1 && CRP == 0, "HOLD: Space held -> CROUCH without repeat", st());
    KEY(SDL_SCANCODE_SPACE, 0); STEP();
    ck(CR == 0, "HOLD: Space released -> stand", st());
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP();
    ck(CR == 1 && CRP == 1, "HOLD: pad B down -> CROUCH held, one edge", st());
    PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();
    ck(CR == 0, "HOLD: pad B up -> not held", st());
    KEY(SDL_SCANCODE_W, 1); STEP();
    ck(SP == 0 && ch_walk == 70 && ch_strafe == 0, "HOLD: W -> walk 70, no sprint", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP();
    ck(SP == 1 && SPP == 1 && ch_walk == 70 && ch_strafe == 0, "HOLD: W+Shift -> SPRINT held (one edge), walk 70", st());
    STEP(); ck(SP == 1 && SPP == 0 && ch_walk == 70, "HOLD: W+Shift held -> still held, no edge", st());
    KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(SP == 0 && ch_walk == 70, "HOLD: Shift up -> SPRINT not held, walk 70", st());
    KEY(SDL_SCANCODE_D, 1); STEP();
    ck(SP == 0 && ch_walk == 70 && ch_strafe == 70, "HOLD: W+D -> walk 70 strafe 70", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP();
    ck(SP == 1 && SPP == 1 && ch_walk == 70 && ch_strafe == 70, "HOLD: W+D+Shift -> SPRINT held, walk 70 strafe 70 (unchanged)", st());
    KEY(SDL_SCANCODE_LSHIFT, 0); KEY(SDL_SCANCODE_W, 0); KEY(SDL_SCANCODE_D, 0); STEP();
    ck(SP == 0 && ch_walk == 0 && ch_strafe == 0, "HOLD: all up -> nothing held", st());
    stub_menu = 1; KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(act_on == 0 && CR == 1 && CRP == 1, "HOLD: Ctrl in the watch -> evaluated (held, edge) but unpublished (on=0), as before", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP(); stub_menu = 0; STEP();
    ck(act_on == 1 && CR == 0, "HOLD: released in the watch, watch closed -> not held", st());

    /* ---- CROUCH TOGGLE ------------------------------------------------- */
    printf("\n== CROUCH TOGGLE: press ON, hold, release ON, press OFF ==\n");
    sl_settings_set(SL_SET_CROUCH_MODE, SL_ACTION_MODE_TOGGLE);
    STEP();
    ck(sl_settings_get(SL_SET_CROUCH_MODE) == 1 && CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0, "TOGGLE set: starts OFF", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1 && CRP == 1 && sl_action_latched(SL_ACT_CROUCH) == 1, "press -> ON (+P), latched", st());
    STEP(); ck(CR == 1 && CRP == 0, "hold -> ON, no edge", st());
    STEP(); ck(CR == 1 && CRP == 0, "hold -> ON (x2)", st());
    STEP(); ck(CR == 1 && CRP == 0, "hold -> ON (x3): holding never repeats", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 1 && CRP == 0, "release -> still ON: release never toggles", st());
    STEP(); ck(CR == 1, "idle -> ON", st());
    STEP(); ck(CR == 1, "idle -> ON (x2)", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 0 && CRP == 1 && sl_action_latched(SL_ACT_CROUCH) == 0, "second press -> OFF (+P), latch cleared", st());
    STEP(); ck(CR == 0 && CRP == 0, "hold -> OFF", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 0, "release -> OFF", st());
    STEP(); ck(CR == 0, "idle -> OFF", st());
    KEY(SDL_SCANCODE_SPACE, 1); STEP();
    ck(CR == 1 && CRP == 1 && (out_b & SL_BTN_B) == 0,
       "TOGGLE: Space press -> CROUCH on, no gameplay B", st());
    STEP(); ck(CR == 1 && CRP == 0, "TOGGLE: Space held -> no repeat", st());
    KEY(SDL_SCANCODE_SPACE, 0); STEP();
    ck(CR == 1, "TOGGLE: Space release -> remains crouched", st());
    KEY(SDL_SCANCODE_SPACE, 1); STEP();
    ck(CR == 0 && CRP == 1, "TOGGLE: second Space press -> stand", st());
    KEY(SDL_SCANCODE_SPACE, 0); STEP();
    printf("\n== CROUCH TOGGLE: the pad's B is the same latch ==\n");
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP();
    ck(CR == 1 && CRP == 1, "pad B press -> ON", st());
    STEP(); ck(CR == 1 && CRP == 0, "pad B held -> ON", st());
    PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();
    ck(CR == 1, "pad B release -> ON", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 0, "Ctrl press / release -> OFF: the second bound source flips the same latch", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 1, "Ctrl again -> ON", st());
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP(); PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();
    ck(CR == 0, "pad B -> OFF (keyboard and controller semantically identical)", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP();
    ck(CR == 1 && CRP == 0, "B pressed while Ctrl is held -> no new edge (the action's level was already up), still ON", st());
    KEY(SDL_SCANCODE_LCTRL, 0); PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();
    ck(CR == 1, "both released -> ON", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 0, "Ctrl -> OFF", st());

    /* ---- menu / watch isolation, CROUCH ---------------------------------- */
    printf("\n== CROUCH TOGGLE: menu and watch isolation ==\n");
    stub_menu = 1; STEP();
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(act_on == 0 && CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0, "Ctrl pressed in the watch -> no flip (unpublished, no latch)", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP();
    ck(act_on == 0 && CR == 0 && (out_b & SL_BTN_B) != 0, "pad B in the watch -> the watch's BACK (N64 B), no flip", st());
    PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();
    stub_menu = 0; STEP();
    ck(act_on == 1 && CR == 0, "watch closed -> still OFF", st());
    stub_menu = 2; STEP();
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP(); PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();
    stub_menu = 0; STEP();
    ck(CR == 0, "Ctrl and pad B in the front end -> no flip", st());
    KEY(SDL_SCANCODE_RETURN, 1); STEP(); KEY(SDL_SCANCODE_RETURN, 0); STEP();
    KEY(SDL_SCANCODE_SPACE, 1); STEP();
    ck(CR == 1 && CRP == 1, "Space in play -> CROUCH on", st());
    KEY(SDL_SCANCODE_SPACE, 0); STEP();
    KEY(SDL_SCANCODE_SPACE, 1); STEP();
    ck(CR == 0 && CRP == 1, "Space in play again -> CROUCH off", st());
    KEY(SDL_SCANCODE_SPACE, 0); STEP();
    ck(CR == 0, "Enter unchanged; Space follows CROUCH toggle", st());
    printf("\n== CROUCH TOGGLE: held across a context change, both directions ==\n");
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1, "Ctrl press in play -> ON", st());
    stub_menu = 1; STEP();
    ck(act_on == 0 && sl_action_latched(SL_ACT_CROUCH) == 1, "watch opens with Ctrl held -> latch kept (unpublished)", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(sl_action_latched(SL_ACT_CROUCH) == 1, "Ctrl released in the watch -> latch kept", st());
    stub_menu = 0; STEP();
    ck(act_on == 1 && CR == 1 && CRP == 0, "watch closed -> ON, no edge: open / close never toggles or clears", st());
    stub_menu = 1; STEP();
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); STEP();
    ck(sl_action_latched(SL_ACT_CROUCH) == 1, "Ctrl pressed and held in the watch -> no flip", st());
    stub_menu = 0; STEP();
    ck(CR == 1 && CRP == 0, "watch closed with Ctrl held -> no edge, still ON", st());
    STEP(); ck(CR == 1 && CRP == 0, "Ctrl still held in play -> still ON", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 1, "Ctrl released -> still ON", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 0 && CRP == 1, "fresh press -> OFF", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    stub_menu = 1; STEP();
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP();
    stub_menu = 0; STEP();
    ck(CR == 0 && CRP == 0, "pad B held as the watch's BACK through the close -> no edge, OFF", st());
    PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP();
    ck(CR == 1 && CRP == 1, "pad B released and pressed afresh -> ON", st());
    PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();

    /* ---- mode change at runtime ------------------------------------------ */
    printf("\n== CROUCH: mode change at runtime ==\n");
    ck(CR == 1, "latched ON", st());
    sl_settings_set(SL_SET_CROUCH_MODE, SL_ACTION_MODE_HOLD); STEP();
    ck(CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0, "TOGGLE -> HOLD with nothing held -> OFF (the level), latch dropped", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1, "HOLD: Ctrl down -> held", st());
    sl_settings_set(SL_SET_CROUCH_MODE, SL_ACTION_MODE_TOGGLE); STEP();
    ck(CR == 0 && CRP == 0 && sl_action_latched(SL_ACT_CROUCH) == 0, "HOLD -> TOGGLE with Ctrl held -> OFF, no edge (no stuck crouch)", st());
    STEP(); ck(CR == 0, "Ctrl still held -> OFF", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 0, "Ctrl released -> OFF", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1 && CRP == 1, "fresh press -> ON", st());
    sl_settings_set(SL_SET_CROUCH_MODE, SL_ACTION_MODE_HOLD); STEP();
    ck(CR == 1 && sl_action_latched(SL_ACT_CROUCH) == 0, "TOGGLE -> HOLD with Ctrl held -> held (the level), latch dropped", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 0, "HOLD: Ctrl up -> not held", st());
    sl_settings_set(SL_SET_CROUCH_MODE, SL_ACTION_MODE_TOGGLE); STEP();
    ck(CR == 0, "back to TOGGLE -> OFF", st());

    /* ---- SPRINT TOGGLE ------------------------------------------------ */
    printf("\n== SPRINT TOGGLE: latch through press, release, stop, resume, second press ==\n");
    sl_settings_set(SL_SET_SPRINT_MODE, SL_ACTION_MODE_TOGGLE); STEP();
    ck(SP == 0 && sl_action_latched(SL_ACT_SPRINT) == 0, "TOGGLE set: SPRINT starts OFF", st());
    KEY(SDL_SCANCODE_W, 1); STEP();
    ck(SP == 0 && ch_walk == 70, "W -> walk 70, not sprinting", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP();
    ck(SP == 1 && SPP == 1 && ch_walk == 70 && ch_strafe == 0, "Shift press -> SPRINT ON (+P), walk 70", st());
    KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(SP == 1 && SPP == 0 && ch_walk == 70, "Shift release -> still ON, walk 70", st());
    KEY(SDL_SCANCODE_W, 0); STEP();
    ck(SP == 1 && ch_walk == 0, "W up (stop moving) -> still ON, walk 0: no auto-cancel", st());
    STEP(); ck(SP == 1, "stationary -> still ON", st());
    KEY(SDL_SCANCODE_W, 1); STEP();
    ck(SP == 1 && ch_walk == 70, "W again (resume) -> ON, walk 70: applies again", st());
    KEY(SDL_SCANCODE_D, 1); STEP();
    ck(SP == 1 && ch_walk == 70 && ch_strafe == 70, "W+D latched -> walk 70 strafe 70 (the channels unchanged)", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP();
    ck(SP == 0 && SPP == 1 && ch_walk == 70 && ch_strafe == 70, "second press (W+D held) -> OFF, walk 70 strafe 70", st());
    KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(SP == 0, "release -> OFF", st());
    KEY(SDL_SCANCODE_W, 0); KEY(SDL_SCANCODE_D, 0); STEP();
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP(); KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(SP == 1 && ch_walk == 0, "Shift press while still -> ON (may stay on while stationary)", st());
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 1); STEP(); PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 0); STEP();
    ck(SP == 0, "pad L3 -> OFF: the second bound source flips the same latch", st());
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 1); STEP();
    ck(SP == 1 && SPP == 1, "pad L3 press -> ON", st());
    STEP(); ck(SP == 1 && SPP == 0, "pad L3 held -> ON, no edge", st());
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 0); STEP();
    ck(SP == 1, "pad L3 release -> ON", st());
    printf("\n== SPRINT TOGGLE: SPRINT ENABLED off clears the latch ==\n");
    sl_settings_set(SL_SET_SPRINT_ENABLED, 0); STEP();
    ck(SP == 0 && sl_action_latched(SL_ACT_SPRINT) == 0, "sprint_enabled off -> latch cleared, SPRINT 0", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP(); KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(SP == 0 && sl_action_latched(SL_ACT_SPRINT) == 0, "a press while disabled -> nothing latched", st());
    sl_settings_set(SL_SET_SPRINT_ENABLED, 1); STEP();
    ck(SP == 0, "sprint_enabled on again without a press -> still OFF (no resumed sprint)", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP(); KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(SP == 1, "fresh press -> ON again", st());
    printf("\n== SPRINT TOGGLE: menu and watch isolation, both directions ==\n");
    stub_menu = 1; STEP();
    ck(act_on == 0 && sl_action_latched(SL_ACT_SPRINT) == 1, "watch opens -> latch kept", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP(); KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(sl_action_latched(SL_ACT_SPRINT) == 1, "Shift press in the watch -> no flip", st());
    stub_menu = 0; STEP();
    ck(SP == 1 && SPP == 0, "watch closed -> ON, no edge", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP();
    ck(SP == 0, "fresh press -> OFF", st());
    stub_menu = 1; STEP();
    KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    stub_menu = 0; STEP();
    ck(SP == 0 && SPP == 0, "held into the watch, released there, closed -> OFF, no edge", st());
    stub_menu = 1; STEP();
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 1); STEP();
    stub_menu = 0; STEP();
    ck(SP == 0 && SPP == 0, "L3 pressed in the watch, closed held -> no edge, OFF", st());
    STEP(); ck(SP == 0, "L3 still held -> OFF", st());
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 0); STEP();
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 1); STEP();
    ck(SP == 1 && SPP == 1, "L3 released and pressed afresh -> ON", st());
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 0); STEP();
    printf("\n== SPRINT: mode change at runtime ==\n");
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP();
    ck(SP == 0, "Shift press -> OFF (was ON)", st());
    sl_settings_set(SL_SET_SPRINT_MODE, SL_ACTION_MODE_HOLD); STEP();
    ck(SP == 1 && sl_action_latched(SL_ACT_SPRINT) == 0, "TOGGLE -> HOLD with Shift held -> held (the level)", st());
    sl_settings_set(SL_SET_SPRINT_MODE, SL_ACTION_MODE_TOGGLE); STEP();
    ck(SP == 0 && SPP == 0, "HOLD -> TOGGLE with Shift held -> OFF, no edge", st());
    KEY(SDL_SCANCODE_LSHIFT, 0); STEP(); KEY(SDL_SCANCODE_LSHIFT, 1); STEP();
    ck(SP == 1 && SPP == 1, "release + fresh press -> ON", st());
    KEY(SDL_SCANCODE_LSHIFT, 0); STEP();

    /* ---- resets ---------------------------------------------------------- */
    printf("\n== resets: a new stage (sl_action_latch_reset) and a focus loss (sl_action_reset) ==\n");
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1 && SP == 1 && sl_action_latched(SL_ACT_CROUCH) == 1 && sl_action_latched(SL_ACT_SPRINT) == 1, "both latched ON, Ctrl still held", st());
    sl_action_latch_reset(); STEP();
    ck(CR == 0 && SP == 0 && CRP == 0 && sl_action_latched(SL_ACT_CROUCH) == 0 && sl_action_latched(SL_ACT_SPRINT) == 0,
       "new stage -> both OFF; the held Ctrl is not a fresh press", st());
    STEP(); ck(CR == 0, "Ctrl still held -> OFF", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP(); KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1, "release + fresh press -> ON", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP(); KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(CR == 1 && SP == 1, "both ON again", st());
    sl_input_live_focus(0); sl_input_live_focus(1); sl_input_live_click(SDL_BUTTON_LEFT, 1); STEP();
    ck(CR == 0 && SP == 0 && sl_action_latched(SL_ACT_CROUCH) == 0 && sl_action_latched(SL_ACT_SPRINT) == 0,
       "focus loss -> both OFF (no stuck crouch or sprint)", st());
    ck(sl_settings_get(SL_SET_CROUCH_MODE) == 1 && sl_settings_get(SL_SET_SPRINT_MODE) == 1, "the modes survive both resets (they are settings, the latches are not)", "");

    /* ---- remap ----------------------------------------------------------- */
    printf("\n== remap: the latch belongs to the action ==\n");
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 1, "Ctrl -> ON", st());
    sl_bindings_source_parse("key:C", &s);
    sl_bindings_set(SL_ACT_CROUCH, 0, 0, &s, &from); STEP();
    ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_CROUCH, 0, 0), t, 32), "key:C") && CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0,
       "CROUCH rebound to C -> the latch is dropped with the old source", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 0, "Ctrl (no longer bound) -> nothing", st());
    KEY(SDL_SCANCODE_C, 1); STEP();
    ck(CR == 1 && CRP == 1, "C press -> ON", st());
    KEY(SDL_SCANCODE_C, 0); STEP(); ck(CR == 1, "C release -> ON", st());
    KEY(SDL_SCANCODE_C, 1); STEP(); KEY(SDL_SCANCODE_C, 0); STEP();
    ck(CR == 0, "C again -> OFF", st());
    PADB(SDL_CONTROLLER_BUTTON_B, 1); STEP(); PADB(SDL_CONTROLLER_BUTTON_B, 0); STEP();
    ck(CR == 1, "pad B (still bound) -> ON: the same latch as C", st());
    sl_bindings_source_parse("pad:X", &s);
    sl_bindings_set(SL_ACT_SPRINT, 1, 0, &s, &from); STEP();
    ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_SPRINT, 1, 0), t, 32), "pad:X") && CR == 1,
       "SPRINT's pad slot rebound to X -> CROUCH's latch untouched", st());
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 1); STEP(); PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 0); STEP();
    ck(SP == 0, "pad L3 (no longer SPRINT) -> nothing", st());
    PADB(SDL_CONTROLLER_BUTTON_X, 1); STEP(); PADB(SDL_CONTROLLER_BUTTON_X, 0); STEP();
    ck(SP == 1, "pad X press / release -> SPRINT ON", st());
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP(); KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(SP == 0, "Shift (the keyboard slot, still bound) -> OFF: the same latch as X", st());
    sl_bindings_reset_defaults(); STEP();
    ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_CROUCH, 0, 0), t, 32), "key:LCTRL")
       && !strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_SPRINT, 1, 0), t, 32), "pad:LS")
       && CR == 0 && SP == 0,
       "RESET DEFAULTS -> Ctrl / L3 again, both latches dropped", st());
    KEY(SDL_SCANCODE_C, 1); STEP(); KEY(SDL_SCANCODE_C, 0); STEP();
    ck(CR == 0, "C (no longer bound) -> nothing", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 1, "Ctrl -> ON again", st());
    PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 1); STEP(); PADB(SDL_CONTROLLER_BUTTON_LEFTSTICK, 0); STEP();
    ck(SP == 1, "L3 -> SPRINT ON again", st());
    ck(sl_settings_get(SL_SET_CROUCH_MODE) == 1 && sl_settings_get(SL_SET_SPRINT_MODE) == 1, "RESET DEFAULTS leaves the modes alone (bindings only)", "");

    /* ---- negatives ------------------------------------------------------- */
    printf("\n== negatives: the analog tuning, the mouse, the d-pad and the bumpers under both TOGGLE modes ==\n");
    pad_axes(0, 0, 16384, 0); STEP();
    ck(ch_turn == 28 && ch_pitch == 0 && CR == 1 && SP == 1, "RX 16384 -> turn 28 (the 04b92554 channel), the latches untouched", st());
    pad_axes(0, 0, 0, 0); STEP();
    stub_dx = 40; STEP();
    ck(ml_on == 1 && ml_yaw > 5.99f && ml_yaw < 6.01f, "mouse dx 40 -> 6.00 degrees", st());
    PADB(SDL_CONTROLLER_BUTTON_DPAD_UP, 1); STEP();
    ck((act_held & (1u << ACT_ZOOMIN)) != 0 && CR == 1, "d-pad up -> ZOOM IN held (a level), CROUCH untouched", st());
    PADB(SDL_CONTROLLER_BUTTON_DPAD_UP, 0); STEP();
    PADB(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 1); STEP();
    ck((act_held & (1u << ACT_FIRE)) != 0 && (act_held & (1u << ACT_WNEXT)) == 0 && (act_held & (1u << ACT_ZOOMIN)) == 0,
       "RB on foot -> FIRE (2026-09-21: the bumpers mirror the triggers)", st());
    PADB(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 0); STEP();
    stub_scoped = 1; PADB(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 1); STEP();
    ck((act_held & (1u << ACT_FIRE)) != 0 && (act_held & (1u << ACT_ZOOMIN)) == 0, "RB scoped -> STILL FIRE", st());
    PADB(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 0); stub_scoped = 0; STEP();
    ck(CR == 1 && SP == 1 && sl_action_latched(SL_ACT_CROUCH) == 1 && sl_action_latched(SL_ACT_SPRINT) == 1,
       "after all of it: both latches still ON", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    KEY(SDL_SCANCODE_LSHIFT, 1); STEP(); KEY(SDL_SCANCODE_LSHIFT, 0); STEP();
    ck(CR == 0 && SP == 0, "one press each -> both OFF", st());

    /* ---- the file ---------------------------------------------------------- */
    {
        char text[4096]; size_t n = 0;
        f = fopen(path, "r");
        if (f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); }
        text[n] = '\0';
        ck(strstr(text, "crouch_mode=1\n") != NULL && strstr(text, "sprint_mode=1\n") != NULL && strstr(text, "sprint_enabled=1\n") != NULL,
           "the file holds crouch_mode=1 sprint_mode=1 sprint_enabled=1 (the modes persist; no latch is written)", "");
        ck(strstr(text, "latch") == NULL, "nothing about a latch in the file", "");
    }

    remove(path);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
#undef CR
#undef SP
#undef CRP
#undef SPP
#undef KEY
#undef PADB
#undef STEP
}

/* THE AIM CONTROLS (v0.6.1, INPUTTEST_CASE=aim-controls), its own process for
 * the reason every other case here has one: the settings store is a once-only
 * singleton and read_env runs once per process.
 *
 * WHAT IS UNDER TEST. Two halves of one rule - while the player is in sights,
 * the keyboard controls that strafe and move back outside aim lean him and
 * crouch him instead:
 *
 *   A / D  ->  the N64 d-pad left / right bits in the published button word,
 *              which is what Rare's own rLeanLeft / rLeanRight are derived
 *              from while aiming (bondview2.c:5624-5628). Asserted on the
 *              BUTTON WORD, which is the whole of what this layer hands the
 *              game, and the thing the .input recorder writes.
 *   S      ->  an extra source of the CROUCH ACTION, so the release, the
 *              HOLD / TOGGLE mode and the player's own CROUCH binding are the
 *              action layer's and not a second mechanism (sl_action.h, THE
 *              AIM ROW).
 *
 * THE LAUNCHER REMAP is asserted first and end to end, because a label change
 * is not a remap: a bind. line in a scratch config is LOADED by the registry,
 * then the remapped key is shown to drive the CROUCH action and the default
 * key to do nothing, then a write through the registry's own setter - the call
 * the launcher's BINDINGS page makes - is shown to reach the FILE and to
 * survive a reload. The UI path is Launcher > BINDINGS > CROUCH; this asserts
 * the model under it, which is the same model both in-game editors use.
 *
 * NEGATIVE CONTROLS, each of which fails on an implementation the review
 * explicitly warned about:
 *   - releasing S alone while still aiming must drop CROUCH. A raw aim +
 *     C-down synthesis passes the press and fails this, because the cartridge
 *     raises Bond from C-UP and not from the release of C-down.
 *   - leaving aim with S held must drop CROUCH, for the same reason.
 *   - no C BUTTON may ever be raised, which is what keeps the keyboard's
 *     reachable code paths from growing.
 *   - out of aim, A / S / D must publish their channels and NO button bit.
 *   - a pad source bound by hand to MOVE BACK or STRAFE LEFT must do neither.
 */
static int case_aim_controls(void)
{
    static char env_cfg[600];
    char path[512], t[32], text[8192];
    const char *tmpdir = getenv("TEMP");
    const char *scratch = getenv("INPUTTEST_SCRATCH");
    int own_temp = 0;
    FILE *f;
    sl_bind_source s;
    int from;
    size_t n;
#define CR  ((act_held >> ACT_CROUCH) & 1u)
#define CRP (act_pulse[ACT_CROUCH])
#define MB  ((act_held >> ACT_MOVE_B) & 1u)
#define LEAN_L ((out_b & SL_BTN_DLEFT)  != 0)
#define LEAN_R ((out_b & SL_BTN_DRIGHT) != 0)
#define ANY_C  ((out_b & (SL_BTN_CLEFT | SL_BTN_CRIGHT)) != 0)
#define KEY(sc, v) (stub_keys[sc] = (Uint8) (v))
#define PADB(b, v) (stub_padb[b] = (Uint8) (v))
#define STEP() do { act_clear(); poll(); } while (0)

    /* THE SCRATCH CONFIG, per invocation and never shared. INPUTTEST_SCRATCH
     * names a directory the wrapper created for THIS run, so every file the run
     * writes stays under that run's own folder and is kept there as evidence.
     * Without the variable the name carries the process id instead, so two
     * concurrent runs still cannot collide. Either way the file must NOT
     * already exist: a path that was there before this process started belongs
     * to something else and is neither deleted nor overwritten, and the only
     * file removed at the end is the one this invocation created, only in the
     * fallback, where there is no run folder to leave it in. */
    if (scratch != NULL && scratch[0] != '\0') {
        snprintf(path, sizeof path, "%s\\aim-controls-config.ini", scratch);
    } else {
        if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
        snprintf(path, sizeof path, "%s\\sl_inputtest_aimcontrols-%lu.ini",
                 tmpdir, (unsigned long) _getpid());
        own_temp = 1;
    }
    f = fopen(path, "r");
    if (f != NULL) {
        fclose(f);
        fprintf(stderr, "inputtest: aim-controls: %s already exists; refusing to "
                        "touch a file this run did not create\n", path);
        return 2;
    }
    /* The config a player who remapped CROUCH in the launcher would have. V is
     * chosen because it is bound to nothing by default, so the assertion that
     * it drives CROUCH cannot pass for another reason. */
    f = fopen(path, "w");
    if (f == NULL) {
        fprintf(stderr, "inputtest: aim-controls: cannot write %s\n", path);
        return 2;
    }
    fputs("version=1\ncrouch_mode=0\nbind.crouch.kbm.1=key:V\n", f);
    fclose(f);
    snprintf(env_cfg, sizeof env_cfg, "SL_CONFIG=%s", path);
    putenv(env_cfg);

    printf("\n== THE AIM CONTROLS (v0.6.1): the launcher's CROUCH remap, then A / S / D while aiming ==\n");
    sl_settings_init();
    sl_bindings_reload();
    ck(sl_settings_active(), "the scratch store is active", path);

    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;
    sl_input_live_focus(1);
    sl_input_live_click(SDL_BUTTON_LEFT, 1);
    stub_menu = 0; stub_aim = 0; stub_style = 0; stub_scoped = 0; stub_in_tank = 0;
    reset(); poll();
    memset(stub_keys, 0, sizeof stub_keys);
    STEP();

    /* ---- the launcher's CROUCH remap, end to end ------------------------ */
    printf("\n== Launcher > BINDINGS > CROUCH: the remap LOADS, DRIVES the action, and the default key does not ==\n");
    ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_CROUCH, SL_BIND_KBM, 0), t, 32), "key:V"),
       "bind.crouch.kbm.1=key:V in the config -> the registry's slot is V", t);
    ck(sl_bindings_is_default(SL_ACT_CROUCH, SL_BIND_KBM, 0) == 0
       && !strcmp(sl_bindings_source_token(sl_bindings_default(SL_ACT_CROUCH, SL_BIND_KBM, 0), t, 32), "key:LCTRL"),
       "the slot is not at its default, and the compiled default is still LCTRL", t);
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 0 && CRP == 0, "the DEFAULT key (Ctrl) after the remap -> no CROUCH", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    KEY(SDL_SCANCODE_V, 1); STEP();
    ck(CR == 1 && CRP == 1, "the REMAPPED key (V) -> CROUCH held, one edge: the remap drives the game action", st());
    STEP(); ck(CR == 1 && CRP == 0, "V held -> held, no edge", st());
    KEY(SDL_SCANCODE_V, 0); STEP();
    ck(CR == 0, "V released -> not held (HOLD mode)", st());
    /* The launcher's own write path: sl_bindings_set, the call bind_slot makes
     * in tools/windows/launcher/sightline_launcher.c. */
    printf("\n== the launcher's own write path: sl_bindings_set -> the FILE -> a reload ==\n");
    ck(sl_bindings_source_parse("key:B", &s) == 1, "key:B parses as a source", "");
    ck(sl_bindings_set(SL_ACT_CROUCH, SL_BIND_KBM, 0, &s, &from) == 1 && from < 0,
       "sl_bindings_set(CROUCH, kbm, 1, key:B) changed something and stole nothing", "");
    n = 0; f = fopen(path, "r");
    if (f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); }
    text[n] = '\0';
    ck(strstr(text, "bind.crouch.kbm.1=key:B\n") != NULL,
       "the config now holds bind.crouch.kbm.1=key:B (the write reached the file)", "");
    ck(strstr(text, "key:V") == NULL, "and no longer holds key:V", "");
    sl_bindings_reload(); STEP();
    ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_CROUCH, SL_BIND_KBM, 0), t, 32), "key:B"),
       "after a reload (what a restart does) the slot is still B: the remap PERSISTS", t);
    KEY(SDL_SCANCODE_V, 1); STEP();
    ck(CR == 0, "V (the previous remap) -> nothing", st());
    KEY(SDL_SCANCODE_V, 0); STEP();
    KEY(SDL_SCANCODE_B, 1); STEP();
    ck(CR == 1 && CRP == 1, "B -> CROUCH held after the reload", st());
    KEY(SDL_SCANCODE_B, 0); STEP();
    /* Back to the compiled default for the rest of the case, so every
     * assertion below is made against the shipped table. */
    sl_bindings_reset_defaults(); STEP();
    ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_CROUCH, SL_BIND_KBM, 0), t, 32), "key:LCTRL"),
       "RESET DEFAULTS -> CROUCH is LCTRL again", t);

    /* ---- out of aim: nothing changes ------------------------------------ */
    printf("\n== OUT OF AIM: A / S / D are movement and NOTHING else ==\n");
    KEY(SDL_SCANCODE_A, 1); STEP();
    ck(ch_strafe == -70 && ch_walk == 0 && !LEAN_L && !LEAN_R && !ANY_C && CR == 0,
       "A out of aim -> strafe -70, no button bit, no crouch", st());
    KEY(SDL_SCANCODE_A, 0); KEY(SDL_SCANCODE_D, 1); STEP();
    ck(ch_strafe == 70 && !LEAN_L && !LEAN_R && !ANY_C && CR == 0,
       "D out of aim -> strafe +70, no button bit, no crouch", st());
    KEY(SDL_SCANCODE_D, 0); KEY(SDL_SCANCODE_S, 1); STEP();
    ck(ch_walk == -70 && MB == 1 && CR == 0 && CRP == 0 && !LEAN_L && !LEAN_R,
       "S out of aim -> walk -70, MOVE BACK held, NO crouch", st());
    KEY(SDL_SCANCODE_S, 0); STEP();
    KEY(SDL_SCANCODE_A, 1); KEY(SDL_SCANCODE_D, 1); STEP();
    ck(ch_strafe == 0 && !LEAN_L && !LEAN_R, "A+D out of aim -> strafe 0, no bits", st());
    KEY(SDL_SCANCODE_A, 0); KEY(SDL_SCANCODE_D, 0); STEP();

    /* ---- the aim lean --------------------------------------------------- */
    printf("\n== AIMING: A leans left, D leans right, and neither moves ==\n");
    stub_aim = 1; STEP();
    ck(!LEAN_L && !LEAN_R, "aiming with nothing held -> no lean", st());
    KEY(SDL_SCANCODE_A, 1); STEP();
    ck(LEAN_L && !LEAN_R && !ANY_C && ch_strafe == 0 && ch_walk == 0,
       "aiming + A -> d-pad LEFT only, no C button, no strafe (aim withholds the channels)", st());
    STEP(); ck(LEAN_L && !LEAN_R, "aiming + A held -> still leaning left (a level, not an edge)", st());
    KEY(SDL_SCANCODE_A, 0); STEP();
    ck(!LEAN_L && !LEAN_R, "A released while still aiming -> no lean", st());
    KEY(SDL_SCANCODE_D, 1); STEP();
    ck(LEAN_R && !LEAN_L && !ANY_C && ch_strafe == 0,
       "aiming + D -> d-pad RIGHT only, no C button, no strafe", st());
    KEY(SDL_SCANCODE_A, 1); STEP();
    ck(LEAN_L && LEAN_R,
       "aiming + A and D -> BOTH bits, so the game's own left-wins rule decides", st());
    KEY(SDL_SCANCODE_D, 0); STEP();
    ck(LEAN_L && !LEAN_R, "D released, A still held -> leaning left", st());
    printf("\n== AIM TRANSITIONS with A held: nothing sticks ==\n");
    stub_aim = 0; STEP();
    ck(!LEAN_L && !LEAN_R && ch_strafe == -70,
       "aim OFF with A still held -> no lean, and A is strafe again on the same poll", st());
    stub_aim = 1; STEP();
    ck(LEAN_L && ch_strafe == 0, "aim ON with A already held -> leaning left (a level needs no fresh press)", st());
    stub_menu = H_MENU_WATCH; STEP();
    ck(!LEAN_L && !LEAN_R, "the watch opens while aiming with A held -> no lean bit published", st());
    stub_menu = H_MENU_FRONT; STEP();
    ck(!LEAN_L && !LEAN_R, "the front end, likewise -> no lean bit", st());
    stub_menu = 0; STEP();
    ck(LEAN_L, "the menu closes with A still held -> leaning again", st());
    sl_input_live_focus(0); memset(stub_keys, 0, sizeof stub_keys); STEP();
    ck(!LEAN_L && !LEAN_R, "focus lost (SDL releases the keys) -> no lean bit", st());
    sl_input_live_focus(1); sl_input_live_click(SDL_BUTTON_LEFT, 1); STEP();
    ck(!LEAN_L && !LEAN_R, "focus regained with nothing held -> still no lean (there is no latch to stick)", st());
    printf("\n== the aim lean follows the player's own STRAFE binding, and refuses in the tank ==\n");
    ck(sl_bindings_source_parse("key:J", &s) == 1, "key:J parses", "");
    (void) sl_bindings_set(SL_ACT_STRAFE_LEFT, SL_BIND_KBM, 0, &s, &from);
    STEP();
    KEY(SDL_SCANCODE_A, 1); STEP();
    ck(!LEAN_L && ch_strafe == 0, "STRAFE LEFT remapped to J: aiming + A -> no lean (A is bound to nothing)", st());
    KEY(SDL_SCANCODE_A, 0); KEY(SDL_SCANCODE_J, 1); STEP();
    ck(LEAN_L && !LEAN_R, "aiming + J -> leaning left: the lean is the ACTION's, not the letter's", st());
    stub_in_tank = 1; STEP();
    ck(!LEAN_L && !LEAN_R,
       "in the tank, aiming + J -> NO bit (there the pair turns the turret and no lean is consumed)", st());
    stub_in_tank = 0; STEP();
    ck(LEAN_L, "out of the tank again -> leaning left", st());
    KEY(SDL_SCANCODE_J, 0); STEP();
    sl_bindings_reset_defaults(); STEP();

    /* ---- the aim crouch, HOLD ------------------------------------------- */
    printf("\n== AIMING: S crouches, through the CROUCH ACTION (HOLD) ==\n");
    ck(sl_settings_get(SL_SET_CROUCH_MODE) == SL_ACTION_MODE_HOLD, "CROUCH MODE is HOLD", "");
    KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 1 && CRP == 1 && MB == 1 && ch_walk == 0 && !LEAN_L && !LEAN_R,
       "aiming + S -> CROUCH held with one edge, MOVE BACK still held, no walk, no lean", st());
    STEP(); ck(CR == 1 && CRP == 0, "aiming + S held -> held, no second edge", st());
    KEY(SDL_SCANCODE_S, 0); STEP();
    ck(CR == 0 && CRP == 0,
       "S RELEASED ALONE while still aiming -> CROUCH NOT held (a raw aim + C-down would stick here)", st());
    KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 1, "aiming + S again -> held", st());
    stub_aim = 0; STEP();
    ck(CR == 0 && ch_walk == -70,
       "AIM RELEASED with S still held -> CROUCH NOT held, and S walks back on the same poll", st());
    stub_aim = 1; STEP();
    ck(CR == 1, "aim ON again with S still held -> crouching (HOLD follows the level, as Rare's crouchDown does)", st());
    stub_menu = H_MENU_WATCH; STEP();
    ck(act_on == 0, "the watch opens -> the actions are unpublished", st());
    stub_menu = 0; KEY(SDL_SCANCODE_S, 0); STEP();
    ck(CR == 0, "the watch closes and S is released -> not crouching", st());
    printf("\n== the bound CROUCH control is UNTOUCHED and independent ==\n");
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1 && CRP == 1, "aiming + the bound Ctrl -> CROUCH held", st());
    KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 1 && CRP == 0, "S pressed too -> still held, no new edge (one action, two sources)", st());
    KEY(SDL_SCANCODE_S, 0); STEP();
    ck(CR == 1, "S released, Ctrl still held -> STILL crouching: S never replaced the bound control", st());
    KEY(SDL_SCANCODE_S, 1); STEP();
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 1, "Ctrl released, S still held while aiming -> still crouching", st());
    KEY(SDL_SCANCODE_S, 0); STEP();
    ck(CR == 0, "both released -> not crouching", st());
    stub_aim = 0; STEP();
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1, "OUT of aim the bound Ctrl still crouches, exactly as before", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    printf("\n== the aim crouch follows the player's own MOVE BACK binding ==\n");
    ck(sl_bindings_source_parse("key:K", &s) == 1, "key:K parses", "");
    (void) sl_bindings_set(SL_ACT_MOVE_BACK, SL_BIND_KBM, 0, &s, &from);
    stub_aim = 1; STEP();
    KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 0, "MOVE BACK remapped to K: aiming + S -> no crouch", st());
    KEY(SDL_SCANCODE_S, 0); KEY(SDL_SCANCODE_K, 1); STEP();
    ck(CR == 1 && MB == 1, "aiming + K -> crouching: the aim row is the ACTION's", st());
    KEY(SDL_SCANCODE_K, 0); STEP();
    sl_bindings_reset_defaults(); STEP();

    /* ---- the aim crouch, TOGGLE ----------------------------------------- */
    printf("\n== AIMING: S under CROUCH MODE = TOGGLE behaves as the bound control does ==\n");
    sl_settings_set(SL_SET_CROUCH_MODE, SL_ACTION_MODE_TOGGLE); STEP();
    ck(CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0, "TOGGLE set -> OFF", st());
    KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 1 && sl_action_latched(SL_ACT_CROUCH) == 1, "aiming, S press -> ON (latched), as Ctrl would", st());
    KEY(SDL_SCANCODE_S, 0); STEP();
    ck(CR == 1, "S released -> still ON: release never toggles, as for the bound control", st());
    KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0, "second S press -> OFF", st());
    KEY(SDL_SCANCODE_S, 0); STEP();
    KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 1, "S press -> ON", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 1 && CRP == 0 && sl_action_latched(SL_ACT_CROUCH) == 1,
       "Ctrl pressed while S is still held -> no new edge, no flip (one action, one level)", st());
    KEY(SDL_SCANCODE_LCTRL, 0); KEY(SDL_SCANCODE_S, 0); STEP();
    ck(CR == 1, "both released -> still ON", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP();
    ck(CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0,
       "the bound Ctrl pressed afresh -> OFF: ONE latch, flipped by either source", st());
    KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    printf("\n== TOGGLE, aim entered with S ALREADY held: no fresh press, so no flip ==\n");
    stub_aim = 0; STEP();
    ck(CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0, "out of aim, nothing held -> OFF", st());
    KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 0 && ch_walk == -70, "out of aim, S held -> walking back, not crouching", st());
    stub_aim = 1; STEP();
    ck(CR == 0 && sl_action_latched(SL_ACT_CROUCH) == 0,
       "aim ON with S already held -> NO flip (TOGGLE wants a release and a fresh press)", st());
    STEP(); ck(CR == 0, "S still held -> still OFF", st());
    KEY(SDL_SCANCODE_S, 0); STEP(); KEY(SDL_SCANCODE_S, 1); STEP();
    ck(CR == 1, "released and pressed afresh while aiming -> ON", st());
    KEY(SDL_SCANCODE_S, 0); STEP();
    printf("\n== TOGGLE: a latch set while aiming is NOT dropped by leaving aim (it is the action's) ==\n");
    ck(CR == 1, "latched ON", st());
    stub_aim = 0; STEP();
    ck(CR == 1 && sl_action_latched(SL_ACT_CROUCH) == 1,
       "aim OFF -> the latch stands, exactly as a latch set by the bound control does", st());
    KEY(SDL_SCANCODE_LCTRL, 1); STEP(); KEY(SDL_SCANCODE_LCTRL, 0); STEP();
    ck(CR == 0, "the bound control clears it out of aim", st());
    sl_action_latch_reset();
    sl_settings_set(SL_SET_CROUCH_MODE, SL_ACTION_MODE_HOLD); STEP();

    /* ---- the controller ------------------------------------------------- */
    printf("\n== THE CONTROLLER is untouched: no preset binds the movement rows, and a hand-bound pad source raises neither ==\n");
    pad_attach(SDL_CONTROLLER_TYPE_XBOXONE);
    stub_aim = 1; STEP();
    {
        int a, sl, bound = 0;
        for (a = 0; a < SL_ACT_COUNT; a++) {
            if (a != SL_ACT_MOVE_FORWARD && a != SL_ACT_MOVE_BACK
                && a != SL_ACT_STRAFE_LEFT && a != SL_ACT_STRAFE_RIGHT)
                continue;
            for (sl = 0; sl < SL_BIND_SLOTS; sl++)
                if (sl_bindings_get(a, SL_BIND_PAD, sl)->kind != SL_SRC_NONE)
                    bound++;
        }
        ck(bound == 0, "the shipped PAD table binds NO movement row, so no controller can reach the aim rows by default", st());
    }
    {
        int b, leaked = 0;
        for (b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++) {
            memset(stub_padb, 0, sizeof stub_padb);
            stub_padb[b] = 1;
            STEP();
            if (LEAN_L || LEAN_R || ANY_C) leaked = b + 1;
        }
        memset(stub_padb, 0, sizeof stub_padb); STEP();
        ck(leaked == 0, "aiming, every pad button in turn -> no lean bit and no C button from the keyboard path", st());
    }
    ck(sl_bindings_source_parse("pad:Y", &s) == 1, "pad:Y parses", "");
    (void) sl_bindings_set(SL_ACT_MOVE_BACK, SL_BIND_PAD, 0, &s, &from);
    STEP();
    PADB(SDL_CONTROLLER_BUTTON_Y, 1); STEP();
    ck(MB == 1 && CR == 0,
       "pad Y bound by hand to MOVE BACK, aiming -> MOVE BACK held but NO crouch: the aim row reads keyboard levels only", st());
    PADB(SDL_CONTROLLER_BUTTON_Y, 0); STEP();
    ck(sl_bindings_source_parse("pad:DPAD_LEFT", &s) == 1, "pad:DPAD_LEFT parses", "");
    (void) sl_bindings_set(SL_ACT_STRAFE_LEFT, SL_BIND_PAD, 0, &s, &from);
    STEP();
    PADB(SDL_CONTROLLER_BUTTON_DPAD_LEFT, 1); STEP();
    ck(!LEAN_L && !LEAN_R,
       "pad d-pad left bound by hand to STRAFE LEFT, aiming -> no lean bit emitted by this layer", st());
    PADB(SDL_CONTROLLER_BUTTON_DPAD_LEFT, 0); STEP();
    sl_bindings_reset_defaults(); STEP();

    /* ---- the keyboard's own arrow keys, unchanged ----------------------- */
    printf("\n== the ARROW keys still carry the d-pad, aiming or not (this change added no new reachability) ==\n");
    stub_aim = 0; KEY(SDL_SCANCODE_LEFT, 1); STEP();
    ck(LEAN_L && !ANY_C, "Left arrow out of aim -> d-pad LEFT, as before", st());
    stub_aim = 1; STEP();
    ck(LEAN_L && !ANY_C, "Left arrow while aiming -> d-pad LEFT, as before", st());
    KEY(SDL_SCANCODE_LEFT, 0); STEP();
    ck(!LEAN_L, "Left arrow released -> gone", st());

    /* Only the fallback file is removed, and only because this invocation
     * created it (its prior absence was asserted above). A config under
     * INPUTTEST_SCRATCH is left in the run folder as evidence. */
    if (own_temp) remove(path);
    printf("\nscratch config: %s\n", path);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
#undef CR
#undef CRP
#undef MB
#undef LEAN_L
#undef LEAN_R
#undef ANY_C
#undef KEY
#undef PADB
#undef STEP
}

/* SPRINT ACROSS A DIRECTION CHANGE (#42, INPUTTEST_CASE=sprint-transition).
 *
 * The property under test is "no faster, and never back to normal speed while
 * Shift is held". That is a statement about EVERY TICK OF A TRANSITION, not
 * about a static key combination, and it is the one shape the HOLD identity
 * table above never drives: there Shift is pressed and released around a
 * fixed set of keys, whereas the reported symptom is Shift held CONTINUOUSLY
 * while a second direction key is added and taken away again.
 *
 * MEASURED here, from production objects: the real translation layer
 * (src/platform/sl_input.c, sl_action.c, sl_bindings.c, sl_settings.c)
 * publishes, once per poll, the four movement channels and the SPRINT action
 * level. Those two ARE the input half of the movement seam in
 * bondviewProcessInput, so an intermittent sprint would have to show up as a
 * transient in one of them - a dropped SPRINT level, a dropped publish, or a
 * channel that is briefly something other than the square's +/-70.
 *
 * DERIVED, and labelled as such wherever it is used: seam_speed below is a
 * MODEL of the seam's cap rule, not the seam. The rule sits inside
 * bondviewProcessInput, which needs the whole game and cannot be linked into
 * this harness, so the model restates it. tools/windows/inputtest.ps1 pins the
 * production rule's expressions against this model before building, so the two
 * cannot drift apart silently. What the model buys is the ability to say what
 * the measured per-tick channels MEAN for speed, at several points of Rare's
 * run-up, without a windowed play-through.
 *
 * THE RUN-UP is the boost parameter, not a wall-clock ramp: speedboost is the
 * cartridge's own forward run-up, and the cap uses THIS tick's value, so the
 * three boosts below are the start of the run-up, a mid point, and the stable
 * top speed. The property has to hold at each of them separately.
 *
 * WHAT THIS CASE CANNOT SETTLE, stated so no reader mistakes its scope: it is
 * NOT a displacement measurement. Nothing here samples Bond's position, so a
 * hitch that lives below the two scalars - the head animation's root motion,
 * the collision step, a frame-pacing effect - would pass every check in it.
 * Sampling displacement needs the game, and the game needs BOTH live keyboard
 * channels and an active settings store. Until the action sidecar existed a
 * recorded replay supplied neither for sprint: the movement sidecar restored
 * the four channels, but the ACTION held mask that carries SPRINT had no
 * recorder, so no recording could replay a held Shift. That is what the
 * SL_ACT sidecar in sl_ultra_shim.c is for; displacement is measured there,
 * not here. This case remains the input-continuity witness and is deliberately
 * kept to its own scope. */
#define SEAM_Q 1.08f        /* SL_SPRINT_Q, bondview2.c */

/* The seam's world magnitude in forward units, and whether it scaled.
 * Mirrors, in order: the two per-axis clamps, `speedforwards *= 1.08f`,
 * `speedforwards *= speedboost`, then the sl_req / sl_cap / sl_r block. */
static float seam_speed(int walk, int strafe, float boost, int held, int live,
                        int *applied)
{
    float f = (float) walk / 70.0f;
    float s = (float) strafe / 70.0f;
    float fmax, req, cap;

    if (f >  1.0f) f =  1.0f;
    if (f < -1.0f) f = -1.0f;
    if (s >  1.0f) s =  1.0f;
    if (s < -1.0f) s = -1.0f;
    f *= 1.08f;
    f *= boost;

    if (applied) *applied = 0;
    fmax = 1.08f * boost;
    req  = sqrtf(f * f + (s * SEAM_Q) * (s * SEAM_Q));
    cap  = sqrtf(fmax * fmax + SEAM_Q * SEAM_Q);
    if (held && live && req > 0.0f && req < cap) {
        float r = cap / req;
        f *= r;
        s *= r;
        if (applied) *applied = 1;
    }
    return sqrtf(f * f + (s * SEAM_Q) * (s * SEAM_Q));
}

static int case_sprint_transition(void)
{
    static char env_cfg[600];
    char path[512];
    const char *tmpdir = getenv("TEMP");
    FILE *f;
    const float boosts[3] = { 1.00f, 1.10f, 1.25f };
    float cap[3], plain[3];
    int b, tick = 0, held_ticks = 0, drops = 0, excess = 0, pulses = 0;
    const char *seq = "";
#define SP  ((act_held >> ACT_SPRINT) & 1u)
#define SPP (act_pulse[ACT_SPRINT])
#define KEY(sc, v) (stub_keys[sc] = (Uint8) (v))

    if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
    snprintf(path, sizeof path, "%s\\sl_inputtest_sprinttrans.ini", tmpdir);
    remove(path);
    f = fopen(path, "w");
    if (f) {
        fputs("version=1\nsprint_enabled=1\n", f);
        fclose(f);
    }
    snprintf(env_cfg, sizeof env_cfg, "SL_CONFIG=%s", path);
    putenv(env_cfg);

    printf("\n== SPRINT ACROSS A DIRECTION CHANGE (#42): Shift held throughout\n"
           "   channels and the SPRINT level are MEASURED; speed is DERIVED from the\n"
           "   seam model and is not a displacement measurement ==\n");
    sl_settings_init();
    sl_bindings_reload();
    ck(sl_settings_active() && sl_settings_get(SL_SET_SPRINT_ENABLED) == 1
       && sl_settings_get(SL_SET_SPRINT_MODE) == SL_ACTION_MODE_HOLD,
       "the store is active with Sprint ON in HOLD mode", path);

    for (b = 0; b < 3; b++) {
        cap[b]   = sqrtf(1.08f * boosts[b] * 1.08f * boosts[b] + SEAM_Q * SEAM_Q);
        plain[b] = seam_speed(70, 0, boosts[b], 0, 1, NULL);
        /* The assertion below is only worth something if the two differ. */
        ck(plain[b] < cap[b] - 0.01f,
           "DERIVED: the un-sprinted straight speed is below the cap (so the check can fail)",
           st());
    }

    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;
    sl_input_live_focus(1);
    sl_input_live_click(SDL_BUTTON_LEFT, 1);
    stub_menu = 0; stub_aim = 0; stub_style = 0; stub_scoped = 0;
    reset(); poll();
    memset(stub_keys, 0, sizeof stub_keys);
    act_clear(); poll();

    printf("  seq tick keys           on SP SPP walk strafe   "
           "derived@1.00 derived@1.10 derived@1.25\n");

/* One poll, one printed row, and the property checked on every boost. A tick
 * inside a Shift-held span must sit exactly on that boost's cap: below it is
 * the reported "back to normal speed", above it is a speed increase nobody
 * asked for. */
#define TICK(label, in_span)                                                  \
    do {                                                                      \
        int bb, ap;                                                           \
        float sp[3];                                                          \
        act_clear(); poll(); tick++;                                          \
        for (bb = 0; bb < 3; bb++)                                            \
            sp[bb] = seam_speed(ch_walk, ch_strafe, boosts[bb], (int) SP,     \
                                ch_on, &ap);                                  \
        printf("  %-3s %4d %-14s %2d %2d %3d %4d %6d   %10.4f %10.4f %10.4f\n",\
               seq, tick, (label), ch_on, (int) SP, SPP, ch_walk, ch_strafe,  \
               sp[0], sp[1], sp[2]);                                          \
        if (in_span) {                                                        \
            held_ticks++;                                                     \
            if (SP != 1u || ch_on != 1) drops++;                              \
            if (SPP) pulses++;                                                \
            for (bb = 0; bb < 3; bb++) {                                      \
                if (sp[bb] < cap[bb] - 0.0005f) drops++;                      \
                if (sp[bb] > cap[bb] + 0.0005f) excess++;                     \
            }                                                                 \
        }                                                                     \
    } while (0)

    /* ---- sequence 1: W+Shift -> W+D+Shift -> W+Shift -------------------- */
    seq = "1";
    KEY(SDL_SCANCODE_W, 1);        TICK("W", 0);
    ck(SP == 0u && ch_walk == 70 && ch_strafe == 0, "1: W alone -> no sprint", st());
    KEY(SDL_SCANCODE_LSHIFT, 1);   TICK("W+Shift", 0);
    ck(SP == 1u && SPP == 1, "1: Shift down -> SPRINT held, one edge", st());
    TICK("W+Shift", 1);
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_D, 1);        TICK("W+D+Shift", 1);   /* the transition */
    TICK("W+D+Shift", 1);
    TICK("W+D+Shift", 1);
    KEY(SDL_SCANCODE_D, 0);        TICK("W+Shift", 1);     /* and back */
    TICK("W+Shift", 1);
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_LSHIFT, 0);   TICK("W", 0);
    ck(SP == 0u && ch_walk == 70, "1: Shift up -> SPRINT released, W still walking", st());
    KEY(SDL_SCANCODE_W, 0);        TICK("-", 0);

    /* ---- sequence 2: the same with A ------------------------------------ */
    seq = "2";
    KEY(SDL_SCANCODE_W, 1); KEY(SDL_SCANCODE_LSHIFT, 1); TICK("W+Shift", 0);
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_A, 1);        TICK("W+A+Shift", 1);
    TICK("W+A+Shift", 1);
    TICK("W+A+Shift", 1);
    KEY(SDL_SCANCODE_A, 0);        TICK("W+Shift", 1);
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_LSHIFT, 0); KEY(SDL_SCANCODE_W, 0); TICK("-", 0);

    /* ---- sequence 3: a diagonal start, then straight -------------------- */
    seq = "3";
    KEY(SDL_SCANCODE_W, 1); KEY(SDL_SCANCODE_D, 1); KEY(SDL_SCANCODE_LSHIFT, 1);
    TICK("W+D+Shift", 0);
    ck(SP == 1u && ch_walk == 70 && ch_strafe == 70,
       "3: a diagonal start with Shift -> SPRINT held, 70/70", st());
    TICK("W+D+Shift", 1);
    TICK("W+D+Shift", 1);
    KEY(SDL_SCANCODE_D, 0);        TICK("W+Shift", 1);
    TICK("W+Shift", 1);
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_W, 0);        TICK("Shift only", 0);
    ck(ch_walk == 0 && ch_strafe == 0,
       "3: keys up with Shift still down -> no motion, and sprint cannot create any", st());
    KEY(SDL_SCANCODE_LSHIFT, 0);   TICK("-", 0);

    /* ---- sequence 4: forward -> PURE SIDEWAYS -> forward ----------------
     * The one transition family where the cap itself moves while Shift stays
     * down, and it is the cartridge's rule rather than the seam's: the
     * forward run-up accumulates only while analogWalk > 60 and is RESET to 0
     * otherwise (bondview2.c, the speedmaxtime60 branch beside the
     * analogWalk / 70 read), so stepping off forward input lets speedboost
     * fall back towards 1 and the cap falls with it - from 1.7288 to 1.5274
     * in the figures printed above. The seam still scales to whatever cap
     * holds on the tick, which is what is asserted here; the cap's own
     * movement is Rare's forward acceleration and is not a sprint defect.
     * What IS asserted about the channels is that a pure strafe is a clean
     * 0 / +/-70 with SPRINT still held - no flicker at either boundary. */
    seq = "4";
    printf("  note: the three derived columns hold boost FIXED, so rows with\n"
           "        walk 0 below show what the cap would be IF the run-up still\n"
           "        held - in the game stepping off forward input resets it, and\n"
           "        the 1.25 column would fall to the 1.00 one.\n");
    KEY(SDL_SCANCODE_W, 1); KEY(SDL_SCANCODE_LSHIFT, 1); TICK("W+Shift", 0);
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_W, 0); KEY(SDL_SCANCODE_D, 1); TICK("D+Shift", 1);
    ck(SP == 1u && ch_walk == 0 && ch_strafe == 70,
       "4: pure sideways with Shift -> SPRINT still held, walk 0 strafe 70", st());
    TICK("D+Shift", 1);
    TICK("D+Shift", 1);
    KEY(SDL_SCANCODE_W, 1); KEY(SDL_SCANCODE_D, 0); TICK("W+Shift", 1);
    ck(SP == 1u && ch_walk == 70 && ch_strafe == 0,
       "4: back to forward with Shift -> SPRINT still held, walk 70 strafe 0", st());
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_LSHIFT, 0); KEY(SDL_SCANCODE_W, 0); TICK("-", 0);

    /* ---- sequence 5: SPRINT ACROSS AN AIM TRANSITION (v0.6.1) -----------
     *
     * The aim controls - A and D leaning, S crouching while in sights - must
     * not touch this property, and two things are asserted here rather than
     * reasoned about:
     *
     *   ACROSS THE TRANSITION. With Shift held throughout, entering aim and
     *   leaving it again must leave the SPRINT level up with no fresh edge,
     *   and the channels must be back on the square the moment aim ends - so
     *   the off-aim diagonal transition that follows is the same continuous
     *   span it would be with no aim in the middle.
     *
     *   WHILE AIMING the four channels are WITHHELD by the production mapping
     *   ("aim mode owns walking", src/platform/sl_input.c:3061-3062), which is
     *   pre-existing and is exactly why the aim controls cannot feed the
     *   sprint direction rule: that rule reads walk and strafe, and while
     *   aiming both are 0 whatever A, S and D do. Aim ticks are therefore not
     *   counted as held-span ticks - there is no motion for the cap property
     *   to hold continuous - and are asserted directly instead. */
    seq = "5";
    KEY(SDL_SCANCODE_W, 1); KEY(SDL_SCANCODE_LSHIFT, 1); TICK("W+Shift", 0);
    TICK("W+Shift", 1);
    ck(SP == 1u && ch_walk == 70 && ch_strafe == 0,
       "5: sprinting straight forward before the aim", st());
    stub_aim = 1;                  TICK("aim W+Shift", 0);
    ck(SP == 1u && SPP == 0 && ch_on == 1 && ch_walk == 0 && ch_strafe == 0,
       "5: aim ON with Shift held -> SPRINT still held, no fresh edge, channels withheld", st());
    KEY(SDL_SCANCODE_A, 1);        TICK("aim W+A+Shift", 0);
    ck(SP == 1u && ch_walk == 0 && ch_strafe == 0,
       "5: the aim LEAN key cannot feed the sprint direction rule: walk and strafe are still 0", st());
    ck(seam_speed(ch_walk, ch_strafe, boosts[2], (int) SP, ch_on, NULL) == 0.0f,
       "5: DERIVED: with no direction published the seam has nothing to scale", st());
    KEY(SDL_SCANCODE_S, 1);        TICK("aim W+A+S+Shift", 0);
    ck(SP == 1u && ch_walk == 0 && ch_strafe == 0,
       "5: the aim CROUCH key cannot feed it either", st());
    KEY(SDL_SCANCODE_A, 0); KEY(SDL_SCANCODE_S, 0);
    stub_aim = 0;                  TICK("W+Shift", 1);
    ck(SP == 1u && SPP == 0 && ch_walk == 70 && ch_strafe == 0,
       "5: aim OFF -> the channels are back on the square the same poll, and no SPRINT edge", st());
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_D, 1);        TICK("W+D+Shift", 1);   /* the diagonal, after the aim */
    TICK("W+D+Shift", 1);
    TICK("W+D+Shift", 1);
    KEY(SDL_SCANCODE_D, 0);        TICK("W+Shift", 1);
    TICK("W+Shift", 1);
    KEY(SDL_SCANCODE_LSHIFT, 0); KEY(SDL_SCANCODE_W, 0); TICK("-", 0);

    /* ---- the verdict over every span tick ------------------------------- */
    ck(held_ticks >= 18, "MEASURED: every sequence contributed held-span ticks", st());
    ck(drops == 0, "DERIVED: no tick of any transition fell below its boost's cap", st());
    ck(excess == 0, "DERIVED: no tick of any transition exceeded its boost's cap", st());
    ck(pulses == 0, "MEASURED: no spurious SPRINT edge inside a held span", st());

    /* ---- positive control: the same assertion must fail when it should --- */
    printf("\n== DERIVED control: a withheld publish is a real drop, and is seen as one ==\n");
    KEY(SDL_SCANCODE_W, 1); KEY(SDL_SCANCODE_LSHIFT, 1);
    seq = "c"; TICK("W+Shift", 0);
    {
        int ap, before = drops;
        float sp = seam_speed(ch_walk, ch_strafe, boosts[0], (int) SP, ch_on, &ap);
        ck(ap == 1 && sp > cap[0] - 0.0005f, "DERIVED control: a live tick is at the cap and scaled", st());
        stub_menu = 1; act_clear(); poll();
        sp = seam_speed(ch_walk, ch_strafe, boosts[0], (int) SP, ch_on, &ap);
        ck(ch_on == 0 && ap == 0 && sp < cap[0] - 0.01f,
           "DERIVED control: with the publish withheld the same arithmetic drops below the cap", st());
        drops = before;
        stub_menu = 0;
    }
    KEY(SDL_SCANCODE_LSHIFT, 0); KEY(SDL_SCANCODE_W, 0); act_clear(); poll();

    remove(path);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
#undef TICK
#undef SP
#undef SPP
#undef KEY
}

/* --------------------------------------------------------------------------
 * the stub weapon wheel and pointer sidecar - added when sl_input.c gained
 * the weapon wheel (dcb37365) and the harness stopped linking.
 *
 * The game-thread producer, src/native/sl_weapon_wheel.c, needs the game's
 * structs and is not linked. Its read is stubbed exactly as it behaves before
 * the game publishes anything - an all-zero snapshot, answer 1 - so the ring
 * never has an item here; requests are counted, not applied. The three slot
 * tables are that file's values (sl_weapon_wheel.c, the slots block), restated because
 * the file is not linked; tools/windows/inputtest.ps1 compares the two
 * initialisers before building, so they cannot drift silently.
 *
 * NOT stubbed: the pointer's reach and sectors. The real, pure
 * src/gfx/sl_wheel_objlayout.c is linked (inputtest.ps1).
 *
 * The pointer replay sidecar (sl_ultra_shim.c) answers "no replay", the same
 * stance as sl_move_replay_active above, and SDL_GetTicks is the wheel
 * opener's tap/hold clock, held at a settable value.
 * ----------------------------------------------------------------------- */
#include "../../src/native/sl_weapon_wheel.h"
static int stub_wheel_requests, stub_wheel_toggles;
static int stub_class_requests, stub_last_class;
/* A case may hand the ring a synthetic inventory (stub_items_on): the
 * snapshot's own shape, filled by the case, so the ring can open, point and
 * equip. The last request is kept so a case can say WHAT was equipped. */
static int stub_items_on;
static sl_weapon_wheel_snapshot stub_items;
static int stub_req_index = -1, stub_req_item = -1, stub_req_left = -1;
int sl_weapon_wheel_read(sl_weapon_wheel_snapshot *out)
{
    if (!out) return 0;
    if (stub_items_on) *out = stub_items;
    else memset(out, 0, sizeof *out);
    return 1;
}
void sl_weapon_wheel_request(int index, int item, int left)
{ stub_req_index = index; stub_req_item = item; stub_req_left = left; stub_wheel_requests++; }
void sl_weapon_wheel_request_toggle(void) { stub_wheel_toggles++; }
void sl_weapon_wheel_request_class_cycle(int key_class)
{ stub_class_requests++; stub_last_class = key_class; }
const unsigned char sl_wheel_slot_class[SL_WHEEL_SLOTS] = {
    SL_WHEEL_CLASS_GUN,        /* SIDEARM, assignable */
    SL_WHEEL_CLASS_MELEE,
    SL_WHEEL_CLASS_EXPLOSIVE,
    SL_WHEEL_CLASS_EQUIPMENT,
    SL_WHEEL_CLASS_GUN,        /* LONGARM, assignable */
    SL_WHEEL_CLASS_GUN,        /* LONGARM's AKIMBO */
    SL_WHEEL_CLASS_GUN         /* SIDEARM's AKIMBO */
};
const unsigned char sl_wheel_slot_quick[SL_WHEEL_SLOTS] = { 1, 0, 0, 0, 1, 1, 1 };
const signed char sl_wheel_slot_hand_of[SL_WHEEL_SLOTS] = {
    -1, -1, -1, -1, -1, SL_WHEEL_SLOT_LONGARM_R, SL_WHEEL_SLOT_SIDEARM_R
};
int sl_pointer_replay_active(void) { return 0; }
int sl_pointer_replay_get(int *x, int *y, int *win_w, int *win_h,
                          unsigned *motion_serial, int *owner)
{
    (void) x; (void) y; (void) win_w; (void) win_h; (void) motion_serial; (void) owner;
    return 0;
}
static Uint32 stub_ticks;
Uint32 SDL_GetTicks(void) { return stub_ticks; }

/* THE CONTROLLER WEAPON WHEEL (INPUTTEST_CASE=pad-wheel, its own process with
 * its own scratch config, so the settings store is active and every binding
 * write is a real stored line that a reload reads back).
 *
 * Contract asserted (sl_bindings.c preset_src / sl_bindings_wheel_sync,
 * sl_input.c wheel_pad_held / wheel_gate / wheel_stick):
 *   - WEAPON WHEEL off: every preset exactly as before - LB / L1 aims in
 *     DEFAULT, fires in SOUTHPAW, is unbound in GREEN THUMB.
 *   - on: the presets' wheel form - LB on the WEAPON WHEEL row, removed from
 *     the row that held it; LT / L2 keeps its role; the preset still reads
 *     as that preset; the editor row and labels say LB / L1; off again
 *     restores the plain form. A CUSTOM column is kept exactly as it is.
 *   - the pad gesture: tap = no action, hold = ring, release = equip,
 *     WITHOUT the pointer captured; TOGGLE; the physical right stick points
 *     (past 50%), keeps the selection between 30% and 50%, returns the
 *     pointer to the hub and clears the highlight inside 30% (so a release
 *     there keeps what is in hand, also when both happen in one poll), is
 *     ignored until re-centred when already deflected at the open, and is
 *     held out of look after the ring shuts until it re-centres; d-pad LEFT /
 *     RIGHT step the highlighted slot on edges and do nothing in the hub,
 *     including a hub the stick has just returned to; UP / DOWN nothing.
 *   - the seven physical sectors, clockwise from the top: SIDEARM, MELEE,
 *     EXPLOSIVE, EQUIPMENT, LONGARM, LONGARM's AKIMBO, SIDEARM's AKIMBO; each
 *     AKIMBO slot lists exactly the partners the snapshot offers for the gun
 *     its right slot shows, follows a change of that gun at once, and is
 *     empty without one; the stored assignments keep their keys
 *     (wheel_slot_1 SIDEARM, wheel_slot_3 LONGARM).
 *   - no leakage: no action, no N64 button, no movement or look while open.
 *   - closure with NO equip and no tap: disconnect, another pad taking over,
 *     focus loss, a menu, the setting turned off, an empty inventory.
 *   - the keyboard / mouse ring is unchanged and still needs the capture. */
static void pw_items(void)
{
    static const struct { short item; unsigned char cls, flags; const char *name; } it[] = {
        { 1,  SL_WHEEL_CLASS_MELEE,     SL_WHEEL_ITEM_BARE, "HANDS" },
        { 30, SL_WHEEL_CLASS_EXPLOSIVE, 0,                  "MINE"  },
        { 40, SL_WHEEL_CLASS_EQUIPMENT, 0,                  "KEY A" },
        { 41, SL_WHEEL_CLASS_EQUIPMENT, 0,                  "KEY B" },
        { 42, SL_WHEEL_CLASS_EQUIPMENT, 0,                  "KEY C" },
    };
    int k;
    memset(&stub_items, 0, sizeof stub_items);
    for (k = 0; k < (int) (sizeof it / sizeof it[0]); k++) {
        stub_items.items[k].index = (short) (10 + k);
        stub_items.items[k].item  = it[k].item;
        stub_items.items[k].cls   = it[k].cls;
        stub_items.items[k].flags = it[k].flags;
        stub_items.items[k].clip = stub_items.items[k].reserve = -1;
        snprintf(stub_items.items[k].name, sizeof stub_items.items[k].name, "%s", it[k].name);
    }
    stub_items.count = k;
    stub_items.current = 0;
    stub_items.serial = 1;
    stub_items_on = 1;
}

/* A gun inventory for the sector and AKIMBO checks. The partner lists are
 * what the snapshot says the game offers (sl_weapon_wheel.c asks
 * bondinvItemAvailableForHand per gun); the input model must list exactly
 * those and nothing else. Entries, at index 10 + k:
 *   0 HANDS (melee)  1 PP7, pairs with PP7   2 DD44, no partner
 *   3 KF7, no partner   4 AR33, pairs with AR33 or KF7   5 MINE   6 KEY A
 * SIDEARM's list is PP7, DD44 and LONGARM's KF7, AR33 (the producer's
 * SL_WHEEL_ITEM_SIDEARM), so SIDEARM opens on PP7 and LONGARM on KF7 by
 * default. */
static void pw_guns(void)
{
    static const struct {
        short item; unsigned char cls, flags, grp, left_n; short left[2]; const char *name;
    } it[] = {
        { 1,  SL_WHEEL_CLASS_MELEE,     SL_WHEEL_ITEM_BARE, SL_WHEEL_GRP_COUNT, 0, {0, 0},   "HANDS" },
        { 5,  SL_WHEEL_CLASS_GUN, SL_WHEEL_ITEM_GUN | SL_WHEEL_ITEM_SIDEARM, SL_WHEEL_GRP_PISTOL, 1, {5, 0},  "PP7" },
        { 6,  SL_WHEEL_CLASS_GUN, SL_WHEEL_ITEM_GUN | SL_WHEEL_ITEM_SIDEARM, SL_WHEEL_GRP_PISTOL, 0, {0, 0},  "DD44" },
        { 12, SL_WHEEL_CLASS_GUN, SL_WHEEL_ITEM_GUN, SL_WHEEL_GRP_RIFLE, 0, {0, 0},   "KF7" },
        { 14, SL_WHEEL_CLASS_GUN, SL_WHEEL_ITEM_GUN, SL_WHEEL_GRP_RIFLE, 2, {14, 12}, "AR33" },
        { 30, SL_WHEEL_CLASS_EXPLOSIVE, 0, SL_WHEEL_GRP_COUNT, 0, {0, 0},              "MINE" },
        { 40, SL_WHEEL_CLASS_EQUIPMENT, 0, SL_WHEEL_GRP_COUNT, 0, {0, 0},              "KEY A" },
    };
    int k, j;
    memset(&stub_items, 0, sizeof stub_items);
    for (k = 0; k < (int) (sizeof it / sizeof it[0]); k++) {
        sl_weapon_wheel_item *e = &stub_items.items[k];
        e->index = (short) (10 + k);
        e->item  = it[k].item;
        e->cls   = it[k].cls;
        e->flags = it[k].flags;
        e->grp   = it[k].grp;
        e->clip = e->reserve = -1;
        e->left_n = it[k].left_n;
        for (j = 0; j < it[k].left_n; j++) e->left_item[j] = it[k].left[j];
        snprintf(e->name, sizeof e->name, "%s", it[k].name);
    }
    stub_items.count = k;
    stub_items.current = 0;
    stub_items.serial = 7;
    stub_items_on = 1;
}

/* Any inventory, in the snapshot's own shape, at index 10 + k, with no
 * partners: for the category, count and spent cases. `flags` carries the
 * producer's SL_WHEEL_ITEM_* marks exactly as sl_weapon_wheel.c would set
 * them for that item. */
typedef struct { short item; unsigned char cls, flags, grp; const char *name; } pw_ent;
static void pw_set(const pw_ent *it, int n, unsigned serial, int current)
{
    int k;
    memset(&stub_items, 0, sizeof stub_items);
    for (k = 0; k < n; k++) {
        sl_weapon_wheel_item *e = &stub_items.items[k];
        e->index = (short) (10 + k);
        e->item  = it[k].item;
        e->cls   = it[k].cls;
        e->flags = it[k].flags;
        e->grp   = it[k].grp;
        e->clip = e->reserve = -1;
        snprintf(e->name, sizeof e->name, "%s", it[k].name);
    }
    stub_items.count = n;
    stub_items.current = current;
    stub_items.serial = serial;
    stub_items_on = 1;
}

/* THE GAME THREAD, as far as the ring can see it: the last request lands -
 * the entry it named becomes the equipped one and its left hand the held
 * partner - which is what sl_weapon_wheel_poll republishes in the frame it
 * equips. The entry SET is unchanged, so the serial stays and the ring keeps
 * its layout, exactly as in the game. */
static void pw_apply(void)
{
    int k;
    for (k = 0; k < stub_items.count; k++)
        if (stub_items.items[k].index == stub_req_index) {
            stub_items.current = k;
            stub_items.current_left = (short) (stub_req_left > 0 ? stub_req_left : 0);
        }
}

static char pw_buf[160];
static const char *pw_st(void)
{
    sl_wheel_view v;
    int open = sl_input_weapon_wheel_get(&v);
    snprintf(pw_buf, sizeof pw_buf,
             "open=%d sel=%d eq=%d req=%d(%d) tog=%d act_on=%d held=%04x b=%04x turn=%d walk=%d",
             open, open ? v.selected_slot : -9, open ? v.slot_entry[SL_WHEEL_SLOT_EQUIPMENT] : -9,
             stub_wheel_requests, stub_req_index, stub_wheel_toggles, act_on, act_held,
             out_b, ch_turn, ch_walk);
    return pw_buf;
}
static int pw_sel(void)
{
    sl_wheel_view v;
    return sl_input_weapon_wheel_get(&v) ? v.selected_slot : -9;
}
static int pw_eq_entry(void)
{
    sl_wheel_view v;
    return sl_input_weapon_wheel_get(&v) ? v.slot_entry[SL_WHEEL_SLOT_EQUIPMENT] : -9;
}
static int pw_src_is(int action, int slot, const char *token)
{
    char t[32];
    return !strcmp(sl_bindings_source_token(sl_bindings_get(action, 1, slot), t, 32), token);
}

static int case_pad_wheel(void)
{
    static char env_cfg[600];
    char path[512], lab[32];
    const char *tmpdir = getenv("TEMP");
    FILE *f;
    sl_bind_source s;
    int from, r0, t0, row = -1, k;
#define PW_LB(v)   (stub_padb[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = (Uint8) (v))
#define PW_DL(v)   (stub_padb[SDL_CONTROLLER_BUTTON_DPAD_LEFT] = (Uint8) (v))
#define PW_DR(v)   (stub_padb[SDL_CONTROLLER_BUTTON_DPAD_RIGHT] = (Uint8) (v))
#define PW_DU(v)   (stub_padb[SDL_CONTROLLER_BUTTON_DPAD_UP] = (Uint8) (v))
#define PW_RS(x, y) (stub_pada[SDL_CONTROLLER_AXIS_RIGHTX] = (Sint16) (x), \
                     stub_pada[SDL_CONTROLLER_AXIS_RIGHTY] = (Sint16) (y))
#define PW_STEP(ms) do { stub_ticks += (Uint32) (ms); act_clear(); poll(); } while (0)
#define PW_ON()    sl_input_weapon_wheel_open()
    /* The WEAPON WHEEL row's own level: evaluated like every row, read by
     * nobody in the game (sl_input.c, the dev.mouse_buttons comment). */
#define PW_WHEEL_BIT (1u << SL_ACT_WEAPON_WHEEL)
    /* Opens the ring from the pad: LB down, held past the 200 ms threshold. */
#define PW_OPEN()  do { PW_LB(1); PW_STEP(10); PW_STEP(250); } while (0)
    /* Every opener up and a quiet poll, between scenarios. */
#define PW_R3(v)   (stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = (Uint8) (v))
#define PW_IDLE()  do { PW_LB(0); PW_DL(0); PW_DR(0); PW_DU(0); PW_R3(0); PW_RS(0, 0); \
                        memset(stub_keys, 0, sizeof stub_keys); stub_buttons = 0; \
                        stub_dx = stub_dy = 0; PW_STEP(300); PW_STEP(300); } while (0)

    if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
    snprintf(path, sizeof path, "%s\\sl_inputtest_padwheel.ini", tmpdir);
    remove(path);
    f = fopen(path, "w");
    if (f) { fputs("version=1\n", f); fclose(f); }
    snprintf(env_cfg, sizeof env_cfg, "SL_CONFIG=%s", path);
    putenv(env_cfg);

    printf("\n== CONTROLLER WEAPON WHEEL: the presets' two forms ==\n");
    sl_settings_init();
    sl_bindings_reload();
    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;
    /* FOCUSED BUT NEVER CLICKED: a pad-only player never captures the
     * pointer, and the pad ring must not need it. */
    sl_input_live_focus(1);
    stub_menu = 0; stub_aim = 0; stub_style = 0; stub_scoped = 0; stub_ticks = 1000;
    reset(); poll();
    pad_attach(SDL_CONTROLLER_TYPE_XBOXONE);
    for (k = 0; k < sl_bedit_action_count(); k++)
        if (sl_bedit_action_at(k) == SL_ACT_WEAPON_WHEEL) row = k;
    sl_bedit_set_device(1);

    ck(sl_settings_active() && sl_settings_get(SL_SET_WEAPON_WHEEL) == 0
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT)
       && pw_src_is(SL_ACT_AIM, 0, "pad:LT") && pw_src_is(SL_ACT_AIM, 1, "pad:LB")
       && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "none") && pw_src_is(SL_ACT_WEAPON_WHEEL, 1, "none"),
       "wheel OFF: DEFAULT as before - AIM LT + LB, WEAPON WHEEL has no pad source", path);
    t0 = stub_wheel_toggles;
    ck(held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == (1u << ACT_AIM) && stub_wheel_toggles == t0,
       "wheel OFF: LB -> AIM, and no wheel request", "");
    ck(stub_relmode == 0, "the pointer is NOT captured in this case (pad-only player)", "");

    sl_settings_set(SL_SET_WEAPON_WHEEL, 1); PW_STEP(10);
    ck(pw_src_is(SL_ACT_AIM, 0, "pad:LT") && pw_src_is(SL_ACT_AIM, 1, "none")
       && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB") && pw_src_is(SL_ACT_WEAPON_WHEEL, 1, "none")
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT),
       "wheel ON: DEFAULT's wheel form - LB on WEAPON WHEEL, AIM keeps LT, still DEFAULT (not CUSTOM)", "");
    ck(sl_bindings_source_equal(sl_bindings_default(SL_ACT_WEAPON_WHEEL, 1, 0), sl_bindings_get(SL_ACT_WEAPON_WHEEL, 1, 0))
       && sl_bindings_default(SL_ACT_AIM, 1, 1)->kind == SL_SRC_NONE,
       "wheel ON: the compiled defaults follow the form (the editor's default markers)", "");
    ck(!strcmp(sl_bindings_source_label(sl_bindings_get(SL_ACT_WEAPON_WHEEL, 1, 0), SL_PAD_FAMILY_XBOX, lab, 32), "LB"),
       "WEAPON WHEEL's pad source reads LB for the Xbox family", lab);
    ck(!strcmp(sl_bindings_source_label(sl_bindings_get(SL_ACT_WEAPON_WHEEL, 1, 0), SL_PAD_FAMILY_PLAYSTATION, lab, 32), "L1"),
       "... and L1 for the PlayStation family", lab);
    lab[0] = '\0';
    if (row >= 0) sl_bedit_slot_text(row, 0, lab, 32);
    ck(row >= 0 && !strcmp(lab, "LB"), "the editor's WEAPON WHEEL row, pad column, slot 1 shows LB (Xbox attached)", lab);
    lab[0] = '\0';
    if (row >= 0) sl_bedit_slot_text(row, 1, lab, 32);
    ck(row >= 0 && strcmp(lab, "LB") != 0, "... and its slot 2 is not LB", lab);
    sl_bindings_source_parse("pad:LB", &s);
    {
        int acts[4];
        ck(sl_bindings_actions_for_source(&s, 1, acts, 4) == 1 && acts[0] == SL_ACT_WEAPON_WHEEL,
           "wheel ON: pad:LB -> [WEAPON WHEEL] only (no collision)", "");
    }
    ck(held_after_trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT) == (1u << ACT_AIM), "wheel ON: LT still -> AIM", "");
    PW_IDLE();

    sl_settings_set(SL_SET_WEAPON_WHEEL, 0); PW_STEP(10);
    ck(pw_src_is(SL_ACT_AIM, 1, "pad:LB") && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "none")
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT),
       "wheel OFF again: LB back on AIM, DEFAULT", "");

    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW); PW_STEP(10);
    ck(pw_src_is(SL_ACT_FIRE, 0, "pad:LT") && pw_src_is(SL_ACT_FIRE, 1, "pad:LB"),
       "SOUTHPAW, wheel OFF: FIRE LT + LB (as before)", "");
    sl_settings_set(SL_SET_WEAPON_WHEEL, 1); PW_STEP(10);
    ck(pw_src_is(SL_ACT_FIRE, 0, "pad:LT") && pw_src_is(SL_ACT_FIRE, 1, "none")
       && pw_src_is(SL_ACT_AIM, 0, "pad:RT") && pw_src_is(SL_ACT_AIM, 1, "pad:RB")
       && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB")
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW && table_is_layout(SL_BUTTON_LAYOUT_SOUTHPAW),
       "SOUTHPAW, wheel ON: LB on WEAPON WHEEL, FIRE keeps LT, AIM RT + RB, still SOUTHPAW", "");
    /* A config written before the forms existed: wheel on, SOUTHPAW's plain
     * rows stored. A load must migrate it, not demote it to CUSTOM. */
    sl_settings_set(SL_SET_WEAPON_WHEEL, 0); PW_STEP(10);
    sl_settings_set(SL_SET_WEAPON_WHEEL, 1);
    sl_bindings_reload();
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW && table_is_layout(SL_BUTTON_LAYOUT_SOUTHPAW)
       && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB") && pw_src_is(SL_ACT_FIRE, 1, "none"),
       "load: wheel on + SOUTHPAW's plain rows stored -> migrated to the wheel form, not CUSTOM", "");
    PW_STEP(10);
    sl_settings_set(SL_SET_WEAPON_WHEEL, 0); PW_STEP(10);
    ck(pw_src_is(SL_ACT_FIRE, 1, "pad:LB") && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "none")
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW,
       "SOUTHPAW, wheel OFF again: FIRE LT + LB", "");

    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_GREEN_THUMB); PW_STEP(10);
    sl_settings_set(SL_SET_WEAPON_WHEEL, 1); PW_STEP(10);
    ck(pw_src_is(SL_ACT_AIM, 0, "pad:LT") && pw_src_is(SL_ACT_AIM, 1, "pad:RS")
       && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB")
       && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_GREEN_THUMB && table_is_layout(SL_BUTTON_LAYOUT_GREEN_THUMB),
       "GREEN THUMB, wheel ON: its free LB opens the wheel, AIM LT + R3 untouched", "");
    sl_settings_set(SL_SET_WEAPON_WHEEL, 0); PW_STEP(10);
    ck(pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "none") && table_is_layout(SL_BUTTON_LAYOUT_GREEN_THUMB),
       "GREEN THUMB, wheel OFF: LB unbound again", "");

    printf("\n== CONTROLLER WEAPON WHEEL: a CUSTOM table is never rewritten ==\n");
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT); PW_STEP(10);
    sl_bindings_source_parse("pad:LB", &s);
    sl_bindings_set(SL_ACT_RELOAD, 1, 1, &s, &from); PW_STEP(10);
    ck(from == SL_ACT_AIM && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM
       && pw_src_is(SL_ACT_RELOAD, 1, "pad:LB"),
       "LB bound by hand to RELOAD (stolen from AIM) -> CUSTOM", "");
    sl_settings_set(SL_SET_WEAPON_WHEEL, 1); PW_STEP(10);
    ck(pw_src_is(SL_ACT_RELOAD, 1, "pad:LB") && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "none")
       && pw_src_is(SL_ACT_AIM, 1, "none") && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM,
       "wheel ON over it: LB stays RELOAD's, WEAPON WHEEL gets no pad source, still CUSTOM", "");
    t0 = stub_wheel_toggles;
    ck(held_after_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) == (1u << ACT_RELOAD) && stub_wheel_toggles == t0,
       "... LB -> RELOAD, no wheel request", "");
    sl_settings_set(SL_SET_WEAPON_WHEEL, 0); PW_STEP(10);
    ck(pw_src_is(SL_ACT_RELOAD, 1, "pad:LB") && pw_src_is(SL_ACT_AIM, 1, "none"),
       "wheel OFF again: still RELOAD's, AIM's emptied slot stays empty (the player's own steal)", "");
    /* A CUSTOM table whose LB was never stored (it is still AIM's compiled
     * default) is kept exactly as it is too, and the re-persist makes the
     * file say so: a reload reads back the same table. */
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT); PW_STEP(10);
    sl_bindings_source_parse("pad:Y", &s);
    sl_bindings_set(SL_ACT_RELOAD, 1, 1, &s, &from); PW_STEP(10);
    sl_settings_set(SL_SET_WEAPON_WHEEL, 1); PW_STEP(10);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM && pw_src_is(SL_ACT_RELOAD, 1, "pad:Y")
       && pw_src_is(SL_ACT_AIM, 1, "pad:LB") && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "none"),
       "CUSTOM that never stored LB, wheel ON -> unchanged: LB still aims, the wheel has no pad source", "");
    sl_bindings_reload(); PW_STEP(10);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM && pw_src_is(SL_ACT_AIM, 1, "pad:LB")
       && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "none") && pw_src_is(SL_ACT_RELOAD, 1, "pad:Y"),
       "... and a reload reads back the same table", "");
    sl_bindings_source_parse("pad:LB", &s);
    sl_bindings_set(SL_ACT_WEAPON_WHEEL, 1, 0, &s, &from); PW_STEP(10);
    ck(from == SL_ACT_AIM && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB") && pw_src_is(SL_ACT_AIM, 1, "none"),
       "... binding LB to WEAPON WHEEL in the editor takes it from AIM (the player's own steal)", "");
    sl_settings_set(SL_SET_WEAPON_WHEEL, 0); PW_STEP(10);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB")
       && pw_src_is(SL_ACT_AIM, 1, "none"),
       "... wheel OFF: that CUSTOM table is kept as well", "");
    sl_settings_set(SL_SET_WEAPON_WHEEL, 1); PW_STEP(10);
    sl_bindings_reset_defaults(); PW_STEP(10);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && table_is_layout(SL_BUTTON_LAYOUT_DEFAULT)
       && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB"),
       "RESET DEFAULTS with the wheel on -> DEFAULT in its wheel form", "");

    printf("\n== CONTROLLER WEAPON WHEEL: the pad gesture (HOLD) ==\n");
    pw_items(); PW_IDLE();
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    PW_LB(1); PW_STEP(10);
    ck(!PW_ON() && act_on == 1 && (act_held & ~PW_WHEEL_BIT) == 0 && out_b == 0, "LB down -> nothing yet, no game action, no button", pw_st());
    PW_LB(0); PW_STEP(100);
    ck(!PW_ON() && stub_wheel_toggles == t0 && stub_wheel_requests == r0,
       "LB tap (100 ms) -> no action, no ring", pw_st());
    PW_IDLE();

    PW_OPEN();
    ck(PW_ON() && pw_sel() == -1 && stub_relmode == 0,
       "LB held 250 ms -> the ring opens in the HUB, pointer not captured", pw_st());
    PW_RS(23170, 23170); PW_STEP(16);
    ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT && ch_turn == 0 && act_on == 0,
       "right stick full DOWN-RIGHT -> EQUIPMENT highlighted; no look, no actions", pw_st());
    PW_RS(10000, 10000); PW_STEP(16);
    ck(pw_sel() == SL_WHEEL_SLOT_EQUIPMENT, "stick eased to 43% (between 30% and 50%) -> selection kept", pw_st());
    PW_RS(0, 0); PW_STEP(16);
    {
        sl_wheel_view v;
        int got = sl_input_weapon_wheel_get(&v);
        ck(got && v.selected_slot == -1 && v.x == 0 && v.y == 0 && v.highlight_entry == 0,
           "stick back inside 30% -> the pointer is AT THE HUB, no highlight, the hub names what is in hand", pw_st());
    }
    {
        sl_wheel_view a, b;
        int same;
        (void) sl_input_weapon_wheel_get(&a);
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&b);
        same = memcmp(a.slot_pos, b.slot_pos, sizeof a.slot_pos) == 0
            && memcmp(a.slot_entry, b.slot_entry, sizeof a.slot_entry) == 0;
        ck(same && b.selected_slot == -1 && act_on == 0,
           "d-pad RIGHT after the stick returned to the hub -> steps nothing (no hidden slot)", pw_st());
    }
    PW_RS(-6000, 9000); PW_STEP(16);
    ck(pw_sel() == -1, "stick wandering inside 30% -> still the hub", pw_st());
    PW_RS(23170, 23170); PW_STEP(16);
    ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT, "stick out again -> EQUIPMENT highlighted again", pw_st());
    ck(pw_eq_entry() == 2, "EQUIPMENT shows its first item (KEY A)", pw_st());
    PW_DR(1); PW_STEP(16);
    ck(pw_eq_entry() == 3 && act_on == 0, "d-pad RIGHT -> next item (KEY B); actions unpublished (no WEAPON NEXT)", pw_st());
    PW_STEP(16); PW_STEP(16);
    ck(pw_eq_entry() == 3, "d-pad RIGHT held -> no repeat (edges only)", pw_st());
    PW_DR(0); PW_STEP(16); PW_DL(1); PW_STEP(16);
    ck(pw_eq_entry() == 2 && act_on == 0, "d-pad LEFT -> previous item (KEY A); no WEAPON PREVIOUS", pw_st());
    PW_DL(0); PW_STEP(16); PW_DU(1); PW_STEP(16);
    ck(pw_eq_entry() == 2 && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT && act_on == 0,
       "d-pad UP -> no ring effect, no ZOOM IN", pw_st());
    PW_DU(0);
    stub_padb[SDL_CONTROLLER_BUTTON_A] = 1; stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = 1;
    stub_pada[SDL_CONTROLLER_AXIS_LEFTY] = -30000; PW_STEP(16);
    ck(act_on == 0 && out_b == 0 && ch_walk == 0,
       "A + RB + left stick while open -> no action, no N64 button, no walk", pw_st());
    stub_padb[SDL_CONTROLLER_BUTTON_A] = 0; stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = 0;
    stub_pada[SDL_CONTROLLER_AXIS_LEFTY] = 0; PW_STEP(16);
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    PW_LB(0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 12 && stub_wheel_toggles == t0,
       "LB released -> ring shut, KEY A (index 12) equipped, no tap", pw_st());
    PW_IDLE();

    printf("\n== CONTROLLER WEAPON WHEEL: the stick at the open, and after the close ==\n");
    PW_RS(-32767, 0); PW_STEP(16);
    ck(ch_turn != 0, "stick LEFT before the gesture -> looking (sanity)", pw_st());
    PW_OPEN();
    ck(PW_ON() && pw_sel() == -1, "ring opened with the stick already out -> still the HUB", pw_st());
    PW_STEP(16); PW_STEP(16);
    ck(pw_sel() == -1, "stick still out, never re-centred -> no selection", pw_st());
    PW_RS(-8000, 0); PW_STEP(16);
    ck(pw_sel() == -1, "stick inside 30% -> armed, nothing selected", pw_st());
    PW_RS(23000, -23000); PW_STEP(16);
    ck(pw_sel() == SL_WHEEL_SLOT_MELEE, "stick UP-RIGHT past 50% -> MELEE", pw_st());
    r0 = stub_wheel_requests;
    PW_LB(0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 10 && ch_turn == 0 && ch_pitch == 0,
       "release with the stick still out -> HANDS equipped, and NO look that poll", pw_st());
    PW_STEP(16);
    ck(ch_turn == 0 && ch_pitch == 0, "stick still out after the close -> still no look", pw_st());
    PW_RS(0, 0); PW_STEP(16); PW_RS(-32767, 0); PW_STEP(16);
    ck(ch_turn != 0, "stick re-centred, then out again -> look resumes", pw_st());
    PW_IDLE();
    /* A d-pad press made inside the ring is the ring's: still held when the
     * ring shuts, it is no new press for WEAPON NEXT. */
    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16); PW_DR(1); PW_STEP(16);
    PW_LB(0); PW_STEP(16);
    ck(!PW_ON() && act_on == 1 && act_pulse[ACT_WNEXT] == 0 && (act_held & (1u << ACT_WNEXT)) != 0,
       "d-pad RIGHT held across the close -> its level, but no WEAPON NEXT edge", pw_st());
    PW_STEP(16);
    ck(act_pulse[ACT_WNEXT] == 0, "... and none on the next poll", pw_st());
    PW_IDLE();

    printf("\n== CONTROLLER WEAPON WHEEL: the hub and an empty inventory ==\n");
    PW_OPEN();
    {
        sl_wheel_view a, b;
        int same;
        (void) sl_input_weapon_wheel_get(&a);
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&b);
        same = memcmp(a.slot_entry, b.slot_entry, sizeof a.slot_entry) == 0
            && memcmp(a.slot_pos, b.slot_pos, sizeof a.slot_pos) == 0;
        ck(PW_ON() && pw_sel() == -1 && same && act_on == 0,
           "d-pad RIGHT in the hub -> nothing changes", pw_st());
    }
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    PW_LB(0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 && stub_wheel_toggles == t0,
       "release in the hub -> no equip, no tap", pw_st());
    PW_IDLE();
    stub_items_on = 0;
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    PW_OPEN();
    ck(!PW_ON(), "empty inventory: LB held 260 ms -> no ring", pw_st());
    PW_LB(0); PW_STEP(16);
    ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0, "... released -> no equip, no tap", pw_st());
    pw_items(); PW_IDLE();

    printf("\n== CONTROLLER WEAPON WHEEL: the stick let go, then LB released ==\n");
    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    ck(pw_sel() == SL_WHEEL_SLOT_EQUIPMENT, "pointed at EQUIPMENT", pw_st());
    PW_RS(0, 0); PW_STEP(16);
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    PW_LB(0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 && stub_wheel_toggles == t0,
       "stick let go (hub shown), then LB released -> nothing equipped: what is in hand is kept", pw_st());
    PW_IDLE();
    /* THE SAME POLL: the stick comes back and LB rises together. The frame
     * before still showed EQUIPMENT; the release must read the hub. */
    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    PW_RS(0, 0); PW_LB(0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 && stub_wheel_toggles == t0,
       "stick centred and LB released in ONE poll -> nothing equipped", pw_st());
    PW_IDLE();
    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    {
        sl_wheel_view a, b;
        int same;
        (void) sl_input_weapon_wheel_get(&a);
        PW_RS(0, 0); PW_DR(1); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&b);
        same = memcmp(a.slot_pos, b.slot_pos, sizeof a.slot_pos) == 0;
        ck(same && b.selected_slot == -1,
           "stick centred and d-pad RIGHT in ONE poll -> no step on the slot just cleared", pw_st());
    }
    r0 = stub_wheel_requests;
    PW_DR(0); PW_LB(0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0, "... released in the hub -> nothing equipped", pw_st());
    PW_IDLE();
    /* Holding the stick out while releasing is still a choice. */
    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16); PW_RS(13000, 13000); PW_STEP(16);
    r0 = stub_wheel_requests;
    PW_LB(0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 12,
       "stick eased to 56% (still past the hub return), LB released -> KEY A equipped", pw_st());
    PW_IDLE();

    printf("\n== CONTROLLER WEAPON WHEEL: the seven physical sectors ==\n");
    pw_guns(); PW_IDLE();
    PW_OPEN();
    {
        static const struct { int x, y, slot; const char *dir, *what; } sweep[] = {
            {      0, -32767, SL_WHEEL_SLOT_SIDEARM_R, "UP",         "SIDEARM" },
            {  23170, -23170, SL_WHEEL_SLOT_MELEE,     "UP-RIGHT",   "MELEE" },
            {  32767,      0, SL_WHEEL_SLOT_EXPLOSIVE, "RIGHT",      "EXPLOSIVE" },
            {  23170,  23170, SL_WHEEL_SLOT_EQUIPMENT, "DOWN-RIGHT", "EQUIPMENT" },
            { -23170,  23170, SL_WHEEL_SLOT_LONGARM_R, "DOWN-LEFT",  "LONGARM" },
            { -32767,      0, SL_WHEEL_SLOT_LONGARM_L, "LEFT",       "LONGARM's AKIMBO" },
            { -23170, -23170, SL_WHEEL_SLOT_SIDEARM_L, "UP-LEFT",    "SIDEARM's AKIMBO" },
        };
        /* What each sector shows with this inventory: the class slots their
         * class, the right-hand slots their default guns, SIDEARM's AKIMBO
         * the PP7 pair, LONGARM's AKIMBO nothing (KF7 has no partner). */
        static const int want_entry[SL_WHEEL_SLOTS] = { 1, 0, 5, 6, 3, -1, 1 };
        char msg[96];
        int i, ok_pos = 1;
        for (i = 0; i < SL_WHEEL_SLOTS; i++)
            if (sweep[i].slot != i) ok_pos = 0;
        ck(ok_pos && SL_WHEEL_SLOTS == 7,
           "the slot values are the positions clockwise from the top: SIDEARM 0 ... SIDEARM's AKIMBO 6", "");
        ck(sl_wheel_slot_hand_of[SL_WHEEL_SLOT_SIDEARM_L] == SL_WHEEL_SLOT_SIDEARM_R
           && sl_wheel_slot_hand_of[SL_WHEEL_SLOT_LONGARM_L] == SL_WHEEL_SLOT_LONGARM_R
           && sl_wheel_slot_hand_of[SL_WHEEL_SLOT_SIDEARM_R] < 0 && sl_wheel_slot_hand_of[SL_WHEEL_SLOT_LONGARM_R] < 0
           && sl_wheel_slot_hand_of[SL_WHEEL_SLOT_MELEE] < 0 && sl_wheel_slot_hand_of[SL_WHEEL_SLOT_EXPLOSIVE] < 0
           && sl_wheel_slot_hand_of[SL_WHEEL_SLOT_EQUIPMENT] < 0,
           "each AKIMBO slot pairs with its own right-hand slot, and only they pair", "");
        ck(sl_wheel_slot_quick[SL_WHEEL_SLOT_SIDEARM_R] && sl_wheel_slot_quick[SL_WHEEL_SLOT_LONGARM_R]
           && sl_wheel_slot_quick[SL_WHEEL_SLOT_SIDEARM_L] && sl_wheel_slot_quick[SL_WHEEL_SLOT_LONGARM_L]
           && !sl_wheel_slot_quick[SL_WHEEL_SLOT_MELEE] && !sl_wheel_slot_quick[SL_WHEEL_SLOT_EXPLOSIVE]
           && !sl_wheel_slot_quick[SL_WHEEL_SLOT_EQUIPMENT]
           && sl_wheel_slot_class[SL_WHEEL_SLOT_MELEE] == SL_WHEEL_CLASS_MELEE
           && sl_wheel_slot_class[SL_WHEEL_SLOT_EXPLOSIVE] == SL_WHEEL_CLASS_EXPLOSIVE
           && sl_wheel_slot_class[SL_WHEEL_SLOT_EQUIPMENT] == SL_WHEEL_CLASS_EQUIPMENT,
           "gun slots are the quick slots; the three class slots hold their own class", "");
        for (i = 0; i < SL_WHEEL_SLOTS; i++) {
            sl_wheel_view v;
            int got;
            PW_RS(sweep[i].x, sweep[i].y); PW_STEP(16);
            got = sl_input_weapon_wheel_get(&v);
            snprintf(msg, sizeof msg, "stick %s -> sector %d, %s, showing entry %d",
                     sweep[i].dir, sweep[i].slot, sweep[i].what, want_entry[i]);
            ck(got && v.selected_slot == sweep[i].slot && v.slot_entry[i] == want_entry[i], msg, pw_st());
        }
        {
            sl_wheel_view v;
            (void) sl_input_weapon_wheel_get(&v);
            ck(v.slot_left[SL_WHEEL_SLOT_SIDEARM_L] == 1 && v.slot_total[SL_WHEEL_SLOT_SIDEARM_L] == 1
               && v.slot_left[SL_WHEEL_SLOT_LONGARM_L] == -1 && v.slot_total[SL_WHEEL_SLOT_LONGARM_L] == 0
               && v.slot_left[SL_WHEEL_SLOT_SIDEARM_R] == -1 && v.slot_left[SL_WHEEL_SLOT_LONGARM_R] == -1,
               "SIDEARM's AKIMBO lists PP7's one partner; LONGARM's AKIMBO none (KF7 has none); right slots no partner", "");
        }
    }

    printf("\n== CONTROLLER WEAPON WHEEL: the AKIMBO slots follow their right-hand gun ==\n");
    {
        sl_wheel_view v;
        PW_RS(0, -32767); PW_STEP(16);                 /* SIDEARM */
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R] == 2 && v.slot_entry[SL_WHEEL_SLOT_SIDEARM_L] == -1
           && v.slot_total[SL_WHEEL_SLOT_SIDEARM_L] == 0 && v.slot_left[SL_WHEEL_SLOT_SIDEARM_L] == -1,
           "SIDEARM stepped to DD44 -> its AKIMBO is empty at once (DD44 has no partner)", pw_st());
        PW_DL(1); PW_STEP(16); PW_DL(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R] == 1 && v.slot_entry[SL_WHEEL_SLOT_SIDEARM_L] == 1
           && v.slot_left[SL_WHEEL_SLOT_SIDEARM_L] == 1,
           "SIDEARM stepped back to PP7 -> its AKIMBO offers the PP7 pair again", pw_st());
        PW_RS(-23170, -23170); PW_STEP(16);           /* SIDEARM's AKIMBO */
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.selected_slot == SL_WHEEL_SLOT_SIDEARM_L && v.slot_left[SL_WHEEL_SLOT_SIDEARM_L] == 1
           && v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R] == 1,
           "d-pad on SIDEARM's AKIMBO with one partner -> stays on it; the right slot is not moved", pw_st());
        PW_RS(-23170, 23170); PW_STEP(16);            /* LONGARM */
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_entry[SL_WHEEL_SLOT_LONGARM_R] == 4 && v.slot_entry[SL_WHEEL_SLOT_LONGARM_L] == 4
           && v.slot_total[SL_WHEEL_SLOT_LONGARM_L] == 2 && v.slot_left[SL_WHEEL_SLOT_LONGARM_L] == 4,
           "LONGARM stepped to AR33 -> its AKIMBO at once lists AR33's two partners, AR33 first", pw_st());
        ck(v.slot_entry[SL_WHEEL_SLOT_SIDEARM_L] == 1 && v.slot_left[SL_WHEEL_SLOT_SIDEARM_L] == 1,
           "... SIDEARM's AKIMBO is untouched by LONGARM's change", pw_st());
        PW_RS(-32767, 0); PW_STEP(16);                 /* LONGARM's AKIMBO */
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.selected_slot == SL_WHEEL_SLOT_LONGARM_L && v.slot_left[SL_WHEEL_SLOT_LONGARM_L] == 3
           && v.slot_pos[SL_WHEEL_SLOT_LONGARM_L] == 2 && v.slot_entry[SL_WHEEL_SLOT_LONGARM_R] == 4,
           "d-pad on LONGARM's AKIMBO -> its second partner (KF7), the right gun unchanged", pw_st());
        /* The right gun changes away and back: the partner list is the new
         * gun's, from its first entry - never a cursor left over from the
         * list it had before. */
        PW_RS(-23170, 23170); PW_STEP(16);            /* LONGARM */
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_entry[SL_WHEEL_SLOT_LONGARM_R] == 3 && v.slot_entry[SL_WHEEL_SLOT_LONGARM_L] == -1,
           "LONGARM stepped on wraps to KF7 (its category holds only KF7 and AR33) -> its AKIMBO empty", pw_st());
        PW_DL(1); PW_STEP(16); PW_DL(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_entry[SL_WHEEL_SLOT_LONGARM_R] == 4 && v.slot_left[SL_WHEEL_SLOT_LONGARM_L] == 4
           && v.slot_pos[SL_WHEEL_SLOT_LONGARM_L] == 1,
           "... and back to AR33 -> its AKIMBO starts again at AR33's first partner, not the old KF7", pw_st());
        PW_RS(-32767, 0); PW_STEP(16);                 /* LONGARM's AKIMBO */
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 14 && stub_req_item == 14
           && stub_req_left == 12 && stub_wheel_toggles == t0,
           "LB released on LONGARM's AKIMBO -> AR33 equipped with KF7 in the left hand", pw_st());
        ck(sl_settings_get(SL_SET_WHEEL_SLOT_1) == 5 && sl_settings_get(SL_SET_WHEEL_SLOT_3) == 14
           && sl_settings_get(SL_SET_WHEEL_SLOT_2) == 0 && sl_settings_get(SL_SET_WHEEL_SLOT_4) == 0,
           "stored by identity: wheel_slot_1 = SIDEARM's PP7, wheel_slot_3 = LONGARM's AR33, 2 and 4 untouched", "");
        PW_IDLE();
        PW_OPEN();
        (void) sl_input_weapon_wheel_get(&v);
        ck(PW_ON() && v.slot_entry[SL_WHEEL_SLOT_LONGARM_R] == 4 && v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R] == 1
           && v.slot_entry[SL_WHEEL_SLOT_LONGARM_L] == 4,
           "reopened: LONGARM reads its stored AR33 back (the default would be KF7)", pw_st());
        /* The game withdraws a partner while the ring is open: the snapshot
         * is the game's word, and the AKIMBO slot follows it. */
        stub_items.items[4].left_n = 0;
        PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_entry[SL_WHEEL_SLOT_LONGARM_L] == -1 && v.slot_total[SL_WHEEL_SLOT_LONGARM_L] == 0,
           "the snapshot offers AR33 no partner any more -> LONGARM's AKIMBO is empty on the next poll", pw_st());
        r0 = stub_wheel_requests;
        PW_RS(-32767, 0); PW_STEP(16);
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0,
           "LB released on that empty AKIMBO slot -> nothing equipped", pw_st());
        PW_IDLE();
    }

    printf("\n== CONTROLLER WEAPON WHEEL: the right-stick click selects and keeps the ring open ==\n");
    pw_guns(); PW_IDLE();
    {
        sl_wheel_view v;
        PW_OPEN();
        PW_RS(23170, 23170); PW_STEP(16);              /* EQUIPMENT: KEY A, index 16 */
        r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
        PW_R3(1); PW_STEP(16);
        ck(PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 16 && stub_req_item == 40
           && stub_req_left == 0 && stub_wheel_toggles == t0 && act_on == 0,
           "R3 on EQUIPMENT -> KEY A requested, the ring STAYS OPEN, no tap, no game action", pw_st());
        PW_STEP(16); PW_STEP(16);
        ck(PW_ON() && stub_wheel_requests == r0 + 1, "R3 held -> no repeat", pw_st());
        pw_apply(); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_held[SL_WHEEL_SLOT_EQUIPMENT] && !v.slot_held[SL_WHEEL_SLOT_MELEE] && v.items.current == 6,
           "the game equips it -> the ring marks EQUIPMENT as in hand on the next poll, MELEE no longer", pw_st());
        PW_R3(0); PW_STEP(16);
        PW_RS(-23170, -23170); PW_STEP(16);            /* SIDEARM's AKIMBO: PP7 + PP7 */
        PW_R3(1); PW_STEP(16);
        ck(PW_ON() && stub_wheel_requests == r0 + 2 && stub_req_index == 11 && stub_req_item == 5
           && stub_req_left == 5,
           "a second R3 in the same hold, on SIDEARM's AKIMBO -> the PP7 pair requested, still open", pw_st());
        pw_apply(); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_held[SL_WHEEL_SLOT_SIDEARM_L] && !v.slot_held[SL_WHEEL_SLOT_SIDEARM_R]
           && !v.slot_held[SL_WHEEL_SLOT_EQUIPMENT] && v.items.current_left == 5,
           "the pair lands -> its AKIMBO slot is marked in hand, not SIDEARM alone", pw_st());
        PW_R3(0); PW_STEP(16);
        /* THE SAME POLL: the stick reaches MELEE and the click lands together. */
        PW_RS(23170, -23170); PW_R3(1); PW_STEP(16);
        ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_MELEE && stub_wheel_requests == r0 + 3
           && stub_req_index == 10 && stub_req_left == 0,
           "stick to MELEE and R3 in ONE poll -> HANDS requested (the click reads the new sector)", pw_st());
        pw_apply(); PW_R3(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(v.slot_held[SL_WHEEL_SLOT_MELEE] && !v.slot_held[SL_WHEEL_SLOT_SIDEARM_L] && v.items.current_left == 0,
           "back to the empty hands -> MELEE in hand, the pair's mark gone", pw_st());
        /* THE HUB AND AN EMPTY SLOT: the click does nothing there. */
        PW_RS(0, 0); PW_STEP(16);
        PW_R3(1); PW_STEP(16); PW_R3(0); PW_STEP(16);
        ck(PW_ON() && pw_sel() == -1 && stub_wheel_requests == r0 + 3,
           "R3 in the hub -> nothing requested, still open", pw_st());
        stub_items.items[4].left_n = 0;               /* AR33 loses its partners */
        PW_RS(-32767, 0); PW_STEP(16);                 /* LONGARM's AKIMBO, now empty */
        PW_R3(1); PW_STEP(16); PW_R3(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_LONGARM_L && v.slot_entry[SL_WHEEL_SLOT_LONGARM_L] == -1
           && stub_wheel_requests == r0 + 3,
           "R3 on an empty AKIMBO slot -> nothing requested", pw_st());
        /* THE RELEASE AFTER A CLICK ONLY CLOSES. The stick is on EQUIPMENT,
         * which a plain release would equip. */
        PW_RS(23170, 23170); PW_STEP(16);
        r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 && stub_wheel_toggles == t0,
           "LB released after an R3 selection -> the ring closes, NO second equip from the sector under the stick", pw_st());
        PW_IDLE();
        pw_guns(); PW_IDLE();
        /* The next opening starts afresh: no click, so the release selects. */
        PW_OPEN(); PW_RS(23170, -23170); PW_STEP(16);
        r0 = stub_wheel_requests;
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 10,
           "the next opening with no click -> the release selects as before (HANDS)", pw_st());
        PW_IDLE();
        /* A click already down when the ring opens is not a selection. */
        PW_R3(1); PW_STEP(16);
        r0 = stub_wheel_requests;
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        PW_STEP(16);
        ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT && stub_wheel_requests == r0,
           "R3 already held at the open, stick onto EQUIPMENT -> no selection", pw_st());
        PW_R3(0); PW_STEP(16); PW_R3(1); PW_STEP(16);
        ck(PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 16,
           "... released and pressed again -> that NEW press selects", pw_st());
        PW_IDLE();
    }

    printf("\n== CONTROLLER WEAPON WHEEL: the click is the opener pad's, and no one else's ==\n");
    {
        /* Pad 2's click cannot select on pad 1's ring: touching pad 2 makes
         * it the active pad, which cancels pad 1's gesture before anything. */
        stub_pad2_present = 1; memset(stub_pad2b, 0, sizeof stub_pad2b); memset(stub_pad2a, 0, sizeof stub_pad2a);
        sl_input_live_device_change(); PW_STEP(16);
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
        /* Two polls: the first makes pad 2 the active pad (read_pad runs
         * after the wheel block), the second sees the opener pad gone. */
        stub_pad2b[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = 1; PW_STEP(16); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 && stub_wheel_toggles == t0,
           "pad 2's R3 during pad 1's ring -> pad 1's ring cancelled, nothing equipped", pw_st());
        stub_pad2b[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = 0; PW_LB(0); PW_RS(0, 0); PW_STEP(16);
        ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0, "... pad 1's LB released afterwards -> no equip, no tap", pw_st());
        stub_pad2_present = 0; sl_input_live_device_change(); PW_STEP(16);
        stub_padb[SDL_CONTROLLER_BUTTON_A] = 1; PW_STEP(16); stub_padb[SDL_CONTROLLER_BUTTON_A] = 0;
        PW_IDLE();
        /* Unplugged mid-gesture with the click down: nothing equips, ever. */
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
        stub_pad_present = 0; sl_input_live_device_change(); PW_R3(1); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0, "pad unplugged, R3 down -> ring shut, nothing equipped", pw_st());
        PW_LB(0); PW_R3(0); PW_STEP(16);
        stub_pad_present = 1; sl_input_live_device_change(); PW_IDLE();
        ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0, "... plugged back in -> still nothing", pw_st());
        /* A keyboard / mouse ring ignores the pad's click. */
        sl_input_live_click(SDL_BUTTON_LEFT, 1); PW_STEP(16);
        stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(10); PW_STEP(250);
        stub_dx = PHYS_DX(45); stub_dy = PHYS_DY(45); PW_STEP(16); stub_dx = stub_dy = 0;
        r0 = stub_wheel_requests;
        PW_R3(1); PW_STEP(16); PW_R3(0); PW_STEP(16);
        ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT && stub_wheel_requests == r0,
           "Q ring pointed at EQUIPMENT, pad R3 clicked -> nothing (the gesture is the keyboard's)", pw_st());
        stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 16,
           "... Q released -> the release selects as before (KEY A)", pw_st());
        /* Give the capture back (a focus loss releases it), so the sections
         * after this one start as the pad-only player they assume. */
        sl_input_live_focus(0); PW_STEP(16); sl_input_live_focus(1);
        PW_IDLE();
        ck(stub_relmode == 0, "the pointer is released again for the sections that follow", "");
    }

    printf("\n== CONTROLLER WEAPON WHEEL: the ring's click never reaches a bound action ==\n");
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_GREEN_THUMB); PW_STEP(16);
    PW_IDLE();
    ck(pw_src_is(SL_ACT_AIM, 1, "pad:RS") && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB"),
       "GREEN THUMB, wheel on: AIM's second source is R3, LB opens the ring", "");
    PW_R3(1); PW_STEP(16);
    ck((act_held & (1u << ACT_AIM)) != 0, "control: R3 outside the ring -> AIM held", pw_st());
    PW_R3(0); PW_STEP(16); PW_STEP(16);
    {
        int pulses = 0;
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        r0 = stub_wheel_requests;
        PW_R3(1); PW_STEP(16);
        ck(PW_ON() && stub_wheel_requests == r0 + 1 && act_on == 0,
           "R3 in the ring -> selects, and no action is published while open", pw_st());
        PW_LB(0); PW_STEP(16);
        pulses += act_pulse[ACT_AIM];
        ck(!PW_ON() && (act_held & (1u << ACT_AIM)) == 0,
           "LB released with R3 still held -> ring shut, AIM NOT held (the click was the ring's)", pw_st());
        PW_STEP(16); PW_STEP(16);
        pulses += act_pulse[ACT_AIM];
        ck((act_held & (1u << ACT_AIM)) == 0 && pulses == 0,
           "... R3 still held two polls later -> still no AIM, and no AIM edge at any point", pw_st());
        PW_R3(0); PW_STEP(16);
        PW_R3(1); PW_STEP(16);
        ck((act_held & (1u << ACT_AIM)) != 0 && act_pulse[ACT_AIM] != 0,
           "R3 released, then pressed again -> AIM again, as a fresh press", pw_st());
        PW_R3(0); PW_STEP(16);
        /* A click in the hub selects nothing and is the ring's all the same. */
        PW_OPEN();
        PW_R3(1); PW_STEP(16);
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && (act_held & (1u << ACT_AIM)) == 0,
           "R3 in the hub, held across the close -> no AIM either", pw_st());
        PW_IDLE();
    }
    sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT); PW_STEP(16);

    printf("\n== CONTROLLER WEAPON WHEEL: R3 under TOGGLE, and R3 as the opener ==\n");
    sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_TOGGLE); PW_IDLE();
    PW_LB(1); PW_STEP(16); PW_LB(0); PW_STEP(16);
    PW_RS(23170, 23170); PW_STEP(16);
    r0 = stub_wheel_requests;
    PW_R3(1); PW_STEP(16); PW_R3(0); PW_STEP(16);
    ck(PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 16,
       "TOGGLE: R3 selects KEY A and the ring stays open", pw_st());
    PW_LB(1); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1,
       "TOGGLE: the closing LB press after a click closes without a second equip", pw_st());
    PW_LB(0); PW_STEP(16);
    sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_HOLD); PW_IDLE();
    {
        sl_bind_source rs;
        sl_bindings_source_parse("pad:RS", &rs);
        sl_bindings_set(SL_ACT_WEAPON_WHEEL, 1, 1, &rs, &from); PW_STEP(16);
        ck(pw_src_is(SL_ACT_WEAPON_WHEEL, 1, "pad:RS"), "R3 bound to WEAPON WHEEL in the editor", "");
        PW_IDLE();
        r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
        PW_R3(1); PW_STEP(10); PW_STEP(250);
        PW_RS(23170, 23170); PW_STEP(16); PW_STEP(16);
        ck(PW_ON() && stub_wheel_requests == r0, "R3 as the opener, held -> the ring is open and R3 selects nothing", pw_st());
        PW_R3(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 16 && stub_wheel_toggles == t0,
           "... released -> the ordinary release equips once (KEY A)", pw_st());
        PW_IDLE();
        sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_TOGGLE); PW_IDLE();
        r0 = stub_wheel_requests;
        PW_R3(1); PW_STEP(16); PW_R3(0); PW_STEP(16);
        PW_RS(23170, 23170); PW_STEP(16);
        ck(PW_ON() && stub_wheel_requests == r0, "TOGGLE, R3 the opener: a click opens it, selecting nothing", pw_st());
        PW_R3(1); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 16,
           "... the closing click equips KEY A exactly once", pw_st());
        PW_R3(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1, "... and releasing it does not reopen", pw_st());
        sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_HOLD); PW_IDLE();
        sl_bindings_reset_defaults(); PW_STEP(16);
        ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB")
           && pw_src_is(SL_ACT_WEAPON_WHEEL, 1, "none"),
           "defaults restored: DEFAULT, LB opens the ring", "");
    }

    printf("\n== CONTROLLER WEAPON WHEEL: each gun slot cycles its own category ==\n");
    {
#define PW_GS (SL_WHEEL_ITEM_GUN | SL_WHEEL_ITEM_SIDEARM)
#define PW_GL SL_WHEEL_ITEM_GUN
        /* A recorded Dam run before the KF7 (decoded from its .wheel
         * sidecar): the empty hands, PP7 (S), DD44 and the Covert Modem, in the
         * game's sorted order. Two sidearms and no longarm. */
        static const pw_ent dam2[] = {
            { 1,  SL_WHEEL_CLASS_MELEE,     SL_WHEEL_ITEM_BARE, SL_WHEEL_GRP_COUNT,  "HANDS" },
            { 5,  SL_WHEEL_CLASS_GUN,       PW_GS,              SL_WHEEL_GRP_PISTOL, "PP7 (S)" },
            { 6,  SL_WHEEL_CLASS_GUN,       PW_GS,              SL_WHEEL_GRP_PISTOL, "DD44" },
            { 47, SL_WHEEL_CLASS_EQUIPMENT, 0,                  SL_WHEEL_GRP_COUNT,  "COVERT MODEM" },
        };
        /* ...and after it: the KF7 joins - the three guns that run ends with. */
        static const pw_ent dam3[] = {
            { 1,  SL_WHEEL_CLASS_MELEE,     SL_WHEEL_ITEM_BARE, SL_WHEEL_GRP_COUNT,  "HANDS" },
            { 5,  SL_WHEEL_CLASS_GUN,       PW_GS,              SL_WHEEL_GRP_PISTOL, "PP7 (S)" },
            { 6,  SL_WHEEL_CLASS_GUN,       PW_GS,              SL_WHEEL_GRP_PISTOL, "DD44" },
            { 8,  SL_WHEEL_CLASS_GUN,       PW_GL,              SL_WHEEL_GRP_RIFLE,  "KF7" },
            { 47, SL_WHEEL_CLASS_EQUIPMENT, 0,                  SL_WHEEL_GRP_COUNT,  "COVERT MODEM" },
        };
        /* Every kind at once: three sidearms (a machine pistol among them),
         * three longarms (an SMG held like a rifle, a rifle, a launcher that
         * also lives in EXPLOSIVE) and a grenade. */
        static const pw_ent mix[] = {
            { 1,  SL_WHEEL_CLASS_MELEE,     SL_WHEEL_ITEM_BARE, SL_WHEEL_GRP_COUNT,    "HANDS" },
            { 5,  SL_WHEEL_CLASS_GUN,       PW_GS,              SL_WHEEL_GRP_PISTOL,   "PP7 (S)" },
            { 6,  SL_WHEEL_CLASS_GUN,       PW_GS,              SL_WHEEL_GRP_PISTOL,   "DD44" },
            { 7,  SL_WHEEL_CLASS_GUN,       PW_GS,              SL_WHEEL_GRP_SMG,      "KLOBB" },
            { 8,  SL_WHEEL_CLASS_GUN,       PW_GL,              SL_WHEEL_GRP_RIFLE,    "KF7" },
            { 10, SL_WHEEL_CLASS_GUN,       PW_GL,              SL_WHEEL_GRP_SMG,      "D5K" },
            { 25, SL_WHEEL_CLASS_EXPLOSIVE, PW_GL,              SL_WHEEL_GRP_LAUNCHER, "ROCKET LAUNCH" },
            { 26, SL_WHEEL_CLASS_EXPLOSIVE, 0,                  SL_WHEEL_GRP_COUNT,    "GRENADE" },
        };
        /* Spent single-use items, as the producer marks them: the grenades
         * thrown, the modem installed - still in the game's inventory. */
        static const pw_ent spent[] = {
            { 1,  SL_WHEEL_CLASS_MELEE,     SL_WHEEL_ITEM_BARE,  SL_WHEEL_GRP_COUNT,  "HANDS" },
            { 4,  SL_WHEEL_CLASS_GUN,       PW_GS,               SL_WHEEL_GRP_PISTOL, "PP7" },
            { 26, SL_WHEEL_CLASS_EXPLOSIVE, SL_WHEEL_ITEM_SPENT, SL_WHEEL_GRP_COUNT,  "GRENADE" },
            { 29, SL_WHEEL_CLASS_EXPLOSIVE, 0,                   SL_WHEEL_GRP_COUNT,  "REMOTE MINE" },
            { 40, SL_WHEEL_CLASS_EQUIPMENT, 0,                   SL_WHEEL_GRP_COUNT,  "KEY A" },
            { 41, SL_WHEEL_CLASS_EQUIPMENT, 0,                   SL_WHEEL_GRP_COUNT,  "KEY B" },
            { 47, SL_WHEEL_CLASS_EQUIPMENT, SL_WHEEL_ITEM_SPENT, SL_WHEEL_GRP_COUNT,  "COVERT MODEM" },
        };
        sl_wheel_view v;
        char msg[200];
        int seen[SL_WHEEL_MAX_ITEMS], i, e0, ok;

        /* LONGARM's stored choice is a pistol - the state a cross-category
         * fallback could once leave behind. */
        sl_settings_set(SL_SET_WHEEL_SLOT_1, 6);
        sl_settings_set(SL_SET_WHEEL_SLOT_3, 5);
        pw_set(dam2, 4, 21, 1); PW_IDLE();
        PW_OPEN();
        (void) sl_input_weapon_wheel_get(&v);
        snprintf(msg, sizeof msg, "SIDEARM %d of %d, LONGARM %d of %d, AKIMBOs %d/%d", v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R],
                 v.slot_total[SL_WHEEL_SLOT_SIDEARM_R], v.slot_entry[SL_WHEEL_SLOT_LONGARM_R],
                 v.slot_total[SL_WHEEL_SLOT_LONGARM_R], v.slot_entry[SL_WHEEL_SLOT_SIDEARM_L],
                 v.slot_entry[SL_WHEEL_SLOT_LONGARM_L]);
        ck(PW_ON() && v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R] == 2 && v.slot_total[SL_WHEEL_SLOT_SIDEARM_R] == 2,
           "two sidearms, no longarm: SIDEARM shows its stored DD44, and counts 2 (PP7 (S), DD44)", msg);
        ck(v.slot_entry[SL_WHEEL_SLOT_LONGARM_R] == -1 && v.slot_total[SL_WHEEL_SLOT_LONGARM_R] == 0
           && v.slot_entry[SL_WHEEL_SLOT_LONGARM_L] == -1 && v.slot_total[SL_WHEEL_SLOT_LONGARM_L] == 0,
           "... LONGARM is EMPTY with 0 - its stored PP7 (S) is a sidearm and nothing crosses over", msg);
        PW_RS(0, -32767); PW_STEP(16);                 /* SIDEARM */
        e0 = v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R];
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ok = v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R] == 1;
        PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(ok && v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R] == e0 && v.slot_total[SL_WHEEL_SLOT_SIDEARM_R] == 2,
           "... SIDEARM steps DD44 -> PP7 (S) -> DD44: a cycle of the two sidearms only", pw_st());
        PW_RS(-23170, 23170); PW_STEP(16);            /* LONGARM */
        r0 = stub_wheel_requests;
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 && pw_sel() == -9,
           "... LB released on the empty LONGARM -> nothing equipped", pw_st());
        ck(sl_settings_get(SL_SET_WHEEL_SLOT_3) == 5,
           "... and LONGARM's stored choice is kept as it was (an empty slot stores nothing)", "");
        PW_IDLE();

        /* The run's three guns, with the same stored pistol. */
        sl_settings_set(SL_SET_WHEEL_SLOT_1, 6);
        sl_settings_set(SL_SET_WHEEL_SLOT_3, 5);
        pw_set(dam3, 5, 22, 1); PW_IDLE();
        PW_OPEN();
        (void) sl_input_weapon_wheel_get(&v);
        snprintf(msg, sizeof msg, "SIDEARM %d of %d, LONGARM %d of %d", v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R],
                 v.slot_total[SL_WHEEL_SLOT_SIDEARM_R], v.slot_entry[SL_WHEEL_SLOT_LONGARM_R],
                 v.slot_total[SL_WHEEL_SLOT_LONGARM_R]);
        ck(v.slot_entry[SL_WHEEL_SLOT_SIDEARM_R] == 2 && v.slot_total[SL_WHEEL_SLOT_SIDEARM_R] == 2
           && v.slot_entry[SL_WHEEL_SLOT_LONGARM_R] == 3 && v.slot_total[SL_WHEEL_SLOT_LONGARM_R] == 1,
           "PP7 (S), DD44, KF7: SIDEARM DD44 of 2, LONGARM KF7 of 1 - never PP7 (S), and no total of 3", msg);
        PW_RS(-23170, 23170); PW_STEP(16);            /* LONGARM */
        r0 = stub_wheel_requests;
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 13 && stub_req_item == 8,
           "... LB released on LONGARM -> the KF7 equipped", pw_st());
        PW_IDLE();

        /* Every kind at once. */
        sl_settings_set(SL_SET_WHEEL_SLOT_1, 0);
        sl_settings_set(SL_SET_WHEEL_SLOT_3, 0);
        pw_set(mix, 8, 23, 0); PW_IDLE();
        PW_OPEN();
        (void) sl_input_weapon_wheel_get(&v);
        snprintf(msg, sizeof msg, "SIDEARM of %d, LONGARM of %d, EXPLOSIVE of %d",
                 v.slot_total[SL_WHEEL_SLOT_SIDEARM_R], v.slot_total[SL_WHEEL_SLOT_LONGARM_R],
                 v.slot_total[SL_WHEEL_SLOT_EXPLOSIVE]);
        ck(v.slot_total[SL_WHEEL_SLOT_SIDEARM_R] == 3 && v.slot_total[SL_WHEEL_SLOT_LONGARM_R] == 3
           && v.slot_total[SL_WHEEL_SLOT_EXPLOSIVE] == 2,
           "mixed: SIDEARM counts 3 (PP7 (S), DD44, Klobb), LONGARM 3 (KF7, D5K, launcher), EXPLOSIVE 2", msg);
        {
            static const struct { int slot, x, y, n; int want[3]; const char *what; } walk[] = {
                { SL_WHEEL_SLOT_SIDEARM_R,      0, -32767, 3, { 1, 2, 3 }, "SIDEARM walks exactly PP7 (S), DD44, Klobb and comes back" },
                { SL_WHEEL_SLOT_LONGARM_R, -23170,  23170, 3, { 4, 5, 6 }, "LONGARM walks exactly KF7, D5K, the launcher and comes back" },
            };
            int w;
            for (w = 0; w < 2; w++) {
                int start, step;
                memset(seen, 0, sizeof seen);
                PW_RS(walk[w].x, walk[w].y); PW_STEP(16);
                (void) sl_input_weapon_wheel_get(&v);
                start = v.slot_entry[walk[w].slot];
                ok = 1;
                for (step = 0; step < walk[w].n; step++) {
                    (void) sl_input_weapon_wheel_get(&v);
                    i = v.slot_entry[walk[w].slot];
                    if (i < 0 || i >= SL_WHEEL_MAX_ITEMS) { ok = 0; break; }
                    seen[i]++;
                    PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
                }
                (void) sl_input_weapon_wheel_get(&v);
                for (i = 0; i < 3; i++) if (seen[walk[w].want[i]] != 1) ok = 0;
                snprintf(msg, sizeof msg, "start %d, end %d, seen %d %d %d", start, v.slot_entry[walk[w].slot],
                         seen[walk[w].want[0]], seen[walk[w].want[1]], seen[walk[w].want[2]]);
                ck(ok && v.slot_entry[walk[w].slot] == start, walk[w].what, msg);
            }
        }
        r0 = stub_wheel_requests;
        PW_RS(0, 0); PW_STEP(16); PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0, "... released in the hub -> nothing equipped", pw_st());
        PW_IDLE();

        /* Spent single-use items are not offered. */
        pw_set(spent, 7, 24, 1); PW_IDLE();
        PW_OPEN();
        (void) sl_input_weapon_wheel_get(&v);
        snprintf(msg, sizeof msg, "EQUIPMENT %d of %d, EXPLOSIVE %d of %d", v.slot_entry[SL_WHEEL_SLOT_EQUIPMENT],
                 v.slot_total[SL_WHEEL_SLOT_EQUIPMENT], v.slot_entry[SL_WHEEL_SLOT_EXPLOSIVE],
                 v.slot_total[SL_WHEEL_SLOT_EXPLOSIVE]);
        ck(v.slot_total[SL_WHEEL_SLOT_EQUIPMENT] == 2 && v.slot_total[SL_WHEEL_SLOT_EXPLOSIVE] == 1
           && v.slot_entry[SL_WHEEL_SLOT_EXPLOSIVE] == 3,
           "spent modem and grenades: EQUIPMENT counts 2 (the keys), EXPLOSIVE 1 (the mine)", msg);
        PW_RS(23170, 23170); PW_STEP(16);              /* EQUIPMENT */
        memset(seen, 0, sizeof seen);
        for (i = 0; i < 4; i++) {
            (void) sl_input_weapon_wheel_get(&v);
            if (v.slot_entry[SL_WHEEL_SLOT_EQUIPMENT] >= 0) seen[v.slot_entry[SL_WHEEL_SLOT_EQUIPMENT]]++;
            PW_DR(1); PW_STEP(16); PW_DR(0); PW_STEP(16);
        }
        ck(seen[4] == 2 && seen[5] == 2 && seen[6] == 0,
           "... stepping EQUIPMENT four times visits KEY A and KEY B only, never the installed modem", pw_st());
        /* A second modem is picked up while the ring is open. */
        stub_items.items[6].flags = 0; stub_items.serial = 25; PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(PW_ON() && v.slot_total[SL_WHEEL_SLOT_EQUIPMENT] == 3,
           "the modem usable again mid-ring (serial advanced) -> EQUIPMENT counts 3", pw_st());
        /* Everything in EQUIPMENT used up mid-ring. */
        stub_items.items[4].flags = stub_items.items[5].flags = stub_items.items[6].flags = SL_WHEEL_ITEM_SPENT;
        stub_items.serial = 26; PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&v);
        ck(PW_ON() && v.slot_total[SL_WHEEL_SLOT_EQUIPMENT] == 0 && v.slot_entry[SL_WHEEL_SLOT_EQUIPMENT] == -1,
           "every equipment entry spent mid-ring -> EQUIPMENT empty, 0", pw_st());
        PW_RS(23170, 23170); PW_STEP(16);
        r0 = stub_wheel_requests;
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0,
           "... LB released on it -> nothing equipped (no spent item is ever requested)", pw_st());
        PW_IDLE();
        sl_settings_set(SL_SET_WHEEL_SLOT_1, 0);
        sl_settings_set(SL_SET_WHEEL_SLOT_3, 0);
#undef PW_GS
#undef PW_GL
    }
    pw_items(); PW_IDLE();

    printf("\n== CONTROLLER WEAPON WHEEL: closure without an equip ==\n");
    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    stub_pad_present = 0; sl_input_live_device_change(); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0, "the pad unplugged mid-gesture -> ring shut, nothing equipped", pw_st());
    PW_STEP(16); PW_STEP(300);
    ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0, "... and nothing later either (no tap)", pw_st());
    PW_LB(0);
    stub_pad_present = 1; sl_input_live_device_change(); PW_IDLE();

    /* ANOTHER PAD TAKES OVER: pad 1 opens, pad 2 is touched. */
    stub_pad2_present = 1; memset(stub_pad2b, 0, sizeof stub_pad2b); memset(stub_pad2a, 0, sizeof stub_pad2a);
    sl_input_live_device_change(); PW_STEP(16);
    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT, "two pads: pad 1 opens and points", pw_st());
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    stub_pad2b[SDL_CONTROLLER_BUTTON_A] = 1; PW_STEP(16);
    stub_pad2b[SDL_CONTROLLER_BUTTON_A] = 0; PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0, "pad 2 touched -> pad 1's ring shut, nothing equipped", pw_st());
    PW_LB(0); PW_RS(0, 0); PW_STEP(16);
    ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0, "pad 1's LB released afterwards -> no equip, no tap", pw_st());
    /* The first poll only makes pad 2 the active pad (read_pad runs after
     * the wheel block); its LB is the ring's from the next poll on. */
    stub_pad2b[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = 1; PW_STEP(10); PW_STEP(10); PW_STEP(250);
    ck(PW_ON(), "pad 2's own LB held -> pad 2 opens a ring of its own", pw_st());
    stub_pad2a[SDL_CONTROLLER_AXIS_RIGHTX] = 23170;
    stub_pad2a[SDL_CONTROLLER_AXIS_RIGHTY] = 23170; PW_STEP(16);
    r0 = stub_wheel_requests;
    stub_pad2b[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = 0; PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 12,
       "pad 2 points and releases -> KEY A equipped", pw_st());
    stub_pad2a[SDL_CONTROLLER_AXIS_RIGHTX] = 0;
    stub_pad2a[SDL_CONTROLLER_AXIS_RIGHTY] = 0; PW_STEP(16);
    stub_pad2_present = 0; sl_input_live_device_change(); PW_STEP(16);
    stub_padb[SDL_CONTROLLER_BUTTON_A] = 1; PW_STEP(16); stub_padb[SDL_CONTROLLER_BUTTON_A] = 0;
    PW_IDLE();

    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    sl_input_live_focus(0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0, "focus lost mid-gesture -> ring shut, nothing equipped", pw_st());
    PW_LB(0); PW_RS(0, 0); PW_STEP(16);
    ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0, "... LB released unfocused -> no equip, no tap", pw_st());
    sl_input_live_focus(1); PW_IDLE();

    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    stub_menu = H_MENU_WATCH; PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0, "the watch opens mid-gesture -> ring shut, nothing equipped", pw_st());
    PW_LB(0); PW_RS(0, 0); PW_STEP(16);
    ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0, "... LB released in the watch -> no equip, no tap", pw_st());
    stub_menu = 0; PW_IDLE();

    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    sl_settings_set(SL_SET_WEAPON_WHEEL, 0); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 && pw_src_is(SL_ACT_AIM, 1, "pad:LB"),
       "WEAPON WHEEL turned off mid-gesture -> ring shut, nothing equipped, LB is AIM's again", pw_st());
    PW_RS(0, 0); PW_STEP(16);
    ck((act_held & (1u << ACT_AIM)) != 0, "... the still-held LB now aims", pw_st());
    PW_LB(0); PW_STEP(16);
    ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0, "... released -> no wheel request", pw_st());
    sl_settings_set(SL_SET_WEAPON_WHEEL, 1); PW_IDLE();

    printf("\n== CONTROLLER WEAPON WHEEL: TOGGLE, and the right stick under SOUTHPAW sticks ==\n");
    sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_TOGGLE); PW_IDLE();
    PW_LB(1); PW_STEP(16);
    ck(PW_ON() && pw_sel() == -1, "TOGGLE: LB press -> the ring opens at once, in the hub", pw_st());
    PW_LB(0); PW_STEP(16);
    ck(PW_ON(), "TOGGLE: LB released -> still open", pw_st());
    PW_RS(23170, 23170); PW_STEP(16);
    r0 = stub_wheel_requests;
    PW_LB(1); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 12,
       "TOGGLE: second LB press with the stick on EQUIPMENT -> KEY A equipped, shut", pw_st());
    PW_LB(0); PW_RS(0, 0); PW_STEP(16); PW_STEP(16);
    PW_LB(1); PW_STEP(16); PW_LB(0); PW_STEP(16);
    ck(PW_ON() && pw_sel() == -1, "TOGGLE: reopened in the hub", pw_st());
    PW_RS(23170, 23170); PW_STEP(16); PW_RS(0, 0); PW_STEP(16);
    r0 = stub_wheel_requests;
    PW_LB(1); PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 && pw_sel() == -9,
       "TOGGLE: stick let go to the hub, then LB pressed -> shut, nothing equipped", pw_st());
    PW_LB(0); PW_STEP(16);
    ck(!PW_ON(), "TOGGLE: releasing that press does not reopen", pw_st());
    sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_HOLD); PW_IDLE();
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_SOUTHPAW); PW_IDLE();
    PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
    ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT,
       "SOUTHPAW sticks: the PHYSICAL right stick still points", pw_st());
    PW_RS(0, 0); PW_STEP(16);
    ck(PW_ON() && pw_sel() == -1, "SOUTHPAW sticks: ... and its return still re-centres", pw_st());
    PW_IDLE();
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_DEFAULT); PW_IDLE();

    printf("\n== CONTROLLER WEAPON WHEEL: the keyboard / mouse ring is unchanged ==\n");
    r0 = stub_wheel_requests;
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(10); PW_STEP(250);
    ck(!PW_ON(), "Q held, pointer NOT captured -> no ring (the KBM ring still needs the capture)", pw_st());
    PW_IDLE();
    sl_input_live_click(SDL_BUTTON_LEFT, 1); PW_STEP(16);
    ck(stub_relmode == 1, "a click captures", pw_st());
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(10); PW_STEP(250);
    ck(PW_ON() && pw_sel() == -1, "Q held 250 ms, captured -> ring in the hub", pw_st());
    PW_LB(1); PW_STEP(16); PW_LB(0); PW_STEP(16);
    ck(PW_ON(), "LB pressed and released during a Q gesture -> not its gesture, still open", pw_st());
    stub_dx = PHYS_DX(45); stub_dy = PHYS_DY(45); PW_STEP(16); stub_dx = stub_dy = 0;
    ck(pw_sel() == SL_WHEEL_SLOT_EQUIPMENT, "mouse DOWN-RIGHT 45,45 -> EQUIPMENT", pw_st());
    PW_STEP(16); PW_STEP(16);
    ck(pw_sel() == SL_WHEEL_SLOT_EQUIPMENT,
       "mouse selection with the pad's stick at rest -> kept (only a stick selection returns to the hub)", pw_st());
    stub_keys[SDL_SCANCODE_D] = 1; PW_STEP(16); stub_keys[SDL_SCANCODE_D] = 0; PW_STEP(16);
    ck(pw_eq_entry() == 3 && ch_strafe == 0, "D -> next item (KEY B), no strafe", pw_st());
    r0 = stub_wheel_requests;
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 13, "Q released -> KEY B equipped", pw_st());
    PW_IDLE();

    printf("\n== Q DOUBLE TAP: previous selected item, no holster ==\n");
    /* The keyboard gesture is captured here. Give the snapshot two observed
     * choices so the previous item is unambiguous. */
    stub_items.current = 2; PW_STEP(16);  /* KEY A */
    stub_items.current = 3; PW_STEP(16);  /* KEY B */
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    ck(stub_wheel_requests == r0 && stub_wheel_toggles == t0,
       "one Q tap -> no equip and no holster", pw_st());
    PW_STEP(70);
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    ck(stub_wheel_requests == r0 + 1 && stub_req_index == 12
       && stub_req_item == 40 && stub_req_left == 0 && stub_wheel_toggles == t0,
       "two Q taps -> previous item KEY A, no holster", pw_st());
    pw_apply(); PW_STEP(16);
    PW_STEP(350);
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    ck(stub_wheel_requests == r0 + 2 && stub_req_item == 41,
       "the next double tap returns to KEY B", pw_st());
    PW_IDLE();
    r0 = stub_wheel_requests;
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    PW_STEP(350);
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    ck(stub_wheel_requests == r0, "Q taps over 300 ms apart -> no switch", pw_st());
    PW_IDLE();

    /* ---- r172: LT / RT and the LEFT / RIGHT mouse buttons step the ring ----
     * pw_items: EQUIPMENT lists KEY A, KEY B, KEY C (entries 2, 3, 4, request
     * indices 12, 13, 14). Each pulled / pressed control below is let go of
     * again explicitly - for the mouse with its up EVENT, which is what ends
     * the ring's mask in production. */
#define PW_LT(v)   (stub_pada[SDL_CONTROLLER_AXIS_TRIGGERLEFT]  = (Sint16) (v))
#define PW_RT(v)   (stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = (Sint16) (v))
#define PW_FIRE    ((act_held & (1u << ACT_FIRE)) != 0)
#define PW_AIM     ((act_held & (1u << ACT_AIM)) != 0)
#define PW_MDOWN(b) do { stub_buttons |= SDL_BUTTON(b); sl_input_live_click((b), 1); } while (0)
#define PW_MUP(b)   do { stub_buttons &= ~SDL_BUTTON(b); sl_input_live_release(b); } while (0)
#define PW_EQ_PT() do { stub_dx = PHYS_DX(45); stub_dy = PHYS_DY(45); PW_STEP(16); stub_dx = stub_dy = 0; } while (0)
#define PW_Q_OPEN() do { stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(10); PW_STEP(250); } while (0)
    {
        sl_wheel_view a, b;
        int pulses, same;

        printf("\n== WEAPON WHEEL STEP CONTROLS (r172): the triggers, controller ring ==\n");
        sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT); PW_LT(0); PW_RT(0); PW_IDLE();
        ck(pw_src_is(SL_ACT_FIRE, 0, "pad:RT") && pw_src_is(SL_ACT_AIM, 0, "pad:LT"),
           "DEFAULT wheel form: FIRE is RT, AIM is LT", "");
        ck(held_after_trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT) == (1u << ACT_FIRE)
           && held_after_trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT) == (1u << ACT_AIM),
           "outside the ring: RT fires and LT aims, as before", "");
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT && pw_eq_entry() == 2,
           "LB ring pointed at EQUIPMENT: KEY A", pw_st());
        PW_RT(20000); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 3 && act_on == 0 && act_pulse[ACT_FIRE] == 0 && out_b == 0,
           "RT pulled -> NEXT item (KEY B); no FIRE, no N64 button, ring still open", pw_st());
        PW_STEP(16); PW_STEP(16);
        ck(pw_eq_entry() == 3, "RT held -> no repeat", pw_st());
        PW_RT(6000); PW_STEP(16); PW_RT(20000); PW_STEP(16);
        ck(pw_eq_entry() == 3, "RT eased to 6000 (above the 4000 release) and pulled again -> no second step", pw_st());
        PW_RT(0); PW_STEP(16); PW_RT(20000); PW_STEP(16);
        ck(pw_eq_entry() == 4, "RT let go, pulled again -> one more step (KEY C)", pw_st());
        PW_RT(0); PW_STEP(16); PW_RT(20000); PW_STEP(16); PW_RT(0); PW_STEP(16);
        ck(pw_eq_entry() == 2, "RT again -> wraps to KEY A (a cycle)", pw_st());
        PW_LT(20000); PW_STEP(16);
        ck(pw_eq_entry() == 4 && act_on == 0 && act_pulse[ACT_AIM] == 0,
           "LT pulled -> PREVIOUS item (wraps to KEY C); no AIM", pw_st());
        PW_LT(0); PW_STEP(16); PW_LT(7000); PW_STEP(16);
        ck(pw_eq_entry() == 4, "LT to 7000 (short of the 8000 step depth) -> no step", pw_st());
        PW_LT(20000); PW_STEP(16);
        ck(pw_eq_entry() == 3, "... deeper past 8000 -> one step back (KEY B)", pw_st());
        /* Closed while the trigger that stepped is still pulled. */
        r0 = stub_wheel_requests; t0 = stub_wheel_toggles; pulses = 0;
        PW_LB(0); PW_STEP(16);
        pulses += act_pulse[ACT_AIM];
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 13 && stub_wheel_toggles == t0
           && act_on == 1 && !PW_AIM,
           "LB released with LT still pulled -> KEY B equipped, and LT does NOT aim", pw_st());
        PW_STEP(16); PW_STEP(16);
        pulses += act_pulse[ACT_AIM];
        ck(!PW_AIM && pulses == 0, "... LT still pulled two polls later -> still no AIM, and no AIM edge at any point", pw_st());
        PW_LT(6000); PW_STEP(16);
        ck(!PW_AIM && act_pulse[ACT_AIM] == 0, "... eased to 6000 -> still nothing", pw_st());
        PW_LT(0); PW_STEP(16); PW_LT(20000); PW_STEP(16);
        ck(PW_AIM && act_pulse[ACT_AIM] == 1, "LT let go and pulled again outside the ring -> AIM, as a fresh press", pw_st());
        PW_LT(0); PW_RS(0, 0); PW_STEP(16);
        /* The same for the fire trigger, closed in the poll it is pulled. */
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        r0 = stub_wheel_requests;
        PW_RT(20000); PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 13 && !PW_FIRE && act_pulse[ACT_FIRE] == 0,
           "RT pulled in the SAME poll LB is released -> stepped first, KEY B equipped, no FIRE", pw_st());
        PW_STEP(16);
        ck(!PW_FIRE && act_pulse[ACT_FIRE] == 0, "... RT still pulled -> no FIRE", pw_st());
        PW_RT(0); PW_STEP(16); PW_RT(20000); PW_STEP(16);
        ck(PW_FIRE && act_pulse[ACT_FIRE] == 1, "... let go and pulled again -> FIRE", pw_st());
        PW_RT(0); PW_IDLE();

        printf("\n== WEAPON WHEEL STEP CONTROLS (r172): triggers held at the open, the hub, an empty slot ==\n");
        PW_RT(20000); PW_STEP(16);
        ck(PW_FIRE, "RT pulled before the ring -> firing (sanity)", pw_st());
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16); PW_STEP(16); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 2 && act_on == 0, "ring opened with RT already pulled -> no step (KEY A)", pw_st());
        PW_RT(0); PW_STEP(16); PW_RT(20000); PW_STEP(16);
        ck(pw_eq_entry() == 3, "... let go and pulled again inside the ring -> that NEW pull steps", pw_st());
        PW_RT(0); PW_STEP(16);
        PW_LT(20000); PW_STEP(16);           /* back to KEY A */
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && !PW_AIM, "LB released with that LT still pulled -> no AIM", pw_st());
        PW_LT(0); PW_IDLE();
        /* A trigger that was the player's before the ring is not the ring's. */
        PW_LT(20000); PW_STEP(16);
        PW_OPEN(); PW_STEP(16);
        PW_LB(0); PW_STEP(16); PW_STEP(16);
        ck(!PW_ON() && PW_AIM, "LT held from before the ring, ring closed in the hub -> aiming again (not the ring's pull)", pw_st());
        PW_LT(0); PW_IDLE();
        PW_OPEN();
        (void) sl_input_weapon_wheel_get(&a);
        PW_RT(20000); PW_STEP(16); PW_RT(0); PW_STEP(16);
        PW_LT(20000); PW_STEP(16); PW_LT(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&b);
        same = memcmp(a.slot_pos, b.slot_pos, sizeof a.slot_pos) == 0
            && memcmp(a.slot_entry, b.slot_entry, sizeof a.slot_entry) == 0;
        ck(PW_ON() && b.selected_slot == -1 && same && act_on == 0, "RT and LT in the HUB -> nothing changes", pw_st());
        PW_RS(-32767, 0); PW_STEP(16);       /* LONGARM's AKIMBO: no gun at all */
        (void) sl_input_weapon_wheel_get(&a);
        PW_RT(20000); PW_STEP(16); PW_RT(0); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&b);
        same = memcmp(a.slot_pos, b.slot_pos, sizeof a.slot_pos) == 0
            && memcmp(a.slot_entry, b.slot_entry, sizeof a.slot_entry) == 0;
        ck(PW_ON() && b.selected_slot == SL_WHEEL_SLOT_LONGARM_L && b.slot_entry[SL_WHEEL_SLOT_LONGARM_L] == -1 && same,
           "RT on an EMPTY slot -> nothing changes", pw_st());
        r0 = stub_wheel_requests;
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0, "... released there -> nothing equipped", pw_st());
        PW_IDLE();

        printf("\n== WEAPON WHEEL STEP CONTROLS (r172): SOUTHPAW, where LT fires ==\n");
        sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW); PW_IDLE();
        ck(pw_src_is(SL_ACT_FIRE, 0, "pad:LT") && pw_src_is(SL_ACT_AIM, 0, "pad:RT")
           && pw_src_is(SL_ACT_WEAPON_WHEEL, 0, "pad:LB"),
           "SOUTHPAW wheel form: FIRE LT, AIM RT, LB opens the ring", "");
        ck(held_after_trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT) == (1u << ACT_FIRE),
           "outside the ring: LT fires", "");
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        PW_LT(20000); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 4 && act_pulse[ACT_FIRE] == 0, "LT -> PREVIOUS item (KEY C), no FIRE", pw_st());
        PW_LT(0); PW_STEP(16); PW_RT(20000); PW_STEP(16);
        ck(pw_eq_entry() == 2 && act_pulse[ACT_AIM] == 0, "RT -> NEXT item (KEY A), no AIM", pw_st());
        PW_RT(0); PW_STEP(16); PW_LT(20000); PW_STEP(16);
        r0 = stub_wheel_requests; pulses = 0;
        PW_LB(0); PW_STEP(16); pulses += act_pulse[ACT_FIRE];
        PW_STEP(16); pulses += act_pulse[ACT_FIRE];
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 14 && !PW_FIRE && pulses == 0,
           "LB released with LT (FIRE) still pulled -> KEY C equipped, no shot, no FIRE edge", pw_st());
        PW_LT(0); PW_STEP(16); PW_LT(20000); PW_STEP(16);
        ck(PW_FIRE && act_pulse[ACT_FIRE] == 1, "... let go and pulled again -> fires", pw_st());
        PW_LT(0); PW_IDLE();
        sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT); PW_IDLE();

        printf("\n== WEAPON WHEEL STEP CONTROLS (r172): the triggers under TOGGLE, and a trigger as the opener ==\n");
        sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_TOGGLE); PW_IDLE();
        PW_LB(1); PW_STEP(16); PW_LB(0); PW_STEP(16);
        PW_RS(23170, 23170); PW_STEP(16);
        PW_RT(20000); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 3, "TOGGLE: RT steps to KEY B, the ring stays open", pw_st());
        r0 = stub_wheel_requests;
        PW_LB(1); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 13 && !PW_FIRE,
           "TOGGLE: LB pressed again -> KEY B equipped and shut; the RT still pulled does not fire", pw_st());
        PW_LB(0); PW_RT(0); PW_STEP(16);
        PW_RT(20000); PW_STEP(16);
        ck(!PW_ON() && PW_FIRE, "... RT pulled afresh after the close -> fires", pw_st());
        PW_RT(0); PW_IDLE();
        {
            sl_bind_source rt;
            sl_bindings_source_parse("pad:RT", &rt);
            sl_bindings_set(SL_ACT_WEAPON_WHEEL, 1, 1, &rt, &from); PW_STEP(16);
            ck(pw_src_is(SL_ACT_WEAPON_WHEEL, 1, "pad:RT"), "RT bound to WEAPON WHEEL in the editor (TOGGLE)", "");
            PW_RT(20000); PW_STEP(16); PW_RT(0); PW_STEP(16);
            PW_RS(23170, 23170); PW_STEP(16);
            ck(PW_ON() && pw_eq_entry() == 2, "RT the opener: a pull opens the ring, stepping nothing (KEY A)", pw_st());
            r0 = stub_wheel_requests;
            PW_RT(20000); PW_STEP(16);
            ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 12,
               "... the closing pull equips KEY A - it is the opener, not a forward step", pw_st());
            PW_RT(0); PW_STEP(16);
            sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_HOLD);
            sl_bindings_reset_defaults(); PW_IDLE();
            ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT && pw_src_is(SL_ACT_WEAPON_WHEEL, 1, "none"),
               "defaults restored, HOLD", "");
        }

        printf("\n== WEAPON WHEEL STEP CONTROLS (r172): LEFT / RIGHT click, keyboard / mouse ring ==\n");
        /* The capture is still held from the section above. */
        ck(stub_relmode == 1, "the pointer is captured (keyboard / mouse ring)", "");
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16);
        ck(PW_AIM, "outside the ring: right mouse aims, as before", pw_st());
        PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16);
        PW_MDOWN(SDL_BUTTON_LEFT); PW_STEP(16);
        ck(PW_FIRE, "outside the ring: left mouse fires, as before", pw_st());
        PW_MUP(SDL_BUTTON_LEFT); PW_STEP(16);
        PW_Q_OPEN(); PW_EQ_PT();
        ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT && pw_eq_entry() == 2, "Q ring pointed at EQUIPMENT: KEY A", pw_st());
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 3 && act_on == 0 && out_b == 0, "RIGHT click -> NEXT item (KEY B), no AIM, no N64 button", pw_st());
        PW_STEP(16); PW_STEP(16);
        ck(pw_eq_entry() == 3, "RIGHT held -> no repeat", pw_st());
        PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16);
        PW_MDOWN(SDL_BUTTON_LEFT); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 2 && act_on == 0, "LEFT click -> PREVIOUS item (KEY A), ring stays open, no FIRE", pw_st());
        PW_MUP(SDL_BUTTON_LEFT); PW_STEP(16);
        PW_MDOWN(SDL_BUTTON_LEFT); PW_MUP(SDL_BUTTON_LEFT);
        stub_buttons |= SDL_BUTTON(SDL_BUTTON_LEFT); sl_input_live_click(SDL_BUTTON_LEFT, 2); PW_MUP(SDL_BUTTON_LEFT);
        PW_STEP(16);
        ck(pw_eq_entry() == 3, "a quick double LEFT click -> two steps back (KEY C, then KEY B)", pw_st());
        /* The other step controls are kept. */
        sl_input_live_wheel(-1); PW_STEP(16);
        ck(pw_eq_entry() == 2, "mouse wheel down -> previous (KEY A), unchanged", pw_st());
        stub_keys[SDL_SCANCODE_RIGHT] = 1; PW_STEP(16); stub_keys[SDL_SCANCODE_RIGHT] = 0; PW_STEP(16);
        ck(pw_eq_entry() == 3, "Right arrow -> next (KEY B), unchanged", pw_st());
        stub_keys[SDL_SCANCODE_A] = 1; PW_STEP(16); stub_keys[SDL_SCANCODE_A] = 0; PW_STEP(16);
        ck(pw_eq_entry() == 2 && ch_strafe == 0, "A -> previous (KEY A), no strafe, unchanged", pw_st());
        /* Closed while the click that stepped is still held. */
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16);
        r0 = stub_wheel_requests; pulses = 0;
        stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16); pulses += act_pulse[ACT_AIM];
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 13 && act_on == 1 && !PW_AIM,
           "Q released with RIGHT still held -> KEY B equipped, and RIGHT does NOT aim", pw_st());
        PW_STEP(16); PW_STEP(16); pulses += act_pulse[ACT_AIM];
        ck(!PW_AIM && pulses == 0, "... still held two polls later -> no AIM, and no AIM edge at any point", pw_st());
        PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16); PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16);
        ck(PW_AIM && act_pulse[ACT_AIM] == 1, "... released and pressed outside the ring -> AIM, as a fresh press", pw_st());
        PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16);
        PW_Q_OPEN(); PW_EQ_PT();
        PW_MDOWN(SDL_BUTTON_LEFT); PW_STEP(16);
        r0 = stub_wheel_requests; pulses = 0;
        stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16); pulses += act_pulse[ACT_FIRE];
        PW_STEP(16); pulses += act_pulse[ACT_FIRE];
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 14 && !PW_FIRE && pulses == 0,
           "LEFT click (KEY C), Q released with LEFT still held -> KEY C equipped, no shot, no FIRE edge", pw_st());
        PW_MUP(SDL_BUTTON_LEFT); PW_STEP(16); PW_MDOWN(SDL_BUTTON_LEFT); PW_STEP(16);
        ck(PW_FIRE, "... released and pressed outside the ring -> fires", pw_st());
        PW_MUP(SDL_BUTTON_LEFT); PW_IDLE();

        printf("\n== WEAPON WHEEL STEP CONTROLS (r172): clicks held at the open, the hub, an empty slot ==\n");
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16);
        PW_Q_OPEN(); PW_EQ_PT(); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 2, "RIGHT already held at the open -> no step (KEY A)", pw_st());
        r0 = stub_wheel_requests;
        stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && PW_AIM,
           "... Q released -> KEY A equipped, and that RIGHT (the player's before the ring) aims again", pw_st());
        PW_MUP(SDL_BUTTON_RIGHT); PW_IDLE();
        PW_Q_OPEN();
        (void) sl_input_weapon_wheel_get(&a);
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16); PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16);
        PW_MDOWN(SDL_BUTTON_LEFT); PW_STEP(16); PW_MUP(SDL_BUTTON_LEFT); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&b);
        same = memcmp(a.slot_pos, b.slot_pos, sizeof a.slot_pos) == 0
            && memcmp(a.slot_entry, b.slot_entry, sizeof a.slot_entry) == 0;
        ck(PW_ON() && b.selected_slot == -1 && same, "RIGHT and LEFT click in the HUB -> nothing changes", pw_st());
        stub_dx = PHYS_DX(-45); stub_dy = PHYS_DY(0); PW_STEP(16); stub_dx = stub_dy = 0;
        (void) sl_input_weapon_wheel_get(&a);
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16); PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16);
        (void) sl_input_weapon_wheel_get(&b);
        same = memcmp(a.slot_pos, b.slot_pos, sizeof a.slot_pos) == 0
            && memcmp(a.slot_entry, b.slot_entry, sizeof a.slot_entry) == 0;
        ck(PW_ON() && b.selected_slot == SL_WHEEL_SLOT_LONGARM_L && b.slot_entry[SL_WHEEL_SLOT_LONGARM_L] == -1 && same,
           "RIGHT click on an EMPTY slot -> nothing changes", pw_st());
        r0 = stub_wheel_requests;
        stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0, "... Q released there -> nothing equipped", pw_st());
        PW_IDLE();

        printf("\n== WEAPON WHEEL STEP CONTROLS (r172): TOGGLE - a left click steps, it no longer closes ==\n");
        sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_TOGGLE); PW_IDLE();
        stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(16); stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
        PW_EQ_PT();
        ck(PW_ON() && pw_eq_entry() == 2, "TOGGLE: Q pressed once -> open, pointed at EQUIPMENT", pw_st());
        r0 = stub_wheel_requests;
        PW_MDOWN(SDL_BUTTON_LEFT); PW_STEP(16); PW_MUP(SDL_BUTTON_LEFT); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 4 && stub_wheel_requests == r0,
           "TOGGLE: LEFT click -> PREVIOUS item (KEY C); the ring STAYS OPEN and nothing is equipped", pw_st());
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16); PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 2 && stub_wheel_requests == r0, "TOGGLE: RIGHT click -> NEXT item (KEY A), still open", pw_st());
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16);
        stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 13 && !PW_AIM,
           "TOGGLE: RIGHT (KEY B) held, Q pressed again -> KEY B equipped and shut; RIGHT does not aim", pw_st());
        stub_keys[SDL_SCANCODE_Q] = 0; PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16);
        ck(!PW_ON(), "TOGGLE: releasing does not reopen", pw_st());
        stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(16); stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
        PW_EQ_PT();
        r0 = stub_wheel_requests;
        PW_MDOWN(SDL_BUTTON_LEFT); PW_STEP(16);
        sl_input_live_escape(); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 && !PW_FIRE,
           "TOGGLE: LEFT click then Escape -> cancelled, nothing equipped, and the held LEFT does not fire", pw_st());
        PW_MUP(SDL_BUTTON_LEFT); PW_STEP(16);
        sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_HOLD); PW_IDLE();

        printf("\n== WEAPON WHEEL STEP CONTROLS (r172): only the device that owns the ring steps it ==\n");
        /* A Q ring and the pad's triggers. */
        PW_Q_OPEN(); PW_EQ_PT();
        PW_RT(20000); PW_STEP(16); PW_RT(0); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 2 && act_on == 0,
           "Q ring: the pad's RT steps nothing (the gesture is the keyboard's)", pw_st());
        PW_LT(20000); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 2 && act_on == 0,
           "Q ring: ... nor its LT", pw_st());
        r0 = stub_wheel_requests;
        stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 12 && !PW_AIM,
           "... Q released with LT still pulled -> KEY A equipped; the pull made in the ring does not aim", pw_st());
        PW_LT(0); PW_STEP(16); PW_LT(20000); PW_STEP(16);
        ck(PW_AIM, "... LT let go and pulled again -> aims", pw_st());
        PW_LT(0); PW_IDLE();
        /* An LB ring and the mouse buttons. */
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        PW_MDOWN(SDL_BUTTON_RIGHT); PW_STEP(16); PW_MUP(SDL_BUTTON_RIGHT); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 2 && act_on == 0,
           "LB ring: a RIGHT click steps nothing (the gesture is the controller's)", pw_st());
        PW_MDOWN(SDL_BUTTON_LEFT); PW_STEP(16);
        ck(PW_ON() && pw_eq_entry() == 2 && act_on == 0,
           "LB ring: ... nor a LEFT click", pw_st());
        r0 = stub_wheel_requests;
        PW_LB(0); PW_STEP(16); PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 + 1 && stub_req_index == 12 && !PW_FIRE,
           "... LB released with LEFT still held -> KEY A equipped; the click made in the ring does not fire", pw_st());
        PW_MUP(SDL_BUTTON_LEFT); PW_STEP(16);
        /* A second pad's trigger: touching it hands the game to pad 2, which
         * cancels pad 1's ring exactly as before, and it steps nothing. */
        stub_pad2_present = 1; memset(stub_pad2b, 0, sizeof stub_pad2b); memset(stub_pad2a, 0, sizeof stub_pad2a);
        sl_input_live_device_change(); PW_STEP(16);
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
        stub_pad2a[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 20000; PW_STEP(16);
        ck(pw_eq_entry() == 2 || !PW_ON(), "pad 2's RT during pad 1's ring -> no step on pad 1's ring", pw_st());
        PW_STEP(16);
        ck(!PW_ON() && stub_wheel_requests == r0 && stub_wheel_toggles == t0,
           "... and pad 1's ring is cancelled, nothing equipped", pw_st());
        stub_pad2a[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 0; PW_LB(0); PW_RS(0, 0); PW_STEP(16);
        stub_pad2_present = 0; sl_input_live_device_change(); PW_STEP(16);
        stub_padb[SDL_CONTROLLER_BUTTON_A] = 1; PW_STEP(16); stub_padb[SDL_CONTROLLER_BUTTON_A] = 0;
        PW_IDLE();
        /* The triggers' mask ends with the pad that owned it. */
        PW_OPEN(); PW_RS(23170, 23170); PW_STEP(16);
        PW_RT(20000); PW_STEP(16);
        PW_LB(0); PW_STEP(16);
        ck(!PW_ON() && !PW_FIRE, "ring closed with its RT pull still held -> no FIRE", pw_st());
        stub_pad_present = 0; sl_input_live_device_change(); PW_STEP(16);
        PW_RT(0);
        stub_pad_present = 1; sl_input_live_device_change(); PW_STEP(16);
        stub_padb[SDL_CONTROLLER_BUTTON_A] = 1; PW_STEP(16); stub_padb[SDL_CONTROLLER_BUTTON_A] = 0; PW_STEP(16);
        PW_RT(20000); PW_STEP(16);
        ck(PW_FIRE, "... unplugged and back, RT pulled -> fires (the mask went with the pad)", pw_st());
        PW_RT(0); PW_IDLE();
    }

    printf("\n== Q DOUBLE TAP: TOGGLE mode closes on the previous item ==\n");
    sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_TOGGLE);
    PW_IDLE();
    stub_items.current = 2; PW_STEP(16);  /* KEY A */
    stub_items.current = 3; PW_STEP(16);  /* KEY B */
    r0 = stub_wheel_requests; t0 = stub_wheel_toggles;
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(16);
    ck(PW_ON() && stub_wheel_requests == r0,
       "TOGGLE: first Q opens the ring without equipping", pw_st());
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1
       && stub_req_item == 40 && stub_wheel_toggles == t0,
       "TOGGLE: second Q at the hub switches to previous KEY A", pw_st());
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
    r0 = stub_wheel_requests;
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(16);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
    stub_dx = PHYS_DX(45); stub_dy = PHYS_DY(45); PW_STEP(16);
    stub_dx = stub_dy = 0;
    ck(PW_ON() && pw_sel() == SL_WHEEL_SLOT_EQUIPMENT,
       "TOGGLE: Q opens and mouse highlights EQUIPMENT", pw_st());
    k = pw_eq_entry();
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(16);
    ck(!PW_ON() && stub_wheel_requests == r0 + 1
       && k >= 0 && stub_req_index == stub_items.items[k].index
       && stub_req_item == stub_items.items[k].item,
       "TOGGLE: second quick Q over a slot selects that slot", pw_st());
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(16);
    sl_settings_set(SL_SET_WEAPON_WHEEL_MODE, SL_ACTION_MODE_HOLD);
    PW_IDLE();

    pw_guns();
    stub_items.current = 1; stub_items.current_left = 5; PW_STEP(16); /* PP7 pair */
    stub_items.current = 3; stub_items.current_left = 0; PW_STEP(16); /* KF7 */
    r0 = stub_wheel_requests;
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    ck(stub_wheel_requests == r0 + 1 && stub_req_item == 5 && stub_req_left == 5,
       "double Q restores the previous PP7 pair", pw_st());
    pw_items(); stub_items.current = 3; PW_STEP(350); /* previous gun absent */
    r0 = stub_wheel_requests;
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 1; PW_STEP(30);
    stub_keys[SDL_SCANCODE_Q] = 0; PW_STEP(30);
    ck(stub_wheel_requests == r0,
       "previous item missing from inventory -> double Q equips nothing", pw_st());
    PW_IDLE();
#undef PW_LT
#undef PW_RT
#undef PW_FIRE
#undef PW_AIM
#undef PW_MDOWN
#undef PW_MUP
#undef PW_EQ_PT
#undef PW_Q_OPEN

    stub_items_on = 0;
    sl_settings_set(SL_SET_WEAPON_WHEEL, 0);
    sl_input_live_shutdown();
    remove(path);
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
#undef PW_LB
#undef PW_DL
#undef PW_DR
#undef PW_DU
#undef PW_R3
#undef PW_RS
#undef PW_STEP
#undef PW_ON
#undef PW_WHEEL_BIT
#undef PW_OPEN
#undef PW_IDLE
}

int main(void)
{
    int i, steps_up, steps_down, saw_centre;
    const char *one_case = getenv("INPUTTEST_CASE");

    if (one_case != NULL && strcmp(one_case, "mouse-invert-store") == 0)
        return case_mouse_invert(1);
    if (one_case != NULL && strcmp(one_case, "mouse-invert-nostore") == 0)
        return case_mouse_invert(0);
    if (one_case != NULL && strcmp(one_case, "mouse-sens") == 0)
        return case_mouse_sens();
    if (one_case != NULL && strcmp(one_case, "modern-pad") == 0)
        return case_modern_pad();
    if (one_case != NULL && strcmp(one_case, "pad-tune") == 0)
        return case_pad_tune(0);
    if (one_case != NULL && strcmp(one_case, "pad-tune-invert") == 0)
        return case_pad_tune(1);
    if (one_case != NULL && strcmp(one_case, "hold-toggle") == 0)
        return case_hold_toggle();
    if (one_case != NULL && strcmp(one_case, "pad-wheel") == 0)
        return case_pad_wheel();
    if (one_case != NULL && strcmp(one_case, "sprint-transition") == 0)
        return case_sprint_transition();
    if (one_case != NULL && strcmp(one_case, "aim-controls") == 0)
        return case_aim_controls();
    /* An INPUTTEST_CASE this build does not know is a RUNNER ERROR, not a
     * pass: a renamed case would otherwise run the main suite under the
     * runner's name and report 0. */
    if (one_case != NULL && one_case[0] != '\0') {
        fprintf(stderr, "inputtest: unknown INPUTTEST_CASE '%s'\n", one_case);
        return 2;
    }

    /* set_grab only calls SDL_SetWindowMouseGrab when it has a window, exactly as
     * the SDL backend hands one over at init. A dummy non-NULL pointer is
     * enough: the stub above never dereferences it. */
    sl_input_live_set_window((void *) &checks);
    stub_win = (SDL_Window *) &checks;

    /* The pointer has to be captured before read_mouse will look at motion at
     * all - that is click-to-capture, and it is the production behaviour. */
    sl_input_live_focus(1);
    sl_input_live_click(SDL_BUTTON_LEFT, 1);
    stub_menu = 0; stub_aim = 0; stub_style = 0;
    poll();

    printf("\n== capture ==\n");
    ck(stub_relmode == 1 && stub_wingrab == 1 && stub_cursor == 0,
       "click in a focused window captures", st());
    sl_input_live_focus(0); poll();
    ck(stub_relmode == 0 && stub_cursor == 1, "focus loss releases and disarms", st());
    sl_input_live_focus(1); poll();
    ck(stub_relmode == 0, "focus regained alone does NOT re-capture", st());
    sl_input_live_click(SDL_BUTTON_LEFT, 1); poll();
    ck(stub_relmode == 1, "a second click re-captures", st());
    /* #40 (requirement, 2026-09-17): the WATCH keeps gameplay's capture - relative
     * mode, hidden cursor - and the deltas drive the drawn crosshair there.
     * Before #40 this asserted the release; the front end (menu 2) is the
     * screen class that releases relative mode, tested below. */
    stub_menu = 1; poll();
    ck(stub_relmode == 1 && stub_cursor == 0, "the watch KEEPS the capture (#40)", st());
    stub_menu = 0; poll();
    ck(stub_relmode == 1 && stub_cursor == 0,
       "leaving the watch stays captured, no click", st());

    /* THE ESCAPE BUG, as a regression test.
     *
     * SDL drops its own mouse grab when the window loses input focus - measured
     * on this machine, SDL_GetWindowGrab going 1 -> 0 with no call from us. The
     * old set_grab cached its intent in g_grabbed and early-returned when the
     * intent had not changed, so once SDL had dropped the grab it was never
     * re-asserted and the pointer was free while everything still reported
     * captured. Simulate exactly that: clear the stub's grab behind the input
     * layer's back, and require the next poll to notice and put it back. */
    printf("\n== the grab is re-asserted, not assumed ==\n");
    stub_menu = 0;
    sl_input_live_click(SDL_BUTTON_LEFT, 1); poll();
    ck(stub_wingrab == 1, "captured before the simulated drop", st());
    stub_wingrab = 0;                  /* SDL drops it on its own */
    poll();
    ck(stub_wingrab == 1, "a grab SDL dropped is re-asserted next poll", st());
    stub_relmode = 0;                  /* and the same for relative mode */
    poll();
    ck(stub_relmode == 1, "relative mode is re-asserted too", st());

    /* THE CONFINEMENT RECTANGLE's lifecycle. The rect itself cannot be tested
     * for physical effect here - only its arming, its shape, and crucially
     * that it is REMOVED on release, which is the failure that would trap the
     * player's desktop pointer. */
    printf("\n== mouse confinement rect ==\n");
    stub_menu = 0;
    sl_input_live_click(SDL_BUTTON_LEFT, 1); poll();
    ck(stub_rect_set && stub_rect.x == 0 && stub_rect.y == 0
       && stub_rect.w == 960 && stub_rect.h == 720,
       "capture arms a full-client-rect barrier, window-relative", st());
    stub_menu = 1; poll();
    ck(stub_rect_set, "the watch keeps the barrier (#40: still captured)", st());
    stub_menu = 0; poll();
    ck(stub_rect_set, "leaving the watch keeps it", st());
    sl_input_live_focus(0); poll();
    ck(!stub_rect_set && stub_relmode == 0,
       "focus loss removes the barrier and never traps the pointer", st());
    sl_input_live_focus(1); sl_input_live_click(SDL_BUTTON_LEFT, 1); poll();
    ck(stub_rect_set, "a click after focus loss re-arms it", st());
    sl_input_live_shutdown();
    ck(!stub_rect_set, "shutdown removes the barrier", st());
    /* back to a captured state for the tests that follow */
    sl_input_live_set_window((void *) &checks);
    sl_input_live_focus(1); sl_input_live_click(SDL_BUTTON_LEFT, 1); poll();

    printf("\n== buttons ==\n");
    /* E and R left the button map on 2026-09-17 (#38): they are ACTIONS now,
     * asserted in their own section below, and produce no N64 button. */
    press(SDL_SCANCODE_E, 0, 0);
    ck(out_b == 0, "E -> no N64 button (it is the INTERACT action)", st());
    press(SDL_SCANCODE_R, 0, 0);
    ck(out_b == 0, "R -> no N64 button (it is the RELOAD action)", st());
    press(SDL_SCANCODE_SPACE, 0, 0);
    ck(out_b == 0 && (act_held & (1u << ACT_CROUCH)),
       "Space in play -> CROUCH, not N64 B", st());
    press(SDL_SCANCODE_SPACE, 1, 0);
    ck((out_b & SL_BTN_B) != 0 && act_on == 0,
       "Space in menu -> N64 B (back), no published CROUCH", st());
    press(SDL_SCANCODE_RETURN, 0, 0);
    ck(out_b == SL_BTN_A, "Enter in play -> A, never START", st());
    ck((out_b & SL_BTN_START) == 0, "Enter does NOT open the watch", st());
    press(SDL_SCANCODE_RETURN, 1, 0);
    ck(out_b == SL_BTN_A, "Enter in a menu -> A (confirm)", st());
    press(SDL_SCANCODE_F, 0, 0);
    ck(out_b == SL_BTN_Z, "F -> N64 Z (fire)", st());
    /* Q IS THE WEAPON WHEEL'S, NOT AIM'S (B-132; sl_bindings.c:470-472: AIM is
     * right mouse with its second keyboard slot empty, WEAPON_WHEEL is middle
     * mouse and Q). Historical: until the wheel, Q was AIM's second key and
     * sent N64 R. With the WEAPON WHEEL setting off (the default) Q does
     * nothing at all; with it on, one press shorter than SL_WHEEL_HOLD_MS (200)
     * does nothing, and a second short Q press can request the previous item
     * when a live inventory snapshot offers one. A longer hold is not a tap.
     * The ring itself cannot open here: the stub snapshot has no items, which
     * is the production state before the game publishes any. */
    printf("\n== Q and middle mouse: the WEAPON WHEEL's sources ==\n");
    {
        int t0 = stub_wheel_toggles, r0 = stub_wheel_requests;
        reset(); stub_menu = 0; stub_aim = 0; stub_ticks = 1000;
        stub_keys[SDL_SCANCODE_Q] = 1; poll();
        ck(out_b == 0, "Q, WEAPON WHEEL off -> no N64 button (no longer AIM's R)", st());
        stub_ticks = 1100; stub_keys[SDL_SCANCODE_Q] = 0; poll();
        ck(stub_wheel_toggles == t0 && stub_wheel_requests == r0,
           "Q tap, WEAPON WHEEL off -> no wheel request", "");

        sl_settings_set(SL_SET_WEAPON_WHEEL, 1);
        reset(); stub_ticks = 2000;
        stub_keys[SDL_SCANCODE_Q] = 1; poll();
        ck(out_b == 0, "Q down, WEAPON WHEEL on -> no N64 button", st());
        stub_ticks = 2100; stub_keys[SDL_SCANCODE_Q] = 0; poll();
        ck(stub_wheel_toggles == t0 && stub_wheel_requests == r0,
           "Q tap (100 ms), WEAPON WHEEL on -> no action", "");

        reset(); stub_ticks = 3000;
        stub_keys[SDL_SCANCODE_Q] = 1; poll();
        stub_ticks = 3400; poll();
        stub_keys[SDL_SCANCODE_Q] = 0; poll();
        ck(stub_wheel_toggles == t0 && stub_wheel_requests == r0,
           "Q held 400 ms -> not a tap, and no equip with an empty ring", "");

        reset(); stub_ticks = 4000;
        stub_buttons = SDL_BUTTON(SDL_BUTTON_MIDDLE); poll();
        stub_ticks = 4050; stub_buttons = 0; poll();
        ck(stub_wheel_toggles == t0 && stub_wheel_requests == r0,
           "middle mouse tap (50 ms), WEAPON WHEEL on -> no action", "");

        sl_settings_set(SL_SET_WEAPON_WHEEL, 0);
        reset(); stub_ticks = 0; poll();
    }

    printf("\n== start: Tab and Escape only ==\n");
    reset(); stub_menu = 0;
    sl_input_live_start(); poll();
    ck((out_b & SL_BTN_START) != 0, "Tab -> N64 START", st());
    for (i = 0; i < 6; i++) poll();
    ck((out_b & SL_BTN_START) == 0, "Tab is one edge, not a hold", st());
    reset(); stub_menu = 0;
    sl_input_live_escape(); poll();
    ck((out_b & SL_BTN_START) != 0, "Escape in play -> START (opens the watch)", st());
    for (i = 0; i < 6; i++) poll();
    reset(); stub_menu = 2;            /* SL_MENU_FRONT */
    sl_input_live_escape(); poll();
    ck((out_b & SL_BTN_B) != 0 && (out_b & SL_BTN_START) == 0,
       "Escape in the front end -> B (back)", st());
    for (i = 0; i < 6; i++) poll();
    stub_menu = 0;

    printf("\n== actions: gameplay semantics, not buttons (#38) ==\n");
    /* Levels and edges. A key held across polls is ONE press; the level stays. */
    act_clear(); reset(); stub_menu = 0; stub_scoped = 0; poll();
    act_clear();
    press(SDL_SCANCODE_E, 0, 0);
    ck(act_on == 1 && (act_held & (1u << ACT_INTERACT)) && act_pulse[ACT_INTERACT] == 1
       && out_b == 0, "E -> INTERACT held + one edge, no button", st());
    poll();                                /* still held */
    ck((act_held & (1u << ACT_INTERACT)) && act_pulse[ACT_INTERACT] == 1,
       "E held across polls -> still held, still ONE edge", st());
    act_clear();
    press(SDL_SCANCODE_R, 0, 0);
    ck((act_held & (1u << ACT_RELOAD)) && act_pulse[ACT_RELOAD] == 1
       && act_pulse[ACT_INTERACT] == 0, "R -> RELOAD, and E's release is not an edge", st());
    act_clear();
    press(SDL_SCANCODE_LCTRL, 0, 0);
    ck((act_held & (1u << ACT_CROUCH)) && act_pulse[ACT_CROUCH] == 1 && out_b == 0,
       "Left Ctrl -> CROUCH held, no button", st());
    act_clear();
    {
        const int keys[10] = { SDL_SCANCODE_1, SDL_SCANCODE_2,
            SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5,
            SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3,
            SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5 };
        int k;
        for (k = 0; k < 10; k++) {
            int before = stub_class_requests;
            act_clear(); reset(); stub_menu = 0; poll();
            press(keys[k], 0, 0);
            ck(stub_class_requests == before + 1
               && stub_last_class == (k % 5) + 1
               && act_pulse[ACT_WPREV] == 0 && act_pulse[ACT_WNEXT] == 0,
               "number/keypad key requests its weapon class", st());
            poll();
            ck(stub_class_requests == before + 1,
               "held class key does not repeat", st());
        }
        reset(); poll();
        {
            int before = stub_class_requests;
            press(SDL_SCANCODE_1, 1, 0);
            ck(stub_class_requests == before, "class key in watch is inert", st());
            stub_menu = 0; poll();
            ck(stub_class_requests == before, "held key on watch exit stays inert", st());
        }
        reset(); poll();
        {
            sl_bind_source custom;
            int from = -1, before = stub_class_requests;
            sl_bindings_source_parse("key:3", &custom);
            sl_bindings_set(SL_ACT_WEAPON_NEXT, SL_BIND_KBM, 0, &custom, &from);
            press(SDL_SCANCODE_3, 0, 0);
            ck(stub_class_requests == before && act_pulse[ACT_WNEXT] == 1,
               "an existing action bound to 3 takes priority", st());
            sl_bindings_reset_defaults();
            reset(); poll();
        }
    }

    /* The wheel's three contexts, in order: menu (stick pulse, no action),
     * scoped (zoom), ordinary play (weapon cycle). */
    act_clear(); reset(); stub_menu = 0; stub_scoped = 0;
    sl_input_live_wheel(2); poll();
    ck(act_pulse[ACT_WPREV] == 2 && act_pulse[ACT_ZOOMIN] == 0 && out_y == 0,
       "wheel up x2 in play -> WEAPON_PREVIOUS x2, no zoom, no stick", st());
    act_clear(); reset();
    sl_input_live_wheel(-1); poll();
    ck(act_pulse[ACT_WNEXT] == 1 && act_pulse[ACT_ZOOMOUT] == 0,
       "wheel down in play -> WEAPON_NEXT", st());
    act_clear(); reset(); stub_scoped = 1;
    sl_input_live_wheel(1); poll();
    ck(act_pulse[ACT_ZOOMIN] == 1 && act_pulse[ACT_WPREV] == 0,
       "wheel up while scoped -> ZOOM_IN, no weapon cycle", st());
    act_clear(); reset();
    sl_input_live_wheel(-3); poll();
    ck(act_pulse[ACT_ZOOMOUT] == 3 && act_pulse[ACT_WNEXT] == 0,
       "wheel down x3 while scoped -> ZOOM_OUT x3", st());
    stub_scoped = 0;
    act_clear(); reset(); stub_menu = 1;
    sl_input_live_wheel(1); poll();
    ck(act_on == 0 && act_pulse[ACT_WPREV] == 0 && act_pulse[ACT_ZOOMIN] == 0 && out_y == 70,
       "wheel in the watch -> the stick pulse, channels off, no action", st());
    for (i = 0; i < 8; i++) poll();
    act_clear(); reset(); stub_menu = 1;
    stub_keys[SDL_SCANCODE_E] = 1; poll();
    ck(act_on == 0 && out_b == 0, "E in a menu -> channels off, no button", st());
    reset(); stub_menu = 0; poll(); act_clear();

    printf("\n== SPRINT (#42): Left Shift is a LEVEL, published regardless of the setting ==\n");
    /* The platform layer knows nothing about sprint_enabled (sl_settings_set
     * is a link stub here and sl_settings_get is not even linked): the action
     * is published whenever the key is down, and the four movement channels
     * are exactly what they are without it. Applying the modifier is the game
     * seam's business, under the setting - witnessed in-game, not here. */
    act_clear(); reset(); stub_menu = 0; poll(); act_clear();
    press(SDL_SCANCODE_LSHIFT, 0, 0);
    ck(act_on == 1 && (act_held & (1u << ACT_SPRINT)) && act_pulse[ACT_SPRINT] == 1
       && out_b == 0 && out_x == 0 && out_y == 0 && ch_walk == 0 && ch_strafe == 0,
       "Left Shift -> SPRINT held, one edge, no button/stick/walk", st());
    poll();
    ck((act_held & (1u << ACT_SPRINT)) && act_pulse[ACT_SPRINT] == 1,
       "Shift held across polls -> still held, ONE edge (a level)", st());
    act_clear();
    stub_keys[SDL_SCANCODE_W] = 1; poll();
    ck((act_held & (1u << ACT_SPRINT)) && ch_walk == 70 && ch_strafe == 0 && act_pulse[ACT_SPRINT] == 0,
       "W + Shift -> walk=70 unchanged, SPRINT held, no new edge", st());
    stub_keys[SDL_SCANCODE_D] = 1; poll();
    ck((act_held & (1u << ACT_SPRINT)) && ch_walk == 70 && ch_strafe == 70,
       "W + D + Shift -> walk=70 strafe=70 unchanged (no normalisation here)", st());
    stub_keys[SDL_SCANCODE_LSHIFT] = 0; poll();
    ck((act_held & (1u << ACT_SPRINT)) == 0 && act_pulse[ACT_SPRINT] == 0 && ch_walk == 70 && ch_strafe == 70,
       "Shift released -> SPRINT not held, no edge, channels unchanged", st());
    act_clear(); reset();
    stub_keys[SDL_SCANCODE_RSHIFT] = 1; poll();
    ck((act_held & (1u << ACT_SPRINT)) == 0, "Right Shift is NOT bound", st());
    act_clear(); reset(); stub_menu = 1;
    stub_keys[SDL_SCANCODE_LSHIFT] = 1; poll();
    ck(act_on == 0 && out_b == 0 && out_x == 0 && out_y == 0,
       "Shift in a menu -> channels off, no button, no stick (no menu leakage)", st());
    reset(); stub_menu = 2; stub_keys[SDL_SCANCODE_LSHIFT] = 1; poll();
    ck(act_on == 0 && out_b == 0, "Shift in the front end -> channels off, no button", st());
    reset(); stub_menu = 0; poll(); act_clear();

    printf("\n== BINDINGS (#46): the compiled default table ==\n");
    {
        /* Every default, read back through the registry as tokens - the one
         * table the input path, the parser and both editors share. A row =
         * action, kbm 1, kbm 2, pad 1, pad 2. The pad half is the DEFAULT
         * button layout, amended 2026-09-21 by the bumper design decision:
         * RT and RB fire, LT and LB aim, and the weapon cycle and the zoom
         * are the d-pad's alone (left / right cycle, up / down zoom); Y and
         * RS unbound. */
        static const struct { int action; const char *k1, *k2, *p1, *p2; } want[] = {
            { SL_ACT_MOVE_FORWARD,    "key:W",      "none",       "none",   "none"           },
            { SL_ACT_MOVE_BACK,       "key:S",      "none",       "none",   "none"           },
            { SL_ACT_STRAFE_LEFT,     "key:A",      "none",       "none",   "none"           },
            { SL_ACT_STRAFE_RIGHT,    "key:D",      "none",       "none",   "none"           },
            { SL_ACT_FIRE,            "mouse:LEFT", "key:F",      "pad:RT", "pad:RB"         },
            /* Q left AIM for the WEAPON WHEEL (B-132); AIM's second keyboard
             * slot is empty (sl_bindings.c:470). */
            { SL_ACT_AIM,             "mouse:RIGHT","none",       "pad:LT", "pad:LB"         },
            { SL_ACT_INTERACT,        "key:E",      "none",       "pad:A",  "none"           },
            { SL_ACT_RELOAD,          "key:R",      "none",       "pad:X",  "none"           },
            { SL_ACT_CROUCH,          "key:LCTRL",  "none",       "pad:B",  "none"           },
            { SL_ACT_SPRINT,          "key:LSHIFT", "none",       "pad:LS", "none"           },
            /* 2026-09-21: the weapon cycle and the zoom are the D-PAD's
             * alone on the pad - the bumpers mirror the triggers. */
            { SL_ACT_WEAPON_PREVIOUS, "none",       "wheel:UP",   "pad:DPAD_LEFT",  "none" },
            { SL_ACT_WEAPON_NEXT,     "none",       "wheel:DOWN", "pad:DPAD_RIGHT", "none" },
            { SL_ACT_ZOOM_IN,         "wheel:UP",   "none",       "pad:DPAD_UP",    "none" },
            { SL_ACT_ZOOM_OUT,        "wheel:DOWN", "none",       "pad:DPAD_DOWN",  "none" },
            /* #47: the texture-set cycle. F5 on the keyboard; on the pad,
             * BACK - the button that used to mark, which is why no pad slot
             * anywhere in this table reads "pad:BACK" for anything else. */
            { SL_ACT_PRESENTATION_CYCLE,   "key:F5",     "none",       "pad:BACK",       "none" },
            /* The 16th action (sl_action.h:122), keyboard/mouse only: the pad
             * is not an opener - the ring is pointed at (sl_bindings.c:472). */
            { SL_ACT_WEAPON_WHEEL,    "mouse:MIDDLE","key:Q",     "none",   "none"           },
        };
        int ok = 1, j;
        char t[4][32], line[160];
        sl_bindings_reload();
        for (j = 0; j < (int) (sizeof want / sizeof want[0]); j++) {
            sl_bindings_source_token(sl_bindings_get(want[j].action, 0, 0), t[0], 32);
            sl_bindings_source_token(sl_bindings_get(want[j].action, 0, 1), t[1], 32);
            sl_bindings_source_token(sl_bindings_get(want[j].action, 1, 0), t[2], 32);
            sl_bindings_source_token(sl_bindings_get(want[j].action, 1, 1), t[3], 32);
            if (strcmp(t[0], want[j].k1) || strcmp(t[1], want[j].k2)
                || strcmp(t[2], want[j].p1) || strcmp(t[3], want[j].p2)) {
                ok = 0;
                snprintf(line, sizeof line, "%s: %s %s %s %s", sl_bindings_action_token(want[j].action),
                         t[0], t[1], t[2], t[3]);
                ck(0, "default row", line);
            }
        }
        ck(ok, "all 16 default rows read back as expected (16 actions x 4 slots)", "");
        ck(SL_ACT_COUNT == 16 && sl_bedit_action_count() == 16
           && (int) (sizeof want / sizeof want[0]) == SL_ACT_COUNT,
           "16 canonical actions; the editor lists all of them, and so does this table", "");
        /* Its own verdict: until r079 this reused `ok` from the row loop above,
         * so a stale row made it fail without any is_default being wrong. */
        ok = 1;
        for (j = 0; j < SL_ACT_COUNT; j++)
            if (sl_bindings_is_default(j, 0, 0) == 0 || sl_bindings_is_default(j, 1, 1) == 0) ok = 0;
        ck(ok, "every slot reports is_default with no overrides", "");
    }

    printf("\n== PRESENTATION CYCLE (#47, retargeted by #68): F5, the pad's BACK, and the mark ==\n");
    {
        sl_bind_source s;
        char t[32];

        reset(); stub_menu = 0; poll(); act_clear(); tex_cycles = 0;

        /* The keyboard default. ONE cycle per press, however long it is held
         * - the same edge rule every other action gets, and the reason this
         * is a registry action instead of a private `static int held`. */
        stub_keys[SDL_SCANCODE_F5] = 1; poll();
        ck(tex_cycles == 1, "F5 pressed -> one presentation cycle", "");
        poll(); poll();
        ck(tex_cycles == 1, "F5 HELD -> still one (no repeat)", "");
        stub_keys[SDL_SCANCODE_F5] = 0; poll();
        stub_keys[SDL_SCANCODE_F5] = 1; poll();
        ck(tex_cycles == 2, "F5 released and pressed again -> a second cycle", "");
        stub_keys[SDL_SCANCODE_F5] = 0; poll();

        /* The pad default: BACK - "View" / "Create" / "Select". The pad was
         * detached by the sections above, so attach one first. */
        pad_attach(SDL_CONTROLLER_TYPE_XBOX360);
        tex_cycles = 0;
        stub_padb[SDL_CONTROLLER_BUTTON_BACK] = 1; poll();
        ck(tex_cycles == 1, "pad BACK (View / Create / Select) -> one cycle", "");
        stub_padb[SDL_CONTROLLER_BUTTON_BACK] = 0; poll();
        ck(held_after_button(SDL_CONTROLLER_BUTTON_BACK) == (1u << ACT_TEXCYCLE),
           "DEFAULT: BACK -> PRESENTATION and nothing else", "");

        /* A MENU OWNS INPUT: the press must not land, and it must not land
         * on the frame the menu closes either (the raw level memory has
         * already seen the button down, so no edge is manufactured). */
        tex_cycles = 0; stub_menu = 1;              /* the watch */
        stub_keys[SDL_SCANCODE_F5] = 1; poll(); poll();
        ck(tex_cycles == 0, "F5 while the WATCH owns input -> no cycle", "");
        stub_menu = 2; poll();
        ck(tex_cycles == 0, "F5 in the FRONT END -> no cycle", "");
        stub_menu = 0; poll(); poll();
        ck(tex_cycles == 0, "... and NOT on the frame the menu closes with F5 still down", "");
        stub_keys[SDL_SCANCODE_F5] = 0; poll();
        stub_keys[SDL_SCANCODE_F5] = 1; poll();
        ck(tex_cycles == 1, "a fresh press after the menu closes does cycle", "");
        stub_keys[SDL_SCANCODE_F5] = 0; poll(); act_clear();

        /* Re-bindable like any other row. */
        tex_cycles = 0;
        {   int stolen = -1;
            ck(sl_bindings_source_parse("key:F6", &s)
               && sl_bindings_set(SL_ACT_PRESENTATION_CYCLE, 0, 0, &s, &stolen),
               "PRESENTATION rebinds to F6 through the editor's own setter", "");
        }
        stub_keys[SDL_SCANCODE_F6] = 1; poll();
        ck(tex_cycles == 1, "F6 now cycles", "");
        stub_keys[SDL_SCANCODE_F6] = 0; poll();
        stub_keys[SDL_SCANCODE_F5] = 1; poll();
        ck(tex_cycles == 1, "... and F5 no longer does", "");
        stub_keys[SDL_SCANCODE_F5] = 0; poll();
        sl_bindings_reset_defaults();
        sl_bindings_source_token(sl_bindings_get(SL_ACT_PRESENTATION_CYCLE, 0, 0), t, 32);
        ck(strcmp(t, "key:F5") == 0, "reset to defaults puts F5 back", t);

        /* THE MARK. The pad's BACK no longer marks (#47: marking with the
         * controller is not needed), and no preset binds MARK on the
         * pad because MARK was never a registry action at all - it is F9 /
         * F8, deliberately OUTSIDE the bindable key table so nothing can
         * steal them. Asserted rather than assumed: if either key ever
         * became bindable, a player could lose the mark by rebinding. */
        ck(!sl_bindings_source_parse("key:F9", &s),
           "F9 (mark) is not a bindable source - the keyboard mark is untouched", "");
        ck(!sl_bindings_source_parse("key:F8", &s),
           "F8 (full mark) is not a bindable source either", "");
        {   int a, d, sl, back = 0;
            char tok[32];
            for (a = 0; a < SL_ACT_COUNT; a++)
                for (d = 0; d < SL_BIND_DEVICES; d++)
                    for (sl = 0; sl < SL_BIND_SLOTS; sl++) {
                        sl_bindings_source_token(sl_bindings_get(a, d, sl), tok, 32);
                        if (strcmp(tok, "pad:BACK") == 0) back++;
                    }
            ck(back == 1, "pad:BACK appears in the defaults exactly once - PRESENTATION", "");
        }
        {   int p, a, sl, bad = 0, seen = 0;
            for (p = 0; p < SL_BUTTON_LAYOUT_PRESETS; p++)
                for (a = 0; a < SL_ACT_COUNT; a++)
                    for (sl = 0; sl < SL_BIND_SLOTS; sl++) {
                        const sl_bind_source *q = sl_bindings_layout_source(p, a, sl);
                        if (q != NULL && q->kind == SL_SRC_PAD_BUTTON
                            && q->code == SDL_CONTROLLER_BUTTON_BACK) {
                            seen++;
                            if (a != SL_ACT_PRESENTATION_CYCLE) bad++;
                        }
                    }
            ck(bad == 0 && seen == SL_BUTTON_LAYOUT_PRESETS,
               "every preset binds BACK, and only to TEXTURE SET", "");
        }
        /* Leave the harness as this section found it: no pad, defaults. */
        stub_pad_present = 0; sl_input_live_device_change();
        reset(); poll(); act_clear(); tex_cycles = 0;
    }

    printf("\n== BINDINGS (#46): tokens and names ==\n");
    {
        sl_bind_source s;
        char b[32];
        ck(sl_bindings_source_parse("key:LSHIFT", &s) && s.kind == SL_SRC_KEY && s.code == SDL_SCANCODE_LSHIFT
           && !strcmp(sl_bindings_source_name(&s, b, 32), "LEFT SHIFT"), "key:LSHIFT -> scancode, LEFT SHIFT", b);
        ck(sl_bindings_source_parse("key:UP", &s) && s.code == SDL_SCANCODE_UP
           && !strcmp(sl_bindings_source_name(&s, b, 32), "UP ARROW"), "key:UP -> UP ARROW", b);
        ck(sl_bindings_source_parse("key:CAPSLOCK", &s) && s.code == SDL_SCANCODE_CAPSLOCK
           && !strcmp(sl_bindings_source_name(&s, b, 32), "CAPS LOCK"), "key:CAPSLOCK -> CAPS LOCK", b);
        ck(sl_bindings_source_parse("mouse:X1", &s) && s.kind == SL_SRC_MOUSE_BUTTON && s.code == SDL_BUTTON_X1
           && !strcmp(sl_bindings_source_name(&s, b, 32), "MOUSE 4"), "mouse:X1 -> button 4, MOUSE 4", b);
        ck(sl_bindings_source_parse("wheel:DOWN", &s) && s.kind == SL_SRC_WHEEL && s.dir == -1
           && !strcmp(sl_bindings_source_name(&s, b, 32), "WHEEL DOWN"), "wheel:DOWN -> dir -1, WHEEL DOWN", b);
        ck(sl_bindings_source_parse("pad:A", &s) && s.kind == SL_SRC_PAD_BUTTON && s.code == SDL_CONTROLLER_BUTTON_A
           && !strcmp(sl_bindings_source_name(&s, b, 32), "PAD A"), "pad:A -> button, PAD A", b);
        ck(sl_bindings_source_parse("pad:RT", &s) && s.kind == SL_SRC_PAD_AXIS && s.code == SDL_CONTROLLER_AXIS_TRIGGERRIGHT
           && s.dir == 1 && !strcmp(sl_bindings_source_name(&s, b, 32), "PAD RT"), "pad:RT -> trigger axis half, PAD RT", b);
        ck(sl_bindings_source_parse("none", &s) && s.kind == SL_SRC_NONE
           && !strcmp(sl_bindings_source_name(&s, b, 32), "---"), "none -> empty slot, ---", b);
        ck(!sl_bindings_source_parse("key:ESCAPE", &s), "key:ESCAPE is not a bindable token", "");
        ck(!sl_bindings_source_parse("key:", &s) && !sl_bindings_source_parse("keyboard:W", &s)
           && !sl_bindings_source_parse("pad:LEFTX", &s) && !sl_bindings_source_parse("42", &s),
           "malformed tokens (empty, unknown kind, a stick axis, a raw number) refused", "");
        s.kind = SL_SRC_KEY; s.code = SDL_SCANCODE_KP_7; s.dir = 0;
        ck(!strcmp(sl_bindings_source_token(&s, b, 32), "key:KP_7"), "scancode -> key:KP_7 (round trip)", b);
        s.kind = SL_SRC_KEY; s.code = SDL_SCANCODE_TAB;
        ck(!strcmp(sl_bindings_source_token(&s, b, 32), "none") && !sl_bindings_source_capturable(&s),
           "Tab is not capturable and formats as none", b);
        ck(sl_bindings_action_from_token("strafe_left") == SL_ACT_STRAFE_LEFT
           && !strcmp(sl_bindings_action_label(SL_ACT_WEAPON_PREVIOUS), "PREVIOUS WEAPON"),
           "action tokens and labels", "");
    }

    printf("\n== BINDINGS (#46): slots, conflicts, contexts ==\n");
    {
        sl_bind_source s;
        int from = -1;
        char b[32];
        sl_bindings_reload();
        /* SECONDARY, empty slot, steal in the same context. */
        sl_bindings_source_parse("key:F", &s);
        ck(sl_bindings_set(SL_ACT_INTERACT, 0, 0, &s, &from) == 1 && from == SL_ACT_FIRE,
           "INTERACT primary = F steals F from FIRE", "");
        ck(sl_bindings_get(SL_ACT_FIRE, 0, 1)->kind == SL_SRC_NONE, "FIRE's secondary is now EMPTY", "");
        ck(sl_bindings_get(SL_ACT_FIRE, 0, 0)->kind == SL_SRC_MOUSE_BUTTON, "FIRE's primary (mouse 1) untouched", "");
        sl_bindings_source_parse("key:T", &s);
        ck(sl_bindings_set(SL_ACT_RELOAD, 0, 1, &s, &from) == 1 && from == -1,
           "RELOAD secondary = T (a free key steals nothing)", "");
        ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_RELOAD, 0, 0), b, 32), "key:R"),
           "RELOAD's primary still R (two slots, independent)", b);
        /* The same source may not sit in both slots of one action. */
        sl_bindings_source_parse("key:R", &s);
        sl_bindings_set(SL_ACT_RELOAD, 0, 1, &s, &from);
        ck(sl_bindings_get(SL_ACT_RELOAD, 0, 0)->kind == SL_SRC_NONE
           && sl_bindings_get(SL_ACT_RELOAD, 0, 1)->code == SDL_SCANCODE_R,
           "R into RELOAD's secondary empties its own primary", "");
        /* Contexts: wheel up on ZOOM IN (scoped) and PREVIOUS WEAPON (play)
         * coexist - the accepted default - and stay so after a re-set. */
        sl_bindings_reload();
        sl_bindings_source_parse("wheel:UP", &s);
        ck(sl_bindings_set(SL_ACT_ZOOM_IN, 0, 0, &s, &from) == 0,
           "wheel up already ZOOM IN's primary: no change", "");
        ck(sl_bindings_get(SL_ACT_WEAPON_PREVIOUS, 0, 1)->kind == SL_SRC_WHEEL,
           "PREVIOUS WEAPON keeps wheel up (different context, legal duplicate)", "");
        /* Round 6: a wheel row on an action outside the two pairs has NO
         * context (sl_bindings_source_ctx), so it conflicts with every use
         * of that notch - both PREVIOUS WEAPON (play) and ZOOM IN (scoped)
         * lose it. Until round 6 the INTERACT row counted as "play" and
         * ZOOM IN kept the notch; the one wheel semantic the shared rule
         * moved, for a custom binding only (the default table is untouched). */
        ck(sl_bindings_set(SL_ACT_INTERACT, 0, 1, &s, &from) == 1 && from >= 0
           && sl_bindings_get(SL_ACT_WEAPON_PREVIOUS, 0, 1)->kind == SL_SRC_NONE
           && sl_bindings_get(SL_ACT_ZOOM_IN, 0, 0)->kind == SL_SRC_NONE,
           "wheel up onto INTERACT (no context) steals it from PREVIOUS WEAPON AND ZOOM IN", "");
        sl_bindings_reload();
        act_clear(); reset(); stub_menu = 0; stub_scoped = 1; poll(); act_clear();
        sl_bindings_source_parse("wheel:UP", &s);
        sl_bindings_set(SL_ACT_INTERACT, 0, 1, &s, &from);
        sl_input_live_wheel(1); poll();
        ck(act_pulse[ACT_INTERACT] == 1 && act_pulse[ACT_ZOOMIN] == 0,
           "... and that notch interacts inside the scope too (a wheel row with no context)", st());
        stub_scoped = 0; act_clear();
        sl_bindings_reload();
        /* Wrong device class for the slot, and an uncapturable key, refused. */
        sl_bindings_source_parse("pad:A", &s);
        ck(sl_bindings_set(SL_ACT_INTERACT, 0, 0, &s, &from) == 0, "a pad button into a KBM slot is refused", "");
        s.kind = SL_SRC_KEY; s.code = SDL_SCANCODE_ESCAPE; s.dir = 0;
        ck(sl_bindings_set(SL_ACT_INTERACT, 0, 0, &s, &from) == 0, "Escape into a slot is refused", "");
        ck(sl_bindings_set(SL_ACT_INTERACT, 0, 0, NULL, &from) == 1
           && sl_bindings_get(SL_ACT_INTERACT, 0, 0)->kind == SL_SRC_NONE, "NULL empties a slot", "");
        sl_bindings_reset_defaults();
        ck(sl_bindings_is_default(SL_ACT_INTERACT, 0, 0) && sl_bindings_is_default(SL_ACT_INTERACT, 0, 1)
           && sl_bindings_is_default(SL_ACT_WEAPON_PREVIOUS, 0, 1), "reset restores every default", "");
    }

    printf("\n== BINDINGS (#46): evaluation after a rebind - the consumed channels ==\n");
    {
        sl_bind_source s;
        int from;
        sl_bindings_reload();
        act_clear(); reset(); stub_menu = 0; poll(); act_clear();
        press(SDL_SCANCODE_W, 0, 0);
        ck(ch_walk == 70 && (act_held & (1u << ACT_MOVE_F)), "default: W -> walk=70, MOVE_FORWARD held", st());
        sl_bindings_source_parse("key:UP", &s);
        sl_bindings_set(SL_ACT_MOVE_FORWARD, 0, 0, &s, &from);
        act_clear(); press(SDL_SCANCODE_W, 0, 0);
        ck(ch_walk == 0 && (act_held & (1u << ACT_MOVE_F)) == 0, "MOVE FORWARD = UP: W alone -> NO walk", st());
        act_clear(); press(SDL_SCANCODE_UP, 0, 0);
        /* The arrows are still the d-pad in play (unchanged): a bound arrow
         * walks through the channel AND raises its d-pad bit as before. */
        ck(ch_walk == 70 && (act_held & (1u << ACT_MOVE_F)) && (out_b & SL_BTN_Z) == 0 && out_b == SL_BTN_DUP,
           "UP ARROW -> walk=70, MOVE_FORWARD held (d-pad up as ever)", st());
        act_clear(); reset(); stub_menu = 1; stub_keys[SDL_SCANCODE_W] = 1; poll();
        ck(out_y == 70, "in the WATCH, W still deflects the stick (menus never rebind)", st());
        reset(); stub_menu = 2; stub_keys[SDL_SCANCODE_W] = 1; poll();
        ck(out_y == 80, "in the FRONT END, W still deflects the stick", st());
        reset(); stub_menu = 0; poll();
        /* Fire and aim through the registry. */
        act_clear(); press(SDL_SCANCODE_F, 0, 0);
        ck((out_b & SL_BTN_Z) && (act_held & (1u << ACT_FIRE)), "default: F -> Z (FIRE held)", st());
        sl_bindings_source_parse("key:F", &s);
        sl_bindings_set(SL_ACT_INTERACT, 0, 0, &s, &from);
        act_clear(); press(SDL_SCANCODE_F, 0, 0);
        ck((out_b & SL_BTN_Z) == 0 && (act_held & (1u << ACT_INTERACT)) && act_pulse[ACT_INTERACT] == 1
           && act_pulse[ACT_RELOAD] == 0,
           "INTERACT = F: F -> INTERACT edge, NO Z, no RELOAD", st());
        act_clear(); press(SDL_SCANCODE_E, 0, 0);
        ck((act_held & (1u << ACT_INTERACT)) == 0 && act_pulse[ACT_INTERACT] == 0, "E no longer interacts", st());
        sl_bindings_source_parse("mouse:X1", &s);
        sl_bindings_set(SL_ACT_FIRE, 0, 0, &s, &from);
        reset(); stub_menu = 0; stub_buttons = SDL_BUTTON(SDL_BUTTON_LEFT); poll();
        ck((out_b & SL_BTN_Z) == 0, "FIRE = MOUSE 4: the left button no longer fires", st());
        reset(); stub_buttons = SDL_BUTTON(SDL_BUTTON_X1); poll();
        ck((out_b & SL_BTN_Z) != 0, "MOUSE 4 fires", st());
        reset(); stub_buttons = SDL_BUTTON(SDL_BUTTON_RIGHT); poll();
        ck((out_b & SL_BTN_R) != 0, "the right button still aims", st());
        reset(); stub_buttons = SDL_BUTTON(SDL_BUTTON_MIDDLE); poll();
        ck((out_b & SL_BTN_R) == 0, "the middle button is no longer a default aim alias", st());
        /* A mouse button in a menu never reaches the actions (the #40 click rules). */
        reset(); stub_menu = 1; stub_buttons = SDL_BUTTON(SDL_BUTTON_X1); poll();
        ck((out_b & SL_BTN_Z) == 0 && act_on == 0, "a bound mouse button in the watch -> no Z", st());
        reset(); stub_menu = 0; poll();
        sl_bindings_reset_defaults();
        act_clear(); press(SDL_SCANCODE_W, 0, 0);
        ck(ch_walk == 70, "after reset: W walks again", st());
        reset(); stub_menu = 0; stub_buttons = SDL_BUTTON(SDL_BUTTON_LEFT); poll();
        ck((out_b & SL_BTN_Z) != 0, "after reset: the left button fires again", st());
        reset(); stub_buttons = 0; poll(); act_clear();
    }

    printf("\n== BINDINGS (#46): persistence through the store ==\n");
    {
        char *path = g_scratch_ini, t[32];
        static char env[600];
        const char *tmpdir = getenv("TEMP");
        sl_bind_source s;
        int from;
        if (tmpdir == NULL || tmpdir[0] == '\0') tmpdir = ".";
        snprintf(g_scratch_ini, sizeof g_scratch_ini, "%s\\sl_inputtest_bindings.ini", tmpdir);
        remove(path);
        snprintf(env, sizeof env, "SL_CONFIG=%s", path);
        putenv(env);
        sl_settings_init();
        sl_bindings_reload();
        ck(sl_settings_active() && sl_settings_ext_count() == 0, "store active on a scratch file, no bind lines", path);
        sl_bindings_source_parse("key:T", &s);
        sl_bindings_set(SL_ACT_RELOAD, 0, 0, &s, &from);
        sl_bindings_source_parse("key:F", &s);
        sl_bindings_set(SL_ACT_INTERACT, 0, 0, &s, &from);      /* steals from FIRE secondary */
        ck(sl_settings_ext_count() == 3
           && !strcmp(sl_settings_ext_get("bind.reload.kbm.1"), "key:T")
           && !strcmp(sl_settings_ext_get("bind.interact.kbm.1"), "key:F")
           && !strcmp(sl_settings_ext_get("bind.fire.kbm.2"), "none"),
           "three lines: reload=T, interact=F, fire secondary=none (the steal persisted)", "");
        /* Reload from the file: the registry comes back the same. */
        {
            FILE *f = fopen(path, "r"); char buf[2048]; size_t n = 0;
            if (f) { n = fread(buf, 1, sizeof buf - 1, f); fclose(f); }
            buf[n] = '\0';
            ck(strstr(buf, "bind.reload.kbm.1=key:T\n") != NULL && strstr(buf, "bind.fire.kbm.2=none\n") != NULL
               && strstr(buf, "sprint_enabled=0\n") != NULL, "the file carries the scalars and the bind lines", "");
        }
        sl_bindings_reload();       /* memory only: the table from the store's lines */
        ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_RELOAD, 0, 0), t, 32), "key:T")
           && sl_bindings_get(SL_ACT_FIRE, 0, 1)->kind == SL_SRC_NONE
           && !strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_INTERACT, 0, 0), t, 32), "key:F"),
           "reload from the store reproduces the table", "");
        /* A malformed override in the file: THAT slot falls back, the rest load. */
        {
            FILE *f = fopen(path, "w");
            if (f) {
                fputs("version=1\nbind.reload.kbm.1=key:NOSUCHKEY\nbind.crouch.kbm.1=pad:A\n"
                      "bind.sprint.kbm.1=key:CAPSLOCK\nbind.no_such_action.kbm.1=key:Z\n", f);
                fclose(f);
            }
        }
        /* The store is a once-only singleton in a process (its file parser
         * is asserted by settingstest.ps1), so the fallback is asserted on
         * the REGISTRY side by feeding it the same lines through the ext
         * API the parser fills. */
        sl_settings_batch_begin();
        sl_settings_ext_remove_prefix("bind.");
        sl_settings_ext_set("bind.reload.kbm.1", "key:NOSUCHKEY");
        sl_settings_ext_set("bind.crouch.kbm.1", "pad:A");
        sl_settings_ext_set("bind.sprint.kbm.1", "key:CAPSLOCK");
        sl_settings_ext_set("bind.no_such_action.kbm.1", "key:Z");
        sl_settings_batch_end();
        sl_bindings_reload();
        ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_RELOAD, 0, 0), t, 32), "key:R"),
           "malformed token -> that slot at its default (R)", t);
        ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_CROUCH, 0, 0), t, 32), "key:LCTRL"),
           "a pad source in a kbm slot -> that slot at its default", t);
        ck(!strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_SPRINT, 0, 0), t, 32), "key:CAPSLOCK"),
           "the well-formed override beside them loads (SPRINT = CAPS LOCK)", t);
        ck(sl_settings_ext_get("bind.no_such_action.kbm.1") != NULL, "an unknown action's line is kept, ignored", "");
        sl_bindings_reset_defaults();
        ck(sl_settings_ext_count() == 0, "reset removes every bind line from the store", "");
        ck(sl_settings_get(SL_SET_SPRINT_ENABLED) == 0 && sl_settings_get(SL_SET_PAD_STICK_LAYOUT) == 0,
           "reset leaves the other settings alone", "");
    }

    printf("\n== BINDINGS (#46): capture ==\n");
    {
        int a, d, sl;
        char t[32];
        sl_bindings_reload();
        reset(); stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1; poll();
        /* The confirm key that starts the capture is held at begin: ignored
         * until released. A source held at begin likewise. */
        stub_keys[SDL_SCANCODE_RETURN] = 1; stub_keys[SDL_SCANCODE_G] = 1;
        sl_bindings_capture_begin(SL_ACT_INTERACT, 0, 0);
        ck(sl_bindings_capture_active() && sl_bindings_capture_slot(&a, &d, &sl) && a == SL_ACT_INTERACT && sl == 0,
           "capture begins on INTERACT primary", "");
        poll();
        ck(sl_bindings_capture_active(), "a key held at begin (G) does not bind", "");
        ck(out_x == 0 && out_y == 0 && out_b == 0, "menu input is neutral while capturing", st());
        stub_keys[SDL_SCANCODE_G] = 0; poll();
        ck(sl_bindings_capture_active(), "still waiting after its release", "");
        stub_keys[SDL_SCANCODE_G] = 1; poll();
        ck(!sl_bindings_capture_active()
           && !strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_INTERACT, 0, 0), t, 32), "key:G"),
           "a fresh press of G binds INTERACT = G", t);
        ck(sl_bindings_capture_blocking() && out_y == 0, "the captured key still held keeps menu input neutral", st());
        stub_keys[SDL_SCANCODE_G] = 0; stub_keys[SDL_SCANCODE_RETURN] = 0; poll();
        ck(!sl_bindings_capture_blocking(), "released: the block lifts", "");
        /* Escape cancels and never binds. */
        sl_bindings_capture_begin(SL_ACT_RELOAD, 0, 1);
        sl_input_live_escape(); poll();
        ck(!sl_bindings_capture_active() && sl_bindings_get(SL_ACT_RELOAD, 0, 1)->kind == SL_SRC_NONE
           && (out_b & (SL_BTN_B | SL_BTN_START)) == 0,
           "Escape cancels: slot unchanged, no B / START synthesised", st());
        /* The click that starts a capture is not the binding; a fresh click is. */
        stub_buttons = SDL_BUTTON(SDL_BUTTON_LEFT);
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        sl_bindings_capture_begin(SL_ACT_FIRE, 0, 0);
        poll();
        ck(sl_bindings_capture_active() && sl_bindings_get(SL_ACT_FIRE, 0, 0)->code == SDL_BUTTON_LEFT,
           "the starting click (held) is not captured", "");
        stub_buttons = 0; sl_input_live_release(SDL_BUTTON_LEFT); poll();
        stub_buttons = SDL_BUTTON(SDL_BUTTON_X2); sl_input_live_click(SDL_BUTTON_X2, 1); poll();
        ck(!sl_bindings_capture_active()
           && !strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_FIRE, 0, 0), t, 32), "mouse:X2"),
           "a fresh MOUSE 5 press binds FIRE = MOUSE 5", t);
        ck((out_b & SL_BTN_A) == 0, "that click was not a menu confirm", st());
        stub_buttons = 0; sl_input_live_release(SDL_BUTTON_X2); poll();
        /* The wheel is a capture's answer, never a menu step meanwhile. */
        sl_bindings_capture_begin(SL_ACT_ZOOM_IN, 0, 1);
        sl_input_live_wheel(-1); poll();
        ck(!sl_bindings_capture_active() && out_y == 0
           && !strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_ZOOM_IN, 0, 1), t, 32), "wheel:DOWN"),
           "a notch binds ZOOM IN secondary = WHEEL DOWN and does not step the menu", t);
        ck(sl_bindings_get(SL_ACT_WEAPON_NEXT, 0, 1)->kind == SL_SRC_WHEEL,
           "NEXT WEAPON keeps wheel down (scoped vs play: legal duplicate)", "");
        for (i = 0; i < 8; i++) poll();
        /* Backspace clears. Tab during a capture does not synthesise START. */
        sl_bindings_capture_begin(SL_ACT_CROUCH, 0, 0);
        sl_input_live_start(); poll();
        ck(sl_bindings_capture_active() && (out_b & SL_BTN_START) == 0, "Tab during a capture is ignored", st());
        stub_keys[SDL_SCANCODE_BACKSPACE] = 1; poll();
        ck(!sl_bindings_capture_active() && sl_bindings_get(SL_ACT_CROUCH, 0, 0)->kind == SL_SRC_NONE,
           "Backspace empties the slot", "");
        stub_keys[SDL_SCANCODE_BACKSPACE] = 0; poll();
        /* Only sources of the slot's device class bind. */
        sl_bindings_capture_begin(SL_ACT_INTERACT, 1, 0);
        stub_keys[SDL_SCANCODE_H] = 1; poll();
        ck(sl_bindings_capture_active(), "a key does not bind a CONTROLLER slot", "");
        stub_keys[SDL_SCANCODE_H] = 0; sl_bindings_capture_cancel(); poll();
        /* Focus loss abandons a capture. */
        sl_bindings_capture_begin(SL_ACT_INTERACT, 0, 0);
        sl_input_live_focus(0); sl_input_live_focus(1);
        ck(!sl_bindings_capture_active(), "focus loss cancels a capture", "");
        sl_bindings_reset_defaults();
        /* The focus loss also disarmed click-to-capture (its contract); the
         * sections after this one assume the pointer is held, as the first
         * section left it - so take it again the way a player would. */
        reset(); stub_menu = 0; stub_ptrmenu = 0; stub_clickadv = 0; poll();
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        stub_buttons = 0; sl_input_live_release(SDL_BUTTON_LEFT); poll();
        ck(stub_relmode == 1, "the pointer is held again for the sections that follow", st());
        act_clear();
    }

    printf("\n== BINDINGS (#46): the shared editor model ==\n");
    {
        char t[48];
        sl_bind_source s;
        int from, row = -1, j;
        sl_bindings_reload();
        sl_bedit_open(SL_BEDIT_SHELL_WATCH);
        ck(sl_bedit_is_open() && sl_bedit_shell() == SL_BEDIT_SHELL_WATCH && sl_bedit_device() == 0,
           "opened for the watch, KEYBOARD/MOUSE tab", "");
        for (j = 0; j < sl_bedit_action_count(); j++)
            if (sl_bedit_action_at(j) == SL_ACT_RELOAD) row = j;
        ck(row >= 0 && !strcmp(sl_bedit_action_label(row), "RELOAD"), "RELOAD is in the editor's list", "");
        sl_bedit_slot_text(row, 0, t, 48);
        ck(!strcmp(t, "R"), "RELOAD primary reads R", t);
        sl_bindings_source_parse("key:T", &s);
        sl_bindings_set(SL_ACT_RELOAD, 0, 0, &s, &from);     /* as the OTHER shell would */
        sl_bedit_slot_text(row, 0, t, 48);
        ck(!strcmp(t, "T"), "a change through the registry shows in the model at once (no sync)", t);
        sl_bedit_slot_text(row, 1, t, 48);
        ck(!strcmp(t, "---"), "the empty secondary reads ---", t);
        sl_bedit_activate_slot(row, 1);
        sl_bedit_slot_text(row, 1, t, 48);
        ck(sl_bedit_capturing() && sl_bedit_slot_capturing(row, 1) && !strcmp(t, "PRESS A KEY"),
           "activating a slot captures and the slot reads PRESS A KEY", t);
        sl_bedit_activate_slot(row, 1);
        ck(!sl_bedit_capturing(), "activating the waiting slot again cancels", "");
        sl_bedit_set_device(1);
        sl_bedit_slot_text(row, 0, t, 48);
        ck(!strcmp(t, "PAD X"), "RELOAD's pad primary reads PAD X (no pad attached: the neutral name)", t);
        sl_bedit_reset();
        sl_bedit_slot_text(row, 0, t, 48);
        ck(!strcmp(sl_bedit_message(), "DEFAULTS RESTORED") && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT,
           "reset: message, and the BUTTON LAYOUT reads DEFAULT", sl_bedit_message());
        sl_bedit_close();
        ck(!sl_bedit_is_open(), "closed", "");
    }

    printf("\n== BINDINGS (#46 / #63): the controller through the registry (synthetic pad) ==\n");
    {
        sl_bind_source s;
        int from;
        char t[32];
        sl_bindings_reload();
        stub_pad_present = 1;
        sl_input_live_device_change();
        memset(stub_padb, 0, sizeof stub_padb); memset(stub_pada, 0, sizeof stub_pada);
        reset(); stub_menu = 0; poll(); act_clear();
        /* The registry decides every button; there is no fixed map any more
         * (the ORIGINAL identity cases that stood here until 2026-09-20 -
         * RB -> Z by the fixed map, A -> N64 B, the style path - asserted a
         * path that no longer exists and went with it, #63). */
        act_clear(); stub_padb[SDL_CONTROLLER_BUTTON_A] = 1; poll();
        ck((out_b & SL_BTN_B) == 0 && (act_held & (1u << ACT_INTERACT)) && act_pulse[ACT_INTERACT] == 1,
           "A -> INTERACT (no N64 B)", st());
        stub_padb[SDL_CONTROLLER_BUTTON_A] = 0; act_clear();
        stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = 1; poll();
        ck((out_b & SL_BTN_Z) != 0 && (act_held & (1u << ACT_FIRE)),
           "RB -> FIRE -> Z (the DEFAULT layout since 2026-09-21: the bumpers mirror the triggers)", st());
        stub_padb[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = 0; act_clear();
        stub_pada[SDL_CONTROLLER_AXIS_TRIGGERLEFT] = 20000; poll();
        ck((out_b & SL_BTN_R) != 0 && (act_held & (1u << ACT_AIM)), "LT (digital half) -> AIM -> R", st());
        stub_pada[SDL_CONTROLLER_AXIS_TRIGGERLEFT] = 0;
        stub_padb[SDL_CONTROLLER_BUTTON_X] = 1; poll();
        ck((out_b & SL_BTN_A) == 0 && (act_held & (1u << ACT_RELOAD)), "X -> RELOAD, never an N64 A", st());
        stub_padb[SDL_CONTROLLER_BUTTON_X] = 0;
        /* Remap FIRE's pad primary to B: RT no longer fires, B does. */
        sl_bindings_source_parse("pad:B", &s);
        sl_bindings_set(SL_ACT_FIRE, 1, 0, &s, &from);
        ck(from == SL_ACT_CROUCH && sl_bindings_get(SL_ACT_CROUCH, 1, 0)->kind == SL_SRC_NONE,
           "pad B onto FIRE steals it from CROUCH", "");
        ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM, "... and the BUTTON LAYOUT reads CUSTOM", "");
        stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 20000; poll();
        ck((out_b & SL_BTN_Z) == 0, "RT no longer fires (slot taken by B)", st());
        stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 0;
        stub_padb[SDL_CONTROLLER_BUTTON_B] = 1; poll();
        ck((out_b & SL_BTN_Z) != 0 && (act_held & (1u << ACT_CROUCH)) == 0, "B fires, no crouch", st());
        stub_padb[SDL_CONTROLLER_BUTTON_B] = 0;
        /* The sticks are the channels, whatever the buttons say. */
        stub_pada[SDL_CONTROLLER_AXIS_LEFTY] = -32000; poll();
        ck(ch_on == 1 && ch_walk > 60 && out_y == 0, "the left stick still walks (the channel, the N64 stick neutral)", st());
        stub_pada[SDL_CONTROLLER_AXIS_LEFTY] = 0;
        /* Trigger capture on a pad slot. */
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1; poll();
        sl_bindings_capture_begin(SL_ACT_SPRINT, 1, 0);
        stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 20000; poll();
        ck(!sl_bindings_capture_active()
           && !strcmp(sl_bindings_source_token(sl_bindings_get(SL_ACT_SPRINT, 1, 0), t, 32), "pad:RT"),
           "a trigger pull binds SPRINT pad primary = PAD RT", t);
        stub_pada[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = 0; poll();
        sl_bindings_capture_begin(SL_ACT_SPRINT, 1, 1);
        stub_pada[SDL_CONTROLLER_AXIS_LEFTX] = 32000; poll();
        ck(sl_bindings_capture_active(), "a stick deflection never captures", "");
        stub_pada[SDL_CONTROLLER_AXIS_LEFTX] = 0; sl_bindings_capture_cancel();
        stub_menu = 0; poll(); act_clear();
        sl_bindings_reset_defaults();
        stub_pad_present = 0;
        sl_input_live_device_change();
        reset(); stub_menu = 0; poll(); act_clear();
        if (g_scratch_ini[0]) remove(g_scratch_ini);
    }

    /* THE DEFLECTION DEPENDS ON THE MENU (sl_input.c:3178): the WATCH's
     * stepped lists get SL_WATCH_STICK = 70, which clears their latches once
     * per press without reaching the drift band (sl_input.c:385-400); the
     * FRONT END integrates a cursor from the stick and keeps SL_STICK_MAX = 80.
     * Historical: until 76e9404e (2026-09-13) every menu got 80, and these
     * eight keys were asserted once, at 80, under menu mode 1 - which since
     * then is the watch. */
    printf("\n== menu navigation: the stick value the game reads ==\n");
    {
        static const struct { int sc; const char *key; int x, y; } nav[] = {
            { SDL_SCANCODE_W,     "W",     0,  1 }, { SDL_SCANCODE_S,     "S",     0, -1 },
            { SDL_SCANCODE_UP,    "Up",    0,  1 }, { SDL_SCANCODE_DOWN,  "Down",  0, -1 },
            { SDL_SCANCODE_A,     "A",    -1,  0 }, { SDL_SCANCODE_D,     "D",     1,  0 },
            { SDL_SCANCODE_LEFT,  "Left", -1,  0 }, { SDL_SCANCODE_RIGHT, "Right", 1,  0 },
        };
        static const struct { int mode; const char *name; int mag; } menus[] = {
            { H_MENU_WATCH, "the WATCH",     70 },
            { H_MENU_FRONT, "the FRONT END", 80 },
        };
        char what[96];
        int m, k;
        for (m = 0; m < 2; m++)
            for (k = 0; k < 8; k++) {
                press(nav[k].sc, menus[m].mode, 0);
                snprintf(what, sizeof what, "%s in %s -> stick (%d,%d)", nav[k].key, menus[m].name,
                         nav[k].x * menus[m].mag, nav[k].y * menus[m].mag);
                ck(out_x == nav[k].x * menus[m].mag && out_y == nav[k].y * menus[m].mag, what, st());
            }
    }

    printf("\n== wheel: one discrete step per notch, menus only ==\n");
    /* Three notches up. Count the RISING EDGES of a positive stick_y and
     * confirm the stick returns to centre between them - which is what the
     * watch menus require to re-arm (options.c:1458-1472). */
    reset(); stub_menu = 1;
    sl_input_live_wheel(3);
    steps_up = 0; saw_centre = 1;
    for (i = 0; i < 40; i++) {
        signed char prev = out_y;
        poll();
        if (out_y > 0 && prev <= 0) steps_up++;
        if (out_y == 0) saw_centre = 1;
    }
    ck(steps_up == 3, "3 notches up -> exactly 3 menu steps up", st());
    ck(saw_centre, "the stick returns to centre between notches", st());

    reset(); stub_menu = 1;
    sl_input_live_wheel(-2);
    steps_down = 0;
    for (i = 0; i < 40; i++) {
        signed char prev = out_y;
        poll();
        if (out_y < 0 && prev >= 0) steps_down++;
    }
    ck(steps_down == 2, "2 notches down -> exactly 2 menu steps down", st());

    /* A hard spin must not free-run the menu. */
    reset(); stub_menu = 1;
    sl_input_live_wheel(50);
    steps_up = 0;
    for (i = 0; i < 200; i++) {
        signed char prev = out_y;
        poll();
        if (out_y > 0 && prev <= 0) steps_up++;
    }
    ck(steps_up <= 4, "a spun wheel is capped, not banked", st());

    /* Notches spun during play are discarded, not delivered on the next menu. */
    reset(); stub_menu = 0;
    sl_input_live_wheel(3);
    for (i = 0; i < 5; i++) poll();
    stub_menu = 1;
    steps_up = 0;
    for (i = 0; i < 30; i++) {
        signed char prev = out_y;
        poll();
        if (out_y > 0 && prev <= 0) steps_up++;
    }
    ck(steps_up == 0, "notches spun outside a menu are discarded", st());
    reset(); stub_menu = 0; for (i = 0; i < 5; i++) poll();

    printf("\n== mouse motion is drained and ignored in menus ==\n");
    motion(50, 50, 1, 0);
    ck(out_x == 0 && out_y == 0 && ch_on == 0,
       "mouse motion moves nothing in a menu", st());
    motion(0, 0, 0, 0);
    ck(ch_turn == 0 && ch_pitch == 0,
       "and is not banked for the frame the menu closes", st());

    /* These are stated in SDL dx/dy, which is what `motion()` supplies, NOT in
     * physical directions - the two are related by g_dx_sign / g_dy_sign, and
     * that relation is the one link in the whole chain this machine cannot
     * measure without a hand on a real mouse.
     *
     * What IS measured, on the rendered image, is everything downstream:
     * positive analogTurn turns the camera RIGHT and positive analogPitch looks
     * DOWN. So these assertions pin the composition from SDL's numbers onward,
     * and the physical mapping is pinned separately by the two sign defaults
     * asserted below. */
    /* SDL's numbers to the channels: turn follows sgn(dx) x the host dx sign,
     * pitch sgn(dy) x the host dy sign (read_mouse applies the convention,
     * sl_input.c:1752-1753; look_pitch is the screen-down-positive channel,
     * :1790). Both directions of both axes. */
    printf("\n== SDL dx/dy -> the four channels (gameplay; host signs %+d/%+d) ==\n",
           HOST_DX_SIGN, HOST_DY_SIGN);
    motion(40, 0, 0, 0);
    ck(ch_on == 1 && sgn(ch_turn) == HOST_DX_SIGN, "SDL dx>0 -> analogTurn of the host dx sign", st());
    motion(-40, 0, 0, 0);
    ck(ch_on == 1 && sgn(ch_turn) == -HOST_DX_SIGN, "SDL dx<0 -> analogTurn of the opposite sign", st());
    motion(0, 40, 0, 0);
    ck(ch_on == 1 && sgn(ch_pitch) == HOST_DY_SIGN, "SDL dy>0 -> analogPitch of the host dy sign", st());
    motion(0, -40, 0, 0);
    ck(ch_on == 1 && sgn(ch_pitch) == -HOST_DY_SIGN, "SDL dy<0 -> analogPitch of the opposite sign", st());

    /* THE PHYSICAL DIRECTIONS - the contract a player feels. Positive
     * analogTurn turns the camera RIGHT and positive analogPitch looks DOWN,
     * measured on the rendered image (native-input-signs.md, "The whole mouse
     * chain, end to end": mouse RIGHT turns right, mouse DOWN pitches down).
     * A physical motion reaches SDL through the host convention (PHYS_DX/DY),
     * so these hold on every host, and a wrong default fails them. */
    printf("\n== the host's physical-direction convention (%+d/%+d) ==\n", HOST_DX_SIGN, HOST_DY_SIGN);
    motion(PHYS_DX(40), 0, 0, 0);
    ck(ch_on == 1 && ch_turn > 0, "physical mouse RIGHT -> positive analogTurn (camera right)", st());
    motion(PHYS_DX(-40), 0, 0, 0);
    ck(ch_on == 1 && ch_turn < 0, "physical mouse LEFT -> negative analogTurn (camera left)", st());
    motion(0, PHYS_DY(40), 0, 0);
    ck(ch_on == 1 && ch_pitch > 0, "physical mouse DOWN -> positive analogPitch (look down)", st());
    motion(0, PHYS_DY(-40), 0, 0);
    ck(ch_on == 1 && ch_pitch < 0, "physical mouse UP -> negative analogPitch (look up)", st());
    /* The defaults themselves, through behaviour rather than by reading the
     * variables: one diagonal SDL delta, each channel's sign equal to the host
     * default. Until B-071 this pinned -1/-1 everywhere. */
    motion(40, 40, 0, 0);
    ck(sgn(ch_turn) == HOST_DX_SIGN, "X default follows the host (SL_MOUSE_DX_SIGN unset)", st());
    ck(sgn(ch_pitch) == HOST_DY_SIGN, "Y default follows the host (SL_MOUSE_DY_SIGN unset)", st());

    printf("\n== WASD -> the four channels (must not regress) ==\n");
    press(SDL_SCANCODE_W, 0, 0);
    ck(ch_on == 1 && ch_walk > 0, "W -> positive analogWalk (forward)", st());
    press(SDL_SCANCODE_S, 0, 0);
    ck(ch_on == 1 && ch_walk < 0, "S -> negative analogWalk (back)", st());
    press(SDL_SCANCODE_A, 0, 0);
    ck(ch_on == 1 && ch_strafe < 0, "A -> negative analogStrafe (left)", st());
    press(SDL_SCANCODE_D, 0, 0);
    ck(ch_on == 1 && ch_strafe > 0, "D -> positive analogStrafe (right)", st());

    /* AIM MODE: LOOK IS ONE PATH, AIMING OR NOT (sl_input.c map_kbm, "LOOK IS
     * ONE PATH", design decision 2026-09-03). Keyboard/mouse look goes through
     * analogTurn / analogPitch in both modes and the mouse-generated N64 stick
     * stays NEUTRAL, which also keeps the crosshair centred (it is offset from
     * that stick, bondview2.c:6256). Walk and strafe are left at 0 while
     * aiming; the game seam applies only turn and pitch in aim mode.
     *
     * Historical: until 911603cc the mouse drove the N64 stick while aiming
     * (stick_x / stick_y, channels withheld). That routing floated the
     * crosshair and gated turning behind the stick's +/-60 threshold, which is
     * why it was removed; the checks below assert the replacement. */
    printf("\n== aim mode: the mouse stays on the look channels, stick neutral ==\n");
    motion(PHYS_DX(40), 0, 0, 1);
    ck(ch_on == 1 && ch_turn > 0 && out_x == 0 && out_y == 0,
       "aiming, physical RIGHT -> positive analogTurn, stick neutral", st());
    motion(PHYS_DX(-40), 0, 0, 1);
    ck(ch_on == 1 && ch_turn < 0 && out_x == 0 && out_y == 0,
       "aiming, physical LEFT -> negative analogTurn, stick neutral", st());
    motion(0, PHYS_DY(40), 0, 1);
    ck(ch_on == 1 && ch_pitch > 0 && out_x == 0 && out_y == 0,
       "aiming, physical DOWN -> positive analogPitch, stick neutral", st());
    motion(0, PHYS_DY(-40), 0, 1);
    ck(ch_on == 1 && ch_pitch < 0 && out_x == 0 && out_y == 0,
       "aiming, physical UP -> negative analogPitch, stick neutral", st());
    press(SDL_SCANCODE_W, 0, 1);
    ck(ch_on == 1 && ch_walk == 0, "aiming, W -> no analogWalk (aim owns movement)", st());

    /* THE MOUSE OWNS ITS OWN PITCH.
     *
     * GoldenEye negates analogPitch, negates controlStickYRaw and swaps
     * speedVertaDown/Up when the player has selected UPRIGHT in Look Up/Down
     * (bondview2.c:4849 sets invertPitch to the NEGATION of the setting, :5579
     * acts on invertPitch == 0). Everything this layer emits passes through
     * that block, so the layer pre-negates to cancel it.
     *
     * The contract is therefore about the COMPOSITION, not about the emitted
     * number: model the game block here and assert that what the game finally
     * acts on is the same whichever way the option is set - and conventional.
     * Asserting the raw emitted value instead would lock in the compensation
     * without ever checking it cancels. */
    printf("\n== mouse pitch is conventional under BOTH Look Up/Down settings ==\n");
    {
        /* Physical motions reach SDL through the host convention (PHYS_DY).
         * Aiming reads the same analogPitch channel as normal look (LOOK IS ONE
         * PATH); until 911603cc this read the N64 stick, which is now neutral
         * while aiming, so a stick comparison here would pass on 0 == 0. */
        int eff_normal[2], eff_aim[2], up;
        for (up = 0; up <= 1; up++) {
            stub_upright = up;
            motion(0, PHYS_DY(40), 0, 0);        /* physical DOWN, normal look */
            eff_normal[up] = up ? -ch_pitch : ch_pitch;
            motion(0, PHYS_DY(40), 0, 1);        /* physical DOWN, aiming */
            eff_aim[up] = up ? -ch_pitch : ch_pitch;
        }
        stub_upright = 0;
        ck(eff_normal[0] > 0 && eff_normal[1] > 0,
           "physical DOWN -> pitch down, both Look settings (normal)", st());
        ck(eff_normal[0] == eff_normal[1],
           "the Look setting does not change mouse pitch (normal)", st());
        ck(eff_aim[0] > 0 && eff_aim[1] > 0,
           "physical DOWN -> pitch down, both Look settings (aiming)", st());
        ck(eff_aim[0] == eff_aim[1],
           "the Look setting does not change mouse pitch (aiming)", st());

        for (up = 0; up <= 1; up++) {
            stub_upright = up;
            motion(0, PHYS_DY(-40), 0, 0);       /* physical UP, normal look */
            eff_normal[up] = up ? -ch_pitch : ch_pitch;
            motion(0, PHYS_DY(-40), 0, 1);       /* physical UP, aiming */
            eff_aim[up] = up ? -ch_pitch : ch_pitch;
        }
        stub_upright = 0;
        ck(eff_normal[0] < 0 && eff_normal[1] < 0,
           "physical UP -> pitch up, both Look settings (normal)", st());
        ck(eff_aim[0] < 0 && eff_aim[1] < 0,
           "physical UP -> pitch up, both Look settings (aiming)", st());
    }

    /* ======================================================================
     * THE NATIVE MENU POINTER
     *
     * Everything asserted here is in the SHIPPING src/platform/sl_input.c -
     * the harness supplies stub devices and stub front-end answers, and nothing
     * was added to production source for it. What is NOT tested here is the
     * window-to-logical mapping and the hit testing: the mapping lives in
     * src/native/sl_menu_pointer.c against the game's own view rectangle and
     * the renderer's own presented rectangle, neither of which links without
     * the game and GL, and the hit testing is Rare's and is not ours to test.
     * That half was MEASURED on the real binary instead, on the file select
     * screen, through a temporary trace that was removed afterwards:
     *
     *   960x720 window, presented rect (0,0,960,720), the game's own view
     *   rectangle (0,0,440,330) -> pointer (608,393) gave uv (0.6333,0.5458)
     *   and cursor (278.7,180.1). 608/960*440 = 278.67, 393/720*330 = 180.13.
     *
     *   The presented rectangle was then read at 960x720, 640x480 and 800x600
     *   and returned exactly the window each time, while the view rectangle
     *   stayed 440x330 - so the mapping carries no window-size constant.
     * ================================================================== */
    printf("\n== the absolute pointer: availability ==\n");
    {
        int px, py, ww, wh, ok;
        unsigned motion_a, motion_b;

        reset();
        sl_input_live_focus(1);
        stub_mousefocus = 1;
        stub_px = 100; stub_py = 100;

        /* Gameplay: no pointer, whatever the mouse is doing. This is the line
         * that keeps the accepted mouse-look path from being disturbed. */
        stub_menu = 0; stub_ptrmenu = 0; stub_clickadv = 0;
        poll();
        ck(sl_input_pointer_get(&px, &py, &ww, &wh, &motion_a) == 0,
           "no pointer during play", st());

        /* A front-end menu that is NOT a cursor menu (the boot chain). */
        stub_menu = 2; stub_ptrmenu = 0; stub_clickadv = 1;
        poll();
        ck(sl_input_pointer_get(&px, &py, &ww, &wh, &motion_a) == 0,
           "no pointer on the boot chain (no cursor to move)", st());

        /* A cursor menu: the pointer is published, in window pixels, with the
         * window size the renderer set its viewport from. */
        stub_ptrmenu = 1;
        poll();
        ok = sl_input_pointer_get(&px, &py, &ww, &wh, &motion_a);
        ck(ok && px == 100 && py == 100 && ww == 960 && wh == 720,
           "a cursor menu publishes position and window size", st());

        printf("\n== ownership: the serial moves only when the mouse does ==\n");
        poll();
        sl_input_pointer_get(&px, &py, &ww, &wh, &motion_b);
        ck(motion_b == motion_a,
           "a stationary pointer does NOT advance the serial", st());

        stub_px = 101;
        poll();
        sl_input_pointer_get(&px, &py, &ww, &wh, &motion_b);
        ck(motion_b != motion_a && px == 101,
           "one pixel of real motion advances the serial", st());

        /* Focus loss drops the pointer, and coming back is a fresh baseline
         * rather than a phantom jump - the serial must not advance across it. */
        motion_a = motion_b;
        sl_input_live_focus(0); poll();
        ck(sl_input_pointer_get(&px, &py, &ww, &wh, &motion_b) == 0,
           "focus loss drops the pointer", st());
        sl_input_live_focus(1);
        stub_px = 500; stub_py = 400;      /* moved while we were not looking */
        poll();
        sl_input_pointer_get(&px, &py, &ww, &wh, &motion_b);
        ck(motion_b == motion_a,
           "the first sample after focus regain is a baseline, not a move", st());
        poll();
        sl_input_pointer_get(&px, &py, &ww, &wh, &motion_b);
        ck(motion_b == motion_a,
           "and still a baseline while it stays still", st());
    }

    printf("\n== the pointer state machine: one mode per screen class ==\n");
    {
        reset();
        sl_input_live_focus(1);
        stub_px = 100; stub_py = 100; stub_mousefocus = 1;

        /* GAMEPLAY. Unchanged, and asserted first so a regression here is
         * unambiguous: relative mode on, cursor hidden, grabbed, confined. */
        stub_menu = 0; stub_ptrmenu = 0; stub_clickadv = 0;
        sl_input_live_click(SDL_BUTTON_LEFT, 1); poll();
        stub_buttons = 0; sl_input_live_release(SDL_BUTTON_LEFT); poll();
        ck(stub_relmode == 1 && stub_cursor == 0 && stub_wingrab == 1
           && stub_rect_set,
           "gameplay: relative ON, cursor hidden, confined", st());

        /* THE FRONT END. Confined and grabbed like gameplay, and the host
         * cursor hidden like gameplay - but relative mode OFF, which is the one
         * difference and the whole point: the absolute position has to stay
         * meaningful. The cursor the player sees there is the GAME's, drawn by
         * frontDrawCursor (front.c:1251) from the cursor_h_pos/cursor_v_pos
         * this feature moves; leaving the host's up as well put two pointers on
         * screen (reported in playtest on file select, 2026-09-07). */
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1; poll();
        ck(stub_relmode == 0, "front end: relative mode OFF", st());
        ck(stub_cursor == 0, "front end: HOST cursor hidden (the game draws one)", st());
        ck(stub_wingrab == 1 && stub_rect_set,
           "front end: still confined to the window", st());
        {
            int px, py, ww, wh; unsigned m;
            ck(sl_input_pointer_get(&px, &py, &ww, &wh, &m) == 1,
               "front end: the absolute position survives confinement", st());
        }

        /* THE BOOT CHAIN is the same screen class - confined, visible - and it
         * gets there without any pointer menu being active. */
        /* THE BOOT CHAIN is a different screen class: it draws no pointer of
         * its own, so the HOST cursor stays - design decision, 2026-09-07:
         * the regular mouse cursor is fine for the legal and other logos. It is
         * still confined, and still has no relative mode. */
        stub_ptrmenu = 0; stub_clickadv = 1; poll();
        ck(stub_relmode == 0 && stub_wingrab == 1,
           "boot chain: confined, no relative mode", st());
        ck(stub_cursor == 1,
           "boot chain: host cursor VISIBLE (nothing else draws one)", st());

        /* And the two menu classes differ by that one call and nothing else. */
        stub_ptrmenu = 1; poll();
        ck(stub_cursor == 0 && stub_relmode == 0 && stub_wingrab == 1,
           "boot chain -> file select hides the host cursor only", st());

        /* THE WATCH before any click is FREE like every uncaptured screen:
         * released, host cursor shown (#40 changed only the ARMED case, which
         * the capture section above covers). No click has armed it here. */
        sl_input_live_focus(0); sl_input_live_focus(1);   /* disarm: a focus loss */
        stub_menu = 1; stub_ptrmenu = 0; stub_clickadv = 0; poll();
        ck(stub_relmode == 0 && stub_cursor == 1 && !stub_wingrab
           && !stub_rect_set,
           "the watch, unarmed, releases the pointer AND shows the cursor", st());

        /* FOCUS LOSS never traps the player, in either confined mode. */
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1; poll();
        ck(stub_wingrab == 1, "front end confined again", st());
        sl_input_live_focus(0); poll();
        ck(!stub_wingrab && !stub_rect_set && stub_cursor == 1,
           "focus loss releases the front-end confinement too", st());
        sl_input_live_focus(1); poll();
        ck(stub_wingrab == 1 && stub_relmode == 0 && stub_cursor == 0,
           "focus regain restores confinement with no click", st());

        /* THE HANDOFF, both directions, with nothing layered or double-applied:
         * the ONLY difference between the two states is relative mode and the
         * cursor. */
        stub_menu = 0; stub_ptrmenu = 0; stub_clickadv = 0;
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        stub_buttons = 0; sl_input_live_release(SDL_BUTTON_LEFT); poll();
        ck(stub_relmode == 1 && stub_cursor == 0 && stub_wingrab == 1,
           "front end -> gameplay hands off to relative look", st());
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1; poll();
        ck(stub_relmode == 0 && stub_wingrab == 1,
           "gameplay -> front end drops relative mode, stays confined", st());
        ck(stub_cursor == 0,
           "and the host cursor stays hidden across that handoff", st());
    }

    printf("\n== who is pointing: the mouse, or the keyboard/pad ==\n");
    {
        int px, py, ww, wh; unsigned m;

        /* This is the platform half of the screen-entry resync. GoldenEye
         * re-places its cursor on every menu transition (front.c:3080, :3453,
         * :3694, :1376); the frontend layer re-asserts the pointer position
         * over that reset ONLY when the mouse is the thing pointing, so that a
         * pad player still gets Rare's placement. This flag is that condition,
         * and getting it wrong in either direction is a visible defect - a
         * cursor that jumps to centre, or one that fights a gamepad. */
        /* A GENUINELY FRESH session, because "has never moved" is a property
         * of one, and earlier sections of this harness have moved the mouse
         * plenty. shutdown clears the claim along with the rest of the pointer
         * state; the re-init below is the same pattern the confinement section
         * above uses. Without this the first poll counts the jump from
         * wherever the last section left the pointer as real motion, which is
         * correct behaviour being measured against the wrong initial state. */
        sl_input_live_shutdown();
        sl_input_live_set_window((void *) &checks);
        stub_win = (SDL_Window *) &checks;
        reset();
        sl_input_live_focus(1);
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1;
        stub_mousefocus = 1; stub_px = 300; stub_py = 300;
        poll();

        /* A mouse that has never moved does NOT own the cursor: a pad session
         * must behave exactly as it did before any of this existed. This is the
         * assertion that keeps the screen-entry resync from firing for a pad
         * player and stealing Rare's cursor placement from them. */
        ck(sl_input_pointer_owns() == 0,
           "an unmoved mouse does not own the cursor", st());

        stub_px = 301; poll();
        ck(sl_input_pointer_owns() == 1,
           "one pixel of real motion takes the cursor", st());

        /* Keyboard menu navigation takes it straight back. The front end moves
         * its cursor from the STICK alone (front.c:1148), so a deflection is
         * the whole test. */
        press(SDL_SCANCODE_DOWN, 2, 0);
        ck(sl_input_pointer_owns() == 0,
           "arrow-key menu navigation takes the cursor back", st());
        reset(); stub_menu = 2; poll();
        ck(sl_input_pointer_owns() == 0,
           "and a stationary mouse does not steal it again", st());

        press(SDL_SCANCODE_W, 2, 0);
        ck(sl_input_pointer_owns() == 0, "W in a menu likewise", st());

        /* Moving again re-takes it, which is the only way back. */
        reset(); stub_menu = 2; stub_px = 320; poll();
        ck(sl_input_pointer_owns() == 1,
           "moving the mouse again re-takes the cursor", st());

        /* A CONFIRM must not take the cursor away from a mouse still in use -
         * pressing A does not move a cursor, so buttons are not tested. */
        sl_input_live_click(SDL_BUTTON_LEFT, 1); poll();
        ck(sl_input_pointer_owns() == 1,
           "clicking to confirm does not surrender the cursor", st());
        stub_buttons = 0; sl_input_live_release(SDL_BUTTON_LEFT); poll();

        /* Focus loss drops it, so coming back cannot resync from a pointer
         * that wandered across the desktop meanwhile. */
        sl_input_live_focus(0); poll();
        ck(sl_input_pointer_owns() == 0, "focus loss drops the cursor claim", st());
        sl_input_live_focus(1); poll();
        ck(sl_input_pointer_owns() == 0,
           "and focus regain alone does not restore it", st());
        stub_px = 340; poll();
        ck(sl_input_pointer_owns() == 1, "real motion after regain does", st());
        (void) sl_input_pointer_get(&px, &py, &ww, &wh, &m);
    }

    printf("\n== the click edge: one press, one confirm ==\n");
    {
        int i, seen;

        reset();
        sl_input_live_focus(1);
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1;
        poll();

        /* One press -> N64 A, held just long enough to survive latching, then
         * gone. The GAME turns that into exactly one edge (joy.c:395); what
         * this asserts is that the layer stops on its own and never re-raises
         * it without a new press. */
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        seen = 0;
        for (i = 0; i < 12; i++) { poll(); if (out_b & SL_BTN_A) seen++; }
        ck(seen > 0 && seen < 12, "one click asserts A for a bounded burst", st());
        ck((out_b & SL_BTN_A) == 0, "and it has stopped by the end", st());

        /* HELD, not re-pressed: SDL raises one SDL_MOUSEBUTTONDOWN per press,
         * so there is nothing to repeat. Modelled by holding the button in the
         * device state and NOT calling click again. */
        stub_buttons = SDL_BUTTON(SDL_BUTTON_LEFT);
        seen = 0;
        for (i = 0; i < 12; i++) { poll(); if (out_b & SL_BTN_A) seen++; }
        ck(seen == 0, "a HELD button never confirms again", st());
        stub_buttons = 0;
        sl_input_live_release(SDL_BUTTON_LEFT);

        /* The second edge of a double click is refused, so a double click
         * cannot activate something on the screen the first click opened. */
        sl_input_live_click(SDL_BUTTON_LEFT, 2);
        seen = 0;
        for (i = 0; i < 6; i++) { poll(); if (out_b & SL_BTN_A) seen++; }
        ck(seen == 0, "the second edge of a double click does NOT confirm", st());

        /* Right button is aim, not confirm. */
        sl_input_live_click(SDL_BUTTON_RIGHT, 1);
        seen = 0;
        for (i = 0; i < 6; i++) { poll(); if (out_b & SL_BTN_A) seen++; }
        ck(seen == 0, "the right button does not confirm", st());

        /* And nothing confirms where a button press would do nothing. */
        stub_ptrmenu = 0; stub_clickadv = 0;
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        seen = 0;
        for (i = 0; i < 6; i++) { poll(); if (out_b & SL_BTN_A) seen++; }
        ck(seen == 0, "no confirm where a press would do nothing", st());
    }

    printf("\n== the click beside the image: a wider aspect's band confirms nothing ==\n");
    {
        int i, seen;

        /* The widescreen cursor repair. On a cursor menu the game's cursor is
         * left where the pointer crossed out of the 4:3 image (never clamped
         * to the edge), so a click in the band beside it must not confirm
         * the item the cursor still sits on. Measured before the repair on a
         * 1280x720 MODE SELECT: probe (40,360) + click -> `menu 6 -> 26`. */
        reset();
        sl_input_live_release(SDL_BUTTON_LEFT);
        sl_input_live_focus(1);
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1; stub_ptrover = 0;
        poll();
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        seen = 0;
        for (i = 0; i < 12; i++) { poll(); if (out_b & SL_BTN_A) seen++; }
        ck(seen == 0, "a click in the band beside the image confirms nothing", st());

        /* ... and the press it was is still a menu press: should the screen
         * change under it, the held button never arrives as fire. */
        stub_buttons = SDL_BUTTON(SDL_BUTTON_LEFT);
        stub_menu = 0;
        for (i = 0; i < 6; i++) poll();
        ck((out_b & SL_BTN_Z) == 0, "a dropped band click held into play does not fire", st());
        stub_buttons = 0;
        sl_input_live_release(SDL_BUTTON_LEFT);

        /* Back over the image the same click confirms: the gate is the
         * position, nothing else. */
        reset();
        sl_input_live_focus(1);
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1; stub_ptrover = 1;
        poll();
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        seen = 0;
        for (i = 0; i < 12; i++) { poll(); if (out_b & SL_BTN_A) seen++; }
        ck(seen > 0, "the same click over the image confirms", st());
        sl_input_live_release(SDL_BUTTON_LEFT);

        /* The boot chain has no cursor and nothing to mis-hit: its any-button
         * skip is not gated by where the pointer rests. */
        reset();
        sl_input_live_focus(1);
        stub_menu = 2; stub_ptrmenu = 0; stub_clickadv = 1; stub_ptrover = 0;
        poll();
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        seen = 0;
        for (i = 0; i < 12; i++) { poll(); if (out_b & SL_BTN_A) seen++; }
        ck(seen > 0, "the boot chain's any-button skip is not gated by the pointer's position", st());
        sl_input_live_release(SDL_BUTTON_LEFT);
        stub_ptrover = 1;
    }

    printf("\n== THE CLICK THAT STARTS THE LEVEL MUST NOT FIRE IT ==\n");
    {
        int i;

        /* The exact sequence a player runs: click AGENT on a front-end
         * screen, then the level comes up. The click armed the capture like
         * any other click, so by the first gameplay frame the grab is on and
         * read_mouse's button gate is open - and the press is still down. */
        reset();
        sl_input_live_focus(1);
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1;
        poll();
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        stub_buttons = SDL_BUTTON(SDL_BUTTON_LEFT);   /* still held */
        poll();

        stub_menu = 0;                                /* the level starts */
        for (i = 0; i < 6; i++) poll();
        ck(stub_relmode == 1, "the grab engages for play with no extra click", st());
        ck((out_b & SL_BTN_Z) == 0,
           "the menu click does NOT arrive as the first shot", st());

        /* Releasing re-arms. The NEXT press is a fresh one and does fire. */
        stub_buttons = 0;
        sl_input_live_release(SDL_BUTTON_LEFT);
        poll();
        stub_buttons = SDL_BUTTON(SDL_BUTTON_LEFT);
        poll();
        ck((out_b & SL_BTN_Z) != 0, "the next press fires normally", st());

        /* A focus loss while the mark is set must not strand it: the button
         * may well be released over another window, where no up edge reaches
         * us, and a mark left standing would kill mouse fire for the run. */
        reset();
        stub_menu = 2; stub_ptrmenu = 1; stub_clickadv = 1;
        sl_input_live_focus(1); poll();
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        sl_input_live_focus(0); poll();               /* released elsewhere */
        sl_input_live_focus(1);
        sl_input_live_click(SDL_BUTTON_LEFT, 1);
        stub_menu = 0;
        for (i = 0; i < 6; i++) poll();
        stub_buttons = 0;
        sl_input_live_release(SDL_BUTTON_LEFT);
        poll();
        stub_buttons = SDL_BUTTON(SDL_BUTTON_LEFT);
        poll();
        ck((out_b & SL_BTN_Z) != 0,
           "a focus loss does not strand the mark and kill fire", st());
        stub_buttons = 0;
        sl_input_live_release(SDL_BUTTON_LEFT);
    }

    printf("\n%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
