/* PC port: SDL window, frame presentation, logging and controller input. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <SDL3/SDL_atomic.h>

#ifdef _WIN32
#include <io.h>
#endif

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "pc_gfx.h"

#include "pc_platform.h"
#include "pc_os.h"
#include "pc_renderer.h"
#include "pc_bindings.h"
#include "pc_audio.h"
#include "../res/version.h"
#include "pc_kernel.h"

static unsigned int frames;   /* frames presented */
static struct { double last, sum, worst, swap, present; int n; } frame_time;
/* perf_log=1: un CSV con una fila por frame (perf_frames.csv junto al exe). Sin cambios de comportamiento. */
static struct { int on; FILE* f; double t0, present_ms, swap_ms; int mark; unsigned last_vblank; double pump_ms, misc_ms, flush_ms, rpresent_ms;
              double cyc_last; double init_t; FILE* ev; SDL_Mutex* ev_lock; int env_done; long dry_last; int lock_k; } perf;
static int pcRenderScale = 3;
static float pcRenderScaleX = 3.0f;
static float pcRenderScaleY = 3.0f;

#define PS2_WIDTH  640
#define PS2_HEIGHT 480

static SDL_Window* window;
static int pcPadFullscreenKey(void);
static int pcPadFullscreenButton(void);
static int title_event(const SDL_Event* ev);
static void save_event(const SDL_Event* ev);
static void save_tick(void);
static void fps_tick(void);
static void update_title(int force);
static void title_notice_show(const char* text);
/* SDL3 gives each window event its own event type; map the subset the platform handles. */
enum { PC_WINDOW_EVENT_NONE=0, PC_WINDOW_EVENT_MOVED, PC_WINDOW_EVENT_SIZE_CHANGED,
       PC_WINDOW_EVENT_MAXIMIZED, PC_WINDOW_EVENT_RESTORED, PC_WINDOW_EVENT_FOCUS_GAINED,
       PC_WINDOW_EVENT_FOCUS_LOST, PC_WINDOW_EVENT_EXPOSED };
static int pc_window_event(Uint32 type)
{
    switch (type) {
    case SDL_EVENT_WINDOW_MOVED: return PC_WINDOW_EVENT_MOVED;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: return PC_WINDOW_EVENT_SIZE_CHANGED;
    case SDL_EVENT_WINDOW_MAXIMIZED: return PC_WINDOW_EVENT_MAXIMIZED;
    case SDL_EVENT_WINDOW_RESTORED: return PC_WINDOW_EVENT_RESTORED;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: return PC_WINDOW_EVENT_FOCUS_GAINED;
    case SDL_EVENT_WINDOW_FOCUS_LOST: return PC_WINDOW_EVENT_FOCUS_LOST;
    case SDL_EVENT_WINDOW_EXPOSED: return PC_WINDOW_EVENT_EXPOSED;
    default: return PC_WINDOW_EVENT_NONE;
    }
}
/* Keep the old local show/hide/query call sites while using SDL3's boolean cursor API. */
enum { SDL_QUERY=-1, SDL_DISABLE=0, SDL_ENABLE=1 };
static int pc_sdl_show_cursor(int toggle)
{
    if (toggle == SDL_QUERY) return SDL_CursorVisible() ? SDL_ENABLE : SDL_DISABLE;
    if (toggle == SDL_ENABLE) return SDL_ShowCursor() ? SDL_ENABLE : -1;
    if (toggle == SDL_DISABLE) return SDL_HideCursor() ? SDL_DISABLE : -1;
    return -1;
}
#define SDL_ShowCursor(toggle) pc_sdl_show_cursor(toggle)

static FILE* log_file;

/* ------------------------------------------------------------------------------------------- */
/* file output on a thread of its own: recvx.log and the input recording are written there, so a
 * write that blocks (OneDrive or a virus scanner holding the file, a slow disk) never holds up a
 * frame. Writes to one file stay in order. */

typedef struct
{
    FILE* f;
    char* buf;
    size_t len, cap;
} OutQueue;

static OutQueue out_q[2];   /* 0 = log, 1 = input recording */
static SDL_Mutex* out_lock;
static SDL_Condition* out_wake;
static int out_busy;

static int out_thread(void* param)
{
    (void)param;

    for (;;)
    {
        int i;

        SDL_LockMutex(out_lock);

        while ((out_q[0].len == 0) && (out_q[1].len == 0))
        {
            SDL_WaitCondition(out_wake, out_lock);
        }

        out_busy = 1;

        for (i = 0; i < 2; i++)
        {
            OutQueue* q = &out_q[i];

            if (q->len != 0)
            {
                char* buf = q->buf;
                size_t len = q->len;
                FILE* f = q->f;

                q->buf = NULL;
                q->len = q->cap = 0;
                SDL_UnlockMutex(out_lock);

                fwrite(buf, 1, len, f);
                fflush(f);
                free(buf);

                SDL_LockMutex(out_lock);
            }
        }

        out_busy = 0;
        SDL_UnlockMutex(out_lock);
    }
}

static void out_write(int which, FILE* f, const char* text, size_t len)
{
    OutQueue* q = &out_q[which];

    if (out_lock == NULL)
    {
        out_lock = SDL_CreateMutex();
        out_wake = SDL_CreateCondition();
        SDL_DetachThread(SDL_CreateThread(out_thread, "file output", NULL));
        atexit(pcLogFlush);
    }

    SDL_LockMutex(out_lock);

    if (q->len + len > q->cap)
    {
        size_t cap = (q->cap != 0) ? q->cap : 4096;
        char* buf;

        while (q->len + len > cap)
        {
            cap *= 2;
        }

        if ((buf = (char*)realloc(q->buf, cap)) == NULL)
        {
            SDL_UnlockMutex(out_lock);
            return;
        }

        q->buf = buf;
        q->cap = cap;
    }

    q->f = f;
    memcpy(q->buf + q->len, text, len);
    q->len += len;
    SDL_SignalCondition(out_wake);
    SDL_UnlockMutex(out_lock);
}

/* waits (at most 3 seconds) until everything queued is in the files: before exiting, and on crashes */
void pcLogFlush(void)
{
    Uint32 start = SDL_GetTicks();

    if (out_lock == NULL)
    {
        return;
    }

    while (SDL_GetTicks() - start < 3000)
    {
        int done;

        SDL_LockMutex(out_lock);
        done = (out_q[0].len == 0) && (out_q[1].len == 0) && !out_busy;
        SDL_UnlockMutex(out_lock);

        if (done)
        {
            break;
        }

        SDL_Delay(5);
    }
}


/* ------------------------------------------------------------------------------------------- */
/* Anomaly trace: the game thread only publishes small facts into a bounded SPSC queue.
 * The consumer keeps a rolling history and opens its own file only after an anomaly.
 * No timestamps, allocation, formatting, file I/O, mutex or wait on the producer path. */

#define PC_TRACE_QUEUE_SIZE   4096
#define PC_TRACE_QUEUE_MASK   (PC_TRACE_QUEUE_SIZE - 1)
#define PC_TRACE_HISTORY_SIZE 8192
#define PC_TRACE_HISTORY_MASK (PC_TRACE_HISTORY_SIZE - 1)
#define PC_TRACE_SLOW_FRAME          0x01
#define PC_TRACE_LATE_TEXTURE        0x02
#define PC_TRACE_FRAME_FAST_FORWARD  0x01
#define PC_TRACE_FRAME_FOCUS_GAP     0x02

enum
{
    PC_TRACE_FRAME_DELIVERED = 1,
    PC_TRACE_DOOR_BEGIN,
    PC_TRACE_TRANSITION_BEGIN,
    PC_TRACE_ROOM_READ_BEGIN,
    PC_TRACE_ROOM_READY,
    PC_TRACE_GAMEPLAY_RESUMED,
    PC_TRACE_TEXTURE_CREATED,
    PC_TRACE_DISC_READ,
    PC_TRACE_FOCUS_PAUSE_BEGIN,
    PC_TRACE_FOCUS_PAUSE_END
};

enum
{
    PC_TRACE_PHASE_BOOT = 0,
    PC_TRACE_PHASE_TRANSITION,
    PC_TRACE_PHASE_ROOM_READY,
    PC_TRACE_PHASE_GAMEPLAY
};

typedef struct
{
    unsigned int sequence;
    unsigned int frame;
    int type;
    int a, b, c, d;
} PcTraceEvent;

typedef struct
{
    PcTraceEvent event;
    int phase;
} PcTraceRecord;

static PcTraceEvent trace_queue[PC_TRACE_QUEUE_SIZE];
static PcTraceRecord trace_history[PC_TRACE_HISTORY_SIZE];
static SDL_AtomicInt trace_head;
static SDL_AtomicInt trace_tail;
static SDL_AtomicInt trace_stop;
static SDL_AtomicInt trace_dropped;
static SDL_Thread* trace_thread;
static char trace_path[1100];
static unsigned int trace_frame = 1;
static unsigned int trace_sequence;
static int trace_producer_phase = PC_TRACE_PHASE_BOOT;
static int trace_speed_override;
static int trace_started;

/* Consumer-only state. */
static unsigned int trace_history_next;
static unsigned int trace_history_count;
static int trace_consumer_phase = PC_TRACE_PHASE_BOOT;
static int trace_pending_reasons;
static unsigned int trace_last_vblank;
static int trace_consumer_have_vblank;
static int trace_ignore_next_frame;
static int trace_incident_active;
static unsigned int trace_stable_frames;
static unsigned int trace_incident_number;
static FILE* trace_output;

static void trace_emit(int type, int a, int b, int c, int d)
{
    int head, next, tail;
    PcTraceEvent event;

    if (!trace_started)
        return;

    head = SDL_GetAtomicInt(&trace_head);
    next = (head + 1) & PC_TRACE_QUEUE_MASK;
    tail = SDL_GetAtomicInt(&trace_tail);

    /* Drop instead of ever blocking or overwriting unread records. */
    if (next == tail)
    {
        SDL_AddAtomicInt(&trace_dropped, 1);
        return;
    }

    event.sequence = ++trace_sequence;
    event.frame = trace_frame;
    event.type = type;
    event.a = a;
    event.b = b;
    event.c = c;
    event.d = d;

    trace_queue[head] = event;
    SDL_SetAtomicInt(&trace_head, next);
}

static const char* trace_phase_name(int phase)
{
    switch (phase)
    {
    case PC_TRACE_PHASE_TRANSITION: return "ROOM_TRANSITION";
    case PC_TRACE_PHASE_ROOM_READY: return "ROOM_READY";
    case PC_TRACE_PHASE_GAMEPLAY: return "GAMEPLAY";
    default: return "BOOT";
    }
}

static void trace_remember(const PcTraceEvent* event, int phase)
{
    PcTraceRecord* record = &trace_history[trace_history_next];

    record->event = *event;
    record->phase = phase;
    trace_history_next = (trace_history_next + 1) & PC_TRACE_HISTORY_MASK;

    if (trace_history_count < PC_TRACE_HISTORY_SIZE)
        trace_history_count++;
}

static void trace_write_event(FILE* f, const PcTraceRecord* record)
{
    const PcTraceEvent* e = &record->event;

    switch (e->type)
    {
    case PC_TRACE_FRAME_DELIVERED:
        fprintf(f, "  frame %u delivered | vblank=%u delta=%u%s%s | %s\n",
                e->frame, (unsigned int)e->a, (unsigned int)e->b,
                (e->c & PC_TRACE_FRAME_FAST_FORWARD) ? " (fast-forward)" : "",
                (e->c & PC_TRACE_FRAME_FOCUS_GAP) ? " (interval includes focus pause; excluded)" : "",
                trace_phase_name(record->phase));
        break;
    case PC_TRACE_DOOR_BEGIN:
        fprintf(f, "  frame %u | DOOR_OPEN / ROOM_TRANSITION_BEGIN | target stage=%d room=%d case=%d\n",
                e->frame, e->a, e->b, e->c);
        break;
    case PC_TRACE_TRANSITION_BEGIN:
        fprintf(f, "  frame %u | ROOM_TRANSITION_BEGIN (room loader without a door marker) | stage=%d room=%d case=%d\n",
                e->frame, e->a, e->b, e->c);
        break;
    case PC_TRACE_ROOM_READ_BEGIN:
        fprintf(f, "  frame %u | ROOM_FILE_READ_BEGIN | stage=%d room=%d case=%d\n",
                e->frame, e->a, e->b, e->c);
        break;
    case PC_TRACE_ROOM_READY:
        fprintf(f, "  frame %u | ROOM_READY | stage=%d room=%d case=%d\n",
                e->frame, e->a, e->b, e->c);
        break;
    case PC_TRACE_GAMEPLAY_RESUMED:
        fprintf(f, "  frame %u | GAMEPLAY_RESUMED / player control available | stage=%d room=%d case=%d\n",
                e->frame, e->a, e->b, e->c);
        break;
    case PC_TRACE_TEXTURE_CREATED:
        fprintf(f, "  frame %u | TEXTURE_CREATED | Gindex=%u bank=%u size=%ux%u bytes=%u\n",
                e->frame, (unsigned int)e->a, (unsigned int)e->b,
                (unsigned int)e->c, (unsigned int)e->d,
                (unsigned int)((unsigned int)e->c * (unsigned int)e->d * 4u));
        break;
    case PC_TRACE_DISC_READ:
        fprintf(f, "  frame %u | DISC_READ | LSN=%u sectors=%u\n",
                e->frame, (unsigned int)e->a, (unsigned int)e->b);
        break;
    case PC_TRACE_FOCUS_PAUSE_BEGIN:
        fprintf(f, "  frame %u | FOCUS_LOST / GAME_PAUSED_BY_WINDOW\n", e->frame);
        break;
    case PC_TRACE_FOCUS_PAUSE_END:
        fprintf(f, "  frame %u | FOCUS_GAINED / GAME_RESUMED\n", e->frame);
        break;
    default:
        fprintf(f, "  event %d (sequence %u)\n", e->type, e->sequence);
        break;
    }
}

static FILE* trace_open_output(void)
{
    if (trace_output == NULL)
    {
        trace_output = fopen(trace_path, "a");
        if (trace_output != NULL)
            fprintf(trace_output, "\n=== RECVX ANOMALY TRACE SESSION ===\n");
    }
    return trace_output;
}

static void trace_write_reasons(FILE* f, unsigned int frame, int reasons)
{
    if (reasons & PC_TRACE_SLOW_FRAME)
        fprintf(f, "  ANOMALY: frame %u crossed the expected frame interval (more than 2 game VBLANKs).\n", frame);
    if (reasons & PC_TRACE_LATE_TEXTURE)
        fprintf(f, "  ANOMALY: a new texture was created while the player had gameplay control.\n");
}

static void trace_dump_history(unsigned int frame, int reasons)
{
    FILE* f = trace_open_output();
    unsigned int count, start, i;
    int dropped;

    if (f == NULL)
        return;

    fprintf(f, "\n=== PERFORMANCE ANOMALY %u | frame %u | phase %s ===\n",
            ++trace_incident_number, frame, trace_phase_name(trace_consumer_phase));
    trace_write_reasons(f, frame, reasons);
    fprintf(f, "Context: last 120 delivered frames (and task events), oldest first.\n");

    count = trace_history_count;
    start = (trace_history_next - count) & PC_TRACE_HISTORY_MASK;

    for (i = 0; i < count; i++)
    {
        const PcTraceRecord* record = &trace_history[(start + i) & PC_TRACE_HISTORY_MASK];
        if ((frame - record->event.frame) <= 120u)
            trace_write_event(f, record);
    }

    dropped = SDL_GetAtomicInt(&trace_dropped);
    fprintf(f, "Producer queue overflow drops so far: %d\n", dropped);
    fprintf(f, "=== END ANOMALY %u ===\n", trace_incident_number);
    fflush(f);
}

static void trace_write_current_frame(unsigned int frame, int reasons)
{
    FILE* f = trace_open_output();
    unsigned int count, start, i;

    if (f == NULL)
        return;

    fprintf(f, "\n--- continuing anomaly: frame %u | phase %s ---\n",
            frame, trace_phase_name(trace_consumer_phase));
    trace_write_reasons(f, frame, reasons);

    count = trace_history_count;
    start = (trace_history_next - count) & PC_TRACE_HISTORY_MASK;
    for (i = 0; i < count; i++)
    {
        const PcTraceRecord* record = &trace_history[(start + i) & PC_TRACE_HISTORY_MASK];
        if (record->event.frame == frame)
            trace_write_event(f, record);
    }
    fflush(f);
}

static void trace_process_event(PcTraceEvent* event)
{
    switch (event->type)
    {
    case PC_TRACE_DOOR_BEGIN:
    case PC_TRACE_TRANSITION_BEGIN:
        trace_consumer_phase = PC_TRACE_PHASE_TRANSITION;
        break;
    case PC_TRACE_ROOM_READ_BEGIN:
        if (trace_consumer_phase != PC_TRACE_PHASE_TRANSITION)
            trace_consumer_phase = PC_TRACE_PHASE_TRANSITION;
        break;
    case PC_TRACE_ROOM_READY:
        trace_consumer_phase = PC_TRACE_PHASE_ROOM_READY;
        break;
    case PC_TRACE_GAMEPLAY_RESUMED:
        trace_consumer_phase = PC_TRACE_PHASE_GAMEPLAY;
        break;
    case PC_TRACE_TEXTURE_CREATED:
        if (trace_consumer_phase == PC_TRACE_PHASE_GAMEPLAY)
            trace_pending_reasons |= PC_TRACE_LATE_TEXTURE;
        break;
    case PC_TRACE_FOCUS_PAUSE_END:
        /* The next delivered frame spans the period during which the game was intentionally paused. */
        trace_ignore_next_frame = 1;
        break;
    case PC_TRACE_FRAME_DELIVERED:
    {
        unsigned int vblank = (unsigned int)event->a;
        unsigned int delta = 0;

        if (trace_ignore_next_frame)
        {
            event->c |= PC_TRACE_FRAME_FOCUS_GAP;
            trace_ignore_next_frame = 0;
        }

        if (trace_consumer_have_vblank)
        {
            delta = vblank - trace_last_vblank;
            if (!(event->c & (PC_TRACE_FRAME_FAST_FORWARD | PC_TRACE_FRAME_FOCUS_GAP)) && delta > 2u)
                trace_pending_reasons |= PC_TRACE_SLOW_FRAME;
        }
        trace_last_vblank = vblank;
        trace_consumer_have_vblank = 1;
        event->b = (int)delta;
        break;
    }
    default:
        break;
    }

    trace_remember(event, trace_consumer_phase);

    if (event->type == PC_TRACE_FRAME_DELIVERED)
    {
        if (trace_pending_reasons != 0)
        {
            if (!trace_incident_active)
                trace_dump_history(event->frame, trace_pending_reasons);
            else
                trace_write_current_frame(event->frame, trace_pending_reasons);

            trace_incident_active = 1;
            trace_stable_frames = 0;
            trace_pending_reasons = 0;
        }
        else if (trace_incident_active)
        {
            if (++trace_stable_frames >= 30u)
            {
                trace_incident_active = 0;
                trace_stable_frames = 0;
            }
        }
    }
}

static int SDLCALL trace_thread_main(void* unused)
{
    (void)unused;

    for (;;)
    {
        int tail = SDL_GetAtomicInt(&trace_tail);
        int head = SDL_GetAtomicInt(&trace_head);

        if (tail != head)
        {
            PcTraceEvent event = trace_queue[tail];
            SDL_SetAtomicInt(&trace_tail, (tail + 1) & PC_TRACE_QUEUE_MASK);
            trace_process_event(&event);
            continue;
        }

        if (SDL_GetAtomicInt(&trace_stop))
            break;

        SDL_Delay(5);
    }

    /* Preserve a final task event if shutdown happens before its frame marker. */
    if (trace_pending_reasons != 0)
        trace_dump_history(trace_frame, trace_pending_reasons);

    if (trace_output != NULL)
    {
        fflush(trace_output);
        fclose(trace_output);
        trace_output = NULL;
    }

    return 0;
}

static void trace_shutdown(void)
{
    if (trace_thread != NULL)
    {
        SDL_SetAtomicInt(&trace_stop, 1);
        SDL_WaitThread(trace_thread, NULL);
        trace_thread = NULL;
    }
}

static void trace_start(void)
{
    if (trace_started)
        return;

    pcPlatformExeDir(trace_path, (int)sizeof(trace_path) - 40);
    snprintf(trace_path + strlen(trace_path), sizeof(trace_path) - strlen(trace_path),
             "/recvx_perf_anomalies.log");

    trace_speed_override = getenv("RECVX_SPEED") != NULL;
    trace_thread = SDL_CreateThread(trace_thread_main, "recvx anomaly recorder", NULL);

    if (trace_thread != NULL)
    {
        trace_started = 1;
        atexit(trace_shutdown);
    }
}

void pcDebugTraceRoomTransitionBegin(int stage, int room, int rcase)
{
    if (trace_producer_phase != PC_TRACE_PHASE_TRANSITION)
    {
        trace_emit(PC_TRACE_DOOR_BEGIN, stage, room, rcase, 0);
        trace_producer_phase = PC_TRACE_PHASE_TRANSITION;
    }
}

void pcDebugTraceRoomReadBegin(int stage, int room, int rcase)
{
    /* Initial loads and non-door warps may enter the room loader without a door animation. */
    if (trace_producer_phase != PC_TRACE_PHASE_TRANSITION)
    {
        trace_emit(PC_TRACE_TRANSITION_BEGIN, stage, room, rcase, 0);
        trace_producer_phase = PC_TRACE_PHASE_TRANSITION;
    }

    trace_emit(PC_TRACE_ROOM_READ_BEGIN, stage, room, rcase, 0);
}

void pcDebugTraceRoomReady(int stage, int room, int rcase)
{
    trace_emit(PC_TRACE_ROOM_READY, stage, room, rcase, 0);
    trace_producer_phase = PC_TRACE_PHASE_ROOM_READY;
}

void pcDebugTraceGameplayResumed(int stage, int room, int rcase)
{
    if (trace_producer_phase != PC_TRACE_PHASE_GAMEPLAY)
    {
        trace_emit(PC_TRACE_GAMEPLAY_RESUMED, stage, room, rcase, 0);
        trace_producer_phase = PC_TRACE_PHASE_GAMEPLAY;
    }
}

void pcDebugTraceTextureCreated(unsigned int gindex, unsigned int bank,
                                unsigned int width, unsigned int height)
{
    trace_emit(PC_TRACE_TEXTURE_CREATED, (int)gindex, (int)bank, (int)width, (int)height);
}

void pcDebugTraceDiscRead(unsigned int lsn, unsigned int sectors)
{
    trace_emit(PC_TRACE_DISC_READ, (int)lsn, (int)sectors, 0, 0);
}

void pcDebugTraceFocusPause(int paused)
{
    trace_emit(paused ? PC_TRACE_FOCUS_PAUSE_BEGIN : PC_TRACE_FOCUS_PAUSE_END, 0, 0, 0, 0);
}

void pcDebugTraceFrameDelivered(unsigned int vblank_count, int timing_ignored)
{
    trace_emit(PC_TRACE_FRAME_DELIVERED, (int)vblank_count, 0,
               (timing_ignored || trace_speed_override) ? PC_TRACE_FRAME_FAST_FORWARD : 0, 0);
    trace_frame++;
}

/* ------------------------------------------------------------------------------------------- */
/* logging */

/* INI log=1: escribe recvx.log. Sin esa linea solo se escriben errores FATAL. */
int pcLogOn(void)
{
    static int v = -1;
    if (v < 0) v = pcIniGetInt("log", 0) != 0;
    return v;
}

int pcLogDebug(void)
{
    static int v = -1;
    if (v < 0) v = pcLogOn() && pcIniGetInt("log_debug", 0) != 0;
    return v;
}

void pcLog(const char* fmt, ...)
{
    va_list ap;

    if (!pcLogOn() && strncmp(fmt, "FATAL", 5) != 0)
    {
        return;
    }

    if (log_file == NULL)
    {
        char path[1024];

        if (getenv("RECVX_CONSOLE") != NULL)
        {
            pcOsOpenConsole();
        }

        pcPlatformExeDir(path, sizeof(path) - 16);
        strcat(path, "/recvx.log");
        log_file = fopen(path, "w");
    }

    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");

    if (log_file != NULL)
    {
        char line[4096];
        int n;

        va_start(ap, fmt);
        n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
        va_end(ap);

        if ((n < 0) || (n > (int)sizeof(line) - 2))
        {
            n = (int)strlen(line);
        }

        line[n++] = '\n';
        out_write(0, log_file, line, (size_t)n);
    }
}

void pcPlatformFatal(const char* fmt, ...)
{
    char msg[2048];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    pcLog("FATAL: %s", msg);
    pcLogFlush();
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Resident Evil Code: Veronica X", msg, window);
    exit(1);
}

void pcPlatformNotSetUp(void)
{
    static const SDL_MessageBoxButtonData buttons[] = {
        { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Open settings" },
        { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit" },
    };
    SDL_MessageBoxData box;
    char dir[1024], exe[1100];
    int choice = 0;

    pcLog("FATAL: the game is not set up (no data folder or disc image)");

    if (window != NULL)
    {
        SDL_HideWindow(window);   /* not an empty black game window behind the question */
    }

    memset(&box, 0, sizeof(box));
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.title = "Resident Evil Code: Veronica X";
    box.message = "The game is not set up yet.\n\n"
                  "It needs the files from your own copy of the game: a disc image (.iso) of Resident Evil "
                  "Code: Veronica X for the US PlayStation 2 (SLUS-20184).\n\n"
                  "Open the settings app to set it up?";
    box.numbuttons = 2;
    box.buttons = buttons;

    pcPlatformExeDir(dir, sizeof(dir));
    snprintf(exe, sizeof(exe), "%s\\recvx-config.exe", dir);

    if ((SDL_ShowMessageBox(&box, &choice)) && (choice == 1) && !pcOsLaunch(exe))
    {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Resident Evil Code: Veronica X",
                                 "Could not start recvx-config.exe. It should be in the same folder as recvx.exe.", NULL);
    }

    exit(1);
}

void pcPlatformExeDir(char* out, int size)
{
    const char* base = SDL_GetBasePath();
    size_t n;

    if (base == NULL)
    {
        strncpy(out, ".", size);
        return;
    }

    strncpy(out, base, size - 1);
    out[size - 1] = '\0';
    /* SDL3 owns and caches this pointer; unlike SDL2, callers must not free it. */

    n = strlen(out);

    if ((n > 0) && ((out[n - 1] == '\\') || (out[n - 1] == '/')))
    {
        out[n - 1] = '\0';
    }
}

int pcIniGet(const char* key, char* out, int size)
{
    char dir[1024], ini[1100];

    pcPlatformExeDir(dir, sizeof(dir));
    snprintf(ini, sizeof(ini), "%s/recvx.ini", dir);

    return pcIniFileGet(ini, key, out, size);
}

int pcIniFileGet(const char* ini, const char* key, char* out, int size)
{
    char line[4200];
    size_t klen = strlen(key);
    int found = 0;
    FILE* f;

    if ((f = fopen(ini, "r")) == NULL)
    {
        return 0;
    }

    while (fgets(line, sizeof(line), f) != NULL)
    {
        if ((_strnicmp(line, key, klen) == 0) && (line[klen] == '='))
        {
            size_t n;

            snprintf(out, size, "%s", line + klen + 1);
            n = strlen(out);

            while ((n > 0) && ((out[n - 1] == '\n') || (out[n - 1] == '\r') || (out[n - 1] == ' ') ||
                               (out[n - 1] == '\t')))
            {
                out[--n] = 0;
            }

            found = 1;
        }
    }

    fclose(f);
    return found;
}

void pcIniSet(const char* key, const char* value)
{
    char dir[1024], ini[1100], line[1300];
    char* out = NULL;
    size_t len = 0, cap = 0, klen = strlen(key);
    int written = 0;
    FILE* f;

    pcPlatformExeDir(dir, sizeof(dir));
    snprintf(ini, sizeof(ini), "%s/recvx.ini", dir);

    if ((f = fopen(ini, "r")) != NULL)
    {
        while (fgets(line, sizeof(line), f) != NULL)
        {
            size_t n;

            if ((_strnicmp(line, key, klen) == 0) && (line[klen] == '='))
            {
                if (written || (value == NULL))
                {
                    continue;   /* drop it (and any duplicates) */
                }

                snprintf(line, sizeof(line), "%s=%s\n", key, value);
                written = 1;
            }

            n = strlen(line);

            if (len + n + 2 > cap)
            {
                cap = (cap + n + 2) * 2;
                out = (char*)realloc(out, cap);
            }

            memcpy(out + len, line, n);
            len += n;

            if (out[len - 1] != '\n')
            {
                out[len++] = '\n';
            }
        }

        fclose(f);
    }

    if ((f = fopen(ini, "w")) == NULL)
    {
        free(out);
        return;
    }

    if (len > 0)
    {
        fwrite(out, 1, len, f);
    }

    if (!written && (value != NULL))
    {
        fprintf(f, "%s=%s\n", key, value);
    }

    fclose(f);
    free(out);
}

/* game_debug_prints=1 turns on the debug printf lines of the original game code (see PC_DEBUG_PRINTF). */
int pcGameDebugPrints(void)
{
    static int on = -1;

    if (on < 0)
    {
        on = (pcIniGetInt("game_debug_prints", 0) != 0);
    }

    return on;
}

int pcIniGetInt(const char* key, int def)
{
    char v[64];

    return pcIniGet(key, v, sizeof(v)) ? atoi(v) : def;
}

int pcIniFileGetInt(const char* ini, const char* key, int def)
{
    char v[64];

    return pcIniFileGet(ini, key, v, sizeof(v)) ? atoi(v) : def;
}

int pcPlatformFindFile(const char* dir, const char* ext, char* out, int size)
{
    /* SDL2 has no directory listing; use the CRT one */
    char pattern[1100];
    struct _finddata_t fd;
    intptr_t h;

    snprintf(pattern, sizeof(pattern), "%s/*%s", dir, ext);
    h = _findfirst(pattern, &fd);

    if (h == -1)
    {
        return 0;
    }

    snprintf(out, size, "%s/%s", dir, fd.name);
    _findclose(h);

    return 1;
}

/* ------------------------------------------------------------------------------------------- */
/* video */

/* recvx.ini video settings: render=WxH, scale=N, window=WxH, fullscreen=0|1|desktop, aspect=W:H, vsync=0|1 */
static struct {
    int loaded;
    int win_w, win_h;
    int win_x, win_y, has_pos;   /* window_pos= (remembered from the last run) */
    int maximized;               /* window_max= */
    int fullscreen;          /* 0 window, 1 exclusive, 2 desktop */
    int vsync;               /* vsync= (default 1) */
    int pause_unfocused;     /* pause_unfocused= (default 1) */
    float aspect;            /* display aspect, 4:3 = 1.333 */
    int render_w, render_h;   /* internal render size at scale=1; game coordinates remain 640x480 */
} video_cfg;

/* the window as it was last seen windowed: saved to recvx.ini when the game closes */
static struct {
    int x, y, w, h, maximized;
} win_state;

static void video_settings(void)
{
    char v[64];
    int w, h;

    if (video_cfg.loaded)
    {
        return;
    }

    video_cfg.loaded = 1;
    video_cfg.win_w = PS2_WIDTH * 2;
    video_cfg.win_h = PS2_HEIGHT * 2;
    video_cfg.aspect = 4.0f / 3.0f;
    video_cfg.render_w = PS2_WIDTH;
    video_cfg.render_h = PS2_HEIGHT;

    pcRenderScale = pcIniGetInt("scale", pcRenderScale);

    if (pcRenderScale < 1) pcRenderScale = 1;
    if (pcRenderScale > 8) pcRenderScale = 8;

    /* Experimental lower internal render resolution; keep the game's logical 640x480 coordinates. */
    if (pcIniGet("render", v, sizeof(v)) &&
        (sscanf(v, "%dx%d", &w, &h) == 2) &&
        (w >= 320) && (w <= PS2_WIDTH) && (h >= 240) && (h <= PS2_HEIGHT))
    {
        video_cfg.render_w = w;
        video_cfg.render_h = h;
    }

    if (pcIniGet("fullscreen", v, sizeof(v)))
    {
        video_cfg.fullscreen = (_stricmp(v, "desktop") == 0) ? 2 : (atoi(v) != 0);
    }

    if (pcIniGet("aspect", v, sizeof(v)) && (sscanf(v, "%d:%d", &w, &h) == 2) && (w > 0) && (h > 0))
    {
        float a = (float)w / (float)h;

        /* narrower than 4:3 is not supported (the 2D layout is 4:3); cap at 32:9 */
        if (a < 4.0f / 3.0f) a = 4.0f / 3.0f;
        if (a > 32.0f / 9.0f) a = 32.0f / 9.0f;

        video_cfg.aspect = a;
        video_cfg.win_w = (int)(video_cfg.win_h * a + 0.5f);
    }

    if (pcIniGet("window", v, sizeof(v)) && (sscanf(v, "%dx%d", &w, &h) == 2) && (w >= 320) && (h >= 240))
    {
        video_cfg.win_w = w;
        video_cfg.win_h = h;
    }

    if (pcIniGet("window_pos", v, sizeof(v)) && (sscanf(v, "%d,%d", &w, &h) == 2))
    {
        video_cfg.win_x = w;
        video_cfg.win_y = h;
        video_cfg.has_pos = 1;
    }

    video_cfg.maximized = pcIniGetInt("window_max", 0) != 0;
    video_cfg.vsync = pcIniGetInt("vsync", 1) != 0;
    perf.on = pcIniGetInt("perf_log", 0) != 0;
    if (perf.on)
    {
        char path[1100];

        pcLog("perf_log=1: perf_frames.csv (una fila por frame), perf_events.txt (eventos y pilas de congelamientos), perf_env.txt");
        perf.init_t = pcOsTime();
        perf.ev_lock = SDL_CreateMutex();
        pcPlatformExeDir(path, (int)sizeof(path) - 32);
        strcat(path, "/perf_events.txt");
        perf.ev = fopen(path, "w");
        pcOsPerfWatch();
    }
    video_cfg.pause_unfocused = pcIniGetInt("pause_unfocused", 1) != 0;

    /* Keep the existing aspect-derived horizontal multiplier, then scale the backing buffer
     * to the requested internal render dimensions. The default 640x480 remains unchanged. */
    pcRenderScaleX = (float)((int)(pcRenderScale * video_cfg.aspect / (4.0f / 3.0f) + 0.5f)) *
                 ((float)video_cfg.render_w / PS2_WIDTH);
    pcRenderScaleY = (float)pcRenderScale * ((float)video_cfg.render_h / PS2_HEIGHT);
}

float pcVideoAspect(void)
{
    video_settings();
    return video_cfg.aspect;
}

/* horizontal factor that maps the widened 3D view (and the 4:3 2D layout) into the 640 wide
 * frame buffer: 1.0 at 4:3, 0.75 at 16:9 */
float pcVideoWideScale(void)
{
    video_settings();
    return (4.0f / 3.0f) / video_cfg.aspect;
}

/* INI fullscreen_hz=59.94 (solo con fullscreen=1, pantalla completa exclusiva): elige el modo de la pantalla mas cercano a esa frecuencia, con la
 * resolucion del modo actual. Si la pantalla no ofrece un modo a menos de 0.05 Hz, se queda con el actual. Siempre escribe en el log los modos
 * disponibles a esa resolucion. fs_forced_hz > 0 cuando se logro. */
static double fs_forced_hz;

static void log_fullscreen_modes(SDL_DisplayID display, const SDL_DisplayMode* cur)
{
    int n = 0, i;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &n);
    char buf[512];
    size_t len = 0;

    buf[0] = 0;
    for (i = 0; modes != NULL && i < n && len + 24 < sizeof(buf); i++)
    {
        if (modes[i]->w == cur->w && modes[i]->h == cur->h)
        {
            len += (size_t)snprintf(buf + len, sizeof(buf) - len, " %.3f", (double)modes[i]->refresh_rate);
        }
    }
    pcLog("video: pantalla %u, modo actual %dx%d a %.4f Hz; frecuencias disponibles a esa resolucion:%s", (unsigned)display, cur->w, cur->h,
          (double)cur->refresh_rate, buf[0] ? buf : " (ninguna)");
    SDL_free(modes);
}

static void set_fullscreen(int enable)
{
    if (enable)
    {
        if (video_cfg.fullscreen == 1)
        {
            SDL_DisplayID display = SDL_GetDisplayForWindow(window);
            const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(display);
            SDL_DisplayMode best;
            char hv[32];

            fs_forced_hz = 0.0;
            if (mode != NULL)
            {
                log_fullscreen_modes(display, mode);
                if (pcIniGet("fullscreen_hz", hv, sizeof(hv)) && atof(hv) > 1.0)
                {
                    double want = atof(hv);

                    if (SDL_GetClosestFullscreenDisplayMode(display, mode->w, mode->h, (float)want, false, &best) &&
                        fabs((double)best.refresh_rate - want) < 0.05)
                    {
                        mode = &best;
                        fs_forced_hz = want;
                        pcLog("video: fullscreen_hz=%.3f: modo exclusivo %dx%d a %.4f Hz", want, best.w, best.h, (double)best.refresh_rate);
                    }
                    else
                    {
                        pcLog("video: fullscreen_hz=%.3f: la pantalla no ofrece ese modo, se queda con el actual", want);
                    }
                }
            }
            if ((mode != NULL) && !SDL_SetWindowFullscreenMode(window, mode))
                pcLog("video: could not select exclusive fullscreen mode: %s", SDL_GetError());
        }
        else
        {
            SDL_SetWindowFullscreenMode(window, NULL);
        }
    }

    if (!SDL_SetWindowFullscreen(window, enable != 0))
        pcLog("video: fullscreen change failed: %s", SDL_GetError());
}

static void toggle_fullscreen(void)
{
    SDL_WindowFlags flags = SDL_GetWindowFlags(window);
    set_fullscreen((flags & SDL_WINDOW_FULLSCREEN) == 0);
}

/* the remembered spot is used only while it is still on a connected monitor */
static int position_visible(int x, int y, int w, int h)
{
    SDL_DisplayID* displays;
    int count = 0, i, visible = 0;

    displays = SDL_GetDisplays(&count);
    if (displays == NULL) return 0;

    for (i = 0; i < count; i++)
    {
        SDL_Rect r;
        if (SDL_GetDisplayUsableBounds(displays[i], &r) &&
            (x + w / 2 >= r.x) && (x + w / 2 < r.x + r.w) &&
            (y >= r.y - 8) && (y + 32 < r.y + r.h))
        {
            visible = 1;
            break;
        }
    }

    SDL_free(displays);
    return visible;
}

static void track_window(void)
{
    SDL_WindowFlags flags = SDL_GetWindowFlags(window);

    if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED))
    {
        return;
    }

    win_state.maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;

    if (!win_state.maximized)
    {
        SDL_GetWindowPosition(window, &win_state.x, &win_state.y);
        SDL_GetWindowSize(window, &win_state.w, &win_state.h);
    }
}

/* the next run opens the window where this one was left */
static void save_window(void)
{
    char v[64];

    if ((window == NULL) || (win_state.w == 0) || (getenv("RECVX_INPUT") != NULL) || (getenv("RECVX_REPLAY") != NULL))
    {
        return;   /* scripted test runs leave the settings alone */
    }

    if ((win_state.w != video_cfg.win_w) || (win_state.h != video_cfg.win_h))
    {
        snprintf(v, sizeof(v), "%dx%d", win_state.w, win_state.h);
        pcIniSet("window", v);
    }

    if (!video_cfg.has_pos || (win_state.x != video_cfg.win_x) || (win_state.y != video_cfg.win_y))
    {
        snprintf(v, sizeof(v), "%d,%d", win_state.x, win_state.y);
        pcIniSet("window_pos", v);
    }

    if (win_state.maximized != video_cfg.maximized)
    {
        pcIniSet("window_max", win_state.maximized ? "1" : NULL);
    }
}

void pcVideoInit(void)
{
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | (SDL_WindowFlags)gfxWindowFlags();
    int x = SDL_WINDOWPOS_CENTERED, y = SDL_WINDOWPOS_CENTERED;

    if (window != NULL)
    {
        return;
    }

    pcOsInstallDiagnostics();
    SDL_SetMainReady();

    /* Built with HIDAPI/libusb support: explicitly enable the Nintendo Wii U GameCube adapter. */
    /* first line of recvx.log: which build and compiler produced it (a log alone could not tell builds apart) */
#if defined(__GNUC__) && !defined(__clang__)
    pcLog("recvx %s, %s, compiled with gcc %s", RECVX_VERSION_STR, gfxApiName(), __VERSION__);
#elif defined(__clang__)
    pcLog("recvx %s, %s, compiled with clang %s", RECVX_VERSION_STR, gfxApiName(), __clang_version__);
#elif defined(_MSC_VER)
    pcLog("recvx %s, %s, compiled with MSVC %d", RECVX_VERSION_STR, gfxApiName(), (int)_MSC_VER);
#else
    pcLog("recvx %s, %s", RECVX_VERSION_STR, gfxApiName());
#endif
    pcLog("controller: enabling HIDAPI/libusb GameCube adapter support");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_GAMECUBE, "1");
    SDL_SetHint(SDL_HINT_HIDAPI_LIBUSB, "1");
    SDL_SetHint(SDL_HINT_HIDAPI_LIBUSB_GAMECUBE, "1");

    gfxPlatformHints();

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
    {
        pcPlatformFatal("SDL_Init failed: %s", SDL_GetError());
    }

    trace_start();

    pcLog("video: SDL video driver '%s'", SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?");

    gfxWindowPrepare();

    video_settings();

    if (video_cfg.has_pos && position_visible(video_cfg.win_x, video_cfg.win_y, video_cfg.win_w, video_cfg.win_h))
    {
        x = video_cfg.win_x;
        y = video_cfg.win_y;
    }

    if (video_cfg.maximized && !video_cfg.fullscreen)
    {
        flags |= SDL_WINDOW_MAXIMIZED;
    }

    window = SDL_CreateWindow("Resident Evil Code: Veronica X", video_cfg.win_w, video_cfg.win_h, flags);

    if (window == NULL)
    {
        pcPlatformFatal("Could not create the window: %s", SDL_GetError());
    }
    SDL_SetWindowPosition(window, x, y);

    {
        void* hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                            SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
        if (hwnd != NULL) pcOsSetWindowIcon(hwnd);
    }

    /* the windowed size and spot, also when starting fullscreen or maximized */
    win_state.x = (x == SDL_WINDOWPOS_CENTERED) ? 0 : x;
    win_state.y = (y == SDL_WINDOWPOS_CENTERED) ? 0 : y;
    win_state.w = video_cfg.win_w;
    win_state.h = video_cfg.win_h;
    win_state.maximized = video_cfg.maximized;
    track_window();
    atexit(save_window);
    if (video_cfg.fullscreen) set_fullscreen(1);

    if (!gfxContextCreate(window, video_cfg.vsync))
    {
        pcPlatformFatal("Could not create the graphics context (%s): %s", gfxApiName(), SDL_GetError());
    }

    /* INI vsync_lock=1 (opt-in, needs vsync=1): the game's virtual VBLANK follows the monitor's real refresh instead of a free-running 59.94 Hz timer */
    perf.lock_k = 0;
    if (fs_forced_hz > 0.0 && pcIniGetInt("vsync_lock", 0) != 0)
    {
        /* DwmFlush sigue el reloj del escritorio, no el del modo exclusivo elegido: con fullscreen_hz el juego usa el reloj de software de
         * 59.94 Hz y es el intercambio con vsync el que lo acompasa con la pantalla. */
        pcLog("vsync_lock: desactivado porque fullscreen_hz=%.3f fija el modo exclusivo (reloj de software de 59.94 Hz)", fs_forced_hz);
    }
    else if (video_cfg.vsync && pcIniGetInt("vsync_lock", 0) != 0)
    {
        if (pcOsVblankInit())
        {
            perf.lock_k = pcKernelSetDisplayLock(pcOsVblankRefreshHz());
        }
        else
        {
            pcLog("vsync_lock: dwmapi.dll not available");
        }
    }

    if (!pcRendererInit(PS2_WIDTH, PS2_HEIGHT))
    {
        pcPlatformFatal("Could not initialize the native OpenGL renderer.");
    }
    pcRendererSetRenderScale(pcRenderScaleX, pcRenderScaleY);
    pcRendererSetClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    pcRendererBeginFrame();

    pcPadInit();

    pcLog("video: SDL %d.%d.%d, window %dx%d%s, aspect %.3f", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION,
          video_cfg.win_w, video_cfg.win_h, video_cfg.fullscreen ? " (fullscreen)" : "", video_cfg.aspect);
}

/* testing aids drive the game without the window being active: never pause for them */
static int scripted_run(void)
{
    return (getenv("RECVX_INPUT") != NULL) || (getenv("RECVX_REPLAY") != NULL) ||
           (getenv("RECVX_AUTOPRESS") != NULL) || (getenv("RECVX_SHOTS") != NULL);
}

/* the window lost focus: hold the game (and its sound) until it is active again;
 * returns 0 when the window was closed meanwhile */
static int pause_until_active(void)
{
    SDL_Event ev;

    pcAudioPause(1);
    SDL_SetWindowTitle(window, "Resident Evil Code: Veronica X  [PAUSED]");
    SDL_ShowCursor(SDL_ENABLE);

    for (;;)
    {
        pcOsHeartbeat();   /* paused on purpose, not hung */

        if (!SDL_WaitEventTimeout(&ev, 500))
        {
            continue;
        }

        if (ev.type == SDL_EVENT_QUIT)
        {
            return 0;
        }

        if (pc_window_event(ev.type) != PC_WINDOW_EVENT_NONE)
        {
            if (pc_window_event(ev.type) == PC_WINDOW_EVENT_FOCUS_GAINED)
            {
                break;
            }

            if ((pc_window_event(ev.type) == PC_WINDOW_EVENT_MOVED) || (pc_window_event(ev.type) == PC_WINDOW_EVENT_SIZE_CHANGED))
            {
                track_window();
            }

            if ((pc_window_event(ev.type) == PC_WINDOW_EVENT_EXPOSED) || (pc_window_event(ev.type) == PC_WINDOW_EVENT_SIZE_CHANGED))
            {
                pcRendererFlushTransparent();
                pcRendererPresent();   /* redraw the frozen picture */
                gfxSwap();
            }
        }

        if ((ev.type == SDL_EVENT_GAMEPAD_ADDED) || (ev.type == SDL_EVENT_GAMEPAD_REMOVED))
        {
            pcPadInit();
        }
    }

    update_title(1);
    pcAudioPause(0);
    return 1;
}

static Uint64 last_mouse_move;

/* Prueba (rama RGB_Range): brillo, contraste y gamma de la imagen final con el teclado numerico, solo si image_adjustment_debug=1.
 * 2/3 brillo, 5/6 contraste, 8/9 gamma. Se guardan en recvx.ini. Devuelve 1 si consume el evento (no llega al juego). */
static int pc_image_adjustment_handle_event(const SDL_Event* ev)
{
    static int enabled = -1;
    int control = -1;
    float delta = 0.0f, bri, con, gam;
    char notice[160];

    if (enabled < 0) {
        enabled = pcIniGetInt("image_adjustment_debug", 0) != 0;
        pcLog("video: image adjustment hotkeys %s (image_adjustment_debug=%d; numpad 2/3 brightness, 5/6 contrast, 8/9 gamma)",
              enabled ? "enabled" : "disabled", enabled);
    }
    if (!enabled || (ev->type != SDL_EVENT_KEY_DOWN && ev->type != SDL_EVENT_KEY_UP)) return 0;
    switch (ev->key.scancode) {
    case SDL_SCANCODE_KP_2: control = 0; delta = -0.02f; break;
    case SDL_SCANCODE_KP_3: control = 0; delta =  0.02f; break;
    case SDL_SCANCODE_KP_5: control = 1; delta = -0.05f; break;
    case SDL_SCANCODE_KP_6: control = 1; delta =  0.05f; break;
    case SDL_SCANCODE_KP_8: control = 2; delta = -0.05f; break;
    case SDL_SCANCODE_KP_9: control = 2; delta =  0.05f; break;
    default: return 0;
    }
    if (ev->type == SDL_EVENT_KEY_UP || ev->key.repeat) return 1;
    pcRendererGetImageAdjustments(&bri, &con, &gam);
    if (control == 0) bri += delta; else if (control == 1) con += delta; else gam += delta;
    if (pcRendererSetImageAdjustments(bri, con, gam)) {
        pcRendererGetImageAdjustments(&bri, &con, &gam);
        snprintf(notice, sizeof notice, "IMAGE BRI %+.2f  CON %.2f  GAM %.2f", bri, con, gam);
        title_notice_show(notice);
    }
    return 1;
}

/* Prueba (rama RGB_Range): rango RGB de salida con las teclas 0/1/2 (fila superior y teclado numerico), solo si RGBRangedebug=1.
 * El cambio es temporal; el valor de arranque sale del INI RGBRange. */
static int pc_rgb_range_handle_event(const SDL_Event* ev)
{
    static int enabled = -1;
    int mode = -1;
    char notice[128];

    if (enabled < 0) {
        enabled = pcIniGetInt("RGBRangedebug", 0) != 0;
        pcLog("video: RGB range hotkeys %s (RGBRangedebug=%d; keys 0/1/2)", enabled ? "enabled" : "disabled", enabled);
    }
    if (!enabled || (ev->type != SDL_EVENT_KEY_DOWN && ev->type != SDL_EVENT_KEY_UP)) return 0;
    switch (ev->key.scancode) {
    case SDL_SCANCODE_0: case SDL_SCANCODE_KP_0: mode = 0; break;
    case SDL_SCANCODE_1: case SDL_SCANCODE_KP_1: mode = 1; break;
    case SDL_SCANCODE_2: case SDL_SCANCODE_KP_2: mode = 2; break;
    default: return 0;
    }
    if (ev->type == SDL_EVENT_KEY_UP || ev->key.repeat) return 1;
    if (pcRendererSetRgbRange(mode)) {
        snprintf(notice, sizeof notice, "RGB RANGE %d: %s", mode,
                 mode == 0 ? "UNCHANGED" : mode == 1 ? "EXPAND 16-235 TO 0-255" : "COMPRESS 0-255 TO 16-235");
        title_notice_show(notice);
    }
    return 1;
}

int pcVideoPumpEvents(void)
{
    SDL_Event ev;

    while (SDL_PollEvent(&ev))
    {
        if (ev.type == SDL_EVENT_QUIT)
        {
            return 0;
        }

        if (perf.on && (pc_window_event(ev.type) != PC_WINDOW_EVENT_NONE))
        {
            static const char* names[] = { "none", "moved", "size_changed", "maximized", "restored", "focus_gained", "focus_lost", "exposed" };

            pcPerfEvent("window", -1.0, names[pc_window_event(ev.type)]);
        }

        if (perf.on && ((ev.type == SDL_EVENT_GAMEPAD_ADDED) || (ev.type == SDL_EVENT_GAMEPAD_REMOVED)))
        {
            pcPerfEvent("gamepad", -1.0, ev.type == SDL_EVENT_GAMEPAD_ADDED ? "added" : "removed");
        }

        if (pc_window_event(ev.type) != PC_WINDOW_EVENT_NONE)
        {
            if ((pc_window_event(ev.type) == PC_WINDOW_EVENT_MOVED) || (pc_window_event(ev.type) == PC_WINDOW_EVENT_SIZE_CHANGED) ||
                (pc_window_event(ev.type) == PC_WINDOW_EVENT_MAXIMIZED) || (pc_window_event(ev.type) == PC_WINDOW_EVENT_RESTORED))
            {
                track_window();
            }

            if ((pc_window_event(ev.type) == PC_WINDOW_EVENT_FOCUS_LOST) && video_cfg.pause_unfocused && !scripted_run())
            {
                pcDebugTraceFocusPause(1);
                if (!pause_until_active())
                {
                    return 0;
                }
                pcDebugTraceFocusPause(0);
            }
        }

        /* El ajuste de imagen tiene la primera opcion: con ambos modos activos, el 2 del teclado numerico es brillo (el 2 de la fila superior sigue siendo rango RGB). */
        if (pc_image_adjustment_handle_event(&ev) || pc_rgb_range_handle_event(&ev))
        {
            continue;
        }

        /* the mouse is not used by the game: it hides after 2 seconds without moving */
        if (ev.type == SDL_EVENT_MOUSE_MOTION)
        {
            last_mouse_move = SDL_GetTicks();
            SDL_ShowCursor(SDL_ENABLE);
        }

        /* F8: save the next 8 rendered frames as recvx_burst_K.bmp (half size) to catch one-frame artifacts */
        /* F7 (solo con perf_log=1; F9 es "volver al titulo"): marca el frame actual en perf_frames.csv (columna mark) cuando notes un tiron */
        if (perf.on && (ev.type == SDL_EVENT_KEY_DOWN) && !ev.key.repeat && (ev.key.scancode == SDL_SCANCODE_F7))
        {
            perf.mark = 1;
            pcPerfEvent("MARK_F7", -1.0, "el usuario noto un tiron");
        }

        if ((ev.type == SDL_EVENT_KEY_DOWN) && !ev.key.repeat && (ev.key.scancode == SDL_SCANCODE_F8))
        {
            pcRendererCaptureBurst(8);
            title_notice_show("CAPTURING 8 FRAMES (recvx_burst_*.bmp)");
            continue;
        }

        /* F12: toggle a wireframe overlay on textured 2D primitives for graphics diagnosis.
         * F12 is not one of the default game bindings (F11 fullscreen, F9 title, F5 save). */
        if ((ev.type == SDL_EVENT_KEY_DOWN) && !ev.key.repeat && (ev.key.scancode == SDL_SCANCODE_F12))
        {
            title_notice_show("NATIVE OPENGL RENDERER");
            continue;
        }

        /* Alt+Enter: fullscreen on/off, like other Windows games */
        if ((ev.type == SDL_EVENT_KEY_DOWN) && !ev.key.repeat && (ev.key.scancode == SDL_SCANCODE_RETURN) &&
            (ev.key.mod & SDL_KMOD_ALT))
        {
            toggle_fullscreen();
            continue;
        }

        if ((ev.type == SDL_EVENT_GAMEPAD_ADDED) || (ev.type == SDL_EVENT_GAMEPAD_REMOVED))
        {
            pcPadInit();
        }

        if (((ev.type == SDL_EVENT_KEY_DOWN) && !ev.key.repeat && (ev.key.scancode != SDL_SCANCODE_UNKNOWN) &&
             (ev.key.scancode == pcPadFullscreenKey())) ||
            ((ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) && (ev.gbutton.button == pcPadFullscreenButton())))
        {
            toggle_fullscreen();
        }

        save_event(&ev);

        if (!title_event(&ev))
        {
            return 0;
        }
    }

    pcPadLedUpdate();
    return 1;
}

/* CLAUDE-NOTE[N1]: este es el origen de los "60 fps": el bucle presenta y hace BeginFrame (clear) cada frame aunque no se
 * haya dibujado nada. Un frame vacio es indistinguible de un frame con contenido; falta un contador de draws por frame y
 * un glReadPixels de comprobacion antes de pcRendererPresent(). */
int pcPerfOn(void)
{
    return perf.on;
}

/* perf_log: una linea de evento (hilo seguro). ms < 0 = evento instantaneo. */
void pcPerfEvent(const char* what, double ms, const char* detail)
{
    if (!perf.on || perf.ev == NULL)
    {
        return;
    }

    if (perf.ev_lock) SDL_LockMutex(perf.ev_lock);
    fprintf(perf.ev, "[%9.1f ms] frame %u  %-14s %8.2f ms  %s\n", (pcOsTime() - perf.init_t) * 1000.0, frames, what, ms < 0.0 ? 0.0 : ms,
            detail ? detail : "");
    if (perf.ev_lock) SDL_UnlockMutex(perf.ev_lock);
}

/* perf_env.txt: una vez, en el primer frame (ya hay contexto GL) */
static void perf_write_env(void)
{
    char path[1100];
    char info[1024];
    FILE* f;
    FILE* ini;

    perf.env_done = 1;
    pcPlatformExeDir(path, (int)sizeof(path) - 32);
    strcat(path, "/perf_env.txt");

    if ((f = fopen(path, "w")) == NULL)
    {
        return;
    }

    pcRendererPerfInfo(info, (int)sizeof(info));
    {
        const SDL_DisplayMode* dm = (window != NULL) ? SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window)) : NULL;
        fprintf(f, "display: DWM refresh %.4f Hz, SDL mode %.4f Hz, vsync=%d, vsync_lock active=%d (real vblanks per game vblank)\n", pcOsVblankInit() ? pcOsVblankRefreshHz() : 0.0,
                dm ? (double)dm->refresh_rate : 0.0, video_cfg.vsync, perf.lock_k);
    }
    fprintf(f, "version %s\nplatform %s  cpus %d  ram %d MB\n%s\n", RECVX_VERSION_STR, SDL_GetPlatform(), SDL_GetNumLogicalCPUCores(),
            SDL_GetSystemRAM(), info);

    pcPlatformExeDir(path, (int)sizeof(path) - 32);
    strcat(path, "/recvx.ini");

    if ((ini = fopen(path, "r")) != NULL)
    {
        char line[512];

        fprintf(f, "\n--- recvx.ini ---\n");
        while (fgets(line, sizeof(line), ini) != NULL)
        {
            fputs(line, f);
        }
        fclose(ini);
    }

    fclose(f);
}

void pcVideoPresent(void)
{
    static double last_report;
    double present_start = pcOsTime();
    double tp;

    if (!pcVideoPumpEvents())
    {
        pcLog("window closed");
        exit(0);
    }
    tp = pcOsTime();
    perf.pump_ms = (tp - present_start) * 1000.0;

    if ((SDL_GetTicks() - last_mouse_move > 2000) && (SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE))
    {
        SDL_ShowCursor(SDL_DISABLE);
    }

    pcPadUpdate();
    pcOsHeartbeat();
    fps_tick();
    perf.misc_ms = (pcOsTime() - tp) * 1000.0;

    tp = pcOsTime();
    pcRendererFlushTransparent();
    perf.flush_ms = (pcOsTime() - tp) * 1000.0;
    tp = pcOsTime();
        pcRendererPresent();
    perf.rpresent_ms = (pcOsTime() - tp) * 1000.0;

    frame_time.present += pcOsTime() - present_start;
    perf.present_ms = (pcOsTime() - present_start) * 1000.0;

    {
        double t0 = pcOsTime();

        gfxSwap();
        pcRendererBeginFrame();
        frame_time.swap += pcOsTime() - t0;
        perf.swap_ms = (pcOsTime() - t0) * 1000.0;
    }

    /* This marks completion only; it does not time any individual task. */
    {
        extern int pcFastForward;
        pcDebugTraceFrameDelivered(pcKernelVblankCount(), pcFastForward != 0);
    }

    /* frame times for the periodic log line */
    {
        double now = pcOsTime();

        if (frame_time.last > 0)
        {
            double d = now - frame_time.last;

            if (perf.on)
            {
                static int checked;
                unsigned up, kb; int rw, rh;
                double outside = d * 1000.0 - perf.present_ms - perf.swap_ms;

                if (!checked)
                {
                    char path[1024];
                    checked = 1;
                    pcPlatformExeDir(path, sizeof(path) - 32);
                    strcat(path, "/perf_frames.csv");
                    perf.f = fopen(path, "w");
                    if (perf.f) fprintf(perf.f, "frame,t_ms,interval_ms,outside_present_ms,present_ms,swap_ms,tex_uploads,tex_kb,render_w,render_h,vblanks,mark,pump_ms,misc_ms,flush_ms,rpresent_ms,cpu_mcyc,sleep_ms,sleep_over_ms,work_ms,faults,ws_mb,audio_dry,slow,vwaits,vwait_ms,vwait_max_ms,catchup_ticks,late_max_ms,tick_to_present_ms\n");
                    perf.t0 = perf.init_t;
                }
                unsigned vb = pcKernelVblankCount();
                double cyc_now = pcOsThreadMcycles(), cyc_delta;
                double slept, over;
                unsigned faults, ws_kb;
                long dry_now = 0;
                int vv;
                unsigned kw_n, kw_catch; double kw_ms, kw_max, kw_late, kw_tick, kw_since;
                extern long pcAudioStarved(int v);

                for (vv = 0; vv < 16; vv++) dry_now += pcAudioStarved(vv);
                cyc_delta = cyc_now - perf.cyc_last;
                perf.cyc_last = cyc_now;
                pcOsPerfSleepTake(&slept, &over);
                pcOsProcMem(&faults, &ws_kb);
                if (!perf.env_done) perf_write_env();
                pcRendererPerfTake(&up, &kb, &rw, &rh);
                pcKernelPerfTake(&kw_n, &kw_ms, &kw_max, &kw_catch, &kw_late, &kw_tick);
                kw_since = kw_tick > 0.0 ? (now - kw_tick) * 1000.0 : -1.0;
                if (perf.f)
                    fprintf(perf.f, "%u,%.2f,%.2f,%.2f,%.2f,%.2f,%u,%u,%d,%d,%u,%d,%.2f,%.2f,%.2f,%.2f,%.1f,%.2f,%.2f,%.2f,%u,%u,%ld,%d,%u,%.2f,%.2f,%u,%.2f,%.2f\n", frames, (now - perf.t0) * 1000.0, d * 1000.0,
                            outside < 0.0 ? 0.0 : outside, perf.present_ms, perf.swap_ms, up, kb, rw, rh, vb - perf.last_vblank, perf.mark, perf.pump_ms, perf.misc_ms, perf.flush_ms, perf.rpresent_ms,
                            cyc_delta, slept, over, (outside < 0.0 ? 0.0 : outside) - slept, faults, ws_kb / 1024u, dry_now - perf.dry_last,
                            d * 1000.0 > 45.0, kw_n, kw_ms, kw_max, kw_catch, kw_late, kw_since);
                perf.dry_last = dry_now;
                perf.last_vblank = vb;
                perf.mark = 0;
            }

            frame_time.sum += d;
            frame_time.n++;

            if (d > frame_time.worst)
            {
                frame_time.worst = d;
            }
        }

        frame_time.last = now;
    }

    frames++;
    save_tick();

    if (SDL_GetTicks() - last_report >= 5000)
    {
        {
            double avg_frame = frame_time.n ? frame_time.sum * 1000 / frame_time.n : 0.0;
            double avg_swap = frame_time.n ? frame_time.swap * 1000 / frame_time.n : 0.0;
            double avg_present = frame_time.n ? frame_time.present * 1000 / frame_time.n : 0.0;
            double outside_present = avg_frame - avg_swap - avg_present;

            if (outside_present < 0.0) outside_present = 0.0;

            pcLog("frame %u: %.1f ms per frame (worst %.1f ms), %.1f ms waiting for the GPU; pcVideoPresent %.1f ms, outside present %.1f ms",
                  frames, avg_frame, frame_time.worst * 1000, avg_swap, avg_present, outside_present);
        }
        if (perf.f) fflush(perf.f);
        frame_time.sum = frame_time.swap = frame_time.present = frame_time.worst = 0;
        frame_time.n = 0;
        {
            extern long pcAudioStarved(int v);
            static long starved_seen[16];
            int v;

            for (v = 0; v < 16; v++)
            {
                long now = pcAudioStarved(v);

                if (now != starved_seen[v])
                {
                    extern const char* pcAudioVoiceLabel(int v);
                    pcLog("audio: voice %d (%s) ran dry %ld time(s)", v, pcAudioVoiceLabel(v), now - starved_seen[v]);
                    starved_seen[v] = now;
                }
            }
        }
        {
            extern void pcGameStateLog(void);
            if (pcLogDebug()) pcGameStateLog();
            }
        last_report = SDL_GetTicks();
    }
}

/* ------------------------------------------------------------------------------------------- */
/* controller: SDL game controller or keyboard -> DualShock 2 report */

static SDL_Gamepad* controller;
static unsigned char pad_report[32];

typedef struct {
    int byte, bit, pressure;           /* report byte/bit (active low), pressure byte or -1 */
    SDL_Scancode key;
    SDL_GamepadButton button;
    SDL_GamepadAxis axis;       /* a trigger used as a button, or INVALID */
} PadMap;

/* report position of each DualShock 2 button, in pc_binding_defs order */
static const struct { int byte, bit, pressure; } pad_bits[PC_BINDING_PS2_BUTTONS] = {
    { 3, 6, 14 }, { 3, 7, 15 }, { 3, 5, 13 }, { 3, 4, 12 },    /* cross square circle triangle */
    { 3, 2, 16 }, { 3, 3, 17 }, { 3, 0, 18 }, { 3, 1, 19 },    /* l1 r1 l2 r2 */
    { 2, 1, -1 }, { 2, 2, -1 }, { 2, 3, -1 }, { 2, 0, -1 },    /* l3 r3 start select */
    { 2, 4, 10 }, { 2, 6, 11 }, { 2, 7,  9 }, { 2, 5,  8 },    /* up down left right */
};

/* keyboard and controller bindings: pc_binding_defs defaults, overridden by recvx.ini
 * key_<name>= / pad_<name>= lines (written by recvx-config.exe) */
static PadMap pad_map[PC_BINDING_COUNT];
#define PAD_FASTFORWARD PC_BINDING_PS2_BUTTONS
#define PAD_FULLSCREEN  (PC_BINDING_PS2_BUTTONS + 1)
#define PAD_TITLE       (PC_BINDING_PS2_BUTTONS + 2)
#define PAD_SAVE        (PC_BINDING_PS2_BUTTONS + 3)

static void load_bindings(void)
{
    static int loaded;
    int i;

    if (loaded)
    {
        return;
    }

    loaded = 1;

    for (i = 0; i < PC_BINDING_COUNT; i++)
    {
        const PcBindingDef* d = &pc_binding_defs[i];
        PadMap* m = &pad_map[i];
        char ini[64], key[64], pad[64];

        snprintf(key, sizeof(key), "%s", d->key);
        snprintf(pad, sizeof(pad), "%s", d->pad);
        snprintf(ini, sizeof(ini), "key_%s", d->name);
        pcIniGet(ini, key, sizeof(key));
        snprintf(ini, sizeof(ini), "pad_%s", d->name);
        pcIniGet(ini, pad, sizeof(pad));

        m->byte = (i < PC_BINDING_PS2_BUTTONS) ? pad_bits[i].byte : -1;
        m->bit = (i < PC_BINDING_PS2_BUTTONS) ? pad_bits[i].bit : 0;
        m->pressure = (i < PC_BINDING_PS2_BUTTONS) ? pad_bits[i].pressure : -1;
        m->key = SDL_SCANCODE_UNKNOWN;
        m->button = SDL_GAMEPAD_BUTTON_INVALID;
        m->axis = SDL_GAMEPAD_AXIS_INVALID;

        if ((key[0] != 0) && (_stricmp(key, "none") != 0))
        {
            m->key = SDL_GetScancodeFromName(key);

            if (m->key == SDL_SCANCODE_UNKNOWN)
            {
                pcLog("input: unknown key \"%s\" for %s", key, d->name);
            }
        }

        if ((pad[0] != 0) && (_stricmp(pad, "none") != 0))
        {
            m->button = SDL_GetGamepadButtonFromString(pad);

            if (m->button == SDL_GAMEPAD_BUTTON_INVALID)
            {
                m->axis = SDL_GetGamepadAxisFromString(pad);

                if ((m->axis != SDL_GAMEPAD_AXIS_LEFT_TRIGGER) && (m->axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
                {
                    m->axis = SDL_GAMEPAD_AXIS_INVALID;
                    pcLog("input: unknown controller button \"%s\" for %s", pad, d->name);
                }
            }
        }
    }
}

static int pcPadFullscreenKey(void)
{
    load_bindings();
    return pad_map[PAD_FULLSCREEN].key;
}

static int pcPadFullscreenButton(void)
{
    load_bindings();
    return pad_map[PAD_FULLSCREEN].button;
}

/* ------------------------------------------------------------------------------------------- */
/* back to the title screen: the "title" binding (F9), like the PC versions of the classic games.
 * The game pauses on a black screen asking to confirm; pressing it again confirms, any other key
 * or button goes back to the game. The game takes the request (pcTitleRequested, from
 * bhSysCallSndMonitor) and does its own soft reset. */

static unsigned int title_request;   /* SDL ticks of the confirming press, 0 = none */

static int is_title_key(const SDL_Event* ev)
{
    load_bindings();

    return ((ev->type == SDL_EVENT_KEY_DOWN) && !ev->key.repeat && (ev->key.scancode != SDL_SCANCODE_UNKNOWN) &&
            (ev->key.scancode == pad_map[PAD_TITLE].key)) ||
           ((ev->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) && (ev->gbutton.button == pad_map[PAD_TITLE].button));
}

/* the question on a black screen, the game and its sound held meanwhile; returns 0 when the
 * window was closed */
static int title_event(const SDL_Event* ev)
{
    extern void pcOverlayNotice(const char* text);
    extern int pcTitleAllowed(void);
    SDL_Event e;
    char text[200];
    int answer = -1, open = 1;

    if (!is_title_key(ev) || !pcTitleAllowed())
    {
        return 1;   /* also: not at the title screen and its menus, nor in a movie */
    }

    snprintf(text, sizeof(text), "Return to the title screen?\n%s: yes      any other key: no",
             (pad_map[PAD_TITLE].key != SDL_SCANCODE_UNKNOWN) ? SDL_GetScancodeName(pad_map[PAD_TITLE].key) : "Again");
    pcOverlayNotice(text);
    pcAudioPause(1);

    while (answer < 0)
    {
        pcOsHeartbeat();   /* paused on purpose, not hung */
        pcRendererPresent();
        gfxSwap();

        if (!SDL_WaitEventTimeout(&e, 100))
        {
            continue;
        }

        if (e.type == SDL_EVENT_QUIT)
        {
            open = 0;
            break;
        }

        if ((pc_window_event(e.type) != PC_WINDOW_EVENT_NONE) && ((pc_window_event(e.type) == PC_WINDOW_EVENT_MOVED) ||
                                            (pc_window_event(e.type) == PC_WINDOW_EVENT_SIZE_CHANGED)))
        {
            track_window();
        }

        if ((e.type == SDL_EVENT_GAMEPAD_ADDED) || (e.type == SDL_EVENT_GAMEPAD_REMOVED))
        {
            pcPadInit();
        }

        if (is_title_key(&e))
        {
            answer = 1;
        }
        else if (((e.type == SDL_EVENT_KEY_DOWN) && !e.key.repeat) || (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN))
        {
            answer = 0;
        }
    }

    pcOverlayNotice(NULL);
    pcAudioPause(0);

    if (answer == 1)
    {
        title_request = SDL_GetTicks() | 1;
        pcLog("back to the title screen requested");
    }

    return open;
}

/* ------------------------------------------------------------------------------------------- */
/* window title: the frame rate, and [FAST FORWARD] while that is held */

static int title_fps;

static const char* title_notice;     /* shown in the title bar for a few seconds */
static char title_notice_storage[160];
static unsigned int title_notice_until;

static void title_notice_show(const char* text)
{
    snprintf(title_notice_storage, sizeof(title_notice_storage), "%s", text ? text : "");
    title_notice = title_notice_storage;
    title_notice_until = SDL_GetTicks() + 4000;
    update_title(0);
}

static void update_title(int force)
{
    extern int pcFastForward;
    static char shown[192];
    char text[192];
    int notice = (title_notice != NULL) && ((int)(title_notice_until - SDL_GetTicks()) > 0);

    snprintf(text, sizeof(text), "Resident Evil Code: Veronica X  [%d FPS]%s%s%s%s", title_fps,
             pcFastForward ? "  [FAST FORWARD]" : "", notice ? "  [" : "", notice ? title_notice : "",
             notice ? "]" : "");

    if (force || (strcmp(text, shown) != 0))
    {
        SDL_SetWindowTitle(window, text);
        snprintf(shown, sizeof(shown), "%s", text);
    }
}

/* once per presented frame: frames per second over the last half second */
static void fps_tick(void)
{
    static unsigned int count, since;
    unsigned int now = SDL_GetTicks();

    count++;

    if (since == 0)
    {
        since = now;
    }

    if (now - since >= 500)
    {
        title_fps = (int)(count * 1000.0 / (now - since) + 0.5);
        count = 0;
        since = now;
        update_title(0);
    }
}

/* save anywhere (debug, debug_save=1 in recvx.ini): the "save" binding (F5) opens the
 * typewriter's save screen without a typewriter or an ink ribbon. The game takes the request
 * (pcSaveAnywhereRequested, from bhCheckSubTask) only while the player could open the status
 * screen; a request it could not take within a second is dropped. */

static unsigned int save_request;    /* SDL ticks of the press, 0 = none */

static void save_event(const SDL_Event* ev)
{
    static int enabled = -1;

    if (enabled < 0)
    {
        enabled = pcIniGetInt("debug_save", 0) != 0;
    }

    load_bindings();

    if (((ev->type == SDL_EVENT_KEY_DOWN) && !ev->key.repeat && (ev->key.scancode != SDL_SCANCODE_UNKNOWN) &&
         (ev->key.scancode == pad_map[PAD_SAVE].key)) ||
        ((ev->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) && (ev->gbutton.button == pad_map[PAD_SAVE].button)))
    {
        if (!enabled)
        {
            title_notice_show("Save anywhere is off: turn it on in recvx-config.exe");
            pcLog("save anywhere key pressed, but debug_save is off");
            return;
        }

        save_request = SDL_GetTicks() | 1;
        pcLog("save anywhere requested");
    }
}

/* once per frame: a request the game did not take within a second is dropped, and the player
 * is told (cutscenes, doors, menus and enemy grabs do not allow it) */
static void save_tick(void)
{
    if ((save_request != 0) && (SDL_GetTicks() - save_request > 1000))
    {
        save_request = 0;
        title_notice_show("Save anywhere: not possible right now");
        pcLog("save anywhere: not taken (not in normal play within a second)");
    }
}

/* 1 once after the press, if it was within the last second */
int pcSaveAnywhereRequested(void)
{
    if ((save_request == 0) || (SDL_GetTicks() - save_request > 1000))
    {
        return 0;
    }

    save_request = 0;
    return 1;
}

/* 1 once after the confirming press (the game asks only while a soft reset can be done; a
 * request it could not take within a second is dropped) */
int pcTitleRequested(void)
{
    if ((title_request == 0) || (SDL_GetTicks() - title_request > 1000))
    {
        title_request = 0;
        return 0;
    }

    title_request = 0;
    return 1;
}

/* Load optional custom mappings before SDL enumerates gamepads. SDL's built-in database
 * remains available when gamecontrollerdb.txt is not shipped beside the executable. */
static void load_gamepad_mapping_database(void)
{
    char dir[1024], path[1200];
    FILE* f;
    int added;

    pcPlatformExeDir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/gamecontrollerdb.txt", dir);

    f = fopen(path, "rb");
    if (f == NULL)
    {
        pcLog("controller: no custom mapping database found at %s; using SDL built-in mappings", path);
        return;
    }
    fclose(f);

    added = SDL_AddGamepadMappingsFromFile(path);
    if (added < 0)
    {
        pcLog("controller: could not load %s: %s", path, SDL_GetError());
        return;
    }

    pcLog("controller: accepted %d custom mapping(s) from %s", added, path);
}

/* gamepad_led=1 (apagado por defecto): la barra de luz del DualShock 4 / DualSense sigue el
 * estado de salud del personaje: verde Fine, amarillo y naranja Caution, rojo Danger y rosa
 * Poison. gamepad_led_brightness (0 a 100, 100 por defecto) escala esos cinco colores. Mientras
 * el juego no este en modo JUGANDO (titulo, menus, cargas) y al salir se pone
 * gamepad_led_restore=R,G,B, por defecto azul (el del jugador 1); no se escala. SDL no deja
 * leer el color que tenia el mando, por eso no se puede devolver el anterior. Si el proceso
 * muere de golpe la luz se queda en el ultimo color hasta que el mando se apague o se reconecte. */
static const Uint8 led_color[5][3] = { { 0, 255, 0 }, { 255, 255, 0 }, { 255, 64, 0 },
                                       { 255, 0, 0 }, { 189, 0, 140 } };
static int led_brightness = 100;
static Uint8 led_restore[3] = { 0, 0, 255 };
static int led_enabled = -1;
static int led_applied = -2;     /* ultimo estado enviado; -2 = nada todavia */
static int led_has_rgb;
static SDL_Gamepad* led_pad;

static void pad_led_send(SDL_Gamepad* pad, int state)
{
    const Uint8* c = ((state >= 0) && (state < 5)) ? led_color[state] : led_restore;
    int k = ((state >= 0) && (state < 5)) ? led_brightness : 100;

    if (!SDL_SetGamepadLED(pad, (Uint8)((c[0] * k + 50) / 100), (Uint8)((c[1] * k + 50) / 100),
                           (Uint8)((c[2] * k + 50) / 100)))
    {
        static int warned;

        if (!warned)
        {
            warned = 1;
            pcLog("gamepad_led: SDL_SetGamepadLED fallo: %s", SDL_GetError());
        }
    }
}

static void pad_led_at_exit(void)
{
    if ((controller != NULL) && led_has_rgb)
    {
        pad_led_send(controller, -1);
    }
}

/* Familia del mando del jugador 1 para los glifos de la interfaz (controller_glyphs): "ps3", "ps4", "ps5", "xbox360", "xboxone",
 * "switch", "gamecube", "steam" o NULL si no hay mando o SDL no lo reconoce (teclado, mandos genericos). */
const char* pcPadGlyphFamily(void)
{
    if (controller == NULL) return NULL;
    switch (SDL_GetGamepadType(controller)) {
    case SDL_GAMEPAD_TYPE_PS3: return "ps3";
    case SDL_GAMEPAD_TYPE_PS4: return "ps4";
    case SDL_GAMEPAD_TYPE_PS5: return "ps5";
    case SDL_GAMEPAD_TYPE_XBOX360: return "xbox360";
    case SDL_GAMEPAD_TYPE_XBOXONE: return "xboxone";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return "switch";
    case SDL_GAMEPAD_TYPE_GAMECUBE: return "gamecube";
    case SDL_GAMEPAD_TYPE_STEAM: return "steam";
    default: return NULL;
    }
}

void pcPadLedUpdate(void)
{
    extern int pcGamePlayerHudState(void);
    int st;

    if (led_enabled < 0)
    {
        char v[64];
        int r, g, b;

        led_enabled = pcIniGetInt("gamepad_led", 0) != 0;
        led_brightness = pcIniGetInt("gamepad_led_brightness", 100);
        led_brightness = (led_brightness < 0) ? 0 : (led_brightness > 100) ? 100 : led_brightness;
        if (pcIniGet("gamepad_led_restore", v, sizeof(v)) && (sscanf(v, "%d , %d , %d", &r, &g, &b) == 3))
        {
            led_restore[0] = (Uint8)(r < 0 ? 0 : r > 255 ? 255 : r);
            led_restore[1] = (Uint8)(g < 0 ? 0 : g > 255 ? 255 : g);
            led_restore[2] = (Uint8)(b < 0 ? 0 : b > 255 ? 255 : b);
        }
        if (led_enabled)
        {
            atexit(pad_led_at_exit);
        }
    }
    if (!led_enabled)
    {
        return;
    }
    if (controller != led_pad)
    {
        led_pad = controller;
        led_applied = -2;
        led_has_rgb = (controller != NULL) &&
                      SDL_GetBooleanProperty(SDL_GetGamepadProperties(controller),
                                             SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false);
        if (controller != NULL)
        {
            pcLog("gamepad_led: %s %s", SDL_GetGamepadName(controller),
                  led_has_rgb ? "tiene barra de luz RGB" : "no tiene barra de luz RGB, no se usa");
        }
    }
    if (!led_has_rgb)
    {
        return;
    }
    st = pcGamePlayerHudState();
    if (st != led_applied)
    {
        led_applied = st;
        pad_led_send(controller, st);
    }
}

void pcPadInit(void)
{
    SDL_JoystickID* joysticks;
    int joystick_count = 0, i;

    load_bindings();
    load_gamepad_mapping_database();

    if (controller != NULL)
    {
        SDL_CloseGamepad(controller);
        controller = NULL;
    }
    led_applied = -2;

    joysticks = SDL_GetJoysticks(&joystick_count);
    pcLog("controller: SDL enumerated %d joystick(s)", joystick_count);
    for (i = 0; (joysticks != NULL) && (i < joystick_count); i++)
    {
        const char* name = SDL_GetJoystickNameForID(joysticks[i]);
        Uint16 vendor = SDL_GetJoystickVendorForID(joysticks[i]);
        Uint16 product = SDL_GetJoystickProductForID(joysticks[i]);
        int is_gamepad = SDL_IsGamepad(joysticks[i]);

        pcLog("controller: joystick id=%u VID=%04X PID=%04X gamepad=%d name=%s",
              joysticks[i], vendor, product, is_gamepad, (name != NULL) ? name : "(unknown)");

        if (is_gamepad)
        {
            controller = SDL_OpenGamepad(joysticks[i]);
            if (controller != NULL)
            {
                pcLog("controller: opened gamepad: %s", SDL_GetGamepadName(controller));
                break;
            }
            pcLog("controller: SDL_OpenGamepad failed: %s", SDL_GetError());
        }
    }
    SDL_free(joysticks);

    if (controller == NULL)
    {
        pcLog("controller: no mapped SDL gamepad opened; check preceding VID/PID entries");
    }
}

/* a binding is held on the keyboard or the controller */
static int pad_down(const PadMap* m, const bool* keys)
{
    int down = (m->key != SDL_SCANCODE_UNKNOWN) && keys[m->key];

    if ((m->key == SDL_SCANCODE_RETURN) && (SDL_GetModState() & SDL_KMOD_ALT))
    {
        down = 0;   /* Alt+Enter is the fullscreen toggle */
    }

    if (controller != NULL)
    {
        if (m->button != SDL_GAMEPAD_BUTTON_INVALID)
        {
            down |= SDL_GetGamepadButton(controller, m->button);
        }

        if (m->axis != SDL_GAMEPAD_AXIS_INVALID)
        {
            down |= SDL_GetGamepadAxis(controller, m->axis) > 8000;
        }
    }

    return down;
}

static unsigned char axis_to_byte(Sint16 v)
{
    return (unsigned char)((v + 32768) >> 8);
}

/* Testing aid: RECVX_RECORD=<file> (default last_run_input.txt) writes the controller state of every frame where it changed
 * ("<frame> <buttons hex> <rx> <ry> <lx> <ly>"); RECVX_REPLAY=<file> plays such a file back
 * instead of the keyboard/controller. */
static void pcPadRecordReplay(unsigned char* r)
{
    static int mode = -1;
    static FILE* f;
    static unsigned int last_buttons = 0xFFFFFFFF, last_axes;
    static struct { unsigned int frame, buttons, axes; } next;
    static int have_next;
    static unsigned int cur_buttons = 0xFFFF, cur_axes = 0x80808080;
    size_t i;

    if (mode < 0)
    {
        const char* rec = SDL_getenv("RECVX_RECORD");
        const char* rep = SDL_getenv("RECVX_REPLAY");

        mode = 0;

        if ((rep != NULL) && ((f = fopen(rep, "r")) != NULL))
        {
            mode = 2;
            pcLog("input: replaying %s", rep);
        }
        else
        {
            /* every session is recorded (to last_run_input.txt by default) so a problem can be replayed */
            char path[1100], dir[1024];

            if (rec == NULL)
            {
                char prev[1100];

                /* scripted test runs are not worth recording */
                if ((SDL_getenv("RECVX_INPUT") != NULL) || (SDL_getenv("RECVX_AUTOPRESS") != NULL))
                {
                    return;
                }

                /* keep the previous session's recording one more run */
                pcPlatformExeDir(dir, sizeof(dir));
                snprintf(path, sizeof(path), "%s/last_run_input.txt", dir);
                snprintf(prev, sizeof(prev), "%s/last_run_input.prev.txt", dir);
                remove(prev);
                rename(path, prev);
                rec = path;
            }

            if ((f = fopen(rec, "w")) != NULL)
            {
                mode = 1;
                pcLog("input: recording to %s", rec);
            }
        }
    }

    if (mode == 1)
    {
        unsigned int buttons = r[2] | (r[3] << 8);
        unsigned int axes = r[4] | (r[5] << 8) | (r[6] << 16) | ((unsigned int)r[7] << 24);

        if ((buttons != last_buttons) || (axes != last_axes))
        {
            char line[64];
            int n = snprintf(line, sizeof(line), "%u %04x %u %u %u %u\n", frames, buttons, r[4], r[5], r[6], r[7]);

            out_write(1, f, line, (size_t)n);
            last_buttons = buttons;
            last_axes = axes;
        }
    }
    else if (mode == 2)
    {
        for (;;)
        {
            if (!have_next)
            {
                unsigned int a, b, c, d;

                if (fscanf(f, "%u %x %u %u %u %u", &next.frame, &next.buttons, &a, &b, &c, &d) != 6)
                {
                    break;
                }

                next.axes = a | (b << 8) | (c << 16) | (d << 24);
                have_next = 1;
            }

            if (next.frame > frames)
            {
                break;
            }

            cur_buttons = next.buttons;
            cur_axes = next.axes;
            have_next = 0;
        }

        r[2] = (unsigned char)cur_buttons;
        r[3] = (unsigned char)(cur_buttons >> 8);
        r[4] = (unsigned char)cur_axes;
        r[5] = (unsigned char)(cur_axes >> 8);
        r[6] = (unsigned char)(cur_axes >> 16);
        r[7] = (unsigned char)(cur_axes >> 24);

        for (i = 8; i < 20; i++)
        {
            r[i] = 0;
        }

        for (i = 0; i < PC_BINDING_PS2_BUTTONS; i++)
        {
            if ((pad_map[i].pressure >= 0) && !(r[pad_map[i].byte] & (1 << pad_map[i].bit)))
            {
                r[pad_map[i].pressure] = 0xFF;
            }
        }
    }
}

void pcPadUpdate(void)
{
    const bool* keys = SDL_GetKeyboardState(NULL);
    unsigned char* r = pad_report;
    size_t i;

    memset(r, 0, sizeof(pad_report));

    r[0] = 0;        /* success */
    r[1] = 0x79;     /* DualShock 2, pressure-sensitive mode, 9 halfwords follow */
    r[2] = 0xFF;
    r[3] = 0xFF;
    r[4] = r[5] = r[6] = r[7] = 0x80;

    /* hold the fast-forward binding (Numpad 0) to fast-forward */
    {
        extern int pcFastForward;
        static int shown;

        pcFastForward = pad_down(&pad_map[PAD_FASTFORWARD], keys);

        if (pcFastForward != shown)
        {
            shown = pcFastForward;
            update_title(0);
        }
    }

    for (i = 0; i < PC_BINDING_PS2_BUTTONS; i++)
    {
        const PadMap* m = &pad_map[i];

        if (pad_down(m, keys))
        {
            r[m->byte] &= ~(1 << m->bit);

            if (m->pressure >= 0)
            {
                r[m->pressure] = 0xFF;
            }
        }
    }

    /* testing aid: RECVX_INPUT=<file> replays button presses. Each line: "<frame> <button>[+<button>...] [hold]"
     * where <frame> is a frame number (only until the status screen first opens), "title+<n>"
     * (n frames after the title screen first starts, so load times don't shift it) or
     * "status+<n>" (n frames after the status screen opens, each time);
     * with buttons start select cross circle square triangle up down left right l1 r1 l2 r2;
     * the buttons are held for <hold> frames (default 4) from that frame on. */
    {
        static struct { unsigned int frame, hold; unsigned short mask; int rel; } script[512];
        static unsigned int status_frame = 0xFFFFFFFF;
        static unsigned int title_frame = 0xFFFFFFFF;
        static int in_status;
        static int nscript = -1;
        static const char* names[16] = { "select", "l3", "r3", "start", "up", "right", "down", "left",
                                         "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square" };
        int k;

        if (nscript < 0)
        {
            const char* e = SDL_getenv("RECVX_INPUT");
            FILE* f = (e != NULL) ? fopen(e, "r") : NULL;
            char line[256];

            nscript = 0;

            while ((f != NULL) && (nscript < 512) && fgets(line, sizeof(line), f))
            {
                char btn[200];
                unsigned int fr, hold = 4;
                char* tok;
                unsigned short mask = 0;

                int rel = 0;

                if (strncmp(line, "status+", 7) == 0)
                {
                    rel = 1;
                    memmove(line, line + 7, strlen(line + 7) + 1);
                }
                else if (strncmp(line, "title+", 6) == 0)
                {
                    rel = 2;
                    memmove(line, line + 6, strlen(line + 6) + 1);
                }

                if (sscanf(line, "%u %199s %u", &fr, btn, &hold) < 2)
                {
                    continue;
                }

                for (tok = strtok(btn, "+"); tok != NULL; tok = strtok(NULL, "+"))
                {
                    for (k = 0; k < 16; k++)
                    {
                        if (strcmp(tok, names[k]) == 0)
                        {
                            mask |= 1 << k;
                        }
                    }
                }

                script[nscript].frame = fr;
                script[nscript].hold = hold;
                script[nscript].mask = mask;
                script[nscript].rel = rel;
                nscript++;
            }

            if (f != NULL)
            {
                fclose(f);
                pcLog("input script: %d entries", nscript);
            }
        }

        {
            extern int pcGameInStatusScreen(void);
            int now = pcGameInStatusScreen();

            if (now && !in_status)
            {
                status_frame = frames;
            }

            in_status = now;
        }

        {
            extern int pcGameInTitle(void);

            if ((title_frame == 0xFFFFFFFF) && pcGameInTitle())
            {
                title_frame = frames;
            }
        }

        for (k = 0; k < nscript; k++)
        {
            unsigned int at = (script[k].rel == 1) ? status_frame + script[k].frame :
                              (script[k].rel == 2) ? title_frame + script[k].frame : script[k].frame;

            /* status entries wait for the status screen; the others stop once it has opened */
            if ((status_frame == 0xFFFFFFFF) == (script[k].rel == 1))
            {
                continue;
            }

            if ((script[k].rel == 2) && (title_frame == 0xFFFFFFFF))
            {
                continue;
            }

            if ((frames >= at) && (frames < at + script[k].hold))
            {
                int b;

                for (b = 0; b < 16; b++)
                {
                    if (script[k].mask & (1 << b))
                    {
                        r[2 + (b >> 3)] &= ~(1 << (b & 7));
                    }
                }

                if (script[k].mask & 0x4000)
                {
                    r[14] = 0xFF;
                }
            }
        }
    }

    /* testing aid: RECVX_AUTOPRESS=1 taps START and CROSS every two seconds;
     * RECVX_AUTOPRESS=2 stops pressing START after the title (stays out of the status screen) */
    {
        static int autopress = -1;
        static unsigned int count;

        if (autopress < 0)
        {
            const char* e = SDL_getenv("RECVX_AUTOPRESS");

            autopress = (e != NULL) ? atoi(e) : 0;
        }

        if (autopress && ((++count % 60) < 3))
        {
            if ((autopress != 2) || (count < 1200))
            {
                r[2] &= ~0x08;
            }

            r[3] &= ~0x40;
            r[14] = 0xFF;
        }
    }

    if (controller != NULL)
    {
        r[4] = axis_to_byte(SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_RIGHTX));
        r[5] = axis_to_byte(SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_RIGHTY));
        r[6] = axis_to_byte(SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_LEFTX));
        r[7] = axis_to_byte(SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_LEFTY));
    }

    pcPadRecordReplay(r);
}

/* an OK button (Cross or Square, both OK / Attack in the game) held this frame, from the keyboard,
 * controller, input script or replay: skipping doors */
int pcPadOkDown(void)
{
    return (pad_report[3] & ((1 << 6) | (1 << 7))) != ((1 << 6) | (1 << 7));
}

void pcPadGetState(int port, unsigned char* rdata)
{
    if (port == 0)
    {
        memcpy(rdata, pad_report, sizeof(pad_report));
    }
    else
    {
        memset(rdata, 0, 32);
        rdata[0] = 0xFF;   /* nothing connected */
    }
}

/* the controller has motors: the game then offers VIBRATION and starts them */
int pcPadHasRumble(void)
{
    return (controller != NULL) &&
           SDL_GetBooleanProperty(SDL_GetGamepadProperties(controller),
                                  SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
}

/* DualShock 2 motors, set every frame: small (on/off, the right motor) and large (0-255, the
 * left motor). Each call holds them for a short time, so they stop by themselves when the game
 * stops calling (paused, window closed). */
void pcPadRumble(int small, int large)
{
    static int last_small, last_large;

    if (controller == NULL)
    {
        return;
    }

    if ((small == 0) && (large == 0) && (last_small == 0) && (last_large == 0))
    {
        return;
    }

    SDL_RumbleGamepad(controller, (Uint16)(large * 257), small ? 0xFFFF : 0, 150);

    last_small = small;
    last_large = large;
}
