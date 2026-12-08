#include "sl_setup_decode_refs.h"

typedef char sl_setup_ref_int_is_word[sizeof(signed int) == 4 ? 1 : -1];

static unsigned int sl_ref_be32(const unsigned char *p)
{
    return ((unsigned int) p[0] << 24) |
           ((unsigned int) p[1] << 16) |
           ((unsigned int) p[2] << 8) |
           (unsigned int) p[3];
}

static int sl_ref_valid_offset(size_t bytes, unsigned int offset)
{
    return offset >= SL_SETUP_WIRE_HEADER_WORDS * 4 && offset < bytes;
}

int sl_setup_ai_lists_measure(const unsigned char *data, size_t bytes,
                              const SlSetupWireHeader *header, size_t *count)
{
    size_t start;
    size_t end;
    size_t pos;
    size_t n = 0;
    int span;

    if (!data || !count) {
        return -1;
    }
    span = sl_setup_wire_section_span(header, bytes, 5, &start, &end);
    if (span < 0) {
        return -1;
    }
    if (span == 0) {
        *count = 0;
        return 0;
    }

    for (pos = start; end - pos >= 8; pos += 8) {
        unsigned int offset = sl_ref_be32(data + pos);
        if (n == (size_t) -1) {
            return -1;
        }
        n++;
        if (offset == 0) {
            *count = n;
            return 0;
        }
        if (!sl_ref_valid_offset(bytes, offset)) {
            return -1;
        }
    }
    return -1;
}

int sl_setup_ai_lists_decode(unsigned char *data, size_t bytes,
                             const SlSetupWireHeader *header,
                             SlSetupHostAIList *out, size_t capacity)
{
    size_t needed;
    size_t start;
    size_t end;
    size_t i;

    if (sl_setup_ai_lists_measure(data, bytes, header, &needed) < 0 ||
        needed > capacity || (needed && !out)) {
        return -1;
    }
    if (!needed) {
        return 0;
    }
    if (sl_setup_wire_section_span(header, bytes, 5, &start, &end) != 1) {
        return -1;
    }
    for (i = 0; i < needed; i++) {
        size_t pos = start + i * 8;
        unsigned int offset;
        if (pos > end - 8) {
            return -1;
        }
        offset = sl_ref_be32(data + pos);
        out[i].script = offset ? data + offset : 0;
        out[i].id = offset ? (signed int) sl_ref_be32(data + pos + 4) : 0;
    }
    return 0;
}

int sl_setup_names_measure(const unsigned char *data, size_t bytes,
                           const SlSetupWireHeader *header,
                           unsigned int section, size_t *count)
{
    size_t start;
    size_t end;
    size_t pos;
    size_t n = 0;
    int span;

    if (!data || !count || (section != 8 && section != 9)) {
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

    for (pos = start; end - pos >= 4; pos += 4) {
        unsigned int offset = sl_ref_be32(data + pos);
        size_t strend;
        if (n == (size_t) -1) {
            return -1;
        }
        n++;
        if (offset == 0) {
            *count = n;
            return 0;
        }
        if (!sl_ref_valid_offset(bytes, offset)) {
            return -1;
        }
        for (strend = offset; strend < bytes && data[strend] != 0; strend++) {
            /* The source string stays in the loaded setup file. */
        }
        if (strend == bytes) {
            return -1;
        }
    }
    return -1;
}

int sl_setup_names_decode(unsigned char *data, size_t bytes,
                          const SlSetupWireHeader *header,
                          unsigned int section, SlSetupHostName *out,
                          size_t capacity)
{
    size_t needed;
    size_t start;
    size_t end;
    size_t i;

    if (sl_setup_names_measure(data, bytes, header, section, &needed) < 0 ||
        needed > capacity || (needed && !out)) {
        return -1;
    }
    if (!needed) {
        return 0;
    }
    if (sl_setup_wire_section_span(header, bytes, section, &start, &end) != 1) {
        return -1;
    }
    for (i = 0; i < needed; i++) {
        size_t pos = start + i * 4;
        unsigned int offset;
        if (pos > end - 4) {
            return -1;
        }
        offset = sl_ref_be32(data + pos);
        out[i].name = offset ? (char *) (data + offset) : 0;
    }
    return 0;
}
