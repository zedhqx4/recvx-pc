/* PC port: thin OS layer (kept free of game headers so windows.h never meets them). */
#pragma once

void* pcOsFiberFromThread(void);
void* pcOsFiberCreate(unsigned int stack_size, void (*entry)(void*), void* arg);
void  pcOsFiberSwitch(void* fiber);
void  pcOsFiberDelete(void* fiber);

double pcOsTime(void);          /* seconds, monotonic */
void   pcOsSleep(double seconds);

void pcOsOpenConsole(void);
void pcOsStartupLog(const char* message); /* synchronous boot trace next to recvx.exe */
void pcOsSetWindowIcon(void* hwnd);
int  pcOsLaunch(const char* exe_path);    /* start another program (no waiting); 0 on failure */  /* the exe's icon (pc/res/recvx.ico) on a window */          /* a console window for stdout (RECVX_CONSOLE=1) */
void pcOsInstallDiagnostics(void);   /* crash handler + hang watchdog (stack traces to the log) */
void pcOsHeartbeat(void);            /* call once per presented frame */
/* perf_log: instrumentation (see pc_platform.c) */
void pcOsPerfWatch(void);                                   /* starts the fast stall sampler: stack of the main thread while a frame takes > 90 ms */
double pcOsThreadMcycles(void);                             /* millions of CPU cycles used so far by the calling thread (0 if unknown); double: this header is included by game code where "long" is a macro */
void pcOsProcMem(unsigned* page_faults, unsigned* working_set_kb);
void pcOsPerfSleepTake(double* slept_ms, double* worst_overshoot_ms);
/* Real vertical-blank source for vsync_lock (one backend per OS; the kernel only uses these four calls). A backend that cannot provide it returns
 * 0 / 0.0 / -1 and the game keeps the 59.94 Hz software timer. Windows: DWM (pc_os_win32.c, dwmapi.dll loaded dynamically). Planned: Linux/Wayland
 * frame callbacks or GLX_SGI_video_sync, macOS CVDisplayLink, Android Choreographer, PS Vita sceDisplayWaitVblankStart. "long" is avoided: game code includes this header. */
int    pcOsVblankInit(void);                                   /* 1 if DwmFlush / DwmGetCompositionTimingInfo are available */
double pcOsVblankRefreshHz(void);                              /* exact refresh rate of the composition (e.g. 59.9400 or 60.0000), 0 if unknown */
double pcOsVblankWait(void);                             /* blocks until the next real vblank; returns pcOsTime() on wake-up, or -1 on failure */

void* pcOsAllocScratchpad(void);    /* 16 KB at 0x70000000, or NULL */
/* The scratchpad address was taken by a DLL (ASLR picks a different layout each run): start the program again, up to max_attempts
 * times in a row. Does not return when the new process was started; returns 0 when it cannot or the attempts are used up. */
int pcOsRelaunchSelf(int max_attempts);
