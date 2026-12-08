#ifndef SL_DECODE_AUDIO_BANK_H
#define SL_DECODE_AUDIO_BANK_H

#include <stddef.h>
#include <PR/libaudio.h>

/* Decode a packed big-endian .ctl graph into pointer-width host objects.
 * The caller retains the wire buffer for the duration of the game. */
ALBankFile *sl_decode_audio_bank(const void *wire, size_t wire_size,
                                 const u8 *sample_table, ALHeap *rsp_heap);

#endif
