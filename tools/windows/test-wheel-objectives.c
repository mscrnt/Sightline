/* Checks for the open wheel: the objective list's game-thread reader
 * (src/native/sl_wheel_objectives.c, built with the game's flags) against
 * stubbed objective accessors; the list's placement, size and wrapping
 * (src/gfx/sl_wheel_objlayout.c) over a matrix of window sizes and aspects;
 * and the pointer's reach and sector test at small and large rings, against
 * a sector and radius model written here.
 * The ring geometry the rows must avoid is recomputed HERE from the
 * renderer's published numbers (radius 0.30 of the shorter side, at most 280;
 * slices to the radius; gauges from 1.06 to 1.27 radii between 32 and 142
 * degrees off straight up; HEALTH / ARMOUR and the hint row) and every pixel
 * of every drawn row and mark is tested against it - not the module's own
 * clearance code. No game, ROM or window.
 * Built and run by tools/windows/wheelobjtest.py. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <math.h>
#include "sl_weapon_wheel.h"
#include "sl_wheel_objlayout.h"

/* ---- stubs for the game's objective accessors (signatures by ABI) ------ */
static int   st_count;                 /* objectiveGetCount */
static int   st_diff[16], st_status[16];
static const char *st_text[16];
static int   st_selected;              /* lvlGetSelectedDifficulty */
static int   st_max_index_asked = -1;

int objectiveGetCount(void) { return st_count; }
int get_difficulty_for_objective(int i)
{ if (i > st_max_index_asked) st_max_index_asked = i; return st_diff[i & 15]; }
int get_status_of_objective(int i)
{ if (i > st_max_index_asked) st_max_index_asked = i; return st_status[i & 15]; }
unsigned char *get_text_for_objective(int i)
{ if (i > st_max_index_asked) st_max_index_asked = i; return (unsigned char *) st_text[i & 15]; }
int lvlGetSelectedDifficulty(void) { return st_selected; }

static int fails;
static void check(const char *what, int ok, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what, detail && *detail ? " - " : "",
           detail ? detail : "");
    if (!ok) fails++;
}

/* ---- the reader ---------------------------------------------------------- */
static void test_reader(void)
{
    sl_wheel_objectives o;
    char msg[640];
    static char longtxt[400];
    int i;

    st_count = 0; st_selected = 0;
    memset(&o, 0x5a, sizeof o);
    sl_wheel_objectives_fill(&o);
    check("no objectives loaded: an empty list", o.count == 0, "");

    /* difficulties 0,2,1,3,0 at selected 1: objectives 0, 2 and 4 listed */
    st_count = 5; st_selected = 1;
    st_diff[0] = 0; st_diff[1] = 2; st_diff[2] = 1; st_diff[3] = 3; st_diff[4] = 0;
    st_status[0] = 1; st_status[1] = 0; st_status[2] = 2; st_status[3] = 1; st_status[4] = 0;
    st_text[0] = "Minimize\n  casualties.\x05\n";
    st_text[1] = "hidden";
    st_text[2] = "Destroy the  Janus\tcomputer";
    st_text[3] = "hidden too";
    st_text[4] = NULL;
    sl_wheel_objectives_fill(&o);
    snprintf(msg, sizeof msg, "count=%d letters=%c%c%c status=%d%d%d", o.count,
             o.obj[0].letter, o.obj[1].letter, o.obj[2].letter,
             o.obj[0].status, o.obj[1].status, o.obj[2].status);
    check("the difficulty gate lists 0, 2, 4 lettered a b c", o.count == 3
          && o.obj[0].letter == 'a' && o.obj[1].letter == 'b' && o.obj[2].letter == 'c', msg);
    check("COMPLETE -> done, FAILED -> failed, INCOMPLETE -> pending",
          o.obj[0].status == SL_WHEEL_OBJ_DONE && o.obj[1].status == SL_WHEEL_OBJ_FAILED
          && o.obj[2].status == SL_WHEEL_OBJ_PENDING, msg);
    snprintf(msg, sizeof msg, "\"%s\" | \"%s\" | \"%s\"", o.obj[0].text, o.obj[1].text, o.obj[2].text);
    check("text: control bytes dropped, whitespace collapsed, ends trimmed",
          strcmp(o.obj[0].text, "Minimize casualties.") == 0
          && strcmp(o.obj[1].text, "Destroy the Janus computer") == 0, msg);
    check("a missing text gives an empty string", o.obj[2].text[0] == '\0', msg);

    /* the table bound: a count past OBJECTIVES_MAX is clamped */
    st_count = 14; st_selected = 3; st_max_index_asked = -1;
    for (i = 0; i < 16; i++) { st_diff[i] = 0; st_status[i] = 0; st_text[i] = "x"; }
    sl_wheel_objectives_fill(&o);
    snprintf(msg, sizeof msg, "count=%d highest index asked=%d", o.count, st_max_index_asked);
    check("at most 10 listed, no index past 9 asked", o.count == 10 && st_max_index_asked == 9, msg);

    /* a text longer than the field is cut and terminated */
    memset(longtxt, 'w', sizeof longtxt - 1);
    longtxt[sizeof longtxt - 1] = '\0';
    st_count = 1; st_text[0] = longtxt;
    sl_wheel_objectives_fill(&o);
    snprintf(msg, sizeof msg, "len=%d", (int) strlen(o.obj[0].text));
    check("a long text is bounded by the field", (int) strlen(o.obj[0].text) == SL_WHEEL_OBJ_TEXT - 1, msg);
}

/* ---- the layout ------------------------------------------------------------ */
static int glyph_ok(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' '
        || strchr("()/-.+,':!?&\";", c) != NULL;
}

static const char *HINT = "WHEEL OR ARROWS CYCLE - ESC CANCELS";

static void fill_mission(sl_wheel_objectives *o, int n, int longest)
{
    static const char *t[10] = {
        "Minimize scientist casualties.",
        "Destroy the Janus satellite control computer before the transmission ends.",
        "Rendezvous with 006 and obtain the GoldenEye key, then escape the facility.",
        "Photograph the helicopter on the tarmac.",
        "Contact Natalya; don't let her come to harm!",
        "Disable the backup power & communications network.",
        "Plant a bomb in the gas tank room.",
        "Steal the prototype aircraft",
        "Recover the CD-ROM \"Severnaya\" logs: all three.",
        "Escape?"
    };
    int i;
    memset(o, 0, sizeof *o);
    o->count = n;
    for (i = 0; i < n; i++) {
        o->obj[i].letter = (char) ('a' + i);
        o->obj[i].status = (unsigned char) (i % 3);
        if (longest) {
            memset(o->obj[i].text, 'Q', SL_WHEEL_OBJ_TEXT - 1);
            o->obj[i].text[SL_WHEEL_OBJ_TEXT - 1] = '\0';
            if (i % 2) { int k; for (k = 7; k < SL_WHEEL_OBJ_TEXT - 1; k += 8) o->obj[i].text[k] = ' '; }
        } else {
            snprintf(o->obj[i].text, SL_WHEEL_OBJ_TEXT, "%s", t[i]);
        }
    }
}

/* The five ordinary objectives a mission card usually carries. */
static void fill_ordinary(sl_wheel_objectives *o)
{
    static const char *t[5] = {
        "Minimize scientist casualties", "Gain entry to laboratory area",
        "Contact double agent", "Rendezvous with 006", "Destroy all nerve gas tanks"
    };
    int i;
    memset(o, 0, sizeof *o);
    o->count = 5;
    for (i = 0; i < 5; i++) {
        o->obj[i].letter = (char) ('a' + i);
        o->obj[i].status = (unsigned char) (i % 3);
        snprintf(o->obj[i].text, SL_WHEEL_OBJ_TEXT, "%s", t[i]);
    }
}

struct win { int w, h; int content[4]; const char *name; };

/* ---- the ring, recomputed here from the renderer's published numbers ----- */
/* radius 0.30 of the shorter side, at most 280; slices to the radius; gauges
 * from 1.06 to 1.27 radii between 32 and 142 degrees either side of straight
 * up; HEALTH / ARMOUR centred 1.17 radii either side at 0.98 radii down; the
 * hint row centred 1.31 radii down plus 6; labels at scale 1 clamped to
 * [8, w - 8]. A drawn pixel must be at least TOL pixels from every shape. */
#define TOL 2.0f
struct ring { float cx, cy, r; int lab[3][4]; };

static float radius_model(int w, int h)
{
    float r = (float) (w < h ? w : h) * 0.30f;
    return r > 280.0f ? 280.0f : r;
}

static void label_rect(int *b, float lx, float ly, const char *s, int w)
{
    int tw = (int) strlen(s) * 6 - 1;
    float x = lx - tw * 0.5f;
    if (x + tw > w - 8.0f) x = w - 8.0f - tw;
    if (x < 8.0f) x = 8.0f;
    b[0] = (int) x; b[1] = (int) ly; b[2] = tw; b[3] = 7;
}

static void ring_model(const struct win *W, struct ring *g)
{
    g->cx = W->w * 0.5f; g->cy = W->h * 0.5f;
    g->r = radius_model(W->w, W->h);
    label_rect(g->lab[0], g->cx - g->r * 1.17f, g->cy + g->r * 0.98f, "HEALTH", W->w);
    label_rect(g->lab[1], g->cx + g->r * 1.17f, g->cy + g->r * 0.98f, "ARMOUR", W->w);
    label_rect(g->lab[2], g->cx, g->cy + g->r * 1.31f + 6.0f, HINT, W->w);
}

/* 1 when pixel (x, y) - its centre - is within TOL of something the ring draws */
static int ring_hit(const struct ring *g, float x, float y)
{
    float dx = x - g->cx, dy = y - g->cy, d = sqrtf(dx * dx + dy * dy), deg;
    int i;
    if (d < g->r + TOL) return 1;
    deg = atan2f(fabsf(dx), -dy) * 180.0f / 3.14159265f;   /* 0 = straight up */
    if (d > g->r * 1.06f - TOL && d < g->r * 1.27f + TOL) {
        float slack = TOL / (g->r * 1.06f) * 180.0f / 3.14159265f;
        if (deg > 32.0f - slack && deg < 142.0f + slack) return 1;
    }
    for (i = 0; i < 3; i++) {
        const int *b = g->lab[i];
        if (x > b[0] - TOL && x < b[0] + b[2] + TOL && y > b[1] - TOL && y < b[1] + b[3] + TOL)
            return 1;
    }
    return 0;
}

/* every pixel of the rectangle, against the ring; returns the first hit */
static int rect_hits(const struct ring *g, int x, int y, int w, int h, int *hx, int *hy)
{
    int i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            if (ring_hit(g, x + i + 0.5f, y + j + 0.5f)) { *hx = x + i; *hy = y + j; return 1; }
    return 0;
}

/* The objective's text as the list must show it: upper case, characters
 * without a glyph as '?', runs of spaces as one, trimmed. */
static void expected_text(const char *src, char *out)
{
    int k = 0, i;
    for (i = 0; src[i]; i++) {
        char c = src[i];
        if (c >= 'a' && c <= 'z') c = (char) (c - 'a' + 'A');
        if (c != ' ' && !glyph_ok(c)) c = '?';
        if (c == ' ' && (k == 0 || out[k - 1] == ' ')) continue;
        out[k++] = c;
    }
    while (k > 0 && out[k - 1] == ' ') k--;
    out[k] = '\0';
}

/* Lays `o` out in `W` at the ring's name scale `ns` and checks every
 * contract; returns the layout's scale (0 when nothing is drawn). `expect`: 1
 * must be shown, 0 must not be, 2 may be left out (and, only then, drawn
 * smaller than `ns` - a window too small to place anything at it). */
static int check_layout(const char *name, const struct win *W, const sl_wheel_objectives *o,
                        int expect, int ns, sl_wol_layout *Lout)
{
    static sl_wol_layout L;
    struct ring g;
    sl_wol_ring ring;
    char msg[700], tag[200];
    const int *c = W->content;
    int shorter, m, ok, k, s, cw, gh, lh, gap, hx = 0, hy = 0;

    ring_model(W, &g);
    sl_wol_ring_from(g.cx, g.cy, sl_wheel_radius_px(W->w, W->h), W->w, HINT, &ring);
    sl_wol_layout_build(o, W->w, W->h, c, &ring, ns, &L);
    if (Lout) *Lout = L;
    snprintf(tag, sizeof tag, "%s %s", W->name, name);

    if (expect == 0) {
        snprintf(msg, sizeof msg, "shown=%d", L.shown);
        check(tag, L.shown == 0, msg);
        return 0;
    }
    if (!L.shown) {
        snprintf(msg, sizeof msg, "not drawn (ring radius %.0f)", g.r);
        check(tag, expect == 2, msg);
        return 0;
    }
    s = L.scale; cw = SL_WOL_CELL_W * s; gh = SL_WOL_CELL_H * s; lh = SL_WOL_LINE_H * s;
    gap = SL_WOL_OBJ_GAP * s;
    shorter = c[2] < c[3] ? c[2] : c[3];
    m = shorter / 20; if (m < 8) m = 8;

    /* every line and mark inside the margin, inside the window, clear of the ring */
    snprintf(tag, sizeof tag, "%s %s: inside the margin, clear of the ring", W->name, name);
    ok = 1; msg[0] = '\0';
    for (k = 0; ok && k < L.nlines; k++) {
        const sl_wol_line *ln = &L.line[k];
        int rx[2], rw[2], n = 1, q;
        rx[0] = ln->x; rw[0] = sl_wol_text_w(ln->text, s);
        if (ln->mark) { rx[1] = ln->mark_x; rw[1] = 5 * s; n = 2; }
        for (q = 0; ok && q < n; q++) {
            if (rx[q] < c[0] + m || ln->y < c[1] + m || rx[q] + rw[q] > c[0] + c[2] - m
                || ln->y + gh > c[1] + c[3] - m || rx[q] + rw[q] > W->w || ln->y + gh > W->h) {
                ok = 0;
                snprintf(msg, sizeof msg, "line %d %s %d,%d %dx%d outside content %d,%d %dx%d less %d",
                         k, q ? "mark" : "text", rx[q], ln->y, rw[q], gh, c[0], c[1], c[2], c[3], m);
            } else if (rect_hits(&g, rx[q], ln->y, rw[q], gh, &hx, &hy)) {
                ok = 0;
                snprintf(msg, sizeof msg, "line %d %s \"%s\" touches the ring at %d,%d (centre %.0f,%.0f r %.0f)",
                         k, q ? "mark" : "text", ln->text + 2, hx, hy, g.cx, g.cy, g.r);
            }
        }
    }
    if (ok) snprintf(msg, sizeof msg, "%d lines at scale %d, extent %d,%d %dx%d", L.nlines, s,
                     L.box[0], L.box[1], L.box[2], L.box[3]);
    check(tag, ok, msg);

    /* ENTRIES: in order; a bullet on each first line only, continuation lines
     * indented under the text; lines a line apart inside an entry and a line
     * plus the entry gap between entries; the full text, wrapped at words;
     * the status on every line, the mark only after the final line */
    snprintf(tag, sizeof tag, "%s %s: bulleted entries, wrapped whole, marks", W->name, name);
    ok = 1; msg[0] = '\0';
    {
        int obj, li = 0, prev_last_y = -1;
        for (obj = 0; ok && obj < L.listed; obj++) {
            const sl_wheel_objective *ob = &o->obj[obj];
            char want[SL_WHEEL_OBJ_TEXT + 8], got[SL_WOL_MAX_LINES * SL_WOL_LINE_BYTES];
            int first = li, gl = 0, cut = 0;
            expected_text(ob->text, want);
            if (li >= L.nlines || L.line[li].obj != obj) { ok = 0; snprintf(msg, sizeof msg, "objective %d has no lines (line %d is objective %d)", obj, li, li < L.nlines ? L.line[li].obj : -9); break; }
            if (prev_last_y >= 0 && L.line[li].y != prev_last_y + lh + gap) { ok = 0; snprintf(msg, sizeof msg, "objective %d starts at y %d, expected %d", obj, L.line[li].y, prev_last_y + lh + gap); break; }
            got[0] = '\0';
            for (; li < L.nlines && L.line[li].obj == obj; li++) {
                const sl_wol_line *ln = &L.line[li];
                const char *seg = ln->text + SL_WOL_INDENT;
                int final = li + 1 >= L.nlines || L.line[li + 1].obj != obj, j;
                size_t sl = strlen(seg);
                if (li == first ? (ln->text[0] != SL_WOL_BULLET || ln->text[1] != ' ')
                                : (ln->text[0] != ' ' || ln->text[1] != ' ')) { ok = 0; snprintf(msg, sizeof msg, "line %d of objective %d starts \"%.2s\"", li, obj, ln->text); break; }
                if (seg[0] == ' ' || sl == 0) { ok = 0; snprintf(msg, sizeof msg, "line %d text \"%s\" is not under the entry's text", li, seg); break; }
                if (li > first && ln->y != L.line[li - 1].y + lh) { ok = 0; snprintf(msg, sizeof msg, "line %d not one line below the last", li); break; }
                if (ln->x != L.line[0].x) { ok = 0; snprintf(msg, sizeof msg, "line %d at x %d", li, ln->x); break; }
                if (ln->status != ob->status) { ok = 0; snprintf(msg, sizeof msg, "line %d status %d, objective %d", li, ln->status, ob->status); break; }
                if (ln->mark != (final && ob->status != SL_WHEEL_OBJ_PENDING)) { ok = 0; snprintf(msg, sizeof msg, "line %d mark %d (final %d, status %d)", li, ln->mark, final, ob->status); break; }
                if (ln->mark && ln->mark_x < ln->x + sl_wol_text_w(ln->text, s) + cw) { ok = 0; snprintf(msg, sizeof msg, "line %d mark at %d overlaps its text", li, ln->mark_x); break; }
                for (j = 0; seg[j]; j++) if (!glyph_ok(seg[j])) { ok = 0; snprintf(msg, sizeof msg, "line %d char 0x%02x has no glyph", li, (unsigned char) seg[j]); break; }
                if (!ok) break;
                if (final && sl >= 3 && strcmp(seg + sl - 3, "...") == 0 && L.truncated && obj == L.listed - 1) {
                    cut = 1; sl -= 3;
                }
                /* rebuild: a space where the source had one at the break, none
                 * where a word too long for the line was broken */
                if (gl > 0 && want[gl] == ' ') got[gl++] = ' ';
                memcpy(got + gl, seg, sl); gl += (int) sl; got[gl] = '\0';
                prev_last_y = ln->y;
            }
            if (!ok) break;
            if (cut ? strncmp(want, got, (size_t) gl) != 0 : strcmp(want, got) != 0) {
                ok = 0; snprintf(msg, sizeof msg, "objective %d reads \"%.200s\", expected \"%.200s\"%s", obj, got, want, cut ? " (cut)" : "");
            }
        }
        if (ok && L.overflow > 0) {
            char want[32];
            const sl_wol_line *ln = &L.line[L.nlines - 1];
            snprintf(want, sizeof want, "  +%d MORE", L.overflow);
            if (li != L.nlines - 1 || strcmp(ln->text, want) != 0 || ln->obj != -1 || ln->status != -1 || ln->mark) {
                ok = 0; snprintf(msg, sizeof msg, "overflow line \"%s\" obj %d status %d mark %d", ln->text, ln->obj, ln->status, ln->mark);
            }
        } else if (ok && li != L.nlines) {
            ok = 0; snprintf(msg, sizeof msg, "%d lines after the last entry", L.nlines - li);
        }
        if (ok && L.truncated && !(L.listed == 1 && L.overflow == o->count - 1)) {
            ok = 0; snprintf(msg, sizeof msg, "text cut with %d listed whole", L.listed);
        }
    }
    if (ok) snprintf(msg, sizeof msg, "%d of %d listed in %d lines, %d counted, cut=%d, scale %d (%d px)",
                     L.listed, o->count, L.nlines, L.overflow, L.truncated, s, gh);
    check(tag, ok, msg);

    snprintf(tag, sizeof tag, "%s %s: every objective listed or counted", W->name, name);
    snprintf(msg, sizeof msg, "listed %d + overflow %d of %d", L.listed, L.overflow, o->count);
    check(tag, L.listed + L.overflow == o->count, msg);

    /* THE GLYPHS ARE THE RING'S NAMES' HEIGHT. sdl_wheel_text draws 7 glyph
     * rows of `scale` pixels each, for a list line and a slot name alike, so
     * a line's glyphs are CELL_H * scale tall against the names' CELL_H * ns;
     * and no line starts inside the glyphs of the one above it */
    {
        int glyph_h = SL_WOL_CELL_H * s, overlap = -1, k2;
        for (k2 = 1; k2 < L.nlines; k2++)
            if (L.line[k2].y - L.line[k2 - 1].y < glyph_h) overlap = k2;
        snprintf(tag, sizeof tag, "%s %s: glyphs as tall as the ring's names (%d px), never taller",
                 W->name, name, SL_WOL_CELL_H * ns);
        snprintf(msg, sizeof msg, "scale %d: %d px glyphs; names scale %d: %d px; overflow %d; overlap at line %d",
                 s, glyph_h, ns, SL_WOL_CELL_H * ns, L.overflow, overlap);
        check(tag, glyph_h <= SL_WOL_CELL_H * ns && overlap < 0
              && (s == ns || (expect == 2 && s < ns)), msg);
    }
    return s;
}

static void dump(const sl_wol_layout *L)
{
    int k;
    for (k = 0; k < L->nlines; k++)
        printf("        y %4d  %c %s%s\n", L->line[k].y,
               L->line[k].text[0] == SL_WOL_BULLET ? '*' : ' ', L->line[k].text + 2,
               L->line[k].mark ? (L->line[k].status == SL_WHEEL_OBJ_DONE ? "  [check]" : "  [X]") : "");
}

static const struct win WINS[] = {
    { 1440, 1080, {   0,   0, 1440, 1080}, "4:3 1440x1080" },
    { 1920, 1080, { 240,   0, 1440, 1080}, "16:9 window, 4:3 image (1080)" },
    { 1920, 1080, {   0,   0, 1920, 1080}, "16:9 1080p" },
    { 2560, 1080, {   0,   0, 2560, 1080}, "21:9 2560x1080" },
    { 3440, 1440, {   0,   0, 3440, 1440}, "21:9 3440x1440" },
    { 5120, 1440, {   0,   0, 5120, 1440}, "32:9 5120x1440" },
    { 1280,  720, {   0,   0, 1280,  720}, "16:9 720p" },
    {  960,  720, {   0,   0,  960,  720}, "4:3 960x720" },
    { 1280,  720, { 160,   0,  960,  720}, "16:9 window, 4:3 image (720)" },
    {  640,  480, {   0,   0,  640,  480}, "4:3 640x480" },
};
#define NWINS ((int) (sizeof WINS / sizeof WINS[0]))

/* LOADOUTS: what the seven slots show, by name length only (the names are
 * placeholders - only their widths matter); NULL is a slot that draws no
 * name. Item names are at most SL_WHEEL_NAME_BYTES - 1 = 15 characters. */
static const char *const LOAD_SHORT[SL_WHEEL_SLOTS]  = { "AAAAA", "BBBB", "CCC", NULL, "DDDDD", "EE", NULL };
static const char *const LOAD_MEDIUM[SL_WHEEL_SLOTS] = { "AAAAAAAAAA", "BBBB", NULL, "CCCCCC", NULL, NULL, "DD" };
static const char *const LOAD_LONG[SL_WHEEL_SLOTS]   = { "AAAAA", "BBBBBBBBBBBBBBB", "CCC", "DDDDDDD", NULL, "EE", "F" };
static const char *const LOAD_TINY[SL_WHEEL_SLOTS]   = { "AAA", "BB", "C", NULL, NULL, NULL, NULL };
static const char *const LOAD_NONE[SL_WHEEL_SLOTS]   = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };

/* The ring's name scale, recomputed here from the renderer's published
 * numbers: 2 when every name, CELL_W * 2 pixels a character less the final
 * 2 of spacing, fits the slice chord (int) (0.55 radius); otherwise 1. */
static int name_scale_model(const char *const *names, float radius)
{
    int limit = (int) (radius * 0.55f), i;
    for (i = 0; i < SL_WHEEL_SLOTS; i++)
        if (names[i] != NULL && (int) strlen(names[i]) * 12 - 2 > limit) return 1;
    return 2;
}

static int ring_name_scale(const struct win *W, const char *const *names, const char *lname)
{
    float r = sl_wheel_radius_px(W->w, W->h);
    int got = sl_wheel_name_scale(names, SL_WHEEL_SLOTS, sl_wheel_slot_limit_px(r));
    int want = name_scale_model(names, radius_model(W->w, W->h));
    char msg[200], tag[200];
    snprintf(tag, sizeof tag, "%s %s loadout: the ring's name scale", W->name, lname);
    snprintf(msg, sizeof msg, "scale %d (%d px names), model %d, slice chord %d px",
             got, SL_WOL_CELL_H * got, want, sl_wheel_slot_limit_px(r));
    check(tag, got == want && sl_wheel_slot_limit_px(r) == (int) (radius_model(W->w, W->h) * 0.55f), msg);
    return got;
}

static void test_layout(void)
{
    static const struct { const char *const *names; const char *name; } LOADS[] = {
        { LOAD_SHORT, "short-name" }, { LOAD_MEDIUM, "10-character-name" }, { LOAD_LONG, "15-character-name" }
    };
    sl_wheel_objectives o;
    sl_wol_layout L;
    char msg[700];
    int i, k, ok, ld, sc[NWINS][3];

    for (i = 0; i < NWINS; i++)
        for (ld = 0; ld < 3; ld++) {
            int ns = ring_name_scale(&WINS[i], LOADS[ld].names, LOADS[ld].name);
            char what[120];
            sc[i][ld] = ns;
            fill_ordinary(&o);
            snprintf(what, sizeof what, "%s: 5 ordinary objectives", LOADS[ld].name);
            check_layout(what, &WINS[i], &o, 1, ns, &L);
            if (ld != 1) dump(&L);
            snprintf(msg, sizeof msg, "%d of 5 listed, overflow %d, cut %d, scale %d", L.listed, L.overflow, L.truncated, L.scale);
            /* all five whole wherever the image is 720 rows or more; at
             * 640x480 with 14-pixel names the rest may be counted */
            check("  ... all five whole, none counted or cut", L.shown && !L.truncated
                  && (WINS[i].content[3] < 720 && ns == 2 ? L.listed >= 1 : L.listed == 5 && L.overflow == 0), msg);
            fill_mission(&o, 5, 0);
            snprintf(what, sizeof what, "%s: 5 objectives, long text", LOADS[ld].name);
            check_layout(what, &WINS[i], &o, 1, ns, &L);
            if (ld == 0 && (i == 7 || i == 2 || i == 9)) dump(&L);
            fill_mission(&o, 10, 0);
            snprintf(what, sizeof what, "%s: 10 objectives", LOADS[ld].name);
            check_layout(what, &WINS[i], &o, 1, ns, &L);
            if (ld == 0 && i == 7) dump(&L);
            fill_mission(&o, 10, 1);
            snprintf(what, sizeof what, "%s: 10 objectives at the longest text", LOADS[ld].name);
            check_layout(what, &WINS[i], &o, 1, ns, NULL);
            fill_mission(&o, 0, 0);
            snprintf(what, sizeof what, "%s: no objectives: nothing drawn", LOADS[ld].name);
            check_layout(what, &WINS[i], &o, 0, ns, NULL);
        }

    /* THE NAME SCALE BY LOADOUT AND RING: short names stay at 2 down to
     * 640x480; a 10-character name keeps 2 at 720 rows and up (a 118 pixel
     * chord takes exactly 10) and drops to 1 at 480; a 15-character name is
     * 1 everywhere (178 pixels, past the largest 154 pixel chord); a ring with
     * no names says 2, the scale nothing contradicts */
    snprintf(msg, sizeof msg, "short: 1080p %d 720p %d 480 %d; 10-char: 1080p %d 720p %d 4:3 720 %d 480 %d; 15-char: 1080p %d 1440 %d 480 %d",
             sc[2][0], sc[6][0], sc[9][0], sc[2][1], sc[6][1], sc[7][1], sc[9][1], sc[2][2], sc[4][2], sc[9][2]);
    check("the name scale follows the loadout and the ring",
          sc[2][0] == 2 && sc[6][0] == 2 && sc[9][0] == 2
          && sc[2][1] == 2 && sc[6][1] == 2 && sc[7][1] == 2 && sc[9][1] == 1
          && sc[2][2] == 1 && sc[4][2] == 1 && sc[9][2] == 1, msg);
    {
        float r = sl_wheel_radius_px(1920, 1080);
        int none = sl_wheel_name_scale(LOAD_NONE, SL_WHEEL_SLOTS, sl_wheel_slot_limit_px(r));
        snprintf(msg, sizeof msg, "%d", none);
        check("a ring with no slot names: scale 2", none == 2, msg);
    }

    /* NOT LARGER THAN BEFORE: at 1080p the list used to take scale 3 (21
     * pixel glyphs) beside 14 pixel names; now it is the names' own size.
     * Ten objectives at 1080p with names at 2 are all listed at 2. */
    fill_mission(&o, 10, 0);
    check_layout("10 objectives, names at 2", &WINS[2], &o, 1, 2, &L);
    snprintf(msg, sizeof msg, "scale %d (%d px), %d listed, %d counted", L.scale, SL_WOL_CELL_H * L.scale, L.listed, L.overflow);
    check("16:9 1080p: ten objectives all listed at the names' 14 px",
          L.shown && L.overflow == 0 && L.listed == 10 && L.scale == 2, msg);

    /* 640x480 FOLLOWS THE NAMES TOO: with short names (2) the list stays at
     * 2 and counts what does not fit; with a long name (1) it is 7 pixels and
     * all five fit */
    {
        sl_wol_layout two;
        fill_ordinary(&o);
        check_layout("5 ordinary, names at 2", &WINS[9], &o, 1, 2, &two);
        check_layout("5 ordinary, names at 1", &WINS[9], &o, 1, 1, &L);
        snprintf(msg, sizeof msg, "names 2: scale %d, %d listed + %d counted; names 1: scale %d, %d listed + %d counted",
                 two.scale, two.listed, two.overflow, L.scale, L.listed, L.overflow);
        check("640x480: the list takes the names' scale, counting what does not fit",
              two.scale == 2 && two.listed + two.overflow == 5 && L.scale == 1 && L.listed == 5 && L.overflow == 0, msg);
    }

    /* A WINDOW TOO SMALL FOR ANYTHING AT THE NAMES' SCALE: 320x240 with
     * names of three characters or fewer keeps scale 2 in the ring (a 39 pixel
     * chord holds 3 at 2); the list is drawn at 2 if anything fits there,
     * otherwise smaller - never larger - or not at all */
    {
        static const struct win tiny = { 320, 240, {0, 0, 320, 240}, "4:3 320x240" };
        int ns = ring_name_scale(&tiny, LOAD_TINY, "3-character-name");
        fill_mission(&o, 10, 0);
        check_layout("10 objectives (drawn or left out, never over the ring)", &tiny, &o, 2, ns, &L);
        printf("        320x240 names at %d: list %s at scale %d, %d listed, %d counted\n",
               ns, L.shown ? "drawn" : "not drawn", L.scale, L.listed, L.overflow);
        ns = ring_name_scale(&tiny, LOAD_SHORT, "short-name");
        check_layout("10 objectives, names at 1", &tiny, &o, 2, ns, NULL);
    }

    /* OVERFLOW only when the whole list cannot fit, counted correctly and
     * never inheriting a status or mark */
    fill_mission(&o, 10, 1);
    for (k = 0; k < 10; k++) o.obj[k].status = SL_WHEEL_OBJ_FAILED;
    check_layout("10 failed objectives at the longest text", &WINS[7], &o, 1, 2, &L);
    dump(&L);
    {
        int n = L.nlines;
        char want[32];
        snprintf(want, sizeof want, "  +%d MORE", 10 - L.listed);
        snprintf(msg, sizeof msg, "%d listed, %d counted, last line \"%s\" status %d mark %d",
                 L.listed, L.overflow, n ? L.line[n - 1].text : "", n ? L.line[n - 1].status : 0, n ? L.line[n - 1].mark : 0);
        check("4:3 720p, ten of the longest: the rest counted on +N MORE, no status or mark",
              L.shown && L.overflow > 0 && L.listed + L.overflow == 10
              && strcmp(L.line[n - 1].text, want) == 0 && L.line[n - 1].status == -1 && !L.line[n - 1].mark, msg);
    }

    /* WRAPPING over ellipsis: a long objective is wrapped whole */
    memset(&o, 0, sizeof o);
    o.count = 1; o.obj[0].letter = 'a'; o.obj[0].status = SL_WHEEL_OBJ_FAILED;
    snprintf(o.obj[0].text, SL_WHEEL_OBJ_TEXT, "%s",
             "Ensure that the hostages are released unharmed, the base remains intact, "
             "every alarm stays silent and the helicopter leaves on schedule with everyone");
    check_layout("one very long objective", &WINS[7], &o, 1, 2, &L);
    dump(&L);
    snprintf(msg, sizeof msg, "%d lines, cut %d, mark on line %d", L.nlines, L.truncated, L.nlines - 1);
    check("a very long objective wraps whole (no ...), X after its final line",
          L.shown && L.nlines >= 3 && !L.truncated && L.line[L.nlines - 1].mark && !L.line[0].mark, msg);

    /* the cut path itself: a single objective too long for every line there
     * is (a small window) ends "..." and keeps its mark */
    {
        static const struct win tiny = { 320, 240, {0, 0, 320, 240}, "4:3 320x240" };
        memset(o.obj[0].text, 0, sizeof o.obj[0].text);
        for (k = 0; k < SL_WHEEL_OBJ_TEXT - 1; k++) o.obj[0].text[k] = (char) (k % 6 == 5 ? ' ' : 'W');
        check_layout("one objective longer than the window holds", &tiny, &o, 2, 1, &L);
        if (L.shown) {
            size_t n = strlen(L.line[L.nlines - 1].text);
            snprintf(msg, sizeof msg, "%d lines, last \"%s\", cut %d", L.nlines, L.line[L.nlines - 1].text + 2, L.truncated);
            check("when not even one objective fits whole, its text ends ... with its mark",
                  L.truncated && n > 3 && strcmp(L.line[L.nlines - 1].text + n - 3, "...") == 0
                  && L.line[L.nlines - 1].mark, msg);
        }
    }

    /* one word longer than a line is broken across lines, not lost */
    memset(&o, 0, sizeof o);
    o.count = 1; o.obj[0].letter = 'a'; o.obj[0].status = SL_WHEEL_OBJ_PENDING;
    memset(o.obj[0].text, 'Z', 60); o.obj[0].text[60] = '\0';
    check_layout("an unbreakable 60-character word", &WINS[7], &o, 1, 2, &L);
    {
        int z = 0;
        for (k = 0; k < L.nlines; k++) { const char *p = L.line[k].text + 2; while (*p) z += *p++ == 'Z'; }
        snprintf(msg, sizeof msg, "%d lines, %d Z drawn", L.nlines, z);
        check("an unbreakable word is split across lines whole", L.shown && L.nlines >= 2 && z == 60, msg);
    }

    /* STATUS TRANSITIONS: the same list, statuses changed, entries follow */
    fill_ordinary(&o);
    for (k = 0; k < 5; k++) o.obj[k].status = SL_WHEEL_OBJ_PENDING;
    check_layout("5 pending", &WINS[6], &o, 1, 2, &L);
    ok = L.shown;
    for (k = 0; ok && k < L.nlines; k++) if (L.line[k].mark || L.line[k].status != SL_WHEEL_OBJ_PENDING) ok = 0;
    check("pending entries carry no mark", ok, "");
    o.obj[1].status = SL_WHEEL_OBJ_DONE;
    o.obj[3].status = SL_WHEEL_OBJ_FAILED;
    check_layout("b done, d failed", &WINS[6], &o, 1, 2, &L);
    {
        int marks = 0, done_ok = 0, fail_ok = 0;
        for (k = 0; k < L.nlines; k++) {
            if (L.line[k].mark) marks++;
            if (L.line[k].obj == 1 && L.line[k].status == SL_WHEEL_OBJ_DONE) done_ok = 1;
            if (L.line[k].obj == 3 && L.line[k].status == SL_WHEEL_OBJ_FAILED) fail_ok = 1;
        }
        snprintf(msg, sizeof msg, "%d marks, b done %d, d failed %d", marks, done_ok, fail_ok);
        check("a status change moves the colour and mark with it", marks == 2 && done_ok && fail_ok, msg);
    }
    check("lower case is drawn upper case; no A./B. prefix",
          strstr(L.line[0].text, "MINIMIZE") != NULL && strncmp(L.line[0].text + 2, "A.", 2) != 0, L.line[0].text + 2);
}

/* ---- the pointer ------------------------------------------------------------ */
/* Seven even sectors clockwise from straight up, sector 0 centred on up -
 * recomputed here from the angle in degrees. */
static int sector_model(double deg)
{
    double w = 360.0 / SL_WHEEL_SLOTS;
    int s = (int) floor(fmod(deg + w / 2.0 + 720.0, 360.0) / w);
    return s % SL_WHEEL_SLOTS;
}

static void test_pointer(void)
{
    static const int sizes[][2] = { {320,240}, {640,480}, {960,720}, {1280,720}, {1920,1080},
                                    {2560,1080}, {2560,1440}, {3840,2160}, {5120,1440} };
    char msg[400];
    int i, d, ok;

    /* the radius the renderer draws, against the model */
    ok = 1;
    for (i = 0; i < (int) (sizeof sizes / sizeof sizes[0]); i++)
        if (fabsf(sl_wheel_radius_px(sizes[i][0], sizes[i][1]) - radius_model(sizes[i][0], sizes[i][1])) > 0.001f) ok = 0;
    check("the ring's radius is 0.30 of the shorter side, at most 280", ok, "");

    /* EVERY DIRECTION REACHES THE OUTER PART OF ITS SLICE: a long motion from
     * the hub at each whole degree ends at the rim, in that direction's
     * sector, drawn between 0.75 and 1.0 radii with the 4-pixel dot inside
     * the ring, at every window size */
    for (i = 0; i < (int) (sizeof sizes / sizeof sizes[0]); i++) {
        float r = sl_wheel_radius_px(sizes[i][0], sizes[i][1]), worst_in = 1e9f, worst_out = 0.0f;
        int bad_sector = -1, bad_len = -1;
        for (d = 0; d < 360; d++) {
            double rad = d * 3.14159265358979 / 180.0;
            int x = 0, y = 0, slot, want;
            float px, py, dist;
            double edge = fmod(d + 360.0 / SL_WHEEL_SLOTS / 2.0, 360.0 / SL_WHEEL_SLOTS);
            sl_wheel_pointer_move(&x, &y, (int) lround(sin(rad) * 900.0), (int) lround(-cos(rad) * 900.0));
            slot = sl_wheel_pointer_slot(x, y);
            want = sector_model((double) d);
            if (x * x + y * y > SL_WHEEL_POINTER_RIM * SL_WHEEL_POINTER_RIM
                || x * x + y * y < (SL_WHEEL_POINTER_RIM - 2) * (SL_WHEEL_POINTER_RIM - 2)) bad_len = d;
            if (edge > 1.0 && edge < 360.0 / SL_WHEEL_SLOTS - 1.0 && slot != want) bad_sector = d;
            sl_wheel_pointer_px(x, y, r, &px, &py);
            dist = sqrtf(px * px + py * py);
            if (dist < worst_in) worst_in = dist;
            if (dist > worst_out) worst_out = dist;
            /* and the drawn point is in the slice the hit test chose */
            if (edge > 1.0 && edge < 360.0 / SL_WHEEL_SLOTS - 1.0
                && sector_model(atan2(px, -py) * 180.0 / 3.14159265358979) != slot) bad_sector = d;
        }
        snprintf(msg, sizeof msg, "%dx%d radius %.0f: drawn %.1f..%.1f px from the centre (0.75r %.1f, r-4 %.1f); "
                 "sector mismatch at %d deg, length off at %d deg",
                 sizes[i][0], sizes[i][1], r, worst_in, worst_out, 0.75f * r, r - 4.0f, bad_sector, bad_len);
        check("pointer: every direction reaches the outer part of its own slice", bad_sector < 0 && bad_len < 0
              && worst_in >= 0.75f * r && worst_out <= r - 4.0f + 0.01f, msg);
    }

    /* the previous mapping, for the record: +/-100 per axis, one pixel per unit */
    {
        float r = sl_wheel_radius_px(1920, 1080);
        snprintf(msg, sizeof msg, "1920x1080 radius %.0f: before, 100 px straight up and 141 on a diagonal; now %.0f",
                 r, r * SL_WHEEL_POINTER_REACH);
        check("the rim now lands at 0.95 radii (was 100 px at most on an axis)", r * SL_WHEEL_POINTER_REACH > 141.5f, msg);
    }

    /* DIAGONALS keep their direction: the per-axis clip turned a far
     * up-and-right motion into the corner (100, -100) */
    {
        int x = 0, y = 0;
        sl_wheel_pointer_move(&x, &y, 400, -100);   /* about 76 degrees off up */
        snprintf(msg, sizeof msg, "(%d, %d), angle %.1f deg, slot %d (model %d)", x, y,
                 atan2((double) x, (double) -y) * 180.0 / 3.14159265358979, sl_wheel_pointer_slot(x, y), sector_model(75.96));
        check("a far motion keeps its direction (radial, not per-axis)",
              abs(x - 97) <= 1 && abs(y + 24) <= 1 && sl_wheel_pointer_slot(x, y) == sector_model(75.96), msg);
        x = 0; y = 0;
        sl_wheel_pointer_move(&x, &y, 5000, 5000);
        snprintf(msg, sizeof msg, "(%d, %d)", x, y);
        check("a far diagonal stops on the rim at 45 degrees", x == y && x >= 69 && x <= 71, msg);
    }

    /* HUB TO RIM: small steps along one direction stay KEEP inside the hub,
     * then select that direction's sector and never another */
    {
        int dir, steps;
        ok = 1; msg[0] = '\0';
        for (dir = 0; ok && dir < 360; dir += 15) {
            double rad = dir * 3.14159265358979 / 180.0;
            int x = 0, y = 0, slot, want = sector_model((double) dir), sx, sy;
            double edge = fmod(dir + 360.0 / SL_WHEEL_SLOTS / 2.0, 360.0 / SL_WHEEL_SLOTS);
            double fx = 0.0, fy = 0.0;
            if (!(edge > 2.0 && edge < 360.0 / SL_WHEEL_SLOTS - 2.0)) continue;
            for (steps = 0; steps < 60; steps++) {
                /* whole-count steps that sum to the straight line */
                double tx = (steps + 1) * 4.0 * sin(rad), ty = -(steps + 1) * 4.0 * cos(rad);
                sx = (int) lround(tx - fx); sy = (int) lround(ty - fy);
                fx += sx; fy += sy;
                sl_wheel_pointer_move(&x, &y, sx, sy);
                slot = sl_wheel_pointer_slot(x, y);
                if (x * x + y * y < SL_WHEEL_POINTER_HUB * SL_WHEEL_POINTER_HUB) {
                    if (slot != -1) { ok = 0; snprintf(msg, sizeof msg, "dir %d: slot %d inside the hub at (%d,%d)", dir, slot, x, y); break; }
                } else if (slot != want) {
                    ok = 0; snprintf(msg, sizeof msg, "dir %d: slot %d at (%d,%d), expected %d", dir, slot, x, y, want); break;
                }
            }
        }
        check("hub to rim: KEEP inside the hub, then the direction's own sector all the way out", ok, msg);
    }

    /* ALONG THE RIM: a sideways motion at the rim turns the pointer, without
     * leaving the rim */
    {
        int x = 0, y = 0, k, last = -2, changes = 0;
        sl_wheel_pointer_move(&x, &y, 0, -500);
        ok = sl_wheel_pointer_slot(x, y) == 0;
        for (k = 0; k < 120; k++) {
            int s;
            sl_wheel_pointer_move(&x, &y, 6, 0);
            s = sl_wheel_pointer_slot(x, y);
            if (x * x + y * y > SL_WHEEL_POINTER_RIM * SL_WHEEL_POINTER_RIM) ok = 0;
            if (s != last) { changes++; last = s; }
        }
        snprintf(msg, sizeof msg, "ended at (%d,%d) slot %d after %d slot changes", x, y, sl_wheel_pointer_slot(x, y), changes);
        check("moving sideways at the rim walks the slots clockwise and stays on the rim",
              ok && changes >= 2 && sl_wheel_pointer_slot(x, y) >= 1, msg);
    }

    /* the hub and huge motions */
    {
        int x = 0, y = 0;
        sl_wheel_pointer_move(&x, &y, 12, -12);
        ok = sl_wheel_pointer_slot(x, y) == -1;
        sl_wheel_pointer_move(&x, &y, 2000000000, -2000000000);
        ok = ok && x * x + y * y <= SL_WHEEL_POINTER_RIM * SL_WHEEL_POINTER_RIM && x > 0 && y < 0;
        snprintf(msg, sizeof msg, "(%d, %d)", x, y);
        check("inside the hub is KEEP; an enormous motion is held at the rim without overflow", ok, msg);
    }
}

/* THE POINTER'S ARITHMETIC AT EVERY int MOTION. The model is the documented
 * rule written out independently: start held to [-RIM, RIM] per axis, the
 * motion added in 64 bits, and past the rim each axis scaled by
 * RIM / ceil(length), truncating toward zero - the length's ceiling found by
 * bisection over unsigned magnitudes, never from a square root, and no
 * signed product anywhere near the 64-bit limit. */
static void pointer_model(int x0, int y0, int dx, int dy, int *ox, int *oy)
{
    const long long rim = SL_WHEEL_POINTER_RIM;
    long long sx = x0 < -rim ? -rim : x0 > rim ? rim : x0;
    long long sy = y0 < -rim ? -rim : y0 > rim ? rim : y0;
    long long px = sx + dx, py = sy + dy;
    unsigned long long ax = (unsigned long long) (px < 0 ? -px : px);
    unsigned long long ay = (unsigned long long) (py < 0 ? -py : py);
    unsigned long long l2 = ax * ax + ay * ay, lo = 0, hi = 4294967295ULL, qx, qy;
    if (l2 <= (unsigned long long) (rim * rim)) { *ox = (int) px; *oy = (int) py; return; }
    while (lo < hi) {
        unsigned long long mid = lo + (hi - lo) / 2;
        if (mid * mid >= l2) hi = mid; else lo = mid + 1;
    }
    qx = ax * (unsigned long long) rim / lo;
    qy = ay * (unsigned long long) rim / lo;
    *ox = px < 0 ? -(int) qx : (int) qx;
    *oy = py < 0 ? -(int) qy : (int) qy;
}

static void test_pointer_bounds(void)
{
    static const int deltas[] = { INT_MIN, INT_MIN + 1, -1073741824, -1000000, -1000, -201, -101, -1,
                                  0, 1, 101, 201, 1000, 1000000, 1073741824, INT_MAX - 1, INT_MAX };
    static const int wild[] = { INT_MIN, INT_MIN + 1, -101, -100, 0, 100, 101, INT_MAX - 1, INT_MAX };
    const int nd = (int) (sizeof deltas / sizeof deltas[0]), nw = (int) (sizeof wild / sizeof wild[0]);
    const int rim = SL_WHEEL_POINTER_RIM;
    char msg[400];
    int x0, y0, i, j, k;
    long long cases = 0, mism = 0, out = 0, bent = 0, short_ = 0, sector = 0;
    unsigned long long sum = 1469598103934665603ULL;   /* FNV-1a over every result, for the x64/x86 comparison */
    msg[0] = '\0';

    /* the reported case, exactly */
    {
        int x = 100, y = 100, mx, my;
        pointer_model(100, 100, INT_MAX, INT_MAX, &mx, &my);
        sl_wheel_pointer_move(&x, &y, INT_MAX, INT_MAX);
        snprintf(msg, sizeof msg, "(100,100) + (INT_MAX, INT_MAX) -> (%d, %d), model (%d, %d)", x, y, mx, my);
        check("pointer: (100, 100) plus (INT_MAX, INT_MAX) lands on the rim at 45 degrees", x == mx && y == my
              && x == y && x >= 69 && x <= 70, msg);
        x = -100; y = -100;
        pointer_model(-100, -100, INT_MIN, INT_MIN, &mx, &my);
        sl_wheel_pointer_move(&x, &y, INT_MIN, INT_MIN);
        snprintf(msg, sizeof msg, "(-100,-100) + (INT_MIN, INT_MIN) -> (%d, %d), model (%d, %d)", x, y, mx, my);
        check("pointer: (-100, -100) plus (INT_MIN, INT_MIN) lands on the rim at 225 degrees", x == mx && y == my
              && x == y && x <= -69 && x >= -70, msg);
    }

    /* EVERY START INSIDE THE RIM (31417 points) x every pair of boundary
     * motions: the result is the model's exactly, inside the rim, on the
     * motion's line, at the rim when the motion ended past it, and in the
     * sector the unclipped motion points into (away from sector edges) */
    msg[0] = '\0';
    for (x0 = -rim; x0 <= rim; x0++)
        for (y0 = -rim; y0 <= rim; y0++) {
            if (x0 * x0 + y0 * y0 > rim * rim) continue;
            for (i = 0; i < nd; i++)
                for (j = 0; j < nd; j++) {
                    int x = x0, y = y0, mx, my;
                    double ex = (double) x0 + deltas[i], ey = (double) y0 + deltas[j];   /* exact in a double */
                    double len = sqrt(ex * ex + ey * ey);
                    cases++;
                    pointer_model(x0, y0, deltas[i], deltas[j], &mx, &my);
                    sl_wheel_pointer_move(&x, &y, deltas[i], deltas[j]);
                    sum = (sum ^ (unsigned) x) * 1099511628211ULL;
                    sum = (sum ^ (unsigned) y) * 1099511628211ULL;
                    if (x != mx || y != my) {
                        if (!mism++) snprintf(msg, sizeof msg, "(%d,%d)+(%d,%d): (%d,%d), model (%d,%d)",
                                              x0, y0, deltas[i], deltas[j], x, y, mx, my);
                    }
                    if ((long long) x * x + (long long) y * y > (long long) rim * rim) out++;
                    if (len > rim) {
                        double cross = fabs((double) x * ey - (double) y * ex) / len;
                        double deg = atan2(ex, -ey) * 180.0 / 3.14159265358979;
                        double edge = fmod(fmod(deg + 720.0, 360.0) + 360.0 / SL_WHEEL_SLOTS / 2.0, 360.0 / SL_WHEEL_SLOTS);
                        if (cross > 1.5 || (x != 0 && (x < 0) != (ex < 0)) || (y != 0 && (y < 0) != (ey < 0))) bent++;
                        /* rim * |p| / ceil(|p|) >= 99 past the rim, less under
                         * 1.42 of truncation: never under rim - 3 */
                        if ((long long) x * x + (long long) y * y < (long long) (rim - 3) * (rim - 3)) short_++;
                        if (edge > 1.0 && edge < 360.0 / SL_WHEEL_SLOTS - 1.0 && sl_wheel_pointer_slot(x, y) != sector_model(deg))
                            sector++;
                    } else if (x != (int) ex || y != (int) ey) {
                        bent++;
                    }
                }
        }
    printf("pointer bounds: %lld cases, result hash %016llx\n", cases, sum);
    check("pointer: every start inside the rim x every boundary motion (INT_MIN..INT_MAX) equals the exact model",
          mism == 0, mism ? msg : "");
    snprintf(msg, sizeof msg, "%lld past the rim, %lld off the motion's line, %lld short of the rim, %lld in another sector",
             out, bent, short_, sector);
    check("pointer: ... and is inside the rim, on the motion's line, at the rim when past it, in its own sector",
          out == 0 && bent == 0 && short_ == 0 && sector == 0, msg);

    /* A START OUTSIDE THE RIM is never produced, but any int start is still
     * arithmetic without overflow, and ends inside the rim */
    mism = 0; out = 0; msg[0] = '\0';
    for (i = 0; i < nw; i++)
        for (j = 0; j < nw; j++)
            for (k = 0; k < nd * nd; k++) {
                int x = wild[i], y = wild[j], mx, my;
                pointer_model(wild[i], wild[j], deltas[k / nd], deltas[k % nd], &mx, &my);
                sl_wheel_pointer_move(&x, &y, deltas[k / nd], deltas[k % nd]);
                if (x != mx || y != my) {
                    if (!mism++) snprintf(msg, sizeof msg, "(%d,%d)+(%d,%d): (%d,%d), model (%d,%d)",
                                          wild[i], wild[j], deltas[k / nd], deltas[k % nd], x, y, mx, my);
                }
                if ((long long) x * x + (long long) y * y > (long long) rim * rim) out++;
            }
    if (!mism) snprintf(msg, sizeof msg, "%lld past the rim", out);
    check("pointer: any int start (INT_MIN..INT_MAX) with any boundary motion is held to the rim, as modelled",
          mism == 0 && out == 0, msg);

    /* ORDINARY MOTION: a long walk of mouse-sized steps, every step the
     * model's result - inside the rim the plain sum, at the rim the clip */
    {
        unsigned seed = 12345u;
        int x = 0, y = 0, inside = 0, clipped = 0;
        mism = 0; msg[0] = '\0';
        for (k = 0; k < 200000; k++) {
            int dx, dy, mx, my;
            seed = seed * 1103515245u + 12345u; dx = (int) ((seed >> 16) % 61u) - 30;
            seed = seed * 1103515245u + 12345u; dy = (int) ((seed >> 16) % 61u) - 30;
            pointer_model(x, y, dx, dy, &mx, &my);
            if ((long long) (x + dx) * (x + dx) + (long long) (y + dy) * (y + dy) <= rim * rim) inside++; else clipped++;
            sl_wheel_pointer_move(&x, &y, dx, dy);
            if (x != mx || y != my) { if (!mism++) snprintf(msg, sizeof msg, "step %d: (%d,%d), model (%d,%d)", k, x, y, mx, my); }
        }
        if (!mism) snprintf(msg, sizeof msg, "%d plain steps, %d clipped at the rim, ended at (%d, %d)", inside, clipped, x, y);
        check("pointer: ordinary motion - every step of a 200000-step walk equals the model", mism == 0 && inside > 1000 && clipped > 1000, msg);
    }
    {
        int x = 30, y = -40;
        sl_wheel_pointer_move(&x, &y, 5, 7);
        snprintf(msg, sizeof msg, "(30,-40) + (5,7) -> (%d, %d)", x, y);
        check("pointer: a motion that stays inside the rim is the plain sum", x == 35 && y == -33, msg);
    }
}

/* ---- the alphabet ----------------------------------------------------------- */
static void test_glyphs(void)
{
    sl_wheel_objectives o;
    sl_wol_layout L;
    int seen[SL_WOL_GLYPHS], c, ok = 1, n = 0, k, j, q = 0;
    char msg[640], all[100];

    /* the alphabet is exactly the independent spec above plus the bullet, one row each */
    memset(seen, 0, sizeof seen);
    msg[0] = '\0';
    for (c = 0x20; c < 0x7f; c++) {
        int gi = sl_wol_glyph((char) c);
        int spec = c != ' ' && glyph_ok((char) c);
        if ((gi >= 0) != spec || gi >= SL_WOL_GLYPHS || (gi >= 0 && seen[gi]++)) {
            ok = 0;
            snprintf(msg, sizeof msg, "char 0x%02x: glyph %d, spec %d", c, gi, spec);
            break;
        }
        if (gi >= 0) n++;
    }
    if (ok) {
        int b = sl_wol_glyph(SL_WOL_BULLET);
        if (b < 0 || b >= SL_WOL_GLYPHS || seen[b]) { ok = 0; snprintf(msg, sizeof msg, "bullet glyph %d", b); }
        else n++;
    }
    if (ok) snprintf(msg, sizeof msg, "%d characters + the bullet, %d glyph rows", n - 1, SL_WOL_GLYPHS);
    check("the alphabet maps each supported character and the bullet to its own glyph row",
          ok && n == SL_WOL_GLYPHS, msg);

    /* an objective holding every printable character: everything drawn has
     * a glyph, unsupported characters become a visible '?', and no text can
     * make a bullet */
    for (c = 0x21, k = 0; c < 0x7f; c++) all[k++] = (char) c;
    all[k++] = SL_WOL_BULLET;
    all[k] = '\0';
    memset(&o, 0, sizeof o);
    o.count = 1; o.obj[0].letter = 'a'; o.obj[0].status = SL_WHEEL_OBJ_PENDING;
    snprintf(o.obj[0].text, SL_WHEEL_OBJ_TEXT, "%s", all);
    {
        static const struct win wide = { 5120, 1440, {0, 0, 5120, 1440}, "32:9 5120x1440" };
        sl_wol_ring ring;
        sl_wol_ring_from(2560.0f, 720.0f, sl_wheel_radius_px(5120, 1440), 5120, HINT, &ring);
        sl_wol_layout_build(&o, wide.w, wide.h, wide.content, &ring, 2, &L);
    }
    ok = L.shown;
    for (k = 0; ok && k < L.nlines; k++)
        for (j = 0; L.line[k].text[j]; j++) {
            char ch = L.line[k].text[j];
            if (ch != ' ' && sl_wol_glyph(ch) < 0) { ok = 0; break; }
            if (j >= SL_WOL_INDENT && ch == SL_WOL_BULLET) { ok = 0; break; }
            if (ch == '?') q++;
        }
    snprintf(msg, sizeof msg, "%d '?' drawn over %d lines", q, L.nlines);
    check("every printable character is drawn or shown as '?'; text never draws a bullet", ok && q >= 2, msg);
    check("'#' and '~' have no glyph", sl_wol_glyph('#') < 0 && sl_wol_glyph('~') < 0, msg);
}

/* ---- the AKIMBO slots' cue -------------------------------------------------- */
/* Is the screen point (x, y) inside slot `slot`'s slice: within the radius and
 * in the slot's sector, by the model above (renderer convention: slot k is
 * centred k * 360/7 degrees clockwise from straight up, y grows down). */
static int in_slice(double x, double y, double cx, double cy, double r, int slot)
{
    double dx = x - cx, dy = y - cy;
    double deg = atan2(dx, -dy) * 180.0 / 3.14159265358979;
    return dx * dx + dy * dy < r * r && sector_model(deg) == slot;
}

static void test_akimbo_cue(void)
{
    static const int sizes[][2] = { {640,480}, {960,720}, {1280,720}, {1920,1080},
                                    {2560,1080}, {2560,1440}, {3840,2160}, {5120,1440} };
    /* The AKIMBO slots, by position (sl_weapon_wheel.h): LONGARM's at 5,
     * SIDEARM's at 6. */
    static const int akimbo_slot[2] = { 5, 6 };
    char msg[400];
    int i, k, r, c, ok;

    /* THE BITMAP: two pistols back to back - mirror-symmetric, the middle
     * column empty, two slide rows full on each side, a grip below each. */
    ok = 1;
    for (r = 0; r < SL_WHEEL_AKIMBO_ICON_H; r++) {
        unsigned row = sl_wheel_akimbo_icon[r], mir = 0;
        for (c = 0; c < SL_WHEEL_AKIMBO_ICON_W; c++)
            if (row & (1u << c)) mir |= 1u << (SL_WHEEL_AKIMBO_ICON_W - 1 - c);
        if (mir != row || (row >> SL_WHEEL_AKIMBO_ICON_W) != 0) ok = 0;
        if (row & (1u << (SL_WHEEL_AKIMBO_ICON_W / 2))) ok = 0;
    }
    check("the paired-guns cue is mirror-symmetric, 15 wide, with an empty middle column", ok, "");
    ok = sl_wheel_akimbo_icon[0] == 0x7F7F && sl_wheel_akimbo_icon[1] == 0x7F7F;
    for (r = 2; r < SL_WHEEL_AKIMBO_ICON_H; r++) {
        unsigned left = sl_wheel_akimbo_icon[r] >> (SL_WHEEL_AKIMBO_ICON_W / 2 + 1);
        if (left == 0 || (sl_wheel_akimbo_icon[r] & 0x7F) == 0) ok = 0;   /* a grip each side */
        if (left & 0x78) ok = 0;                 /* cells 0-3: nothing under the muzzle half */
    }
    check("... two full slides over two grips, the grips at the middle (two pistols back to back)", ok, "");
    check("... six rows, inside the label's seven", SL_WHEEL_AKIMBO_ICON_H <= SL_WOL_CELL_H, "");

    /* THE PLACEMENT: from 640 x 480 up the cue and the word fit the slice
     * chord together, as one block centred where the label alone would be,
     * with the gap between them; every corner of the cue, the word and the
     * NO PAIR row lies inside that AKIMBO slot's own slice. */
    for (i = 0; i < (int) (sizeof sizes / sizeof sizes[0]); i++) {
        int w = sizes[i][0], h = sizes[i][1];
        float rad = sl_wheel_radius_px(w, h);
        int limit = sl_wheel_slot_limit_px(rad);
        int tw = sl_wol_text_w("AKIMBO", 1), bw = SL_WHEEL_AKIMBO_ICON_W + SL_WHEEL_AKIMBO_GAP + tw;
        for (k = 0; k < 2; k++) {
            int slot = akimbo_slot[k];
            double ang = slot * 2.0 * 3.14159265358979 / SL_WHEEL_SLOTS;
            float cx = w * 0.5f, cy = h * 0.5f;
            float sx = cx + (float) sin(ang) * rad * 0.70f, sy = cy - (float) cos(ang) * rad * 0.70f;
            float ix = -1.0f, lcx = -1.0f;
            int got = sl_wheel_akimbo_layout(sx, "AKIMBO", limit, &ix, &lcx);
            double lx0 = lcx - tw * 0.5, lx1 = lcx + tw * 0.5;
            double ytop = sy - 24.0, ybot = sy - 24.0 + SL_WOL_CELL_H;
            int np = sl_wol_text_w("NO PAIR", 1);
            double nx0 = sx - np * 0.5, nx1 = sx + np * 0.5, ny0 = sy - 12.0, ny1 = sy - 12.0 + SL_WOL_CELL_H;
            int inside = in_slice(ix, ytop, cx, cy, rad, slot) && in_slice(ix, ybot, cx, cy, rad, slot)
                      && in_slice(lx1, ytop, cx, cy, rad, slot) && in_slice(lx1, ybot, cx, cy, rad, slot)
                      && in_slice(nx0, ny0, cx, cy, rad, slot) && in_slice(nx1, ny1, cx, cy, rad, slot)
                      && in_slice(nx0, ny1, cx, cy, rad, slot) && in_slice(nx1, ny0, cx, cy, rad, slot);
            snprintf(msg, sizeof msg, "%dx%d slot %d: limit %d block %d, icon x %.1f label %.1f..%.1f (sx %.1f)",
                     w, h, slot, limit, bw, ix, lx0, lx1, sx);
            check("AKIMBO + cue fit the chord, centred, gap kept, inside the slot's slice",
                  got == 1 && bw <= limit && fabs((ix + bw * 0.5) - sx) < 0.01
                  && fabs(lx0 - (ix + SL_WHEEL_AKIMBO_ICON_W + SL_WHEEL_AKIMBO_GAP)) < 0.01
                  && np <= limit && inside, msg);
        }
    }
    /* BELOW THAT the word is drawn alone, where it always was. */
    {
        float rad = sl_wheel_radius_px(320, 240), ix = -1.0f, lcx = -1.0f;
        int limit = sl_wheel_slot_limit_px(rad);
        int got = sl_wheel_akimbo_layout(100.0f, "AKIMBO", limit, &ix, &lcx);
        snprintf(msg, sizeof msg, "limit %d, got %d, label centre %.1f", limit, got, lcx);
        check("320x240: the cue does not fit, the label is centred alone", got == 0 && lcx == 100.0f, msg);
        got = sl_wheel_akimbo_layout(100.0f, NULL, 1000, &ix, &lcx);
        check("no label: no cue", got == 0 && lcx == 100.0f, "");
    }
}

int main(void)
{
    test_reader();
    test_layout();
    test_pointer();
    test_pointer_bounds();
    test_glyphs();
    test_akimbo_cue();
    printf(fails ? "\n%d check(s) failed\n" : "\nALL CHECKS PASSED\n", fails);
    return fails ? 1 : 0;
}
