/* PC port: platform services shared by the pc/src modules. */
#pragma once

#include "pc_kernel.h"

void pcLog(const char* fmt, ...);
void pcLogFlush(void);
void pcPlatformFatal(const char* fmt, ...);
/* The game files are missing: offer to open recvx-config.exe to set the game up, then quit. */
void pcPlatformNotSetUp(void);

/* Directory containing recvx.exe (no trailing slash). */
void pcPlatformExeDir(char* out, int size);

/* recvx.ini (next to the exe): value of the last "key=value" line, trailing whitespace trimmed.
 * Returns 0 (out untouched) when the key is missing. */
int pcIniGet(const char* key, char* out, int size);
int pcIniGetInt(const char* key, int def);
/* The same for any ini file (full path). */
int pcIniFileGet(const char* ini, const char* key, char* out, int size);
int pcIniFileGetInt(const char* ini, const char* key, int def);
/* Set (or with value NULL remove) "key=value" in recvx.ini, keeping every other line. */
void pcIniSet(const char* key, const char* value);

/* Live UI UV crop tuner. Edge order: left=0, right=1, top=2, bottom=3; reset edge -1 clears all. */

/* First file in dir whose name ends with ext (case-insensitive); full path in out. */
int pcPlatformFindFile(const char* dir, const char* ext, char* out, int size);

/* Window / frame */
void pcVideoInit(void);
void pcVideoPresent(void);
void pcVideoPresentMid(void);   /* presenta el fotograma intermedio (F3b): solo presentado + intercambio de buffers */
/* Frame budget (F0 of coord/PLAN_FPS.md): bracket the wait for the 2nd VBLANK in Ps2SwapDBuff. CPU busy = time from the end of the
 * previous present to the start of the wait; idle = the wait itself. Logged as FRAMEBUDGET every 5 s. */
void pcFrameWaitBegin(void);
void pcFrameWaitEnd(void);
int  pcVideoPumpEvents(void);   /* returns 0 when the window was closed */
float pcVideoAspect(void);      /* display aspect from recvx.ini (4:3 = 1.333) */
float pcVideoWideScale(void);   /* (4/3) / aspect: horizontal squeeze of the 640 wide frame */

/* Disc */
int   pcCdOpen(void);
void* pcCdLoadFile(const char* path, unsigned int* size_out);

/* Controller */
void pcPadInit(void);
void pcPadUpdate(void);
void pcPadGetState(int port, unsigned char* rdata);  /* 32-byte DualShock 2 report */
int  pcPadHasRumble(void);
void pcPadRumble(int small, int large);              /* DualShock 2 motors: on/off, 0-255 */
