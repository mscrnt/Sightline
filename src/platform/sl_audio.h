/**
 * Native audio output - the AI (Audio Interface) seam.
 *
 * src/game/ must never include this, exactly as for sl_gfx.h: the simulation
 * has to keep building headless for the server and the AI track. Only
 * src/platform/ and the shim call in here.
 *
 * The N64 hands FINISHED stereo PCM to the AI DAC. Three libultra entry points
 * are the entire boundary, and all three are shimmed onto one SDL2 audio
 * device:
 *
 *   osAiSetFrequency(rate)      -> open the device, report the rate obtained
 *   osAiGetLength()             -> bytes still undrained (SDL queue depth)
 *   osAiSetNextBuffer(ptr, len) -> hand the DAC the next block
 *
 * Runtime-selected like the window backend, never compile-time: one binary
 * both replays traces silently and makes noise. A device is opened ONLY when
 * a real window is up (sl_gfx_active()) or SL_AUDIO=1 forces it, so headless
 * trace replay opens no device and produces no callbacks.
 *
 * HOST-SIDE CONTROLS. None of these can reach the simulation: the sim reads
 * the modelled AI queue (sl_audio_get_length) and never the device.
 *
 *   SDL_AUDIODRIVER    SDL's own variable, not this project's, and the
 *                      documented way to choose a backend (wasapi,
 *                      directsound, winmm, disk, dummy). Unset, SDL chooses.
 *   SL_AUDIO_DEVICE    output endpoint, resolved against the names the backend
 *                      enumerates: exact name first (case-insensitive), then
 *                      substring, and honoured only when EXACTLY ONE endpoint
 *                      answers. Zero matches or several REFUSE - no device is
 *                      opened, the run is silent, and the candidate list is
 *                      printed - because opening some other endpoint would
 *                      measure one device while the log named another. Unset,
 *                      the system default endpoint is used and this variable
 *                      changes nothing. SDL has no environment control for the
 *                      endpoint, which is why this one exists.
 *   SL_AUDIO_OUTPUT_RATE  host output rate: unset requests 48000 Hz; set to
 *                      22047 for the original output route in diagnostics.
 *                      The game, AI
 *                      model and raw recording stay at the console rate;
 *                      the stateful 32-tap host resampler converts the
 *                      finished PCM to the output rate across blocks. This does
 *                      not force a device that stalls to consume faster.
 *   SL_AUDIO_PRIME     seconds, OFF unless set. The floor the device queue is
 *                      trimmed back to while every sample submitted so far has
 *                      been zero, which bounds the boot-time silence that
 *                      otherwise sits in front of the whole session. It cannot
 *                      act after the first non-zero sample, so it can never
 *                      remove audible audio - but it does spend cushion, and a
 *                      0.08 s floor was measured taking one host's queue to
 *                      empty where the default never did. See sl_audio.c.
 *   SL_AUDIO_ONSET_TRIM  default ON with the rate loop; 0 disables the one-time
 *                      trim of excess queued silence just before the first
 *                      non-zero block. It retains the full device-derived
 *                      rate target, and never clears a queue containing
 *                      non-zero source samples. HOSTONSET reports its result.
 *   SL_AUDIO_LAT_CAP   seconds; DIAGNOSTIC ONLY and off unless set. Above this
 *                      queue depth whole blocks are dropped, which is audible
 *                      by construction - the stream carries no silence to
 *                      remove once audio has started. It exists to attribute a
 *                      delay complaint to this queue, not to fix one.
 *                      (The MASTER VOLUME has deliberately NO environment
 *                      control. It is the player's own setting, reachable from
 *                      three places and one of them a separate process, so the
 *                      stored row is its single source - see below.)
 *   SL_AUDIO_RATE      the HOST PLAYBACK RATE CORRECTION, ON by default; set
 *                      to 0 to restore the uncorrected pass-through exactly.
 *                      See sl_audio_rate_run below and the long note in
 *                      sl_audio.c for what it does and what bounds it.
 *                      CONSEQUENCE OF THE DEFAULT, stated plainly because a
 *                      test or a gate case could silently assume otherwise:
 *                      the bytes handed to the DEVICE are no longer
 *                      byte-identical to the PCM the game produced. In the
 *                      steady state the loop holds a ratio NEAR unity but not
 *                      exactly at it, so the output is a filtered resampling
 *                      of the input, not a copy of it. What IS unchanged
 *                      byte-for-byte is everything upstream: the simulation,
 *                      the PCM itself, the AI model and the SL_AUDIO_DUMP
 *                      recording, which is tapped before this stage. A case
 *                      that needs byte-exact host output must set
 *                      SL_AUDIO_RATE=0 and say why.
 *   SL_AUDIO_RATE_CAP_PPM  the correction's limit in parts per million,
 *                      default 3500 (0.35 per cent). A LIMIT, not a tuning
 *                      constant: the loop finds its own operating point and
 *                      this only says how far it may go. 0 pins the ratio at
 *                      exactly unity, which is the kernel's identity path.
 *   SL_AUDIO_QUEUE_TARGET  the queue depth the correction aims for, in
 *                      seconds. Unset, it is derived from the device's own
 *                      period (2.5 of them, clamped to 0.04-0.25 s) rather
 *                      than fixed per machine.
 *   SL_AUDIO_STATS     the once-a-second AUDIOLAT line. The HOSTQUEUE,
 *                      HOSTONSET and HOSTRATE summaries in sl_audio_report are
 *                      unconditional, because a report arrives as an archive
 *                      from someone who did not know to set a variable first.
 *   SL_AUDIO_EV       the per-submit EXCURSION RECORD, on by default and
 *                      bounded; see the schema below. 0 turns it off.
 *   SL_AUDIO_EV_MAX   the hard line cap, default 256 episodes. The cap is on
 *                      the WHOLE RUN, not per hour.
 *   SL_AUDIO_EV_SPAN  seconds, default 10: the longest episode before it is
 *                      split and reported as continued, so a session-long
 *                      excursion still reports progress.
 *   SL_AUDIO_EV_DEEP  seconds: the depth above which a submit counts as a DEEP
 *                      excursion. Unset, it is the rate loop's target plus two
 *                      device periods.
 *   SL_AUDIO_EV_GAP   seconds: the inter-submit wall gap above which a submit
 *                      counts as a producer stall. Unset, it is the larger of
 *                      2.5 block durations and one device period.
 *   SL_AUDIO_WIN      the PER-WINDOW TRANSPORT RECORD (AUDIOWIN), on by
 *                      default and capped; see the schema below. 0 turns it
 *                      off, which silences it and leaves the excursion record
 *                      running.
 *   SL_AUDIO_WIN_MAX  the hard line cap, default 256 windows. On the WHOLE RUN,
 *                      not per hour; above 65536 the value is refused.
 *   SL_AUDIO_WIN_S    seconds of wall per window, default 10, accepted in
 *                      0.5-3600. A SHORTER window resolves a burst better and
 *                      attributes a drift worse, because both tolerances on the
 *                      line are one quantum divided by the span.
 */
#ifndef SL_AUDIO_H
#define SL_AUDIO_H

#ifdef __sgi
#error "sl_audio.h is native-only; guard the include with #ifndef __sgi"
#endif

/* SL_AUDIO_DEVICE's decision, exposed because it has to be testable against a
 * fixed device list rather than against whatever endpoints the host running the
 * test happens to own - and because BOTH of its refusals are the point of it.
 * name_of carries SDL_GetAudioDeviceName's own signature (index, iscapture) so
 * production passes that function itself and the tested code is the shipped
 * code. Returns the output index to open, or -1 to refuse; *exact and *part
 * receive how many names answered exactly and how many only by containment. */
typedef const char *(*sl_audio_name_fn)(int index, int iscapture);
int sl_audio_resolve_device(const char *want, int n, sl_audio_name_fn name_of,
                            int *exact, int *part);

/* Opened lazily by sl_audio_set_frequency. Returns the rate actually obtained,
 * or the requested rate when no device is open (the game divides by it). */
unsigned int sl_audio_set_frequency(unsigned int rate);

/* Bytes the DAC has not drained yet. The game sizes EVERY audio frame from
 * this, so it is modelled off the fixed-step clock rather than read from the
 * host device: deterministic by construction, and identical whether or not a
 * device opened. See the long note in sl_audio.c. */
unsigned int sl_audio_get_length(void);

/* The audio arena: host memory mapped at the cartridge's own physical
 * g_musicHeap address, so the buffer addresses the manager emits into the ACMD
 * stream are the addresses the cartridge emitted. Returns NULL if it could not
 * be mapped; sl_audio_arena_live() says whether it is in force, and no address
 * parity result is valid without it. */
void *sl_audio_arena(unsigned int len);
int   sl_audio_arena_live(void);
int   sl_audio_arena_at_cartridge_base(void);

/* AI QUEUE COUNTERS, interface rather than scaffolding, for the same reason the
 * sl_acmd ungrounded counters are: a caller must be able to see that production
 * relied on a path no measurement grounds.
 *
 *   sl_ai_refused    submits the DAC turned away because both double-buffered
 *                    entries were occupied (rcp.h:607, src/libultra/io/ai.c,
 *                    src/libultrare/io/aisetnextbuf.c:30). The game ignores the
 *                    -1 (audi.c:894), so a refusal silently DROPS that buffer.
 *                    MEASURED ZERO over the 900-frame facility fixture, and the
 *                    SL_AI_NOREFUSE control is bit-identical to the baseline
 *                    there - so the two-deep limit is implemented from the
 *                    sources but is NOT exercised and NOT validated. A nonzero
 *                    value means the fixture finally reached it.
 *   sl_ai_underruns  retraces where the DAC ran dry - the condition audi.c:1002
 *                    calls "ai out of samples".
 */
extern unsigned long sl_ai_refused, sl_ai_underruns, sl_ai_submits;

/* Drain one retrace worth of samples from that model. Called once per retrace
 * from the pump, next to the game's own retrace handler, so one retrace is one
 * drain - the same discipline the input advance is held to. */
void sl_audio_ai_retrace(void);

/* MASTER VOLUME - the host output gain, and the LAST thing that happens to a
 * sample before SDL takes it.
 *
 * It is a percent of what the game produced (SL_MASTER_VOLUME_MIN..MAX,
 * default 100 = today's output sample for sample, 0 = silence), persisted in
 * the settings store (SL_SET_MASTER_VOLUME; a missing key reads 100, so an
 * existing player's config hears no change). The three player-facing surfaces
 * - the launcher's row, the watch's AUDIO child and the front end's AUDIO tab
 * - are views onto this one value and call these functions; there is no second
 * copy anywhere.
 *
 * WHERE IT APPLIES, AND WHAT THAT PROTECTS. sl_audio_submit measures the
 * stream, writes the SL_AUDIO_DUMP recording, and only THEN scales the block
 * it hands the device. So the dump bytes, the peak / RMS / nonzero figures and
 * every parity comparison that reads them are what they were before this
 * existed, at any gain - the recorder taps what the GAME produced, and this is
 * a property of the HOST output. The simulation cannot see it either: it reads
 * the modelled AI queue (sl_audio_get_length), never the device, and an
 * INACTIVE settings store (trace replay, headless health) answers the default,
 * so the gain there is exactly 1.
 *
 * IT CANNOT CLIP. The gain is never above 1 and the arithmetic is integer, so
 * every output sample satisfies |out| <= |in|; at 100 every sample is returned
 * unchanged, including the s16 end points.
 *
 * THE STORED ROW IS THE SINGLE SOURCE: there is no environment override for
 * this value, unlike the diagnostic controls above. One of its three surfaces
 * is a separate process (the launcher), so a per-launch override could leave
 * the row a player had just set disagreeing with the gain the game applied.
 * The value is read at EVERY submit, never cached, which is what makes a
 * change from a menu audible on the next block rather than the next launch. */
int  sl_master_volume(void);           /* the percent in force, 0..100 */
/* A percent outside the row's range is REFUSED - the value does not move and
 * nothing is written - which is what every other settings row's set does. The
 * callers that need a clamp do it themselves: _step and _set_fraction clamp
 * before they call this. (sl_audio_master_apply, which only reads a percent,
 * clamps instead: it has no value to refuse.) */
void sl_master_volume_set(int pct);    /* in range: persisted; out of range: refused */
int  sl_master_volume_step(int dir);   /* one UI step down / up; returns the new percent */

/* THE SLIDER VIEW of the same value, for a bar that is drawn and dragged: the
 * fill 0..1, and the value at a fraction of the bar. The step grid lives here
 * rather than in each caller (the sl_fov_fraction / sl_pad_tune_fraction
 * precedent), so a bar drag and a `-` / `+` press land on the same values on
 * every surface - the watch's AUDIO child, the front end's AUDIO tab and the
 * launcher's row all snap to SL_MASTER_VOLUME_STEP. */
float sl_master_volume_fraction(void);
void  sl_master_volume_set_fraction(float t);
/* A HELD EDIT (a bar press and the drag that follows it): between a hold and
 * its release the gain changes on every step but the settings file is written
 * ONCE, at the release - sl_settings_set otherwise replaces the file on every
 * change. Both calls are idempotent, so a surface can release on every exit
 * path it has; an atexit release covers a window closed mid-drag. A single
 * click or pad step needs neither: it persists at once, as before. */
void  sl_master_volume_hold(void);
void  sl_master_volume_release(void);
int   sl_master_volume_holding(void);

/* The gain itself, as a pure function over a sample block, because the scaling
 * rule is the part a test has to pin: `count` s16 samples (both channels, as
 * they arrive interleaved) are read from src, scaled by pct and written to
 * dst. dst may be src. pct outside the row's range is clamped. */
void sl_audio_master_apply(short *dst, const short *src, unsigned int count, int pct);

/* WHAT ACTUALLY REACHED THE DEVICE, as opposed to what the game produced,
 * which is what sl_audio_report's older figures measure. Interface rather than
 * scaffolding for the same reason the AI queue counters are: with an output
 * gain in the path, "the game produced audio" and "the host was given audio"
 * are different claims, and a run archive has to be able to tell a silent
 * master from a silent game. `last_peak` is the most recent block's output
 * peak, so a caller can see a changed gain take effect on one block. Any
 * pointer may be NULL.
 *
 * WHAT IS COUNTED: the blocks SDL ACCEPTED, after the byte order and the
 * gain. A block SDL refused is not counted (it will never be played) though
 * the refusal is, in HOSTQUEUE's qfail; neither is the silence
 * SL_AUDIO_PRIME queues, which is not game audio and carries no gain. These
 * peaks are maxima over a whole run, so the ratio of the output peak to the
 * submit-side peak is NOT the gain that was applied - the percent can change
 * mid-run and the two maxima can come from different blocks. */
void sl_audio_out_stats(int *peak, int *last_peak,
                        unsigned long long *nonzero, unsigned long long *samples);

/* THE DEVICE SINK, behind a pointer for exactly the reason
 * sl_audio_resolve_device takes the name function: the REFUSAL path decides
 * whether a block counts as given to the device, and SDL_QueueAudio cannot be
 * made to refuse on demand, so without a seam that coupling is untestable and
 * would be asserted by reading the source. Unset - which is production, always
 * - the queue call is SDL_QueueAudio itself, so the tested code is the shipped
 * code. A sink returns 1 when it took the bytes and 0 when it refused, the
 * same two outcomes the SDL call has. */
typedef int (*sl_audio_sink_fn)(const void *bytes, unsigned int len);
void sl_audio_set_sink(sl_audio_sink_fn fn);   /* NULL restores SDL_QueueAudio */

/* THE DEVICE QUEUE DEPTH, behind a pointer for the same reason the sink is,
 * and it is the other half of the same seam: the sink is where bytes LEAVE
 * this file and this is where their fate is READ BACK. Production routes every
 * SDL_GetQueuedAudioSize call through it, so with both installed a caller can
 * drive the shipped submit path against a DEVICE whose drain rate and stalls
 * it commands, on a clock it commands, instead of against whatever the host's
 * hardware happens to do in real time. Unset - which is production, always -
 * the call is SDL_GetQueuedAudioSize itself.
 *
 * The two must agree: a caller that installs one and not the other is reading
 * one queue and writing another, and the figures mean nothing. Bytes are in
 * the format the device was OPENED with, which is what the latency arithmetic
 * in this file divides by its own byte rate. */
typedef unsigned int (*sl_audio_queue_size_fn)(void);
void sl_audio_set_queue_size_fn(sl_audio_queue_size_fn fn);  /* NULL restores SDL */

/* THE MONOTONIC CLOCK, behind a pointer for the third time and for the same
 * reason the sink and the queue-size reader are: every timing field this file
 * reports is a difference of two readings of it, and a fixture that commands
 * the device's drain on a virtual clock while this file reads the real one
 * measures two different runs. With all three installed a caller drives the
 * shipped submit path end to end on a clock it owns, which is what makes an
 * inter-submit gap an assertion rather than a hope.
 *
 * Unset - which is production, always - the reading is CLOCK_MONOTONIC. Seconds
 * since an arbitrary origin; only differences are used, and the origin is
 * subtracted out at the first submit. A seam that goes backwards is not
 * detected and is not defended against: a monotonic clock is the contract.
 *
 * It is REPORTED, in AUDIOEVSUM's clock= field, because a fixture's figures
 * must not be mistakable for a measurement of a real device. */
typedef double (*sl_audio_clock_fn)(void);
void sl_audio_set_clock_fn(sl_audio_clock_fn fn);    /* NULL restores the OS */

/* ---- THE PER-SUBMIT EXCURSION RECORD (AUDIOEV / AUDIOEVSUM) --------------
 *
 * WHAT IT IS FOR. AUDIOLAT samples once a second. Measured on a 335 s recorded
 * session, the host queue went under one device period on 394 submits and empty
 * on 8, and the 1 Hz line could say only that the cumulative counters had
 * moved somewhere inside each second - not when a run of thin submits started,
 * how long it lasted, or whether the producer or the device was responsible.
 *
 * A per-submit line answers all of that and cannot ship. The arithmetic, on
 * that same session: 9998 sampled submits over 334.0 s of wall is 29.93 a
 * second, so 107748 an hour; a line carrying even the minimum needed fields -
 * wall, ordinal, the two depths, the gap, the block duration and the
 * correction - is about 125 bytes, which is 13.5 MB an hour. No run archive
 * can carry that, and a cap applied to a per-submit line would throw away the
 * end of every long session.
 *
 * So the unit reported is an EPISODE: a run of consecutive submits that each
 * tripped at least one trigger, collapsed to one line carrying the window's
 * extremes and per-trigger counts. On that session's shape - 394 thin submits
 * in one early cluster - that is a handful of lines rather than 107748.
 *
 * THE TRIGGERS, each named in the line so a reader never has to infer which
 * fired:
 *   empty   the queue was empty when this code looked (q_pre == 0)
 *   low     under one device period was left in reserve (0 < q_pre < period)
 *   deep    q_pre above the deep threshold - a standing delay, not a dropout
 *   gap     the wall gap since the previous submit exceeded the gap threshold:
 *           the PRODUCER did not come back in time, which is the one cause the
 *           queue depth alone cannot distinguish from a fast device
 *   qfail   the device refused the block outright
 *   sat     the rate correction was at its ppm limit on this block
 *   floor   the low-reserve guard acted on this block
 *
 * sat and floor are RECORDED ONLY: they are counted on every line but never
 * open an episode, because the loop sitting at its limit is the loop working
 * and would spend the whole line budget. See the note above g_ev_opens.
 *
 * qfail, sat and floor are DELTAS of counters that also run during the boot
 * phase, so their baselines are seeded at the first audible submit and that
 * submit reports all three as zero. Without the seeding it would carry
 * everything that happened while the level loaded, and qfail opens an episode.
 *
 * WHAT THESE ARE NOT. Every one is a SAMPLE taken at a submit, on the same
 * terms as the HOSTQUEUE census: the device drains on its own thread in
 * between, the period already inside it may have covered any of them, and a
 * gap between two samples is invisible here. NONE of them is a count of
 * audible glitches, crackle, batching or desync, and no number of them
 * establishes that anything was heard. They say where to look.
 *
 * THE BOUNDARY: the audible phase only, exactly as the HOSTQUEUE census is
 * bounded, and for the measured reason given there - the boot phase can hold
 * the queue deliberately shallow and a shallow queue of silence is an alarm
 * raised by arithmetic. HOSTPREROLL covers the boot phase instead. The line
 * carries BOTH denominators (submits= and observed=) so a zero cannot be read
 * as "nothing happened" when it means "nothing was measured".
 *
 * VOLUME IS CAPPED BY CONSTRUCTION, not by an expectation about the material:
 * at most SL_AUDIO_EV_MAX episodes (default 256) are ever printed for a whole
 * run, each one line; episodes past the cap are counted in AUDIOEVSUM's
 * suppressed= and print nothing. One line is under 512 bytes - MEASURED at 430
 * for the widest episode line, 457 for the summary, 262 for AUDIODRAIN and 215
 * for HOSTGAPHOLD, over every line all 50 arms of the fixture gate emitted
 * (584-585 of them; the total moves by an episode or two between runs because
 * the real-device arms are timed, which is why the ASSERTION is the width and
 * not the count), identically on x64 and x86; and the gate asserts the 512
 * rather than trusting it, over all four families and off every arm's captured
 * stderr - so the whole
 * worst case is 259 * 512 = 132608 B, about 130 KiB: 256 episodes, the summary,
 * and one line each from the two run-wide reports. That is a bound on the
 * RUN: the worst case for any one hour is the same number and it cannot recur
 * in the next hour, which is the property a per-rate budget does not have.
 * AUDIOEVSUM reports the bytes it actually wrote, so the bound is checkable
 * from any archive.
 *
 * NOTHING IS PRINTED WITHOUT A DEVICE. Both the per-submit sampling and the
 * summary sit inside the device path, so headless trace replay and the health
 * runs emit not one byte of this - the same boundary HOSTQUEUE has, and what
 * keeps replay output unchanged.
 *
 * THE SCHEMA. One AUDIOEV line per episode:
 *
 *   AUDIOEV #N kind=<first trigger that opened it>
 *     from_wall=/to_wall=/span=      seconds since the first audible submit
 *     from_ord=/to_ord=/submits=     submit ordinals (sl_ai_submits), inclusive
 *     q_pre_min=/q_pre_max=          device queue BEFORE the block, B and s
 *     q_post_min=/q_post_max=        ...and after it reached the device
 *     gap_max=/gap_max_ord=/gap_max_wall=   the worst inter-submit wall gap in
 *                                    the episode, and the submit it ended at
 *     gap_mean=                      mean gap over the episode's submits
 *     blk_min=/blk_max=              block audio duration, seconds of PCM
 *     ppm_min=/ppm_max=              the correction in force across it
 *     n_empty=/n_low=/n_deep=/n_gap=/n_qfail=/n_sat=/n_floor=
 *                                    submits in the episode that tripped each
 *     open=                          1 if the run ended inside this episode
 *     continued=                     1 if it was split at the span cap
 *
 * and one unconditional AUDIOEVSUM at the end, whose field names say what they
 * count. thr_* are the thresholds in force, so a reader can tell a quiet run
 * from a run with the triggers set too loose.
 *
 * THE DRAIN-SERVICE ATTRIBUTION, one more unconditional line beside it:
 *
 *   AUDIODRAIN observed=/drains=/span=/window=/per_submit=
 *                                    the denominators: audible-phase submits
 *                                    this record looked at, the drain
 *                                    service's run total, its count over those
 *                                    submits, the wall span they covered, and
 *                                    the mean services per submit
 *     svc_mean=                      WALL SECONDS PER SERVICE over that
 *                                    window, measured from the run
 *     svc_max=/svc_max_ord=/svc_max_wall=/svc_max_gap=/svc_max_drains=
 *                                    the worst wall seconds per service across
 *                                    one submit, where it happened, the gap it
 *                                    came from and the services it was divided
 *                                    by
 *     svc_ratio=                     svc_max / svc_mean
 *     gap_worst=/gap_worst_ord=/gap_worst_drains=
 *                                    the run's worst inter-submit gap and how
 *                                    many services ran across it
 *
 * WHY IT IS WORTH A LINE, AND WHY THE UNIT IS TIME AND NOT A COUNT. An
 * inter-submit gap says the device went hungry; it cannot say whether the
 * producer RAN. The drain service runs once per vertical retrace on the same
 * thread that produces and submits the game's audio, so the two are readings
 * of one thread's progress - but a frame that blocks takes BOTH away together,
 * and the submit that ends a blocked frame therefore carries a long gap and an
 * ordinary service count, because the retraces that should have happened never
 * did. A count discriminates nothing. Wall seconds per service does: it is one
 * VI period in ordinary running and the whole stall divided by the services
 * that bracket it when the thread was blocked, so svc_ratio separates "the
 * producer ran and had nothing to hand over" from "the producer was not
 * running" without needing to know the VI rate.
 *
 * ZEROS CARRY THEIR DENOMINATOR: svc_max=0 with span= large is a measurement,
 * and the same zero with span=0 means the service was never observed across
 * two audible submits and nothing here was measured - which the run also says
 * in words rather than leaving to a reader's arithmetic.
 *
 * NEITHER LINE IS EVIDENCE ABOUT WHAT WAS HEARD. A blocked frame is a reason
 * the device could run dry; it is not a count of audible glitches, and no
 * figure here establishes that anything was heard. See the paragraph above on
 * what these counters are not. */
void sl_audio_excursion_stats(unsigned long long *observed,
                              unsigned long long *episodes,
                              unsigned long long *emitted,
                              unsigned long long *suppressed);

/* ---- THE PER-WINDOW TRANSPORT RECORD (AUDIOWIN / AUDIOWINSUM) ------------
 *
 * WHAT IT ADDS THAT NOTHING ELSE HERE CARRIES. A queue that grows has three
 * candidate causes - the game produced faster than real time, the drain side
 * took slower than real time, or the producer stopped - and the archive has to
 * name one. AUDIOLAT carries the cumulative quantities a reader can difference,
 * but it samples the queue ONCE a second, so one second's derived consumption
 * carries up to a whole device period of phase error (0.0464 s on the measured
 * host: 4.6 per cent of that window). AUDIOEV resolves the producer side
 * exactly but only inside an EPISODE. AUDIOEVSUM, AUDIODRAIN, HOSTRATE and
 * HOSTQUEUE are run totals at exit, and a run total cannot place a 7 s burst
 * inside a 319 s session. So this record's unit is a WINDOW of wall clock and
 * its fields are the ones a cumulative difference cannot produce: a min, a max,
 * a percentile, a longest run, and a rate measured between two submits.
 *
 * HOW CONSUMPTION IS MEASURED. Between two consecutive submits nothing adds to
 * the device queue - this device is queue-driven with no callback and the submit
 * path is the only writer - so the previous submit's q_post and this one's
 * q_pre bracket an interval in which only draining can have happened, and their
 * difference IS the bytes the drain side took. Summed over a window that is an
 * exact measurement, independent of the rate correction, the gain and the block
 * size. (The bytes going IN are counted at the sink for the same reason: see
 * AUDIOLAT's devq field.)
 *
 * WHAT "THE DRAIN SIDE" MEANS, and it is narrower than it looks. The figure
 * says what drained SDL's queue. SDL drains it on its own audio thread into the
 * platform mixer, so a low consumption rate covers the endpoint clock, the
 * mixer engine AND that thread being descheduled or starved - by CPU
 * contention, a long DPC, anything. `attrib=drain` names the SIDE of the
 * transport and nothing finer; it is NOT a hardware clock claim. The one
 * discriminator inside that side is `nodrain_max`, the longest run of
 * consecutive inter-submit intervals in which the queue did not fall at all: a
 * device taking whole periods skips about one interval in every period/block of
 * them even when it is keeping up, so `nodrain_exp` prints the run length that
 * shape alone produces and a run far above it is a drain that STOPPED rather
 * than one that is uniformly slow. Which component stopped is still not named.
 *
 * THE DRAIN SIDE IS JUDGED ONLY WHERE IT WAS FED, and this is the one part of
 * the derivation that is not a plain ratio. Nothing adds to the queue between
 * two submits, so the queue falls monotonically across an interval and a
 * q_pre above zero at the end of one proves the queue was above zero for all
 * of it: what the drain side took over that interval is its own. An interval
 * that ends at zero only shows the queue ran out inside it, which is the
 * producer's shortfall. fed_s= is the wall time of the fed intervals,
 * fed_runs= how many contiguous stretches they form, and cons_fed_rate= the
 * consumption rate over exactly those. The verdict and the summary's sentence use it, while
 * cons= and cons_rate= remain the whole-window figures the printed queue
 * identity needs. Production is NOT restricted this way: audio the game failed
 * to produce is missing from the whole span, which is what prod_rate has to
 * show. A window with no fed interval reports `unmeasured` rather than
 * `neither`, since there the consumption rate is an absence of measurement and
 * not an acquittal.
 *
 * THE TOLERANCES ARE ON THE LINE, so the verdict is re-derivable:
 * tol_prod = (the window's longest block) / span, the arrival phase of the
 * blocks at the two edges; tol_cons = fed_runs * (one device period) / fed_s,
 * the drain phase at the edges of each fed stretch - inside a stretch the
 * endpoint readings are shared and telescope away, so a window whose fed set
 * is in one piece, which is every window of an ordinary session, carries the
 * one-period figure. CONSEQUENCE, stated because it is a real cost: a window
 * or a run whose queue repeatedly dips under a period has a WIDER tolerance
 * and resolves a small drift less well, so fed_runs= and run_fed_runs= are
 * printed for a reader to weigh. CONSEQUENCE, stated because a case could otherwise
 * assume otherwise: at the default 10 s window tol_cons is about 0.5 per cent,
 * so an ordinary host clock mismatch of a tenth of a per cent reads as
 * `attrib=neither` on EVERY window and has to be read off AUDIOWINSUM's
 * run-wide rates, whose tolerance is the same period over the whole run
 * (0.015 per cent on 300 s). The per-window line is for bursts; the summary
 * line is for drift.
 *
 * VOLUME IS CAPPED BY CONSTRUCTION: at most SL_AUDIO_WIN_MAX lines (default
 * 256) for a whole run, each one line, the rest counted in the summary's
 * suppressed=. At the default window that is 42 minutes before suppression
 * begins, and the summary keeps measuring the whole run either way. One line is
 * under 640 B; the host-queue gate asserts that width over every arm's stderr
 * rather than trusting it, so the worst case for a run is 257 * 640 = 164480 B,
 * about 161 KiB, beside the excursion record's own 130 KiB. The widest line the
 * fixture has produced is 567 B, so the figure is a budget with headroom and
 * not a measurement renamed.
 *
 * NOTHING IS PRINTED WITHOUT A DEVICE, and nothing outside the audible phase -
 * the same two boundaries the census and the excursion record have, for the
 * reasons given there. Headless trace replay emits not one byte of this.
 *
 *   AUDIOWIN #N  from_wall=/to_wall=/span=     seconds since the first audible
 *                                              submit
 *     from_ord=/to_ord=/submits=               submit ordinals, inclusive
 *     prod=/prod_rate=                         PCM the GAME produced in the
 *                                              window, s and s per s of wall
 *     cons=/cons_rate=                         what the DRAIN SIDE took over
 *                                              the whole window, the same two
 *                                              units; the identity's figure
 *     fed_s=/fed_runs=/cons_fed_rate=          the wall time in which the queue
 *                                              never ran dry, how many
 *                                              contiguous stretches it formed,
 *                                              and the drain side's rate over
 *                                              it: the VERDICT's figure
 *     corr=                                    bytes-in minus PCM produced: the
 *                                              rate correction's own
 *                                              contribution over the window
 *     dq=                                      the queue's change, so
 *                                              dq = corr + prod - cons is
 *                                              checkable on the line
 *     q_from=/q_to=/q_min=/q_max=              the queue across the window
 *     gap_mean=/gap_p50=/gap_p90=/gap_p99=/gap_max=   inter-submit wall gaps
 *     gaps=/gaps_over=                         how many were retained for the
 *                                              percentiles, and how many did
 *                                              not fit
 *     nodrain_max=/nodrain_s=/nodrain_exp=     the zero-drain run, and the
 *                                              length the sawtooth alone gives
 *     drains=/svc_mean=                        producer retraces in the window,
 *                                              and wall seconds per service
 *     ppm_min=/ppm_max=/n_floor=               what the rate loop did
 *     tol_prod=/tol_cons=                      the thresholds the verdict used
 *     attrib=                                  producer | drain | both |
 *                                              neither | unmeasured
 *     open=                                    1 if the run ended inside it
 *
 * and one unconditional AUDIOWINSUM, whose run_* fields are the same
 * quantities over the whole run and whose n_* fields count the windows that
 * reached each verdict - so a uniform drift (every window `neither`, run rate
 * off) reads differently from two bursts (a few windows `drain`, run rate near
 * unity).
 *
 * THE SUMMARY USES THE SAME FED SPAN, in words and not only in the per-window
 * verdict, and it does so because the fixture caught its absence: a commanded
 * 510 ms producer stall named the producer on the window that held it while
 * the summary sentence said the drain side, because a stall that empties the
 * queue drags the whole-span consumption figure down with it. run_fed_s=,
 * run_fed_runs=, run_cons_fed= and run_cons_fed_rate= are the run's fed
 * figures - the span, its stretch count, the seconds consumed in it and the
 * ratio of the two - run_q_min=
 * is its low-water mark, and a fourth sentence - printed beside whichever
 * attribution applied, so the three stay mutually exclusive - reports how many
 * seconds were excluded whenever any were. Two alternatives tried first are
 * recorded because both look equivalent and neither is: excluding a whole
 * WINDOW whose queue reached zero silences the drain side for any run that
 * merely started dry, and a real session does start dry (an empty queue seven
 * and eight times during start-up and the load in the two v0.6.1 captures);
 * and setting the fed floor at one byte rather than one period left the
 * commanded 510 ms stall reading `both`, because the thin intervals after it
 * carried one device period of the device's idling into a figure that is
 * supposed to describe the drain side alone.
 *
 * NEITHER LINE IS EVIDENCE ABOUT WHAT WAS HEARD. A window in which the drain
 * side fell behind is a reason the delay grew; it is not a count of audible
 * glitches, and no figure here establishes that anything was heard. */
void sl_audio_window_stats(unsigned long long *windows,
                           unsigned long long *emitted,
                           unsigned long long *suppressed,
                           unsigned long long *observed,
                           unsigned long long *verdicts);   /* [5], see below */
/* The verdict array's order, fixed so a caller can index it: 0 neither,
 * 1 producer, 2 drain, 3 both, 4 unmeasured. */

/* The run-wide rates and their tolerances, for a caller that has to assert the
 * attribution against a transport it COMMANDED rather than re-parse the line it
 * printed. Latched like the rate loop's figures: readable after shutdown. */
void sl_audio_window_rates(double *span, double *prod_rate, double *cons_rate,
                           double *tol_prod, double *tol_cons);

/* The device format as the device GRANTED it, for a caller that has to model
 * the far side of the transport: a fake device has to drain at the rate this
 * file divides by, and a target expressed in device periods has to know what
 * one is. Zero everywhere when no device is open. Any pointer may be NULL. */
void sl_audio_device_format(unsigned int *freq, unsigned int *chans,
                            unsigned int *bytes_per_sample,
                            unsigned int *period_bytes);

/* ---- THE HOST PLAYBACK RATE CORRECTION ----------------------------------
 *
 * The one thing in this file that changes the NUMBER of samples handed to the
 * device, and the whole of what makes a standing host queue a chosen depth
 * rather than an accident of which clock ran faster. The simulation, the PCM
 * the game produces, the SL_AUDIO_DUMP recording and the AI model are all
 * upstream of it and none of them can see it. See sl_audio.c for the measured
 * justification of the target, the bound and the slew limit.
 *
 * The resampler as a STATEFUL STREAM TRANSFORM - not a pure function: it
 * carries a sample FIFO and a fractional read position in file-scope state
 * across calls, which is exactly what lets consecutive blocks join without a
 * seam. A caller cannot treat two calls as independent, and a test that drives
 * it directly must reset it between unrelated streams. What a test has to pin
 * is that an integer ratio is an exact identity and a fractional one is smooth:
 * `in_frames` stereo s16 frames are read, output frames are written to `out`
 * (at most `out_cap` frames), and the return value is how many were written.
 * `ratio` is output frames per input frame. State carries BETWEEN calls, so
 * consecutive calls are one continuous stream with no seam at a block
 * boundary; sl_audio_rate_reset starts a new stream. */
unsigned int sl_audio_rate_run(const short *in, unsigned int in_frames,
                               short *out, unsigned int out_cap, double ratio);
void sl_audio_rate_reset(void);

/* The correction in force, as parts per million away from unity (negative
 * removes frames), and the queue depth it is steering towards in seconds.
 *
 * BOTH ARE GATED ON THE CORRECTION BEING ENABLED, not on a device being open,
 * and both are LATCHED: after sl_audio_shutdown they keep returning the last
 * values the loop held, because a run's report is read after the device has
 * gone. They read zero when the correction is disabled, and the target also
 * reads zero before the first submit, which is when it is derived from the
 * device period. A caller that needs "is there a device" must ask
 * sl_audio_active. */
double sl_audio_rate_applied_ppm(void);
double sl_audio_rate_target_seconds(void);

/* WHAT THE DEVICE STILL HOLDS, in bytes of the format it was OPENED with -
 * the same reading every latency figure in this file divides by its own byte
 * rate, and the same reading the queue-size seam supplies when one is
 * installed. Measurement interface, so an external monitor reads the same
 * number the log reports instead of a second one.
 *
 * Zero only when there is NO device AND no queue-size seam. With a seam
 * installed it returns the seam's reading whether or not a device was ever
 * opened - that is deliberate, and it is what lets a fixture drive this
 * accessor and the production statistics off one model.
 *
 * A LOWER BOUND ON LATENCY, not the latency: it is what SDL still holds, and
 * the endpoint's own buffers are past it and are not visible here. */
unsigned int sl_audio_queue_bytes(void);

/* The census the per-submit sampling keeps, for a caller that needs it per
 * WINDOW rather than as a run total: the printed HOSTQUEUE figures are
 * cumulative, so a window's count is the difference of two readings. The
 * names say exactly what is counted and no more - empty_at_submit is "the
 * queue was empty when this code looked", below_period is "less than one
 * device buffer was left in reserve", and neither is a count of audible
 * glitches. Any pointer may be NULL. */
void sl_audio_queue_census_stats(unsigned long long *empty_at_submit,
                                 unsigned long long *below_period,
                                 unsigned long long *sampled,
                                 unsigned long long *qfail);

/* THE START-UP PRE-ROLL's state, for a monitor that reports it and for a
 * FIXTURE THAT HAS TO MODEL IT. Returns 1 while the device is still held
 * paused with the reserve filling, 0 once it has been started or if the
 * pre-roll was never armed. Any pointer may be NULL.
 *
 * A fixture that drives the queue through the two seams above MUST consult
 * this: a paused SDL queue device consumes nothing, so a model that keeps
 * draining while this returns 1 is not modelling the transport under test -
 * it would show the pre-roll as having no effect, which is a wrong answer
 * rather than a failed assertion.
 *
 * `why` is the exit the pre-roll took, as a literal; it is the one thing a
 * caller cannot reconstruct from the numbers, because reaching the threshold
 * and running into the first audible sample leave the same depth behind. */
int sl_audio_preroll_state(unsigned int *threshold_bytes,
                           unsigned long long *held_submits,
                           unsigned int *started_at_bytes,
                           const char **why);

/* ---- THE POST-GAP DEVICE HOLD, state -----------------------------------
 *
 * ON FOR LARGE GAPS BY DEFAULT, with a one-second ceiling. Set
 * SL_AUDIO_GAP_HOLD=0 to disable it or name another ceiling in seconds. The
 * mechanism and its limits are in sl_audio.c above sl_audio_gap_hold_tick;
 * HOSTGAPHOLD reports it once per run
 * whether it was armed or not, so "off" is distinguishable from "armed and
 * never fired".
 *
 * SL_AUDIO_GAP_HOLD_MIN NARROWS IT BY GAP SIZE; the default is 0.25 seconds
 * and 0 removes that restriction. It names a second, larger minimum on
 * the producer gap, so only a gap at least that long arms the hold. The two
 * measured gap populations it separates, and why a size rather than a stage
 * test, are in sl_audio.c above the floor's declaration. HOSTGAPHOLD carries
 * min_gap= and floor_skips=: the second is why holds=0 under a floor is a
 * refusal rather than a run where nothing emptied the queue, which the count
 * alone cannot say.
 *
 * Returns 1 while the device is paused BY THIS mechanism, which is a different
 * hold from the start-up pre-roll's and is reported separately on purpose: the
 * two act at different points for different reasons and a single predicate
 * would make a gate case unable to say which one it had caught. Any pointer
 * may be NULL.
 *
 * A FIXTURE THAT MODELS THE DEVICE MUST CONSULT THIS AS WELL AS
 * sl_audio_preroll_state, for the reason given there: a paused SDL queue
 * device consumes nothing, so a model that keeps draining while either of them
 * returns 1 is measuring a transport that is not the one under test, and it
 * would report this hold as having no effect - a wrong answer rather than a
 * failed assertion. */
int sl_audio_hold_state(unsigned long long *holds,
                        unsigned long long *held_submits,
                        double *held_seconds,
                        const char **why);

/* Hand over len bytes of stereo s16 PCM at buf. No-op with no device. */
int sl_audio_submit(void *buf, unsigned int len);

/* 1 when a device is actually open and consuming. */
int sl_audio_active(void);

/* Measurement: peak/RMS/non-zero counts over everything submitted so far.
 * Printed at exit, because "callbacks serviced" says nothing about whether the
 * samples were anything but zeros. */
void sl_audio_report(void);

void sl_audio_shutdown(void);

#endif /* SL_AUDIO_H */
