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

/* THE NUMBER CONVERSIONS, for the same reason and with a sharper edge than the
 * pointer case above. MEASURED, not assumed: with these two lines removed and
 * -Wimplicit-function-declaration on, src/native/sl_game_query.c as it stands
 * declares BOTH implicitly - atof at its SL_SPRINT_RELEASE read and atoi at the
 * probe flag below it - because include/stdlib.h's body is under #if 0 and
 * include/math.h's atof declaration is inside a branch this build does not
 * take.
 *
 * atoi is harmless implicitly - the implicit declaration and the real one
 * agree, int (const char *) - and is declared here only so the warning cannot
 * hide a real one beside it.
 *
 * atof is NOT harmless. Its real return is a DOUBLE, returned in xmm0 on the
 * x86-64 ABI, while an implicit declaration makes the caller read an int out
 * of eax - so an environment value parsed through it comes back as whatever
 * happened to be in that register, with no diagnostic under the build's -w.
 * Anything reading a fractional control out of the environment needs this
 * declaration in scope. */
extern int atoi(const char *text);
extern double atof(const char *text);

#endif
