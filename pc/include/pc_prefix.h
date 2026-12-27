/* Force-included into every translation unit of the PC build. */
#pragma once

#ifndef TARGET_PC
#define TARGET_PC 1
#endif

#define DEBUG

/* C runtime headers first: they must see the host's own "long" */
#include <stdint.h>

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <limits.h>
#include <float.h>
#include <ctype.h>
#include <time.h>
#include <assert.h>
#include <errno.h>
#include <setjmp.h>
#include <wchar.h>  /* glibc's extern-inline wchar functions need __gnu_inline before legacy attribute shims */

/*
 * Guest address slots are 32-bit even in the LP64 process. Never silently
 * truncate a native pointer when writing one of those slots.
 */
static __inline uint32_t pc_guest_address32(const void* ptr)
{
    uintptr_t address = (uintptr_t)ptr;
    if (address > UINT32_MAX)
    {
        fprintf(stderr, "RECVX: pointer %p is outside the 32-bit guest address range\\n", ptr);
        abort();
    }
    return (uint32_t)address;
}

#ifndef PC_GUEST_PTR
#define PC_GUEST_PTR(type, address) ((type*)(uintptr_t)(uint32_t)(address))
#endif
#define PC_GUEST_ADDR(pointer) pc_guest_address32((const void*)(pointer))

#ifndef _WIN32
#include "pc_compat.h"   /* MSVC CRT names (_stricmp, _mkdir, _stat, _findfirst...) over POSIX; before the macros below */
#endif

/* GCC/MWCC attributes (alignment, VU sections) are not needed on PC. */
#define __attribute__(x)

/* MWCC treats "inline" in C; MSVC spells it __inline in C mode before C11 headers. */
#ifndef inline
#define inline __inline
#endif
#include "pc_vu0.h"

/* The EE (and the MWCC compiler the game was built with) have a 64-bit "long"; game code and
 * structures depend on it (GS register values, DMA tags, file data). On the i386 build it is
 * emulated below. The native x86-64 build uses the host's LP64 long and pointer widths. */
#if defined(PC_ABI_LP64)
_Static_assert(sizeof(void*) == 8, "PC_ABI_LP64 requires 64-bit pointers");
_Static_assert(sizeof(long) == 8, "PC_ABI_LP64 requires 64-bit long");
_Static_assert(sizeof(size_t) == 8, "PC_ABI_LP64 requires 64-bit size_t");
_Static_assert(sizeof(uintptr_t) == 8, "PC_ABI_LP64 requires 64-bit uintptr_t");
#elif defined(PC_ABI_ILP32)
_Static_assert(sizeof(void*) == 4, "PC_ABI_ILP32 requires 32-bit pointers");
_Static_assert(sizeof(long) == 4, "PC_ABI_ILP32 requires 32-bit long");
_Static_assert(sizeof(size_t) == 4, "PC_ABI_ILP32 requires 32-bit size_t");
_Static_assert(sizeof(uintptr_t) == 4, "PC_ABI_ILP32 requires 32-bit uintptr_t");
#endif

/* The EE C library's rand() returns 0..0x7FFFFFFF (game code divides by 2^31); MSVC's stops
 * at 32767. Same generator as the EE newlib. */
static __inline int pc_rand_impl(int seed, int set)
{
    static unsigned long long next = 1;

    if (set)
    {
        next = (unsigned int)seed;
        return 0;
    }

    next = next * 6364136223846793005ULL + 1;
    return (int)((next >> 32) & 0x7FFFFFFF);
}
#define rand() pc_rand_impl(0, 0)
#define srand(s) ((void)pc_rand_impl((int)(s), 1))

/* GCC's va_list name used by some CRI sources */
#include <stdarg.h>
typedef va_list __gnuc_va_list;

/* In the 32-bit Linux port the EE's 64-bit long is emulated in game/decomp files.
 * In native x86-64 (and selected i386 platform units), keep the host's native long. */
#ifndef PC_NATIVE_LONG
#define long long long
#endif
#include "pc_asm2c.h"
