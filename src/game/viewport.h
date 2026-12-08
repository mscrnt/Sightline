#ifndef _VIEWPORT_H_
#define _VIEWPORT_H_

#include <ultra64.h>

#include <PR/gbi.h>

Gfx *zbufClearCurrentPlayer(Gfx *gdl);
Gfx *zbufInit(Gfx *gdl);

void zbufDeallocate(void);

#ifndef __sgi
/* The depth buffer's host address, at its full width (SL_HOST_ADDR). Called
 * without this declaration the address would be passed as a promoted int,
 * of which Win64 keeps only the low half. Hidden from the cartridge build,
 * whose source stays as it was. */
void zbufSetBuffer(SL_HOST_ADDR buffer, s32 width, s32 height);
#endif

#endif
