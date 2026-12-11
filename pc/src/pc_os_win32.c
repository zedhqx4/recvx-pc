/* PC port: Windows implementation of pc_os.h */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <timeapi.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "pc_os.h"

/* Scratchpad allocation diagnostics are logged by the platform layer. */
void pcLog(const char* fmt, ...);

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "user32.lib")

typedef struct {
    void (*entry)(void*);
    void* arg;
} FiberStart;

static void* main_fiber;

void* pcOsFiberFromThread(void)
{
    if (main_fiber == NULL)
    {
        main_fiber = ConvertThreadToFiber(NULL);
    }

    return main_fiber;
}

static void CALLBACK fiber_proc(void* param)
{
    FiberStart start = *(FiberStart*)param;

    HeapFree(GetProcessHeap(), 0, param);
    start.entry(start.arg);
}

void* pcOsFiberCreate(unsigned int stack_size, void (*entry)(void*), void* arg)
{
    FiberStart* start = HeapAlloc(GetProcessHeap(), 0, sizeof(FiberStart));

    start->entry = entry;
    start->arg = arg;

    return CreateFiber(stack_size, fiber_proc, start);
}

void pcOsFiberSwitch(void* fiber)
{
    SwitchToFiber(fiber);
}

void pcOsFiberDelete(void* fiber)
{
    DeleteFiber(fiber);
}

/* The PS2 scratchpad (16 KB at 0x70000000) is addressed with literal constants by the game
 * (WORKBASE, DMA tags), so it is placed at that very address. */
void* pcOsAllocScratchpad(void)
{
    const uintptr_t address = (uintptr_t)0x70000000u;
    void* p = VirtualAlloc((void*)address, 0x4000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

    if (p == NULL)
    {
        DWORD alloc_error = GetLastError();
        MEMORY_BASIC_INFORMATION mbi;

        if (VirtualQuery((const void*)address, &mbi, sizeof(mbi)) == sizeof(mbi))
        {
            char owner_path[MAX_PATH] = "";
            HMODULE owner = NULL;

            /* Identify a DLL occupying the requested address when possible. */
            if ((mbi.AllocationBase != NULL) &&
                GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)mbi.AllocationBase, &owner))
            {
                GetModuleFileNameA(owner, owner_path, sizeof(owner_path));
            }

            pcLog("scratchpad: VirtualAlloc at 0x70000000 failed (error=%lu); region base=%p allocation=%p size=0x%Ix state=0x%lx type=0x%lx owner=%s",
                  (unsigned long)alloc_error, mbi.BaseAddress, mbi.AllocationBase, (size_t)mbi.RegionSize,
                  (unsigned long)mbi.State, (unsigned long)mbi.Type,
                  owner_path[0] ? owner_path : "(not identified as a loaded DLL)");
        }
        else
        {
            pcLog("scratchpad: VirtualAlloc at 0x70000000 failed (error=%lu); VirtualQuery failed (error=%lu)",
                  (unsigned long)alloc_error, (unsigned long)GetLastError());
        }
    }

    return p;
}

int pcOsRelaunchSelf(int max_attempts)
{
    char env[16], cmd[4096];
    int attempt = 0;
    DWORD n = GetEnvironmentVariableA("RECVX_RELAUNCH", env, sizeof(env));
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    if (n > 0 && n < sizeof(env)) attempt = atoi(env);
    if (attempt >= max_attempts) return 0;
    snprintf(env, sizeof(env), "%d", attempt + 1);
    SetEnvironmentVariableA("RECVX_RELAUNCH", env);
    snprintf(cmd, sizeof(cmd), "%s", GetCommandLineA());
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    pcLog("scratchpad: reintento %d de %d con otra disposicion de memoria", attempt + 1, max_attempts);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ExitProcess(0);
    return 1;
}

double pcOsTime(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;

    if (freq.QuadPart == 0)
    {
        QueryPerformanceFrequency(&freq);
        timeBeginPeriod(1);
    }

    QueryPerformanceCounter(&now);

    return (double)now.QuadPart / (double)freq.QuadPart;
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

    /* coarse sleep, then spin for the last millisecond for accurate frame pacing */
    if (seconds > 0.002)
    {
        Sleep((DWORD)((seconds - 0.0015) * 1000.0));
    }

    while (pcOsTime() < end)
    {
        YieldProcessor();
    }

    if (seconds > 0.0)
    {
        double over = (pcOsTime() - end) * 1000.0;

        perf_slept_ms += (pcOsTime() - t_begin) * 1000.0;
        if (over > perf_worst_over_ms) perf_worst_over_ms = over;
    }
}

/* ------------------------------------------------------------------------------------------- */
/* display timing through the desktop compositor (dwmapi.dll is loaded dynamically: no extra import library) */
#include <dwmapi.h>
#undef small   /* rpcndr.h (pulled in by dwmapi.h) defines "small" as char, which breaks the HICON small variable in pcOsSetWindowIcon */

typedef HRESULT (WINAPI *PcDwmFlushFn)(void);
typedef HRESULT (WINAPI *PcDwmTimingFn)(HWND, DWM_TIMING_INFO*);
static PcDwmFlushFn pc_dwm_flush;
static PcDwmTimingFn pc_dwm_timing;

int pcOsVblankInit(void)
{
    HMODULE m;

    if (pc_dwm_flush && pc_dwm_timing)
    {
        return 1;
    }

    m = LoadLibraryA("dwmapi.dll");
    if (m == NULL)
    {
        return 0;
    }

    pc_dwm_flush = (PcDwmFlushFn)(void*)GetProcAddress(m, "DwmFlush");
    pc_dwm_timing = (PcDwmTimingFn)(void*)GetProcAddress(m, "DwmGetCompositionTimingInfo");

    return (pc_dwm_flush != NULL && pc_dwm_timing != NULL);
}

static int dwm_timing_info(DWM_TIMING_INFO* ti)
{
    memset(ti, 0, sizeof(*ti));
    ti->cbSize = (UINT32)sizeof(*ti);

    return pc_dwm_timing != NULL && SUCCEEDED(pc_dwm_timing(NULL, ti));
}

double pcOsVblankRefreshHz(void)
{
    DWM_TIMING_INFO ti;

    if (!dwm_timing_info(&ti) || ti.rateRefresh.uiDenominator == 0)
    {
        return 0.0;
    }

    return (double)ti.rateRefresh.uiNumerator / (double)ti.rateRefresh.uiDenominator;
}

double pcOsVblankWait(void)
{
    if (pc_dwm_flush == NULL || FAILED(pc_dwm_flush()))
    {
        return -1.0;
    }

    return pcOsTime();
}

/* ------------------------------------------------------------------------------------------- */
/* diagnostics: stack traces on crashes and when the game stops presenting frames */

#include <dbghelp.h>
#include <stdarg.h>
#include <stdio.h>

#pragma comment(lib, "dbghelp.lib")

static HANDLE main_thread;
static volatile LONG heartbeat;
static volatile LONG watchdog_reported;
static CRITICAL_SECTION sym_lock;

void pcLog(const char* fmt, ...);
void pcLogFlush(void);

/* the watchdog walks the main thread's stack while that thread is suspended: it may hold the
 * heap or the log's lock then, so the lines are collected here and logged after it resumes */
static char stack_text[8192];
static size_t stack_len;
static int stack_collect;

static void stack_line(const char* fmt, ...)
{
    va_list ap;
    char line[512];

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    if (!stack_collect)
    {
        pcLog("%s", line);
    }
    else if (stack_len + strlen(line) + 2 < sizeof(stack_text))
    {
        stack_len += (size_t)snprintf(stack_text + stack_len, sizeof(stack_text) - stack_len, "%s\n", line);
    }
}

static void print_stack(HANDLE thread, CONTEXT* ctx, const char* why)
{
    STACKFRAME64 frame;
    HANDLE process = GetCurrentProcess();
    int depth;

    EnterCriticalSection(&sym_lock);

    memset(&frame, 0, sizeof(frame));
    frame.AddrPC.Offset = ctx->Eip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx->Ebp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx->Esp;
    frame.AddrStack.Mode = AddrModeFlat;

    stack_line("---- %s ----", why);

    for (depth = 0; depth < 40; depth++)
    {
        char buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO* sym = (SYMBOL_INFO*)buf;
        IMAGEHLP_LINE64 line;
        DWORD64 disp = 0;
        DWORD ldisp = 0;

        if (!StackWalk64(IMAGE_FILE_MACHINE_I386, process, thread, &frame, ctx, NULL,
                         SymFunctionTableAccess64, SymGetModuleBase64, NULL) || (frame.AddrPC.Offset == 0))
        {
            break;
        }

        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        line.SizeOfStruct = sizeof(line);

        if (SymFromAddr(process, frame.AddrPC.Offset, &disp, sym))
        {
            if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &ldisp, &line))
            {
                stack_line("  %s  %s:%lu", sym->Name, line.FileName, line.LineNumber);
            }
            else
            {
                stack_line("  %s+0x%llx", sym->Name, disp);
            }
        }
        else
        {
            HMODULE hm = NULL;
            char mod[260] = "?";

            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)(uintptr_t)frame.AddrPC.Offset, &hm) && hm != NULL)
            {
                char full[260];
                const char* base;

                if (GetModuleFileNameA(hm, full, (DWORD)sizeof(full)) > 0)
                {
                    base = strrchr(full, '\\');
                    snprintf(mod, sizeof(mod), "%s", base ? base + 1 : full);
                }
                stack_line("  0x%08llx  %s+0x%llx", frame.AddrPC.Offset, mod, frame.AddrPC.Offset - (DWORD64)(uintptr_t)hm);
            }
            else
            {
                stack_line("  0x%08llx", frame.AddrPC.Offset);
            }
        }
    }

    LeaveCriticalSection(&sym_lock);
}

static LONG WINAPI crash_handler(EXCEPTION_POINTERS* ep)
{
    char why[128];

    snprintf(why, sizeof(why), "crash: exception 0x%08lx at 0x%p", ep->ExceptionRecord->ExceptionCode,
             ep->ExceptionRecord->ExceptionAddress);
    /* the stack walk updates the context it is given: walk a copy, keep the registers intact */
    {
        CONTEXT walk = *ep->ContextRecord;
        const CONTEXT* c = ep->ContextRecord;

        print_stack(GetCurrentThread(), &walk, why);

        /* registers and, for access violations, the faulting address: names the bad pointer */
        pcLog("  eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx",
              c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);

        if ((ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) &&
            (ep->ExceptionRecord->NumberParameters >= 2))
        {
            pcLog("  %s address 0x%08lx", (ep->ExceptionRecord->ExceptionInformation[0] == 1) ? "writing" : "reading",
                  (unsigned long)ep->ExceptionRecord->ExceptionInformation[1]);
        }
    }

    pcLogFlush();

    /* tell the player instead of just vanishing (scripted test runs stay unattended) */
    if ((getenv("RECVX_INPUT") == NULL) && (getenv("RECVX_REPLAY") == NULL))
    {
        MessageBoxA(NULL, "The game stopped because of an error.\n\n"
                          "Details were saved to recvx.log next to recvx.exe. If you report the problem, "
                          "please include recvx.log and last_run_input.txt (a recording of this session).",
                    "Resident Evil Code: Veronica X", MB_ICONERROR | MB_OK | MB_TOPMOST | MB_SETFOREGROUND);
    }

    return EXCEPTION_EXECUTE_HANDLER;
}

static DWORD WINAPI watchdog(LPVOID param)
{
    LONG last = -1;
    int stalled = 0;

    (void)param;

    for (;;)
    {
        Sleep(250);

        if (heartbeat != last)
        {
            last = heartbeat;
            stalled = 0;
            continue;
        }

        /* checked 4 times a second: a stall of 2 seconds logs the main thread's stack */
        if ((++stalled == 8) && !watchdog_reported)
        {
            CONTEXT ctx;

            watchdog_reported = 1;

            stack_len = 0;
            stack_text[0] = 0;
            stack_collect = 1;
            SuspendThread(main_thread);
            memset(&ctx, 0, sizeof(ctx));
            ctx.ContextFlags = CONTEXT_FULL;

            if (GetThreadContext(main_thread, &ctx))
            {
                print_stack(main_thread, &ctx, "watchdog: no frame presented for 2 seconds");
            }

            ResumeThread(main_thread);
            stack_collect = 0;

            if (stack_len != 0)
            {
                stack_text[stack_len - 1] = 0;   /* pcLog adds the last line break */
                pcLog("%s", stack_text);
            }
        }
    }
}

/* A tiny synchronous trace that does not depend on SDL, the normal logger, or its worker
 * thread. The first call truncates the previous run; every marker is flushed before returning. */
void pcOsStartupLog(const char* message)
{
    static int started;
    char path[1024], line[768];
    char* slash;
    DWORD path_len, written;
    SYSTEMTIME now;
    HANDLE file;
    int n;

    path_len = GetModuleFileNameA(NULL, path, (DWORD)sizeof(path));
    if ((path_len == 0) || (path_len >= sizeof(path)))
        return;

    slash = strrchr(path, '\\');
    {
        char* other = strrchr(path, '/');
        if ((other != NULL) && ((slash == NULL) || (other > slash)))
            slash = other;
    }
    if (slash != NULL)
        slash[1] = '\0';

    if (strlen(path) + sizeof("recvx-startup.log") >= sizeof(path))
        return;
    {   /* sin "log=1" en recvx.ini no se escribe nada */
        static int on = -1;
        extern int pcIniFileGetInt(const char* ini, const char* key, int def);
        if (on < 0)
        {
            char ini[1100];
            snprintf(ini, sizeof(ini), "%srecvx.ini", path);
            on = pcIniFileGetInt(ini, "log", 0) != 0;
        }
        if (!on)
            return;
    }
    strcat(path, "recvx-startup.log");

    file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       started ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    started = 1;

    GetLocalTime(&now);
    n = snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u.%03u  %s\r\n",
                 now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                 now.wMilliseconds, message != NULL ? message : "(null)");
    if (n > 0)
    {
        if (n >= (int)sizeof(line))
            n = (int)sizeof(line) - 1;
        WriteFile(file, line, (DWORD)n, &written, NULL);
        FlushFileBuffers(file);
    }
    CloseHandle(file);
}

/* recvx.exe is a Windows (not console) program: the log goes to recvx.log, and a console
 * window for it only opens when asked for */
void pcOsOpenConsole(void)
{
    if (AllocConsole())
    {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        SetConsoleTitleA("recvx log");
    }
}

int pcOsLaunch(const char* exe_path)
{
    char cmd[MAX_PATH + 4], dir[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char* slash;

    snprintf(cmd, sizeof(cmd), "\"%s\"", exe_path);
    snprintf(dir, sizeof(dir), "%s", exe_path);

    if ((slash = strrchr(dir, '\\')) != NULL || (slash = strrchr(dir, '/')) != NULL)
    {
        *slash = 0;
    }

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);

    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi))
    {
        return 0;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

void pcOsSetWindowIcon(void* hwnd)
{
    HICON big = (HICON)LoadImageA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    HICON small = (HICON)LoadImageA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

    if (big != NULL)
    {
        SendMessageA((HWND)hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    }

    if (small != NULL)
    {
        SendMessageA((HWND)hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
    }
}

void pcOsInstallDiagnostics(void)
{
    if (main_thread != NULL)
    {
        return;
    }

    InitializeCriticalSection(&sym_lock);
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(GetCurrentProcess(), NULL, TRUE);

    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &main_thread, 0, FALSE,
                    DUPLICATE_SAME_ACCESS);

    SetUnhandledExceptionFilter(crash_handler);
    CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
}

/* ------------------------------------------------------------------------------------------- */
/* perf_log: stall sampler, thread cycles, memory */

#include <psapi.h>
#pragma comment(lib, "psapi.lib")

void pcPlatformExeDir(char* out, int size);
static volatile LONG perf_watch_started;

/* While the main thread has not presented for 90 ms (a frame is 33 ms), samples its stack every ~40 ms into
 * perf_events.txt: names the function where a hitch or freeze is stuck, in the same run. */
static DWORD WINAPI perf_watchdog(LPVOID param)
{
    LONG last = -1;
    double t_change = pcOsTime();
    int samples = 0;

    (void)param;

    for (;;)
    {
        double stalled_ms;

        Sleep(10);

        if (heartbeat != last)
        {
            last = heartbeat;
            t_change = pcOsTime();
            samples = 0;
            continue;
        }

        stalled_ms = (pcOsTime() - t_change) * 1000.0;

        if ((stalled_ms >= 90.0 + (double)samples * 40.0) && (samples < 120))
        {
            CONTEXT ctx;
            char path[1100];
            FILE* f;
            char why[96];

            samples++;
            stack_len = 0;
            stack_text[0] = 0;
            stack_collect = 1;
            SuspendThread(main_thread);
            memset(&ctx, 0, sizeof(ctx));
            ctx.ContextFlags = CONTEXT_FULL;

            snprintf(why, sizeof(why), "STALL sample %d: main thread has not presented for %.0f ms", samples, stalled_ms);

            if (GetThreadContext(main_thread, &ctx))
            {
                print_stack(main_thread, &ctx, why);
            }

            ResumeThread(main_thread);
            stack_collect = 0;

            pcPlatformExeDir(path, (int)sizeof(path) - 32);
            strcat(path, "/perf_events.txt");

            if ((f = fopen(path, "a")) != NULL)
            {
                fprintf(f, "%s\n", stack_text);
                fclose(f);
            }
        }
    }
}

void pcOsPerfWatch(void)
{
    if (InterlockedExchange(&perf_watch_started, 1) == 0)
    {
        watchdog_reported = 1;   /* the 2 s watchdog would collide with this one on the shared stack buffer */
        CloseHandle(CreateThread(NULL, 0, perf_watchdog, NULL, 0, NULL));
    }
}

double pcOsThreadMcycles(void)
{
    ULONG64 cycles = 0;

    if (!QueryThreadCycleTime(GetCurrentThread(), &cycles))
    {
        return 0;
    }

    return (double)cycles / 1000000.0;
}

void pcOsProcMem(unsigned* page_faults, unsigned* working_set_kb)
{
    PROCESS_MEMORY_COUNTERS pmc;

    *page_faults = 0;
    *working_set_kb = 0;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);

    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
    {
        *page_faults = (unsigned)pmc.PageFaultCount;
        *working_set_kb = (unsigned)(pmc.WorkingSetSize / 1024);
    }
}

void pcOsHeartbeat(void)
{
    InterlockedIncrement(&heartbeat);
    if (!perf_watch_started) watchdog_reported = 0;
}

/* debug: log the current call stack */
void pcOsLogStack(const char* why)
{
    CONTEXT ctx;

    RtlCaptureContext(&ctx);
    print_stack(GetCurrentThread(), &ctx, why);
}
