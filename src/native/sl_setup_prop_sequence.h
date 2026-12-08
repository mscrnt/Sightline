#ifndef SL_SETUP_PROP_SEQUENCE_H
#define SL_SETUP_PROP_SEQUENCE_H

#include "sl_setup_wire.h"

/* The file offsets remain in the original setup buffer. Host records occupy
 * fixed-size, aligned slots, so their addresses never depend on wire strides.
 * The terminal entry is included in count and must be type 0x30. */
typedef struct SlSetupPropWireRef {
    size_t offset;
    unsigned int type;
    unsigned int words;
} SlSetupPropWireRef;

typedef struct SlSetupPropSequence {
    unsigned char *records;
    size_t stride;
    size_t count;
} SlSetupPropSequence;

/* Largest native record, including pointer alignment. Use this for stage
 * arena allocation; file word lengths are never a host allocation size. */
size_t sl_setup_prop_native_stride(void);

/* Scan section 3 without writing into the file. Returns the exact number of
 * entries, including the terminator, or -1 for malformed input. Passing NULL
 * refs with capacity zero performs only the count pass. */
int sl_setup_prop_wire_refs(const unsigned char *data, size_t bytes,
                            const SlSetupWireHeader *header,
                            SlSetupPropWireRef *refs, size_t capacity,
                            size_t *count);

/* Bind already allocated host storage. The caller owns and fills the records.
 * Every slot must be at least four bytes and stride must keep host alignment.
 * A sequence with no props is represented by count zero and records NULL. */
int sl_setup_prop_sequence_bind(SlSetupPropSequence *sequence, void *records,
                                size_t stride, size_t count);
void *sl_setup_prop_sequence_at(const SlSetupPropSequence *sequence,
                                size_t index);
void *sl_setup_prop_sequence_next(const SlSetupPropSequence *sequence,
                                  const void *record);
/* Returns count when record is not an exact slot address. */
size_t sl_setup_prop_sequence_index(const SlSetupPropSequence *sequence,
                                    const void *record);

/* Populate only types with an explicit native decoder. Reject unsupported
 * types with -2 and malformed source with -1. No record is written when an
 * unsupported type is present; discard the arena after any other failure. */
int sl_setup_prop_sequence_decode_known(const unsigned char *data,
                                         size_t bytes,
                                         const SlSetupPropWireRef *refs,
                                         size_t ref_count,
                                         const SlSetupPropSequence *sequence);

#endif
