#ifndef SL_AUDIO_ADDR_H
#define SL_AUDIO_ADDR_H

#ifdef _WIN64
#include <PR/ultratypes.h>

/* Audio command words are 32-bit cartridge addresses. Keep host pointers in
 * the game and encode them only at the RSP command boundary. */
u32 sl_audio_addr(const void *host);
#define SL_AUDIO_ADDR(host) sl_audio_addr(host)
#define SL_AUDIO_K0_ADDR(host) sl_audio_addr(host)
#else
#define SL_AUDIO_ADDR(host) osVirtualToPhysical(host)
#define SL_AUDIO_K0_ADDR(host) K0_TO_PHYS(host)
#endif

#endif
