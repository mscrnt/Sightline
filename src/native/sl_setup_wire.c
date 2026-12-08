#include "sl_setup_wire.h"

/* Source: goldeneye_docs/notes/GE Documentation/Setup File Microcodes and
 * Paths/Action block microcode/Action Block Types.txt, "# of words for type".
 * The first entry (type 00) is the default one-word record. */
static const unsigned char sl_wire_words[SL_SETUP_WIRE_END_TYPE] = {
    /* 00-07 */ 1, 0x40, 2, 0x20, 0x21, 0x20, 0x3b, 0x21,
    /* 08-0f */ 0x22, 7, 0x40, 0x95, 0x20, 0x36, 3, 1,
    /* 10-17 */ 1, 0x20, 3, 4, 0x2d, 0x22, 4, 4,
    /* 18-1f */ 1, 2, 2, 2, 2, 2, 4, 1,
    /* 20-27 */ 4, 5, 1, 4, 0x20, 0x0a, 4, 0x2c,
    /* 28-2f */ 0x2d, 1, 0x20, 0x20, 5, 0x38, 7, 0x25
};

typedef char sl_setup_wire_word_is_32_bits[sizeof(unsigned int) == 4 ? 1 : -1];

int sl_setup_wire_header(const unsigned char *data, size_t bytes,
                         SlSetupWireHeader *header)
{
    unsigned int i;

    if (!data || !header || bytes < SL_SETUP_WIRE_HEADER_WORDS * 4) {
        return -1;
    }

    for (i = 0; i < SL_SETUP_WIRE_HEADER_WORDS; i++) {
        size_t pos = (size_t) i * 4;
        unsigned int off = ((unsigned int) data[pos] << 24) |
                           ((unsigned int) data[pos + 1] << 16) |
                           ((unsigned int) data[pos + 2] << 8) |
                           (unsigned int) data[pos + 3];
        if (off && (off < SL_SETUP_WIRE_HEADER_WORDS * 4 ||
                    off > bytes - 4)) {
            return -1;
        }
    }

    for (i = 0; i < SL_SETUP_WIRE_HEADER_WORDS; i++) {
        size_t pos = (size_t) i * 4;
        header->section_offsets[i] = ((unsigned int) data[pos] << 24) |
                                     ((unsigned int) data[pos + 1] << 16) |
                                     ((unsigned int) data[pos + 2] << 8) |
                                     (unsigned int) data[pos + 3];
    }
    return 0;
}

unsigned int sl_setup_wire_record_words(unsigned int type)
{
    return type < SL_SETUP_WIRE_END_TYPE ? sl_wire_words[type] : 1;
}

int sl_setup_wire_section_span(const SlSetupWireHeader *header, size_t bytes,
                               unsigned int section, size_t *start,
                               size_t *end)
{
    size_t off;
    size_t next;
    unsigned int i;

    if (!header || !start || !end || section >= SL_SETUP_WIRE_HEADER_WORDS ||
        bytes < SL_SETUP_WIRE_HEADER_WORDS * 4) {
        return -1;
    }

    off = header->section_offsets[section];
    if (off == 0) {
        return 0;
    }
    if (off < SL_SETUP_WIRE_HEADER_WORDS * 4 || off > bytes - 4) {
        return -1;
    }

    next = bytes;
    for (i = 0; i < SL_SETUP_WIRE_HEADER_WORDS; i++) {
        size_t candidate = header->section_offsets[i];
        if (i != section && candidate == off) {
            return -1;
        }
        if (candidate > off && candidate < next) {
            next = candidate;
        }
    }
    *start = off;
    *end = next;
    return 1;
}

int sl_setup_wire_next(SlSetupWireCursor *cursor,
                       const unsigned char **record,
                       unsigned int *type,
                       unsigned int *words)
{
    unsigned int kind;
    unsigned int length;
    size_t remaining;

    if (!cursor || !cursor->data || !record || !type || !words ||
        cursor->offset > cursor->bytes) {
        return -1;
    }

    remaining = cursor->bytes - cursor->offset;
    if (remaining < 4) {
        return -1;
    }

    kind = cursor->data[cursor->offset + 3];
    if (kind == SL_SETUP_WIRE_END_TYPE) {
        cursor->offset += 4;
        return 0;
    }
    if (kind > SL_SETUP_WIRE_END_TYPE) {
        return -1;
    }

    length = sl_setup_wire_record_words(kind);
    if (length > remaining / 4) {
        return -1;
    }

    *record = cursor->data + cursor->offset;
    *type = kind;
    *words = length;
    cursor->offset += (size_t) length * 4;
    return 1;
}
