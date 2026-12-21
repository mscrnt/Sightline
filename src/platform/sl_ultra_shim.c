/**
 * sl_ultra_shim.c - libultra on the host, recv-pump model.
 *
 * Design: docs/decisions/native-boot.md. The scheduler thread never runs;
 * instead, BLOCKING ON AN EMPTY QUEUE IS THE FRAME BOUNDARY. When the game
 * blocks on the frame queue, the pump advances fixed-step time and delivers
 * a retrace message. The game believes a scheduler exists; the scheduler is
 * the act of waiting.
 *
 * Time is deterministic from tick one: osGetCount is base + frame * step.
 * Phase 0 proved real time must never reach the sim.
 *
 * Host headers only - the SDK include tree shadows compiler headers.
 */
#include <stdarg.h>
#include "../sl_asan.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif
#include "sl_acmd.h"

typedef int32_t  s32;
typedef uint32_t u32;
typedef int64_t  s64;
typedef uint64_t u64;

#define SL_LOG(...) do { if (getenv("SL_SHIM_LOG")) fprintf(stderr, "[shim] " __VA_ARGS__); } while (0)

/* ---- the real OSMesgQueue layout (32-bit), messages in the CALLER's buffer.
 * v1 overlaid a fat struct on the game's 24-byte object - silent corruption.
 */
typedef struct {
    void *mtqueue;      /* waiting threads - unused, single-threaded */
    void *fullqueue;
    s32   validCount;
    s32   first;
    s32   msgCount;
    void **msg;
} sl_OSMesgQueue;

void osCreateMesgQueue(sl_OSMesgQueue *q, void **buf, s32 count)
{
    q->mtqueue = q->fullqueue = 0;
    q->validCount = 0;
    q->first = 0;
    q->msgCount = count;
    q->msg = buf;
}

static unsigned sl_frame;
static u32 sl_count_extra;
/* VIs elapsed since the last game-frame boundary. The hardware's
 * waitForNextFrame busy-waits on osGetCount and hands updateFrameCounters the
 * number of VI periods that actually passed (frametiming.c:80-89), so that is
 * what the native default has to be too. Counted at the retrace, consumed and
 * cleared at the frame boundary in sl_ticks_next. */
static u32 sl_vi_elapsed;
static u32 sl_boot_elapsed;   /* frames of load time to inject, from env */
static FILE *sl_trace_f;
static u32 sl_trace_skip;
static u32 sl_trace_tick_no;
/* The scheduler thread never runs natively, so osSendMesg to its command
 * queue is intercepted and each task's own reply message is delivered to the
 * task's own reply queue on the next frame pump. Mirror src/sched.h and
 * include/PR/sptask.h, preserving their pointer-width layout. */
#ifdef _WIN64
typedef struct {
    uint32_t type, flags;
    uint64_t *ucode_boot;
    uint32_t ucode_boot_size;
    uint64_t *ucode;
    uint32_t ucode_size;
    uint64_t *ucode_data;
    uint32_t ucode_data_size;
    uint64_t *dram_stack;
    uint32_t dram_stack_size;
    uint64_t *output_buff, *output_buff_size, *data_ptr;
    uint32_t data_size;
    uint64_t *yield_data_ptr;
    uint32_t yield_data_size;
} sl_OSTask_t;
#endif
typedef struct sl_OSScTask_s {
    struct sl_OSScTask_s *next;
    unsigned state, flags;
    void *framebuffer;
#ifdef _WIN64
    sl_OSTask_t list;
#else
    unsigned char list[0x40];
#endif
    sl_OSMesgQueue *msgQ;
    void *msg;
} sl_OSScTask;
#ifdef _WIN64
typedef char sl_task_layout_check[
    __builtin_offsetof(sl_OSScTask, msgQ) == 0x90 &&
    __builtin_offsetof(sl_OSTask_t, data_ptr) == 0x58 &&
    __builtin_offsetof(sl_OSTask_t, data_size) == 0x60 ? 1 : -1];
#endif
extern sl_OSMesgQueue *sched_cmdQ;                 /* init.c */
static sl_OSScTask *sl_sc_tasks[8];
static unsigned sl_sc_head, sl_sc_count;

s32 osSendMesg(sl_OSMesgQueue *q, void *msg, s32 flag)
{
    (void) flag;
    if (q && q == sched_cmdQ) {
        sl_OSScTask *t = msg;
        if (sl_sc_count < 8)
            sl_sc_tasks[(sl_sc_head + sl_sc_count++) & 7] = t;
#ifdef _WIN64
        SL_LOG("sched task @%p dl=%p msgQ=%p frame=%u\n",
               (void *) t, (void *) t->list.data_ptr,
               (void *) t->msgQ, sl_frame);
#else
        SL_LOG("sched task @%p dl=%p msgQ=%p frame=%u\n",
               (void *) t, (void *) *(unsigned *) (t->list + 0x30),
               (void *) t->msgQ, sl_frame);
#endif
        return 0;
    }
    if (q->validCount >= q->msgCount)
        return -1;
    q->msg[(q->first + q->validCount) % q->msgCount] = msg;
    q->validCount++;
    return 0;
}

s32 osJamMesg(sl_OSMesgQueue *q, void *msg, s32 flag) { return osSendMesg(q, msg, flag); }

/* The cooperative stand-in for "the RSP has finished THIS task".
 *
 * amMain blocks on the audio reply queue inside the same iteration that
 * submitted the task (audi.c:633), so the audio manager's completion must be
 * available before its step ends - not on some later pump. Leaving it to the
 * pump's own delivery block below would put lastInfo one audio frame behind
 * and hand osAiSetNextBuffer the wrong buffer.
 *
 * Deliver the OLDEST pending task whose reply goes to q and compact it out of
 * the ring, so the pump's block - which exists to serve the queue the CALLER
 * is blocked on - never sees it. Returns 1 if one was completed.
 */
/* THE RSP'S SIDE OF AN AUDIO TASK.
 *
 * Wiring the accepted interpreter to the stream the manager now emits, so
 * something actually executes it. DEFAULT ON as of this change; SL_ACMD_EXEC=0
 * is the control that restores the old silence.
 *
 * The default used to be OFF, and the reason it gave is no longer true: it
 * named ENVMIXER and SETVOL as returning SL_ACMD_ERR_OPCODE and ADPCM as
 * gated off, so that a voice-bearing task would abort at its first unsupported
 * opcode. All three are implemented and ADPCM defaults on, and the fixture
 * says so rather than the comment: on facility/900/pinned seed the manager's
 * OWN stream runs 449 tasks, 449 complete without fault, 356263 commands, and
 * the submitted PCM goes from 0 nonzero samples to 291901 of 658592. Left off,
 * nothing executed the list and every buffer the game handed the DAC was the
 * zero-filled arena - the whole native audio path terminated in silence for a
 * reason that had nothing to do with audio.
 *
 * Completion is still NOT acceptance, and sl_acmd_exec_report keeps saying so:
 * the run leans on the ungrounded RESAMPLE state writeback and on the derived
 * ADPCM arithmetic, both counted as interface. A task that aborted produced no
 * audio and must not be counted as one that ran.
 *
 * The window is the music heap and nothing else. Every buffer an audio task
 * touches is allocated from it, and an address outside it returns
 * SL_ACMD_ERR_DRAM instead of reaching memory.
 *
 * Words are passed straight through: the native command list is already
 * host-order, which is exactly what sl_acmd_exec documents itself as taking,
 * so a transport byte-order mistake cannot be confused with a semantics one.
 */
static int sl_acmd_exec_on(void)
{
    static int m = -1;
    if (m < 0) { const char *e = getenv("SL_ACMD_EXEC"); m = !(e && !strcmp(e, "0")); }
    return m;
}

static sl_acmd_state sl_acmd_rsp;
static int sl_acmd_ready;
unsigned long sl_acmd_tasks_run, sl_acmd_tasks_ok, sl_acmd_cmds_run;
unsigned long sl_acmd_tasks_state, sl_acmd_tasks_rsinit, sl_acmd_tasks_adpcm;
unsigned long sl_acmd_err_n[8];
static int sl_acmd_first_err = -1;
static unsigned sl_acmd_first_err_op, sl_acmd_first_err_idx, sl_acmd_first_err_addr;

#ifdef SL_ALHEAP_TRACE
/* COMMAND-LEVEL BISECT of the produced signal, gated on SL_ACMD_BISECT=<task>.
 *
 * The submitted PCM is a smooth waveform multiplied by (-1)^n, and that is a
 * property of the OUTPUT. This finds the command that introduces it, without
 * touching the interpreter: sl_acmd_exec has no per-call setup - it is a plain
 * loop over commands with every piece of state in the sl_acmd_state - so
 * calling it one command at a time is exactly equivalent to calling it once
 * with all of them. The bisect is therefore not a second implementation of
 * anything, which is what would make its answer worthless.
 *
 * The metric is the lag-1 autocorrelation of the DMEM buffer region read as
 * big-endian s16. A smooth signal sits near +1; the (-1)^n modulation drives it
 * hard negative. Reported per command that CHANGES the region, so the first
 * negative r1 names its own producer.
 */
static double sl_bis_r1(const sl_acmd_state *s, uint32_t off, uint32_t bytes,
                        double *rms_out)
{
    long i, n = 0;
    double m = 0.0, ss = 0.0, cc = 0.0;
    static short v[SL_DMEM_SIZE / 2];
    *rms_out = 0.0;
    if (off + bytes > SL_DMEM_SIZE || bytes < 8) return 0.0;
    for (i = (long) off; i + 1 < (long) (off + bytes); i += 2)
        v[n++] = (short) ((s->dmem[i] << 8) | s->dmem[i + 1]);
    if (n < 4) return 0.0;
    for (i = 0; i < n; i++) m += v[i];
    m /= (double) n;
    for (i = 0; i < n; i++) ss += ((double) v[i] - m) * ((double) v[i] - m);
    for (i = 0; i + 1 < n; i++)
        cc += ((double) v[i] - m) * ((double) v[i + 1] - m);
    ss /= (double) n; cc /= (double) (n - 1);
    *rms_out = ss > 0.0 ? __builtin_sqrt(ss) : 0.0;
    return ss > 0.0 ? cc / ss : 0.0;
}

static const char *sl_bis_opname(int op)
{
    static const char *n[16] = {"SPNOOP","ADPCM","CLEARBUFF","ENVMIXER","LOADBUFF",
        "RESAMPLE","SAVEBUFF","SEGMENT","SETBUFF","SETVOL","DMEMMOVE","LOADADPCM",
        "MIXER","INTERLEAVE","POLEF","SETLOOP"};
    return n[op & 15];
}

static void sl_acmd_bisect(sl_acmd_state *st, const unsigned *w, unsigned n)
{
    unsigned k;
    fprintf(stderr, "ACMDBISECT commands=%u  (r1 of the region each command "
                    "WRITES - the live SETBUFF out/count - read big-endian s16)\n", n);
    for (k = 0; k < n; k++) {
        int op = (int) (w[2 * k] >> 24);
        uint32_t out, cnt; double r1, rms;
        int rc = sl_acmd_exec(st, w + 2 * k, 1);
        out = sl_acmd_sget(st, 0x02);
        cnt = sl_acmd_sget(st, 0x04);
        /* only the opcodes that PRODUCE sample data are worth a number; the
         * rest write no buffer and their r1 would just repeat the last one */
        if (op == 1 || op == 3 || op == 5 || op == 12 || op == 13 || op == 14) {
            r1 = sl_bis_r1(st, out, cnt, &rms);
            fprintf(stderr, "  %5u %-11s w0=%08x w1=%08x out=%04x cnt=%04x "
                            "rms=%9.1f r1=%+.3f%s\n",
                    k, sl_bis_opname(op), w[2 * k], w[2 * k + 1], out, cnt,
                    rms, r1, r1 < -0.3 ? "   ALTERNATING" : "");
            /* POLEF is a RECURSION, so its coefficients decide whether it
             * smooths or rings at Nyquist. Print the table LOADADPCM put there,
             * because "the filter is wrong" and "the filter was handed the
             * wrong numbers" are different defects with different owners. */
            if (op == 14) {
                int q; fprintf(stderr, "        coef[%d]:", st->coef_len);
                for (q = 0; q < st->coef_len && q < 16; q++)
                    fprintf(stderr, " %6d", st->coef[q]);
                fprintf(stderr, "\n");
            }
        }
        if (rc != SL_ACMD_OK) {
            fprintf(stderr, "  ABORT at %u: %s\n", k, sl_acmd_errstr(rc));
            return;
        }
    }
}

#endif /* SL_ALHEAP_TRACE */

static void sl_acmd_run_task(sl_OSScTask *t)
{
#ifdef _WIN64
    const unsigned *w = (const unsigned *)t->list.data_ptr;
    unsigned bytes = t->list.data_size;
#else
    const unsigned *w = *(const unsigned **) (t->list + 0x30);   /* data_ptr  */
    unsigned bytes    = *(const unsigned *)  (t->list + 0x34);   /* data_size */
#endif
    int rc;

    if (!sl_acmd_exec_on() || w == 0 || bytes < 8)
        return;
    if (!sl_acmd_ready) {
        void *base = 0; unsigned len = 0;
        extern void sl_music_heap_window(void **base, unsigned *len);
        sl_music_heap_window(&base, &len);
        if (base == 0 || len == 0)
            return;                       /* heap not up yet - nothing to run */
        sl_acmd_init(&sl_acmd_rsp, (unsigned char *) base,
#ifdef _WIN64
                     0x10000u, len);
#else
                     (unsigned) (unsigned long) base, len);
#endif
        sl_acmd_ready = 1;
    }
    { extern unsigned long sl_acmd_adpcm_cmds;
      unsigned long b_st = sl_acmd_ungrounded_state,
                    b_rs = sl_acmd_ungrounded_rsinit,
                    b_ad = sl_acmd_adpcm_cmds;
#ifdef SL_ALHEAP_TRACE
      { static long bis = -2; static long seen;
        if (bis == -2) { const char *e = getenv("SL_ACMD_BISECT");
                         bis = e ? atol(e) : -1; }
        seen++;
        if (bis == seen) { sl_acmd_bisect(&sl_acmd_rsp, w, bytes / 8);
                           rc = SL_ACMD_OK; }
        else rc = sl_acmd_exec(&sl_acmd_rsp, w, bytes / 8); }
#else
      rc = sl_acmd_exec(&sl_acmd_rsp, w, bytes / 8);
#endif
      /* TASKS AFFECTED - a third quantity again, distinct from hits and from
       * commands. Taken at the task boundary because that is what a task
       * boundary is. */
      if (sl_acmd_ungrounded_state  != b_st) sl_acmd_tasks_state++;
      if (sl_acmd_ungrounded_rsinit != b_rs) sl_acmd_tasks_rsinit++;
      if (sl_acmd_adpcm_cmds        != b_ad) sl_acmd_tasks_adpcm++; }
    sl_acmd_tasks_run++;
    sl_acmd_cmds_run += bytes / 8;
    if (rc == SL_ACMD_OK) {
        sl_acmd_tasks_ok++;
    } else {
        if (rc >= 0 && rc < 8) sl_acmd_err_n[rc]++;
        if (sl_acmd_first_err < 0) {
            sl_acmd_first_err = rc;
            sl_acmd_first_err_op = (unsigned) sl_acmd_rsp.err_op;
            sl_acmd_first_err_idx = sl_acmd_rsp.err_index;
            /* the operand itself, so "outside the window" names a REGION
             * rather than being left to inference */
            if (sl_acmd_first_err_idx < bytes / 8)
                sl_acmd_first_err_addr = w[sl_acmd_first_err_idx * 2 + 1];
        }
    }
}

void sl_acmd_exec_report(void)
{
    int i;
    if (!sl_acmd_exec_on()) return;      /* silent when off - it is off by default */
    fprintf(stderr, "ACMDEXEC tasks=%lu completedWithoutFault=%lu commands=%lu\n",
            sl_acmd_tasks_run, sl_acmd_tasks_ok, sl_acmd_cmds_run);
    if (sl_acmd_tasks_run == 0) {
        fprintf(stderr, "  VACUOUS: no audio task was executed.\n");
        return;
    }
    for (i = 0; i < 8; i++)
        if (sl_acmd_err_n[i])
            fprintf(stderr, "  %-22s %lu task(s)\n", sl_acmd_errstr(i), sl_acmd_err_n[i]);
    /* UNGROUNDED PATHS. Each names a branch no measurement grounds. A clean
     * "449 of 449 completed" that silently leaned on one of these is a false
     * pass, so they are reported next to the completion count, never apart
     * from it. SL_ACMD_ADPCM defaults to 1 in this tree, so the ADPCM
     * arithmetic - derived but explicitly NOT accepted - is live here
     * (sl_acmd.c:82-83). */
    { extern unsigned long sl_acmd_cmds_state, sl_acmd_cmds_rsinit;
      extern unsigned long sl_acmd_adpcm_cmds, sl_acmd_adpcm_samples;
      /* Three DIFFERENT quantities per counter, because "counter hits" is not
       * "commands" and neither is "tasks". Units are derived at the increment
       * sites and stated here rather than left to the reader:
       *   negOverflow     one 48-bit accumulator low-half conversion that
       *                   overflowed NEGATIVE (sl_low_sat32, sl_acmd.c:172).
       *                   A per-sample-lane arithmetic event, not a command.
       *   resamplerState  one writeback of the 2-byte RESAMPLE state field at
       *                   +0x10..0x11 (sl_acmd.c:907). Per writeback, and one
       *                   RESAMPLE command performs many.
       *   resampleInit    one A_INIT-only resampler-state initialisation
       *                   copying 4 bytes from shared scratch (sl_acmd.c:946).
       */
      fprintf(stderr, "  ungrounded COUNTER HITS / commands / tasks:\n");
      fprintf(stderr, "    negOverflow    hits=%lu  (per accumulator conversion; "
                      "commands and tasks are 0 while hits are 0)\n",
              sl_acmd_ungrounded_neg);
      fprintf(stderr, "    resamplerState hits=%lu  commands=%lu  tasks=%lu  "
                      "(per 2-byte state writeback)\n",
              sl_acmd_ungrounded_state, sl_acmd_cmds_state, sl_acmd_tasks_state);
      fprintf(stderr, "    resampleInit   hits=%lu  commands=%lu  tasks=%lu  "
                      "(per 4-byte A_INIT scratch copy)\n",
              sl_acmd_ungrounded_rsinit, sl_acmd_cmds_rsinit, sl_acmd_tasks_rsinit);
      { extern unsigned long sl_acmd_cmds_state_local, sl_acmd_cmds_rsinit_local;
        extern unsigned long sl_acmd_adpcm_frames;
        /* ATTRIBUTION-KEY CONTROL. The local key can alias across tasks; the
         * monotonic one cannot. Under-counting by the local key is what proves
         * the monotonic key is load-bearing rather than incidental. */
        fprintf(stderr, "    attribution control: state monotonicKey=%lu "
                        "taskLocalKey=%lu | rsinit monotonicKey=%lu "
                        "taskLocalKey=%lu\n",
                sl_acmd_cmds_state, sl_acmd_cmds_state_local,
                sl_acmd_cmds_rsinit, sl_acmd_cmds_rsinit_local);
        if (sl_acmd_cmds_state_local < sl_acmd_cmds_state)
            fprintf(stderr, "      -> the task-local key ALIASES (%lu fewer); "
                            "the monotonic key is doing real work\n",
                    sl_acmd_cmds_state - sl_acmd_cmds_state_local);
        else
            fprintf(stderr, "      -> keys agree: no two attributed events "
                            "shared a task-local ordinal, so aliasing was "
                            "NOT exercised and the attribution is unproven\n");
        fprintf(stderr, "    ADPCM decode (derived, NOT accepted): commands=%lu "
                        "tasks=%lu decodeFramesCompleted=%lu residuals=%lu "
                        "(16/frame; NOT verified output writes)\n",
                sl_acmd_adpcm_cmds, sl_acmd_tasks_adpcm,
                sl_acmd_adpcm_frames, sl_acmd_adpcm_samples); } }
    { extern unsigned long sl_acmd_adpcm_cmds;
      if (sl_acmd_ungrounded_neg | sl_acmd_ungrounded_rsinit
          | sl_acmd_ungrounded_state | sl_acmd_adpcm_cmds)
        fprintf(stderr, "  *** execution relied on at least one path that no "
                        "measurement grounds, or the unaccepted decode path - "
                        "the completion count above is NOT an acceptance.\n"); }
    if (sl_acmd_first_err >= 0)
        fprintf(stderr, "  first fault: %s at command %u, opcode %s, "
                        "operand %#x\n  window %#x..%#x (the music heap)\n",
                sl_acmd_errstr(sl_acmd_first_err), sl_acmd_first_err_idx,
                sl_acmd_opname((int) sl_acmd_first_err_op),
                sl_acmd_first_err_addr, sl_acmd_rsp.dram_lo,
                sl_acmd_rsp.dram_lo + sl_acmd_rsp.dram_size);
}

int sl_sc_complete_for(void *q)
{
    unsigned i, j;

    for (i = 0; i < sl_sc_count; i++) {
        sl_OSScTask *t = sl_sc_tasks[(sl_sc_head + i) & 7];
        if ((void *) t->msgQ != q)
            continue;
        sl_acmd_run_task(t);
        for (j = i; j + 1 < sl_sc_count; j++)
            sl_sc_tasks[(sl_sc_head + j) & 7] = sl_sc_tasks[(sl_sc_head + j + 1) & 7];
        sl_sc_count--;
        osSendMesg(t->msgQ, t->msg, 0);
        return 1;
    }
    return 0;
}

#ifdef SL_ALHEAP_TRACE
/* SL_AUDIO_CTL selects one lifecycle control; read here because audi.c is a
 * decomp file that cannot see host <stdlib.h>. Default 0 = no control. */
int sl_audio_ctl_mode(void)
{
    static int m = -1;
    if (m < 0) {
        const char *e = getenv("SL_AUDIO_CTL");
        m = e ? atoi(e) : 0;
    }
    return m;
}
#endif

/* ---- fixed-step time ---------------------------------------------------- */
#define SL_CYCLES_PER_FRAME 775875u   /* the game's own frame divisor: elapsed of t*775875 yields exactly t ticks through waitForNextFrame's rounding */
static u32 sl_frame;
#include "../gfx/sl_gfx.h"
#include "sl_input.h"
#include "sl_settings.h"
#include "sl_save_lock.h"

/* Defined with the style sidecar below; called from the frame pump above it. */
static void sl_cont_count_report(void);

static u32 sl_frame_limit = 1000;
static int sl_frame_limit_set;          /* SL_FRAMES named explicitly */

/* THE QUIT REQUEST (observed in play 2026-09-20: the dossier's main menu had
 * no QUIT GAME, so at a large resolution or fullscreen there was no normal
 * way to close). The flag itself lives with the window's other lifecycle
 * state (src/platform/sl_window.c, where the self-test can reach it); the
 * front end's QUIT GAME row files it and THIS pump honours it at the next
 * frame boundary, taking the very path SDL_QUIT takes. Nothing exits from
 * menu code. */
extern int sl_quit_requested(void);

/* ---- real-time pacing ---------------------------------------------------
 * The pump is as fast as the host will go, which is right for replay and
 * wrong for playing: 3000 frames went by in 5 seconds, so a windowed run
 * sprinted through its frame budget and exited - the "window opens, shows
 * nothing, closes" report.
 *
 * Pacing is wall-clock only and touches no sim state, but it is still gated
 * on a live window so replay keeps running flat out. Time reaching the sim
 * is what Phase 0 ruled out; time reaching sleep(2) is not the same thing.
 */
#include <time.h>
#include <errno.h>

static double sl_fps = 60.0;            /* SL_FPS overrides; VI rate for NTSC */
static double sl_next_due;              /* monotonic seconds, next frame due */
/* The period sl_next_due was last advanced by: the length of the wait that
 * ends at it. Stretched (more than one VI slot) exactly while the frame being
 * paced was scheduled under the weapon wheel's slow motion - including the one
 * frame after a release, whose wait was scheduled before it. The wheel-hold
 * fill and the presentation extras both read it; see sl_pace_stretched. */
static double sl_due_span;

static double sl_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
}

/* Optional, bounded wall-time probe. A slow frame is recorded only when the
 * caller explicitly sets SL_SLOWFRAME_MS; ordinary play does no clock reads
 * for this probe. Sub-buckets are included in, not added to, A/C below. */
static double sf_vi_s, sf_audio_s, sf_boundary_s;
static unsigned sf_emitted, sf_suppressed, sf_slowest_frame;
static double sf_slowest_ms;
static double sf_threshold_ms(void)
{
    static double threshold = -1.0;
    if (threshold < 0.0) {
        const char *v = getenv("SL_SLOWFRAME_MS");
        char *end = NULL;
        double parsed = v ? strtod(v, &end) : 0.0;
        threshold = (v && end != v && *end == '\0' && parsed >= 0.05
                     && parsed <= 1000.0) ? parsed : 0.0;
    }
    return threshold;
}

static void sf_summary(void)
{
    if (sf_threshold_ms() > 0.0)
        fprintf(stderr, "SLOWFRAMESUM threshold_ms=%.3f emitted=%u suppressed=%u "
                "cap=64 max_ms=%.3f max_record=%u\n", sf_threshold_ms(),
                sf_emitted, sf_suppressed, sf_slowest_ms, sf_slowest_frame);
}

/* SL_TICK_DBG: game-time rate against the wall clock.
 *
 * The question this answers is whether the native build SIMULATES faster than
 * Rare's, or merely renders more frames.  Those are different: the sim clock
 * is `currentFrameCounter` (frametiming.c), which counts VI ticks and which
 * every timer, animation and AI delay is derived from.  On NTSC hardware it
 * advances 60 per wall second no matter what frame rate the renderer manages,
 * because `waitForNextFrame` converts ELAPSED CYCLES to ticks rather than
 * counting frames.  So the only honest measurement is ticks per wall second,
 * and frames per wall second beside it.  Reading either one alone is what
 * makes a doubled frame rate look like a doubled game speed.
 *
 * Inert unless named, and platform-only - `currentFrameCounter` is read, never
 * written, so this cannot perturb what it measures.
 */
void sl_tick_rate_report(void)
{
    extern s32 currentFrameCounter;
    static int on = -1;
    static double t0, tprev;
    static s32 c0, cprev;
    static u32 f0, fprev;
    double now, dt, dt0;

    if (on < 0) on = (getenv("SL_TICK_DBG") != NULL);
    if (!on) return;

    now = sl_now();
    if (t0 == 0.0) {
        t0 = tprev = now;
        c0 = cprev = currentFrameCounter;
        f0 = fprev = sl_frame;
        return;
    }
    dt = now - tprev;
    if (dt >= 2.0) {
        dt0 = now - t0;
        fprintf(stderr, "sl_tick: window ticks=%d frames=%u dt=%.3f "
                        "| tick/s=%.2f frame/s=%.2f tick/frame=%.4f "
                        "| cume tick/s=%.2f frame/s=%.2f\n",
                currentFrameCounter - cprev, sl_frame - fprev, dt,
                (currentFrameCounter - cprev) / dt,
                (sl_frame - fprev) / dt,
                (sl_frame - fprev) ? (double) (currentFrameCounter - cprev)
                                     / (double) (sl_frame - fprev) : 0.0,
                dt0 > 0.0 ? (currentFrameCounter - c0) / dt0 : 0.0,
                dt0 > 0.0 ? (sl_frame - f0) / dt0 : 0.0);
        tprev = now; cprev = currentFrameCounter; fprev = sl_frame;
    }
}

#ifdef SL_ALHEAP_TRACE
unsigned long sl_pace_calls, sl_pace_skips, sl_pace_resync, sl_pace_slept;
unsigned long sl_pace_catchup;
double sl_pace_slept_s;
unsigned long sl_fadv_calls;
#endif
/* THE VI IS A TIMEBASE, NOT A LOOP COUNTER.
 *
 * Returns how many VI periods elapsed IN ADDITION to the one just serviced -
 * i.e. how many retraces the wall clock says were missed while the frame took
 * too long. Zero whenever the loop keeps up, and zero unconditionally when
 * there is no window or no pacing, which is every trace replay: the early
 * return below is the same one that has always disabled pacing, so replay is
 * bit-identical and real time still never reaches the simulation.
 *
 * MEASURED 2026-09-02, facility intro, windowed, SL_AUDIO_STATS + SL_TICK_DBG:
 * the caller emitted exactly one retrace per loop iteration, so the VI rate
 * was min(60, whatever the frame loop achieved). Over the intro the game's own
 * per-frame work saturated the wall second - a phase timer around the loop
 * attributed 0.97-1.03 s of each 1.00 s window to the game's own frame work,
 * against 0.002 s presenting and 0.005-0.020 s for everything this function
 * drives - and the VI rate fell to 33-48 Hz. Two consequences, both the
 * reported defect:
 *
 *   the SIM ran slow - currentFrameCounter is driven by elapsed VIs, so at
 *   34 Hz the whole game ran at 57% speed;
 *
 *   the DEVICE starved - the audio manager is notified every second retrace,
 *   so PRODUCTION fell with the VI rate to 0.47-0.69 s of audio per wall
 *   second while the DAC consumed 1.00. Over the first 8.20 s only 5.93 s of
 *   audio was ever submitted; SDL played the missing 2.27 s as inserted
 *   silence, in fragments smaller than one 4096-byte device buffer (the queue
 *   sat pinned at 2880-3008 B, i.e. below one callback, for the whole
 *   section). That is the crackling.
 *
 * On hardware the VI interrupt is a 60 Hz timebase that does not care how long
 * a frame took; a slow frame simply spans more VIs, which is why the cartridge
 * histogram at sl_ticks_next is {1:108, 2:224} rather than all ones. Restoring
 * that is restoring Rare's behaviour, so it is the default. SL_VI_CATCHUP=0 is
 * the control that puts the loop-counter model back.
 *
 * The catch-up is CAPPED. An uncapped one turns a level-load stall into a
 * burst of hundreds of retraces; the 0.25 s resync above already handles the
 * long stalls, and this covers a 4x shortfall, which is deeper than anything
 * measured.
 */
#define SL_VI_CATCHUP_MAX 3

static int sl_vi_catchup_on(void)
{
    static int m = -1;
    if (m < 0) { const char *e = getenv("SL_VI_CATCHUP"); m = !(e && !strcmp(e, "0")); }
    return m;
}

/* With render_fps set (any value but 0) the pacing sleep below is the
 * precise wait (sl_precise_wait.c) instead of nanosleep, which on this
 * toolchain releases a frame up to a system tick late: the VIs then fall
 * where their schedule says, and extra frames have a VI to be placed
 * against. The schedule itself - when a VI is due, the catch-up, the resync
 * - is the same code either way. render_fps 0 keeps nanosleep: the accepted
 * pacing, unchanged. */
static int sl_pres_cap(void);
extern void sl_precise_wait_until(double t);

/* --- SLOW MOTION WHILE THE WEAPON WHEEL IS HELD OPEN --------------------
 *
 * THE MECHANISM IS THE VI PERIOD, AND NOTHING ELSE. The live simulation rate
 * is the retrace rate: sl_ticks_next's live branch returns the VIs that
 * actually happened (sl_vi_elapsed) and the pacer below is the only place
 * real time enters the loop. Stretching the period therefore stretches the
 * wall time a tick takes and changes nothing about the tick itself.
 *
 * WHAT THAT MEANS FOR THE SIMULATION. AI, physics and animation all derive
 * from currentFrameCounter, which advances per TICK (frametiming.c:46), so
 * every one of them slows by exactly the same factor and the sequence of
 * states is bit-for-bit the sequence that would have been produced at full
 * speed. No timer is scaled, no step is subdivided and no per-tick code is
 * touched - which is why this needs no divergence entry: there is no
 * behaviour change to document, only a change in how fast the player watches
 * it. SL_WHEEL_SLOW_DIV 12 is 5 world ticks per second at the normal 60 Hz VI.
 *
 * WHAT IT MEANS FOR A RECORDING. The recorded stream is tick counts and VI
 * indices, both of which this leaves alone (sl_ticks_record sees the same
 * values), so a run that used the wheel replays exactly like one that did
 * not - the slowdown is simply absent from the replay, which has no wall
 * clock to slow. That is also why it cannot corrupt the recorder.
 *
 * WHERE IT CANNOT REACH. sl_input_weapon_wheel_open() is 0 unless the WEAPON
 * WHEEL setting is on AND a live, focused, menu-free session is holding the
 * ring open - opened from the keyboard / mouse with the pointer captured, or
 * from a controller, which needs no capture; the pacer itself returns early
 * when the window is inactive (headless), and its retrace call site is
 * skipped entirely under a recorded VI stream. The live predicate is asked
 * here as well so the invariant is stated once more at the point of use.
 *
 * WHAT THE STRETCH DOES TO AUDIO, and what answers it. The audio manager is
 * notified from the retrace (sched.c:337-342, on every second one), so
 * stretching the period stretches PRODUCTION while the DAC goes on consuming
 * at the rate osAiSetFrequency granted. Measured over an 8 s hold on Dam
 * before anything answered it: production ran at 25.0% of real time, exactly
 * 1/SL_WHEEL_SLOW_DIV, the device queue sat pinned at 2880-3008 bytes - below
 * one 4096-byte callback buffer - for the whole section, which SDL plays as
 * inserted silence, and after the release production returned to 1:1 while
 * staying behind real time by everything never produced, so the lag persisted
 * for the session. Pitch was never affected.
 *
 * sl_wf_live_fill is what answers it: the stretched wait is spent issuing
 * audio-only services at the unstretched VI rate, so the world slows and the
 * music does not. That is not free, and the cost is not a pitch or a queue
 * but DETERMINISM - an audio frame advances sound state the game reads back
 * through sndGetPlayingState - so every service the fill issues is written to
 * its own sidecar and re-checked on replay. The format, the reasoning and the
 * alternatives that were rejected are all at sl_wf_live_fill rather than
 * repeated here. */
#define SL_WHEEL_SLOW_DIV 12.0
static int sl_wheel_slow_probe(void);          /* defined beside sl_wf_frame below */
static double sl_wheel_time_scale(void)
{
    extern int sl_input_weapon_wheel_open(void);
    extern int sl_live_input_active(void);     /* defined below in this file */
    if (!sl_live_input_active())
        return 1.0;
    if (!sl_input_weapon_wheel_open() && !sl_wheel_slow_probe())
        return 1.0;
    return SL_WHEEL_SLOW_DIV;
}

/* ---- THE WHEEL-HOLD AUDIO FILL, AND THE SIDECAR THAT MAKES IT REPLAYABLE --
 *
 * THE DEFECT. The ring's hold stretches the VI period (sl_wheel_time_scale),
 * and everything a retrace drives stretches with it - including the audio
 * manager, notified from the retrace on every second one. The DAC is not on
 * that clock: it consumes at the rate osAiSetFrequency granted whatever the VI
 * does. Measured over an 8 s hold on Dam: production ran at 25.0% of real
 * time, exactly 1/SL_WHEEL_SLOW_DIV, and the device queue sat pinned at
 * 2880-3008 bytes - below one 4096-byte callback buffer - for the whole
 * section, which SDL plays as inserted silence.
 *
 * THE FILL. The stretched wait is divided into UNSTRETCHED VI slots, and each
 * slot issues one audio-only service: the modelled DAC drains one retrace
 * worth (sl_audio_ai_retrace, the same 1:1 discipline the live retrace keeps),
 * and a service is a retrace in the scheduler's count - it advances that
 * count and notifies the manager and runs one step on its even values, as the
 * retrace it stands in for would have (sl_wf_live_attempt). At 5 Hz,
 * 5 real retraces and 55 slots a second make 60, one notification every
 * second retrace of the combined stream, hence 30 audio frames a second,
 * which is what the device consumes. A frame owes
 * the slots its scheduled span holds (sl_wf_owed). Frame SIZE stays the
 * manager's own arithmetic off osAiGetLength, so the model remains the
 * self-correcting loop it was.
 *
 * WHY SLOWED MUSIC IS NOT WHAT THIS DOES. Two ways exist and both corrupt.
 * Resampling the output is a time-stretch dependency this tree does not take,
 * and without one the pitch falls with the rate. Reopening the SDL device at a
 * lower frequency is the only way to change an open device's rate at all -
 * SDL2 fixes it at open - and it discards what is queued, so every open and
 * close of the ring would cut a fragment of music and click. Normal-speed
 * audio over a slowed world is the one option that is neither.
 *
 * WHY IT NEEDS A SIDECAR, which is the whole reason this is not merely the
 * fill. An audio frame is not only PCM: alAudioFrame walks the synthesizer's
 * clients, so each one advances sound-effect state that GAME CODE READS BACK
 * through sndGetPlayingState (snd.c:823, written by alSynAddPlayer ->
 * sndPlayerVoiceHandler -> sndHandleEvent, snd.c:221/243/274) and branches on
 * - AI effect slots (chrai.c:57, 119), character effect handles
 * (chr.c:1763-1772, chraction.c:5725, 5733) and the cleanup paths
 * (cleanplayersound.c:18, cleanupSFXRelated.c:9, 17, bondview2.c:3356-3384).
 * The fill's count comes from the WALL CLOCK, which a replay does not have, so
 * without a record of what it did a replayed session would advance sound state
 * by a different amount than the session it claims to reproduce.
 *
 * SO THE WALL CLOCK DECIDES THE LIVE FILL AND THE SIDECAR DECIDES THE REPLAY.
 * Every service is written down with its position in the frame and the OUTCOME
 * of its notification, and a replay reissues exactly those, in that order,
 * checking each outcome as it goes. Nothing about the replay is recomputed
 * from a clock, a device or an assumed count: a mismatch is a hard failure
 * (exit 2) rather than a silent skip, because a witness that quietly
 * reproduces something the session never did is worse than no witness.
 *
 * WHAT A FRAME'S RECORD HOLDS, and why `before` is in it. Live, the fill runs
 * inside the pacing sleep, which sits after the frame's FIRST retrace and
 * before the pacer's catch-up retraces - so a frame's services are ordered
 * [some retraces][the fill][the rest]. `before` is how many of the frame's
 * retraces had already run when the fill began, so a replay can place the fill
 * at the same point in its own cadence instead of assuming the common case.
 *
 * Header, 16 bytes, big-endian like every other stream here:
 *
 *     0  u32  magic    "SLWF"
 *     4  u32  version  1 or 2 - anything else refused, never guessed at.
 *                      2: each service advanced the scheduler's retrace count
 *                      and notified on its even values (sl_wf_live_attempt),
 *                      so a replay advances its copy of the count per service
 *                      and checks every attempt bit against it. 1: services
 *                      left the count alone; replayed as recorded, unchecked
 *                      against any count, exactly as before version 2.
 *     8  u32  recsz    12
 *    12  u32  zero, reserved
 *
 * Record, 12 bytes, one per frame that issued any service:
 *
 *     0  u32  frame    the per-frame block index this belongs to
 *     4  u8   before   retraces of that frame issued before the fill
 *     5  u8   count    services in the fill, 1..SL_WF_MAX_PER_FRAME
 *     6  u16  attempt  bit i: service i attempted a notification
 *     8  u16  accept   bit i: that attempt was accepted (subset of attempt)
 *    10  u16  steps    sl_audio_step calls, which must equal popcount(accept)
 *
 * AN ABSENT SIDECAR IS NOT THE SAME AS AN EMPTY ONE. The recorder writes the
 * HEADER as soon as a run records at all, so a stream that used the wheel has
 * records and a stream that did not has a header and no records - exactly
 * reproducible either way.
 *
 * ABSENCE ALONE DOES NOT SAY WHICH ERA A STREAM IS FROM, AND IT USED TO BE READ
 * AS IF IT DID. "No sidecar" was taken to mean "recorded before this existed",
 * which replays with the retrace cadence alone and exits 0. That reading is
 * wrong for a recording whose sidecar was MEANT to be there and never arrived.
 * Measured with the writer's open path forced to fail (SL_WFILL_FAULT=open):
 * the live run reported the failure on stderr, wrote no sidecar at all, and a
 * replay of the stream it produced accepted that stream with the
 * "recorded before this existed" warning and exit 0 - a session whose
 * audio-only services were never captured, passed off as reproduced.
 *
 * SO THE RECORDING SAYS WHETHER A SIDECAR IS REQUIRED, instead of the replay
 * inferring it from an absence. The declaration lives in the VI-target stream's
 * header word, which is already that stream's version marker and is written by
 * a recorder that must have reached the file to write anything at all:
 *
 *   "SVI1"      a stamped native stream from before this - a missing sidecar is
 *               the legacy warning and exit 0, exactly as before;
 *   "SVI2"      a stamped native stream whose recorder was also writing a fill
 *               sidecar - a missing sidecar is exit 2;
 *   unstamped   an emulator-derived trace, under neither rule and unchanged.
 *
 * SL_VIS_MAGIC carries the reasoning for putting it there, what happens when
 * that word itself cannot be written, and the compatibility boundary. */
/* Defined further down with the rest of the stream writers; declared here
 * because the fill's recorder below is the first thing in the file to need it. */
static void sl_w32be(unsigned char *p, u32 v);

#define SL_WF_MAGIC            0x534C5746u   /* "SLWF" */
#define SL_WF_VERSION          2u   /* written; 1 is still read (see the header) */
#define SL_WF_VERSION_1        1u
#define SL_WF_RECSZ            12u
#define SL_WF_HEADSZ           16u
/* THE STATUS WORD AT OFFSET 12, and why it is where the reserved word was.
 *
 * A recorder can fail or be killed, and a sidecar that is merely SHORT looks
 * exactly like a complete one: the records in it are well formed, so every
 * structural check passes and a replay would quietly reproduce part of a
 * session. The only way to tell "this is all of it" from "this is what we got"
 * is for the writer to say so, so the word is written NON-ZERO at open and
 * rewritten to ZERO when the recorder closes cleanly. A crash, a kill or a
 * failed write therefore leaves a file that says it is incomplete.
 *
 * Zero means complete, which is also what makes this the reserved-word check
 * rather than a second one: a valid sidecar has zero there and always did.
 * Files written before this word carried a meaning were all written as zero at
 * open, so they read as complete - true of every one of them, because they
 * were cleanly closed, and stated here rather than silently relied upon. The
 * version is therefore NOT bumped: no byte moves and no old file changes
 * meaning. */
#define SL_WF_ST_COMPLETE      0u
#define SL_WF_ST_OPEN          1u   /* writing; not known to be complete */
#define SL_WF_ST_FAILED        2u   /* a write failed: known incomplete */
#define SL_WF_MAX_PER_SLEEP    12   /* 11 owed slots at 5 Hz; one spare */
#define SL_WF_MAX_PER_FRAME    16   /* bound per frame: the masks are u16 */

static u32 sl_wf_frame;          /* per-frame block index, both sides */
static u32 sl_frame_retraces;    /* retraces issued in THIS frame */

/* The frame being accumulated live. */
static u32 sl_wf_cur_before, sl_wf_cur_count;
static u32 sl_wf_cur_attempt, sl_wf_cur_accept, sl_wf_cur_steps;

static unsigned long sl_wf_services, sl_wf_steps_total, sl_wf_records;
static unsigned long sl_wf_replayed, sl_wf_replay_steps;

/* SL_WHEEL_SLOW_PROBE, A DEVELOPER WITNESS, INERT UNLESS NAMED:
 * "<first>-<last>[,<first>-<last>...]", up to eight ranges of the per-frame
 * block index above. Inside a range the slow-motion scale is applied as if the
 * ring were held, so the pacing sleep, the presentation extras, the fill and
 * its sidecar can be measured from a bounded windowed run with no keyboard,
 * focus or mouse capture involved. It stands in for the ring's predicate and
 * nothing else: sl_wheel_time_scale still requires live input (a window and no
 * recorded stream), so a replay never sees it, and a run recorded under it
 * writes fill records exactly as a held ring would. One line at each range
 * edge, in order with the audio log's lines, marks where a hold starts and
 * ends.
 *
 * ITS COST, stated rather than implied: one getenv and parse on the first
 * call, cached; then one comparison per range per call. Never set in a player
 * session. */
static int sl_wheel_slow_probe(void)
{
    static int n = -1, was = -1;
    static u32 lo[8], hi[8];
    int i, in = 0;

    if (n < 0) {
        const char *s = getenv("SL_WHEEL_SLOW_PROBE");
        n = 0;
        while (s != NULL && *s != '\0' && n < 8) {
            char *e;
            unsigned long a = strtoul(s, &e, 10), b;
            if (e == s || *e != '-') break;
            s = e + 1;
            b = strtoul(s, &e, 10);
            if (e == s || b < a) break;
            lo[n] = (u32) a;
            hi[n] = (u32) b;
            n++;
            s = e;
            if (*s != ',') break;
            s++;
        }
    }
    for (i = 0; i < n; i++)
        if (sl_wf_frame >= lo[i] && sl_wf_frame <= hi[i]) { in = 1; break; }
    if (n > 0 && in != was) {
        was = in;
        fprintf(stderr, "sightline native: SL_WHEEL_SLOW_PROBE %s at frame %u (fill services so far %lu)\n",
                in ? "HOLD" : "RELEASE", (unsigned) sl_wf_frame, sl_wf_services);
    }
    return in;
}

static FILE *sl_wf_rec;
static int   sl_wf_rec_tried;
static int   sl_wf_rec_failed;    /* sticky: a write or flush did not land */
/* Set when the VI stream's header word - the thing that declares this sidecar
 * required - could not be written. Read by the recorder, which then marks the
 * sidecar FAILED; see SL_VIS_MAGIC for why the two are tied together. */
static int   sl_vis_stamp_failed;

/* WHERE THE FILL SIDECAR WILL BE WRITTEN, or NULL when this run writes none.
 * Asked by the recorder below and, one call earlier in the same frame, by the
 * VI stream's header: the two must agree, because that header declares a
 * sidecar exists and a declaration with no file behind it is exactly what a
 * replay refuses on. Pure environment arithmetic - nothing is opened, created
 * or probed here - so asking is free and asking before the recorder has run is
 * safe. `buf` holds the derived name when one is derived; the returned pointer
 * is either it or the environment's own string. */
static const char *sl_wf_record_path(char *buf, size_t n)
{
    const char *path = getenv("SL_WFILL_RECORD");
    const char *stream;
    size_t sl;

    if (path != NULL)
        return path;
    /* Named from the stream itself when nothing names it, the same way the
     * replay side looks for it: a person whose session is worth keeping does
     * not set an environment variable first. */
    stream = getenv("SL_INPUT_RECORD");
    if (stream == NULL)
        return NULL;
    sl = strlen(stream);
    if (sl + 7 > n)
        return NULL;
    memcpy(buf, stream, sl);
    memcpy(buf + sl, ".wfill", 7);
    return buf;
}

/* FAULT INJECTION, TEST ONLY AND INERT UNLESS NAMED. The failure paths below
 * cannot be reached by feeding the reader a bad file - they are about the
 * WRITER - and a failure that is only reasoned about is a failure that has
 * never run. SL_WFILL_FAULT names one: "open" refuses the fopen, "header"
 * fails the header write, "record" fails the first record write, and "vis"
 * fails the VI stream's header word, which is the write that declares this
 * sidecar required.
 *
 * ITS COST, stated rather than implied: one getenv on the first record
 * attempt, cached, and one integer comparison per record written. Nothing is
 * allocated and no branch is taken on a run that does not set it. */
static int sl_wf_fault(const char *which)
{
    static const char *v;
    static int tried;
    if (!tried) { tried = 1; v = getenv("SL_WFILL_FAULT"); }
    return v != NULL && strcmp(v, which) == 0;
}

/* THE STATUS WORD, rewritten in place. Seeks to offset 12 and puts `st`
 * there, flushing so the value survives a kill that follows. Best effort by
 * nature: if the seek or the write fails there is nothing further to try, and
 * the OPEN value already in the file keeps saying "incomplete", which is the
 * safe reading. */
static void sl_wf_stamp(u32 st)
{
    unsigned char w[4];
    if (sl_wf_rec == NULL) return;
    sl_w32be(w, st);
    if (fseek(sl_wf_rec, 12L, SEEK_SET) != 0
        || fwrite(w, 1, sizeof w, sl_wf_rec) != sizeof w
        || fflush(sl_wf_rec) != 0)
        return;
    fseek(sl_wf_rec, 0L, SEEK_END);
}

/* A WRITE DID NOT LAND. Said once, loudly, with the stream named so the run is
 * identifiable afterwards; the file is stamped FAILED so any replay of it
 * refuses; and the LIVE SESSION CARRIES ON. Killing someone's playthrough over
 * a sidecar would destroy the thing worth keeping in order to protect a
 * witness of it. What is lost is the ability to replay this run exactly, and
 * that loss is now recorded in the file rather than inferred from a gap. */
static void sl_wf_record_fail(const char *what)
{
    if (sl_wf_rec_failed) return;
    sl_wf_rec_failed = 1;
    fprintf(stderr, "*** sightline native: wheel audio fill recording FAILED "
                    "(%s). The input stream is still being recorded, but its "
                    "fill sidecar is INCOMPLETE and any replay of this run "
                    "will refuse it. Play continues.\n", what);
    sl_wf_stamp(SL_WF_ST_FAILED);
    if (sl_wf_rec != NULL) { fclose(sl_wf_rec); sl_wf_rec = NULL; }
}

/* CLEAN CLOSE: the one place the file is allowed to say it is complete.
 * Idempotent, so the exit paths may both call it. A run that never reaches
 * here - a crash, a kill, a hard exit - leaves the OPEN word in place, which
 * is exactly how a replay tells a truncated sidecar from a finished one. */
void sl_wf_record_finish(void);
void sl_wf_record_finish(void)
{
    if (sl_wf_rec == NULL || sl_wf_rec_failed) return;
    sl_wf_stamp(SL_WF_ST_COMPLETE);
    fclose(sl_wf_rec);
    sl_wf_rec = NULL;
}
static unsigned char *sl_wf_data;
static unsigned sl_wf_len, sl_wf_pos;
static int sl_wf_present, sl_wf_announced;
/* The loaded sidecar is version 2: its services counted as retraces live. */
static int sl_wf_counts_retraces;
/* A derived <input>.wfill was looked for and not found. Kept rather than acted
 * on at the lookup, because what an absence means is written in the VI stream
 * and that stream is loaded after this one. */
static int sl_wf_looked;

static u32 sl_wf_popcount(u32 v)
{
    u32 n = 0;
    while (v != 0u) { n += (v & 1u); v >>= 1; }
    return n;
}

static void sl_wf_bad(const char *why, unsigned long rec)
{
    fprintf(stderr, "sightline native: wheel audio fill sidecar record %lu "
                    "refused: %s\n", rec, why);
    exit(2);
}

/* LIVE, A SERVICE IS A RETRACE IN THE SCHEDULER'S COUNT. Each one stands in
 * for a retrace the stretch removed, so it advances sc->frameCount exactly as
 * that retrace would have (sched.c:325) and notifies on the same even values
 * (sched.c:342). The notifications of the real retraces and the services then
 * form one stream, one every second retrace, the cadence the manager is built
 * for.
 *
 * Two earlier rules were measured and failed, both because the count was left
 * alone. Alternating on this file's own service count had no fixed relation
 * to the real retraces' parity. Continuing the count WITHOUT advancing it was
 * phase-correct inside a frame but could not be across frames: the next real
 * retrace still notifies on its own parity, which alternates frame to frame,
 * so the gaps between notifications ran 2, 3, 2, 1 retraces. The manager
 * sizes each audio frame from what the modelled DAC still holds (audi.c:968),
 * and that sizing does not damp a disturbance - a three-retrace gap runs the
 * DAC dry, a dry DAC under-counts what the device played, and the shortfall
 * persisted after the ring closed. Measured on Dam with the same four holds:
 * 796 and 575 modelled underruns on two runs, audio 0.57 s behind inside a
 * 30 s hold on one and losing 0.02 s a second at normal speed after the last
 * release on the other.
 *
 * A REPLAY never consults this: it applies the recorded attempts, and for a
 * version-2 sidecar advances its own copy of the count per service and
 * refuses a record whose attempts disagree with it (sl_wf_replay_fill). */
/* ---- audio-service timeline (SL_TRACE_CHR_AUDIO), read-only --------------
 * One 32-byte record per audio service, from the three places a service is
 * issued: the live retrace (sl_vi_retrace_once), the replay cadence
 * (sl_replay_audio_services_n) and the wheel fill (sl_wf_service). Packed from
 * values the site already holds and from plain reads of globals; it calls
 * nothing the service did not call, so the audio frames, their sizes and the
 * order they are produced in are exactly what they are with it off. Format
 * and caps in src/platform/sl_trace_chr.c; reader tools/windows/chraudio.py.
 *
 * WHAT IS NOT RECORDED, and why: whether the LIVE retrace attempted a
 * notification - __scHandleRetrace decides that from sc->frameCount inside
 * src/sched.c, which this file does not see - and the frame's frameSamples,
 * which audi.c computes into its own AudioInfo and hands to nothing outside
 * it in a normal build. Each record carries whether an audio frame was
 * PRODUCTED instead (the frame count before and after), and the DAC queue the
 * next frameSamples is computed from. */
#define SL_TCA_LIVE_RETRACE  1u
#define SL_TCA_REPLAY_CADENCE 2u
#define SL_TCA_FILL_LIVE     3u
#define SL_TCA_FILL_REPLAY   4u
extern int  sl_trace_chr_audio_tick(unsigned long tick);
extern void sl_trace_chr_audio(const unsigned char *rec, unsigned n);
extern void sl_audio_ai_peek(unsigned *head, unsigned *depth);
extern unsigned int g_AudioFrameCount;
extern unsigned long sl_ai_submits, sl_ai_underruns;
static u32 sl_tca_ordinal;

/* attempted / accepted: -1 when the site does not decide it, else 0/1. */
static void sl_tca_emit(unsigned site, u32 counter, int attempted, int accepted, u32 af_before)
{
    unsigned char r[32];
    unsigned head = 0, depth = 0, flags = 0;
    u32 ord = sl_tca_ordinal++;
    u32 af = (u32) g_AudioFrameCount;
    u32 made = af - af_before;

    if (!sl_trace_chr_audio_tick((unsigned long) sl_trace_tick_no))
        return;
    sl_audio_ai_peek(&head, &depth);
    if (attempted >= 0) flags |= 1u | (attempted ? 2u : 0u);
    if (accepted >= 0)  flags |= 4u | (accepted ? 8u : 0u);
    sl_w32be(r,      sl_trace_tick_no);
    sl_w32be(r + 4,  ord);
    sl_w32be(r + 8,  counter);
    sl_w32be(r + 12, af);
    sl_w32be(r + 16, (u32) head);
    sl_w32be(r + 20, (u32) sl_ai_submits);
    sl_w32be(r + 24, (u32) sl_ai_underruns);
    r[28] = (unsigned char) site;
    r[29] = (unsigned char) flags;
    r[30] = (unsigned char) (depth > 255u ? 255u : depth);
    r[31] = (unsigned char) (made > 255u ? 255u : made);
    sl_trace_chr_audio(r, sizeof r);
}

static int sl_wf_live_attempt(void)
{
    extern u32 sl_os_scheduler_count_retrace(void);
    return (sl_os_scheduler_count_retrace() & 1u) == 0u;
}

/* ONE SERVICE, the only place the three steps are written. Both the live fill
 * and the replay go through it so the order - drain, then notify, then step -
 * cannot drift between them. `force` carries the recorded decision on replay:
 * -1 means "decide here" (live), 0/1 mean "the record says do not / do
 * attempt", and *accepted receives what the notification actually answered. */
static void sl_wf_service(int force, int *attempted, int *accepted)
{
    extern void sl_audio_ai_retrace(void);
    extern int  sl_audio_service_notify(void);
    extern void sl_audio_step(void);
    int att, ok = 0;
    u32 af0 = (u32) g_AudioFrameCount;
    double sf_t0 = sf_threshold_ms() > 0.0 ? sl_now() : 0.0;

    sl_audio_ai_retrace();
    sl_wf_services++;
    att = (force >= 0) ? force : sl_wf_live_attempt();
    if (att) {
        ok = sl_audio_service_notify();
        if (ok) { sl_audio_step(); sl_wf_steps_total++; }
    }
    if (attempted) *attempted = att;
    if (accepted)  *accepted  = ok;
    if (sf_t0 != 0.0) sf_audio_s += sl_now() - sf_t0;
    sl_tca_emit(force >= 0 ? SL_TCA_FILL_REPLAY : SL_TCA_FILL_LIVE, (u32) sl_wf_services,
                att, att ? ok : -1, af0);
}

/* ONE SERVICE INTO THE FRAME'S ACCUMULATOR, which is what the recorder reads.
 * Separated from the wait loop below because the headless seam that drives the
 * writer (sl_wf_synth_fill) must form its records through this code rather
 * than through a copy of it: a record written by a near-duplicate would prove
 * the duplicate works. Past the sixteen-service bound it does nothing - the
 * masks are u16 wide, and fewer services is a queue that dips while an
 * unrecordable service is a replay that cannot be checked. */
static void sl_wf_fill_one(void)
{
    int att = 0, ok = 0;

    if (sl_wf_cur_count >= SL_WF_MAX_PER_FRAME) return;
    sl_wf_service(-1, &att, &ok);
    if (att) sl_wf_cur_attempt |= 1u << sl_wf_cur_count;
    if (ok)  { sl_wf_cur_accept |= 1u << sl_wf_cur_count; sl_wf_cur_steps++; }
    sl_wf_cur_count++;
}

/* HOW MANY SERVICES A STRETCHED WAIT OWES: the unstretched VI slots its span
 * holds, less the retraces this frame has already run. At one-twelfth speed that
 * is 12 - 1 = 11, which with the frame's own retrace makes the 60 a second the
 * device consumes.
 *
 * It used to be the slots that still FIT in the time left, (due - now) / slot,
 * rounded down. That loses a slot whenever the frame's own work runs past one
 * slot, and loses all of them when something else spends the wait first.
 * Measured on Dam, 30 s hold, render_fps 0: production at 96.8% of real time
 * (0.94 s behind over the hold, 6 of 30 one-second queue samples below one
 * 4096-byte device buffer); render_fps -1: 0 services in the whole run and
 * production at exactly 25% - the presentation extras had already used the
 * wait (sl_pres_between). Counting from the span instead makes the number a
 * property of the schedule, not of how busy the frame was; a slot whose time
 * has already passed is serviced at once rather than dropped. */
static int sl_wf_owed(void)
{
    int owed = (int) (sl_due_span * sl_fps + 0.5) - (int) sl_frame_retraces;
    return owed > 0 ? owed : 0;
}

static int sl_wheel_live_present(double due, double next_slot); /* defined with presentation timing */
static int sl_wf_live_fill(double due, double slot, int k)
{
    int presented = 0;
    if (slot <= 0.0) { sl_precise_wait_until(due); return 0; }
    /* Slots are anchored on the VI that ENDS this wait, so they are evenly
     * spaced and the last falls exactly one slot before it. Spacing them in
     * WALL time is what keeps the device queue fed; it is not what the replay
     * reproduces, because only the ORDER and COUNT of services decide the
     * audio state, and those are what the record carries. */
    if (k > SL_WF_MAX_PER_SLEEP) k = SL_WF_MAX_PER_SLEEP;
    if (k > 0 && sl_wf_cur_count == 0u) sl_wf_cur_before = sl_frame_retraces;
    for (; k > 0; k--) {
        sl_precise_wait_until(due - (double) k * slot);
        /* Past the sixteen-service bound this does nothing and the wait simply
         * continues - see sl_wf_fill_one. */
        sl_wf_fill_one();
        /* Keep the pointer and overlay responsive during the audio fill.
         * This is live and windowed only; recorded VI streams use the
         * separate replay path and never call this function. */
        if (sl_wheel_live_present(due, due - (double) (k - 1) * slot))
            presented = 1;
        /* A release sampled in that poll ends the slow period now. Its
         * remaining slots were scheduled for wall time that will no longer
         * pass; waiting them out makes the game visibly freeze before it
         * returns to 60 Hz. The services already issued are recorded. */
        if (sl_wheel_time_scale() == 1.0) {
            if (presented) sl_gfx_restore_regular();
            return 1;
        }
    }
    if (presented) sl_gfx_restore_regular();
    sl_precise_wait_until(due);
    return 0;
}

/* THE WAIT ENDING AT sl_next_due IS A STRETCHED ONE: it spans more than one VI
 * slot, so it belongs to the wheel-hold fill. One predicate for both readers -
 * the fill in sl_pace_frame, and sl_pres_between, which must leave this wait
 * alone. 1.5 sits between the only two values it takes (1 and
 * SL_WHEEL_SLOW_DIV), so floating-point noise cannot flip it. */
static int sl_pace_stretched(void)
{
    return sl_fps > 0.0 && sl_due_span * sl_fps > 1.5;
}

static int sl_pace_frame(void)
{
    double now, period, scale;

#ifdef SL_ALHEAP_TRACE
    sl_pace_calls++;
#endif
    if (!sl_gfx_active() || sl_fps <= 0.0) {
#ifdef SL_ALHEAP_TRACE
        sl_pace_skips++;
#endif
        return 0;
    }

    scale = sl_wheel_time_scale();
    period = 1.0 / sl_fps * scale;
    now = sl_now();

    /* The wheel may have closed between frames. A 200 ms deadline left by
     * its last held frame is no longer a deadline for this normal frame. */
    if (scale == 1.0 && sl_pace_stretched()) {
        sl_next_due = now + period;
        sl_due_span = period;
    }

    /* First frame, or we fell far enough behind that catching up would mean
     * a burst of unpaced frames - resync instead of sprinting. */
    if (sl_next_due == 0.0 || now > sl_next_due + 0.25) {
        sl_next_due = now + period;
        sl_due_span = period;
#ifdef SL_ALHEAP_TRACE
        sl_pace_resync++;
#endif
        return 0;
    }

    if (sl_next_due > now) {
        struct timespec req;
        double d = sl_next_due - now;
#ifdef SL_ALHEAP_TRACE
        sl_pace_slept++; sl_pace_slept_s += d;
#endif
        if (sl_pace_stretched()) {
            /* The ring is holding the world back. Spend the stretched wait in
             * unstretched VI slots so audio production stays at the device's
             * rate, and write down every service for the replay. A release
             * sampled during the fill shortens this deadline; a release
             * already known at entry is handled above. The ordinary paths
             * below are untouched. See sl_wf_owed and sl_wf_live_fill. */
            if (sl_wf_live_fill(sl_next_due, 1.0 / sl_fps, sl_wf_owed())) {
                sl_next_due = sl_now() + 1.0 / sl_fps;
                sl_due_span = 1.0 / sl_fps;
                return 0;
            }
        } else if (sl_pres_cap() != 0) {
            sl_precise_wait_until(sl_next_due);
        } else {
            req.tv_sec = (long) d;
            req.tv_nsec = (long) ((d - (double) req.tv_sec) * 1e9);
            while (nanosleep(&req, &req) != 0 && errno == EINTR)
                ;                        /* the pager's SIGSEGV handler fires often */
        }
        sl_next_due += period;
        sl_due_span = period;
        return 0;
    }

    /* LATE. Whole periods already gone are retraces the hardware would have
     * taken and this loop did not. Hand them back to the caller and advance
     * the schedule past them, so the deficit is settled rather than carried. */
    {
        int missed = (int) ((now - sl_next_due) / period);
        if (!sl_vi_catchup_on()) missed = 0;
        if (missed > SL_VI_CATCHUP_MAX) missed = SL_VI_CATCHUP_MAX;
        sl_next_due += (double) (missed + 1) * period;
        sl_due_span = period;
#ifdef SL_ALHEAP_TRACE
        sl_pace_catchup += (unsigned long) missed;
#endif
        return missed;
    }
}

/* ---- High-refresh presentation: frames between simulation frames --------
 *
 * THE SIMULATION IS UNTOUCHED. The VI cadence above - one retrace per paced
 * period, the catch-up when a frame ran late, the 0.25 s resync - is what
 * every game frame, timer, animation, AI delay and the audio manager run on,
 * and nothing here changes when a retrace happens, how many there are, or
 * what the game sees. This only uses the wall time the pump would otherwise
 * spend asleep in sl_pace_frame.
 *
 * WHAT IT DOES. With render_fps set (sl_window.c sl_render_fps: the config
 * row or SL_RENDER_FPS), the pump, after a frame's retrace and before its
 * pacing sleep, presents EXTRA frames: the same, already-built display list
 * re-interpreted with the camera blended between the previous frame's and
 * this frame's (src/gfx/sl_gfx_present.c). The game thread is blocked in this
 * pump the whole time, so the list and everything it references are intact,
 * and nothing of the game runs. Then the frame itself is put back in the back
 * buffer at its own camera (sl_gfx_restore_regular) and the regular present
 * happens at the VI exactly as before.
 *
 * TIMING. An extra frame is presented at alpha = (its present time - the
 * previous regular present) / (the next regular present (sl_next_due) - the
 * previous one), so the view moves continuously from one regular present to
 * the next and never runs ahead of the simulation frame the regular present
 * shows. Extra frames are spaced by the cap (1/N s; none for uncapped), and
 * one is started only when it AND the restore fit before the VI is
 * due with a margin to spare, using the measured cost of each (rising at
 * once, decaying slowly), so the VI is not delayed by them. If a present
 * still overruns (a driver stall), the existing catch-up accounts for it as
 * for any late frame; SL_PRES_STATS reports how often.
 *
 * WHEN IT DOES NOTHING. render_fps 0 (the default) or a cap at or below the
 * VI rate; no window, a minimised or hidden one; a frame of more or fewer
 * than one display list; no usable camera pair (the front end, the watch's
 * own projection aside, a cut, a teleport, a respawn, a camera-mode change -
 * sl_gfx_present.c); a frame already past its VI; a wait stretched by the
 * weapon wheel's slow motion, which belongs to the audio fill (see the test in
 * sl_pres_between). The wheel has its own responsive input and presentation
 * path in that fill; the other cases present once at the VI.
 *
 * DIAGNOSTICS, inert unless named: SL_PRES_STATS=1 prints one line per ~5 s
 * (pumped frames, VIs, game clock ticks, regular and extra presents per
 * second, present-interval percentiles, overruns, frames with no room, the
 * pump's arrival after the last regular present, the regular swap and the
 * next frame's begin); SL_PRES_LOG=<file> writes one line
 * per present (time, R regular / E extra, pumped frame, alpha, game clock,
 * hash) and one B line per frame the pump considered (its arrival, extras
 * presented, the time left to the VI, the budget one extra needed), and
 * SL_PRES_LOG_HASH=1 adds a hash of every presented image (a full read-back:
 * for evidence runs, never for timing). SL_RENDER_INTERP=0 presents the extra
 * frames at the frame's own camera (an identity control). */
#include "sl_window.h"

#define SL_PRES_MARGIN 0.0015           /* s kept clear before the VI is due */

/* The present line, in INTENDED times: a regular present is placed where it
 * was issued (just before its swap), an extra one where it started. How long
 * the swap call itself takes is the driver's to decide - 0.05 ms p50 measured
 * here with vsync off, a refresh with it on - and timing the blend or the cap
 * from after it would charge that wait to the next frame. */
static double sl_pres_t_reg;            /* the last regular present, issued */
static double sl_pres_t_anchor;         /* the last present of either kind, issued / started */
static double sl_ps_tprev;              /* the last swap's return, for the interval statistics */
static double sl_pres_est;              /* one extra, as last budgeted: re-walk + present, s */
static double sl_pres_est_rw;           /* the restore re-walk, as last budgeted, s */
static double sl_pres_ovh = 0.0005;     /* an extra's cost beyond its re-walk (clear, swap), s */

/* The value in force, read every call: the FRAME RATE row (both menus)
 * writes the store, and the next frame paces and presents by it. Every
 * state is safe to enter from every other at a frame boundary: the regular
 * present's line (sl_pres_t_reg) and the camera pair are kept whatever the
 * value, the precise wait holds no state between calls, and the extra
 * frames of one frame are finished (the regular frame put back) inside one
 * sl_pres_between call. One line per change. The window's swap interval is
 * read back from the applied state (sl_window_state), not the launch value:
 * the VSYNC row can change it too. */
static int sl_pres_cap(void)
{
    static int last = 0;
    int c = sl_render_fps();
    if (c != last) {
        int vs = 0;
        if (!sl_window_state(NULL, NULL, NULL, &vs)) vs = sl_vsync();
        last = c;
        fprintf(stderr, "sightline pres: render_fps %d (%s), VI %.2f Hz, vsync %s%s\n",
                c, c == 0 ? "original pacing" : c < 0 ? "uncapped"
                   : (double) c < sl_fps ? "cap below the VI: regular presents held"
                   : (double) c == sl_fps ? "precise pacing, no extra frame" : "cap",
                sl_fps, vs ? "on" : "off",
                (getenv("SL_RENDER_INTERP") && !strcmp(getenv("SL_RENDER_INTERP"), "0"))
                    ? ", camera interpolation OFF (SL_RENDER_INTERP=0)" : "");
    }
    return c;
}

/* A CAP BELOW THE VI RATE (30 on the FRAME RATE row): the regular presents
 * are held so that at most N a second reach the screen. Everything else of
 * the frame is untouched - the retrace, the pacing sleep, the trace
 * capture, the bug mark and the shot (they read the back buffer before the
 * swap), the window's events - only the swap (and the B-124 colour blit to
 * the window) is skipped, so the frame drawn is simply not shown and the
 * screen keeps the last one. Counted in retraces, not wall time: each VI
 * earns N / VI-rate of a present, a frame presents once a whole one is
 * earned, and the surplus past one present is dropped (a frame that spanned
 * several VIs presents once, as it always did). At 30 on the 60 Hz VI that
 * is exactly every second frame. Nothing here is read by the game. */
static unsigned long sl_vi_count;       /* retraces run (sl_vi_retrace_once) */
static double        sl_hold_credit;
static unsigned long sl_hold_vi;

static int sl_pres_hold(void)
{
    int cap = sl_pres_cap();
    unsigned long vis = sl_vi_count - sl_hold_vi;
    sl_hold_vi = sl_vi_count;
    if (vis == 0) vis = 1;              /* a VI-target stream runs its retraces elsewhere: one per frame */
    if (cap <= 0 || sl_fps <= 0.0 || (double) cap >= sl_fps) {
        sl_hold_credit = 0.0;
        return 0;
    }
    sl_hold_credit += (double) vis * (double) cap / sl_fps;
    if (sl_hold_credit >= 1.0 - 1e-9) {
        sl_hold_credit -= 1.0;
        if (sl_hold_credit >= 1.0 - 1e-9) sl_hold_credit = 0.0;
        return 0;
    }
    return 1;
}

static int sl_pres_interp(void)
{
    static int m = -1;
    if (m < 0) { const char *e = getenv("SL_RENDER_INTERP"); m = !(e && !strcmp(e, "0")); }
    return m;
}

/* The budget. A re-walk repeats the frame's original walk of the same list
 * (sl_gfx_walk_cost, measured every frame), so that is what it is charged,
 * with 15% and 0.3 ms to spare; an extra frame adds its clear and swap,
 * tracked separately. The restore is a blit where the kept-frame copy works
 * or is still untried (sl_gfx_restore_is_copy), else a re-walk - charged
 * what restores have actually been taking if that is more: the GPU can fall
 * behind the CPU-side walk, and the driver then makes a later call wait.
 * Both trackers rise at once and decay slowly. */
static double sl_pres_rw_meas;          /* measured restores, s */

static void sl_pres_budget(void)
{
    double w = 1.15 * sl_gfx_walk_cost() + 0.0003;
    double r = sl_gfx_restore_is_copy() ? 0.0004 : w;   /* the kept-frame copy is a blit */
    sl_pres_est_rw = r > sl_pres_rw_meas ? r : sl_pres_rw_meas;
    sl_pres_est = w + sl_pres_ovh;
}

static void sl_pres_track(double *v, double sample)
{
    if (sample < 0.0) sample = 0.0;
    if (sample > *v) *v = sample;
    else *v = 0.9 * *v + 0.1 * sample;
}

static void sl_pres_ovh_update(double sample)
{
    sl_pres_track(&sl_pres_ovh, sample);
}

/* A high-resolution timed wait, then a short yielding spin
 * (src/platform/sl_precise_wait.c): nanosleep here is only good to the
 * system tick, far coarser than one extra frame's slot. */
extern void sl_precise_wait_until(double t);
static void sl_pres_sleep_until(double t)
{
    sl_precise_wait_until(t);
}

/* ---- diagnostics (SL_PRES_STATS / SL_PRES_LOG) ---- */
static int sl_pres_stats_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("SL_PRES_STATS"); on = (e != NULL && *e != '0'); }
    return on;
}

static FILE *sl_pres_log_f(int *hash)
{
    static int state = -1, h;
    static FILE *f;
    if (state < 0) {
        const char *p = getenv("SL_PRES_LOG");
        const char *e = getenv("SL_PRES_LOG_HASH");
        state = 0;
        h = (e != NULL && *e == '1');
        if (p != NULL && *p != '\0') {
            f = fopen(p, "w");
            if (f != NULL) {
                static char buf[1 << 16];
                setvbuf(f, buf, _IOFBF, sizeof buf);
                fprintf(f, "# t_ms R|E pumped-frame alpha clock hash  /  t_ms B pumped-frame extras us-to-VI us-budget\n");
                state = 1;
            }
        }
    }
    if (hash) *hash = h;
    return state > 0 ? f : NULL;
}

#define SL_PRES_WIN_MAX 8192
static double   sl_ps_t0;
static unsigned sl_ps_reg, sl_ps_extra, sl_ps_over, sl_ps_notready, sl_ps_n;
static unsigned sl_ps_noroom, sl_ps_ne, sl_ps_ns, sl_ps_nb;
static float    sl_ps_begin[SL_PRES_WIN_MAX];   /* the next frame's begin (its clear), ms */
static float    sl_ps_swap[SL_PRES_WIN_MAX];    /* regular present: issue -> swap return, ms */
static float    sl_ps_entry[SL_PRES_WIN_MAX];   /* regular issue -> this pump, ms */
static unsigned long sl_ps_vi0;
static u32      sl_ps_frame0;
static s32      sl_ps_clock0;
static float    sl_ps_iv[SL_PRES_WIN_MAX];

static int sl_ps_cmp(const void *a, const void *b)
{
    float x = *(const float *) a, y = *(const float *) b;
    return (x > y) - (x < y);
}

/* One present of either kind, at wall time t (after its swap). */
static void sl_pres_note(double t, int extra, double alpha, unsigned hash)
{
    extern s32 currentFrameCounter;
    FILE *f;
    int want_hash;
    if (sl_pres_stats_on()) {
        if (sl_ps_t0 == 0.0) {
            sl_ps_t0 = t; sl_ps_vi0 = sl_vi_count; sl_ps_frame0 = sl_frame;
            sl_ps_clock0 = currentFrameCounter;
        } else if (sl_ps_tprev > 0.0 && sl_ps_n < SL_PRES_WIN_MAX) {
            sl_ps_iv[sl_ps_n++] = (float) ((t - sl_ps_tprev) * 1000.0);
        }
        if (extra) sl_ps_extra++; else sl_ps_reg++;
        if (t - sl_ps_t0 >= 5.0) {
            double w = t - sl_ps_t0;
            float p50 = 0, p95 = 0, p99 = 0, mx = 0, e50 = 0, e90 = 0, s50 = 0, s90 = 0, b50 = 0, b90 = 0;
            if (sl_ps_nb > 0) {
                qsort(sl_ps_begin, sl_ps_nb, sizeof sl_ps_begin[0], sl_ps_cmp);
                b50 = sl_ps_begin[sl_ps_nb / 2];
                b90 = sl_ps_begin[(sl_ps_nb * 9) / 10];
            }
            if (sl_ps_ns > 0) {
                qsort(sl_ps_swap, sl_ps_ns, sizeof sl_ps_swap[0], sl_ps_cmp);
                s50 = sl_ps_swap[sl_ps_ns / 2];
                s90 = sl_ps_swap[(sl_ps_ns * 9) / 10];
            }
            if (sl_ps_ne > 0) {
                qsort(sl_ps_entry, sl_ps_ne, sizeof sl_ps_entry[0], sl_ps_cmp);
                e50 = sl_ps_entry[sl_ps_ne / 2];
                e90 = sl_ps_entry[(sl_ps_ne * 9) / 10];
            }
            if (sl_ps_n > 0) {
                qsort(sl_ps_iv, sl_ps_n, sizeof sl_ps_iv[0], sl_ps_cmp);
                p50 = sl_ps_iv[sl_ps_n / 2];
                p95 = sl_ps_iv[(sl_ps_n * 95) / 100];
                p99 = sl_ps_iv[(sl_ps_n * 99) / 100];
                mx  = sl_ps_iv[sl_ps_n - 1];
            }
            fprintf(stderr, "sl_pres: %.2fs pumped %.1f/s vi %.1f/s clock %.1f/s | presents %.1f/s"
                            " (regular %.1f extra %.1f) interval ms p50 %.2f p95 %.2f p99 %.2f max %.2f"
                            " | overrun %u not-ready %u no-room %u entry ms p50 %.2f p90 %.2f regular swap ms p50 %.2f p90 %.2f begin ms p50 %.2f p90 %.2f | budget extra %.2f restore %.2f ms, re-walk %.2f ms\n",
                    w, (sl_frame - sl_ps_frame0) / w, (sl_vi_count - sl_ps_vi0) / w,
                    (currentFrameCounter - sl_ps_clock0) / w,
                    (sl_ps_reg + sl_ps_extra) / w, sl_ps_reg / w, sl_ps_extra / w,
                    p50, p95, p99, mx, sl_ps_over, sl_ps_notready, sl_ps_noroom, e50, e90, s50, s90, b50, b90,
                    sl_pres_est * 1000.0, sl_pres_est_rw * 1000.0, sl_gfx_rewalk_cost() * 1000.0);
            sl_ps_t0 = t; sl_ps_vi0 = sl_vi_count; sl_ps_frame0 = sl_frame;
            sl_ps_clock0 = currentFrameCounter;
            sl_ps_reg = sl_ps_extra = sl_ps_over = sl_ps_notready = sl_ps_n = 0;
            sl_ps_noroom = sl_ps_ne = sl_ps_ns = sl_ps_nb = 0;
        }
    }
    f = sl_pres_log_f(&want_hash);
    if (f != NULL)
        fprintf(f, "%.3f %c %u %.4f %d %08x\n", t * 1000.0, extra ? 'E' : 'R',
                (unsigned) sl_frame, alpha, (int) currentFrameCounter, hash);
    sl_ps_tprev = t;
}

static double sl_pres_dbg_entry;        /* this pump's arrival, for the log's B line */

static void sl_pres_between(void)
{
    int cap = sl_pres_cap(), n = 0, want_hash = 0;
    double due, span, period, now, slot, alpha, t0;
    FILE *logf;

    if (cap == 0 || (cap > 0 && (double) cap <= sl_fps)) return;
    sl_pres_dbg_entry = sl_now();
    /* The measured trackers relax every frame, extras or not, so one stall
     * cannot hold the budget high (and the extras off) indefinitely. */
    sl_pres_rw_meas *= 0.98;
    sl_pres_ovh = 0.0005 + (sl_pres_ovh - 0.0005) * 0.98;
    /* A STRETCHED WAIT IS THE WHEEL-HOLD FILL'S, not this function's. The
     * extras below run until just short of the VI, and the fill that follows
     * in sl_pace_frame is what keeps audio at the device's rate while the
     * ring slows the world. Measured with render_fps -1 on Dam before this
     * test existed: across a 30 s hold and three 3 s holds the fill issued 0
     * services, audio was produced at exactly 25% of real time and the device
     * queue sat at 2880-2944 bytes, under one 4096-byte callback buffer, for
     * every sample of every hold - SDL plays that as inserted silence, which
     * is the stutter heard on opening the ring. The wheel-specific refresh
     * happens after each audio service in sl_wf_live_fill. */
    if (sl_pace_stretched()) return;
    if (sl_fps <= 0.0 || sl_next_due == 0.0 || sl_pres_t_reg == 0.0) return;
    if (!sl_gfx_pres_ready()) { sl_ps_notready++; return; }
    due = sl_next_due;
    span = due - sl_pres_t_reg;
    if (span <= 0.0 || span > 0.25) return;
    period = cap > 0 ? 1.0 / (double) cap : 0.0;
    logf = sl_pres_log_f(&want_hash);
    sl_pres_budget();
    if (sl_pres_stats_on() && sl_ps_ne < SL_PRES_WIN_MAX)
        sl_ps_entry[sl_ps_ne++] = (float) ((sl_now() - sl_pres_t_reg) * 1000.0);

    for (;;) {
        unsigned h = 0;
        now = sl_now();
        slot = sl_pres_t_anchor + period;
        if (slot < now) slot = now;
        if (slot + sl_pres_est + sl_pres_est_rw + SL_PRES_MARGIN > due) break;
        sl_pres_sleep_until(slot);
        t0 = sl_now();
        sl_pres_t_anchor = t0;
        alpha = (t0 + sl_pres_est - sl_pres_t_reg) / span;
        if (alpha < 0.0) alpha = 0.0;
        if (alpha > 1.0) alpha = 1.0;
        sl_gfx_present_extra(alpha, sl_pres_interp(), (logf != NULL && want_hash) ? &h : NULL);
        now = sl_now();
        sl_pres_ovh_update((now - t0) - sl_gfx_rewalk_cost());
        sl_pres_budget();
        sl_pres_note(now, 1, alpha, h);
        n++;
    }
    if (n == 0) sl_ps_noroom++;
    if (logf != NULL)          /* the pump's view of this frame: B <entry> <frame> <extras> <us entry->due> <us budget> */
        fprintf(logf, "%.3f B %u %d %d %d\n", sl_pres_dbg_entry * 1000.0, (unsigned) sl_frame, n,
                (int) ((due - sl_pres_dbg_entry) * 1e6), (int) ((sl_pres_est + sl_pres_est_rw + SL_PRES_MARGIN) * 1e6));
    if (n > 0) {
        t0 = sl_now();
        sl_gfx_restore_regular();
        now = sl_now();
        sl_pres_track(&sl_pres_rw_meas, now - t0);
        if (now > due) sl_ps_over++;
    }
}

/* The wheel keeps the world on its slow VI clock, but its input and display
 * need the ordinary 60 Hz wall-clock slots. The audio fill owns those slots:
 * poll and re-present only after each service, so rendering cannot postpone
 * the service that was due at that slot. A camera pair gives a smooth blend;
 * a cut or other unpaired frame is re-walked at its own camera so the wheel
 * pointer still moves. The normal replay and windowless paths never enter. */
static int sl_wheel_live_present(double due, double next_slot)
{
    FILE *logf;
    unsigned hash = 0;
    int want_hash = 0;
    double now, t0, alpha = 1.0, span;

    if (!sl_input_weapon_wheel_open()) return 0;
    if (!sl_gfx_poll()) sl_quit_request();
    if (!sl_gfx_wheel_pres_ready()) return 0;
    sl_pres_budget();
    now = sl_now();
    /* Skip a draw that would overrun the next audio slot or the regular
     * frame. The input poll still happened, so a slow GPU never banks motion. */
    if (now - sl_pres_t_anchor < sl_pres_est + SL_PRES_MARGIN
        || now + sl_pres_est + SL_PRES_MARGIN >= next_slot
        || now + sl_pres_est + sl_pres_est_rw + SL_PRES_MARGIN >= due)
        return 0;
    span = due - sl_pres_t_reg;
    if (span > 0.0 && sl_pres_t_reg > 0.0)
        alpha = (now + sl_pres_est - sl_pres_t_reg) / span;
    if (alpha < 0.0) alpha = 0.0;
    if (alpha > 1.0) alpha = 1.0;
    logf = sl_pres_log_f(&want_hash);
    t0 = sl_now();
    sl_pres_t_anchor = t0;
    sl_gfx_present_extra(alpha, sl_pres_interp(),
                         logf != NULL && want_hash ? &hash : NULL);
    now = sl_now();
    sl_pres_ovh_update((now - t0) - sl_gfx_rewalk_cost());
    sl_pres_note(now, 1, alpha, hash);
    return 1;
}

/* The hang watchdog in sl_main.c watches frame PROGRESS. sl_frame is static
 * here, and an `extern unsigned sl_frame` in another file silently binds to an
 * unrelated FUNCTION symbol of the same name - which is exactly what happened:
 * the watchdog compared against a constant code address, so it would have
 * declared a hang on any session outlasting its budget. Hand the value over
 * through a function so the linker cannot get it wrong. */
unsigned sl_frames_completed(void) { return (unsigned) sl_frame; }

u32 osGetCount(void) { return 1000000u + sl_frame * SL_CYCLES_PER_FRAME + sl_count_extra; }
u64 osGetTime(void)  { return (u64) osGetCount(); }

/* ---- timers: delivered on the next pump of their queue ------------------ */
typedef struct { sl_OSMesgQueue *mq; void *msg; int armed; } sl_timer;
static sl_timer sl_timers[8];

s32 osSetTimer(void *timer, u64 countdown, u64 interval, sl_OSMesgQueue *mq, void *msg)
{
    unsigned i;
    (void) timer; (void) countdown; (void) interval;
    for (i = 0; i < 8; i++) {
        if (!sl_timers[i].armed) {
            sl_timers[i].mq = mq; sl_timers[i].msg = msg; sl_timers[i].armed = 1;
            return 0;
        }
    }
    return -1;
}
s32 osStopTimer(void *timer) { (void) timer; return 0; }

/* ---- the pump ----------------------------------------------------------- */
extern sl_OSMesgQueue gfxFrameMsgQ;          /* global in src/init.c */
extern sl_OSMesgQueue g_ContDisablePollSendMessageQueue;     /* src/joy.c */
extern sl_OSMesgQueue g_ContDisablePollReceiveMessageQueue;
extern sl_OSMesgQueue g_ContEnablePollSendMessageQueue;
extern sl_OSMesgQueue g_ContEnablePollReceiveMessageQueue;

#ifdef SL_ALHEAP_TRACE
/* Proof, not assumption, that removing the stand-in balanced driving the
 * handler: count retrace-path entries and joyPoll calls and require 1:1. */
unsigned long sl_retrace_n = 0, sl_joypoll_n = 0, sl_viadv_n = 0;
#endif
static struct { short type; char pad[30]; } sl_retrace_msg = { 1 /*OS_SC_RETRACE_MSG*/, {0} };

void sl_input_vi_advance(void);
void sl_vis_record_frame(void);
/* Replay's audio-service cadence, taken from the recorded VI stream. Defined
 * beside the .vis state it reads; called from the pump at the position the
 * live retraces occupy. */
static void sl_replay_audio_services(void);
static void sl_replay_audio_services_n(u32 want);
/* The wheel-hold fill's replay and recording sides, defined beside the sidecar
 * state they use; called from the pump's per-frame block and its boundary. */
static u32  sl_wf_replay_before(void);
static void sl_wf_replay_fill(void);
static void sl_wf_frame_end(void);
static void sl_w32be(unsigned char *p, u32 v);
static int sl_vis_active(void);


/* ONE VI RETRACE, and everything a VI retrace does.
 *
 * Factored out because it is now called more than once per loop iteration:
 * see sl_pace_frame. The order is load-bearing and unchanged - the input
 * stream advances, the AI FIFO drains, the game's own retrace handler runs,
 * and the audio manager steps on the notification that handler produced. */
static void sl_vi_retrace_once(void)
{
    /* ATOMIC with the joyPoll removal at the call site: __scHandleRetrace is
     * the game's OWN retrace handler and calls joyPoll itself (sched.c:321),
     * so the pump must not also call it - double-polling per retrace corrupts
     * the recorded-input stream and every measurement downstream of it on this
     * deterministic replay.
     *
     * Driving the handler also makes sc->frameCount live (sched.c:319). That
     * counter is what the audio client's notify condition reads (sched.c:334);
     * left at its permanent zero it reads "even" forever and would signal
     * audio every retrace instead of every second one.
     *
     * Its own RSP/RDP scheduling is inert here by construction: task
     * submissions are intercepted at the command queue (osSendMesg) and never
     * reach sc->cmdQ, so __scAppendList finds nothing and curRSPTask stays 0. */
    extern void __scHandleRetrace(void *sc);
    extern void *sl_os_scheduler_ptr(void);
    u32 tca_af0 = (u32) g_AudioFrameCount;
    double sf_t0 = sf_threshold_ms() > 0.0 ? sl_now() : 0.0;
    double sf_audio_t0;
#ifdef SL_ALHEAP_TRACE
    { extern unsigned long sl_retrace_n; sl_retrace_n++; }
#endif
    sl_input_vi_advance();
    sf_audio_t0 = sf_t0 != 0.0 ? sl_now() : 0.0;
    /* The DAC drains whether or not the game looks at it, and the audio
     * manager sizes its next frame from what is left. One retrace, one drain -
     * the same 1:1 discipline the input advance is proven to. */
    { extern void sl_audio_ai_retrace(void); sl_audio_ai_retrace(); }
    if (sf_audio_t0 != 0.0) sf_audio_s += sl_now() - sf_audio_t0;
#ifdef SL_ALHEAP_TRACE
    { extern void sl_audio_observe_pre(void); sl_audio_observe_pre(); }
#endif
    __scHandleRetrace(sl_os_scheduler_ptr());
#ifdef SL_ALHEAP_TRACE
    /* between the handler and the step: the notify loop has run, so the frame
     * queue holds exactly what the live condition produced */
    { extern void sl_audio_observe_post(void); sl_audio_observe_post(); }
#endif
    sf_audio_t0 = sf_t0 != 0.0 ? sl_now() : 0.0;
    { extern void sl_audio_step(void); sl_audio_step(); }
    if (sf_audio_t0 != 0.0) sf_audio_s += sl_now() - sf_audio_t0;
    { extern unsigned sl_record_index(void);   /* sl_vi_advances, read only */
      sl_tca_emit(SL_TCA_LIVE_RETRACE, (u32) sl_record_index(), -1, -1, tca_af0); }
    sl_vi_elapsed++;
    sl_vi_count++;                       /* SL_PRES_STATS and sl_pres_hold; the game never reads it */
    if (sf_t0 != 0.0) sf_vi_s += sl_now() - sf_t0;
    /* How many retraces this frame has issued SO FAR, which is what the audio
     * fill records as its position in the frame (sl_wf_live_fill). Counted
     * here rather than at the call sites so retraces pumped from elsewhere -
     * sl_audio_wait_seqp_stopped's music transitions - are included, and reset
     * at the frame boundary. */
    sl_frame_retraces++;
}

/*
 * Wait for a sequence player to reach AL_STOPPED, advancing the world while
 * waiting. src/music.c calls this in place of its three bare spins.
 *
 * WHY THE BARE SPIN CANNOT WORK HERE. Only __CSPVoiceHandler moves the player
 * out of AL_PLAYING (csplayer.c:238-297), it runs from alAudioFrame, and
 * alAudioFrame is reached from sl_audio_step - which this file drives from the
 * VI retrace above. On the console amMain owns its own thread and gets there
 * on its own; natively osCreateThread and osStartThread are no-ops (:871-873),
 * so the game thread spinning on the state is the same thread that would have
 * cleared it. Measured at src/music.c:912 before this existed: 2,000,000
 * consecutive reads of state=1 with g_AudioFrameCount frozen. That is a
 * softlock, not slowness, and it is what made the title sequence hang at the
 * gun barrel.
 *
 * ZERO COST WHEN ALREADY STOPPED, which is what protects the trace corpus. The
 * common case - and the only case any recorded trace reaches, since direct
 * boot never has a sequence playing at these call sites - tests the state once,
 * finds AL_STOPPED, pumps nothing and advances no input. Retraces are only
 * spent on the path that previously never returned.
 *
 * THE CAP IS A DIAGNOSTIC, NOT A POLICY. If a player ever fails to stop, the
 * old behaviour was an unbounded hang with no output; this gives up after a
 * generous bound and says so, which is a bug report rather than a frozen
 * window. 600 retraces is ten seconds of VI at NTSC rate, and the transition
 * measured here needs single digits.
 */
void sl_audio_wait_seqp_stopped(void *seqp)
{
    extern s32 alCSPGetState(void *seqp);
    unsigned spins = 0;

    if (seqp == NULL)
        return;
    while (alCSPGetState(seqp)) {
        int missed;
        if (++spins > 600) {
            fprintf(stderr, "sightline audio: sequence player %p still in "
                            "state %d after %u pumped retraces - giving up "
                            "rather than hanging\n",
                    seqp, (int) alCSPGetState(seqp), spins);
            return;
        }
        sl_vi_retrace_once();
        /* This retrace produces audio just like the pump's normal retrace.
         * Pace it on the same VI clock; otherwise each music transition
         * queues several frames instantly and the SDL playback delay grows
         * with every transition, even after returning to a menu. */
        missed = sl_pace_frame();
        while (missed-- > 0)
            sl_vi_retrace_once();
    }
    /* SILENT ON THE ZERO PATH, LOUD OTHERWISE - because "this pumps nothing on
     * the paths traces take" is the whole determinism argument, and an argument
     * nobody can see fail is worth nothing. A retrace spent here advances the
     * recorded input stream, so any run that prints this line has had its VI
     * timing moved and is not comparable to one that did not. Direct boot and
     * the headless gate print nothing at all; if they ever start, that is the
     * regression, stated by the binary rather than inferred. */
    if (spins > 0)
        fprintf(stderr, "sightline audio: pumped %u retrace(s) waiting for "
                        "sequence player %p to stop\n", spins, seqp);
}

/* ---- SL_PHASE: where a boot frame's wall time actually goes -------------
 *
 * PROFILING PROBE, off unless SL_PHASE is set to something other than "0".
 * It answers one question and no others: when an otherwise identical run
 * loses rendered updates across a boot screen, WHICH PHASE consumed the
 * missing wall time? The answer it produced is B-094 in docs/backlog.md.
 *
 * FOUR BUCKETS, and the split is exhaustive by construction rather than by
 * hope. One presented frame spans two services of gfxFrameMsgQ; the boundary
 * marks below cut that span into
 *
 *   A  game/frame work   previous frame's end -> the retrace block below.
 *                        This is everything the GAME did, and it INCLUDES B.
 *   B  sl_gfx_frame_dl   accumulated in src/gfx/sl_gfx_dl.c, drained here.
 *                        A subset of A, reported beside it, not added to it.
 *   C  retrace/platform  the VI retraces, the audio service they drive,
 *                        presentation, window events and the per-frame
 *                        reports - the whole tail, minus D.
 *   D  sleep/headroom    wall time actually spent inside sl_pace_frame.
 *
 * so A + C + D is the frame, and the report prints the residual against the
 * measured interval wall so a hole in that claim is visible rather than
 * argued. D IS MEASURED, NOT COMPUTED. A pacer-slack figure derived from the
 * schedule lies when the loop is behind - it reports accumulating deficit as
 * negative headroom. Wall time inside the pacer cannot go negative: a loop
 * with nothing to spare simply reads D near zero, which is the true answer.
 *
 * SL_PHASE alone has no per-frame output, file or capture. Four clock reads
 * and a handful of adds per frame are accumulated in memory, with one summary
 * per frontend menu interval. SL_SLOWFRAME_MS separately opts into at most 64
 * same-frame lines and an exit summary; its printing cost is excluded from
 * the next measured frame. current_menu is READ, never written.
 */
extern int current_menu;                 /* MENU, src/game/front.c:260 */
extern s32 g_ClockTimer;                 /* src/game/lv.c:94 */
extern s32 g_MenuTimer;                  /* src/game/front.c:264 */
void sl_phase_dl_take(double *dl_s, double *walk_s, unsigned *uploads); /* gfx */

static int sl_phase_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("SL_PHASE");
        double sf_ms = sf_threshold_ms();
        on = (v != NULL && *v != '0') || sf_ms > 0.0;
        if (sf_ms > 0.0) atexit(sf_summary);
    }
    return on;
}

static double ph_t_frame_end;            /* end of the previous presented frame */
static double ph_t_work_end;             /* game work -> retrace boundary */
static double ph_d_s;                    /* pacer wall time, this frame */
static int    ph_missed;                 /* catch-up retraces, this frame */

/* interval accumulators */
static int      ph_menu = -0x7fff;
static unsigned ph_frames, ph_clk1, ph_clk2, ph_clk3, ph_catchup, ph_slept;
static double   ph_a, ph_b, ph_bw, ph_c, ph_d, ph_wall, ph_amax, ph_bmax;
static double   ph_t0;                   /* interval start, for the residual */
static s32      ph_mt0;

static const char *sl_phase_menu_name(int m)
{
    switch (m) {
    case 0:  return "LEGAL";
    case 1:  return "NINTENDO";
    case 2:  return "RAREWARE";
    case 3:  return "EYE_INTRO";
    case 4:  return "GOLDENEYE";
    case 5:  return "FILE_SELECT";
    default: return "menu";
    }
}

static void sl_phase_flush(void)
{
    double wall_meas;
    if (!sl_phase_on() || ph_frames == 0) return;
    wall_meas = ph_t_frame_end - ph_t0;
    fprintf(stderr,
        "SL_PHASE %-11s(%3d) frames=%4u wall=%7.3fs fps=%5.1f | "
        "A game=%6.3fs(%4.1f%%) B dl=%6.3fs(%4.1f%%, walk %6.3fs) "
        "C rt/plat=%6.3fs(%4.1f%%) D sleep=%6.3fs(%4.1f%%)\n",
        sl_phase_menu_name(ph_menu), ph_menu, ph_frames, ph_wall,
        ph_wall > 0.0 ? ph_frames / ph_wall : 0.0,
        ph_a, ph_wall > 0.0 ? 100.0 * ph_a / ph_wall : 0.0,
        ph_b, ph_wall > 0.0 ? 100.0 * ph_b / ph_wall : 0.0, ph_bw,
        ph_c, ph_wall > 0.0 ? 100.0 * ph_c / ph_wall : 0.0,
        ph_d, ph_wall > 0.0 ? 100.0 * ph_d / ph_wall : 0.0);
    fprintf(stderr,
        "SL_PHASE %-11s      clk{1:%u,2:%u,3+:%u} catchup=%u slept=%u/%u "
        "menutimer=%d..%d  worst A=%.4fs B=%.4fs  residual=%+.4fs\n",
        sl_phase_menu_name(ph_menu), ph_clk1, ph_clk2, ph_clk3, ph_catchup,
        ph_slept, ph_frames, (int) ph_mt0, (int) g_MenuTimer,
        ph_amax, ph_bmax, wall_meas - (ph_a + ph_c + ph_d));
    ph_frames = 0; ph_clk1 = ph_clk2 = ph_clk3 = ph_catchup = ph_slept = 0;
    ph_a = ph_b = ph_bw = ph_c = ph_d = ph_wall = ph_amax = ph_bmax = 0.0;
}

/* End of game/frame work. Everything after this call and before the frame end
 * is retrace, pacing and presentation. */
static void sl_phase_work_end(void)
{
    if (!sl_phase_on()) return;
    ph_t_work_end = sl_now();
    ph_d_s = 0.0;
    ph_missed = 0;
}

/* Wall time inside the pacer, measured rather than derived. */
static int sl_phase_pace_frame(void)
{
    int missed;
    double t0, dt;
    if (!sl_phase_on()) return sl_pace_frame();
    t0 = sl_now();
    missed = sl_pace_frame();
    dt = sl_now() - t0;
    ph_d_s += dt;
    if (dt > 0.0005) ph_slept++;             /* actually gave time back */
    ph_missed += missed;
    return missed;
}

static void sl_phase_frame_end(void)
{
    double now, a, cd, wall;
    double dl_s = 0.0, walk_s = 0.0;
    unsigned uploads = 0u;
    double sf_ms;

    if (!sl_phase_on()) return;
    now = sl_now();
    sl_phase_dl_take(&dl_s, &walk_s, &uploads);
    sf_ms = sf_threshold_ms();

    if (ph_t_frame_end == 0.0 || ph_t_work_end == 0.0) {  /* first frame: no span yet */
        ph_t_frame_end = now;
        ph_menu = current_menu;
        ph_t0 = now;
        ph_mt0 = g_MenuTimer;
        sf_vi_s = sf_audio_s = sf_boundary_s = 0.0;
        return;
    }

    if (current_menu != ph_menu) {
        sl_phase_flush();
        ph_menu = current_menu;
        ph_t0 = ph_t_frame_end;
        ph_mt0 = g_MenuTimer;
    }

    a    = ph_t_work_end - ph_t_frame_end;
    cd   = now - ph_t_work_end;
    wall = now - ph_t_frame_end;

    if (sf_ms > 0.0 && wall * 1000.0 >= sf_ms) {
        extern unsigned sl_record_index(void);
        unsigned record = sl_record_index();
        if (wall * 1000.0 > sf_slowest_ms) {
            sf_slowest_ms = wall * 1000.0;
            sf_slowest_frame = record;
        }
        if (sf_emitted < 64u) {
            fprintf(stderr, "SLOWFRAME record=%u audio_ord=%lu mono_s=%.6f "
                    "wall_ms=%.3f a_ms=%.3f b_ms=%.3f walk_ms=%.3f "
                    "c_ms=%.3f d_ms=%.3f "
                    "vi_ms=%.3f audio_ms=%.3f boundary_ms=%.3f uploads=%u\n",
                    record, sl_ai_submits, now, wall * 1000.0,
                    a * 1000.0, dl_s * 1000.0, walk_s * 1000.0,
                    (cd - ph_d_s) * 1000.0,
                    ph_d_s * 1000.0, sf_vi_s * 1000.0,
                    sf_audio_s * 1000.0, sf_boundary_s * 1000.0, uploads);
            sf_emitted++;
        } else sf_suppressed++;
    }
    sf_vi_s = sf_audio_s = sf_boundary_s = 0.0;

    ph_frames++;
    ph_wall += wall;
    ph_a += a;
    ph_b += dl_s;
    ph_bw += walk_s;
    ph_d += ph_d_s;
    ph_c += cd - ph_d_s;
    ph_catchup += (unsigned) ph_missed;
    if (a > ph_amax) ph_amax = a;
    if (dl_s > ph_bmax) ph_bmax = dl_s;
    if (g_ClockTimer <= 1) ph_clk1++;
    else if (g_ClockTimer == 2) ph_clk2++;
    else ph_clk3++;

    /* Exclude diagnostic output from the following frame's wall span. */
    ph_t_frame_end = sf_ms > 0.0 ? sl_now() : now;
}

static void sl_pump(sl_OSMesgQueue *q)
{

    unsigned i;
    for (i = 0; i < 8; i++) {
        if (sl_timers[i].armed && sl_timers[i].mq == q) {
            sl_timers[i].armed = 0;
            osSendMesg(q, sl_timers[i].msg, 0);
            return;
        }
    }
    /* joy.c's poll handshakes and the poll cycle itself both live in
     * joyPoll(), which only the scheduler thread calls on hardware.  The
     * pump stands in for the scheduler: a block on a handshake ack queue
     * means a request is pending - run joyPoll and it consumes the request
     * and sends the ack. */
    if (q == &g_ContDisablePollReceiveMessageQueue
        || q == &g_ContEnablePollReceiveMessageQueue) {
        extern void joyPoll(void);
        joyPoll();
        if (q->validCount > 0)
            return;
    }
    if (q == &gfxFrameMsgQ) {
        /* A FINISHED GRAPHICS TASK IS NOT A VERTICAL RETRACE, which is why
         * this delivery now sits AHEAD of the retrace below. The comment here
         * always said "deliver its reply first"; the block was second, and
         * that one-line disagreement set the whole front end running at half
         * the update rate.
         *
         * MEASURED, windowed, SL_FPS=60, over the Legal screen (BOOTPROBE):
         *
         *   gfxsvc=242  taskret=121  retrace=242  game frames=121  missed=0
         *   g_ClockTimer == 2 on 121 of 121 frames
         *
         * Two pump services occur per game frame - this one delivering the
         * completed task, and one finishing the frame - and BOTH ran a
         * retrace. So every game frame was charged two VIs: sl_vi_elapsed was
         * 2, sl_ticks_next returned 2, deltaFrames was 2, and the game update
         * ran at 30 Hz behind a correctly paced 60 Hz VI. paced missed=0, so
         * the VI catch-up was not involved; SL_VI_CATCHUP=0 reproduces the
         * same 242/121 exactly.
         *
         * That pulls Rare's two clocks apart, and the split is visible on
         * screen. The menu timers accumulate g_ClockTimer, so they stayed
         * RIGHT - the Legal screen's 241 ticks still took 4.03 s. The logo
         * animation advances a fixed step per CONSTRUCTOR call, so it got half
         * the calls it should: the Nintendo logo took 250 steps across its 501
         * VIs where the console takes one per VI. Same screen duration, half
         * the rotation - which is exactly what comparing against the cartridge
         * showed.
         *
         * On hardware the reply to a finished RSP/RDP task arrives on its own
         * interrupt and costs no retrace whatever, so the repair is to stop
         * spending one here. No timer, threshold or animation step is touched.
         */
        if (sl_sc_count > 0) {
            sl_OSScTask *t = sl_sc_tasks[sl_sc_head & 7];
            sl_sc_head++;
            sl_sc_count--;
            osSendMesg(t->msgQ ? t->msgQ : q, t->msg, 0);
            /* Return only when the reply actually landed on the queue the
             * caller is blocked on - otherwise boss.c gets -1 from a BLOCKING
             * receive and reads a stale message pointer. With audio off every
             * task replies to gfxFrameMsgQ (rsp.c:272), so this is the same
             * behaviour as before; with audio on it is not. */
            if (!t->msgQ || (sl_OSMesgQueue *) t->msgQ == q)
                return;
        }
        /* SL_PHASE: game/frame work ends here - everything below this line
         * is retrace, pacing and presentation. */
        sl_phase_work_end();
        /* THE FILL'S FRAME INDEX, advanced here so the recording side and the
         * replay side both number a frame at the same point in the same block
         * - one per block, exactly as .vis and .ticks are indexed. The
         * per-frame retrace count is cleared with it: it is the position the
         * fill records itself at (sl_wf_live_fill). */
        sl_wf_frame++;
        sl_frame_retraces = 0u;
        /* with a VI-target stream, polling is entirely target-driven in
         * sl_ticks_next; without one, stand in for the scheduler's
         * per-retrace joyPoll here */
        if (!sl_vis_active()) {
            sl_vi_retrace_once();
            /* High-refresh presentation: extra frames in the time the pacing
             * sleep below would otherwise take. Nothing when render_fps is 0
             * (the default); see sl_pres_between. */
            sl_pres_between();
            /* ONE SLEEP PER VI RETRACE, and the retrace is the right boundary
             * because it is the clock the HARDWARE runs. sl_fps is documented
             * at its declaration as "VI rate for NTSC", and everything in the
             * block above is a VI-retrace side effect: the input stream
             * advances, the AI FIFO drains, __scHandleRetrace runs, and the
             * audio manager is notified on every second one.
             *
             * The sleep used to sit at the PRESENTATION boundary further down,
             * which is a different event and a rarer one. Measured on
             * facility/600 frames, windowed, SL_FPS=60:
             *
             *   PACE calls=300  slept=294  total=2.45s
             *   POLLBALANCE retraces=599
             *   AUDIOLIFE steps=299        wall 5.32s
             *
             * Two pump services occur per presented frame - one delivers the
             * completed GRAPHICS task, whose reply goes to gfxFrameMsgQ and so
             * takes the early return ABOVE (which, now that the block sits
             * ahead of this one, no longer spends a retrace), and one finishes
             * the frame - so pacing at the presentation site slept 300 times
             * where 599 retraces happened. The VI therefore ran at ~112 Hz instead of 60,
             * and every retrace-driven system ran with it: the audio manager
             * emitted ~56 tasks a second where the console emits ~30.
             *
             * That is a 2x audio PRODUCTION rate against a device that consumes
             * at 1x, so SDL's queue grew by one second of audio per real
             * second - measured at +0.997 s/s over 29 s, reaching 29.5 s of
             * backlog. Continuous music has no external timing reference and
             * still sounds correct behind that; a gunshot does not, which is
             * why effects appeared minutes late while music seemed fine.
             *
             * Pacing here makes the VI period the thing being held, so the
             * retrace-to-presentation ratio stays whatever the game asks for
             * rather than being fixed by where the sleep happens. */
            {
                /* The pacer is the only thing here that knows the wall clock,
                 * so it is also the only thing that can say how many VI
                 * periods went by unserviced. Run them: on hardware they
                 * happened whether or not the frame was ready. */
                int missed = sl_phase_pace_frame();
                while (missed-- > 0)
                    sl_vi_retrace_once();
            }
        } else {
            /* A RECORDED VI STREAM SERVICES AUDIO FROM THE RECORD INSTEAD.
             * This is the same position the retraces above occupy - after the
             * frame's game work, before its boundary - and the count is the
             * frame's recorded VI span, so sound state reaches each boundary
             * having advanced as far as it had live. It issues no joyPoll and
             * no VI advance: the poll head is driven from sl_ticks_next and the
             * VI accounting from the record. See sl_replay_audio_services.
             *
             * THE FILL GOES INSIDE THAT CADENCE, not before or after it. Live,
             * the fill ran in the pacing sleep, which sits after some of the
             * frame's retraces and before the rest, so the frame's services
             * were ordered [before][the fill][the remainder]. The record
             * carries that `before`, and the three calls here reproduce the
             * order rather than assuming the fill came first or last. A frame
             * with no fill record gets before = 0 and an empty fill, which
             * leaves this exactly the single full-cadence call it was. */
            {
                /* sl_wf_replay_before reads the frame's span itself and
                 * refuses a record whose placement that span cannot hold; it
                 * must run before anything consumes the span. */
                u32 before = sl_wf_replay_before();
                sl_replay_audio_services_n(before);
                sl_wf_replay_fill();
                sl_replay_audio_services();
            }
        }
        if (sl_trace_f != NULL) {
            if (sl_trace_skip > 0) {
                sl_trace_skip--;
            } else {
                extern void sl_state_capture(u32 tick);
                sl_state_capture(sl_trace_tick_no++);
            }
        }
        /* Frame boundary: the game has finished building this frame, so
         * present it and take window events. All no-ops under the null
         * backend, which is the default - trace replay must not sprout a
         * window. */
        {
            int want_hash = 0;
            unsigned h = (sl_pres_log_f(&want_hash) != NULL && want_hash) ? sl_gfx_backbuffer_hash() : 0u;
            double issued = sl_now();
            /* a cap below the VI rate: this frame's swap held (sl_pres_hold) */
            int held = sl_gfx_active() && sl_pres_hold();
            if (held) sl_gfx_hold_present();
            sl_gfx_end_frame();
            /* the regular present: the line extra frames are timed against */
            if (sl_gfx_active() && !held) {
                double back = sl_now();
                sl_pres_t_reg = sl_pres_t_anchor = issued;
                if (sl_pres_stats_on() && sl_ps_ns < SL_PRES_WIN_MAX)
                    sl_ps_swap[sl_ps_ns++] = (float) ((back - issued) * 1000.0);
                sl_pres_note(back, 0, 1.0, h);
            }
        }
        /* The window closing (SDL_QUIT: the X, Alt+F4) and the front end's
         * QUIT GAME row (sl_quit_request, below) leave by the SAME path: the
         * backend torn down - the pointer grab dropped, the GL context and
         * the window destroyed, SDL_Quit restoring any exclusive mode - then
         * exit(0) with its atexit work (the save flush, the reports). */
        if (!sl_gfx_poll() || sl_quit_requested()) {
            fprintf(stderr, sl_quit_requested()
                            ? "sightline native: quit requested at frame %u\n"
                            : "sightline native: window closed at frame %u\n", sl_frame);
            if (sl_trace_f) fclose(sl_trace_f);
            sl_gfx_shutdown();
            /* CLEAN CLOSE of the fill recording, which is the only thing that
             * marks its sidecar complete. A run that leaves by any other route
             * - a crash, a kill - leaves it marked OPEN, and a replay refuses
             * it rather than reproducing part of a session. */
            { extern void sl_wf_record_finish(void); sl_wf_record_finish(); }
            /* A sidecar with records left is a replay that did not reproduce
             * its recording - see sl_wheel_log_finish and sl_wf_finish. Both
             * exit nonzero rather than returning, so they are last. */
            { extern void sl_wf_finish(void); sl_wf_finish(); }
            { extern void sl_wheel_log_finish(void); sl_wheel_log_finish(); }
            exit(0);
        }
        {
            double b0 = sl_now();
            sl_gfx_begin_frame();
            if (sl_pres_stats_on() && sl_gfx_active() && sl_ps_nb < SL_PRES_WIN_MAX)
                sl_ps_begin[sl_ps_nb++] = (float) ((sl_now() - b0) * 1000.0);
        }
        /* Only when the retrace block above was skipped. A VI-target stream
         * drives its own cadence through sl_ticks_next and never enters that
         * block, so without this it would not be paced at all - but it is
         * paced WITHOUT catching up: the missed count belongs to the
         * retrace-driven path above, so it is deliberately discarded here. */
        if (sl_vis_active())
            (void) sl_phase_pace_frame();
        sl_cont_count_report();
        {
            double sf_t0 = sf_threshold_ms() > 0.0 ? sl_now() : 0.0;
            sl_vis_record_frame();
            /* The fill's own boundary, beside the .vis one: write what this
             * frame's fill did. Both streams use the same completed frame. */
            sl_wf_frame_end();
            if (sf_t0 != 0.0) sf_boundary_s += sl_now() - sf_t0;
        }
        sl_tick_rate_report();
        sl_phase_frame_end();
        /* B-100 PROBE, temporary. Inert unless SL_CAM_DBG is set; see
         * src/native/sl_game_query.c. */
        { extern s32 sl_cam_probe_frame(s32 frame); (void) sl_cam_probe_frame((s32) sl_frame); }
        /* Developer mark-teleport, native side (src/native/sl_teleport.c).
         * Inert unless SL_TELEPORT is set: one getenv on the first frame, an
         * int test thereafter, so an ordinary launch pays nothing. */
        { extern void sl_teleport_poll(void); sl_teleport_poll(); }
        /* Developer cheats and starting weapon (src/native/sl_cheat.c).
         * Inert unless SL_CHEATS or SL_WEAPON is set, on the same terms. */
        { extern void sl_cheat_poll(void); sl_cheat_poll(); }
        /* Live-only inventory snapshot and equip requests for the mouse wheel.
         * The game thread owns all inventory reads and weapon changes. */
        { extern int sl_live_input_active(void);
          extern void sl_weapon_wheel_poll(int live);
          sl_weapon_wheel_poll(sl_live_input_active()); }
        /* Mission-progress probe (src/native/sl_mission_dbg.c). Inert unless
         * SL_MISSION_DBG is set, on the same terms. */
        { extern void sl_mission_probe_frame(s32 frame); sl_mission_probe_frame((s32) sl_frame); }
        /* Inventory witness (src/native/sl_inv_dbg.c). Inert unless
         * SL_INV_DBG is set, on the same terms. */
        { extern void sl_inv_probe_frame(s32 frame); sl_inv_probe_frame((s32) sl_frame); }
        /* Ejected-casing witness (src/native/sl_casing_dbg.c). Inert unless
         * SL_CASING_DBG is set, on the same terms. */
        { extern void sl_casing_probe_frame(s32 frame); sl_casing_probe_frame((s32) sl_frame); }
        /* Character-record pointer witness (src/native/sl_chr_watch.c).
         * Inert unless SL_CHR_WATCH is set, on the same terms. */
        { extern void sl_chr_watch_frame(s32 frame); sl_chr_watch_frame((s32) sl_frame); }
#ifdef _WIN64
        /* Rolling model-pointer history for a recorded playthrough. */
        { extern void sl_model_watch_frame(s32 frame); sl_model_watch_frame((s32) sl_frame); }
#endif
        /* Credits-roll layout witness (src/native/sl_credits_dbg.c). Inert
         * unless SL_CREDITS_DBG is set, on the same terms. */
        { extern void sl_credits_probe_frame(s32 frame); sl_credits_probe_frame((s32) sl_frame); }
        sl_frame++;
        /* limit 0 means run until the window is closed. A windowed run that
         * did not name SL_FRAMES gets that too: the 1000-frame default is a
         * bring-up guard so a headless hang cannot spin forever, and applying
         * it to someone playing the game just quits on them mid-level.
         * Decided here rather than in sl_shim_configure because that runs
         * before sl_gfx_init, when there is no window to ask about yet. */
        if (!sl_frame_limit_set && sl_gfx_active())
            sl_frame_limit = 0;
        if (sl_frame_limit != 0 && sl_frame >= sl_frame_limit) {
#ifdef SL_ALHEAP_TRACE
            { extern void sl_poll_balance_report(void); sl_poll_balance_report();
              extern void sl_audio_lifecycle_report(void);
              sl_audio_lifecycle_report();
              extern void sl_noteoff_report(void); sl_noteoff_report();
              extern void sl_duration_report(void); sl_duration_report();
              extern void sl_pvoice_report(void); sl_pvoice_report();
              extern void sl_sfx_report(void); sl_sfx_report(); }
#endif
            { extern void sl_acmd_exec_report(void); sl_acmd_exec_report(); }
            sl_phase_flush();
            fprintf(stderr, "sightline native: survived %u pumped frames\n", sl_frame);
            if (sl_trace_f) fclose(sl_trace_f);
            /* As on the window-closing path above: the fill recording is
             * marked complete only here, and records left unapplied mean the
             * replay did not reproduce its recording. The checks are last
             * because they exit nonzero rather than returning. */
            { extern void sl_wf_record_finish(void); sl_wf_record_finish(); }
            { extern void sl_wf_finish(void); sl_wf_finish(); }
            { extern void sl_wheel_log_finish(void); sl_wheel_log_finish(); }
            exit(0);
        }
        osSendMesg(q, &sl_retrace_msg, 0);
        return;
    }
    fprintf(stderr, "sightline native: blocking recv on unknown queue %p at frame %u - "
                    "this is the next thing to implement\n", (void *) q, sl_frame);
    exit(2);
}

s32 osRecvMesg(sl_OSMesgQueue *q, void **msg, s32 flag)
{
    if (q->validCount == 0) {
        if (flag == 0 /*NOBLOCK*/)
            return -1;
        sl_pump(q);
        if (q->validCount == 0)
            return -1;
    }
    if (msg)
        *msg = q->msg[q->first];
    q->first = (q->first + 1) % q->msgCount;
    q->validCount--;
    return 0;
}

/* ---- threads: bookkeeping only; the main thread IS the process ---------- */
void osCreateThread(void *t, s32 id, void (*entry)(void *), void *arg, void *sp, s32 pri)
{ (void) t; (void) arg; (void) sp; (void) pri; SL_LOG("osCreateThread id=%d entry=%p\n", id, (void *) entry); }
void osStartThread(void *t)              { (void) t; }
void osStopThread(void *t)               { (void) t; }
void osSetThreadPri(void *t, s32 pri)    { (void) t; (void) pri; }
void osDestroyThread(void *t)            { (void) t; }
void osYieldThread(void)                 { }

/* ---- PI: the cartridge is the ROM file ---------------------------------- */
static unsigned char *sl_rom;
static long sl_rom_size;

static void sl_rom_load(void)
{
    const char *path = getenv("SL_ROM");
    FILE *f;
    if (!path) path = "build/u/ge007.u.z64";
    f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "sightline native: cannot open ROM %s\n", path); exit(3); }
    fseek(f, 0, SEEK_END); sl_rom_size = ftell(f); fseek(f, 0, SEEK_SET);
    sl_rom = malloc(sl_rom_size);
    if (fread(sl_rom, 1, sl_rom_size, f) != (size_t) sl_rom_size) exit(3);
    fclose(f);
    SL_LOG("ROM loaded: %s (%ld bytes)\n", path, sl_rom_size);
}

/* The whole image, read-only, for a native consumer that derives from the
 * ROM rather than DMAs from it (sl_ucode.c). Loads on first use exactly as
 * the PI paths do, so the SL_ROM contract is unchanged. */
const unsigned char *sl_rom_bytes(long *size)
{
    if (!sl_rom) sl_rom_load();
    *size = sl_rom_size;
    return sl_rom;
}

static long sl_rom_off(u32 devAddr) { return (long)(devAddr & 0x0FFFFFFFu); }

s32 osPiReadIo(u32 devAddr, u32 *data)
{
    long off = sl_rom_off(devAddr);
    if (!sl_rom) sl_rom_load();
    if (off + 4 <= sl_rom_size) {
        *data = ((u32) sl_rom[off] << 24) | ((u32) sl_rom[off+1] << 16)
              | ((u32) sl_rom[off+2] << 8) | sl_rom[off+3];
    } else {
        *data = 0;   /* past-end reads (the 0xFFB000 token probe) read as empty */
    }
    return 0;
}
s32 osPiWriteIo(u32 devAddr, u32 data) { (void) devAddr; (void) data; return 0; }
s32 osPiGetStatus(void) { return 0; }

s32 osPiRawStartDma(s32 dir, u32 devAddr, void *dram, u32 size)
{
    /* B-038.  Hardware DMA does not respect the allocator - it writes where the
     * game points it, including arena memory that has not been handed out as a
     * formal allocation. bgLoadRoomVtxData does exactly that. Tell ASan this
     * span is live before the copy, or every room load reports a
     * use-after-poison that is a faithful model of the hardware, not a bug.
     *
     * This deliberately WIDENS what ASan considers valid, so it can mask a
     * genuine DMA overrun. That is the right trade: modelling the hardware
     * honestly matters more than catching a class of bug the game's own DMA
     * sizes make unlikely. */
    SL_ASAN_UNPOISON(dram, (unsigned long) size);

    long off = sl_rom_off(devAddr);
    if (!dram) {
        /* stubbed allocators (audio-library heap) can hand callers NULL;
         * skipping the copy keeps a headless boot moving and fails loudly
         * later if anything actually reads the missing data */
        SL_LOG("DMA skipped: null dram for rom+0x%lx (%u bytes)\n", off, size);
        return -1;
    }
    if (!sl_rom) sl_rom_load();
    if (dir != 0) return 0;                        /* writes to cart: ignore */
    if (off < 0 || off >= sl_rom_size) { memset(dram, 0, size); return 0; }
    if (off + (long) size > sl_rom_size) size = (u32)(sl_rom_size - off);
    memcpy(dram, sl_rom + off, size);
    return 0;
}

s32 osPiStartDma(void *iomesg, s32 pri, s32 dir, u32 devAddr, void *dram, u32 size, sl_OSMesgQueue *mq)
{
    (void) iomesg; (void) pri;
    osPiRawStartDma(dir, devAddr, dram, size);
    if (mq) osSendMesg(mq, (void *) 0, 0);         /* completion message */
    return 0;
}
void osCreatePiManager(void *a, s32 b, void *c, s32 d) { (void) a; (void) b; (void) c; (void) d; }

/* ---- SP tasks: complete instantly; the oracle taps here later (T2) ------ */
void osSpTaskLoad(void *task)     { (void) task; }
void osSpTaskStartGo(void *task)  {
    extern void sl_gfx_task(void *task);
    SL_LOG("SP task @%p frame=%u\n", task, sl_frame);
    if (sl_gfx_active()) sl_gfx_task(task);
}
void osSpTaskYield(void)          { }
s32  osSpTaskYielded(void *task)  { (void) task; return 0; }

/* ---- AI: the audio DAC ---------------------------------------------------
 * The single seam where finished PCM leaves the game. A tree-wide
 * `grep -rn "osAi" src/ tools/ include/` finds four call sites outside
 * libultra, all of them in src/audi.c and covering three functions:
 * osAiSetFrequency (audi.c:340), osAiSetNextBuffer (522) and osAiGetLength
 * (529, 590). A companion `grep -rn "AI_DRAM_ADDR|AI_LEN_REG|AI_STATUS" src/`
 * outside libultra comes back EMPTY, so nothing bypasses these three by
 * poking the AI registers directly. This really is the whole boundary - the
 * audio equivalent of osContGetReadData for input.
 *
 * sl_audio.c opens a device only when a window is up or SL_AUDIO=1, so
 * headless replay reaches these and does nothing.
 */
unsigned int sl_audio_set_frequency(unsigned int rate);
unsigned int sl_audio_get_length(void);
int          sl_audio_submit(void *buf, unsigned int len);

s32 osAiSetFrequency(u32 freq)              { return (s32) sl_audio_set_frequency(freq); }
u32 osAiGetLength(void)                     { return sl_audio_get_length(); }
s32 osAiSetNextBuffer(void *buf, u32 size)  { return sl_audio_submit(buf, size); }

/* ---- VI ------------------------------------------------------------------ */
void osCreateViManager(s32 pri)                   { (void) pri; }
void osViSetEvent(sl_OSMesgQueue *mq, void *msg, u32 retraceCount) { (void) mq; (void) msg; (void) retraceCount; }
void osViSetMode(void *mode)                      { (void) mode; }
void osViSetSpecialFeatures(u32 f)                { (void) f; }
void osViSetXScale(float v)                       { (void) v; }
void osViSetYScale(float v)                       { (void) v; }
void osViSwapBuffer(void *fb)                     { (void) fb; }
void osViBlack(u32 active)                        { (void) active; }
void osViRepeatLine(u32 active)                   { (void) active; }
void *osViGetNextFramebuffer(void)                { static char fb[4]; return fb; }
void *osViGetCurrentFramebuffer(void)             { static char fb[4]; return fb; }

/* ---- events, interrupts, caches, TLB, misc ------------------------------ */
void osSetEventMesg(s32 event, sl_OSMesgQueue *mq, void *msg) { (void) event; (void) mq; (void) msg; }
u32  osSetIntMask(u32 mask)               { (void) mask; return 0; }
void osInitialize(void)                   { }
void osInvalDCache(void *a, s32 n)        { (void) a; (void) n; }
void osInvalICache(void *a, s32 n)        { (void) a; (void) n; }
void osWritebackDCache(void *a, s32 n)    { (void) a; (void) n; }
void osWritebackDCacheAll(void)           { }
#ifdef _WIN64
uintptr_t osVirtualToPhysical(void *a)    { return (uintptr_t)a; }
#else
u32  osVirtualToPhysical(void *a)         { return (u32)(uintptr_t) a; }
#endif
void osUnmapTLB(s32 idx)                  { (void) idx; }
u32  __osGetFpcCsr(void)                  { return 0; }
u32  __osSetFpcCsr(u32 v)                 { (void) v; return 0; }
u32  __osGetTLBHi(s32 idx)                { (void) idx; return 0; }
void osMapTLBRdb(void)                    { }

/* ---- controllers ---------------------------------------------------------
 * Controller 0 is always present, matching the emulator side where the
 * input plugin reports pad 0 connected whether or not a stream is loaded.
 *
 * SL_INPUT=<file> replays a recorded stream: one 4-byte big-endian word per
 * VI RETRACE.  This prose used to say "per CONTROLLER READ", and that was the
 * record/replay fidelity bug (2026-08-26): the stream is advanced by
 * sl_input_vi_advance(), once per retrace, and reads LATCH the current record
 * and consume nothing.  Reads are therefore NOT the stream's unit.  The
 * recorder below wrote one word per read, so a frame in which the game polled
 * twice emitted two records where replay consumes one, and the stream slid out
 * of phase with simulation time the further in you got.  Word
 * layout, CORRECTED 2026-08-25 - this comment used to read "buttons hi,
 * buttons lo, stick x, stick y", which is the reverse of what the code below
 * does and cost a day's worth of synthesised streams that decoded to a stick
 * deflection and no buttons at all:
 *
 *     byte 0  stick y      byte 2  buttons lo
 *     byte 1  stick x      byte 3  buttons hi
 * Neutral input after end of stream.
 */
typedef struct { unsigned short button; signed char stick_x, stick_y; unsigned char err, pad; } sl_OSContPad;
typedef struct { unsigned short type; unsigned char status, err; } sl_OSContStatus;

static unsigned char *sl_input_data;
/* The live pad, latched ONCE PER VI RETRACE in sl_input_vi_advance().  Reads
 * return this rather than sampling the keyboard afresh, which is what makes
 * live capture and replay the same shape: one value per retrace, latched, with
 * reads consuming nothing.  It is also what the SI does on hardware. */
static unsigned short sl_live_btn;
static signed char    sl_live_x, sl_live_y;
static int            sl_live_latched;
/* The second pad, latched on the same retrace as the first. */
static unsigned short sl_live_btn2;
static signed char    sl_live_x2, sl_live_y2;

/*
 * Whether to present TWO controllers instead of one.
 *
 * The 2.x control styles are the only ones in the game that can express modern
 * twin-stick or mouse-look (see sl_input.h), and they are unreachable unless
 * the game believes a second controller is plugged in: joyGetControllerCount
 * (src/joy.c:273) walks g_ConnectedControllers, and
 * controllerCheckDualControllerTypesAllowed (src/game/options.c:436) needs it
 * to be at least 2.
 *
 * The condition is exactly "live native input", and both halves matter:
 *
 *   sl_input_data == NULL  a recorded stream is four bytes per retrace - ONE
 *                          pad - and this milestone does not widen that
 *                          format. Replay must see what it always saw.
 *   sl_gfx_active()        no window means headless: trace replay and the
 *                          native health gate, neither of which has a live
 *                          device to read and both of which must be
 *                          bit-identical to before this existed.
 *
 * So determinism is untouched by construction, the same argument that governs
 * the live-input branch in osContGetReadData below.
 */
static int sl_live_two_pads(void)
{
    return sl_input_data == NULL && sl_gfx_active();
}

/**
 * The SAME condition, exported.
 *
 * src/platform/sl_input.c also has to decide whether live input exists, for
 * the native keyboard/mouse movement channels (src/native/sl_move_channels.c).
 * It must not answer that question with its own copy of the test: a second
 * copy is a second thing that can drift, and the thing it would drift on is
 * exactly the determinism guarantee - a recorded stream is four bytes per
 * retrace, ONE pad, and a headless run has no window. One predicate, one
 * definition, both callers.
 */
int sl_live_input_active(void)
{
    return sl_live_two_pads();
}
static unsigned sl_input_len;      /* bytes */
static unsigned sl_input_pos;      /* read index */
static unsigned sl_input_reads;
static unsigned sl_vi_advances;

/* The coordinate a mark is stamped in: replay is indexed by controller reads,
 * so this is what lets "seen here" survive into a replay. Defined here,
 * under the counter - the first attempt sat beside the vi_advance PROTOTYPE,
 * 267 lines above the declaration, and did not compile. */
/* The index a mark is stamped in MUST be the one the recorder writes, which
 * is the retrace counter - `input` holds one record per VI advance. It was
 * briefly the pad-read counter instead. The two run 1:1 today, so nothing
 * misbehaved, but nothing ENFORCES it either, and an unenforced ratio between
 * two counters is exactly what the replay-fidelity bug was. */
unsigned sl_record_index(void) { return (unsigned) sl_vi_advances; }

void sl_input_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;

    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_INPUT open failed: %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    sl_input_data = malloc(n);
    fread(sl_input_data, 1, n, f);
    fclose(f);
    sl_input_len = (unsigned) n;
    fprintf(stderr, "sightline native: input stream %s (%lu reads)\n", path, (unsigned long) (n / 4));
}

s32 osContInit(sl_OSMesgQueue *mq, unsigned char *bitpattern, void *status)
{
    sl_OSContStatus *st = status;
    (void) mq;
    memset(st, 0, 4 * sizeof *st);
    st[0].type = 0x0005;            /* CONT_ABSOLUTE | CONT_JOYPORT */
    st[1].err = st[2].err = st[3].err = 0x8;   /* CONT_NO_RESPONSE_ERROR */
    *bitpattern = 1;
    if (sl_live_two_pads()) {
        st[1].type = 0x0005;
        st[1].err  = 0;
        *bitpattern = 3;            /* ports 1 and 2 occupied */
    }
    return 0;
}

s32 osContStartReadData(sl_OSMesgQueue *mq) { if (mq) osSendMesg(mq, (void *) 0, 0); return 0; }

void osContGetReadData(void *pads_)
{
    sl_OSContPad *pads = pads_;

    memset(pads, 0, 4 * sizeof *pads);
    pads[1].err = pads[2].err = pads[3].err = 0x8;
    /* the libretro frontend advances the stream once per VI regardless of
     * SI activity, and the core latches it - game reads see the CURRENT
     * record and consume nothing.  The advance lives with the VI polls. */
    if (sl_input_data != NULL) {
        if (sl_input_pos + 4 <= sl_input_len) {
            unsigned char *b = sl_input_data + sl_input_pos;
            pads[0].button  = (unsigned short) ((b[3] << 8) | b[2]);
            pads[0].stick_x = (signed char) b[1];
            pads[0].stick_y = (signed char) b[0];
        }
    } else if (sl_gfx_active()) {
        /* Live keyboard and mouse, and ONLY here: a recorded stream always
         * wins, and with no window sl_gfx_active() is 0, so headless replay
         * takes the branch above or stays neutral exactly as before.  That is
         * the whole determinism argument - there is no third producer.
         * (Tree-wide: osContGetReadData has one game-side caller, src/joy.c:476;
         *  src/libultrare/io/contreaddata.c is the N64 build's copy and is not
         *  linked natively.) */
        if (sl_live_latched) {
            pads[0].button  = sl_live_btn;
            pads[0].stick_x = sl_live_x;
            pads[0].stick_y = sl_live_y;
        } else {
            /* before the first retrace there is no latch yet */
            sl_input_live_get(&pads[0].button, &pads[0].stick_x, &pads[0].stick_y);
        }
        /* The second pad, for the 2.x styles. Present whenever live input is,
         * so that the game counts two controllers and offers those styles at
         * all; it reads neutral under every 1.x style. */
        if (sl_live_two_pads()) {
            pads[1].err = 0;
            if (sl_live_latched) {
                pads[1].button  = sl_live_btn2;
                pads[1].stick_x = sl_live_x2;
                pads[1].stick_y = sl_live_y2;
            } else {
                sl_input_live_get2(&pads[1].button, &pads[1].stick_x,
                                   &pads[1].stick_y);
            }
        }
    }
    /* Stick is printed too, and that is not cosmetic: "I cannot rotate" is
     * invisible in a button-only dump, because under control style 1.2 the
     * stick IS the look axis and the buttons stay at 0000 while you turn. */
    if (getenv("SL_INPUT_DEBUG") != NULL)
        fprintf(stderr, "poll %u record=%u button=%04x stick=(%d,%d)\n",
                sl_input_reads, sl_input_pos / 4, pads[0].button,
                (int) pads[0].stick_x, (int) pads[0].stick_y);
    sl_input_reads++;

    /* A mark raised by SIGUSR1 is written here, not in the handler - fopen and
     * fprintf are not async-signal-safe. This is also the only place that runs
     * whether or not there is a window, which is what makes it verifiable. */
    {
        extern int  sl_mark_pending_take(void);
        extern void sl_run_mark(unsigned);
        if (sl_mark_pending_take()) sl_run_mark((unsigned) sl_input_reads);
    }
}

/*
 * SL_INPUT_RECORD=<file> writes the stream SL_INPUT replays, in the SAME unit
 * replay consumes it: ONE WORD PER VI RETRACE, emitted here.
 *
 * It used to be written from the controller-read path, one word per read, and
 * that is the record/replay fidelity bug of 2026-08-26.  Replay advances the
 * stream once per retrace; live play polls from a scheduler running against
 * real time, so the number of reads inside one retrace varies with frame rate.
 * Recording per read therefore emitted a stream whose records did not
 * correspond one-to-one with the retraces replay would feed them to, and the
 * two slid apart as the run went on - faithful early, wrong later.  Measured
 * on the playtest marks run: replayed, Bond died at read ~12161 of 16547 at a
 * spot the live run walked through unharmed.
 *
 * Nothing about the FORMAT changed, so the 119 streams in tools/trace/inputs
 * remain valid as-is and need no conversion: they came from the libretro
 * frontend, which already advances once per VI.  This makes the native
 * recorder agree with them instead of disagreeing.
 *
 * Byte order matches the reader above - byte 0 stick y, byte 1 stick x,
 * byte 2 buttons lo, byte 3 buttons hi.
 */
static void sl_input_record_vi(void)
{
    static FILE *rec;
    static int   rec_tried;
    unsigned short btn;
    signed char x, y;
    unsigned char w[4];

    if (!rec_tried) {
        const char *path = getenv("SL_INPUT_RECORD");
        rec_tried = 1;
        if (path != NULL) {
            rec = fopen(path, "wb");
            if (rec == NULL)
                fprintf(stderr, "sightline native: SL_INPUT_RECORD open "
                                "failed: %s\n", path);
            else
                fprintf(stderr, "sightline native: recording input -> %s\n",
                        path);
        }
    }
    if (rec == NULL)
        return;

    /* whatever this retrace's reads will see: the stream record just advanced
     * to, or the pad just latched */
    if (sl_input_data != NULL) {
        if (sl_input_pos + 4 <= sl_input_len) {
            unsigned char *b = sl_input_data + sl_input_pos;
            btn = (unsigned short) ((b[3] << 8) | b[2]);
            x   = (signed char) b[1];
            y   = (signed char) b[0];
        } else {
            btn = 0; x = 0; y = 0;       /* neutral past end of stream */
        }
    } else {
        btn = sl_live_btn; x = sl_live_x; y = sl_live_y;
    }

    w[0] = (unsigned char) y;
    w[1] = (unsigned char) x;
    w[2] = (unsigned char) (btn & 0xff);
    w[3] = (unsigned char) ((btn >> 8) & 0xff);
    fwrite(w, 1, 4, rec);
    /* flushed every retrace: a crash or a hang must not lose the tail, which
     * is precisely the part worth replaying. */
    fflush(rec);
}

/*
 * SL_VIS_RECORD=<file>: the correspondence a live capture was missing.
 *
 * The input stream is indexed by VI retraces, but the SIMULATION advances per
 * game frame, so what a frame does depends on how many VIs elapsed inside it.
 * Replaying natively that ratio is rock steady - measured 2.000 VI per frame,
 * every frame - while a windowed session on a real display drops frames under
 * load and does not hold any fixed ratio.  Feed a stream recorded at a varying
 * ratio to a replay running at a fixed one and the input lines up early and
 * slides later, which is exactly the observed failure.
 *
 * SL_VIS already consumes this correspondence: one u32 BE per game frame, the
 * ABSOLUTE VI index at that frame's boundary.  It existed only for emulator
 * traces, extracted after the fact by nativediff.py --extract-ticks from
 * frame-counter jumps; nothing produced it for a native live session.  This
 * writes it at the frame boundary, where the number is known exactly rather
 * than reconstructed.
 *
 * This is a SIDECAR, so the input format does not change and the 119 streams
 * in tools/trace/inputs stay valid as-is, with their own .vis files where they
 * have them.  A stream with no .vis replays exactly as it does today.
 */
/*
 * ---- THE MOVEMENT SIDECAR (SL_MOVE / SL_MOVE_RECORD) ---------------------
 *
 * MEASURED 2026-09-08, and it is why this exists. Two Dam playtest
 * witnesses were recorded natively - `dam-seam-00.input`, 14180 bytes, and
 * `dam-truck-00.input`, 2248 bytes - and both replay with Bond STANDING STILL.
 * Decoded, `dam-seam-00.input` holds 3545 records with the stick at (0,0) in
 * EVERY ONE of them and no d-pad in any of them; the only buttons present are
 * Z, B and START. Replayed, the camera probe (SL_CAM_DBG) shows the player
 * frozen from frame 2401 to the end of the run. The files are not empty and
 * not corrupt - they are FAITHFUL RECORDINGS OF THE PAD, and those sessions were
 * not played with the pad.
 *
 * THE DEFECT. Native keyboard and mouse do not drive the N64 stick. They
 * supply four movement channels and a linear look pair through
 * sl_move_channels_set / sl_mouse_look_set (src/native/sl_move_channels.c),
 * published by src/platform/sl_input.c and consumed at the seam in
 * bondviewProcessInput. sl_input_record_vi below writes sl_live_btn/x/y and
 * NOTHING ELSE, so every one of those six numbers was dropped on the floor.
 * Tree-wide, the only producer is sl_input.c:1931 and the only file writer was
 * the pad recorder: `grep -rn "sl_move_channels_set\|sl_mouse_look_set" src/`.
 * A session played with keyboard and mouse therefore recorded a stream that
 * was NON-EMPTY AND INERT - the worst shape a witness can have, because it
 * passes every "did it record?" check and reproduces nothing.
 *
 * THE FIX IS A SIDECAR, for the same reason .vis is one: the 4-byte-per-
 * retrace input format does not change, so the 119 streams in
 * tools/trace/inputs stay valid as they are, and a stream with no .move
 * replays EXACTLY as it does today - byte for byte, by construction, because
 * sl_move_data stays NULL and nothing below runs.
 *
 * THE UNIT IS THE RETRACE, matching the input stream record for record. That
 * is deliberate and it is the lesson of the 2026-08-26 fidelity bug: the
 * channels are published once per presented FRAME, and recording in frame
 * units would produce a sidecar whose records do not correspond one-to-one
 * with the retraces a replay feeds them to. Recorded here and consumed here,
 * one per call to sl_input_vi_advance, the two cannot slide apart.
 *
 * Record layout, 16 bytes, big-endian like every other stream here:
 *
 *     0  u8   flags   bit0 four channels active, bit1 linear look active
 *     1  s8   walk    + = forward          2  s8  strafe  + = right
 *     3  s8   turn    + = right            4  s8  pitch   + = down
 *     5..7    zero, reserved
 *     8  u32  yaw   IEEE754 float bits, degrees, + = right
 *    12  u32  pitch IEEE754 float bits, degrees, + = up
 *
 * The four fit in s8 because every producer and consumer of them works in the
 * game's own +/-70 unit (bondview2.c:5635 and friends divide by 70.0f). The
 * look pair is stored as raw float bits rather than a fixed-point unit so that
 * there is no scale to get wrong and nothing to document: what was published
 * is what is replayed.
 *
 * A WITHHELD FRAME IS DATA. flags bit0 clear replays as "the channels were not
 * active", which is what makes letting go of the keys, opening the watch and
 * a menu coming up replay as themselves instead of as the last active frame
 * repeated. That is why the recorder reads sl_move_channels_peek rather than
 * sl_move_channels_get.
 */
#define SL_MOVE_MAGIC   0x534C4D56u     /* "SLMV" */
#define SL_MOVE_RECSZ   16u

extern void sl_move_channels_set(int active, int walk, int strafe, int turn,
                                 int pitch);
extern void sl_move_channels_peek(int *active, int *walk, int *strafe,
                                  int *turn, int *pitch);
extern void sl_mouse_look_set(int active, float yaw_deg, float pitch_deg);
extern void sl_mouse_look_peek(int *active, float *yaw_deg, float *pitch_deg);

static unsigned char *sl_move_data;     /* replay: the loaded sidecar */
static unsigned       sl_move_len, sl_move_pos;
static FILE          *sl_move_rec;
static int            sl_move_rec_tried;

/**
 * Whether a recorded movement sidecar owns the channels this run.
 *
 * ONE definition, two callers, exactly as sl_live_input_active is: the live
 * poll in src/platform/sl_input.c must not publish over a replay. Without
 * this it would, and it would do so silently - `live` is 0 during any replay,
 * so the poll calls sl_move_channels_set(0, ...) every frame and would clear
 * the replayed values between retraces. A RECORDED STREAM ALWAYS WINS, which
 * is already the rule the pad follows in osContGetReadData above.
 */
int sl_move_replay_active(void)
{
    return sl_move_data != NULL;
}

static unsigned long sl_move_frame_reads, sl_move_frame_misses;

/* How many frames read the record after the pad head, and how many found no
 * such record (the end of the sidecar). See sl_move_publish_frame_read. */
static void sl_move_frame_report(void)
{
    fprintf(stderr, "MOVE FRAME READS aligned=%lu no-next-record=%lu\n",
            sl_move_frame_reads, sl_move_frame_misses);
}

void sl_move_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    u32 magic, recsz;

    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_MOVE open failed: %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 8) {
        fprintf(stderr, "sightline native: SL_MOVE %s is %ld bytes - not a "
                        "movement sidecar\n", path, n);
        exit(2);
    }
    sl_move_data = malloc((size_t) n);
    if (sl_move_data == NULL || fread(sl_move_data, 1, (size_t) n, f) != (size_t) n) {
        fprintf(stderr, "sightline native: SL_MOVE %s short read\n", path);
        exit(2);
    }
    fclose(f);

    /* Validated rather than assumed. A sidecar handed to the wrong build, or
     * truncated by a crash mid-write, must say so here instead of replaying as
     * a stream of plausible-looking garbage - this file has a standing rule
     * that an instrument which cannot fail is not an instrument. */
    magic = ((u32) sl_move_data[0] << 24) | ((u32) sl_move_data[1] << 16)
          | ((u32) sl_move_data[2] << 8)  | sl_move_data[3];
    recsz = ((u32) sl_move_data[4] << 24) | ((u32) sl_move_data[5] << 16)
          | ((u32) sl_move_data[6] << 8)  | sl_move_data[7];
    if (magic != SL_MOVE_MAGIC || recsz != SL_MOVE_RECSZ) {
        fprintf(stderr, "sightline native: SL_MOVE %s has magic %08x recsz %u"
                        " - expected %08x / %u\n", path,
                (unsigned) magic, (unsigned) recsz,
                (unsigned) SL_MOVE_MAGIC, (unsigned) SL_MOVE_RECSZ);
        exit(2);
    }
    sl_move_data += 8;
    sl_move_len   = (unsigned) n - 8u;
    sl_move_pos   = 0;
    atexit(sl_move_frame_report);
    fprintf(stderr, "sightline native: movement sidecar %s (%lu retraces) - "
                    "keyboard/mouse movement is replayed\n",
            path, (unsigned long) (sl_move_len / SL_MOVE_RECSZ));
}

/* Set the four channels and the look pair from one record. */
static void sl_move_apply(const unsigned char *b)
{
    union { u32 u; float f; } yaw, pit;
    int flags;

    flags  = b[0];
    yaw.u  = ((u32) b[8]  << 24) | ((u32) b[9]  << 16)
           | ((u32) b[10] << 8)  | b[11];
    pit.u  = ((u32) b[12] << 24) | ((u32) b[13] << 16)
           | ((u32) b[14] << 8)  | b[15];

    sl_move_channels_set(flags & 1, (int) (signed char) b[1],
                         (int) (signed char) b[2], (int) (signed char) b[3],
                         (int) (signed char) b[4]);
    sl_mouse_look_set((flags >> 1) & 1, yaw.f, pit.f);
}

/* Publish the record for THIS retrace. Past the end of the sidecar the
 * channels go inactive rather than holding the last value, which is the same
 * rule the input stream follows (neutral after end of stream). */
static void sl_move_publish_vi(void)
{
    if (sl_move_data == NULL)
        return;
    if (sl_move_pos + SL_MOVE_RECSZ > sl_move_len) {
        sl_move_channels_set(0, 0, 0, 0, 0);
        sl_mouse_look_set(0, 0.0f, 0.0f);
        return;
    }
    sl_move_apply(sl_move_data + sl_move_pos);
    sl_move_pos += SL_MOVE_RECSZ;
}

/* THE RECORD THE GAME READS THIS FRAME, for a stamped native stream: the one
 * AFTER the pad's poll head, published without consuming it.
 *
 * Live, the four channels and the look pair are published once per frame, by
 * sl_input_live_poll inside sl_gfx_poll at the frame boundary below (its only
 * caller; tree-wide search for sl_gfx_poll( and sl_input_live_poll), after
 * that frame's retraces. The next frame's game work reads them directly
 * (bondviewProcessInput: sl_move_channels_get, sl_mouse_look_get) and only
 * then runs its own retraces, each of which records the value it read
 * (sl_move_record_vi). So the value frame i read is in EVERY record of frame
 * i's own span, the first being record index record[i-1] + 2.
 *
 * The pad is a different path: it is latched at each retrace and reaches the
 * game through joyPoll and the next frame's consume, one frame later, which
 * is what the poll head (record[i-1] + 2 polls, so records through
 * record[i-1] + 1) reproduces. The .move cursor rides that same loop
 * (sl_input_vi_advance), so after it the published record is record[i-1] + 1
 * - the value frame i-1 read. MEASURED on a scripted live session and its
 * replay: every non-zero look sample reached the replay one tick after live
 * (34 of 34; tick 304 first), and the view angle split two ticks into the
 * first fast burst.
 *
 * So this publishes record[i-1] + 2, which is the cursor's NEXT record, and
 * leaves the cursor where it is: the retraces that follow publish that same
 * record again, so re-recording a replay still writes record N at VI N. The
 * whole record moves together because all five values share the one
 * publication and the one read. The opening frame (no previous .vis record)
 * keeps what the cursor published.
 *
 * NO NEXT RECORD: the sidecar has ended for this frame's read, so the
 * channels go inactive - the same neutral-after-end rule sl_move_publish_vi
 * applies. Leaving the store alone instead would let a frame that polls
 * nothing (or whose poll stopped at the last record) read the LAST record's
 * walk and look for as long as the replay runs. The cursor is not moved. */
static void sl_move_publish_frame_read(void)
{
    if (sl_move_data == NULL)
        return;
    if (sl_move_pos + SL_MOVE_RECSZ > sl_move_len) {
        sl_move_channels_set(0, 0, 0, 0, 0);
        sl_mouse_look_set(0, 0.0f, 0.0f);
        sl_move_frame_misses++;
        return;
    }
    sl_move_apply(sl_move_data + sl_move_pos);
    sl_move_frame_reads++;
}

/* Write the record for THIS retrace, in the same unit and at the same point in
 * sl_input_vi_advance that sl_input_record_vi writes the pad, so record N of
 * the sidecar and record N of the .input stream describe one instant. */
static void sl_move_record_vi(void)
{
    unsigned char w[SL_MOVE_RECSZ];
    union { u32 u; float f; } yaw, pit;
    int active = 0, walk = 0, strafe = 0, turn = 0, pitch = 0, mlon = 0;
    float myaw = 0.0f, mpit = 0.0f;

    if (!sl_move_rec_tried) {
        const char *path = getenv("SL_MOVE_RECORD");
        sl_move_rec_tried = 1;
        if (path != NULL) {
            sl_move_rec = fopen(path, "wb");
            if (sl_move_rec == NULL) {
                fprintf(stderr, "sightline native: SL_MOVE_RECORD open "
                                "failed: %s\n", path);
            } else {
                unsigned char head[8];
                sl_w32be(head, SL_MOVE_MAGIC);
                sl_w32be(head + 4, SL_MOVE_RECSZ);
                fwrite(head, 1, 8, sl_move_rec);
                fprintf(stderr, "sightline native: recording keyboard/mouse "
                                "movement -> %s\n", path);
            }
        }
    }
    if (sl_move_rec == NULL)
        return;

    /* On a REPLAY this records what the sidecar just published, so that
     * re-recording a replay round-trips - the same property the pad recorder
     * above has, and the thing tools/trace/ roundtrip checking relies on. */
    sl_move_channels_peek(&active, &walk, &strafe, &turn, &pitch);
    sl_mouse_look_peek(&mlon, &myaw, &mpit);

    /* Clamped, not truncated. The four are the game's own +/-70 unit and every
     * producer already stays inside it, but a value that ever left the range
     * must not wrap sign in an s8 and replay as a hard turn the other way. */
    if (walk   >  127) walk   =  127;  if (walk   < -128) walk   = -128;
    if (strafe >  127) strafe =  127;  if (strafe < -128) strafe = -128;
    if (turn   >  127) turn   =  127;  if (turn   < -128) turn   = -128;
    if (pitch  >  127) pitch  =  127;  if (pitch  < -128) pitch  = -128;

    yaw.f = myaw;
    pit.f = mpit;

    memset(w, 0, sizeof w);
    w[0] = (unsigned char) ((active ? 1 : 0) | (mlon ? 2 : 0));
    w[1] = (unsigned char) (signed char) walk;
    w[2] = (unsigned char) (signed char) strafe;
    w[3] = (unsigned char) (signed char) turn;
    w[4] = (unsigned char) (signed char) pitch;
    sl_w32be(w + 8,  yaw.u);
    sl_w32be(w + 12, pit.u);
    fwrite(w, 1, SL_MOVE_RECSZ, sl_move_rec);
    /* flushed every retrace, for the same reason the pad stream is: a crash or
     * a hang must keep the tail, which is the part worth replaying. */
    fflush(sl_move_rec);
}

/* ---- THE ACTION SIDECAR (SL_ACT / SL_ACT_RECORD) -------------------------
 *
 * WHY IT EXISTS. The pad stream carries N64 buttons and the .move sidecar
 * carries the four keyboard/mouse movement channels, and between them they
 * reproduce walking. Neither carries an ACTION, so a HELD action - Sprint,
 * crouch-hold, a held zoom - could not be replayed at all: the action channels
 * are published only by the live poll, so every replay read them as zero. A
 * movement claim about a held Shift therefore had no witness that did not
 * involve a person at a keyboard. This sidecar is that witness.
 *
 * WHAT A RECORD HOLDS, and the evidence for including each piece. The game's
 * once-per-tick read, sl_action_channels_get, returns THREE things: the held
 * level mask, an edge mask, and a zoom tick for each direction. A record that
 * carried only levels would replay a session's held keys faithfully and drop
 * every interaction, reload, weapon change and scope movement in it - and it
 * would do so silently, which is the one shape this file refuses to ship (see
 * the .move header above on a witness that passes every "did it record?"
 * check and reproduces nothing). So all three are recorded:
 *
 *   - LEVELS: the 14-bit held mask, the whole point of the file.
 *   - EDGE COUNTS, per action, not a bit. The getter itself reduces edges to a
 *     bit for 12 of the 14 - its own comment says how many is not meaningful
 *     to any consumer, since the game can interact or cycle once per tick -
 *     but for the two ZOOM actions the COUNT is multiplied into pulse ticks
 *     (SL_ACT_ZOOM_TICKS_PER_NOTCH per notch), so a wheel swipe of five
 *     notches and one of one are different inputs. A field per action removes
 *     the need to know which actions are which here.
 *   - ZOOM PULSE TICKS IN FLIGHT, both directions. A notch becomes several
 *     ticks of zoom, decremented by the getter, so a retrace recorded in the
 *     middle of a pulse is not described by its levels and edges alone. Omit
 *     these and a replay that joins mid-pulse zooms for the wrong duration.
 *
 * FIELD WIDTH, and why nothing is clamped. The producer's range is NOT bounded
 * by construction: g_pressed accumulates every edge that arrives between two
 * game TICKS, and the zoom counters accumulate two ticks per notch, so a run
 * of polls with no tick between them - a long level load, a stall - can bank
 * arbitrarily many. A u8 field would therefore have to clamp, and a clamp is
 * silent data loss in a file whose only purpose is to be evidence. These are
 * u16, which is far outside anything a hand produces, AND a value that still
 * will not fit ABORTS THE RECORDING with an explicit message rather than being
 * truncated into something plausible. The fidelity claim is then exact for
 * every record the format contains, which is what makes
 * peek -> record -> restore -> peek a round-trip rather than an approximation.
 *
 * ONE RECORD PER RETRACE, written and read at the same two points in
 * sl_input_vi_advance that the pad stream and .move use, so record N of all
 * three describes one instant and the existing roundtrip reasoning carries
 * over unchanged. Publish runs immediately before record with no game tick
 * between them, which is what lets a replay's re-recording reproduce the
 * restored state exactly: a tick would have consumed the edges first.
 *
 * VERSIONED HEADER, 12 bytes: magic, record size, format version. The .move
 * header is magic and size only; a third word is cheap here and means a later
 * format can be refused by name rather than mis-read as this one.
 *
 * Record layout, 40 bytes, big-endian like every other stream here:
 *
 *     0  u8   flags    bit0 = the channels were active; bits 1-7 MUST be zero
 *     1  u8   zero, reserved
 *     2  u16  zoom in pulse ticks remaining
 *     4  u16  zoom out pulse ticks remaining
 *     6  u16  held     level mask, bit per action, enum sl_action order;
 *                      bits 14-15 MUST be zero (there are 14 actions)
 *     8  u16 x 14  pending edge count per action, enum order
 *    36  u32  zero, reserved
 *
 * EVERY MUST-BE-ZERO IS CHECKED ON REPLAY, not assumed. A file that sets an
 * unknown flag bit, a reserved byte or a held bit past the action count was
 * written by something other than this version, and replaying it as if the
 * unknown parts did not matter is how a format silently diverges. It is
 * refused by name instead.
 *
 * MISSING SIDECAR IS INERT. sl_act_data stays NULL, nothing below runs, and
 * the action store is never written by a replay - so every stream recorded
 * before this existed, and every emulator stream in tools/trace/inputs,
 * replays byte for byte as it did. Only an explicitly named SL_ACT that
 * cannot be opened or does not validate is fatal, because that one was asked
 * for.
 * ------------------------------------------------------------------------- */
#define SL_ACT_MAGIC    0x534C4143u     /* "SLAC" */
#define SL_ACT_RECSZ    40u
#define SL_ACT_VERSION  1u
#define SL_ACT_FIELDMAX 65535u          /* what a u16 record field holds */
/* MUST equal SL_ACTCH_COUNT in src/native/sl_action_channels.c: the record
 * carries one count field per action. The two are compared, along with the
 * record size, by tools/windows/verify-action-sidecar.py before it replays. */
#define SL_ACT_ACTIONS  14

extern void sl_action_channels_peek(int *active, unsigned *held,
                                    unsigned *pending, int *zoom_in_ticks,
                                    int *zoom_out_ticks);
extern void sl_action_channels_restore(int active, unsigned held_mask,
                                       const unsigned *pending,
                                       int zoom_in_ticks, int zoom_out_ticks);

static unsigned char *sl_act_data;      /* replay: the loaded sidecar */
static unsigned       sl_act_len, sl_act_pos;
static FILE          *sl_act_rec;
static int            sl_act_rec_tried, sl_act_rec_aborted;
static unsigned long  sl_act_frame_reads, sl_act_frame_misses;

static const char *sl_act_record_fault(const unsigned char *b);

/* Big-endian 16-bit write, the counterpart of sl_w32be above. The record's
 * count fields are u16 (see FIELD WIDTH in the block comment). */
static void sl_w16be(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char) ((v >> 8) & 0xffu);
    p[1] = (unsigned char) (v & 0xffu);
}

/* Whether a recorded action sidecar owns the channels this run. Same role as
 * sl_move_replay_active: the live poll must not publish over a replay, and
 * `live` is 0 during a replay, so without this the poll would clear the
 * restored record between retraces. */
int sl_act_replay_active(void)
{
    return sl_act_data != NULL;
}

static void sl_act_frame_report(void)
{
    fprintf(stderr, "ACT FRAME READS aligned=%lu no-next-record=%lu%s\n",
            sl_act_frame_reads, sl_act_frame_misses,
            sl_act_rec_aborted ? " recording-aborted" : "");
}

void sl_act_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    u32 magic, recsz, version;

    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_ACT open failed: %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 12) {
        fprintf(stderr, "sightline native: SL_ACT %s is %ld bytes - not an "
                        "action sidecar\n", path, n);
        exit(2);
    }
    sl_act_data = malloc((size_t) n);
    if (sl_act_data == NULL || fread(sl_act_data, 1, (size_t) n, f) != (size_t) n) {
        fprintf(stderr, "sightline native: SL_ACT %s short read\n", path);
        exit(2);
    }
    fclose(f);

    magic   = ((u32) sl_act_data[0] << 24) | ((u32) sl_act_data[1] << 16)
            | ((u32) sl_act_data[2] << 8)  | sl_act_data[3];
    recsz   = ((u32) sl_act_data[4] << 24) | ((u32) sl_act_data[5] << 16)
            | ((u32) sl_act_data[6] << 8)  | sl_act_data[7];
    version = ((u32) sl_act_data[8] << 24) | ((u32) sl_act_data[9] << 16)
            | ((u32) sl_act_data[10] << 8) | sl_act_data[11];
    if (magic != SL_ACT_MAGIC || recsz != SL_ACT_RECSZ
        || version != SL_ACT_VERSION) {
        fprintf(stderr, "sightline native: SL_ACT %s has magic %08x recsz %u "
                        "version %u - expected %08x / %u / %u\n", path,
                (unsigned) magic, (unsigned) recsz, (unsigned) version,
                (unsigned) SL_ACT_MAGIC, (unsigned) SL_ACT_RECSZ,
                (unsigned) SL_ACT_VERSION);
        exit(2);
    }
    /* A trailing partial record is refused rather than replayed: the tail is
     * the part worth replaying, and a crash mid-write must say so here. */
    if (((unsigned) n - 12u) % SL_ACT_RECSZ != 0u) {
        fprintf(stderr, "sightline native: SL_ACT %s has %u byte(s) of records,"
                        " not a whole multiple of %u\n", path,
                (unsigned) n - 12u, (unsigned) SL_ACT_RECSZ);
        exit(2);
    }
    /* EVERY record is validated here rather than as it is reached, so a file
     * written by another version is refused before the run starts instead of
     * part way through a replay that has already produced output. */
    {
        unsigned off;
        for (off = 12u; off + SL_ACT_RECSZ <= (unsigned) n; off += SL_ACT_RECSZ) {
            const char *fault = sl_act_record_fault(sl_act_data + off);
            if (fault != 0) {
                fprintf(stderr, "sightline native: SL_ACT %s record %u has %s"
                                " - refusing the sidecar\n", path,
                        (off - 12u) / SL_ACT_RECSZ, fault);
                exit(2);
            }
        }
    }

    sl_act_data += 12;
    sl_act_len   = (unsigned) n - 12u;
    sl_act_pos   = 0;
    atexit(sl_act_frame_report);
    fprintf(stderr, "sightline native: action sidecar %s (%lu retraces) - "
                    "held actions are replayed\n",
            path, (unsigned long) (sl_act_len / SL_ACT_RECSZ));
}

static unsigned sl_act_rd16(const unsigned char *p)
{
    return ((unsigned) p[0] << 8) | p[1];
}

/* Every must-be-zero field of one record, checked before any of it is used.
 * Returns a description of the first violation, or a null pointer when the
 * record is one this version wrote. */
static const char *sl_act_record_fault(const unsigned char *b)
{
    if ((b[0] & 0xfeu) != 0u)
        return "an unknown flag bit";
    if (b[1] != 0u)
        return "a nonzero reserved byte at offset 1";
    if ((sl_act_rd16(b + 6) & ~((1u << SL_ACT_ACTIONS) - 1u)) != 0u)
        return "a held bit past the action count";
    if (b[36] != 0u || b[37] != 0u || b[38] != 0u || b[39] != 0u)
        return "a nonzero reserved word at offset 36";
    return 0;
}

/* Restore the action state from one record. */
static void sl_act_apply(const unsigned char *b)
{
    unsigned pending[SL_ACT_ACTIONS];
    int i;

    for (i = 0; i < SL_ACT_ACTIONS; i++)
        pending[i] = sl_act_rd16(b + 8 + i * 2);
    sl_action_channels_restore(b[0] & 1, sl_act_rd16(b + 6), pending,
                               (int) sl_act_rd16(b + 2),
                               (int) sl_act_rd16(b + 4));
}

/* Past the end of the sidecar the channels go NEUTRAL rather than holding the
 * last record: a replay whose sidecar is shorter than its input stream must
 * not leave Sprint held for the rest of the run. Same rule as .move and as the
 * input stream's own neutral-after-end. */
static void sl_act_neutral(void)
{
    sl_action_channels_restore(0, 0u, NULL, 0, 0);
}

static void sl_act_publish_vi(void)
{
    if (sl_act_data == NULL)
        return;
    if (sl_act_pos + SL_ACT_RECSZ > sl_act_len) {
        sl_act_neutral();
        return;
    }
    sl_act_apply(sl_act_data + sl_act_pos);
    sl_act_pos += SL_ACT_RECSZ;
}

/* The record the game reads this frame: the one after the pad's poll head,
 * published without consuming it. The reasoning is sl_move_publish_frame_read's
 * in full - one publication per frame, read by the next frame's game work -
 * and the action channels ride the same loop, so the same cursor rule applies.
 */
static void sl_act_publish_frame_read(void)
{
    if (sl_act_data == NULL)
        return;
    if (sl_act_pos + SL_ACT_RECSZ > sl_act_len) {
        sl_act_neutral();
        sl_act_frame_misses++;
        return;
    }
    sl_act_apply(sl_act_data + sl_act_pos);
    sl_act_frame_reads++;
}

/* Write the record for THIS retrace, beside the pad's and .move's. On a replay
 * this records what the sidecar just published, so re-recording a replay
 * round-trips - the property the pad and .move recorders already have. */
static void sl_act_record_vi(void)
{
    unsigned char w[SL_ACT_RECSZ];
    unsigned pending[SL_ACT_ACTIONS], held = 0u;
    int active = 0, zin = 0, zout = 0, i;

    if (!sl_act_rec_tried) {
        const char *path = getenv("SL_ACT_RECORD");
        sl_act_rec_tried = 1;
        if (path != NULL) {
            sl_act_rec = fopen(path, "wb");
            if (sl_act_rec == NULL) {
                fprintf(stderr, "sightline native: SL_ACT_RECORD open "
                                "failed: %s\n", path);
            } else {
                unsigned char head[12];
                sl_w32be(head, SL_ACT_MAGIC);
                sl_w32be(head + 4, SL_ACT_RECSZ);
                sl_w32be(head + 8, SL_ACT_VERSION);
                fwrite(head, 1, 12, sl_act_rec);
                fprintf(stderr, "sightline native: recording held actions "
                                "-> %s\n", path);
            }
        }
    }
    if (sl_act_rec == NULL)
        return;

    for (i = 0; i < SL_ACT_ACTIONS; i++)
        pending[i] = 0u;
    sl_action_channels_peek(&active, &held, pending, &zin, &zout);

    /* NOT CLAMPED. A value this format cannot hold ends the recording with an
     * explicit message, so what remains on disk is exactly what was published
     * and the loss is announced rather than hidden inside a plausible number.
     * The file stops at a record boundary, which replays as neutral after its
     * end - the same rule a short sidecar already follows. */
    if (zin < 0) zin = 0;
    if (zout < 0) zout = 0;
    {
        unsigned over = 0u;
        const char *which = 0;
        if ((unsigned) zin > SL_ACT_FIELDMAX)  { over = (unsigned) zin;  which = "zoom in ticks"; }
        if ((unsigned) zout > SL_ACT_FIELDMAX) { over = (unsigned) zout; which = "zoom out ticks"; }
        for (i = 0; i < SL_ACT_ACTIONS; i++)
            if (pending[i] > SL_ACT_FIELDMAX) { over = pending[i]; which = "a pending edge count"; }
        if (which != 0) {
            fprintf(stderr, "sightline native: SL_ACT_RECORD stopping - %s is "
                            "%u, past the %u this format holds; the sidecar "
                            "ends at the last faithful record\n",
                    which, over, (unsigned) SL_ACT_FIELDMAX);
            fclose(sl_act_rec);
            sl_act_rec = NULL;
            sl_act_rec_aborted = 1;
            return;
        }
    }

    memset(w, 0, sizeof w);
    w[0] = (unsigned char) (active ? 1 : 0);
    sl_w16be(w + 2, (unsigned) zin);
    sl_w16be(w + 4, (unsigned) zout);
    sl_w16be(w + 6, held);
    for (i = 0; i < SL_ACT_ACTIONS; i++)
        sl_w16be(w + 8 + i * 2, pending[i]);
    fwrite(w, 1, SL_ACT_RECSZ, sl_act_rec);
    /* flushed every retrace: a crash or a hang must keep the tail. */
    fflush(sl_act_rec);
}

/* Absolute menu pointer state, one record per input retrace. The pad stream
 * and .move sidecar do not contain where the mouse cursor was placed. A replay
 * can otherwise confirm a different menu item despite identical button bits.
 * Missing .pointer files are inert so existing fixtures keep their meaning.
 * Layout: flags(valid,owner), three reserved bytes, then big-endian signed
 * x/y/window width/window height and unsigned motion serial (24 bytes total). */
#define SL_POINTER_MAGIC 0x534C5054u /* "SLPT" */
#define SL_POINTER_RECSZ 24u
static unsigned char *sl_pointer_data;
static unsigned sl_pointer_len, sl_pointer_pos;
static unsigned char sl_pointer_current[SL_POINTER_RECSZ];
static FILE *sl_pointer_rec;
static int sl_pointer_rec_tried;
extern int sl_input_pointer_get(int *x, int *y, int *win_w, int *win_h,
                                unsigned *motion_serial);
extern int sl_input_pointer_owns(void);

static u32 sl_pointer_read32(const unsigned char *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | p[3];
}

int sl_pointer_replay_active(void)
{
    return sl_pointer_data != NULL;
}

int sl_pointer_replay_get(int *x, int *y, int *win_w, int *win_h,
                          unsigned *motion_serial, int *owner)
{
    const unsigned char *b = sl_pointer_current;
    if (!(b[0] & 1))
        return 0;
    if (x) *x = (s32)sl_pointer_read32(b + 4);
    if (y) *y = (s32)sl_pointer_read32(b + 8);
    if (win_w) *win_w = (s32)sl_pointer_read32(b + 12);
    if (win_h) *win_h = (s32)sl_pointer_read32(b + 16);
    if (motion_serial) *motion_serial = sl_pointer_read32(b + 20);
    if (owner) *owner = (b[0] & 2) != 0;
    return 1;
}

static void sl_pointer_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    u32 magic, recsz;
    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_POINTER open failed: %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 8 || ((unsigned long)n - 8u) % SL_POINTER_RECSZ != 0) {
        fprintf(stderr, "sightline native: invalid pointer sidecar length: %s\n", path);
        exit(2);
    }
    sl_pointer_data = malloc((size_t)n);
    if (sl_pointer_data == NULL ||
        fread(sl_pointer_data, 1, (size_t)n, f) != (size_t)n) {
        fprintf(stderr, "sightline native: pointer sidecar short read: %s\n", path);
        exit(2);
    }
    fclose(f);
    magic = sl_pointer_read32(sl_pointer_data);
    recsz = sl_pointer_read32(sl_pointer_data + 4);
    if (magic != SL_POINTER_MAGIC || recsz != SL_POINTER_RECSZ ||
        sl_input_data == NULL || ((unsigned long)n - 8u) / SL_POINTER_RECSZ !=
                                  sl_input_len / 4u) {
        fprintf(stderr, "sightline native: pointer sidecar header or record count mismatch: %s\n", path);
        exit(2);
    }
    sl_pointer_data += 8;
    sl_pointer_len = (unsigned)n - 8u;
    sl_pointer_pos = 0;
    fprintf(stderr, "sightline native: pointer sidecar %s (%u retraces)\n",
            path, sl_pointer_len / SL_POINTER_RECSZ);
}

static void sl_pointer_publish_vi(void)
{
    unsigned sample_pos;
    if (sl_pointer_data == NULL)
        return;
    sample_pos = sl_pointer_pos;
    /* SDL updates the live pointer before the next controller poll, while the
     * front menu hit-tests before it repositions the cursor. The pointer
     * sampled with pad record N therefore has to be visible during the
     * preceding VI in replay. Without this one-record phase correction, a
     * click can hit the previous cursor position and enter a different menu.
     * The last record is held when there is no next sample. */
    if (sample_pos + 2u * SL_POINTER_RECSZ <= sl_pointer_len)
        sample_pos += SL_POINTER_RECSZ;
    if (sample_pos + SL_POINTER_RECSZ > sl_pointer_len) {
        memset(sl_pointer_current, 0, sizeof sl_pointer_current);
        return;
    }
    memcpy(sl_pointer_current, sl_pointer_data + sample_pos,
           SL_POINTER_RECSZ);
    sl_pointer_pos += SL_POINTER_RECSZ;
}

static void sl_pointer_record_vi(void)
{
    unsigned char w[SL_POINTER_RECSZ] = {0};
    int x = 0, y = 0, width = 0, height = 0;
    unsigned motion = 0;
    if (!sl_pointer_rec_tried) {
        const char *path = getenv("SL_POINTER_RECORD");
        sl_pointer_rec_tried = 1;
        if (path != NULL) {
            unsigned char head[8];
            sl_pointer_rec = fopen(path, "wb");
            if (sl_pointer_rec == NULL) {
                fprintf(stderr, "sightline native: SL_POINTER_RECORD open failed: %s\n", path);
            } else {
                sl_w32be(head, SL_POINTER_MAGIC);
                sl_w32be(head + 4, SL_POINTER_RECSZ);
                fwrite(head, 1, sizeof head, sl_pointer_rec);
            }
        }
    }
    if (sl_pointer_rec == NULL)
        return;
    if (sl_pointer_data != NULL && sl_pointer_pos >= SL_POINTER_RECSZ) {
        /* Re-recording a replay copies the original VI record, rather than
         * the phase-advanced value currently presented to the game. */
        memcpy(w, sl_pointer_data + sl_pointer_pos - SL_POINTER_RECSZ,
               sizeof w);
    } else if (sl_input_pointer_get(&x, &y, &width, &height, &motion)) {
        w[0] = 1 | (sl_input_pointer_owns() ? 2 : 0);
        sl_w32be(w + 4, (u32)x);
        sl_w32be(w + 8, (u32)y);
        sl_w32be(w + 12, (u32)width);
        sl_w32be(w + 16, (u32)height);
        sl_w32be(w + 20, motion);
    }
    fwrite(w, 1, sizeof w, sl_pointer_rec);
    fflush(sl_pointer_rec);
}

/*
 * ---- THE WHEEL-ACTION SIDECAR (SL_WHEEL_LOG / SL_WHEEL_LOG_RECORD) --------
 *
 * WHY THE OTHER SIDECARS CANNOT CARRY THIS. .input, .move and .pointer record
 * what the DEVICES did; .vis and .ticks record how the clock ran. The weapon
 * wheel's equip is none of those: the ring is decided on the SDL thread from a
 * pointer position and posted to the game thread as a request
 * (sl_weapon_wheel_request / _request_toggle), and the game thread refuses it
 * unless the index still reports the item it was pointed at. So the committed
 * result is a function of the inventory at that instant and not of any byte in
 * the existing streams - a recording made with the wheel replays with the
 * inventory and the hands it would have had WITHOUT the wheel, which is a
 * witness that reproduces something the session never did.
 *
 * WHAT IS RECORDED IS THE RESULT, NOT THE GESTURE. One record per equip the
 * game thread actually COMMITTED, written from wheel_equip
 * (src/native/sl_weapon_wheel.c) past its own guard: the inventory index it
 * wrote, the right hand's item and the left hand's. No pointer position, no
 * slot, no cursor - those are UI state, they are re-derived from a snapshot
 * that a replay does not build, and none of them is what the simulation saw.
 * The hold gesture's own slow motion is a stretch of the VI period and moves
 * no tick count and no VI index, which are what the streams beside this one
 * carry, so this sidecar records nothing for it.
 *
 * ITS AUDIO IS A SEPARATE STREAM'S BUSINESS, and no longer unrecorded. The
 * stretched period would starve the device, so the hold issues extra
 * audio-only services on the wall clock, and because an audio frame advances
 * sound state the game reads back, every one of them is written to its own
 * sidecar and re-checked on replay - see sl_wf_live_fill and the SLWF format
 * beside it. A .vis-driven replay also produces audio frames of its own now,
 * one per recorded retrace (sl_replay_audio_services), where it previously
 * produced none at all. Neither is this sidecar's to carry.
 *
 * THE UNIT IS THE PER-FRAME BLOCK, counted by sl_pump_frame below, which is
 * the unit this action already has: the producer runs once per block from
 * sl_pump, a few lines after sl_vis_record_frame, so a record's frame number
 * and the .vis record index for that boundary are the same quantity. NOT
 * sl_frame - see sl_pump_frame for the measurement that rules it out. Replay
 * applies each record in the frame it was recorded in, through the same
 * wheel_equip, so the hand, the ammo and the confirm sound are the ones the
 * session had.
 *
 * THE SETTING DOES NOT GATE THE REPLAY. A recorded action is applied whatever
 * the WEAPON WHEEL setting reads at replay time, because the setting is the
 * player's current preference and the recording is a past fact. Replaying a
 * wheel session with the setting off therefore reproduces it exactly, and the
 * live ring still never opens during a replay.
 *
 * SPARSE, because the actions are: a few per session against tens of thousands
 * of frames. Records are in non-decreasing frame order - one block can commit
 * both a ring equip and a historical holster action, so a frame can repeat,
 * but it can never go
 * backwards - which is what lets the reader hold one head record and compare it
 * with the current frame instead of indexing.
 *
 * Header, 12 bytes, big-endian like every other stream here:
 *
 *     0  u32  magic    "SLWH"
 *     4  u32  version  1 - refused if unknown, never guessed at
 *     8  u32  recsz    12
 *
 * Record, 12 bytes:
 *
 *     0  u32  frame    the frame index the equip committed at
 *     4  u8   kind     1 ring equip, 2 quick holster, 3 quick redraw
 *     5  u8   zero, reserved
 *     6  s16  index    the inventory index bondinvSetCurEquippedItem was given
 *     8  s16  item     the right hand's item id
 *    10  s16  left     the left hand's item id, 0 for an empty left hand
 *
 * A MISSING SIDECAR IS SILENT AND INERT, the rule .move and .pointer already
 * follow: sl_wheel_log_data stays NULL, sl_wheel_log_take answers 0 and every
 * stream recorded before this existed - including all 119 emulator streams in
 * tools/trace/inputs - replays byte-identically. It is deliberately NOT part
 * of the exact-run completeness check in sl_shim_configure, because a stream
 * with no wheel actions legitimately has no sidecar and must keep passing.
 */
/* THE FRAME BOUNDARY'S OWN COUNTER, and why sl_frame is not it. sl_frame is
 * bumped from TWO places - the pump's per-frame block and sl_frame_advance,
 * the game's tick boundary (see the comment there) - so it advances about
 * twice per presented frame and its value says nothing about how many times
 * the per-frame block has run. Measured on the first recorded wheel session
 * (2026-12-01): 9000 sl_frame against 4500 .vis records in the same run.
 *
 * The per-frame block is where the wheel's producer runs, and .vis and .ticks
 * are indexed by exactly that boundary - which is what a strict replay
 * reproduces frame for frame, and what the tick sidecar's own exhaustion check
 * would complain about if it did not. Counted in sl_vis_record_frame, which
 * runs once per block whether or not a .vis is being written, and ahead of the
 * producer in the same block, so the number a record is stamped with and the
 * number the replay compares against are the same quantity. */
static u32 sl_pump_frame;

#define SL_WHEEL_LOG_MAGIC   0x534C5748u   /* "SLWH" */
#define SL_WHEEL_LOG_VERSION 1u
#define SL_WHEEL_LOG_RECSZ   12u
#define SL_WHEEL_LOG_HEADSZ  12u

/* The action kinds this version of the format defines: SL_WHEEL_ACT_RING
 * through SL_WHEEL_ACT_CLASS in src/native/sl_weapon_wheel.h, whose values
 * are appended to and never renumbered. The reader refuses anything else
 * because it cannot interpret it - and so does the id check below, which
 * switches on the same kind, so neither test is the only one. */
#define SL_WHEEL_LOG_KIND_MIN 1
#define SL_WHEEL_LOG_KIND_MAX 4

static unsigned char *sl_wheel_log_data;   /* replay: the loaded records */
static unsigned       sl_wheel_log_len, sl_wheel_log_pos;
static FILE          *sl_wheel_log_rec;
static int            sl_wheel_log_rec_tried;
/* The record sl_wheel_log_take last handed out, for the refusal lines: the
 * consumer validates against the live inventory and names the record it is
 * refusing, which only this side can number. */
static unsigned       sl_wheel_log_cur;     /* its index, 0-based */
static u32            sl_wheel_log_cur_at;  /* its frame */
static int            sl_wheel_log_cur_kind;

static u32 sl_wheel_log_read32(const unsigned char *p)
{
    return ((u32) p[0] << 24) | ((u32) p[1] << 16) | ((u32) p[2] << 8) | p[3];
}

static int sl_wheel_log_read16(const unsigned char *p)
{
    return (int) (short) (unsigned short) (((unsigned) p[0] << 8) | p[1]);
}

int sl_wheel_log_replay_active(void);
int sl_wheel_log_replay_active(void)
{
    return sl_wheel_log_data != NULL;
}

/* One refusal line, so every one of them names the same three things: which
 * record, the frame it claims, and why. Fatal, through the same stderr line
 * plus exit(2) the exact-run sidecar checks use: a sidecar that cannot be
 * replayed faithfully must stop the run, because the alternative is a witness
 * that quietly reproduces something the session never did. */
static void sl_wheel_log_bad(const char *path, unsigned rec, u32 at,
                             const char *why)
{
    fprintf(stderr, "sightline native: SL_WHEEL_LOG %s record %u (frame %u) "
                    "refused: %s\n", path, rec, (unsigned) at, why);
    exit(2);
}

/* WHICH ITEM IDS A RECORD OF EACH KIND MAY CARRY, answered by the module that
 * owns the ids (src/native/sl_weapon_wheel.c): this file is built against host
 * headers only - the SDK include tree shadows them - and cannot see
 * bondconstants.h, and a second copy of the id bounds here would be a copy to
 * get wrong. Pure arithmetic over two ints, so it is safe to ask before the
 * game has booted. NULL means the pair is in range. */
extern const char *sl_wheel_record_id_fault(int kind, int item, int left);

static void sl_wheel_log_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    unsigned char *raw;
    long n;
    u32 magic, version, recsz;
    unsigned i;

    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_WHEEL_LOG open failed: %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < (long) SL_WHEEL_LOG_HEADSZ) {
        fprintf(stderr, "sightline native: SL_WHEEL_LOG %s is %ld bytes - not a "
                        "wheel-action sidecar\n", path, n);
        fclose(f);
        exit(2);
    }
    raw = malloc((size_t) n);
    if (raw == NULL || fread(raw, 1, (size_t) n, f) != (size_t) n) {
        fprintf(stderr, "sightline native: SL_WHEEL_LOG %s short read\n", path);
        fclose(f);
        exit(2);
    }
    fclose(f);

    /* Validated rather than assumed, the standing rule for every stream in
     * this file: a sidecar truncated by a crash mid-write, or written by a
     * build with a different record shape, says so here instead of replaying
     * as a sequence of plausible-looking equips. */
    magic   = sl_wheel_log_read32(raw);
    version = sl_wheel_log_read32(raw + 4);
    recsz   = sl_wheel_log_read32(raw + 8);
    if (magic != SL_WHEEL_LOG_MAGIC || version != SL_WHEEL_LOG_VERSION
        || recsz != SL_WHEEL_LOG_RECSZ
        || ((unsigned long) n - SL_WHEEL_LOG_HEADSZ) % SL_WHEEL_LOG_RECSZ != 0) {
        fprintf(stderr, "sightline native: SL_WHEEL_LOG %s has magic %08x "
                        "version %u recsz %u length %ld - expected %08x / %u / %u\n",
                path, (unsigned) magic, (unsigned) version, (unsigned) recsz, n,
                (unsigned) SL_WHEEL_LOG_MAGIC, (unsigned) SL_WHEEL_LOG_VERSION,
                (unsigned) SL_WHEEL_LOG_RECSZ);
        exit(2);
    }

    /* EVERY FIELD OF EVERY RECORD, BEFORE THE FIRST ONE IS APPLIED. The
     * consumer re-checks each record against the live inventory in its own
     * frame (wheel_replay_apply), which is the only side that can; what is
     * checkable from the bytes alone is checked here, because a file that
     * cannot be replayed should be refused before a frame has run rather than
     * a thousand frames in. A field that reaches the equip unchecked reaches
     * bondinvSetCurEquippedItem, which stores whatever index it is given.
     *
     * FRAMES ARE NON-DECREASING, NOT STRICTLY INCREASING, and that is a
     * property of the producer rather than a tolerance: one per-frame block
     * drains both a ring request and a historical holster action
     * (sl_weapon_wheel_poll), so
     * two equips can legitimately commit in the same frame, and the consumer
     * loops for exactly that reason. What is NOT legitimate is an inversion:
     * the reader holds one head record and compares its frame with the current
     * one, so everything after the first inversion would be unreachable. */
    {
        unsigned char *rec = raw + SL_WHEEL_LOG_HEADSZ;
        unsigned count = ((unsigned) n - SL_WHEEL_LOG_HEADSZ) / SL_WHEEL_LOG_RECSZ;
        u32 prev = 0;
        for (i = 0; i < count; i++) {
            const unsigned char *b = rec + (size_t) i * SL_WHEEL_LOG_RECSZ;
            u32 at = sl_wheel_log_read32(b);
            int kind = b[4];
            int index = sl_wheel_log_read16(b + 6);
            int item  = sl_wheel_log_read16(b + 8);
            int left  = sl_wheel_log_read16(b + 10);
            const char *fault;

            if (kind < SL_WHEEL_LOG_KIND_MIN || kind > SL_WHEEL_LOG_KIND_MAX)
                sl_wheel_log_bad(path, i, at, "unknown action kind");
            if (b[5] != 0)
                sl_wheel_log_bad(path, i, at, "the reserved byte is not zero");
            if (index < 0)
                sl_wheel_log_bad(path, i, at, "negative inventory index");
            if ((fault = sl_wheel_record_id_fault(kind, item, left)) != NULL)
                sl_wheel_log_bad(path, i, at, fault);
            if (i > 0 && at < prev)
                sl_wheel_log_bad(path, i, at, "frame is behind the record before it");
            prev = at;
        }
    }

    sl_wheel_log_data = raw + SL_WHEEL_LOG_HEADSZ;
    sl_wheel_log_len  = (unsigned) n - SL_WHEEL_LOG_HEADSZ;
    sl_wheel_log_pos  = 0;

    fprintf(stderr, "sightline native: wheel-action sidecar %s (%u action(s)) - "
                    "the recorded equips are replayed whatever the WEAPON WHEEL "
                    "setting reads\n",
            path, sl_wheel_log_len / SL_WHEEL_LOG_RECSZ);
}

/*
 * Hand back the next recorded action due at the CURRENT frame, or 0.
 *
 * Called in a loop, so a frame that committed two equips replays both in the
 * order they were committed.
 *
 * A RECORD THE REPLAY RAN PAST IS FATAL. There is no late application and no
 * skipping: applying it in the wrong frame would produce a divergence that
 * looks like a simulation bug, and skipping it would reproduce a run the
 * session never had while reporting success. Either way the frame the record
 * belongs to was reached without it, so the replay is not this recording's and
 * the run says so and stops.
 */
int sl_wheel_log_take(int *kind, int *index, int *item, int *left);
int sl_wheel_log_take(int *kind, int *index, int *item, int *left)
{
    if (sl_wheel_log_data != NULL
        && sl_wheel_log_pos + SL_WHEEL_LOG_RECSZ <= sl_wheel_log_len) {
        const unsigned char *b = sl_wheel_log_data + sl_wheel_log_pos;
        u32 at = sl_wheel_log_read32(b);
        if (at > (u32) sl_pump_frame)
            return 0;
        sl_wheel_log_cur      = sl_wheel_log_pos / SL_WHEEL_LOG_RECSZ;
        sl_wheel_log_cur_at   = at;
        sl_wheel_log_cur_kind = b[4];
        sl_wheel_log_pos += SL_WHEEL_LOG_RECSZ;
        if (at < (u32) sl_pump_frame) {
            fprintf(stderr, "sightline native: wheel record %u (frame %u, kind "
                            "%d) refused: its frame was passed - the replay is "
                            "at frame %u and the action was never applied\n",
                    sl_wheel_log_cur, (unsigned) at, sl_wheel_log_cur_kind,
                    (unsigned) sl_pump_frame);
            exit(2);
        }
        if (kind)  *kind  = b[4];
        if (index) *index = sl_wheel_log_read16(b + 6);
        if (item)  *item  = sl_wheel_log_read16(b + 8);
        if (left)  *left  = sl_wheel_log_read16(b + 10);
        return 1;
    }
    return 0;
}

/*
 * The consumer refusing the record it was just handed, because only it can
 * check a record against the inventory of the frame it belongs to. Same line
 * and same exit as every other refusal; the record is named from this side,
 * which is the only one that knows its number.
 */
void sl_wheel_log_reject(const char *why);
void sl_wheel_log_reject(const char *why)
{
    fprintf(stderr, "sightline native: wheel record %u (frame %u, kind %d) "
                    "refused: %s\n",
            sl_wheel_log_cur, (unsigned) sl_wheel_log_cur_at,
            sl_wheel_log_cur_kind, why != NULL ? why : "no reason given");
    exit(2);
}

/*
 * THE REPLAY IS OVER: every record must have been applied. Called from both of
 * the pump's exits, the frame limit and the window closing, so a record whose
 * frame the run never reaches is reported rather than left as a file the replay
 * silently ignored the tail of. A run that ends early is also one that did not
 * reproduce its recording, which is why the window-closing path checks too.
 *
 * Inert without a sidecar, like every other function in this block.
 */
void sl_wheel_log_finish(void);
void sl_wheel_log_finish(void)
{
    if (sl_wheel_log_data == NULL
        || sl_wheel_log_pos + SL_WHEEL_LOG_RECSZ > sl_wheel_log_len)
        return;
    fprintf(stderr, "sightline native: wheel record %u (frame %u) refused: the "
                    "replay ended at frame %u with %u record(s) never reached\n",
            sl_wheel_log_pos / SL_WHEEL_LOG_RECSZ,
            (unsigned) sl_wheel_log_read32(sl_wheel_log_data + sl_wheel_log_pos),
            (unsigned) sl_pump_frame,
            (sl_wheel_log_len - sl_wheel_log_pos) / SL_WHEEL_LOG_RECSZ);
    exit(2);
}

/*
 * Write one committed action. Called from the game thread's equip, so the
 * frame stamped here is the frame the equip took effect in.
 *
 * On a REPLAY this records what the sidecar just applied, which is the
 * round-trip property the pad and movement recorders have: re-recording a
 * replay reproduces the file it was handed.
 */
void sl_wheel_log_record(int kind, int index, int item, int left);
void sl_wheel_log_record(int kind, int index, int item, int left)
{
    unsigned char w[SL_WHEEL_LOG_RECSZ];

    if (!sl_wheel_log_rec_tried) {
        const char *path = getenv("SL_WHEEL_LOG_RECORD");
        sl_wheel_log_rec_tried = 1;
        if (path != NULL) {
            sl_wheel_log_rec = fopen(path, "wb");
            if (sl_wheel_log_rec == NULL) {
                fprintf(stderr, "sightline native: SL_WHEEL_LOG_RECORD open "
                                "failed: %s\n", path);
            } else {
                unsigned char head[SL_WHEEL_LOG_HEADSZ];
                sl_w32be(head, SL_WHEEL_LOG_MAGIC);
                sl_w32be(head + 4, SL_WHEEL_LOG_VERSION);
                sl_w32be(head + 8, SL_WHEEL_LOG_RECSZ);
                fwrite(head, 1, sizeof head, sl_wheel_log_rec);
                fflush(sl_wheel_log_rec);
                fprintf(stderr, "sightline native: recording wheel actions -> "
                                "%s\n", path);
            }
        }
    }
    if (sl_wheel_log_rec == NULL)
        return;

    memset(w, 0, sizeof w);
    sl_w32be(w, (u32) sl_pump_frame);
    w[4] = (unsigned char) kind;
    w[6] = (unsigned char) ((index >> 8) & 0xFF); w[7] = (unsigned char) (index & 0xFF);
    w[8] = (unsigned char) ((item  >> 8) & 0xFF); w[9] = (unsigned char) (item  & 0xFF);
    w[10] = (unsigned char) ((left >> 8) & 0xFF); w[11] = (unsigned char) (left & 0xFF);
    fwrite(w, 1, sizeof w, sl_wheel_log_rec);
    /* flushed per action, for the same reason the pad stream is: a crash must
     * keep what has already happened. */
    fflush(sl_wheel_log_rec);
}

/* THE VI STREAM'S HEADER WORD, which is this stream's only metadata and its
 * version marker. A stamped stream is one whose phase was corrected when it was
 * recorded; an ABSENT stamp is a legacy or emulator-produced stream, handled
 * exactly as before.
 *
 *   "SVI1"   phase-corrected native recording.
 *   "SVI2"   phase-corrected native recording whose recorder was also writing
 *            a wheel audio fill sidecar, so a replay that has no sidecar is
 *            missing part of the session and refuses (exit 2).
 *
 * WHY THE DECLARATION GOES HERE rather than in a file of its own. A replay of a
 * native recording already requires this stream - without it the retrace
 * cadence is whatever the replay happens to run at - so nothing new has to
 * arrive for the declaration to be read, and nothing new can go missing
 * independently of it. A separate sentinel beside the stream would fail exactly
 * the way the sidecar it vouches for fails: one more write on the same disk at
 * the same moment, and its absence would be as unreadable as the absence it was
 * meant to explain. One word in a stream that must already be there has neither
 * problem, and it costs one comparison at load.
 *
 * WHAT IF THIS WORD ITSELF CANNOT BE WRITTEN. Capture of this stream stops and
 * the fill sidecar is marked FAILED (sl_wf_record_frame), so a replay refuses
 * through a stream it validates strictly rather than through a message on
 * stderr. Beyond that, a run-directory recording writes a .ticks beside the
 * stream unconditionally (sl_main.c), which puts the replay in strict mode:
 * that check requires a loaded .vis whose frame count matches the tick count,
 * so a .vis stopped at its header fails it whichever form it took - absent
 * (no data loaded), zero-length (0 frames against a nonzero tick count), or a
 * partial word (length not a multiple of four). MEASURED, with the stamp write
 * forced to fail and the fill sidecar then taken away so it could not be the
 * thing refusing: the .vis came out zero-length and the replay exited 2 on
 * "exact run sidecars are incomplete or mismatched (ticks=300 vis=0
 * inputs=300 moves=300)". The two guards are therefore independent. The live
 * session is never ended over any of this; what is lost is the ability to
 * replay it.
 *
 * COMPATIBILITY BOUNDARY, stated because it is not symmetric. This reader
 * accepts both stamps, so every stream recorded before it keeps its exact
 * behaviour. A build older than SVI2 does NOT know that value and would read
 * the word as a frame target, so a stream recorded by this build is to be
 * replayed by a build that knows it. */
#define SL_VIS_MAGIC    0x53564931u   /* "SVI1" */
#define SL_VIS_MAGIC_V2 0x53564932u   /* "SVI2" */
static int sl_vis_stamped;
static FILE *sl_vis_rec;
static int   sl_vis_rec_tried;
static char  sl_vis_rec_path[512];
/* THE SPAN THIS FRAME WAS RECORDED WITH, kept because a replay checks a fill
 * record's placement against it and the recorder is the only side that knows
 * it while the frame is still current. The previous target is kept beside it
 * because the span IS the delta between consecutive targets - the same
 * arithmetic the replay performs in sl_ticks_next. With no .vis being written
 * there is no recorded span, and the frame's own retrace count is the nearest
 * true statement about it. */
static u32   sl_vis_rec_prev, sl_vis_rec_span;

void sl_vis_record_frame(void)
{
    unsigned char w[4];

    /* The per-frame block's own count, for anything indexed by this boundary
     * rather than by sl_frame - see sl_pump_frame's declaration. Ahead of
     * everything below, so a producer later in the same block sees the number
     * of THIS frame. */
    sl_pump_frame++;

    {   /* the frame boundary is the natural place to notice a state change,
         * and it runs whether or not this run is writing a .vis */
        extern void sl_watch_frame(unsigned);
        sl_watch_frame((unsigned) sl_vi_advances);
    }

    if (!sl_vis_rec_tried) {
        const char *path = getenv("SL_VIS_RECORD");
        sl_vis_rec_tried = 1;
        if (path != NULL) {
            sl_vis_rec = fopen(path, "wb");
            if (sl_vis_rec == NULL)
                fprintf(stderr, "sightline native: SL_VIS_RECORD open failed: "
                                "%s\n", path);
            else {
                /* Copied rather than kept: the stamp failure below names the
                 * file, and a getenv result is not guaranteed to outlive the
                 * next putenv. */
                snprintf(sl_vis_rec_path, sizeof sl_vis_rec_path, "%s", path);
                fprintf(stderr, "sightline native: recording vi/frame -> %s\n",
                        path);
            }
        }
    }
    if (sl_vis_rec == NULL) {
        sl_vis_rec_span = sl_frame_retraces;
        return;
    }

    /* STAMP AND PHASE. The count is written AFTER the pump's two advances for
     * this frame, while sl_ticks_next consumes the target BEFORE the game's
     * sample consume - one frame of phase error. Replaying an unstamped native
     * capture therefore needed SL_VIS_LAG=2, and at the default it diverged:
     * a ONE-UNIT bounding-box difference at frame 781 amplified into a
     * different room by frame 1801, which read as "replay is broken" for most
     * of a day.
     *
     * Correcting it in the RECORDER rather than the replayer means nobody has
     * to know a magic setting. The magic first word marks a stream as already
     * corrected; a file without it is left to behave exactly as before, which
     * is what keeps the 119 emulator traces from nativediff.py valid - those
     * are produced at a different phase and are correct at lag 0 already. */
    if (!sl_vis_stamped) {
        char wfbuf[512];
        /* WHICH STAMP, decided from whether this run is also writing a fill
         * sidecar. Asking the recorder's own path function rather than guessing
         * means the header cannot declare a sidecar a run was never going to
         * write: a capture that records a .vis and no stream (no
         * SL_INPUT_RECORD, no SL_WFILL_RECORD) stays SVI1 and keeps the legacy
         * reading, which is the truth about it. */
        int declares_fill = sl_wf_record_path(wfbuf, sizeof wfbuf) != NULL;
        sl_vis_stamped = 1;
        sl_w32be(w, declares_fill ? SL_VIS_MAGIC_V2 : SL_VIS_MAGIC);
        /* THE ONE WRITE IN THIS FILE WHOSE RESULT CHANGES WHAT THE FILE MEANS,
         * so its result is read. Everything after it is a frame target; this
         * word is what tells a replay which rules the stream is under, and a
         * stream that lost it reads as an unstamped emulator trace - the one
         * reading under which neither the phase correction nor the sidecar
         * requirement applies. If it does not land, THIS CAPTURE STOPS: the
         * file is closed, nothing further is written to it, it is said once on
         * stderr, and the session plays on. Losing the witness is not a reason
         * to end the thing being witnessed. */
        if (sl_wf_fault("vis")
            || fwrite(w, 1, 4, sl_vis_rec) != 4 || fflush(sl_vis_rec) != 0) {
            sl_vis_stamp_failed = 1;
            fprintf(stderr, "*** sightline native: the VI target stream's "
                            "header word could not be written (%s). VI capture "
                            "has STOPPED and this run cannot be replayed "
                            "exactly; its fill sidecar is marked FAILED so a "
                            "replay refuses it rather than reading it as an "
                            "older recording. Play continues.\n",
                    sl_vis_rec_path);
            fclose(sl_vis_rec);
            sl_vis_rec = NULL;
            return;
        }
    }
    {
        u32 target = sl_vi_advances > 2 ? sl_vi_advances - 2 : 0;
        sl_w32be(w, target);
        fwrite(w, 1, 4, sl_vis_rec);
        fflush(sl_vis_rec);
        sl_vis_rec_span = target > sl_vis_rec_prev ? target - sl_vis_rec_prev : 0;
        sl_vis_rec_prev = target;
    }
}

void sl_input_vi_advance(void)
{
#ifdef SL_ALHEAP_TRACE
    sl_viadv_n++;
#endif
    if (sl_input_data != NULL) {
        if (sl_input_pos + 4 <= sl_input_len)
            sl_input_pos += 4;
    } else if (sl_gfx_active()) {
        /* latch the live pad once for this retrace */
        sl_input_live_get(&sl_live_btn, &sl_live_x, &sl_live_y);
        /* and the second, on the SAME retrace: the two pads must describe one
         * instant, or a diagonal input would arrive split across two frames. */
        sl_input_live_get2(&sl_live_btn2, &sl_live_x2, &sl_live_y2);
        sl_live_latched = 1;
    }
    sl_vi_advances++;
    /* The movement sidecar rides the SAME retrace as the pad, in this order:
     * publish first so a replayed record is in place before the recorder reads
     * it back, which is what makes re-recording a replay round-trip. */
    sl_move_publish_vi();
    sl_act_publish_vi();
    sl_pointer_publish_vi();
    sl_input_record_vi();
    sl_move_record_vi();
    sl_act_record_vi();
    sl_pointer_record_vi();
}

/* SL_RATE_DBG: the ratio the fidelity bug turns on.  Replay advances one
 * record per retrace; if live reads-per-retrace is not exactly 1, a per-read
 * recording cannot line up with it. */
void sl_input_rate_report(void)
{
    if (getenv("SL_RATE_DBG") == NULL)
        return;
    fprintf(stderr, "sl_rate: reads=%u vi_advances=%u ratio=%.6f\n",
            sl_input_reads, sl_vi_advances,
            sl_vi_advances ? (double) sl_input_reads / sl_vi_advances : 0.0);
}

s32 osContStartQuery(sl_OSMesgQueue *mq)    { if (mq) osSendMesg(mq, (void *) 0, 0); return 0; }
/*
 * Not a duplicate of osContInit's status block, and getting this wrong is
 * silent: joyCheckStatus (src/joy.c:203) calls osContInit only ONCE, guarded by
 * g_ContNeedsInit. Every later call takes the else branch and rebuilds
 * g_ConnectedControllers from the errno fields THIS function reports (:225-236),
 * and joyPoll re-runs it every 120 frames. Report one controller here and the
 * second pad would vanish two seconds after it appeared.
 */
void osContGetQuery(void *status)
{
    sl_OSContStatus *st = status;
    memset(st, 0, 4 * sizeof *st);
    st[0].type = 0x0005;
    st[1].err = st[2].err = st[3].err = 0x8;
    if (sl_live_two_pads()) {
        st[1].type = 0x0005;
        st[1].err  = 0;
    }
}

/* ---- EEPROM --------------------------------------------------------------
 * SL_EEPROM=<file> loads a save image.  Accepts either a bare EEPROM image
 * or the libretro save bundle the trace corpus stores (EEPROM occupies the
 * first 0x800 bytes).  Served as the 8-byte blocks of a 4Kbit part; writes
 * land in memory only (replays never persist).
 */
static unsigned char sl_eeprom[0x800];
static int sl_eeprom_loaded;

/* The cartridge save. Without one of these the game starts from defaults on
 * every launch, and nothing the player changes in the options can survive -
 * osEepromWrite lands in RAM and the process takes it to the grave. That is
 * what made the control style keep reverting to Honey.
 *
 * A trace replay names an existing image and MUST have it: a missing one there
 * means the run is not the run that was recorded, and failing loudly is right.
 * A player's save is the opposite case - the first launch legitimately has no
 * file yet - so SL_EEPROM_RW names a read/write save that is created on demand
 * and flushed at exit.
 */
static char sl_eeprom_path[512];
static int  sl_eeprom_writable;
/* Held for the whole session once a writable save is opened (sl_save_lock.h):
 * this session is then the save's only writer until the process ends. */
static sl_save_lock sl_eeprom_lock;

/* The player's control style, remembered across runs - and since #41 the
 * Look Up/Down, Aim Control and Invert Mouse Y defaults with it.
 *
 * DIRECT BOOT never restores it, and that is measured rather than assumed: a
 * 1200-frame run that boots straight into a level performs ZERO osEepromRead
 * and ZERO osEepromWrite calls. The normal flow reaches
 * fileLoadSettingsForFolder (file2.c:1283) through file.c:68, which is what
 * applies the saved control type; SL_BOOT_LEVEL jumps past it entirely. So the
 * cartridge save is never read, never written, and initBONDdataforPlayer forces
 * CONTROLLER_CONFIG_HONEY on top (player.c:502) - whatever the player picks in
 * the options menu is gone the moment the process ends.
 *
 * Writing the game's own save format from here would mean reimplementing
 * Rare's checksums and block layout to persist one integer. The first answer
 * was a one-integer ".style" sidecar beside the save, read here and pushed in
 * through the game's own setter once a player existed (sl_style_load /
 * sl_style_save / sl_style_apply_once, 2026-09-01 .. 2026-09-17). #41
 * replaced that with the native settings store (src/platform/sl_settings.c,
 * %LOCALAPPDATA%\sightline\config.ini): the same integer plus the three
 * other control defaults, applied at every stage start by
 * src/native/sl_settings_apply.c through the SAME setters the per-folder
 * save load uses (init_watch_at_start_of_stage -> fileLoadSettingsForFolder,
 * then the native default on top). Nothing about the game's behaviour
 * changes; the player's own choice is simply still there.
 *
 * NATIVE DEFAULT: 1.2 SOLITAIRE, not 1.1 Honey. Design decision, 2026-09-01,
 * carried into the store's table. This does not change Rare's default -
 * player.c:502 still forces Honey in initBONDdataforPlayer and is untouched;
 * it is the value the save-less native boot fills in. Why Solitaire is the
 * better cold start, and it is structural rather than taste: Honey never
 * assigns canNaturalPitch - it stays 0 from the reset at bondview2.c:4785 and
 * :5899 gates analog pitch on it - so a PAD under Honey has no free analog
 * pitch axis at all outside aim mode. Solitaire sets canNaturalPitch =
 * !insightaimmode (:5197) and keeps pitch analog.
 *
 * THE SIDECAR IS NOT READ ANY MORE (2026-09-20, #63): the control style left
 * the store with the N64 control styles themselves (the game side is pinned
 * to 1.1 Honey by sl_settings_apply.c; the native layer owns every mapping),
 * so there is nothing to import "<save>.style" into. The one-time import
 * #41 kept for it (sl_settings_import_legacy_style) is gone; a sidecar
 * beside a save is simply ignored. The Solitaire note above is history.
 *
 * Reached only from sl_eeprom_init_rw, i.e. only when SL_EEPROM_RW names a
 * writable save (or the demo's own save). Trace replay and native-health
 * never take that path, so neither sees a config: the store stays inactive
 * and the apply glue is a no-op, which is what keeps them bit-identical. */
static void sl_settings_start(const char *save_path)
{
    (void) save_path;
    sl_settings_init();
    /* Invert Mouse Y: config -> the one native state, as a SEED (not an
     * explicit set), so a later UI change wins over it for the run and
     * persists. The store is active from here on, so the developer override
     * SL_MOUSE_INVERT read at the first poll is ignored in this session
     * (read_env, sl_input.c): the config is the one authority. */
    sl_mouse_invert_y_seed(sl_settings_get(SL_SET_MOUSE_INVERT_Y));
    /* The binding registry (#46): defaults plus the store's bind. lines,
     * loaded here - before the first poll - so gameplay input begins on the
     * persisted bindings. A reload, not an init, so a default-only table an
     * earlier evaluation may have built cannot shadow the config. */
    {
        extern void sl_bindings_reload(void);
        sl_bindings_reload();
    }
}

/*
 * Report what the GAME concluded about controller count, once per change.
 *
 * The shim's intent and the game's belief are separate facts - joyCheckStatus
 * rebuilds g_ConnectedControllers from osContGetQuery every 120 frames, and
 * joyGetStickX returns 0 for a pad whose bit is clear - so presenting a second
 * pad is not the same as the game accepting one. This is what distinguishes
 * "the second controller is offered" from "the second controller is live", and
 * it is the only instrument that separates them.
 */
static void sl_cont_count_report(void)
{
    extern int sl_game_controller_count(void);
    static int last = -1;
    int n;

    if (getenv("SL_INPUT_DEBUG") == NULL)
        return;
    n = sl_game_controller_count();
    if (n == last)
        return;
    last = n;
    fprintf(stderr, "sightline input: game sees %d controller(s)%s\n", n,
            n >= 2 ? " - 2.x control styles are selectable" : "");
}

/* Persist a complete image before reporting an EEPROM write as successful.
 * Writing a same-directory temporary file and replacing the old image keeps
 * a process close from leaving a partially written cartridge save. */
static int sl_eeprom_commit(void)
{
    FILE *f;
    char tmp[sizeof sl_eeprom_path + 32];
    int written;
    int failed;

    if (!sl_eeprom_writable || sl_eeprom_path[0] == '\0')
        return 0;
#ifdef _WIN32
    written = snprintf(tmp, sizeof tmp, "%s.tmp.%lu", sl_eeprom_path,
                       (unsigned long) GetCurrentProcessId());
#else
    written = snprintf(tmp, sizeof tmp, "%s.tmp.%lu", sl_eeprom_path,
                       (unsigned long) getpid());
#endif
    if (written < 0 || (size_t) written >= sizeof tmp) {
        fprintf(stderr, "sightline native: save temporary path too long\n");
        return -1;
    }
    f = fopen(tmp, "wb");
    if (f == NULL) {
        fprintf(stderr, "sightline native: cannot write save %s\n",
                sl_eeprom_path);
        return -1;
    }
    failed = fwrite(sl_eeprom, 1, sizeof sl_eeprom, f) != sizeof sl_eeprom;
    if (!failed && fflush(f) != 0) failed = 1;
#ifdef _WIN32
    if (!failed && _commit(_fileno(f)) != 0) failed = 1;
#else
    if (!failed && fsync(fileno(f)) != 0) failed = 1;
#endif
    if (fclose(f) != 0) failed = 1;
    if (failed) {
        remove(tmp);
        fprintf(stderr, "sightline native: cannot flush save %s\n",
                sl_eeprom_path);
        return -1;
    }
#ifdef _WIN32
    if (!MoveFileExA(tmp, sl_eeprom_path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
#else
    if (rename(tmp, sl_eeprom_path) != 0) {
#endif
        remove(tmp);
        fprintf(stderr, "sightline native: cannot replace save %s\n",
                sl_eeprom_path);
        return -1;
    }
    return 0;
}

static void sl_eeprom_flush(void)
{
    /* Also create an initial image on an otherwise read-only first session. */
    sl_eeprom_commit();
}

void sl_eeprom_init(const char *path)
{
    FILE *f = fopen(path, "rb");

    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_EEPROM open failed: %s\n", path);
        exit(2);
    }
    fread(sl_eeprom, 1, sizeof sl_eeprom, f);
    fclose(f);
    sl_eeprom_loaded = 1;
    fprintf(stderr, "sightline native: eeprom image %s\n", path);
}

#ifdef SL_DEMO_BUILD
/* ---- THE DEMO SAVE ------------------------------------------------------
 *
 * The demo keeps its own cartridge save, and it is NOT the one normal play
 * uses. Two independent requirements meet here:
 *
 *   IT MUST NOT DEPEND ON THE ENVIRONMENT. A shipped demo has to behave the
 *   same however it is started, so the path is resolved in the binary rather
 *   than read from SL_EEPROM_RW. There is no demo env var to forget.
 *
 *   IT MUST NOT TOUCH THE NORMAL SAVE. tools/windows/play.ps1 sets
 *   SL_EEPROM_RW to %LOCALAPPDATA%\sightline\eeprom.bin on EVERY launch, so a
 *   demo build that merely "defaulted" when the variable was absent would
 *   still write the player's real save the moment it was launched the ordinary
 *   way. The demo therefore IGNORES SL_EEPROM and SL_EEPROM_RW outright and
 *   forces its own file. Overriding beats defaulting because the guarantee is
 *   then a property of the build, not of how it happened to be launched.
 *
 * Same directory ladder the rest of Sightline already uses for player data
 * (LOCALAPPDATA, then USERPROFILE\AppData\Local, then TEMP, then the current
 * directory) - see sl_asset_override_dir() in src/native/sl_asset_override.c
 * and the $save block in play.ps1. Outside the repository in every case: rule
 * 2 keeps player and ROM-derived bytes out of the tree.
 *
 * Deleting the file resets the DEMO only, and the demo starting from defaults
 * is a legitimate first launch rather than an error.
 */
#ifdef _WIN32
/* _mkdir from the CRT rather than the Win32 directory call, and that choice is
 * MEASURED rather than stylistic. This file includes <windows.h> further down
 * (for the timing and console code), so a hand-written prototype up here is a
 * SECOND declaration of a function the real header also declares - with void*
 * where it uses LPSECURITY_ATTRIBUTES - which is a hard "conflicting types"
 * error, not a warning. <direct.h> is a small CRT header with no such overlap,
 * and _mkdir is all this needs. */
#include <direct.h>
#endif

/* Create each component of a directory path. Existing components fail
 * harmlessly (ERROR_ALREADY_EXISTS), which is why no return is inspected: the
 * only thing that matters is whether the save itself can be opened afterwards,
 * and sl_eeprom_init_rw already reports that. */
static void sl_demo_mkdir_p(char *dir)
{
#ifdef _WIN32
    char *q;

    for (q = dir; *q != '\0'; q++) {
        if ((*q == '\\' || *q == '/') && q != dir) {
            char saved = *q;
            *q = '\0';
            /* Skip the bare drive prefix ("C:"), which is not creatable. */
            if (!(q - dir == 2 && dir[1] == ':'))
                _mkdir(dir);
            *q = saved;
        }
    }
    _mkdir(dir);
#else
    (void) dir;
#endif
}

static const char *sl_demo_save_path(void)
{
    static char path[512];
    static char dir[480];
    static int  done;
    const char *base;

    if (done) return path;
    done = 1;

    base = getenv("LOCALAPPDATA");
    if (base == NULL || base[0] == '\0') {
        static char up[400];
        const char *u = getenv("USERPROFILE");
        if (u != NULL && u[0] != '\0'
            && strlen(u) + sizeof "\\AppData\\Local" < sizeof up) {
            strcpy(up, u);
            strcat(up, "\\AppData\\Local");
            base = up;
        }
    }
    if (base == NULL || base[0] == '\0') base = getenv("TEMP");
    if (base == NULL || base[0] == '\0') base = ".";

    if (strlen(base) + sizeof "\\sightline\\demo\\eeprom.bin" >= sizeof dir) {
        /* Nowhere sane to put it; fall back beside the process rather than
         * truncating a path and writing to a half-formed name. */
        strcpy(path, "sightline-demo-eeprom.bin");
        return path;
    }

    strcpy(dir, base);
    strcat(dir, "\\sightline\\demo");
    sl_demo_mkdir_p(dir);

    strcpy(path, dir);
    strcat(path, "\\eeprom.bin");
    return path;
}
#endif /* SL_DEMO_BUILD */

void sl_eeprom_init_rw(const char *path)
{
    FILE *f;
    size_t n = strlen(path);

    if (n >= sizeof sl_eeprom_path) {
        fprintf(stderr, "sightline native: save path too long\n");
        exit(sl_save_lock_refuse_session(path, SL_SAVE_LOCK_FAILED));
    }
    memcpy(sl_eeprom_path, path, n + 1);
    /* ONE WRITER PER SAVE. This session reads the image once and rewrites the
     * whole file from memory later, so another writer meanwhile - the
     * launcher's Save Files page, a second game on the same save - would lose
     * an update one way or the other. The lock is taken BEFORE the read and
     * never given back: the system releases it when the process ends.
     *
     * A session that cannot take it within the wait (a second Sightline on
     * this save, a folder that cannot be written) does NOT play. Playing on
     * read-only looked like saving - the game's own save messages appear -
     * while nothing reached the disk, and the only notice was a stderr line
     * the launcher's hidden console swallows. So: a dialog, then exit, here,
     * before the save is read and before the window exists. The save's own
     * flush is registered with atexit only further down, so this exit
     * writes no save. */
    {
        int lock = sl_save_lock_acquire(path, SL_SAVE_LOCK_GAME_WAIT_MS, &sl_eeprom_lock);
        if (lock != SL_SAVE_LOCK_HELD)
            exit(sl_save_lock_refuse_session(path, lock));
        sl_eeprom_writable = 1;
    }

    f = fopen(path, "rb");
    if (f != NULL) {
        fread(sl_eeprom, 1, sizeof sl_eeprom, f);
        fclose(f);
        fprintf(stderr, "sightline native: save %s\n", path);
    } else {
        fprintf(stderr, "sightline native: new save %s\n", path);
    }
    sl_eeprom_loaded = 1;
    sl_settings_start(path);
    /* atexit rather than a call at each exit site: the pump leaves through
     * exit(0) from two places and the window-close path from a third. */
    atexit(sl_eeprom_flush);
}

s32 osEepromProbe(sl_OSMesgQueue *mq) { (void) mq; return 1; /* EEPROM_TYPE_4K */ }
s32 osEepromRead(sl_OSMesgQueue *mq, unsigned char block, unsigned char *buf)
{ (void) mq; memcpy(buf, sl_eeprom + block * 8, 8); return 0; }
s32 osEepromWrite(sl_OSMesgQueue *mq, unsigned char block, unsigned char *buf)
{
    unsigned char previous[sizeof sl_eeprom];
    (void) mq;
    memcpy(previous, sl_eeprom, sizeof previous);
    memcpy(sl_eeprom + block * 8, buf, 8);
    if (sl_eeprom_commit() == 0) return 0;
    memcpy(sl_eeprom, previous, sizeof previous);
    return -1;
}
s32 osEepromLongRead(sl_OSMesgQueue *mq, unsigned char block, unsigned char *buf, s32 n)
{ (void) mq; memcpy(buf, sl_eeprom + block * 8, n); return 0; }
s32 osEepromLongWrite(sl_OSMesgQueue *mq, unsigned char block, unsigned char *buf, s32 n)
{
    unsigned char previous[sizeof sl_eeprom];
    size_t off = (size_t) block * 8;
    (void) mq;
    if (n < 0 || (size_t) n > sizeof sl_eeprom - off) return -1;
    if (n == 0) return 0;
    memcpy(previous, sl_eeprom, sizeof previous);
    memcpy(sl_eeprom + off, buf, (size_t) n);
    if (sl_eeprom_commit() == 0) return 0;
    memcpy(sl_eeprom, previous, sizeof previous);
    return -1;
}

/* ---- native trace output -------------------------------------------------
 * SL_TRACE_OUT=<file> arms per-tick state capture: the pump calls the
 * game-side reader (sl_state_capture) once per retrace delivery - the same
 * boundary the emulator harness samples at (state after the previous frame
 * was processed) - and the records land here.
 *
 * Record: u32 tick, u32 fc, 16B composite, u16 n, then n * (u16 key + 8B).
 * All big-endian, framed by the "SLNATIVE" magic; the Python side adapts.
 * SL_TRACE_SKIP (default 1) discards leading retraces to mirror the
 * emulator's discarded warm-up frame.
 */
static void sl_trace_open(const char *path)
{
    sl_trace_f = fopen(path, "wb");
    if (sl_trace_f == NULL) {
        fprintf(stderr, "sightline native: SL_TRACE_OUT open failed: %s\n", path);
        exit(2);
    }
    fwrite("SLNATIVE", 1, 8, sl_trace_f);
    fprintf(stderr, "sightline native: tracing to %s\n", path);
}

static void sl_w32be(unsigned char *p, u32 v)
{ p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

void sl_trace_tick(u32 tick, u32 fc, const unsigned char *composite16,
                   const unsigned short *keys, const unsigned char *hashes8,
                   int nents)
{
    unsigned char head[26];
    int i;

    sl_w32be(head, tick);
    sl_w32be(head + 4, fc);
    memcpy(head + 8, composite16, 16);
    head[24] = (unsigned char) (nents >> 8);
    head[25] = (unsigned char) nents;
    fwrite(head, 1, 26, sl_trace_f);
    for (i = 0; i < nents; i++) {
        unsigned char kb[2];
        kb[0] = (unsigned char) (keys[i] >> 8);
        kb[1] = (unsigned char) keys[i];
        fwrite(kb, 1, 2, sl_trace_f);
        fwrite(hashes8 + i * 8, 1, 8, sl_trace_f);
    }
}

/* ---- recorded frame timing ----------------------------------------------
 * SL_TICKS=<file>: one u16 (big-endian) per game frame - how many VIs that
 * frame took on the emulator, extracted from the trace's frame-counter
 * jumps.  The emulator's frame cadence is physical (emulated CPU time);
 * natively it is replay data, exactly like the input stream.  Default 1
 * when absent or exhausted.
 */
static unsigned char *sl_ticks_data;
static unsigned sl_ticks_len, sl_ticks_pos;
static int sl_ticks_strict;
static FILE *sl_ticks_rec;
static int sl_ticks_rec_tried;

static void sl_ticks_record(u32 ticks)
{
    const char *path;
    unsigned char bytes[2];

    if (!sl_ticks_rec_tried) {
        sl_ticks_rec_tried = 1;
        path = getenv("SL_TICKS_RECORD");
        if (path != NULL) {
            sl_ticks_rec = fopen(path, "wb");
            if (sl_ticks_rec == NULL)
                fprintf(stderr, "sightline native: SL_TICKS_RECORD open failed: %s\n", path);
            else
                fprintf(stderr, "sightline native: recording exact frame ticks -> %s\n", path);
        }
    }
    if (sl_ticks_rec == NULL) return;
    if (ticks == 0 || ticks > 0xffff) {
        fprintf(stderr, "sightline native: frame tick count %u cannot be recorded\n",
                (unsigned) ticks);
        fclose(sl_ticks_rec);
        sl_ticks_rec = NULL;
        return;
    }
    bytes[0] = (unsigned char) (ticks >> 8);
    bytes[1] = (unsigned char) ticks;
    if (fwrite(bytes, 1, sizeof bytes, sl_ticks_rec) != sizeof bytes ||
        fflush(sl_ticks_rec) != 0) {
        fprintf(stderr, "sightline native: exact frame tick recording failed\n");
        fclose(sl_ticks_rec);
        sl_ticks_rec = NULL;
        return;
    }
}

/* SL_VIS=<file>: one u32 (big-endian) per game frame - the ABSOLUTE trace
 * tick index at that frame's boundary.  The frame counter is a rounded
 * cycle division and drifts a few VIs either side of the true VI count;
 * the input stream is indexed by true VIs, so the poll head follows these
 * targets, not the counter deltas.  Extracted alongside SL_TICKS by
 * nativediff.py --extract-ticks. */
static unsigned char *sl_vis_data;
static unsigned sl_vis_len, sl_vis_pos;
static u32 sl_vi_polls;
static u32 sl_vis_lag;      /* SL_VIS_LAG: records held back per frame */
static u32 sl_vis_prev;     /* previous frame's target: its delta IS deltaFrames */
static u32 sl_vis_pending;  /* ...for the NEXT frame - see sl_ticks_next */
/* THE POLL HEAD'S PREVIOUS RECORD, for a stamped native stream. Kept apart
 * from sl_vis_prev for the same reason the audio span is: that one moves only
 * on the branch with no .ticks sidecar, and the poll head needs the previous
 * frame's record on every frame. See the poll block in sl_ticks_next. */
static u32 sl_vis_head_prev;
static int sl_vis_head_had;
/* THE AUDIO SPAN, kept separately from the two above ON PURPOSE. sl_vis_prev
 * and sl_vis_pending implement the tick reconstruction's one-frame holdback
 * and are updated only on the branch that has no .ticks sidecar; the audio
 * cadence needs the span of EVERY frame whether a .ticks is present or not, so
 * it carries its own previous-target and must not perturb the tick path.
 * See sl_replay_audio_services. */
static u32 sl_vis_aud_prev;
static u32 sl_vis_delta;    /* this frame's VI span, from the .vis */
static int sl_vis_aud_started;  /* the first target has been read */
static int sl_vis_stamped_in;   /* the loaded .vis carried a native stamp */
/* ...and that stamp was the one which declares a wheel audio fill sidecar, so
 * a replay without one is refused rather than warned about. See SL_VIS_MAGIC. */
static int sl_vis_fill_required;

static int sl_vis_active(void) { return sl_vis_data != NULL; }

/* ---- REPLAY'S AUDIO SERVICE CADENCE, FROM THE RECORDED VI STREAM --------
 *
 * THE DEFECT THIS REPAIRS. Under a recorded VI stream the pump skips its whole
 * retrace block (the !sl_vis_active() guard in sl_pump), so __scHandleRetrace
 * never runs, its client loop never signals the audio manager (sched.c:337-342)
 * and sl_audio_step returns on an empty queue. A replay therefore produced NO
 * audio frames at all, and sound state never advanced. That is not only a
 * silent replay: the game READS sound state back through sndGetPlayingState
 * (snd.c:823, written by alSynAddPlayer -> sndPlayerVoiceHandler ->
 * sndHandleEvent, snd.c:221/243/274) and branches on it - AI effect slots
 * (chrai.c:57, 119), character effect handles (chr.c:1763-1772,
 * chraction.c:5725, 5733) and the cleanup paths (cleanplayersound.c:18,
 * cleanupSFXRelated.c:9, 17, bondview2.c:3356-3384). Measured on a recorded
 * session and its replay before this existed: 1815 buffers submitted live
 * against 0 on replay, and the readback diverged at the FIRST call - 797
 * answers live against 6941 on the replay, because a sound that finishes live
 * never finishes there and the caller keeps re-asking.
 *
 * THE COUNT IS THE RECORDED ONE, not a guess and not a clock. sl_vis_delta is
 * target[i] - target[i-1] from the .vis, and the recorder writes the ABSOLUTE
 * number of sl_vi_retrace_once calls at each frame boundary
 * (sl_vis_record_frame off sl_vi_advances, which sl_input_vi_advance bumps
 * exactly once per retrace). So the delta is exactly how many retraces that
 * frame spanned, INCLUDING the pacer's catch-up retraces, which go through the
 * same counter and are therefore not a separate case. No wall time, no device
 * timing and no fixed count per frame enters this.
 *
 * THE POSITION IS THE RECORDED ONE TOO. Live, every one of a frame's retraces
 * runs after that frame's game work (sl_phase_work_end) and before its
 * boundary (sl_vis_record_frame); the game therefore reads sound state during
 * frame N having seen the services of frames 0..N-1. This is called from the
 * same place in the same block, so a replay reads it after the same number.
 *
 * WHAT IS DELIBERATELY NOT DONE HERE. Not joyPoll: a replay already polls once
 * per recorded VI from sl_ticks_next, and polling again per retrace would
 * double the input stream's advance - the one thing the live retrace path warns
 * about at sl_vi_retrace_once. Not sl_input_vi_advance (that is the recording
 * side's stream advance), not sc->frameCount, not the task scheduling, and not
 * musicFadeTick - a fade is music volume rather than the sound-handle state the
 * game reads back, so it is left on its existing footing and named here as a
 * remaining difference rather than quietly folded in.
 *
 * THE PARITY is the live one, mirrored: __scHandleRetrace increments
 * sc->frameCount and its loop notifies the audio client on an EVEN count, so
 * one notification falls on every second retrace. The counter here starts at
 * zero exactly as the scheduler's does and advances once per serviced retrace,
 * and the cumulative service count equals the cumulative retrace count by the
 * paragraph above, so the notifications land on the same retraces they did
 * live.
 *
 * WHAT IT ACHIEVED, AND WHAT IT DID NOT - stated separately, because the two
 * are easy to run together and the difference matters.
 *
 * Achieved, measured on a recorded Dam session and the replay of that same
 * stream: the service count equals the live retrace count exactly (2738 and
 * 2738; 3625 and 3625 on a session that held the ring), the submitted buffer
 * count equals live's exactly (1368 and 1368; 1811 and 1811), and the
 * sndGetPlayingState CALL PROFILE - how often the game asked, per frame -
 * matches live on every frame both runs logged (579 of 579, and 568 of 568),
 * where without the cadence it inflated to 3187 answers against 795.
 *
 * NOT achieved: the ANSWERS are not proven equal. The first read already
 * differs - live answers 1, AL_PLAYING (snd.c:394), where the replay answers
 * 5, the value a freshly created handle carries (snd.c:722) - and that
 * difference is present whether this cadence runs or not, so it is not the
 * cadence's doing and the cadence does not remove it. A matching call profile
 * is evidence about how often the game asked; it is NOT evidence that the
 * values returned were the same, and it is not evidence of game-state
 * equivalence. What makes the residual tolerable is a separate fact that can
 * be checked by reading: every call site tests only zero against non-zero
 * (`!= AL_STOPPED`, `!= 0`, `== 0`, or truthiness - all 25 of them), so 1 and
 * 5 select the same branch. That is an argument, not a measurement of equal
 * answers.
 *
 * ALSO NOT ACHIEVED, and left deliberately visible: the per-tick state capture
 * still diverges between a live session and its replay. Measured on the
 * recording that holds the ring for twelve seconds: the first differing record
 * is 1802 of 3599, and records 0..1801 match exactly.
 *
 * THAT INDEX IS A RECORD NUMBER AND IS ONLY MEANINGFUL WITH THE RIGHT PARSER.
 * The capture file opens with an eight-byte "SLNATIVE" magic (sl_trace_open)
 * before the per-tick records, and a comparison that walks from byte zero
 * reads that magic as a record header, takes a length from the wrong byte and
 * reports indices that mean nothing - two files of the same size then even
 * parse to different record counts, which is how that error announces itself.
 * Earlier indices quoted for this gap were produced that way and should be
 * disregarded; 1802 is measured with the magic skipped.
 *
 * THE CAUSE IS NOT KNOWN. What is known is that it is NOT this cadence and NOT
 * the wheel's fill: the capture is byte-identical with the cadence switched on
 * and off, and byte-identical with the fill sidecar honoured and ignored, while
 * the divergence point does not move. It is recorded here rather than papered
 * over, and nothing in the trace corpus has been re-baselined to hide it.
 *
 * WHICH STREAMS IT IS ON FOR, and why that is not uniform. A .vis written by
 * the native recorder carries one of the SL_VIS_MAGIC stamps
 * (sl_vis_record_frame writes it) and
 * is the kind of stream that has this defect, so the repair is on by default
 * there. The emulator traces extracted by nativediff.py are NOT stamped, come
 * from a different pipeline at a different phase, and are the corpus the trace
 * baselines were produced against, so they keep their existing behaviour
 * unless asked: changing them is a re-baseline, which is not this code's to
 * perform. SL_REPLAY_AUDIO=1 forces it on, =0 forces it off, and the state is
 * stated on stderr once per run either way - a replay never claims an audio
 * cadence it is not running. */
static unsigned long sl_replay_aud_services;  /* retraces serviced */
static unsigned long sl_replay_aud_frames;    /* of those, ones that notified */
static u32           sl_replay_aud_parity;    /* mirrors sc->frameCount's parity */

static int sl_replay_audio_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("SL_REPLAY_AUDIO");
        if (e != NULL && *e != '\0')
            on = (*e != '0');
        else
            on = sl_vis_stamped_in;
        fprintf(stderr, "sightline native: replay audio cadence %s (%s; "
                        "%s .vis)\n",
                on ? "ON - one audio service per recorded retrace"
                   : "OFF - no audio frames are produced, and sound state "
                     "the game reads back will NOT match the recording",
                (e != NULL && *e != '\0') ? "SL_REPLAY_AUDIO" : "default",
                sl_vis_stamped_in ? "stamped native" : "unstamped");
    }
    return on;
}

/* AT MOST `want` of this frame's recorded retraces, taking what it issues out
 * of the frame's span. Split into a counted form so the fill can be placed
 * INSIDE the frame's cadence at the position it occupied live: the caller
 * issues `before` of them, then the fill, then the remainder. Called with
 * every-remaining it is the r027 behaviour unchanged, which is what a frame
 * with no fill record gets. */
static void sl_replay_audio_services_n(u32 want)
{
    extern void sl_audio_ai_retrace(void);
    extern void sl_audio_step(void);
    extern int  sl_audio_service_notify(void);
    u32 i, n = sl_vis_delta;

    if (n > want) n = want;
    /* CONSUMED, not merely read. One recorded span belongs to one frame, so
     * taking it away means a frame that reaches this point without a fresh
     * target - the stream exhausted, or a pump frame that serviced no tick -
     * issues nothing instead of repeating the last count. */
    sl_vis_delta -= n;
    if (!sl_replay_audio_on()) return;
    for (i = 0; i < n; i++) {
        u32 tca_af0 = (u32) g_AudioFrameCount;
        int tca_att, tca_ok = 0;
        /* The modelled DAC drains one retrace worth per retrace, the same 1:1
         * discipline the live path keeps (sl_vi_retrace_once), so
         * osAiGetLength answers the audio manager with the same arithmetic it
         * would have seen live. */
        sl_audio_ai_retrace();
        sl_replay_aud_services++;
        tca_att = (++sl_replay_aud_parity & 1u) == 0u;
        if (tca_att && (tca_ok = sl_audio_service_notify()) != 0) {
            sl_audio_step();
            sl_replay_aud_frames++;
        }
        sl_tca_emit(SL_TCA_REPLAY_CADENCE, (u32) sl_replay_aud_services,
                    tca_att, tca_att ? tca_ok : -1, tca_af0);
    }
}

static void sl_replay_audio_services(void)
{
    sl_replay_audio_services_n(0xffffffffu);
}

/* ------------------------------- the fill sidecar: load and validate ----- */

/* EVERYTHING CHECKABLE IS CHECKED AT LOAD, so a replay either refuses up front
 * or can trust every record it will reach. A malformed header, a length that is
 * not a whole number of records, a count outside the bound, an attempt bit
 * outside the count, an accepted notification that was never attempted, a step
 * total that disagrees with the accepted mask, or frames that do not strictly
 * increase - each is exit 2, the same answer the other sidecars give, because
 * the alternative is a witness that reproduces something the session did not. */
static void sl_wf_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    u32 magic, version, recsz;
    unsigned long i, nrec;
    u32 prev_frame = 0;
    int have_prev = 0;

    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_WFILL open failed: %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < (long) SL_WF_HEADSZ) {
        fprintf(stderr, "sightline native: wheel audio fill sidecar %s is "
                        "shorter than its header (%ld bytes)\n", path, n);
        fclose(f);
        exit(2);
    }
    sl_wf_data = malloc((size_t) n);
    if (sl_wf_data == NULL || fread(sl_wf_data, 1, (size_t) n, f) != (size_t) n) {
        fprintf(stderr, "sightline native: wheel audio fill sidecar read "
                        "failed: %s\n", path);
        fclose(f);
        exit(2);
    }
    fclose(f);
    magic   = sl_wheel_log_read32(sl_wf_data);
    version = sl_wheel_log_read32(sl_wf_data + 4);
    recsz   = sl_wheel_log_read32(sl_wf_data + 8);
    if (magic != SL_WF_MAGIC) {
        fprintf(stderr, "sightline native: %s is not a wheel audio fill "
                        "sidecar (magic %08x)\n", path, (unsigned) magic);
        exit(2);
    }
    if ((version != SL_WF_VERSION && version != SL_WF_VERSION_1)
        || recsz != SL_WF_RECSZ) {
        fprintf(stderr, "sightline native: wheel audio fill sidecar %s version "
                        "%u recsz %u is not understood (want %u or %u / %u) - "
                        "refused rather than guessed at\n", path,
                (unsigned) version, (unsigned) recsz, (unsigned) SL_WF_VERSION_1,
                (unsigned) SL_WF_VERSION, (unsigned) SL_WF_RECSZ);
        exit(2);
    }
    sl_wf_counts_retraces = (version == SL_WF_VERSION);
    /* THE STATUS WORD DECIDES WHETHER THIS FILE MAY BE USED AT ALL, and it is
     * read before the records are: a short sidecar's records are every one of
     * them well formed, so all the structural tests below would pass on a file
     * holding only part of a session. Checked AFTER the version, because what
     * this word means is a property of the format that declares it.
     *
     * The refusal is deliberately distinct from the one for a MISSING sidecar.
     * A missing one is an older recording and replays with the retrace cadence
     * alone; this one is a recording whose fill is KNOWN to be incomplete, and
     * reproducing part of it is not something to do quietly. */
    {
        u32 status = sl_wheel_log_read32(sl_wf_data + 12);
        if (status != SL_WF_ST_COMPLETE) {
            fprintf(stderr, "sightline native: wheel audio fill sidecar %s %s "
                            "(status %u) - its recorder did not close it "
                            "cleanly, so it does not hold the whole session's "
                            "fill\n", path,
                    status == SL_WF_ST_FAILED ? "was marked FAILED"
                  : status == SL_WF_ST_OPEN   ? "is still marked OPEN"
                                              : "is not marked complete",
                    (unsigned) status);
            exit(2);
        }
    }
    sl_wf_len = (unsigned) n - SL_WF_HEADSZ;
    sl_wf_data += SL_WF_HEADSZ;
    if (sl_wf_len % SL_WF_RECSZ != 0u) {
        fprintf(stderr, "sightline native: wheel audio fill sidecar %s is "
                        "truncated: %u byte(s) past the last whole record\n",
                path, sl_wf_len % SL_WF_RECSZ);
        exit(2);
    }
    nrec = sl_wf_len / SL_WF_RECSZ;
    for (i = 0; i < nrec; i++) {
        const unsigned char *p = sl_wf_data + i * SL_WF_RECSZ;
        u32 fr = sl_wheel_log_read32(p);
        u32 count = p[5], att, acc, steps;
        att   = ((u32) p[6] << 8) | p[7];
        acc   = ((u32) p[8] << 8) | p[9];
        steps = ((u32) p[10] << 8) | p[11];
        if (count == 0u || count > SL_WF_MAX_PER_FRAME)
            sl_wf_bad("service count out of range", i);
        if (count < 32u && (att >> count) != 0u)
            sl_wf_bad("an attempt bit lies outside the service count", i);
        if ((acc & ~att) != 0u)
            sl_wf_bad("a notification was accepted that was never attempted", i);
        if (steps != sl_wf_popcount(acc))
            sl_wf_bad("the step count disagrees with the accepted mask", i);
        if (have_prev && fr <= prev_frame)
            sl_wf_bad("frames are not strictly increasing", i);
        prev_frame = fr;
        have_prev = 1;
    }
    sl_wf_present = 1;
    fprintf(stderr, "sightline native: wheel audio fill sidecar %s (%lu "
                    "record(s), validated)\n", path, nrec);
}

/* How many of this frame's retraces ran before the fill did, or 0 when this
 * frame has no record. Peeks only: the record is consumed by the fill itself.
 *
 * `span` is the frame's recorded VI span, and the record is CHECKED AGAINST IT
 * rather than trusted. A `before` larger than the span describes a placement
 * that cannot exist - the fill cannot have followed more retraces than the
 * frame contained - and the consequence of accepting it is silent: the counted
 * issue clamps, the fill is applied anyway, and the replay runs a service
 * order the session never had. A frame carrying a fill record but NO recorded
 * span is the same fault seen from the other side: there is no cadence for the
 * fill to sit inside. Both are exit 2, because a placement that cannot be
 * reproduced is not something to approximate. */
static u32 sl_wf_replay_before(void)
{
    const unsigned char *p;
    u32 before;
    /* The frame's span, read here because this runs BEFORE anything consumes
     * it - the counted issues that follow reduce sl_vis_delta as they go. */
    u32 span = sl_vis_delta;

    if (!sl_wf_present || sl_wf_pos + SL_WF_RECSZ > sl_wf_len) return 0u;
    p = sl_wf_data + sl_wf_pos;
    if (sl_wheel_log_read32(p) != sl_wf_frame) return 0u;
    before = p[4];
    if (span == 0u) {
        fprintf(stderr, "sightline native: wheel audio fill frame %u has a "
                        "record but that frame has no recorded VI span - there "
                        "is no retrace cadence for the fill to sit in\n",
                (unsigned) sl_wf_frame);
        exit(2);
    }
    if (before > span) {
        fprintf(stderr, "sightline native: wheel audio fill frame %u places "
                        "its fill after %u retrace(s), but the frame's "
                        "recorded span is only %u - that placement cannot be "
                        "reproduced\n", (unsigned) sl_wf_frame,
                (unsigned) before, (unsigned) span);
        exit(2);
    }
    return before;
}

/* Is this run re-recording the fill? True once the recorder is open, and also
 * BEFORE it opens - it opens at the first frame end (sl_wf_record_frame), so a
 * replayed record on the opening frame is reissued first - when the same path
 * function the recorder uses names a file. A failure found that early still
 * fails closed: sl_wf_record_fail is sticky, the recorder then opens with the
 * OPEN status word and never rewrites it, and a replay refuses OPEN. */
static int sl_wf_rerecording(void)
{
    char buf[512];
    if (sl_wf_rec != NULL) return 1;
    return !sl_wf_rec_tried && sl_wf_record_path(buf, sizeof buf) != NULL;
}

/* THE RECORDED FILL, REISSUED AND CHECKED. A record whose frame has already
 * gone by was never consumed, which means the replay is not walking the frames
 * the recording walked - that is a hard failure, not something to skip past. */
static void sl_wf_replay_fill(void)
{
    const unsigned char *p;
    u32 fr, count, att, acc, i;

    if (!sl_wf_present || sl_wf_pos + SL_WF_RECSZ > sl_wf_len) return;
    p = sl_wf_data + sl_wf_pos;
    fr = sl_wheel_log_read32(p);
    if (fr > sl_wf_frame) return;                /* not this frame's turn yet */
    if (fr < sl_wf_frame)
        sl_wf_bad("its frame has already passed - the replay did not reach it",
                  (unsigned long) (sl_wf_pos / SL_WF_RECSZ));
    count = p[5];
    att   = ((u32) p[6] << 8) | p[7];
    acc   = ((u32) p[8] << 8) | p[9];
    sl_wf_pos += SL_WF_RECSZ;
    /* A RE-RECORDING OF THIS REPLAY carries the record forward. The services
     * below go into the same per-frame accumulator the live fill feeds
     * (sl_wf_fill_one), so sl_wf_frame_end writes them through the one writer
     * there is - and a replay re-recorded with SL_INPUT_RECORD round-trips its
     * fill as it does its pad, movement and wheel-action streams. Without this
     * the re-recording's sidecar held a header and no records, which reads as
     * "the ring was never held" and replays without complaint.
     *
     * A plain replay has no recorder (sl_wf_rec is NULL), and the accumulator
     * is cleared at every frame end, so nothing it does changes.
     *
     * WHAT A RE-RECORDING CANNOT HOLD IS SAID, NOT APPROXIMATED. Each case
     * below marks the new sidecar FAILED (sl_wf_record_fail), so a replay of
     * it refuses; the replay in progress carries on as before:
     *   - the record is consumed but not reissued (the cadence is off), so the
     *     services it names did not happen in this run;
     *   - the source is version 1, whose services left the scheduler's count
     *     alone, while every file written here is version 2 and says they
     *     advanced it - a copy would misstate what its records mean;
     *   - this frame's accumulator already holds services (the synth seam),
     *     and one record has one `before`, so the two placements cannot both
     *     be written down. */
    if (!sl_replay_audio_on()) {
        if (sl_wf_rerecording())
            sl_wf_record_fail("a fill record was consumed but not reissued "
                              "(the replay audio cadence is off), so this "
                              "re-recording cannot hold it");
        return;
    }
    if (sl_wf_rerecording() && !sl_wf_counts_retraces)
        sl_wf_record_fail("the replayed fill sidecar is version 1, which this "
                          "recorder cannot restate as version 2");
    if (sl_wf_rerecording() && sl_wf_cur_count != 0u)
        sl_wf_record_fail("this frame's fill already holds services, and one "
                          "record cannot place a second fill");
    sl_wf_cur_before = p[4];
    for (i = 0; i < count; i++) {
        int want_att = (att >> i) & 1u;
        int want_acc = (acc >> i) & 1u;
        int got_att = 0, got_acc = 0;
        /* VERSION 2: the service was a retrace in the scheduler's count live,
         * so it is one in this replay's copy of that count too - which is what
         * keeps the real retraces after it notifying on the retraces they did
         * live - and its attempt is not free data: it is the count's parity,
         * and a record that says otherwise describes a service order this
         * replay is not reproducing. */
        if (sl_wf_counts_retraces) {
            int expect = ((++sl_replay_aud_parity) & 1u) == 0u;
            if (want_att != expect) {
                fprintf(stderr, "sightline native: wheel audio fill frame %u "
                                "service %u: recorded %s a notification, but the "
                                "retrace count here says it %s\n",
                        (unsigned) fr, (unsigned) i,
                        want_att ? "attempted" : "did not attempt",
                        expect ? "would" : "would not");
                exit(2);
            }
        }
        sl_wf_service(want_att, &got_att, &got_acc);
        /* THE OUTCOME IS PART OF THE RECORD. A notification the session had
         * refused (a full queue) must be refused here too; if it is accepted
         * instead, this replay has produced an audio frame the session never
         * did and everything downstream of it is a different run. */
        if (got_acc != want_acc) {
            fprintf(stderr, "sightline native: wheel audio fill frame %u "
                            "service %u: the notification was %s live and %s "
                            "on replay\n", (unsigned) fr, (unsigned) i,
                    want_acc ? "accepted" : "refused",
                    got_acc ? "accepted" : "refused");
            exit(2);
        }
        sl_wf_replayed++;
        if (got_acc) sl_wf_replay_steps++;
        /* The same three accumulator writes sl_wf_fill_one makes, from this
         * run's own outcome - which the checks above have just proved equal
         * to the record's. count is at most SL_WF_MAX_PER_FRAME (checked at
         * load), so with the accumulator empty on entry this cannot pass the
         * u16 masks; the bound is restated so it cannot overflow regardless. */
        if (sl_wf_cur_count < SL_WF_MAX_PER_FRAME) {
            if (got_att) sl_wf_cur_attempt |= 1u << sl_wf_cur_count;
            if (got_acc) { sl_wf_cur_accept |= 1u << sl_wf_cur_count; sl_wf_cur_steps++; }
            sl_wf_cur_count++;
        } else if (sl_wf_rerecording()) {
            sl_wf_record_fail("a replayed frame's fill exceeds the sixteen "
                              "services one record can hold");
        }
    }
}

/* ------------------------------- the fill sidecar: record --------------- */

static void sl_wf_record_frame(void)
{
    unsigned char w[SL_WF_RECSZ];

    if (!sl_wf_rec_tried) {
        char derived[512];
        /* The same answer the VI stream's header was stamped from, through the
         * same function: if this is non-NULL that header says SVI2, and a
         * replay will insist on the file about to be opened. */
        const char *path = sl_wf_record_path(derived, sizeof derived);
        sl_wf_rec_tried = 1;
        if (path != NULL) {
            sl_wf_rec = sl_wf_fault("open") ? NULL : fopen(path, "wb");
            if (sl_wf_rec == NULL) {
                /* The same loud, sticky failure as a bad write: a run whose
                 * sidecar never opened is a run that cannot be replayed
                 * exactly, and saying so once is what makes that detectable
                 * afterwards instead of being read as "this session never
                 * used the wheel". */
                fprintf(stderr, "sightline native: wheel audio fill record "
                                "open failed: %s\n", path);
                sl_wf_record_fail("the sidecar could not be opened");
            } else {
                unsigned char h[SL_WF_HEADSZ];
                sl_w32be(h, SL_WF_MAGIC);
                sl_w32be(h + 4, SL_WF_VERSION);
                sl_w32be(h + 8, SL_WF_RECSZ);
                /* OPEN, not zero: the file claims completeness only once
                 * sl_wf_record_finish has rewritten this word. */
                sl_w32be(h + 12, SL_WF_ST_OPEN);
                if (sl_wf_fault("header")
                    || fwrite(h, 1, sizeof h, sl_wf_rec) != sizeof h
                    || fflush(sl_wf_rec) != 0) {
                    sl_wf_record_fail("the header could not be written");
                } else {
                    /* REGISTERED HERE, NOT CALLED AT EACH EXIT SITE - the same
                     * reasoning sl_eeprom_flush is registered on. A run leaves
                     * through exit() from more places than the pump's two: the
                     * frame-limit exit in sl_frame_advance is a third, and the
                     * refusals scattered through this file are more. Stamping
                     * from only some of them would mark a recording that ended
                     * perfectly normally as incomplete, and its replay would
                     * then refuse it. Registering once, on the open that
                     * actually produced a file, covers every exit() there is.
                     *
                     * WHAT IT DELIBERATELY DOES NOT COVER: abort() and
                     * _exit(), which run no atexit handler - the SIGSEGV
                     * handler's _exit(5) (sl_main.c:2011), the crash
                     * reporters' abort() (sl_main.c:2060, 2715) and
                     * sl_gfx_bgtf.c:5545. A run that dies that way leaves the
                     * status OPEN, which is the honest answer: nobody can say
                     * the sidecar holds the whole session.
                     *
                     * The explicit calls at the pump's two exits stay, because
                     * there the stamp must land BEFORE the sidecar checks that
                     * exit nonzero. The function is idempotent, so being both
                     * called and registered costs nothing. */
                    atexit(sl_wf_record_finish);
                    fprintf(stderr, "sightline native: recording wheel audio "
                                    "fill -> %s\n", path);
                }
            }
        }
    }
    /* THE DECLARATION AND THE SIDECAR STAND OR FALL TOGETHER. The VI stream's
     * header word is what tells a replay this sidecar is required; if that word
     * did not land, the stream reads as an older recording and a missing or
     * partial sidecar would be accepted by the very rule this exists to close.
     * Marking the sidecar FAILED puts the refusal on a file the replay
     * validates unconditionally. This sits after the open above so that a stamp
     * failure on the first frame - the only frame the stamp is written on - is
     * answered on that same frame, and the fail path is sticky so later frames
     * cost one test. */
    if (sl_vis_stamp_failed && sl_wf_rec != NULL && !sl_wf_rec_failed)
        sl_wf_record_fail("the VI target stream's header word, which is what "
                          "declares this sidecar required, could not be "
                          "written");
    if (sl_wf_rec == NULL || sl_wf_cur_count == 0u) return;
    sl_w32be(w, sl_wf_frame);
    w[4]  = (unsigned char) (sl_wf_cur_before > 255u ? 255u : sl_wf_cur_before);
    w[5]  = (unsigned char) sl_wf_cur_count;
    w[6]  = (unsigned char) (sl_wf_cur_attempt >> 8);
    w[7]  = (unsigned char) sl_wf_cur_attempt;
    w[8]  = (unsigned char) (sl_wf_cur_accept >> 8);
    w[9]  = (unsigned char) sl_wf_cur_accept;
    w[10] = (unsigned char) (sl_wf_cur_steps >> 8);
    w[11] = (unsigned char) sl_wf_cur_steps;
    if (sl_wf_fault("record")
        || fwrite(w, 1, sizeof w, sl_wf_rec) != sizeof w
        || fflush(sl_wf_rec) != 0) {
        sl_wf_record_fail("a frame record could not be written");
        return;
    }
    sl_wf_records++;
}

/* A HEADLESS WAY TO REACH THE WRITER, TEST ONLY AND INERT UNLESS NAMED.
 *
 * The live fill runs only while a focused, menu-free session holds the ring
 * open (keyboard / mouse with the pointer captured, or a controller-opened
 * ring), so the per-RECORD writer path - the one place a frame record is
 * formed and written - could not be executed without a window and a hand on
 * the mouse or the pad. That made the record-write failure the one failure
 * path in this file that had never run: it was argued about rather than
 * measured, which in this tree is the state a defect hides in.
 *
 * SL_WFILL_SYNTH=<n> issues n services at each frame boundary through the same
 * sl_wf_fill_one the live fill uses, so the accumulator the writer reads is
 * formed by production code and the record it writes is a true account of what
 * the run did. n is clamped to the sixteen-service bound the masks hold.
 *
 * WHAT IT IS NOT: a wheel hold. It is not placed inside a pacing sleep, it is
 * not decided by a wall clock, and a stream recorded under it is a stream of a
 * session nobody played. It exists to drive the writer, not to stand in for the
 * fill, and no measurement of the fill's behaviour should be taken from it.
 *
 * ITS COST, stated rather than implied: one getenv at the first frame boundary,
 * cached in a static, then one integer comparison per frame. Nothing is
 * allocated, no file is touched, no audio service is issued, and no branch into
 * any of the above is taken on a run that does not set it. */
static int sl_wf_synth_n(void)
{
    static int n = -1;
    if (n < 0) {
        const char *e = getenv("SL_WFILL_SYNTH");
        n = (e != NULL) ? atoi(e) : 0;
        if (n < 0) n = 0;
        if (n > SL_WF_MAX_PER_FRAME) n = SL_WF_MAX_PER_FRAME;
    }
    return n;
}

static void sl_wf_synth_fill(void)
{
    int k = sl_wf_synth_n();

    if (k == 0) return;
    /* ONLY IN A FRAME THE RECORDED SPAN CAN HOLD THE RECORD IN. A replay
     * refuses a record whose frame has no recorded VI span, and the recorder's
     * phase correction writes zero for the first frames (the target is
     * sl_vi_advances MINUS TWO, floored at zero), so those frames have retraces
     * and no span. MEASURED without this test: the seam wrote a record on every
     * frame and the replay refused at frame 2 - "no recorded VI span" - after
     * consuming one of 300 records. The live fill cannot produce such a record
     * because it runs inside a pacing sleep, which those frames do not reach.
     *
     * This is also what makes a stream recorded under the seam replayable, so
     * the writer and the reader can be driven as one loop with no window. */
    if (sl_vis_rec_span == 0u) return;
    /* The same `before` the live fill records: how many of this frame's
     * retraces had already run. At the frame boundary that is all of them -
     * and since each retrace advances the VI counter the recorder writes
     * (sl_vi_retrace_once), it is also the frame's recorded span, which is the
     * bound the replay checks it against. */
    if (sl_wf_cur_count == 0u) sl_wf_cur_before = sl_frame_retraces;
    while (k-- > 0) sl_wf_fill_one();
}

/* THE FRAME BOUNDARY for the fill: write what this frame did, then clear the
 * accumulator and the per-frame retrace count. Called from the pump's own
 * boundary so a frame's record is complete before the next one starts. */
static void sl_wf_frame_end(void)
{
    sl_wf_synth_fill();
    sl_wf_record_frame();
    sl_wf_cur_count = sl_wf_cur_attempt = sl_wf_cur_accept = sl_wf_cur_steps = 0u;
    sl_wf_cur_before = 0u;
    sl_frame_retraces = 0u;
}

/* NOTHING MAY BE LEFT OVER. A record the replay never reached means it did not
 * walk the frames the recording walked, so the run cannot be called a
 * reproduction of it. Checked where the other streams check their exhaustion. */
void sl_wf_finish(void);
void sl_wf_finish(void)
{
    if (sl_wf_present && sl_wf_pos + SL_WF_RECSZ <= sl_wf_len) {
        fprintf(stderr, "sightline native: wheel audio fill sidecar has %lu "
                        "unconsumed record(s) - the replay ended before the "
                        "frames they belong to\n",
                (unsigned long) ((sl_wf_len - sl_wf_pos) / SL_WF_RECSZ));
        exit(2);
    }
}

void sl_wf_report(void);
void sl_wf_report(void)
{
    if (sl_wf_services != 0ul || sl_wf_records != 0ul)
        fprintf(stderr, "WHEEL FILL live services=%lu steps=%lu records=%lu\n",
                sl_wf_services, sl_wf_steps_total, sl_wf_records);
    if (sl_wf_present)
        fprintf(stderr, "WHEEL FILL replay services=%lu steps=%lu consumed=%lu "
                        "of %lu record(s)\n",
                sl_wf_replayed, sl_wf_replay_steps,
                (unsigned long) (sl_wf_pos / SL_WF_RECSZ),
                (unsigned long) (sl_wf_len / SL_WF_RECSZ));
}

/* The cadence as it actually ran, for the report at exit: a replay that claims
 * to have serviced audio must be able to show how often. */
void sl_replay_audio_report(void);
void sl_replay_audio_report(void)
{
    if (!sl_vis_active()) return;
    fprintf(stderr, "REPLAY AUDIO services=%lu frames=%lu\n",
            sl_replay_aud_services, sl_replay_aud_frames);
}

void sl_vis_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_VIS open failed: %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    sl_vis_data = malloc(n);
    fread(sl_vis_data, 1, n, f);
    fclose(f);
    sl_vis_len = (unsigned) n;
    if (sl_vis_len >= 4) {
        u32 w0 = ((u32) sl_vis_data[0] << 24) | ((u32) sl_vis_data[1] << 16)
               | ((u32) sl_vis_data[2] << 8) | sl_vis_data[3];
        /* BOTH STAMPS ARE ACCEPTED, which is what keeps every stream recorded
         * before the newer one replaying exactly as it did. The two differ only
         * in what they say about the fill sidecar; the phase correction they
         * mark is identical. */
        if (w0 == SL_VIS_MAGIC || w0 == SL_VIS_MAGIC_V2) {
            sl_vis_data += 4;             /* phase already corrected at record */
            sl_vis_len  -= 4;
            sl_vis_stamped_in = 1;
            sl_vis_fill_required = (w0 == SL_VIS_MAGIC_V2);
            fprintf(stderr, "sightline native: VI target stream %s (%lu frames,"
                            " phase-corrected, %s)\n", path,
                    (unsigned long) (sl_vis_len / 4),
                    sl_vis_fill_required
                        ? "SVI2 - a wheel audio fill sidecar is required"
                        : "SVI1 - recorded before the fill sidecar existed");
            return;
        }
    }
    fprintf(stderr, "sightline native: VI target stream %s (%lu frames)\n",
            path, (unsigned long) (sl_vis_len / 4));
}

void sl_ticks_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    if (f == NULL) {
        fprintf(stderr, "sightline native: SL_TICKS open failed: %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0 || (sl_ticks_strict && (n == 0 || (n & 1) != 0))) {
        fprintf(stderr, "sightline native: incomplete exact tick sidecar: %s\n", path);
        fclose(f);
        exit(2);
    }
    sl_ticks_data = malloc(n);
    if ((n != 0 && sl_ticks_data == NULL) ||
        fread(sl_ticks_data, 1, n, f) != (size_t) n) {
        fprintf(stderr, "sightline native: tick stream read failed: %s\n", path);
        fclose(f);
        exit(2);
    }
    fclose(f);
    sl_ticks_len = (unsigned) n;
    fprintf(stderr, "sightline native: tick stream %s (%lu frames)\n", path, (unsigned long) (n / 2));
}

u32 sl_ticks_next(void)
{
    u32 t = 1;
    u32 target = 0;
    int have_target = 0;
    /* the boss pre-loop frame has no pump retrace behind it, leaving its
     * elapsed one VI short of the emulator's accounting; this runs inside
     * that frame, before the tick formula reads the clock */
    static int first_frame_done;
    if (!first_frame_done) {
        first_frame_done = 1;
        sl_count_extra += SL_CYCLES_PER_FRAME;
    }

    /* THE TARGET IS READ FIRST, because it carries TWO things and only one of
     * them used to be taken out of it: where the poll head must reach by the
     * end of this frame (below), and how many VIs this frame spans - which is
     * deltaFrames, the simulation's whole rate.
     *
     * MEASURED 2026-09-08, and it is why the hoist exists. Under a VI-target
     * stream the pump skips sl_vi_retrace_once entirely (see the
     * !sl_vis_active() guard in sl_pump), so sl_vi_elapsed is never
     * incremented and the else branch below returned its "no stream" fallback
     * of 1 on EVERY frame. osGetCount therefore advanced one VI per frame
     * whatever the recording did, updateFrameCounters got deltaFrames=1, and
     * currentFrameCounter - the clock every timer, animation and AI delay
     * derives from (frametiming.c:44-68) - ran at a rate the recording never
     * had. Replaying a native capture of Dam WITH its .vis diverged at exactly
     * the same camera sample as replaying it without one: the intro camera cut
     * at frame 345 in the recording and never cut at all in the replay.
     *
     * The delta is the honest source for it. sl_vis_record_frame writes the
     * ABSOLUTE VI index at each frame boundary, so target[i] - target[i-1] is
     * the VI count that frame spanned, by construction - the same number
     * sl_vi_elapsed would have held on the recording side. Measured on a
     * windowed re-record of the playtest Dam stream the deltas run 1..4
     * ({1:855, 2:641, 3:347, 4:155} over 2000 frames), so this is not a
     * constant being recovered.
     *
     * PRECEDENCE, and the corpus is untouched by it: an explicit SL_TICKS
     * stream still wins. Every emulator trace has one - nativediff.py
     * --extract-ticks writes the SL_TICKS file and the .vis together - so the
     * 119 streams in tools/trace/inputs take the branch they always took.
     * This fills in the case that had no answer: a stream with a .vis and no
     * .ticks, which is exactly what a NATIVE recording produces. */
    if (sl_vis_data != NULL && sl_vis_pos + 4 <= sl_vis_len) {
        target = ((u32) sl_vis_data[sl_vis_pos] << 24)
               | ((u32) sl_vis_data[sl_vis_pos + 1] << 16)
               | ((u32) sl_vis_data[sl_vis_pos + 2] << 8)
               |  (u32) sl_vis_data[sl_vis_pos + 3];
        sl_vis_pos += 4;
        have_target = 1;
        /* THIS FRAME'S VI SPAN, taken before the lag adjustment below moves
         * `target` for the poll head. The recorder writes the ABSOLUTE count
         * of sl_vi_retrace_once calls at each frame boundary
         * (sl_vis_record_frame, from sl_vi_advances, which sl_input_vi_advance
         * bumps exactly once per retrace), so this difference IS the number of
         * retraces the frame about to run spanned - catch-up retraces
         * included, because those went through the same counter. It is read at
         * the TOP of the frame and consumed at the frame's retrace position,
         * which is where the live retraces happened. */
        sl_vis_delta = target > sl_vis_aud_prev ? target - sl_vis_aud_prev : 0;
        /* THE RECORDER'S PHASE CORRECTION, GIVEN BACK ON THE FIRST FRAME. A
         * stamped stream stores sl_vi_advances MINUS TWO in every record
         * (sl_vis_record_frame), so while the deltas between records are the
         * true per-frame spans, the running total is two retraces short for
         * the whole stream and both of them belong to its opening. Measured
         * without this: 2736 services replayed against 2738 live retraces, and
         * the first sndGetPlayingState answer read 5 - the value a freshly
         * created handle carries (snd.c:722) - where live already read 1,
         * AL_PLAYING, because the handler that makes that transition
         * (snd.c:394) had run one audio frame earlier. Two services are one
         * audio frame, which is exactly the lag observed.
         *
         * Only for a stamped stream: the unstamped emulator streams are
         * written by a different producer that applies no such correction, so
         * adding anything there would invent retraces. */
        if (!sl_vis_aud_started) {
            sl_vis_aud_started = 1;
            if (sl_vis_stamped_in) sl_vis_delta += 2;
        }
        sl_vis_aud_prev = target;
    } else {
        /* PAST THE END OF THE RECORD THERE IS NO RECORDED CADENCE. The stream
         * is exhausted (or there is none), so the span is zero rather than the
         * previous frame's: a stale count would keep servicing audio off a
         * number the record stopped supplying, which is the one thing a
         * record-driven cadence must not do. The frames a replay runs past its
         * stream are already outside what it can reproduce. */
        sl_vis_delta = 0;
    }

    if (sl_ticks_data != NULL && sl_ticks_pos + 2 <= sl_ticks_len) {
        t = ((u32) sl_ticks_data[sl_ticks_pos] << 8) | sl_ticks_data[sl_ticks_pos + 1];
        sl_ticks_pos += 2;
        if (t == 0) t = 1;
    } else if (sl_ticks_strict) {
        fprintf(stderr, "sightline native: exact tick sidecar exhausted at frame %u\n",
                (unsigned) sl_frame);
        exit(2);
    } else if (have_target) {
        /* HELD BACK ONE FRAME, and that is not a fudge - it is where the two
         * numbers are written.
         *
         * sl_ticks_next runs at the TOP of a frame; sl_vis_record_frame runs at
         * that frame's BOUNDARY, after every VI the frame spanned. So the
         * target stored at index i is the VI count at the END of frame i,
         * which means target[i] - target[i-1] is the span of frame i as seen
         * from its end - and the value this function must return at the top of
         * frame i is the span of the frame that just finished.
         *
         * MEASURED with SL_TICK_DBG on a windowed re-record and its replay:
         * the recorder's own sequence opens t = 1,1,1,1,3,3,3,3,3,4,3,4 while
         * the undelayed delta produced 1,1,1,3,3,3,3,3,4,3,4,3 - the same
         * sequence one frame early. On the camera trace that read as a replay
         * that matched the recording exactly and led it by one sample forever,
         * which is a phase error wearing a divergence's clothes.
         *
         * The zero clamp covers the recorder's own phase correction, which
         * subtracts two from the opening boundaries and floors them at zero;
         * held back, those floors land on the frames whose true span was 1
         * anyway, so the reconstructed sequence matches the recorded one from
         * frame 0. */
        t = sl_vis_pending ? sl_vis_pending : 1;
        sl_vis_pending = target > sl_vis_prev ? target - sl_vis_prev : 0;
        sl_vis_prev = target;
    } else {
        /* NO RECORDED VI STREAM: the elapsed VIs are the ones that actually
         * happened, not a constant.
         *
         * This used to be a hardcoded 1, which made the deterministic clock
         * advance ONE VI per game frame however many retraces the frame
         * spanned. Measured against the cartridge over 600 VIs of steady
         * gameplay, anchored 120 VIs after mission_state reaches 1:
         *
         *   cartridge  currentFrameCounter +1.00 per VI   (deltaFrames
         *              histogram {1:108, 2:224, ...} - mostly two VIs a frame)
         *   native     currentFrameCounter +0.50 per VI   (600 over 1200
         *              retraces, exactly one per game frame)
         *
         * currentFrameCounter is the canonical simulation clock - every timer,
         * animation and AI delay derives from it (frametiming.c:44-68) - so at
         * half rate the whole simulation ran at half speed. The constant was
         * masked while the retrace itself ran at ~112 Hz, because two errors of
         * opposite sign roughly cancelled; pacing the retrace correctly
         * exposed it.
         *
         * Taking the real count reproduces the hardware definition rather than
         * approximating it, and it leaves the retrace rate and the audio
         * manager's cadence untouched - both are driven by the retrace, which
         * this does not move. */
        t = sl_vi_elapsed ? sl_vi_elapsed : 1;
    }
    sl_vi_elapsed = 0;
    /* per frame the clock has already moved twice - the pump's retrace
     * delivery and sl_frame_advance - so contribute t minus those two;
     * unsigned wrap handles the t==1 case (a net -1 VI) exactly */
    sl_count_extra += (t - 2) * SL_CYCLES_PER_FRAME;
    /* the scheduler ran joyPoll on every VI.  Poll (advance the stream,
     * then read) until the head reaches this frame's absolute VI target -
     * this runs before joyConsumeSamples in the frame, so the game's
     * consume window covers exactly the VIs the emulator's did, load VIs
     * and counter-rounding drift included.  The 20-sample ring wraps
     * exactly as on hardware. */
    if (have_target) {
        extern void joyPoll(void);
        /* On hardware the scheduler polls throughout the frame, so some of a
         * frame's VIs land AFTER the game's joyConsumeSamples - the game's
         * curlast therefore trails the newest polled sample.  The pump does
         * the whole batch at the frame boundary, before the consume, which
         * puts the game one frame ahead on analog stick values (measured:
         * emulator curlast=record 694 where native had 696 at fc 715).
         * SL_VIS_LAG holds the batch back by that many records.
         *
         * A STAMPED NATIVE STREAM IS READ ONE FRAME BACK. Live, a frame's
         * polls all happen in the retraces the pump runs AFTER that frame's
         * game work, so the game's consume in frame i sees exactly the polls
         * made by the end of frame i-1. The recorder writes, at the END of
         * each frame, that frame's poll count minus two (sl_vis_record_frame),
         * so the head that frame i must reach is record[i-1] + 2. Reading
         * record[i] instead - the frame's own end, minus two - agrees only
         * when the frame spans exactly two retraces, which is where the minus
         * two was calibrated; at one retrace a frame it trails live by one
         * record, at three it leads by one.
         *
         * MEASURED on a native Dam recording whose state capture matched its
         * replay record for record until tick 1802: the first press of a
         * fire burst sits at input record 1816; live had polled it by the end
         * of frame 1802 (record 1815, +2 = 1817) and consumed it in frame
         * 1803, which the capture shows as tick 1802 - the first tick that
         * differs. The replay's head reached it only in frame 1804 (record
         * 1817), and its consumed-sample log (SL_TRACE_DETAIL=-4) shows the
         * press first at tick 1803. Those frames spanned one retrace each.
         * An earlier press at record 1132, in two-retrace frames, was
         * consumed in the same frame on both sides and did not diverge.
         *
         * The opening frame has no previous record and keeps its own; the
         * unstamped emulator streams, produced at a different phase and
         * correct at lag 0, are untouched. */
        int move_frame_read = 0;
        if (sl_vis_stamped_in) {
            u32 raw = target;
            if (sl_vis_head_had) {
                target = sl_vis_head_prev + 2u;
                move_frame_read = 1;
            }
            sl_vis_head_prev = raw;
            sl_vis_head_had = 1;
        }
        if (target > sl_vis_lag)
            target -= sl_vis_lag;
        else
            target = 0;
        /* read-then-advance: VI i's poll latches record i, so after N
         * polls the last record seen is N-1 - the emulator's consume at
         * a frame whose counter first appears at sample i_k has seen
         * records through i_k - 1 exactly */
        while (sl_vi_polls < target) {
            joyPoll();
            sl_input_vi_advance();
            sl_vi_polls++;
        }
        /* The keyboard/mouse movement record this frame's game work reads
         * is the one after the pad head - see sl_move_publish_frame_read. The
         * action record rides the same publication and the same read, so it
         * moves with it rather than on a rule of its own. */
        if (move_frame_read && sl_vis_lag == 0u) {
            sl_move_publish_frame_read();
            sl_act_publish_frame_read();
        }
    }
    /* SL_TICK_DBG: the frame's simulation rate, beside the VI accounting it
     * comes from. deltaFrames IS the simulation clock (frametiming.c:44), so
     * "record and replay disagree" is answerable here in one diff rather than
     * inferred from where a camera ended up N frames later. */
    {
        static int dbg = -1;
        if (dbg < 0) { const char *e = getenv("SL_TICK_DBG");
                       dbg = (e != NULL && *e != '\0' && *e != '0'); }
        if (dbg)
            fprintf(stderr, "sl_tick: f%u t=%u vi=%u target=%u\n",
                    (unsigned) sl_frame, (unsigned) t,
                    (unsigned) sl_vi_advances,
                    have_target ? (unsigned) target : 0u);
    }
    sl_ticks_record(t);
    return t;
}

/* detail dump support for the state reader */
int sl_detail_active;
void sl_detail_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* ---- boot parameter env helpers (game-side native branches call these) -- */
long sl_env_s32(const char *name, long dflt)
{
    const char *v = getenv(name);
    return v ? strtol(v, NULL, 0) : dflt;
}

float sl_env_f32(const char *name, float dflt)
{
    const char *v = getenv(name);
    return v ? (float) atof(v) : dflt;
}
s32 osPfsInit(sl_OSMesgQueue *mq, void *pfs, s32 channel) { (void) mq; (void) pfs; (void) channel; return -1; }

/* data the OS layer references */
u64 osClockRate = 62500000;
s32 osTvType = 1;                              /* NTSC */
char osViModeTable[56 * 32];                   /* opaque mode blobs, never read natively */

/* entry configuration */
void sl_shim_configure(void)
{
    const char *n = getenv("SL_FRAMES");
    const char *v;
    {
        extern void sl_input_rate_report(void);
        atexit(sl_input_rate_report);
    }

    if (n) {
        sl_frame_limit = (u32) atoi(n);
        sl_frame_limit_set = 1;
    }
    if ((v = getenv("SL_FPS")) != NULL)
        sl_fps = atof(v);

    if ((v = getenv("SL_INPUT")) != NULL)
        sl_input_init(v);

    /* THE MOVEMENT SIDECAR, found the way .vis is meant to be: beside the
     * stream it belongs to. A live native session records `<run>/input` and
     * `<run>/input.move` together, so naming the one must not require naming
     * the other - a witness that needs two environment variables set correctly
     * is a witness that will arrive with one of them missing.
     *
     * An explicit SL_MOVE always wins, and a MISSING <input>.move is silent
     * and inert: streams recorded before this existed, and all 119 emulator
     * streams in tools/trace/inputs, replay byte-identically because
     * sl_move_data stays NULL. Only an explicitly named SL_MOVE that cannot be
     * opened is fatal, because that one was asked for. */
    if ((v = getenv("SL_MOVE")) != NULL) {
        sl_move_init(v);
    } else if ((v = getenv("SL_INPUT")) != NULL) {
        char side[512];
        FILE *probe;
        size_t vl = strlen(v);
        if (vl + 6 < sizeof side) {
            memcpy(side, v, vl);
            memcpy(side + vl, ".move", 6);
            probe = fopen(side, "rb");
            if (probe != NULL) { fclose(probe); sl_move_init(side); }
        }
    }
    /* THE ACTION SIDECAR, found the same way and for the same reason: a live
     * native session records `<run>/input`, `<run>/input.move` and
     * `<run>/input.act` together, so naming one must not require naming the
     * others. An explicit SL_ACT always wins and is fatal if it cannot be
     * opened, because it was asked for; a MISSING <input>.act is silent and
     * inert, which is what keeps every stream recorded before this file
     * existed replaying byte for byte. */
    if ((v = getenv("SL_ACT")) != NULL) {
        sl_act_init(v);
    } else if ((v = getenv("SL_INPUT")) != NULL) {
        char side[512];
        FILE *probe;
        size_t vl = strlen(v);
        if (vl + 5 < sizeof side) {
            memcpy(side, v, vl);
            memcpy(side + vl, ".act", 5);
            probe = fopen(side, "rb");
            if (probe != NULL) { fclose(probe); sl_act_init(side); }
        }
    }
    /* An optional absolute-pointer sidecar sits beside the same input stream.
     * Old recordings without it retain their original replay behavior. */
    if ((v = getenv("SL_POINTER")) != NULL) {
        sl_pointer_init(v);
    } else if ((v = getenv("SL_INPUT")) != NULL) {
        char side[512];
        FILE *probe;
        size_t vl = strlen(v);
        if (vl + 9 < sizeof side) {
            memcpy(side, v, vl);
            memcpy(side + vl, ".pointer", 9);
            probe = fopen(side, "rb");
            if (probe != NULL) { fclose(probe); sl_pointer_init(side); }
        }
    }
    /* The wheel's committed equips, found beside the same stream. Same three
     * rules as .move and .pointer: an explicit SL_WHEEL_LOG wins, a MISSING
     * <input>.wheel is silent and inert - a stream whose session never used
     * the wheel legitimately has none - and only a named SL_WHEEL_LOG that
     * cannot be opened is fatal, because that one was asked for. */
    if ((v = getenv("SL_WHEEL_LOG")) != NULL) {
        sl_wheel_log_init(v);
    } else if ((v = getenv("SL_INPUT")) != NULL) {
        char side[512];
        FILE *probe;
        size_t vl = strlen(v);
        if (vl + 7 < sizeof side) {
            memcpy(side, v, vl);
            memcpy(side + vl, ".wheel", 7);
            probe = fopen(side, "rb");
            if (probe != NULL) { fclose(probe); sl_wheel_log_init(side); }
        }
    }
    /* THE WHEEL-HOLD AUDIO FILL, found beside the same stream. Same three
     * rules as the sidecars above: an explicit SL_WFILL wins and is fatal if
     * it cannot be opened, because that one was asked for; a derived
     * <input>.wfill is used when it is there.
     *
     * WHAT AN ABSENT ONE MEANS IS NOT DECIDED HERE. It depends on whether the
     * recording declared one, the declaration is the VI stream's header word,
     * and that stream is loaded further down - so this block only records that
     * a lookup took place, and the verdict is taken with the other .vis/.wfill
     * coherence checks after sl_vis_init. A stream recorded since the fill
     * existed has a sidecar header even when the ring was never opened, so an
     * empty sidecar means "no fill happened" and a missing one means either
     * "recorded before this existed" or "the sidecar this recording promised is
     * not here", which are not the same answer. */
    if ((v = getenv("SL_WFILL")) != NULL) {
        sl_wf_init(v);
    } else if ((v = getenv("SL_INPUT")) != NULL) {
        char side[512];
        FILE *probe;
        size_t vl = strlen(v);
        /* THE WRITER'S BOUND, exactly: sl_wf_record_path derives the name
         * whenever the stream's bytes plus ".wfill" and its NUL fit the
         * buffer, so this must accept every name of that length too. A
         * stricter test here left a stream whose path was exactly at the
         * limit recorded with a sidecar (and an SVI2 stream declaring it) that
         * this lookup never found - refused as missing on replay. */
        if (vl + 7 <= sizeof side) {
            memcpy(side, v, vl);
            memcpy(side + vl, ".wfill", 7);
            probe = fopen(side, "rb");
            if (probe != NULL) { fclose(probe); sl_wf_init(side); }
        }
        if (!sl_wf_present) sl_wf_looked = 1;
    }
#ifdef SL_DEMO_BUILD
    /* DEMO POLICY: the save is the build's, not the environment's. See
     * sl_demo_save_path above for why this OVERRIDES rather than defaults -
     * play.ps1 always sets SL_EEPROM_RW to the player's real save, so
     * defaulting would still have written it. */
    (void) v;
    sl_eeprom_init_rw(sl_demo_save_path());
#else
    if ((v = getenv("SL_EEPROM")) != NULL)
        sl_eeprom_init(v);
    else if ((v = getenv("SL_EEPROM_RW")) != NULL)
        sl_eeprom_init_rw(v);
#endif

    /* runtime equivalents of the SL_DIRECT_BOOT_* build-time initialisers:
     * poked before mainproc runs, so the value is in place before the boot
     * check reads it - the same no-window property the initialisers have */
    if ((v = getenv("SL_TRACE_OUT")) != NULL)
        sl_trace_open(v);
    sl_trace_skip = 1;
    if ((v = getenv("SL_TICKS")) != NULL) {
        sl_ticks_init(v);
    } else if ((v = getenv("SL_INPUT")) != NULL) {
        char side[512];
        FILE *probe;
        size_t vl = strlen(v);
        if (vl + 7 < sizeof side) {
            memcpy(side, v, vl);
            memcpy(side + vl, ".ticks", 7);
            probe = fopen(side, "rb");
            if (probe != NULL) {
                fclose(probe);
                sl_ticks_strict = 1;
                sl_ticks_init(side);
            }
        }
    }
    /* THE VI-TARGET SIDECAR, found beside the stream exactly as .move is.
     *
     * The comment on the .move discovery above says it is "found the way .vis
     * is meant to be" - and .vis discovery did not exist. Tree-wide search for
     * a `.vis` suffix over src/ and tools/windows/ on 2026-09-08 came back with
     * this file's SL_VIS_RECORD block and nothing that looks one up: every
     * caller had to name SL_VIS by hand, and the two that do (tools/native/
     * fogflicker.sh, frozenframe.sh) point at a run directory. So a stream
     * copied out of a run and handed on arrived with its .move but not its
     * .vis, and replayed at whatever VI-per-frame cadence the replay happened
     * to run at instead of the one it was recorded at. Measured on the playtest
     * Dam sessions: recorded 1.22 VI/frame, headless replay 1.00, windowed
     * replay 1.90. Nothing in the recording survives that.
     *
     * Same three rules as .move: an explicit SL_VIS wins, a missing
     * <input>.vis is silent and inert - sl_vis_data stays NULL and the 119
     * emulator streams in tools/trace/inputs replay byte-identically, none of
     * them having a .vis beside it - and only a named SL_VIS that cannot be
     * opened is fatal, because that one was asked for. */
    if ((v = getenv("SL_VIS")) != NULL) {
        sl_vis_init(v);
    } else if ((v = getenv("SL_INPUT")) != NULL) {
        char side[512];
        FILE *probe;
        size_t vl = strlen(v);
        if (vl + 5 < sizeof side) {
            memcpy(side, v, vl);
            memcpy(side + vl, ".vis", 5);
            probe = fopen(side, "rb");
            if (probe != NULL) { fclose(probe); sl_vis_init(side); }
        }
    }
    /* A FILL SIDECAR NEEDS A RECORDED VI STREAM TO SIT IN. The fill is placed
     * inside a frame's retrace cadence, and that cadence comes from the .vis;
     * with no .vis the pump never reaches the replay branch at all, so every
     * record would go unconsumed. The unconsumed-records check at exit would
     * catch it eventually, but only after a whole run, and the cause would be
     * reported as "the replay ended early" rather than as the missing stream.
     * Checked here because the .wfill is loaded before the .vis. */
    if (sl_wf_present && sl_vis_data == NULL) {
        fprintf(stderr, "sightline native: a wheel audio fill sidecar was "
                        "loaded but there is no VI target stream - the fill is "
                        "placed inside a frame's recorded retrace cadence and "
                        "there is none to place it in\n");
        exit(2);
    }
    /* THE OTHER DIRECTION, and the reason the VI stream carries a version. A
     * recording whose VI stream says SVI2 was made by a recorder that was also
     * writing a fill sidecar; if none is in hand, the session's audio-only
     * services are not available to reissue and this run cannot be called a
     * reproduction of it. Refused before any claim of replay validity, for the
     * same reason every other fault in this sidecar is: a witness that quietly
     * reproduces something the session never did is worse than no witness.
     *
     * Three things reach this point with no sidecar loaded and are told apart
     * here rather than lumped together: a recorder that reported a failure (the
     * stream says SVI2, so exit 2); a native recording from before the sidecar
     * existed (SVI1, the warning below); and an emulator-derived trace (no
     * stamp, the same warning, and the corpus is untouched). */
    if (!sl_wf_present && sl_vis_fill_required) {
        fprintf(stderr, "sightline native: this recording's VI target stream "
                        "declares a wheel audio fill sidecar (SVI2) and none "
                        "was loaded - the session's audio-only services are "
                        "not in hand, so this replay cannot reproduce it. "
                        "Name one with SL_WFILL or put <stream>.wfill beside "
                        "the stream; if the recording reported a sidecar "
                        "failure, that run cannot be replayed exactly at "
                        "all\n");
        exit(2);
    }
    if (sl_wf_looked && !sl_wf_present && !sl_wf_announced) {
        sl_wf_announced = 1;
        fprintf(stderr, "sightline native: no wheel audio fill sidecar beside "
                        "this stream and its VI target stream does not declare "
                        "one (%s) - if the session held the weapon wheel open, "
                        "those audio services are NOT reproduced and sound "
                        "state will trail the recording\n",
                sl_vis_stamped_in
                    ? "SVI1: a native recording from before the fill existed"
                    : "unstamped: an emulator-derived trace, or a native "
                      "recording with no VI stream beside it");
    }
    if (sl_ticks_strict) {
        unsigned tick_frames = sl_ticks_len / 2;
        unsigned vis_frames = sl_vis_len / 4;
        if (sl_input_data == NULL || sl_move_data == NULL || sl_vis_data == NULL ||
            (sl_input_len & 3u) != 0 ||
            sl_move_len % SL_MOVE_RECSZ != 0 ||
            sl_move_len / SL_MOVE_RECSZ != sl_input_len / 4 ||
            (sl_vis_len & 3u) != 0 ||
            (tick_frames != vis_frames && tick_frames != vis_frames + 1u)) {
            fprintf(stderr, "sightline native: exact run sidecars are incomplete or mismatched"
                            " (ticks=%u vis=%u inputs=%u moves=%u)\n",
                    tick_frames, vis_frames, sl_input_len / 4,
                    sl_move_len / SL_MOVE_RECSZ);
            exit(2);
        }
    }
    if ((v = getenv("SL_VIS_LAG")) != NULL)
        sl_vis_lag = (u32) atoi(v);
    if ((v = getenv("SL_BOOT_ELAPSED_FRAMES")) != NULL)
        sl_boot_elapsed = (u32) atoi(v);
    if ((v = getenv("SL_TRACE_SKIP")) != NULL)
        sl_trace_skip = (u32) atoi(v);

    if ((v = getenv("SL_BOOT_LEVEL")) != NULL) {
        extern s32 g_StageNum;
        g_StageNum = (s32) strtol(v, NULL, 0);
        fprintf(stderr, "sightline native: direct boot level %s\n", v);
    }
    if ((v = getenv("SL_BOOT_DIFFICULTY")) != NULL) {
        extern s32 g_SelectedDifficulty;
        g_SelectedDifficulty = (s32) strtol(v, NULL, 0);
    }

    /* Registered unconditionally, so a run where the audio path was never
     * reached at all reports "no buffers were ever submitted" rather than
     * printing nothing and being mistaken for success. */
    {
        /* MEASURED 2026-09-02: this was gated behind SL_AUDIO_STATS while the
         * comment above claimed it was unconditional, so the silence detector
         * in sl_audio_report - including the explicit "OUTPUT IS DIGITAL
         * SILENCE" line - never fired on an ordinary run. That is exactly the
         * outcome the comment was written to prevent, and it is why a Windows
         * build that produces no audible sound could still be reported as
         * "audio passes on mechanism": device open, submits counted, and the
         * one check that would have contradicted it switched off. */
        void sl_audio_report(void);
        atexit(sl_audio_report);
        /* Beside it, and silent unless a recorded VI stream is driving this
         * run: a replay that serviced audio from the record says how often, so
         * the cadence is a measurement rather than a claim. */
        atexit(sl_replay_audio_report);
        /* The wheel-hold fill's own totals: what the live fill issued, or what
         * a replay reissued and how much of the sidecar it consumed. Silent on
         * a run that neither filled nor replayed one. */
        { void sl_wf_report(void); atexit(sl_wf_report); }
    }
}

/* ---- crash handler: MIPS-specific by nature; natively we have gdb -------- */
void crashInit(void)                       { }
void crashAppendChar(char c)               { (void) c; }
void *crashRenderFrame(void *gdl)          { return gdl; }

/* ---- the game heap ------------------------------------------------------
 * On the N64 the pool spans _bssSegmentEnd to a TLB block computed from the
 * boot stack - memory-map arithmetic with no native meaning (and the source
 * of the first native crash: a 4KB stub carved up as megabytes). Natively
 * the heap is an explicit allocation handed to the one caller.
 */
#ifdef _WIN32
/* Win32 has no mmap. The three fixed-address reservations below become
 * VirtualAlloc; see the notes at each site for what actually differs. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#define SL_HEAP_BYTES (16u * 1024u * 1024u)

void *sl_native_heap(u32 *size)
{
    static void *heap;
#if defined(_WIN64) && defined(SL_DIAG_HIGH_HEAP)
    /* DIAGNOSTIC ONLY: compiled only into a build that defines
     * SL_DIAG_HIGH_HEAP, and active only with SL_HEAP_HIGH=1. It places the
     * heap above 4 GB, so every path that still carries a heap address
     * through 32 bits loses its upper half and shows itself. A default build
     * does not contain this block. The placement is never silently lowered:
     * if no free range above 4 GB is found the process exits with status 7,
     * so a run that reports a high heap had one. */
    if (!heap) {
        const char *e = getenv("SL_HEAP_HIGH");
        if (e != NULL && e[0] == '1' && e[1] == '\0') {
            uintptr_t cursor = (uintptr_t) 0x200000000ull;
            const uintptr_t limit = (uintptr_t) 0x7ff000000000ull;
            while (cursor < limit && heap == NULL) {
                MEMORY_BASIC_INFORMATION region;
                uintptr_t end, candidate;
                if (VirtualQuery((const void *) cursor, &region, sizeof region) == 0)
                    break;
                end = (uintptr_t) region.BaseAddress + region.RegionSize;
                if (end <= cursor)
                    break;
                candidate = (cursor + 0xffffu) & ~(uintptr_t) 0xffffu;
                if (region.State == MEM_FREE && candidate <= end &&
                    end - candidate >= SL_HEAP_BYTES)
                    heap = VirtualAlloc((void *) candidate, SL_HEAP_BYTES,
                                        MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                cursor = end;
            }
            if (heap == NULL || (uintptr_t) heap <= (uintptr_t) 0xffffffffu) {
                fprintf(stderr, "sl_native_heap: SL_HEAP_HIGH=1 but no range above"
                        " 4 GB could be committed (err %lu)\n",
                        (unsigned long) GetLastError());
                exit(7);
            }
            fprintf(stderr, "sightline native: SL_HEAP_HIGH game heap %u MB at %p"
                    " (diagnostic placement above 4 GB)\n", SL_HEAP_BYTES >> 20, heap);
            SL_LOG("game heap: %u MB at %p (SL_HEAP_HIGH)\n", SL_HEAP_BYTES >> 20, heap);
        }
    }
#endif
    if (!heap) {
#ifdef _WIN32
        /* MAP_32BIT has no analogue and needs none: a 32-bit Win32 process
         * has no user address above 4GB to hand out in the first place.
         *
         * THE BASE IS LOAD-BEARING, and asking for NULL was B-066.
         *
         * A display-list operand is either a SEGMENTED address - segment
         * index in bits 24-27, 24-bit offset below - or a raw host pointer,
         * and the two are told apart by (a & 0xf0000000) == 0 meaning
         * "segmented" (sl_gfx_dl.c dl_operand). That test is only sound while
         * no host pointer has a zero top nibble, i.e. while the heap lives at
         * or above 0x10000000. Linux held that invariant by accident of its
         * allocator; VirtualAlloc(NULL) on this Windows host returned
         * 0x0f200000, INSIDE the segmented range, and the property silently
         * stopped being true.
         *
         * MEASURED consequence: the game hands gSPDisplayList raw heap
         * pointers like 0f222eb0, dl_operand read that as segment 15 + offset
         * 0x222eb0, resolved it against g_seg[15]=0f331070 to 0f553f20 - a
         * different, readable, ZERO-FILLED address in the same arena - and
         * the walker then ground through 100000 G_SPNOOPs to its guard limit.
         * Six of those per frame is 600000 of the 602042 commands walked, and
         * is why windowed Facility ran at 1-2 fps.
         *
         * So the heap is placed explicitly above the segmented range. The
         * fallback chain matters more than the specific value; if every
         * preferred base is unavailable we still start, but we say so, because
         * the ambiguity comes back and silence is what cost this the first
         * time.
         */
        {
            static const unsigned long prefer[] = {
                0x20000000ul, 0x30000000ul, 0x40000000ul, 0x10000000ul
            };
            unsigned i;
            for (i = 0; i < sizeof prefer / sizeof prefer[0] && heap == NULL; i++)
                heap = VirtualAlloc((void *) prefer[i], SL_HEAP_BYTES,
                                    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#ifdef _WIN64
            /* Until every display-list consumer accepts full-width host
             * operands, the native arena must stay in an unambiguous 32-bit
             * range. Find an actual free reservation there instead of letting
             * VirtualAlloc(NULL) sometimes select segment-looking addresses. */
            if (heap == NULL) {
                uintptr_t cursor = 0x10000000u;
                while (cursor < 0x80000000u && heap == NULL) {
                    MEMORY_BASIC_INFORMATION region;
                    uintptr_t end, candidate;
                    if (VirtualQuery((const void *)cursor, &region,
                                     sizeof region) == 0)
                        break;
                    end = (uintptr_t)region.BaseAddress + region.RegionSize;
                    if (end <= cursor)
                        break;
                    candidate = (cursor + 0xffffu) & ~(uintptr_t)0xffffu;
                    if (region.State == MEM_FREE && candidate >= (uintptr_t)region.BaseAddress &&
                        candidate <= end && end - candidate >= SL_HEAP_BYTES &&
                        candidate < 0x80000000u - SL_HEAP_BYTES)
                        heap = VirtualAlloc((void *)candidate, SL_HEAP_BYTES,
                                            MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                    cursor = end;
                }
            }
#else
            if (heap == NULL)
                heap = VirtualAlloc(NULL, SL_HEAP_BYTES,
                                    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#endif
        }
        /* SL_HEAP_NEIGHBOUR=1, evidence tooling: commit the 16 MB directly
         * after the heap and fill it with float words, as a later allocation
         * placed there would. A static object above 0x01000000 reads as
         * segment 1 into this range (sl_gfx_dl.c seg_reading_wins), so with
         * the range mapped the native rooms' matrices are read from it unless
         * the renderer refuses that reading. Off unless named. */
        {
            const char *e = getenv("SL_HEAP_NEIGHBOUR");
            if (e != NULL && *e == '1' && heap != NULL) {
                float *q = (float *) VirtualAlloc((char *) heap + SL_HEAP_BYTES, SL_HEAP_BYTES,
                                                  MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                unsigned k;
                if (q != NULL)
                    for (k = 0; k < SL_HEAP_BYTES / 4u; k++) q[k] = (float) (k % 13u) * 0.37f + 0.5f;
                fprintf(stderr, "sightline native: SL_HEAP_NEIGHBOUR - %s at %p\n",
                        q != NULL ? "committed 16 MB" : "could not commit", (void *) q);
            }
        }
        if (heap == NULL) {
            fprintf(stderr, "sl_native_heap: VirtualAlloc(%u) failed, err %lu\n",
                    SL_HEAP_BYTES, (unsigned long) GetLastError());
            exit(6);
        }
        if ((unsigned long) heap < 0x10000000ul)
            fprintf(stderr,
                    "*** sightline: game heap at %p is INSIDE the segmented-address"
                    " range.\n*** Display-list operands are ambiguous there and geometry"
                    " will be lost (B-066).\n", heap);
        fprintf(stderr, "sightline native: game heap %u MB at %p\n",
                SL_HEAP_BYTES >> 20, heap);
#else
        heap = mmap(0, SL_HEAP_BYTES, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
        if (heap == MAP_FAILED) { perror("sl_native_heap"); exit(6); }
#endif
        SL_LOG("game heap: %u MB at %p\n", SL_HEAP_BYTES >> 20, heap);
    }
    *size = SL_HEAP_BYTES;
    return heap;
}

/* ---- the cartridge pager -------------------------------------------------
 * GoldenEye demand-pages assets: pointers baked in ROM data target the
 * kseg2 TLB window (0xC0xxxxxx); touching an unmapped page faults, and the
 * exception handler loads rom[_gameSegmentRomStart + (vaddr & 0xFFE000)] in
 * 8KB pages (tlb_manage.c:264-266). Natively: the window is PROT_NONE and
 * the SIGSEGV pager performs the same decode against the ROM file.
 */
#define SL_TLB_WINDOW_BASE 0xC0000000u
#define SL_TLB_WINDOW_SIZE 0x01000000u
#define SL_TLB_PAGE        0x2000u

extern char _gameSegmentRomStart;   /* absolute: the segment's ROM offset */

void sl_pager_init(void)
{
#ifdef _WIN32
    /* MEASURED on Windows 11 x64, 32-bit process: without
     * IMAGE_FILE_LARGE_ADDRESS_AWARE the user VA ceiling is 0x7ffeffff and
     * this reservation fails with ERROR_INVALID_ADDRESS (487) - 0xC0000000 is
     * simply not addressable. Linked with -Wl,--large-address-aware the
     * ceiling becomes 0xfffeffff under WOW64 and the request returns the
     * requested base exactly. The check below is therefore load-bearing: it
     * is what catches a build that lost the link flag. */
    void *w = VirtualAlloc((void *) SL_TLB_WINDOW_BASE, SL_TLB_WINDOW_SIZE,
                           MEM_RESERVE, PAGE_NOACCESS);
    if (w != (void *) SL_TLB_WINDOW_BASE) {
        fprintf(stderr,
                "sl_pager_init: kseg2 window at %#x unavailable (got %p, "
                "err %lu).\n  A 32-bit Windows process reaches 0xC0000000 "
                "only when linked\n  --large-address-aware.\n",
                SL_TLB_WINDOW_BASE, w, (unsigned long) GetLastError());
        exit(7);
    }
#else
    void *w = mmap((void *) SL_TLB_WINDOW_BASE, SL_TLB_WINDOW_SIZE,
                   PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (w != (void *) SL_TLB_WINDOW_BASE) {
        perror("sl_pager_init: kseg2 window");
        exit(7);
    }
#endif
    SL_LOG("pager: kseg2 window at %p (%u MB)\n", w, SL_TLB_WINDOW_SIZE >> 20);
}

/* Is `addr` inside the window the pager above serves? The display-list
 * walker's readability probe (src/gfx/sl_gfx_dl.c mem_readable) needs this
 * fact and nothing else from here: INSIDE the window a reserved, not-yet-
 * committed page is readable, because the fault handler commits it and
 * fills it from the ROM; OUTSIDE the window a reserved page is a fault the
 * process does not survive. B-139. */
int sl_pager_covers(uintptr_t addr)
{
    return addr >= SL_TLB_WINDOW_BASE && addr < SL_TLB_WINDOW_BASE + SL_TLB_WINDOW_SIZE;
}

/* returns 1 if the fault was ours and was paged in */
int sl_pager_fault(unsigned long addr)
{
    unsigned long page;
    long rom_off;
    if (addr < SL_TLB_WINDOW_BASE || addr >= SL_TLB_WINDOW_BASE + SL_TLB_WINDOW_SIZE)
        return 0;
    if (!sl_rom) sl_rom_load();
    page = addr & ~(unsigned long)(SL_TLB_PAGE - 1);
    rom_off = (long)(unsigned long) &_gameSegmentRomStart + (long)(addr & 0xFFE000u);
#ifdef _WIN32
    /* Commit inside the reservation. VirtualAlloc(MEM_COMMIT) on an already
     * committed page is a documented no-op, which matches mprotect's
     * idempotence here. */
    if (VirtualAlloc((void *) page, SL_TLB_PAGE, MEM_COMMIT, PAGE_READWRITE) == NULL)
        return 0;
#else
    if (mprotect((void *) page, SL_TLB_PAGE, PROT_READ | PROT_WRITE) != 0)
        return 0;
#endif
    if (rom_off >= 0 && rom_off < sl_rom_size) {
        long n = sl_rom_size - rom_off;
        if (n > (long) SL_TLB_PAGE) n = SL_TLB_PAGE;
        memcpy((void *) page, sl_rom + rom_off, n);
    }
    SL_LOG("pager: 0x%lx <- rom+0x%lx\n", page, rom_off);
    return 1;
}

/* ---- big-endian header repair, layer 2 of T4 -----------------------------
 * DMA delivers ROM bytes verbatim; multi-byte header fields are big-endian.
 * The animation relocator (initanitable.c) is the single choke point where
 * every ModelAnimation header is touched once - it LE-read BE offsets, added
 * the heap base, and wrote back garbage. Swapping the header there, before
 * relocation, makes the native representation match what the code expects.
 * A seen-set guards against double swap (entries can appear in both tables
 * and arrive again through the modelSetAnimation funnel).  Keyed as a
 * bitmap over the permanent animation table (one bit per 0x40 header slot);
 * the old bounded array silently re-swapped entries past its cap, toggling
 * headers back to big-endian.
 */
static unsigned char *sl_anim_bitmap;
static unsigned sl_anim_base, sl_anim_limit;

void sl_anim_swap_region(void *base, unsigned size)
{
    sl_anim_base = (unsigned) base;
    sl_anim_limit = sl_anim_base + size;
    sl_anim_bitmap = calloc(size / 4 / 8 + 1, 1);   /* headers sit at arbitrary 4-byte offsets */
}

static u32 sl_bswap32(u32 v) { return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v & 0xFF00u) << 8) | (v << 24); }
static unsigned short sl_bswap16(unsigned short v) { return (unsigned short)((v >> 8) | (v << 8)); }

void sl_anim_header_swap(void *anim_)
{
    unsigned char *a = (unsigned char *) anim_;
    u32 *w; unsigned short *h; unsigned i;
    unsigned addr = (unsigned) anim_;
    unsigned bit;
    if (sl_anim_bitmap == NULL || addr < sl_anim_base || addr >= sl_anim_limit) {
        fprintf(stderr, "sightline native: anim header outside table @%p\n", anim_);
        exit(2);
    }
    bit = (addr - sl_anim_base) / 4;
    if (sl_anim_bitmap[bit >> 3] & (1u << (bit & 7)))
        return;
    sl_anim_bitmap[bit >> 3] |= (unsigned char) (1u << (bit & 7));
    /* The wire header is 0x14 bytes: s32 address@0; u16 frames@4; u8 u8;
     * bitDescriptors@8; u16@C; u16@E; bitStream@10.  The struct's
     * unk14..unk3C are never read from table entries (grep: only
     * unk04/06/07/0C/0E are consumed), and entries pack tighter than the
     * struct - sweeping 0x14..0x2C word-swapped the DESCRIPTOR blobs of
     * adjacent entries, which the byte-positional descriptor reader then
     * misparsed (Bond's body anim decoded root y=-915 instead of ~1087). */
    w = (u32 *)(a + 0x00); *w = sl_bswap32(*w);
    h = (unsigned short *)(a + 0x04); *h = sl_bswap16(*h);
    w = (u32 *)(a + 0x08); *w = sl_bswap32(*w);
    h = (unsigned short *)(a + 0x0C); *h = sl_bswap16(*h);
    h = (unsigned short *)(a + 0x0E); *h = sl_bswap16(*h);
    w = (u32 *)(a + 0x10); *w = sl_bswap32(*w);
    (void) i;
}

/* The host-clock boot seed.
 *
 * SOURCE, exactly: clock_gettime(CLOCK_REALTIME) folded to 32 bits as
 * tv_sec * 1000000000 + tv_nsec. Measured on this host rather than assumed -
 * clock_getres reports 1ns, and the smallest tick actually observed between
 * two successive reads is 10ns - so launches, which are hundreds of
 * milliseconds apart at the very best, land on uncorrelated values.
 *
 * Deliberately NOT an OS entropy API. We are reproducing a cartridge's boot
 * nondeterminism, not generating a secret; getrandom(2) and its equivalents
 * would buy portability work for no behavioural gain.
 *
 * It lives here, in src/platform, because it is a HOST fact. src/game must not
 * learn host APIs - that layering is what keeps the AI track shippable and the
 * server build headless (docs/project-rules.md, "Layering goal").
 *
 * osGetCount() ITSELF IS LEFT DETERMINISTIC. It is useful platform timing with
 * real other callers - frametiming.c, sched.c, speed_graph.c, usb.c - and
 * making the clock lie in order to fix the RNG would be a far larger change
 * than the defect warrants, with a much wider blast radius. Only the value
 * arriving at the game's seed call changes. */
static u32 sl_host_boot_seed(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (u32) ((unsigned long long) ts.tv_sec * 1000000000ull +
                  (unsigned long long) ts.tv_nsec);
}

/* WHO OWNS THE GAME RNG'S BOOT STATE.
 *
 * boss.c:389 does randomSetSeed(osGetCount()) - on the cartridge that is the
 * CPU cycle counter at boss start, so the whole chain a run gets is BOOT
 * TIMING. Real entropy, different every power-on. Every draw from the level
 * load onward hangs off it: the intro camera pick, the spawn look angle, AI
 * reaction timers.
 *
 * Natively, osGetCount() is the shim's DETERMINISTIC frame clock, so that
 * call is not entropy at all. Measured, facility, this build: osGetCount()
 * returns 1000000 at seed time on every launch (sl_frame is still 0), giving
 * g_randomSeed = 00000000000f4241 every time. That is why native replay has
 * been reproducible - not by design, but because an accident upstream of it
 * happened to be constant. This function is where that stops being an
 * accident and becomes a decision.
 *
 * The state, not the seed argument. randomSetSeed(x) stores (s64)(s32)x + 1,
 * so the argument is not recoverable from the state in general and the state
 * is what the next randomGetNext() consumes. SL_RNG_SEED is therefore the
 * 64-bit STATE, in hex - what to be holding, not what to be given.
 *
 * PRECEDENCE:
 *   AN EXPLICIT SEED (SL_RNG_SEED set) -> use it exactly. Replay, and
 *                                explicit tests.
 *   A REPLAY WITH NO RECORDED SEED (SL_INPUT, no SL_RNG_SEED) -> leave
 *                                boss.c's deterministic seed alone. This is
 *                                what keeps recordings made before the seed
 *                                was recorded replaying as they always did.
 *   AN ORDINARY LAUNCH        -> a host-clock seed, so boot varies the way
 *                                the cartridge's does.
 *
 * COMPATIBILITY WITH RECORDINGS THAT PREDATE THIS. A run directory captured
 * before the seed was recorded has no SL_RNG_SEED line in its env sidecar, and
 * nothing can reconstruct one - the state is not derivable from the frame
 * count or the input stream. Such a recording takes the second case above -
 * boss.c's deterministic seed, which is the seed it was recorded on. The
 * existing corpus therefore keeps replaying exactly as before; it is not
 * invalidated, and it is not silently re-interpreted either. That case is
 * why the ordinary-launch case tests SL_INPUT rather than simply randomising
 * whenever no seed was given: a replay must never be handed fresh entropy.
 *
 * The state is announced on stderr on EVERY native launch, not only when it
 * was forced. A run whose seed is not written down is a run that cannot be
 * asked about afterwards, and that is the whole failure this exists to end. */
/**
 * SEED= out of a stream's .spec sidecar, or NULL.
 *
 * Two shapes, because the repository has two: a captured run writes
 * `<run>/input.spec` beside `<run>/input`, and tools/trace/inputs holds
 * `<name>.spec` beside `<name>.input`. Both are tried, appended form first.
 *
 * Parsed by KEY, not by position - the existing sidecars are lines of
 * `LEVEL=... DIFFICULTY=... TOUGH=...` and a SEED= may sit anywhere in them,
 * so every file already in the tree stays valid and simply has no SEED= to
 * find. Nothing here fails the run: a missing or malformed sidecar returns
 * NULL and the caller falls through to the behaviour it always had.
 */
static const char *sl_seed_from_spec(const char *stream, char *out, size_t outsz)
{
    char path[600];
    char line[512];
    FILE *f = NULL;
    size_t n;
    int attempt;

    if (stream == NULL) return NULL;
    n = strlen(stream);
    if (n + 6 >= sizeof path) return NULL;

    for (attempt = 0; attempt < 2 && f == NULL; attempt++) {
        if (attempt == 0) {
            memcpy(path, stream, n);
            memcpy(path + n, ".spec", 6);
        } else {
            /* strip a trailing ".input" and try <base>.spec */
            if (n < 6 || strcmp(stream + n - 6, ".input") != 0) return NULL;
            memcpy(path, stream, n - 6);
            memcpy(path + n - 6, ".spec", 6);
        }
        f = fopen(path, "rb");
    }
    if (f == NULL) return NULL;

    while (fgets(line, sizeof line, f) != NULL) {
        char *k = line;
        while (*k != '\0') {
            if ((k == line || k[-1] == ' ' || k[-1] == '\t')
                && strncmp(k, "SEED=", 5) == 0) {
                size_t i = 0;
                k += 5;
                while (i + 1 < outsz && isxdigit((unsigned char) k[i])) {
                    out[i] = k[i];
                    i++;
                }
                out[i] = '\0';
                fclose(f);
                if (i == 0) return NULL;
                fprintf(stderr, "sightline native: seed %s from %s\n",
                        out, path);
                return out;
            }
            k++;
        }
    }
    fclose(f);
    return NULL;
}

void sl_rng_seed_override(void)
{
    extern u64 g_randomSeed;
    extern void randomSetSeed(u32);
    extern void sl_run_note_rng_seed(unsigned long long);
    const char *v = getenv("SL_RNG_SEED");
    const char *how = NULL;

    static char specbuf[32];

    if (v == NULL && getenv("SL_INPUT") != NULL) {
        /* THE SEED TRAVELS WITH THE STREAM. A stream is not replayable without
         * the RNG state it was recorded under - boss.c seeds at boss start and
         * the intro camera pick, the spawn look angle and every AI reaction
         * timer hang off it - and until 2026-09-08 that state lived only in the
         * run directory's `env` file. A stream copied out of a run and handed
         * on therefore arrived WITHOUT it and fell through to the boot default
         * below: it replayed cleanly, and it replayed a different run.
         *
         * So the sidecar is read here, in the two shapes the repository
         * actually has: `<stream>.spec` (what a captured run writes beside
         * `input`) and `<base>.spec` with a trailing `.input` stripped (what
         * tools/trace/inputs holds). An explicit SL_RNG_SEED still wins, and a
         * stream with no .spec - every one recorded before this existed -
         * keeps the deterministic boot default exactly as it did. */
        v = sl_seed_from_spec(getenv("SL_INPUT"), specbuf, sizeof specbuf);
        if (v != NULL)
            how = "SEED= from the stream's .spec sidecar";
    }

    if (v != NULL) {
        g_randomSeed = strtoull(v, NULL, 16);
        if (getenv("SL_RNG_SEED") != NULL)
            how = "explicit SL_RNG_SEED";
    } else if (getenv("SL_INPUT") != NULL) {
        how = "replay, NO recorded seed and no .spec sidecar"
              " - deterministic boot default, so this is NOT the recorded run";
    } else {
        /* Through the game's OWN randomSetSeed, unmodified - precisely what
         * the cartridge does with osGetCount(). The seeding algorithm,
         * randomGetNext and every consumer of them are untouched; the only
         * thing that changed is that the value handed to it is a real clock
         * again. */
        randomSetSeed(sl_host_boot_seed());
        how = "host clock";
    }
    fprintf(stderr, "sightline native: RNG state %016llx (%s)\n",
            (unsigned long long) g_randomSeed, how);
    if (v == NULL)
        fprintf(stderr, "sightline native: reproduce this run with "
                        "SL_RNG_SEED=%016llx\n",
                (unsigned long long) g_randomSeed);
    sl_run_note_rng_seed((unsigned long long) g_randomSeed);
}

/* fatal-error helper for game-side native code that cannot include host
 * stdio (the SDK include tree shadows the compiler headers) */
void sl_fatalf(const char *fmt, unsigned v)
{
    fprintf(stderr, fmt, v);
    exit(2);
}

/* The explicit tick boundary for frametiming.c's native branch.
 *
 * Deliberately does NOT pace. This is a tick boundary; the recv-pump is the
 * PRESENTATION boundary, and that is where a frame is actually shown, so
 * that is where the sleep belongs. Both sites bump sl_frame, which is why
 * the counter advances about twice per presented frame - pacing here as
 * well would sleep twice per frame and halve the rate.
 *
 * It does need the same limit rule as the pump, or a windowed run walks out
 * through this door at 1000 frames while the pump believes it is unlimited.
 */
/* B-112 / B-143. The native conservative portal-visibility policy's switch.
 * The policy itself lives in src/game/bg.c's portal VISOP cases (native
 * branches; the __sgi text is verbatim); this helper only answers the
 * toggle, the same seam idiom as sl_frame_advance for frametiming.c.
 *
 * DEFAULT OFF since B-143 (2026-09-17): the cartridge's aperture-rectangle
 * window is the rule, SL_PORTAL_WINDOW=1 opts back into B-112's full-view
 * window. B-112 was shipped on 2026-09-10 against a native-only symptom - a
 * skyline that popped as cliff rooms left the visible packet - measured while
 * the RDP scissor was still ignored (B-101), so the geometry that "vanished"
 * was geometry the cartridge never draws: on hardware those rooms are
 * confined by the scissor to their portal window, a few dozen pixels. With
 * the scissor applied (sl_gfx_dl.c, B-143) the pop is invisible by
 * construction, and the full-view window's own cost is what the playtest
 * reported at Dam mark 20260916-232914/mark-001: room 1's authored sliver
 * quad across the sky and a fully-fogged wedge cut into the ridge, both
 * absent on the cartridge. Paired at three Dam poses (that mark, and two
 * room-123 skyline views) - the cartridge rule with the scissor matches the
 * cartridge at all three; the B-112 window matches at none of the poses
 * where the two differ. docs/backlog.md B-143. */
int sl_portal_conservative(void)
{
    static int on = -1;
    if (on < 0) { const char *v = getenv("SL_PORTAL_WINDOW");
                  on = (v != NULL && *v == '1' && v[1] == '\0'); }
    return on;
}

void sl_frame_advance(void)
{
#ifdef SL_ALHEAP_TRACE
    sl_fadv_calls++;
#endif
    sl_frame++;
    if (!sl_frame_limit_set && sl_gfx_active())
        sl_frame_limit = 0;
    if (sl_frame_limit != 0 && sl_frame >= sl_frame_limit) {
        fprintf(stderr, "sightline native: survived %u frames\n", sl_frame);
        /* THE SAME THREE STEPS IN THE SAME ORDER AS THE PUMP'S TWO EXITS:
         * stamp the recording complete, then run the checks that can exit
         * nonzero. The stamp must come first, or a sidecar check's refusal
         * would leave a perfectly good recording marked incomplete; the
         * atexit registration made at the recorder's open covers this exit
         * too, and the explicit call is here for that ordering and is
         * idempotent.
         *
         * MEASURED, AND WHY THIS IS BELT AND BRACES: no run observed takes
         * this exit. With a frame budget set, the pump's own limit is reached
         * first and the run leaves through the pump - tried at budgets of 2,
         * 8, 40 and 600 pumped frames, every one of which printed the pump's
         * message rather than this one. The checks are here because a path
         * that is unreached today is still a path, and the cost of carrying
         * them is three calls that return at once. */
        { extern void sl_wf_record_finish(void); sl_wf_record_finish(); }
        /* Unapplied records mean the replay did not reproduce its recording -
         * the fill sidecar's check and the wheel-action one, in that order and
         * last, because both exit nonzero rather than returning. */
        { extern void sl_wf_finish(void); sl_wf_finish(); }
        sl_wheel_log_finish();
        exit(0);
    }
}
