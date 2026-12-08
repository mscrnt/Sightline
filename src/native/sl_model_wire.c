#include "sl_model_wire.h"

static uint16_t sl_be16(const unsigned char *p)
{
    return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

static uint32_t sl_be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}

static size_t sl_model_wire_data_bytes(unsigned opcode)
{
    switch (opcode) {
    case 1: return 16; /* header */
    case 2: return 28; /* group */
    case 4: return 20; /* display list */
    case 8: return 16; /* LOD */
    case 9: return 36; /* BSP */
    case 10: return 28; /* bounding box */
    case 12: return 40; /* gunfire */
    case 13: return 32; /* shadow */
    case 15: return 28; /* interlink */
    case 18: return 8; /* switch */
    case 21: return 20; /* simple group */
    case 22: return 16; /* primary display list */
    case 23: return 2; /* head placeholder */
    case 24: return 32; /* collision display list */
    default: return 0;
    }
}

int sl_model_wire_root(size_t bytes, size_t switches, size_t textures,
                       size_t *root)
{
    size_t start;
    if (!root || switches > bytes / 4)
        return -1;
    start = switches * 4;
    if (textures > (bytes - start) / 12)
        return -1;
    start += textures * 12;
    if (start > bytes || bytes - start < 24)
        return -1;
    *root = start;
    return 0;
}

int sl_model_wire_ref(const void *data, size_t bytes, uint32_t value,
                      size_t span, size_t *offset)
{
    size_t at;
    if (!data || !offset)
        return -1;
    if (!value) {
        *offset = SL_MODEL_WIRE_NULL;
        return 0;
    }
    if ((value >> 24) != 5)
        return -1;
    at = value & 0xffffff;
    if (at > bytes || span > bytes - at)
        return -1;
    *offset = at;
    return 0;
}

int sl_model_wire_switch(const void *data, size_t bytes, size_t index,
                         size_t *offset)
{
    const unsigned char *p = (const unsigned char *)data;
    if (!p || index >= bytes / 4)
        return -1;
    return sl_model_wire_ref(data, bytes, sl_be32(p + index * 4),
                             24, offset);
}

int sl_model_wire_node_at(const void *data, size_t bytes, size_t offset,
                          sl_model_wire_node *node)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t refs[5];
    size_t data_bytes;
    unsigned i;
    if (!p || !node || offset % 4 || offset > bytes || bytes - offset < 24)
        return -1;
    data_bytes = sl_model_wire_data_bytes(sl_be16(p + offset) & 0xff);
    if (!data_bytes)
        return -1;
    for (i = 0; i < 5; i++) {
        uint32_t value = sl_be32(p + offset + 4 + i * 4);
        size_t span = i == 0 ? data_bytes : 24;
        if (i == 0 && !value)
            return -1;
        if (sl_model_wire_ref(data, bytes, value, span, &refs[i]) < 0)
            return -1;
        if (value && refs[i] % 4)
            return -1;
    }
    node->opcode = sl_be16(p + offset);
    node->data = refs[0];
    node->parent = refs[1];
    node->next = refs[2];
    node->prev = refs[3];
    node->child = refs[4];
    return 0;
}

int sl_model_wire_scan(const void *data, size_t bytes, size_t switches,
                       size_t textures, sl_model_wire_entry *entries,
                       size_t capacity, size_t *count)
{
    size_t root, discovered, at, i, j, offset;
    size_t links[4];
    if (!entries || !count || capacity == 0 ||
        sl_model_wire_root(bytes, switches, textures, &root) < 0)
        return -1;
    entries[0].offset = root;
    discovered = 1;
    for (at = 0; at < discovered; at++) {
        sl_model_wire_node *node = &entries[at].node;
        if (sl_model_wire_node_at(data, bytes, entries[at].offset, node) < 0)
            return -1;
        links[0] = node->parent;
        links[1] = node->next;
        links[2] = node->prev;
        links[3] = node->child;
        for (i = 0; i < 4; i++) {
            offset = links[i];
            if (offset == SL_MODEL_WIRE_NULL)
                continue;
            for (j = 0; j < discovered; j++)
                if (entries[j].offset == offset)
                    break;
            if (j == discovered) {
                if (discovered == capacity)
                    return -1;
                entries[discovered++].offset = offset;
            }
        }
    }
    for (i = 0; i < switches; i++) {
        if (sl_model_wire_switch(data, bytes, i, &offset) < 0)
            return -1;
        if (offset == SL_MODEL_WIRE_NULL)
            continue;
        for (j = 0; j < discovered; j++)
            if (entries[j].offset == offset)
                break;
        if (j == discovered)
            return -1;
    }
    *count = discovered;
    return 0;
}
