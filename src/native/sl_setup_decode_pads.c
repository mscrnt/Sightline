#include "sl_setup_decode_pads.h"

#include <string.h>

typedef char sl_setup_pad_float_is_word[sizeof(float) == 4 ? 1 : -1];
typedef char sl_setup_pad_uint_is_word[sizeof(unsigned int) == 4 ? 1 : -1];

static unsigned int sl_pad_be32(const unsigned char *p)
{
    return ((unsigned int) p[0] << 24) |
           ((unsigned int) p[1] << 16) |
           ((unsigned int) p[2] << 8) |
           (unsigned int) p[3];
}

static float sl_pad_befloat(const unsigned char *p)
{
    unsigned int bits = sl_pad_be32(p);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

int sl_setup_pads_measure(const unsigned char *data, size_t bytes,
                          const SlSetupWireHeader *header,
                          unsigned int section, size_t *count)
{
    size_t start;
    size_t end;
    size_t pos;
    size_t stride;
    size_t n = 0;
    int span;

    if (!data || !count || (section != 6 && section != 7)) {
        return -1;
    }
    span = sl_setup_wire_section_span(header, bytes, section, &start, &end);
    if (span < 0) {
        return -1;
    }
    if (span == 0) {
        *count = 0;
        return 0;
    }
    stride = section == 6 ? 44 : 68;
    for (pos = start; pos <= end && end - pos >= stride; pos += stride) {
        unsigned int offset = sl_pad_be32(data + pos + 36);
        size_t tail;
        if (n == (size_t) -1) {
            return -1;
        }
        n++;
        if (offset == 0) {
            *count = n;
            return 0;
        }
        if (offset < SL_SETUP_WIRE_HEADER_WORDS * 4 || offset >= bytes ||
            sl_pad_be32(data + pos + 40) != 0) {
            return -1;
        }
        for (tail = offset; tail < bytes && data[tail] != 0; tail++) {
            /* The source name remains in the loaded setup file. */
        }
        if (tail == bytes) {
            return -1;
        }
    }
    return -1;
}

static void sl_decode_pad_fields(const unsigned char *source, float *pos,
                                  float *up, float *look)
{
    unsigned int i;
    for (i = 0; i < 3; i++) {
        pos[i] = sl_pad_befloat(source + i * 4);
        up[i] = sl_pad_befloat(source + 12 + i * 4);
        look[i] = sl_pad_befloat(source + 24 + i * 4);
    }
}

int sl_setup_pads_decode(unsigned char *data, size_t bytes,
                         const SlSetupWireHeader *header,
                         SlSetupHostPad *out, size_t capacity)
{
    size_t needed;
    size_t start;
    size_t end;
    size_t i;

    if (sl_setup_pads_measure(data, bytes, header, 6, &needed) < 0 ||
        needed > capacity || (needed && !out)) {
        return -1;
    }
    if (!needed) {
        return 0;
    }
    if (sl_setup_wire_section_span(header, bytes, 6, &start, &end) != 1) {
        return -1;
    }
    for (i = 0; i < needed; i++) {
        const unsigned char *source = data + start + i * 44;
        unsigned int offset = sl_pad_be32(source + 36);
        sl_decode_pad_fields(source, out[i].pos, out[i].up, out[i].look);
        out[i].plink = offset ? (char *) (data + offset) : 0;
        out[i].stan = 0;
    }
    return 0;
}

int sl_setup_boundpads_decode(unsigned char *data, size_t bytes,
                              const SlSetupWireHeader *header,
                              SlSetupHostBoundPad *out, size_t capacity)
{
    size_t needed;
    size_t start;
    size_t end;
    size_t i;
    unsigned int j;

    if (sl_setup_pads_measure(data, bytes, header, 7, &needed) < 0 ||
        needed > capacity || (needed && !out)) {
        return -1;
    }
    if (!needed) {
        return 0;
    }
    if (sl_setup_wire_section_span(header, bytes, 7, &start, &end) != 1) {
        return -1;
    }
    for (i = 0; i < needed; i++) {
        const unsigned char *source = data + start + i * 68;
        unsigned int offset = sl_pad_be32(source + 36);
        sl_decode_pad_fields(source, out[i].pos, out[i].up, out[i].look);
        out[i].plink = offset ? (char *) (data + offset) : 0;
        out[i].stan = 0;
        for (j = 0; j < 6; j++) {
            out[i].bbox[j] = sl_pad_befloat(source + 44 + j * 4);
        }
    }
    return 0;
}
