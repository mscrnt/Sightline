#ifndef _ULTRA64_TYPES_H_
#define _ULTRA64_TYPES_H_

/**************************************************************************
 *                                                                        *
 *               Copyright (C) 1995, Silicon Graphics, Inc.               *
 *                                                                        *
 *  These coded instructions, statements, and computer programs  contain  *
 *  unpublished  proprietary  information of Silicon Graphics, Inc., and  *
 *  are protected by Federal copyright law.  They  may  not be disclosed  *
 *  to  third  parties  or copied or duplicated in any form, in whole or  *
 *  in part, without the prior written consent of Silicon Graphics, Inc.  *
 *                                                                        *
 **************************************************************************/

/*************************************************************************
 *
 *  File: ultratypes.h
 *
 *  This file contains various types used in Ultra64 interfaces.
 *
 *  $Header: /mdev2/PR/include/RCS/ultratypes.h,v 1.4 1995/03/29 00:52:13 jeffd Exp $
 *
 */

/**********************************************************************
 * General data types for R4300
 */
#if defined(_LANGUAGE_C) || defined(_LANGUAGE_C_PLUS_PLUS)

typedef unsigned char               u8;  /* unsigned  8-bit */
typedef unsigned short              u16; /* unsigned 16-bit */
typedef unsigned int                u32; /* unsigned 32-bit */
typedef unsigned long long          u64; /* unsigned 64-bit */

typedef signed char                 s8;  /* signed  8-bit */
typedef short                       s16; /* signed 16-bit */
typedef int                         s32; /* signed 32-bit */
typedef long long                   s64; /* signed 64-bit */

typedef volatile unsigned char      vu8;  /* unsigned  8-bit */
typedef volatile unsigned short     vu16; /* unsigned 16-bit */
typedef volatile unsigned int       vu32; /* unsigned 32-bit */
typedef volatile unsigned long long vu64; /* unsigned 64-bit */

typedef volatile signed char        vs8;  /* signed  8-bit */
typedef volatile short              vs16; /* signed 16-bit */
typedef volatile int                vs32; /* signed 32-bit */
typedef volatile long long          vs64; /* signed 64-bit */

typedef float                       f32; /* single prec floating point */
typedef double                      f64; /* double prec floating point */

#endif /* _LANGUAGE_C */

/*************************************************************************
 * Common definitions
 */
#ifndef TRUE
#    define TRUE 1
#endif

#ifndef FALSE
#    define FALSE 0
#endif

#ifndef NULL
#    define NULL (void *)0
#endif

//this section is from stddef.h and should go back there
#ifdef TARGET_N64
    /* The native build also defines TARGET_N64 for game data and command
     * formats. Its host pointer types must still match the compiler ABI.
     * Keeping these at u32 on Win64 conflicts with the C runtime headers and
     * truncates pointers before they can reach an explicit format boundary. */
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8 && !defined(__sgi)
    typedef __SIZE_TYPE__ size_t;
    typedef __PTRDIFF_TYPE__ ssize_t;
    typedef __UINTPTR_TYPE__ uintptr_t;
    typedef __INTPTR_TYPE__ intptr_t;
    typedef __PTRDIFF_TYPE__ ptrdiff_t;
#else
    typedef u32 size_t;
    typedef s32 ssize_t;
    typedef u32 uintptr_t;
    typedef s32 intptr_t;
    typedef s32 ptrdiff_t;
#endif
#else
    #include <stddef.h>
    #include <stdint.h>
    typedef ptrdiff_t ssize_t;
#endif

/* SL_HOST_ADDR: the integer type of a game variable that holds a HOST ADDRESS
 * as a number - a buffer the game aligns, offsets, tests against zero and
 * hands back as a pointer. The cartridge keeps the decomp's s32. Natively it
 * is intptr_t: s32 exactly on Win32, and the full 64 bits on Win64, so such a
 * variable keeps the upper half of an address wherever the allocation lies.
 * A macro rather than a typedef, so the cartridge build's preprocessed source
 * is unchanged. */
#ifdef __sgi
#define SL_HOST_ADDR s32
#else
#define SL_HOST_ADDR intptr_t
#endif

/* SL_HOST_UADDR: the same thing for a host-address variable the decomp
 * declares UNSIGNED. The cartridge keeps the decomp's u32, unchanged, and
 * natively it is uintptr_t: exactly u32 on Win32, the full 64 bits on Win64.
 * Needed separately from SL_HOST_ADDR because substituting the signed macro
 * for a u32 would change the cartridge build's type, and so its preprocessed
 * source. Both are macros for that reason. */
#ifdef __sgi
#define SL_HOST_UADDR u32
#else
#define SL_HOST_UADDR uintptr_t
#endif

#endif /* _ULTRATYPES_H_ */
