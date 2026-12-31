#include "../../../cri/mwlib/ee/lib/libadxe/adx_tlk.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_amp.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_crs.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_dcd.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_dcd3.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_errs.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_inis.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_rnap.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_sjd.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_stmc.h"
#include "../../../cri/mwlib/ee/lib/libadxe/lsc.h"
#include "../../../cri/mwlib/ee/lib/libadxe/ps2_rna.h"
#include "../../../cri/mwlib/ee/lib/libadxe/sjr_clt.h"

#include <stdio.h>

void pcAdxRnaReset(ADXRNA rna);
//#include <string.h>

#define	ADXT_OBUF_DIST	(0x2020)

Sint32 adxt_time_mode = 0;
Sint32 adxt_tsvr_enter_cnt; /* unused */
Uint32 adxt_time_adjust_cnt; /* unused */
Uint32 adxt_time_adjust_sw; /* unused */
Uint32 adxt_svrcnt = 0;
Uint32 adxt_svrcnt_sjd = 0;
Uint32 adxt_svrcnt_rna = 0;
Uint32 adxt_svrcnt_adxf = 0; /* unused */
Uint32 adxt_svrcnt_adxstm = 0; /* unused */
Uint32 adxt_svrcnt_hndl = 0;
Sint32 adxt_mviop_f = 0; /* unused */
Sint32 adxt_mviop_d = 0; /* unused */
Sint32 adxt_mvtmp_d = 0; /* unused */
Sint32 adxt_time_unit = 0;
float adxt_diff_av = 0;

// 100% matching! 
ADXT ADXT_Create(Sint32 maxnch, void *work, Sint32 worksize)
{
    ADXT adxt;
	Sint32 no;
	Sint32 i;
	Sint8 *wk64;
	Sint32 wk64size;
    
    wk64 = (Sint8*)(((Uint32)work + (ADXT_MIN_BUFDATA - 1)) & ~(ADXT_MIN_BUFDATA - 1));

    wk64size = worksize - ((Sint32)wk64 - (Sint32)work);
for (no = 0; no < ADXT_MAX_OBJ; no++) 
    {
        if (adxt_obj[no].used == FALSE) 
        {
            break;
        }
    }
    
    if (no == ADXT_MAX_OBJ) 
    {
        return NULL;
    }
    
    adxt = &adxt_obj[no];
    
    *adxt = (ADX_TALK){ 0 };

    adxt->maxnch = maxnch;
    
    adxt->ibuf = (Sint8*)(wk64 + ADXT_CALC_OBUFSIZE(maxnch));
    adxt->obuf = (Sint16*)wk64;
    
    adxt->ibufxlen = ADXT_IBUF_XLEN;
    
    adxt->obufsize = ADXT_OBUF_SIZE;
    adxt->obufdist = ADXT_OBUF_DIST;
   
    adxt->ibuflen = (((wk64size - ADXT_CALC_OBUFSIZE(maxnch)) - ADXT_IBUF_XLEN) / 2048) * 2048;

    adxt->sji = NULL;
    adxt->sjf = SJRBF_Create(adxt->ibuf, adxt->ibuflen, adxt->ibufxlen);

    if (adxt->sjf == NULL)
    {
        ADXT_Destroy(adxt);
        
        return NULL;
    }

    for (i = 0; i < maxnch; i++)
    {
        adxt->sjo[i] = SJRBF_Create((Sint8*)(adxt->obuf + (adxt->obufdist * i)), adxt->obufsize * 2, (adxt->obufdist - adxt->obufsize) * 2);

        if (adxt->sjo[i] == NULL) 
        {
            ADXT_Destroy(adxt);
            
            return NULL;
        }
    }

    adxt->sjd = ADXSJD_Create(adxt->sjf, maxnch, adxt->sjo);

    if (adxt->sjd == NULL) 
    {
        ADXT_Destroy(adxt);
        
        return NULL;
    }

    adxt->rna = ADXRNA_Create(adxt->sjo, maxnch);

    if (adxt->rna == NULL)
    {
        ADXT_Destroy(adxt);
        
        return NULL;
    }

    adxt->lsc = LSC_Create(adxt->sjf);

    if (adxt->lsc == NULL) 
    {
        ADXT_Destroy(adxt);
        
        return NULL;
    }

    adxt->maxsct = adxt->ibuflen / 2048;
    
    adxt->svrfreq = ADXT_DEF_SVRFREQ;
    
    adxt->minsct = adxt->maxsct * 0.85; 
    
    adxt->outvol = ADXT_DEF_OUTVOL;
    
    for (i = 0; i < maxnch; i++)
    {
        adxt->outpan[i] = ADXT_PAN_AUTO;
    }

    adxt->lpflg = 1;
    
    adxt->trp = 0;
    
    adxt->wpos = 0;
    
    adxt->mofst = 0;
    
    adxt->ercode = ADXT_ERR_OK;
    
    adxt->edecpos = 0;
    
    adxt->edeccnt = 0;
    adxt->eshrtcnt = 0;
    
    adxt->autorcvr = ADXT_RMODE_STOP;
    
    adxt->pause_flag = 0;
    
    adxt->time_ofst = 0;
    
    adxt->lnkflg = 1;
    
    adxt->used = TRUE;

    return adxt;
}

// 100% matching!
void ADXT_Destroy(ADXT adxt)
{
    Sint32 i;

    if (adxt != NULL)
    {
        if (adxt->used == TRUE) 
        {
            ADXT_Stop(adxt);
        }
    
        if (adxt->rna != NULL) 
        {
            ADXRNA_Destroy(adxt->rna);
        }
    
        if (adxt->sjd != NULL) 
        {
            ADXSJD_Destroy(adxt->sjd);
        }
    
        if (adxt->stm != NULL) 
        {
            ADXSTM_Close(adxt->stm);
        }
    
        ADXCRS_Lock();
    
        if (adxt->lsc != NULL)
        {
            LSC_Destroy(adxt->lsc);
        }
    
        if (adxt->sjf != NULL) 
        {
            adxt->sjf->vtbl->Destroy(adxt->sjf);
        }
    
        for (i = 0; i < adxt->maxnch; i++) 
        {
            if (adxt->sjo[i] != NULL) 
            {
                adxt->sjo[i]->vtbl->Destroy(adxt->sjo[i]);
            }
    
            if (adxt->ampsji[i] != NULL) 
            {
                adxt->ampsji[i]->vtbl->Destroy(adxt->ampsji[i]);
            }
    
            if (adxt->ampsjo[i] != NULL) 
            {
                adxt->ampsjo[i]->vtbl->Destroy(adxt->ampsjo[i]);
            }
        }
        
        if (adxt->amp != NULL) 
        {
            ADXAMP_Destroy(adxt->amp);
        }
    
        *adxt = (ADX_TALK){ 0 };
        
        adxt->used = FALSE;
    
        ADXCRS_Unlock();
    }
}

// 100% matching! 
void adxt_start_sj(ADXT adxt, SJ sj)
{
    Sint32 i;

    for (i = 0; i < adxt->maxnch; i++) 
    {
        SJ_Reset(adxt->sjo[i]);
    }

    ADXSJD_SetInSj(adxt->sjd, sj);
    
    adxt->sji = sj;
    
    ADXSJD_Start(adxt->sjd);
    
    adxt->stat = ADXT_STAT_DECINFO;
    
    adxt->lesct = 0x7FFFFFFF;
    
    adxt->trpnsmpl = -1;
    
    adxt->lpcnt = 0;
    
    adxt->pstready_flag = 0;
    
    adxt->tvofst = 0;
    
    adxt->svcnt = adxt_vsync_cnt;
}

// 100% matching! 
void adxt_start_stm(ADXT adxt) 
{
    ADXSTM_SetBufSize(adxt->stm, adxt->minsct * 2048, adxt->maxsct * 2048);
    ADXSTM_SetEos(adxt->stm, ADXT_PREP_RDSCT);
    
    ADXSTM_Start(adxt->stm);
    
    adxt_start_sj(adxt, adxt->sjf);
    
    adxt->pmode = ADXT_PMODE_FNAME;
}

// 100% matching!
void ADXT_StopWithoutLsc(ADXT adxt)
{
    PS2RNA rna;
    SJ sjtmp;
    Sint32 nch;
    Sint32 i;

    ADXCRS_Lock();
    
    ADXRNA_SetTransSw(adxt->rna, 0);
    
    ADXSJD_Stop(adxt->sjd);
    
    if (adxt->stm != NULL) 
    {
        ADXSTM_Stop(adxt->stm);
        
        ADXSTM_Close(adxt->stm);
        
        if (adxt->sji != NULL) 
        {
            SJ_Reset(adxt->sji);
        }
        
        adxt->stm = NULL;
    }
    
    if ((adxt->pmode == ADXT_PMODE_MEM) && (adxt->sji != NULL)) 
    {
        SJ_Destroy(adxt->sji);
    }

    ADXCRS_Unlock();
    
    /* PC: stop the PC output stage (pc_adx_rna.c) instead of the IOP transfer */
    pcAdxRnaReset(adxt->rna);
    
    ADXCRS_Lock();
    
    ADXRNA_SetPlaySw(adxt->rna, 0);
    
    adxt->sji = NULL;
    
    adxt->stat = ADXT_STAT_STOP;
    
    ADXCRS_Unlock();
}

// 100% matching! 
void ADXT_Stop(ADXT adxt)
{
    if (adxt->pmode == ADXT_PMODE_SLFILE) 
    {
        LSC_Stop(adxt->lsc);
        
        if (adxt->sji != NULL) 
        {
            SJ_Reset(adxt->sji);
        }
    }
    
    ADXT_StopWithoutLsc(adxt);
}

// 100% matching!
Sint32 ADXT_GetStat(ADXT adxt)
{
    return adxt->stat;
}

// 100% matching! 
void ADXT_GetTimeSfreq2(ADXT adxt, Sint32 *ncount, Sint32 *tscale)
{
    Sint32 nsmpl;
    
    if ((adxt->stat == ADXT_STAT_PLAYING) || (adxt->stat == ADXT_STAT_DECEND))
    {
        *tscale = ADXSJD_GetSfreq(adxt->sjd);

        nsmpl = ADXSJD_GetDecNumSmpl(adxt->sjd) - ADXRNA_GetNumData(adxt->rna);
        
        *ncount = nsmpl;
    } 
    else if (adxt->stat == ADXT_STAT_PLAYEND) 
    {
        *ncount = ADXSJD_GetTotalNumSmpl(adxt->sjd);
        
        *tscale = ADXSJD_GetSfreq(adxt->sjd);
        
        *ncount *= 16 / ADXSJD_GetOutBps(adxt->sjd);
    } 
    else
    {
        *ncount = 0;
        
        *tscale = 1;
    }

    *ncount += adxt->time_ofst;
}

// 100% matching! 
void ADXT_GetTime(ADXT adxt, Sint32 *ncount, Sint32 *tscale)
{
    Sint32 ncount0;
	Sint32 tscale0;
	Sint32 tmode;
    
    tmode = adxt_time_mode;
    
    if (tmode == 0) 
    {
        ADXT_GetTimeSfreq2(adxt, ncount, tscale);
        return;
    }

    adxt_diff_av = 0;

    if ((adxt->stat == ADXT_STAT_PLAYING) || (adxt->stat == ADXT_STAT_DECEND)) 
    {
        if (adxt->pause_flag == 0) 
        {
            *ncount = ((adxt_vsync_cnt - adxt->svcnt) * 100) + adxt->tvofst;
        }
        else 
        {
            *ncount = adxt->tvofst;
        }

        ADXT_GetTimeSfreq2(adxt, &ncount0, &tscale0);
        
        adxt_diff_av = (((float)ncount0 / tscale0) - ((float)*ncount / adxt_time_unit)) * 1000.0f;

        if ((adxt_diff_av > 60.0f) || (adxt_diff_av < -60.0f)) 
        {
            ADXRNA_GetTime(adxt->rna, &ncount0, &tscale0);

            adxt->tvofst = (Sint32)(((float)ncount0 / tscale0) * adxt_time_unit);
            
            adxt->svcnt = adxt_vsync_cnt;
        }
    }
    else if (adxt->stat == ADXT_STAT_PLAYEND) 
    {
        ncount0 = ADXSJD_GetTotalNumSmpl(adxt->sjd);
        
        tscale0 = ADXSJD_GetSfreq(adxt->sjd);
        
        ncount0 *= 16 / ADXSJD_GetOutBps(adxt->sjd);
        
        *ncount = ((float)ncount0 / tscale0) * adxt_time_unit;
        
        *ncount += adxt->tvofst + 1;
    }
    else 
    {
        *ncount = 0;
    }

    *ncount += adxt->time_ofst;

    *tscale = adxt_time_unit;
}

// 100% matching! 
Sint32 ADXT_GetNumChan(ADXT adxt)
{
    if (adxt->stat >= ADXT_STAT_PREP) 
    {
        return ADXSJD_GetNumChan(adxt->sjd);
    }
    
    return 0;
}

// 100% matching!
void ADXT_SetOutVol(ADXT adxt, Sint32 vol)
{
    adxt->outvol = vol; 
    
    ADXRNA_SetOutVol(adxt->rna, vol);
}

// 100% matching! 
void ADXT_SetSvrFreq(ADXT adxt, Sint32 freq)
{
    adxt->svrfreq = freq;
}

// 100% matching! 
void ADXT_SetReloadSct(ADXT adxt, Sint32 minsct)
{
    adxt->minsct = minsct;
}

// 100% matching!
void ADXT_SetAutoRcvr(ADXT adxt, Sint32 rmode)
{
    adxt->autorcvr = rmode;
}

/* PC diagnostic, INI adx_diag=1: once per 30 server passes (about 0.5 s) one line per playing stream with the state of each
 * stage: status, bytes waiting in the file joint (input of the decoder), samples the decoder has produced in total and samples
 * queued in the output. Tells whether a voice that runs dry is short of file data, short of decoding, or short of both.
 * Only a starving stream is logged (output queue under 50 ms or fewer than 4 KB of file data), at most 300 lines; healthy
 * streams get 10 lines in all, so a long music stream cannot use up the budget before the voice appears. */
extern int pcIniGetInt(const char* key, int def);
extern void pcLog(const char* fmt, ...);

static void PcAdxDiag(void)
{
    static int on = -1, passes, lines, healthy;
    int no;

    if (on < 0)
    {
        on = (pcIniGetInt("adx_diag", 0) != 0);
    }
    if (!on || (lines >= 300) || (++passes % 30 != 0))
    {
        return;
    }
    for (no = 0; no < ADXT_MAX_OBJ; no++)
    {
        ADXT adxt = &adxt_obj[no];

        if ((adxt->used == TRUE) && (ADXT_GetStat(adxt) == ADXT_STAT_PLAYING))
        {
            int bytes = (int)SJ_GetNumData(adxt->sjf, 1);
            int queued = (int)ADXRNA_GetNumData(adxt->rna);
            int starving = (queued < 2400) || (bytes < 4096);

            if (!starving && (healthy >= 10))
            {
                continue;
            }
            healthy += !starving;
            lines++;
            pcLog("adx_diag: stream %d stat %d file joint %d bytes, decoded %d samples, queued in the output %d samples%s",
                  no, (int)ADXT_GetStat(adxt), bytes, (int)ADXSJD_GetDecNumSmpl(adxt->sjd), queued, starving ? " STARVING" : "");
        }
    }
}

// 100% matching!
void ADXT_ExecServer(void) 
{
    ADXT adxt;
    Sint32 no;

    ADXSJD_ExecServer();
    
    adxt_svrcnt_sjd = 0;
    
    ADXRNA_ExecServer();
    
    adxt_svrcnt_rna = 0;
    
    for (no = 0; no < ADXT_MAX_OBJ; no++)
    {
        adxt = &adxt_obj[no];
        
        if (adxt->used == TRUE) 
        {
            ADXT_ExecHndl(adxt);
        }
    }
    
    LSC_ExecServer();
    
    adxt_svrcnt_hndl = 0;
    
    adxt_svrcnt = 0;
    PcAdxDiag();
}

/* PC: report whether any stream is still preparing, allowing the worker to give startup
 * decoding and file service a few extra bounded passes before normal VBLANK pacing. */
int pcAdxHasPreparingStream(void)
{
    Sint32 no;

    for (no = 0; no < ADXT_MAX_OBJ; no++)
    {
        ADXT adxt = &adxt_obj[no];

        if ((adxt->used == TRUE) && (adxt->stat == ADXT_STAT_PREP))
        {
            return 1;
        }
    }

    return 0;
}

// 100% matching!
void ADXT_SetOutputMono(Sint32 flag)
{
    ADX_SetDecodeSteAsMonoSw(flag);
}
