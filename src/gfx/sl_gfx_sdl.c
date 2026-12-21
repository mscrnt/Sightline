/* SDL2 + OpenGL backend.
 *
 * Deliberately thin: window, GL context, clear, present, and a quit check.
 * Everything the RCP does still has to be built on top - this is the surface
 * a display-list interpreter will draw into, not a renderer itself.
 *
 * Built -m32 like the rest of the native skeleton (the decomp assumes 32-bit
 * pointers), which works because libsdl2-dev:i386 and the i386 GL runtime are
 * installed. If a machine lacks those, sl_gfx_select() falls back to null and
 * the sim still runs.
 */
#ifndef __sgi
#include "sl_gfx.h"
#include "../platform/sl_input.h"
#include "../platform/sl_display.h"     /* #45: the aspect selection drives the window's width */
#include "../platform/sl_window.h"      /* #52: WINDOW MODE / RESOLUTION / VSYNC - the request seam */
#include "sl_gfx_bggpu.h"               /* v0.4: its program belongs to the context below */
#include "sl_gfx_bgtf.h"                /* v0.4: so do the clip prepass's program and buffers */
#include "sl_gfx_skybatch.h"            /* v0.4: its buffers belong to the context below */
#include "sl_gfx_profile.h"             /* SL_RENDER_PROFILE: opt-in, default off */
#include "sl_gfx_gldebug.h"             /* SL_GL_DEBUG_DIAG: opt-in, default off */
#include "sl_markpt.h"                  /* the F8 mark's point-inspection sidecar */
#include "sl_wheel_objlayout.h"         /* the open wheel's objective list */
#include <SDL2/SDL.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static SDL_Window *win;
static SDL_GLContext ctx;

/* ---- B-124, retired to a diagnostic arm by B-125.
 *
 * Surface's dome is authored as TWO opposite-wound skins of the same quads -
 * a shaded interior pass, then a white exterior pass - same matrices (clip
 * rows bitwise identical at every shared vertex), z-compare and z-write on
 * both, no decal. Honouring their cull bits mis-culls one mirrored half
 * (measured: SL_CULL=1 and =2 each solve one half and break the other, the
 * same mixed-winding wall B-114 hit at Dam), so on hardware the passes are
 * resolved by DEPTH: the later (white) pass passes the RDP's tolerant
 * compare and wins - a mostly white dome outside, the marble inside, dark
 * only where the white skin is absent (the observatory slit).
 *
 * B-124 read that as "the RDP's coarse z quantizes the two skins to the same
 * value" and built this 16-bit offscreen depth attachment to make the tie
 * real. MEASURED WRONG at playtest mark 20260912-230216-001: the two skins'
 * depths differ by +1.8, +3.0 and +1.8 sixteen-bit buckets at three of the
 * four quad centres around the crosshair (the quads are not planar and the
 * passes triangulate them on opposite diagonals), so no storage precision
 * makes them ties. 16 bits turned the 24-bit gores into a lattice of dark
 * dashes along the bucket contours - the residual hash rejected in playtest -
 * and an offline rasterization of the mark's own vertex data reproduces
 * that lattice at 84% pixel agreement (24-bit: 45%). What resolves the
 * skins on hardware is the RDP compare's slope-proportional TOLERANCE, not
 * its storage width; that is now emulated for authored redraws in
 * sl_gfx_dl.c (B-125), and the scene renders to the window's native 24-bit
 * buffer again - with a stencil plane, which the redraw path needs.
 *
 * SL_Z_QUANT=1 re-creates the 16-bit FBO as an A/B arm: it reproduces the
 * B-124 lattice on demand (no stencil plane there, so the redraw path is
 * inert under it by construction). Any creation failure falls back to the
 * window, reported, never fatal. */
typedef void   (APIENTRY *sl_pfn_GenFramebuffers)(GLsizei, GLuint *);
typedef void   (APIENTRY *sl_pfn_BindFramebuffer)(GLenum, GLuint);
typedef void   (APIENTRY *sl_pfn_GenRenderbuffers)(GLsizei, GLuint *);
typedef void   (APIENTRY *sl_pfn_BindRenderbuffer)(GLenum, GLuint);
typedef void   (APIENTRY *sl_pfn_RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
typedef void   (APIENTRY *sl_pfn_FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
typedef GLenum (APIENTRY *sl_pfn_CheckFramebufferStatus)(GLenum);
typedef void   (APIENTRY *sl_pfn_BlitFramebuffer)(GLint, GLint, GLint, GLint,
                                                  GLint, GLint, GLint, GLint,
                                                  GLbitfield, GLenum);
#define SL_GL_FRAMEBUFFER          0x8D40u
#define SL_GL_READ_FRAMEBUFFER     0x8CA8u
#define SL_GL_DRAW_FRAMEBUFFER     0x8CA9u
#define SL_GL_RENDERBUFFER         0x8D41u
#define SL_GL_COLOR_ATTACHMENT0    0x8CE0u
#define SL_GL_DEPTH_ATTACHMENT     0x8D00u
#define SL_GL_FRAMEBUFFER_COMPLETE 0x8CD5u
#define SL_GL_RGBA8                0x8058u
#define SL_GL_DEPTH_COMPONENT16    0x81A5u

static GLuint sl_fbo, sl_fbo_color, sl_fbo_depth;
static int    sl_fbo_w, sl_fbo_h;
static int    s_window_pinned;            /* SL_WINDOW_POS given: no re-centring (#45) */
static int    s_diagnostic_hidden;         /* SL_WINDOW_HIDDEN=1: exercise GL without desktop UI */
static sl_pfn_BindFramebuffer sl_BindFramebuffer;
static sl_pfn_BlitFramebuffer sl_BlitFramebuffer;

/* ---- #52: the PC display modes' backend state ---------------------------
 *
 * s_launch_w / _h   the launcher's initial window (SL_WINDOW_SIZE, else the
 *                   compiled 640x480) - what a windowed client falls back to
 *                   when no height was chosen or the chosen one is not
 *                   offered: the accepted launch, bit for bit.
 * s_windowed_w / _h the windowed client size to RETURN to from a fullscreen
 *                   mode (the last one the window had while windowed; the
 *                   launcher's at first), so leaving BORDERLESS / FULLSCREEN
 *                   restores the window the player left, never the desktop.
 * s_app_*           what the last apply established, so the per-frame check
 *                   costs one comparison and a frame never mixes two states.
 * s_display         the SDL display the window is on, whose mode list and
 *                   desktop size sl_window.c holds; re-read at every apply. */
static int s_launch_w, s_launch_h;
static int s_windowed_w, s_windowed_h;
static int s_app_mode = -1, s_app_aspect = -1;
static int s_display = -1;

static void sdl_apply_display(int at_init);

static void sl_fbo16_create(int w, int h)
{
    sl_pfn_GenFramebuffers         GenFramebuffers;
    sl_pfn_GenRenderbuffers        GenRenderbuffers;
    sl_pfn_BindRenderbuffer        BindRenderbuffer;
    sl_pfn_RenderbufferStorage     RenderbufferStorage;
    sl_pfn_FramebufferRenderbuffer FramebufferRenderbuffer;
    sl_pfn_CheckFramebufferStatus  CheckFramebufferStatus;
    const char *zq = getenv("SL_Z_QUANT");

    /* B-125: OFF unless asked for. The default frame renders to the window
     * (24-bit depth + 8-bit stencil, requested at context creation). */
    if (!(zq != NULL && *zq == '1' && zq[1] == '\0')) return;
    fprintf(stderr, "sightline gfx: SL_Z_QUANT=1 - B-124 16-bit offscreen"
                    " depth arm requested (diagnostic; no stencil plane, so"
                    " the B-125 redraw path is inert under it)\n");
    GenFramebuffers         = (sl_pfn_GenFramebuffers)         SDL_GL_GetProcAddress("glGenFramebuffers");
    sl_BindFramebuffer      = (sl_pfn_BindFramebuffer)         SDL_GL_GetProcAddress("glBindFramebuffer");
    GenRenderbuffers        = (sl_pfn_GenRenderbuffers)        SDL_GL_GetProcAddress("glGenRenderbuffers");
    BindRenderbuffer        = (sl_pfn_BindRenderbuffer)        SDL_GL_GetProcAddress("glBindRenderbuffer");
    RenderbufferStorage     = (sl_pfn_RenderbufferStorage)     SDL_GL_GetProcAddress("glRenderbufferStorage");
    FramebufferRenderbuffer = (sl_pfn_FramebufferRenderbuffer) SDL_GL_GetProcAddress("glFramebufferRenderbuffer");
    CheckFramebufferStatus  = (sl_pfn_CheckFramebufferStatus)  SDL_GL_GetProcAddress("glCheckFramebufferStatus");
    sl_BlitFramebuffer      = (sl_pfn_BlitFramebuffer)         SDL_GL_GetProcAddress("glBlitFramebuffer");
    if (!GenFramebuffers || !sl_BindFramebuffer || !GenRenderbuffers
        || !BindRenderbuffer || !RenderbufferStorage
        || !FramebufferRenderbuffer || !CheckFramebufferStatus
        || !sl_BlitFramebuffer) {
        fprintf(stderr, "sightline gfx: FBO entry points unresolved -"
                        " B-124 16-bit depth OFF (window buffer in use)\n");
        sl_BindFramebuffer = NULL;
        return;
    }
    GenFramebuffers(1, &sl_fbo);
    GenRenderbuffers(1, &sl_fbo_color);
    GenRenderbuffers(1, &sl_fbo_depth);
    BindRenderbuffer(SL_GL_RENDERBUFFER, sl_fbo_color);
    RenderbufferStorage(SL_GL_RENDERBUFFER, SL_GL_RGBA8, w, h);
    BindRenderbuffer(SL_GL_RENDERBUFFER, sl_fbo_depth);
    RenderbufferStorage(SL_GL_RENDERBUFFER, SL_GL_DEPTH_COMPONENT16, w, h);
    sl_BindFramebuffer(SL_GL_FRAMEBUFFER, sl_fbo);
    FramebufferRenderbuffer(SL_GL_FRAMEBUFFER, SL_GL_COLOR_ATTACHMENT0,
                            SL_GL_RENDERBUFFER, sl_fbo_color);
    FramebufferRenderbuffer(SL_GL_FRAMEBUFFER, SL_GL_DEPTH_ATTACHMENT,
                            SL_GL_RENDERBUFFER, sl_fbo_depth);
    if (CheckFramebufferStatus(SL_GL_FRAMEBUFFER) != SL_GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "sightline gfx: FBO incomplete - B-124 16-bit depth"
                        " OFF (window buffer in use)\n");
        sl_BindFramebuffer(SL_GL_FRAMEBUFFER, 0);
        sl_BindFramebuffer = NULL;
        sl_fbo = 0;
        return;
    }
    sl_fbo_w = w; sl_fbo_h = h;
    fprintf(stderr, "sightline gfx: B-124 offscreen 16-bit depth ACTIVE"
                    " (%dx%d RGBA8 + DEPTH_COMPONENT16; diagnostic arm)\n",
            w, h);
}

/* ---- SL_GL_DEBUG_DIAG: this backend's half of the GL debug diagnostic ----
 *
 * src/gfx/sl_gfx_gldebug.c holds every decision and makes no SDL or GL call of
 * its own; these six wrappers are the calls. Keeping them here is what lets the
 * diagnostic's logic be driven on a CPU with no driver by
 * tools/profiling/native/test_sl_gfx_gldebug.c - and it keeps the SL_GL_* token
 * for the one GL 3.0 enum involved beside the other locally defined ones above.
 *
 * SL_GL_CONTEXT_FLAGS: mingw32/include/GL/glext.h:897, GL_CONTEXT_FLAGS 0x821E. */
#define SL_GL_CONTEXT_FLAGS 0x821Eu

static int sl_gldebug_sdl_get(int *flags)
{
    return SDL_GL_GetAttribute(SDL_GL_CONTEXT_FLAGS, flags);
}

static int sl_gldebug_sdl_set(int flags)
{
    return SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, flags);
}

/* The context's OWN flags, and whether it would answer at all. A context below
 * GL 3.0 does not know GL_CONTEXT_FLAGS: the query raises GL_INVALID_ENUM and
 * writes nothing, so a zero would be indistinguishable from "asked and told
 * no". The pending-error queue is drained first and the error read after, which
 * is what makes the difference reportable.
 *
 * DRAINING TAKES NO ERROR AWAY FROM ANOTHER READER. A read consumes the state,
 * so that has to be established rather than assumed. Every glGetError reader in
 * this tree brackets its OWN calls and starts from a drained queue of its own:
 * grep -rn 'glGetError' src/ finds them in src/gfx/sl_gfx_sdl.c:1133 and :1519
 * (each preceded by its own "start from clean" drain), src/gfx/sl_gfx_profile.c
 * (:473, the same drain), src/gfx/sl_gfx_bgtf.c and src/gfx/sl_gfx_dl.c
 * (per-call brackets), and nowhere else - no reader anywhere expects to find an
 * error raised before it ran. This drain also happens under the selector only,
 * once, immediately after context creation, before this backend has issued any
 * GL of its own. */
static int sl_gldebug_gl_get(unsigned int *bits)
{
    GLint v = 0;

    while (glGetError() != GL_NO_ERROR) { }
    glGetIntegerv(SL_GL_CONTEXT_FLAGS, &v);
    if (glGetError() != GL_NO_ERROR) return -1;
    *bits = (unsigned int) v;
    return 0;
}

/* ENABLE, THEN PROVE IT. glEnable returns nothing, so the call succeeding is
 * not an observation: a context that does not know the capability raises
 * GL_INVALID_ENUM, and one that accepts the call may still leave the capability
 * off. Both halves are therefore read - glGetError for the first, glIsEnabled
 * (GL 1.0 core, declared at mingw32/include/GL/gl.h:827) for the second - and
 * the codes are kept distinct so the refusal can say which half failed.
 *
 * The error queue is drained before the enable for the reason given above
 * sl_gldebug_gl_get: every glGetError reader in this tree starts from its own
 * drain, so nothing here can take an error away from one of them, and this runs
 * under the selector only. */
static int sl_gldebug_gl_enable_verified(unsigned int cap)
{
    GLboolean on;

    while (glGetError() != GL_NO_ERROR) { }
    glEnable((GLenum) cap);
    if (glGetError() != GL_NO_ERROR) return SL_GLDEBUG_EN_ERROR;
    on = glIsEnabled((GLenum) cap);
    if (glGetError() != GL_NO_ERROR) return SL_GLDEBUG_EN_UNKNOWN;
    return on == GL_TRUE ? SL_GLDEBUG_EN_OK : SL_GLDEBUG_EN_OFF;
}

/* The readback alone, for the re-proof after the callback is bound. Non-zero
 * means the query itself could not be trusted, which is not the same answer as
 * "off" and is not allowed to read like one. */
static int sl_gldebug_gl_is_enabled(unsigned int cap, int *on)
{
    GLboolean v;

    while (glGetError() != GL_NO_ERROR) { }
    v = glIsEnabled((GLenum) cap);
    if (glGetError() != GL_NO_ERROR) return -1;
    *on = (v == GL_TRUE);
    return 0;
}

static void sl_gldebug_gl_disable(unsigned int cap) { glDisable((GLenum) cap); }

static void sl_gldebug_say(const char *line)
{
    fprintf(stderr, "%s\n", line);
}

/* The lookup goes through sl_gl_proc below rather than straight to
 * SDL_GL_GetProcAddress, for its guard: it answers NULL while `ctx` is NULL,
 * so a resolve attempted without a context cannot return a pointer that is
 * only valid against one. On Windows GL entry points are context-specific
 * (https://wiki.libsdl.org/SDL2/SDL_GL_GetProcAddress), which is why the
 * diagnostic resolves per context and caches nothing across one. */
void *sl_gl_proc(const char *name);

static const struct sl_gldebug_host sl_gldebug_platform = {
    sl_gldebug_sdl_get, sl_gldebug_sdl_set, sl_gldebug_gl_get,
    sl_gl_proc, sl_gldebug_gl_enable_verified, sl_gldebug_gl_is_enabled,
    sl_gldebug_gl_disable, sl_gldebug_say
};

static int sdl_init(int w, int h, const char *title)
{
#ifdef SDL_MAIN_HANDLED
    /* We keep our own plain int main(void) rather than SDL2's WinMain shim,
     * so SDL has to be told the main-thread setup it normally does for itself
     * has already happened. Harmless everywhere else; on Windows SDL_Init
     * refuses to proceed without it. See docs/decisions/windows-sdl-main.md */
    SDL_SetMainReady();
#endif
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "sightline gfx: SDL_Init failed: %s\n", SDL_GetError());
        return 0;
    }
    /* A no-driver/no-display init reports SUCCESS if SDL has been stubbed out
     * (see tools/native/build.sh) - check rather than trust the return code. */
    if (SDL_GetCurrentVideoDriver() == NULL || SDL_GetNumVideoDisplays() < 1) {
        fprintf(stderr, "sightline gfx: SDL initialised with no video driver - "
                        "is SDL stubbed? falling back to headless\n");
        return 0;
    }
    /* Which BACKEND came up, said once and unconditionally. SDL picks this
     * from SDL_VIDEODRIVER and the environment, and nothing else in the build
     * prints it - the only other SDL_GetCurrentVideoDriver() calls are inside
     * the mouse-confinement messages, which never fire unless the player has
     * already clicked to capture. A round was already lost to not being able
     * to tell from outside which configuration a launch was running (the
     * SL_MOUSE_DX_SIGN episode); this is the same class of ambiguity and the
     * same one-line answer. Permanent, like the mouse-convention banner. */
    fprintf(stderr, "sightline gfx: SDL video driver = %s\n",
            SDL_GetCurrentVideoDriver());

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    /* B-124 (correcting B-123). SDL_GL_DEPTH_SIZE is a MINIMUM: B-123's
     * request for 16 bits was measured INERT - the driver handed back a
     * 24-bit window buffer regardless (the stored centre depth at playtest mark
     * 20260912-222555-001 reads back as an exact multiple of 1/2^24-1, not
     * of 1/2^16-1). B-125 renders the scene here again, at that native
     * depth, and needs a stencil plane beside it: the authored-redraw path
     * in sl_gfx_dl.c marks the pixels its tolerant colour pass won and
     * writes their exact depth through that mark. Both are minimums; the
     * bits actually granted are read back per frame (GL_STENCIL_BITS) and
     * the redraw path stays off when none came. */
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    /* SL_GL_DEBUG_DIAG=1 only. HERE, because a context flag has effect only if
     * it is requested before the window and the context exist
     * (https://wiki.libsdl.org/SDL2/SDL_GL_SetAttribute). Absent or explicitly
     * off this makes no SDL call and prints nothing, so the attributes above
     * and the log below are what they were; armed, it OR-s the debug bit into
     * SDL_GL_CONTEXT_FLAGS and says REQUESTED - a request, never a grant.
     * src/gfx/sl_gfx_gldebug.h documents why a run under this selector is not
     * evidence about a default launch. */
    (void) sl_gldebug_arm(getenv("SL_GL_DEBUG_DIAG"), &sl_gldebug_platform);
    s_launch_w = w; s_launch_h = h;
    s_windowed_w = w; s_windowed_h = h;
    {
        /* SL_WINDOW_POS=x,y (developer): the initial window position, and
         * the window is neither activated when shown nor re-centred by the
         * aspect resize - a capture run can park itself off-screen and take
         * nothing from a desktop in use (the qol10 evidence runs). Absent
         * (every player launch): centred, as before. */
        int px = SDL_WINDOWPOS_CENTERED, py = SDL_WINDOWPOS_CENTERED;
        const char *hidden_env = getenv("SL_WINDOW_HIDDEN");
        Uint32 flags = SDL_WINDOW_OPENGL |
                       (hidden_env != NULL && strcmp(hidden_env, "1") == 0
                        ? SDL_WINDOW_HIDDEN : SDL_WINDOW_SHOWN);
        const char *wp = getenv("SL_WINDOW_POS");
        int mode = sl_window_mode();
        int sw = 0, sh = 0;
        s_diagnostic_hidden = hidden_env != NULL && strcmp(hidden_env, "1") == 0;
        if (s_diagnostic_hidden && mode != SL_WINDOW_WINDOWED) {
            fprintf(stderr, "sightline gfx: hidden diagnostic requires windowed settings; "
                            "refusing a fullscreen transition\n");
            SDL_Quit();
            return 0;
        }
        if (wp != NULL && sscanf(wp, "%d,%d", &px, &py) == 2) {
            s_window_pinned = 1;
            SDL_SetHint(SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN, "1");
        } else {
            px = SDL_WINDOWPOS_CENTERED; py = SDL_WINDOWPOS_CENTERED;
        }
        /* #52: THE WINDOW IS CREATED IN ITS PERSISTED STATE, not flashed
         * through the launcher's. A chosen windowed height (config.ini
         * window_height, one the display offers) is the creation size,
         * at the aspect's width - SL_WINDOW_SIZE then names nothing but
         * the fallback, said out loud so a stale launcher size never
         * silently fights the setting. A fullscreen mode creates the
         * window HIDDEN, sdl_apply_display below takes it to the mode
         * through the one transition path every later change uses, and
         * only then is it shown. With nothing chosen (the default, every
         * config before #52) the flags and the size are exactly the
         * pre-#52 ones: the oracle. The display consulted before a window
         * exists is display 0, where SDL_WINDOWPOS_CENTERED lands; the
         * apply re-reads the display the window actually landed on. */
        if (sl_settings_active() && mode == SL_WINDOW_WINDOWED && sl_window_stored_windowed(&sw, &sh)) {
            struct sl_window_list modes, wl;
            int nm = SDL_GetNumDisplayModes(0), i, n = 0;
            int mw[256], mh[256];
            SDL_DisplayMode dm;
            int tw, th, used;
            for (i = 0; i < nm && n < 256; i++) {
                SDL_DisplayMode m;
                if (SDL_GetDisplayMode(0, i, &m) == 0) { mw[n] = m.w; mh[n] = m.h; n++; }
            }
            if (SDL_GetDesktopDisplayMode(0, &dm) != 0) { dm.w = 0; dm.h = 0; }
            sl_window_list_modes(mw, mh, n, &modes);
            sl_window_list_windowed(&modes, dm.w, dm.h, sl_aspect_active() ? sl_aspect_ratio() : SL_ASPECT_4_3, &wl);
            used = sl_window_pick_windowed(&wl, sh, h, sl_aspect_active() ? sl_aspect_ratio() : SL_ASPECT_4_3, &tw, &th);
            if (used) {
                const char *ws = getenv("SL_WINDOW_SIZE");
                fprintf(stderr, "sightline gfx: config.ini window_height=%d chosen -> the window is created %dx%d"
                                " (the aspect's width); %s%s stands aside as the fallback only\n",
                        sh, tw, th, ws != NULL ? "SL_WINDOW_SIZE=" : "the compiled ", ws != NULL ? ws : "640x480");
                w = tw; h = th;
            } else {
                fprintf(stderr, "sightline gfx: config.ini window_height=%d is not a height display 0 offers"
                                " (desktop %dx%d) -> the launcher's %dx%d (not rewritten)\n",
                        sh, dm.w, dm.h, w, h);
            }
        } else if (sl_settings_active() && mode != SL_WINDOW_WINDOWED) {
            flags = SDL_WINDOW_OPENGL;      /* hidden until the mode is established */
        }
        win = SDL_CreateWindow(title, px, py, w, h, flags);
    }
    if (win == NULL) {
        fprintf(stderr, "sightline gfx: CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 0;
    }
    ctx = SDL_GL_CreateContext(win);
    if (ctx == NULL) {
        fprintf(stderr, "sightline gfx: GL context failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(win); win = NULL;
        SDL_Quit();
        return 0;
    }
    /* SL_GL_DEBUG_DIAG: HERE, because the context now exists and
     * SDL_GL_CreateContext left it current, which is what both the
     * GL_CONTEXT_FLAGS query and a per-context entry-point resolve require. It
     * verifies the flag the driver GRANTED - a request that was declined is
     * reported REFUSED, never ACTIVE - and the messages it then enables cover
     * the rest of this init, the diagnostic FBO arm included. One int test in a
     * launch that did not arm it. */
    (void) sl_gldebug_install(&sl_gldebug_platform);
    /* v0.4: the background pass's GPU vertex program is owned by a context, so
     * a context that has just been created owns none. Dropping the cached
     * answer here is what makes the readiness check run again against THIS
     * context instead of trusting a name that belonged to an earlier one; until
     * it succeeds the background draws its own clip positions, which is the
     * path that ships. The call is cheap and unconditional, so no opt-in
     * ordering can leave a stale program behind. */
    sl_bggpu_invalidate();
    /* v0.4: and the clip prepass candidate's program, uniform locations,
     * resolved entry points and slot BUFFER NAMES, for the same reason and on
     * the same terms - it makes no GL call either, so a context that is
     * already unusable is not called into. The buffer names matter as much as
     * the program here: a name from a dead context must never be bound. */
    sl_bgtf_invalidate();
    /* The skydome pass's attribute and element buffers belong to a context
     * too, so a context that has just been created owns none. It makes no GL
     * call of its own - the names it drops belonged to the context being
     * left, where neither using nor deleting one is legal any more - and the
     * next sky pass creates its buffers against THIS context. Unconditional
     * and cheap: a no-op unless SL_SKY_BATCH armed the path. */
    sl_skybatch_context_invalidate();
    /* And the metric producer's query objects belong to a context too, so a
     * context that has just been created owns none. Unconditional and cheap:
     * a no-op unless SL_RENDER_PROFILE named a destination. */
    sl_gfx_profile_context_invalidate();
    SDL_GL_SetSwapInterval(0);          /* replay sets the pace, not vsync (the #52 VSYNC
                                         * setting is applied below, read back, and
                                         * defaults to exactly this) */
    /* The input layer needs the window itself: holding the pointer takes
     * SDL_SetWindowMouseGrab as well as relative mode (see set_grab in
     * src/platform/sl_input.c), and SDL_GetKeyboardFocus returns NULL in
     * exactly the case where the grab has to be re-asserted. */
    sl_input_live_set_window(win);
    fprintf(stderr, "sightline gfx: SDL window %dx%d, GL \"%s\"\n",
            w, h, (const char *) glGetString(GL_VERSION));
    s_windowed_w = w; s_windowed_h = h;
    /* #52: the persisted mode and vsync, through the one transition path;
     * a window created hidden for a fullscreen mode is shown once it is
     * there (or once the fallback to windowed is). */
    sdl_apply_display(1);
    if (s_diagnostic_hidden) {
        SDL_HideWindow(win);
        fprintf(stderr, "sightline gfx: hidden diagnostic GL window, shown=%d\n",
                !!(SDL_GetWindowFlags(win) & SDL_WINDOW_SHOWN));
    }
    if (!s_diagnostic_hidden && !(SDL_GetWindowFlags(win) & SDL_WINDOW_SHOWN))
        SDL_ShowWindow(win);
    /* A normal player launch should land in front of the desktop. The
     * SL_WINDOW_POS capture path deliberately stays non-activating. */
    if (!s_window_pinned && !s_diagnostic_hidden)
        SDL_RaiseWindow(win);
    {   /* B-125: what the window actually came with. Said once, because the
         * redraw path's stencil pass is gated on it and a silent zero would
         * be the B-123 class of failure (a request the driver ignored). */
        GLint zb = 0, sb = 0;
        glGetIntegerv(GL_DEPTH_BITS, &zb);
        glGetIntegerv(GL_STENCIL_BITS, &sb);
        fprintf(stderr, "sightline gfx: window depth %d bits, stencil %d bits\n",
                (int) zb, (int) sb);
    }
    sl_fbo16_create(w, h);            /* B-124 diagnostic arm, SL_Z_QUANT=1 only;
                                       * falls back to the window on any failure */
    return 1;
}

/* Resolve a GL entry point newer than the <GL/gl.h> this build compiles
 * against.
 *
 * B-045's lesson, in one function: glFogCoordf is GL 1.4, Mesa's header
 * declares only through 1.3, and calling it anyway was an ABI violation -
 * default argument promotion pushed a double where the entry point read a
 * float, so a correct value went in and an unrelated bit pattern came out,
 * with every telemetry reading healthy. -Werror=implicit-function-declaration
 * now catches the CALL; this is how the DECLARATION gets made honestly, with
 * a typedef the caller writes out in full.
 *
 * NULL before the context exists, and NULL when this backend is not the one
 * that came up - so a caller has to have a fallback, and the shader path does. */
void *sl_gl_proc(const char *name);
void *sl_gl_proc(const char *name)
{
    if (ctx == NULL) return NULL;
    return SDL_GL_GetProcAddress(name);
}

/* ---- v0.4 THE AUXILIARY GL CONTEXT, developer diagnostic only -----------
 *
 * The seam the one diagnostic in src/gfx/sl_gfx_bgtf.c needs - five functions
 * over a second, object-sharing GL context on this window - is included here
 * TEXTUALLY rather than written here, so that the same text can be compiled by
 * tools/profiling/native/test_sl_gfx_sdl_aux.c against an SDL whose answers a
 * test chooses. It uses `win` and `ctx` above, which is why it has to be part of
 * this translation unit, and it is included at this point so that `sl_gl_proc`
 * above it and the window state below it read in the order they always did. The
 * include changes no behaviour: the product compiles exactly one copy of this
 * text, with the same statics and the same linkage it had inline.
 *
 * Every contract, every failure semantic and the terminate primitive's
 * justification are documented in the file itself. */
#include "sl_gfx_sdl_aux.inc"

/* #45 / #52. THE WINDOW'S STATE: MODE, SIZE, VSYNC - and the aspect's width.
 *
 * Contract (#45, 2026-09-18): the selected aspect is the SHAPE of the
 * presentation at the CURRENT VERTICAL SIZE - widescreen means a WIDER
 * window at the same height, never a strip inside the old one. So in
 * windowed mode the window's client height is kept and its width becomes
 * height x aspect: 960x720 -> 1280x720 at 16:9 -> 2560x720 at 32:9, live when
 * the setting changes (SDL_SetWindowSize, the same context; the window is
 * re-centred on its display so a wide window does not run off the right
 * edge) and at the first frame from the persisted setting.
 *
 * Precedence: SL_WINDOW_SIZE (play.ps1 -Size) names the INITIAL window - its
 * height is kept, its width stands only while it agrees with the aspect; the
 * aspect wins on the width. At 4:3 with the accepted 960x720 nothing moves,
 * which is what keeps the 4:3 negative control byte-identical. Since #52 a
 * chosen RESOLUTION (config.ini window_height) names the height instead and
 * the launcher's is the fallback, logged when it is stood aside.
 *
 * #52 (2026-09-20): WINDOW MODE, RESOLUTION and VSYNC land here too - this
 * is THE ONE PLACE SDL's window is asked to change, once per frame at the
 * frame reset, and the one place its state is read back. The editors file a
 * request (sl_window.c); this takes it, remembers the working state, asks
 * SDL, reads back, and COMMITS to config.ini only what SDL confirmed -
 * otherwise it restores the working state (and, should that fail too, the
 * safest windowed state) and the file is untouched. Nothing else is told:
 * the renderer reads the window from GL at its next frame reset
 * (sl_gfx_dl.c g_window_vp), the #45 fit derives the content and safe rects
 * from that, the input layer re-reads the size every poll for its
 * confinement rect and the pointer layers read the safe rect back - the
 * pipeline that already existed carries a mode change to every consumer,
 * once, on the next frame. No level reload, no context recreation.
 *
 *   WINDOWED    SDL_SetWindowFullscreen(0), then the client size: the chosen
 *               height (or the one to return to) at the aspect's width.
 *   BORDERLESS  SDL_WINDOW_FULLSCREEN_DESKTOP: the desktop at its own mode,
 *               no mode switch; the fit rule paints the bars.
 *   FULLSCREEN  a real display mode: the chosen pair when the display
 *               offers it, else the desktop's, at the DESKTOP'S refresh rate
 *               (SDL_GetClosestDisplayMode with refresh 0 takes the
 *               display's highest - measured 240 Hz on the reference panel -
 *               which is not what a 60 Hz sim wants driving its swap) -
 *               SDL_SetWindowDisplayMode, then
 *               SDL_SetWindowFullscreen(SDL_WINDOW_FULLSCREEN).
 *   VSYNC       SDL_GL_SetSwapInterval(0 / 1) on the live context, read back
 *               with SDL_GL_GetSwapInterval; a refusal restores the previous
 *               interval and writes nothing. The pacer (sl_ultra_shim.c
 *               sl_pace_frame) keeps setting the VI cadence either way: with
 *               the interval at 1 the swap merely waits for the vblank
 *               inside the frame the pacer already budgets.
 *
 * NOT resized by the aspect: a fullscreen, fullscreen-desktop, maximised or
 * minimised window (the framebuffer cannot be resized - the fit rule in
 * src/platform/sl_display.c applies: a framebuffer wider than the shape is
 * pillarboxed, one narrower keeps the FULL width and letterboxes top and
 * bottom), and the B-124 diagnostic offscreen arm (SL_Z_QUANT=1, whose
 * renderbuffers are sized once at init). A window the player has not been
 * given a way to resize by hand (no SDL_WINDOW_RESIZABLE, as before) stays
 * at the size the settings gave it. */

/* SDL's flags -> the mode. FULLSCREEN_DESKTOP carries the FULLSCREEN bit,
 * so it is tested first. */
static int sdl_read_mode(void)
{
    Uint32 f = SDL_GetWindowFlags(win);
    if ((f & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP) return SL_WINDOW_BORDERLESS;
    if (f & SDL_WINDOW_FULLSCREEN) return SL_WINDOW_FULLSCREEN;
    return SL_WINDOW_WINDOWED;
}

/* The display the window is on: its mode list (deduped and bounded by
 * sl_window.c) and its desktop size, published for the editors' lists and
 * the fallbacks. Re-read at every apply, republished when the display
 * changed (a window dragged to another monitor - the pinned dev window
 * cannot be, but the player's can). Said once per display. */
static void sdl_publish_display(void)
{
    struct sl_window_list modes;
    int mw[256], mh[256];
    SDL_DisplayMode dm;
    int d = SDL_GetWindowDisplayIndex(win), nm, i, n = 0;
    if (d < 0) d = 0;
    if (d == s_display) return;
    s_display = d;
    nm = SDL_GetNumDisplayModes(d);
    for (i = 0; i < nm && n < 256; i++) {
        SDL_DisplayMode m;
        if (SDL_GetDisplayMode(d, i, &m) == 0) { mw[n] = m.w; mh[n] = m.h; n++; }
    }
    if (SDL_GetDesktopDisplayMode(d, &dm) != 0) { dm.w = 0; dm.h = 0; dm.refresh_rate = 0; }
    sl_window_list_modes(mw, mh, n, &modes);
    sl_window_publish_lists(&modes, dm.w, dm.h);
    fprintf(stderr, "sightline gfx: display %d \"%s\": desktop %dx%d@%d, %d modes -> %d sizes (%dx%d .. %dx%d)\n",
            d, SDL_GetDisplayName(d) ? SDL_GetDisplayName(d) : "?", dm.w, dm.h, dm.refresh_rate, nm, modes.n,
            modes.n > 0 ? modes.w[0] : 0, modes.n > 0 ? modes.h[0] : 0,
            modes.n > 0 ? modes.w[modes.n - 1] : 0, modes.n > 0 ? modes.h[modes.n - 1] : 0);
}

/* What SDL says the window IS, published for the editors and said on
 * stderr: the mode from the flags, the client and drawable sizes, the
 * exclusive mode in force, the display, the swap interval read back. */
static void sdl_publish_state(const char *why)
{
    int mode = sdl_read_mode();
    int w = 0, h = 0, dw = 0, dh = 0, mw = 0, mh = 0, mr = 0, vs;
    SDL_DisplayMode m;
    int dk_w = 0, dk_h = 0;
    Uint32 flags = SDL_GetWindowFlags(win);
    SDL_GetWindowSize(win, &w, &h);
    SDL_GL_GetDrawableSize(win, &dw, &dh);
    if (SDL_GetWindowDisplayMode(win, &m) == 0) { mw = m.w; mh = m.h; mr = m.refresh_rate; }
    vs = SDL_GL_GetSwapInterval();
    sl_window_desktop(&dk_w, &dk_h);
    sl_window_publish_state(mode, mode == SL_WINDOW_FULLSCREEN ? mw : w, mode == SL_WINDOW_FULLSCREEN ? mh : h, vs);
    if (why != NULL) {
        /* the exclusive mode is a fact only in FULLSCREEN; elsewhere SDL
         * reports the mode it WOULD use, which is noise */
        if (mode == SL_WINDOW_FULLSCREEN)
            fprintf(stderr, "sightline gfx: display state (%s): mode=%s flags=0x%x client=%dx%d drawable=%dx%d"
                            " fsmode=%dx%d@%d display=%d desktop=%dx%d swap=%d\n",
                    why, sl_window_mode_name(mode), (unsigned) flags, w, h, dw, dh, mw, mh, mr, s_display, dk_w, dk_h, vs);
        else
            fprintf(stderr, "sightline gfx: display state (%s): mode=%s flags=0x%x client=%dx%d drawable=%dx%d"
                            " fsmode=- display=%d desktop=%dx%d swap=%d\n",
                    why, sl_window_mode_name(mode), (unsigned) flags, w, h, dw, dh, s_display, dk_w, dk_h, vs);
    }
}

/* The GL drawable SDL reports against the size the transition asked for.
 * Not redundant with SDL_GetWindowSize: the two are different questions -
 * SDL's own bookkeeping against the client rectangle the OS actually holds
 * (GetClientRect) - and they were MEASURED to disagree (2026-09-20): the
 * parked, never-activated evidence window taken to an exclusive 2560x1440
 * on the 5120x1440 panel had the mode switched and SDL saying 2560x1440
 * while the HWND kept its 5120x1440 client and the drawable with it (an
 * activated player window resizes as asked: measured the same day). A
 * transition whose drawable is not the size asked for is not established,
 * and is restored rather than committed. */
static int sdl_drawable_is(int w, int h)
{
    int dw = 0, dh = 0;
    SDL_GL_GetDrawableSize(win, &dw, &dh);
    if (dw != w || dh != h)
        fprintf(stderr, "sightline gfx: drawable %dx%d is not the %dx%d asked for\n", dw, dh, w, h);
    return dw == w && dh == h;
}

/* One transition to `want` (mode, and the size when one applies). Returns
 * 1 when SDL's read-back matches the target, 0 otherwise - in which case
 * the caller restores. `size_chosen` says the pair came from a request (a
 * fallback taken here is reported, never committed); *out_w / *out_h are
 * the size the mode was asked for (the client, or the exclusive mode). */
static int sdl_transition(int want, int want_w, int want_h, int size_chosen, int aspect,
                          int *out_w, int *out_h, int *fell_back)
{
    int cur = sdl_read_mode();
    int tw = 0, th = 0, ok = 0;
    int d = SDL_GetWindowDisplayIndex(win);
    if (d < 0) d = 0;
    *fell_back = 0;

    if (want == SL_WINDOW_WINDOWED) {
        const struct sl_window_list *wl = sl_window_list_windowed_now();
        int sw = 0, sh = 0, used;
        if (!size_chosen) sl_window_stored_windowed(&sw, &sh);
        else { sw = want_w; sh = want_h; }
        used = sl_window_pick_windowed(wl, sh, s_windowed_h, aspect, &tw, &th);
        if (sh > 0 && !used) {
            *fell_back = 1;
            fprintf(stderr, "sightline gfx: windowed height %d is not one display %d offers -> %dx%d (the window to return to; not rewritten)\n",
                    sh, d, tw, th);
        }
        if (cur != SL_WINDOW_WINDOWED) {
            if (SDL_SetWindowFullscreen(win, 0) != 0)
                fprintf(stderr, "sightline gfx: SDL_SetWindowFullscreen(0) failed: %s\n", SDL_GetError());
        }
        {
            int w = 0, h = 0;
            SDL_GetWindowSize(win, &w, &h);
            if (w != tw || h != th) {
                SDL_SetWindowSize(win, tw, th);
                if (!s_window_pinned)
                    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED_DISPLAY(d), SDL_WINDOWPOS_CENTERED_DISPLAY(d));
            } else if (cur != SL_WINDOW_WINDOWED && !s_window_pinned) {
                SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED_DISPLAY(d), SDL_WINDOWPOS_CENTERED_DISPLAY(d));
            }
            SDL_GetWindowSize(win, &w, &h);
            ok = sdl_read_mode() == SL_WINDOW_WINDOWED && w == tw && h == th && sdl_drawable_is(tw, th);
        }
    } else if (want == SL_WINDOW_BORDERLESS) {
        SDL_Rect b;
        int dnow;
        if (cur != SL_WINDOW_BORDERLESS) {
            if (SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP) != 0)
                fprintf(stderr, "sightline gfx: SDL_SetWindowFullscreen(DESKTOP) failed: %s\n", SDL_GetError());
        }
        dnow = SDL_GetWindowDisplayIndex(win);
        if (dnow < 0) dnow = d;
        if (SDL_GetDisplayBounds(dnow, &b) != 0) { b.w = 0; b.h = 0; }
        SDL_GetWindowSize(win, &tw, &th);
        ok = sdl_read_mode() == SL_WINDOW_BORDERLESS && tw > 0 && th > 0 && tw == b.w && th == b.h && sdl_drawable_is(tw, th);
    } else {
        const struct sl_window_list *ml = sl_window_list_fullscreen();
        SDL_DisplayMode dm, want_m, got_m;
        int sw = 0, sh = 0, used, dk_w = 0, dk_h = 0;
        if (!size_chosen) sl_window_stored_fullscreen(&sw, &sh);
        else { sw = want_w; sh = want_h; }
        sl_window_desktop(&dk_w, &dk_h);
        if (SDL_GetDesktopDisplayMode(d, &dm) != 0) { dm.w = dk_w; dm.h = dk_h; dm.refresh_rate = 0; dm.format = 0; }
        used = sl_window_pick_fullscreen(ml, sw, sh, dm.w, dm.h, &tw, &th);
        if (sw > 0 && sh > 0 && !used) {
            *fell_back = 1;
            fprintf(stderr, "sightline gfx: fullscreen %dx%d is not a mode display %d offers -> the desktop's %dx%d (not rewritten)\n",
                    sw, sh, d, tw, th);
        }
        want_m.format = dm.format; want_m.w = tw; want_m.h = th; want_m.refresh_rate = dm.refresh_rate; want_m.driverdata = NULL;
        if (SDL_GetClosestDisplayMode(d, &want_m, &got_m) == NULL || got_m.w != tw || got_m.h != th) {
            fprintf(stderr, "sightline gfx: no display mode %dx%d on display %d (%s)\n", tw, th, d, SDL_GetError());
            ok = 0;
        } else {
            /* A MODE CHANGE WHILE ALREADY FULLSCREEN GOES THROUGH WINDOWED.
             * Measured 2026-09-20 (SDL 2.32.10, windows driver, an
             * activated on-screen window as much as the parked one):
             * SDL_SetWindowDisplayMode on a window that is already
             * exclusive switches the panel's mode and updates SDL's own
             * size, but the HWND keeps its old client rectangle - 5120x1440
             * under a 2560x1440 mode, the drawable with it (the read-back
             * below caught it and restored). Leaving exclusive fullscreen
             * first and re-entering it at the new mode - the path that
             * establishes the mode at init - sizes the window as asked. */
            if (cur == SL_WINDOW_FULLSCREEN) {
                SDL_DisplayMode have;
                if (SDL_GetWindowDisplayMode(win, &have) == 0 && (have.w != tw || have.h != th)) {
                    if (SDL_SetWindowFullscreen(win, 0) != 0)
                        fprintf(stderr, "sightline gfx: SDL_SetWindowFullscreen(0) before the mode change failed: %s\n", SDL_GetError());
                    cur = SL_WINDOW_WINDOWED;
                }
            }
            if (SDL_SetWindowDisplayMode(win, &got_m) != 0)
                fprintf(stderr, "sightline gfx: SDL_SetWindowDisplayMode(%dx%d@%d) failed: %s\n", got_m.w, got_m.h, got_m.refresh_rate, SDL_GetError());
            if (cur != SL_WINDOW_FULLSCREEN) {
                if (SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN) != 0)
                    fprintf(stderr, "sightline gfx: SDL_SetWindowFullscreen(FULLSCREEN) failed: %s\n", SDL_GetError());
            }
            {
                SDL_DisplayMode m; int w = 0, h = 0;
                SDL_GetWindowSize(win, &w, &h);
                ok = sdl_read_mode() == SL_WINDOW_FULLSCREEN && SDL_GetWindowDisplayMode(win, &m) == 0
                     && m.w == tw && m.h == th && w == tw && h == th && sdl_drawable_is(tw, th);
            }
        }
    }
    *out_w = tw; *out_h = th;
    return ok;
}

static void sdl_apply_display(int at_init)
{
    int aspect = sl_aspect_active() ? sl_aspect_ratio() : SL_ASPECT_4_3;
    int rmode = 0, rw = 0, rh = 0, rvs = 0, req;
    int want_mode, want_w = 0, want_h = 0, size_chosen, vsync_chosen, want_vs;
    int old_mode, old_w = 0, old_h = 0, old_vs;
    int got_w = 0, got_h = 0, fell = 0, ok = 1, vs_ok = 1, vs_now;
    const char *why = NULL;

    if (win == NULL) return;
    req = sl_window_request_take(&rmode, &rw, &rh, &rvs);
    if (!at_init && req == 0 && aspect == s_app_aspect && s_app_mode >= 0)
        return;                                   /* nothing changed */
    sdl_publish_display();

    old_mode = sdl_read_mode();
    old_vs   = SDL_GL_GetSwapInterval();
    SDL_GetWindowSize(win, &old_w, &old_h);
    if (old_mode == SL_WINDOW_WINDOWED && old_w > 0 && old_h > 0) { s_windowed_w = old_w; s_windowed_h = old_h; }

    want_mode    = (req & SL_WINDOW_REQ_MODE)  ? rmode : (at_init ? sl_window_mode() : old_mode);
    size_chosen  = (req & SL_WINDOW_REQ_SIZE)  != 0;
    vsync_chosen = (req & SL_WINDOW_REQ_VSYNC) != 0;
    want_vs      = vsync_chosen ? rvs : (at_init ? sl_vsync() : old_vs);
    if (size_chosen) { want_w = rw; want_h = rh; }
    if (want_mode == SL_WINDOW_BORDERLESS) size_chosen = 0;   /* the desktop owns it */

    /* The B-124 arm's renderbuffers are sized once: no resizing under it. */
    if (sl_BindFramebuffer != NULL && sl_fbo != 0 && (want_mode != old_mode || size_chosen || aspect != s_app_aspect)) {
        fprintf(stderr, "sightline gfx: display change refused under the SL_Z_QUANT offscreen arm (renderbuffers sized once); the fit rule applies\n");
        want_mode = old_mode; size_chosen = 0;
    }
    /* A maximised or minimised window is not resized by the aspect (#45). */
    if (want_mode == SL_WINDOW_WINDOWED && old_mode == SL_WINDOW_WINDOWED && !size_chosen && req == 0
        && (SDL_GetWindowFlags(win) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) {
        fprintf(stderr, "sightline gfx: aspect %s selected; the window is fixed (flags 0x%x), the fit rule applies\n",
                sl_aspect_name(aspect), (unsigned) SDL_GetWindowFlags(win));
        s_app_aspect = aspect; s_app_mode = old_mode;
        return;
    }

    /* ---- the mode and the size: transition, verify, else restore ------- */
    if (want_mode != old_mode || size_chosen || at_init || aspect != s_app_aspect) {
        int before_w = old_w, before_h = old_h;
        ok = sdl_transition(want_mode, want_w, want_h, size_chosen, aspect, &got_w, &got_h, &fell);
        if (ok) {
            int now_w = 0, now_h = 0;
            SDL_GetWindowSize(win, &now_w, &now_h);
            if (want_mode == SL_WINDOW_WINDOWED && want_mode == old_mode && !size_chosen && req == 0 && (now_w != before_w || now_h != before_h))
                fprintf(stderr, "sightline gfx: aspect %s -> window %dx%d -> %dx%d (height kept, width = height x %s)\n",
                        sl_aspect_name(aspect), before_w, before_h, now_w, now_h, sl_aspect_name(aspect));
            else if (want_mode == SL_WINDOW_WINDOWED && want_mode == old_mode && !size_chosen && req == 0)
                fprintf(stderr, "sightline gfx: aspect %s -> window %dx%d already fits\n", sl_aspect_name(aspect), now_w, now_h);
            else if (want_mode != SL_WINDOW_WINDOWED && want_mode == old_mode && !size_chosen && req == 0)
                fprintf(stderr, "sightline gfx: aspect %s selected; the window is %s (flags 0x%x), the fit rule applies\n",
                        sl_aspect_name(aspect), sl_window_mode_name(want_mode), (unsigned) SDL_GetWindowFlags(win));
            why = at_init ? "init" : "applied";
        } else {
            int rw2 = 0, rh2 = 0, f2 = 0, restored;
            fprintf(stderr, "sightline gfx: %s %dx%d NOT established (SDL reports mode=%s) - restoring %s %dx%d\n",
                    sl_window_mode_name(want_mode), got_w, got_h, sl_window_mode_name(sdl_read_mode()),
                    sl_window_mode_name(old_mode), old_mode == SL_WINDOW_WINDOWED ? s_windowed_w : old_w,
                    old_mode == SL_WINDOW_WINDOWED ? s_windowed_h : old_h);
            restored = sdl_transition(old_mode, old_mode == SL_WINDOW_WINDOWED ? s_windowed_w : old_w,
                                      old_mode == SL_WINDOW_WINDOWED ? s_windowed_h : old_h,
                                      old_mode != SL_WINDOW_BORDERLESS, aspect, &rw2, &rh2, &f2);
            if (!restored) {
                fprintf(stderr, "sightline gfx: restore failed too - falling back to WINDOWED %dx%d (the launcher's)\n",
                        sl_display_window_width(s_launch_h, aspect), s_launch_h);
                SDL_SetWindowFullscreen(win, 0);
                SDL_SetWindowSize(win, sl_display_window_width(s_launch_h, aspect), s_launch_h);
                if (!s_window_pinned)
                    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
            }
            why = "restored";
        }
    }

    /* ---- vsync: the live context's swap interval, read back ------------ */
    if (vsync_chosen || at_init) {
        if (SDL_GL_SetSwapInterval(want_vs) != 0)
            fprintf(stderr, "sightline gfx: SDL_GL_SetSwapInterval(%d) refused: %s\n", want_vs, SDL_GetError());
        vs_now = SDL_GL_GetSwapInterval();
        vs_ok = vs_now == want_vs;
        if (!vs_ok) {
            fprintf(stderr, "sightline gfx: vsync %d asked, swap interval read back %d - keeping %d (nothing written)\n",
                    want_vs, vs_now, old_vs);
            SDL_GL_SetSwapInterval(old_vs);
        } else if (vsync_chosen || want_vs != 0) {
            fprintf(stderr, "sightline gfx: vsync %s (swap interval %d read back)\n", want_vs ? "ON" : "OFF", vs_now);
        }
        if (why == NULL) why = at_init ? "init" : "applied";
    }

    /* ---- commit what SDL confirmed, on a request only ------------------ */
    if (req != 0) {
        int now_mode = sdl_read_mode();
        int now_w = 0, now_h = 0;
        SDL_DisplayMode m;
        SDL_GetWindowSize(win, &now_w, &now_h);
        if (now_mode == SL_WINDOW_FULLSCREEN && SDL_GetWindowDisplayMode(win, &m) == 0) { now_w = m.w; now_h = m.h; }
        sl_window_commit(ok ? now_mode : -1, ok && size_chosen && !fell, now_w, now_h,
                         vsync_chosen && vs_ok, SDL_GL_GetSwapInterval());
        if (!ok)
            fprintf(stderr, "sightline gfx: the request was not committed (config.ini unchanged)\n");
    }

    s_app_mode   = sdl_read_mode();
    s_app_aspect = aspect;
    if (s_app_mode == SL_WINDOW_WINDOWED) SDL_GetWindowSize(win, &s_windowed_w, &s_windowed_h);
    sdl_publish_state(why);
}

static void sdl_begin(void)
{
    /* N64 framebuffer is 320x240; the viewport is set to the window for now. */
    int w, h;
    sdl_apply_display(0);                /* #45 / #52: the selection sets the window */
    /* SL_RENDER_PROFILE: the whole-frame scope opens here - after the display
     * transition, so a mode change is never inside the span, and before the
     * viewport and the clear, which are this frame's first GPU work. Also the
     * point at which a previous frame's GPU result is collected, without
     * waiting. The span reaches to this frame's present and therefore
     * contains the pacing and game work the frame loop runs in between; see
     * sl_gfx_profile.h. A no-op when the producer is off. */
    sl_gfx_profile_frame_begin();
    SDL_GetWindowSize(win, &w, &h);
    /* B-124 arm only: the whole frame - scene, HUD, readbacks - happens
     * inside the 16-bit-depth FBO; sdl_end blits the colour to the window.
     * Re-bound every frame so nothing that unbinds it can leak past a frame. */
    if (sl_BindFramebuffer != NULL && sl_fbo != 0)
        sl_BindFramebuffer(SL_GL_FRAMEBUFFER, sl_fbo);
    glViewport(0, 0, w, h);
    glClearColor(0.05f, 0.06f, 0.09f, 1.0f);
    /* B-125: the stencil plane starts every frame at zero; the redraw path
     * leaves it at zero behind itself, but a frame boundary is the one place
     * that invariant is re-established rather than assumed. */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

/* Capture the frame we just drew, straight out of GL.
 *
 * Every attempt to photograph this window from OUTSIDE has failed: WSLg
 * refuses root capture, Xvfb comes back uniformly black, and an `import`
 * against the window id produced 42 byte-identical PNGs across frames whose
 * content demonstrably changed - a stale compositor surface, not a render.
 *
 * Reading the framebuffer from inside the process sidesteps the compositor
 * entirely: whatever glReadPixels returns is what GL actually rasterised.
 *
 * Off unless SL_SHOT names a path prefix, so the normal path pays nothing.
 * Output is ROM-derived pixels - it defaults under /tmp and must never be
 * committed: no asset or anything derived from one belongs in this
 * repository.
 */
static void sdl_shot(void)
{
    static const char *prefix;
    static int every, checked, seq, by_read, have_shot;
    static unsigned frame, first, last, shot_at;
    int w, h, y, div;
    unsigned char *px;
    char path[512];
    size_t n;
    const char *s;
    FILE *f;

    if (!checked) {
        const char *e;
        checked = 1;
        prefix = getenv("SL_SHOT");
        e = getenv("SL_SHOT_EVERY");
        every = e ? atoi(e) : 60;
        if (every <= 0) every = 60;
        /* SL_SHOT_FIRST/SL_SHOT_LAST bound the capture to a frame window, so
         * SL_SHOT_EVERY=1 around a one-frame artefact does not have to write
         * a gigabyte of frames before it to get there. */
        e = getenv("SL_SHOT_FIRST");
        first = e ? (unsigned) atoi(e) : 0u;
        e = getenv("SL_SHOT_LAST");
        last = e ? (unsigned) atoi(e) : 0xffffffffu;
        /* SL_SHOT_READ_FIRST/LAST window on the INPUT RECORD INDEX instead.
         *
         * B-051. sl_frames_completed() and sl_record_index() are two different
         * counters and they are not proportional: one run ended with
         * sl_frame=10142 against read=7949, so a window expressed in frames
         * lands somewhere else entirely in record terms. A run's marks file is
         * written in RECORD units (sl_input.c calls sl_run_mark with
         * sl_record_index()), so asking for a marked moment in any other unit
         * is a units bug waiting to happen - and it happened, twice, before
         * this existed. Name the moment in the units the mark was recorded in. */
        e = getenv("SL_SHOT_READ_FIRST");
        if (e != NULL) { by_read = 1; first = (unsigned) atoi(e); }
        e = getenv("SL_SHOT_READ_LAST");
        if (e != NULL) { by_read = 1; last = (unsigned) atoi(e); }
    }
    if (prefix == NULL) return;
    {
        /* Windowed on the shim's VI counter, not a local one: that is the
         * number every other log line in the build is stamped with, so a
         * window read off an instrumentation log lands where it was meant to. */
        extern unsigned sl_frames_completed(void);
        extern unsigned sl_record_index(void);
        unsigned f = by_read ? sl_record_index()
                   : (first != 0u || last != 0xffffffffu)
                        ? sl_frames_completed() : frame;
        frame++;
        if (f < first || f > last) return;
        /* "at least `every` since the last capture", NOT "divisible by
         * `every`".
         *
         * B-051. The read counter does not take every value - it advances by
         * two or more per rendered frame - so an exact-divisibility test can
         * step straight over every multiple of the stride and capture NOTHING,
         * silently, while every other counter in the run reads healthy. That
         * happened here with SL_SHOT_EVERY=100 over a read window: zero files,
         * no error. A window that cannot fire is the same class of fault as a
         * gate that cannot fail. */
        if (have_shot && f - shot_at < (unsigned) every) return;
        have_shot = 1;
        shot_at = f;
    }

    SDL_GetWindowSize(win, &w, &h);
    if (w <= 0 || h <= 0) return;
    px = malloc((size_t) w * (size_t) h * 3);
    if (px == NULL) return;

    /* The back buffer is still current: SDL_GL_SwapWindow has not run yet. */
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px);

    /* Build "<prefix>-NNNNN.ppm" by hand rather than with sprintf.
     *
     * sprintf here is NOT libc's: src/sprintf.c defines one and that is the
     * symbol that links (nm shows `T sprintf` in the game's address range).
     * It is a libultra-oriented implementation that produces nothing
     * natively, so the first version of this silently wrote an empty path and
     * fopen("") returned NULL - no file, no error, no output. fprintf is
     * unaffected because the decomp does not define that one. */
    n = 0;
    s = prefix;
    while (*s != '\0' && n < sizeof path - 16) path[n++] = *s++;
    path[n++] = '-';
    for (div = 10000; div > 0; div /= 10)
        path[n++] = (char) ('0' + (seq / div) % 10);
    path[n++] = '.'; path[n++] = 'p'; path[n++] = 'p'; path[n++] = 'm';
    path[n] = '\0';
    seq++;

    f = fopen(path, "wb");
    if (f != NULL) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        /* GL's origin is bottom-left; PPM's is top-left. */
        for (y = h - 1; y >= 0; y--)
            fwrite(px + (size_t) y * (size_t) w * 3, 1, (size_t) w * 3, f);
        fclose(f);
        /* Self-identifying: the filename is a SEQUENCE number, not a frame,
         * so a capture that does not say which moment it is cannot be told
         * from one taken at the wrong moment. Both counters, every time. */
        {
            extern unsigned sl_frames_completed(void);
            extern unsigned sl_record_index(void);
            /* D-023: the game's cloud phase at this moment, so a capture of
             * a moving sky says which phase it shows (sl_world_assets.c). */
            extern int sl_wa_sky_cloud(float *, float *, float *, unsigned *, unsigned *);
            float ph = 0.0f, hh, ee[3];
            unsigned iw, ih;
            int cl = sl_wa_sky_cloud(&ph, &hh, ee, &iw, &ih);
            fprintf(stderr, "sl_shot: %s (%dx%d) at read=%u frame=%u"
                            " (window=%s) cloud phase %s%.3f\n",
                    path, w, h, sl_record_index(), sl_frames_completed(),
                    by_read ? "read" : "frame", cl ? "" : "(no layer) ", (double) ph);
        }
    } else {
        fprintf(stderr, "sl_shot: cannot open %s\n", path);
    }
    free(px);
}


/* ---- LIVE BUG MARK: the framebuffer of the marked frame ------------------
 *
 * The back buffer, straight out of GL, into a 24-bit BMP at a caller-supplied
 * path. Same read-back sdl_shot uses and for the same reason recorded there:
 * every attempt to photograph this window from OUTSIDE failed (WSLg refuses
 * root capture, Xvfb comes back black, and `import` produced 42 byte-identical
 * PNGs across frames whose content demonstrably changed). Whatever
 * glReadPixels returns is what GL actually rasterised.
 *
 * BMP, not PPM: a mark capture has to open with a double-click. The format is
 * bottom-up by definition, which is GL's own row order, so unlike the PPM path
 * there is no flip - only the BGR channel order, which BMP also shares with
 * nothing else here. GL_BGR is not in every <GL/gl.h> this builds against, so
 * the swap is done in the loop rather than asked of the driver.
 *
 * Returns 1 only when a file was written. The caller prints which, and prints
 * "no screenshot" when this returns 0 - a mark that quietly lacks its image
 * would look exactly like a mark whose image was black.
 */
static int sl_mark_shot_bmp(const char *path)
{
    int w = 0, h = 0, x, y, ok = 0;
    unsigned char *px, *row;
    unsigned char hdr[54];
    unsigned rowbytes, datalen, filelen;
    FILE *f;

    if (win == NULL || ctx == NULL || path == NULL) return 0;
    SDL_GetWindowSize(win, &w, &h);
    if (w <= 0 || h <= 0) return 0;

    rowbytes = ((unsigned) w * 3u + 3u) & ~3u;      /* BMP rows are 4-aligned */
    datalen  = rowbytes * (unsigned) h;
    filelen  = 54u + datalen;

    px = malloc((size_t) w * (size_t) h * 3);
    if (px == NULL) return 0;
    row = malloc(rowbytes);
    if (row == NULL) { free(px); return 0; }

    /* The back buffer is still current: SDL_GL_SwapWindow has not run yet. */
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px);

    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = (unsigned char) (filelen        & 0xff);
    hdr[3] = (unsigned char) ((filelen >>  8) & 0xff);
    hdr[4] = (unsigned char) ((filelen >> 16) & 0xff);
    hdr[5] = (unsigned char) ((filelen >> 24) & 0xff);
    hdr[10] = 54;                                    /* pixel data offset */
    hdr[14] = 40;                                    /* BITMAPINFOHEADER  */
    hdr[18] = (unsigned char) ( (unsigned) w        & 0xff);
    hdr[19] = (unsigned char) (((unsigned) w >>  8) & 0xff);
    hdr[20] = (unsigned char) (((unsigned) w >> 16) & 0xff);
    hdr[21] = (unsigned char) (((unsigned) w >> 24) & 0xff);
    hdr[22] = (unsigned char) ( (unsigned) h        & 0xff);
    hdr[23] = (unsigned char) (((unsigned) h >>  8) & 0xff);
    hdr[24] = (unsigned char) (((unsigned) h >> 16) & 0xff);
    hdr[25] = (unsigned char) (((unsigned) h >> 24) & 0xff);
    hdr[26] = 1;                                     /* planes  */
    hdr[28] = 24;                                    /* bpp     */
    hdr[34] = (unsigned char) ( datalen        & 0xff);
    hdr[35] = (unsigned char) ((datalen >>  8) & 0xff);
    hdr[36] = (unsigned char) ((datalen >> 16) & 0xff);
    hdr[37] = (unsigned char) ((datalen >> 24) & 0xff);

    f = fopen(path, "wb");
    if (f != NULL) {
        fwrite(hdr, 1, sizeof hdr, f);
        for (y = 0; y < h; y++) {          /* GL row 0 is the BOTTOM row, and
                                            * so is BMP row 0 - no flip */
            const unsigned char *s = px + (size_t) y * (size_t) w * 3;
            memset(row, 0, rowbytes);
            for (x = 0; x < w; x++) {
                row[x * 3 + 0] = s[x * 3 + 2];
                row[x * 3 + 1] = s[x * 3 + 1];
                row[x * 3 + 2] = s[x * 3 + 0];
            }
            fwrite(row, 1, rowbytes, f);
        }
        fclose(f);
        ok = 1;
        fprintf(stderr, "sl_mark: framebuffer %dx%d -> %s\n", w, h, path);
    } else {
        fprintf(stderr, "sl_mark: cannot open %s\n", path);
    }
    free(row);
    free(px);
    return ok;
}

/* ---- LIVE BUG MARK: what is actually AT the centre pixel -----------------
 *
 * The provenance list says which draws could have painted the centre. This
 * says what the centre pixel IS - and those are different diagnoses that a
 * candidate list alone cannot separate:
 *
 *   sky or clear colour at far depth   nothing was drawn here
 *   opaque world colour at mid depth   geometry drew, and drew wrong
 *   blended colour at mid depth        an effect or alpha surface is on top
 *   a depth discontinuity in the 5x5   the centre is on an edge or a seam
 *
 * OBSERVATIONAL, and it has to be. glReadPixels and glGetIntegerv read; they
 * do not draw, do not touch a texture, a shader, a blend mode or the depth
 * buffer, and this runs after the display-list walk has finished, before the
 * swap, so nothing it does can reach the image being read. GL_PACK_ALIGNMENT
 * is a CLIENT read-back parameter - it affects how pixels are unpacked into
 * our buffer and nothing about rasterisation - and the whole-frame BMP path
 * above has been setting it since the feature shipped.
 *
 * BOUNDED ON PURPOSE. One centre pixel plus a 5x5 neighbourhood: 25 colours
 * and 25 depths. Not a framebuffer dump - a dump nobody reads is not evidence.
 */
static int sl_mark_centre_probe(char *out, int n)
{
    int w = 0, h = 0, cx, cy, x0, y0, bw, bh, i, j, at = 0;
    int depth_bits = 0, stencil_bits = 0;
    unsigned char rgba[5 * 5 * 4];
    float dep[5 * 5];
    int have_depth = 0;
    GLenum err;

    if (win == NULL || ctx == NULL || out == NULL || n < 256) return 0;
    SDL_GetWindowSize(win, &w, &h);
    if (w <= 0 || h <= 0) return 0;

    cx = w / 2;
    cy = h / 2;                       /* GL row order: 0 is the BOTTOM row */
    x0 = cx - 2; y0 = cy - 2;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    bw = (x0 + 5 <= w) ? 5 : (w - x0);
    bh = (y0 + 5 <= h) ? 5 : (h - y0);
    if (bw <= 0 || bh <= 0) return 0;

    memset(rgba, 0, sizeof rgba);
    for (i = 0; i < 25; i++) dep[i] = -1.0f;

    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    while (glGetError() != GL_NO_ERROR) { }         /* start from clean */
    glReadPixels(x0, y0, bw, bh, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    err = glGetError();
    if (err != GL_NO_ERROR) return 0;

    /* The bits GL actually GRANTED to whatever framebuffer is bound (the
     * window, or the B-124 arm's 16-bit FBO) - never the requested attribute,
     * which B-123 showed the driver is free to exceed. */
    {   GLint zb = 0, sb = 0;
        glGetIntegerv(GL_DEPTH_BITS, &zb);
        glGetIntegerv(GL_STENCIL_BITS, &sb);
        depth_bits = (int) zb; stencil_bits = (int) sb;
    }
    glReadPixels(x0, y0, bw, bh, GL_DEPTH_COMPONENT, GL_FLOAT, dep);
    have_depth = (glGetError() == GL_NO_ERROR);

#define PCAT(...)  do {                                                       \
        int k_;                                                               \
        if (at >= n - 1) break;                                               \
        k_ = snprintf(out + at, (size_t) (n - at), __VA_ARGS__);              \
        if (k_ > 0) at += k_;                                                 \
        if (at > n - 1) at = n - 1;                                           \
    } while (0)

    PCAT("[centre-pixel]\n"
         "source              glReadPixels on the marked frame's back buffer,\n"
         "                    taken before SDL_GL_SwapWindow and before any\n"
         "                    other read - the SAME buffer the .bmp holds.\n"
         "framebuffer         %dx%d\n"
         "centre-gl           x=%d y=%d   (GL coords: y counts from the BOTTOM,\n"
         "                    which is also the .bmp's row order)\n"
         "centre-image        x=%d y=%d   (top-left origin, for an image viewer)\n",
         w, h, cx, cy, cx, h - 1 - cy);

    {   /* the centre pixel itself, located within the block that was read */
        int ci = (cy - y0) * bw + (cx - x0);
        if (ci < 0 || ci >= bw * bh) ci = 0;
        PCAT("centre-rgba         %02x %02x %02x %02x   (r g b a, 0-255)\n",
             rgba[ci * 4 + 0], rgba[ci * 4 + 1],
             rgba[ci * 4 + 2], rgba[ci * 4 + 3]);
        PCAT("depth-bits          %d   (granted, GL_DEPTH_BITS of the bound framebuffer)\n"
             "stencil-bits        %d   (granted; the B-125 redraw path needs > 0)\n",
             depth_bits, stencil_bits);
        if (have_depth && depth_bits > 0) {
            double eye = 0.0;
            extern int sl_mark_depth_to_eye(double d, double *eye_out);
            PCAT("centre-depth        %.9f   (window depth, 0 = near plane,"
                 " 1 = far)\n", (double) dep[ci]);
            if (dep[ci] >= 0.999999f)
                PCAT("centre-depth-note   AT OR BEYOND THE FAR PLANE. Nothing wrote\n"
                     "                    depth here: this is cleared background,\n"
                     "                    sky, or a draw with depth write off.\n");
            else if (sl_mark_depth_to_eye((double) dep[ci], &eye))
                PCAT("centre-depth-eye    %.2f  (eye-space distance, through the\n"
                     "                    projection in [renderer])\n", eye);
        } else {
            PCAT("centre-depth        UNAVAILABLE (depth bits = %d, read %s)\n",
                 depth_bits, have_depth ? "succeeded" : "FAILED");
        }
    }

    PCAT("\nneighbourhood       %dx%d around the centre, GL order: the FIRST row\n"
         "                    printed is the BOTTOM row. Bounded on purpose -\n"
         "                    enough to see an edge, not a framebuffer dump.\n",
         bw, bh);
    for (j = bh - 1; j >= 0; j--) {
        PCAT("  rgb  ");
        for (i = 0; i < bw; i++) {
            const unsigned char *p = &rgba[(j * bw + i) * 4];
            PCAT("%02x%02x%02x%02x ", p[0], p[1], p[2], p[3]);
        }
        PCAT("%s\n", (j == cy - y0) ? " <- centre row" : "");
    }
    if (have_depth && depth_bits > 0) {
        float dmin = 2.0f, dmax = -1.0f;
        for (j = bh - 1; j >= 0; j--) {
            PCAT("  z    ");
            for (i = 0; i < bw; i++) {
                float d = dep[j * bw + i];
                if (d < dmin) dmin = d;
                if (d > dmax) dmax = d;
                PCAT("%.6f ", (double) d);
            }
            PCAT("%s\n", (j == cy - y0) ? " <- centre row" : "");
        }
        PCAT("  z-range           %.6f .. %.6f  (spread %.6f - a large spread\n"
             "                    means the centre sits on a depth\n"
             "                    discontinuity: an edge, a seam, or a\n"
             "                    silhouette)\n",
             (double) dmin, (double) dmax, (double) (dmax - dmin));
    }
#undef PCAT
    return at;
}

/* ---- LIVE BUG MARK: the WHOLE depth plane, for off-centre inspection -----
 *
 * The 5x5 above is bounded on purpose and that bound is exactly what a Dam
 * mark with a blue hole AT THE GATE could not answer around: the centre landed
 * on ordinary geometry, so every centre field was true and none of them was
 * about the defect. One full-frame depth read-back makes the mark answerable at
 * any pixel afterwards, with no live session and no reproduction
 * (src/gfx/sl_markpt.h, tools/sightline/markpoint.py).
 *
 * OBSERVATIONAL, on the same terms as the centre probe: glReadPixels and
 * glGetIntegerv read, this runs after the display-list walk has finished and
 * before the swap, and GL_PACK_ALIGNMENT is a client-side read-back parameter.
 * Nothing it does can reach the image it is reading.
 *
 * ARMED ONLY. The caller tests sl_mark_ready() first, so an unmarked frame
 * costs one load of that flag and nothing else - no allocation, no read-back,
 * no GL query. The marked frame pays one w*h*4-byte allocation (8.3 MB at
 * 1920x1080) and one depth read-back, freed as soon as the sidecar is written.
 *
 * THE WINDOW SIZE, deliberately the same source the .bmp uses, so a .bmp pixel
 * and a depth sample at the same index are the same pixel. If the bound
 * framebuffer were ever a different size from the window, both would be
 * misread identically and the correspondence between them would still hold -
 * which is the property a reader depends on.
 */
static float *s_mark_depth;

static void sl_mark_depth_capture(void)
{
    int w = 0, h = 0;
    GLint zb = 0, sb = 0;
    int ok = 0;

    if (win == NULL || ctx == NULL) return;      /* no buffer to read */
    SDL_GetWindowSize(win, &w, &h);
    if (w <= 0 || h <= 0) return;

    glGetIntegerv(GL_DEPTH_BITS, &zb);
    glGetIntegerv(GL_STENCIL_BITS, &sb);

    s_mark_depth = (float *) malloc((size_t) w * (size_t) h * sizeof(float));
    if (s_mark_depth != NULL && zb > 0) {
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        while (glGetError() != GL_NO_ERROR) { }         /* start from clean */
        glReadPixels(0, 0, w, h, GL_DEPTH_COMPONENT, GL_FLOAT, s_mark_depth);
        ok = (glGetError() == GL_NO_ERROR);
    }
    /* A FAILED OR REFUSED READ IS RECORDED AS SUCH. Passing ok = 0 writes no
     * depth chunk at all and flags the sidecar, rather than handing a reader a
     * plane of whatever malloc returned. */
    sl_markpt_set_depth(ok ? s_mark_depth : NULL, w, h,
                        (int) zb, (int) sb, ok);
    if (!ok)
        fprintf(stderr, "sl_mark: full-frame depth read-back unavailable"
                        " (depth bits %d, buffer %s)\n", (int) zb,
                        s_mark_depth != NULL ? "allocated" : "NOT allocated");
}

static void sl_mark_depth_discard(void)
{
    if (s_mark_depth != NULL) {
        free(s_mark_depth);
        s_mark_depth = NULL;
    }
}

/* sl_gfx_hold_present: the next sdl_end skips the colour blit and the swap. */
static int s_hold_present;
void sl_gfx_sdl_hold_present(void);
void sl_gfx_sdl_hold_present(void)
{
    s_hold_present = 1;
}

/* ---- SHOW FPS (#87): the presented-frame counter -------------------------
 *
 * WHAT IS COUNTED. Swaps: sdl_swap below is the only SDL_GL_SwapWindow in
 * the backend, and both presents go through it - the regular one (sdl_end)
 * and every extra presentation frame (sl_gfx_sdl_pres_end). A regular frame
 * held by a cap below the VI rate never reaches it, and neither does
 * anything that is not shown. So the number is what reached the screen,
 * whatever the FRAME RATE row, the VSYNC row or the display allow - not the
 * simulation's frames and not the cap. The time is the swap's return on
 * the performance counter (SDL_GetPerformanceCounter: QueryPerformanceCounter
 * on Windows), and the value is swaps per second over a 0.5 s window
 * (sl_window.c, sl_fps_meter_note), so it changes about twice a second.
 *
 * WHERE IT IS DRAWN. In the window's back buffer just before the swap -
 * after the bug mark's and SL_SHOT's read-backs in sdl_end and after the
 * SL_PRES_LOG hash of an extra frame, and after the B-124 arm's blit to the
 * window - so no capture, hash or trace carries it, and the kept regular
 * frame (copied before the first extra frame) never contains it. Small, in
 * the upper-right corner of the content rect (the selected aspect fitted in
 * the window, sl_gfx_content_rect), scaled by its height (sl_fps_place):
 * clear of the HUD's ammo (lower right), health (left) and the crosshair
 * (centre) at every aspect, and in the side band at a wide one.
 *
 * HOW. Scissored clears of the colour buffer - an opaque dark box, then one
 * clear per run of lit pixels of a 5x7 font - with the scissor, the colour
 * mask and the clear colour pushed and popped around them: no draw call, no
 * program, texture, matrix or blend state, and no glGet (a query can wait
 * on the driver). The display-list interpreter's state caches stay true. No
 * game state, nothing the pump paces by. Off (the default) = one store read
 * per swap and nothing else.
 *
 * SL_FPS_LOG=1 (diagnostic) prints each new value with the window it came
 * from and the draw's CPU time over that window (mean and max per swap). */
/* 5x7 glyphs, one byte per row top to bottom, bit 4 the left column. */
static const unsigned char s_fps_font[][7] = {
    { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E },   /* 0 */
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },   /* 1 */
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F },   /* 2 */
    { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E },   /* 3 */
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 },   /* 4 */
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },   /* 5 */
    { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E },   /* 6 */
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },   /* 7 */
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },   /* 8 */
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C },   /* 9 */
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 },   /* F (10) */
    { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 },   /* P (11) */
    { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E },   /* S (12) */
    { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 },   /* - (13) */
};

static struct sl_fps_meter s_fps;
static int  s_fps_on;                    /* the row was on at the last swap */
static char s_fps_text[12] = "-- FPS";   /* rebuilt when the value changes */

static void sdl_fps_text(int v)
{
    char d[8];
    int n = 0, i = 0;
    if (v < 0) { memcpy(s_fps_text, "-- FPS", 7); return; }
    if (v > 9999) v = 9999;
    do { d[n++] = (char) ('0' + v % 10); v /= 10; } while (v > 0);
    while (n > 0) s_fps_text[i++] = d[--n];
    memcpy(s_fps_text + i, " FPS", 5);
}

static int sdl_fps_glyph(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    return c == 'F' ? 10 : c == 'P' ? 11 : c == 'S' ? 12 : c == '-' ? 13 : -1;
}

static void sdl_fps_draw(void)
{
    int w = 0, h = 0, cx = 0, cy = 0, cw = 0, ch = 0, bx, by, sc, cols, i, r, c;

    SDL_GetWindowSize(win, &w, &h);
    if (w <= 0 || h <= 0) return;
    if (!sl_gfx_content_rect(h, &cx, &cy, &cw, &ch) || cw <= 0 || ch <= 0) {
        cx = 0; cy = 0; cw = w; ch = h;
    }
    cols = (int) strlen(s_fps_text);
    sl_fps_place(cx, cy, cw, ch, cols, 1, &bx, &by, &sc);

    /* Scissored clears of the colour buffer: the box, then one per run of
     * lit glyph pixels in a row. A clear reads only the scissor, the colour
     * mask and the clear colour, so those are all that is set and put back
     * (GL's y runs up from the bottom). */
    glPushAttrib(GL_SCISSOR_BIT | GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glScissor(bx, h - (by + 9 * sc), (cols * SL_FPS_CELL_W + 1) * sc, 9 * sc);
    glClear(GL_COLOR_BUFFER_BIT);
    glClearColor(1.0f, 0.92f, 0.45f, 1.0f);
    for (i = 0; i < cols; i++) {
        int g = sdl_fps_glyph(s_fps_text[i]);
        int gx = bx + (1 + i * SL_FPS_CELL_W) * sc;
        if (g < 0) continue;
        for (r = 0; r < 7; r++) {
            unsigned bits = s_fps_font[g][r];
            int y0 = by + (1 + r) * sc;
            for (c = 0; c < 5; ) {
                int run;
                if (!(bits & (0x10u >> c))) { c++; continue; }
                for (run = c; run < 5 && (bits & (0x10u >> run)); run++) { }
                glScissor(gx + c * sc, h - (y0 + sc), (run - c) * sc, sc);
                glClear(GL_COLOR_BUFFER_BIT);
                c = run;
            }
        }
    }
    glPopAttrib();
}

/* Every present: the counter drawn when the row is on, the swap, and the
 * swap's time noted. */
/* The wheel uses a tiny built-in bitmap alphabet, authored here as 5x7 bit
 * rows: A-Z, 0-9, then '(' ')' '/' '-' '.' '+', then the punctuation the
 * mission objectives' text uses: ',' '\'' ':' '!' '?' '&' '"' ';', then the
 * objective list's bullet (a centred 3x3 square, SL_WOL_BULLET). The
 * GLYPHS are this file's own - no font or asset - but not every string drawn
 * with them is: the objective list's text is the game's (the loaded
 * mission's objective text, sl_wheel_objectives.c), shown as the overlay's
 * glyphs. Which row draws which character is defined once, in
 * sl_wheel_objlayout.c sl_wol_glyph, so the layout that replaces characters
 * without a glyph by '?' and the drawing below cannot disagree. All drawing
 * is isolated after the game frame is complete. Characters outside the set,
 * including the space, leave their cell blank, so the advance is uniform and
 * a label's pixel width is exactly its length times the cell. Lower case is
 * drawn by the callers in upper case. */
static const unsigned char s_wheel_letters[SL_WOL_GLYPHS][7] = {
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
    {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,14}, {17,17,17,31,17,17,17},
    {31,4,4,4,4,4,31},     {7,2,2,2,18,18,12},
    {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
    {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30},  {31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
    {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},    {31,1,2,4,8,16,31},
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
    {14,17,1,2,4,8,31},   {30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2},  {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14},
    {4,8,16,16,16,8,4},    {4,2,1,1,1,2,4},
    {1,1,2,4,8,16,16},     {0,0,0,31,0,0,0},
    {0,0,0,0,0,6,6},       {0,4,4,31,4,4,0},
    {0,0,0,0,12,4,8},      {4,4,8,0,0,0,0},
    {0,12,12,0,12,12,0},   {4,4,4,4,4,0,4},
    {14,17,1,2,4,0,4},     {12,18,20,8,21,18,13},
    {10,10,0,0,0,0,0},     {0,12,12,0,12,4,8},
    {0,0,14,14,14,0,0}     /* the objective list's bullet, SL_WOL_BULLET */
};

/* Cell width and height in pixels at `scale`: the measure every placement
 * below uses, so "does this label fit" is arithmetic rather than a guess. */
#define SL_WHEEL_CELL_W 6
#define SL_WHEEL_CELL_H 7
static int sdl_wheel_text_w(const char *s, int scale)
{
    int n = 0;
    while (s[n] != '\0') n++;
    return n > 0 ? n * SL_WHEEL_CELL_W * scale - scale : 0;
}

static void sdl_wheel_text(float x, float y, const char *s, int scale)
{
    int i, r, c;
    glBegin(GL_QUADS);
    for (i = 0; s[i]; ++i) {
        int g = sl_wol_glyph(s[i]);
        if (g < 0 || g >= SL_WOL_GLYPHS) continue;
        for (r = 0; r < 7; ++r)
            for (c = 0; c < 5; ++c)
                if (s_wheel_letters[g][r] & (16 >> c)) {
                    float x0 = x + (float)(i*6 + c)*scale;
                    float y0 = y + (float)r*scale;
                    glVertex2f(x0, y0);
                    glVertex2f(x0 + scale, y0);
                    glVertex2f(x0 + scale, y0 + scale);
                    glVertex2f(x0, y0 + scale);
                }
    }
    glEnd();
}

/* The AKIMBO slots' paired-guns cue (sl_wheel_objlayout.h), its top-left at
 * (x, y), one pixel per cell, in the current colour - the glyphs' own quads. */
static void sdl_wheel_akimbo_icon(float x, float y)
{
    int r, c;
    glBegin(GL_QUADS);
    for (r = 0; r < SL_WHEEL_AKIMBO_ICON_H; ++r)
        for (c = 0; c < SL_WHEEL_AKIMBO_ICON_W; ++c)
            if (sl_wheel_akimbo_icon[r] & (1u << (SL_WHEEL_AKIMBO_ICON_W - 1 - c))) {
                float x0 = x + (float) c, y0 = y + (float) r;
                glVertex2f(x0, y0);
                glVertex2f(x0 + 1.0f, y0);
                glVertex2f(x0 + 1.0f, y0 + 1.0f);
                glVertex2f(x0, y0 + 1.0f);
            }
    glEnd();
}

/* One label, centred on `cx`, drawn at the largest scale that fits `limit`
 * pixels and clamped inside the window with a margin. CLIPPING IS DECIDED BY
 * ARITHMETIC, not by eye: the glyph grid has a fixed cell, so a label's pixel
 * width is exact and the fit test is exact with it. */
static void sdl_wheel_label(float cx, float y, const char *s, int scale,
                            int w, int limit)
{
    float tw, x;
    if (s == NULL || s[0] == '\0') return;
    while (scale > 1 && sdl_wheel_text_w(s, scale) > limit) scale--;
    tw = (float) sdl_wheel_text_w(s, scale);
    x = cx - tw * 0.5f;
    if (x + tw > (float) w - 8.0f) x = (float) w - 8.0f - tw;
    if (x < 8.0f) x = 8.0f;
    sdl_wheel_text(x, y, s, scale);
}

/* THE ENTRY A SLOT DRAWS, defined once so the label pre-pass and the slice
 * loop below cannot disagree about which name a slot shows. A LEFT-HAND slot
 * draws its PARTNER rather than the weapon its right slot holds - the pair is
 * "that gun, and this one in the other hand" - and is empty when the game
 * offers no partner for what that right slot shows. */
static const sl_weapon_wheel_item *sdl_wheel_slot_item(const sl_wheel_view *v,
                                                       int slot)
{
    int entry = v->slot_entry[slot];
    const sl_weapon_wheel_item *e = entry >= 0 && entry < v->items.count
                                  ? &v->items.items[entry] : NULL;
    if (v->slot_left[slot] >= 0 && v->slot_left[slot] < v->items.count)
        e = &v->items.items[v->slot_left[slot]];
    else if (sl_wheel_slot_hand_of[slot] >= 0)
        e = NULL;
    return e;
}

/* The ammo pair as the hub and the slices show it: magazine and reserve when
 * the magazine is tracked (the right hand's), reserve alone otherwise, and
 * nothing at all for items where a count is meaningless. The magazine is per
 * HAND in the game's own state, so "reserve alone" is an honest gap rather
 * than a zero. */
static void sdl_wheel_ammo_text(char *out, int cap,
                                const sl_weapon_wheel_item *e)
{
    out[0] = '\0';
    if (e == NULL || (e->flags & SL_WHEEL_ITEM_NO_AMMO) != 0) return;
    if (e->clip >= 0 && e->reserve >= 0)
        snprintf(out, (size_t) cap, "%d/%d", (int) e->clip, (int) e->reserve);
    else if (e->reserve >= 0)
        snprintf(out, (size_t) cap, "%d", (int) e->reserve);
}

/* THE HEALTH AND ARMOUR GAUGES, the watch's own, replicated.
 *
 * WHERE THEY COME FROM. src/game/glass2.c hudMakeDamageSegments builds both,
 * and is called with the player's apparent health and armour from
 * src/game/bondview2.c:9336 / :9341 (the in-game gauge) and :3867 / :3870
 * (the watch's, through buildGaugeBarDL). Its geometry, verbatim: 23 radial
 * segments at (int)(142.5 - i * 5) degrees, each between the pairIndex 1 and
 * 0 radii - 4 * 130 * 5 / 5 and 4 * 130 * 6 / 5, a ratio of 1.2 - with the x
 * component NEGATED for one of the two so the pair faces opposite ways.
 * Its colours, verbatim:
 *
 *     armour  r = 96 - cos(a) * 96,  g = 127 - cos(a) * 127, b = 255
 *     health  r = 255,               g = 127 - cos(a) * 127, b = 32 - cos(a) * 32
 *
 * and its fill: the value times 8 is the segment measure, alpha 255 up to it
 * and 48 beyond, with one part-filled segment between; segments 0..9 count
 * double and 10..22 count quarter.
 *
 * WHY REPLICATED RATHER THAN CALLED. The builder emits an N64 display list
 * through the game's own matrices into the player record's vertex buffers,
 * and this overlay is plain GL drawn after the frame is finished - calling it
 * would mean reusing those buffers mid-frame. The two INPUTS are the game's
 * own, published in the snapshot, so the gauges here cannot show a different
 * number from the watch's. */
static void sdl_wheel_gauge(float cx, float cy, float r_in, float r_out,
                            float value, int armour)
{
    float px[24], py[24], qx[24], qy[24], cr[24], cg[24], cb[24], ca[24];
    int i, v8;
    float v = value * 8.0f;
    if (v < 0.0f) v = 0.0f;
    v8 = (int) v;

    for (i = 0; i < 23; ++i) {
        float deg = (float) (int) (142.5f - (float) (i * 5));
        float a = deg * 3.14159265f / 180.0f;
        float s = sinf(a) * (armour ? 1.0f : -1.0f);
        float c = cosf(a);
        int alpha;
        if (i < 10) {
            if (i <= (v8 * 2) - 1) alpha = 255;
            else if (i < (int) (v * 2.0f) && i > (v8 * 2) - 1)
                alpha = (int) ((v - (float) v8) * 207.0f) + 48;
            else alpha = 48;
        } else {
            if ((float) i <= 9.0f + (v - 5.0f) * 4.0f) alpha = 255;
            else if (i <= (int) (((v - 5.0f) * 4.0f) + 0.5f) + 9
                     && i > ((int) (v - 5.0f) * 2) + 8)
                alpha = (int) ((v - (float) v8) * 207.0f) + 48;
            else alpha = 48;
        }
        px[i] = cx + s * r_in;  py[i] = cy - c * r_in;
        qx[i] = cx + s * r_out; qy[i] = cy - c * r_out;
        cr[i] = armour ? (96.0f - c * 96.0f) / 255.0f : 1.0f;
        cg[i] = (127.0f - c * 127.0f) / 255.0f;
        cb[i] = armour ? 1.0f : (32.0f - c * 32.0f) / 255.0f;
        ca[i] = (float) alpha / 255.0f;
    }

    glBegin(GL_QUADS);
    for (i = 0; i < 22; ++i) {
        glColor4f(cr[i], cg[i], cb[i], ca[i]);
        glVertex2f(px[i], py[i]);
        glVertex2f(qx[i], qy[i]);
        glColor4f(cr[i + 1], cg[i + 1], cb[i + 1], ca[i + 1]);
        glVertex2f(qx[i + 1], qy[i + 1]);
        glVertex2f(px[i + 1], py[i + 1]);
    }
    glEnd();
}

/* THE RING.
 *
 * Seven FIXED slots, so the gesture for a class is always the same
 * direction - the property that makes a radial menu faster than a list. The
 * hub names what a release would equip and shows its ammo, and the two
 * gauges above frame the whole thing: health on the left, armour on the
 * right, exactly as the watch arranges them.
 *
 * An empty slot is drawn dark and cannot be selected (the input model hands
 * out -1 for it, so this only has to look the part). A class holding more
 * than its slots show carries "(n/total)", and the highlighted slot cycles
 * through the rest - GoldenEye has no carry limit and nothing a player owns
 * may become unreachable.
 *
 * All geometry here is plain arcs and circles and all text is drawn with the
 * built-in glyph grid above, after the game frame is complete. The STRINGS
 * are the snapshot's: weapon names and the objective list's text come from
 * the game (sl_weapon_wheel.c, sl_wheel_objectives.c); no font, texture or
 * other image is read for the overlay. */
/* The row of control hints under the ring; named once because the objective
 * list's keep-out is measured against it. */
static const char s_wheel_hint[] = "WHEEL OR ARROWS CYCLE - ESC CANCELS";

/* THE MISSION'S OBJECTIVES, while the ring is open: at the upper-left of the
 * game image, one bulleted entry each in the game's order, the full text
 * wrapped onto lines indented under it; white while pending, green with a
 * check mark after the entry's final line when complete, red with a red X
 * there when failed - no title, panel or border. Statuses are the game's own
 * (the snapshot, sl_wheel_objectives.c); where the lines go and how the text
 * wraps is sl_wheel_objlayout.c, which keeps every line clear of what the
 * ring draws - the slices, the gauge arcs, the HEALTH and ARMOUR labels and
 * the hint row - and inside the title-safe margin. The glyph scale is
 * `name_scale`, the one the ring's slot names are drawn at, so the list is
 * never larger than the names. Nothing is drawn with no objectives listed. */
static void sdl_wheel_objectives_draw(const sl_wheel_view *v, int w, int h,
                                      float cx, float cy, float radius,
                                      int name_scale)
{
    static sl_wol_layout L;
    sl_wol_ring ring;
    int content[4], k, have_content;

    have_content = sl_gfx_content_rect(h, &content[0], &content[1],
                                       &content[2], &content[3]);
    sl_wol_ring_from(cx, cy, radius, w, s_wheel_hint, &ring);
    if (!sl_wol_layout_build(&v->items.objectives, w, h,
                             have_content ? content : NULL, &ring, name_scale, &L))
        return;

    for (k = 0; k < L.nlines; k++) {
        const sl_wol_line *r = &L.line[k];
        float s = (float) L.scale;
        if (r->status == SL_WHEEL_OBJ_DONE)        glColor4f(0.42f, 0.95f, 0.45f, 1.0f);
        else if (r->status == SL_WHEEL_OBJ_FAILED) glColor4f(1.0f, 0.33f, 0.28f, 1.0f);
        else if (r->status == SL_WHEEL_OBJ_PENDING) glColor4f(0.96f, 0.96f, 0.96f, 1.0f);
        else                                      glColor4f(0.78f, 0.80f, 0.70f, 1.0f);
        sdl_wheel_text((float) r->x, (float) r->y, r->text, L.scale);
        if (!r->mark) continue;
        {
            /* The mark fills one glyph cell (5 x 7 at scale 1) one cell
             * after the row's text: a check for done, an X for failed, in the
             * row's own colour, drawn as strokes one scale unit wide. */
            float x0 = (float) r->mark_x, y0 = (float) r->y;
            float x1 = x0 + 5.0f * s, y1 = y0 + 7.0f * s;
            glLineWidth(s < 1.5f ? 1.5f : s + 0.5f);
            glBegin(GL_LINES);
            if (r->status == SL_WHEEL_OBJ_DONE) {
                glVertex2f(x0, y0 + 4.0f * s);         glVertex2f(x0 + 2.0f * s, y1);
                glVertex2f(x0 + 2.0f * s, y1);         glVertex2f(x1, y0 + 1.0f * s);
            } else {
                glVertex2f(x0, y0 + 1.0f * s);         glVertex2f(x1, y1);
                glVertex2f(x1, y0 + 1.0f * s);         glVertex2f(x0, y1);
            }
            glEnd();
            glLineWidth(1.0f);
        }
    }
}

static void sdl_weapon_wheel_draw(void)
{
    static sl_wheel_view v;
    int w, h, i, j, slot_limit, hub_limit, name_scale;
    float cx, cy, radius;
    const float tau = 6.283185307f;
    char line[32];

    if (!sl_input_weapon_wheel_get(&v))
        return;
    SDL_GL_GetDrawableSize(win, &w, &h);
    if (w < 320 || h < 240) return;
    cx = w * 0.5f; cy = h * 0.5f;
    /* The gauges reach 1.27 radii and the hint row 1.31, so the radius is
     * sized to leave both inside the window at every size the overlay draws
     * at: 1.31 * 0.30 = 0.39 of the shorter side, from its centre. One
     * definition (sl_wheel_objlayout.c), shared with the pointer and the
     * objective list's keep-out. */
    radius = sl_wheel_radius_px(w, h);
    /* The chord between neighbouring slice centroids: the width a slice's
     * text may take without reaching its neighbour's. */
    slot_limit = sl_wheel_slot_limit_px(radius);
    hub_limit  = (int) (radius * 0.52f);

    /* ONE SCALE FOR EVERY SLOT NAME: the largest at which all seven fit their
     * slice. Shrinking each label on its own made a short name ("KF7") twice
     * the height of a long one in the ring beside it, which reads as emphasis
     * the ring does not mean. The fit test is exact arithmetic over the glyph
     * grid's fixed cell, so the chosen scale clips nothing - and because every
     * label already fits at it, sdl_wheel_label's own shrink never fires. The
     * objective list is drawn at this same scale (sl_wheel_objlayout.c). */
    {
        const char *names[SL_WHEEL_SLOTS];
        for (i = 0; i < SL_WHEEL_SLOTS; ++i) {
            const sl_weapon_wheel_item *e = sdl_wheel_slot_item(&v, i);
            names[i] = e != NULL ? e->name : NULL;
        }
        name_scale = sl_wheel_name_scale(names, SL_WHEEL_SLOTS, slot_limit);
    }

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
    glOrtho(0.0, (double)w, (double)h, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST); glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING); glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(0.0f, 0.0f, 0.0f, 0.58f);
    glBegin(GL_QUADS);
    glVertex2f(0,0); glVertex2f((float)w,0);
    glVertex2f((float)w,(float)h); glVertex2f(0,(float)h);
    glEnd();

    for (i = 0; i < SL_WHEEL_SLOTS; ++i) {
        float angle = (float)i * tau/(float)SL_WHEEL_SLOTS;
        int entry = v.slot_entry[i];
        int picked = v.selected_slot == i;
        /* What is in hand, decided by the input model (sl_input.c
         * wheel_slot_held): a pair marks its AKIMBO slot, not its gun. */
        int held = v.slot_held[i] != 0;
        const sl_weapon_wheel_item *e = sdl_wheel_slot_item(&v, i);
        float sx, sy;

        /* ONLY THE POINTED-AT SLOT WEARS THE SELECTION COLOUR. What is already
         * in hand used to be filled in a dark amber - the selection's own hue
         * - so with the empty hands equipped the MELEE slice sat lit in the
         * same colour as the pointer's and the ring appeared to have two
         * selections at once. The cue it needs is "this is what you have",
         * which is not a choice being offered, so it is a cool lift of the
         * ordinary slice plus the thin outer rim below: readable at a glance,
         * and nothing like the amber. */
        if (e == NULL)        glColor4f(0.05f, 0.06f, 0.08f, 0.72f);
        else if (picked)      glColor4f(0.92f, 0.63f, 0.11f, 0.94f);
        else if (held)        glColor4f(0.16f, 0.20f, 0.27f, 0.93f);
        else                  glColor4f(0.10f, 0.12f, 0.16f, 0.93f);
        glBegin(GL_TRIANGLE_FAN);
        glVertex2f(cx,cy);
        for (j=0; j<=10; ++j) {
            float span = tau/(float)SL_WHEEL_SLOTS;
            float a = angle - span*0.5f + 0.012f
                    + (float)j * (span - 0.024f)/10.0f;
            glVertex2f(cx + sinf(a)*radius, cy - cosf(a)*radius);
        }
        glEnd();

        /* The in-hand rim: a cue that is a SHAPE as well as a colour, so it
         * cannot be mistaken for the selection however the two are rendered.
         * Not drawn on the pointed-at slice, which already says more. */
        if (e != NULL && held && !picked) {
            glColor4f(0.42f, 0.52f, 0.66f, 0.85f);
            glBegin(GL_QUADS);
            for (j=0; j<10; ++j) {
                float span = tau/(float)SL_WHEEL_SLOTS;
                float a0 = angle - span*0.5f + 0.012f
                         + (float)j * (span - 0.024f)/10.0f;
                float a1 = angle - span*0.5f + 0.012f
                         + (float)(j+1) * (span - 0.024f)/10.0f;
                glVertex2f(cx + sinf(a0)*radius*0.935f, cy - cosf(a0)*radius*0.935f);
                glVertex2f(cx + sinf(a0)*radius*0.975f, cy - cosf(a0)*radius*0.975f);
                glVertex2f(cx + sinf(a1)*radius*0.975f, cy - cosf(a1)*radius*0.975f);
                glVertex2f(cx + sinf(a1)*radius*0.935f, cy - cosf(a1)*radius*0.935f);
            }
            glEnd();
        }

        sx = cx + sinf(angle)*radius*0.70f;
        sy = cy - cosf(angle)*radius*0.70f;

        /* The slot's name. Dim, and dimmer still when the slot is empty - an
         * empty slot is visible but plainly unselectable. */
        if (e == NULL)   glColor4f(0.34f, 0.36f, 0.41f, 1.0f);
        else if (picked) glColor4f(0.12f, 0.10f, 0.04f, 1.0f);
        else             glColor4f(0.62f, 0.66f, 0.74f, 1.0f);
        /* An AKIMBO slot carries the paired-guns cue left of its label when
         * the two fit the slice chord together (sl_wheel_akimbo_layout, exact
         * arithmetic: every size from 640 x 480 up); below that the word is
         * drawn alone. The icon's six rows sit inside the label's seven. */
        {
            float label_cx = sx, icon_x;
            if (sl_wheel_slot_hand_of[i] >= 0
                && sl_wheel_akimbo_layout(sx, sl_wheel_slot_label[i], slot_limit,
                                          &icon_x, &label_cx))
                sdl_wheel_akimbo_icon(icon_x, sy - 23.0f);
            sdl_wheel_label(label_cx, sy - 24.0f, sl_wheel_slot_label[i], 1,
                            w, slot_limit);
        }
        if (e == NULL) {
            /* An AKIMBO slot is empty when the game offers no partner for
             * the gun beside it (or that slot shows none); say so in the
             * name row rather than leaving a blank that reads as missing. */
            if (sl_wheel_slot_hand_of[i] >= 0)
                sdl_wheel_label(sx, sy - 12.0f, "NO PAIR", 1, w, slot_limit);
            continue;
        }

        /* The three text rows of a slot never overlap: the glyph grid is
         * SL_WHEEL_CELL_H tall times its scale, so a name at the largest scale
         * the ring uses (2) occupies sy-12 .. sy+2 and the two scale-1 rows
         * below start past it; a smaller common scale only widens the gap. */
        glColor4f(picked ? 0.05f : 0.95f, picked ? 0.04f : 0.92f,
                  picked ? 0.02f : 0.76f, 1.0f);
        sdl_wheel_label(sx, sy - 12.0f, e->name, name_scale, w, slot_limit);

        sdl_wheel_ammo_text(line, (int) sizeof line, e);
        if (line[0] != '\0') {
            glColor4f(picked ? 0.14f : 0.78f, picked ? 0.11f : 0.82f,
                      picked ? 0.04f : 0.60f, 1.0f);
            sdl_wheel_label(sx, sy + 5.0f, line, 1, w, slot_limit);
        }
        if (v.slot_total[i] > 1) {
            snprintf(line, sizeof line, "(%d/%d)",
                     (int) v.slot_pos[i], (int) v.slot_total[i]);
            glColor4f(picked ? 0.14f : 0.66f, picked ? 0.11f : 0.70f,
                      picked ? 0.04f : 0.80f, 1.0f);
            sdl_wheel_label(sx, sy + 15.0f, line, 1, w, slot_limit);
        }

    }

    /* The hub: it keeps the pointer clear of the slices and carries the one
     * description of what a release would do. */
    glColor4f(0.02f, 0.03f, 0.05f, 0.98f);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(cx,cy);
    for (j=0; j<=32; ++j) {
        float a = (float)j*tau/32.0f;
        glVertex2f(cx + sinf(a)*radius*0.30f,
                   cy - cosf(a)*radius*0.30f);
    }
    glEnd();
    {
        const sl_weapon_wheel_item *e =
            v.highlight_entry >= 0 && v.highlight_entry < v.items.count
          ? &v.items.items[v.highlight_entry] : NULL;
        const sl_weapon_wheel_item *l = NULL;
        int equips = v.selected_slot >= 0
                  && v.slot_entry[v.selected_slot] >= 0;
        char pair[SL_WHEEL_NAME_BYTES * 2 + 4];
        if (v.selected_slot >= 0 && v.slot_left[v.selected_slot] >= 0
            && v.slot_left[v.selected_slot] < v.items.count)
            l = &v.items.items[v.slot_left[v.selected_slot]];
        else if (v.selected_slot < 0 && v.items.current_left != 0) {
            /* In the hub the description is what is in hand, so a pair in
             * hand reads as the pair. */
            for (j = 0; j < v.items.count; ++j)
                if (v.items.items[j].item == v.items.current_left) {
                    l = &v.items.items[j];
                    break;
                }
        }
        glColor4f(1.0f, 0.91f, 0.60f, 1.0f);
        if (e != NULL && l != NULL) {
            /* A pair reads as one selection: both names, then both counts. */
            snprintf(pair, sizeof pair, "%s + %s", e->name, l->name);
            /* Two names do not fit the hub, so the pair is allowed the width
             * of the ring; it is drawn over the hub's own disc, which is
             * empty, and the fit test still keeps it inside the window. */
            sdl_wheel_label(cx, cy - 14.0f, pair, 2, w, (int) (radius * 1.7f));
        } else {
            sdl_wheel_label(cx, cy - 14.0f, e != NULL ? e->name : "EMPTY",
                            2, w, hub_limit);
        }
        sdl_wheel_ammo_text(line, (int) sizeof line, e);
        if (l != NULL) {
            char second[32];
            sdl_wheel_ammo_text(second, (int) sizeof second, l);
            if (line[0] != '\0' && second[0] != '\0') {
                size_t at = strlen(line);
                snprintf(line + at, sizeof line - at, " + %s", second);
            } else if (line[0] == '\0') {
                snprintf(line, sizeof line, "%s", second);
            }
        }
        if (line[0] != '\0') {
            glColor4f(0.86f, 0.90f, 0.70f, 1.0f);
            sdl_wheel_label(cx, cy + 2.0f, line, 2, w, hub_limit);
        }
        glColor4f(1.0f, 0.82f, 0.27f, 1.0f);
        {
            /* A pair says so in words too, when the hub has the width for
             * it (exact arithmetic over the glyph cell). */
            const char *verb = equips ? "EQUIP" : "KEEP";
            if (equips && l != NULL
                && sdl_wheel_text_w("EQUIP AKIMBO", 1) <= hub_limit)
                verb = "EQUIP AKIMBO";
            sdl_wheel_label(cx, cy + 18.0f, verb, 1, w, hub_limit);
        }

        /* WHAT A STEP WOULD REACH, faintly, under the hub - so a long cycle
         * (every gun a player owns, which under All Guns is twenty-two of
         * them) reads as a list being walked rather than a name that
         * changes. In the hub rather than beside the slice, because a slice
         * already carries four rows and a fifth would land on its
         * neighbour's. */
        glColor4f(0.66f, 0.68f, 0.60f, 0.85f);
        if (v.prev_entry >= 0 && v.prev_entry < v.items.count) {
            snprintf(line, sizeof line, "PREV %s",
                     v.items.items[v.prev_entry].name);
            sdl_wheel_label(cx, cy + 31.0f, line, 1, w, (int) (radius * 0.72f));
        }
        if (v.next_entry >= 0 && v.next_entry < v.items.count) {
            snprintf(line, sizeof line, "NEXT %s",
                     v.items.items[v.next_entry].name);
            sdl_wheel_label(cx, cy + 43.0f, line, 1, w, (int) (radius * 0.72f));
        }
    }

    /* THE GAUGES, framing the ring: health on the left, armour on the right,
     * the side each takes on the watch. Outside every slice and inside the
     * hint row below, so neither a slot label nor the hub is touched. */
    sdl_wheel_gauge(cx, cy, radius * 1.06f, radius * 1.27f, v.items.health, 0);
    sdl_wheel_gauge(cx, cy, radius * 1.06f, radius * 1.27f, v.items.armour, 1);
    glColor4f(0.74f, 0.30f, 0.26f, 1.0f);
    sdl_wheel_label(cx - radius * 1.17f, cy + radius * 0.98f, "HEALTH", 1,
                    w, (int) (radius * 0.6f));
    glColor4f(0.40f, 0.52f, 0.90f, 1.0f);
    sdl_wheel_label(cx + radius * 1.17f, cy + radius * 0.98f, "ARMOUR", 1,
                    w, (int) (radius * 0.6f));

    glColor4f(0.60f, 0.64f, 0.72f, 1.0f);
    sdl_wheel_label(cx, cy + radius * 1.31f + 6.0f, s_wheel_hint,
                    1, w, w - 24);

    sdl_wheel_objectives_draw(&v, w, h, cx, cy, radius, name_scale);

    /* The pointer itself, last, so nothing covers it. Its units are scaled to
     * the ring (sl_wheel_pointer_px): the rim the input clamps to lands at
     * 0.95 of the radius, on the outer part of every slice. */
    {
        float px, py;
        sl_wheel_pointer_px(v.x, v.y, radius, &px, &py);
        glColor4f(1.0f,0.25f,0.18f,1.0f);
        glBegin(GL_TRIANGLE_FAN);
        glVertex2f(cx + px, cy + py);
        for (j=0; j<=16; ++j) {
            float a=(float)j*tau/16.0f;
            glVertex2f(cx + px + 4.0f*sinf(a), cy + py + 4.0f*cosf(a));
        }
        glEnd();
    }
    glMatrixMode(GL_MODELVIEW); glPopMatrix();
    glMatrixMode(GL_PROJECTION); glPopMatrix();
    glPopAttrib();
}

static void sdl_swap(void)
{
    static int log = -1;
    static double draw_s, draw_max;       /* SL_FPS_LOG: the draw's CPU time over the window */
    int on = sl_show_fps();
    if (log < 0) { const char *e = getenv("SL_FPS_LOG"); log = (e != NULL && *e == '1'); }
    if (on && !s_fps_on) {                /* turned on: a fresh window, "--" until it closes */
        sl_fps_meter_reset(&s_fps);
        sdl_fps_text(-1);
        draw_s = draw_max = 0.0;
    }
    s_fps_on = on;
    if (on) {
        Uint64 c0 = log ? SDL_GetPerformanceCounter() : 0;
        sdl_fps_draw();
        if (log) {
            double d = (double) (SDL_GetPerformanceCounter() - c0) / (double) SDL_GetPerformanceFrequency();
            draw_s += d;
            if (d > draw_max) draw_max = d;
        }
    }
    sdl_weapon_wheel_draw();
    SDL_GL_SwapWindow(win);
    if (on && sl_fps_meter_note(&s_fps, (double) SDL_GetPerformanceCounter()
                                        / (double) SDL_GetPerformanceFrequency())) {
        sdl_fps_text(s_fps.value);
        if (log) {
            fprintf(stderr, "sightline fps: %d presented/s (%u swaps in %.1f ms) draw mean %.4f max %.4f ms\n",
                    s_fps.value, s_fps.count, s_fps.span * 1000.0,
                    s_fps.count ? draw_s * 1000.0 / s_fps.count : 0.0, draw_max * 1000.0);
            draw_s = draw_max = 0.0;
        }
    }
}

static void sdl_end(void)
{
    int hold = s_hold_present;
    s_hold_present = 0;
    /* The MARK, before the swap and before sdl_shot, so the framebuffer it
     * reads back is the one the display-list walk just filled - the same
     * frame the provenance was collected from. A no-op unless F8 armed a
     * capture; see sl_run_mark_full in src/platform/sl_main.c. */
    {
        extern void sl_run_mark_full(int (*shoot)(const char *path),
                                     int (*probe)(char *out, int n));
        extern int  sl_mark_ready(void);
        /* The full depth plane goes in BEFORE the writer runs, because the
         * sidecar is written inside it; the buffer is borrowed for exactly
         * that call and released on the line after. */
        if (sl_mark_ready()) sl_mark_depth_capture();
        sl_run_mark_full(sl_mark_shot_bmp, sl_mark_centre_probe);
        sl_mark_depth_discard();
    }
    sdl_shot();                       /* before the swap: back buffer is live */
    if (hold) {                       /* a cap below the VI rate: not shown */
        /* This frame submitted its GPU work whether or not it is presented,
         * and a scope left open would hold its ring slot and its query
         * objects for the rest of the run. The HELD end: sl_ultra_shim.c
         * notes a regular present only when the swap was not held (1434),
         * so this row belongs to the frame-held series and not to the
         * regular-present grid. */
        sl_gfx_profile_frame_end_held();
        return;
    }
    /* B-124: present the FBO's colour. Blit AFTER every readback above, so
     * the mark/shot instruments read the same rasterization the player sees;
     * bind back to the window so the swap presents it, and sdl_begin re-binds
     * the FBO for the next frame. */
    if (sl_BindFramebuffer != NULL && sl_fbo != 0) {
        sl_BindFramebuffer(SL_GL_READ_FRAMEBUFFER, sl_fbo);
        sl_BindFramebuffer(SL_GL_DRAW_FRAMEBUFFER, 0);
        sl_BlitFramebuffer(0, 0, sl_fbo_w, sl_fbo_h, 0, 0, sl_fbo_w, sl_fbo_h,
                           GL_COLOR_BUFFER_BIT, GL_NEAREST);
        sl_BindFramebuffer(SL_GL_FRAMEBUFFER, 0);
    }
    /* The scope closes with the frame's last submitted GPU work - the present
     * blit above - and before the swap, so the span ends at the present and
     * not after the driver's presentation wait. The frame identity is read
     * here, which is the counter value the regular present is recorded at. */
    sl_gfx_profile_frame_end();
    sdl_swap();
}

/* ---- High-refresh presentation: an extra frame's begin and present ------
 *
 * sdl_begin and sdl_end minus everything that belongs to the REGULAR frame:
 * no display-mode apply (a mode change is taken at the next regular frame),
 * no mark, no shot. The framebuffer, viewport and clear are sdl_begin's, so a
 * re-walk starts from the state the original walk started from. */
int sl_gfx_sdl_presentable(void);
int sl_gfx_sdl_presentable(void)
{
    if (win == NULL) return 0;
    return (SDL_GetWindowFlags(win) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) == 0;
}

void sl_gfx_sdl_pres_begin(void);
void sl_gfx_sdl_pres_begin(void)
{
    int w, h;
    SDL_GetWindowSize(win, &w, &h);
    if (sl_BindFramebuffer != NULL && sl_fbo != 0)
        sl_BindFramebuffer(SL_GL_FRAMEBUFFER, sl_fbo);
    glViewport(0, 0, w, h);
    glClearColor(0.05f, 0.06f, 0.09f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

/* The frame, kept. Before the first extra frame overwrites the back buffer,
 * the regular frame (colour, depth and stencil) is copied to an offscreen
 * framebuffer, and the copy is blitted back for the regular present - a GPU
 * copy in place of a second re-walk of the list. Any failure (entry points
 * missing, an incomplete framebuffer, a GL error on the first copy, the
 * SL_Z_QUANT arm's own FBO in use) turns it off for the run, said once, and
 * the caller re-walks instead, which produces the same image. */
#define SL_GL_DEPTH24_STENCIL8        0x88F0u
#define SL_GL_DEPTH_STENCIL_ATTACHMENT 0x821Au
static GLuint s_keep_fbo, s_keep_rb[2];
static int    s_keep_w, s_keep_h, s_keep_state;   /* 0 untried, 1 working, -1 off */
static sl_pfn_BindFramebuffer s_keep_bind;
static sl_pfn_BlitFramebuffer s_keep_blit;

static int sdl_keep_fail(const char *why)
{
    fprintf(stderr, "sightline pres: kept-frame copy unavailable (%s) - the regular frame is re-walked instead\n", why);
    s_keep_state = -1;
    if (s_keep_bind != NULL) s_keep_bind(SL_GL_FRAMEBUFFER, 0);
    return 0;
}

static int sdl_keep_setup(int w, int h)
{
    static sl_pfn_GenFramebuffers         GenFramebuffers;
    static sl_pfn_GenRenderbuffers        GenRenderbuffers;
    static sl_pfn_BindRenderbuffer        BindRenderbuffer;
    static sl_pfn_RenderbufferStorage     RenderbufferStorage;
    static sl_pfn_FramebufferRenderbuffer FramebufferRenderbuffer;
    static sl_pfn_CheckFramebufferStatus  CheckFramebufferStatus;
    if (GenFramebuffers == NULL) {
        GenFramebuffers         = (sl_pfn_GenFramebuffers)         SDL_GL_GetProcAddress("glGenFramebuffers");
        s_keep_bind             = (sl_pfn_BindFramebuffer)         SDL_GL_GetProcAddress("glBindFramebuffer");
        GenRenderbuffers        = (sl_pfn_GenRenderbuffers)        SDL_GL_GetProcAddress("glGenRenderbuffers");
        BindRenderbuffer        = (sl_pfn_BindRenderbuffer)        SDL_GL_GetProcAddress("glBindRenderbuffer");
        RenderbufferStorage     = (sl_pfn_RenderbufferStorage)     SDL_GL_GetProcAddress("glRenderbufferStorage");
        FramebufferRenderbuffer = (sl_pfn_FramebufferRenderbuffer) SDL_GL_GetProcAddress("glFramebufferRenderbuffer");
        CheckFramebufferStatus  = (sl_pfn_CheckFramebufferStatus)  SDL_GL_GetProcAddress("glCheckFramebufferStatus");
        s_keep_blit             = (sl_pfn_BlitFramebuffer)         SDL_GL_GetProcAddress("glBlitFramebuffer");
        if (!GenFramebuffers || !s_keep_bind || !GenRenderbuffers || !BindRenderbuffer
            || !RenderbufferStorage || !FramebufferRenderbuffer || !CheckFramebufferStatus || !s_keep_blit)
            return sdl_keep_fail("FBO entry points unresolved");
        GenFramebuffers(1, &s_keep_fbo);
        GenRenderbuffers(2, s_keep_rb);
    }
    BindRenderbuffer(SL_GL_RENDERBUFFER, s_keep_rb[0]);
    RenderbufferStorage(SL_GL_RENDERBUFFER, SL_GL_RGBA8, w, h);
    BindRenderbuffer(SL_GL_RENDERBUFFER, s_keep_rb[1]);
    RenderbufferStorage(SL_GL_RENDERBUFFER, SL_GL_DEPTH24_STENCIL8, w, h);
    BindRenderbuffer(SL_GL_RENDERBUFFER, 0);
    s_keep_bind(SL_GL_FRAMEBUFFER, s_keep_fbo);
    FramebufferRenderbuffer(SL_GL_FRAMEBUFFER, SL_GL_COLOR_ATTACHMENT0, SL_GL_RENDERBUFFER, s_keep_rb[0]);
    FramebufferRenderbuffer(SL_GL_FRAMEBUFFER, SL_GL_DEPTH_STENCIL_ATTACHMENT, SL_GL_RENDERBUFFER, s_keep_rb[1]);
    if (CheckFramebufferStatus(SL_GL_FRAMEBUFFER) != SL_GL_FRAMEBUFFER_COMPLETE)
        return sdl_keep_fail("framebuffer incomplete");
    s_keep_bind(SL_GL_FRAMEBUFFER, 0);
    s_keep_w = w; s_keep_h = h;
    return 1;
}

/* Copy the back buffer into the keep framebuffer (src 0) or back (src 1). */
static int sdl_keep_blit(int back)
{
    GLenum e;
    while (glGetError() != GL_NO_ERROR) { }
    glDisable(GL_SCISSOR_TEST);
    s_keep_bind(SL_GL_READ_FRAMEBUFFER, back ? s_keep_fbo : 0);
    s_keep_bind(SL_GL_DRAW_FRAMEBUFFER, back ? 0 : s_keep_fbo);
    s_keep_blit(0, 0, s_keep_w, s_keep_h, 0, 0, s_keep_w, s_keep_h,
                GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    s_keep_bind(SL_GL_FRAMEBUFFER, 0);
    e = glGetError();
    if (e != GL_NO_ERROR) {
        char why[64];
        snprintf(why, sizeof why, "glBlitFramebuffer error 0x%04x", (unsigned) e);
        return sdl_keep_fail(why);
    }
    if (s_keep_state == 0) {
        s_keep_state = 1;
        fprintf(stderr, "sightline pres: kept-frame copy in use (%dx%d colour+depth+stencil)\n", s_keep_w, s_keep_h);
    }
    return 1;
}

int sl_gfx_sdl_keep_frame(void);
int sl_gfx_sdl_keep_frame(void)
{
    int w, h;
    if (s_keep_state < 0 || win == NULL) return 0;
    if (sl_BindFramebuffer != NULL && sl_fbo != 0) return 0;     /* the SL_Z_QUANT arm */
    SDL_GetWindowSize(win, &w, &h);
    if (w <= 0 || h <= 0) return 0;
    if ((w != s_keep_w || h != s_keep_h || s_keep_fbo == 0) && !sdl_keep_setup(w, h)) return 0;
    return sdl_keep_blit(0);
}

int sl_gfx_sdl_restore_frame(void);
int sl_gfx_sdl_restore_frame(void)
{
    if (s_keep_state <= 0) return 0;
    return sdl_keep_blit(1);
}

/* Working, or untried where sl_gfx_sdl_keep_frame would try it (not the
 * SL_Z_QUANT arm's own framebuffer). See sl_gfx_restore_is_copy. */
int sl_gfx_sdl_keep_works(void);
int sl_gfx_sdl_keep_works(void)
{
    if (s_keep_state != 0) return s_keep_state > 0;
    return win != NULL && !(sl_BindFramebuffer != NULL && sl_fbo != 0);
}

/* Diagnostic only (SL_PRES_LOG hash mode, sl_ultra_shim.c): an FNV-1a hash
 * of the back buffer as it is about to be presented, so a log can show that
 * consecutive presented frames differ. A full read-back - it costs
 * milliseconds and is never on an ordinary path. */
unsigned sl_gfx_sdl_backbuffer_hash(void);
unsigned sl_gfx_sdl_backbuffer_hash(void)
{
    static unsigned char *px;
    static size_t cap;
    unsigned h = 2166136261u;
    size_t i, n;
    int w, hh;
    if (win == NULL) return 0;
    SDL_GetWindowSize(win, &w, &hh);
    if (w <= 0 || hh <= 0) return 0;
    n = (size_t) w * (size_t) hh * 3u;
    if (n > cap) {
        unsigned char *p = (unsigned char *) realloc(px, n);
        if (p == NULL) return 0;
        px = p; cap = n;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, hh, GL_RGB, GL_UNSIGNED_BYTE, px);
    for (i = 0; i < n; i++) { h ^= px[i]; h *= 16777619u; }
    return h;
}

void sl_gfx_sdl_pres_end(void);
void sl_gfx_sdl_pres_end(void)
{
    if (sl_BindFramebuffer != NULL && sl_fbo != 0) {
        sl_BindFramebuffer(SL_GL_READ_FRAMEBUFFER, sl_fbo);
        sl_BindFramebuffer(SL_GL_DRAW_FRAMEBUFFER, 0);
        sl_BlitFramebuffer(0, 0, sl_fbo_w, sl_fbo_h, 0, 0, sl_fbo_w, sl_fbo_h,
                           GL_COLOR_BUFFER_BIT, GL_NEAREST);
        sl_BindFramebuffer(SL_GL_FRAMEBUFFER, 0);
    }
    sdl_swap();
}

static int sdl_poll(void)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        /* Closing the window, or Alt+F4, is the quit path and the only one.
         * A 0 return here reaches the frame pump as exit(0). */
        if (e.type == SDL_QUIT)
            return 0;

        /* Escape used to return 0 too, which is why it quit the game. It is
         * now handed to the input layer, which turns it into the N64 button
         * the game already uses to leave wherever the player is: START in
         * play and in the watch (bondview2.c:4839), B in the front end
         * (front.c:2315). Key repeats are dropped - holding Escape must not
         * hammer the pause button. */
        if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE
            && e.key.repeat == 0) {
            sl_input_live_escape();
            continue;
        }

        /* TAB, the same way and for the same reason: an EVENT, so that holding
         * it cannot hammer START. Tab and Escape are now the only PC keys that
         * open or close the watch - Enter used to, which was the defect. */
        if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_TAB
            && e.key.repeat == 0) {
            sl_input_live_start();
            continue;
        }

        /* A click is what takes the pointer. Nothing else does, and nothing
         * here looks at WHERE the click was: SDL only delivers button events
         * for the window that owns the pointer, so arriving at all is the
         * test. See sl_input_live_click. */
        if (e.type == SDL_MOUSEBUTTONDOWN) {
            /* WHICH button and HOW MANY clicks are now passed on. The capture
             * still happens on any button and still ignores where the click
             * was; the two new fields are for the front end's menu confirm,
             * which is left-button only and uses SDL's own `clicks` counter to
             * refuse the second edge of a double click. Both come straight off
             * the event - no timer and no debounce of ours. */
            sl_input_live_click(e.button.button, e.button.clicks);
            continue;
        }

        /* The UP edge, which nothing observed before. It re-arms the next
         * click and clears the mark a menu click leaves, which is what stops
         * the click that started the level from also firing the gun. */
        if (e.type == SDL_MOUSEBUTTONUP) {
            sl_input_live_release(e.button.button);
            continue;
        }

        /* Wheel notches. SDL_MOUSEWHEEL_FLIPPED means the platform already
         * inverted y for "natural" scrolling and expects the app to undo it;
         * unflipping here is what keeps one physical notch upward equal to one
         * menu step upward whatever the desktop is set to. */
        if (e.type == SDL_MOUSEWHEEL) {
            int y = e.wheel.y;
            if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
                y = -y;
            if (y != 0)
                sl_input_live_wheel(y);
            continue;
        }

        /* Controllers arriving and leaving. This drain is the ONLY place they
         * can be seen: it consumes the whole queue every frame, so an input
         * layer that looked for these itself would always find them already
         * gone. The device list genuinely changes while the game runs - a pad
         * plugged in throughout still drops out and returns during SDL's own
         * startup (measured; see sl_input_live_device_change) - so this is
         * what replaces the probe that used to run exactly once. */
        if (e.type == SDL_CONTROLLERDEVICEADDED
            || e.type == SDL_CONTROLLERDEVICEREMOVED) {
            sl_input_live_device_change();
            continue;
        }

        /* Focus, which nothing observed before this: every event but QUIT and
         * Escape was discarded here, so the input layer could not tell a
         * focused window from an alt-tabbed one and would have held the
         * pointer either way. */
        if (e.type == SDL_WINDOWEVENT) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
                sl_input_live_focus(0);
            else if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
                sl_input_live_focus(1);
            /* #52: the size SDL reports after any change - a witness only.
             * Nothing acts on it: the authoritative size is read from the
             * window at the next frame reset (sdl_begin -> glViewport ->
             * sl_gfx_dl.c g_window_vp), which is the one path a mode or
             * resolution change, or a resize the OS makes, all reach. */
            else if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                fprintf(stderr, "sightline gfx: window size changed -> %dx%d (flags 0x%x)\n",
                        (int) e.window.data1, (int) e.window.data2, (unsigned) SDL_GetWindowFlags(win));
        }
    }
    /* Drain first, then sample: SDL_GetKeyboardState and the relative-mouse
     * accumulator are both updated by the pump above, so sampling before it
     * would read the PREVIOUS frame's input. This is once per presented
     * frame, which is the same cadence the recorded stream advances at. */
    sl_input_live_poll();
    return 1;
}

static void sdl_shutdown(void)
{
    sl_input_live_shutdown();          /* drop the pointer grab before SDL_Quit */
    /* v0.4: and the program goes with the context being deleted, so the cached
     * answer must not outlive it. Before the delete, not after: a later walk
     * that found the old name ready would bind a program this process no longer
     * owns. */
    sl_bggpu_invalidate();
    /* v0.4: and the one object the clip prepass candidate OWNS rather than
     * leaves to the context - the neutral-program diagnostic's program
     * (SL_BG_TF_NEUTRAL_PROG). BEFORE the invalidation below and before
     * SDL_GL_DeleteContext, which is the only instant a delete is legal: the
     * owning context is still current here, while the invalidation hook calls no
     * GL by contract and DROPS the name and the resolved entry point, so a
     * delete issued after it would have neither. A launch that created no
     * neutral program pays one integer test.
     *
     * AND THE AUXILIARY-CONTEXT DIAGNOSTIC'S SECOND GL CONTEXT
     * (SL_BG_TF_AUX_EMPTY), released through sl_gl_aux_destroy from inside that
     * same call. This is the right instant for it for a stronger reason than the
     * delete's: the window and the main context must both still exist AND the
     * main context must be current, all three of which are true here and none of
     * which is true after the two calls at the end of this function. A launch
     * that created no auxiliary context pays one pointer test. */
    sl_bgtf_shutdown();
    /* v0.4: the clip prepass candidate, on the same terms - its program and
     * its slot buffers belong to the context being torn down. */
    sl_bgtf_invalidate();
    /* Before SDL_GL_DeleteContext, for the same reason the two calls around
     * it run here: the skydome pass's buffer names can only be DELETED while
     * the context that owns them is current, and this is the last point where
     * that is true. It also prints the pass's counts, if it ran. */
    sl_skybatch_shutdown();
    /* Before SDL_GL_DeleteContext, for the same reason: the metric
     * producer's last availability pass, its pending rows, the deletion of
     * every query name it owns and the close of its CSV all need a current
     * context, and none of them may wait. */
    sl_gfx_profile_shutdown();
    /* SL_GL_DEBUG_DIAG, LAST of the pre-delete steps and still before the
     * delete. Last because every shutdown above it issues GL, and those calls
     * are exactly the ones a debug run wants reported; before the delete
     * because clearing the callback and disabling debug output both need the
     * owning context CURRENT, and after SDL_GL_DeleteContext neither is legal.
     * It clears the callback first and disables afterwards, so no instant
     * exists in which the implementation holds a pointer into a module that has
     * stopped expecting calls. A no-op unless the diagnostic reported ACTIVE.
     *
     * The AUXILIARY context (src/gfx/sl_gfx_sdl_aux.inc, SL_BG_TF_AUX_EMPTY) is
     * deliberately left untouched by this diagnostic: debug output is
     * per-context state and entry points resolved on Windows are
     * context-specific, so nothing installed here is valid there and nothing
     * stale can be inherited. A launch that wants messages from that context
     * would have to install against it, which this diagnostic does not do -
     * it is the MAIN context's. */
    sl_gldebug_shutdown(&sl_gldebug_platform);
    if (ctx) SDL_GL_DeleteContext(ctx);
    if (win) SDL_DestroyWindow(win);
    SDL_Quit();
    ctx = NULL; win = NULL;
}

const struct sl_gfx_backend sl_gfx_sdl = {
    "sdl", sdl_init, sdl_begin, sdl_end, sdl_poll, sdl_shutdown
};
#endif
