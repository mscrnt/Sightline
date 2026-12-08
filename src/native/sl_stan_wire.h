#ifndef SL_STAN_WIRE_H
#define SL_STAN_WIRE_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    size_t first_tile;
    size_t region_count;
    size_t tile_count;
    size_t tile_end;
} sl_stan_wire_file;

/* Parse the decompressed cartridge clipping file without host pointers or
 * in-place modification. The region list includes the first-tile entry. */
int sl_stan_wire_scan(const void *data, size_t bytes, sl_stan_wire_file *out);
int sl_stan_wire_region(const void *data, size_t bytes, size_t index,
                        size_t *offset);

#endif
