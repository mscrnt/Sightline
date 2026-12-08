#include <ultra64.h>
#include <memp.h>
#include "image.h"
#include "initmttex.h"
#if defined(_WIN64)
#include "token.h" /* tokenFind returns a pointer, not an implicit int. */
#endif

void set_mt_tex_alloc(void)
{  
    g_TexCacheCount = 0;

    if (tokenFind(1, "-mt"))
    {
        bytes = strtol(tokenFind(1, "-mt"), 0x0, 0) * 1024; //get KB
    }

    texInitPool(&ptr_texture_alloc_start, mempAllocBytesInBank(bytes, MEMPOOL_STAGE), bytes);
}
