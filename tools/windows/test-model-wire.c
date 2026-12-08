#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "../../src/native/sl_model_wire.h"

int main(void)
{
    unsigned char file[80] = {0};
    sl_model_wire_node node;
    sl_model_wire_entry entries[2];
    size_t offset;
    size_t count;

    /* One switch at 0, one texture at 4..15, root node at 16, data at 40. */
    file[0] = 5; file[3] = 16;
    file[16] = 0; file[17] = 2;
    file[20] = 5; file[23] = 40;
    if (sl_model_wire_root(sizeof file, 1, 1, &offset) || offset != 16 ||
        sl_model_wire_switch(file, sizeof file, 0, &offset) || offset != 16 ||
        sl_model_wire_node_at(file, sizeof file, 16, &node) ||
        node.opcode != 2 || node.data != 40 ||
        node.parent != SL_MODEL_WIRE_NULL ||
        node.child != SL_MODEL_WIRE_NULL ||
        sl_model_wire_scan(file, sizeof file, 1, 1, entries, 2, &count) ||
        count != 1 || entries[0].offset != 16)
        return 1;
    file[24] = 5; /* A reference to offset zero is distinct from null. */
    if (sl_model_wire_node_at(file, sizeof file, 16, &node) || node.parent != 0 ||
        sl_model_wire_ref(file, sizeof file, 0, 0, &offset) ||
        offset != SL_MODEL_WIRE_NULL)
        return 5;
    file[24] = 0;
    if (sl_model_wire_root(sizeof file, 13, 1, &offset) == 0 ||
        sl_model_wire_switch(file, 16, 0, &offset) == 0 ||
        sl_model_wire_node_at(file, sizeof file, 60, &node) == 0)
        return 2;
    file[20] = 4;
    if (sl_model_wire_node_at(file, sizeof file, 16, &node) == 0)
        return 3;
    file[20] = 5; file[23] = 63;
    if (sl_model_wire_node_at(file, sizeof file, 16, &node) == 0)
        return 4;
    puts("model wire reader: OK");
    return 0;
}
