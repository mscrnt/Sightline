#ifndef SL_HOST_ALLOC_H
#define SL_HOST_ALLOC_H

#include <stddef.h>

/* Game translation units find the decomp's include/stdlib.h before the host
 * C library header. That header omits these declarations (its body is under
 * #if 0); on Win64 an implicit int return truncates a returned pointer - the
 * caller sign-extends eax. Native-only callers use these exact libc ABI
 * declarations instead. getenv returns a pointer into the C runtime's
 * environment block, whose address nothing keeps below 2 GB. */
extern void *malloc(size_t size);
extern void *calloc(size_t count, size_t size);
extern void *realloc(void *pointer, size_t size);
extern void free(void *pointer);
extern char *getenv(const char *name);

#endif
