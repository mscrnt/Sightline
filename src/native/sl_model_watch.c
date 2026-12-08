/* Rolling model-pointer witness for native playtest recordings.
 *
 * The crash report can identify damaged model fields, but only after the
 * fault.  This witness retains the last pointer changes and reports the first
 * noncanonical value while the game is still advancing.  It is read-only and
 * inert unless SL_RUN_TRACE or SL_MODEL_WATCH is enabled.  Sampling is once
 * per pumped frame, so the report names the first observed frame, not the
 * instruction that wrote the value.
 */
#if !defined(__sgi) && defined(_WIN64)

#include <ultra64.h>
#include <bondgame.h>
#include "model.h"
#include "objecthandler.h"

extern char *getenv(const char *);
extern int fprintf(void *, const char *, ...);
extern int fflush(void *);
extern int snprintf(char *, unsigned int, const char *, ...);
extern void *stderr;

#define SL_MW_MAX_SLOTS 1024
#define SL_MW_FIELDS 5
#define SL_MW_EVENTS 256
#define SL_MW_USER_MAX ((uintptr_t) 0x00007fffffffffffULL)

typedef struct {
    uintptr_t value[SL_MW_FIELDS];
    unsigned char seen;
    unsigned char render_pos_ready;
    unsigned char warned;
} SlModelWatchSnapshot;

typedef struct {
    s32 frame, stage, slot;
    unsigned char animated, field;
    uintptr_t before, after;
} SlModelWatchEvent;

static SlModelWatchSnapshot g_mw_plain[SL_MW_MAX_SLOTS];
static SlModelWatchSnapshot g_mw_anim[SL_MW_MAX_SLOTS];
static SlModelWatchEvent g_mw_events[SL_MW_EVENTS];
static unsigned g_mw_next, g_mw_count;
static const void *g_mw_plain_base, *g_mw_anim_base;
static s32 g_mw_stage = -1;
static s32 g_mw_plain_count, g_mw_anim_count;
static int g_mw_checked, g_mw_on, g_mw_bad;

static const char *const g_mw_names[SL_MW_FIELDS] = {
    "obj", "render_pos", "datas", "attachedto", "attachedto_objinst"
};

static int sl_mw_invalid(uintptr_t value)
{
    return value != 0 && (value < 0x10000 || value > SL_MW_USER_MAX);
}

static void sl_mw_dump(s32 frame, s32 stage, int animated, s32 slot,
                       int field, uintptr_t value)
{
    unsigned i;
    fprintf(stderr, "sl_model_watch: %s frame=%d stage=%d pool=%s"
                    " slot=%d field=%s value=%p history=%u\n",
            g_mw_bad == 1 ? "FIRST_BAD" : "BAD",
            (int) frame, (int) stage, animated ? "anim" : "model",
            (int) slot, g_mw_names[field], (void *) value, g_mw_count);
    for (i = 0; i < g_mw_count; i++) {
        const SlModelWatchEvent *e =
            &g_mw_events[(g_mw_next + SL_MW_EVENTS - g_mw_count + i)
                         % SL_MW_EVENTS];
        fprintf(stderr, "sl_model_watch: change frame=%d stage=%d pool=%s"
                        " slot=%d field=%s old=%p new=%p\n",
                (int) e->frame, (int) e->stage,
                e->animated ? "anim" : "model", (int) e->slot,
                g_mw_names[e->field], (void *) e->before, (void *) e->after);
    }
    fflush(stderr);
}

static void sl_mw_one(const Model *m, SlModelWatchSnapshot *snap,
                      s32 frame, s32 stage, int animated, s32 slot)
{
    uintptr_t now[SL_MW_FIELDS];
    int field;
    now[0] = (uintptr_t) m->obj;
    now[1] = (uintptr_t) m->render_pos;
    now[2] = (uintptr_t) m->datas;
    now[3] = (uintptr_t) m->attachedto;
    now[4] = (uintptr_t) m->attachedto_objinst;
    if (snap->seen && now[0] != snap->value[0]) {
        snap->render_pos_ready = 0;
        snap->warned = 0;
    }
    for (field = 0; field < SL_MW_FIELDS; field++) {
        if (snap->seen && now[field] != snap->value[field]) {
            SlModelWatchEvent *e = &g_mw_events[g_mw_next];
            e->frame = frame;
            e->stage = stage;
            e->slot = slot;
            e->animated = (unsigned char) animated;
            e->field = (unsigned char) field;
            e->before = snap->value[field];
            e->after = now[field];
            g_mw_next = (g_mw_next + 1) % SL_MW_EVENTS;
            if (g_mw_count < SL_MW_EVENTS) g_mw_count++;
        }
        snap->value[field] = now[field];
        /* render_pos is assigned by instcalcmatrices, not modelInit. Its
         * initial bytes may be stale until this slot has rendered once. */
        if (field == 1 && now[field] != 0 && !sl_mw_invalid(now[field]))
            snap->render_pos_ready = 1;
        if (m->obj != NULL && sl_mw_invalid(now[field])
            && (field != 1 || snap->render_pos_ready)
            && !(snap->warned & (1u << field))) {
            snap->warned |= (unsigned char) (1u << field);
            g_mw_bad++;
            if (g_mw_bad <= 8)
                sl_mw_dump(frame, stage, animated, slot, field, now[field]);
            else if (g_mw_bad == 9)
                fprintf(stderr, "sl_model_watch: further alert dumps suppressed for stage %d\n", (int) stage);
        }
    }
    snap->seen = 1;
}

void sl_model_watch_frame(s32 frame)
{
    s32 stage, i;
    if (!g_mw_checked) {
        const char *e = getenv("SL_MODEL_WATCH");
        const char *trace = getenv("SL_RUN_TRACE");
        g_mw_on = (e != NULL && *e != '\0' && *e != '0')
               || (trace != NULL && *trace != '\0' && *trace != '0');
        g_mw_checked = 1;
        if (g_mw_on)
            fprintf(stderr, "sl_model_watch: armed history=%d slots=%d\n",
                    SL_MW_EVENTS, SL_MW_MAX_SLOTS);
    }
    if (!g_mw_on) return;
    stage = (s32) bossGetStageNum();
    if (stage != g_mw_stage || g_ModelSlots != g_mw_plain_base
        || g_AnimModelSlots != g_mw_anim_base
        || g_MaxModelSlots != g_mw_plain_count
        || g_MaxAnimModelSlots != g_mw_anim_count) {
        g_mw_stage = stage;
        g_mw_plain_base = g_ModelSlots;
        g_mw_anim_base = g_AnimModelSlots;
        g_mw_plain_count = g_MaxModelSlots;
        g_mw_anim_count = g_MaxAnimModelSlots;
        g_mw_next = g_mw_count = 0;
        g_mw_bad = 0;
        for (i = 0; i < SL_MW_MAX_SLOTS; i++) {
            g_mw_plain[i].seen = 0;
            g_mw_plain[i].render_pos_ready = 0;
            g_mw_plain[i].warned = 0;
            g_mw_anim[i].seen = 0;
            g_mw_anim[i].render_pos_ready = 0;
            g_mw_anim[i].warned = 0;
        }
        fprintf(stderr, "sl_model_watch: frame=%d stage=%d pools=%p/%d,%p/%d\n",
                (int) frame, (int) stage, g_ModelSlots, (int) g_MaxModelSlots,
                g_AnimModelSlots, (int) g_MaxAnimModelSlots);
    }
    if (g_ModelSlots != NULL && g_MaxModelSlots > 0
        && g_MaxModelSlots <= SL_MW_MAX_SLOTS)
        for (i = 0; i < g_MaxModelSlots; i++)
            sl_mw_one(&g_ModelSlots[i].model, &g_mw_plain[i],
                      frame, stage, 0, i);
    if (g_AnimModelSlots != NULL && g_MaxAnimModelSlots > 0
        && g_MaxAnimModelSlots <= SL_MW_MAX_SLOTS)
        for (i = 0; i < g_MaxAnimModelSlots; i++)
            sl_mw_one(&g_AnimModelSlots[i].model, &g_mw_anim[i],
                      frame, stage, 1, i);
}

/* The crash reporter calls this after its model census. Keep the crash file
 * useful even when a different fault happens before a noncanonical pointer
 * is sampled. Never touch game memory from the faulting thread. */
s32 sl_model_watch_recent(char *out, s32 capacity)
{
    unsigned i, n;
    s32 used = 0;
    if (out == NULL || capacity < 128 || !g_mw_on) return 0;
    n = g_mw_count < 64 ? g_mw_count : 64;
    used = snprintf(out, (unsigned) capacity,
                    "\n[model-pointer-history]\n"
                    "model-watch-stage %d bad-alerts %d recent-changes %u/%u\n",
                    (int) g_mw_stage, g_mw_bad, n, g_mw_count);
    for (i = 0; i < n && used < capacity - 128; i++) {
        const SlModelWatchEvent *e =
            &g_mw_events[(g_mw_next + SL_MW_EVENTS - n + i)
                         % SL_MW_EVENTS];
        int wrote = snprintf(out + used, (unsigned) (capacity - used),
                             "model-change frame=%d pool=%s slot=%d %s %p -> %p\n",
                             (int) e->frame, e->animated ? "anim" : "model",
                             (int) e->slot, g_mw_names[e->field],
                             (void *) e->before, (void *) e->after);
        if (wrote <= 0 || wrote >= capacity - used) break;
        used += wrote;
    }
    return used;
}
#endif
