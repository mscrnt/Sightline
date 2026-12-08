#include "sl_stan_wire.h"
#include <stdint.h>

static uint32_t sl_stan_be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

int sl_stan_wire_region(const void *data, size_t bytes, size_t index,
                        size_t *offset)
{
    const unsigned char *p = (const unsigned char *)data;
    uint32_t value;
    if (!p || !offset || bytes < 8 || index > (bytes - 8) / 4)
        return -1;
    value = sl_stan_be32(p + 4 + 4 * index);
    if (value >= bytes)
        return -1;
    *offset = value;
    return 0;
}

int sl_stan_wire_scan(const void *data, size_t bytes, sl_stan_wire_file *out)
{
    const unsigned char *p = (const unsigned char *)data;
    sl_stan_wire_file file = {0};
    size_t i, offset;
    if (!p || !out || bytes < 16 || sl_stan_be32(p) != 0 ||
        sl_stan_wire_region(data, bytes, 0, &file.first_tile) < 0 ||
        file.first_tile < 12 || file.first_tile > bytes - 8)
        return -1;
    for (i = 0; 4 + 4 * i < file.first_tile; i++) {
        if (sl_stan_wire_region(data, bytes, i, &offset) < 0)
            return -1;
        if (!offset)
            break;
        if (offset < file.first_tile)
            return -1;
        file.region_count++;
    }
    if (!file.region_count || 4 + 4 * i >= file.first_tile ||
        file.first_tile != (4 + 4 * (i + 1)))
        return -1;
    offset = file.first_tile;
    while (offset <= bytes - 8 && sl_stan_be32(p + offset) != 0) {
        size_t points = p[offset + 6] >> 4;
        size_t tile_bytes = 8 + points * 8;
        /* The retail Cat clipping file contains a zero-point marker tile;
         * the original size table reserves 0x20 bytes for counts 0-3. */
        if (points > 10 || p[offset + 3] >= 139)
            return -1;
        if (tile_bytes < 32)
            tile_bytes = 32;
        if (tile_bytes > bytes - offset)
            return -1;
        offset += tile_bytes;
        file.tile_count++;
    }
    if (offset > bytes - 8 || !file.tile_count)
        return -1;
    file.tile_end = offset;
    *out = file;
    return 0;
}
