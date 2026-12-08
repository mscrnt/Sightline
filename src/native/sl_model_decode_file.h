#ifndef SL_MODEL_DECODE_FILE_H
#define SL_MODEL_DECODE_FILE_H

#include "sl_model_decode_graph.h"

/* Host-width representation of one cartridge model. The source file remains
 * owned by the caller and must outlive this sidecar: display lists still
 * refer to its bytes. Image records are decoded into owned native storage.
 * A successful decode never changes the source bytes.
 * Initialize this struct to zero before the first decode. Release a successful
 * decode with sl_model_native_file_free before reusing it. */
typedef struct {
    sl_model_native_graph graph;
    union ModelRoData *data;
    ModelFileTextures *textures;
    const unsigned char *wire;
    size_t wire_bytes;
    void *spans; /* private owned vertex, point-usage, and image arrays */
    size_t span_count;
    size_t span_capacity;
} sl_model_native_file;

int sl_model_decode_file(const void *wire, size_t bytes,
                         size_t switch_count, size_t texture_count,
                         sl_model_native_file *out);
void sl_model_native_file_free(sl_model_native_file *file);
/* 1 = packed an owned render-vertex span, 0 = source is not owned by this
 * file, -1 = source starts in the span but the requested range is invalid. */
int sl_model_native_file_pack_render_vertices(const sl_model_native_file *file,
                                              uintptr_t source, size_t count,
                                              void *destination, size_t bytes,
                                              size_t *source_stride);
/* Pack a verified host Vertex span for a graphics command. The caller owns
 * source provenance and bounds; wire offsets are in 16-byte Vtx units. */
int sl_model_pack_host_render_vertices(uintptr_t source, size_t count,
                                      void *destination, size_t bytes);
size_t sl_model_host_render_vertex_stride(void);

#endif
