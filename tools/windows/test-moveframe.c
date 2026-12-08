/*
 * Regression check for the frame a replayed keyboard/mouse movement record is
 * READ on (sl_move_publish_frame_read in src/platform/sl_ultra_shim.c).
 *
 * Linked against the production channel store, src/native/sl_move_channels.c:
 * every publish, game read and recorder peek below goes through its real
 * sl_move_channels_set/get/peek and sl_mouse_look_set/get/peek.
 *
 * LIVE is simulated in the pump's order (sl_ultra_shim.c, the frame loop):
 * the frame's game work reads the channels; then the frame's retraces run,
 * each recording what the store holds (sl_move_record_vi) and bumping the VI
 * count; then the frame's .vis word is written as count - 2
 * (sl_vis_record_frame); then the frame boundary publishes the next input
 * (sl_gfx_poll -> sl_input_live_poll). Spans are 1..4 retraces.
 *
 * REPLAY follows sl_ticks_next for a stamped stream: frame i polls to the
 * head (record[0] for the opening frame, record[i-1] + 2 after it), each poll
 * publishing the next record and advancing the cursor (sl_input_vi_advance ->
 * sl_move_publish_vi); then, when ALIGN is on, publishes the cursor's next
 * record without advancing (sl_move_publish_frame_read), or, when the sidecar
 * has no next record, makes movement and look inactive; then the game reads.
 * The replay side is a transcription of that code; the live side is not.
 *
 * Every frame after the opening one must read on replay exactly what it read
 * live - walk/strafe/turn/pitch, look yaw/pitch and both validity flags -
 * across walk press and release edges, isolated, consecutive, alternating and
 * zero look samples, look and channels going inactive, the first frames and
 * the last, and a sidecar cut short. Exit 0 when every check holds.
 */
#include <stdio.h>
#include <string.h>

extern void sl_move_channels_set(int active, int walk, int strafe, int turn, int pitch);
extern int  sl_move_channels_get(int *walk, int *strafe, int *turn, int *pitch);
extern void sl_move_channels_peek(int *active, int *walk, int *strafe, int *turn, int *pitch);
extern void sl_mouse_look_set(int active, float yaw_deg, float pitch_deg);
extern int  sl_mouse_look_get(float *yaw_deg, float *pitch_deg);
extern void sl_mouse_look_peek(int *active, float *yaw_deg, float *pitch_deg);

#define MAXF 2000
#define MAXR (MAXF * 4 + 8)
#define RECSZ 16

struct read { int ch, w, s, t, p, ml; float y, pi; };
struct intent { int ch, w, s, t, p, ml; float y, pi; };

static unsigned char g_rec[MAXR][RECSZ];
static int g_nrec;
static unsigned g_vis[MAXF];
/* The frame's true VI count before the recorder's clamp at zero. A frame
 * whose PREVIOUS word was clamped (count < 2) cannot have its head placed
 * from the stream, for the pad or for this; real streams clamp only their
 * first two words (measured: 0, 0, 4, 8, ...), before anything is published. */
static unsigned g_adv[MAXF];
static int g_clamped;
static struct read g_live[MAXF], g_rep[MAXF];
static int g_fails, g_checks;

static void check(const char *name, int ok)
{
    g_checks++;
    if (!ok) g_fails++;
    printf("%s  %s\n", ok ? "ok  " : "FAIL", name);
}

static void w32(unsigned char *p, unsigned v)
{ p[0] = (unsigned char) (v >> 24); p[1] = (unsigned char) (v >> 16); p[2] = (unsigned char) (v >> 8); p[3] = (unsigned char) v; }
static unsigned r32(const unsigned char *p)
{ return ((unsigned) p[0] << 24) | ((unsigned) p[1] << 16) | ((unsigned) p[2] << 8) | p[3]; }

/* sl_move_record_vi's encoding, from what the store holds */
static void record_now(unsigned char *w)
{
    int a, wk, s, t, p, ml;
    float y, pi;
    union { unsigned u; float f; } c;
    sl_move_channels_peek(&a, &wk, &s, &t, &p);
    sl_mouse_look_peek(&ml, &y, &pi);
    memset(w, 0, RECSZ);
    w[0] = (unsigned char) ((a ? 1 : 0) | (ml ? 2 : 0));
    w[1] = (unsigned char) (signed char) wk; w[2] = (unsigned char) (signed char) s;
    w[3] = (unsigned char) (signed char) t;  w[4] = (unsigned char) (signed char) p;
    c.f = y;  w32(w + 8, c.u);
    c.f = pi; w32(w + 12, c.u);
}

/* sl_move_apply's decoding */
static void apply(const unsigned char *b)
{
    union { unsigned u; float f; } y, p;
    y.u = r32(b + 8); p.u = r32(b + 12);
    sl_move_channels_set(b[0] & 1, (signed char) b[1], (signed char) b[2], (signed char) b[3], (signed char) b[4]);
    sl_mouse_look_set((b[0] >> 1) & 1, y.f, p.f);
}

static void game_read(struct read *r)
{
    memset(r, 0, sizeof *r);
    r->ch = sl_move_channels_get(&r->w, &r->s, &r->t, &r->p);
    r->ml = sl_mouse_look_get(&r->y, &r->pi);
}

static int same(const struct read *a, const struct read *b)
{
    if (a->ch != b->ch || a->ml != b->ml) return 0;
    if (a->ch && (a->w != b->w || a->s != b->s || a->t != b->t || a->p != b->p)) return 0;
    if (a->ml && (memcmp(&a->y, &b->y, 4) != 0 || memcmp(&a->pi, &b->pi, 4) != 0)) return 0;
    return 1;
}

static unsigned g_lcg;
static unsigned rnd(void) { g_lcg = g_lcg * 1103515245u + 12345u; return (g_lcg >> 16) & 0x7fff; }

/* The input each frame boundary publishes, by scenario. */
static void intent_for(int sc, int f, int n, struct intent *in)
{
    memset(in, 0, sizeof *in);
    in->ch = 1; in->ml = 1;
    switch (sc) {
    case 0: /* mixed */
        if ((f >= 50 && f <= 120) || f == 200 || f == 201 || f == 260) in->w = 70;
        if (f == 30) in->y = 0.6f;
        if (f >= 140 && f <= 150) in->y = 1.05f * (float) (f - 139);
        if (f >= 160 && f <= 180 && (f & 1)) { in->y = -0.6f; in->pi = 0.15f; }
        if (f >= 300 && f <= 310) { in->y = 10.2f; in->pi = -1.8f; in->t = 70; }
        if (f >= 320 && f <= 330) in->ml = 0;
        if (f >= 340 && f <= 345) { in->ch = 0; in->ml = 0; }
        if (f >= 350 && f <= 352) { in->s = -70; in->p = 31; }
        break;
    case 1: case 2: /* fixed spans: alternating look, a walk press and release */
        if (f >= 10 && f <= 40) in->w = 70;
        if (f & 1) in->y = 0.15f * (float) (f % 7);
        break;
    case 3: /* the first frames */
        if (f <= 3) { in->w = 70; in->y = 2.1f; in->pi = 0.3f; }
        break;
    case 4: /* the last frames */
        if (f >= n - 3) { in->w = 70; in->y = 3.15f; }
        break;
    default: /* a held walk and look up to the end of the sidecar */
        if (f >= 15) { in->w = 70; in->y = 3.15f; in->pi = 0.3f; }
        break;
    }
}

/* Simulate live for n frames; spans: 0 random 1..4, else fixed. */
static void live(int sc, int n, int fixed_span)
{
    unsigned adv = 0;
    int f, k;
    struct intent in;

    sl_move_channels_set(0, 0, 0, 0, 0);
    sl_mouse_look_set(0, 0.0f, 0.0f);
    g_nrec = 0;
    for (f = 0; f < n; f++) {
        int span = fixed_span ? fixed_span : 1 + (int) (rnd() % 4);
        game_read(&g_live[f]);                         /* game work */
        for (k = 0; k < span; k++) {                   /* the frame's retraces */
            record_now(g_rec[g_nrec++]);
            adv++;
        }
        g_vis[f] = adv > 2 ? adv - 2 : 0;              /* sl_vis_record_frame */
        g_adv[f] = adv;
        intent_for(sc, f, n, &in);                     /* frame boundary poll */
        sl_move_channels_set(in.ch, in.w, in.s, in.t, in.p);
        sl_mouse_look_set(in.ml, in.y, in.pi);
    }
}

/* align: 0 no frame read (the pre-r070 replay); ALIGN_KEEP_AT_END the frame
 * read leaving the store alone when no next record exists (r070, the control
 * for the end-of-sidecar case); ALIGN_NEUTRAL_AT_END the frame read making
 * the channels inactive there (the current code). */
#define ALIGN_KEEP_AT_END    1
#define ALIGN_NEUTRAL_AT_END 2

/* Replay n frames over the first nrec records; returns mismatching frames
 * (opening frame excluded) and the count of frames with no next record. */
static int replay(int n, int nrec, int align, int *misses, int *roundtrip_bad, int *edge_bad)
{
    unsigned polls = 0, pos = 0, head_prev = 0, target;
    int had = 0, f, bad = 0, frame_read;
    unsigned char back[RECSZ];

    sl_move_channels_set(0, 0, 0, 0, 0);
    sl_mouse_look_set(0, 0.0f, 0.0f);
    *misses = 0;
    *roundtrip_bad = 0;
    *edge_bad = 0;
    for (f = 0; f < n; f++) {
        target = g_vis[f];
        frame_read = 0;
        if (had) { target = head_prev + 2u; frame_read = 1; }
        head_prev = g_vis[f];
        had = 1;
        while (polls < target) {                       /* sl_input_vi_advance */
            if (pos < (unsigned) nrec) {
                apply(g_rec[pos]);
                record_now(back);                      /* re-record: VI N writes record N */
                if (memcmp(back, g_rec[pos], RECSZ) != 0) (*roundtrip_bad)++;
                pos++;
            } else {
                sl_move_channels_set(0, 0, 0, 0, 0);
                sl_mouse_look_set(0, 0.0f, 0.0f);
            }
            polls++;
        }
        if (align && frame_read) {                     /* sl_move_publish_frame_read */
            if (pos < (unsigned) nrec) {
                apply(g_rec[pos]);
            } else {
                (*misses)++;
                if (align == ALIGN_NEUTRAL_AT_END) {   /* neutral after the end */
                    sl_move_channels_set(0, 0, 0, 0, 0);
                    sl_mouse_look_set(0, 0.0f, 0.0f);
                }
            }
        }
        game_read(&g_rep[f]);
        if (f > 0 && g_adv[f - 1] < 2u) {
            g_clamped++;
            continue;
        }
        if (f > 0 && !same(&g_rep[f], &g_live[f])) {
            bad++;
            /* a walk edge: a frame whose live walk differs from the frame
             * before it */
            if (g_live[f].w != g_live[f - 1].w) (*edge_bad)++;
        }
    }
    return bad;
}

static int walk_edges(int n)
{
    int f, e = 0;
    for (f = 1; f < n; f++) if (g_live[f].ch && g_live[f - 1].ch && g_live[f].w != g_live[f - 1].w) e++;
    return e;
}

static int look_samples(int n)
{
    int f, s = 0;
    for (f = 1; f < n; f++) if (g_live[f].ml && (g_live[f].y != 0.0f || g_live[f].pi != 0.0f)) s++;
    return s;
}

int main(void)
{
    static const struct { const char *name; int sc, n, span; } cases[] = {
        { "mixed, spans 1..4 (seed 1)", 0, 400, 0 },
        { "mixed, spans 1..4 (seed 2)", 0, 400, 0 },
        { "alternating look, span 1", 1, 60, 1 },
        { "alternating look, span 2", 2, 60, 2 },
        { "alternating look, span 3", 2, 60, 3 },
        { "the first frames", 3, 20, 0 },
        { "the last frames", 4, 40, 0 },
    };
    unsigned i;
    char name[160];
    int misses, rt, eb, bad_on, bad_off;

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        g_lcg = 1u + i;
        live(cases[i].sc, cases[i].n, cases[i].span);
        g_clamped = 0;
        bad_on = replay(cases[i].n, g_nrec, ALIGN_NEUTRAL_AT_END, &misses, &rt, &eb);
        snprintf(name, sizeof name, "%s: every frame reads its live record (%d look samples, %d walk edges, "
                 "%d records; %d frame(s) after a clamped .vis word not compared)",
                 cases[i].name, look_samples(cases[i].n), walk_edges(cases[i].n), g_nrec, g_clamped);
        check(name, bad_on == 0 && misses == 0);
        snprintf(name, sizeof name, "%s: walk edges read on the live frame", cases[i].name);
        check(name, eb == 0);
        snprintf(name, sizeof name, "%s: re-recording the replay writes record N at VI N", cases[i].name);
        check(name, rt == 0);
        bad_off = replay(cases[i].n, g_nrec, 0, &misses, &rt, &eb);
        snprintf(name, sizeof name, "%s: control without the frame read diverges (%d frames)", cases[i].name, bad_off);
        check(name, bad_off > 0);
    }

    /* A sidecar cut short: frames whose next record exists still align; the
     * rest are counted as misses, and nothing reads past the end. */
    g_lcg = 99u;
    live(0, 400, 0);
    {
        int cut = g_nrec - 37;
        int f, bad_with = 0, after = 0, active_after = 0;
        replay(400, cut, ALIGN_NEUTRAL_AT_END, &misses, &rt, &eb);
        for (f = 1; f < 400; f++) {
            unsigned need = g_vis[f - 1] + 2u;
            if ((int) need < cut && !same(&g_rep[f], &g_live[f])) bad_with++;
            if ((int) need >= cut) { after++; if (g_rep[f].ch || g_rep[f].ml) active_after++; }
        }
        snprintf(name, sizeof name, "cut sidecar: frames with a next record still align (%d misses counted)", misses);
        check(name, bad_with == 0 && misses > 0);
        snprintf(name, sizeof name, "cut sidecar: all %d frames past the end read neutral movement and look", after);
        check(name, after > 0 && active_after == 0);
    }

    /* THE END OF THE SIDECAR WITH NO FURTHER POLL. The last available record
     * holds a held walk and a non-zero look; the frame whose read needs the
     * record after it polls exactly up to the end, and the frames after that
     * poll nothing (their .vis words do not advance). Every one of them must
     * read neutral; the r070 behaviour is the control that must not. */
    g_lcg = 7u;
    live(5, 30, 1);
    {
        int k = 25, f, nrec = (int) (g_vis[k - 1] + 2u), neutral = 0, stale = 0;
        unsigned char *last;
        for (f = k; f < 30; f++)
            g_vis[f] = g_vis[k - 1];                  /* no further poll */
        last = g_rec[nrec - 1];
        check("end case: the last available record holds walk 70 and a non-zero look",
              (last[0] & 3) == 3 && (signed char) last[1] == 70 && r32(last + 8) != 0u);
        replay(30, nrec, ALIGN_NEUTRAL_AT_END, &misses, &rt, &eb);
        for (f = k; f < 30; f++)
            if (!g_rep[f].ch && !g_rep[f].ml) neutral++;
        snprintf(name, sizeof name, "end case: frames %d..29 read neutral (%d of %d; %d no-next-record reads)",
                 k, neutral, 30 - k, misses);
        check(name, neutral == 30 - k && misses == 30 - k);
        replay(30, nrec, ALIGN_KEEP_AT_END, &misses, &rt, &eb);
        for (f = k; f < 30; f++)
            if (g_rep[f].ch && g_rep[f].w == 70 && g_rep[f].ml && g_rep[f].y != 0.0f) stale++;
        snprintf(name, sizeof name, "end case control (store left alone): %d of %d frames read the last walk and look",
                 stale, 30 - k);
        check(name, stale == 30 - k);
    }

    printf("%d of %d checks passed\n", g_checks - g_fails, g_checks);
    return g_fails ? 1 : 0;
}
