#ifndef SL_BG_WIRE_H
#define SL_BG_WIRE_H

#include <stddef.h>
#include <stdint.h>

/* Background file addresses are 32-bit segment-0f values. These types describe
 * cartridge bytes, never the layout of a native pointer-bearing structure. */
typedef struct {
    size_t rooms;
    size_t portals;
    size_t visibility;
    size_t environment;
    size_t prefix_bytes;
} sl_bg_wire_header;

typedef struct {
    uint32_t point;
    uint32_t primary;
    uint32_t secondary;
    float position[3];
} sl_bg_wire_room;

typedef struct {
    size_t polygon;
    uint8_t room1;
    uint8_t room2;
    uint8_t controls1;
    uint8_t controls2;
    uint8_t points;
} sl_bg_wire_portal;

/* The first 0x40 bytes suffice to determine the memory-resident prefix. */
int sl_bg_wire_header_read(const void *data, size_t bytes, size_t file_bytes,
                           sl_bg_wire_header *out);
int sl_bg_wire_room_read(const void *data, size_t bytes, size_t file_bytes,
                         const sl_bg_wire_header *header, size_t index,
                         sl_bg_wire_room *out);
/* Returns a count including the terminal room record. */
int sl_bg_wire_room_count(const void *data, size_t bytes, size_t file_bytes,
                          const sl_bg_wire_header *header, size_t *count);
int sl_bg_wire_portal_read(const void *data, size_t bytes,
                           const sl_bg_wire_header *header, size_t index,
                           sl_bg_wire_portal *out);
/* Returns a count excluding the terminal all-zero portal record. */
int sl_bg_wire_portal_count(const void *data, size_t bytes,
                            const sl_bg_wire_header *header, size_t *count);

#endif
