#ifndef SL_SETUP_DECODE_PADS_H
#define SL_SETUP_DECODE_PADS_H

#include "sl_setup_wire.h"

/* Sections 6 and 7 are fixed-width, big-endian file records. These native
 * layouts match PadRecord and BoundPadRecord on Win64; plink points into the
 * loaded setup file and stan is filled later by the stage loader. */
typedef struct SlSetupHostPad {
    float pos[3];
    float up[3];
    float look[3];
    char *plink;
    void *stan;
} SlSetupHostPad;

typedef struct SlSetupHostBoundPad {
    float pos[3];
    float up[3];
    float look[3];
    char *plink;
    void *stan;
    float bbox[6];
} SlSetupHostBoundPad;

/* Counts include the plink==NULL terminator. Section must be 6 or 7. */
int sl_setup_pads_measure(const unsigned char *data, size_t bytes,
                          const SlSetupWireHeader *header,
                          unsigned int section, size_t *count);
int sl_setup_pads_decode(unsigned char *data, size_t bytes,
                         const SlSetupWireHeader *header,
                         SlSetupHostPad *out, size_t capacity);
int sl_setup_boundpads_decode(unsigned char *data, size_t bytes,
                              const SlSetupWireHeader *header,
                              SlSetupHostBoundPad *out, size_t capacity);

#endif
