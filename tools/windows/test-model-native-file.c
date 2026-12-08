#include <stdint.h>
#include <stdio.h>
#include "sl_model_decode_file.h"
#include "sl_model_runtime.h"

static void word(unsigned char *p, uint32_t value)
{
    p[0] = (unsigned char)(value >> 24);
    p[1] = (unsigned char)(value >> 16);
    p[2] = (unsigned char)(value >> 8);
    p[3] = (unsigned char)value;
}

static void ref(unsigned char *p, unsigned offset)
{
    word(p, 0x05000000u | offset);
}

int main(void)
{
    unsigned char wire[192] = {0};
    unsigned char before[192];
    sl_model_native_file file = {0};
    ModelNode *root, *child;
    Vertex *render, *collision;
    size_t i;

    ref(wire, 40);
    word(wire + 4, 0x12345678);
    wire[8] = 64; wire[9] = 32; wire[10] = 2;
    wire[17] = 2; ref(wire + 20, 64); ref(wire + 36, 40);
    wire[41] = 24; ref(wire + 44, 92); ref(wire + 48, 16);
    word(wire + 64, 0x3f800000); /* group origin x = 1 */
    wire[77] = 1; wire[79] = 2; wire[81] = 3; wire[83] = 4;
    ref(wire + 84, 40);
    word(wire + 88, 0x40000000); /* radius = 2 */
    ref(wire + 92, 176); ref(wire + 100, 128);
    wire[105] = 1; wire[107] = 1;
    ref(wire + 108, 144); ref(wire + 112, 160);
    wire[117] = 4; wire[119] = 7;
    wire[129] = 1; wire[131] = 2; wire[133] = 3;
    wire[140] = 10; wire[141] = 20; wire[142] = 30; wire[143] = 40;
    wire[144] = 0xff; wire[145] = 0xff; /* collision x = -1 */
    ref(wire + 152, 40); wire[160] = 0xff; wire[161] = 0xff;
    wire[176] = 0xb8; /* end display list */
    for (i = 0; i < sizeof(wire); i++) before[i] = wire[i];

    if (sl_model_decode_file(wire, sizeof(wire), 1, 1, &file)) return 1;
    root = &file.graph.nodes[0];
    child = &file.graph.nodes[1];
    render = child->Data->DisplayListCollisions.Vertices;
    collision = child->Data->DisplayListCollisions.CollisionVertices;
    if (root->Child != child || child->Parent != root ||
        file.graph.switches[0] != child ||
        root->Data->Group.Origin.f[0] != 1.0f ||
        root->Data->Group.BoundingVolumeRadius != 2.0f ||
        root->Data->Group.ChildGroupNode != child ||
        file.textures[0].TextureID != 0x12345678 ||
        file.textures[0].Width != 64 ||
        child->Data->DisplayListCollisions.RwDataIndex != 7 ||
        child->Data->DisplayListCollisions.ModelType != 4 ||
        (uintptr_t)child->Data->DisplayListCollisions.Primary != 0x050000b0u ||
        !render || render[0].coord.x != 1 || render[0].coord.y != 2 ||
        render[0].coord.z != 3 || render[0].r != 10 || render[0].a != 40 ||
        !collision || collision[0].coord.x != -1 ||
        collision[0].CollisionRelatedNode != child ||
        child->Data->DisplayListCollisions.PointUsage[0] != -1)
        return 2;
    for (i = 0; i < sizeof(wire); i++) if (before[i] != wire[i]) return 3;
    sl_model_native_file_free(&file);
    if (file.data || file.graph.nodes || file.spans) return 4;
    if (sl_model_decode_file(wire, 150, 1, 1, &file) == 0) return 5;

    {
        unsigned char image_wire[80] = {0};
        unsigned char image_before[80];
        sImageTableEntry *image;
        /* A shadow stores a segment-05 reference to a big-endian image
         * record, not a host-ready sImageTableEntry. */
        image_wire[1] = 13;
        ref(image_wire + 4, 24);
        ref(image_wire + 24 + 16, 56);
        word(image_wire + 56, 0x000007bcu);
        image_wire[60] = 32; image_wire[61] = 32;
        for (i = 0; i < sizeof(image_wire); i++) image_before[i] = image_wire[i];
        if (sl_model_decode_file(image_wire, sizeof(image_wire), 0, 0, &file))
            return 13;
        image = (sImageTableEntry *)file.graph.nodes[0].Data->Shadow.image;
        if (!image || image->index != 0x7bcu || image->width != 32 ||
            image->height != 32 || (const void *)image == image_wire + 56)
            return 14;
        for (i = 0; i < sizeof(image_wire); i++)
            if (image_before[i] != image_wire[i]) return 15;
        sl_model_native_file_free(&file);

        image_wire[1] = 12;
        ref(image_wire + 24 + 24, 64);
        word(image_wire + 64, 0x000007bcu);
        image_wire[68] = 16; image_wire[69] = 16;
        if (sl_model_decode_file(image_wire, sizeof(image_wire), 0, 0, &file))
            return 16;
        image = (sImageTableEntry *)file.graph.nodes[0].Data->Gunfire.Image;
        if (!image || image->index != 0x7bcu || image->width != 16 ||
            image->height != 16 || (const void *)image == image_wire + 64)
            return 17;
        sl_model_native_file_free(&file);
    }

    {
        ModelFileHeader owner = {0};
        ModelFileHeader copy;
        owner.numSwitches = 1;
        owner.numtextures = 1;
        if (sl_model_runtime_bind(&owner, wire, sizeof(wire))) return 6;
        if (owner.RootNode->Data->Group.Origin.f[0] != 1.0f ||
            owner.Switches[0] != owner.RootNode->Child ||
            sl_model_runtime_wire(&owner) != wire) return 7;
        /* A copied header must not inherit ownership of its source sidecar. */
        copy = owner;
        if (sl_model_runtime_wire(&copy) != NULL) return 8;
        if (sl_model_runtime_bind(&copy, wire, sizeof(wire))) return 9;
        if (sl_model_runtime_wire(&copy) != wire ||
            copy.RootNode == owner.RootNode) return 10;
        if (sl_model_runtime_bind(&copy, wire, sizeof(wire))) return 11;
        sl_model_runtime_reset();
        if (sl_model_runtime_wire(&copy) || sl_model_runtime_wire(&owner))
            return 12;
    }
    puts("model native file: OK");
    return 0;
}
