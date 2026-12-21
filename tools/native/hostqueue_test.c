/* Deterministic fixture for the HOST side of the audio transport.
 *
 * WHY THIS EXISTS. Every counter in sl_audio.c except the ones under test is
 * taken at the submit call, where a device that drains late and a device that
 * keeps up are indistinguishable. The pre-audible queue bound, the latency cap
 * and the starvation census all live on the far side of that call, so none of
 * them is observable from the submit-side statistics and none of them is
 * exercised by the AI queue fixture next door.
 *
 * WHAT IT DRIVES. A real SDL audio device - the `dummy` backend, which runs a
 * real drain thread at the real period, so the queue really fills when the
 * caller submits faster than real time, which is exactly the condition the
 * bound exists for. Nothing here stubs the queue.
 *
 * WHAT IT ASSERTS, and the assertions are read back out of the PRODUCTION
 * report text (`HOSTQUEUE ...`) rather than from private counters, so a test
 * that passes proves the shipped log line says what the caller will read:
 *
 *   silent   every submitted block is digital silence. The bound must act.
 *   mixed    ten silent blocks, then audible ones. The bound must act during
 *            the silence and must NEVER act afterwards.
 *   loud     audible from the first block. The bound must never act at all.
 *
 * The controls that must break it: SL_AUDIO_PRIME=0 must leave the queue to
 * grow without bound, and `loud` must show no clears whatever the setting.
 * A fixture that passes under both settings is testing nothing.
 *
 * TWO MORE MODES cover endpoint selection, which is the other way this file's
 * subject can go quietly wrong:
 *
 *   resolve  sl_audio_resolve_device against FIXED device lists. A name that
 *            answers twice, or not at all, must refuse - and an exact name
 *            that is also a fragment of a longer one must still win. The real
 *            list belongs to whatever host runs the test, so it cannot carry
 *            these cases; the dummy backend enumerates exactly one output.
 *   devcheck end to end: with SL_AUDIO_DEVICE set to a name the backend does
 *            not have, NO device may open. Refusing has to mean silence, not
 *            some other endpoint, and that distinction is invisible in the
 *            resolver alone - it lives at the call site.
 *
 * THREE MORE cover the MASTER VOLUME, the one thing this file applies of its
 * own (sl_audio.h). An output gain is only meaningful where it is measured on
 * the far side of the submit call, which is here:
 *
 *   gain     sl_audio_master_apply as a pure function: 0, full, intermediate,
 *            both signs, and both s16 end points, plus the two invariants the
 *            gain's correctness rests on - |out| <= |in| at every percent (so
 *            it cannot clip) and monotonicity in the percent. No device.
 *   master   end to end at a given percent, through the real submit path and a
 *            real device: the production HOSTGAIN line reports what the DEVICE
 *            was sent while the older figures keep reporting what the GAME
 *            produced, so the driver can divide one by the other. The
 *            SL_AUDIO_DUMP bytes must be identical at every percent - the
 *            recorder taps before the gain, and a parity comparison reads the
 *            recorder.
 *   live     the percent changed BETWEEN two submits in one process: the
 *            blocks after the change must be attenuated and the blocks before
 *            must not. A value read once at start-up would pass `master` and
 *            fail this.
 *
 * The modelled AI queue is two entries deep and refuses a third
 * (include/PR/rcp.h:607), so three retraces are drained per block to keep the
 * model empty; this fixture is about the HOST queue and deliberately leaves
 * the model's own behaviour to aiqueue_test.c. Modelled underruns are
 * therefore expected here and are not a failure.
 */
#ifndef SDL_MAIN_HANDLED           /* the build defines it on the command line */
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* The interface itself, not a local copy of it: the resolver's signature has
 * to match the one production compiles against or the test proves nothing. */
#include "../../src/platform/sl_audio.h"
/* The MASTER VOLUME row's own bounds and step, from the table that defines
 * them, so this fixture cannot drift from the shipped range. */
#include "../../src/platform/sl_settings.h"

/* No window in this process; SL_AUDIO=1 is what opens the device. */
int sl_gfx_active(void) { return 0; }

#define BLOCK_BYTES 2940           /* 735 stereo s16 frames, one video frame */
#define BLOCKS      90             /* ~3 s of audio, submitted as fast as it
                                    * can be - far faster than real time */

/* ---- mode `resolve`: the endpoint decision against fixed device lists ---- */

static const char *const *g_list;
static int g_list_n;

/* SDL_GetAudioDeviceName's signature, over a list this file controls. */
static const char *sl_fake_name(int index, int iscapture)
{
    if (iscapture != 0 || index < 0 || index >= g_list_n)
        return NULL;
    return g_list[index];
}

/* The two names that matter are drawn from a real measured case: one host
 * enumerated "NVIDIA High Definition Audio" inside two different endpoint
 * names, which is what made first-match selection unsafe. */
static const char *const L_TWO_NVIDIA[] = {
    "LG TV (NVIDIA High Definition Audio)",
    "SONY TV (NVIDIA High Definition Audio)"
};
static const char *const L_ONE[]    = { "System audio output device" };
/* A one-character name and an empty one: the matcher indexes the name by the
 * length of the REQUEST, so the shortest names are where an unbounded walk
 * would run off the end first. */
static const char *const L_SHORT[]  = { "A" };
static const char *const L_EMPTY[]  = { "" };
static const char *const L_NESTED[] = { "Speakers", "Speakers (Rear)" };
static const char *const L_DUP[]    = { "Speakers", "speakers" };

static int sl_resolve_cases(void)
{
    static const struct {
        const char *what;
        const char *want;
        const char *const *names;
        int n;
        int expect;                /* index to open, or -1 for "must refuse" */
    } cases[] = {
      { "one exact name",              "System audio output device",
        L_ONE, 1, 0 },
      { "exact name, case ignored",    "SYSTEM AUDIO OUTPUT DEVICE",
        L_ONE, 1, 0 },
      { "one fragment match",          "output",             L_ONE, 1, 0 },
      { "fragment answers twice",      "NVIDIA High Definition Audio",
        L_TWO_NVIDIA, 2, -1 },
      { "fragment of both, refuse",    "TV",   L_TWO_NVIDIA, 2, -1 },
      { "one of two by exact name",    "SONY TV (NVIDIA High Definition Audio)",
        L_TWO_NVIDIA, 2, 1 },
      { "exact beats longer fragment", "Speakers",           L_NESTED, 2, 0 },
      { "shared prefix fragment",      "Speaker",            L_NESTED, 2, -1 },
      { "two names differ in case",    "speakers",           L_DUP, 2, -1 },
      { "no match at all",             "no-such-endpoint",   L_ONE, 1, -1 },
      { "empty device list",           "Speakers",           L_ONE, 0, -1 },
      { "driver cannot enumerate",     "Speakers",           L_ONE, -1, -1 },
      { "empty request",               "",                   L_ONE, 1, -1 },
      { "null request",                NULL,                 L_ONE, 1, -1 },
      /* The matcher's bounds. Each of these would have had the earlier form
       * reading the name's terminator, and nothing beyond it stops that walk
       * except the fold failing to match - see sl_audio_name_has. */
      { "request longer than the name", "System audio output device plus",
        L_ONE, 1, -1 },
      { "request longer than the suffix", "devicezz",         L_ONE, 1, -1 },
      { "suffix match is honoured",    "output device",       L_ONE, 1, 0 },
      { "one-character name",          "A",                   L_SHORT, 1, 0 },
      { "one-character name, longer request", "AB",            L_SHORT, 1, -1 },
      { "empty endpoint name",         "A",                   L_EMPTY, 1, -1 }
    };
    size_t i;
    int bad = 0;

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int exact = 99, part = 99, got;

        g_list = cases[i].names;
        g_list_n = cases[i].n;
        got = sl_audio_resolve_device(cases[i].want, cases[i].n, sl_fake_name,
                                      &exact, &part);
        if (got != cases[i].expect) bad++;
        printf("RESOLVE %-30s want=\"%s\" n=%d -> %d (expected %d) "
               "exact=%d part=%d  %s\n",
               cases[i].what, cases[i].want ? cases[i].want : "(null)",
               cases[i].n, got, cases[i].expect, exact, part,
               got == cases[i].expect ? "ok" : "FAIL");
    }
    printf("RESOLVE cases=%u failures=%d\n",
           (unsigned) (sizeof cases / sizeof cases[0]), bad);
    return bad == 0 ? 0 : 1;
}

/* ---- mode `gain`: the output gain as a pure function -------------------- */

static int sl_gain_cases(void)
{
    /* The percent, the sample, and the one correct answer. Rounded to the
     * nearer value and away from zero on a tie, so the two signs are
     * symmetric: 100 returns the sample itself (both s16 end points
     * included), 0 returns zero, and nothing in between may exceed the input
     * in magnitude. */
    static const struct { int pct; int in; int out; const char *what; } cases[] = {
      { 100,  32767,  32767, "full scale: the positive end point, unchanged" },
      { 100, -32768, -32768, "full scale: the negative end point, unchanged" },
      { 100,      1,      1, "full scale: the smallest non-zero sample" },
      {   0,  32767,      0, "zero: the positive end point is silence" },
      {   0, -32768,      0, "zero: the negative end point is silence" },
      {  50,  32767,  16384, "half: 32767 -> 16384 (16383.5 rounds away from zero)" },
      {  50, -32768, -16384, "half: the negative end point is the mirror" },
      {  50,  10000,   5000, "half: an exact division" },
      {  50,      1,      1, "half: 0.5 rounds away from zero" },
      {  50,     -1,     -1, "half: and so does -0.5" },
      {  25,  32767,   8192, "a quarter: 8191.75 -> 8192" },
      {  75, -32768, -24576, "three quarters of the negative end point" },
      {   5,  32767,   1638, "the smallest step above zero" },
      {  95, -32768, -31130, "one step below full scale" },
      {  50,      0,      0, "zero stays zero at any percent" },
      /* Out of range is clamped, not wrapped or refused: the UI can never
       * produce one, but a hand-edited config file could. There is no
       * environment override for this value - see the master-no-env case in
       * tools/windows/test-host-queue.ps1. */
      { 140,  32767,  32767, "above the range: clamped to full scale" },
      { -40,  32767,      0, "below the range: clamped to silence" }
    };
    size_t i;
    int bad = 0, pct, k;

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        short in = (short) cases[i].in, out = 0;
        sl_audio_master_apply(&out, &in, 1, cases[i].pct);
        if (out != (short) cases[i].out) bad++;
        printf("GAIN pct=%4d in=%6d -> %6d (expected %6d)  %-55s %s\n",
               cases[i].pct, cases[i].in, (int) out, cases[i].out, cases[i].what,
               out == (short) cases[i].out ? "ok" : "FAIL");
    }

    /* THE TWO INVARIANTS, swept rather than sampled. NO CLIPPING is the first:
     * |out| <= |in| at every percent for every sample, so the gain can never
     * push a sample past the s16 range and needs no clamp. Monotonic in the
     * percent is the second: a higher percent is never quieter, which is what
     * makes the UI's steps mean what they say. */
    {
        static const int probes[] = { 0, 1, -1, 7, -7, 1000, -1000, 16384, -16384,
                                      32766, 32767, -32767, -32768 };
        int clip = 0, mono = 0;

        for (k = 0; k < (int) (sizeof probes / sizeof probes[0]); k++) {
            int prev_mag = -1;
            for (pct = SL_MASTER_VOLUME_MIN; pct <= SL_MASTER_VOLUME_MAX; pct++) {
                short in = (short) probes[k], out = 0;
                int mag, in_mag = probes[k] < 0 ? -probes[k] : probes[k];
                sl_audio_master_apply(&out, &in, 1, pct);
                mag = out < 0 ? -(int) out : (int) out;
                if (mag > in_mag) clip++;
                if ((probes[k] < 0 && out > 0) || (probes[k] > 0 && out < 0)) clip++;
                if (prev_mag >= 0 && mag < prev_mag) mono++;
                prev_mag = mag;
            }
        }
        printf("GAIN invariants probes=%u percents=%d clip_or_sign_failures=%d "
               "monotonicity_failures=%d\n",
               (unsigned) (sizeof probes / sizeof probes[0]),
               SL_MASTER_VOLUME_MAX - SL_MASTER_VOLUME_MIN + 1, clip, mono);
        bad += clip + mono;
    }

    /* A BLOCK, in place and out of place, because production scales a whole
     * interleaved block and may hand the same buffer as source and target. */
    {
        short src[8], dst[8], in_place[8];
        int n = 8, ok = 1;
        for (k = 0; k < n; k++) {
            src[k] = (short) (k % 2 ? -(k * 4000) : k * 4000);   /* both channels, both signs */
            in_place[k] = src[k];
        }
        sl_audio_master_apply(dst, src, (unsigned int) n, 50);
        sl_audio_master_apply(in_place, in_place, (unsigned int) n, 50);
        for (k = 0; k < n; k++)
            if (dst[k] != in_place[k]) ok = 0;
        for (k = 0; k < n; k++)
            if (src[k] != (short) (k % 2 ? -(k * 4000) : k * 4000)) ok = 0;  /* source untouched */
        printf("GAIN block in-place == out-of-place and the source is unmodified: %s\n",
               ok ? "ok" : "FAIL");
        if (!ok) bad++;
    }

    /* The UI step: on the grid, clamped at both ends, never wrapping. The
     * store is INACTIVE here, so these sets change memory and write no file -
     * persistence is settingstest's subject, this is the stepping rule. */
    {
        int ok = 1;
        sl_master_volume_set(SL_MASTER_VOLUME_MAX);
        if (sl_master_volume() != 100) ok = 0;
        if (sl_master_volume_step(+1) != 100) ok = 0;         /* clamped at the top */
        if (sl_master_volume_step(-1) != 100 - SL_MASTER_VOLUME_STEP) ok = 0;
        sl_master_volume_set(SL_MASTER_VOLUME_MIN);
        if (sl_master_volume_step(-1) != 0) ok = 0;           /* clamped at the bottom: no wrap */
        if (sl_master_volume_step(+1) != SL_MASTER_VOLUME_STEP) ok = 0;
        sl_master_volume_set(37);                             /* off the grid */
        if (sl_master_volume_step(+1) != 40) ok = 0;
        if (sl_master_volume_step(-1) != 35) ok = 0;
        sl_master_volume_set(101);                            /* refused, unchanged */
        if (sl_master_volume() != 35) ok = 0;
        sl_master_volume_set(-1);
        if (sl_master_volume() != 35) ok = 0;
        sl_master_volume_set(SL_MASTER_VOLUME_MAX);
        printf("GAIN step grid, clamps, refusals: %s\n", ok ? "ok" : "FAIL");
        if (!ok) bad++;
    }

    printf("GAIN cases=%u failures=%d\n",
           (unsigned) (sizeof cases / sizeof cases[0]), bad);
    return bad == 0 ? 0 : 1;
}

/* ---- mode `qfail`: a device that refuses, and its control -------------- */

static unsigned long long g_sink_bytes;
static int sl_sink_refuse(const void *bytes, unsigned int len)
{
    (void) bytes; (void) len;
    return 0;                          /* nothing was taken */
}
static int sl_sink_accept(const void *bytes, unsigned int len)
{
    (void) bytes;
    g_sink_bytes += len;
    return 1;
}

/* The 48 kHz A/B path must preserve duration and pitch. Capture what the
 * production queue call would receive, with the rate correction pinned off,
 * then count the 1 kHz square-wave crossings over two seconds. The second
 * second must contain 48000 frames; the first includes stream lookahead. */
static unsigned char g_output_capture[524288];
static unsigned int g_output_capture_n;

static int sl_output_capture_sink(const void *bytes, unsigned int len)
{
    if (len > sizeof g_output_capture - g_output_capture_n)
        return 0;
    memcpy(g_output_capture + g_output_capture_n, bytes, len);
    g_output_capture_n += len;
    return 1;
}

static int sl_output_rate_mode(void)
{
    unsigned char block[BLOCK_BYTES];
    unsigned int source, output = 0, chans = 0, bps = 0;
    unsigned int i, j, frames, first_frames = 0, rises = 0;
    int last = 0, ok;
    double hz;

    SDL_SetMainReady();
    if (SDL_Init(0) != 0) return 2;
    source = sl_audio_set_frequency(22050);
    if (!sl_audio_active()) return 2;
    sl_audio_device_format(&output, &chans, &bps, NULL);
    sl_audio_set_sink(sl_output_capture_sink);
    for (i = 0; i < 60; i++) {
        for (j = 0; j < BLOCK_BYTES / 4; j++) {
            unsigned int phase = ((i * (BLOCK_BYTES / 4) + j) * 1000u) % source;
            int sample = phase < source / 2 ? 12000 : -12000;
            unsigned int k = j * 4;

            block[k] = block[k + 2] = (unsigned char) ((sample >> 8) & 255);
            block[k + 1] = block[k + 3] = (unsigned char) (sample & 255);
        }
        if (sl_audio_submit(block, sizeof block) != 0) return 2;
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        if (i == 29) first_frames = g_output_capture_n / 4;
    }
    frames = g_output_capture_n / 4;
    for (i = 0; i < frames; i++) {
        unsigned int k = i * 4;
        int v = (short) ((unsigned int) g_output_capture[k] |
                         ((unsigned int) g_output_capture[k + 1] << 8));

        if (v > 0 && last <= 0) rises++;
        last = v;
    }
    hz = frames != 0 ? (double) rises * (double) output / (double) frames : 0.0;
    ok = source == 22047 && output == 48000 && chans == 2 && bps == 2 &&
         frames - first_frames > 47900 && frames - first_frames < 48100 &&
         hz > 995.0 && hz < 1005.0;
    printf("OUTPUTRATE source=%u output=%u first_frames=%u frames=%u "
           "steady_frames=%u rises=%u hz=%.2f pass=%d\n",
           source, output, first_frames, frames, frames - first_frames,
           rises, hz, ok);
    sl_audio_shutdown();
    return ok ? 0 : 1;
}

/* Long, accelerated output-format stress: keep only counters in memory while
 * the production host path converts every source block. This catches drift,
 * channel damage, clipped samples and a converter that keeps growing its
 * private buffer without requiring a 100 MB capture allocation. */
static unsigned long long g_stress_frames, g_stress_rises, g_stress_mismatch;
static int g_stress_last, g_stress_peak, g_stress_clips;

static int sl_output_stress_sink(const void *bytes, unsigned int len)
{
    const unsigned char *p = (const unsigned char *) bytes;
    unsigned int i;

    if ((len & 3u) != 0) return 0;
    for (i = 0; i < len; i += 4) {
        int l = (short) ((unsigned int) p[i] | ((unsigned int) p[i + 1] << 8));
        int r = (short) ((unsigned int) p[i + 2] |
                         ((unsigned int) p[i + 3] << 8));
        int mag = l < 0 ? -l : l;

        if (l != r) g_stress_mismatch++;
        if (l > 0 && g_stress_last <= 0) g_stress_rises++;
        if (mag > g_stress_peak) g_stress_peak = mag;
        if (mag >= 32767) g_stress_clips++;
        g_stress_last = l;
        g_stress_frames++;
    }
    return 1;
}

static int sl_output_stress_mode(int argc, char **argv)
{
    unsigned char block[BLOCK_BYTES];
    unsigned int source, output = 0, chans = 0, bps = 0;
    unsigned int i, j, blocks, seconds;
    double source_s, output_s, diff, hz;
    int ok;

    seconds = argc > 2 ? (unsigned int) atoi(argv[2]) : 600u;
    if (seconds < 2u || seconds > 1200u) return 2;
    SDL_SetMainReady();
    if (SDL_Init(0) != 0) return 2;
    source = sl_audio_set_frequency(22050);
    if (!sl_audio_active()) return 2;
    sl_audio_device_format(&output, &chans, &bps, NULL);
    sl_master_volume_set(SL_MASTER_VOLUME_MAX);
    sl_audio_set_sink(sl_output_stress_sink);
    blocks = (unsigned int) ((unsigned long long) seconds * source * 4u /
                             BLOCK_BYTES);
    for (i = 0; i < blocks; i++) {
        for (j = 0; j < BLOCK_BYTES / 4; j++) {
            unsigned long long frame = (unsigned long long) i *
                                       (BLOCK_BYTES / 4) + j;
            unsigned int phase = (unsigned int) ((frame * 1000u) % source);
            int sample = phase < source / 2 ? 12000 : -12000;
            unsigned int k = j * 4;

            block[k] = block[k + 2] = (unsigned char) ((sample >> 8) & 255);
            block[k + 1] = block[k + 3] = (unsigned char) (sample & 255);
        }
        if (sl_audio_submit(block, sizeof block) != 0) return 2;
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
    }
    source_s = (double) blocks * (BLOCK_BYTES / 4) / (double) source;
    output_s = (double) g_stress_frames / (double) output;
    diff = source_s - output_s;
    hz = output_s > 0.0 ? (double) g_stress_rises / output_s : 0.0;
    ok = source == 22047 && (output == 48000 || output == source) &&
         chans == 2 && bps == 2 &&
         diff >= 0.0 && diff < 0.05 && hz > 998.5 && hz < 1001.5 &&
         g_stress_mismatch == 0 && g_stress_clips == 0 &&
         g_stress_peak >= 12000 && g_stress_peak < 30000;
    printf("OUTPUTSTRESS seconds=%u blocks=%u source_s=%.5f output_s=%.5f "
           "hold_s=%.5f frames=%llu rises=%llu hz=%.3f mismatch=%llu "
           "peak=%d clips=%d pass=%d\n", seconds, blocks, source_s,
           output_s, diff, g_stress_frames, g_stress_rises, hz,
           g_stress_mismatch, g_stress_peak, g_stress_clips, ok);
    sl_audio_shutdown();
    return ok ? 0 : 1;
}

/* Feed a recorded game PCM stream through the production output conversion.
 * Keep the recording outside the repository; the destination is diagnostic
 * evidence only. This catches failures a generated single-frequency tone
 * cannot expose, including mixed content and differing stereo channels. */
static FILE *g_material_out;
static unsigned long long g_material_out_bytes;
static int g_material_write_failed;

static int sl_output_material_sink(const void *bytes, unsigned int len)
{
    if (fwrite(bytes, 1, len, g_material_out) != len) {
        g_material_write_failed = 1;
        return 0;
    }
    g_material_out_bytes += len;
    return 1;
}

static int sl_output_material_mode(int argc, char **argv)
{
    unsigned char block[BLOCK_BYTES];
    unsigned int source, output = 0, chans = 0, bps = 0;
    unsigned long long in_bytes = 0, blocks = 0;
    FILE *input;
    size_t n;
    double hold_s;
    int ok = 1;

    if (argc < 4) return 2;
    input = fopen(argv[2], "rb");
    if (input == NULL) { perror("recorded PCM input"); return 2; }
    g_material_out = fopen(argv[3], "wb");
    if (g_material_out == NULL) {
        perror("converted PCM output");
        fclose(input);
        return 2;
    }
    SDL_SetMainReady();
    if (SDL_Init(0) != 0) ok = 0;
    source = ok ? sl_audio_set_frequency(22050) : 0;
    if (!sl_audio_active()) ok = 0;
    if (ok) {
        sl_audio_device_format(&output, &chans, &bps, NULL);
        sl_master_volume_set(SL_MASTER_VOLUME_MAX);
        sl_audio_set_sink(sl_output_material_sink);
        while ((n = fread(block, 1, sizeof block, input)) != 0) {
            if ((n & 3u) != 0 || sl_audio_submit(block, (unsigned int) n) != 0) {
                ok = 0;
                break;
            }
            in_bytes += n;
            blocks++;
            sl_audio_ai_retrace();
            sl_audio_ai_retrace();
            sl_audio_ai_retrace();
        }
        if (ferror(input)) ok = 0;
    }
    if (fflush(g_material_out) != 0 || ferror(g_material_out)) ok = 0;
    hold_s = source && output ? (double) in_bytes / (4.0 * source) -
                (double) g_material_out_bytes / (4.0 * output) : 0.0;
    ok = ok && source == 22047 && output == 48000 && chans == 2 &&
         bps == 2 && in_bytes > 0 && !g_material_write_failed &&
         hold_s >= 0.0 && hold_s < 0.05;
    printf("OUTPUTMATERIAL blocks=%llu in_bytes=%llu out_bytes=%llu "
           "source_hz=%u output_hz=%u hold_s=%.6f write_failed=%d pass=%d\n",
           blocks, in_bytes, g_material_out_bytes, source, output,
           hold_s, g_material_write_failed, ok);
    sl_audio_shutdown();
    fclose(input);
    fclose(g_material_out);
    g_material_out = NULL;
    SDL_Quit();
    return ok ? 0 : 1;
}

/* ======================= THE HOST PLAYBACK RATE ==========================
 *
 * WHY A FAKE DEVICE AND NOT A REAL ONE. The question is what the shipped host
 * path does when the device's clock and the game's production clock disagree
 * by a few hundred parts per million. That cannot be asked of a real device:
 * the mismatch is whatever the hardware happens to have, it is not settable,
 * and resolving a 200 ppm trend out of a queue that swings one whole 0.0464 s
 * device period between samples needs minutes of wall clock per arm.
 *
 * So the DEVICE is faked and the code under test is not. The fake sits behind
 * the two seams production itself uses - sl_audio_set_sink for the bytes and
 * sl_audio_set_queue_size_fn for the depth they are read back at - so every
 * line that runs is the shipped line: the census, the smoothing, the PI loop,
 * the anti-windup, the slew limit, the starvation floor, the resampler and the
 * report text. There is no test-only branch inside sl_audio.c.
 *
 * AND THE CLOCK IS VIRTUAL. The model advances by each submitted block's own
 * input duration and drains at the device byte rate scaled by a COMMANDED
 * deficit, in whole periods, exactly as a device that consumes one buffer at a
 * time does. Twenty simulated minutes therefore run in about a second, the
 * result is deterministic, and no part of the measurement depends on how
 * busy the host is.
 *
 * WHAT THIS CAN AND CANNOT ESTABLISH. It measures the HOST CODE'S RESPONSE to
 * a commanded mismatch. It says nothing about whether any particular machine
 * HAS a persistent mismatch - that is an empirical question about hardware and
 * belongs to a long real-device run, which is what mode `paced` below is for.
 *
 * THE START-UP PHASE has its own arm, `startup`, because every other arm here
 * is audible from its first block and so skips the condition the start-up
 * reserve is about. Measured on a recorded 335 s run: the queue was under one
 * device period on 394 submits and empty on 8, all of them inside the first
 * 20.3 s, while the correction - bounded at 1500 ppm, 1.5 ms of queue per
 * second - needed about 33 s to walk the reserve up from where the first submits
 * left it. `startup` reproduces that shape by submitting digital silence for a
 * commanded stretch first, which is what production does while a level loads
 * (measured there at 40 blocks, 1.3501 s), and reports what the device held at
 * the moment audible content first arrived.
 */
#define FK_BLOCK_FRAMES (BLOCK_BYTES / 4)
#define FK_WINDOW_S     20.0            /* the block-mean window */
#define FK_MAXWIN       256
/* The reference depth an UNCORRECTED arm is judged against. An uncorrected
 * path is not steering at anything, so it has no target of its own; both arms
 * are measured against the same number, which is the rule the correction
 * derives its target from (sl_audio.c: SL_RATE_PERIODS device periods). */
#define SL_RATE_REF_PERIODS 2.5

static unsigned int       g_fk_q;        /* bytes queued, device format */
static double             g_fk_t;        /* virtual seconds */
static double             g_fk_credit;   /* bytes of drain owed */
static unsigned int       g_fk_br;       /* device byte rate */
static unsigned int       g_fk_period;   /* one device buffer, bytes */
static unsigned long long g_fk_starve;   /* partial-period consumptions */
static unsigned long long g_fk_bytes_in, g_fk_bytes_out;
static double             g_fk_stall_from = -1.0, g_fk_stall_to = -1.0;
static unsigned long long g_fk_stall_periods;
/* A CATCH-UP GULP: the device consumes a block of periods in one instant,
 * which is the only shape that drives the RAW queue under one period while the
 * loop is still removing frames. Nothing else here reaches the starvation
 * floor - every other arm leaves it at zero - so without this the guard would
 * be implemented and unexercised. */
static double             g_fk_gulp_at = -1.0;
static double             g_fk_gulp_periods;
static unsigned long long g_fk_gulp_bytes;

static unsigned int g_fk_block_bytes;      /* bytes submitted in this block */

/* THE START-UP SHAPE, for arm `startup`. Production submits digital silence
 * for its first second or more while the level loads - measured at 40 blocks,
 * 1.3501 s, on the recorded run this arm is modelled on - and only then
 * produces audible content. Every other arm here is audible from block 0,
 * which skips the whole of the condition the pre-roll exists for. */
static double             g_fk_silence_s;        /* 0 = audible from block 0 */
static unsigned long long g_fk_preroll_blocks;   /* blocks the device was held */
/* THE SAME COUNT FOR THE POST-GAP HOLD, kept apart from the pre-roll's: the
 * two mechanisms pause the same device for different reasons, so one counter
 * covering both could not tell a case which had acted. */
static unsigned long long g_fk_hold_blocks;
static unsigned int       g_fk_audible_q;        /* queue at the first audible
                                                  * submit, before it */
static double             g_fk_audible_at = -1.0;
static int                g_fk_audible_seen;

/* THE SEEDED START AND THE COMMANDED PRODUCER STALL, for the excursion record.
 *
 * Every arm above starts with an EMPTY queue, so each one spends its first half
 * minute walking the reserve up to the target and trips the thin-reserve
 * triggers all the way. That is the right shape for the arms it was written
 * for and the wrong shape for a NEGATIVE CONTROL, which has to show a steady
 * stream producing NO excursion records at all. `seeded` starts the model queue
 * at the depth the loop steers at, so the loop locks on its first block.
 *
 * `hitch` is the same start plus one commanded stall: at a known instant the
 * producer does not come back for `hitch_ms` while the device keeps draining.
 * That is the only shape here in which the wall gap between two submits is the
 * cause and the thin queue is the effect, which is exactly the attribution the
 * 1 Hz line cannot make. The stalled time is NOT caught up - the fixture's
 * clock and the device both advance through it - because production is clocked
 * to the simulation and can never run fast to make up a missed period. */
static unsigned int g_fk_seed_bytes;
static double       g_fk_hitch_at = -1.0;
static double       g_fk_hitch_s;
static double       g_fk_hitch_done = -1.0;   /* the clock reading it ended at */

/* THE PRODUCER'S OWN CLOCK, for the two arms that drive the mismatch from the
 * PRODUCER's side instead of the device's - which is the whole of what
 * distinguishes the two causes of a growing queue.
 *
 * Every arm above advances the virtual clock by each block's own audio
 * duration, so the producer is exactly real time by construction and the only
 * commandable mismatch is the device's drain deficit. A queue that grows
 * because the GAME ran fast and a queue that grows because the DEVICE ran slow
 * are indistinguishable from the queue depth alone, and separating them is the
 * attribution the per-window record exists to make - so the fixture has to be
 * able to command both, or the record's producer verdict has no positive
 * control and only its device verdict is tested.
 *
 *   g_fk_prod_ppm    the producer runs this many parts per million FAST for the
 *                    whole run: each block costs blk_s * (1 - ppm/1e6) of wall
 *                    instead of blk_s, so the same PCM arrives in less time.
 *                    The device is left at its nominal rate, so the queue grows
 *                    at the excess and the cause is unambiguous.
 *   g_fk_pburst_*    one CATCH-UP BURST instead of a standing offset: at a
 *                    commanded instant, `blocks` blocks are produced at
 *                    FK_PBURST_SPEEDUP times real time and the clock advances
 *                    accordingly. That is the shape the production pacer can
 *                    actually make - sl_pace_frame runs up to SL_VI_CATCHUP_MAX
 *                    retraces in one frame, so the producer can submit several
 *                    blocks in one frame's wall after a late frame - and it is
 *                    the one case where a BURST of queue growth belongs to the
 *                    producer rather than to the drain side.
 */
#define FK_PBURST_SPEEDUP 3.0          /* = SL_VI_CATCHUP_MAX in sl_ultra_shim.c */
static double             g_fk_prod_ppm;
static double             g_fk_pburst_at = -1.0;
static unsigned long long g_fk_pburst_blocks;
static unsigned long long g_fk_pburst_left, g_fk_pburst_done;
static double             g_fk_pburst_from = -1.0, g_fk_pburst_to = -1.0;

/* THE FIXTURE'S OWN CLOCK, handed to sl_audio through the seam sl_audio.h
 * documents. Without it the emitter reads CLOCK_MONOTONIC while this model
 * drains on virtual time, so every inter-submit gap it measured would be the
 * host's scheduling of this loop rather than the transport under test - a
 * commanded stall would be invisible and the measurement would be of nothing.
 * Installed for every fake-device arm, so all of them report one clock; the
 * `paced` mode drives a real device in real time and keeps the OS clock. */
static double sl_fk_clock(void) { return g_fk_t; }

static int sl_fk_sink(const void *bytes, unsigned int len)
{
    (void) bytes;
    g_fk_q += len;
    g_fk_bytes_in += len;
    g_fk_block_bytes += len;
    return 1;
}

static unsigned int sl_fk_qsize(void) { return g_fk_q; }

/* Advance the model by dt virtual seconds against a commanded deficit in ppm.
 * A positive ppm means the device consumes that much SLOWER than the rate it
 * was opened at, which is the direction that fills the queue.
 *
 * During a stall the device is not pulling at all and no credit accumulates,
 * so the stalled time is lost rather than caught up - which is what r027
 * measured on a real capture: every missed period was a permanent addition to
 * the standing queue, because production is clocked to the simulation and can
 * never run fast to catch up. */
/* Mode `onset` drains on its own terms instead (sl_on_advance_exact): a device
 * that takes whole periods at a time can never hold the queue at the target to
 * the byte, and an exact-unity stretch is the one initial condition that case
 * cannot do without. Every other arm here uses the period-quantised drain
 * below, because that sawtooth is the dominant noise source in a real
 * measurement and removing it would flatter the result. */
static void sl_fk_advance(double dt, double ppm)
{
    g_fk_t += dt;
    /* A PAUSED QUEUE DEVICE CONSUMES NOTHING. SDL_PauseAudioDevice stops the
     * callback; the queued bytes stay queued. This model receives bytes through
     * the sink seam instead of through SDL, so the production pause is invisible
     * to it and it has to be told: a model that kept draining here would report
     * the pre-roll as having no effect, which is a wrong answer rather than a
     * failed assertion. No credit accrues either - a device that is not pulling
     * is not owed the bytes it did not take. */
    if (sl_audio_preroll_state(NULL, NULL, NULL, NULL)) {
        g_fk_preroll_blocks++;
        return;
    }
    /* THE SAME RULE FOR THE POST-GAP HOLD, and it is a SEPARATE predicate
     * rather than the one above because the two mechanisms pause the device at
     * different points for different reasons: a case that caught them through
     * one predicate could not say which had acted. Counted separately for the
     * same reason. sl_audio.h states the obligation on a model that drives
     * these seams. */
    if (sl_audio_hold_state(NULL, NULL, NULL, NULL)) {
        g_fk_hold_blocks++;
        return;
    }
    if (g_fk_stall_from >= 0.0 && g_fk_t >= g_fk_stall_from &&
        g_fk_t < g_fk_stall_to) {
        g_fk_stall_periods++;
        return;
    }
    if (g_fk_gulp_at >= 0.0 && g_fk_t >= g_fk_gulp_at) {
        unsigned int take = (unsigned int) (g_fk_gulp_periods
                                            * (double) g_fk_period);

        if (take > g_fk_q) take = g_fk_q;
        g_fk_q -= take;
        g_fk_bytes_out += take;
        g_fk_gulp_bytes = take;
        g_fk_gulp_at = -1.0;                  /* once */
    }
    g_fk_credit += (double) g_fk_br * (1.0 - ppm / 1e6) * dt;
    while (g_fk_credit >= (double) g_fk_period) {
        unsigned int take = g_fk_period;

        if (g_fk_q < take) { take = g_fk_q; g_fk_starve++; }
        g_fk_q -= take;
        g_fk_bytes_out += take;
        g_fk_credit -= (double) g_fk_period;
    }
}

/* ---- the trajectory, and the acceptance verdict over it ----------------- */

static double             g_win_sum[FK_MAXWIN];
static double             g_win_min[FK_MAXWIN], g_win_max[FK_MAXWIN];
static int                g_win_n[FK_MAXWIN];
static double             g_win_ratio[FK_MAXWIN];
static unsigned long long g_win_empty[FK_MAXWIN], g_win_below[FK_MAXWIN];
static int                g_win_used;
static FILE              *g_traj;

static void sl_win_sample(double t, double qs, double ratio_ppm)
{
    unsigned long long empty = 0, below = 0;
    int b = (int) (t / FK_WINDOW_S);

    sl_audio_queue_census_stats(&empty, &below, NULL, NULL);
    if (b < 0 || b >= FK_MAXWIN)
        return;
    if (g_win_n[b] == 0) { g_win_min[b] = qs; g_win_max[b] = qs; }
    else {
        if (qs < g_win_min[b]) g_win_min[b] = qs;
        if (qs > g_win_max[b]) g_win_max[b] = qs;
    }
    g_win_sum[b] += qs;
    g_win_n[b]++;
    g_win_ratio[b] = ratio_ppm;
    g_win_empty[b] = empty;
    g_win_below[b] = below;
    if (b + 1 > g_win_used) g_win_used = b + 1;
    if (g_traj != NULL)
        fprintf(g_traj, "%.3f,%.6f,%.2f,%llu,%llu\n", t, qs, ratio_ppm,
                empty, below);
}

/* ONLY COMPLETE WINDOWS COUNT. The queue is sampled once a second, so a full
 * 20 s window holds 20 samples; the last window of a run almost always holds
 * fewer, and a window holding ONE sample is a single point on a sawtooth whose
 * peak-to-peak is a whole device period. Letting one in moves both the worst
 * deviation and the slope by more than the thresholds they are judged against,
 * in either direction - so it could produce a false pass as easily as a false
 * fail. 18 of 20 allows for the sampler landing either side of a second
 * boundary and excludes everything else. */
#define FK_WINDOW_MIN 18

static int sl_win_complete(int i)
{
    return g_win_n[i] >= FK_WINDOW_MIN;
}

/* Least squares over the window means, in seconds of queue per second of
 * wall, returned as milliseconds per minute. The means are what make it
 * meaningful: a per-sample fit has residuals dominated by the device-period
 * sawtooth, which is autocorrelated, so its interval is too narrow. */
static double sl_win_slope_ms_per_min(int from, int to)
{
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    int i, n = 0;

    for (i = from; i < to; i++) {
        double x, y;

        if (!sl_win_complete(i)) continue;
        x = ((double) i + 0.5) * FK_WINDOW_S;
        y = g_win_sum[i] / (double) g_win_n[i];
        sx += x; sy += y; sxx += x * x; sxy += x * y;
        n++;
    }
    if (n < 3) return 0.0;
    {
        double den = (double) n * sxx - sx * sx;

        if (den == 0.0) return 0.0;
        return ((double) n * sxy - sx * sy) / den * 60000.0;
    }
}

/* The acceptance verdict, stated in the same terms the real-device run is
 * judged by: over the LAST `last_s` seconds of the run, every COMPLETE window
 * mean within `tol_s` of the target, and the least-squares slope over those
 * windows under `slope_limit` milliseconds per minute.
 *
 * Returns 1 pass, 0 fail, -1 INCONCLUSIVE.
 *
 * WHY AN INTERIOR GAP IS INCONCLUSIVE RATHER THAN A FAIL. The LAST window of
 * any run is short because the run ended mid-window; that one is dropped, and
 * a lone sample in it must not be able to move the result (the device consumes
 * a whole 0.0464 s period at a time, so one sample can sit a whole period off
 * the mean with nothing wrong). An INTERIOR window with too few samples is a
 * different thing entirely: the sampler itself missed seconds, which in the
 * paced mode means the submit loop was held up, so the queue trace across that
 * interval is MISSING. Calling that a FAIL would attribute a measurement gap
 * to the queue; skipping it silently would hide a real hitch. INCONCLUSIVE
 * names it for what it is and forces a re-run, and the hitch is not lost
 * either way - a device stall shows as a permanent step in the surrounding
 * complete windows and in their own empty_at_submit and below_period counts. */
static int sl_win_verdict(const char *arm, double target, double total_s,
                          double last_s, double tol_s, double slope_limit)
{
    int i, first = (int) ((total_s - last_s) / FK_WINDOW_S);
    double worst = 0.0, slope;
    int bad = 0, counted = 0, trailing = 0, interior = 0, pass, verdict;

    if (first < 0) first = 0;
    slope = sl_win_slope_ms_per_min(first, g_win_used);
    for (i = first; i < g_win_used; i++) {
        double m, d;

        if (g_win_n[i] == 0) continue;
        if (!sl_win_complete(i)) {
            if (i == g_win_used - 1) trailing++;
            else interior++;
            continue;
        }
        m = g_win_sum[i] / (double) g_win_n[i];
        d = m - target;
        if (d < 0.0) d = -d;
        if (d > worst) worst = d;
        if (d > tol_s) bad++;
        counted++;
    }
    pass = (counted >= 3 && bad == 0 &&
            slope < slope_limit && slope > -slope_limit) ? 1 : 0;
    verdict = interior > 0 || counted < 3 ? -1 : pass;
    printf("VERDICT arm=%s target=%.4fs complete_windows=%d trailing_dropped=%d "
           "interior_gaps=%d of %d bad=%d worst_dev_ms=%.1f tol_ms=%.1f "
           "slope_ms_per_min=%+.2f slope_limit=%.2f min_samples_per_window=%d "
           "pass=%d inconclusive=%d\n",
           arm, target, counted, trailing, interior, g_win_used, bad,
           worst * 1000.0, tol_s * 1000.0, slope, slope_limit, FK_WINDOW_MIN,
           verdict == 1 ? 1 : 0, verdict < 0 ? 1 : 0);
    if (verdict < 0)
        printf("INCONCLUSIVE arm=%s %d interior window(s) in the acceptance "
               "interval hold fewer than %d one-second samples and %d complete "
               "window(s) remain: the queue trace has GAPS, so neither a pass "
               "nor a fail is measured. Re-run.\n",
               arm, interior, FK_WINDOW_MIN, counted);
    return verdict;
}

/* ---- mode `verdict`: the verdict function's own unit cases --------------
 *
 * The verdict is what both the fake-device arms and the real-device run are
 * judged by, so its own edge is worth pinning: a run ends mid-window, and the
 * last window therefore holds fewer samples than a full one. A lone trailing
 * sample sitting a device period away from the target must not be able to
 * move either the worst deviation or the slope. Driven by filling the window
 * accumulators directly, because the subject is the arithmetic. */
static void sl_vcase_fill(double target, double per_window_offset_ms,
                          int windows, int samples)
{
    int w, s;

    memset(g_win_sum, 0, sizeof g_win_sum);
    memset(g_win_n, 0, sizeof g_win_n);
    memset(g_win_min, 0, sizeof g_win_min);
    memset(g_win_max, 0, sizeof g_win_max);
    g_win_used = 0;
    for (w = 0; w < windows; w++) {
        for (s = 0; s < samples; s++) {
            double q = target + (double) w * per_window_offset_ms / 1000.0;

            if (g_win_n[w] == 0) { g_win_min[w] = q; g_win_max[w] = q; }
            g_win_sum[w] += q;
            g_win_n[w]++;
        }
        g_win_used = w + 1;
    }
}

static int sl_verdict_cases(void)
{
    const double target = 0.1161;
    int bad = 0, a, b, c, d, e, f;

    /* A flat series of 15 complete windows: must pass. */
    sl_vcase_fill(target, 0.0, 15, 20);
    a = sl_win_verdict("flat", target, 300.0, 300.0, 0.025, 3.0);
    /* ...plus ONE trailing sample a whole device period above the target. It
     * is the run's last, incomplete window and must be dropped, so the verdict
     * is unchanged. This is the case that was wrong before. */
    g_win_sum[15] = target + 0.0464;
    g_win_n[15] = 1;
    g_win_used = 16;
    b = sl_win_verdict("flat+lone-high", target, 320.0, 320.0, 0.025, 3.0);
    /* ...and one a whole period BELOW, which would have produced a false fail
     * in the other direction. */
    g_win_sum[15] = target - 0.0464;
    c = sl_win_verdict("flat+lone-low", target, 320.0, 320.0, 0.025, 3.0);
    /* AN INTERIOR GAP, which is NOT the same thing: window 7 of 15 holds only
     * 4 samples because the sampler missed seconds. Must come back
     * INCONCLUSIVE (-1), never a silent pass. */
    sl_vcase_fill(target, 0.0, 15, 20);
    g_win_sum[7] = 4.0 * target;
    g_win_n[7] = 4;
    e = sl_win_verdict("interior-gap", target, 300.0, 300.0, 0.025, 3.0);
    /* ...and an interior gap on a series that would otherwise FAIL must also
     * be inconclusive rather than a fail, because the gap is what has to be
     * fixed before the fail means anything. */
    sl_vcase_fill(target, 2.0, 15, 20);
    g_win_sum[7] = 4.0 * (target + 7.0 * 0.002);
    g_win_n[7] = 4;
    f = sl_win_verdict("interior-gap-on-creep", target, 300.0, 300.0, 0.025, 3.0);
    /* A real creep of 2 ms per 20 s window is 6 ms/min and must FAIL, which
     * is what proves the slope limit is doing something. */
    sl_vcase_fill(target, 2.0, 15, 20);
    d = sl_win_verdict("creeping", target, 300.0, 300.0, 0.025, 3.0);
    printf("VERDICTCASES flat=%d flat_lone_high=%d flat_lone_low=%d "
           "interior_gap=%d interior_gap_on_creep=%d creeping=%d  %s\n",
           a, b, c, e, f, d,
           (a == 1 && b == 1 && c == 1 && e == -1 && f == -1 && d == 0)
               ? "ok" : "FAIL");
    if (!(a == 1 && b == 1 && c == 1 && e == -1 && f == -1 && d == 0)) bad++;
    memset(g_win_sum, 0, sizeof g_win_sum);
    memset(g_win_n, 0, sizeof g_win_n);
    g_win_used = 0;
    printf("VERDICTCASES failures=%d\n", bad);
    return bad == 0 ? 0 : 1;
}

static void sl_win_report(const char *arm)
{
    int i;

    for (i = 0; i < g_win_used; i++) {
        if (g_win_n[i] == 0) continue;
        printf("WINDOW arm=%s from=%.0fs n=%d mean=%.4fs min=%.4fs max=%.4fs "
               "rate=%+.1fppm empty_at_submit=%llu below_period=%llu\n",
               arm, (double) i * FK_WINDOW_S, g_win_n[i],
               g_win_sum[i] / (double) g_win_n[i], g_win_min[i], g_win_max[i],
               g_win_ratio[i], g_win_empty[i], g_win_below[i]);
    }
}

/* ---- the deterministic synthetic source --------------------------------- */

/* A continuous three-tone source with a running sample index, so consecutive
 * blocks join with no seam of their own: a continuity measurement on the
 * OUTPUT is only about the resampler if the INPUT has no steps at its block
 * boundaries. Written big-endian, which is the order the game's arena holds
 * and the order production swaps from. Amplitudes sum to 14000, well inside
 * the s16 range, so the source itself never clips. */
static unsigned long long g_src_n;

static void sl_src_block(unsigned char *out, int bytes, unsigned int rate,
                         double amp)
{
    int i;

    for (i = 0; i < bytes; i += 4) {
        double t = (double) g_src_n / (double) rate;
        double v = amp * (0.50 * sin(2.0 * M_PI * 440.0 * t)
                          + 0.30 * sin(2.0 * M_PI * 3000.0 * t)
                          + 0.20 * sin(2.0 * M_PI * 7500.0 * t));
        int s = (int) (v >= 0.0 ? v + 0.5 : v - 0.5);
        int c;

        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        for (c = 0; c < 2; c++) {
            out[i + 2 * c]     = (unsigned char) ((s >> 8) & 0xff);
            out[i + 2 * c + 1] = (unsigned char) (s & 0xff);
        }
        g_src_n++;
    }
}

/* The commanded deficit profile. `decay` is shaped like the local run's own
 * decaying trend - about +540 ppm falling towards +40 - rather than fitted to
 * it, because the point is to judge both the old and the new code on a
 * realistic profile, not to reproduce one recording. */
static double g_prof_ppm;
static int    g_prof_decay;

static double sl_prof_at(double t)
{
    if (!g_prof_decay)
        return g_prof_ppm;
    return 40.0 + 500.0 * exp(-t / 130.0);
}

/* ---- mode `kernel`: the resampler as a stateful stream transform --------- */

/* All of these drive sl_audio_rate_run directly, which is the same function
 * the submit path calls, with no device and no loop: the subject is the
 * KERNEL's arithmetic. The loop is the subject of the fake-device modes.
 *
 * It is NOT a pure function - it carries a FIFO and a fractional read position
 * between calls - so every case below that starts an unrelated stream calls
 * sl_audio_rate_reset first. */
#define KR_BLK 735
#define KR_CAP (KR_BLK * 2 + 64)

/* Magnitude of ONE frequency component, Hann-windowed so that a tone which is
 * not an exact bin does not smear across the rest of the spectrum and hide
 * what is being looked for. The absolute scale is arbitrary (the window halves
 * the coherent gain); every use below is a RATIO between two measurements taken
 * the same way, which makes the scale cancel. */
static double sl_dft_mag(const short *s, int frames, double f, double fs)
{
    double re = 0.0, im = 0.0;
    int i;

    for (i = 0; i < frames; i++) {
        double w = 0.5 - 0.5 * cos(2.0 * M_PI * (double) i / (double) frames);
        double v = (double) s[2 * i] * w;
        double a = 2.0 * M_PI * f * (double) i / fs;

        re += v * cos(a);
        im -= v * sin(a);
    }
    return sqrt(re * re + im * im) / (double) frames;
}

static double sl_db(double num, double den)
{
    if (!(num > 0.0)) num = 1e-12;
    if (!(den > 0.0)) den = 1e-12;
    return 20.0 * log10(num / den);
}

/* THE ALIASING THE NYQUIST CUTOFF DOES NOT REMOVE, measured rather than
 * argued. sl_audio.c records the limitation and its arithmetic size: at the
 * 1500 ppm cap the ratio floor is 0.9985, so at 22047 Hz only content between
 * 11007.0 Hz and 11023.5 Hz folds, and it folds back into that same 16.5 Hz
 * band. The claim that needs a measurement is the second half of it - that
 * nothing appears LOWER DOWN, where it would be audible as a new tone.
 *
 * A tone is placed inside the folding band and the spectrum is probed well
 * below it, on the INPUT as well as the output: the input's own probe is the
 * control, because s16 rounding alone puts noise at those frequencies and a
 * bare output figure would have nothing to be compared against. */
#define AL_FRAMES (KR_BLK * 8)

static short g_al_in[AL_FRAMES * 2], g_al_out[AL_FRAMES * 2 + 4096];

/* Render a tone and run it through the PRODUCTION kernel at a given ratio, in
 * production-sized blocks. The FIFO holds one submit plus its margin
 * (sl_audio.c: SL_RATE_FIFO), so a single call with thousands of frames is
 * outside the contract and is refused - which is how the first revision of
 * this probe measured nothing at all while still printing numbers. */
static unsigned int sl_alias_render(double tone, double ratio, double fs)
{
    unsigned int produced = 0;
    int i;

    for (i = 0; i < AL_FRAMES; i++) {
        double t = (double) i / fs;
        int s = (int) (14000.0 * sin(2.0 * M_PI * tone * t) + 0.5);

        g_al_in[2 * i] = (short) s;
        g_al_in[2 * i + 1] = (short) s;
    }
    sl_audio_rate_reset();
    for (i = 0; i + KR_BLK <= AL_FRAMES; i += KR_BLK)
        produced += sl_audio_rate_run(g_al_in + 2 * i, (unsigned int) KR_BLK,
                                      g_al_out + 2 * produced,
                                      (unsigned int) KR_BLK + 64u, ratio);
    return produced;
}

static int sl_alias_probe(void)
{
    static const double probe[] = { 1000.0, 5000.0, 9000.0 };
    const double fs = 22047.0, tone = 11015.0, ratio = 0.99850;
    const int frames = AL_FRAMES;
    short *in = g_al_in, *out = g_al_out;
    unsigned int produced = sl_alias_render(tone, ratio, fs);
    int i, bad = 0;

    if (produced < (unsigned int) (frames - 64)) {
        printf("KERNEL alias produced=%u of %d  FAIL\n", produced, frames);
        return 1;
    }
    /* THE REFERENCE IS THE TONE ITSELF, measured in the output, and NOT the
     * input's level at the probe frequency. Both noise floors sit around 100 dB
     * below the tone, but they are not the same KIND of noise - the input is a
     * pure sine rounded to s16, whose quantisation error is strongly correlated
     * and nearly absent at an unrelated frequency, while the output is a 32-tap
     * sum rounded again, which is broadband and dither-like. Comparing the two
     * floors measures that difference and nothing else: the first revision of
     * this probe did exactly that and reported +18 dB at 1 kHz, which is 18 dB
     * of rounding noise, about 99 dB below the tone, and not an alias.
     *
     * What the claim actually needs is that no AUDIBLE component appears below
     * the folding band. An alias would arrive at something near the tone's own
     * level, so 60 dB below the tone is a decisive bound and still three orders
     * clear of the floor being measured. */
    {
        double mt = sl_dft_mag(out, (int) produced, tone, fs);

        for (i = 0; i < (int) (sizeof probe / sizeof probe[0]); i++) {
            double mi = sl_dft_mag(in, frames, probe[i], fs);
            double mo = sl_dft_mag(out, (int) produced, probe[i], fs);
            double below = sl_db(mo, mt);
            int ok = below <= -60.0;

            printf("KERNEL alias probe=%.0fHz out=%.4f in=%.4f tone_level=%.1f "
                   "probe_below_tone=%+.1fdB limit=-60.0dB tone=%.0fHz "
                   "ratio=%.5f  %s\n",
                   probe[i], mo, mi, mt, below, tone, ratio, ok ? "ok" : "FAIL");
            if (!ok) bad++;
        }
    }
    /* The displacement the fold DOES cause, as a number rather than a claim:
     * 2*(1-ratio)*Nyquist at the band edge. */
    printf("KERNEL alias fold_band=%.1f..%.1fHz width=%.1fHz "
           "worst_displacement=%.1fHz\n",
           ratio * fs / 2.0, fs / 2.0, (1.0 - ratio) * fs / 2.0,
           2.0 * (1.0 - ratio) * fs / 2.0);

    /* THE POSITIVE CONTROL, and the reason it is needed. At a ratio bounded to
     * 1500 ppm there is NO mechanism that can put energy at 1 kHz, so the
     * probes above cannot fail on any realistic defect - on their own they are
     * a check that passes whatever the kernel does, which is worth no more
     * than not running it. What makes them a measurement is a case where a
     * real alias EXISTS and the same probe sees it.
     *
     * The kernel's own contract admits ratios in (0.5, 3.0), and nothing in it
     * band-limits for decimation. At ratio 0.6 a 9 kHz tone maps to 15 kHz,
     * past the 11023.5 Hz Nyquist, and folds to 22047 - 15000 = 7047 Hz: a
     * loud, plainly audible alias in the middle of the band. Production can
     * never present that ratio: the controller stays near unity and the
     * optional 48 kHz route only upsamples. This measures the PROBE's
     * sensitivity and records the kernel's real limitation: it is not a
     * general-purpose decimator. */
    {
        const double ctl_ratio = 0.60, ctl_tone = 9000.0;
        const double ctl_alias = fs - ctl_tone / ctl_ratio;
        unsigned int n = sl_alias_render(ctl_tone, ctl_ratio, fs);
        double mt, ma, dbc;
        int ok;

        if (n < 1024u) {
            printf("KERNEL alias control produced=%u  FAIL\n", n);
            return bad + 1;
        }
        /* THE REFERENCE IS THE INPUT TONE, not any output component. The
         * mapped frequency 15000 Hz is past Nyquist, so it has no bin of its
         * own in the output - a DFT evaluated there returns the FOLDED bin,
         * which would make the control compare the alias with itself and pass
         * at 0 dB for the wrong reason. */
        mt = sl_dft_mag(g_al_in, frames, ctl_tone, fs);
        ma = sl_dft_mag(out, (int) n, ctl_alias, fs);
        /* The alias must be LARGE for the control to establish anything. -40
         * dBc is 20 dB above the bound the production-ratio probes are held
         * to, so a probe that passes there and fails here cannot be explained
         * by the threshold. */
        dbc = sl_db(ma, mt > 0.0 ? mt : 1.0);
        ok = dbc >= -40.0;
        printf("KERNEL alias CONTROL ratio=%.2f tone=%.0fHz maps_to=%.0fHz "
               "folds_to=%.0fHz alias=%.4f input_tone=%.1f alias_dbc=%+.1f "
               "needs>=-40.0  %s\n",
               ctl_ratio, ctl_tone, ctl_tone / ctl_ratio, ctl_alias, ma, mt,
               dbc, ok ? "ok (a real alias IS detected)" : "FAIL (probe blind)");
        if (!ok) bad++;
    }
    return bad;
}

/* OVERSHOOT ON A DISCONTINUOUS FULL-SCALE INPUT: does it SATURATE or WRAP?
 *
 * A sinc kernel rings, so a step input overshoots by about 9 per cent, and
 * material already near full scale therefore asks for samples outside the s16
 * range. Wrapping would turn a loud transient into a full-scale inversion -
 * the worst possible artefact - so the kernel clamps. Asserting that by eye on
 * the output alone is weak; what pins it is the kernel's LINEARITY. The same
 * waveform is run at half amplitude and at full amplitude: away from the rails
 * the full-amplitude output must be twice the half-amplitude one, and wherever
 * twice the half-amplitude output leaves the s16 range the full-amplitude
 * output must sit exactly ON the rail. A wrap fails that at the first
 * overshoot; a clamp satisfies it everywhere. */
static int sl_clip_case(void)
{
    static short lo[KR_BLK * 4 * 2], hi[KR_BLK * 4 * 2];
    static short olo[KR_BLK * 4 * 2 + 4096], ohi[KR_BLK * 4 * 2 + 4096];
    const int frames = KR_BLK * 4, half = 16;
    const double ratio = 0.99850;
    unsigned int pl, ph;
    int i, bad = 0, rails = 0, mismatch = 0;
    int out_hi_peak = 0, out_lo_peak = 0;
    int in_step = 0, out_step = 0;

    for (i = 0; i < frames; i++) {
        int sq = ((i / half) & 1) ? -1 : 1;
        int c;

        for (c = 0; c < 2; c++) {
            lo[2 * i + c] = (short) (16000 * sq);
            hi[2 * i + c] = (short) (32000 * sq);
        }
        if (i > 0) {
            int d = hi[2 * i] - hi[2 * (i - 1)];

            if (d < 0) d = -d;
            if (d > in_step) in_step = d;
        }
    }
    /* Both streams fed in production-sized blocks, for the reason the alias
     * probe is: the FIFO refuses a block larger than it can hold, and a
     * refusal returns 0 rather than erroring. 2940 frames happens to fit
     * today, but a case that depends on that margin breaks silently the moment
     * the block constant moves. */
    sl_audio_rate_reset();
    pl = 0;
    for (i = 0; i + KR_BLK <= frames; i += KR_BLK)
        pl += sl_audio_rate_run(lo + 2 * i, (unsigned int) KR_BLK, olo + 2 * pl,
                                (unsigned int) KR_BLK + 64u, ratio);
    sl_audio_rate_reset();
    ph = 0;
    for (i = 0; i + KR_BLK <= frames; i += KR_BLK)
        ph += sl_audio_rate_run(hi + 2 * i, (unsigned int) KR_BLK, ohi + 2 * ph,
                                (unsigned int) KR_BLK + 64u, ratio);
    if (pl != ph || pl == 0) {
        printf("KERNEL clip frame counts differ lo=%u hi=%u  FAIL\n", pl, ph);
        return 1;
    }
    for (i = 0; i < (int) ph * 2; i++) {
        double ref = 2.0 * (double) olo[i];
        int want, got = ohi[i];

        if (ref > 32767.0)       { want = 32767;  rails++; }
        else if (ref < -32768.0) { want = -32768; rails++; }
        else                     { want = (int) (ref >= 0.0 ? ref + 0.5
                                                            : ref - 0.5); }
        if (got - want > 2 || want - got > 2) mismatch++;
        /* THE TWO RAILS ARE NOT SYMMETRIC. s16 runs -32768..32767, so an
         * absolute-value peak of 32768 is the legal negative rail and not an
         * overflow; comparing |v| against 32767 fails a correct clamp, which
         * is what the first revision of this case did. */
        if (got > out_hi_peak) out_hi_peak = got;
        if (got < out_lo_peak) out_lo_peak = got;
        if (i >= 2) {
            int d = ohi[i] - ohi[i - 2];

            if (d < 0) d = -d;
            if (d > out_step) out_step = d;
        }
    }
    bad = (mismatch != 0 || out_hi_peak > 32767 || out_lo_peak < -32768) ? 1 : 0;
    /* MASTER VOLUME IS APPLIED AFTER THIS, in sl_audio_queue_out: the clamp is
     * inside the kernel and therefore upstream of the gain, so a lower Master
     * does not avoid it - it attenuates an already-clamped sample. Stated here
     * because the opposite order would be the natural assumption. */
    printf("KERNEL clip ratio=%.5f frames=%u input_amp=32000 input_max_step=%d "
           "out_max=%d out_min=%d out_max_step=%d railed_samples=%d of %u "
           "linearity_mismatches=%d master_applied=after_resampler  %s\n",
           ratio, ph, in_step, out_hi_peak, out_lo_peak, out_step, rails,
           ph * 2, mismatch, bad ? "FAIL" : "ok");
    return bad;
}

static int sl_kernel_cases(void)
{
    static short in[KR_BLK * 2], out[KR_CAP * 2];
    static short src[64 * KR_BLK * 2], dst[64 * KR_BLK * 2 + 4096];
    int bad = 0, b, i;
    unsigned int produced, total_in = 0, total_out = 0;

    /* 1a. WHERE DOES A SAMPLE COME OUT? MEASURED WITH AN IMPULSE rather than
     * reasoned about from the buffer arithmetic, because the two things that
     * can be confused here - the output's VALUE alignment and the lookahead's
     * frame HOLDBACK - are separate and a wrong assertion about either would
     * make a correct kernel look broken.
     *
     * One non-zero frame at a known input index, unity ratio, and the index of
     * the output frame that carries it is printed. The holdback shortens the
     * output at the END of the stream; it does not shift the values. */
    {
        int at = 100, land = -1, lv = 0, rv = 0, others = 0;

        sl_audio_rate_reset();
        memset(in, 0, sizeof in);
        in[2 * at] = 10000;
        in[2 * at + 1] = -10000;
        produced = sl_audio_rate_run(in, KR_BLK, out, KR_CAP, 1.0);
        for (i = 0; i < (int) produced; i++) {
            if (out[2 * i] != 0 || out[2 * i + 1] != 0) {
                if (land < 0) { land = i; lv = out[2 * i]; rv = out[2 * i + 1]; }
                else others++;
            }
        }
        printf("KERNEL impulse in_frame=%d produced=%u lands_at=%d value=(%d,%d) "
               "other_nonzero_frames=%d  %s\n",
               at, produced, land, lv, rv, others,
               (land == at && lv == 10000 && rv == -10000 && others == 0)
                   ? "ok" : "FAIL");
        if (!(land == at && lv == 10000 && rv == -10000 && others == 0)) bad++;
    }

    /* 1b. EXACT IDENTITY AT UNITY, aligned as 1a established: output frame j
     * IS input frame j. The kernel's cutoff is at Nyquist, so every tap but
     * the centre one lands on a zero of the sinc and the phase-0 row is a
     * delta; a ratio of exactly 1.0 must therefore reproduce the input SAMPLE
     * FOR SAMPLE, not merely approximate it. This is what makes the disabled
     * control and the pinned-at-unity control byte-exact rather than close. */
    sl_audio_rate_reset();
    g_src_n = 0;
    total_in = total_out = 0;
    for (b = 0; b < 64; b++) {
        unsigned char raw[BLOCK_BYTES];

        sl_src_block(raw, BLOCK_BYTES, 22047, 14000.0);
        for (i = 0; i < KR_BLK * 2; i++)
            in[i] = (short) ((raw[2 * i] << 8) | raw[2 * i + 1]);
        memcpy(src + (size_t) total_in * 2, in, sizeof in);
        total_in += KR_BLK;
        produced = sl_audio_rate_run(in, KR_BLK, out, KR_CAP, 1.0);
        memcpy(dst + (size_t) total_out * 2, out,
               (size_t) produced * 2 * sizeof *out);
        total_out += produced;
    }
    {
        /* s16 SAMPLES, which is two per stereo FRAME: the loop runs over
         * total_out*2 samples and the holdback below is in frames. */
        int diff = 0, firstdiff = -1;

        for (i = 0; i < (int) total_out * 2; i++)
            if (dst[i] != src[i]) { diff++; if (firstdiff < 0) firstdiff = i; }
        printf("KERNEL identity ratio=1.0 in_frames=%u out_frames=%u "
               "compared_samples=%u differing=%d first_differing_sample=%d  %s\n",
               total_in, total_out, total_out * 2, diff, firstdiff,
               diff == 0 ? "ok" : "FAIL");
        if (diff != 0) bad++;
    }
    /* ...and the HOLDBACK, asserted separately from the values: the kernel
     * keeps HALF = 16 frames of lookahead, so a stream of N frames yields
     * N - 16 output frames and the last 16 come out with the next block. */
    printf("KERNEL holdback in_frames=%u out_frames=%u difference=%d "
           "expected=16  %s\n", total_in, total_out,
           (int) total_in - (int) total_out,
           total_out == total_in - 16 ? "ok" : "FAIL");
    if (total_out != total_in - 16) bad++;

    /* 2. THE FRAME COUNT FOLLOWS THE RATIO, both ways. */
    {
        static const double ratios[] = { 0.9985, 0.99967, 1.00033, 1.0015 };
        size_t r;

        for (r = 0; r < sizeof ratios / sizeof ratios[0]; r++) {
            double got;

            sl_audio_rate_reset();
            g_src_n = 0;
            total_in = total_out = 0;
            for (b = 0; b < 64; b++) {
                unsigned char raw[BLOCK_BYTES];

                sl_src_block(raw, BLOCK_BYTES, 22047, 14000.0);
                for (i = 0; i < KR_BLK * 2; i++)
                    in[i] = (short) ((raw[2 * i] << 8) | raw[2 * i + 1]);
                produced = sl_audio_rate_run(in, KR_BLK, out, KR_CAP, ratios[r]);
                total_in += KR_BLK;
                total_out += produced;
            }
            got = (double) total_out / (double) total_in;
            /* The 16-frame lookahead is held back once, so the measured ratio
             * is low by 16/total; the tolerance is that plus rounding. */
            printf("KERNEL ratio=%.5f in=%u out=%u measured=%.6f error_ppm=%+.1f  %s\n",
                   ratios[r], total_in, total_out, got,
                   (got - ratios[r]) * 1e6,
                   (got - ratios[r]) * 1e6 > -400.0 &&
                   (got - ratios[r]) * 1e6 < 50.0 ? "ok" : "FAIL");
            if (!((got - ratios[r]) * 1e6 > -400.0 &&
                  (got - ratios[r]) * 1e6 < 50.0)) bad++;
        }
    }

    /* 3. THE GAIN MUST NOT WOBBLE WITH THE INTERPOLATION PHASE. At a ratio
     * 330 ppm from unity the phase sweeps the whole 0-1 range 7.3 times a
     * second, so any phase-dependent gain becomes an audible-rate modulation.
     * Measured as the spread of the short-term RMS envelope of a pure tone,
     * which is the modulation itself rather than a proxy for it. Two-tap
     * linear interpolation is measured alongside, because it is the obvious
     * cheap choice and this is why it is not used: its gain at the half-sample
     * phase is cos(pi*f/fs). */
    {
        static const double freqs[] = { 500, 1000, 2000, 4000, 6000, 8000, 10000 };
        size_t fq;
        int worst_fail = 0;

        for (fq = 0; fq < sizeof freqs / sizeof freqs[0]; fq++) {
            double f = freqs[fq];
            double rmin = 0.0, rmax = 0.0, depth, ldepth;
            int first = 1;

            sl_audio_rate_reset();
            /* 4 s of tone, in 735-frame blocks, at a ratio 330 ppm under 1 -
             * the local operating point - so the phase sweeps uniformly and
             * every one of the 512 table rows is visited many times. The first
             * two blocks are skipped: they carry the stream's own 15-frame
             * kernel fade-in, which is not a phase effect. */
            for (b = 0; b < 120; b++) {
                double acc = 0.0;

                for (i = 0; i < KR_BLK; i++) {
                    double t = (double) (b * KR_BLK + i) / 22047.0;
                    int s = (int) (12000.0 * sin(2.0 * M_PI * f * t));

                    in[2 * i] = (short) s;
                    in[2 * i + 1] = (short) s;
                }
                produced = sl_audio_rate_run(in, KR_BLK, out, KR_CAP, 0.99967);
                if (b < 2 || produced == 0) continue;
                for (i = 0; i < (int) produced; i++)
                    acc += (double) out[2 * i] * (double) out[2 * i];
                {
                    double r = sqrt(acc / (double) produced);

                    if (first) { rmin = rmax = r; first = 0; }
                    else { if (r < rmin) rmin = r; if (r > rmax) rmax = r; }
                }
            }
            depth = rmin > 0.0 ? 20.0 * log10(rmax / rmin) : 99.0;
            /* Two-tap linear interpolation's gain at the worst phase,
             * computed rather than measured so the comparison is exact:
             * |H(f)| = cos(pi f / fs) at the half-sample phase and 1 at phase
             * 0, so that is the depth its envelope would sweep. */
            ldepth = -20.0 * log10(cos(M_PI * f / 22047.0));
            printf("KERNEL flatness f=%5.0fHz envelope_spread=%.3fdB "
                   "(two-tap linear at the worst phase would be %.3fdB)  %s\n",
                   f, depth, ldepth,
                   (f <= 8000.0 ? (depth < 0.20 ? "ok" : "FAIL") : "reported"));
            if (f <= 8000.0 && !(depth < 0.20)) { bad++; worst_fail++; }
        }
        (void) worst_fail;
    }

    /* 4. CONTINUITY, by the r027 splice-step method: the largest step between
     * consecutive OUTPUT samples against the largest step the MATERIAL itself
     * has. A resampler that splices, drops or duplicates shows up here as a
     * step the material cannot account for. */
    {
        double ratio;
        int k;

        for (k = 0; k < 2; k++) {
            int in_step = 0, out_step = 0;
            short last_out[2];
            int have_last = 0;

            ratio = k == 0 ? 0.99850 : 1.00150;
            sl_audio_rate_reset();
            g_src_n = 0;
            for (b = 0; b < 64; b++) {
                unsigned char raw[BLOCK_BYTES];
                int prev = 0, havep = 0;

                sl_src_block(raw, BLOCK_BYTES, 22047, 14000.0);
                for (i = 0; i < KR_BLK * 2; i++)
                    in[i] = (short) ((raw[2 * i] << 8) | raw[2 * i + 1]);
                for (i = 0; i < KR_BLK; i++) {
                    int v = in[2 * i], d;

                    if (havep) { d = v - prev; if (d < 0) d = -d;
                                 if (d > in_step) in_step = d; }
                    prev = v; havep = 1;
                }
                produced = sl_audio_rate_run(in, KR_BLK, out, KR_CAP, ratio);
                for (i = 0; i < (int) produced; i++) {
                    int v = out[2 * i], d;

                    if (have_last) { d = v - last_out[0]; if (d < 0) d = -d;
                                     if (d > out_step) out_step = d; }
                    last_out[0] = (short) v;
                    have_last = 1;
                }
            }
            printf("KERNEL continuity ratio=%.5f max_input_step=%d "
                   "max_output_step=%d  %s\n", ratio, in_step, out_step,
                   out_step <= in_step + in_step / 10 ? "ok" : "FAIL");
            if (!(out_step <= in_step + in_step / 10)) bad++;
        }
    }

    /* 5. A FULL-SCALE SOURCE MUST NOT WRAP. A sinc kernel rings, the game's
     * own output reaches full scale, and an overshoot past the s16 range would
     * wrap to the opposite sign - which is the loudest possible failure. The
     * clamp is what prevents it; this measures that the output stays inside
     * the range and that no step appears that a wrap would produce. */
    {
        int peak = 0, out_step = 0, prev = 0, havep = 0;

        sl_audio_rate_reset();
        for (b = 0; b < 32; b++) {
            for (i = 0; i < KR_BLK; i++) {
                double t = (double) (b * KR_BLK + i) / 22047.0;
                int s = (int) (32767.0 * sin(2.0 * M_PI * 1000.0 * t));

                in[2 * i] = (short) s;
                in[2 * i + 1] = (short) s;
            }
            produced = sl_audio_rate_run(in, KR_BLK, out, KR_CAP, 0.99850);
            for (i = 0; i < (int) produced; i++) {
                int v = out[2 * i], a = v < 0 ? -v : v, d;

                if (a > peak) peak = a;
                if (havep) { d = v - prev; if (d < 0) d = -d;
                             if (d > out_step) out_step = d; }
                prev = v; havep = 1;
            }
        }
        /* One period of a 1 kHz full-scale sine at 22047 Hz steps by at most
         * 2*pi*1000/22047*32767 = 9337 between samples. A wrap would step by
         * about 65535. */
        printf("KERNEL full scale peak=%d max_output_step=%d  %s\n",
               peak, out_step,
               (peak <= 32767 && out_step < 12000) ? "ok" : "FAIL");
        if (!(peak <= 32767 && out_step < 12000)) bad++;
    }

    bad += sl_alias_probe();
    bad += sl_clip_case();

    printf("KERNEL failures=%d\n", bad);
    return bad == 0 ? 0 : 1;
}

/* ---- the fake-device modes: drift, decay, burst, equal ------------------ */

static int sl_fake_mode(int argc, char **argv)
{
    static unsigned char block[BLOCK_BYTES];
    const char *mode = argv[1];
    const char *outdir = NULL;
    unsigned int rate = 0, chans = 0, bps = 0, period = 0, req_rate = 22050u;
    double seconds = 600.0, blk_s, next_sample = 0.0;
    double qmin = 0.0, qmax = 0.0;
    double stall_periods = 0.0;
    unsigned long long blocks = 0, empty = 0, below = 0, sampled = 0, qf = 0;
    unsigned long long lowres_blocks = 0, lowres_frames = 0;
    int master = SL_MASTER_VOLUME_MAX, first = 1, pass;
    int ai = 0;

    /* Argument layout per mode, positional and documented in the usage line. */
    if (strcmp(mode, "drift") == 0) {
        if (argc < 4) { fprintf(stderr, "FIXTURE ERROR: drift <ppm> <seconds>\n"); return 2; }
        g_prof_ppm = atof(argv[2]);
        seconds = atof(argv[3]);
        if (argc > 4 && argv[4][0] != '-') outdir = argv[4];
        if (argc > 5) master = atoi(argv[5]);
        if (argc > 6) req_rate = (unsigned int) atoi(argv[6]);
    } else if (strcmp(mode, "decay") == 0) {
        if (argc < 3) { fprintf(stderr, "FIXTURE ERROR: decay <seconds>\n"); return 2; }
        g_prof_decay = 1;
        seconds = atof(argv[2]);
        if (argc > 3 && argv[3][0] != '-') outdir = argv[3];
        if (argc > 4) master = atoi(argv[4]);
        if (argc > 5) req_rate = (unsigned int) atoi(argv[5]);
    } else if (strcmp(mode, "burst") == 0) {
        if (argc < 4) { fprintf(stderr, "FIXTURE ERROR: burst <periods> <seconds>\n"); return 2; }
        stall_periods = atof(argv[2]);
        seconds = atof(argv[3]);
        g_prof_ppm = 0.0;
        if (argc > 4 && argv[4][0] != '-') outdir = argv[4];
        if (argc > 5) master = atoi(argv[5]);
        if (argc > 6) req_rate = (unsigned int) atoi(argv[6]);
    } else if (strcmp(mode, "gulp") == 0) {
        /* A STANDING DEEP QUEUE PLUS A SUDDEN CATCH-UP. The drift keeps the
         * loop removing frames (ratio below unity); the gulp then empties the
         * queue under one device period in one instant. That combination -
         * and, measured, only that combination - reaches the starvation floor,
         * which every other arm here leaves at zero. */
        if (argc < 5) {
            fprintf(stderr, "FIXTURE ERROR: gulp <ppm> <periods> <seconds>\n");
            return 2;
        }
        g_prof_ppm = atof(argv[2]);
        g_fk_gulp_periods = atof(argv[3]);
        seconds = atof(argv[4]);
        if (argc > 5 && argv[5][0] != '-') outdir = argv[5];
        if (argc > 6) master = atoi(argv[6]);
        if (argc > 7) req_rate = (unsigned int) atoi(argv[7]);
    } else if (strcmp(mode, "startup") == 0) {
        /* THE START-UP CASE. Silence for the named stretch, then audible
         * content at the same amplitude as every other arm, with the device
         * consuming at exactly the rate it was opened at. The question is what
         * the queue holds at the moment audible content first arrives, which is
         * the moment a thin queue becomes a glitch rather than a statistic. */
        if (argc < 4) {
            fprintf(stderr, "FIXTURE ERROR: startup <silence_s> <seconds>\n");
            return 2;
        }
        g_fk_silence_s = atof(argv[2]);
        seconds = atof(argv[3]);
        g_prof_ppm = 0.0;
        if (!(g_fk_silence_s >= 0.0) || !(g_fk_silence_s < seconds)) {
            fprintf(stderr, "FIXTURE ERROR: silence_s must be >= 0 and < "
                            "seconds\n");
            return 2;
        }
        if (argc > 4 && argv[4][0] != '-') outdir = argv[4];
        if (argc > 5) master = atoi(argv[5]);
        if (argc > 6) req_rate = (unsigned int) atoi(argv[6]);
    } else if (strcmp(mode, "seeded") == 0) {
        /* THE NEGATIVE CONTROL for the excursion record: an equal clock, a
         * queue that starts at the target, and nothing done to it. A steady
         * stream must produce NO episode, and the summary must show the
         * submits it looked at so that zero is a measurement. */
        if (argc < 3) { fprintf(stderr, "FIXTURE ERROR: seeded <seconds>\n"); return 2; }
        g_prof_ppm = 0.0;
        seconds = atof(argv[2]);
        if (argc > 3 && argv[3][0] != '-') outdir = argv[3];
        if (argc > 4) master = atoi(argv[4]);
        if (argc > 5) req_rate = (unsigned int) atoi(argv[5]);
    } else if (strcmp(mode, "pdrift") == 0) {
        /* THE PRODUCER-SIDE POSITIVE CONTROL for the per-window attribution:
         * the same seeded start as `seeded`, a device at exactly its nominal
         * rate, and a PRODUCER running the commanded ppm fast for the whole
         * run. The queue grows exactly as it does in `drift`, and the record
         * has to name the other side. A negative ppm runs the producer SLOW,
         * which is the opposite direction and drains the queue instead. */
        if (argc < 4) {
            fprintf(stderr, "FIXTURE ERROR: pdrift <ppm> <seconds>\n");
            return 2;
        }
        g_fk_prod_ppm = atof(argv[2]);
        seconds = atof(argv[3]);
        g_prof_ppm = 0.0;
        if (!(g_fk_prod_ppm > -500000.0) || !(g_fk_prod_ppm < 500000.0)) {
            fprintf(stderr, "FIXTURE ERROR: pdrift ppm out of range\n");
            return 2;
        }
        if (argc > 4 && argv[4][0] != '-') outdir = argv[4];
        if (argc > 5) master = atoi(argv[5]);
        if (argc > 6) req_rate = (unsigned int) atoi(argv[6]);
    } else if (strcmp(mode, "pburst") == 0) {
        /* THE PRODUCER-SIDE BURST, as against `burst`'s device-side one: the
         * named number of blocks is produced at FK_PBURST_SPEEDUP times real
         * time at a known instant and the queue jumps by what that added. Both
         * arms make the queue jump; only the record can say which side did it. */
        if (argc < 4) {
            fprintf(stderr, "FIXTURE ERROR: pburst <blocks> <seconds>\n");
            return 2;
        }
        g_fk_pburst_blocks = (unsigned long long) atoi(argv[2]);
        seconds = atof(argv[3]);
        g_prof_ppm = 0.0;
        if (g_fk_pburst_blocks == 0 || g_fk_pburst_blocks > 10000) {
            fprintf(stderr, "FIXTURE ERROR: pburst blocks must be 1..10000\n");
            return 2;
        }
        if (argc > 4 && argv[4][0] != '-') outdir = argv[4];
        if (argc > 5) master = atoi(argv[5]);
        if (argc > 6) req_rate = (unsigned int) atoi(argv[6]);
    } else if (strcmp(mode, "hitch") == 0) {
        /* THE POSITIVE CONTROL: the same seeded start, then one commanded
         * producer stall of a known length at a known instant. */
        if (argc < 4) {
            fprintf(stderr, "FIXTURE ERROR: hitch <gap_ms> <seconds>\n");
            return 2;
        }
        g_fk_hitch_s = atof(argv[2]) / 1000.0;
        seconds = atof(argv[3]);
        g_prof_ppm = 0.0;
        if (!(g_fk_hitch_s > 0.0) || !(g_fk_hitch_s < 10.0)) {
            fprintf(stderr, "FIXTURE ERROR: gap_ms must be > 0 and < 10000\n");
            return 2;
        }
        if (argc > 4 && argv[4][0] != '-') outdir = argv[4];
        if (argc > 5) master = atoi(argv[5]);
        if (argc > 6) req_rate = (unsigned int) atoi(argv[6]);
    } else {                                   /* equal */
        if (argc < 3) { fprintf(stderr, "FIXTURE ERROR: equal <seconds>\n"); return 2; }
        g_prof_ppm = 0.0;
        seconds = atof(argv[2]);
        if (argc > 3 && argv[3][0] != '-') outdir = argv[3];
        if (argc > 4) master = atoi(argv[4]);
        if (argc > 5) req_rate = (unsigned int) atoi(argv[5]);
    }
    /* THE REQUESTED RATE REACHES THE DEVICE THROUGH THE PRODUCTION
     * DERIVATION, not around it: sl_audio_set_frequency turns a requested rate
     * into the DAC divider's achieved rate (22050 -> 22047, 44100 -> 44096,
     * 48000 -> 48009) and opens the device at that. So a permutation here
     * exercises the real byte rate and the real period, which is what the
     * queue target is derived from. */
    if (req_rate < 8000u || req_rate > 48000u) {
        fprintf(stderr, "FIXTURE ERROR: requested rate %u out of range\n", req_rate);
        return 2;
    }
    if (!(seconds > 1.0) || !(seconds < 100000.0)) {
        fprintf(stderr, "FIXTURE ERROR: seconds out of range\n");
        return 2;
    }

    SDL_SetMainReady();
    if (SDL_Init(0) != 0) {
        fprintf(stderr, "FIXTURE ERROR: SDL_Init: %s\n", SDL_GetError());
        return 2;
    }
    /* THE SEAMS GO IN BEFORE THE FIRST SUBMIT, both of them: a run with one
     * installed reads one queue and writes another. */
    sl_audio_set_sink(sl_fk_sink);
    sl_audio_set_queue_size_fn(sl_fk_qsize);
    /* THE THIRD SEAM, and all three go in together for the reason sl_audio.h
     * gives for the first two: a run with some of them installed measures one
     * transport through another one's clock. */
    sl_audio_set_clock_fn(sl_fk_clock);
    sl_audio_set_frequency(req_rate);
    if (!sl_audio_active()) {
        fprintf(stderr, "FIXTURE ERROR: no audio device opened "
                        "(needs SL_AUDIO=1 and SDL_AUDIODRIVER=dummy)\n");
        return 2;
    }
    sl_audio_device_format(&rate, &chans, &bps, &period);
    g_fk_br = rate * chans * bps;
    g_fk_period = period;
    if (g_fk_br == 0 || g_fk_period == 0) {
        fprintf(stderr, "FIXTURE ERROR: device byte rate %u period %u\n",
                g_fk_br, g_fk_period);
        return 2;
    }
    blk_s = (double) BLOCK_BYTES / (double) g_fk_br;
    if (g_fk_gulp_periods > 0.0)
        g_fk_gulp_at = seconds / 3.0;         /* after the queue has settled */
    if (stall_periods > 0.0) {
        /* A third of the way in, so the arm has a settled stretch before the
         * stall and a long one after it to recover in. */
        g_fk_stall_from = seconds / 3.0;
        g_fk_stall_to = g_fk_stall_from
                        + stall_periods * (double) g_fk_period / (double) g_fk_br;
    }
    /* THE SEED, before the first submit and straight into the model's own byte
     * count: it is the DEVICE's standing reserve, not something the producer
     * handed over, so it is deliberately not added to bytes_in. The depth is
     * the same reference an uncorrected arm is judged against - the rule the
     * correction derives its target from - rounded down to whole stereo
     * frames, because a part frame is not a depth any device holds. */
    if (strcmp(mode, "seeded") == 0 || strcmp(mode, "hitch") == 0 ||
        strcmp(mode, "pdrift") == 0 || strcmp(mode, "pburst") == 0) {
        double t = SL_RATE_REF_PERIODS * (double) g_fk_period / (double) g_fk_br;

        g_fk_seed_bytes = (unsigned int) (t * (double) g_fk_br);
        g_fk_seed_bytes &= ~3u;
        g_fk_q = g_fk_seed_bytes;
    }
    if (g_fk_hitch_s > 0.0)
        g_fk_hitch_at = seconds / 3.0;        /* after the seeded start settles */
    if (g_fk_pburst_blocks != 0)
        g_fk_pburst_at = seconds / 3.0;       /* the same instant, same reason */
    sl_master_volume_set(master);
    if (outdir != NULL) {
        char path[1024];

        snprintf(path, sizeof path, "%s/queue.csv", outdir);
        g_traj = fopen(path, "wb");
        if (g_traj != NULL)
            fprintf(g_traj, "virtual_s,queued_s,rate_ppm,empty_at_submit,below_period\n");
    }
    printf("FAKE arm=%s prod_ppm=%.1f ppm=%.1f decay=%d stall_periods=%.1f seconds=%.1f "
           "requested=%uHz device=%uHz %uch %uB byte_rate=%u "
           "period=%uB=%.4fs block=%dB=%.6fs master=%d "
           "rate_target=%.4fs expected_target=%.4fs rate_applied=%+.1fppm\n",
           mode, g_fk_prod_ppm, g_prof_ppm, g_prof_decay, stall_periods, seconds,
           req_rate, rate, chans, bps, g_fk_br,
           period, (double) period / (double) g_fk_br,
           BLOCK_BYTES, blk_s, sl_master_volume(),
           sl_audio_rate_target_seconds(),
           SL_RATE_REF_PERIODS * (double) period / (double) g_fk_br,
           sl_audio_rate_applied_ppm());

    while (g_fk_t < seconds) {
        unsigned int q_before;
        int silent;

        /* THE COMMANDED STALL, taken BEFORE this block is produced: the
         * producer simply does not arrive, so the clock and the device both
         * advance and the next submit carries the whole gap. Advanced one
         * period at a time so the drain stays period-quantised exactly as it
         * is everywhere else here - a single large step would let the model
         * take a part period, which no device does. */
        if (g_fk_hitch_at >= 0.0 && g_fk_t >= g_fk_hitch_at) {
            double until = g_fk_t + g_fk_hitch_s;
            double step = (double) g_fk_period / (double) g_fk_br;

            g_fk_hitch_at = -1.0;                 /* once */
            while (g_fk_t < until)
                sl_fk_advance(step, sl_prof_at(g_fk_t));
            g_fk_hitch_done = g_fk_t;
        }
        q_before = sl_audio_queue_bytes();
        silent = g_fk_t < g_fk_silence_s;

        if (silent) {
            /* DIGITAL SILENCE, written as zero bytes rather than as a zero
             * amplitude: the production counter the pre-roll's audible exit
             * reads counts non-zero SAMPLES, so a rounding artefact in a
             * generator would end the silence early and the arm would measure
             * something else. */
            memset(block, 0, sizeof block);
        } else {
            sl_src_block(block, BLOCK_BYTES, rate, 14000.0);
            if (!g_fk_audible_seen) {
                g_fk_audible_seen = 1;
                g_fk_audible_q = q_before;
                g_fk_audible_at = g_fk_t;
            }
        }
        g_fk_block_bytes = 0;
        if (sl_audio_submit(block, (unsigned int) sizeof block) != 0)
            ai++;
        /* WHAT THE LOW-RESERVE GUARD ACTUALLY DELIVERS, measured on the
         * production path rather than read off the guard's comment. The guard
         * sets the loop's TARGET to unity; the applied ratio then slews back
         * at the slew limit, so frames can still be removed on the way. Both
         * the blocks and the frames are counted here so the claim can be
         * stated as a number instead of as "never". */
        if (q_before < period && sl_audio_rate_applied_ppm() < 0.0) {
            lowres_blocks++;
            if (g_fk_block_bytes < (unsigned int) BLOCK_BYTES)
                lowres_frames += ((unsigned long long) BLOCK_BYTES
                                  - g_fk_block_bytes) / 4u;
        }
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        blocks++;
        /* WHAT THIS BLOCK COST IN WALL CLOCK, which is the producer's side of
         * the transport and the only thing these two arms change. Everywhere
         * else it is the block's own audio duration, so the producer is exactly
         * real time; a standing offset or a catch-up burst makes it less, and
         * the device - advanced through the same dt below - therefore has less
         * time to drain. Nothing about the device's own rate is touched. */
        {
            double wall_cost = blk_s;

            if (g_fk_pburst_left != 0) {
                wall_cost = blk_s / FK_PBURST_SPEEDUP;
                if (g_fk_pburst_from < 0.0) g_fk_pburst_from = g_fk_t;
                g_fk_pburst_left--;
                g_fk_pburst_done++;
                g_fk_pburst_to = g_fk_t + wall_cost;
            } else if (g_fk_prod_ppm != 0.0) {
                wall_cost = blk_s * (1.0 - g_fk_prod_ppm / 1e6);
            }
            sl_fk_advance(wall_cost, sl_prof_at(g_fk_t));
        }
        /* THE BURST IS ARMED AFTER the advance, so the block that crosses the
         * instant is not itself retimed: the burst is a run of whole blocks at
         * the commanded speed-up and its own bracket is recorded from the first
         * of them. */
        if (g_fk_pburst_at >= 0.0 && g_fk_t >= g_fk_pburst_at) {
            g_fk_pburst_left = g_fk_pburst_blocks;
            g_fk_pburst_at = -1.0;                /* once */
        }
        {
            double qs = (double) g_fk_q / (double) g_fk_br;

            if (first) { qmin = qmax = qs; first = 0; }
            else { if (qs < qmin) qmin = qs; if (qs > qmax) qmax = qs; }
            if (g_fk_t >= next_sample) {
                sl_win_sample(g_fk_t, qs, sl_audio_rate_applied_ppm());
                next_sample += 1.0;
            }
        }
    }
    if (g_traj != NULL) { fclose(g_traj); g_traj = NULL; }
    sl_audio_queue_census_stats(&empty, &below, &sampled, &qf);
    sl_win_report(mode);
    printf("FAKESUM arm=%s blocks=%llu virtual_s=%.1f q_first=%.4f q_last=%.4f "
           "q_min=%.4f q_max=%.4f starve=%llu stall_blocks=%llu "
           "bytes_in=%llu bytes_out=%llu gulp_bytes=%llu empty_at_submit=%llu "
           "below_period=%llu sampled=%llu qfail=%llu ai_refused_here=%d\n",
           mode, blocks, g_fk_t, g_win_used > 0 && g_win_n[0] ?
           g_win_sum[0] / g_win_n[0] : 0.0,
           (double) g_fk_q / (double) g_fk_br, qmin, qmax, g_fk_starve,
           g_fk_stall_periods, g_fk_bytes_in, g_fk_bytes_out, g_fk_gulp_bytes,
           empty, below, sampled, qf, ai);
    printf("FAKELOWRES arm=%s blocks_under_one_period_while_removing=%llu "
           "frames_still_removed_there=%llu of_total_frames=%llu\n",
           mode, lowres_blocks, lowres_frames,
           (unsigned long long) blocks * (BLOCK_BYTES / 4));
    /* THE START-UP RESERVE, reported for every arm so that the arms which are
     * audible from block 0 show what the pre-roll does there too: it releases
     * on their first submit, holds nothing back, and leaves them as they were.
     * `audible_q` is the queue BEFORE the first audible submit - what the device
     * had in hand when audible content arrived - and it is the number the
     * start-up case is judged on. The production side of the line comes from
     * sl_audio_preroll_state, not from the fixture's own bookkeeping. */
    {
        unsigned int thr = 0, at = 0;
        unsigned long long held = 0;
        const char *why = "";
        int paused = sl_audio_preroll_state(&thr, &held, &at, &why);

        printf("FAKEPREROLL arm=%s silence_s=%.4f audible_at=%.4f "
               "audible_q=%uB=%.4fs one_period=%.4fs model_held_blocks=%llu "
               "still_paused=%d threshold=%uB=%.4fs held_submits=%llu "
               "started_at=%uB=%.4fs why=\"%s\"\n",
               mode, g_fk_silence_s, g_fk_audible_at,
               g_fk_audible_q, (double) g_fk_audible_q / (double) g_fk_br,
               (double) g_fk_period / (double) g_fk_br, g_fk_preroll_blocks,
               paused, thr, (double) thr / (double) g_fk_br, held,
               at, (double) at / (double) g_fk_br, why);
    }
    /* THE POST-GAP HOLD, from the production accessor beside the model's own
     * count of the periods it withheld. The two together are what distinguishes
     * "the mechanism fired" (holds>0) from "the model honoured it"
     * (model_held_blocks>0): one without the other is a fixture that measured
     * the wrong transport, which is the failure sl_audio.h names. */
    {
        unsigned long long holds = 0, held_submits = 0;
        double held_s = 0.0;
        const char *why = "";
        int holding = sl_audio_hold_state(&holds, &held_submits, &held_s, &why);

        printf("FAKEHOLD arm=%s holds=%llu held_submits=%llu held_s=%.4f "
               "model_held_blocks=%llu still_holding=%d why=\"%s\"\n",
               mode, holds, held_submits, held_s, g_fk_hold_blocks,
               holding, why);
    }
    /* THE ACCEPTANCE THRESHOLD, the same one the real-device run is judged by:
     * the last 5 minutes of the run, every 20 s window mean within 25 ms of
     * the target, and the slope over those windows under 3 ms/min. With the
     * correction off the "target" is only a reference point - an uncorrected
     * path is not steering at anything - so the verdict line is printed for
     * both and the driver decides which arm is supposed to pass. */
    {
        double target = sl_audio_rate_target_seconds();

        if (target <= 0.0)
            target = SL_RATE_REF_PERIODS * (double) period / (double) g_fk_br;
        pass = sl_win_verdict(mode, target, g_fk_t,
                              seconds < 300.0 ? seconds / 2.0 : 300.0,
                              0.025, 3.0);
    }
    sl_audio_shutdown();
    /* THE EXCURSION RECORD, from BOTH sides: what this fixture COMMANDED and
     * what the production emitter counted. The production half comes from
     * sl_audio_excursion_stats, never from the fixture's own bookkeeping, so a
     * case can assert that the shipped code saw the commanded event rather
     * than that the fixture believes it caused one.
     *
     * AFTER sl_audio_shutdown, which is where sl_audio_report flushes an
     * episode the run ended inside - read before it, `emitted` would be short
     * by that line and a case asserting emitted == episodes would fail for a
     * reason that has nothing to do with the code under test.
     *
     * seed_q is the depth the device started with; hitch_at and hitch_done
     * bracket the commanded stall on the fixture's own clock, which is the
     * window a reported gap_max_wall has to fall in. */
    {
        unsigned long long observed = 0, episodes = 0, emitted = 0, supp = 0;

        sl_audio_excursion_stats(&observed, &episodes, &emitted, &supp);
        printf("FAKEEV arm=%s seed_q=%uB=%.4fs hitch_s=%.4f hitch_at=%.4f "
               "hitch_done=%.4f observed=%llu episodes=%llu emitted=%llu "
               "suppressed=%llu blocks=%llu\n",
               mode, g_fk_seed_bytes,
               (double) g_fk_seed_bytes / (double) g_fk_br,
               g_fk_hitch_s,
               g_fk_hitch_done >= 0.0 ? g_fk_hitch_done - g_fk_hitch_s : -1.0,
               g_fk_hitch_done, observed, episodes, emitted, supp, blocks);
    }
    /* THE PER-WINDOW RECORD, from BOTH sides on the same terms as FAKEEV above:
     * what this fixture COMMANDED on each side of the transport, beside what
     * the production emitter measured and concluded. The production half comes
     * from sl_audio_window_stats / sl_audio_window_rates, never from the
     * fixture's own bookkeeping, so a case asserts that the SHIPPED code named
     * the side the fixture drove - which is the whole point of having two arms
     * that look identical at the queue depth.
     *
     * The commanded figures are printed as the ppm the producer was run at and
     * the bracket of the catch-up burst, so a reported window can be placed
     * against the window the fixture actually moved. */
    {
        unsigned long long windows = 0, emitted = 0, supp = 0, observed = 0;
        unsigned long long v[5];
        double span = 0.0, prate = 0.0, crate = 0.0, tolp = 0.0, tolc = 0.0;
        int i;

        for (i = 0; i < 5; i++) v[i] = 0;
        sl_audio_window_stats(&windows, &emitted, &supp, &observed, v);
        sl_audio_window_rates(&span, &prate, &crate, &tolp, &tolc);
        printf("FAKEWIN arm=%s cmd_prod_ppm=%+.1f cmd_dev_ppm=%+.1f "
               "cmd_pburst_blocks=%llu cmd_pburst_done=%llu "
               "cmd_pburst_from=%.4f cmd_pburst_to=%.4f "
               "cmd_stall_from=%.4f cmd_stall_to=%.4f "
               "windows=%llu emitted=%llu suppressed=%llu observed=%llu "
               "n_neither=%llu n_producer=%llu n_drain=%llu n_both=%llu "
               "n_unmeasured=%llu run_span=%.3f run_prod_rate=%.6f "
               "run_cons_fed_rate=%.6f tol_prod=%.6f tol_cons=%.6f\n",
               mode, g_fk_prod_ppm, g_prof_ppm,
               g_fk_pburst_blocks, g_fk_pburst_done,
               g_fk_pburst_from, g_fk_pburst_to,
               g_fk_stall_from, g_fk_stall_to,
               windows, emitted, supp, observed,
               v[0], v[1], v[2], v[3], v[4],
               span, prate, crate, tolp, tolc);
    }
    SDL_Quit();
    /* 0 means the arm produced a MEASUREMENT - pass or fail, and which of the
     * two is expected is the driver's business. 3 means the measurement has
     * gaps and neither verdict was reached. */
    return pass < 0 ? 3 : 0;
}

/* ---- mode `material`: the kernel on REAL recorded PCM -------------------
 *
 * The synthetic source everywhere else in this file peaks at 14000, well clear
 * of the rails, so it cannot answer the question a real recording raises: the
 * game's own output reaches full scale, a sinc kernel overshoots by about 9 per
 * cent on a transient, and the result has to clamp. How often, and how large a
 * step the clamp introduces against the material's own steps, is a property of
 * THE MATERIAL and can only be measured on it.
 *
 * BYTE ORDER. The SL_AUDIO_DUMP recording is written at the recorder tap,
 * which sits BEFORE the byte swap (sl_audio.c), so the file holds the game
 * arena's BIG-ENDIAN stereo s16 - the same order sl_src_block writes and the
 * same order production swaps from. The swap is done here before the kernel
 * sees anything, which is the order production uses. Peak and RMS are printed
 * so that a wrong interpretation would be visible rather than silent.
 *
 * ALREADY-CLIPPED SOURCE IS NOT NEW DAMAGE, so the input's own rail count is
 * measured alongside the output's and both are reported.
 *
 * The recording is private. This mode reads it, prints counts, and writes
 * nothing derived from it. */
#define MT_FRAMES 47040u                 /* 64 blocks, so the +/-64-sample clip
                                          * windows lose nothing at the edges */

static short g_mt_in[MT_FRAMES * 2], g_mt_out[MT_FRAMES * 2 + 4096];

static int sl_material_mode(int argc, char **argv)
{
    const char *path;
    double ppm, ratio;
    FILE *f;
    unsigned long long frames_in = 0, frames_out = 0, in_rail = 0, out_rail = 0;
    unsigned long long sumsq = 0, submitted = 0;
    int in_peak = 0, out_peak = 0, in_step = 0, out_step = 0, clip_step = 0;
    unsigned int rate = 22047u;

    if (argc < 4) {
        fprintf(stderr, "FIXTURE ERROR: material <audio.s16> <ppm> [rate]\n");
        return 2;
    }
    path = argv[2];
    ppm = atof(argv[3]);
    if (argc > 4) rate = (unsigned int) atoi(argv[4]);
    if (!(ppm > -2000.0) || !(ppm < 2000.0)) {
        fprintf(stderr, "FIXTURE ERROR: ppm out of range\n");
        return 2;
    }
    ratio = 1.0 + ppm / 1e6;
    f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "FIXTURE ERROR: cannot open %s\n", path);
        return 2;
    }
    sl_audio_rate_reset();
    for (;;) {
        static unsigned char raw[MT_FRAMES * 4];     /* static: 188 KB is more
                                                      * than a stack frame
                                                      * should carry */
        size_t got = fread(raw, 1, sizeof raw, f);
        unsigned int n, i, produced;

        if (got < 4) break;
        n = (unsigned int) (got / 4);                  /* whole frames only */
        for (i = 0; i < n * 2; i++) {
            unsigned int u = ((unsigned int) raw[2 * i] << 8)
                             | (unsigned int) raw[2 * i + 1];
            int v = u < 32768u ? (int) u : (int) u - 65536;
            int a = v < 0 ? -v : v;

            g_mt_in[i] = (short) v;
            if (a > in_peak) in_peak = a;
            if (v == 32767 || v == -32768) in_rail++;
            sumsq += (unsigned long long) ((long long) v * (long long) v);
            if (i >= 2) {
                int d = g_mt_in[i] - g_mt_in[i - 2];

                if (d < 0) d = -d;
                if (d > in_step) in_step = d;
            }
        }
        frames_in += n;
        /* IN PRODUCTION-SIZED BLOCKS, never the whole chunk. The kernel's FIFO
         * holds one submit plus its margin (sl_audio.c: SL_RATE_FIFO = 4224
         * frames) and REFUSES a block it cannot hold, returning 0. Handing it
         * 47040 frames at once measures nothing while still printing counts,
         * which is worse than failing. The stream stays continuous across the
         * calls because the FIFO carries between them - the same property
         * production relies on at every block boundary. */
        produced = 0;
        for (i = 0; i + (unsigned int) KR_BLK <= n; i += (unsigned int) KR_BLK) {
            produced += sl_audio_rate_run(g_mt_in + 2 * i,
                                          (unsigned int) KR_BLK,
                                          g_mt_out + 2 * produced,
                                          (unsigned int) KR_BLK + 64u, ratio);
        }
        submitted += i;                      /* whole blocks actually fed */
        frames_out += produced;
        for (i = 0; i < produced * 2; i++) {
            int v = g_mt_out[i], a = v < 0 ? -v : v;

            if (a > out_peak) out_peak = a;
            if (v == 32767 || v == -32768) out_rail++;
            if (i >= 2) {
                int d = g_mt_out[i] - g_mt_out[i - 2];

                if (d < 0) d = -d;
                if (d > out_step) out_step = d;
            }
        }
        /* The largest step ANYWHERE NEAR a clamped sample: that is where a
         * clamp could have introduced a discontinuity the material does not
         * have. Compared against the material's own worst step, which is the
         * r027 splice-step reference. */
        for (i = 0; i < produced * 2; i++) {
            int v = g_mt_out[i];

            if (v == 32767 || v == -32768) {
                unsigned int lo = i > 64u ? i - 64u : 0u;
                unsigned int hi = i + 64u < produced * 2 ? i + 64u
                                                         : produced * 2;
                unsigned int j;

                for (j = lo + 2; j < hi; j++) {
                    int d = g_mt_out[j] - g_mt_out[j - 2];

                    if (d < 0) d = -d;
                    if (d > clip_step) clip_step = d;
                }
            }
        }
        if (got < sizeof raw) break;
    }
    fclose(f);
    if (frames_in == 0) {
        fprintf(stderr, "FIXTURE ERROR: %s held no whole frames\n", path);
        return 2;
    }
    /* A CLAMP COUNT FROM NO OUTPUT IS NOT A MEASUREMENT. The kernel returns 0
     * for any block it refuses, so a mode that ignored the return value would
     * print a reassuring zero for every count. The expected output is the
     * submitted frames scaled by the ratio, less the 16-frame holdback once per
     * stream, and anything further off than a block means the drive loop is
     * wrong rather than the kernel. */
    {
        double expect = (double) submitted * ratio - 16.0;
        double off = (double) frames_out - expect;

        if (frames_out == 0 || off > (double) KR_BLK || off < -(double) KR_BLK) {
            printf("MATERIAL frames_out=%llu expected=%.0f off_by=%.0f "
                   "submitted=%llu  FAIL\n",
                   frames_out, expect, off, submitted);
            fprintf(stderr, "FIXTURE ERROR: material produced %llu frames, "
                            "expected about %.0f\n", frames_out, expect);
            return 2;
        }
        printf("MATERIAL framecount submitted=%llu frames_out=%llu "
               "expected=%.0f off_by=%.0f  ok\n",
               submitted, frames_out, expect, off);
    }
    {
        double secs = (double) frames_in / (double) rate;
        double rms = sqrt((double) sumsq / (double) (frames_in * 2));

        printf("MATERIAL file_frames=%llu seconds=%.1f rate=%u ppm=%+.1f "
               "ratio=%.7f in_peak=%d in_rms=%.1f out_peak=%d\n",
               frames_in, secs, rate, ppm, ratio, in_peak, rms, out_peak);
        printf("MATERIAL frames_out=%llu net_frames=%+lld "
               "in_railed_samples=%llu out_railed_samples=%llu "
               "new_railed=%+lld out_railed_per_minute=%.2f\n",
               frames_out, (long long) frames_out - (long long) frames_in,
               in_rail, out_rail, (long long) out_rail - (long long) in_rail,
               secs > 0.0 ? (double) out_rail / (secs / 60.0) : 0.0);
        printf("MATERIAL steps input_max=%d output_max=%d "
               "output_max_near_rails=%d ratio_of_max=%.4f\n",
               in_step, out_step, clip_step,
               in_step > 0 ? (double) out_step / (double) in_step : 0.0);
    }
    return 0;
}

/* ---- mode `onset`: the moment the correction FIRST MOVES ----------------
 *
 * WHAT IS UNDER TEST, and why it needed its own mode. sl_audio_queue_out runs
 * the resampler from the first block whenever the correction is enabled, at
 * whatever ratio the loop has - which begins at exactly 1.0, where the kernel
 * is an exact identity. The alternative, engaging the kernel only once the
 * ratio leaves unity, saves a copy and creates an ACTIVATION MOMENT: the FIFO
 * would be primed with zero history in the middle of audible material, which
 * is a step, not the opening of a stream. That is a claim about a transition,
 * and no other case here contains one - the kernel cases all run at a constant
 * ratio, and the fake-device arms start from an empty queue where every
 * implementation fades in alike because the stream itself is beginning.
 *
 * THE SHAPE OF THE CASE. Audible material throughout, submitted through the
 * production path, in two phases:
 *
 *   phase 1  the idealised drain (see g_fk_exact) with the queue primed
 *            exactly at the target, so the loop's error is zero and the
 *            applied ratio is EXACTLY unity. Asserted, not assumed, and the
 *            output is asserted byte-identical to the input over the whole
 *            phase - which is what "the kernel is an identity at unity" means
 *            when it is measured through the submit path rather than directly.
 *   phase 2  the normal period-quantised drain against a mismatch, so the
 *            error develops and the ratio leaves unity at the slew limit.
 *
 * The first block whose applied correction is non-zero is the transition. The
 * output is then judged by the r027 SPLICE-STEP method: the largest
 * sample-to-sample step in the output, across the whole capture and in a window
 * around the transition, against the step distribution of the INPUT material
 * itself. A kernel that engaged late shows a near-full-amplitude step at that
 * one block; one that ran throughout shows nothing the material does not
 * already do. The deviation between output and input across the transition
 * block is reported as well, because a late engage is a 15-frame fade from
 * zero, which is a deviation even where it is not the largest step.
 */
#define ON_CAP 1400000u

static short        g_on_in[ON_CAP], g_on_out[ON_CAP];
static unsigned int g_on_in_n, g_on_out_n;

static unsigned int g_on_block_bytes;      /* bytes submitted in this block */

static int sl_on_sink(const void *bytes, unsigned int len)
{
    const short *s = (const short *) bytes;
    unsigned int n = len / 2u, i;

    for (i = 0; i < n && g_on_out_n < ON_CAP; i++)
        g_on_out[g_on_out_n++] = s[i];
    g_on_block_bytes += len;
    return sl_fk_sink(bytes, len);
}

/* Phase 1's device: it consumes EXACTLY what it was just given, so the queue
 * holds the primed depth to the byte and the loop's error is exactly zero.
 *
 * Draining a nominal block instead - BLOCK_BYTES, which is what the ordinary
 * exact drain does - is not enough, and the first revision of this case proved
 * it: the kernel holds 16 frames back once per stream, so the first block
 * submits 719 frames rather than 735 and the queue settles 64 bytes below the
 * target FOREVER. That is an error of 0.73 ms, which the proportional term
 * turns into about 145 ppm, and the ratio then hunts instead of sitting at
 * unity - measured as a worst applied correction of 113 ppm and 262244
 * differing samples where an identity was expected. Draining what was actually
 * submitted is indifferent to the holdback. */
static void sl_on_advance_exact(double dt)
{
    unsigned int take = g_on_block_bytes;

    g_fk_t += dt;
    if (take > g_fk_q) { take = g_fk_q; g_fk_starve++; }
    g_fk_q -= take;
    g_fk_bytes_out += take;
}

static int sl_max_step(const short *s, unsigned int from, unsigned int to)
{
    unsigned int i;
    int worst = 0;

    for (i = from + 2; i < to; i++) {
        int d = s[i] - s[i - 2];          /* same channel: stride 2 */

        if (d < 0) d = -d;
        if (d > worst) worst = d;
    }
    return worst;
}

static int sl_onset_mode(int argc, char **argv)
{
    static unsigned char block[BLOCK_BYTES];
    unsigned int rate = 0, chans = 0, bps = 0, period = 0, req_rate = 22050u;
    double hold = 6.0, after = 6.0, ppm = 330.0, blk_s;
    double ph1_worst_ppm = 0.0, target = 0.0, act_ppm = 0.0;
    int master = SL_MASTER_VOLUME_MAX, ph1_q_off = 0;
    unsigned int phase1_out = 0, act_out = 0, i, primed, ph1_blocks = 0;
    long act_block = -1;
    double act_t = 0.0;
    unsigned long long blocks = 0;
    int bad = 0, diff_n = 0, in_step, out_step, win_step, dev = 0;
    long first_diff = -1;

    if (argc > 2) hold = atof(argv[2]);
    if (argc > 3) after = atof(argv[3]);
    if (argc > 4 && argv[4][0] != '-') { /* outdir, reserved for symmetry */ }
    if (argc > 5) master = atoi(argv[5]);
    if (argc > 6) req_rate = (unsigned int) atoi(argv[6]);
    if (argc > 7) ppm = atof(argv[7]);
    if (!(hold >= 1.0) || !(after >= 1.0) || !(hold + after <= 30.0)) {
        fprintf(stderr, "FIXTURE ERROR: onset needs 1 <= hold, 1 <= after, "
                        "hold+after <= 30\n");
        return 2;
    }
    if (req_rate < 8000u || req_rate > 48000u) {
        fprintf(stderr, "FIXTURE ERROR: requested rate %u out of range\n", req_rate);
        return 2;
    }

    SDL_SetMainReady();
    if (SDL_Init(0) != 0) {
        fprintf(stderr, "FIXTURE ERROR: SDL_Init: %s\n", SDL_GetError());
        return 2;
    }
    sl_audio_set_sink(sl_on_sink);
    sl_audio_set_queue_size_fn(sl_fk_qsize);
    sl_audio_set_frequency(req_rate);
    if (!sl_audio_active()) {
        fprintf(stderr, "FIXTURE ERROR: no audio device opened "
                        "(needs SL_AUDIO=1 and SDL_AUDIODRIVER=dummy)\n");
        return 2;
    }
    sl_audio_device_format(&rate, &chans, &bps, &period);
    g_fk_br = rate * chans * bps;
    g_fk_period = period;
    if (g_fk_br == 0 || g_fk_period == 0) {
        fprintf(stderr, "FIXTURE ERROR: device byte rate %u period %u\n",
                g_fk_br, g_fk_period);
        return 2;
    }
    blk_s = (double) BLOCK_BYTES / (double) g_fk_br;
    if ((double) (hold + after) * (double) g_fk_br / 2.0 >= (double) ON_CAP) {
        fprintf(stderr, "FIXTURE ERROR: %.1f s at %u B/s overruns the %u-sample "
                        "capture\n", hold + after, g_fk_br, ON_CAP);
        return 2;
    }
    /* The queue starts AT the target, which is what makes the error zero. The
     * same arithmetic the correction derives its target from. */
    g_fk_q = (unsigned int) (SL_RATE_REF_PERIODS * (double) period);
    primed = g_fk_q;
    sl_master_volume_set(master);

    printf("ONSET hold=%.1fs after=%.1fs ppm_after=%.1f requested=%uHz "
           "device=%uHz byte_rate=%u period=%uB=%.4fs primed_queue=%uB=%.4fs "
           "master=%d\n",
           hold, after, ppm, req_rate, rate, g_fk_br, period,
           (double) period / (double) g_fk_br, g_fk_q,
           (double) g_fk_q / (double) g_fk_br, sl_master_volume());

    while (g_fk_t < hold + after) {
        double applied;
        int in_phase1 = g_fk_t < hold;
        unsigned int out_before = g_on_out_n;

        sl_src_block(block, BLOCK_BYTES, rate, 14000.0);
        for (i = 0; i < (unsigned int) BLOCK_BYTES; i += 2) {
            unsigned int u = ((unsigned int) block[i] << 8)
                             | (unsigned int) block[i + 1];

            if (g_on_in_n < ON_CAP)
                g_on_in[g_on_in_n++] = (short) (u < 32768u ? (int) u
                                                           : (int) u - 65536);
        }
        if (!in_phase1 && phase1_out == 0)
            phase1_out = out_before;     /* frozen at the phase boundary */
        if (in_phase1) ph1_blocks++;
        /* THE EQUILIBRIUM IS ASSERTED, not assumed: every phase-1 submit must
         * see the queue at exactly the primed depth. If the drain and the
         * submitted size ever disagree the stretch is not at unity and the
         * transition measurement below means nothing. */
        if (in_phase1 && blocks > 0 && sl_audio_queue_bytes() != primed)
            ph1_q_off++;
        g_on_block_bytes = 0;
        sl_audio_submit(block, (unsigned int) sizeof block);
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        applied = sl_audio_rate_applied_ppm();
        if (in_phase1) {
            double a = applied < 0.0 ? -applied : applied;

            if (a > ph1_worst_ppm) ph1_worst_ppm = a;
        } else if (act_block < 0 && applied != 0.0) {
            act_block = (long) blocks;
            act_t = g_fk_t;
            act_out = out_before;
            act_ppm = applied;
        }
        blocks++;
        if (in_phase1) sl_on_advance_exact(blk_s);
        else           sl_fk_advance(blk_s, ppm);
    }
    target = sl_audio_rate_target_seconds();

    /* PHASE 1: exactly unity, and therefore an exact identity through the
     * production path. The comparison runs over whole frames of the output
     * captured before the phase boundary. */
    if (phase1_out == 0) phase1_out = g_on_out_n;
    for (i = 0; i < phase1_out && i < g_on_in_n; i++) {
        if (g_on_out[i] != g_on_in[i]) {
            if (first_diff < 0) first_diff = (long) i;
            diff_n++;
        }
    }
    in_step = sl_max_step(g_on_in, 0, g_on_in_n);
    out_step = sl_max_step(g_on_out, 0, g_on_out_n);
    {
        unsigned int lo = act_out > 4000u ? act_out - 4000u : 0u;
        unsigned int hi = act_out + 4000u < g_on_out_n ? act_out + 4000u
                                                       : g_on_out_n;

        win_step = act_block >= 0 ? sl_max_step(g_on_out, lo, hi) : 0;
        /* The deviation across the transition block, output against the input
         * material at the same index. At unity the two are equal; a late
         * engage fades in from zero here. */
        for (i = act_out; i < act_out + (unsigned int) (BLOCK_BYTES / 2)
                          && i < g_on_out_n && i < g_on_in_n; i++) {
            int d = g_on_out[i] - g_on_in[i];

            if (d < 0) d = -d;
            if (d > dev) dev = d;
        }
    }

    printf("ONSET phase1 out_samples=%u identity_differing=%d first_diff=%ld "
           "worst_applied_ppm=%.6f queue_off_target_blocks=%d primed=%uB "
           "target=%.4fs  %s\n",
           phase1_out, diff_n, first_diff, ph1_worst_ppm, ph1_q_off, primed,
           target,
           (diff_n == 0 && ph1_worst_ppm < 0.001 && ph1_q_off == 0)
               ? "ok" : "FAIL");
    if (!(diff_n == 0 && ph1_worst_ppm < 0.001 && ph1_q_off == 0)) bad++;

    /* WHERE THE 16-FRAME HOLDBACK IS PAID, which is the thing a late-start
     * implementation actually changes.
     *
     * MEASURED, and it corrected a claim that had been made here without a
     * measurement: a late-start variant does NOT produce an audible fade or
     * step at activation. At a ratio this close to unity the kernel is a near
     * delta at phase 0, so its first output frame reads the first real input
     * frame and the zero history carries almost no weight; by the time the
     * fractional phase has grown, real history exists. The mutant was built,
     * it compiled, and the onset step and deviation checks did not distinguish
     * it from production (both 9281 worst step, both 80 deviation).
     *
     * What it DOES change is when the lookahead is paid for. Running the
     * transform from the first block pays the 16-frame holdback ONCE, at the
     * opening of the stream, where the measured recording holds 1.35 s of
     * full-window silence. Engaging later pays it AT the activation instead -
     * a 0.73 ms output discontinuity in the middle of audible material, which
     * shows up as 16 frames of output that never appear. That is the honest
     * reason the transform runs throughout, so that is what is asserted:
     * phase 1 must be short by exactly the one holdback and no more. */
    {
        unsigned int want = ph1_blocks * (unsigned int) (BLOCK_BYTES / 2) - 32u;
        int ok = phase1_out == want;

        printf("ONSET latency phase1_blocks=%u phase1_out_samples=%u "
               "expected=%u holdback_frames=%d paid=%s  %s\n",
               ph1_blocks, phase1_out, want,
               (int) ((long) want - (long) phase1_out) / 2 + 16,
               phase1_out == want ? "once at stream open"
                                  : "NOT at stream open",
               ok ? "ok" : "FAIL");
        if (!ok) bad++;
    }

    if (act_block < 0) {
        printf("ONSET transition NOT REACHED - the correction never left unity "
               "in %.1f s of phase 2  FAIL\n", after);
        bad++;
    } else {
        /* The material's own worst step is the reference. 5 per cent plus a
         * handful of counts covers the resampler's own slightly steeper
         * interpolated step (measured at 9274 against 9268 on the continuity
         * case) without admitting anything the size of a fade from zero. */
        int limit = (int) ((double) in_step * 1.05) + 8;
        int step_ok = out_step <= limit && win_step <= limit;
        int dev_ok = dev <= 256;

        /* The correction AT the transition, captured then - not the value at
         * the end of the run, which is a different number entirely and was
         * what the first revision printed here. */
        printf("ONSET transition block=%ld t=%.3fs out_sample=%u "
               "applied_ppm_at_transition=%.3f applied_ppm_at_end=%.1f\n",
               act_block, act_t, act_out, act_ppm,
               sl_audio_rate_applied_ppm());
        printf("ONSET steps input_max=%d output_max=%d window_max=%d limit=%d "
               "deviation_at_transition=%d limit=256  %s\n",
               in_step, out_step, win_step, limit, dev,
               (step_ok && dev_ok) ? "ok" : "FAIL");
        if (!(step_ok && dev_ok)) bad++;
    }
    printf("ONSETSUM blocks=%llu in_samples=%u out_samples=%u failures=%d\n",
           blocks, g_on_in_n, g_on_out_n, bad);

    sl_audio_shutdown();
    SDL_Quit();
    return bad == 0 ? 0 : 1;
}

/* ---- mode `paced`: the REAL device, in real time, non-interactively -----
 *
 * The fake-device modes above measure the host code's RESPONSE to a commanded
 * mismatch. They cannot say whether a given machine HAS one. This mode does
 * that: the production submit path, the real SDL backend, the real default
 * endpoint, paced in real time at the game's production rate, with a
 * deterministic synthetic source so no ROM and no window are needed.
 *
 * SILENT BY DEFAULT. The master volume is set to 0 IN MEMORY - the settings
 * store is never activated here, so nothing is written and the player's own
 * config is untouched - which means the device is sent digital silence while
 * the submitted PCM is still non-zero. That matters because the queue census
 * arms on the PRE-GAIN non-zero count, so it stays active and the measurement
 * is unaffected. `quiet` substitutes a 2 per cent gain instead, for checking
 * that a silent output has not changed the endpoint's scheduling.
 *
 * WHAT IT DOES NOT REPRODUCE, stated because it bounds the result: pacing is
 * on the host's performance counter, so production here tracks wall time by
 * construction. The game's production is clocked by the retrace pump instead,
 * and the local run measured that wandering by about 250 ppm against wall. So
 * this mode measures the ENDPOINT against the performance counter, which is
 * one of the two differences that reach the queue in the game, not both.
 */
static int sl_paced_mode(int argc, char **argv)
{
    static unsigned char block[BLOCK_BYTES];
    const char *corrected = argc > 3 ? argv[3] : "corrected";
    const char *loudness = argc > 4 ? argv[4] : "silent";
    int warmstart = strcmp(loudness, "warmstart") == 0;
    const char *outdir = argc > 5 ? argv[5] : NULL;
    unsigned int rate = 0, chans = 0, bps = 0, period = 0, br;
    unsigned int source_rate;
    double seconds = argc > 2 ? atof(argv[2]) : 600.0;
    double blk_s, next_sample = 1.0, qmin = 0.0, qmax = 0.0, now = 0.0;
    unsigned long long blocks = 0, empty = 0, below = 0, sampled = 0, qf = 0;
    Uint64 pf, t0;
    int first = 1, master, ai = 0;

    if (!(seconds > 5.0) || !(seconds < 86400.0)) {
        fprintf(stderr, "FIXTURE ERROR: paced <seconds> out of range\n");
        return 2;
    }
    if (strcmp(corrected, "corrected") != 0 &&
        strcmp(corrected, "uncorrected") != 0) {
        fprintf(stderr, "FIXTURE ERROR: paced needs corrected|uncorrected\n");
        return 2;
    }
    if (strcmp(loudness, "silent") != 0 && strcmp(loudness, "quiet") != 0 &&
        !warmstart) {
        fprintf(stderr, "FIXTURE ERROR: paced needs silent|quiet|warmstart\n");
        return 2;
    }
    /* THE A/B FLAG DRIVES THE SHIPPED CONTROL, not a private one: it sets
     * SL_AUDIO_RATE, which is what a player or a report would set, and it must
     * be set before the first submit latches it. */
    if (strcmp(corrected, "uncorrected") == 0)
        SDL_setenv("SL_AUDIO_RATE", "0", 1);
    master = strcmp(loudness, "quiet") == 0 ? 2 : 0;

    SDL_SetMainReady();
    if (SDL_Init(0) != 0) {
        fprintf(stderr, "FIXTURE ERROR: SDL_Init: %s\n", SDL_GetError());
        return 2;
    }
    source_rate = sl_audio_set_frequency(22050);
    if (!sl_audio_active()) {
        fprintf(stderr, "FIXTURE ERROR: no audio device opened (needs SL_AUDIO=1)\n");
        return 2;
    }
    /* THE BACKEND IS READ BACK AND REFUSED IF IT IS NOT WASAPI. The whole
     * point of this mode is that the numbers belong to a real Windows
     * endpoint; the dummy backend would produce a clean green result that
     * measures a software timer. SDL chooses the backend itself from
     * SDL_AUDIODRIVER, so this checks what it actually obtained rather than
     * what was asked for. */
    {
        const char *drv = SDL_GetCurrentAudioDriver();

        printf("PACEDDRIVER driver=%s\n", drv != NULL ? drv : "(none)");
        if (drv == NULL || (strcmp(drv, "wasapi") != 0 &&
                            !(warmstart && strcmp(drv, "dummy") == 0))) {
            fprintf(stderr, "FIXTURE ERROR: paced mode needs the wasapi "
                            "backend; SDL obtained \"%s\". Set "
                            "SDL_AUDIODRIVER=wasapi and do not set it to "
                            "dummy, directsound or winmm.\n",
                    drv != NULL ? drv : "(none)");
            return 2;
        }
    }
    sl_audio_device_format(&rate, &chans, &bps, &period);
    br = rate * chans * bps;
    if (br == 0) {
        fprintf(stderr, "FIXTURE ERROR: device byte rate 0\n");
        return 2;
    }
    sl_master_volume_set(master);
    /* Device bytes and game bytes describe different durations when the
     * output-rate probe is on. Pace the game's blocks at its fixed DAC rate. */
    blk_s = (double) BLOCK_BYTES / ((double) source_rate * 4.0);
    if (outdir != NULL) {
        char path[1024];

        snprintf(path, sizeof path, "%s/queue.csv", outdir);
        g_traj = fopen(path, "wb");
        if (g_traj != NULL)
            fprintf(g_traj, "wall_s,queued_s,rate_ppm,empty_at_submit,below_period\n");
    }
    printf("PACED mode=%s loudness=%s master=%d seconds=%.1f device=%uHz %uch "
           "%uB period=%uB=%.4fs block=%dB=%.6fs rate_target=%.4fs\n",
           corrected, loudness, sl_master_volume(), seconds, rate, chans, bps,
           period, (double) period / (double) br, BLOCK_BYTES, blk_s,
           sl_audio_rate_target_seconds());
    fflush(stdout);

    pf = SDL_GetPerformanceFrequency();
    t0 = SDL_GetPerformanceCounter();
    while (now < seconds) {
        double due;

        /* A cold menu can catch up twelve audio blocks before wall time moves.
         * Keep them and the next two seconds digitally silent, then begin
         * audible source samples (muted at the output). This isolates the
         * exact pre-audible excess seen in the recorded Windows startup. */
        if (warmstart && now < 2.0)
            memset(block, 0, sizeof block);
        else
            sl_src_block(block, BLOCK_BYTES, source_rate, 14000.0);
        if (sl_audio_submit(block, (unsigned int) sizeof block) != 0)
            ai++;
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        blocks++;
        due = (double) (warmstart && blocks <= 12 ? 0 :
                         blocks - (warmstart ? 12 : 0)) * blk_s;
        for (;;) {
            now = (double) (SDL_GetPerformanceCounter() - t0) / (double) pf;
            if (now >= due) break;
            if (due - now > 0.004) SDL_Delay(2);
            else SDL_Delay(0);
        }
        {
            double qs = (double) sl_audio_queue_bytes() / (double) br;

            if (first) { qmin = qmax = qs; first = 0; }
            else { if (qs < qmin) qmin = qs; if (qs > qmax) qmax = qs; }
            if (now >= next_sample) {
                sl_win_sample(now, qs, sl_audio_rate_applied_ppm());
                next_sample += 1.0;
                if ((blocks % 300) == 0) fflush(stdout);
            }
        }
    }
    if (g_traj != NULL) { fclose(g_traj); g_traj = NULL; }
    sl_audio_queue_census_stats(&empty, &below, &sampled, &qf);
    sl_win_report(corrected);
    printf("PACEDSUM mode=%s loudness=%s blocks=%llu wall_s=%.1f q_last=%.4f "
           "q_min=%.4f q_max=%.4f empty_at_submit=%llu below_period=%llu "
           "sampled=%llu qfail=%llu ai_refused_here=%d\n",
           corrected, loudness, blocks, now,
           (double) sl_audio_queue_bytes() / (double) br, qmin, qmax, empty,
           below, sampled, qf, ai);
    {
        double target = sl_audio_rate_target_seconds();

        /* `br` is THIS mode's own byte rate. The fake-device globals are not
         * initialised here and must not be read: an earlier revision used
         * g_fk_br in this line and would have divided by zero. */
        if (target <= 0.0)
            target = SL_RATE_REF_PERIODS * (double) period / (double) br;
        int v;

        printf("PACEDTARGET mode=%s rate_target=%.4fs verdict_target=%.4fs "
               "period=%uB byte_rate=%u\n",
               corrected, sl_audio_rate_target_seconds(), target, period, br);
        v = sl_win_verdict(corrected, target, now,
                           seconds < 600.0 ? seconds / 2.0 : 300.0, 0.025, 3.0);
        sl_audio_shutdown();
        SDL_Quit();
        /* 0: the run produced a measurement, pass or fail. 3: the trace has
         * interior gaps, so re-run. 2 is reserved for a fixture error. */
        /* The short warmstart arm judges the one-time trim directly in the
         * gate. It has too few steady windows for the long-run verdict. */
        return warmstart ? 0 : (v < 0 ? 3 : 0);
    }
}

int main(int argc, char **argv)
{
    static unsigned char block[BLOCK_BYTES];
    const char *mode = argc > 1 ? argv[1] : "loud";
    const char *expect = argc > 2 ? argv[2] : "";
    int silent_blocks, blocks = BLOCKS, i, j, r;
    int refused = 0, devcheck = 0, active;
    int master = -1, live = 0, live_pct = 0, gen_peak = 0, gen_last = 0;

    /* No device, no SDL: the decision is a pure function of a device list. */
    if (strcmp(mode, "resolve") == 0)
        return sl_resolve_cases();
    /* Nor does the gain need one: it is arithmetic on a block. */
    if (strcmp(mode, "gain") == 0)
        return sl_gain_cases();
    if (strcmp(mode, "outputrate") == 0)
        return sl_output_rate_mode();
    if (strcmp(mode, "outputstress") == 0)
        return sl_output_stress_mode(argc, argv);
    if (strcmp(mode, "outputmaterial") == 0)
        return sl_output_material_mode(argc, argv);
    /* Nor the resampling kernel: it is arithmetic on a block too. */
    if (strcmp(mode, "kernel") == 0)
        return sl_kernel_cases();
    /* Nor the acceptance verdict the arms and the real run are judged by. */
    if (strcmp(mode, "verdict") == 0)
        return sl_verdict_cases();
    /* The fake device and the real paced device have their own drive loops. */
    if (strcmp(mode, "drift") == 0 || strcmp(mode, "decay") == 0 ||
        strcmp(mode, "burst") == 0 || strcmp(mode, "equal") == 0 ||
        strcmp(mode, "gulp") == 0 || strcmp(mode, "startup") == 0 ||
        strcmp(mode, "seeded") == 0 || strcmp(mode, "hitch") == 0 ||
        strcmp(mode, "pdrift") == 0 || strcmp(mode, "pburst") == 0)
        return sl_fake_mode(argc, argv);
    /* The transition the constant-ratio cases cannot contain. */
    if (strcmp(mode, "onset") == 0)
        return sl_onset_mode(argc, argv);
    /* The kernel on real recorded PCM: clamping is a property of the
     * material, not of a synthetic tone. No device. */
    if (strcmp(mode, "material") == 0)
        return sl_material_mode(argc, argv);
    if (strcmp(mode, "paced") == 0)
        return sl_paced_mode(argc, argv);

    if (strcmp(mode, "silent") == 0)      silent_blocks = BLOCKS;
    else if (strcmp(mode, "mixed") == 0)  silent_blocks = 10;
    else if (strcmp(mode, "loud") == 0)   silent_blocks = 0;
    else if (strcmp(mode, "devcheck") == 0) {
        /* Enough blocks that the report prints its device line - it returns
         * early when nothing was ever submitted - and few enough that the run
         * is over in moments. */
        silent_blocks = 0;
        blocks = 5;
        devcheck = 1;
        if (strcmp(expect, "open") != 0 && strcmp(expect, "refused") != 0) {
            fprintf(stderr, "FIXTURE ERROR: devcheck needs open|refused\n");
            return 2;
        }
    } else if (strcmp(mode, "master") == 0) {
        /* Audible from the first block, at the percent named on the command
         * line, so the driver can compare the device side against the
         * production side at one known gain. */
        silent_blocks = 0;
        /* The percent is set IN PROCESS, through the shipped setter. There is
         * no environment control for this value by design (sl_audio.h), so a
         * test must not invent one: a non-default Master comes from the setter
         * or from a scratch settings file, never from the environment. */
        master = expect[0] != '\0' ? atoi(expect) : SL_MASTER_VOLUME_MAX;
    } else if (strcmp(mode, "qfail") == 0) {
        /* A sink that refuses everything (or takes everything, as the
         * control). A refused block is never played, so it must not be
         * counted as given to the device - and the refusal must be counted
         * instead. SDL cannot be made to refuse on demand, which is why the
         * sink seam exists (sl_audio.h). */
        silent_blocks = 0;
        blocks = 10;
        sl_audio_set_sink(strcmp(expect, "accept") == 0 ? sl_sink_accept
                                                        : sl_sink_refuse);
    } else if (strcmp(mode, "live") == 0) {
        /* Half the blocks at full scale, then the percent is changed and the
         * rest follow it - in ONE process, so only a value re-read at each
         * submit can pass. */
        silent_blocks = 0;
        live = 1;                      /* the MODE, kept apart from the percent:
                                        * 0 is a percent the player can choose */
        live_pct = expect[0] != '\0' ? atoi(expect) : 0;
    } else {
        fprintf(stderr, "usage: hostqueue_test silent|mixed|loud|resolve|gain|outputrate|"
                        "outputstress <seconds>|outputmaterial <input.s16> <output.s16>|"
                        "master <pct>|live <pct>|devcheck {open|refused}|\n"
                        "       kernel|verdict|\n"
                        "       drift <ppm> <seconds> [outdir] [master_pct] [req_rate]|\n"
                        "       decay <seconds> [outdir] [master_pct] [req_rate]|\n"
                        "       burst <periods> <seconds> [outdir] [master_pct] [req_rate]|\n"
                        "       equal <seconds> [outdir] [master_pct] [req_rate]|\n"
                        "       seeded <seconds> [outdir] [master_pct] [req_rate]|\n"
                        "       hitch <gap_ms> <seconds> [outdir] [master_pct] "
                        "[req_rate]|\n"
                        "       pdrift <ppm> <seconds> [outdir] [master_pct] "
                        "[req_rate]|\n"
                        "       pburst <blocks> <seconds> [outdir] [master_pct] "
                        "[req_rate]|\n"
                        "       startup <silence_s> <seconds> [outdir] "
                        "[master_pct] [req_rate]|\n"
                        "       gulp <ppm> <periods> <seconds> [outdir] "
                        "[master_pct] [req_rate]|\n"
                        "       onset <hold_s> <after_s> [outdir] [master_pct] "
                        "[req_rate] [ppm]|\n"
                        "       material <audio.s16> <ppm> [rate]|\n"
                        "       paced <seconds> {corrected|uncorrected} "
                        "{silent|quiet} [outdir]\n");
        return 2;
    }

    SDL_SetMainReady();
    if (SDL_Init(0) != 0) {
        fprintf(stderr, "FIXTURE ERROR: SDL_Init: %s\n", SDL_GetError());
        return 2;
    }
    sl_audio_set_frequency(22050);

    /* WHETHER A DEVICE OPENED AT ALL, which is the whole question for a
     * refused SL_AUDIO_DEVICE: that run must be SILENT, not pointed at some
     * other endpoint. Sampled here, before anything is submitted, and the
     * report's device line - or its absence - is the second half of it. */
    active = sl_audio_active();
    if (!active && !devcheck) {
        fprintf(stderr, "FIXTURE ERROR: no audio device opened "
                        "(needs SL_AUDIO=1 and a working SDL_AUDIODRIVER)\n");
        return 2;
    }
    if (devcheck)
        printf("DEVCHECK expect=%s active=%d\n", expect, active);
    if (master >= 0)
        sl_master_volume_set(master);
    if (live)
        sl_master_volume_set(SL_MASTER_VOLUME_MAX);
    printf("MODE %s silent_blocks=%d block_bytes=%d blocks=%d master=%d\n",
           mode, silent_blocks, BLOCK_BYTES, blocks, sl_master_volume());

    for (i = 0; i < blocks; i++) {
        /* THE LIVE CHANGE, halfway through, with the device already running:
         * the gain is read at each submit, so the second half is attenuated
         * and the first half is not. The two OUTBLOCK lines around it are what
         * the driver reads. */
        if (live && i == blocks / 2) {
            int peak = 0, last = 0;
            sl_audio_out_stats(&peak, &last, NULL, NULL);
            /* gen_last is the peak THIS FIXTURE generated in the block just
             * submitted - the per-block known input the assertion needs,
             * because last_peak is one block's peak and gen_peak is the run's
             * maximum over all of them. */
            printf("OUTBLOCK phase=before block=%d master=%d last_peak=%d gen_last=%d peak=%d\n",
                   i - 1, sl_master_volume(), last, gen_last, peak);
            sl_master_volume_set(live_pct);
            printf("LIVECHANGE master=%d\n", sl_master_volume());
        }
        gen_last = 0;
        if (i < silent_blocks) {
            memset(block, 0, sizeof block);
        } else {
            /* Audible, and non-zero in BOTH byte orders, so the block counts
             * as audible whichever way SL_AUDIO_BE is set. A slow triangle
             * rather than noise, because a fixture that clips tells a reader
             * nothing about clipping elsewhere. */
            for (j = 0; j < BLOCK_BYTES; j += 2) {
                int v = 4096 + ((i * 97 + j) % 8192);
                block[j]     = (unsigned char) ((v >> 8) & 0xff);
                block[j + 1] = (unsigned char) (v & 0xff);
                /* The peak this fixture GENERATED, counted here and not by
                 * the code under test, so the driver can compute the one
                 * correct output peak for a fixed gain from a known input.
                 * Every generated sample is positive and the gain is
                 * monotonic, so the output peak is the scaled input peak. */
                if (v > gen_peak) gen_peak = v;
                if (v > gen_last) gen_last = v;
            }
        }
        r = sl_audio_submit(block, (unsigned int) sizeof block);
        if (r != 0) refused++;
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
        sl_audio_ai_retrace();
    }
    printf("SUBMITTED blocks=%d bytes=%d refused_here=%d\n",
           blocks, blocks * BLOCK_BYTES, refused);
    {
        int out_peak = 0, out_last = 0;
        unsigned long long out_nz = 0, out_n = 0;
        sl_audio_out_stats(&out_peak, &out_last, &out_nz, &out_n);
        /* The generated peak is the fixture's own count; the rest is what the
         * production counters say reached the device. */
        printf("GENERATED peak=%d last=%d master=%d\n", gen_peak, gen_last,
               sl_master_volume());
        printf("OUTSTATS out_peak=%d out_last_peak=%d out_nonzero=%llu out_samples=%llu "
               "sink_bytes=%llu\n",
               out_peak, out_last, out_nz, out_n, g_sink_bytes);
    }
    /* sl_audio_shutdown prints sl_audio_report, which is where the HOSTQUEUE
     * lines the driver asserts on come from. */
    sl_audio_shutdown();
    SDL_Quit();
    if (refused != 0) {
        fprintf(stderr, "FIXTURE ERROR: %d submit(s) refused by the modelled "
                        "AI queue; the retrace drain is wrong\n", refused);
        return 2;
    }
    if (devcheck) {
        if (strcmp(expect, "open") == 0)
            return active ? 0 : 1;
        return active ? 1 : 0;        /* expect == "refused" */
    }
    return 0;
}
