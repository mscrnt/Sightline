#include "sl_model_decode_file.h"
#include "sl_model_wire.h"
#include "sl_host_alloc.h"

#include <stdint.h>
#include <string.h>

typedef struct {
    size_t offset;
    size_t count;
    unsigned kind;
    void *data;
} sl_model_span;

enum { SL_MODEL_RENDER_VERTEX = 1, SL_MODEL_COLLISION_VERTEX = 2,
       SL_MODEL_POINT_USAGE = 3, SL_MODEL_IMAGE = 4 };

typedef struct {
    s16 x, y, z;
    u16 flag;
    s16 s, t;
    u8 r, g, b, a;
} sl_packed_render_vertex;
typedef char sl_packed_render_vertex_size_check[
    sizeof(sl_packed_render_vertex) == 16 ? 1 : -1];

int sl_model_native_file_pack_render_vertices(const sl_model_native_file *file,
                                              uintptr_t source, size_t count,
                                              void *destination, size_t bytes,
                                              size_t *source_stride)
{
    const sl_model_span *spans;
    size_t i;
    if (!file || !file->spans || !source) return 0;
    spans = (const sl_model_span *)file->spans;
    for (i = 0; i < file->span_count; i++) {
        uintptr_t start = (uintptr_t)spans[i].data;
        size_t offset;
        if (spans[i].kind != SL_MODEL_RENDER_VERTEX ||
            source < start || source - start >= spans[i].count * sizeof(Vertex))
            continue;
        offset = (size_t)(source - start);
        if (!destination || !source_stride || offset % sizeof(Vertex) != 0 ||
            count > spans[i].count - offset / sizeof(Vertex) ||
            count > bytes / sizeof(sl_packed_render_vertex))
            return -1;
        if (sl_model_pack_host_render_vertices(source, count, destination,
                                               bytes) < 0)
            return -1;
        *source_stride = sizeof(Vertex);
        return 1;
    }
    return 0;
}

int sl_model_pack_host_render_vertices(uintptr_t source, size_t count,
                                      void *destination, size_t bytes)
{
    const Vertex *vertices = (const Vertex *)source;
    sl_packed_render_vertex *packed = (sl_packed_render_vertex *)destination;
    size_t j;
    if (!source || !destination || count > bytes / sizeof(*packed)) return -1;
    for (j = 0; j < count; j++) {
        packed[j].x = vertices[j].coord.x;
        packed[j].y = vertices[j].coord.y;
        packed[j].z = vertices[j].coord.z;
        packed[j].flag = (u16)vertices[j].index;
        packed[j].s = vertices[j].s;
        packed[j].t = vertices[j].t;
        packed[j].r = vertices[j].r;
        packed[j].g = vertices[j].g;
        packed[j].b = vertices[j].b;
        packed[j].a = vertices[j].a;
    }
    return 0;
}

size_t sl_model_host_render_vertex_stride(void)
{
    return sizeof(Vertex);
}

static uint16_t sl_m16(const unsigned char *p)
{
    return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

static uint32_t sl_m32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}

static float sl_mfloat(const unsigned char *p)
{
    uint32_t bits = sl_m32(p);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void sl_mcoord3(coord3d *out, const unsigned char *p)
{
    out->f[0] = sl_mfloat(p);
    out->f[1] = sl_mfloat(p + 4);
    out->f[2] = sl_mfloat(p + 8);
}

static ModelNode *sl_mnode(const sl_model_native_file *file, uint32_t value)
{
    size_t offset, i;
    if (!value || sl_model_wire_ref(file->wire, file->wire_bytes,
                                    value, 24, &offset) < 0)
        return NULL;
    for (i = 0; i < file->graph.node_count; i++)
        if (file->graph.node_offsets[i] == offset)
            return &file->graph.nodes[i];
    return NULL;
}

static int sl_mnoderef(const sl_model_native_file *file, uint32_t value,
                       ModelNode **out)
{
    *out = sl_mnode(file, value);
    return value && !*out ? -1 : 0;
}

static int sl_mgfxref(const sl_model_native_file *file, uint32_t value,
                      Gfx **out)
{
    size_t offset;
    if (sl_model_wire_ref(file->wire, file->wire_bytes, value,
                          8, &offset) < 0)
        return -1;
    /* Display-list words retain their segment-05 token until texture/DL
     * processing. The token is a 32-bit wire address, not a host pointer. */
    *out = (Gfx *)(uintptr_t)value;
    return 0;
}

static void *sl_mspan(sl_model_native_file *file, uint32_t value,
                      size_t count, unsigned kind)
{
    sl_model_span *spans = (sl_model_span *)file->spans;
    size_t offset, stride, item_size, i;
    const unsigned char *p;
    void *result;
    if (!value)
        return count ? NULL : (void *)1; /* non-NULL success sentinel */
    stride = kind == SL_MODEL_POINT_USAGE ? 2 :
             kind == SL_MODEL_IMAGE ? 12 : 16;
    item_size = kind == SL_MODEL_POINT_USAGE ? sizeof(s16) :
                kind == SL_MODEL_IMAGE ? sizeof(sImageTableEntry) : sizeof(Vertex);
    if (!count)
        return sl_model_wire_ref(file->wire, file->wire_bytes, value,
                                  0, &offset) == 0 ? (void *)1 : NULL;
    if (!count || count > file->wire_bytes / stride ||
        sl_model_wire_ref(file->wire, file->wire_bytes, value,
                          count * stride, &offset) < 0)
        return NULL;
    for (i = 0; i < file->span_count; i++) {
        if (spans[i].offset == offset && spans[i].kind == kind)
            return spans[i].count == count ? spans[i].data : NULL;
    }
    if (file->span_count == file->span_capacity)
        return NULL;
    result = calloc(count, item_size);
    if (!result)
        return NULL;
    spans[file->span_count].offset = offset;
    spans[file->span_count].count = count;
    spans[file->span_count].kind = kind;
    spans[file->span_count].data = result;
    file->span_count++;
    p = file->wire + offset;
    for (i = 0; i < count; i++) {
        if (kind == SL_MODEL_IMAGE) {
            sImageTableEntry *image = &((sImageTableEntry *)result)[i];
            const unsigned char *q = p + i * 12;
            image->index = sl_m32(q);
            image->width = q[4]; image->height = q[5];
            image->level = q[6]; image->format = q[7];
            image->depth = q[8]; image->flagsS = q[9];
            image->flagsT = q[10]; image->pad = q[11];
        } else if (kind == SL_MODEL_POINT_USAGE) {
            ((s16 *)result)[i] = (s16)sl_m16(p + i * 2);
            if (((s16 *)result)[i] < -1 ||
                (((s16 *)result)[i] >= 0 &&
                 (size_t)((s16 *)result)[i] >= count))
                return NULL;
        } else {
            Vertex *v = &((Vertex *)result)[i];
            const unsigned char *q = p + i * 16;
            v->coord.x = (s16)sl_m16(q);
            v->coord.y = (s16)sl_m16(q + 2);
            v->coord.z = (s16)sl_m16(q + 4);
            v->index = (s16)sl_m16(q + 6);
            if (kind == SL_MODEL_RENDER_VERTEX) {
                v->s = (s16)sl_m16(q + 8);
                v->t = (s16)sl_m16(q + 10);
                v->r = q[12]; v->g = q[13];
                v->b = q[14]; v->a = q[15];
            } else {
                ModelNode *related;
                if (sl_mnoderef(file, sl_m32(q + 8), &related) < 0)
                    return NULL;
                v->CollisionRelatedNode = related;
                v->CollisionRelatedIndex = (s16)sl_m16(q + 12);
                v->CollisionReserved = (s16)sl_m16(q + 14);
            }
        }
    }
    return result;
}

void sl_model_native_file_free(sl_model_native_file *file)
{
    sl_model_span *spans;
    size_t i;
    if (!file)
        return;
    spans = (sl_model_span *)file->spans;
    for (i = 0; i < file->span_count; i++)
        free(spans[i].data);
    free(spans);
    free(file->textures);
    free(file->data);
    sl_model_native_graph_free(&file->graph);
    /* include/string.h does not declare memset in this build class. */
    file->data = NULL;
    file->textures = NULL;
    file->wire = NULL;
    file->wire_bytes = 0;
    file->spans = NULL;
    file->span_count = file->span_capacity = 0;
}

static int sl_mdecode_data(sl_model_native_file *file, size_t index)
{
    const unsigned char *p = file->wire + file->graph.data_offsets[index];
    union ModelRoData *ro = &file->data[index];
    unsigned opcode = file->graph.nodes[index].Opcode & 0xff;
    uint32_t value;
    void *array;
    size_t count, i;

    switch (opcode) {
    case MODELNODE_OPCODE_HEADER:
        ro->Header.AnimPart = sl_m16(p);
        ro->Header.MatrixIndex = (s16)sl_m16(p + 2);
        if (sl_mnoderef(file, sl_m32(p + 4),
                        &ro->Header.FirstGroupNode) < 0) return -1;
        ro->Header.Group1 = sl_m16(p + 8);
        ro->Header.Group2 = sl_m16(p + 10);
        ro->Header.RwDataIndex = sl_m16(p + 12);
        ro->Header.reserved = sl_m16(p + 14);
        break;
    case MODELNODE_OPCODE_GROUP:
        sl_mcoord3(&ro->Group.Origin, p);
        ro->Group.JointID = sl_m16(p + 12);
        ro->Group.MatrixID0 = (s16)sl_m16(p + 14);
        ro->Group.MatrixID1 = (s16)sl_m16(p + 16);
        ro->Group.MatrixID2 = (s16)sl_m16(p + 18);
        if (sl_mnoderef(file, sl_m32(p + 20),
                        &ro->Group.ChildGroupNode) < 0) return -1;
        ro->Group.BoundingVolumeRadius = sl_mfloat(p + 24);
        break;
    case MODELNODE_OPCODE_DL:
        if (sl_mgfxref(file, sl_m32(p), &ro->DisplayList.Primary) < 0 ||
            sl_mgfxref(file, sl_m32(p + 4),
                       &ro->DisplayList.Secondary) < 0) return -1;
        ro->DisplayList.BaseAddr = (void *)file->wire;
        count = sl_m16(p + 16);
        ro->DisplayList.numVertices = (u16)count;
        ro->DisplayList.ModelType = (s8)p[18];
        value = sl_m32(p + 12);
        array = sl_mspan(file, value, count, SL_MODEL_RENDER_VERTEX);
        if (!array) return -1;
        ro->DisplayList.Vertices = value && count ? (Vertex *)array : NULL;
        break;
    case MODELNODE_OPCODE_LOD:
        ro->LOD.MinDistance = sl_mfloat(p);
        ro->LOD.MaxDistance = sl_mfloat(p + 4);
        if (sl_mnoderef(file, sl_m32(p + 8),
                        &ro->LOD.Affects) < 0) return -1;
        ro->LOD.RwDataIndex = sl_m16(p + 12);
        ro->LOD.reserved = sl_m16(p + 14);
        /* The original promotion pass makes Affects the effective child. */
        file->graph.nodes[index].Child = ro->LOD.Affects;
        break;
    case MODELNODE_OPCODE_BSP:
        sl_mcoord3(&ro->BSP.Point, p);
        sl_mcoord3(&ro->BSP.Vector, p + 12);
        if (sl_mnoderef(file, sl_m32(p + 24),
                        &ro->BSP.leftChild) < 0 ||
            sl_mnoderef(file, sl_m32(p + 28),
                        &ro->BSP.rightChild) < 0) return -1;
        ro->BSP.reserved = (s16)sl_m16(p + 32);
        ro->BSP.RwDataIndex = sl_m16(p + 34);
        break;
    case MODELNODE_OPCODE_BBOX:
        ro->BoundingBox.ModelNumber = sl_m32(p);
        for (i = 0; i < 6; i++)
            ro->BoundingBox.Bounds.AsArray[i] = sl_mfloat(p + 4 + i * 4);
        break;
    case MODELNODE_OPCODE_GUNFIRE:
        sl_mcoord3(&ro->Gunfire.Offset, p);
        sl_mcoord3(&ro->Gunfire.Size, p + 12);
        value = sl_m32(p + 24);
        array = sl_mspan(file, value, 1, SL_MODEL_IMAGE);
        if (value && !array) return -1;
        ro->Gunfire.Image = value ? array : NULL;
        ro->Gunfire.Scale = sl_mfloat(p + 28);
        ro->Gunfire.RwDataIndex = sl_m16(p + 32);
        ro->Gunfire.reserved = sl_m16(p + 34);
#ifdef _WIN64
        ro->Gunfire.BaseAddr = (void *)file->wire;
#else
        ro->Gunfire.BaseAddr = (u32)(uintptr_t)file->wire;
#endif
        break;
    case MODELNODE_OPCODE_SHADOW:
        ro->Shadow.pos.f[0] = sl_mfloat(p);
        ro->Shadow.pos.f[1] = sl_mfloat(p + 4);
        ro->Shadow.size.f[0] = sl_mfloat(p + 8);
        ro->Shadow.size.f[1] = sl_mfloat(p + 12);
        value = sl_m32(p + 16);
        array = sl_mspan(file, value, 1, SL_MODEL_IMAGE);
        if (value && !array) return -1;
        ro->Shadow.image = value ? array : NULL;
        if (sl_mnoderef(file, sl_m32(p + 20),
                        &ro->Shadow.HeaderNode) < 0) return -1;
        ro->Shadow.Scale = sl_mfloat(p + 24);
        ro->Shadow.BaseAddr = (void *)file->wire;
        break;
    case MODELNODE_OPCODE_INTERLINK:
        sl_mcoord3(&ro->Interlinkage.pos, p);
        sl_mcoord3(&ro->Interlinkage.pos2, p + 12);
        ro->Interlinkage.Scale = sl_mfloat(p + 24);
        break;
    case MODELNODE_OPCODE_SWITCH:
        if (sl_mnoderef(file, sl_m32(p),
                        &ro->Switch.Controls) < 0) return -1;
        ro->Switch.RwDataIndex = sl_m16(p + 4);
        ro->Switch.reserved = sl_m16(p + 6);
        break;
    case MODELNODE_OPCODE_GROUPSIMPLE:
        sl_mcoord3(&ro->GroupSimple.Origin, p);
        ro->GroupSimple.Group1 = (s16)sl_m16(p + 12);
        ro->GroupSimple.Group2 = sl_m16(p + 14);
        ro->GroupSimple.BoundingVolumeRadius = sl_mfloat(p + 16);
        break;
    case MODELNODE_OPCODE_DLPRIMARY:
        count = sl_m32(p);
        if (count > file->wire_bytes / (4 * 16)) return -1;
        ro->DisplayListPrimary.numVertices = (s32)count;
        value = sl_m32(p + 4);
        array = sl_mspan(file, value, count * 4, SL_MODEL_RENDER_VERTEX);
        if (!array) return -1;
        ro->DisplayListPrimary.Vertices = value && count ? (Vertex *)array : NULL;
        if (sl_mgfxref(file, sl_m32(p + 8),
                       &ro->DisplayListPrimary.Primary) < 0) return -1;
        ro->DisplayListPrimary.BaseAddr = (void *)file->wire;
        break;
    case MODELNODE_OPCODE_HEAD:
        ro->HeadPlaceholder.RwDataIndex = sl_m16(p);
        break;
    case MODELNODE_OPCODE_DLCOLLISION:
        if (sl_mgfxref(file, sl_m32(p),
                       &ro->DisplayListCollisions.Primary) < 0 ||
            sl_mgfxref(file, sl_m32(p + 4),
                       &ro->DisplayListCollisions.Secondary) < 0) return -1;
        count = sl_m16(p + 12);
        if (count > 32767 || sl_m16(p + 14) > 32767) return -1;
        ro->DisplayListCollisions.numVertices = (s16)count;
        ro->DisplayListCollisions.numCollisionVertices = (s16)sl_m16(p + 14);
        value = sl_m32(p + 8);
        array = sl_mspan(file, value, count, SL_MODEL_RENDER_VERTEX);
        if (!array) return -1;
        ro->DisplayListCollisions.Vertices = value && count ? (Vertex *)array : NULL;
        value = sl_m32(p + 16);
        array = sl_mspan(file, value,
                         (size_t)ro->DisplayListCollisions.numCollisionVertices,
                         SL_MODEL_COLLISION_VERTEX);
        if (!array) return -1;
        ro->DisplayListCollisions.CollisionVertices =
            value && ro->DisplayListCollisions.numCollisionVertices
                ? (Vertex *)array : NULL;
        value = sl_m32(p + 20);
        array = sl_mspan(file, value, count, SL_MODEL_POINT_USAGE);
        if (!array) return -1;
        ro->DisplayListCollisions.PointUsage = value && count ? (s16 *)array : NULL;
        ro->DisplayListCollisions.ModelType = (s16)sl_m16(p + 24);
        ro->DisplayListCollisions.RwDataIndex = sl_m16(p + 26);
        ro->DisplayListCollisions.BaseAddr = (void *)file->wire;
        break;
    default:
        return -1;
    }
    return 0;
}

int sl_model_decode_file(const void *wire, size_t bytes,
                         size_t switch_count, size_t texture_count,
                         sl_model_native_file *out)
{
    sl_model_native_file file = {0};
    size_t i, texture_start;
    const unsigned char *p;
    if (!wire || !out || switch_count > bytes / 4 ||
        texture_count > (bytes - switch_count * 4) / 12)
        return -1;
    if (sl_model_decode_graph(wire, bytes, switch_count,
                              texture_count, &file.graph) < 0)
        return -1;
    file.wire = (const unsigned char *)wire;
    file.wire_bytes = bytes;
    file.data = (union ModelRoData *)calloc(file.graph.node_count,
                                             sizeof(*file.data));
    file.textures = (ModelFileTextures *)calloc(texture_count ? texture_count : 1,
                                                sizeof(*file.textures));
    if (file.graph.node_count > ((size_t)-1 - 1) / 3)
        goto fail;
    file.span_capacity = file.graph.node_count * 3 + 1;
    file.spans = calloc(file.span_capacity, sizeof(sl_model_span));
    if (!file.data || !file.textures || !file.spans)
        goto fail;
    texture_start = switch_count * 4;
    for (i = 0; i < texture_count; i++) {
        ModelFileTextures *texture = &file.textures[i];
        p = file.wire + texture_start + i * 12;
        texture->TextureID = sl_m32(p);
        texture->Width = p[4]; texture->Height = p[5];
        texture->MipMapTiles = p[6]; texture->Type = p[7];
        texture->RenderDepth = p[8]; texture->sflags = p[9];
        texture->tflags = p[10];
    }
    for (i = 0; i < file.graph.node_count; i++) {
        if (sl_mdecode_data(&file, i) < 0)
            goto fail;
        file.graph.nodes[i].Data = &file.data[i];
    }
    for (i = 0; i < file.graph.node_count; i++) {
        ModelNode *node = &file.graph.nodes[i];
        Vertex *points;
        s16 n, j;
        if ((node->Opcode & 0xff) != MODELNODE_OPCODE_DLCOLLISION)
            continue;
        points = node->Data->DisplayListCollisions.CollisionVertices;
        n = node->Data->DisplayListCollisions.numCollisionVertices;
        for (j = 0; j < n; j++) {
            ModelNode *related = (ModelNode *)points[j].CollisionRelatedNode;
            if (related && ((related->Opcode & 0xff) !=
                            MODELNODE_OPCODE_DLCOLLISION ||
                            points[j].CollisionRelatedIndex < 0 ||
                            points[j].CollisionRelatedIndex >=
                            related->Data->DisplayListCollisions.numCollisionVertices))
                goto fail;
        }
    }
    *out = file;
    return 0;
fail:
    sl_model_native_file_free(&file);
    return -1;
}
