#ifndef SIGHTLINE_RZIP_WORKSPACE_H
#define SIGHTLINE_RZIP_WORKSPACE_H

/* The native inflater stores host pointers in each Huffman entry. The old
 * 0x2100-byte scratch buffer assumed eight-byte entries; it holds only half
 * as many entries on Win64. gzip's inflate.c uses 1440 entries as its maximum
 * table workspace. Allocate entries, not bytes, and enforce this bound in
 * zlib_huft_build before writing a table. */
#define SL_RZIP_HUFT_ENTRIES 1440u

#endif
