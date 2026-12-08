#include <stdint.h>
#include <stdio.h>

#include "../../src/native/sl_music_wire.h"

int main(void)
{
    const uint8_t source[] = {
        0x00, 0x02, 0x00, 0x00,
        0x00, 0x01, 0x23, 0x45, 0x10, 0x20, 0x03, 0x40,
        0x00, 0x02, 0x34, 0x56, 0x20, 0x10, 0x04, 0x30
    };
    sl_music_wire_entry entry;
    size_t count = 0;
    if (!sl_music_wire_count(source, sizeof(source), &count) || count != 2 ||
        !sl_music_wire_read(source, sizeof(source), 0, &entry) ||
        entry.offset != 0x12345u || entry.uncompressed_bytes != 0x1020u ||
        entry.compressed_bytes != 0x340u ||
        !sl_music_wire_read(source, sizeof(source), 1, &entry) ||
        entry.offset != 0x23456u || entry.uncompressed_bytes != 0x2010u ||
        entry.compressed_bytes != 0x430u ||
        sl_music_wire_count(source, sizeof(source) - 1, &count) ||
        sl_music_wire_read(source, sizeof(source), 2, &entry)) {
        fputs("music wire directory parse failed\n", stderr);
        return 1;
    }
    puts("music wire directory parse: pass");
    return 0;
}
