/* PC port: platform services shared by the pc/src modules. */
#pragma once

#include "pc_kernel.h"

void pcLog(const char* fmt, ...);
/* Dedicated, non-overwriting geometry diagnostic log: kick_###.log, one file per launch. */
void pcKickLogInit(void);
void pcKickLog(const char* fmt, ...);
/* Standalone one-frame CNK/model trace: F6 arms; next BeginFrame activates; Present closes. */
int pcCnkLogStart(void);
void pcCnkLogBeginFrame(void);
int pcCnkLogActive(void);
void pcCnkLog(const char* fmt, ...);
void pcCnkLogEnd(void);
/* Runtime controls: O/P/U/I for kick diagnostics; B toggles CNK back-face culling only. */
int pcPs2KickDiagToggle(int option);
void pcPs2KickDiagGet(int* original, int* pc_clip, int* show_original, int* show_pc_clip,
                      int* cnk_winding_cull);
void pcPs2KickDiagFlush(void); /* one summary after each presented frame */
void pcLogFlush(void);
int pcPerfOn(void);      /* INI perf_log=1 */
void pcPerfEvent(const char* what, double ms, const char* detail);   /* line in perf_events.txt (thread safe; no-op unless perf_log=1) */
int pcLogOn(void);      /* INI log=1 */
int pcLogDebug(void);   /* INI log_debug=1: logs de diagnostico periodicos (apagado por defecto) */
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
int  pcVideoPumpEvents(void);   /* returns 0 when the window was closed */
float pcVideoAspect(void);      /* display aspect from recvx.ini (4:3 = 1.333) */
float pcVideoWideScale(void);   /* (4/3) / aspect: horizontal squeeze of the 640 wide frame */

/* Disc */
int   pcCdOpen(void);

/* Controller */
void pcPadInit(void);
void pcPadLedUpdate(void);
/* Familia del mando 1 para glifos de interfaz ("ps4", "xboxone", "gamecube"...), NULL si no hay o no se reconoce. */
const char* pcPadGlyphFamily(void);
void pcPadUpdate(void);
void pcPadGetState(int port, unsigned char* rdata);  /* 32-byte DualShock 2 report */
int  pcPadHasRumble(void);
void pcPadRumble(int small, int large);              /* DualShock 2 motors: on/off, 0-255 */
