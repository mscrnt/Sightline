#ifndef SL_TEXWORD_H
#define SL_TEXWORD_H

/* TEXTURE-ADDRESS WORDS. texLoad (src/game/image.c) replaces a texture's
 * 32-bit ID word with "the texture's address" once it is loaded
 * ("images text and font/image declarations.txt": 0x0, 4 bytes, "image ID,
 * or offset to image if already loaded to rdram"). The same 32-bit word sits
 * in three fixed-width places: the 0xC-byte image declaration
 * (sImageTableEntry.index), w1 of the global image bank's 8-byte FD commands
 * ("load global image bank.txt"), and a model file's
 * ModelFileTextures.TextureID. None of them can hold a 64-bit address.
 *
 * The native word is therefore a value this module issues for the address,
 * and every reader of the word resolves it here:
 *
 *   Win64  a HANDLE: base + slot, where slot indexes an append-only,
 *          deduplicated table of the addresses texLoad stored, so a word
 *          decodes to exactly the address it was issued for - for the life
 *          of the process, as the pointer word did. [base, base + capacity)
 *          is address space this module reserves and never commits, so no
 *          real object lies there and a value inside it is a handle wherever
 *          it appears. The window lies in [0x10000000, 0x7FFE0000): every
 *          handle is positive as s32 (image.c's signed TextureID < MAX_TEXTURES
 *          test), above every texture number, outside the segmented range
 *          (top nibble 0) and never ABCD-tagged.
 *   Win32  the address itself, as before: pointers fit the word, so encode
 *          and resolve are identities and lookup reports no handle.
 *
 * Exhausting the table exits the process (code 8) rather than store a word
 * that names the wrong address. */

#include <stdint.h>

unsigned int sl_texword_encode(uintptr_t addr);
void *sl_texword_addr(unsigned int word);
/* 1 and the address when word is a handle this module issued; otherwise 0
 * and *addr untouched. Always 0 where the word is the address itself. */
int sl_texword_lookup(unsigned int word, uintptr_t *addr);

/* Diagnostics and tests: the handles issued so far, and the table's size. */
unsigned int sl_texword_count(void);
unsigned int sl_texword_capacity(void);

#endif
