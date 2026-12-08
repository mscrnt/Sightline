#include "sl_model_decode_graph.h"
#include "sl_model_wire.h"
#include "sl_host_alloc.h"

#include <stddef.h>
/* The decomp's include/string.h also omits memset. */
extern void *memset(void *pointer, int value, size_t bytes);

static ModelNode *sl_graph_node_at(const sl_model_native_graph *graph,
                                   size_t offset)
{
    size_t i;
    if (offset == SL_MODEL_WIRE_NULL)
        return NULL;
    for (i = 0; i < graph->node_count; i++)
        if (graph->node_offsets[i] == offset)
            return &graph->nodes[i];
    return NULL;
}

void sl_model_native_graph_free(sl_model_native_graph *graph)
{
    if (!graph)
        return;
    free(graph->nodes);
    free(graph->switches);
    free(graph->node_offsets);
    free(graph->data_offsets);
    memset(graph, 0, sizeof(*graph));
}

int sl_model_decode_graph(const void *wire, size_t bytes,
                          size_t switch_count, size_t texture_count,
                          sl_model_native_graph *out)
{
    sl_model_wire_entry *entries = NULL;
    sl_model_native_graph result;
    size_t capacity, count, i, offset;
    const sl_model_wire_node *record;

    if (!wire || !out || bytes < 24 || bytes > 0x1000000 ||
        switch_count > bytes / 4)
        return -1;
    memset(&result, 0, sizeof(result));
    capacity = bytes / 24 + 1;
    entries = (sl_model_wire_entry *)calloc(capacity, sizeof(*entries));
    if (!entries || sl_model_wire_scan(wire, bytes, switch_count,
                                        texture_count, entries,
                                        capacity, &count) < 0)
        goto fail;

    result.nodes = (ModelNode *)calloc(count, sizeof(*result.nodes));
    result.node_offsets = (size_t *)calloc(count, sizeof(*result.node_offsets));
    result.data_offsets = (size_t *)calloc(count, sizeof(*result.data_offsets));
    /* calloc(0) is allowed to return NULL; keep an allocated sentinel so the
     * ownership and failure paths do not depend on that implementation choice. */
    result.switches = (ModelNode **)calloc(switch_count ? switch_count : 1,
                                           sizeof(*result.switches));
    if (!result.nodes || !result.node_offsets || !result.data_offsets ||
        !result.switches)
        goto fail;
    result.node_count = count;
    result.switch_count = switch_count;

    for (i = 0; i < count; i++) {
        record = &entries[i].node;
        result.node_offsets[i] = entries[i].offset;
        result.data_offsets[i] = record->data;
        result.nodes[i].Opcode = record->opcode;
        /* Data is a native union, not a cartridge byte pointer. */
        result.nodes[i].Data = NULL;
    }
    for (i = 0; i < count; i++) {
        record = &entries[i].node;
        result.nodes[i].Parent = sl_graph_node_at(&result, record->parent);
        result.nodes[i].Next = sl_graph_node_at(&result, record->next);
        result.nodes[i].Prev = sl_graph_node_at(&result, record->prev);
        result.nodes[i].Child = sl_graph_node_at(&result, record->child);
        if ((record->parent != SL_MODEL_WIRE_NULL && !result.nodes[i].Parent) ||
            (record->next != SL_MODEL_WIRE_NULL && !result.nodes[i].Next) ||
            (record->prev != SL_MODEL_WIRE_NULL && !result.nodes[i].Prev) ||
            (record->child != SL_MODEL_WIRE_NULL && !result.nodes[i].Child))
            goto fail;
    }
    for (i = 0; i < switch_count; i++) {
        if (sl_model_wire_switch(wire, bytes, i, &offset) < 0)
            goto fail;
        result.switches[i] = sl_graph_node_at(&result, offset);
        if (offset != SL_MODEL_WIRE_NULL && !result.switches[i])
            goto fail;
    }
    free(entries);
    *out = result;
    return 0;

fail:
    free(entries);
    sl_model_native_graph_free(&result);
    return -1;
}
