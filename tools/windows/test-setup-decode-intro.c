/* Standalone check for bounded setup intro commands and credits. */
#include "../../src/native/sl_setup_decode_intro.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "setup intro check failed at line %d: %s\n", \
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
    unsigned char data[128];
    unsigned char camera_data[128];
    union { void *align; unsigned char bytes[256]; } arena;
    SlSetupWireHeader header;
    SlSetupIntroSequence sequence;
    SlSetupWireCursor cursor;
    const unsigned char *record;
    unsigned int kind;
    unsigned int words;
    size_t count;
    size_t total_words;
    signed int first_type;

    memset(data, 0, sizeof(data));
    put32(data + 2 * 4, 40);
    put32(data + 3 * 4, 96);
    put32(data + 40, 0);   /* spawn, 3 words */
    put32(data + 52, 8);   /* credits, 2 words */
    put32(data + 56, 100); /* table of 12-byte rows */
    put32(data + 60, 9);   /* intro terminator */
    data[100] = 1;
    data[102] = 2;

    CHECK(sl_setup_wire_header(data, sizeof(data), &header) == 0);
    CHECK(sl_setup_intro_measure(data, sizeof(data), &header,
                                  &count, &total_words) == 0);
    CHECK(count == 3 && total_words == 6);
    CHECK(sl_setup_intro_cursor(data, sizeof(data), &header, &cursor) == 1);
    CHECK(sl_setup_intro_next(&cursor, &record, &kind, &words) == 1);
    CHECK(record == data + 40 && kind == 0 && words == 3);
    CHECK(sl_setup_intro_next(&cursor, &record, &kind, &words) == 1);
    CHECK(kind == 8 && words == 2);
    CHECK(sl_setup_intro_next(&cursor, &record, &kind, &words) == 0);
    CHECK(kind == 9 && cursor.offset == 64);

    CHECK(sl_setup_intro_sequence_decode(data, sizeof(data), &header,
                                         &sequence, arena.bytes,
                                         sl_setup_intro_native_stride(), 3) == 0);
    CHECK(sequence.count == 3);
    CHECK(sl_setup_intro_sequence_relative(&sequence, arena.bytes, 0) == arena.bytes);
    CHECK(sl_setup_intro_sequence_relative(&sequence, arena.bytes, 1) ==
          arena.bytes + sequence.stride);
    CHECK(sl_setup_intro_sequence_relative(&sequence,
          arena.bytes + sequence.stride, -1) == arena.bytes);
    CHECK(sl_setup_intro_sequence_relative(&sequence, arena.bytes, -1) == NULL);
    CHECK(sl_setup_intro_sequence_relative(&sequence, arena.bytes, 3) == NULL);
    CHECK(sl_setup_intro_sequence_relative(&sequence, arena.bytes + 1, 1) == NULL);
    memcpy(&first_type, arena.bytes, sizeof(first_type));
    CHECK(first_type == 0);
    memcpy(&first_type, sl_setup_intro_sequence_next(&sequence, arena.bytes), sizeof(first_type));
    CHECK(first_type == 8);
    memcpy(&first_type, sl_setup_intro_sequence_next(&sequence,
           sl_setup_intro_sequence_next(&sequence, arena.bytes)), sizeof(first_type));
    CHECK(first_type == 9);

    memset(camera_data, 0, sizeof(camera_data));
    put32(camera_data + 2 * 4, 40);
    put32(camera_data + 3 * 4, 84);
    put32(camera_data + 40, 6);
    put32(camera_data + 44, 12345);
    put32(camera_data + 64, 17);  /* camera pad index */
    camera_data[68] = 0x12;
    camera_data[69] = 0x34;
    camera_data[70] = 0x56;
    camera_data[71] = 0x78;
    put32(camera_data + 72, 88);
    put32(camera_data + 80, 9);
    CHECK(sl_setup_wire_header(camera_data, sizeof(camera_data), &header) == 0);
    CHECK(sl_setup_intro_sequence_decode(camera_data, sizeof(camera_data),
                                         &header, &sequence, arena.bytes,
                                         sl_setup_intro_native_stride(), 2) == 0);
    CHECK(((SlSetupHostIntroCamera *) arena.bytes)->type == 6);
    CHECK(((SlSetupHostIntroCamera *) arena.bytes)->x.ival == 12345);
    CHECK(((SlSetupHostIntroCamera *) arena.bytes)->pad_index == 17);
    CHECK(((SlSetupHostIntroCamera *) arena.bytes)->lang1c.lang_index[0] == 0x1234);
    CHECK(((SlSetupHostIntroCamera *) arena.bytes)->lang1c.lang_index[1] == 0x5678);
    CHECK(((SlSetupHostIntroCamera *) arena.bytes)->lang20.lang_index == 88);
    CHECK(((SlSetupHostIntroCamera *) arena.bytes)->prev == NULL);
    memcpy(&first_type, sl_setup_intro_sequence_next(&sequence, arena.bytes), sizeof(first_type));
    CHECK(first_type == 9);
    put32(camera_data + 76, 1);
    CHECK(sl_setup_intro_sequence_decode(camera_data, sizeof(camera_data),
                                         &header, &sequence, arena.bytes,
                                         sl_setup_intro_native_stride(), 2) == -1);

    put32(data + 60, 10);
    CHECK(sl_setup_intro_measure(data, sizeof(data), &header,
                                  &count, &total_words) == -1);
    put32(data + 60, 9);
    put32(data + 56, 120);
    data[120] = 1;
    data[122] = 2;
    CHECK(sl_setup_intro_measure(data, sizeof(data), &header,
                                  &count, &total_words) == -1);
    puts("setup intro reader: OK");
    return 0;
}
