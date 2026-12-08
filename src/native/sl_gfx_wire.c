#include "sl_gfx_wire.h"

int sl_gfx_wire_expand(const void *source, size_t source_bytes,
                       uintptr_t *destination, size_t destination_packets)
{
    const uint8_t *bytes = (const uint8_t *)source;
    size_t count;
    size_t i;

    if (source == 0 || destination == 0 || source_bytes == 0 ||
        (source_bytes & 7) != 0) {
        return 0;
    }
    count = source_bytes / 8;
    if (count > destination_packets) {
        return 0;
    }
    for (i = 0; i < count; i++) {
        const uint8_t *packet = bytes + i * 8;
        destination[i * 2] = ((uint32_t)packet[0] << 24) |
                             ((uint32_t)packet[1] << 16) |
                             ((uint32_t)packet[2] << 8) | packet[3];
        destination[i * 2 + 1] = ((uint32_t)packet[4] << 24) |
                                 ((uint32_t)packet[5] << 16) |
                                 ((uint32_t)packet[6] << 8) | packet[7];
    }
    return 1;
}
