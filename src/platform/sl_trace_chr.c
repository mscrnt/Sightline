/*
 * Opt-in capture of the exact bytes each character's state hash is taken over.
 *
 * WHAT IT IS FOR. A native state capture (SL_TRACE_OUT) stores one 8-byte
 * SHA-1 prefix per character per tick, so when a live session and its replay
 * disagree it can say WHICH character and WHEN, never which field. The bytes
 * the hash is taken over are packed in sl_entity_hash (src/native/
 * sl_state_reader.c) in a fixed order; this file writes those same bytes, for
 * a bounded set of characters over a bounded tick interval, so two captures
 * can be compared field by field with tools/windows/chrblob.py.
 *
 * WHAT IT DOES NOT DO. It never changes the bytes that are hashed, the hash,
 * the trace record format or anything the simulation reads: the caller hands
 * over a read-only view of the packed buffer after it is complete and before
 * it is hashed.
 *
 * SELECTION, all three variables required, any malformed one disables the
 * capture with one stderr line (a diagnostic never stops a session):
 *   SL_TRACE_CHR_OUT=<file>        where the capture is written
 *   SL_TRACE_CHR_TICKS=<a>-<b>     inclusive tick interval, b - a < 7200
 *   SL_TRACE_CHR=<n>[,<n>...]      1..8 chrnums, each 0..65535
 *
 * CAPS. At most SL_TC_MAX_RECORDS records are written; the capture stops at
 * the cap with one stderr line, so a mistaken interval cannot grow without
 * bound. Every record is flushed, so a session that ends abruptly leaves at
 * most one partial trailing record, which the decoder rejects by length.
 *
 * FILE FORMAT, big-endian:
 *   header 16 B   "SLCB", u16 version (1), u16 state schema (13),
 *                 u16 blob layout (1), u16 blob length (125), u32 zero
 *   record        u32 tick, u32 frame counter, u16 chrnum, u16 slot,
 *                 then <blob length> bytes exactly as sl_entity_hash packed
 *                 them
 * Layout 1 is the field sequence of sl_entity_hash for state schema 13; the
 * decoder carries the matching table and refuses any other layout or length.
 *
 * COST WHEN OFF: the first call parses the environment once; every later call
 * is one test of a static flag.
 *
 * FIRST-DIFFERENCE PROBE (optional, needs the capture above to be on):
 *   SL_TRACE_CHR_PROBE=<file>      a second file, same ticks and chrnums
 * The blob holds only what is hashed, so when a live session and its replay
 * first disagree in a hashed field the value that fed it is not in either
 * file. The probe records, at the same instant (the end-of-tick state
 * capture), raw values the hashed ones are computed from: per tick one PLAYER
 * record (the applied view angles) and per selected chr one CHR record (the
 * root position the next tick copies into prevpos, the rest of the root's
 * runtime data, and whether the weapon sound slots are occupied). Payload
 * layouts are fixed and named by tools/windows/chrprobe.py; the writer only
 * frames and length-checks them. Nothing here or in the packing reads through
 * a pointer it then stores, and no pointer value is written.
 *
 * PROBE FILE FORMAT, big-endian:
 *   header 16 B   "SLCP", u16 version (1), u16 state schema (13),
 *                 u16 player payload length, u16 chr payload length, u32 zero
 *   record        u32 tick, u32 frame counter, u16 id (0xFFFF = player, else
 *                 chrnum), u16 slot (0xFFFF for the player), then the payload
 * Its own SL_TC_MAX_RECORDS cap; a probe that cannot be opened or written is
 * switched off with one stderr line and the blob capture carries on.
 *
 * AUDIO-SERVICE TIMELINE (optional, needs the capture above to be on):
 *   SL_TRACE_CHR_AUDIO=<file>      one record per audio service in the ticks
 * A chr's weapon sound slot returns to NULL only when the sound player frees
 * its state, inside an audio frame (snd.c sndUnlinkClearSound), so a slot can
 * release on a different tick live and on replay without any game input
 * differing. This records where the audio frames fell: per service, at the
 * live retrace, the replay cadence and the wheel fill, the state-capture tick
 * it belongs to, whether a notification was attempted and accepted where the
 * service site decides that itself, whether an audio frame was produced, and
 * the modelled DAC queue and AI counters after it. The records are packed by
 * the service sites (src/platform/sl_ultra_shim.c, sl_tca_emit) from values
 * those sites already hold; nothing is called that the service did not call.
 *
 * AUDIO FILE FORMAT, big-endian:
 *   header 16 B   "SLCA", u16 version (1), u16 state schema (13),
 *                 u16 record length (32), u16 zero, u32 zero
 *   record 32 B   u32 tick, u32 ordinal (every service seen, from 0),
 *                 u32 site counter, u32 audio frame count after,
 *                 u32 DAC queue head bytes, u32 AI submits, u32 AI underruns,
 *                 u8 site, u8 flags, u8 DAC queue depth, u8 frames produced
 * Decoded by tools/windows/chraudio.py, which names the sites and flags. Its
 * own SL_TC_MAX_RECORDS cap and one-line failure, as for the probe.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SL_TC_VERSION      1u
#define SL_TC_SCHEMA       13u
#define SL_TC_LAYOUT       1u
#define SL_TC_BLOB_LEN     125u
#define SL_TC_MAX_CHRS     8
#define SL_TC_MAX_SPAN     7200u
#define SL_TC_MAX_RECORDS  65536ul

static int sl_tc_state;            /* 0 unparsed, 1 off, 2 on, 3 stopped */
static FILE *sl_tc_f;
static unsigned long sl_tc_lo, sl_tc_hi;
static unsigned sl_tc_chrs[SL_TC_MAX_CHRS];
static int sl_tc_nchrs;
static unsigned long sl_tc_records;

#define SL_TP_VERSION      1u
#define SL_TP_PLAYER_LEN   60u      /* 15 big-endian words, chrprobe.py PLAYER1 */
#define SL_TP_CHR_LEN      120u     /* 30 big-endian words, chrprobe.py CHR1 */
static FILE *sl_tp_f;               /* NULL: probe off or stopped */
static unsigned long sl_tp_records;

#define SL_TA_VERSION      1u
#define SL_TA_RECLEN       32u
static FILE *sl_ta_f;               /* NULL: audio timeline off or stopped */
static unsigned long sl_ta_records;

static void sl_tc_w16(unsigned char *p, unsigned v)
{ p[0] = (unsigned char) (v >> 8); p[1] = (unsigned char) v; }
static void sl_tc_w32(unsigned char *p, unsigned long v)
{ sl_tc_w16(p, (unsigned) (v >> 16) & 0xFFFFu); sl_tc_w16(p + 2, (unsigned) v & 0xFFFFu); }

/* A decimal number of 1..10 digits and nothing else, bounded by max. The bound
 * is tested BEFORE each multiply-add: unsigned long is 32 bits on both Windows
 * targets, so testing after it lets 4294967296 wrap to 0 and pass. */
static int sl_tc_num(const char *s, size_t n, unsigned long max, unsigned long *out)
{
    unsigned long v = 0, d;
    size_t i;
    if (n == 0 || n > 10)
        return 0;
    for (i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return 0;
        d = (unsigned long) (s[i] - '0');
        if (v > (max - d) / 10ul)
            return 0;
        v = v * 10ul + d;
    }
    *out = v;
    return 1;
}

static void sl_tc_off(const char *why)
{
    fprintf(stderr, "sightline native: chr state blob capture DISABLED - %s\n", why);
    sl_tc_state = 1;
}

static void sl_tp_stop(const char *why)
{
    fprintf(stderr, "sightline native: chr probe %s\n", why);
    if (sl_tp_f != NULL)
        fclose(sl_tp_f);
    sl_tp_f = NULL;
}

/* Opened only once the blob capture itself is on, so the probe shares its
 * validated tick interval and chr selection and never runs alone. */
static void sl_tp_open(void)
{
    const char *probe = getenv("SL_TRACE_CHR_PROBE");
    unsigned char head[16];

    if (probe == NULL)
        return;
    if (*probe == '\0') {
        fprintf(stderr, "sightline native: chr probe DISABLED - SL_TRACE_CHR_PROBE is empty\n");
        return;
    }
    sl_tp_f = fopen(probe, "wb");
    if (sl_tp_f == NULL) {
        fprintf(stderr, "sightline native: chr probe DISABLED - SL_TRACE_CHR_PROBE could not be opened\n");
        return;
    }
    memcpy(head, "SLCP", 4);
    sl_tc_w16(head + 4, SL_TP_VERSION);
    sl_tc_w16(head + 6, SL_TC_SCHEMA);
    sl_tc_w16(head + 8, SL_TP_PLAYER_LEN);
    sl_tc_w16(head + 10, SL_TP_CHR_LEN);
    sl_tc_w32(head + 12, 0ul);
    if (fwrite(head, 1, sizeof head, sl_tp_f) != sizeof head || fflush(sl_tp_f) != 0) {
        sl_tp_stop("DISABLED - the SL_TRACE_CHR_PROBE header could not be written");
        return;
    }
    fprintf(stderr, "sightline native: chr probe -> %s (same ticks and chrs, player + chr records)\n",
            probe);
}

static void sl_ta_stop(const char *why)
{
    fprintf(stderr, "sightline native: chr audio timeline %s\n", why);
    if (sl_ta_f != NULL)
        fclose(sl_ta_f);
    sl_ta_f = NULL;
}

/* Opened only once the blob capture itself is on, like the probe. */
static void sl_ta_open(void)
{
    const char *path = getenv("SL_TRACE_CHR_AUDIO");
    unsigned char head[16];

    if (path == NULL)
        return;
    if (*path == '\0') {
        fprintf(stderr, "sightline native: chr audio timeline DISABLED - SL_TRACE_CHR_AUDIO is empty\n");
        return;
    }
    sl_ta_f = fopen(path, "wb");
    if (sl_ta_f == NULL) {
        fprintf(stderr, "sightline native: chr audio timeline DISABLED - SL_TRACE_CHR_AUDIO could not be opened\n");
        return;
    }
    memcpy(head, "SLCA", 4);
    sl_tc_w16(head + 4, SL_TA_VERSION);
    sl_tc_w16(head + 6, SL_TC_SCHEMA);
    sl_tc_w16(head + 8, SL_TA_RECLEN);
    sl_tc_w16(head + 10, 0u);
    sl_tc_w32(head + 12, 0ul);
    if (fwrite(head, 1, sizeof head, sl_ta_f) != sizeof head || fflush(sl_ta_f) != 0) {
        sl_ta_stop("DISABLED - the SL_TRACE_CHR_AUDIO header could not be written");
        return;
    }
    fprintf(stderr, "sightline native: chr audio timeline -> %s (same ticks)\n", path);
}

static void sl_tc_parse(void)
{
    const char *out = getenv("SL_TRACE_CHR_OUT");
    const char *ticks = getenv("SL_TRACE_CHR_TICKS");
    const char *chrs = getenv("SL_TRACE_CHR");
    const char *dash, *p;
    unsigned long v;
    unsigned char head[16];

    sl_tc_state = 1;
    if (out == NULL && ticks == NULL && chrs == NULL)
        return;                                  /* the normal case: silent */
    if (out == NULL || *out == '\0' || ticks == NULL || chrs == NULL) {
        sl_tc_off("SL_TRACE_CHR_OUT, SL_TRACE_CHR_TICKS and SL_TRACE_CHR are all required");
        return;
    }
    dash = strchr(ticks, '-');
    if (dash == NULL
        || !sl_tc_num(ticks, (size_t) (dash - ticks), 0xFFFFFFFFul, &sl_tc_lo)
        || !sl_tc_num(dash + 1, strlen(dash + 1), 0xFFFFFFFFul, &sl_tc_hi)) {
        sl_tc_off("SL_TRACE_CHR_TICKS must be <first>-<last>, decimal");
        return;
    }
    if (sl_tc_hi < sl_tc_lo || sl_tc_hi - sl_tc_lo >= SL_TC_MAX_SPAN) {
        sl_tc_off("SL_TRACE_CHR_TICKS must be ascending and span fewer than 7200 ticks");
        return;
    }
    sl_tc_nchrs = 0;
    p = chrs;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t n = comma != NULL ? (size_t) (comma - p) : strlen(p);
        if (sl_tc_nchrs == SL_TC_MAX_CHRS) {
            sl_tc_off("SL_TRACE_CHR names more than 8 characters");
            return;
        }
        if (!sl_tc_num(p, n, 65535ul, &v)) {
            sl_tc_off("SL_TRACE_CHR must be decimal chrnums 0..65535 separated by commas");
            return;
        }
        sl_tc_chrs[sl_tc_nchrs++] = (unsigned) v;
        if (comma == NULL)
            break;
        p = comma + 1;
    }
    sl_tc_f = fopen(out, "wb");
    if (sl_tc_f == NULL) {
        sl_tc_off("SL_TRACE_CHR_OUT could not be opened");
        return;
    }
    memcpy(head, "SLCB", 4);
    sl_tc_w16(head + 4, SL_TC_VERSION);
    sl_tc_w16(head + 6, SL_TC_SCHEMA);
    sl_tc_w16(head + 8, SL_TC_LAYOUT);
    sl_tc_w16(head + 10, SL_TC_BLOB_LEN);
    sl_tc_w32(head + 12, 0ul);
    if (fwrite(head, 1, sizeof head, sl_tc_f) != sizeof head || fflush(sl_tc_f) != 0) {
        fclose(sl_tc_f);
        sl_tc_f = NULL;
        sl_tc_off("the SL_TRACE_CHR_OUT header could not be written");
        return;
    }
    fprintf(stderr, "sightline native: chr state blob capture -> %s (ticks %lu-%lu, %d chr)\n",
            out, sl_tc_lo, sl_tc_hi, sl_tc_nchrs);
    sl_tc_state = 2;
    sl_tp_open();
    sl_ta_open();
}

/* Whether the blob for chrnum at tick should be written. One static test
 * when the capture is off. */
int sl_trace_chr_wanted(unsigned long tick, unsigned chrnum)
{
    int i;
    if (sl_tc_state == 0)
        sl_tc_parse();
    if (sl_tc_state != 2 || tick < sl_tc_lo || tick > sl_tc_hi)
        return 0;
    for (i = 0; i < sl_tc_nchrs; i++)
        if (sl_tc_chrs[i] == chrnum)
            return 1;
    return 0;
}

/* Write one record. blob is read, never modified; a length other than the
 * layout's is refused rather than written, so a schema change shows up as a
 * refusal here instead of as a mis-decoded file. */
void sl_trace_chr_blob(unsigned long tick, unsigned long fc, unsigned chrnum,
                       unsigned slot, const unsigned char *blob, unsigned n)
{
    unsigned char head[12];
    if (sl_tc_state != 2 || sl_tc_f == NULL)
        return;
    if (n != SL_TC_BLOB_LEN) {
        fprintf(stderr, "sightline native: chr state blob capture STOPPED - blob is %u bytes, "
                        "layout %u expects %u\n", n, SL_TC_LAYOUT, SL_TC_BLOB_LEN);
        fclose(sl_tc_f);
        sl_tc_f = NULL;
        sl_tc_state = 3;
        return;
    }
    if (sl_tc_records >= SL_TC_MAX_RECORDS) {
        fprintf(stderr, "sightline native: chr state blob capture STOPPED at the %lu-record cap\n",
                SL_TC_MAX_RECORDS);
        fclose(sl_tc_f);
        sl_tc_f = NULL;
        sl_tc_state = 3;
        return;
    }
    sl_tc_w32(head, tick);
    sl_tc_w32(head + 4, fc);
    sl_tc_w16(head + 8, chrnum & 0xFFFFu);
    sl_tc_w16(head + 10, slot & 0xFFFFu);
    if (fwrite(head, 1, sizeof head, sl_tc_f) != sizeof head
        || fwrite(blob, 1, n, sl_tc_f) != n || fflush(sl_tc_f) != 0) {
        fprintf(stderr, "sightline native: chr state blob capture STOPPED - write failed\n");
        fclose(sl_tc_f);
        sl_tc_f = NULL;
        sl_tc_state = 3;
        return;
    }
    sl_tc_records++;
}

/* Whether this tick's PLAYER probe record should be written. One static test
 * when the probe is off. */
int sl_trace_chr_probe_tick(unsigned long tick)
{
    if (sl_tc_state == 0)
        sl_tc_parse();
    return sl_tc_state == 2 && sl_tp_f != NULL && tick >= sl_tc_lo && tick <= sl_tc_hi;
}

/* Whether this chr's probe record should be written: the blob's selection,
 * with the probe on. */
int sl_trace_chr_probe_wanted(unsigned long tick, unsigned chrnum)
{
    return sl_tp_f != NULL && sl_trace_chr_wanted(tick, chrnum);
}

/* Write one probe record. id 0xFFFF is the player; any other id is a chrnum.
 * The payload length must be that kind's layout length, else the probe stops
 * rather than writing a record the decoder would mis-read. */
void sl_trace_chr_probe(unsigned long tick, unsigned long fc, unsigned id,
                        unsigned slot, const unsigned char *payload, unsigned n)
{
    unsigned char head[12];
    unsigned want = (id == 0xFFFFu) ? SL_TP_PLAYER_LEN : SL_TP_CHR_LEN;

    if (sl_tp_f == NULL || sl_tc_state != 2)
        return;
    if (n != want) {
        fprintf(stderr, "sightline native: chr probe STOPPED - a %s payload is %u bytes, "
                        "layout %u expects %u\n", id == 0xFFFFu ? "player" : "chr", n,
                SL_TP_VERSION, want);
        sl_tp_stop("closed");
        return;
    }
    if (sl_tp_records >= SL_TC_MAX_RECORDS) {
        sl_tp_stop("STOPPED at the record cap");
        return;
    }
    sl_tc_w32(head, tick);
    sl_tc_w32(head + 4, fc);
    sl_tc_w16(head + 8, id & 0xFFFFu);
    sl_tc_w16(head + 10, slot & 0xFFFFu);
    if (fwrite(head, 1, sizeof head, sl_tp_f) != sizeof head
        || fwrite(payload, 1, n, sl_tp_f) != n || fflush(sl_tp_f) != 0) {
        sl_tp_stop("STOPPED - write failed");
        return;
    }
    sl_tp_records++;
}

/* Whether an audio-service record should be packed for this tick. One static
 * test when the timeline is off. */
int sl_trace_chr_audio_tick(unsigned long tick)
{
    if (sl_tc_state == 0)
        sl_tc_parse();
    return sl_tc_state == 2 && sl_ta_f != NULL && tick >= sl_tc_lo && tick <= sl_tc_hi;
}

/* Write one audio-service record; rec is read, never modified. A length other
 * than the layout's stops the timeline rather than writing a record the
 * reader would mis-frame. */
void sl_trace_chr_audio(const unsigned char *rec, unsigned n)
{
    if (sl_ta_f == NULL || sl_tc_state != 2)
        return;
    if (n != SL_TA_RECLEN) {
        fprintf(stderr, "sightline native: chr audio timeline STOPPED - a record is %u bytes, "
                        "layout %u expects %u\n", n, SL_TA_VERSION, SL_TA_RECLEN);
        sl_ta_stop("closed");
        return;
    }
    if (sl_ta_records >= SL_TC_MAX_RECORDS) {
        sl_ta_stop("STOPPED at the record cap");
        return;
    }
    if (fwrite(rec, 1, n, sl_ta_f) != n || fflush(sl_ta_f) != 0) {
        sl_ta_stop("STOPPED - write failed");
        return;
    }
    sl_ta_records++;
}
