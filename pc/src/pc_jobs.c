/* Optional native background worker for PC-side jobs.
 * It is deliberately separate from the emulated PS2/EE fiber scheduler. */
#include <stdlib.h>

#include <SDL3/SDL.h>

#include "pc_jobs.h"

void pcLog(const char* fmt, ...);

#define PC_JOBS_MAX_OUTSTANDING 128u

typedef struct PcJobNode
{
    PcJobFunction function;
    void* userdata;
    struct PcJobNode* next;
} PcJobNode;

static SDL_Mutex* jobs_mutex;
static SDL_Condition* jobs_wake;
static SDL_Condition* jobs_idle;
static SDL_Thread* jobs_thread;
static PcJobNode* jobs_head;
static PcJobNode* jobs_tail;
static unsigned int jobs_outstanding;
static int jobs_initialized;
static int jobs_ready;
static int jobs_stopping;

static int pc_jobs_worker(void* userdata)
{
    (void)userdata;

    /* Background decoding should yield to the game and audio threads under load. */
    (void)SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);

    for (;;)
    {
        PcJobNode* node;

        SDL_LockMutex(jobs_mutex);

        while (jobs_head == NULL && !jobs_stopping)
        {
            SDL_WaitCondition(jobs_wake, jobs_mutex);
        }

        if (jobs_head == NULL && jobs_stopping)
        {
            SDL_UnlockMutex(jobs_mutex);
            return 0;
        }

        node = jobs_head;
        jobs_head = node->next;
        if (jobs_head == NULL)
        {
            jobs_tail = NULL;
        }

        SDL_UnlockMutex(jobs_mutex);

        node->function(node->userdata);
        free(node);

        SDL_LockMutex(jobs_mutex);
        if (jobs_outstanding != 0)
        {
            jobs_outstanding--;
        }
        if (jobs_outstanding == 0)
        {
            SDL_BroadcastCondition(jobs_idle);
        }
        SDL_UnlockMutex(jobs_mutex);
    }
}

void pcJobsInit(int enabled)
{
    if (jobs_initialized)
    {
        return;
    }

    jobs_initialized = 1;

    if (!enabled)
    {
        pcLog("multithread=0: background worker disabled");
        return;
    }

    jobs_mutex = SDL_CreateMutex();
    jobs_wake = SDL_CreateCondition();
    jobs_idle = SDL_CreateCondition();

    if (jobs_mutex == NULL || jobs_wake == NULL || jobs_idle == NULL)
    {
        pcLog("multithread: could not create worker synchronization objects (%s); using single-thread mode",
              SDL_GetError());
        if (jobs_idle != NULL) SDL_DestroyCondition(jobs_idle);
        if (jobs_wake != NULL) SDL_DestroyCondition(jobs_wake);
        if (jobs_mutex != NULL) SDL_DestroyMutex(jobs_mutex);
        jobs_idle = NULL;
        jobs_wake = NULL;
        jobs_mutex = NULL;
        return;
    }

    jobs_thread = SDL_CreateThread(pc_jobs_worker, "recvx background", NULL);
    if (jobs_thread == NULL)
    {
        pcLog("multithread: could not create worker thread (%s); using single-thread mode",
              SDL_GetError());
        SDL_DestroyCondition(jobs_idle);
        SDL_DestroyCondition(jobs_wake);
        SDL_DestroyMutex(jobs_mutex);
        jobs_idle = NULL;
        jobs_wake = NULL;
        jobs_mutex = NULL;
        return;
    }

    jobs_ready = 1;
    pcLog("multithread=1: one low-priority native background worker enabled");
}

int pcJobsEnabled(void)
{
    return jobs_ready;
}

int pcJobsSubmit(PcJobFunction function, void* userdata)
{
    PcJobNode* node;

    if (!jobs_ready || function == NULL)
    {
        return 0;
    }

    node = (PcJobNode*)malloc(sizeof(*node));
    if (node == NULL)
    {
        return 0;
    }

    node->function = function;
    node->userdata = userdata;
    node->next = NULL;

    SDL_LockMutex(jobs_mutex);

    if (jobs_stopping || jobs_outstanding >= PC_JOBS_MAX_OUTSTANDING)
    {
        SDL_UnlockMutex(jobs_mutex);
        free(node);
        return 0;
    }

    if (jobs_tail != NULL)
    {
        jobs_tail->next = node;
    }
    else
    {
        jobs_head = node;
    }
    jobs_tail = node;
    jobs_outstanding++;

    SDL_SignalCondition(jobs_wake);
    SDL_UnlockMutex(jobs_mutex);
    return 1;
}

void pcJobsWaitIdle(void)
{
    if (!jobs_ready)
    {
        return;
    }

    SDL_LockMutex(jobs_mutex);
    while (jobs_outstanding != 0)
    {
        SDL_WaitCondition(jobs_idle, jobs_mutex);
    }
    SDL_UnlockMutex(jobs_mutex);
}

void pcJobsShutdown(void)
{
    if (!jobs_ready)
    {
        return;
    }

    SDL_LockMutex(jobs_mutex);
    jobs_stopping = 1;
    SDL_BroadcastCondition(jobs_wake);
    SDL_UnlockMutex(jobs_mutex);

    /* The worker drains its queue before returning. */
    SDL_WaitThread(jobs_thread, NULL);
    jobs_thread = NULL;

    SDL_DestroyCondition(jobs_idle);
    SDL_DestroyCondition(jobs_wake);
    SDL_DestroyMutex(jobs_mutex);

    jobs_idle = NULL;
    jobs_wake = NULL;
    jobs_mutex = NULL;
    jobs_ready = 0;
    pcLog("multithread: background worker stopped");
}
