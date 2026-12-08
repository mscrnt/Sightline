/* The half of tools/windows/test-texture-words.c that needs the game's own
 * struct layouts, built with the game's headers and flags by
 * test-texture-words.ps1: the texture table texLoad reads (g_Textures), the
 * pool record (struct tex) and a model file header's texture table
 * (ModelFileHeader / ModelFileTextures, bondtypes.h). */
#include <ultra64.h>
#include "bondconstants.h"
#include "bondtypes.h"
#include "image.h"

/* g_Textures (image.c, image.h) is the table texLoad reads at texnum and
 * texnum + 1: MAX_TEXTURES entries and a terminator. The test rewrites its
 * dataoffset fields in its own process so every number names a synthetic
 * stream. */

void fx_set_texture_offset(int texnum, unsigned int offset)
{
    g_Textures[texnum].dataoffset = offset;
}

void *fx_tex_data(void *tex)
{
    return ((struct tex *) tex)->data;
}

/* A model file header with an n-record texture table, loaded as
 * objecthandler_2.c does (texLoadFromModelFileHeader); the TextureID words
 * are copied out. The header and table persist across calls, so a second
 * call sees the words the first one wrote. Returns the records walked. */
int fx_model_load(struct texpool *pool, const int *texnums, int n, u32 *words)
{
    static ModelFileHeader hdr;
    static ModelFileTextures textures[8];
    static int filled;
    int i;

    if (n > 8) return 0;
    if (!filled) {
        for (i = 0; i < n; i++) {
            textures[i].TextureID = (u32) texnums[i];
            textures[i].Width = 4;
            textures[i].Height = 4;
            textures[i].RenderDepth = 2;
        }
        hdr.Textures = textures;
        hdr.numtextures = (s16) n;
        filled = 1;
    }
    texLoadFromModelFileHeader(&hdr, pool);
    for (i = 0; i < n; i++) words[i] = textures[i].TextureID;
    return hdr.numtextures;
}
