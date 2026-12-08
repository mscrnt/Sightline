/* Standalone check for AI-list and pad-name reference conversion. */
#include "../../src/native/sl_setup_decode_refs.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "setup ref check failed at line %d: %s\n", \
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
    SlSetupWireHeader header;
    SlSetupHostAIList ai[2];
    SlSetupHostName names[2];
    size_t count;

    memset(data, 0, sizeof(data));
    put32(data + 5 * 4, 40);  /* AI-list directory */
    put32(data + 8 * 4, 80);  /* pad names */
    put32(data + 9 * 4, 104); /* bound-pad names */
    put32(data + 40, 64);     /* script offset */
    put32(data + 44, 7);      /* AI ID */
    data[64] = 0xaa;
    put32(data + 80, 112);
    put32(data + 104, 120);
    memcpy(data + 112, "Pad", 4);
    memcpy(data + 120, "Bound", 6);

    CHECK(sl_setup_wire_header(data, sizeof(data), &header) == 0);
    CHECK(sl_setup_ai_lists_measure(data, sizeof(data), &header, &count) == 0);
    CHECK(count == 2);
    CHECK(sl_setup_ai_lists_decode(data, sizeof(data), &header, ai, 2) == 0);
    CHECK(ai[0].script == data + 64 && ai[0].script[0] == 0xaa &&
          ai[0].id == 7 && ai[1].script == 0);
    CHECK(sl_setup_ai_lists_decode(data, sizeof(data), &header, ai, 1) == -1);

    CHECK(sl_setup_names_measure(data, sizeof(data), &header, 8, &count) == 0);
    CHECK(count == 2);
    CHECK(sl_setup_names_decode(data, sizeof(data), &header, 8, names, 2) == 0);
    CHECK(names[0].name == (char *) data + 112 &&
          strcmp(names[0].name, "Pad") == 0 && names[1].name == 0);
    CHECK(sl_setup_names_decode(data, sizeof(data), &header, 9, names, 2) == 0);
    CHECK(strcmp(names[0].name, "Bound") == 0 && names[1].name == 0);
    CHECK(sl_setup_names_measure(data, sizeof(data), &header, 5, &count) == -1);

    put32(data + 80, 127); /* string has no byte left for a terminator */
    data[127] = 'X';
    CHECK(sl_setup_names_measure(data, sizeof(data), &header, 8, &count) == -1);
    put32(data + 80, 112);
    put32(data + 40, 4); /* AI offset into header */
    CHECK(sl_setup_ai_lists_measure(data, sizeof(data), &header, &count) == -1);

    puts("setup reference decode: OK");
    return 0;
}
