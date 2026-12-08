#ifndef SL_WHEEL_OBJLAYOUT_H
#define SL_WHEEL_OBJLAYOUT_H

/* THE OPEN WHEEL'S GEOMETRY, as pure arithmetic with no GL or SDL, so it can
 * be checked without a window: the ring's radius, the pointer that moves
 * across it, and where the objective list goes and how it wraps. The input
 * (sl_input.c wheel_point) moves the pointer through these functions and the
 * renderer (sl_gfx_sdl.c sdl_weapon_wheel_draw) draws the ring, the pointer
 * and the list from them, so the hit test, the drawing and the tests share
 * one set of numbers. */

#include "../native/sl_weapon_wheel.h"

/* ---- the ring and its pointer ---------------------------------------------- */

/* The ring's radius in pixels for a w x h drawable: 0.30 of the shorter side,
 * at most 280 - so the gauges (1.27 radii) and the hint row (1.31) stay
 * inside the window. */
float sl_wheel_radius_px(int w, int h);

/* THE POINTER, in units: one unit per relative mouse count, the rim at
 * SL_WHEEL_POINTER_RIM units in every direction, the hub - the dead zone that
 * means KEEP - inside SL_WHEEL_POINTER_HUB. Drawn, a unit is
 * radius * SL_WHEEL_POINTER_REACH / SL_WHEEL_POINTER_RIM pixels (the reach at
 * most radius - 5), so the rim lands on the outer part of every slice at
 * every window size, the 4-pixel pointer dot inside the slice. */
#define SL_WHEEL_POINTER_RIM    100
#define SL_WHEEL_POINTER_HUB    20
#define SL_WHEEL_POINTER_REACH  0.95f

/* Adds a relative motion and keeps the pointer within the rim, RADIALLY: a
 * point past the rim is pulled straight back toward the hub, so the direction
 * it points - and with it the slot - is the direction moved. Integer
 * arithmetic only. */
void sl_wheel_pointer_move(int *x, int *y, int dx, int dy);

/* The slot the pointer selects: -1 in the hub, else 0..SL_WHEEL_SLOTS-1,
 * seven even sectors clockwise from straight up, sector 0 centred on up. */
int sl_wheel_pointer_slot(int x, int y);

/* The pointer's offset from the ring's centre, in pixels, for `radius`. */
void sl_wheel_pointer_px(int x, int y, float radius, float *ox, float *oy);

/* ---- the objective list ---------------------------------------------------- */

#define SL_WOL_CELL_W      6     /* glyph advance, as sdl_wheel_text */
#define SL_WOL_CELL_H      7     /* glyph height */
#define SL_WOL_LINE_H      10    /* glyph height plus the gap between lines */
#define SL_WOL_OBJ_GAP     4     /* extra space between objectives, at scale 1 */
#define SL_WOL_MAX_LINES   48
#define SL_WOL_LINE_BYTES  96
#define SL_WOL_MIN_COLS    12    /* a line narrower than this many cells is not used: 10 of text */
#define SL_WOL_MAX_COLS    40    /* the longest line, mark included, in cells */
#define SL_WOL_MAX_SCALE   8
#define SL_WOL_GAP         12    /* pixels kept clear of everything the ring draws */
#define SL_WOL_INDENT      2     /* cells before an objective's text: the bullet and a space */

/* The bullet that starts each objective: a glyph of its own (a centred
 * square), stored as a control character no objective text can hold - the
 * reader forwards printable ASCII only. */
#define SL_WOL_BULLET      '\x07'

/* WHAT THE RING OCCUPIES, as sdl_weapon_wheel_draw lays it out around a
 * centre (cx, cy) with `radius`, each shape grown by SL_WOL_GAP:
 *   - the slices and everything drawn on them: a disc of `radius`;
 *   - the two gauges (sdl_wheel_gauge): arcs out to 1.27 radii, from 32 to
 *     142 degrees either side of straight up - kept out as a sector of that
 *     radius over those angles, on each side;
 *   - the labels the ring draws outside its slices: HEALTH and ARMOUR, 1.17
 *     radii either side at 0.98 radii down, and the hint row, centred 1.31
 *     radii down plus 6 - all at scale 1, clamped to x >= 8 and to w - 8 as
 *     sdl_wheel_label clamps them.
 * Rectangles are x y w h, top-left origin. */
typedef struct sl_wol_ring {
    float cx, cy;
    float r_slices;              /* the slices' disc, gap included */
    float r_gauge;               /* the gauges' outer edge, gap included */
    float g_from, g_to;          /* the gauges' angles, radians from straight up, gap included */
    int   nbox;
    int   box[3][4];             /* the labels, gap included */
} sl_wol_ring;

void sl_wol_ring_from(float cx, float cy, float radius, int win_w, const char *hint,
                      sl_wol_ring *out);

/* 1 when the rectangle touches none of the shapes above. */
int sl_wol_rect_clear(const sl_wol_ring *g, int x, int y, int w, int h);

/* One drawn line. `obj` is the objective it belongs to (its index in the
 * list), or -1 for the "+N MORE" overflow line. An objective's first line
 * starts with SL_WOL_BULLET and a space; its other lines start with two
 * spaces, under its text. `status` is the objective's (SL_WHEEL_OBJ_*), or -1
 * for the overflow line. `mark` is set on a done or failed objective's FINAL
 * line, whose mark is drawn in the glyph cell at `mark_x`, one cell after the
 * text. Coordinates are window pixels, top-left origin, of the first cell. */
typedef struct sl_wol_line {
    int  x, y;
    int  obj;
    int  status;
    int  mark;
    int  mark_x;
    char text[SL_WOL_LINE_BYTES];
} sl_wol_line;

typedef struct sl_wol_layout {
    int         shown;           /* 0: draw nothing */
    int         scale;           /* the one glyph scale every line uses */
    int         box[4];          /* the extent of every line and mark; nothing is drawn there but them */
    int         nlines;
    int         listed;          /* objectives given lines */
    int         overflow;        /* objectives counted on the "+N MORE" line */
    int         truncated;       /* the last listed objective's text was cut with "..." */
    sl_wol_line line[SL_WOL_MAX_LINES];
} sl_wol_layout;

/* THE SIZE OF THE RING'S TEXT. Every slot name is drawn at one common
 * scale, SL_WHEEL_NAME_SCALE_MAX (2) or less: the largest at which every
 * name fits its slice's chord, `sl_wheel_slot_limit_px(radius)` pixels wide;
 * 1 when a name does not fit even at 2. `names` holds one entry per slot, NULL
 * for a slot that draws no name. The objective list is drawn at this same
 * scale, so its glyphs are never taller than the names in the ring. */
#define SL_WHEEL_NAME_SCALE_MAX 2
int sl_wheel_slot_limit_px(float radius);
int sl_wheel_name_scale(const char *const names[], int n, int slot_limit);

/* Lay the list out in the upper-left of `content` (the game image, x y w h,
 * top-left origin; NULL means the whole window) inside a title-safe margin of
 * 5% of its shorter side (at least 8 pixels), clear of everything `ring`
 * occupies. Every objective's full text, wrapped at words, in the game's
 * order, at `scale` - the ring's name scale (sl_wheel_name_scale). The whole
 * list when it fits; otherwise as many whole objectives as fit, the rest
 * counted on a "+N MORE" line (only if not even one objective fits whole is
 * its text cut, ending "..."). Only when nothing at all can be placed at
 * `scale` is a smaller scale tried, never a larger one. Nothing is drawn when
 * nothing fits even at scale 1. Returns `out->shown`. */
int sl_wol_layout_build(const sl_wheel_objectives *objs, int win_w, int win_h,
                        const int content[4], const sl_wol_ring *ring, int scale,
                        sl_wol_layout *out);

/* A label's pixel width at `scale`, as sdl_wheel_text_w measures it. */
int sl_wol_text_w(const char *s, int scale);

/* THE AKIMBO SLOTS' PAIRED-GUNS CUE: two pistols back to back, one muzzle
 * each way, SL_WHEEL_AKIMBO_ICON_W x SL_WHEEL_AKIMBO_ICON_H cells at scale 1,
 * drawn left of the slot's label with SL_WHEEL_AKIMBO_GAP pixels between.
 * Row r's bit (ICON_W - 1 - c) set means cell c of that row is drawn. It is a
 * plain bitmap in the overlay's own pixel grid - no texture, font or asset.
 *
 * sl_wheel_akimbo_layout places the pair - icon then label - centred on `sx`
 * as one block, the way sdl_wheel_label centres a label alone, and answers 1
 * with the icon's left edge and the label's new centre. When the block does
 * not fit `slot_limit` (the slice chord) at scale 1 it answers 0: the label
 * is drawn alone, centred on `sx`, exactly as before. The test is arithmetic
 * over the glyph grid's fixed cell, so it is exact at every window size. */
#define SL_WHEEL_AKIMBO_ICON_W 15
#define SL_WHEEL_AKIMBO_ICON_H 6
#define SL_WHEEL_AKIMBO_GAP    4
extern const unsigned short sl_wheel_akimbo_icon[SL_WHEEL_AKIMBO_ICON_H];
int sl_wheel_akimbo_layout(float sx, const char *label, int slot_limit,
                           float *icon_x, float *label_cx);

/* THE OVERLAY ALPHABET, defined once: the row of sl_gfx_sdl.c's glyph table
 * that draws `c`, or -1 for a character with no glyph. The renderer draws
 * through this, and the layout replaces every printable character it would
 * otherwise drop with '?', so a line it returns has a glyph for every
 * character but the space. Row 50 is the bullet. */
#define SL_WOL_GLYPHS 51
int sl_wol_glyph(char c);

#endif
