/* Standalone Windows check for the fixed-width setup record iterator.
 * Build with either MinGW architecture together with sl_setup_wire.c. */
#include "../../src/native/sl_setup_wire.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "setup wire check failed at line %d: %s\n", __LINE__, #expr); \
        return 1; \
    } \
} while (0)

int main(void)
{
    unsigned char stream[4 + 0x95 * 4 + 4];
    const unsigned char *record = 0;
    unsigned int type = 0;
    unsigned int words = 0;
    SlSetupWireCursor cursor;
    unsigned char header_bytes[64];
    SlSetupWireHeader header;
    size_t start = 0;
    size_t end = 0;

    memset(header_bytes, 0, sizeof(header_bytes));
    header_bytes[3] = 40;
    header_bytes[7] = 60;
    CHECK(sl_setup_wire_header(header_bytes, sizeof(header_bytes), &header) == 0);
    CHECK(header.section_offsets[0] == 40 && header.section_offsets[1] == 60);
    CHECK(header.section_offsets[2] == 0);
    CHECK(sl_setup_wire_section_span(&header, sizeof(header_bytes), 0,
                                     &start, &end) == 1);
    CHECK(start == 40 && end == 60);
    CHECK(sl_setup_wire_section_span(&header, sizeof(header_bytes), 1,
                                     &start, &end) == 1);
    CHECK(start == 60 && end == 64);
    CHECK(sl_setup_wire_section_span(&header, sizeof(header_bytes), 2,
                                     &start, &end) == 0);
    header.section_offsets[2] = 40;
    CHECK(sl_setup_wire_section_span(&header, sizeof(header_bytes), 0,
                                     &start, &end) == -1);
    header.section_offsets[2] = 0;
    CHECK(sl_setup_wire_header(header_bytes, 39, &header) == -1);
    header_bytes[3] = 39; /* points into the header */
    CHECK(sl_setup_wire_header(header_bytes, sizeof(header_bytes), &header) == -1);
    header_bytes[3] = 65; /* outside the file */
    CHECK(sl_setup_wire_header(header_bytes, sizeof(header_bytes), &header) == -1);

    memset(stream, 0, sizeof(stream));
    stream[3] = 0x29;                 /* documented one-word unknown record */
    stream[4 + 3] = 0x0b;             /* 0x95-word multi-monitor */
    stream[4 + 0x95 * 4 + 3] = 0x30;  /* terminator */

    cursor.data = stream;
    cursor.bytes = sizeof(stream);
    cursor.offset = 0;
    CHECK(sl_setup_wire_next(&cursor, &record, &type, &words) == 1);
    CHECK(record == stream && type == 0x29 && words == 1 && cursor.offset == 4);
    CHECK(sl_setup_wire_next(&cursor, &record, &type, &words) == 1);
    CHECK(record == stream + 4 && type == 0x0b && words == 0x95);
    CHECK(cursor.offset == 4 + 0x95 * 4);
    CHECK(sl_setup_wire_next(&cursor, &record, &type, &words) == 0);
    CHECK(cursor.offset == sizeof(stream));

    cursor.offset = 4;
    cursor.bytes = sizeof(stream) - 5;
    CHECK(sl_setup_wire_next(&cursor, &record, &type, &words) == -1);
    cursor.offset = 4;
    cursor.bytes = sizeof(stream) - 1;
    CHECK(sl_setup_wire_next(&cursor, &record, &type, &words) == 1);
    CHECK(sl_setup_wire_next(&cursor, &record, &type, &words) == -1);

    cursor.offset = 0;
    cursor.bytes = 4;
    stream[3] = 0x31;
    CHECK(sl_setup_wire_next(&cursor, &record, &type, &words) == -1);
    CHECK(cursor.offset == 0);

    puts("setup wire iterator: OK");
    return 0;
}
