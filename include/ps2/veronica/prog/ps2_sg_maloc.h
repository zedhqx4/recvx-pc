#ifndef _PS2_SG_MALOC_H_
#define _PS2_SG_MALOC_H_

#include "types.h"
#include "macros.h"

typedef struct HM HM; 
struct HM
{
    // total size: 0x40
	unsigned int Use_size;    // offset 0x0, size 0x4
    unsigned int Total_size;  // offset 0x4, size 0x4
    unsigned int dummy;       // offset 0x8, size 0x4
#if defined(PC_ABI_LP64)
    unsigned int pointer_align_pad; /* keep the native pointer aligned at 0x10 */
    HM* pNext_work;                  /* native 64-bit host pointer */
    unsigned int dummy64[10];        /* keep HM at the original 0x40-byte size */
#else
    HM* pNext_work;                  /* original 32-bit pointer at offset 0xC */
    unsigned int dummy64[12];
#endif
};

#if defined(PC_ABI_LP64)
_Static_assert(sizeof(HM) == 0x40, "HM allocator header must remain 64 bytes");
#endif

void syFree(void* ap);
void* syMalloc(unsigned int nbytes);
Void syMallocFinish(Void);
Void syMallocInit(Void *heap, Uint32 size);
Void syMallocStat(Uint32 *wholeFreeSize, Uint32 *biggestFreeBlockSize);

#endif
