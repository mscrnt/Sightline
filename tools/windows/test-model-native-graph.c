#include <stdio.h>
#include "sl_model_decode_graph.h"

static void ref(unsigned char *p, unsigned offset)
{
    p[0] = 5;
    p[1] = (unsigned char)(offset >> 16);
    p[2] = (unsigned char)(offset >> 8);
    p[3] = (unsigned char)offset;
}

int main(void)
{
    unsigned char wire[112] = {0};
    sl_model_native_graph graph = {0};


    /* One switch and texture, root at 16, child at 40. */
    ref(wire, 40);
    wire[17] = 2;
    ref(wire + 20, 72);
    ref(wire + 36, 40);
    wire[41] = 23;
    ref(wire + 44, 100);
    ref(wire + 48, 16);


    if (sl_model_decode_graph(wire, sizeof(wire), 1, 1, &graph) ||
        graph.node_count != 2 || graph.switch_count != 1 ||
        graph.nodes[0].Opcode != 2 || graph.nodes[1].Opcode != 23 ||
        graph.nodes[0].Child != &graph.nodes[1] ||
        graph.nodes[1].Parent != &graph.nodes[0] ||
        graph.switches[0] != &graph.nodes[1] ||
        graph.node_offsets[0] != 16 || graph.data_offsets[1] != 100 ||
        graph.nodes[0].Data || graph.nodes[1].Data)
        return 1;
    sl_model_native_graph_free(&graph);
    if (graph.nodes || graph.switches || graph.node_count)
        return 2;

    ref(wire + 36, 109); /* Child record cannot fit at the new offset. */
    if (sl_model_decode_graph(wire, sizeof(wire), 1, 1, &graph) == 0)
        return 3;
    puts("model native node graph: OK");
    return 0;
}
