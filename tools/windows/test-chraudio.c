/*
 * Test driver for the audio-service timeline in src/platform/sl_trace_chr.c -
 * links the production writer and drives it the way the service sites do
 * (sl_tca_emit in src/platform/sl_ultra_shim.c: ask for the tick, then write
 * one 32-byte record), so tools/windows/chraudiotest.py exercises the real
 * environment handling, tick gate, framing, length check and cap with no game.
 *
 * Records are the reader's layout with a deterministic pattern the self-test
 * recomputes: for tick t and service k of that tick (k = 0, 1),
 *   tick t, ordinal 2t+k, counter 100+2t+k, frame count 7+t, head 1000+t,
 *   submits 50+t, underruns t/5, site 1+(k%4), flags 0x0F if k else 0x05,
 *   depth 1+k, produced k.
 *
 * usage: test-chraudio <mode>
 *   grid    ticks 0..20, two services a tick; print the count written
 *   badlen  one 31-byte record at tick 0, then one valid record
 *   cap     65537 records at tick 0 with increasing ordinals
 */
#include <stdio.h>
#include <string.h>

extern int  sl_trace_chr_audio_tick(unsigned long tick);
extern void sl_trace_chr_audio(const unsigned char *rec, unsigned n);

static void w32(unsigned char *p, unsigned long v)
{ p[0] = (unsigned char) (v >> 24); p[1] = (unsigned char) (v >> 16); p[2] = (unsigned char) (v >> 8); p[3] = (unsigned char) v; }

static void pack(unsigned char *r, unsigned long t, unsigned k, unsigned long ord)
{
    w32(r, t); w32(r + 4, ord); w32(r + 8, 100 + 2 * t + k); w32(r + 12, 7 + t);
    w32(r + 16, 1000 + t); w32(r + 20, 50 + t); w32(r + 24, t / 5);
    r[28] = (unsigned char) (1 + (k % 4)); r[29] = (unsigned char) (k ? 0x0F : 0x05);
    r[30] = (unsigned char) (1 + k); r[31] = (unsigned char) k;
}

int main(int argc, char **argv)
{
    unsigned char r[32];
    unsigned long t, n = 0;
    unsigned k;
    long i;

    if (argc != 2) {
        fprintf(stderr, "usage: test-chraudio <grid|badlen|cap>\n");
        return 2;
    }
    if (strcmp(argv[1], "grid") == 0) {
        for (t = 0; t <= 20; t++)
            for (k = 0; k < 2; k++)
                if (sl_trace_chr_audio_tick(t)) {
                    pack(r, t, k, 2 * t + k);
                    sl_trace_chr_audio(r, sizeof r);
                    n++;
                }
    } else if (strcmp(argv[1], "badlen") == 0) {
        if (sl_trace_chr_audio_tick(0)) {
            pack(r, 0, 0, 0);
            sl_trace_chr_audio(r, 31);
            n++;
            pack(r, 0, 1, 1);
            sl_trace_chr_audio(r, sizeof r);
            n++;
        }
    } else if (strcmp(argv[1], "cap") == 0) {
        if (sl_trace_chr_audio_tick(0))
            for (i = 0; i < 65537; i++) {
                pack(r, 0, 0, (unsigned long) i);
                sl_trace_chr_audio(r, sizeof r);
                n++;
            }
    } else {
        return 2;
    }
    printf("asked %lu ptr %u\n", n, (unsigned) sizeof(void *));
    return 0;
}
