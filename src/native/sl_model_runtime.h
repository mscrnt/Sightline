#ifndef SL_MODEL_RUNTIME_H
#define SL_MODEL_RUNTIME_H

#include <stddef.h>
#include <stdint.h>
#include <bondtypes.h>

/* The decoded graph belongs to the header address, not to the header value:
 * weapon and character loaders copy ModelFileHeader before filling it. */
int sl_model_runtime_bind(ModelFileHeader *header, const void *wire, size_t bytes);
const void *sl_model_runtime_wire(const ModelFileHeader *header);
int sl_model_runtime_own_gdl(ModelFileHeader *header, void *storage, size_t bytes);
int sl_model_runtime_gdl_contains(uintptr_t address, size_t bytes);
int sl_model_runtime_pack_render_vertices(uintptr_t source, size_t count,
                                          void *destination, size_t bytes,
                                          size_t *source_stride);
void sl_model_runtime_reset(void);

#endif
