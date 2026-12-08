#ifndef SL_MODEL_DECODE_GRAPH_H
#define SL_MODEL_DECODE_GRAPH_H

#include <stddef.h>
#include <bondtypes.h>

/* First stage of the native model decoder. This owns host-width node and
 * switch arrays while the cartridge file remains the authority for offsets.
 * Data is deliberately NULL until the rodata/vertex decoder is complete;
 * this graph must not be handed to gameplay or rendering yet. */
typedef struct {
    ModelNode *nodes;
    ModelNode **switches;
    size_t *node_offsets;
    size_t *data_offsets;
    size_t node_count;
    size_t switch_count;
} sl_model_native_graph;

int sl_model_decode_graph(const void *wire, size_t bytes,
                          size_t switch_count, size_t texture_count,
                          sl_model_native_graph *out);
void sl_model_native_graph_free(sl_model_native_graph *graph);

#endif
