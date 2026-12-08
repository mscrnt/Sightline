#ifndef SL_MODEL_WIRE_H
#define SL_MODEL_WIRE_H

#include <stddef.h>
#include <stdint.h>

#define SL_MODEL_WIRE_NULL ((size_t)-1)

/* Cartridge model data uses 32-bit segment-05 addresses, independent of the
 * width of native ModelNode and ModelRoData pointers. Null references become
 * SL_MODEL_WIRE_NULL so an address of segment-05 offset zero remains distinct.
 * These readers never mutate the source file. Return 0 on success, -1 on
 * invalid input. */
typedef struct {
    uint16_t opcode;
    size_t data;
    size_t parent;
    size_t next;
    size_t prev;
    size_t child;
} sl_model_wire_node;

typedef struct {
    size_t offset;
    sl_model_wire_node node;
} sl_model_wire_entry;

int sl_model_wire_root(size_t bytes, size_t switches, size_t textures,
                       size_t *root);
int sl_model_wire_ref(const void *data, size_t bytes, uint32_t value,
                      size_t span, size_t *offset);
int sl_model_wire_switch(const void *data, size_t bytes, size_t index,
                         size_t *offset);
int sl_model_wire_node_at(const void *data, size_t bytes, size_t offset,
                          sl_model_wire_node *node);
int sl_model_wire_scan(const void *data, size_t bytes, size_t switches,
                       size_t textures, sl_model_wire_entry *entries,
                       size_t capacity, size_t *count);

#endif
