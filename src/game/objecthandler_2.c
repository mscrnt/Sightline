#include <ultra64.h>
#include "chrobjdata.h"
#include "image.h"
#include "math_asinfacosf.h"
#include "math_ceil.h"
#include "math_floor.h"
#include "math_unk_05A9E0.h"
#include "model.h"
#include "ob.h"
#include "objecthandler.h"
#include "quaternion.h"
#include "tex.h"
#ifdef _WIN64
#include "../native/sl_model_runtime.h"
#include "../native/sl_gfx_wire.h"
#include "../native/sl_host_alloc.h"
#include <stdint.h>
extern void sl_fatalf(const char *fmt, unsigned value);
#endif


/***
 * Perfect Dark:
 * void modeldef0f1a7560(struct modeldef *modeldef, u16 filenum, u32 arg2, struct modeldef *modeldef2, struct texpool *texpool, bool arg5)
 * 
 * NTSC address 0x7F0762E0.
*/
void sub_GAME_7F0762E0(ModelFileHeader *objheader, u8 *name, u8 *dst, struct texpool *buffer)
{
#ifdef _WIN64
    /* Model display-list references are 32-bit segment-05 tokens. Keep their
     * offsets in that domain; the decompressed file is a 64-bit host pointer. */
    int filenum = fileGetIndex((char *)name);
    s32 allocated = get_rom_remaining_buffer_for_index(filenum);
    s32 file_bytes = get_pc_remaining_buffer_for_index(filenum);
    u8 *base;
    u8 *source = NULL;
    Gfx *packets = NULL;
    u8 *native_gdls = NULL;
    u8 *compact_gdls = NULL;
    struct sl_gdl_rewrite {
        ModelNode *node;
        Gfx *original;
        size_t offset;
    } *rewrites = NULL;
    size_t rewrite_count = 0, rewrite_capacity = 0;
    ModelNode *node = NULL;
    Gfx *gdl = NULL;
    size_t source_offset, source_bytes, output_capacity, output_used = 0;

    if (allocated < file_bytes || file_bytes < 0 || sizeof(Gfx) != 16) {
        sl_fatalf("sightline native: invalid model buffer lengths (%u)\n", (unsigned)filenum);
        return;
    }
    /* The root can be any opcode. The sidecar owns its raw-file reference. */
    base = (u8 *)sl_model_runtime_wire(objheader);
    if (!base) {
        sl_fatalf("sightline native: model sidecar missing raw file (%u)\n", (unsigned)filenum);
        return;
    }
    modelIterateDisplayLists(objheader, &node, &gdl);
    if (!gdl)
        return;
    source_offset = (size_t)((uintptr_t)gdl & 0x00ffffffu);
    if (source_offset > (size_t)file_bytes ||
        (uintptr_t)gdl >> 24 != 5 ||
        ((size_t)file_bytes - source_offset) % 8 != 0) {
        sl_fatalf("sightline native: invalid model display list (%u)\n", (unsigned)filenum);
        return;
    }
    source_bytes = (size_t)file_bytes - source_offset;
    /* texLoadFromGdl's largest output path is one detail-texture NOOP:
     * pipe sync (1), texture command (1), two texture loads (9 each), tile
     * sync (1), detail tile definition (4), seven LOD tiles (3 each), and
     * one optional water command (1): 47 host Gfx records. Other input
     * opcodes copy at most one record. Reserve 64 records per source packet;
     * a record is 16 bytes natively. This bound must hold before calling
     * the unbounded writer; checking its return afterward is too late. */
    if (source_bytes == 0 || source_bytes / 8 > (size_t)-1 / (64 * sizeof(Gfx))) {
        sl_fatalf("sightline native: invalid model display-list capacity (%u)\n", (unsigned)filenum);
        return;
    }
    output_capacity = (source_bytes / 8) * 64 * sizeof(Gfx);
    source = malloc(source_bytes);
    packets = malloc(source_bytes / 8 * sizeof(Gfx));
    native_gdls = malloc(output_capacity);
    if (!source || !packets || !native_gdls) {
        free(source);
        free(packets);
        free(native_gdls);
        sl_fatalf("sightline native: model display-list allocation failed (%u)\n",
                  (unsigned)filenum);
        return;
    }
    bcopy(base + source_offset, source, source_bytes);
    texLoadFromModelFileHeader(objheader, buffer);
    while (node) {
        ModelNode *current_node = node;
        Gfx *current_gdl = gdl;
        size_t current_offset = (size_t)((uintptr_t)current_gdl & 0x00ffffffu);
        size_t next_offset;
        s32 written;
        modelIterateDisplayLists(objheader, &node, &gdl);
        next_offset = gdl ? (size_t)((uintptr_t)gdl & 0x00ffffffu)
                          : (size_t)file_bytes;
        if (next_offset < current_offset || next_offset > (size_t)file_bytes ||
            ((next_offset - current_offset) & 7) != 0 ||
            !sl_gfx_wire_expand(source + current_offset - source_offset,
                                next_offset - current_offset,
                                (uintptr_t *)packets, source_bytes / 8)) {
            free(source);
            free(packets);
            free(native_gdls);
            free(rewrites);
            sl_fatalf("sightline native: invalid model display-list span (%u)\n", (unsigned)filenum);
            return;
        }
        written = texLoadFromGdl(packets,
                                 (s32)(next_offset - current_offset),
                                 (Gfx *)(native_gdls + output_used), buffer);
        if (written < 0 || (size_t)written > output_capacity - output_used) {
            free(source);
            free(packets);
            free(native_gdls);
            free(rewrites);
            sl_fatalf("sightline native: model display list overran buffer (%u)\n", (unsigned)filenum);
            return;
        }
        if (rewrite_count == rewrite_capacity) {
            size_t next_capacity = rewrite_capacity ? rewrite_capacity * 2 : 8;
            struct sl_gdl_rewrite *next_rewrites;
            if (next_capacity < rewrite_capacity ||
                next_capacity > (size_t)-1 / sizeof(*rewrites)) {
                free(source); free(packets); free(native_gdls); free(rewrites);
                sl_fatalf("sightline native: model display-list count overflow (%u)\n", (unsigned)filenum);
                return;
            }
            next_rewrites = realloc(rewrites, next_capacity * sizeof(*rewrites));
            if (!next_rewrites) {
                free(source); free(packets); free(native_gdls); free(rewrites);
                sl_fatalf("sightline native: model display-list allocation failed (%u)\n", (unsigned)filenum);
                return;
            }
            rewrites = next_rewrites;
            rewrite_capacity = next_capacity;
        }
        rewrites[rewrite_count].node = current_node;
        rewrites[rewrite_count].original = current_gdl;
        rewrites[rewrite_count].offset = output_used;
        rewrite_count++;
        output_used += (size_t)written;
    }
    free(source);
    free(packets);
    compact_gdls = malloc(output_used);
    if (!compact_gdls) {
        free(native_gdls); free(rewrites);
        sl_fatalf("sightline native: model display-list allocation failed (%u)\n", (unsigned)filenum);
        return;
    }
    bcopy(native_gdls, compact_gdls, output_used);
    free(native_gdls);
    if (sl_model_runtime_own_gdl(objheader, compact_gdls, output_used) < 0) {
        free(compact_gdls); free(rewrites);
        sl_fatalf("sightline native: model display-list owner missing (%u)\n", (unsigned)filenum);
        return;
    }
    for (source_offset = 0; source_offset < rewrite_count; source_offset++) {
        modelNodeReplaceGdl(0, rewrites[source_offset].node,
            rewrites[source_offset].original,
            (Gfx *)(compact_gdls + rewrites[source_offset].offset));
    }
    free(rewrites);
    fileSetSize(filenum, base, ((u32)file_bytes + 15u) & ~15u,
                dst == NULL);
#else
    ModelNode *node;
    s32 romremaining;
    Gfx *gdl;
    s32 pcremaining;
    u32 replacementgdl;
    ModelNode *curnode;
    Gfx *curgdl;
    s32 delta;
    s32 filedata;
    s32 filenum;

    filedata = (s32) objheader->Switches;
    filenum = fileGetIndex((char *) name);

    romremaining = get_rom_remaining_buffer_for_index(filenum);
    pcremaining = get_pc_remaining_buffer_for_index(filenum);
    node = 0;
    modelIterateDisplayLists(objheader, &node, &gdl);

    if (gdl != 0)
    {
        name = (u8 *) ((pcremaining - ((s32) (((u8 *) objheader->Switches) + (((u32) gdl) & 0x00ffffff)))) + ((s32) filedata));
        
        /* The signed lvalue cast is required for the compiler to choose the target registers. */
        replacementgdl = (u32)*(s32 *)&gdl;
        
        delta = ((s32) ((romremaining + filedata) - (s32) name)) - ((s32) (((u8 *) objheader->Switches) + (((u32) gdl) & 0x00ffffff)));
        
        texCopyGdls((Gfx *) (((u8 *) objheader->Switches) + (((u32) gdl) & 0x00ffffff)), (Gfx *) ((romremaining + filedata) - (s32) name), (s32) name);

        texLoadFromModelFileHeader(objheader, buffer);

        if (node != 0)
        {
            do
            {
                curnode = node;
                curgdl = gdl;
                modelIterateDisplayLists(objheader, &node, &gdl);
                
                if (gdl != 0)
                {
                    name = (u8 *) (((s32) gdl) - ((s32) curgdl));
                }
                else
                {
                    name = (u8 *) ((((s32) (filedata + pcremaining)) - ((s32) objheader->Switches)) - (((u32) curgdl) & 0x00ffffff));
                }
                
                modelNodeReplaceGdl((u32) objheader, curnode, curgdl, (Gfx *) replacementgdl);
                
                replacementgdl += texLoadFromGdl( (Gfx *) ((((u8 *) objheader->Switches) + (((u32) curgdl) & 0x00ffffff)) + delta), (s32) name, (Gfx *) (((u8 *) objheader->Switches) + (replacementgdl & 0x00ffffff)), buffer);
            } 
            while (node != 0);
        }

        name = (u8 *) (((s32) (((u8 *) objheader->Switches) + (replacementgdl & 0x00ffffff))) - filedata);

        fileSetSize(filenum, (u8 *) filedata, (((s32) name + 0xf) & (~0xf)), dst == 0);
    }
#endif
}


/***
 * NTSC addres 0x7F0764A4.
*/
void load_object_fill_header(struct ModelFileHeader *objheader, u8 *name, u8* dst, s32 size, struct texpool * buffer)
{
    void *filedata;

    if (dst != 0)
    {
        filedata = _fileNameLoadToAddr(name, 0, dst, size);
    }
    else
    {
        filedata = _fileNameLoadToBank(name, 0, 0x100, 4);
    }
    
#ifdef _WIN64
    if (!filedata || sl_model_runtime_bind(objheader, filedata,
            (size_t)get_pc_remaining_buffer_for_index(fileGetIndex((char *)name))) < 0) {
        sl_fatalf("sightline native: model decode failed (%u)\n",
                  (unsigned)fileGetIndex((char *)name));
        return;
    }
#else
    objheader->Switches = (struct ModelNode **)filedata;

    objheader->Textures = (struct ModelFileTextures *)&((s32*)filedata)[objheader->numSwitches];

    objheader->RootNode = (struct ModelNode *)&objheader->Textures[objheader->numtextures];

    sub_GAME_7F075A90(objheader, 0x5000000, filedata);
#endif
#ifndef __sgi
    {
        extern void sl_model_dls_swap(struct ModelFileHeader *header, u8 *wire);
        sl_model_dls_swap(objheader, (u8 *)filedata);
    }
#endif
    sub_GAME_7F0762E0(objheader, name, dst, buffer);
}




void fileLoad(struct ModelFileHeader *header,char *name)
{
   load_object_fill_header(header,name,0,0,0);
   return;
}


void load_object_into_memory_unused_maybe(struct ModelFileHeader *header,int *recallstring,int *targetloc,int sizeleft)
{
   load_object_fill_header(header,recallstring,targetloc,sizeleft,0);
   return;
}





