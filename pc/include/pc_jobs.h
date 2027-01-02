#ifndef PC_JOBS_H
#define PC_JOBS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*PcJobFunction)(void* userdata);

/* Starts one low-priority native worker when multithread=1.
 * Must be called after SDL_Init(). Safe to call once. */
void pcJobsInit(int enabled);
int pcJobsEnabled(void);

/* Queues a job and returns 1. Returns 0 when disabled, full, stopping or out of memory;
 * in that case the caller retains ownership and may run the job synchronously. */
int pcJobsSubmit(PcJobFunction function, void* userdata);

/* Waits until all queued and active jobs have finished. */
void pcJobsWaitIdle(void);

/* Stops the worker after draining its queue. Safe to call more than once. */
void pcJobsShutdown(void);

#ifdef __cplusplus
}
#endif

#endif
