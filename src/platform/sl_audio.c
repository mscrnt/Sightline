/* SDL2 audio device behind the three osAi* entry points.
 *
 * This is a thin transport, deliberately: it takes PCM that something else
 * produced and pushes it at a DAC. It never generates a sample of its own.
 * If the buffers handed to sl_audio_submit are zeros, this file plays silence
 * and sl_audio_report says so - that distinction is the whole point of the
 * statistics below, because a healthy callback count proves nothing.
 *
 * It does apply ONE thing of its own: the MASTER VOLUME, a scalar gain of at
 * most 1 on the finished block, at the last seam before SDL - after the
 * recorder tap and after the statistics, so what is recorded and what is
 * reported as produced are independent of it. sl_audio.h states the boundary;
 * the player's MUSIC and EFFECTS volumes are not here at all, they are save
 * fields that reach the audio command stream.
 *
 * Gating: a device is opened only when a real window is up, or SL_AUDIO=1
 * forces one. Headless trace replay therefore opens NO device, services no
 * callbacks, and cannot perturb the sim.
 */
#ifndef __sgi
#include "sl_audio.h"
#include "sl_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include <time.h>

int sl_gfx_active(void);

static SDL_AudioDeviceID g_dev;
static int   g_open;
static int   g_tried;
static unsigned int g_rate = 22050;
static int g_output_convert;         /* opt-in game rate -> 48000 Hz output */
static unsigned long long g_output_in_frames, g_output_converted_frames;
static unsigned long long g_output_out_frames;
static unsigned long long g_output_invalid_blocks;
static double g_output_expected_frames;
static FILE *g_dump;
static int   g_swap;               /* submitted PCM is big-endian */
static unsigned int g_obt_freq, g_obt_chans, g_obt_bps;   /* the DEVICE's format */

/* measurement - see sl_audio_report */
static unsigned long long g_submits;      /* osAiSetNextBuffer calls */
static unsigned long long g_bytes;        /* bytes handed over */
static unsigned long long g_frames;       /* stereo sample frames */
static unsigned long long g_nonzero;      /* samples != 0 */
static unsigned long long g_sumsq;        /* for RMS */
static int   g_peak;
static unsigned long long g_silent_blocks;
static unsigned long long g_blocks;

/* ---- HOST PLAYBACK, which is a different question from the above ---------
 *
 * Everything above measures what the game PRODUCED, at the submit call. None
 * of it can see the other half of a delay or dropout complaint, because a
 * device that accepts every byte and drains them late looks identical there.
 * The fields below describe the SDL device and the host endpoint instead.
 *
 * MEASURED on a captured 319 s session that reported severe delay and local
 * crackling, from its own AUDIOLAT table (queued bytes over the device byte
 * rate), by window:
 *
 *   wall 1-9 s    produced/wall 1.0000   consumed/wall 0.9937   queue 0.23->0.28
 *   wall 9-20 s   produced/wall 1.0000   consumed/wall 0.9716   queue 0.28->0.60
 *   wall 22-200 s produced/wall 1.0001   consumed/wall 0.9999   queue 0.14->0.17
 *   wall 220-240s produced/wall 1.0000   consumed/wall 0.9849   queue 0.20->0.49
 *   wall 240-319s produced/wall 1.0000   consumed/wall 0.9994   queue 0.46->0.50
 *
 * Production tracked wall time to four decimal places throughout, so the
 * growth was not the game running fast: in two bounded episodes the DEVICE
 * consumed 1.5% and 2.8% less than its own nominal byte rate, in per-second
 * steps of 0.045-0.071 s - one to two 1024-frame device buffers each. Nothing
 * in this path ever returns that latency, because production is clocked to the
 * simulation and so can never outrun the DAC to catch up. Each missed device
 * period is therefore both a candidate audible glitch AND a permanent addition
 * to the standing delay.
 *
 * Which component missed the period is NOT determined by any of this, and the
 * counters exist so that it can be: the driver and endpoint were not recorded
 * at all, and SDL_QueueAudio's return value was discarded.
 *
 * WHAT THE QUEUE COUNTERS BELOW CAN AND CANNOT SEE. They are sampled at a game
 * submit, roughly thirty times a second, and the device drains asynchronously
 * between those samples. So an empty SDL queue AT A SUBMIT does not establish
 * that the hardware ran out or that anything was heard: the device's current
 * buffer - one period, 0.0464 s on the host measured above - may well have
 * covered the gap, and a gap shorter than the interval between two samples can
 * pass unseen entirely. The names say what is measured and nothing more:
 * g_empty_at_submit is "the queue was empty when we looked", and
 * g_below_period is a CUSHION WARNING - less than one device buffer was left
 * in reserve - not a count of playback glitches. Neither is evidence of cause.
 */
static const char *g_drv;                     /* SDL audio driver in force */
static char  g_devname[128];                  /* the output device opened */
static unsigned long long g_q_fail;           /* SDL_QueueAudio refusals */
static char  g_q_fail_err[160];               /* ...and the first reason given */
static unsigned long long g_empty_at_submit;  /* queue was empty when sampled */
static unsigned long long g_below_period;     /* ...under one device buffer */
static unsigned long long g_sampled;          /* submits the two were taken at */
static int g_audible_live;                    /* an audible block has reached SDL */
static unsigned int g_q_min = 0xffffffffu;    /* audible-phase extremes, bytes */
static unsigned int g_q_max, g_q_last;
static unsigned int g_dev_buf_bytes;          /* one device buffer, app format */
static unsigned long long g_prime_clears, g_prime_dropped;
static unsigned long long g_onset_trimmed;
static unsigned int g_onset_before, g_onset_after;
static unsigned long long g_cap_drops, g_cap_dropped;
/* BYTES ADDED TO THE DEVICE QUEUE, which is NOT g_bytes and the difference is
 * load-bearing. g_bytes counts the PCM THE GAME PRODUCED, at the submit call
 * and before the host stage; the rate correction then adds or removes frames,
 * the gain scales them, and a refused block never reaches the queue at all.
 * So the queue identity
 *
 *     queued = (bytes added to the queue) - (bytes the device consumed)
 *
 * cannot be closed with g_bytes: over a window it is wrong by the correction's
 * net, up to the ppm cap (3500 ppm = 0.35 per cent), which is the same order as
 * the clock differences this file exists to measure. This counter is what the
 * queue actually received - incremented only when the sink TOOK the bytes, and
 * reduced by a prime trim, which removes queued bytes without the device having
 * played them - so the identity closes exactly and a consumption figure derived
 * from it is a measurement rather than an estimate. */
static unsigned long long g_dev_in;

/* ---- THE START-UP PRE-ROLL ----------------------------------------------
 *
 * WHAT IT FIXES, measured on a 335 s real-WASAPI session
 * (build/diag/r031-evidence). The device was started the instant it opened,
 * with NOTHING queued, and the game then fed it in ~0.0333 s blocks at real
 * time - so the reserve ahead of the device sat around one block and never
 * climbed to the rate loop's 0.1161 s target by itself. The only mechanism
 * that could raise it was the rate correction, which is bounded at 1500 ppm,
 * i.e. 1.5 ms of queue per second: from the 0.066 s measured at wall 1.00 s
 * that is 33 s of filling, and the run's own figure for reaching the target
 * was 37.5 s. 1124 of its 2339 saturated blocks were spent on that fill, and
 * 394 of the first 555 sampled submits had under one device period in reserve,
 * every one of them inside the first 20.31 s.
 *
 * So the queue was not drifting and nothing was dropping - qfail 0,
 * cap_drops 0 - it simply STARTED at the wrong depth and took half a minute
 * to be walked up to the depth it was meant to hold. Filling it at the
 * correction's cap is the slowest tool available for the job; starting at the
 * target needs no correction at all.
 *
 * HOW: the device is opened PAUSED - SDL_OpenAudioDevice's own initial state,
 * so this is the ABSENCE of the unpause call rather than an extra one - and
 * started once the queue first reaches the threshold. Nothing is dropped,
 * nothing is inserted, and no silence is manufactured: the bytes that make up
 * the reserve are the game's own, in order, and the first sample the device
 * consumes is still the first sample the game produced.
 *
 * WHY IT CANNOT CLICK, by construction and not by judgement. A paused queue
 * device consumes none of what is queued, so the only discontinuity it could
 * introduce is at the moment the device starts - and the rule below ends the
 * pre-roll on the first submit that carries a NON-ZERO sample, whatever the
 * queue depth. The pre-roll can therefore only ever hold while every byte
 * queued is a zero, which is the same construction the pre-audible queue
 * bound uses. Measured on the same session: the raw dump's first non-zero
 * sample is at byte 119062, i.e. 1.3501 s and 40.5 blocks of leading digital
 * silence, and the run's own silent-block count is 40 of 10050 - so the 40
 * are exactly the leading ones. Reaching a 0.1161 s threshold takes about 4
 * blocks, which leaves about 1.22 s of margin on that run.
 *
 * WHAT IT DOES NOT CHANGE:
 *   - STEADY-STATE LATENCY. The threshold is the rate loop's own target,
 *     which is the depth the loop holds the queue at anyway. Reaching it at
 *     wall ~0.15 s instead of 37.5 s moves no steady-state figure.
 *   - THE RAW DUMP. audio.s16 is written in sl_audio_submit before the host
 *     stage is reached at all, so no pre-roll decision can alter a byte of it.
 *   - A RUN WITH NO DEVICE, and the offline fixtures. With no device open
 *     there is nothing to pause.
 *   - THE LEGACY PATH. The threshold defaults to the rate loop's target and
 *     the loop reports no target when it is off, so with SL_AUDIO_RATE=0 the
 *     pre-roll is inert and the device is started at open exactly as before.
 *     SL_AUDIO_PREROLL names a threshold in seconds regardless, and 0
 *     disables it.
 */
static int g_preroll;                         /* 1 = the device is held paused */
static unsigned int g_preroll_bytes;          /* the threshold, device bytes */
static unsigned long long g_preroll_submits;  /* submits it held across */
static unsigned int g_preroll_started_at;     /* queue depth when it released */
static const char *g_preroll_why = "not armed";

/* ---- THE MASTER VOLUME, and what reached the device ---------------------
 *
 * The figures above measure what the GAME produced, at the submit call. With
 * a host output gain in the path that is no longer the same question as what
 * the DEVICE was sent, so the output side is measured separately: a silent
 * master and a silent game are different faults and a run archive has to be
 * able to tell them apart. These counters cover the bytes actually queued,
 * after the byte order and after the gain. sl_audio.h states the boundary. */
static unsigned long long g_out_nonzero, g_out_samples, g_out_sumsq;
static int g_out_peak, g_out_last_peak;

/* Defined below windows.h; declared here because the device opens above it. */
static void sl_audio_log_identity(void);
static unsigned int sl_audio_device_byte_rate(void);

/* the AI's own deterministic queue - see sl_audio_ai_retrace below */
static unsigned int       g_ai_rate = 22050;
/* DOUBLE BUFFERED, two entries, because that is what the hardware is:
 * include/PR/rcp.h:607 - "The address and length registers are double
 * buffered; that is, they can be written twice before becoming full." */
#define SL_AI_QUEUE 2
static unsigned int       g_ai_q[SL_AI_QUEUE]; /* bytes still owed, per entry */
static int                g_ai_qn;             /* entries occupied */
static unsigned long long g_ai_rem;       /* sub-byte remainder, so none is lost */
/* Counted, not assumed. A refusal means the game handed the DAC a buffer it
 * could not take and dropped it (the game ignores the -1, audi.c:894); an
 * underrun means the DAC ran dry, which audi.c:1002 treats as the error
 * condition "ai out of samples". Both are reported by sl_audio_report. */
unsigned long sl_ai_refused, sl_ai_underruns, sl_ai_submits;

/* HOW MANY TIMES THE DAC'S DRAIN SERVICE RAN, which is the only thing in this
 * file that can say whether the PRODUCER was running at all.
 *
 * sl_audio_ai_retrace is called once per vertical retrace and nowhere else
 * (src/platform/sl_ultra_shim.c:1780 on the live retrace, :1117 in the
 * wheel-hold fill, :4830 on the replay cadence), and the game's audio frames
 * are produced from that same retrace - alAudioFrame is reached from
 * sl_audio_step, which the retrace drives, and osAiSetNextBuffer is what
 * arrives here as a submit. So this counter and the submit stream are two
 * readings of ONE thread's progress.
 *
 * WHAT THAT BUYS, and it is the question an inter-submit gap cannot answer on
 * its own: a long gap with this counter ADVANCING means the producer ran and
 * had nothing to hand over, while a long gap with it STILL means the thread
 * never reached the retrace - a blocked frame. The second is what a stage load
 * on the game thread looks like, and before this field the two were
 * indistinguishable in an archive. It is one increment per retrace and is read
 * once per submit. */
static unsigned long long g_ai_drains;

static int sl_audio_wanted(void)
{
    const char *v = getenv("SL_AUDIO");
    if (v != NULL)
        return strcmp(v, "0") != 0;
    /* default: follow the window. No window -> trace replay -> stay silent. */
    return sl_gfx_active();
}

/* ASCII case-insensitive comparisons, which is all the endpoint names need.
 * Equality is tried before containment, so a name that is also a substring of
 * a longer one can still be asked for exactly. */
static int sl_audio_name_eq(const char *a, const char *b)
{
    size_t i;

    if (a == NULL || b == NULL)
        return 0;
    for (i = 0; a[i] != 0 && b[i] != 0; i++) {
        int x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
        if (x != y)
            return 0;
    }
    return a[i] == 0 && b[i] == 0;
}

/* BOUNDED BY LENGTH, not by the terminator turning up in time.
 *
 * The earlier form walked `hay[i + j]` while `needle[j]` was non-zero and
 * relied on the mismatch at hay's NUL to stop it. MEASURED: it does stop
 * there. With the name placed so its NUL is the last byte of a committed page
 * and the next page inaccessible, a request longer than the name, and one
 * longer than the remaining suffix, both returned without faulting - because
 * case folding can never map a non-zero request byte onto 0, so the compare
 * always fails at the terminator.
 *
 * That is a correct conclusion resting on an argument about the fold, two
 * loops away from the access. Both lengths are now taken up front and the
 * outer loop stops while a whole request still fits, so the access is bounded
 * where it is made and a later change to the folding cannot turn it into an
 * overread. */
static int sl_audio_name_has(const char *hay, const char *needle)
{
    size_t hn, nn, i, j;

    if (hay == NULL || needle == NULL || *needle == 0)
        return 0;
    hn = strlen(hay);
    nn = strlen(needle);
    if (nn > hn)
        return 0;
    for (i = 0; i + nn <= hn; i++) {
        for (j = 0; j < nn; j++) {
            int a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
            if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
            if (a != b) break;
        }
        if (j == nn)
            return 1;
    }
    return 0;
}

/* The resolution step of SL_AUDIO_DEVICE, separated from the enumeration and
 * the logging so that both of its refusals can be driven from a fixed device
 * list. Declared in sl_audio.h; see that comment for the contract. An exact
 * match is not also counted as a containment match, so *exact and *part
 * partition the candidates. */
int sl_audio_resolve_device(const char *want, int n, sl_audio_name_fn name_of,
                            int *exact, int *part)
{
    int i, e = 0, p = 0, pick_e = -1, pick_p = -1;

    *exact = 0;
    *part = 0;
    if (want == NULL || *want == 0 || name_of == NULL)
        return -1;
    for (i = 0; i < n; i++) {
        const char *nm = name_of(i, 0);

        if (sl_audio_name_eq(nm, want)) {
            e++;
            pick_e = i;
        } else if (sl_audio_name_has(nm, want)) {
            p++;
            pick_p = i;
        }
    }
    *exact = e;
    *part = p;
    if (e == 1)
        return pick_e;               /* an exact name, and only one of them */
    if (e == 0 && p == 1)
        return pick_p;               /* one fragment match and no exact one */
    return -1;                       /* nothing answered, or several did */
}

/* WHICH BACKEND AND WHICH ENDPOINT, recorded rather than assumed.
 *
 * SDL picks the backend itself (wasapi first on Windows, with directsound,
 * winmm, disk and dummy behind it) and the endpoint from the system default.
 * Neither was in the log, so a delay or dropout report could not be attributed
 * to a backend or an output device at all - and on Windows those are exactly
 * the two things that differ between one machine and another.
 *
 * The backend stays SDL's own choice. SDL reads SDL_AUDIODRIVER itself, which
 * is the documented way to select one, so selecting it here as well would only
 * add a second control over the same thing. SL_AUDIO_DEVICE selects the
 * ENDPOINT, which SDL has no environment control for; unset, the default
 * endpoint is used exactly as before and this function's only effect is the
 * logging above.
 *
 * SELECTION IS UNAMBIGUOUS OR IT REFUSES, and that is the whole point of the
 * control. A request is resolved by exact name first, then by containment, and
 * it is honoured only when EXACTLY ONE endpoint answers. The first-match rule
 * this replaced would silently measure a different endpoint than the one asked
 * for whenever a query was not unique - on the host measured here, "NVIDIA
 * High Definition Audio" appears in two names - which is the one failure a
 * device A/B cannot survive, because the log would name the right endpoint
 * while the audio went somewhere else.
 *
 * FAILING CLOSED MEANS NO DEVICE, not a different device. On zero or multiple
 * matches no endpoint is opened at all: the run continues silently, exactly as
 * it does when audio is disabled, and says so loudly with the candidate list.
 * Opening the default instead would hand back the quiet wrong answer the rule
 * exists to prevent; exiting the process would turn a diagnostic typo into a
 * lost session on someone else's machine. Returns -1 to refuse.
 */
static int sl_audio_pick_device(const char **out)
{
    const char *want = getenv("SL_AUDIO_DEVICE");
    int n, i, exact = 0, part = 0, pick = -1;

    *out = NULL;
    g_drv = SDL_GetCurrentAudioDriver();
    n = SDL_GetNumAudioDevices(0);
    fprintf(stderr, "sightline audio: driver \"%s\", %d output device(s)%s\n",
            g_drv ? g_drv : "(none)", n,
            n < 0 ? " (the driver cannot enumerate them)" : "");
    for (i = 0; i < n && i < 16; i++) {
        const char *nm = SDL_GetAudioDeviceName(i, 0);
        const char *mark = "";

        if (want != NULL && *want != 0) {
            if (sl_audio_name_eq(nm, want))      mark = "  <- SL_AUDIO_DEVICE (exact)";
            else if (sl_audio_name_has(nm, want)) mark = "  <- SL_AUDIO_DEVICE (contains)";
        }
        fprintf(stderr, "sightline audio:   output %d \"%s\"%s\n", i,
                nm ? nm : "(unnamed)", mark);
    }
#if SDL_VERSION_ATLEAST(2, 24, 0)
    /* The endpoint's OWN format. The game asks for 22047 Hz and SDL honours it
     * by inserting a converter, so the obtained spec below says nothing about
     * the rate the hardware runs at or the ratio being resampled. */
    {
        char *dn = NULL;
        SDL_AudioSpec ds;

        memset(&ds, 0, sizeof ds);
        if (SDL_GetDefaultAudioInfo(&dn, &ds, 0) == 0) {
            fprintf(stderr, "sightline audio: default endpoint \"%s\" native "
                            "%d Hz %d ch format %#x buffer %u frame(s)\n",
                    dn ? dn : "(unnamed)", ds.freq, ds.channels,
                    (unsigned) ds.format, (unsigned) ds.samples);
            SDL_free(dn);
        } else {
            fprintf(stderr, "sightline audio: default endpoint not reported: %s\n",
                    SDL_GetError());
        }
    }
#endif
    if (want == NULL || *want == 0)
        return 0;                     /* unchanged: SDL's default endpoint */

    pick = sl_audio_resolve_device(want, n, SDL_GetAudioDeviceName,
                                   &exact, &part);
    if (pick >= 0) {
        *out = SDL_GetAudioDeviceName(pick, 0);
        fprintf(stderr, "sightline audio: SL_AUDIO_DEVICE matched output %d, "
                        "uniquely and %s\n", pick,
                exact == 1 ? "by exact name" : "by name fragment");
        return 0;
    }
    fprintf(stderr, "*** sightline audio: SL_AUDIO_DEVICE is AMBIGUOUS or "
                    "UNMATCHED - %d exact and %d fragment match(es) among %d "
                    "enumerated output(s).\n"
                    "*** REFUSING to open any device, because opening a "
                    "different one would measure the wrong endpoint while the "
                    "log named the right one.\n"
                    "*** This run has NO AUDIO. Give a name that matches "
                    "exactly one of the outputs listed above, or unset "
                    "SL_AUDIO_DEVICE for the system default.\n",
            exact, part, n);
    return -1;
}

static void sl_audio_open(unsigned int rate)
{
    SDL_AudioSpec want, got;
    const char *d;
    const char *sel;
    const char *output_rate;
    SDL_version v;

    if (g_tried)
        return;
    g_tried = 1;

    if (!sl_audio_wanted()) {
        fprintf(stderr, "sightline audio: disabled (no window, SL_AUDIO unset)\n");
        return;
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "sightline audio: SDL_InitSubSystem failed: %s\n", SDL_GetError());
        return;
    }
    sl_audio_log_identity();
    SDL_GetVersion(&v);
    fprintf(stderr, "sightline audio: SDL %u.%u.%u (%s), built against %u.%u.%u\n",
            v.major, v.minor, v.patch, SDL_GetRevision(),
            (unsigned) SDL_MAJOR_VERSION, (unsigned) SDL_MINOR_VERSION,
            (unsigned) SDL_PATCHLEVEL);
    if (sl_audio_pick_device(&sel) != 0)
        return;                       /* refused: g_open stays 0, run is silent */

    memset(&want, 0, sizeof want);
    output_rate = getenv("SL_AUDIO_OUTPUT_RATE");
    /* Request 48 kHz for ordinary launches. The source mixer and recordings
     * stay at the console rate; only the host output is converted. Keep the
     * original rate as an explicit diagnostic control and as the fallback
     * when a device refuses 48 kHz. */
    want.freq     = output_rate != NULL && strcmp(output_rate, "22047") == 0
                    ? (int) rate : 48000;
    want.format   = AUDIO_S16SYS;
    want.channels = 2;
    /* The game hands over audio in video-frame-sized blocks. At 22047 Hz a
     * 1024-frame device buffer is 46 ms; at 48000 Hz it is 21 ms. The actual
     * size and period are logged from the obtained device spec below. */
    want.samples  = 1024;
    want.callback = NULL;             /* queue-driven: SDL_QueueAudio */

    g_dev = SDL_OpenAudioDevice(sel, 0, &want, &got, 0);
    if (g_dev == 0 && want.freq != (int) rate) {
        fprintf(stderr, "sightline audio: 48000 Hz output unavailable (%s); "
                        "retrying at %u Hz\n", SDL_GetError(), rate);
        want.freq = (int) rate;
        g_dev = SDL_OpenAudioDevice(sel, 0, &want, &got, 0);
    }
    if (g_dev == 0) {
        fprintf(stderr, "sightline audio: SDL_OpenAudioDevice(%s) failed: %s\n",
                sel ? sel : "default", SDL_GetError());
        return;
    }
    g_output_convert = got.freq != (int) rate;
    strncpy(g_devname, sel ? sel : "(system default)", sizeof g_devname - 1);
    g_open = 1;
    g_rate = (unsigned int) got.freq;
    /* THE OBTAINED FORMAT, not the requested one. Queued BYTES only become a
     * latency once divided by the device's real byte rate, and SDL is free to
     * grant a different rate, channel count or sample width than was asked
     * for. Deriving the divisor from `want` would report a latency the device
     * does not have. */
    g_obt_freq  = (unsigned int) got.freq;
    g_obt_chans = (unsigned int) got.channels;
    g_obt_bps   = (unsigned int) (SDL_AUDIO_BITSIZE(got.format) / 8);
    g_dev_buf_bytes = (unsigned int) got.size;
    /* THE DEVICE IS LEFT PAUSED HERE, which is the state SDL_OpenAudioDevice
     * already put it in - the unpause that used to be on this line has moved
     * to sl_audio_preroll_tick, which starts it once the reserve is deep
     * enough or the first audible sample arrives, whichever comes first. See
     * THE START-UP PRE-ROLL above for why and for what it cannot change.
     *
     * The threshold is resolved at the FIRST SUBMIT, not here, because it
     * defaults to the rate loop's own target and the loop is not necessarily
     * configured yet at open. Until then nothing has been queued, so a paused
     * device and a running device with an empty queue are the same silence. */
    g_preroll = 1;
    g_preroll_why = "armed at open, threshold not yet resolved";
    fprintf(stderr, "sightline audio: device open %u Hz %d ch, %u-frame buffer\n",
            g_rate, got.channels, (unsigned) got.samples);
    fprintf(stderr, "HOSTOUTPUT source_hz=%u output_hz=%u conversion=%d "
                    "requested=%s\n", rate, g_rate, g_output_convert,
            output_rate != NULL ? output_rate : "(default)");
    /* The requested spec alongside the granted one, and the granted buffer in
     * BYTES and SECONDS: one device period is the unit a starvation shows up
     * in, so a log that does not state it cannot be read afterwards. */
    {
        unsigned int obr = sl_audio_device_byte_rate();

        fprintf(stderr, "sightline audio: requested %d Hz %d ch format %#x %u frame(s); "
                        "obtained %d Hz %d ch format %#x %u frame(s) = %u B = %.4f s "
                        "on device \"%s\" via \"%s\"\n",
                want.freq, want.channels, (unsigned) want.format,
                (unsigned) want.samples,
                got.freq, got.channels, (unsigned) got.format, (unsigned) got.samples,
                g_dev_buf_bytes,
                obr != 0 ? (double) g_dev_buf_bytes / (double) obr : 0.0,
                g_devname, g_drv ? g_drv : "(none)");
    }
    (void) d;
}

/* Deliberately independent of whether a DEVICE opened: the dump is the
 * measurement path, and the thing most worth measuring is what the game
 * produces on a box with no working DAC. Tying it to the device meant a
 * headless run silently wrote no file while every counter still moved. */
static void sl_audio_dump_open(void)
{
    static int tried;
    const char *d;

    if (tried)
        return;
    tried = 1;
    if ((d = getenv("SL_AUDIO_DUMP")) == NULL)
        return;
    g_dump = fopen(d, "wb");
    fprintf(stderr, "sightline audio: dumping raw s16 stereo to %s (%s)\n",
            d, g_dump ? "open" : "FAILED");
}

/* THE RATE THE DAC ACTUALLY RUNS AT, computed exactly as libultra computes it
 * (src/libultra/io/aisetfreq.c): the DAC period is a 14-bit divider off the
 * video clock, so the achieved rate is osViClock/dacRate and NOT the rate that
 * was asked for. For GoldenEye's OUTPUT_RATE of 22050 the divider is 2208 and
 * the DAC runs at 22047 Hz - which is also what parallel_n64 reports once the
 * game has configured the AI (docs/doc-routing.json, audio-music-sfx).
 *
 * Two things this fixes, and the second matters more than the first:
 *
 *   - the drain rate was the REQUESTED 22050, so the model drained 0.2 bytes
 *     per retrace faster than the hardware;
 *   - the RETURN value was `g_open ? g_rate : rate`, the rate SDL happened to
 *     grant. The game assigns it to alconf->outputRate and sizes g_FrameSize
 *     from it (audi.c:426-428), so the host's audio device could reach the
 *     simulation and change the emitted command stream. A host that granted
 *     48000 would have produced a different g_FrameSize and a different stream.
 *     Phase 0's rule is that real time and host state never reach the sim; this
 *     was a hole in it. The value is now a pure function of osViClock and the
 *     requested rate, identical with or without a device. */
unsigned int sl_audio_set_frequency(unsigned int rate)
{
    /* osViClock itself is NOT linked natively - build.sh compiles
     * src/libultrare/audio but not src/libultrare/io - so the constant is
     * spelled out with its source rather than declared extern. This build is
     * NTSC (REFRESH_NTSC), and src/libultrare/io/vi.c:11 sets
     * osViClock = VI_NTSC_CLOCK, which include/PR/rcp.h:599 gives as 48681812. */
    const unsigned int vi_clock = 48681812u;     /* VI_NTSC_CLOCK */
    unsigned int req = rate ? rate : 22050;
    unsigned int dac, achieved;

    /* libultra: f = osViClock/frequency + 0.5; dacRate = (int) f; */
    dac = (unsigned int) ((double) vi_clock / (double) req + 0.5);
    if (dac < 132u) dac = 132u;                  /* AI_MIN_DAC_RATE */
    achieved = vi_clock / dac;

    /* THE SUBMITTED PCM IS BIG-ENDIAN, and that is measured on console bytes
     * rather than assumed. The buffer the game hands osAiSetNextBuffer is the
     * audio arena region the RSP wrote, and the cartridge capture's own RDRAM
     * settles its order: read as big-endian s16 the console's output block is
     * a waveform (lag-1 autocorrelation r=+0.99 at audioFrame 301 of
     * /tmp/sl-acmd4/all.bin); read host-order it is full-scale noise
     * (r=+0.18, peak 32768 = the -32768 that a swapped low byte produces).
     * The native arena holds the same bytes - acmdreplay scores 435/435
     * frames byte-exact against that capture - so it is big-endian too.
     *
     * SDL wants AUDIO_S16SYS, i.e. host order, so the swap is REQUIRED on the
     * way to the device. It used to be opt-in behind SL_AUDIO_BE, which meant
     * a correct arena reached the DAC byte-swapped: the loudest possible
     * wrong answer, and one that sounds like a broken decoder rather than
     * like a transport bug. SL_AUDIO_BE=0 is now the control that restores
     * the old behaviour.
     *
     * The measurement counters below are deliberately taken in the SAME order
     * the device sees, so peak/RMS/nonzero describe the audio rather than its
     * transport. */
    { const char *p = getenv("SL_AUDIO_BE"); g_swap = !(p && *p == '0'); }
    g_ai_rate = achieved;
    sl_audio_dump_open();
    /* The console DAC consumes the achieved divider rate, not the requested
     * rate. Keep the host playback clock aligned with the same PCM stream;
     * 22050 versus 22047 alone drifts by about half a second per hour. */
    sl_audio_open(achieved);
    return achieved;
}

/* ---- the audio ARENA -----------------------------------------------------
 *
 * DERIVED, not chosen. The ACMD stream carries buffer addresses in its command
 * words, and the acceptance criterion is that those words match the
 * cartridge's. Three measurements settle what that requires:
 *
 *  1. The cartridge sets up the segment machinery and never uses it: all 2175
 *     SEGMENT commands in the facility capture are (segment 0, base 0), so
 *     segaddr is the identity and the operand IS a physical address. There is
 *     no base to absorb a difference.
 *  2. The cartridge's audio heap is at physical 0x002c7ca0, length 0x2e000
 *     (= MUSIC_ALLOCATION_BYTES), read from its own RDRAM at g_musicHeap
 *     (0x80063710, build/u/ge007.u.map:10692). Every RSP-addressed operand in
 *     the capture lies inside that extent.
 *  3. So the operands are 24-bit-clean as a CONSEQUENCE of the heap being
 *     below 4 MB, not as a separate property to engineer.
 *
 * Hence: put the native audio heap at the cartridge's own physical address.
 *
 * IT ALSO FIXES A SECOND DEFECT, and that is why one change covers both.
 * Native audio addresses appeared to come from two disjoint regions (operand
 * top bytes 0xf6 and 0x16). They do not. Every buffer involved is
 * alHeapAlloc'd from this one heap - f->state and f->lstate at
 * libultrare/audio/drvrNew.c:237-238, the codebook inside the bank. The
 * difference is only which macro converts the pointer at emit time: three
 * sites use K0_TO_PHYS (load.c:69, 461, 465), which is ((x)&0x1FFFFFFF)
 * (include/PR/R4300.h:55), while the rest use osVirtualToPhysical, which is
 * the identity natively (sl_ultra_shim.c:672). On the N64 that mask is right -
 * KSEG0 0x802c7ca0 becomes physical 0x002c7ca0. On a host pointer it is
 * destructive: 0xf6bbf294 becomes 0x16bbf294. Once the heap really is at
 * 0x002c7ca0 every pointer into it is already below 0x20000000, so K0_TO_PHYS
 * is the identity on them and the mangling disappears on its own. The two
 * "regions" were always one region.
 *
 * The memory POOL is deliberately left alone. music.c still makes its
 * mempAllocBytesInBank call and simply does not use the result for the heap,
 * so every other allocation keeps the address it had. The trace gate is
 * load-bearing on anything that moves allocations, and this keeps that surface
 * at zero.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#define SL_AUDIO_ARENA_BASE 0x002c7ca0u   /* cartridge g_musicHeap, physical */
#define SL_AUDIO_ARENA_STATIC_BYTES 0x2E000u  /* == MUSIC_ALLOCATION_BYTES */
#ifdef _WIN32
#define SL_ARENA_FAILED ((void *) 0)
#else
#define SL_ARENA_FAILED MAP_FAILED
#endif

/* WHICH MODULES WERE LOADED - AS A HINT, NOT AS AN IDENTITY.
 *
 * A captured run archive is only evidence about a build if the build can be
 * tied to it, and the archive this path was written for carried nothing at
 * all: no executable hash, no SDL2 path, no module version, so "which binary
 * was this" could only be inferred from where the ROM happened to live.
 *
 * Path, size and last-write time narrow that down. They DO NOT IDENTIFY a
 * binary, and nothing here should be read as if they did: two different builds
 * can share all three, size collides trivially, and a last-write time is
 * copied by an ordinary file copy and is settable at will. They are useful for
 * saying "this does not look like the released file" and useless for saying
 * "this is the released file".
 *
 * The only thing that establishes the latter is a content hash of the file on
 * the machine that produced the run, compared against the published checksum.
 * That is a one-line command for whoever holds the machine and is asked for
 * explicitly in the diagnostic recipe; it is deliberately NOT done here,
 * because hashing several megabytes of two modules on the boot path costs real
 * time on the very frame budget this code is meant to leave alone, and it
 * would answer a question the run log cannot verify anyway. */
#ifdef _WIN32
/* THE PATH WITHOUT THE ACCOUNT NAME. These lines get pasted into reports, and
 * what a reader needs from them is WHICH COPY ran - a portable folder, an
 * installed folder, a build tree - not whose profile it sits under. A path
 * inside the user profile is printed with that prefix replaced by the variable
 * it came from; everything after it, which is the part that distinguishes one
 * copy from another, is left exactly as it is. */
static const char *sl_audio_tidy_path(const char *p, char *buf, size_t cap)
{
    const char *home = getenv("USERPROFILE");
    size_t i;

    if (home == NULL || *home == 0 || p == NULL)
        return p;
    for (i = 0; home[i] != 0; i++) {
        int a = p[i], b = home[i];
        if (a == 0)
            return p;
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a == '/') a = '\\';
        if (b == '/') b = '\\';
        if (a != b)
            return p;
    }
    if (snprintf(buf, cap, "%%USERPROFILE%%%s", p + i) < 0)
        return p;
    return buf;
}
#endif

static void sl_audio_log_identity(void)
{
#ifdef _WIN32
    static const char *const mods[2] = { NULL, "SDL2.dll" };
    static int done;
    char path[MAX_PATH];
    char shown[MAX_PATH + 16];
    WIN32_FILE_ATTRIBUTE_DATA fa;
    SYSTEMTIME st;
    HMODULE h;
    int i;

    if (done)
        return;
    done = 1;
    for (i = 0; i < 2; i++) {
        h = mods[i] == NULL ? GetModuleHandleA(NULL) : GetModuleHandleA(mods[i]);
        if (h == NULL || GetModuleFileNameA(h, path, sizeof path) == 0)
            continue;
        if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fa) ||
            !FileTimeToSystemTime(&fa.ftLastWriteTime, &st)) {
            fprintf(stderr, "sightline audio: module hint %s "
                            "(size/time unavailable)\n",
                    sl_audio_tidy_path(path, shown, sizeof shown));
            continue;
        }
        fprintf(stderr, "sightline audio: module hint %s size %lu "
                        "mtime %04u-%02u-%02uT%02u:%02u:%02uZ "
                        "(NOT an identity - hash the file to establish that)\n",
                sl_audio_tidy_path(path, shown, sizeof shown),
                (unsigned long) fa.nFileSizeLow,
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    }
#endif
}

static int g_arena_live;        /* an arena is in force (below 0x20000000) */
static int g_arena_cartridge;   /* ...and it is at the cartridge's own base,
                                 * so operands equal the cartridge's too */

int sl_audio_arena_live(void) { return g_arena_live; }
int sl_audio_arena_at_cartridge_base(void) { return g_arena_cartridge; }

void *sl_audio_arena(unsigned int len)
{
    static void *arena;
    unsigned long want = SL_AUDIO_ARENA_BASE;
    unsigned long page = want & ~0xFFFUL;
    unsigned long span = ((want - page) + len + 0xFFFUL) & ~0xFFFUL;
    void *m;
#ifndef _WIN32
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#endif

    if (arena != 0)
        return arena;
#ifdef _WIN32
    /* Win32 reserves at 64KB granularity, not page granularity. */
    page = want & ~0xFFFFUL;
    span = ((want - page) + len + 0xFFFUL) & ~0xFFFUL;
    m = VirtualAlloc((void *) page, span, MEM_RESERVE | MEM_COMMIT,
                     PAGE_READWRITE);
    if (m == (void *) page) {
        g_arena_cartridge = 1;
        g_arena_live = 1;
        arena = (void *) (unsigned long) want;
        fprintf(stderr, "sightline audio: arena at %#lx len %#x "
                        "(cartridge g_musicHeap placement)\n", want, len);
        return arena;
    }
    if (m != 0) { VirtualFree(m, 0, MEM_RELEASE); m = 0; }

    /* THE CARTRIDGE BASE IS NOT AVAILABLE ON WINDOWS, and that is a property
     * of the process layout rather than of this code.
     *
     * MEASURED 2026-09-02 inside the game process itself (a bare i686 process
     * does NOT reproduce it, which is why it has to be measured here): at
     * main() entry 0x002c0000 already carries AllocationBase 0x00200000,
     * State MEM_RESERVE, Type MEM_PRIVATE, RegionSize 0x75000, and
     * VirtualAlloc on it returns ERROR_INVALID_ADDRESS (487). It is claimed
     * before main() runs, so there is no ordering fix from inside the program;
     * reserving earlier was tried at main() entry and refused identically.
     *
     * SEPARATE THE TWO THINGS THE CARTRIDGE BASE WAS BUYING, because only one
     * of them is required for audio to exist:
     *
     *   PARITY      operands equal to the ones the cartridge emitted. Needs
     *               exactly 0x002c7ca0. Windows cannot supply it. This is a
     *               comparison convenience, not a runtime requirement.
     *   CORRECTNESS the operands the audio path emits must survive BOTH
     *               truncations they meet on the way to the interpreter, so
     *               that they land in the same address domain as the dram_lo
     *               the interpreter resolves against (sl_ultra_shim.c:256,
     *               dram_lo = the host audio-heap base):
     *
     *                 K0_TO_PHYS, ((u32)(x)&0x1FFFFFFF), applied by the voice
     *                 path (libultrare/audio/load.c:69,461,465) while the rest
     *                 of the path uses the natively-identity
     *                 osVirtualToPhysical.  Identity iff addr < 0x20000000.
     *
     *                 segaddr, s->seg[(w1>>24)&15] + (w1 & 0xFFFFFF)
     *                 (sl_acmd.c:427), applied to every DRAM operand the RSP
     *                 resolves - LOADADPCM among them.  Every segment base the
     *                 census measured is 0, so this is the identity iff the
     *                 operand is 24-BIT CLEAN, i.e. addr < 0x01000000.
     *
     *               The second bound is the tighter one and it is the whole
     *               requirement: an arena entirely below 0x01000000 satisfies
     *               both at once. This is the same property sl_audio.c's own
     *               derivation recorded above - "the operands are 24-bit-clean
     *               as a CONSEQUENCE of the heap being below 4 MB" - restated
     *               as the constraint to solve for rather than an observation
     *               about the cartridge.
     *
     * Correctness is satisfiable on Windows even though parity is not, so the
     * arena is placed at a fixed 24-bit-clean base instead of being abandoned.
     * Abandoning it is what silenced Windows audio: the fallback pool pointer
     * moved above 0x20000000 when B-066 placed the game heap at 0x20000000,
     * K0_TO_PHYS then stripped that bit from every voice-path operand, and
     * phys() rejected each one as below dram_lo - LOADADPCM faulting on
     * command 5 of every task, so no task ever decoded a sample and every
     * submitted block was digital silence.
     *
     * MEASURED, and it is why the bound is 0x01000000 and not 0x20000000: an
     * arena at 0x10000000 clears K0_TO_PHYS but NOT segaddr, which reads the
     * 0x10 top byte as a segment index and resolves 0x10007730 to seg[0] +
     * 0x7730 = 0x7730. That run still faulted at LOADADPCM command 5, with
     * the operand now inside the printed window - the domain error moves
     * rather than disappearing. Only the 24-bit-clean placement removes it.
     *
     * THE ALLOCATOR CANNOT SUPPLY 24-BIT-CLEAN MEMORY ON THIS HOST, measured
     * rather than assumed, and that is what selects the mechanism below.
     * Walking every region under 16 MB at main() entry and again at audio-init
     * time gives the same answer both times: the largest FREE block is 0xf000
     * at 0x00021000, and 0x2e000 is needed. The low 16 MB is the image plus
     * the loader's and CRT's own private reservations, all of them claimed
     * before main() runs. Reserving earlier does not help - it was tried at
     * main() entry and refused identically - and neither does moving the image
     * out of the way: relinking at --image-base=0x30000000 freed 0x400000
     * upward and the process heap had taken the whole of it before main(),
     * leaving the largest free block still 0xf000. A runtime reservation
     * cannot win a race that is already over when the program starts.
     *
     * So the arena is not requested from the allocator at all: it is STATIC
     * STORAGE INSIDE THE IMAGE, which the loader maps before any heap exists
     * and therefore cannot lose the race. It is pinned to .data rather than
     * left in .bss deliberately. With the default 0x00400000 image base .data
     * begins at 0x0057b000 and is a few hundred KB long, so every object in it
     * is 24-bit clean no matter how the objects are ordered; .bss begins at
     * 0x005d5000 but runs 0xe77c54 bytes, past 0x01000000, so a .bss placement
     * would depend on link order for its correctness. The cost is 0x2e000 of
     * zeros on disk, which is the price of the guarantee.
     *
     * The bound is still CHECKED at runtime and still fails loudly, because a
     * future image base or section layout could invalidate the reasoning above
     * and this must not degrade back into silence that has to be rediscovered.
     *
     * The base shares the cartridge base's zero top nibble by necessity -
     * 24-bit-clean and nonzero-top-nibble cannot both hold - which is exactly
     * the property the accepted build ran with, because audio buffers never
     * reach dl_operand and so never meet B-066's test. */
    {
        static unsigned char g_arena_storage[SL_AUDIO_ARENA_STATIC_BYTES]
            __attribute__((section(".data")));
        unsigned long b = (unsigned long) (void *) g_arena_storage;

        span = (len + 0xFFFUL) & ~0xFFFUL;
        if (len <= sizeof g_arena_storage && b + len <= 0x01000000ul) {
            g_arena_live = 1;
            arena = (void *) g_arena_storage;
            fprintf(stderr,
                    "sightline audio: arena at %p len %#x (24-bit-clean static "
                    "placement; the cartridge base %#lx was refused)\n"
                    "sightline audio: address operands will NOT equal the "
                    "cartridge's - audio is correct, operand PARITY is not "
                    "claimed.\n",
                    arena, len, want);
            return arena;
        }
        fprintf(stderr,
                "*** sightline audio: static arena at %#lx len %#x is NOT "
                "24-bit clean (needs end <= %#lx).\n", b, len, 0x01000000ul);
    }
    if (m != 0) { VirtualFree(m, 0, MEM_RELEASE); m = 0; }
#else
#ifdef MAP_FIXED_NOREPLACE
    flags |= MAP_FIXED_NOREPLACE;       /* refuse to clobber an existing map */
#else
    flags |= MAP_FIXED;
#endif
    m = mmap((void *) page, span, PROT_READ | PROT_WRITE, flags, -1, 0);
    if (m != SL_ARENA_FAILED && m == (void *) page) {
        g_arena_cartridge = 1;
        g_arena_live = 1;
        arena = (void *) (unsigned long) want;
        fprintf(stderr, "sightline audio: arena at %#lx len %#x "
                        "(cartridge g_musicHeap placement)\n", want, len);
        return arena;
    }
#endif
    /* Loud, and NOT fatal: this is an environment limit, not an unsupported
     * semantic. The run continues on the pool pointer - but that pointer is
     * not 24-bit clean, so segaddr and K0_TO_PHYS between them mangle every
     * audio operand and the result is silence. Say so rather than leaving it
     * to be rediscovered. */
#ifdef _WIN32
    fprintf(stderr,
            "*** sightline audio: could NOT reserve a 24-bit-clean audio "
            "arena below %#lx.\n"
            "*** Audio operands will be mangled by segaddr/K0_TO_PHYS and "
            "audio will be SILENT.\n", 0x01000000ul);
#else
    if (m != SL_ARENA_FAILED && m != (void *) page)
        munmap(m, span);
    fprintf(stderr,
            "*** sightline audio: could NOT map the audio arena at %#lx.\n"
            "*** Address operands will NOT match the cartridge. Check\n"
            "*** vm.mmap_min_addr (needs < %#lx; it is the only reason\n"
            "*** this fails on a normal system).\n", want, want);
#endif
    return 0;
}

/* ---- the AI's clock ------------------------------------------------------
 *
 * osAiGetLength reports the bytes the DAC has not drained yet, and the audio
 * manager sizes EVERY frame from it:
 *
 *     info->frameSamples = ((g_FrameSize - (osAiGetLength() >> 2))
 *                           + 16 + EXTRA_SAMPLES) & ~0xf;      audi.c
 *
 * with Rare's own comment above it: "this will vary slightly frame to frame,
 * must recalculate every frame". It is how the audio frame stays locked to the
 * video field despite jitter.
 *
 * This used to return a constant 0 with no device open, and 0 does not mean
 * "unknown" - it means the DAC is empty, so the manager asked for its LARGEST
 * frame every single time and the recalculation was vacuous. Measured against
 * the cartridge at the same audio frame, that is where the first
 * address-independent difference in the command stream appeared: a CLEARBUFF
 * count of 0x120 where the cartridge emitted 0xa0.
 *
 * Two things it must NOT be:
 *   - SDL_GetQueuedAudioSize. Real time, host-dependent, and dependent on
 *     whether a device opened at all. The command stream has to be
 *     reproducible - byte-identity of the emitted stream is the acceptance
 *     criterion for this track - so host queue depth cannot reach the sim.
 *     Phase 0's rule that real time never reaches the simulation covers this
 *     exactly.
 *   - a constant. See above.
 *
 * So the AI is modelled off the SAME fixed-step clock as everything else: a
 * FIFO that gains whatever osAiSetNextBuffer hands it and loses exactly one
 * retrace worth of samples per retrace. The drain rate is the game's own
 * arithmetic rather than a fitted number - the DAC consumes `rate` stereo
 * samples a second at 4 bytes each, over the MAYBE_FRAME_RATE (60) retraces a
 * second that amCreateAudioManager itself divides by - i.e. rate*4/60 bytes a
 * retrace, with the remainder accumulated so no fraction is dropped.
 *
 * At 22050 that is 1470 bytes a retrace, so 2940 bytes = 735 stereo samples
 * per audio frame against a g_FrameSize of 736. The one-sample surplus is
 * precisely the drift the varying frameSamples exists to absorb, and the model
 * is self-correcting because of it: the FIFO fills, frameSamples drops, the
 * FIFO drains. It was not tuned to produce that - it falls out of the rate.
 *
 * The SDL device stays a pure downstream consumer and is never consulted here.
 */
void sl_audio_ai_retrace(void)
{
    unsigned long long d;

    g_ai_drains++;
    g_ai_rem += (unsigned long long) g_ai_rate * 4ULL;
    d = g_ai_rem / 60ULL;
    g_ai_rem -= d * 60ULL;

    /* Drain the HEAD entry first and carry the remainder into the next, which
     * is what a queue of transfers does; the previous model kept one running
     * total and so could not distinguish "one buffer nearly done" from "two
     * buffers outstanding". Running dry is the condition audi.c calls "ai out
     * of samples", so it is counted rather than silently clamped. */
    while (d > 0 && g_ai_qn > 0) {
        unsigned int head = g_ai_q[0];
        if ((unsigned long long) head > d) { g_ai_q[0] = head - (unsigned int) d; d = 0; }
        else {
            int i;
            d -= head;
            for (i = 1; i < g_ai_qn; i++) g_ai_q[i - 1] = g_ai_q[i];
            g_ai_qn--;
        }
    }
    if (d > 0) sl_ai_underruns++;
}

/* WHAT A READ OF AI_LEN_REG RETURNS IS **NOT DERIVABLE FROM THIS TREE**, and
 * that is stated rather than approximated. include/PR/rcp.h:616-618 documents
 * the register as R/W and gives the WRITE field layout ("[14:0] transfer
 * length ... bottom 3 bits are ignored"); it never says what a read yields.
 * Two candidates differ by exactly one buffer - about 2880 bytes here, which
 * is the whole magnitude of the defect this model exists to fix:
 *
 *   0  HEAD    the remaining byte count of the transfer IN PROGRESS only
 *   1  TOTAL   the sum still owed across both double-buffered entries
 *
 * Nothing in the tree distinguishes them. audi.c:994's underrun test
 * ("ai out of samples" at zero) constrains both equally, since both reach zero
 * together. So the choice is settled by an INDEPENDENT acceptance - the
 * cartridge command stream, byte for byte - and never by which one produces
 * nicer buffer sizes. SL_AI_LEN=1 selects TOTAL, which is also the control
 * that must break parity if the model is being exercised at all. */
unsigned int sl_audio_get_length(void)
{
    static int model = -1;
    if (model < 0) {
        const char *p = getenv("SL_AI_LEN");
        model = (p && *p == '1');
    }
    if (g_ai_qn <= 0) return 0;
    if (model) {
        unsigned int s = 0; int i;
        for (i = 0; i < g_ai_qn; i++) s += g_ai_q[i];
        return s;
    }
    return g_ai_q[0];
}

/* The modelled DAC queue AS IT STANDS, for the audio-service timeline
 * (SL_TRACE_CHR_AUDIO): the head entry's bytes still owed and the number of
 * entries occupied. A plain read of the two statics above - it does not go
 * through sl_audio_get_length (which latches SL_AI_LEN on first use) and moves
 * nothing, so sampling it cannot change what the audio manager is told. */
void sl_audio_ai_peek(unsigned *head, unsigned *depth)
{
    if (head)  *head  = g_ai_qn > 0 ? g_ai_q[0] : 0u;
    if (depth) *depth = g_ai_qn > 0 ? (unsigned) g_ai_qn : 0u;
}

/* Bytes the device consumes per second, from what it GRANTED. Zero when no
 * device is open, which callers must treat as "no latency is measurable" and
 * never as "the latency is zero". */
static unsigned int sl_audio_device_byte_rate(void)
{
    if (!g_open) return 0;
    return g_obt_freq * g_obt_chans * g_obt_bps;
}

/* Submitted blocks are game-rate stereo s16 even when the host output is
 * resampled to a different rate. Keep source durations independent of SDL. */
static unsigned int sl_audio_source_byte_rate(void)
{
    return g_ai_rate * 4u;
}

void sl_audio_device_format(unsigned int *freq, unsigned int *chans,
                           unsigned int *bytes_per_sample,
                           unsigned int *period_bytes)
{
    if (freq)             *freq = g_open ? g_obt_freq : 0u;
    if (chans)            *chans = g_open ? g_obt_chans : 0u;
    if (bytes_per_sample) *bytes_per_sample = g_open ? g_obt_bps : 0u;
    if (period_bytes)     *period_bytes = g_open ? g_dev_buf_bytes : 0u;
}

/* THE QUEUE DEPTH, THROUGH ONE SEAM. Every read of the device queue in this
 * file goes through here - the once-a-second AUDIOLAT line, the per-submit
 * census, the pre-audible bound, the rate correction and the exit report - so
 * that a caller which installs sl_audio_set_queue_size_fn is seen by ALL of
 * them and none of them keeps a private path to SDL. Four separate
 * SDL_GetQueuedAudioSize calls were what made the far side of this transport
 * untestable: a fake device could be written to through the sink seam but not
 * read back, so the only thing that could be driven was a real device in real
 * time, which is exactly the thing a drift measurement cannot control. */
static sl_audio_queue_size_fn g_qsize;    /* NULL in production: SDL's own */

void sl_audio_set_queue_size_fn(sl_audio_queue_size_fn fn) { g_qsize = fn; }

static unsigned int sl_audio_queued(void)
{
    if (g_qsize != NULL)
        return g_qsize();
    return (unsigned int) SDL_GetQueuedAudioSize(g_dev);
}

/* THE CLOCK, through one function so every timing figure in this file reads
 * the same one. See the long note in sl_audio.h for why it is a seam. */
static sl_audio_clock_fn g_clock;        /* NULL in production: CLOCK_MONOTONIC */

void sl_audio_set_clock_fn(sl_audio_clock_fn fn) { g_clock = fn; }

static double sl_audio_now(void)
{
    struct timespec ts;

    if (g_clock != NULL)
        return g_clock();
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
}

/* The host playback rate correction's constants and state. Declared here
 * rather than beside its own code further down because the once-a-second
 * AUDIOLAT line reports them and is defined above it; the long note on what
 * every one of these numbers is and why it is that value sits with
 * sl_audio_rate_update. */
#define SL_RATE_TAPS    32
#define SL_RATE_HALF    (SL_RATE_TAPS / 2)
#define SL_RATE_PHASES  512
/* The largest chunk sl_audio_queue_out hands over at once is 8192 s16 samples
 * = 4096 stereo frames. The FIFO holds that plus the kernel's own history and
 * lookahead, so no production block can overrun it; the overrun branch is
 * still written, counted and tested. */
#define SL_RATE_FIFO    (4096 + 4 * SL_RATE_TAPS)
#define SL_RATE_OUTMAX  (4096 + 256)
#define SL_RATE_PI      3.14159265358979323846
#define SL_RATE_TAU_Q   2.0         /* s, queue smoothing time constant */
#define SL_RATE_KP      0.2         /* 1/s */
#define SL_RATE_KI      0.01        /* 1/s^2 */
#define SL_RATE_SLEW    1.0e-5      /* ratio change per submitted block */
#define SL_RATE_CAP_DEF 3500.0      /* ppm; bounds recovery after a producer burst */
#define SL_RATE_PERIODS 2.5         /* device periods of queue aimed for */

static float g_rate_tab[SL_RATE_PHASES + 1][SL_RATE_TAPS];
static int   g_rate_tab_ready;

static short        g_rate_fifo[SL_RATE_FIFO * 2];
static unsigned int g_rate_fifo_n;      /* frames held, history included */
static double       g_rate_pos;         /* read position, in FIFO frames */

static int    g_rate_init;
static int    g_rate_enabled;
static double g_rate_cap;               /* |ratio - 1| limit, a fraction */
static double g_rate_target;            /* seconds of queue aimed for */
static double g_rate_bias;              /* the integrator, in ratio units */
static double g_rate_ratio = 1.0;       /* the ratio in force */
static double g_rate_qf;                /* the smoothed queue, seconds */
static int    g_rate_qf_set;
static double g_rate_ppm_min, g_rate_ppm_max;
static unsigned long long g_rate_blocks, g_rate_sat, g_rate_bypass,
                          g_rate_resets, g_rate_clips, g_rate_floor,
                          g_rate_short;
/* SATURATION IS TWO DIFFERENT EVENTS AND ONE COUNT CANNOT SAY WHICH.
 *
 *   FILL      the queue started far from the target, so the correction ran at
 *             its limit until it got there and then came off. Transient, over
 *             in tens of seconds, and the only thing that makes it go away is
 *             a smaller distance to cover.
 *   SUSTAINED the clock difference itself is larger than the limit, so the
 *             correction stays pinned and the queue keeps moving at the
 *             excess. That is the condition worth shouting about.
 *
 * `locked` is the first time the smoothed queue came within half a device
 * period of the target; blocks before it are fill, blocks after it are steady.
 * It is a measured crossing, not a fixed number of blocks, so a host that
 * takes longer to converge is still classified correctly. */
static int                g_rate_locked;
static double             g_rate_fill_s;      /* seconds spent before lock */
static unsigned long long g_rate_sat_fill, g_rate_sat_steady,
                          g_rate_blocks_steady;
static long long g_rate_in_frames, g_rate_out_frames;

/* QUEUE LATENCY OVER WALL CLOCK, printed once a second under SL_AUDIO_STATS.
 *
 * A queue that accepts every byte and drains none looks identical at the
 * submit call to one that keeps up, and the difference is the whole of an
 * "effects arrive minutes late" symptom: continuous music has no external
 * timing reference, so a stream running minutes behind still sounds correct,
 * while one gunshot exposes it immediately. So the thing reported is
 * SECONDS - queued bytes divided by the device's own byte rate - alongside
 * how fast that is growing per real second.
 */
static void sl_audio_latency_tick(void)
{
    static double t0, tprev;
    static unsigned int qprev;
    static int on = -1;
    double now;
    unsigned int q, br;

    if (on < 0) on = (getenv("SL_AUDIO_STATS") != NULL);
    if (!on || !g_open) return;
    br = sl_audio_device_byte_rate();
    if (br == 0) return;
    now = sl_audio_now();
    if (t0 == 0.0) { t0 = tprev = now; qprev = 0; return; }
    if (now - tprev < 1.0) return;
    q = sl_audio_queued();
    /* The leading fields are unchanged, so a log from an older build and one
     * from this build are read the same way; the host-side counters are
     * appended. They are cumulative, so one sampled line still carries the
     * whole run's totals - totals of what was SAMPLED at a submit, which is
     * all these counters claim (see the note on the fields themselves), and
     * `sampled` is printed beside them so neither can be read as a count of
     * audible glitches out of nothing.
     *
     * WHY `devq` IS THE LAST FIELD AND WHAT IT CLOSES. `submitted` is the PCM
     * THE GAME PRODUCED and `queued` is what the device still holds, so the
     * obvious derivation
     *
     *     consumed over a window = d(submitted) - d(queued)
     *
     * is the only way these fields can attribute queue growth to a side of the
     * transport - and it is WRONG by the rate correction's net over that
     * window, because the correction sits between the two. At the 3500 ppm cap
     * that is 0.35 per cent, which is the same order as the clock differences
     * being diagnosed: measured on a 319 s capture, the standing drift outside
     * its two bursts was 0.11 per cent. `devq` is the cumulative bytes the
     * queue actually RECEIVED, so
     *
     *     consumed = d(devq) - d(queued)
     *
     * is exact, and d(devq) - d(submitted) is the correction's own
     * contribution. Appended rather than substituted: the older derivation
     * still reads the same on an older log, and the bias is now measurable
     * instead of invisible. */
    fprintf(stderr, "AUDIOLAT wall=%6.2fs submitted=%.2fs queued=%u B = %.3fs "
                    "growth=%+.3f s/s max=%.3fs empty_at_submit=%llu "
                    "below_period=%llu sampled=%llu qfail=%llu "
                    "rate=%+.1fppm target=%.4fs qavg=%.4fs ratesat=%llu "
                    "devq=%llu\n",
            now - t0, (double) g_bytes / (double) sl_audio_source_byte_rate(),
            q, (double) q / (double) br,
            ((double) q - (double) qprev) / (double) br / (now - tprev),
            (double) g_q_max / (double) br, g_empty_at_submit, g_below_period,
            g_sampled, g_q_fail,
            sl_audio_rate_applied_ppm(), g_rate_target, g_rate_qf, g_rate_sat,
            g_dev_in);
    tprev = now; qprev = q;
}

/* SDL_QueueAudio CAN FAIL - it allocates to grow the queue, and it refuses
 * outright on a device opened with a callback - and its return value was
 * discarded at both call sites. A failure drops that block silently, which is
 * indistinguishable at every other counter in this file from the device
 * dropping it; it is now counted and its first reason kept. */
/* Returns 1 when SDL took the bytes, 0 when it refused. The return value
 * exists because the output measurement must count what the device was
 * actually given: a refused block is a block nothing will ever play, and
 * counting it would make HOSTGAIN describe an intention rather than an
 * outcome. g_q_fail counts the refusals either way. */
static sl_audio_sink_fn g_sink;        /* NULL in production: SDL_QueueAudio */

void sl_audio_set_sink(sl_audio_sink_fn fn) { g_sink = fn; }

static int sl_audio_queue(const void *p, unsigned int n)
{
    if (g_sink != NULL ? g_sink(p, n) != 0 : SDL_QueueAudio(g_dev, p, n) == 0) {
        g_dev_in += n;
        return 1;
    }
    g_q_fail++;
    if (g_q_fail_err[0] == 0) {
        const char *e = SDL_GetError();
        if (e != NULL && *e != 0)
            strncpy(g_q_fail_err, e, sizeof g_q_fail_err - 1);
    }
    return 0;
}

/* THE HOST QUEUE AS IT STANDS AT THIS SUBMIT, which is the only place the
 * other end of the transport is observable without a callback.
 *
 * A SAMPLE, not a verdict. The queue is read once per submit; the device
 * drains on its own thread in between. An empty reading means SDL had nothing
 * left to hand over at that instant, which is where a dropout would come from
 * - but the period already inside the device may have covered it, and a gap
 * between two samples is invisible here. What the two counters separate is
 * "the host side was running out of reserve" from "the game produced nothing",
 * which every counter above conflates. Attribution needs more than either.
 *
 * The boot phase is excluded because the queue can be deliberately kept
 * shallow there (see the prime bound in sl_audio_submit) and a shallow queue
 * of silence is not worth warning about.
 *
 * SO IS THE SUBMIT THAT BEGINS THE AUDIBLE PHASE. The sample is taken before
 * this block is queued, so at the first audible submit the queue is empty for
 * the trivial reason that no audible block has been handed over yet. Counting
 * it made every run report an empty queue once - measured as exactly 1 of 90
 * in the loud fixture case - which is an alarm raised by arithmetic rather
 * than by anything the device did. g_audible_live is set only after a non-zero
 * block has actually reached SDL. */
static unsigned int sl_audio_queue_census(void)
{
    unsigned int q = sl_audio_queued();

    g_q_last = q;
    if (q > g_q_max) g_q_max = q;
    if (g_audible_live) {
        g_sampled++;
        if (q < g_q_min) g_q_min = q;
        if (q == 0) g_empty_at_submit++;
        else if (g_dev_buf_bytes != 0 && q < g_dev_buf_bytes) g_below_period++;
    }
    return q;
}

/* ---- the pre-audible queue bound ----------------------------------------
 *
 * MEASURED, and it is the one part of the standing delay that belongs to this
 * code rather than to the host. Over a captured 319 s session the host queue
 * already held 0.231 s at wall 1.01 s and never gave it back; the first
 * non-zero sample was not submitted until 1.446 s, and the only digitally
 * silent blocks in the whole run were the first 43 - exactly that 1.45 s. So
 * roughly a quarter of a second of the delay is boot-time digital silence,
 * queued while the loading path produced audio frames faster than real time,
 * and still sitting in front of every sound the player then hears.
 *
 * Removing it is inaudible BY CONSTRUCTION, not by judgement: g_nonzero counts
 * every non-zero sample ever submitted, in the same byte order the device
 * receives, so while it is zero every byte in the device queue is a zero. The
 * queue is therefore trimmed back to a floor - not emptied - so the device
 * keeps a cushion, and the floor is re-queued as zeros so the stream stays
 * continuous in both length and value. It can only ever act before the first
 * sample of real audio.
 *
 * AND IT IS OFF BY DEFAULT, because inaudible is not the same as free.
 * MEASURED over two otherwise identical 22 s windowed front-end runs on one
 * host, the only difference being this floor:
 *
 *   floor 0.08 s   queue 0.039-0.102 s   submits with an EMPTY SDL queue:  3
 *                                        submits under one device period: 194
 *   floor off      queue 0.030-0.130 s   submits with an EMPTY SDL queue:  0
 *                                        submits under one device period:   2
 *
 * A 0.08 s floor is 1.7 of this device's 0.0464 s periods, and the host queue
 * reached the bottom of that cushion repeatedly. Trading standing delay for
 * cushion is a judgement about a specific machine's scheduling, not a defect
 * fix, so the default stays the behaviour that was measured not to starve.
 * SL_AUDIO_PRIME is the floor in seconds and enables the bound. */
/* ------------------------------------------------- the master volume ----- */

int sl_master_volume(void)
{
    /* THE STORED ROW IS THE ONLY SOURCE, and deliberately so: there is no
     * environment override for this one. The player reaches it from three
     * places, one of them a SEPARATE PROCESS (the launcher), so a per-launch
     * override could leave the row a player had just set in the launcher
     * disagreeing with the gain the game then applied - two answers to one
     * question, which is the incoherence the settings store exists to avoid.
     * The diagnostic SL_AUDIO_* controls are a different kind of thing: they
     * belong to this transport, not to the player.
     *
     * Read fresh every call, never cached, because that is what makes a menu
     * press audible on the next submitted block. */
    return sl_settings_get(SL_SET_MASTER_VOLUME);
}

void sl_master_volume_set(int pct)
{
    if (pct < SL_MASTER_VOLUME_MIN || pct > SL_MASTER_VOLUME_MAX)
        return;                        /* refused, as every other row's set is */
    sl_settings_set(SL_SET_MASTER_VOLUME, pct);
}

int sl_master_volume_step(int dir)
{
    int pct = sl_master_volume();
    int step = SL_MASTER_VOLUME_STEP;

    /* Onto the step grid first, then one step, so a value a config file left
     * off the grid (37) reaches the grid rather than carrying its offset
     * forever. Clamped at both ends - not wrapping: 0 and
     * 100 are the ends of a range, and wrapping from silence to full volume on
     * one press is the wrong accident to allow. */
    if (dir > 0)
        pct = (pct / step) * step + step;
    else if (dir < 0)
        pct = (pct + step - 1) / step * step - step;
    if (pct < SL_MASTER_VOLUME_MIN) pct = SL_MASTER_VOLUME_MIN;
    if (pct > SL_MASTER_VOLUME_MAX) pct = SL_MASTER_VOLUME_MAX;
    sl_master_volume_set(pct);
    return sl_master_volume();
}

float sl_master_volume_fraction(void)
{
    return (float) (sl_master_volume() - SL_MASTER_VOLUME_MIN) /
           (float) (SL_MASTER_VOLUME_MAX - SL_MASTER_VOLUME_MIN);
}

/* A HELD EDIT: the gain moves on every step, the FILE is written once.
 *
 * sl_settings_set writes the settings file immediately on a change, so a bar
 * drag across this row - 20 grid steps in a second - would replace config.ini
 * twenty times while the audio it is adjusting plays. A hold opens the
 * settings store's own batch (sl_settings.c: memory changes, the file waits)
 * and the release closes it, which writes once if anything changed.
 *
 * Idempotent at both ends: a second hold is not a second batch, and a release
 * with no hold does nothing - so a UI can call release on every exit path it
 * has. An atexit release covers a window closed mid-drag. A kill or a crash
 * that runs no atexit handler leaves the file at the last value written, which
 * is the one from before the hold began. */
static int s_master_held;
static int s_master_hold_atexit;

void sl_master_volume_release(void)
{
    if (!s_master_held) return;
    s_master_held = 0;
    sl_settings_batch_end();
}

void sl_master_volume_hold(void)
{
    if (s_master_held) return;
    s_master_held = 1;
    if (!s_master_hold_atexit) {
        s_master_hold_atexit = 1;
        (void) atexit(sl_master_volume_release);
    }
    sl_settings_batch_begin();
}

int sl_master_volume_holding(void)
{
    return s_master_held;
}

void sl_master_volume_set_fraction(float t)
{
    int step = SL_MASTER_VOLUME_STEP;
    int steps = (SL_MASTER_VOLUME_MAX - SL_MASTER_VOLUME_MIN) / step;
    int k;

    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    /* Nearest grid point, the arithmetic the launcher's bar click uses, so the
     * same fraction gives the same percent on every surface. */
    k = (int) (t * (float) steps + 0.5f);
    sl_master_volume_set(SL_MASTER_VOLUME_MIN + k * step);
}

void sl_audio_master_apply(short *dst, const short *src, unsigned int count, int pct)
{
    unsigned int i;

    if (pct < SL_MASTER_VOLUME_MIN) pct = SL_MASTER_VOLUME_MIN;
    if (pct > SL_MASTER_VOLUME_MAX) pct = SL_MASTER_VOLUME_MAX;
    if (pct == SL_MASTER_VOLUME_MAX) {                 /* unattenuated: the bytes */
        if (dst != src && count != 0)
            memmove(dst, src, (size_t) count * sizeof *dst);
        return;
    }
    if (pct == SL_MASTER_VOLUME_MIN) {                 /* 0 is exactly silence */
        if (count != 0)
            memset(dst, 0, (size_t) count * sizeof *dst);
        return;
    }
    for (i = 0; i < count; i++) {
        int v = src[i];
        /* Rounded to the nearer value, away from zero on a tie, so the two
         * signs are scaled symmetrically. |out| <= |in| for every pct <= 100,
         * including at both s16 end points - (|v| * pct + 50) / 100 is at most
         * (|v| * 100 + 50) / 100 = |v| in integer division - so the gain
         * cannot clip and needs no clamp. */
        dst[i] = (short) (v >= 0 ? (v * pct + 50) / 100
                                 : -(((-v) * pct + 50) / 100));
    }
}

unsigned int sl_audio_queue_bytes(void)
{
    return g_open || g_qsize != NULL ? sl_audio_queued() : 0u;
}

void sl_audio_queue_census_stats(unsigned long long *empty_at_submit,
                                 unsigned long long *below_period,
                                 unsigned long long *sampled,
                                 unsigned long long *qfail)
{
    if (empty_at_submit) *empty_at_submit = g_empty_at_submit;
    if (below_period)    *below_period = g_below_period;
    if (sampled)         *sampled = g_sampled;
    if (qfail)           *qfail = g_q_fail;
}

void sl_audio_out_stats(int *peak, int *last_peak,
                        unsigned long long *nonzero, unsigned long long *samples)
{
    if (peak != NULL)      *peak = g_out_peak;
    if (last_peak != NULL) *last_peak = g_out_last_peak;
    if (nonzero != NULL)   *nonzero = g_out_nonzero;
    if (samples != NULL)   *samples = g_out_samples;
}

/* Measure a block as the device receives it: native order, after the gain. */
static void sl_audio_out_measure(const short *s, unsigned int count)
{
    unsigned int i;
    int block_peak = 0;

    for (i = 0; i < count; i++) {
        int v = s[i];
        if (v != 0) g_out_nonzero++;
        if (v < 0) v = -v;
        if (v > block_peak) block_peak = v;
        g_out_sumsq += (unsigned long long) v * (unsigned long long) v;
    }
    g_out_samples += count;
    g_out_last_peak = block_peak;
    if (block_peak > g_out_peak) g_out_peak = block_peak;
}

/* The output conversion runs in sl_audio_rate_run before this sink, with one
 * fractional read position for the entire session. This function measures
 * exactly what SDL accepted, after both conversion and master gain. */
static void sl_audio_output_submit(const short *samples, unsigned int count)
{
    if (sl_audio_queue(samples, count * 2)) {
        if (g_output_convert) g_output_out_frames += count / 2;
        sl_audio_out_measure(samples, count);
    }
}

/* ---- THE HOST PLAYBACK RATE CORRECTION -----------------------------------
 *
 * WHAT IT IS FOR. The game produces PCM on the retrace pump's clock and the
 * endpoint consumes it on its own; nothing made the two agree, and nothing in
 * this file or in SDL's queue ever gave back a difference. Whatever the sign
 * of that difference, it integrates into the host queue, and the host queue IS
 * the delay between a trigger pull and the shot being heard.
 *
 * MEASURED on a 401 s local session (wasapi, default endpoint native 48000 Hz,
 * requested AND obtained 22047 Hz 2 ch, 1024-frame = 4096 B = 0.0464 s period;
 * 12039 submits, qfail 0, cap_drops 0; 394 AUDIOLAT samples over 400.4 s).
 * Its own AUDIOLAT table, by non-overlapping 20 s block means of the queue
 * depth in seconds, over 20.3-401.4 s:
 *
 *   0.064 0.081 0.088 0.082 0.104 0.110 0.104 0.111 0.120 0.125
 *   0.136 0.139 0.135 0.133 0.138 0.133 0.144 0.151 0.148 0.144
 *
 * Four estimators over the same windows, because the device consumes one whole
 * 4096-byte period at a time and two samples either side of a consumption
 * differ by 0.0464 s with nothing having gone wrong - so an endpoint
 * difference inherits a whole period of that sawtooth and is not usable alone:
 *
 *   window        endpoint  block means  LSQ (95% CI)          Theil-Sen
 *   20-401 s     +226.6 ppm   +216.3 ppm  +213.1 (+199,+228)   +213.3 ppm
 *   20-118 s     +430.3 ppm   +502.5 ppm  +406.9 (+300,+514)   +427.1 ppm
 *   120-238 s    +233.3 ppm   +270.5 ppm  +280.5 (+205,+356)   +287.9 ppm
 *   240-360 s    +328.6 ppm    +56.5 ppm   +32.1 ( -43,+107)    +39.7 ppm
 *   240-400 s    +158.7 ppm     -1.7 ppm   +95.0 ( +46,+144)    +99.7 ppm
 *
 * The 95 per cent intervals above are the textbook ones and are too NARROW:
 * the sawtooth makes the residuals strongly autocorrelated. The same fit on
 * block means, where it has been averaged out, gives +203.6 (+170,+237) over
 * the whole window.
 *
 * So: OBSERVED DRIFT, decaying over the run, whose late value is small and of
 * uncertain sign - over 240-400 s the sample fit is +95.0 ppm with an interval
 * of +46 to +144 that excludes zero, while the better-conditioned block-mean
 * fit is +68.8 ppm with an interval of -2.3 to +139.9 that does NOT. One
 * recording cannot resolve it to zero, and it is NOT evidence of unbounded
 * growth; that claim is not made here.
 *
 * Re-measured on these bytes rather than quoted from an earlier revision; the
 * tools and their windows are recorded with the run archive. What the same run does show without
 * ambiguity is the LEVEL: the queue ran 0.033 s at its shallowest early and
 * 0.179 s at its deepest late, a 5.4x range, with all 11 empty_at_submit
 * samples in the shallow phase. The standing delay was whichever end of that
 * range the session's history happened to leave it at.
 *
 * The decomposition also rules out one tempting attribution: production itself
 * wanders. Over 120-240 s production ran +252 ppm against wall while the drain
 * ran -83 ppm; the game's retrace clock is no more fixed to wall time than the
 * endpoint is. So the loop below steers on the QUEUE ERROR and makes no
 * assumption about which side of the transport the difference is on.
 *
 * WHAT IT DOES. One fractional resampling ratio, applied to the finished block
 * on its way to SDL, steered slowly by queue depth. Everything upstream is
 * untouched by construction: the AI model, the simulation's clock, the PCM the
 * game produced, the statistics taken at the submit call and the SL_AUDIO_DUMP
 * recording all happen before this and cannot see it.
 *
 * WHAT IT IS NOT. It does not drop blocks (SL_AUDIO_LAT_CAP does, and that is
 * audible by construction and diagnostic only), and it does not invent a
 * per-machine sample rate - it has no model of the device's
 * rate at all, only of the error.
 *
 * THE THREE NUMBERS, and why each is what it is.
 *
 *   TARGET  2.5 device periods, clamped to 0.04-0.25 s, from the device's own
 *           granted period rather than fixed per machine. On the measured host
 *           that is 0.116 s. Justified against that run: `below_period` is by
 *           definition a reserve under one period (0.0464 s); all 11
 *           empty_at_submit samples and almost all 1571 below_period samples
 *           fall in the phase whose block means were 0.064-0.088 s, i.e. 1.4
 *           to 1.9 periods, and NOT ONE empty_at_submit sample occurs after
 *           29.44 s, when the queue was 0.095-0.179 s, i.e. 2.0 to 3.8
 *           periods. The measured boundary between "the reserve reached zero
 *           when sampled" and "it never did" therefore lies between about 1.9
 *           and 2.0 periods, and 2.5 keeps half a period of margin above the
 *           deepest level at which a zero-reserve sample was ever seen while
 *           cutting the standing delay below the 0.140 s late-run mean (3.0
 *           periods) and well below the 0.1785 s peak (3.8).
 *   CAP     3500 ppm, i.e. 0.35 per cent. The original 1500 ppm bound covered
 *           measured steady clock drift, but a recorded Dam producer burst
 *           left roughly 0.2 s of excess queued audio and the correction
 *           remained pinned for more than a minute. A fixture seeded with
 *           eight catch-up submits, matching that measured burst, takes over
 *           two minutes to return to the target at 1500 ppm. At 3500 ppm it
 *           returns in roughly one minute with no empty or under-one-period
 *           submit. 5000 ppm dipped closer to the one-period reserve, while
 *           10000 ppm starved the same fixture. This is a bounded improvement,
 *           not a guarantee that a long rendering stall cannot starve audio.
 *           The controller still chooses its operating point from queue depth.
 *
 *           WHAT IS AND IS NOT ESTABLISHED ABOUT AUDIBILITY. 3500 ppm is a
 *           static pitch and tempo offset of about 6.1 cents
 *           (1200*log2(1.0035)).
 *           What is MEASURED in the fixture is waveform continuity - the
 *           output's step distribution against the material's own, the
 *           per-phase gain flatness, and the absence of a transient at the
 *           moment the correction first moves. INAUDIBILITY IS NOT VERIFIED
 *           BY LISTENING and is not claimed here; the cents figure is an
 *           arithmetic statement about the offset, not a perceptual result.
 *   SLEW    1e-5 of ratio per submitted block, about 300 ppm/s at 30 blocks a
 *           second. This, not the cap, governs the correction in MOTION: a
 *           static offset has no reference inside the game, while a CHANGING
 *           one is a modulation. 300 ppm/s is 0.52 cents/s, so the whole cap
 *           is traversed in about 12 s. The loop's own 63 s natural period
 *           makes the modulation slower still. It also stops the loop
 *           chasing the sawtooth: a queue reading that swings one whole device
 *           period between samples cannot move the applied ratio by more than
 *           10 ppm per block. The measured quantity is again continuity, not
 *           audibility.
 *
 * THE LOOP. A PI controller on a smoothed queue depth, integrating on each
 * block's OWN duration - len / device byte rate - and never on a wall clock.
 * The loop carries state (the smoothed depth and the integrator), so it is not
 * a pure function; what matters is that its ONLY inputs are the submitted
 * stream and the queue readings, with no wall clock anywhere, which is what
 * lets a fixture drive it deterministically. kp 0.2/s and ki 0.01/s^2 give a
 * critically damped response with a 63 s natural period. Shedding 0.05 s of
 * excess queue at the 3500 ppm limit takes at least 14 s. Integration is held
 * at the rails (anti-windup)
 * and the integrator is clamped to the cap, so a long saturation cannot store
 * an overshoot.
 *
 * FAIL-SAFE IS EXACT UNITY, not a smaller correction: with no device, no byte
 * rate, a block that is not a whole number of stereo frames, a ratio outside
 * (0.5, 2.0), a non-finite loop state or SL_AUDIO_RATE=0, the ratio is 1.0 and
 * the kernel is an exact identity on the default-rate route (see below), so
 * the bytes handed to SDL are the bytes that would have been handed to it
 * before this existed. The optional 48 kHz route still needs its fixed
 * output conversion when the correction is off. Every one
 * of those paths is counted and reported on the HOSTRATE line.
 *
 * AND UNDER ONE DEVICE PERIOD OF RESERVE IT STOPS ASKING TO DRAIN FURTHER.
 * That guard is the one place the loop's target is overridden: aiming to drain
 * when the reserve is already under a period can only bring a starvation
 * closer, and the whole point of a target is that the queue is held off both
 * ends, not just the deep one. It is a change of TARGET, not of the applied
 * ratio, which still returns to unity only at the slew limit - so frames keep
 * being removed on the way back, measured at 72 frames over 140 low-reserve
 * blocks in the fixture's `gulp` arm. See the guard itself for why that makes
 * it a bias rather than a guarantee, and for the measurement showing that
 * removing it changes no other observable.
 *
 * THE KERNEL. A 32-tap polyphase windowed sinc, 512 phases, cutoff exactly at
 * Nyquist, Hann window, each phase normalised to unit DC gain. Three
 * properties matter and each is measurable rather than argued:
 *
 *   - AT AN INTEGER PHASE IT IS A DELTA. With the cutoff at Nyquist every tap
 *     but the centre one lands on a zero of the sinc, so the normalised phase
 *     0 row is 1.0 and zeros, and a ratio of exactly 1.0 reproduces the input
 *     sample for sample. This is why the equal-clock case and the disabled
 *     case are byte-identical and not merely close.
 *   - THE GAIN DOES NOT WOBBLE WITH THE PHASE. This is the reason a 32-tap
 *     kernel is used rather than linear interpolation, which is the obvious
 *     cheap choice and the wrong one: at a ratio 330 ppm from unity the
 *     interpolation fraction sweeps the whole 0-1 range 7.3 times a second, so
 *     ANY phase-dependent gain becomes a 7 Hz modulation. Two-tap linear
 *     interpolation has |H| = cos(pi*f/fs) at the half-sample phase and unity
 *     at phase 0, which is a 3.0 dB sweep at a quarter of the sample rate and
 *     a full null at Nyquist. Per-phase DC normalisation plus a long kernel
 *     confines the variation to the top of the band; the fixture measures the
 *     worst deviation across phases per frequency and asserts on it.
 *   - IT CAN OVERSHOOT, so it clamps. A sinc kernel rings, the game's output
 *     reaches full scale (the measured run's peak is 32768), and an overshoot
 *     past the s16 range must not wrap. Clamped samples are counted, not
 *     assumed absent.
 *
 * The 16-frame group delay the kernel's lookahead implies (0.73 ms at 22047
 * Hz) is a one-off, paid once per stream, and is two orders below the queue
 * depth it exists to control.
 */
/* PROVENANCE, ONCE, UNCONDITIONALLY. Every number that decides what this stage
 * does, and which of them came from the environment rather than from the
 * default - a run archive has to be readable without knowing how the run was
 * launched, and a tuning value that differs from the shipped default must not
 * be invisible. Only this stage's OWN controls are named: nothing else from
 * the environment is printed, because the other SL_AUDIO_* variables carry
 * filesystem paths. The backend, the endpoint and the device period are
 * already on sl_audio_open's own lines. */
static int g_rate_cfg_logged;

static void sl_audio_rate_log_config(void)
{
    const char *e_rate, *e_cap, *e_tgt;

    if (g_rate_cfg_logged)
        return;
    g_rate_cfg_logged = 1;
    e_rate = getenv("SL_AUDIO_RATE");
    e_cap  = getenv("SL_AUDIO_RATE_CAP_PPM");
    e_tgt  = getenv("SL_AUDIO_QUEUE_TARGET");
    fprintf(stderr, "HOSTRATECFG on=%d cap_ppm=%.0f cap_default_ppm=%.0f "
                    "target_s=%.4f target_periods=%.2f target_from=%s "
                    "kp=%.3f ki=%.4f slew_per_block=%.1e tau_q_s=%.1f "
                    "taps=%d phases=%d\n",
            g_rate_enabled, g_rate_cap * 1e6, (double) SL_RATE_CAP_DEF,
            g_rate_target, (double) SL_RATE_PERIODS,
            (e_tgt != NULL && *e_tgt != 0) ? "environment" : "device period",
            (double) SL_RATE_KP, (double) SL_RATE_KI, (double) SL_RATE_SLEW,
            (double) SL_RATE_TAU_Q, SL_RATE_TAPS, SL_RATE_PHASES);
    fprintf(stderr, "HOSTRATEENV SL_AUDIO_RATE=%s SL_AUDIO_RATE_CAP_PPM=%s "
                    "SL_AUDIO_QUEUE_TARGET=%s\n",
            e_rate != NULL ? e_rate : "(unset)",
            e_cap != NULL ? e_cap : "(unset)",
            e_tgt != NULL ? e_tgt : "(unset)");
}

static double sl_rate_sinc(double x)
{
    double y;

    if (x < 1e-12 && x > -1e-12)
        return 1.0;
    y = SL_RATE_PI * x;
    return __builtin_sin(y) / y;
}

/* Built once, on first use, rather than shipped as a literal table: the shape
 * is derived from TAPS and PHASES and a literal would have to be regenerated
 * by hand whenever either moved. __builtin_* rather than <math.h>, as
 * sl_audio_report already does for the RMS. */
static void sl_rate_build_table(void)
{
    int p, k;

    if (g_rate_tab_ready)
        return;
    g_rate_tab_ready = 1;
    for (p = 0; p <= SL_RATE_PHASES; p++) {
        double h[SL_RATE_TAPS];
        double f = (double) p / (double) SL_RATE_PHASES;
        double sum = 0.0;

        for (k = 0; k < SL_RATE_TAPS; k++) {
            /* Tap k reads input offset k - (HALF-1) relative to the integer
             * part of the read position, so k = HALF-1 is the sample itself
             * and the kernel spans [-(HALF-1)-f, HALF-f]. */
            double x = (double) (k - (SL_RATE_HALF - 1)) - f;
            double t = 0.5 + x / (double) SL_RATE_TAPS;      /* 0..1 */
            double w = 0.5 - 0.5 * __builtin_cos(2.0 * SL_RATE_PI * t);

            /* Cutoff EXACTLY at Nyquist: sinc(x) then vanishes at every
             * non-zero integer x, which is what makes phase 0 a delta and the
             * unity ratio an identity.
             *
             * THE COST OF THAT CHOICE, with its size. A cutoff at Nyquist does
             * not band-limit for DOWNSAMPLING, so at ratio < 1 a narrow band at
             * the very top of the spectrum does alias. The width is set by the
             * default cap: at 3500 ppm the ratio floor is 0.9965, content
             * above 0.9965 * Nyquist maps past Nyquist, and at 22047 Hz that
             * band is 10984.9 Hz to 11023.5 Hz - 38.6 Hz wide, the top 0.35
             * per cent of the band. A component in it folds to 2*Nyquist -
             * f/ratio, which lands back near that band: the worst displacement
             * is 2*(1-ratio)*Nyquist = 77 Hz, at the top of the band. So the
             * defect is a tens-of-Hz displacement of content already in the
             * last 0.35 per cent of the spectrum, not energy appearing at a new
             * frequency lower down.
             *
             * WHY NOT LOWER THE CUTOFF, which would remove even that: the
             * cutoff being exactly at Nyquist is what puts every non-centre tap
             * on a sinc zero at integer phase. Move it and the phase 0 row
             * stops being a delta, unity stops being bit-exact, and with it go
             * the byte-identity controls - the equal-clock arm and the
             * SL_AUDIO_RATE=0 comparison - which are the strongest guarantees
             * in this stage. Trading an exact identity for 16.5 Hz at the top
             * of the band is the wrong way round, so the cutoff stays and the
             * limitation is recorded here instead of being denied. The kernel
             * mode's alias probe measures what actually appears below the
             * folding band. */
            h[k] = sl_rate_sinc(x) * w;
            sum += h[k];
        }
        for (k = 0; k < SL_RATE_TAPS; k++)
            g_rate_tab[p][k] = (float) (sum != 0.0 ? h[k] / sum
                                        : (k == SL_RATE_HALF - 1 ? 1.0 : 0.0));
    }
}

void sl_audio_rate_reset(void)
{
    g_rate_fifo_n = 0;
    g_rate_pos = 0.0;
}

unsigned int sl_audio_rate_run(const short *in, unsigned int in_frames,
                               short *out, unsigned int out_cap, double ratio)
{
    unsigned int produced = 0;
    double step;

    sl_rate_build_table();
    if (in == NULL || out == NULL || in_frames == 0 || out_cap == 0)
        return 0;
    /* The host-rate correction stays near one. Opt-in 48 kHz output combines
     * it with 48000/22047 = 2.177... in this same stateful kernel. */
    if (!(ratio > 0.5) || !(ratio < 3.0))
        return 0;
    step = 1.0 / ratio;

    /* Compact, keeping HALF-1 frames of history behind the read position. */
    if (g_rate_fifo_n != 0) {
        long drop = (long) g_rate_pos - (long) (SL_RATE_HALF - 1);

        if (drop > 0) {
            if ((unsigned long) drop > (unsigned long) g_rate_fifo_n)
                drop = (long) g_rate_fifo_n;
            memmove(g_rate_fifo, g_rate_fifo + (size_t) drop * 2,
                    (size_t) (g_rate_fifo_n - (unsigned int) drop) * 2
                    * sizeof g_rate_fifo[0]);
            g_rate_fifo_n -= (unsigned int) drop;
            g_rate_pos -= (double) drop;
        }
    }
    if (g_rate_fifo_n == 0) {
        /* A NEW STREAM. HALF-1 zero frames of history, so the first output
         * frame has a kernel span that is inside the buffer: the stream opens
         * with the kernel fading in over 15 frames rather than with a step. */
        memset(g_rate_fifo, 0,
               (size_t) (SL_RATE_HALF - 1) * 2 * sizeof g_rate_fifo[0]);
        g_rate_fifo_n = SL_RATE_HALF - 1;
        g_rate_pos = (double) (SL_RATE_HALF - 1);
    }
    if (in_frames > (unsigned int) SL_RATE_FIFO - g_rate_fifo_n) {
        /* Unreachable from sl_audio_queue_out, which chunks at 4096 frames
         * for near-unity correction or 1024 frames for 48 kHz output, against
         * a 4224-frame buffer that holds about 32 after compaction.
         * Starting a new stream loses at most the 17 frames of lookahead that
         * had not been emitted yet - never the block being handed over. */
        g_rate_resets++;
        memset(g_rate_fifo, 0,
               (size_t) (SL_RATE_HALF - 1) * 2 * sizeof g_rate_fifo[0]);
        g_rate_fifo_n = SL_RATE_HALF - 1;
        g_rate_pos = (double) (SL_RATE_HALF - 1);
        if (in_frames > (unsigned int) SL_RATE_FIFO - g_rate_fifo_n)
            return 0;
    }
    memcpy(g_rate_fifo + (size_t) g_rate_fifo_n * 2, in,
           (size_t) in_frames * 2 * sizeof *in);
    g_rate_fifo_n += in_frames;

    /* Emit while the WHOLE kernel span - HALF-1 behind and HALF ahead - lies
     * inside the buffer. Whatever is left stays for the next call, which is
     * what makes consecutive blocks one continuous stream. */
    while (g_rate_pos + (double) SL_RATE_HALF <= (double) g_rate_fifo_n - 1.0) {
        unsigned int idx = (unsigned int) g_rate_pos;   /* pos >= HALF-1 > 0 */
        double f = g_rate_pos - (double) idx;
        int ph = (int) (f * (double) SL_RATE_PHASES + 0.5);
        const float *h;
        const short *base;
        int k, c;

        if (produced >= out_cap) {
            g_rate_short++;             /* counted; nothing is lost, only held */
            break;
        }
        if (ph > SL_RATE_PHASES) ph = SL_RATE_PHASES;
        h = g_rate_tab[ph];
        base = g_rate_fifo + ((size_t) idx - (SL_RATE_HALF - 1)) * 2;
        for (c = 0; c < 2; c++) {
            double acc = 0.0;
            int v;

            for (k = 0; k < SL_RATE_TAPS; k++)
                acc += (double) h[k] * (double) base[k * 2 + c];
            v = acc >= 0.0 ? (int) (acc + 0.5) : (int) (acc - 0.5);
            if (v > 32767)       { v = 32767;  g_rate_clips++; }
            else if (v < -32768) { v = -32768; g_rate_clips++; }
            out[produced * 2 + c] = (short) v;
        }
        produced++;
        g_rate_pos += step;
    }
    return produced;
}

double sl_audio_rate_applied_ppm(void)
{
    return g_rate_enabled ? (g_rate_ratio - 1.0) * 1e6 : 0.0;
}

double sl_audio_rate_target_seconds(void)
{
    return g_rate_enabled ? g_rate_target : 0.0;
}

/* One control step, taken once per submitted block. Returns the ratio to
 * apply; exactly 1.0 means "hand the bytes over unchanged". */
static double sl_audio_rate_update(unsigned int len)
{
    unsigned int br, q, period;
    double qs, dt, e, bias, rt, d;

    if (!g_rate_init) {
        const char *p;

        g_rate_init = 1;
        p = getenv("SL_AUDIO_RATE");
        g_rate_enabled = !(p != NULL && *p == '0');
        g_rate_cap = SL_RATE_CAP_DEF / 1e6;
        p = getenv("SL_AUDIO_RATE_CAP_PPM");
        if (p != NULL && *p != 0) {
            double c = atof(p) / 1e6;
            /* 0 pins the correction at unity, which is a second control; a
             * request above 5 per cent is refused rather than honoured. */
            if (c >= 0.0 && c <= 0.05) g_rate_cap = c;
        }
        p = getenv("SL_AUDIO_QUEUE_TARGET");
        if (p != NULL && *p != 0) {
            double t = atof(p);
            if (t > 0.0 && t <= 2.0) g_rate_target = t;
        }
        g_rate_ratio = 1.0;
        g_rate_bias = 0.0;
        g_rate_cfg_logged = 0;
    }
    if (!g_rate_enabled) {
        sl_audio_rate_log_config();
        return 1.0;
    }
    br = sl_audio_device_byte_rate();
    if (br == 0)
        return 1.0;
    period = g_dev_buf_bytes;
    if (g_rate_target <= 0.0) {
        double t = period != 0 ? SL_RATE_PERIODS * (double) period / (double) br
                               : 0.1;
        if (t < 0.04) t = 0.04;
        if (t > 0.25) t = 0.25;
        g_rate_target = t;
    }
    sl_audio_rate_log_config();
    /* FAIL-SAFE: any state that is not a finite number in range starts over at
     * exact unity. The comparisons are written so a NaN takes the branch. */
    if (!(g_rate_ratio > 0.5) || !(g_rate_ratio < 2.0) ||
        !(g_rate_bias >= -0.05) || !(g_rate_bias <= 0.05) ||
        !(g_rate_qf >= 0.0) || !(g_rate_qf < 3600.0)) {
        g_rate_ratio = 1.0;
        g_rate_bias = 0.0;
        g_rate_qf = 0.0;
        g_rate_qf_set = 0;
        g_rate_resets++;
        sl_audio_rate_reset();
        return 1.0;
    }
    dt = (double) len / (double) sl_audio_source_byte_rate();
    if (!(dt > 0.0) || !(dt < 1.0))
        return 1.0;
    q = sl_audio_queued();
    qs = (double) q / (double) br;

    if (!g_rate_qf_set) {
        g_rate_qf = qs;
        g_rate_qf_set = 1;
    } else {
        double a = dt / SL_RATE_TAU_Q;
        if (a > 1.0) a = 1.0;
        g_rate_qf += (qs - g_rate_qf) * a;
    }
    e = g_rate_qf - g_rate_target;

    bias = g_rate_bias + SL_RATE_KI * e * dt;
    if (bias > g_rate_cap)  bias = g_rate_cap;
    if (bias < -g_rate_cap) bias = -g_rate_cap;
    rt = 1.0 - bias - SL_RATE_KP * e;
    /* ANTI-WINDUP: at a rail, integrate only in the direction that comes back
     * off it, so a long saturation cannot store an overshoot. */
    if ((rt < 1.0 - g_rate_cap && bias > g_rate_bias) ||
        (rt > 1.0 + g_rate_cap && bias < g_rate_bias))
        bias = g_rate_bias;
    g_rate_bias = bias;
    rt = 1.0 - g_rate_bias - SL_RATE_KP * e;
    /* FILL OR SUSTAINED: classified by whether the loop has reached its target
     * once. Half a device period is the threshold because that is the finest
     * band the queue is observable in - the device consumes a whole period at
     * a time - so a tighter one would be a coin toss on the sawtooth. */
    if (!g_rate_locked) {
        double tol = period != 0 ? 0.5 * (double) period / (double) br
                                 : 0.5 * g_rate_target;
        if (e <= tol && e >= -tol) g_rate_locked = 1;
        else g_rate_fill_s += dt;
    }
    if (g_rate_locked) g_rate_blocks_steady++;
    if (rt > 1.0 + g_rate_cap)      { rt = 1.0 + g_rate_cap; g_rate_sat++;
                                      if (g_rate_locked) g_rate_sat_steady++;
                                      else g_rate_sat_fill++; }
    else if (rt < 1.0 - g_rate_cap) { rt = 1.0 - g_rate_cap; g_rate_sat++;
                                      if (g_rate_locked) g_rate_sat_steady++;
                                      else g_rate_sat_fill++; }

    /* UNDER ONE PERIOD OF RESERVE THE LOOP STOPS ASKING TO DRAIN FURTHER - the
     * raw reading, not the smoothed one, because this is about the reserve
     * right now.
     *
     * WHAT THIS DOES AND DOES NOT DO, measured, because an earlier revision of
     * this comment said "never remove frames with under one period in reserve"
     * and that is not what the code achieves. Only the TARGET becomes unity;
     * the applied ratio then returns to unity at the slew limit, 10 ppm a
     * block, so frames continue to be removed on the way back. The fixture's
     * `gulp` arm drives the ratio to about -1415 ppm with a standing deep
     * queue and then has the device swallow the whole queue at once, which is
     * the only shape here that reaches this branch at all. Measured over 600 s
     * of that arm: this branch fired on 3 blocks, 140 blocks were under one
     * period while the applied ratio was still negative, and 72 frames - 3.3
     * ms of 13228530 frames - were removed during those blocks.
     *
     * IT IS THEREFORE NOT A STARVATION PREVENTER, and the same arm shows why
     * it cannot be: the 4 starvations in it come from the device consuming the
     * entire queue in one instant, and 3.3 ms of withheld frames cannot offset
     * a 46 ms period however they are scheduled. Removing this branch
     * entirely (a compiling mutant) changed no measured outcome in that arm -
     * same starvations, same frames removed, same queue trajectory, only the
     * `floored` counter differed - so NO TEST HERE VALIDATES ITS EFFECT. It is
     * kept because the direction is right and it costs one comparison, and it
     * is documented as unvalidated rather than described as a guarantee.
     *
     * An immediate jump to unity would make it effective, and was not taken:
     * it would move the applied ratio by up to the whole 3500 ppm cap within
     * one block, 350 times the slew limit that exists specifically to keep
     * rate changes gradual, to recover 3.3 ms. */
    if (period != 0 && q < period && rt < 1.0) {
        rt = 1.0;
        g_rate_floor++;
    }

    d = rt - g_rate_ratio;
    if (d > SL_RATE_SLEW)  d = SL_RATE_SLEW;
    if (d < -SL_RATE_SLEW) d = -SL_RATE_SLEW;
    g_rate_ratio += d;

    g_rate_blocks++;
    {
        double ppm = (g_rate_ratio - 1.0) * 1e6;

        if (g_rate_blocks == 1) { g_rate_ppm_min = g_rate_ppm_max = ppm; }
        else {
            if (ppm < g_rate_ppm_min) g_rate_ppm_min = ppm;
            if (ppm > g_rate_ppm_max) g_rate_ppm_max = ppm;
        }
    }
    return g_rate_ratio;
}

/* Hand one block to SDL in the device's byte order, at the host playback rate,
 * at the master gain - in that order, and the order is the contract.
 *
 * The unattenuated, already-native, uncorrected case queues the caller's own
 * bytes exactly as it always did - no copy, no arithmetic, the identical byte
 * stream. Any other case goes through the scratch blocks, never the caller's
 * buffer: that buffer is the game's audio arena, the RSP wrote it, and the
 * recorder has already read it. */
static void sl_audio_queue_out(const void *buf, unsigned int len, int pct)
{
    static short tmp[8192];
    static short conv[SL_RATE_OUTMAX * 2];
    const unsigned char *p = (const unsigned char *) buf;
    unsigned int left = len;
    double ratio = sl_audio_rate_update(len) *
                   (g_output_convert ? (double) g_obt_freq /
                                       (double) g_ai_rate : 1.0);
    /* THE RESAMPLER RUNS FROM THE FIRST BLOCK WHENEVER IT IS ENABLED, at
     * whatever ratio the loop has - which starts at exactly 1.0 and is an
     * exact identity there.
     *
     * WHAT THE ALTERNATIVE COSTS, measured rather than assumed. Engaging the
     * kernel only once the ratio leaves unity saves a copy per block. An
     * earlier revision of this comment claimed that it would also put a fade
     * or a step in the middle of audible material, because the FIFO would
     * start with zero history. THAT CLAIM WAS WRONG and the mutant disproved
     * it: at a ratio this close to unity the kernel is a near delta at phase
     * 0, so its first output frame reads the first real input frame and the
     * zero history carries almost no weight; by the time the fractional phase
     * has grown, real history exists. The late-start variant was built, it
     * compiled, and the onset case's step and deviation measurements did not
     * distinguish it from this code (both 9281 worst step against the
     * material's own 9268, both 80 counts of deviation).
     *
     * WHAT IT DOES COST is WHEN the lookahead is paid for. The kernel holds 16
     * frames back once per stream. Running it throughout pays that at the
     * opening of the stream, where the measured recording carries 1.35 s of
     * full-window silence. Engaging later pays it at the activation instead: a
     * 0.73 ms output discontinuity in the middle of audible material. That is
     * the reason this line is unconditional, and it is what the onset case
     * asserts - phase 1 must be short by exactly one holdback and no more,
     * which the late-start mutant fails (264600 samples against 264568). */
    int correcting = g_rate_enabled || g_output_convert;

    /* A block that is not a whole number of stereo s16 frames cannot be
     * resampled as frames. Production submits whole frames. In the 48 kHz
     * route, refuse a malformed block rather than play it at the wrong rate. */
    if (correcting && (len & 3u) != 0) {
        g_rate_bypass++;
        if (g_output_convert) {
            g_output_invalid_blocks++;
            fprintf(stderr, "sightline audio: malformed output block (%u B)\n", len);
            return;
        }
        g_rate_ratio = 1.0;
        sl_audio_rate_reset();
        correcting = 0;
    }
    if (!correcting && !g_swap && pct >= SL_MASTER_VOLUME_MAX) {
        sl_audio_output_submit((const short *) buf, len / 2);
        return;
    }
    while (left >= 2) {
        unsigned int chunk = left / 2;                 /* s16 samples */
        unsigned int i, nsamp;
        short *src;

        if (chunk > (g_output_convert ? 2048u : 8192u))
            chunk = g_output_convert ? 2048u : 8192u;
        if (correcting) chunk &= ~1u;                  /* whole stereo frames */
        if (chunk == 0) break;
        if (g_swap) {
            /* N64 DRAM order is big-endian; the host device wants native. */
            for (i = 0; i < chunk; i++)
                tmp[i] = (short) ((p[2 * i] << 8) | p[2 * i + 1]);
        } else {
            memcpy(tmp, p, (size_t) chunk * 2);
        }
        src = tmp;
        nsamp = chunk;
        if (correcting) {
            unsigned int fr = sl_audio_rate_run(tmp, chunk / 2, conv,
                                                SL_RATE_OUTMAX, ratio);
            /* Zero is not a failure: the kernel's lookahead holds the tail of
             * a block back, and holding frames is not losing them. Queueing
             * `tmp` as well would DUPLICATE what the FIFO already took. */
            src = conv;
            nsamp = fr * 2;
            if (g_rate_enabled) {
                g_rate_in_frames  += (long long) (chunk / 2);
                g_rate_out_frames += (long long) fr;
            }
            if (g_output_convert) {
                g_output_in_frames += chunk / 2;
                g_output_converted_frames += fr;
                g_output_expected_frames += (double) (chunk / 2) * ratio;
            }
        }
        if (nsamp != 0) {
            sl_audio_master_apply(src, src, nsamp, pct);
            /* MEASURED ONLY WHEN THE DEVICE TOOK IT, so HOSTGAIN counts bytes
             * handed over rather than bytes prepared. */
            sl_audio_output_submit(src, nsamp);
        }
        p    += chunk * 2;
        left -= chunk * 2;
    }
}

/* START THE DEVICE once the reserve is deep enough, or at the latest on the
 * first submit that carries a non-zero sample. Called from sl_audio_submit
 * after the bytes have reached SDL, so the queue it reads already includes
 * them.
 *
 * THE TWO EXITS, and why there is no timer. The threshold exit is the point
 * of the thing: the queue starts at the depth the rate loop holds it at
 * instead of being walked up to it over half a minute. The AUDIBLE exit is
 * what bounds the wait without a clock - it cannot hold past the first
 * non-zero sample, so every byte it ever holds back is a zero, and there is
 * no state in which a slow or silent producer leaves the device stopped while
 * audio is waiting to be heard. A run that produces nothing at all never
 * reaches either exit and stays paused, which is the same silence either way
 * and is reported as such.
 *
 * g_nonzero is counted in sl_audio_submit before the host stage, so by the
 * time this runs it already includes the block just queued.
 */
static void sl_audio_preroll_tick(void)
{
    static int resolved;
    unsigned int q;

    if (!g_preroll)
        return;
    if (!resolved) {
        const char *p = getenv("SL_AUDIO_PREROLL");
        double s = -1.0;
        unsigned int br = sl_audio_device_byte_rate();

        resolved = 1;
        if (p != NULL && *p != 0)
            s = atof(p);
        if (s < 0.0)
            s = sl_audio_rate_target_seconds();   /* 0 when the loop is off */
        /* A ceiling, so a mistyped variable cannot hold the device stopped for
         * a long time on a stream that happens to stay silent. One second is
         * far above any target this transport uses (0.1161 s on the measured
         * host) and far below the 1.35 s of leading silence measured there, so
         * it bounds a typo without bounding the mechanism. */
        if (s > 1.0)
            s = 1.0;
        if (s <= 0.0 || br == 0) {
            g_preroll_bytes = 0;
            g_preroll = 0;
            /* The three ways there is no threshold are kept apart in the text,
             * because a test that pins the mechanism off has to be able to read
             * back that THAT is why it is off. */
            g_preroll_why = (br == 0) ? "no device byte rate"
                            : (p != NULL && *p != 0)
                              ? "disabled by SL_AUDIO_PREROLL"
                              : "no threshold (rate loop off)";
            SDL_PauseAudioDevice(g_dev, 0);
            fprintf(stderr, "sightline audio: pre-roll inert (%s) - the device "
                            "starts at the first submit, as it did before\n",
                    g_preroll_why);
            return;
        }
        g_preroll_bytes = (unsigned int) (s * (double) br);
        g_preroll_bytes &= ~3u;                   /* whole stereo s16 frames */
        fprintf(stderr, "sightline audio: pre-roll armed - the device starts "
                        "when the queue first reaches %u B (%.4f s), or at the "
                        "first non-zero sample, whichever comes first\n",
                g_preroll_bytes, (double) g_preroll_bytes / (double) br);
    }
    q = sl_audio_queued();
    if (q >= g_preroll_bytes)
        g_preroll_why = "the queue reached the threshold";
    else if (g_nonzero != 0)
        g_preroll_why = "the first non-zero sample arrived";
    else {
        g_preroll_submits++;
        return;
    }
    g_preroll = 0;
    g_preroll_started_at = q;
    SDL_PauseAudioDevice(g_dev, 0);
    {
        unsigned int br = sl_audio_device_byte_rate();

        fprintf(stderr, "sightline audio: pre-roll released after %llu "
                        "submit(s) - %s; the device starts with %u B "
                        "(%.4f s) in reserve, and every byte of it is the "
                        "game's own\n",
                g_preroll_submits, g_preroll_why, q,
                br ? (double) q / (double) br : 0.0);
    }
}

int sl_audio_preroll_state(unsigned int *threshold_bytes,
                           unsigned long long *held_submits,
                           unsigned int *started_at_bytes,
                           const char **why)
{
    if (threshold_bytes)  *threshold_bytes = g_preroll_bytes;
    if (held_submits)     *held_submits = g_preroll_submits;
    if (started_at_bytes) *started_at_bytes = g_preroll_started_at;
    if (why)              *why = g_preroll_why;
    return g_preroll;
}

static void sl_audio_prime_bound(void)
{
    static int init;
    static double floor_s;             /* 0 = off, the default */
    static unsigned char zeros[32768];
    unsigned int br, floor_b, q;

    if (g_nonzero != 0)
        return;                        /* audible audio has started; never again */
    if (!init) {
        const char *p = getenv("SL_AUDIO_PRIME");
        if (p != NULL && *p != 0) floor_s = atof(p);
        init = 1;
    }
    if (floor_s <= 0.0)
        return;
    br = sl_audio_device_byte_rate();
    if (br == 0)
        return;
    floor_b = (unsigned int) (floor_s * (double) br);
    if (floor_b > sizeof zeros) floor_b = sizeof zeros;
    floor_b &= ~3u;                    /* whole stereo s16 frames */
    if (floor_b == 0)
        return;
    q = sl_audio_queued();
    if (q <= floor_b)
        return;
    SDL_ClearQueuedAudio(g_dev);
    /* THE QUEUE IDENTITY SURVIVES THE TRIM. The clear removes q bytes the
     * device never played, so without this the bytes-added counter would carry
     * them forever and every consumption figure derived from it afterwards
     * would be too large by that much. The re-queue below adds its own bytes
     * through the sink, which counts them. */
    g_dev_in -= q;
    sl_audio_queue(zeros, floor_b);
    g_prime_clears++;
    g_prime_dropped += q - floor_b;
}

/* The first audible submit follows only silence in the device queue. A boot
 * catch-up can leave several hundred milliseconds of that silence queued;
 * the rate loop would need tens of seconds to remove it without touching
 * samples. Replace the surplus once, before the first audible block enters
 * SDL. Keep the full rate-loop target as reserve, unlike the diagnostic
 * SL_AUDIO_PRIME floor, which can starve when set below two device periods. */
static void sl_audio_onset_trim(void)
{
    static unsigned char zeros[32768];
    static int enabled = -1;
    unsigned int br, q, keep, left;
    double target;

    if (enabled < 0) {
        const char *p = getenv("SL_AUDIO_ONSET_TRIM");
        enabled = !(p != NULL && *p == '0');
    }
    /* The fake queue seam has no matching clear operation. Its virtual queue
     * must never be changed through SDL's separate real queue. */
    if (!enabled || !g_open || g_sink != NULL || g_qsize != NULL)
        return;
    br = sl_audio_device_byte_rate();
    target = sl_audio_rate_target_seconds();
    if (br == 0 || target <= 0.0 || g_dev_buf_bytes == 0)
        return;
    keep = (unsigned int) (target * (double) br) & ~3u;
    q = sl_audio_queued();
    g_onset_before = q;
    g_onset_after = q;
    if (keep == 0 || q <= keep + g_dev_buf_bytes)
        return;

    SDL_ClearQueuedAudio(g_dev);
    g_dev_in -= q;                 /* cleared silence was never consumed */
    left = keep;
    while (left != 0) {
        unsigned int n = left < sizeof zeros ? left : sizeof zeros;
        if (!sl_audio_queue(zeros, n))
            break;
        left -= n;
    }
    g_onset_trimmed = q - (keep - left);
    g_onset_after = sl_audio_queued();
}

/* ---- THE PER-SUBMIT EXCURSION RECORD -------------------------------------
 *
 * The schema, the triggers, what they are NOT, and the volume bound are all in
 * sl_audio.h; this is the mechanism. Three properties are load-bearing here
 * and each is implemented rather than intended:
 *
 *   IT CANNOT TOUCH THE STREAM. Nothing below writes to a sample buffer,
 *   returns a value the submit path branches on, or calls the sink, the rate
 *   stage or the gain. It reads counters and prints. So PCM output, the AI
 *   model and the simulation are unreachable from it by construction, not by
 *   review - which is the same argument the dump tap rests on.
 *
 *   IT IS BOUNDED BY A COUNT, NOT BY A RATE. The cap is on episodes printed
 *   over the whole run. A pathological session that trips a trigger on every
 *   submit for an hour prints the same 256 lines a session that trips 256
 *   episodes does, and says how many it dropped.
 *
 *   A ZERO CARRIES ITS DENOMINATOR. observed= is the audible-phase submits the
 *   emitter actually looked at. episodes=0 with observed=0 means nothing was
 *   measured; episodes=0 with observed large means nothing happened. One
 *   number without the other has been read as the wrong one of those before.
 */
#define SL_EV_CAP_DEF    256u      /* episodes printed, whole run */
#define SL_EV_SPAN_DEF   10.0      /* s, longest episode before it splits */
#define SL_EV_CLEAR      8u        /* clean submits that close an episode */
#define SL_EV_DEEP_PER   2.0       /* device periods above target = "deep" */
#define SL_EV_GAP_BLOCKS 2.5       /* block durations that make a gap a stall */
/* How many times its own mean the worst wall-per-service interval has to be
 * before AUDIODRAIN says the frame was blocked in words. Four, so that a
 * single missed VI slot and the ordinary two-services-per-submit jitter cannot
 * reach it: on the measured case the ratio is two orders of magnitude. */
#define SL_DRAIN_BLOCKED_RATIO 4.0

static int    g_ev_init;
static int    g_ev_on = 1;
static unsigned long long g_ev_cap = SL_EV_CAP_DEF;
static double g_ev_span = SL_EV_SPAN_DEF;
static double g_ev_deep_s;         /* 0 = derive from the target */
static double g_ev_gap_s;          /* 0 = derive from the block and period */

static double g_ev_t0;             /* the first audible submit's clock reading */
static int    g_ev_t0_set;
static double g_ev_prev_t;         /* previous audible submit, for the gap */
static int    g_ev_prev_set;
static unsigned long long g_ev_observed;      /* audible-phase submits seen */
static unsigned long long g_ev_episodes, g_ev_emitted, g_ev_suppressed;
static unsigned long long g_ev_bytes;         /* bytes this emitter printed */
static unsigned long long g_ev_trig[7];       /* per-kind submit counts, run */

/* The run-wide extremes, each with the submit it happened at - the one thing
 * a cumulative counter cannot carry and the first thing a reader asks for. */
static double g_ev_gap_worst;
static unsigned long long g_ev_gap_worst_ord;
static double g_ev_gap_worst_wall;
static unsigned int g_ev_q_lowest = 0xffffffffu, g_ev_q_highest;
static unsigned long long g_ev_q_low_ord, g_ev_q_high_ord;
static double g_ev_q_low_wall, g_ev_q_high_wall;

/* THE DRAIN-SERVICE ATTRIBUTION, run-wide. g_ai_drains counts the producer
 * thread's retraces (see its declaration); these are the readings of it an
 * archive needs.
 *
 * THE UNIT IS WALL TIME PER SERVICE, not a count, and that is the whole of why
 * this is worth measuring. The drain service and the submit come from the SAME
 * retrace, so a frame that blocks takes both away together: the submit that
 * ends a blocked frame carries a long gap and an ORDINARY drain delta, because
 * the retraces that should have happened simply never did. A count therefore
 * discriminates nothing. Wall seconds per service does: it is one VI period in
 * ordinary running (about 0.0167 s at 60 Hz) and the whole stall divided by the
 * two or three services that bracket it when a frame blocked.
 *
 *   g_ev_drain_first/last   the service count at the first and last observed
 *                           submit, so every figure below has a denominator
 *   g_ev_svc_max            the largest wall seconds per service across one
 *                           submit, with where it happened and the delta it
 *                           was divided by
 *   g_ev_gap_worst_dr       services across the submit that carried the run's
 *                           worst gap
 */
static unsigned long long g_ev_drain_first, g_ev_drain_last;
static unsigned long long g_ev_gap_worst_dr;
static double g_ev_svc_max;
static unsigned long long g_ev_svc_max_ord, g_ev_svc_max_dr;
static double g_ev_svc_max_wall, g_ev_svc_max_gap;
static double g_ev_first_wall, g_ev_last_wall;

/* The open episode. */
static int    g_ev_open;
static unsigned int g_ev_clear;                /* clean submits since a trigger */
static int    g_ev_continued;
static const char *g_ev_kind = "";
static double g_ev_from_wall, g_ev_to_wall;
static unsigned long long g_ev_from_ord, g_ev_to_ord, g_ev_submits;
static unsigned int g_ev_qpre_min, g_ev_qpre_max;
static unsigned int g_ev_qpost_min, g_ev_qpost_max;
static double g_ev_gap_max, g_ev_gap_sum;
static unsigned long long g_ev_gap_max_ord;
static double g_ev_gap_max_wall;
static double g_ev_blk_min, g_ev_blk_max;
static double g_ev_ppm_min, g_ev_ppm_max;
static unsigned long long g_ev_n[7];

enum { EV_EMPTY, EV_LOW, EV_DEEP, EV_GAP, EV_QFAIL, EV_SAT, EV_FLOOR };
static const char *const g_ev_names[7] = {
    "empty", "low", "deep", "gap", "qfail", "sat", "floor"
};

/* WHICH TRIGGERS OPEN AN EPISODE, and the order is the kind= precedence.
 *
 * GAP COMES FIRST because it is the only one that ATTRIBUTES: a thin queue says
 * the reserve ran down, and a late submit says which side ran it down. A submit
 * that is both late and thin is one event with a known cause, and reporting it
 * as `low` would throw the cause away.
 *
 * SATURATION AND THE LOW-RESERVE FLOOR ARE RECORDED BUT DO NOT OPEN ONE.
 * MEASURED on a 335 s recorded session: the correction was at its limit on
 * 2339 of 10050 blocks, 1215 of them after the queue had reached the target.
 * Saturation in runs of that size is the loop working, not an excursion, and
 * letting it open episodes would spend the whole line budget on it and crowd
 * out the thin-queue evidence this record exists for. Both still appear as
 * n_sat / n_floor on every episode's line and as trig_sat / trig_floor on the
 * summary, so a reader can see what the loop was doing during an excursion. */
static const int g_ev_opens[5] = { EV_GAP, EV_EMPTY, EV_LOW, EV_DEEP, EV_QFAIL };

static void sl_audio_ev_resolve(void)
{
    const char *p;

    if (g_ev_init)
        return;
    g_ev_init = 1;
    p = getenv("SL_AUDIO_EV");
    g_ev_on = !(p != NULL && *p == '0');
    p = getenv("SL_AUDIO_EV_MAX");
    if (p != NULL && *p != 0) {
        double v = atof(p);
        /* A REFUSAL, not a clamp, above the ceiling: the cap is the only thing
         * bounding this emitter's output, so a mistyped one must not quietly
         * become a licence to fill a log. 65536 lines is about 25 MB. */
        if (v >= 0.0 && v <= 65536.0) g_ev_cap = (unsigned long long) v;
    }
    p = getenv("SL_AUDIO_EV_SPAN");
    if (p != NULL && *p != 0) {
        double v = atof(p);
        if (v > 0.0 && v <= 3600.0) g_ev_span = v;
    }
    p = getenv("SL_AUDIO_EV_DEEP");
    if (p != NULL && *p != 0) {
        double v = atof(p);
        if (v > 0.0 && v <= 60.0) g_ev_deep_s = v;
    }
    p = getenv("SL_AUDIO_EV_GAP");
    if (p != NULL && *p != 0) {
        double v = atof(p);
        if (v > 0.0 && v <= 60.0) g_ev_gap_s = v;
    }
}

/* The deep threshold in bytes: the depth the loop steers at plus two periods,
 * so "deep" means a standing delay the correction is not holding, rather than
 * the top of the sawtooth it holds the queue on. With the correction off there
 * is no target, so the same reference the fixture uses for an uncorrected arm
 * applies - SL_RATE_PERIODS periods - and the two periods are added to that. */
static unsigned int sl_audio_ev_deep_bytes(unsigned int br)
{
    double t = g_ev_deep_s;

    if (t <= 0.0) {
        double base = g_rate_enabled && g_rate_target > 0.0
                    ? g_rate_target
                    : (g_dev_buf_bytes != 0
                       ? SL_RATE_PERIODS * (double) g_dev_buf_bytes / (double) br
                       : 0.1);
        t = base + SL_EV_DEEP_PER
                   * (g_dev_buf_bytes != 0
                      ? (double) g_dev_buf_bytes / (double) br : 0.04);
    }
    return (unsigned int) (t * (double) br);
}

static void sl_audio_ev_flush(int open)
{
    unsigned int br = sl_audio_device_byte_rate();
    double inv = br != 0 ? 1.0 / (double) br : 0.0;

    if (!g_ev_open)
        return;
    g_ev_open = 0;
    if (g_ev_emitted >= g_ev_cap) {
        g_ev_suppressed++;
        return;
    }
    g_ev_emitted++;
    /* The byte count is what was WRITTEN, so the summary's volume figure is a
     * measurement of this emitter rather than an estimate of it. fprintf
     * returns negative on a write error; that contributes nothing rather than
     * wrapping to an enormous count. */
    {
        int wrote = fprintf(stderr,
        "AUDIOEV #%llu kind=%s from_wall=%.3f to_wall=%.3f span=%.3f "
        "from_ord=%llu to_ord=%llu submits=%llu "
        "q_pre_min=%uB=%.4fs q_pre_max=%uB=%.4fs "
        "q_post_min=%uB=%.4fs q_post_max=%uB=%.4fs "
        "gap_max=%.4fs gap_max_ord=%llu gap_max_wall=%.3f gap_mean=%.4fs "
        "blk_min=%.4fs blk_max=%.4fs ppm_min=%+.1f ppm_max=%+.1f "
        "n_empty=%llu n_low=%llu n_deep=%llu n_gap=%llu n_qfail=%llu "
        "n_sat=%llu n_floor=%llu open=%d continued=%d\n",
        g_ev_episodes, g_ev_kind, g_ev_from_wall, g_ev_to_wall,
        g_ev_to_wall - g_ev_from_wall,
        g_ev_from_ord, g_ev_to_ord, g_ev_submits,
        g_ev_qpre_min, (double) g_ev_qpre_min * inv,
        g_ev_qpre_max, (double) g_ev_qpre_max * inv,
        g_ev_qpost_min, (double) g_ev_qpost_min * inv,
        g_ev_qpost_max, (double) g_ev_qpost_max * inv,
        g_ev_gap_max, g_ev_gap_max_ord, g_ev_gap_max_wall,
        g_ev_submits ? g_ev_gap_sum / (double) g_ev_submits : 0.0,
        g_ev_blk_min, g_ev_blk_max, g_ev_ppm_min, g_ev_ppm_max,
        g_ev_n[EV_EMPTY], g_ev_n[EV_LOW], g_ev_n[EV_DEEP], g_ev_n[EV_GAP],
        g_ev_n[EV_QFAIL], g_ev_n[EV_SAT], g_ev_n[EV_FLOOR],
        open, g_ev_continued);
        if (wrote > 0) g_ev_bytes += (unsigned long long) wrote;
    }
}

/* WHAT COUNTS AS A GAP, in ONE place. The record's `gap` trigger and the
 * post-gap device hold below both ask this question, and a hold armed on a
 * boundary the record does not report would be a mechanism acting on a
 * condition no archive could see.
 *
 * Derived from the block that just arrived unless SL_AUDIO_EV_GAP overrode it:
 * SL_EV_GAP_BLOCKS block durations, with one device period as the floor so a
 * run whose blocks are shorter than a period cannot make every submit a gap.
 * Returns 0 when there is no device byte rate, which both callers treat as
 * "no threshold" rather than as "every gap qualifies". */
static double sl_audio_gap_threshold(double blk, unsigned int br,
                                     unsigned int period)
{
    double thr = g_ev_gap_s;

    if (thr <= 0.0) {
        double a = SL_EV_GAP_BLOCKS * blk;
        double b = (period != 0 && br != 0) ? (double) period / (double) br : 0.0;

        thr = a > b ? a : b;
    }
    return thr;
}

/* One submit's worth of sampling. `q_pre` is the depth the census read before
 * the block was handed over and `q_post` the depth once it had been, so the
 * two bracket this block's own effect on the queue; both are in the device's
 * own byte format, as every depth in this file is.
 *
 * CALLED ONLY IN THE AUDIBLE PHASE - see the boundary note in sl_audio.h. */
static void sl_audio_ev_tick(unsigned int len, unsigned int q_pre,
                             unsigned int q_post)
{
    unsigned int br, period, deep;
    double now, wall, gap, blk, ppm;
    int kind = -1, i;
    int trig[7];
    static unsigned long long sat_prev, floor_prev, qfail_prev, drain_prev;
    unsigned long long d_sat, d_floor, d_qfail, d_drain;

    sl_audio_ev_resolve();
    br = sl_audio_device_byte_rate();
    if (!g_ev_on || br == 0)
        return;

    now = sl_audio_now();
    if (!g_ev_t0_set) { g_ev_t0 = now; g_ev_t0_set = 1; }
    wall = now - g_ev_t0;
    /* THE FIRST AUDIBLE SUBMIT HAS NO PREVIOUS ONE, so it has no gap - and a
     * gap measured from an unset origin would be the whole boot phase and
     * would open a spurious episode on every run. It is reported as 0 and
     * excluded from the gap trigger, which is the same exclusion the census
     * makes at the same submit and for the same reason. */
    gap = g_ev_prev_set ? now - g_ev_prev_t : 0.0;
    g_ev_prev_t = now;
    g_ev_prev_set = 1;
    g_ev_observed++;

    blk = (double) len / (double) sl_audio_source_byte_rate();
    ppm = sl_audio_rate_applied_ppm();
    period = g_dev_buf_bytes;
    deep = sl_audio_ev_deep_bytes(br);

    /* SEEDED AT THE PHASE BOUNDARY, for the same reason the gap is: these three
     * triggers are DELTAS of cumulative counters, and the counters run during
     * the boot phase, which this record does not cover. Left at zero, the first
     * audible submit's delta is everything that happened while the level was
     * loading, so that one submit is reported as having saturated, floored or
     * been refused when it did nothing of the kind - and `qfail` OPENS an
     * episode, so a device refusal during loading would start a spurious
     * episode attributed to the wrong submit, in a record whose purpose is
     * attribution. The first observed submit therefore seeds the baselines and
     * reports all three deltas as zero; every later submit is a true
     * difference. The start-up arm of the host-queue gate is where this is
     * visible: it reports more saturated blocks over the run (HOSTRATE
     * saturated=) than it reports submits that saturated inside the audible
     * phase (AUDIOEVSUM trig_sat=), so saturation does occur before the first
     * audible block and did reach that submit's delta. */
    if (g_ev_observed == 1) {
        sat_prev   = g_rate_sat;
        floor_prev = g_rate_floor;
        qfail_prev = g_q_fail;
        /* The drain counter is seeded for the same reason and recorded as the
         * span's lower end, so `drains=` below is the count over the submits
         * this record observed rather than over the whole process. */
        drain_prev = g_ai_drains;
        g_ev_drain_first = g_ai_drains;
    }
    d_sat   = g_rate_sat   - sat_prev;   sat_prev   = g_rate_sat;
    d_floor = g_rate_floor - floor_prev; floor_prev = g_rate_floor;
    d_qfail = g_q_fail     - qfail_prev; qfail_prev = g_q_fail;
    d_drain = g_ai_drains  - drain_prev; drain_prev = g_ai_drains;
    g_ev_drain_last = g_ai_drains;
    if (g_ev_observed == 1) g_ev_first_wall = wall;
    g_ev_last_wall = wall;
    /* THE FIRST OBSERVED SUBMIT IS EXCLUDED, exactly as the gap is: it has no
     * previous submit, so its interval would span the whole boot phase and
     * every run would report one enormous service interval that never happened.
     *
     * The delta is floored at one rather than guarded against zero: a service
     * count of zero across a submit means the same thing as a count of one for
     * this measure - the service ran at most once in that wall time - and a
     * floor keeps the units seconds-per-service in both cases instead of
     * producing an infinity a reader has to interpret. */
    if (g_ev_observed > 1) {
        unsigned long long dr = d_drain != 0 ? d_drain : 1;
        double svc = gap / (double) dr;

        if (svc > g_ev_svc_max) {
            g_ev_svc_max = svc;
            g_ev_svc_max_ord = sl_ai_submits;
            g_ev_svc_max_wall = wall;
            g_ev_svc_max_dr = d_drain;
            g_ev_svc_max_gap = gap;
        }
    }

    for (i = 0; i < 7; i++) trig[i] = 0;
    if (q_pre == 0)                                   trig[EV_EMPTY] = 1;
    else if (period != 0 && q_pre < period)           trig[EV_LOW] = 1;
    if (q_pre > deep)                                 trig[EV_DEEP] = 1;
    {
        double thr = sl_audio_gap_threshold(blk, br, period);

        if (g_ev_prev_set && gap > thr && thr > 0.0 && g_ev_observed > 1)
            trig[EV_GAP] = 1;
    }
    if (d_qfail != 0)                                 trig[EV_QFAIL] = 1;
    if (d_sat != 0)                                   trig[EV_SAT] = 1;
    if (d_floor != 0)                                 trig[EV_FLOOR] = 1;

    for (i = 0; i < 7; i++)
        if (trig[i]) g_ev_trig[i]++;
    for (i = 0; i < 5; i++)
        if (trig[g_ev_opens[i]]) { kind = g_ev_opens[i]; break; }

    /* The run-wide extremes are kept whether or not anything triggered: they
     * are what makes a quiet run's summary a measurement instead of a row of
     * zeros, and the worst gap in a run is often below the trigger. */
    if (gap > g_ev_gap_worst && g_ev_observed > 1) {
        g_ev_gap_worst = gap;
        g_ev_gap_worst_ord = sl_ai_submits;
        g_ev_gap_worst_wall = wall;
        g_ev_gap_worst_dr = d_drain;
    }
    if (q_pre < g_ev_q_lowest) {
        g_ev_q_lowest = q_pre;
        g_ev_q_low_ord = sl_ai_submits;
        g_ev_q_low_wall = wall;
    }
    if (q_pre > g_ev_q_highest) {
        g_ev_q_highest = q_pre;
        g_ev_q_high_ord = sl_ai_submits;
        g_ev_q_high_wall = wall;
    }

    /* THE SPAN CAP, applied only when this submit WOULD EXTEND the episode:
     * an excursion that outlives the span is closed, reported as `continued`,
     * and the next line starts here. Without it a session-long thin queue
     * would print one line at shutdown and nothing while it was happening.
     *
     * The `kind >= 0` condition is what keeps `continued` honest. Split before
     * the triggers are weighed and an episode whose last submit is CLEAN gets
     * closed as continued when in fact nothing continued - a reader would go
     * looking for a following line that does not exist. */
    if (kind < 0) {
        if (g_ev_open && ++g_ev_clear >= SL_EV_CLEAR)
            sl_audio_ev_flush(0);
        return;
    }
    if (g_ev_open && wall - g_ev_from_wall > g_ev_span) {
        g_ev_continued = 1;
        sl_audio_ev_flush(0);
    }
    g_ev_clear = 0;
    if (!g_ev_open) {
        g_ev_open = 1;
        g_ev_episodes++;
        g_ev_kind = g_ev_names[kind];
        g_ev_from_wall = wall;
        g_ev_from_ord = sl_ai_submits;
        g_ev_submits = 0;
        g_ev_qpre_min = g_ev_qpre_max = q_pre;
        g_ev_qpost_min = g_ev_qpost_max = q_post;
        g_ev_gap_max = g_ev_gap_sum = 0.0;
        g_ev_gap_max_ord = sl_ai_submits;
        g_ev_gap_max_wall = wall;
        g_ev_blk_min = g_ev_blk_max = blk;
        g_ev_ppm_min = g_ev_ppm_max = ppm;
        for (i = 0; i < 7; i++) g_ev_n[i] = 0;
        /* `continued` belongs to the line it is printed on, and the split
         * above has already consumed it. */
        if (g_ev_continued) g_ev_continued = 0;
    }
    g_ev_to_wall = wall;
    g_ev_to_ord = sl_ai_submits;
    g_ev_submits++;
    if (q_pre < g_ev_qpre_min) g_ev_qpre_min = q_pre;
    if (q_pre > g_ev_qpre_max) g_ev_qpre_max = q_pre;
    if (q_post < g_ev_qpost_min) g_ev_qpost_min = q_post;
    if (q_post > g_ev_qpost_max) g_ev_qpost_max = q_post;
    g_ev_gap_sum += gap;
    if (gap > g_ev_gap_max) {
        g_ev_gap_max = gap;
        g_ev_gap_max_ord = sl_ai_submits;
        g_ev_gap_max_wall = wall;
    }
    if (blk < g_ev_blk_min) g_ev_blk_min = blk;
    if (blk > g_ev_blk_max) g_ev_blk_max = blk;
    if (ppm < g_ev_ppm_min) g_ev_ppm_min = ppm;
    if (ppm > g_ev_ppm_max) g_ev_ppm_max = ppm;
    for (i = 0; i < 7; i++) g_ev_n[i] += (unsigned long long) trig[i];
}

void sl_audio_excursion_stats(unsigned long long *observed,
                              unsigned long long *episodes,
                              unsigned long long *emitted,
                              unsigned long long *suppressed)
{
    if (observed)   *observed = g_ev_observed;
    if (episodes)   *episodes = g_ev_episodes;
    if (emitted)    *emitted = g_ev_emitted;
    if (suppressed) *suppressed = g_ev_suppressed;
}

/* The unconditional tail, in the same archive family as HOSTQUEUE and for the
 * same reason: a delay report arrives as a folder from someone who did not set
 * a variable first. An open episode is flushed before it, so a run that ended
 * inside an excursion still reports that excursion. */
static void sl_audio_drain_report(void);

static void sl_audio_ev_report(void)
{
    unsigned int br = sl_audio_device_byte_rate();
    double inv = br != 0 ? 1.0 / (double) br : 0.0;
    unsigned int lowest = g_ev_q_lowest == 0xffffffffu ? 0 : g_ev_q_lowest;

    sl_audio_ev_resolve();
    sl_audio_ev_flush(1);
    fprintf(stderr,
        "AUDIOEVSUM on=%d submits=%llu observed=%llu episodes=%llu "
        "emitted=%llu suppressed=%llu cap=%llu span=%.1fs "
        "trig_empty=%llu trig_low=%llu trig_deep=%llu trig_gap=%llu "
        "trig_qfail=%llu trig_sat=%llu trig_floor=%llu "
        "gap_worst=%.4fs gap_worst_ord=%llu gap_worst_wall=%.3f "
        "q_lowest=%uB=%.4fs q_lowest_ord=%llu q_lowest_wall=%.3f "
        "q_highest=%uB=%.4fs q_highest_ord=%llu q_highest_wall=%.3f "
        "thr_low=%uB thr_deep=%uB=%.4fs thr_gap=%s clock=%s bytes=%llu\n",
        g_ev_on, g_submits, g_ev_observed, g_ev_episodes,
        g_ev_emitted, g_ev_suppressed, g_ev_cap, g_ev_span,
        g_ev_trig[EV_EMPTY], g_ev_trig[EV_LOW], g_ev_trig[EV_DEEP],
        g_ev_trig[EV_GAP], g_ev_trig[EV_QFAIL], g_ev_trig[EV_SAT],
        g_ev_trig[EV_FLOOR],
        g_ev_gap_worst, g_ev_gap_worst_ord, g_ev_gap_worst_wall,
        lowest, (double) lowest * inv, g_ev_q_low_ord, g_ev_q_low_wall,
        g_ev_q_highest, (double) g_ev_q_highest * inv, g_ev_q_high_ord,
        g_ev_q_high_wall,
        g_dev_buf_bytes, br ? sl_audio_ev_deep_bytes(br) : 0u,
        br ? (double) sl_audio_ev_deep_bytes(br) * inv : 0.0,
        g_ev_gap_s > 0.0 ? "set" : "per-block",
        g_clock != NULL ? "seam" : "monotonic", g_ev_bytes);
    /* SAID IN WORDS, because the two zeros mean opposite things and a reader
     * scanning for a number will not weigh them. */
    if (g_ev_observed == 0)
        fprintf(stderr, "sightline audio: the excursion record measured NOTHING "
                        "- no submit reached the audible phase with a device "
                        "open, so its zeros are an absence of measurement and "
                        "not an absence of excursions\n");
    sl_audio_drain_report();
}

/* THE DRAIN-SERVICE ATTRIBUTION, one unconditional line beside AUDIOEVSUM.
 *
 * It answers the one question an inter-submit gap leaves open: was the
 * PRODUCER running? g_ai_drains counts the DAC drain service, which runs once
 * per vertical retrace on the same thread that produces and submits the
 * game's audio, so drains and submits are two readings of one thread.
 *
 * THE UNIT IS WALL SECONDS PER SERVICE, NOT A COUNT OF SERVICES, and that is a
 * correction of the obvious design rather than a style choice. Counting the
 * services that ran across one gap discriminates nothing: a frame that blocks
 * takes the retrace AND the submit away together, so the submit that ENDS a
 * blocked frame reports a long gap beside an entirely ordinary service count -
 * the retraces that should have fallen inside the gap never happened, so they
 * cannot be missing from a count that only sees the ones that did. Time per
 * service does discriminate. It is one VI period while the thread is running
 * and the whole stall divided by the two or three services that bracket it
 * while the thread is blocked, so svc_ratio (svc_max against the run's own
 * svc_mean) separates "the producer ran and had nothing to hand over" from
 * "the producer was not reaching the retrace" without assuming a VI rate.
 *
 * A ZERO CARRIES ITS DENOMINATOR, for the same reason the rest of this record
 * does: `span=` and `window=` are both printed, so svc_max=0 over a large span
 * is a measurement, while span=0 means the service was never observed across
 * two audible submits and nothing here was measured at all. That case is said
 * in words rather than left to the reader's arithmetic. */
static void sl_audio_drain_report(void)
{
    unsigned long long span = (g_ev_drain_last >= g_ev_drain_first)
                              ? g_ev_drain_last - g_ev_drain_first : 0;
    double window = g_ev_last_wall - g_ev_first_wall;
    /* The MEAN wall seconds per service over the submits this record observed.
     * It is the reference svc_max is read against, and it is measured from the
     * run rather than assumed from a nominal 60 Hz: a run with the wheel-hold
     * fill or the replay cadence services the drain on its own schedule. */
    double svc_mean = span != 0 && window > 0.0 ? window / (double) span : 0.0;

    fprintf(stderr,
        "AUDIODRAIN observed=%llu drains=%llu span=%llu window=%.3fs "
        "per_submit=%.2f svc_mean=%.4fs svc_max=%.4fs svc_max_ord=%llu "
        "svc_max_wall=%.3f svc_max_gap=%.4fs svc_max_drains=%llu "
        "svc_ratio=%.1f gap_worst=%.4fs gap_worst_ord=%llu "
        "gap_worst_drains=%llu\n",
        g_ev_observed, g_ai_drains, span, window,
        g_ev_observed > 1 ? (double) span / (double) (g_ev_observed - 1) : 0.0,
        svc_mean, g_ev_svc_max, g_ev_svc_max_ord, g_ev_svc_max_wall,
        g_ev_svc_max_gap, g_ev_svc_max_dr,
        svc_mean > 0.0 ? g_ev_svc_max / svc_mean : 0.0,
        g_ev_gap_worst, g_ev_gap_worst_ord, g_ev_gap_worst_dr);
    /* SAID IN WORDS, because the two zeros mean opposite things and because
     * svc_ratio is the one figure in this file that ATTRIBUTES a gap to a side
     * of the transport. */
    if (span == 0 || window <= 0.0)
        fprintf(stderr, "sightline audio: the drain service was not observed "
                        "across two audible submits, so every figure on the "
                        "AUDIODRAIN line is an absence of measurement and not "
                        "an absence of producer stalls\n");
    else if (g_ev_svc_max > SL_DRAIN_BLOCKED_RATIO * svc_mean)
        fprintf(stderr, "sightline audio: the producer's drain service went "
                        "%.4f s between runs at submit %llu (wall %.3f), "
                        "%.0fx its own %.4f s mean, across a %.4f s gap "
                        "carrying %llu service(s) - for that long the thread "
                        "that produces this audio was not reaching the "
                        "retrace, which is a BLOCKED FRAME and not a device "
                        "fault; nothing in this file can shorten it\n",
                g_ev_svc_max, g_ev_svc_max_ord, g_ev_svc_max_wall,
                g_ev_svc_max / svc_mean, svc_mean, g_ev_svc_max_gap,
                g_ev_svc_max_dr);
}

/* ---- THE PER-WINDOW TRANSPORT RECORD (AUDIOWIN / AUDIOWINSUM) ------------
 *
 * WHAT IT IS FOR, and what every line above it cannot do.
 *
 * A queue that grows has exactly three candidate causes and the archive has to
 * name one: the game produced more PCM than real time, the drain side took less
 * than real time, or the producer stopped. The existing lines come close and
 * each falls short in a stated way:
 *
 *   AUDIOLAT   carries the two cumulative quantities the identity needs and is
 *              already present in every ordinary run recording, so a READER
 *              with a script can difference it. It samples once a second; its
 *              queue reading is a single instantaneous sample, so one second's
 *              derived consumption carries up to one whole device period of
 *              phase error - 0.0464 s on the measured host, which is 4.6 per
 *              cent of a one-second window. Per-second rates from it are noise.
 *   AUDIOEV    resolves the producer side exactly, but only where an EPISODE
 *              opened. A window in which nothing tripped a trigger has no
 *              gap_max, no queue band and no ppm range anywhere.
 *   AUDIODRAIN separates "the producer was not running" from "the producer ran
 *              and had nothing to hand over" - run-wide, once, at exit.
 *   HOSTRATE / HOSTQUEUE / HOSTPREROLL  are run totals at exit. A run total
 *              cannot place a 7 s burst inside a 319 s session.
 *
 * So the unit reported here is a WINDOW of wall clock, and the quantities are
 * the ones that CANNOT be recovered by differencing a cumulative counter: a
 * min, a max, a percentile, a longest run, and a per-window rate measured
 * between two submits rather than between two wall-clock samples.
 *
 * HOW CONSUMPTION IS MEASURED, and why it is not derived from the queue depth
 * at the window's edges. Between two consecutive submits NOTHING adds bytes to
 * the device queue - this is a queue-driven device with no callback, and the
 * only writer is the submit path itself. So q_post of one submit and q_pre of
 * the next bracket an interval in which the only thing that can have happened
 * is the device draining, and their difference IS the bytes it took. Summed
 * over a window that is an exact measurement with no dependence on the rate
 * correction, the gain or the block size. The window's d(queued) and the
 * correction's net are printed beside it so the identity
 *
 *     d(queued) = (bytes added) - (bytes consumed)
 *
 * is checkable on the line rather than asserted by this comment.
 *
 * WHAT "THE DRAIN SIDE" MEANS, stated precisely because the obvious reading of
 * it is wrong. The measurement above says what drained SDL's queue. SDL drains
 * it on its own audio thread into the platform mixer, so a low consumption
 * figure covers the endpoint clock, the mixer engine, AND SDL's thread being
 * descheduled or starved - by CPU contention, a long DPC, or anything else that
 * stops that thread. It is NOT by itself a statement about a hardware clock, and
 * no field here can single out which of the three it was. `attrib=drain` names
 * the SIDE of the transport and nothing finer.
 *
 * ONE DISCRIMINATOR INSIDE THAT SIDE, cheap enough to keep: `nodrain_max` is
 * the longest run of consecutive inter-submit intervals in which the queue did
 * not fall at all, with `nodrain_s` for how long that run lasted. A device that
 * takes whole periods at a time cannot drain on every interval even when it is
 * keeping up perfectly - it skips about one interval in every period/block of
 * them - so a short run is the normal sawtooth and `nodrain_exp` prints the
 * length that shape alone can produce. A run far above it is a drain that
 * STOPPED for that long, which is a different fault from a drain that is
 * uniformly slow. It still cannot say WHICH component stopped.
 *
 * THE ATTRIBUTION, and its tolerances. Over a window of span S:
 *
 *   prod_rate  seconds of PCM the game produced per second of wall. Measured
 *              between two submits, so a producer that is exactly on time gives
 *              exactly 1 with no block-quantisation error; what remains is the
 *              arrival phase of the blocks at the two edges, bounded by the
 *              longest block in the window. tol_prod = blk_max / S.
 *   cons_rate  seconds of PCM the drain side took per second of wall. Its error
 *              is the device-period phase at the two edges: tol_cons = period/S.
 *
 * `attrib` names producer when prod_rate is outside 1 +- tol_prod, drain when
 * cons_rate is outside 1 +- tol_cons, both when both are, neither when neither
 * is, and unmeasured when the window holds fewer than two submits. The rates
 * and both tolerances are printed, so the verdict is re-derivable and a reader
 * who disagrees with the thresholds can apply their own. CONSEQUENCE, stated
 * rather than discovered later: at the default 10 s window tol_cons is about
 * 0.46 per cent, so a drift of a tenth of a per cent - which is what an
 * ordinary host clock mismatch looks like - will be reported as `neither` on
 * every single window and must be read off AUDIOWINSUM's run-wide rates, whose
 * tolerance is the same period over the WHOLE run. The per-window line is for
 * bursts; the summary is for drift.
 *
 * VOLUME IS CAPPED BY CONSTRUCTION, on the same terms as the excursion record:
 * at most SL_AUDIO_WIN_MAX lines (default 256) for a whole run, each one line,
 * with the rest counted in the summary's suppressed=. The window is 10 s by
 * default, so the cap covers 42 minutes before it starts suppressing, and
 * AUDIOWINSUM keeps measuring the whole run either way. The gate asserts the
 * width rather than trusting it; see the byte-budget sweep in
 * tools/windows/test-host-queue.ps1.
 *
 * NOTHING IS PRINTED WITHOUT A DEVICE, and nothing outside the audible phase:
 * the sampling sits in the submit path's device branch and is called with the
 * same g_audible_live boundary the census and the excursion record use, for the
 * reason given there. Headless trace replay emits not one byte of this.
 *
 * IT CANNOT TOUCH THE STREAM, by construction and not by review: nothing below
 * writes to a sample buffer, returns a value the submit path branches on, or
 * calls the sink, the rate stage or the gain.
 *
 * WHAT IS DELIBERATELY NOT HERE, to keep the line from duplicating what an
 * archive already carries: the empty / below-period / refused counts and the
 * saturated-block count are all cumulative on AUDIOLAT, so a window's figure is
 * the difference of two of its lines. Only the quantities a difference cannot
 * produce are printed.
 */
#define SL_WIN_SPAN_DEF  10.0      /* s of wall per window */
#define SL_WIN_CAP_DEF   256u      /* lines printed, whole run */
/* Gaps retained for the percentiles. 512 covers 17 s at the measured 30 submits
 * a second, so the default window never overflows; an overflow is counted and
 * printed rather than hidden, and the percentiles then describe the first 512.
 * The sort is an insertion sort over at most this many doubles, once per window
 * - bounded at 512*512/2 comparisons in the worst order and near-linear on the
 * nearly-sorted order real gaps arrive in. */
#define SL_WIN_GAPS      512u

static int    g_wn_init;
static int    g_wn_on = 1;
static unsigned long long g_wn_cap = SL_WIN_CAP_DEF;
static double g_wn_span = SL_WIN_SPAN_DEF;

static double g_wn_t0;
static int    g_wn_t0_set;
static double g_wn_prev_t;
static int    g_wn_prev_set;
static unsigned int g_wn_prev_qpost;
static int    g_wn_prev_qpost_set;

/* The open window. */
static int    g_wn_open;
static unsigned long long g_wn_windows, g_wn_emitted, g_wn_suppressed;
static unsigned long long g_wn_bytes;          /* bytes this emitter printed */
static unsigned long long g_wn_observed;       /* submits it looked at */
static double g_wn_from_wall, g_wn_to_wall;
static unsigned long long g_wn_from_ord, g_wn_to_ord, g_wn_submits;
static unsigned long long g_wn_prod_b, g_wn_devin_b, g_wn_cons_b;
/* THE FED SUBSET, and it is what the drain side is judged on.
 *
 * Nothing adds to the queue between two submits - the only writer is the submit
 * path, and the one other thing that ever removes bytes, the start-up prime
 * trim, returns before it acts once audible audio exists (see
 * sl_audio_prime_bound) - so the queue falls monotonically across an interval.
 * A reading of q_pre above zero at the END of an interval therefore proves the
 * queue was above zero for ALL of it: the drain side was never out of work, and
 * what it took over that interval is attributable to it. An interval that ends
 * at zero says only that the queue ran out somewhere inside it, which is the
 * producer's shortfall and not the drain side's rate.
 *
 * THE EXCLUSION FRAGMENTS THE SPAN, and the tolerance has to follow: see
 * g_wn_fed_runs below. A ONE-PERIOD floor was tried here instead, on the
 * argument that a device taking whole periods idles on a thinner queue, and
 * MEASURED to be worse: on the fixture's drain-pause arm it cut the fed set
 * into 188 stretches, widened the tolerance to 2.3 per cent and lost a true
 * drain-side finding, because the ordinary queue bottom of these arms sits
 * under one period and the intervals it excluded were the device's own
 * period-quantised draining rather than starvation.
 *
 * So consumption is accumulated twice: g_wn_cons_b over every interval, which
 * is what the printed queue identity needs, and g_wn_fed_cons_b over the fed
 * ones only, with g_wn_fed_s their wall span, which is what the verdict uses.
 * MEASURED, not preferred: judging the drain side on the whole span instead
 * named the drain side for the fixture's commanded 510 ms producer stall, in
 * the summary's own words. Excluding the whole WINDOW instead - the first fix
 * tried here - silences the drain side for any run that merely started dry,
 * and a real session does: the player's v0.6.1 captures reach an empty queue
 * seven and eight times during start-up and the load, which under a
 * window-wide rule would have made the drain side unattributable for the whole
 * session. The production rate is NOT restricted this way: bytes the game
 * failed to produce are missing from the whole span, which is exactly what
 * prod_rate has to show. */
static unsigned long long g_wn_fed_cons_b;
static double g_wn_fed_s;
static unsigned int g_wn_fed_runs;             /* contiguous fed stretches */
static int    g_wn_prev_fed;                   /* file-scope: a run can cross */
static unsigned int g_wn_q_from, g_wn_q_to, g_wn_q_min, g_wn_q_max;
static double g_wn_gaps[SL_WIN_GAPS];
static unsigned int g_wn_gap_n;
static unsigned long long g_wn_gap_over;
static double g_wn_gap_max, g_wn_gap_sum;
static double g_wn_blk_max;
static double g_wn_ppm_min, g_wn_ppm_max;
static unsigned long long g_wn_n_floor;
static unsigned long long g_wn_drain_from, g_wn_drain_to;
static unsigned int g_wn_nd_run, g_wn_nd_max;
static double g_wn_nd_run_s, g_wn_nd_max_s;

/* Run-wide, so the summary is a measurement of the whole session whatever the
 * cap did to the lines. */
static double g_wn_run_from, g_wn_run_to;
static unsigned long long g_wn_run_prod_b, g_wn_run_devin_b, g_wn_run_cons_b;
static unsigned long long g_wn_run_fed_cons_b;
static double g_wn_run_fed_s;
static unsigned int g_wn_run_fed_runs;
static unsigned int g_wn_run_q_first, g_wn_run_q_last;
static int    g_wn_run_q_first_set;
/* The run's own low-water mark. Printed rather than acted on: the fed subset
 * above is the exact form of the same signal, and q_min remains the one-glance
 * answer to "did this ever run dry". */
static unsigned int g_wn_run_q_min;
static unsigned int g_wn_run_nd_max;
static double g_wn_run_nd_max_s;
/* THE DEVICE FORMAT, LATCHED at the first sampled submit. The accessors below
 * are read AFTER sl_audio_shutdown - a run's report is read once the device has
 * gone, which is the same reason the rate loop's figures are latched - and
 * sl_audio_device_byte_rate answers zero then, which would turn every rate here
 * into 0.000000 and look like a transport that consumed nothing. */
static unsigned int g_wn_br, g_wn_period;
static unsigned long long g_wn_run_nd_ord;
static double g_wn_run_nd_wall;
static unsigned long long g_wn_verdict[5];     /* indexed by WN_* below */

enum { WN_NEITHER, WN_PRODUCER, WN_DRAIN, WN_BOTH, WN_UNMEASURED };
static const char *const g_wn_vnames[5] = {
    "neither", "producer", "drain", "both", "unmeasured"
};

static void sl_audio_win_resolve(void)
{
    const char *p;

    if (g_wn_init)
        return;
    g_wn_init = 1;
    p = getenv("SL_AUDIO_WIN");
    g_wn_on = !(p != NULL && *p == '0');
    p = getenv("SL_AUDIO_WIN_MAX");
    if (p != NULL && *p != 0) {
        double v = atof(p);
        /* A REFUSAL above the ceiling rather than a clamp, for the reason the
         * excursion record's cap gives: the cap is the only thing bounding this
         * emitter, so a mistyped one must not become a licence to fill a log. */
        if (v >= 0.0 && v <= 65536.0) g_wn_cap = (unsigned long long) v;
    }
    p = getenv("SL_AUDIO_WIN_S");
    if (p != NULL && *p != 0) {
        double v = atof(p);
        if (v >= 0.5 && v <= 3600.0) g_wn_span = v;
    }
}

/* The gap percentiles. An insertion sort over the window's own gaps, because
 * the alternative - qsort - is not declared in this translation unit (the
 * decomp's include/ shadows the system stdlib.h; see docs/porting-hazards.md)
 * and an implicitly declared one is exactly the hazard that truncates pointers
 * on x64. `frac` is 0..1; the index is the nearest-rank convention, which on a
 * one-element window returns that element rather than interpolating a value
 * that was never measured. */
static double sl_audio_win_pct(double *v, unsigned int n, double frac)
{
    unsigned int i;

    if (n == 0)
        return 0.0;
    i = (unsigned int) (frac * (double) (n - 1) + 0.5);
    if (i >= n) i = n - 1;
    return v[i];
}

static void sl_audio_win_sort(double *v, unsigned int n)
{
    unsigned int i, j;

    for (i = 1; i < n; i++) {
        double x = v[i];

        for (j = i; j > 0 && v[j - 1] > x; j--)
            v[j] = v[j - 1];
        v[j] = x;
    }
}

/* The longest run of zero-drain intervals the period-quantised sawtooth can
 * produce on its own while the device is keeping up: a device that takes one
 * whole period at a time skips an interval whenever the block that just arrived
 * did not complete a period, which is period/block of them, plus one for the
 * phase. Returned so the line carries its own reference rather than leaving a
 * reader to work out whether 3 is alarming. */
static unsigned int sl_audio_win_nodrain_exp(double blk, unsigned int period,
                                             unsigned int br)
{
    double p;

    if (br == 0 || period == 0 || !(blk > 0.0))
        return 0u;
    p = (double) period / (double) br / blk;
    return (unsigned int) p + 1u;
}

static void sl_audio_win_flush(int open)
{
    unsigned int br = sl_audio_device_byte_rate();
    double inv = br != 0 ? 1.0 / (double) br : 0.0;
    double span, prod, cons, devin, dq, tol_p, tol_c, svc;
    double fed_cons, fed_rate;
    unsigned long long drains;
    int v;

    if (!g_wn_open)
        return;
    g_wn_open = 0;
    span = g_wn_to_wall - g_wn_from_wall;
    prod  = (double) g_wn_prod_b / (double) sl_audio_source_byte_rate();
    devin = (double) g_wn_devin_b * inv;
    cons  = (double) g_wn_cons_b * inv;
    dq    = ((double) g_wn_q_to - (double) g_wn_q_from) * inv;
    drains = g_wn_drain_to >= g_wn_drain_from
             ? g_wn_drain_to - g_wn_drain_from : 0;
    svc = drains != 0 && span > 0.0 ? span / (double) drains : 0.0;
    fed_cons = (double) g_wn_fed_cons_b * inv;
    fed_rate = g_wn_fed_s > 0.0 ? fed_cons / g_wn_fed_s : 0.0;
    tol_p = span > 0.0 ? g_wn_blk_max / span : 0.0;
    /* The consumption tolerance is one device period PER CONTIGUOUS FED RUN
     * over the fed span, since that is the span its rate is measured over and
     * each run carries its own endpoint phase. On a window whose fed set is in
     * one piece - every window of an ordinary session - this is the one-period
     * figure sl_audio.h documents. */
    tol_c = g_wn_fed_s > 0.0 && br != 0
            ? (double) g_wn_fed_runs * (double) g_dev_buf_bytes * inv
              / g_wn_fed_s : 0.0;
    /* THE VERDICT. Each side is weighed against its own tolerance over its own
     * span: production over the whole window, the drain side over the fed
     * intervals only, for the reason given above the declaration of
     * g_wn_fed_cons_b. The window that holds fewer than two submits has no
     * interval in it at all and is reported as unmeasured rather than as a rate
     * of 0; so is one with no fed interval, where the consumption rate is an
     * absence of measurement and naming `neither` would read as an acquittal.
     *
     * ONE ASYMMETRY SURVIVES THE FED SUBSET, and it is not a defect: a drain
     * side that is persistently FAST is self-limiting. It empties the queue and then consumes exactly
     * what is produced, so cons_rate returns to 1 and the evidence moves to the
     * empty / below-period census, which is where the uncorrected-drift arms
     * show it. Only a TRANSIENT fast drain - a catch-up gulp - is visible here
     * as a high rate. */
    if (g_wn_submits < 2 || !(span > 0.0))
        v = WN_UNMEASURED;
    else {
        int pbad = (prod / span < 1.0 - tol_p) || (prod / span > 1.0 + tol_p);
        int cbad = g_wn_fed_s > 0.0 &&
                   (fed_rate < 1.0 - tol_c || fed_rate > 1.0 + tol_c);

        if (g_wn_fed_s <= 0.0)
            v = pbad ? WN_PRODUCER : WN_UNMEASURED;
        else
            v = pbad && cbad ? WN_BOTH : pbad ? WN_PRODUCER
                                       : cbad ? WN_DRAIN : WN_NEITHER;
    }
    g_wn_verdict[v]++;
    if (g_wn_emitted >= g_wn_cap) {
        g_wn_suppressed++;
        return;
    }
    g_wn_emitted++;
    sl_audio_win_sort(g_wn_gaps, g_wn_gap_n);
    {
        /* The byte count is what was WRITTEN, so the volume figure in the
         * summary is a measurement of this emitter and not an estimate. */
        int wrote = fprintf(stderr,
        "AUDIOWIN #%llu from_wall=%.3f to_wall=%.3f span=%.3f "
        "from_ord=%llu to_ord=%llu submits=%llu "
        "prod=%.4fs prod_rate=%.5f cons=%.4fs cons_rate=%.5f "
        "fed_s=%.4fs fed_runs=%u cons_fed_rate=%.5f corr=%+.4fs dq=%+.4fs "
        "q_from=%.4fs q_to=%.4fs q_min=%.4fs q_max=%.4fs "
        "gap_mean=%.4fs gap_p50=%.4fs gap_p90=%.4fs gap_p99=%.4fs "
        "gap_max=%.4fs gaps=%u gaps_over=%llu "
        "nodrain_max=%u nodrain_s=%.4fs nodrain_exp=%u "
        "drains=%llu svc_mean=%.4fs "
        "ppm_min=%+.1f ppm_max=%+.1f n_floor=%llu "
        "tol_prod=%.5f tol_cons=%.5f attrib=%s open=%d\n",
        g_wn_windows, g_wn_from_wall, g_wn_to_wall, span,
        g_wn_from_ord, g_wn_to_ord, g_wn_submits,
        prod, span > 0.0 ? prod / span : 0.0,
        cons, span > 0.0 ? cons / span : 0.0,
        g_wn_fed_s, g_wn_fed_runs, fed_rate, devin - prod, dq,
        (double) g_wn_q_from * inv, (double) g_wn_q_to * inv,
        (double) g_wn_q_min * inv, (double) g_wn_q_max * inv,
        g_wn_submits ? g_wn_gap_sum / (double) g_wn_submits : 0.0,
        sl_audio_win_pct(g_wn_gaps, g_wn_gap_n, 0.50),
        sl_audio_win_pct(g_wn_gaps, g_wn_gap_n, 0.90),
        sl_audio_win_pct(g_wn_gaps, g_wn_gap_n, 0.99),
        g_wn_gap_max, g_wn_gap_n, g_wn_gap_over,
        g_wn_nd_max, g_wn_nd_max_s,
        sl_audio_win_nodrain_exp(g_wn_blk_max, g_dev_buf_bytes, br),
        drains, svc,
        g_wn_ppm_min, g_wn_ppm_max, g_wn_n_floor,
        tol_p, tol_c, g_wn_vnames[v], open);
        if (wrote > 0) g_wn_bytes += (unsigned long long) wrote;
    }
}

/* One submit's worth of sampling, called beside the excursion record's tick and
 * from the same two places, with the same q_pre / q_post pair and the same
 * audible-phase boundary. It keeps its OWN clock origin and previous-submit
 * reading rather than sharing the record's: the two emitters can be turned off
 * independently, and one that borrowed the other's state would measure nothing
 * when its neighbour was off.
 *
 * THE UNIT IS AN INTERVAL, NOT A SUBMIT, and that is what makes the two rates
 * comparable. A window runs from the submit BEFORE its first counted one to its
 * last, so the blocks it counts and the drain intervals it counts cover exactly
 * the same stretch of wall clock: a producer exactly on time then gives
 * prod_rate of exactly 1 with no block-quantisation error at all, and the
 * consumption error is one device period of phase at the two edges - which
 * telescopes away between neighbouring windows because they share the reading.
 * Counting a submit's PCM against a span that began at that same submit would
 * instead bias every window by one block over its span, which at the default
 * window is 0.33 per cent - larger than the drifts this record exists to find.
 *
 * THE FIRST AUDIBLE SUBMIT IS THE ORIGIN and is counted in observed= and
 * nowhere else: it has no preceding interval, so it has no gap, no consumption
 * and no span to contribute, and its own bytes are already inside the q_post
 * reading the first window starts from. Including its PCM would be the same
 * one-block bias on the first window. */
static void sl_audio_win_tick(unsigned int len, unsigned int q_pre,
                              unsigned int q_post, unsigned int added)
{
    unsigned int br;
    double now, wall, prev_wall, gap, blk, ppm;
    static unsigned long long floor_prev;

    sl_audio_win_resolve();
    br = sl_audio_device_byte_rate();
    if (!g_wn_on || br == 0)
        return;

    now = sl_audio_now();
    if (!g_wn_t0_set) { g_wn_t0 = now; g_wn_t0_set = 1; }
    wall = now - g_wn_t0;
    blk = (double) len / (double) sl_audio_source_byte_rate();
    ppm = sl_audio_rate_applied_ppm();
    g_wn_br = br;
    g_wn_period = g_dev_buf_bytes;
    g_wn_observed++;
    /* The low-reserve guard's count is a DELTA of a counter that also runs
     * during the boot phase, so its baseline is seeded at the first observed
     * submit and that submit reports zero - the same seeding, for the same
     * reason, the excursion record applies to its three delta triggers. */
    if (g_wn_observed == 1) floor_prev = g_rate_floor;
    if (!g_wn_prev_set) {
        /* THE ORIGIN, as the note above says. Everything a later submit needs
         * is recorded and nothing is accumulated. */
        g_wn_prev_t = now;
        g_wn_prev_set = 1;
        g_wn_prev_qpost = q_post;
        g_wn_prev_qpost_set = 1;
        g_wn_run_from = wall;
        g_wn_run_q_first = q_post;
        g_wn_run_q_first_set = 1;
        g_wn_run_q_last = q_post;
        g_wn_run_q_min = q_post;
        g_wn_run_to = wall;
        g_wn_drain_to = g_ai_drains;
        return;
    }
    prev_wall = g_wn_prev_t - g_wn_t0;
    gap = now - g_wn_prev_t;
    g_wn_prev_t = now;

    if (!g_wn_open) {
        g_wn_open = 1;
        g_wn_windows++;
        g_wn_from_wall = prev_wall;
        g_wn_to_wall = wall;
        g_wn_from_ord = g_wn_to_ord = sl_ai_submits;
        g_wn_submits = 0;
        g_wn_prod_b = g_wn_devin_b = g_wn_cons_b = 0;
        g_wn_fed_cons_b = 0;
        g_wn_fed_s = 0.0;
        g_wn_fed_runs = 0;
        g_wn_q_from = g_wn_q_to = g_wn_prev_qpost;
        g_wn_q_min = g_wn_q_max = g_wn_prev_qpost;
        g_wn_gap_n = 0;
        g_wn_gap_over = 0;
        g_wn_gap_max = g_wn_gap_sum = 0.0;
        g_wn_blk_max = blk;
        g_wn_ppm_min = g_wn_ppm_max = ppm;
        g_wn_n_floor = 0;
        g_wn_drain_from = g_wn_drain_to = g_ai_drains;
        g_wn_nd_max = 0;
        g_wn_nd_max_s = 0.0;
    }

    /* THE CONSUMPTION INTERVAL. q_post of the previous submit and q_pre of this
     * one bracket a stretch in which nothing could add to the queue, so their
     * difference is exactly what the drain side took. A negative difference
     * cannot happen on this transport and is treated as zero rather than
     * silently subtracted, which would make a consumption total smaller than
     * the bytes that actually left.
     *
     * THE ZERO-DRAIN RUN IS NOT RESET AT A WINDOW BOUNDARY - a run that
     * straddles one is one run, and splitting it would report two short ones
     * where a drain had stopped once. Each window keeps the longest run it saw
     * any part of; the run itself is file-scope state. */
    if (q_pre > 0u) {
        /* A FED interval, by the monotonicity argument above the declaration:
         * its consumption and its wall time are the drain side's to answer
         * for. Both totals are kept; the window's is reset at its boundary and
         * the run's is not.
         *
         * FED RUNS ARE COUNTED because the phase error is per contiguous
         * stretch, not per interval: inside a stretch the endpoint readings are
         * shared and telescope away, while each stretch carries up to one
         * device period of the device's own phase at its two edges. A window
         * whose fed set is in one piece therefore keeps exactly the tolerance a
         * continuous window has, and a fragmented one is honestly less
         * resolving. MEASURED: the fixture's commanded 510 ms producer stall
         * read `both` while the tolerance was a single period over the fed span
         * (cons_fed_rate 0.99514 against 0.00474, a deficit of one period in
         * the thin intervals after the stall) and reads `producer` once each
         * stretch is counted. */
        if (g_wn_fed_runs == 0u || !g_wn_prev_fed) g_wn_fed_runs++;
        if (g_wn_run_fed_runs == 0u || !g_wn_prev_fed) g_wn_run_fed_runs++;
        g_wn_prev_fed = 1;
        g_wn_fed_cons_b += g_wn_prev_qpost > q_pre
                           ? g_wn_prev_qpost - q_pre : 0u;
        g_wn_fed_s += gap;
        g_wn_run_fed_cons_b += g_wn_prev_qpost > q_pre
                               ? g_wn_prev_qpost - q_pre : 0u;
        g_wn_run_fed_s += gap;
    } else {
        g_wn_prev_fed = 0;
    }
    if (q_pre < g_wn_prev_qpost) {
        g_wn_cons_b += g_wn_prev_qpost - q_pre;
        g_wn_run_cons_b += g_wn_prev_qpost - q_pre;
        g_wn_nd_run = 0;
        g_wn_nd_run_s = 0.0;
    } else {
        g_wn_nd_run++;
        g_wn_nd_run_s += gap;
        if (g_wn_nd_run > g_wn_nd_max ||
            (g_wn_nd_run == g_wn_nd_max && g_wn_nd_run_s > g_wn_nd_max_s)) {
            g_wn_nd_max = g_wn_nd_run;
            g_wn_nd_max_s = g_wn_nd_run_s;
        }
        if (g_wn_nd_run > g_wn_run_nd_max ||
            (g_wn_nd_run == g_wn_run_nd_max &&
             g_wn_nd_run_s > g_wn_run_nd_max_s)) {
            g_wn_run_nd_max = g_wn_nd_run;
            g_wn_run_nd_max_s = g_wn_nd_run_s;
            g_wn_run_nd_ord = sl_ai_submits;
            g_wn_run_nd_wall = wall;
        }
    }
    g_wn_prev_qpost = q_post;

    g_wn_to_wall = wall;
    g_wn_to_ord = sl_ai_submits;
    g_wn_submits++;
    g_wn_prod_b += len;
    g_wn_devin_b += added;
    g_wn_q_to = q_post;
    if (q_pre < g_wn_q_min) g_wn_q_min = q_pre;
    if (q_post < g_wn_q_min) g_wn_q_min = q_post;
    if (q_pre > g_wn_q_max) g_wn_q_max = q_pre;
    if (q_post > g_wn_q_max) g_wn_q_max = q_post;
    g_wn_gap_sum += gap;
    if (gap > g_wn_gap_max) g_wn_gap_max = gap;
    if (g_wn_gap_n < SL_WIN_GAPS) g_wn_gaps[g_wn_gap_n++] = gap;
    else g_wn_gap_over++;
    if (blk > g_wn_blk_max) g_wn_blk_max = blk;
    if (ppm < g_wn_ppm_min) g_wn_ppm_min = ppm;
    if (ppm > g_wn_ppm_max) g_wn_ppm_max = ppm;
    g_wn_n_floor += g_rate_floor - floor_prev;
    floor_prev = g_rate_floor;
    g_wn_run_prod_b += len;
    g_wn_run_devin_b += added;
    g_wn_run_to = wall;
    g_wn_run_q_last = q_post;
    if (q_pre < g_wn_run_q_min) g_wn_run_q_min = q_pre;
    if (q_post < g_wn_run_q_min) g_wn_run_q_min = q_post;
    g_wn_drain_to = g_ai_drains;

    if (wall - g_wn_from_wall >= g_wn_span)
        sl_audio_win_flush(0);
}

/* The unconditional tail, in the same archive family as AUDIOEVSUM and
 * AUDIODRAIN and for the same reason: a delay report arrives as a folder from
 * someone who did not set a variable first. An open window is flushed before
 * it, so a run that ended mid-window still reports that window.
 *
 * THE RUN-WIDE RATES ARE THE POINT OF THIS LINE, not a summary of the lines
 * above it. Their tolerance is one device period over the WHOLE run - 0.015 per
 * cent on a 300 s session against 0.46 per cent on a 10 s window - so a
 * standing clock difference too small for any single window to name is
 * attributable here, which is the division of labour the section comment
 * states. The per-window verdict counts are printed beside them so that a run
 * whose drift is uniform (every window `neither`, run-wide rate off) reads
 * differently from one with two bursts (a few windows `drain`, run-wide rate
 * near unity). */
static void sl_audio_win_report(void)
{
    unsigned int br = sl_audio_device_byte_rate();
    double inv = br != 0 ? 1.0 / (double) br : 0.0;
    double span, prod, cons, devin, dq, tol_p, tol_c;
    double fed_s, fed_cons, fed_rate;
    int cbad;

    sl_audio_win_resolve();
    sl_audio_win_flush(1);
    span = g_wn_run_to - g_wn_run_from;
    prod  = (double) g_wn_run_prod_b / (double) sl_audio_source_byte_rate();
    devin = (double) g_wn_run_devin_b * inv;
    cons  = (double) g_wn_run_cons_b * inv;
    fed_s = g_wn_run_fed_s;
    fed_cons = (double) g_wn_run_fed_cons_b * inv;
    fed_rate = fed_s > 0.0 ? fed_cons / fed_s : 0.0;
    dq = ((double) g_wn_run_q_last - (double) g_wn_run_q_first) * inv;
    /* The run's own longest block is not kept - the window's is, and it is
     * reset every window - so the production tolerance here uses the last
     * window's, which is the same figure to within one audio frame on a stream
     * whose block size is fixed by the game's audio frame. Stated rather than
     * hidden: on a run whose block size changed it is the later value. */
    tol_p = span > 0.0 ? g_wn_blk_max / span : 0.0;
    tol_c = fed_s > 0.0 && br != 0
            ? (double) g_wn_run_fed_runs * (double) g_dev_buf_bytes * inv
              / fed_s : 0.0;
    fprintf(stderr,
        "AUDIOWINSUM on=%d windows=%llu emitted=%llu suppressed=%llu "
        "cap=%llu win_s=%.1f observed=%llu "
        "run_span=%.3fs run_prod=%.4fs run_prod_rate=%.6f "
        "run_cons=%.4fs run_cons_rate=%.6f run_corr=%+.4fs run_dq=%+.4fs "
        "run_fed_s=%.3fs run_fed_runs=%u run_cons_fed=%.4fs "
        "run_cons_fed_rate=%.6f "
        "run_q_min=%.4fs tol_prod=%.6f tol_cons=%.6f "
        "n_neither=%llu n_producer=%llu n_drain=%llu n_both=%llu "
        "n_unmeasured=%llu "
        "nodrain_max=%u nodrain_s=%.4fs nodrain_ord=%llu nodrain_wall=%.3f "
        "clock=%s bytes=%llu\n",
        g_wn_on, g_wn_windows, g_wn_emitted, g_wn_suppressed,
        g_wn_cap, g_wn_span, g_wn_observed,
        span, prod, span > 0.0 ? prod / span : 0.0,
        cons, span > 0.0 ? cons / span : 0.0, devin - prod, dq,
        fed_s, g_wn_run_fed_runs, fed_cons, fed_rate,
        (double) g_wn_run_q_min * inv, tol_p, tol_c,
        g_wn_verdict[WN_NEITHER], g_wn_verdict[WN_PRODUCER],
        g_wn_verdict[WN_DRAIN], g_wn_verdict[WN_BOTH],
        g_wn_verdict[WN_UNMEASURED],
        g_wn_run_nd_max, g_wn_run_nd_max_s, g_wn_run_nd_ord, g_wn_run_nd_wall,
        g_clock != NULL ? "seam" : "monotonic", g_wn_bytes);
    /* SAID IN WORDS, because the two zeros mean opposite things and a reader
     * scanning for a number will not weigh them. */
    /* THE SENTENCE IS JUDGED ON THE FED SPAN TOO, and that it has to be was
     * MEASURED rather than reasoned: with the fed subset applied only to the
     * per-window verdict, the fixture's commanded 510 ms producer stall named
     * the producer on the window that held it (n_producer=1, n_both=0) while
     * this line said the DRAIN SIDE in words, because a stall that empties the
     * queue pulls the whole-span consumption figure (0.999031 against a
     * tolerance of 0.000083) down with it. A sentence naming the wrong side is
     * worse than no sentence: it is the part of the record a reader acts on
     * without re-deriving anything. */
    cbad = fed_s > 0.0 &&
           (fed_rate < 1.0 - tol_c || fed_rate > 1.0 + tol_c);
    if (g_wn_observed < 2 || !(span > 0.0))
        fprintf(stderr, "sightline audio: the per-window record measured "
                        "NOTHING - fewer than two submits reached the audible "
                        "phase with a device open, so every rate on the "
                        "AUDIOWINSUM line is an absence of measurement and not "
                        "a transport that kept up\n");
    else if (cbad)
        fprintf(stderr, "sightline audio: over the whole run the DRAIN SIDE "
                        "took %.4f s of audio per second of the %.3f s in "
                        "which it was fed (%.6f, tolerance %.6f) while the game "
                        "produced %.6f - so the standing queue moved because of "
                        "what drained SDL's queue, which is the endpoint clock, "
                        "the platform mixer and SDL's own audio thread together "
                        "and is NOT by itself a hardware clock claim\n",
                fed_rate, fed_s, fed_rate, tol_c, prod / span);
    else if (prod / span < 1.0 - tol_p || prod / span > 1.0 + tol_p)
        fprintf(stderr, "sightline audio: over the whole run the GAME PRODUCED "
                        "%.6f s of audio per second of wall (tolerance %.6f) "
                        "while the drain side took %.6f - so the standing queue "
                        "moved on the PRODUCER's side of the transport, which "
                        "no change to this file can correct\n",
                prod / span, tol_p, fed_rate);
    /* THE COVERAGE OF THE DRAIN-SIDE MEASUREMENT, printed BESIDE whichever of
     * the three above applied rather than instead of one of them: it reports
     * how much of the run the drain side could be measured over at all, which
     * is a different statement from any attribution, so the three stay mutually
     * exclusive. Said in words only when something was excluded, because a
     * sentence that is always printed is one a reader learns to skip. */
    if (span > 0.0 && fed_s < span - 0.0005)
        fprintf(stderr, "sightline audio: %.3f s of the run's %.3f s lay in "
                        "intervals that began with the queue ALREADY EMPTY, "
                        "where the device had nothing to take and a drain "
                        "rate would be measuring the stall - the drain side "
                        "cannot be measured across those, so they are "
                        "excluded from "
                        "run_cons_fed_rate (%u fed stretch(es) remain), while "
                        "the production figure still spans the whole run\n",
                span - fed_s, span, g_wn_run_fed_runs);
}

void sl_audio_window_stats(unsigned long long *windows,
                           unsigned long long *emitted,
                           unsigned long long *suppressed,
                           unsigned long long *observed,
                           unsigned long long *verdicts)
{
    if (windows)    *windows = g_wn_windows;
    if (emitted)    *emitted = g_wn_emitted;
    if (suppressed) *suppressed = g_wn_suppressed;
    if (observed)   *observed = g_wn_observed;
    if (verdicts) {
        int i;

        for (i = 0; i < 5; i++) verdicts[i] = g_wn_verdict[i];
    }
}

void sl_audio_window_rates(double *span, double *prod_rate, double *cons_rate,
                           double *tol_prod, double *tol_cons)
{
    /* THE LATCHED FORMAT, for the reason given at its declaration: this is read
     * after the device has been closed. */
    unsigned int br = g_wn_br != 0 ? g_wn_br : sl_audio_device_byte_rate();
    unsigned int period = g_wn_period != 0 ? g_wn_period : g_dev_buf_bytes;
    double inv = br != 0 ? 1.0 / (double) br : 0.0;
    double s = g_wn_run_to - g_wn_run_from;

    /* The consumption rate and its tolerance are the FED ones - the same
     * figures the verdict and the sentence use - so a caller asserting the
     * attribution reads what was attributed and not a second quantity that
     * happens to share the name. */
    if (span)      *span = s;
    if (prod_rate) *prod_rate = s > 0.0
                               ? (double) g_wn_run_prod_b /
                                 (double) sl_audio_source_byte_rate() / s : 0.0;
    if (cons_rate) *cons_rate = g_wn_run_fed_s > 0.0
                                ? (double) g_wn_run_fed_cons_b * inv
                                  / g_wn_run_fed_s : 0.0;
    if (tol_prod)  *tol_prod = s > 0.0 ? g_wn_blk_max / s : 0.0;
    if (tol_cons)  *tol_cons = g_wn_run_fed_s > 0.0 && br != 0
                               ? (double) g_wn_run_fed_runs * (double) period
                                 * inv / g_wn_run_fed_s : 0.0;
}

/* ---- THE POST-GAP DEVICE HOLD -------------------------------------------
 *
 * ON FOR LARGE GAPS BY DEFAULT. SL_AUDIO_GAP_HOLD names a ceiling in seconds;
 * 0 disables the hold. The default ceiling is one second, with a 0.25 second
 * minimum producer gap. Short in-mission stalls therefore leave the device
 * alone; the measured stage-load stalls can rebuild its reserve. In the
 * r051 startup recordings, the first XBLA Dam draw took 315 and 479 ms,
 * emptied the queue, and left it under one device period for 230 and 273
 * submits. The 350 ms fixture reduced that count from 367 to 1 with a
 * 100 ms hold, without changing the submitted PCM.
 *
 * WHAT IT IS FOR, measured rather than supposed. A frame that blocks on the
 * game thread stops audio production for its whole duration, because the
 * producer and the submit path are that thread (see g_ai_drains). The lost
 * production is never made up: the frame pacer resyncs rather than catching up
 * when a frame overruns by more than 0.25 s
 * (src/platform/sl_ultra_shim.c, sl_pace_frame), so the queue is left at the
 * depth the stall drained it to - zero, in the measured case - and the rate
 * correction could only refill it at its then-1500 ppm cap, 1.5 ms of queue per
 * second of wall.
 *
 * So the consequence outlives the stall by two orders of magnitude. On the
 * recorded case (build/diag/r033-evidence): one 0.5106 s producer gap at
 * submit 623 emptied the queue, and the queue then stayed under one device
 * period for 219 submits - 7 submits found it completely empty, 231 found it
 * below a period, and the whole thin window ran from wall 19.84 s to 34.80 s.
 * Over wall 20.35-39.68 s the device consumed 18.904 s of PCM in 19.33 s of
 * wall, so 0.426 s of its output was material it had to invent because the
 * queue was dry - spread across ~16 s in fragments rather than taken at once.
 *
 * WHAT IT DOES. On a submit that finds the queue EMPTY and whose wall gap
 * since the previous submit exceeded the record's own gap threshold - both
 * conditions, so a device that gulped a buffer does not arm it - the device is
 * paused until the queue has the rate loop's own target behind it again, or
 * until the ceiling expires, whichever comes first.
 *
 * WHAT IT CANNOT DO, stated because the mechanism is easy to over-read:
 *   - IT DOES NOT SHORTEN THE STALL. The producer is blocked on another
 *     thread's work and nothing in this file can reach that.
 *   - IT DOES NOT RECOVER THE LOST AUDIO. The production deficit is permanent
 *     (the pacer resync above); this changes only how the device's output is
 *     spent, not how much of it the game supplied.
 *   - IT ADDS NO STANDING LATENCY. The release threshold is the rate loop's
 *     existing target, which is the depth the loop holds the queue at anyway,
 *     so the queue it releases at is the depth it had before the stall.
 *
 * NO SAMPLE IS INSERTED, DROPPED OR REORDERED. A paused SDL queue device
 * consumes nothing and the queued bytes stay queued, so this moves WHEN the
 * device starts again and nothing else; the pause itself is taken at a moment
 * the queue is empty, which is a moment the device has nothing to play, so it
 * cannot splice. SL_AUDIO_DUMP is written before the host stage and cannot see
 * it.
 *
 * WHAT STILL NEEDS A LISTENER. The trade is one contiguous silence of about
 * the target depth against the fragmented invented output above. The counters
 * can show the fragments go away and show what the hold cost; they cannot
 * establish that the result sounds better. A listener still has to judge it. */
/* ---- SCOPING THE HOLD BY GAP SIZE (SL_AUDIO_GAP_HOLD_MIN) ----------------
 *
 * DEFAULT 0.25 S; zero removes the size restriction. The
 * floor is a SECOND, larger minimum on the producer gap, applied beside the
 * record's own per-block threshold: with it set, only a gap at least this long
 * arms the hold.
 *
 * WHY A SIZE IS THE DISCRIMINATOR, and why not a stage test. Two populations
 * of producer gap were measured in one recorded session of 326 s
 * (build/diag/r035-evidence-explode, AUDIOEV):
 *
 *   STAGE-LOAD TRANSITIONS  0.4002 s and 0.3567 s. The queue is dry for
 *                           hundreds of milliseconds and the thin window that
 *                           follows runs for seconds - the case the hold was
 *                           built for.
 *   IN-MISSION FRAME STALLS 0.1321 s, 0.1071 s and 0.0803 s. The frame
 *                           cadence sidecar of the same session shows those
 *                           frames held the picture for 6, 5 and 2 extra VI
 *                           fields, so the stall is a blocked frame and the
 *                           audio gap is its consequence, not a device fault.
 *                           A hold here adds its own pause (0.0485 s was
 *                           measured on the 0.1321 s gap) at the moment the
 *                           picture is already stuttering.
 *
 * The two populations are separated by a factor of 2.7 with nothing between
 * them, so a plain minimum tells them apart: 0.25 s keeps the load gaps with
 * 1.4x margin and refuses the in-mission gaps with 1.9x. It is also
 * self-contained - the platform audio layer cannot ask the game what stage it
 * is in without a seam that src/game would have to carry, and a stage test
 * would still arm on a long in-mission stall, which is the case where the hold
 * helps most.
 *
 * REFUSALS ARE COUNTED (floor_skips). A hold that never fires reads holds=0
 * either because nothing emptied the queue or because the floor refused every
 * arm, and those are different findings. */
static double g_hold_ceiling;          /* s; 0 = off */
static double g_hold_floor;            /* s; 0 = no extra minimum */
static unsigned long long g_hold_floor_skips;
static int    g_hold_init;
static int    g_hold_held;             /* 1 = the device is paused by this */
static double g_hold_started;          /* clock reading the hold began at */
static double g_hold_prev_t;           /* previous submit's clock reading */
static int    g_hold_prev_set;
static unsigned long long g_hold_count, g_hold_submits, g_hold_ceiling_hits;
static unsigned long long g_hold_lines, g_hold_lines_dropped;
static double g_hold_s_total, g_hold_s_longest;
static const char *g_hold_why = "not armed";

#define SL_HOLD_LINES_MAX 8u           /* printed hold reports, whole run */

/* The whole mechanism, called once per submit from sl_audio_submit after the
 * block has reached the device and after the start-up pre-roll has had its
 * say. `q_pre` is the depth the census read BEFORE this block, which is the
 * reading that says the device had run dry; `len` sizes the block so the gap
 * threshold is the same one the record uses. */
static void sl_audio_gap_hold_tick(unsigned int q_pre, unsigned int len)
{
    unsigned int br, q;
    double now, gap, thr;

    if (!g_hold_init) {
        const char *p = getenv("SL_AUDIO_GAP_HOLD");
        const char *f = getenv("SL_AUDIO_GAP_HOLD_MIN");

        g_hold_init = 1;
        g_hold_ceiling = (p != NULL && *p != 0) ? atof(p) : 1.0;
        /* Clamped on the same terms as the ceiling: a floor above one second
         * would refuse every gap this transport can produce, which is off by
         * a longer route. */
        g_hold_floor = (f != NULL && *f != 0) ? atof(f) : 0.25;
        if (g_hold_floor < 0.0) g_hold_floor = 0.0;
        if (g_hold_floor > 1.0) g_hold_floor = 1.0;
        if (g_hold_ceiling > 0.0 && g_hold_floor > 0.0)
            fprintf(stderr, "sightline audio: post-gap hold minimum gap "
                            "%.4f s - a shorter gap does not arm it\n",
                    g_hold_floor);
        if (g_hold_ceiling > 0.0) {
            if (g_hold_ceiling > 1.0) g_hold_ceiling = 1.0;
            g_hold_why = "armed, nothing has emptied the queue after a gap";
            fprintf(stderr, "sightline audio: post-gap device hold armed - a "
                            "submit that finds the queue empty after a late "
                            "producer holds the device until the reserve is "
                            "back, ceiling %.4f s; no sample is inserted or "
                            "dropped\n", g_hold_ceiling);
        } else {
            g_hold_why = "off (SL_AUDIO_GAP_HOLD=0)";
        }
    }
    if (g_hold_ceiling <= 0.0)
        return;
    br = sl_audio_device_byte_rate();
    if (br == 0)
        return;

    now = sl_audio_now();
    gap = g_hold_prev_set ? now - g_hold_prev_t : 0.0;

    if (g_hold_held) {
        /* RELEASE. The threshold is the start-up pre-roll's, which is the rate
         * loop's target resolved from the device period. The zero test is belt
         * and braces: the arm path below refuses to arm without a threshold, and
         * g_preroll_bytes is resolved once and never cleared after, so reaching
         * here with zero would mean that invariant broke - release at once in
         * that case rather than hold the device on a depth nobody set. */
        const char *why = NULL;

        g_hold_submits++;
        q = sl_audio_queued();
        if (g_preroll_bytes == 0 || q >= g_preroll_bytes)
            why = "the reserve is back";
        else if (now - g_hold_started >= g_hold_ceiling) {
            why = "the ceiling expired with the reserve still short";
            g_hold_ceiling_hits++;
        }
        if (why != NULL) {
            double held = now - g_hold_started;

            g_hold_held = 0;
            g_hold_why = why;
            g_hold_s_total += held;
            if (held > g_hold_s_longest) g_hold_s_longest = held;
            SDL_PauseAudioDevice(g_dev, 0);
            if (g_hold_lines < SL_HOLD_LINES_MAX) {
                g_hold_lines++;
                fprintf(stderr, "sightline audio: post-gap hold #%llu released "
                                "after %.4f s - %s; the device restarts with "
                                "%u B (%.4f s) behind it\n",
                        g_hold_count, held, why, q, (double) q / (double) br);
            } else {
                g_hold_lines_dropped++;
            }
        }
        g_hold_prev_t = now;
        g_hold_prev_set = 1;
        return;
    }

    /* ARM. Four conditions, and each one is there to stop a different thing
     * from arming it: the start-up pre-roll must have finished (it owns the
     * device until then), audible audio must have started (a shallow queue of
     * silence is an alarm raised by arithmetic - the same boundary the census
     * and the record take), the queue must have been EMPTY before this block
     * (not merely thin), and the producer must have been LATE by the record's
     * own threshold (so a device that gulped a buffer does not arm it). */
    sl_audio_ev_resolve();
    thr = sl_audio_gap_threshold((double) len /
                                 (double) sl_audio_source_byte_rate(),
                                 br, g_dev_buf_bytes);

    /* A BOUNDARY, checked before the four, because it is a property of the run
     * and not of this submit: the release threshold IS the start-up pre-roll's
     * (g_preroll_bytes), and when that is zero - the rate loop off, or the
     * pre-roll pinned off - there is no depth to wait for, so a hold would pause
     * and release on the same submit. That stops and restarts the device for
     * nothing. Refuse to arm instead, and record WHY, so a run with the loop off
     * reads back as inert rather than as a run where nothing emptied the queue:
     * holds=0 means two different things otherwise, and the census cannot tell
     * them apart. */
    if (g_preroll_bytes == 0) {
        g_hold_why = "inert - no reserve threshold to release on (rate loop or "
                     "pre-roll off)";
        g_hold_prev_t = now;
        g_hold_prev_set = 1;
        return;
    }

    /* THE FLOOR, checked after the four conditions it narrows and counted
     * separately: this submit WOULD have armed the hold, and a size rule
     * refused it. Without the count, a run scoped this way is
     * indistinguishable from a run where nothing emptied the queue. */
    if (!g_preroll && g_nonzero != 0 && q_pre == 0 && g_hold_prev_set &&
        thr > 0.0 && gap > thr && g_hold_floor > 0.0 && gap < g_hold_floor) {
        g_hold_floor_skips++;
        g_hold_why = "scoped out - the gap was shorter than the minimum";
        g_hold_prev_t = now;
        g_hold_prev_set = 1;
        return;
    }

    if (!g_preroll && g_nonzero != 0 && q_pre == 0 && g_hold_prev_set &&
        thr > 0.0 && gap > thr) {
        g_hold_held = 1;
        g_hold_count++;
        g_hold_started = now;
        g_hold_why = "holding - the queue emptied after a late producer";
        SDL_PauseAudioDevice(g_dev, 1);
        if (g_hold_lines < SL_HOLD_LINES_MAX) {
            g_hold_lines++;
            fprintf(stderr, "sightline audio: post-gap hold #%llu armed at "
                            "submit %lu - the producer was %.4f s late "
                            "(threshold %.4f s) and the device queue was "
                            "EMPTY; holding until %u B (%.4f s) is back\n",
                    g_hold_count, sl_ai_submits, gap, thr, g_preroll_bytes,
                    (double) g_preroll_bytes / (double) br);
        } else {
            g_hold_lines_dropped++;
        }
    }
    g_hold_prev_t = now;
    g_hold_prev_set = 1;
}

int sl_audio_hold_state(unsigned long long *holds,
                        unsigned long long *held_submits,
                        double *held_seconds,
                        const char **why)
{
    if (holds)        *holds = g_hold_count;
    if (held_submits) *held_submits = g_hold_submits;
    if (held_seconds) *held_seconds = g_hold_s_total;
    if (why)          *why = g_hold_why;
    return g_hold_held;
}

/* One unconditional line, in the same archive family as HOSTPREROLL and for
 * the same reason: a delay report arrives as a folder from someone who did not
 * set a variable first, and "off" has to be distinguishable from "armed and
 * never fired". */
static void sl_audio_hold_report(void)
{
    fprintf(stderr,
        "HOSTGAPHOLD on=%d ceiling=%.4fs min_gap=%.4fs holds=%llu "
        "held_submits=%llu held_s=%.4f longest_s=%.4f ceiling_hits=%llu "
        "floor_skips=%llu still_held=%d lines=%llu lines_dropped=%llu "
        "why=\"%s\"\n",
        g_hold_ceiling > 0.0, g_hold_ceiling, g_hold_floor, g_hold_count,
        g_hold_submits, g_hold_s_total, g_hold_s_longest, g_hold_ceiling_hits,
        g_hold_floor_skips, g_hold_held, g_hold_lines, g_hold_lines_dropped,
        g_hold_why);
}

int sl_audio_submit(void *buf, unsigned int len)
{
    const short *s = (const short *) buf;
    unsigned int n, i;
    int block_nonzero = 0;
    /* THE EXCURSION RECORD'S OWN TWO READINGS, declared here because the
     * second one is taken after the bytes have reached the device and both
     * have to outlive the block they describe. `ev_audible` is latched from
     * the SAME gate the census used, before this block can set it, so
     * AUDIOEVSUM's observed= and HOSTQUEUE's sampled= count the same submits
     * and can be compared directly. */
    unsigned int ev_q_pre = 0;
    int ev_audible = 0;

    if (buf == NULL || len == 0)
        return 0;

    sl_audio_dump_open();               /* in case PCM arrives before a rate is set */
    /* THE DAC CAN REFUSE. osAiSetNextBuffer returns -1 without writing either
     * register when __osAiDeviceBusy() - i.e. when AI_STATUS_FIFO_FULL, "addr
     * & len buffer full" (rcp.h:625, src/libultra/io/ai.c,
     * src/libultrare/io/aisetnextbuf.c:30). The previous model always accepted.
     * SL_AI_NOREFUSE=1 restores that, as the control. */
    sl_ai_submits++;
    /* EXACT SUBMIT STREAM. Every field here is observed at the call, never
     * inferred: the ordinal, the requested byte count as the game passed it,
     * the queue depth before and after, and whether it was accepted. Gated on
     * SL_SUBMIT_REPORT so production prints nothing. */
    {
        static int rep = -1;
        if (rep < 0) { const char *p = getenv("SL_SUBMIT_REPORT"); rep = (p && *p != '0'); }
        if (rep) fprintf(stderr, "SUBMIT n=%lu len=%u depth_before=%d\n",
                         sl_ai_submits, len, g_ai_qn);
    }
    {
        static int norefuse = -1;
        if (norefuse < 0) {
            const char *p = getenv("SL_AI_NOREFUSE");
            norefuse = (p && *p == '1');
        }
        if (!norefuse && g_ai_qn >= SL_AI_QUEUE) {
            sl_ai_refused++;
            return -1;              /* the game ignores this; the bytes are lost */
        }
        if (g_ai_qn < SL_AI_QUEUE) g_ai_q[g_ai_qn++] = len;
        else g_ai_q[SL_AI_QUEUE - 1] += len;   /* only reachable under the control */
    }
    n = len / 2;                        /* s16 samples, both channels */

    /* Statistics BEFORE any device check: we want to know what the game
     * produced even on a run with no device, because "did anything non-zero
     * ever reach the seam" is the question that matters. */
    for (i = 0; i < n; i++) {
        int v = s[i];
        if (g_swap)
            v = (short) (((v & 0xff) << 8) | ((v >> 8) & 0xff));
        if (v != 0) {
            g_nonzero++;
            block_nonzero = 1;
        }
        if (v < 0) v = -v;
        if (v > g_peak) g_peak = v;
        g_sumsq += (unsigned long long) v * (unsigned long long) v;
    }
    g_submits++;
    g_bytes  += len;
    g_frames += n / 2;
    g_blocks++;
    if (!block_nonzero)
        g_silent_blocks++;

    if (g_dump != NULL)
        fwrite(buf, 1, len, g_dump);

    if (!g_open)
        return 0;

    if (!g_audible_live && block_nonzero)
        sl_audio_onset_trim();

    {
        /* OPT-IN, DEFAULT OFF, AND IT CLICKS BY CONSTRUCTION.
         *
         * Standing host latency can only be shed by removing samples the
         * device has not played yet, and the stream carries no silence to
         * remove: over the captured 319 s session the only digitally silent
         * blocks were the first 43, all of them before the first sample of
         * real audio (minimum 10 ms RMS afterwards was 189). So a cap cannot
         * be made inaudible, and it is NOT a fix - it exists to ATTRIBUTE a
         * delay complaint to this queue on a machine that cannot be reached,
         * by making the delay disappear while the dropped bytes are counted.
         * Unset, this branch is not taken and nothing is dropped. */
        static int cap_init;
        static double cap;
        unsigned int q;
        unsigned int br = sl_audio_device_byte_rate();

        ev_audible = g_audible_live;
        q = sl_audio_queue_census();
        ev_q_pre = q;
        if (!cap_init) {
            const char *p = getenv("SL_AUDIO_LAT_CAP");
            cap = (p != NULL && *p != 0) ? atof(p) : 0.0;
            cap_init = 1;
            if (cap > 0.0)
                fprintf(stderr, "sightline audio: SL_AUDIO_LAT_CAP=%.3f s - blocks "
                                "will be DROPPED above that queue depth, which is "
                                "audible; diagnostic only\n", cap);
        }
        if (cap > 0.0 && br != 0 && (double) q / (double) br > cap) {
            g_cap_drops++;
            g_cap_dropped += len;
            /* THE BLOCK WAS DROPPED, so nothing was added and q_post is q_pre.
             * The submit is still recorded: a cap run is diagnostic by
             * definition and the record is how the drops are placed in time.
             * The window record is told the same thing with `added` zero, so a
             * capped run shows prod above devin by exactly what was dropped
             * rather than attributing the shortfall to the drain side. */
            if (ev_audible) {
                sl_audio_ev_tick(len, ev_q_pre, ev_q_pre);
                sl_audio_win_tick(len, ev_q_pre, ev_q_pre, 0u);
            }
            sl_audio_latency_tick();
            return 0;
        }
    }

    /* THE MASTER VOLUME IS APPLIED HERE AND NOWHERE ELSE - after the
     * statistics above and after the SL_AUDIO_DUMP write, which is what keeps
     * recorded bytes and every parity figure independent of it, and before the
     * bytes reach SDL, which is what makes it audible. Read at every submit so
     * a menu press is heard on the next block. */
    {
        /* THE BYTES THIS BLOCK ADDED TO THE QUEUE, bracketed around the host
         * stage rather than inferred from the two queue readings: the device
         * drains between them, so q_post - q_pre understates what was added by
         * whatever it took in the meantime - and that understatement would then
         * be subtracted from the consumption the window record measures, which
         * is the one figure that has to stay exact. */
        unsigned long long devin_pre = g_dev_in;

        sl_audio_queue_out(buf, len, sl_master_volume());
        /* THE SECOND READING, taken here and not later: the prime bound and the
         * pre-roll below are allowed to change the queue, and q_post must be
         * the depth THIS BLOCK left behind rather than what a later stage made
         * of it. Both of those are off or one-shot in production, and
         * HOSTQUEUE's prime_clears / HOSTPREROLL report them where they act. */
        if (ev_audible) {
            unsigned int q_post = sl_audio_queued();

            sl_audio_ev_tick(len, ev_q_pre, q_post);
            sl_audio_win_tick(len, ev_q_pre, q_post,
                              (unsigned int) (g_dev_in - devin_pre));
        }
    }
    /* AFTER the bytes are with SDL, not before: the census above treats the
     * queue as meaningful only once there is audible audio in it to drain. */
    if (g_nonzero != 0)
        g_audible_live = 1;
    sl_audio_prime_bound();
    /* AFTER the bytes are with SDL and after the prime bound has had its say,
     * so the depth this reads is the depth the device would start with. */
    sl_audio_preroll_tick();
    /* AFTER the start-up pre-roll, because that mechanism owns the device
     * until it has released and this one must not act while it is holding.
     * The default is scoped to large producer gaps; see the block above
     * sl_audio_gap_hold_tick. */
    sl_audio_gap_hold_tick(ev_q_pre, len);
    sl_audio_latency_tick();
    return 0;
}

int sl_audio_active(void) { return g_open; }

void sl_audio_report(void)
{
    double rms;
    unsigned long long samples = g_bytes / 2;
    long long rate_out_source_frames = g_rate_out_frames;

    fprintf(stderr, "AI QUEUE submits=%lu refused=%lu underruns=%lu depth=%d\n",
            sl_ai_submits, sl_ai_refused, sl_ai_underruns, g_ai_qn);
    if (g_submits == 0) {
        fprintf(stderr, "sightline audio: no buffers were ever submitted\n");
        return;
    }
    rms = samples ? (double) g_sumsq / (double) samples : 0.0;
    rms = rms > 0.0 ? __builtin_sqrt(rms) : 0.0;

    fprintf(stderr,
            "sightline audio: submits=%llu bytes=%llu frames=%llu "
            "peak=%d rms=%.2f nonzero=%llu/%llu (%.3f%%) silent-blocks=%llu/%llu\n",
            g_submits, g_bytes, g_frames, g_peak, rms,
            g_nonzero, samples,
            samples ? 100.0 * (double) g_nonzero / (double) samples : 0.0,
            g_silent_blocks, g_blocks);
    if (g_nonzero == 0)
        fprintf(stderr, "sightline audio: OUTPUT IS DIGITAL SILENCE "
                        "(every submitted sample was zero)\n");
    /* THE OUTPUT SIDE OF THE SAME BLOCKS, after the byte order and the master
     * gain, counting only what SDL accepted: what the device was actually
     * given. Unconditional, and separate from the line above, because the two
     * answer different questions - a run that produced audio and was given
     * silence is a master volume at 0, not a broken game, and the archive has
     * to say which.
     *
     * out_peak OVER peak IS NOT THE GAIN, and must not be read as one: both
     * are maxima over the whole run, the percent may have been changed part
     * way through, the two maxima may come from different blocks, and the
     * swap means the submit-side peak is measured on different numbers from
     * the output-side peak when SL_AUDIO_BE=0. The ratio is an indication, not
     * an identity; the gain in force is the `master` field, and the only exact
     * statement these counters support is out_nonzero = 0 with nonzero > 0,
     * which is silence on the way out of a run that produced audio.
     *
     * NOT COUNTED HERE: the silence SL_AUDIO_PRIME queues to bound the
     * start-up cushion. It is not game audio and no gain is applied to it. */
    {
        double orms = g_out_samples ? (double) g_out_sumsq / (double) g_out_samples : 0.0;
        orms = orms > 0.0 ? __builtin_sqrt(orms) : 0.0;
        fprintf(stderr, "HOSTGAIN master=%d%% out_peak=%d out_last_peak=%d out_rms=%.2f "
                        "out_nonzero=%llu/%llu\n",
                sl_master_volume(), g_out_peak, g_out_last_peak, orms,
                g_out_nonzero, g_out_samples);
        /* Only with a device: with none, nothing was queued and zeros here
         * say so already (trace replay's normal state). */
        if (g_open && g_nonzero != 0 && g_out_nonzero == 0)
            fprintf(stderr, "sightline audio: the game produced audio and the DEVICE WAS "
                            "SENT SILENCE - the master volume is %d%%\n", sl_master_volume());
    }
    /* THE LAST SEAM. Everything above is measured at the submit call, which
     * proves nothing about the device: a queue that accepted every byte and
     * drained none looks identical there. Report what SDL still holds, so
     * "bytes reached the DAC" is a measurement rather than an inference.
     * On a free-running headless fixture the queue is EXPECTED to be deep -
     * the sim produces ~15 s of audio in a fraction of a second - so a large
     * residue here is not a fault, and only a residue equal to everything
     * submitted means the device consumed nothing. */
    if (g_open) {
        unsigned int br = sl_audio_device_byte_rate();
        unsigned int qnow = sl_audio_queued();

        fprintf(stderr, "sightline audio: device queue holds %u byte(s) of %llu "
                        "submitted (%s)\n",
                qnow, g_bytes,
                (unsigned long long) qnow < g_bytes
                    ? "the device consumed some" : "THE DEVICE CONSUMED NOTHING");
        /* UNCONDITIONAL, unlike AUDIOLAT. A delay or dropout report arrives as
         * a run archive, and the archive has to answer which backend, which
         * endpoint and how deep the queue got - without the reporter having
         * known to set a variable first. */
        fprintf(stderr, "HOSTQUEUE driver=%s device=\"%s\" period=%uB "
                        "lat_max=%.3fs lat_min=%.3fs lat_last=%.3fs\n",
                g_drv ? g_drv : "(none)", g_devname, g_dev_buf_bytes,
                br ? (double) g_q_max / (double) br : 0.0,
                (br && g_q_min != 0xffffffffu) ? (double) g_q_min / (double) br : 0.0,
                br ? (double) g_q_last / (double) br : 0.0);
        fprintf(stderr, "HOSTQUEUE empty_at_submit=%llu below_period=%llu "
                        "sampled=%llu qfail=%llu%s%s prime_clears=%llu "
                        "prime_dropped=%lluB cap_drops=%llu cap_dropped=%lluB\n",
                g_empty_at_submit, g_below_period, g_sampled, g_q_fail,
                g_q_fail_err[0] ? " qfail_first=" : "",
                g_q_fail_err[0] ? g_q_fail_err : "",
                g_prime_clears, g_prime_dropped, g_cap_drops, g_cap_dropped);
        fprintf(stderr, "HOSTONSET before=%uB after=%uB trimmed=%lluB "
                        "acted=%d\n", g_onset_before, g_onset_after,
                g_onset_trimmed, g_onset_trimmed != 0);
        /* THE PRE-ROLL, in the same unconditional archive line family as the
         * two above, because a queue depth cannot be read without knowing
         * what depth the device was started at. `held` is the submit count it
         * waited across and `at` the depth it released on; `why` is the exit
         * it took, which is the one thing a reader cannot reconstruct -
         * reaching the threshold and running into the first audible sample
         * leave the same numbers behind. still_paused=1 means the run
         * produced no audio at all and the device was never started. */
        fprintf(stderr, "HOSTPREROLL target=%uB target_s=%.4f held=%llu "
                        "at=%uB at_s=%.4f still_paused=%d why=\"%s\"\n",
                g_preroll_bytes,
                br ? (double) g_preroll_bytes / (double) br : 0.0,
                g_preroll_submits, g_preroll_started_at,
                br ? (double) g_preroll_started_at / (double) br : 0.0,
                g_preroll, g_preroll_why);
        /* Beside it, because the two hold the same device for different
         * reasons and an archive has to be able to tell which one acted. */
        sl_audio_hold_report();
        /* SAMPLED, AND SAID SO. The queue was empty when this code looked,
         * which is where a dropout would come from - it is not evidence that
         * one occurred, that the hardware ran out, or that anything was heard.
         * The period inside the device may have covered every one of them. */
        /* THE RATE CORRECTION, UNCONDITIONAL and in the same archive as the
         * queue it steers, because a queue depth is only readable next to the
         * correction that was in force while it was measured. `applied` is the
         * ratio at the last block; min and max bound the whole run, so a
         * correction that pinned at the cap for part of a session cannot hide
         * behind its final value. net is output frames minus input frames -
         * the total number of frames this stage added to or removed from the
         * stream - which is the one figure that says how much of the standing
         * queue it accounted for. Convert the report's output count back to
         * source-frame units if the optional device output rate is in use. */
        if (g_output_convert && g_obt_freq != 0)
            rate_out_source_frames =
                (long long) ((double) g_rate_out_frames *
                             (double) g_ai_rate / (double) g_obt_freq + 0.5);
        fprintf(stderr, "HOSTRATE on=%d target=%.4fs cap=%.0fppm applied=%+.1fppm "
                        "min=%+.1fppm max=%+.1fppm blocks=%llu saturated=%llu "
                        "sat_fill=%llu sat_steady=%llu steady_blocks=%llu "
                        "locked=%d fill_s=%.1f "
                        "floored=%llu bypassed=%llu resets=%llu short=%llu "
                        "clipped=%llu frames_in=%lld frames_out=%lld net=%+lld\n",
                g_rate_enabled, g_rate_target, g_rate_cap * 1e6,
                g_rate_enabled ? (g_rate_ratio - 1.0) * 1e6 : 0.0,
                g_rate_blocks ? g_rate_ppm_min : 0.0,
                g_rate_blocks ? g_rate_ppm_max : 0.0,
                g_rate_blocks, g_rate_sat, g_rate_sat_fill, g_rate_sat_steady,
                g_rate_blocks_steady, g_rate_locked, g_rate_fill_s,
                g_rate_floor, g_rate_bypass,
                g_rate_resets, g_rate_short, g_rate_clips,
                g_rate_in_frames, rate_out_source_frames,
                rate_out_source_frames - g_rate_in_frames);
        /* A later queue excursion can occupy most of the settled phase too:
         * the owner's 2026-12-13 Dam load pinned 3998/6671 settled blocks
         * while recovering from one 340 ms queue peak. Saturation alone does
         * not distinguish that recovery from a clock mismatch beyond the cap.
         * Keep the count, but leave the cause to the window rates and queue
         * trajectory rather than assigning one here. */
        if (g_rate_enabled && g_rate_blocks_steady != 0 &&
            g_rate_sat_steady * 2 >= g_rate_blocks_steady)
            fprintf(stderr, "sightline audio: the rate correction was PINNED at "
                            "its %.0f ppm limit for %llu of %llu settled "
                            "block(s) - this may be recovery from a queue "
                            "excursion or a clock difference beyond the limit; "
                            "compare AUDIOWINSUM and the queue trajectory. "
                            "No audible block was dropped to hide it\n",
                    g_rate_cap * 1e6, g_rate_sat_steady, g_rate_blocks_steady);
        else if (g_rate_enabled && g_rate_sat != 0)
            fprintf(stderr, "sightline audio: the rate correction ran at its "
                            "%.0f ppm limit on %llu block(s) and then came off "
                            "it - %llu of those were before the queue first "
                            "reached the target, which took %.1f s. This "
                            "count alone does not identify the cause.\n",
                    g_rate_cap * 1e6, g_rate_sat, g_rate_sat_fill,
                    g_rate_fill_s);
        if (g_empty_at_submit != 0)
            fprintf(stderr, "sightline audio: the host queue was empty at %llu "
                            "of %llu sampled submit(s) - the reserve ahead of "
                            "the device reached zero when sampled; whether the "
                            "device itself ran out is NOT measured here\n",
                    g_empty_at_submit, g_sampled);
        /* WHERE IN THE RUN, which is the one thing every line above cannot
         * say: they are run totals, and a run total cannot distinguish a
         * 20-second start-up transient from the same count spread over five
         * minutes. */
        sl_audio_ev_report();
        /* ...and WHICH SIDE of the transport moved the queue there, which is
         * the one thing the excursion record cannot say: it reports where the
         * queue was thin, not whether the producer or the drain side made it
         * thin. Called from here rather than from inside sl_audio_ev_report so
         * that SL_AUDIO_EV=0 silences one record and not both. */
        sl_audio_win_report();
    } else
        fprintf(stderr, "sightline audio: no device open - nothing was consumed "
                        "(this is trace replay's normal state)\n");
}

void sl_audio_shutdown(void)
{
    sl_audio_report();
    if (g_output_convert) {
        fprintf(stderr, "HOSTOUTPUT source_hz=%u output_hz=%u "
                        "source_frames=%llu converted_frames=%llu "
                        "queued_frames=%llu invalid_blocks=%llu "
                        "conversion_hold_s=%.4f net_output_shift_s=%+.4f\n",
                g_ai_rate, g_obt_freq, g_output_in_frames,
                g_output_converted_frames, g_output_out_frames,
                g_output_invalid_blocks,
                (g_output_expected_frames -
                 (double) g_output_converted_frames) / (double) g_obt_freq,
                (double) g_output_in_frames / (double) g_ai_rate -
                (double) g_output_converted_frames / (double) g_obt_freq);
    }
    if (g_dump != NULL) {
        fclose(g_dump);
        g_dump = NULL;
    }
    if (g_open) {
        SDL_CloseAudioDevice(g_dev);
        g_open = 0;
    }
}
#endif
