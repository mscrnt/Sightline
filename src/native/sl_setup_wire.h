#ifndef SL_SETUP_WIRE_H
#define SL_SETUP_WIRE_H

#ifdef TARGET_N64
/* The decomp's include/stddef.h does not define size_t. */
#include <ultratypes.h>
#else
#include <stddef.h>
#endif

/* The setup file owns 32-bit records. These values describe the file, never
 * the host structs used after decoding it. */
enum { SL_SETUP_WIRE_END_TYPE = 0x30, SL_SETUP_WIRE_HEADER_WORDS = 10 };

typedef struct SlSetupWireHeader {
    unsigned int section_offsets[SL_SETUP_WIRE_HEADER_WORDS];
} SlSetupWireHeader;

typedef struct SlSetupWireCursor {
    const unsigned char *data;
    size_t bytes;
    size_t offset;
} SlSetupWireCursor;

/* Unknown types and the end marker occupy one word, as in the setup format. */
unsigned int sl_setup_wire_record_words(unsigned int type);

/* Read the ten big-endian file offsets before the in-place Win32 swap pass.
 * Nonzero offsets must point to at least one word inside the supplied file. */
int sl_setup_wire_header(const unsigned char *data, size_t bytes,
                         SlSetupWireHeader *header);

/* Returns 1 with [start, end) for a present section, 0 if absent, or -1
 * for an invalid offset or duplicate section start. File sections are not in
 * header order; end is the nearest higher nonzero offset or the file end. */
int sl_setup_wire_section_span(const SlSetupWireHeader *header, size_t bytes,
                               unsigned int section, size_t *start,
                               size_t *end);

/* Returns 1 with a bounded record, 0 at the end marker, -1 for malformed or
 * truncated data. Type is the fourth byte of the record's first wire word. */
int sl_setup_wire_next(SlSetupWireCursor *cursor,
                       const unsigned char **record,
                       unsigned int *type,
                       unsigned int *words);

#endif
