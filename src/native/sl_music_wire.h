#ifndef SL_MUSIC_WIRE_H
#define SL_MUSIC_WIRE_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t offset;
    uint16_t uncompressed_bytes;
    uint16_t compressed_bytes;
} sl_music_wire_entry;

/* Music directory: a 4-byte header followed by 8-byte big-endian entries. */
int sl_music_wire_count(const void *data, size_t bytes, size_t *count);
int sl_music_wire_read(const void *data, size_t bytes, size_t index,
                       sl_music_wire_entry *entry);

#endif
