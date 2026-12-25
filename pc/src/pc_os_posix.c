/* PC port: POSIX (Linux) implementation of pc_os.h. Same interface as pc_os_win32.c; the Windows file is empty here and this one is empty on Windows.
 * Not in this first version (every call below is a safe no-op or fallback): crash handler with stack traces, hang watchdog, stall sampler,
 * real vblank source. The game runs without them; vsync_lock falls back to the 59.94 Hz software timer when pcOsVblankInit returns 0. */
#ifndef _WIN32

#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <ucontext.h>
#include <sys/resource.h>
#include <sys/mman.h>

#include "pc_os.h"

/* ------------------------------------------------------------------------------------------- */
/* Fibers: the game's cooperative "threads" (see pcOsFiber* users) on top of ucontext. A fiber that returns from its entry function goes back
 * to the main fiber, like ending a Windows fiber would end the thread. */

typedef struct PcFiber
{
    ucontext_t ctx;
    void* stack;
    size_t stack_size;
    void (*entry)(void*);
    void* arg;
} PcFiber;

static PcFiber main_fiber;
static PcFiber* current_fiber;

void* pcOsFiberFromThread(void)
{
    if (current_fiber == NULL)
    {
        getcontext(&main_fiber.ctx);
        current_fiber = &main_fiber;
    }

    return &main_fiber;
}

/* makecontext only passes int arguments: the fiber pointer travels as two 32-bit halves so this also works on a 64-bit build */
static void fiber_proc(unsigned int hi, unsigned int lo)
{
    PcFiber* f = (PcFiber*)(((uintptr_t)hi << 16 << 16) | (uintptr_t)lo);

    f->entry(f->arg);
}

void* pcOsFiberCreate(unsigned int stack_size, void (*entry)(void*), void* arg)
{
    PcFiber* f = (PcFiber*)calloc(1, sizeof(PcFiber));
    uintptr_t p = (uintptr_t)f;

    if (f == NULL) return NULL;

    f->stack_size = (stack_size != 0) ? stack_size : (256u * 1024u);
    f->stack = mmap(NULL, f->stack_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (f->stack == MAP_FAILED)
    {
        free(f);
        return NULL;
    }

    f->entry = entry;
    f->arg = arg;

    getcontext(&f->ctx);
    f->ctx.uc_stack.ss_sp = f->stack;
    f->ctx.uc_stack.ss_size = f->stack_size;
    f->ctx.uc_link = &main_fiber.ctx;
    makecontext(&f->ctx, (void (*)(void))fiber_proc, 2, (unsigned int)(p >> 16 >> 16), (unsigned int)(p & 0xFFFFFFFFu));

    return f;
}

void pcOsFiberSwitch(void* fiber)
{
    PcFiber* next = (PcFiber*)fiber;
    PcFiber* prev;

    pcOsFiberFromThread();
    prev = current_fiber;
    if (next == prev) return;

    current_fiber = next;
    swapcontext(&prev->ctx, &next->ctx);
}

void pcOsFiberDelete(void* fiber)
{
    PcFiber* f = (PcFiber*)fiber;

    if ((f == NULL) || (f == &main_fiber)) return;
    if (f == current_fiber) return;   /* a fiber cannot free the stack it runs on (Windows ends the thread here; the game never does this) */

    munmap(f->stack, f->stack_size);
    free(f);
}

/* ------------------------------------------------------------------------------------------- */
/* Time */

double pcOsTime(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static double perf_slept_ms, perf_worst_over_ms;

void pcOsPerfSleepTake(double* slept_ms, double* worst_overshoot_ms)
{
    *slept_ms = perf_slept_ms;
    *worst_overshoot_ms = perf_worst_over_ms;
    perf_slept_ms = perf_worst_over_ms = 0.0;
}

void pcOsSleep(double seconds)
{
    double t_begin = pcOsTime();
    double end = t_begin + seconds;

    /* coarse sleep, then spin for the last 1.5 ms for accurate frame pacing (same scheme as the Windows version) */
    if (seconds > 0.002)
    {
        double coarse = seconds - 0.0015;
        struct timespec ts;

        ts.tv_sec = (time_t)coarse;
        ts.tv_nsec = (long)((coarse - (double)ts.tv_sec) * 1e9);
        nanosleep(&ts, NULL);
    }

    while (pcOsTime() < end)
    {
        /* spin */
    }

    if (seconds > 0.0)
    {
        double over = (pcOsTime() - end) * 1000.0;

        perf_slept_ms += (pcOsTime() - t_begin) * 1000.0;
        if (over > perf_worst_over_ms) perf_worst_over_ms = over;
    }
}

/* ------------------------------------------------------------------------------------------- */
/* Vblank: no real source yet (planned: Wayland frame callbacks / GLX_SGI_video_sync). 0 / 0.0 / -1 = the game keeps its software timer. */

int pcOsVblankInit(void) { return 0; }
double pcOsVblankRefreshHz(void) { return 0.0; }
double pcOsVblankWait(void) { return -1.0; }

/* ------------------------------------------------------------------------------------------- */
/* Boot trace: a synchronous file next to the working directory, truncated on the first call, every line flushed before returning */

void pcOsStartupLog(const char* message)
{
    static int started;
    FILE* f = fopen("recvx_startup.log", started ? "a" : "w");
    struct timespec ts;

    if (f == NULL) return;
    started = 1;

    clock_gettime(CLOCK_REALTIME, &ts);
    fprintf(f, "%u.%03u %s\n", (unsigned)ts.tv_sec, (unsigned)(ts.tv_nsec / 1000000L), message);
    fflush(f);
    fclose(f);
}

/* Linux programs started from a terminal already have stdout/stderr */
void pcOsOpenConsole(void) { }

/* no window icon through a native handle on Linux (SDL_SetWindowIcon would be the way; later) */
void pcOsSetWindowIcon(void* hwnd) { (void)hwnd; }

/* start another program without waiting for it */
int pcOsLaunch(const char* exe_path)
{
    pid_t pid = fork();

    if (pid < 0) return 0;
    if (pid == 0)
    {
        execl(exe_path, exe_path, (char*)NULL);
        _exit(127);
    }

    return 1;
}

/* ------------------------------------------------------------------------------------------- */
/* Diagnostics (not implemented yet): crash handler, hang watchdog and stall sampler */

void pcOsInstallDiagnostics(void) { }
void pcOsHeartbeat(void) { }
void pcOsPerfWatch(void) { }

double pcOsThreadMcycles(void)
{
    struct timespec ts;

    /* CPU time of this thread in "mega-cycles" is unknown without a known clock rate: 0 means unknown, as the header says */
    (void)ts;
    return 0.0;
}

void pcOsProcMem(unsigned* page_faults, unsigned* working_set_kb)
{
    struct rusage ru;

    *page_faults = 0;
    *working_set_kb = 0;
    if (getrusage(RUSAGE_SELF, &ru) == 0)
    {
        *page_faults = (unsigned)ru.ru_minflt + (unsigned)ru.ru_majflt;
        *working_set_kb = (unsigned)ru.ru_maxrss;   /* kilobytes on Linux */
    }
}

void pcOsLogStack(const char* why) { (void)why; }

#endif /* !_WIN32 */
