#ifndef SL_GFX_WIRE_H
#define SL_GFX_WIRE_H

#include <stddef.h>
#include <stdint.h>

/* ROM display lists contain 8-byte, big-endian packets. Native Gfx contains
 * two pointer-width words. Keep the wire/host conversion at this boundary. */
int sl_gfx_wire_expand(const void *source, size_t source_bytes,
                       uintptr_t *destination, size_t destination_packets);

#endif
