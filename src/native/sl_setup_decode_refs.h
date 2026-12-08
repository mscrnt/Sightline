#ifndef SL_SETUP_DECODE_REFS_H
#define SL_SETUP_DECODE_REFS_H

#include "sl_setup_wire.h"

/* The AI bytecode and name strings remain byte-for-byte in the loaded setup
 * file. Only their 32-bit file offsets become native pointers. */
typedef struct SlSetupHostAIList {
    unsigned char *script;
    signed int id;
} SlSetupHostAIList;

typedef struct SlSetupHostName {
    char *name;
} SlSetupHostName;

/* Counts include the terminal entry. Section 5 is an 8-byte AI directory. */
int sl_setup_ai_lists_measure(const unsigned char *data, size_t bytes,
                              const SlSetupWireHeader *header, size_t *count);
int sl_setup_ai_lists_decode(unsigned char *data, size_t bytes,
                             const SlSetupWireHeader *header,
                             SlSetupHostAIList *out, size_t capacity);

/* Sections 8 and 9 are zero-terminated arrays of 32-bit string offsets. */
int sl_setup_names_measure(const unsigned char *data, size_t bytes,
                           const SlSetupWireHeader *header,
                           unsigned int section, size_t *count);
int sl_setup_names_decode(unsigned char *data, size_t bytes,
                          const SlSetupWireHeader *header,
                          unsigned int section, SlSetupHostName *out,
                          size_t capacity);

#endif
