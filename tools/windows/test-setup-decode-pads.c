/* Standalone check for fixed-width setup pad conversion. */
#include "../../src/native/sl_setup_decode_pads.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "setup pad check failed at line %d: %s\n", \
                __LINE__, #expr); \
        return 1; \
    } \
} while (0)

static void put32(unsigned char *p, unsigned int value)
{
    p[0] = (unsigned char) (value >> 24);
    p[1] = (unsigned char) (value >> 16);
    p[2] = (unsigned char) (value >> 8);
    p[3] = (unsigned char) value;
}

int main(void)
{
    unsigned char data[320];
    SlSetupWireHeader header;
    SlSetupHostPad pads[2];
    SlSetupHostBoundPad bounds[2];
    size_t count;

    memset(data, 0, sizeof(data));
    put32(data + 6 * 4, 40);
    put32(data + 7 * 4, 128);
    put32(data + 40, 0x3f800000);  /* pos.x = 1.0 */
    put32(data + 40 + 36, 300);
    put32(data + 128, 0x40000000); /* pos.x = 2.0 */
    put32(data + 128 + 36, 304);
    put32(data + 128 + 44, 0x40400000); /* bbox.xmin = 3.0 */
    memcpy(data + 300, "Pad", 4);
    memcpy(data + 304, "Bound", 6);

    CHECK(sl_setup_wire_header(data, sizeof(data), &header) == 0);
    CHECK(sl_setup_pads_measure(data, sizeof(data), &header, 6, &count) == 0);
    CHECK(count == 2);
    CHECK(sl_setup_pads_decode(data, sizeof(data), &header, pads, 2) == 0);
    CHECK(pads[0].pos[0] == 1.0f && pads[0].plink == (char *) data + 300);
    CHECK(pads[0].stan == 0 && pads[1].plink == 0);
    CHECK(sl_setup_pads_decode(data, sizeof(data), &header, pads, 1) == -1);

    CHECK(sl_setup_pads_measure(data, sizeof(data), &header, 7, &count) == 0);
    CHECK(count == 2);
    CHECK(sl_setup_boundpads_decode(data, sizeof(data), &header,
                                    bounds, 2) == 0);
    CHECK(bounds[0].pos[0] == 2.0f && bounds[0].bbox[0] == 3.0f);
    CHECK(strcmp(bounds[0].plink, "Bound") == 0 &&
          bounds[0].stan == 0 && bounds[1].plink == 0);
    CHECK(sl_setup_pads_measure(data, sizeof(data), &header, 8, &count) == -1);

    put32(data + 40 + 40, 1); /* file's runtime stan slot must be empty */
    CHECK(sl_setup_pads_measure(data, sizeof(data), &header, 6, &count) == -1);
    put32(data + 40 + 40, 0);
    put32(data + 40 + 36, 319);
    data[319] = 'X';
    CHECK(sl_setup_pads_measure(data, sizeof(data), &header, 6, &count) == -1);
    put32(data + 40 + 36, 300);
    data[319] = 0;

    puts("setup pad decode: OK");
    return 0;
}
