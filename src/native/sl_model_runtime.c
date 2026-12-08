#include "sl_model_runtime.h"
#include "sl_model_decode_file.h"
#include "sl_host_alloc.h"

typedef struct sl_model_runtime_entry {
    ModelFileHeader *header;
    sl_model_native_file file;
    void *gdl_storage;
    size_t gdl_bytes;
    struct sl_model_runtime_entry *next;
} sl_model_runtime_entry;

static sl_model_runtime_entry *sl_model_runtime_entries;

const void *sl_model_runtime_wire(const ModelFileHeader *header)
{
    sl_model_runtime_entry *entry;
    for (entry = sl_model_runtime_entries; entry; entry = entry->next)
        if (entry->header == header)
            return entry->file.wire;
    return NULL;
}

void sl_model_runtime_reset(void)
{
    sl_model_runtime_entry *entry = sl_model_runtime_entries;
    sl_model_runtime_entries = NULL;
    while (entry) {
        sl_model_runtime_entry *next = entry->next;
        sl_model_native_file_free(&entry->file);
        free(entry->gdl_storage);
        free(entry);
        entry = next;
    }
}

int sl_model_runtime_own_gdl(ModelFileHeader *header, void *storage, size_t bytes)
{
    sl_model_runtime_entry *entry;
    if (!header || !storage || !bytes) return -1;
    for (entry = sl_model_runtime_entries; entry; entry = entry->next) {
        if (entry->header == header) {
            free(entry->gdl_storage);
            entry->gdl_storage = storage;
            entry->gdl_bytes = bytes;
            return 0;
        }
    }
    return -1;
}

int sl_model_runtime_gdl_contains(uintptr_t address, size_t bytes)
{
    sl_model_runtime_entry *entry;
    for (entry = sl_model_runtime_entries; entry; entry = entry->next) {
        uintptr_t start = (uintptr_t)entry->gdl_storage;
        if (start && address >= start &&
            address - start <= entry->gdl_bytes &&
            bytes <= entry->gdl_bytes - (address - start))
            return 1;
    }
    return 0;
}

int sl_model_runtime_pack_render_vertices(uintptr_t source, size_t count,
                                          void *destination, size_t bytes,
                                          size_t *source_stride)
{
    sl_model_runtime_entry *entry;
    for (entry = sl_model_runtime_entries; entry; entry = entry->next) {
        int found = sl_model_native_file_pack_render_vertices(&entry->file,
                         source, count, destination, bytes, source_stride);
        if (found) return found;
    }
    return 0;
}

int sl_model_runtime_bind(ModelFileHeader *header, const void *wire, size_t bytes)
{
    sl_model_runtime_entry *entry;
    sl_model_native_file decoded = {0};
    if (!header || !wire || header->numSwitches < 0 || header->numtextures < 0 ||
        sl_model_decode_file(wire, bytes, (size_t)header->numSwitches,
                             (size_t)header->numtextures, &decoded) < 0)
        return -1;

    for (entry = sl_model_runtime_entries; entry; entry = entry->next)
        if (entry->header == header)
            break;
    if (!entry) {
        entry = (sl_model_runtime_entry *)calloc(1, sizeof(*entry));
        if (!entry) {
            sl_model_native_file_free(&decoded);
            return -1;
        }
        entry->header = header;
        entry->next = sl_model_runtime_entries;
        sl_model_runtime_entries = entry;
    } else {
        sl_model_native_file_free(&entry->file);
        free(entry->gdl_storage);
        entry->gdl_storage = NULL;
        entry->gdl_bytes = 0;
    }
    entry->file = decoded;
    header->RootNode = &entry->file.graph.nodes[0];
    header->Switches = entry->file.graph.switches;
    header->Textures = entry->file.textures;
    return 0;
}
