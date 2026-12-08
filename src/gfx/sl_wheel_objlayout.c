/* THE OPEN WHEEL'S GEOMETRY: the ring's radius, the pointer, and the
 * objective list's placement, size and wrapping. See the header for the
 * contract; this file is plain C with no GL so a test can build it on its own
 * (tools/windows/test-wheel-objectives.c).
 *
 * THE POINTER. One unit per relative mouse count, kept within a rim of
 * SL_WHEEL_POINTER_RIM units by a RADIAL clamp and drawn so the rim lands at
 * 0.95 of the ring's radius. It was clamped to +/-100 on each axis and drawn
 * one unit per pixel: at a 280-pixel ring (1080 rows and up) the pointer
 * stopped 100 pixels out straight up and 141 on a diagonal, inside the slices'
 * inner half, and the per-axis clip bent a far motion's direction toward the
 * nearest corner. The units, the hub and the sector test are unchanged.
 *
 * THE LIST: ONE ENTRY PER OBJECTIVE, IN THE GAME'S ORDER, NOTHING ELSE. Each
 * starts with a bullet; its full text wraps at words onto lines indented under
 * the text, so the next bullet is where the next objective starts; a little
 * extra space separates entries. Pending is white, done green with a check,
 * failed red with an X, the mark one cell after the entry's final line. No
 * title, panel or border. The entries start at the upper-left of the game
 * image - the content rect, which is the 4:3 picture in a pillarboxed window
 * and the whole extended picture at a wide aspect - inset by a title-safe
 * margin of 5% of its shorter side (at least 8 pixels).
 *
 * EACH LINE IS AS WIDE AS THE RING LEAVES IT. The ring is kept out by the
 * shapes it actually draws (sl_wol_ring): the slices' disc, the two gauge
 * arcs, and three labels. Above the wheel a line may run up to
 * SL_WOL_MAX_COLS cells; beside it a line stops where the gauges begin, and
 * the text wraps there.
 *
 * SIZE: THE RING'S OWN NAME SCALE. The list is secondary to the ring, so its
 * glyphs are exactly as tall as the slot names beside it - the one scale
 * sl_wheel_name_scale chooses for all seven (2, or 1 when a name is too long
 * for its slice at 2: 7 or 14 pixel glyphs). The renderer passes that scale
 * in; nothing here derives a size from the screen. The glyphs are a pixel
 * grid, so an integer scale keeps every glyph pixel square and every line the
 * same height. At that scale: every objective whole when the list fits;
 * otherwise as many whole objectives as fit, the rest counted on a closing
 * "+N MORE" line. Only when not even the first objective fits whole is its
 * text cut, ending "...". Lines stay contiguous: the list ends at the first
 * line the ring leaves narrower than SL_WOL_MIN_COLS cells. Only when
 * nothing at all can be placed at the name scale (a small window) is a smaller
 * scale tried - never a larger one - and with nothing placeable at scale 1,
 * nothing is drawn.
 *
 * EVERY CHARACTER DRAWN HAS A GLYPH. The objective text is the game's own,
 * so it can hold printable characters the overlay alphabet lacks; those are
 * drawn as '?' (sl_wol_glyph is the one definition of the alphabet). */
#include "sl_wheel_objlayout.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define SL_WOL_PI 3.14159265f

int sl_wol_glyph(char c)
{
    static const char punct[] = "()/-.+,':!?&\";";
    const char *p;
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= '0' && c <= '9') return 26 + (c - '0');
    if (c == SL_WOL_BULLET) return 50;
    if (c == '\0') return -1;
    p = strchr(punct, c);
    return p != NULL ? 36 + (int) (p - punct) : -1;
}

/* What a character is drawn as: upper case, and '?' for anything printable
 * without a glyph. The space stays a space. */
static char sl_wol_drawn(char c)
{
    if (c >= 'a' && c <= 'z') c = (char) (c - 'a' + 'A');
    if (c == SL_WOL_BULLET) return '?';          /* only the layout writes a bullet */
    if (c == ' ' || sl_wol_glyph(c) >= 0) return c;
    return '?';
}

int sl_wol_text_w(const char *s, int scale)
{
    int n = (int) strlen(s);
    return n > 0 ? n * SL_WOL_CELL_W * scale - scale : 0;
}

int sl_wheel_slot_limit_px(float radius)
{
    /* the chord between neighbouring slice centroids */
    return (int) (radius * 0.55f);
}

int sl_wheel_name_scale(const char *const names[], int n, int slot_limit)
{
    int s = SL_WHEEL_NAME_SCALE_MAX, i;
    for (i = 0; i < n; i++)
        while (names[i] != NULL && s > 1 && sl_wol_text_w(names[i], s) > slot_limit)
            s--;
    return s;
}

/* Two pistols back to back with an empty column between their grips:
 *
 *     #######.#######
 *     #######.#######
 *     ....###.###....
 *     .....##.##.....
 *     .....##.##.....
 *     .....##.##.....
 *
 * Mirror-symmetric, so neither slot's cue points at the other. */
const unsigned short sl_wheel_akimbo_icon[SL_WHEEL_AKIMBO_ICON_H] = {
    0x7F7F, 0x7F7F, 0x0770, 0x0360, 0x0360, 0x0360
};

int sl_wheel_akimbo_layout(float sx, const char *label, int slot_limit,
                           float *icon_x, float *label_cx)
{
    int tw = label != NULL ? sl_wol_text_w(label, 1) : 0;
    int bw = SL_WHEEL_AKIMBO_ICON_W + SL_WHEEL_AKIMBO_GAP + tw;
    float x0;
    if (label_cx != NULL) *label_cx = sx;
    if (icon_x != NULL) *icon_x = sx;
    if (tw <= 0 || bw > slot_limit) return 0;
    x0 = sx - (float) bw * 0.5f;
    if (icon_x != NULL) *icon_x = x0;
    if (label_cx != NULL)
        *label_cx = x0 + (float) (SL_WHEEL_AKIMBO_ICON_W + SL_WHEEL_AKIMBO_GAP)
                  + (float) tw * 0.5f;
    return 1;
}

/* A label as sdl_wheel_label places it at scale 1, centred on `lx`, as a
 * keep-out box grown by the gap. */
static void sl_wol_label_box(int *b, float lx, float ly, const char *s, int win_w)
{
    int tw = sl_wol_text_w(s, 1);
    float x = lx - (float) tw * 0.5f;
    if (win_w > 0 && x + (float) tw > (float) win_w - 8.0f) x = (float) win_w - 8.0f - (float) tw;
    if (x < 8.0f) x = 8.0f;
    b[0] = (int) x - SL_WOL_GAP;
    b[1] = (int) ly - SL_WOL_GAP;
    b[2] = tw + 2 * SL_WOL_GAP;
    b[3] = SL_WOL_CELL_H + 2 * SL_WOL_GAP;
}

void sl_wol_ring_from(float cx, float cy, float radius, int win_w, const char *hint,
                      sl_wol_ring *out)
{
    float widen;

    memset(out, 0, sizeof *out);
    out->cx = cx;
    out->cy = cy;
    out->r_slices = radius + (float) SL_WOL_GAP;
    out->r_gauge = radius * 1.27f + (float) SL_WOL_GAP;
    /* The gauges' quads run between 32 and 142 degrees from straight up
     * (sdl_wheel_gauge's int(142.5 - 5i), i = 0..22); their end edges are
     * radial, so the gap there is an angle - taken at the inner edge, 1.06
     * radii, where it is widest. */
    widen = radius > 0.0f ? (float) SL_WOL_GAP / (radius * 1.06f) : 0.0f;
    out->g_from = 32.0f * SL_WOL_PI / 180.0f - widen;
    out->g_to = 142.0f * SL_WOL_PI / 180.0f + widen;
    sl_wol_label_box(out->box[0], cx - radius * 1.17f, cy + radius * 0.98f, "HEALTH", win_w);
    sl_wol_label_box(out->box[1], cx + radius * 1.17f, cy + radius * 0.98f, "ARMOUR", win_w);
    out->nbox = 2;
    if (hint != NULL) {
        sl_wol_label_box(out->box[2], cx, cy + radius * 1.31f + 6.0f, hint, win_w);
        out->nbox = 3;
    }
}

/* Clip polygon (px, py) of n vertices to the half-plane a*x + b*y >= 0;
 * returns the new vertex count (at most n + 1). */
static int sl_wol_clip(float *px, float *py, int n, float a, float b)
{
    float qx[8], qy[8];
    int i, m = 0;
    for (i = 0; i < n; i++) {
        int j = (i + 1) % n;
        float di = a * px[i] + b * py[i], dj = a * px[j] + b * py[j];
        if (di >= 0.0f) { qx[m] = px[i]; qy[m] = py[i]; m++; }
        if ((di >= 0.0f) != (dj >= 0.0f)) {
            float t = di / (di - dj);
            qx[m] = px[i] + t * (px[j] - px[i]);
            qy[m] = py[i] + t * (py[j] - py[i]);
            m++;
        }
    }
    for (i = 0; i < m; i++) { px[i] = qx[i]; py[i] = qy[i]; }
    return m;
}

/* Does the rectangle, relative to the centre, reach within `r` of the centre
 * inside the wedge from direction (ux0, uy0) to (ux1, uy1) (under 180
 * degrees)? The rectangle is clipped to the wedge, then its nearest point to
 * the centre is measured. */
static int sl_wol_hits_sector(float x, float y, float w, float h, float r,
                              float ux0, float uy0, float ux1, float uy1)
{
    float px[8], py[8], best = -1.0f, sg;
    int n = 4, i, pos = 0, neg = 0;

    px[0] = x;     py[0] = y;
    px[1] = x + w; py[1] = y;
    px[2] = x + w; py[2] = y + h;
    px[3] = x;     py[3] = y + h;
    sg = ux0 * uy1 - uy0 * ux1 >= 0.0f ? 1.0f : -1.0f;
    /* cross(u0, P) * sg >= 0 and cross(P, u1) * sg >= 0 */
    n = sl_wol_clip(px, py, n, -uy0 * sg, ux0 * sg);
    if (n == 0) return 0;
    n = sl_wol_clip(px, py, n, uy1 * sg, -ux1 * sg);
    if (n == 0) return 0;
    for (i = 0; i < n; i++) {
        int j = (i + 1) % n;
        float ex = px[j] - px[i], ey = py[j] - py[i];
        float len2 = ex * ex + ey * ey, t, qx, qy, d;
        /* which side of this edge the centre is on */
        float side = ex * (0.0f - py[i]) - ey * (0.0f - px[i]);
        if (side > 0.0f) pos++;
        if (side < 0.0f) neg++;
        t = len2 > 0.0f ? -(px[i] * ex + py[i] * ey) / len2 : 0.0f;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        qx = px[i] + t * ex;
        qy = py[i] + t * ey;
        d = qx * qx + qy * qy;
        if (best < 0.0f || d < best) best = d;
    }
    /* inside the convex polygon: on the same side of every edge */
    if (pos == 0 || neg == 0) return 1;
    return best < r * r;
}

int sl_wol_rect_clear(const sl_wol_ring *g, int x, int y, int w, int h)
{
    float px = g->cx, py = g->cy, dx, dy;
    float rx = (float) x - g->cx, ry = (float) y - g->cy;
    int i, side;

    /* the slices' disc */
    if (px < (float) x) px = (float) x;
    if (px > (float) (x + w)) px = (float) (x + w);
    if (py < (float) y) py = (float) y;
    if (py > (float) (y + h)) py = (float) (y + h);
    dx = px - g->cx;
    dy = py - g->cy;
    if (dx * dx + dy * dy < g->r_slices * g->r_slices) return 0;
    /* the gauges: from g_from to g_to degrees off straight up, on each side
     * (screen y grows downward, so straight up is (0, -1)) */
    for (side = -1; side <= 1; side += 2) {
        float ux0 = (float) side * sinf(g->g_from), uy0 = -cosf(g->g_from);
        float ux1 = (float) side * sinf(g->g_to),   uy1 = -cosf(g->g_to);
        if (sl_wol_hits_sector(rx, ry, (float) w, (float) h, g->r_gauge, ux0, uy0, ux1, uy1))
            return 0;
    }
    for (i = 0; i < g->nbox; i++) {
        const int *b = g->box[i];
        if (x < b[0] + b[2] && b[0] < x + w && y < b[1] + b[3] && b[1] < y + h)
            return 0;
    }
    return 1;
}

/* The widest right edge (exclusive) at most `xlim` for which a row from x0 at
 * y, `hgt` tall, is clear. Clearance only shrinks as the row grows to the
 * right, so it bisects. Returns x0 when not even one pixel is clear. */
static int sl_wol_row_right(const sl_wol_ring *g, int x0, int y, int hgt, int xlim)
{
    int lo = x0, hi = xlim;
    if (xlim <= x0 || !sl_wol_rect_clear(g, x0, y, 1, hgt)) return x0;
    if (sl_wol_rect_clear(g, x0, y, xlim - x0, hgt)) return xlim;
    while (hi - lo > 1) {
        int mid = lo + (hi - lo) / 2;
        if (sl_wol_rect_clear(g, x0, y, mid - x0, hgt)) lo = mid; else hi = mid;
    }
    return lo;
}

/* ---- the ring and its pointer ---------------------------------------------- */

float sl_wheel_radius_px(int w, int h)
{
    float r = (float) (w < h ? w : h) * 0.30f;
    return r > 280.0f ? 280.0f : r;
}

/* The smallest integer whose square is at least v. Called with v at most
 * 2 * (2^31 + 100)^2, so r stays below 2^32 and every r * r below 2^64. */
static unsigned long long sl_wol_isqrt_up(unsigned long long v)
{
    unsigned long long r = (unsigned long long) sqrt((double) v);
    while (r > 0 && r * r > v) r--;
    while (r * r < v) r++;
    return r;
}

void sl_wheel_pointer_move(int *x, int *y, int dx, int dy)
{
    const long long rim = SL_WHEEL_POINTER_RIM;
    long long sx = *x, sy = *y, px, py;
    unsigned long long ax, ay, l2;
    /* A start is always inside the rim - this function is the only writer
     * and the wheel opens at (0, 0) - so holding it to [-rim, rim] changes
     * nothing reachable; it bounds what follows for ANY int input. */
    if (sx > rim) sx = rim; else if (sx < -rim) sx = -rim;
    if (sy > rim) sy = rim; else if (sy < -rim) sy = -rim;
    px = sx + dx;                       /* |px|, |py| <= 2^31 + rim */
    py = sy + dy;
    /* The squared length from the magnitudes, unsigned: up to
     * 2 * (2^31 + rim)^2, about 9.2234e18 - past the signed 64-bit range
     * (9.2233e18 at x = y = 100, dx = dy = INT_MAX), below 2^64. */
    ax = (unsigned long long) (px < 0 ? -px : px);
    ay = (unsigned long long) (py < 0 ? -py : py);
    l2 = ax * ax + ay * ay;
    if (l2 > (unsigned long long) (rim * rim)) {
        /* scaled by rim / ceil(length), truncating toward zero, so the
         * result is never past the rim and keeps the motion's direction;
         * len < 2^32 and |px * rim| < 2^39, both in range */
        long long len = (long long) sl_wol_isqrt_up(l2);
        px = px * rim / len;
        py = py * rim / len;
    }
    *x = (int) px;
    *y = (int) py;
}

int sl_wheel_pointer_slot(int x, int y)
{
    float a;
    int sector;
    if (x * x + y * y < SL_WHEEL_POINTER_HUB * SL_WHEEL_POINTER_HUB)
        return -1;
    /* Seven even sectors, clockwise from the top. atan2 of (x, -y) is the
     * angle from straight up, which is the direction the slot labels are
     * drawn at, so the hit test and the drawing cannot disagree. */
    a = (float) atan2((double) x, (double) -y);
    if (a < 0.0f) a += 6.283185307f;
    sector = (int) ((a + 3.141592654f / (float) SL_WHEEL_SLOTS)
                    / (6.283185307f / (float) SL_WHEEL_SLOTS));
    if (sector >= SL_WHEEL_SLOTS) sector = 0;
    return sector;
}

void sl_wheel_pointer_px(int x, int y, float radius, float *ox, float *oy)
{
    /* 0.95 radii, and never so far that the 4-pixel dot crosses the rim -
     * which only the smallest ring (72 pixels, at 320x240) would reach */
    float reach = radius * SL_WHEEL_POINTER_REACH;
    float k;
    if (reach > radius - 5.0f) reach = radius - 5.0f;
    k = reach / (float) SL_WHEEL_POINTER_RIM;
    *ox = (float) x * k;
    *oy = (float) y * k;
}

/* ---- the objective list ---------------------------------------------------- */

/* An objective's text in drawn characters, runs of spaces as one, no
 * leading or trailing space. */
static void sl_wol_obj_text(const sl_wheel_objective *o, char *out, int cap)
{
    int k = 0, i;
    for (i = 0; o->text[i] != '\0' && k < cap - 1; i++) {
        char c = sl_wol_drawn(o->text[i]);
        if (c == ' ' && (k == 0 || out[k - 1] == ' ')) continue;
        out[k++] = c;
    }
    while (k > 0 && out[k - 1] == ' ') k--;
    out[k] = '\0';
}

/* The cells a line at y could hold, from x0: 0 when it is past the bottom or
 * narrower than SL_WOL_MIN_COLS. */
static int sl_wol_cells_at(const sl_wol_ring *g, int x0, int y, int xlim, int yb, int scale)
{
    int cw = SL_WOL_CELL_W * scale, gh = SL_WOL_CELL_H * scale, xr, n;
    if (y + gh > yb) return 0;
    xr = sl_wol_row_right(g, x0, y, gh, xlim);
    n = (xr - x0 + scale) / cw;
    return n >= SL_WOL_MIN_COLS ? n : 0;
}

/* One objective's lines from y: its text wrapped at words (a word longer
 * than a line is broken) into the cells each line's height allows, the final
 * line keeping two cells for the mark when there is one. Returns the lines
 * written into `out->line` from `out->nlines`, or 0 when it does not fit
 * whole. With `cut`, it is written into whatever lines fit, the last ending
 * "...", leaving `keep` lines free below it; then it returns 0 only if not
 * even one line fits. */
static int sl_wol_entry(const char *text, int obj, int status, const sl_wol_ring *g,
                        int x0, int y, int xlim, int yb, int scale, int cut, int keep,
                        sl_wol_layout *out)
{
    int cw = SL_WOL_CELL_W * scale, lh = SL_WOL_LINE_H * scale;
    int mark = status != SL_WHEEL_OBJ_PENDING, first = out->nlines, n = 0;
    const char *p = text;

    for (;;) {
        sl_wol_line *L;
        int cells = sl_wol_cells_at(g, x0, y, xlim, yb, scale);
        int room, rest = (int) strlen(p), take, last = 0, k;
        if (cells == 0 || out->nlines >= SL_WOL_MAX_LINES) break;
        room = cells - SL_WOL_INDENT;
        if (room > SL_WOL_LINE_BYTES - SL_WOL_INDENT - 4) room = SL_WOL_LINE_BYTES - SL_WOL_INDENT - 4;
        if (rest + (mark ? 2 : 0) <= room) {
            take = rest;
            last = 1;
        } else {
            /* not the final line: break at the last space that fits (for the
             * would-be final line, that leaves the mark its two cells) */
            int lim = rest <= room ? room - 2 : room;
            for (take = lim; take > 0 && p[take] != ' '; take--) { }
            if (take == 0) take = lim;           /* one word longer than the line */
        }
        if (cut && !last) {
            /* the next line, and the `keep` lines after it: will they exist -
             * room on the screen and a slot in the line table? */
            int ahead = 1, j;
            for (j = 1; j <= 1 + keep && ahead; j++)
                if (sl_wol_cells_at(g, x0, y + j * lh, xlim, yb, scale) == 0
                    || out->nlines + j >= SL_WOL_MAX_LINES) ahead = 0;
            if (!ahead) {
                /* this is the last line there is: cut here, "..." and the mark */
                take = room - 3 - (mark ? 2 : 0);
                while (take > 0 && p[take - 1] == ' ') take--;
                last = 2;
            }
        }
        L = &out->line[out->nlines++];
        memset(L, 0, sizeof *L);
        L->text[0] = n == 0 ? SL_WOL_BULLET : ' ';
        L->text[1] = ' ';
        for (k = 0; k < take; k++) L->text[SL_WOL_INDENT + k] = p[k];
        k += SL_WOL_INDENT;
        while (k > SL_WOL_INDENT && L->text[k - 1] == ' ') k--;
        if (last == 2) { L->text[k++] = '.'; L->text[k++] = '.'; L->text[k++] = '.'; out->truncated = 1; }
        L->text[k] = '\0';
        L->x = x0;
        L->y = y;
        L->obj = obj;
        L->status = status;
        n++;
        if (last) {
            L->mark = mark;
            L->mark_x = mark ? x0 + (k + 1) * cw : 0;
            return n;
        }
        p += take;
        while (*p == ' ') p++;
        y += lh;
    }
    out->nlines = first;                           /* did not fit: take it back */
    return 0;
}

/* Lay every objective out at `scale` from (x0, y0) within right limit `xlim`
 * and bottom `yb`. Without `trunc` it fails (returns 0) unless every
 * objective fits whole; with `trunc`, those that do not are counted on a
 * closing "+N MORE" line - whole entries taken back if that is what makes
 * room for it, and the first objective cut only if it cannot fit whole. */
static int sl_wol_rows(const sl_wheel_objectives *objs, const sl_wol_ring *g,
                       int x0, int y0, int xlim, int yb, int scale, int trunc,
                       sl_wol_layout *out)
{
    static char text[SL_WHEEL_OBJ_MAX][SL_WHEEL_OBJ_TEXT];
    int lh = SL_WOL_LINE_H * scale, gap = SL_WOL_OBJ_GAP * scale, gh = SL_WOL_CELL_H * scale;
    int start_line[SL_WHEEL_OBJ_MAX + 1], start_y[SL_WHEEL_OBJ_MAX + 1];
    int count = objs->count, i, y = y0, k;

    if (count > SL_WHEEL_OBJ_MAX) count = SL_WHEEL_OBJ_MAX;
    memset(out, 0, sizeof *out);
    out->scale = scale;
    for (i = 0; i < count; i++) sl_wol_obj_text(&objs->obj[i], text[i], SL_WHEEL_OBJ_TEXT);

    for (i = 0; i < count; i++) {
        int n;
        start_line[i] = out->nlines;
        start_y[i] = y;
        n = sl_wol_entry(text[i], i, objs->obj[i].status, g, x0, y, xlim, yb, scale, 0, 0, out);
        if (n == 0) break;
        y += n * lh + gap;
        out->listed++;
    }
    if (out->listed < count) {
        sl_wol_line *L;
        if (!trunc) return 0;
        /* room for "+N MORE" at y, and a free line for it (at scale 1 the
         * entries can fill all SL_WOL_MAX_LINES): take back whole entries
         * until there is */
        while (out->listed > 0 && (sl_wol_cells_at(g, x0, y, xlim, yb, scale) == 0
                                   || out->nlines >= SL_WOL_MAX_LINES)) {
            out->listed--;
            out->nlines = start_line[out->listed];
            y = start_y[out->listed];
        }
        if (out->listed == 0) {
            /* not one whole entry: the first, cut, with a line left for the count */
            int n = sl_wol_entry(text[0], 0, objs->obj[0].status, g, x0, y0, xlim, yb, scale,
                                 1, count > 1 ? 1 : 0, out);
            if (n == 0) return 0;
            out->listed = 1;
            y = y0 + n * lh + gap;
            if (count > 1 && sl_wol_cells_at(g, x0, y, xlim, yb, scale) == 0) y -= gap;
        }
        if (out->listed < count) {
            if (sl_wol_cells_at(g, x0, y, xlim, yb, scale) == 0 || out->nlines >= SL_WOL_MAX_LINES)
                return 0;
            out->overflow = count - out->listed;
            L = &out->line[out->nlines++];
            memset(L, 0, sizeof *L);
            snprintf(L->text, sizeof L->text, "  +%d MORE", out->overflow);
            L->x = x0;
            L->y = y;
            L->obj = -1;
            L->status = -1;
        }
    }
    if (out->nlines == 0) return 0;

    /* the extent of everything drawn: each line's text and mark */
    out->box[0] = x0;
    out->box[1] = y0;
    out->box[2] = 0;
    out->box[3] = 0;
    for (k = 0; k < out->nlines; k++) {
        const sl_wol_line *L = &out->line[k];
        int right = L->mark ? L->mark_x + 5 * scale : L->x + sl_wol_text_w(L->text, scale);
        if (right - x0 > out->box[2]) out->box[2] = right - x0;
        if (L->y + gh - y0 > out->box[3]) out->box[3] = L->y + gh - y0;
    }
    out->shown = 1;
    return 1;
}

int sl_wol_layout_build(const sl_wheel_objectives *objs, int win_w, int win_h,
                        const int content[4], const sl_wol_ring *ring, int scale,
                        sl_wol_layout *out)
{
    int cx, cy, cw, ch, m, x0, y0, xr, yb, shorter, s;

    memset(out, 0, sizeof *out);
    if (objs == NULL || ring == NULL || objs->count <= 0 || win_w <= 0 || win_h <= 0)
        return 0;
    if (content != NULL && content[2] > 0 && content[3] > 0) {
        cx = content[0]; cy = content[1]; cw = content[2]; ch = content[3];
    } else {
        cx = 0; cy = 0; cw = win_w; ch = win_h;
    }
    shorter = cw < ch ? cw : ch;
    m = shorter / 20;
    if (m < 8) m = 8;
    x0 = cx + m;
    y0 = cy + m;
    xr = cx + cw - m;
    yb = cy + ch - m;
    if (xr > win_w - m) xr = win_w - m;
    if (yb > win_h - m) yb = win_h - m;
    if (xr <= x0 || yb <= y0) return 0;
    if (scale < 1) scale = 1;
    if (scale > SL_WOL_MAX_SCALE) scale = SL_WOL_MAX_SCALE;

    /* at the ring's scale: the whole list, else what fits with the rest
     * counted; a smaller scale only when nothing at all fits at it */
    for (s = scale; s >= 1; s--) {
        int xlim = x0 + SL_WOL_MAX_COLS * SL_WOL_CELL_W * s;
        if (xlim > xr) xlim = xr;
        if (sl_wol_rows(objs, ring, x0, y0, xlim, yb, s, 0, out)
            || sl_wol_rows(objs, ring, x0, y0, xlim, yb, s, 1, out))
            return out->shown;
    }
    memset(out, 0, sizeof *out);
    return 0;
}
