/*
 * Test driver for the first-difference probe in src/platform/sl_trace_chr.c -
 * links the production writer and drives it the way sl_state_capture does
 * (one player record per tick, then the blob and probe record per selected
 * chr), so tools/windows/chrprobetest.py exercises the real environment
 * handling, selection, framing, length checks and caps with no game.
 *
 * Payload bytes are a deterministic pattern the self-test recomputes:
 *   player byte k at tick t = (k * 7 + t) & 0xFF
 *   chr    byte k at tick t, chr c = (k * 13 + t + c) & 0xFF
 *
 * usage: test-chrprobe <mode>
 *   grid    ticks 0..20 x chrnums 0..9; print the counts written
 *   badlen  a 59-byte player payload at tick 0, then one valid chr record
 *   cap     65537 player records at tick 0 with distinct frame counters
 */
#include <stdio.h>
#include <string.h>

extern int sl_trace_chr_wanted(unsigned long tick, unsigned chrnum);
extern void sl_trace_chr_blob(unsigned long tick, unsigned long fc, unsigned chrnum,
                              unsigned slot, const unsigned char *blob, unsigned n);
extern int sl_trace_chr_probe_tick(unsigned long tick);
extern int sl_trace_chr_probe_wanted(unsigned long tick, unsigned chrnum);
extern void sl_trace_chr_probe(unsigned long tick, unsigned long fc, unsigned id,
                               unsigned slot, const unsigned char *payload, unsigned n);

static void fill_player(unsigned char *b, unsigned long t)
{
    unsigned k;
    for (k = 0; k < 60; k++) b[k] = (unsigned char) ((k * 7 + t) & 0xFF);
}

static void fill_chr(unsigned char *b, unsigned long t, unsigned c)
{
    unsigned k;
    for (k = 0; k < 120; k++) b[k] = (unsigned char) ((k * 13 + t + c) & 0xFF);
}

int main(int argc, char **argv)
{
    unsigned char blob[125], pl[60], ch[120];
    unsigned long t;
    unsigned c, nb = 0, np = 0, nc = 0;
    long i;

    if (argc != 2) {
        fprintf(stderr, "usage: test-chrprobe <grid|badlen|cap>\n");
        return 2;
    }
    memset(blob, 0, sizeof blob);
    if (strcmp(argv[1], "grid") == 0) {
        for (t = 0; t <= 20; t++) {
            if (sl_trace_chr_probe_tick(t)) {
                fill_player(pl, t);
                sl_trace_chr_probe(t, t + 1000, 0xFFFFu, 0xFFFFu, pl, sizeof pl);
                np++;
            }
            for (c = 0; c < 10; c++) {
                if (sl_trace_chr_wanted(t, c)) {
                    blob[0] = (unsigned char) (c >> 8);
                    blob[1] = (unsigned char) c;
                    sl_trace_chr_blob(t, t + 1000, c, c + 40, blob, sizeof blob);
                    nb++;
                }
                if (sl_trace_chr_probe_wanted(t, c)) {
                    fill_chr(ch, t, c);
                    sl_trace_chr_probe(t, t + 1000, c, c + 40, ch, sizeof ch);
                    nc++;
                }
            }
        }
    } else if (strcmp(argv[1], "badlen") == 0) {
        if (sl_trace_chr_probe_tick(0)) {
            fill_player(pl, 0);
            sl_trace_chr_probe(0, 0, 0xFFFFu, 0xFFFFu, pl, 59);
            np++;
        }
        if (sl_trace_chr_probe_wanted(0, 0)) {
            fill_chr(ch, 0, 0);
            sl_trace_chr_probe(0, 0, 0, 40, ch, sizeof ch);
            nc++;
        }
    } else if (strcmp(argv[1], "cap") == 0) {
        if (sl_trace_chr_probe_tick(0))
            for (i = 0; i < 65537; i++) {
                fill_player(pl, 0);
                /* the player identity is (tick, 0xFFFF, 0xFFFF), so these are
                 * duplicates by design: only the record count is checked */
                sl_trace_chr_probe(0, (unsigned long) i, 0xFFFFu, 0xFFFFu, pl, sizeof pl);
                np++;
            }
    } else {
        return 2;
    }
    printf("blobs %u players %u chrs %u ptr %u\n", nb, np, nc, (unsigned) sizeof(void *));
    return 0;
}
