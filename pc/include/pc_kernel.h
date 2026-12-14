/* PC port: EE kernel emulation hooks for the PC platform layer (see pc_kernel.c). */
#pragma once

/* Switch to the highest-priority ready thread (waits for interrupts if none). */
void pcKernelReschedule(void);

/* Run pending interrupts and switch if they woke a higher-priority thread. */
void pcKernelPoll(void);

/* One iteration of a PS2 busy-wait loop: sleep until the next interrupt and handle it, without
 * letting lower-priority threads run (exactly like spinning on the EE). */
void pcKernelBusyWait(void);

/* Number of VBLANK interrupts so far. */
unsigned int pcKernelVblankCount(void);

/* Make the virtual VBLANK follow the monitor (vsync_lock=1): the clock period becomes k/display_hz and every idle wait is a real
 * vertical blank (DwmFlush), so the game's clock cannot drift against the display. display_hz <= 0 or a rate that is not ~k*59.94 Hz
 * (k = 1..4) leaves the 59.94 Hz software timer. Returns the number of real vblanks per virtual one (0 = not locked). */
int pcKernelSetDisplayLock(double display_hz);
/* Rate of the game's virtual VBLANK in Hz while vsync_lock follows the display (display_hz / k), 0 when the 59.94 Hz software timer is in use. */
double pcKernelGameVblankHz(void);

/* perf_log: per-frame scheduler statistics since the last call (vblank waits, late/catch-up ticks, time of the last tick). */
void pcKernelPerfTake(unsigned* waits, double* wait_ms, double* wait_max_ms, unsigned* catchup_ticks, double* late_max_ms, double* last_tick_time);

/* Block until the start of the next vertical blank. */
void pcKernelWaitVblank(void);

/* Install the function called on every VBLANK; returns the previous one (NULL if none). */
int (*pcKernelSetVblankCallback(int (*func)(int)))(int);
