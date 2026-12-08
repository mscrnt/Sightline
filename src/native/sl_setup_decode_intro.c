#include "sl_setup_decode_intro.h"
#include <string.h>

static unsigned int sl_intro_be32(const unsigned char *p)
{
    return ((unsigned int) p[0] << 24) |
           ((unsigned int) p[1] << 16) |
           ((unsigned int) p[2] << 8) |
           (unsigned int) p[3];
}

static unsigned int sl_intro_be16(const unsigned char *p)
{
    return ((unsigned int) p[0] << 8) | (unsigned int) p[1];
}

int sl_setup_intro_cursor(const unsigned char *data, size_t bytes,
                           const SlSetupWireHeader *header,
                           SlSetupWireCursor *cursor)
{
    size_t start;
    size_t end;
    int span;

    if (!data || !cursor) {
        return -1;
    }
    span = sl_setup_wire_section_span(header, bytes, 2, &start, &end);
    if (span <= 0) {
        return span;
    }
    cursor->data = data;
    cursor->bytes = end;
    cursor->offset = start;
    return 1;
}

int sl_setup_intro_next(SlSetupWireCursor *cursor,
                         const unsigned char **record,
                         unsigned int *type, unsigned int *words)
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
    kind = sl_intro_be32(cursor->data + cursor->offset);
    switch (kind) {
    case 0: length = 3; break;
    case 1: case 2: length = 4; break;
    case 3: length = 8; break;
    case 4: case 5: case 8: length = 2; break;
    case 6: length = 10; break;
    case 7: length = 3; break;
    case 9: length = 1; break;
    default: return -1;
    }
    if (length > remaining / 4) {
        return -1;
    }
    *record = cursor->data + cursor->offset;
    *type = kind;
    *words = length;
    cursor->offset += (size_t) length * 4;
    return kind == 9 ? 0 : 1;
}

static int sl_intro_credits_valid(const unsigned char *data, size_t bytes,
                                   const SlSetupWireHeader *header,
                                   unsigned int offset)
{
    size_t pos;
    size_t end = bytes;
    unsigned int i;
    if (offset < SL_SETUP_WIRE_HEADER_WORDS * 4 ||
        (offset & 1) != 0 || offset >= bytes || !header) {
        return 0;
    }
    for (i = 0; i < SL_SETUP_WIRE_HEADER_WORDS; i++) {
        unsigned int section = header->section_offsets[i];
        if (section > offset && section < end) {
            end = section;
        }
    }
    for (pos = offset; pos <= end && end - pos >= 12; pos += 12) {
        if (sl_intro_be16(data + pos) == 0 &&
            sl_intro_be16(data + pos + 2) == 0) {
            return 1;
        }
    }
    return 0;
}

int sl_setup_intro_measure(const unsigned char *data, size_t bytes,
                            const SlSetupWireHeader *header, size_t *count,
                            size_t *words)
{
    SlSetupWireCursor cursor;
    const unsigned char *record;
    size_t n = 0;
    size_t w = 0;
    unsigned int kind;
    unsigned int length;
    int result;

    if (!count || !words) {
        return -1;
    }
    result = sl_setup_intro_cursor(data, bytes, header, &cursor);
    if (result <= 0) {
        if (result == 0) {
            *count = *words = 0;
        }
        return result;
    }
    for (;;) {
        result = sl_setup_intro_next(&cursor, &record, &kind, &length);
        if (result < 0 || n == (size_t) -1 ||
            w > (size_t) -1 - length) {
            return -1;
        }
        n++;
        w += length;
        if (kind == 8) {
            unsigned int offset = sl_intro_be32(record + 4);
            if (offset && !sl_intro_credits_valid(data, bytes,
                                                   header, offset)) {
                return -1;
            }
        }
        if (result == 0) {
            *count = n;
            *words = w;
            return 0;
        }
    }
}

size_t sl_setup_intro_native_stride(void)
{
    return sizeof(SlSetupHostIntroCamera);
}

int sl_setup_intro_sequence_decode(const unsigned char *data, size_t bytes,
                                   const SlSetupWireHeader *header,
                                   SlSetupIntroSequence *sequence,
                                   void *records, size_t stride,
                                   size_t capacity)
{
    SlSetupWireCursor cursor;
    const unsigned char *record;
    size_t count;
    size_t words_total;
    size_t i;
    unsigned int kind;
    unsigned int words;
    int result;
    unsigned char *slot;
    signed int value;

    if (!sequence || !records || stride < sl_setup_intro_native_stride() ||
        (stride % sizeof(void *)) != 0 ||
        ((size_t) records % sizeof(void *)) != 0 ||
        sl_setup_intro_measure(data, bytes, header, &count, &words_total) != 0 ||
        count == 0 || capacity < count ||
        count > (size_t) -1 / stride ||
        sl_setup_intro_cursor(data, bytes, header, &cursor) != 1) {
        return -1;
    }
    (void) words_total;

    /* Preflight the camera's runtime-only word and every source bound before
     * writing the caller's arena. The measured cursor already validates
     * command lengths and any referenced credits table. */
    for (i = 0; i < count; i++) {
        result = sl_setup_intro_next(&cursor, &record, &kind, &words);
        if (result < 0 || (i + 1 == count) != (result == 0) ||
            (kind == 6 && sl_intro_be32(record + 36) != 0)) {
            return -1;
        }
    }
    if (sl_setup_intro_cursor(data, bytes, header, &cursor) != 1) {
        return -1;
    }
    for (i = 0; i < count; i++) {
        sl_setup_intro_next(&cursor, &record, &kind, &words);
        slot = (unsigned char *) records + i * stride;
        memset(slot, 0, stride);
        if (kind == 6) {
            SlSetupHostIntroCamera *camera = (SlSetupHostIntroCamera *) slot;
            camera->type = 6;
            camera->x.ival = (signed int) sl_intro_be32(record + 4);
            camera->y.ival = (signed int) sl_intro_be32(record + 8);
            camera->z.ival = (signed int) sl_intro_be32(record + 12);
            camera->yaw.ival = (signed int) sl_intro_be32(record + 16);
            camera->pitch.ival = (signed int) sl_intro_be32(record + 20);
            camera->pad_index = (signed int) sl_intro_be32(record + 24);
            camera->lang1c.lang_index[0] = (unsigned short) sl_intro_be16(record + 28);
            camera->lang1c.lang_index[1] = (unsigned short) sl_intro_be16(record + 30);
            camera->lang20.lang_index = (signed int) sl_intro_be32(record + 32);
        } else {
            unsigned int j;
            for (j = 0; j < words; j++) {
                value = (signed int) sl_intro_be32(record + j * 4);
                memcpy(slot + j * 4, &value, sizeof(value));
            }
        }
    }
    sequence->records = (unsigned char *) records;
    sequence->stride = stride;
    sequence->count = count;
    return 0;
}

void *sl_setup_intro_sequence_next(const SlSetupIntroSequence *sequence,
                                   const void *record)
{
    size_t base;
    size_t address;
    size_t offset;
    if (!sequence || !sequence->records || !record || !sequence->stride ||
        sequence->count < 2 ||
        sequence->count > (size_t) -1 / sequence->stride) {
        return NULL;
    }
    base = (size_t) sequence->records;
    address = (size_t) record;
    if (address < base || address - base >=
        sequence->stride * sequence->count) {
        return NULL;
    }
    offset = address - base;
    if (offset % sequence->stride != 0 ||
        offset / sequence->stride + 1 >= sequence->count) {
        return NULL;
    }
    return sequence->records + offset + sequence->stride;
}

void *sl_setup_intro_sequence_relative(const SlSetupIntroSequence *sequence,
                                       const void *record, int delta)
{
    size_t base, address, offset, index;
    if (!sequence || !sequence->records || !record || !sequence->stride ||
        sequence->count > (size_t) -1 / sequence->stride) {
        return NULL;
    }
    base = (size_t) sequence->records;
    address = (size_t) record;
    if (address < base || address - base >= sequence->stride * sequence->count) {
        return NULL;
    }
    offset = address - base;
    if (offset % sequence->stride != 0) {
        return NULL;
    }
    index = offset / sequence->stride;
    if (delta < 0) {
        size_t back = (size_t) (-(long long) delta);
        if (back > index) return NULL;
        index -= back;
    } else {
        size_t forward = (size_t) delta;
        if (forward >= sequence->count - index) return NULL;
        index += forward;
    }
    return sequence->records + index * sequence->stride;
}

static int sl_intro_credits_span(const unsigned char *data, size_t bytes,
                                 const SlSetupWireHeader *header,
                                 size_t *start, size_t *count)
{
    SlSetupWireCursor cursor;
    const unsigned char *record;
    size_t offset = 0;
    size_t end = bytes;
    size_t pos;
    unsigned int type;
    unsigned int words;
    unsigned int i;
    int result;

    if (!data || !header || !start || !count) {
        return -1;
    }
    result = sl_setup_intro_cursor(data, bytes, header, &cursor);
    if (result == 0) {
        *start = *count = 0;
        return 0;
    }
    if (result < 0) {
        return -1;
    }
    do {
        result = sl_setup_intro_next(&cursor, &record, &type, &words);
        if (result < 0) {
            return -1;
        }
        if (type == 8) {
            size_t candidate = sl_intro_be32(record + 4);
            if (offset && candidate && candidate != offset) {
                return -1;
            }
            if (candidate) {
                offset = candidate;
            }
        }
    } while (result > 0);
    if (!offset) {
        *start = *count = 0;
        return 0;
    }
    if (offset < SL_SETUP_WIRE_HEADER_WORDS * 4 ||
        (offset & 1) != 0 || offset >= bytes) {
        return -1;
    }
    for (i = 0; i < SL_SETUP_WIRE_HEADER_WORDS; i++) {
        size_t section = header->section_offsets[i];
        if (section > offset && section < end) {
            end = section;
        }
    }
    *start = offset;
    *count = 0;
    for (pos = offset; pos <= end && end - pos >= 12; pos += 12) {
        if (*count == (size_t) -1) {
            return -1;
        }
        (*count)++;
        if (sl_intro_be16(data + pos) == 0 &&
            sl_intro_be16(data + pos + 2) == 0) {
            return 0;
        }
    }
    return -1;
}

int sl_setup_intro_credits_measure(const unsigned char *data, size_t bytes,
                                   const SlSetupWireHeader *header,
                                   size_t *count)
{
    size_t start;
    return sl_intro_credits_span(data, bytes, header, &start, count);
}

int sl_setup_intro_credits_decode(const unsigned char *data, size_t bytes,
                                  const SlSetupWireHeader *header,
                                  SlSetupHostCredits *out, size_t capacity)
{
    size_t start;
    size_t count;
    size_t i;
    if (sl_intro_credits_span(data, bytes, header, &start, &count) < 0 ||
        count > capacity || (count && !out)) {
        return -1;
    }
    for (i = 0; i < count; i++) {
        const unsigned char *source = data + start + i * 12;
        out[i].text_id1 = (unsigned short) sl_intro_be16(source);
        out[i].text_id2 = (unsigned short) sl_intro_be16(source + 2);
        out[i].position1 = (signed short) sl_intro_be16(source + 4);
        out[i].alignment1 = (unsigned short) sl_intro_be16(source + 6);
        out[i].position2 = (signed short) sl_intro_be16(source + 8);
        out[i].alignment2 = (unsigned short) sl_intro_be16(source + 10);
    }
    return 0;
}
