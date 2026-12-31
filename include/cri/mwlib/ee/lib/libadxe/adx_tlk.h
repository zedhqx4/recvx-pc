#ifndef _ADX_TLK_H_
#define _ADX_TLK_H_

#include <../../../recvx-decomp-cri/cri/mwlib/ee/include/cri_xpt.h>
#include <../../../recvx-decomp-cri/cri/mwlib/include/sj.h>
#include "override_adxt.h"
#include <../../../recvx-decomp-cri/cri/mwlib/include/cri_adxt.h>
#include "macros.h"

ADXT ADXT_Create(Sint32 maxnch, void *work, Sint32 worksize);
void ADXT_Destroy(ADXT adxt);
/* PC: already declared with full prototypes in cri_adxt.h (redeclaring crashes MSVC) */
void ADXT_ExecServer(void);
Sint32 ADXT_GetNumChan(ADXT adxt);
Sint32 ADXT_GetStat(ADXT adxt);
void ADXT_GetTime(ADXT adxt, Sint32 *ncount, Sint32 *tscale);
void ADXT_GetTimeSfreq2(ADXT adxt, Sint32 *ncount, Sint32 *tscale);
void ADXT_SetAutoRcvr(ADXT adxt, Sint32 rmode);
void ADXT_SetOutputMono(Sint32 flag);
void ADXT_SetOutVol(ADXT adxt, Sint32 vol);
void ADXT_SetReloadSct(ADXT adxt, Sint32 minsct);
void ADXT_SetSvrFreq(ADXT adxt, Sint32 freq);
void adxt_start_sj(ADXT adxt, SJ sj);
void adxt_start_stm(ADXT adxt);
void ADXT_Stop(ADXT adxt);
void ADXT_StopWithoutLsc(ADXT adxt);

#endif
