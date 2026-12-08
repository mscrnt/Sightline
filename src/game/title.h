#ifndef _INTRO_LOGOS_H_
#define _INTRO_LOGOS_H_
#include <ultra64.h>

extern SL_HOST_ADDR barrelDisplayListPtr;
extern Gfx *gunbarrelgfxListPointer;
extern Mtx *matrixBufferRareLogo0;
extern Mtx *matrixBufferGunbarrel0;
extern Mtx *matrixBufferRareLogo1;
extern Mtx *matrixBufferRareLogo2;
extern Mtx *matrixBufferGunbarrel1;
extern Mtx *matrixBufferIntroBackdrop;
extern Mtx *matrixBufferIntroBond;
extern f32 x;
extern f32 y;
extern f32 titleTransitionX;
extern f32 titleTransitionY;
extern s16 word_CODE_bss_80069584;
extern SL_HOST_ADDR dword_CODE_bss_80069588;
extern SL_HOST_ADDR dword_CODE_bss_8006958C;
extern SL_HOST_ADDR virtualaddress;
extern s32 gunbarrelTimer;

extern u32 D_8002A7D0;

Gfx *titleRenderFolderMenuBackground(Gfx *gdl, s32 xOffset, struct FolderSelectColour *topColour, struct FolderSelectColour *bottomColour);
Gfx *retrieve_display_rareware_logo(Gfx *gdl);
Gfx *renderGunbarrelEyeIntroSequence(Gfx *gdl);
#ifndef __sgi
/* front.c passes the logo buffer, a u8 *. The prototype converts it to the
 * parameter's full-width type; an implicit declaration converts nothing. */
void setupRarewareLogoData(SL_HOST_ADDR address, s32 size);
#endif
#endif
