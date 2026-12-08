/*
 * Test driver for src/platform/sl_trace_chr.c - links the production writer
 * and drives it the way sl_entity_hash does, so the self-test
 * (tools/windows/chrblobtest.py) exercises the real environment parsing,
 * selection, caps and file format with no game.
 *
 * usage: test-chrblob <mode> <template blob file>
 *   grid    ask for ticks 0..20 x chrnums 0..9; write each wanted one with the
 *           template blob, its chrnum field set to the chr; print the count
 *   badlen  ask once for tick 0 chr 0 and write a 124-byte blob
 *   cap     ask once for tick 0 chr 0, then write the template 65537 times
 *           with slots 0, 1, 2, ... so every record's identity is distinct
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int sl_trace_chr_wanted(unsigned long tick, unsigned chrnum);
extern void sl_trace_chr_blob(unsigned long tick, unsigned long fc, unsigned chrnum,
                              unsigned slot, const unsigned char *blob, unsigned n);

int main(int argc, char **argv)
{
    unsigned char blob[125];
    FILE *f;
    unsigned long t;
    unsigned c, n = 0;
    long i;

    if (argc != 3) {
        fprintf(stderr, "usage: test-chrblob <grid|badlen|cap> <template>\n");
        return 2;
    }
    f = fopen(argv[2], "rb");
    if (f == NULL || fread(blob, 1, sizeof blob, f) != sizeof blob) {
        fprintf(stderr, "template unreadable\n");
        return 2;
    }
    fclose(f);
    if (strcmp(argv[1], "grid") == 0) {
        for (t = 0; t <= 20; t++)
            for (c = 0; c < 10; c++)
                if (sl_trace_chr_wanted(t, c)) {
                    blob[0] = (unsigned char) (c >> 8);
                    blob[1] = (unsigned char) c;
                    sl_trace_chr_blob(t, t + 1000, c, c + 40, blob, sizeof blob);
                    n++;
                }
    } else if (strcmp(argv[1], "badlen") == 0) {
        if (sl_trace_chr_wanted(0, 0)) {
            sl_trace_chr_blob(0, 0, 0, 0, blob, 124);
            n++;
        }
    } else if (strcmp(argv[1], "cap") == 0) {
        if (sl_trace_chr_wanted(0, 0))
            for (i = 0; i < 65537; i++) {
                blob[0] = 0; blob[1] = 0;
                /* a distinct slot per record, so the capture holds no
                 * duplicate identity and the reader can count it */
                sl_trace_chr_blob(0, 0, 0, (unsigned) (i & 0xFFFF), blob, sizeof blob);
                n++;
            }
    } else {
        return 2;
    }
    printf("wanted %u ptr %u\n", n, (unsigned) sizeof(void *));
    return 0;
}
