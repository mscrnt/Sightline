#include "sl_music_wire.h"

int sl_music_wire_count(const void *data, size_t bytes, size_t *count)
{
    const uint8_t *source = (const uint8_t *)data;
    size_t n;
    if (source == 0 || count == 0 || bytes < 4) return 0;
    n = ((size_t)source[0] << 8) | source[1];
    if (n > (bytes - 4) / 8) return 0;
    *count = n;
    return 1;
}

int sl_music_wire_read(const void *data, size_t bytes, size_t index,
                       sl_music_wire_entry *entry)
{
    const uint8_t *source = (const uint8_t *)data;
    size_t count;
    const uint8_t *p;
    if (entry == 0 || !sl_music_wire_count(data, bytes, &count) || index >= count)
        return 0;
    p = source + 4 + index * 8;
    entry->offset = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                    ((uint32_t)p[2] << 8) | p[3];
    entry->uncompressed_bytes = ((uint16_t)p[4] << 8) | p[5];
    entry->compressed_bytes = ((uint16_t)p[6] << 8) | p[7];
    return 1;
}
