#ifndef SL_SETUP_DECODE_INTRO_H
#define SL_SETUP_DECODE_INTRO_H

#include "sl_setup_wire.h"

/* Intro section 2 is a variable-length command stream. This bounded reader
 * keeps the 32-bit file words separate from the game's runtime camera struct,
 * whose prev pointer grows on Win64. The format is documented in
 * goldeneye_docs/.../Intro Block/Intro Block Commands.txt. */
int sl_setup_intro_cursor(const unsigned char *data, size_t bytes,
                           const SlSetupWireHeader *header,
                           SlSetupWireCursor *cursor);
/* Returns 1 for a command, 0 after type 9, -1 on invalid/truncated input. */
int sl_setup_intro_next(SlSetupWireCursor *cursor,
                         const unsigned char **record,
                         unsigned int *type, unsigned int *words);
/* Counts include the type-9 terminator. Also validates any credits table
 * referenced by type 8: six big-endian halfwords per row, two zero text IDs
 * in the final row. */
int sl_setup_intro_measure(const unsigned char *data, size_t bytes,
                            const SlSetupWireHeader *header, size_t *count,
                            size_t *words);

/* Native intro records occupy fixed-size slots. In particular the type-6
 * camera has three host pointers after its six numeric values, so it cannot
 * be read from the ten-word file record on Win64. Credits remain a file
 * offset until the stage loader allocates their native table. */
typedef struct SlSetupHostIntroCamera {
    signed int type;
    union { signed int ival; float fval; } x, y, z, yaw, pitch;
    signed int pad_index;
    union { unsigned short lang_index[2]; char *lang_ptr; } lang1c;
    union { signed int lang_index; char *lang_ptr; } lang20;
    struct SlSetupHostIntroCamera *prev;
} SlSetupHostIntroCamera;

typedef struct SlSetupIntroSequence {
    unsigned char *records;
    size_t stride;
    size_t count;
} SlSetupIntroSequence;

size_t sl_setup_intro_native_stride(void);
int sl_setup_intro_sequence_decode(const unsigned char *data, size_t bytes,
                                   const SlSetupWireHeader *header,
                                   SlSetupIntroSequence *sequence,
                                   void *records, size_t stride,
                                   size_t capacity);
void *sl_setup_intro_sequence_next(const SlSetupIntroSequence *sequence,
                                   const void *record);
void *sl_setup_intro_sequence_relative(const SlSetupIntroSequence *sequence,
                                       const void *record, int delta);

typedef struct SlSetupHostCredits {
    unsigned short text_id1;
    unsigned short text_id2;
    signed short position1;
    unsigned short alignment1;
    signed short position2;
    unsigned short alignment2;
} SlSetupHostCredits;

/* Counts include the two-zero-text-ID terminator. The type-8 intro command
 * supplies the table's file offset; zero means no credits table. */
int sl_setup_intro_credits_measure(const unsigned char *data, size_t bytes,
                                   const SlSetupWireHeader *header,
                                   size_t *count);
int sl_setup_intro_credits_decode(const unsigned char *data, size_t bytes,
                                  const SlSetupWireHeader *header,
                                  SlSetupHostCredits *out, size_t capacity);

#endif
