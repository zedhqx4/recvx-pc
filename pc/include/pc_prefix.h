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

/* atan2f over an optional "zero has no sign" rule (INI atan2_pos_zero=1, off by default). The EE's libm compares, so -0.0
 * and +0.0 behave alike there; glibc and MSVC return -pi for atan2f(-0.0, x < 0) and +pi for +0.0. The angle blends in the
 * game (njSinCos returns -0.0 for 180 degree flips) then pick another rotation path; see pc_system.c. math.h is already
 * included above, so only the game's calls are renamed. */
float pc_atan2f(float y, float x);
/* object-like on purpose: the katana headers also declare "extern float atan2f(float,float);", which becomes pc_atan2f too */
#define atan2f pc_atan2f

/* GCC's va_list name used by some CRI sources */
#include <stdarg.h>
typedef va_list __gnuc_va_list;

/* The EE (and the MWCC compiler the game was built with) have a 64-bit "long"; game code and
 * structures depend on it (GS register values, DMA tags, file data). PC platform files that
 * talk to Windows/SDL are compiled with PC_NATIVE_LONG instead. */
#ifndef PC_NATIVE_LONG
#define long long long
#endif
#include "pc_asm2c.h"
