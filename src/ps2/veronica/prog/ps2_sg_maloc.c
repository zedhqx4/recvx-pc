#include "../../../ps2/veronica/prog/ps2_sg_maloc.h"

#if defined(PC_ABI_LP64)
#include "../../../ps2/veronica/prog/binfunc.h"
#endif

#if defined(PC_ABI_LP64)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#define PS2_MALLOC_MEM_SIZE 13422592u
unsigned char* Ps2_malloc_mem;
#else
#define PS2_MALLOC_MEM_SIZE 13422592u
unsigned char Ps2_malloc_mem[PS2_MALLOC_MEM_SIZE] __attribute__((aligned(64)));
#endif
HM* Ps2_malloc_p;
unsigned int __free_malloc_size;
unsigned int __max_malloc_size;

// 100% matching! 
void syFree(void* ap)
{
    HM* search_work;

    if (ap == NULL) 
    {
        return;
    }

#if defined(PC_ABI_LP64)
    bhBinfuncRelease(ap);
#endif

    for (search_work = Ps2_malloc_p; search_work->pNext_work != NULL; search_work = search_work->pNext_work) 
    {
        if (ap == (search_work->pNext_work + 1)) 
        {
            search_work->Total_size += search_work->pNext_work->Total_size + sizeof(HM);
            __free_malloc_size += search_work->pNext_work->Use_size + sizeof(HM);
            
            search_work->pNext_work = search_work->pNext_work->pNext_work;
            return;
        }
    }
}

// 100% matching!
void* syMalloc(unsigned int nbytes) // this function might have actually been based on njMalloc
{
    HM* search_work; 
    
    nbytes = ALIGN(nbytes, sizeof(HM)); 

    search_work = Ps2_malloc_p; 

    while (search_work->pNext_work != NULL) 
    { 
        if ((search_work->Total_size - search_work->Use_size) >= (nbytes + sizeof(HM))) 
        { 
            goto label;
        } 
        else
        {
            search_work = search_work->pNext_work;
        }
    } 
    
    if ((search_work->Total_size - search_work->Use_size) < (nbytes + sizeof(HM))) 
    { 
        return NULL; 
    }

label:
    if (search_work->pNext_work == NULL) 
    { 
        search_work->pNext_work = (HM*)ALIGN(GET_NEXT_WRK(search_work), 4);
        
        search_work->pNext_work->pNext_work = NULL; 
    } 
    else 
    { 
        HM* temp; // not from the debugging symbols

        temp = search_work->pNext_work;
        
        search_work->pNext_work = (HM*)ALIGN(GET_NEXT_WRK(search_work), 4); 
        
        search_work->pNext_work->pNext_work = temp; 
    }
    
    search_work->pNext_work->Total_size = search_work->Total_size - (search_work->Use_size + sizeof(HM));
    search_work->pNext_work->Use_size = nbytes; 
    
    search_work->Total_size = search_work->Use_size; 
    
    __free_malloc_size -= nbytes + sizeof(HM);
    
    return GET_DATA_PTR(search_work->pNext_work); 
} 

// 100% matching!
Void syMallocFinish(Void)
{
#if defined(PC_ABI_LP64)
    bhBinfuncReleaseAll();
    if (Ps2_malloc_mem != NULL)
    {
        munmap(Ps2_malloc_mem, PS2_MALLOC_MEM_SIZE);
        Ps2_malloc_mem = NULL;
    }
    Ps2_malloc_p = NULL;
#endif
}

// 100% matching!
Void syMallocInit(Void *heap, Uint32 size)
{
#if defined(PC_ABI_LP64)
    if (Ps2_malloc_mem == NULL)
    {
        void* mem = mmap(NULL, PS2_MALLOC_MEM_SIZE, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
        uintptr_t base;

        if (mem == MAP_FAILED)
        {
            perror("RECVX: mmap 32-bit game heap");
            abort();
        }

        base = (uintptr_t)mem;
        if ((base > UINT32_MAX) || ((PS2_MALLOC_MEM_SIZE - 1u) > (UINT32_MAX - base)))
        {
            munmap(mem, PS2_MALLOC_MEM_SIZE);
            fprintf(stderr, "RECVX: game heap was not allocated below 4 GiB\\n");
            abort();
        }

        Ps2_malloc_mem = (unsigned char*)mem;
    }
    memset(Ps2_malloc_mem, 0, PS2_MALLOC_MEM_SIZE);
    Ps2_malloc_p = (HM*)Ps2_malloc_mem;
#else
    Ps2_malloc_p = (HM*)&Ps2_malloc_mem;
#endif

    Ps2_malloc_p->Use_size = 0;
    Ps2_malloc_p->Total_size = 13422528;
    
    Ps2_malloc_p->pNext_work = NULL;
    
    __free_malloc_size = 13422528;
}

// 100% matching!
Void syMallocStat(Uint32 *wholeFreeSize, Uint32 *biggestFreeBlockSize)
{
    HM* search_work;

    __max_malloc_size = 0;
    
    for (search_work = Ps2_malloc_p; search_work != NULL; search_work = search_work->pNext_work) 
    {
        if (__max_malloc_size < (search_work->Total_size - search_work->Use_size)) 
        {
            __max_malloc_size = search_work->Total_size - search_work->Use_size;
        }
    }
    
    *wholeFreeSize = __free_malloc_size;
    *biggestFreeBlockSize = __max_malloc_size;
}
