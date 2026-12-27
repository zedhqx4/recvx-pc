#include "../../../cri/mwlib/ee/lib/libadxe/adx_fs.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_crs.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_errs.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_fcch.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_fini.h"
#include <stdint.h>
#include "../../../cri/mwlib/ee/lib/libadxe/adx_stmc.h"

//#include <string.h>

Uint32 adxf_tcnt[10] = { 0 };
Uint32 adxf_chkp_tcnt[10] = { 0 };
static Sint32 work[2112];
static Sint8 *wrk32;
static Sint32 *buf;

// 100% matching!
void adxf_SetCmdHstry(Sint32 cmdid, Sint32 fg, Sint32 prm0, Sint32 prm1, Sint32 prm2)
{
    ADXF_CMD_HSTRY *hstry;

    adxf_hstry_no %= ADXF_CMD_HSTRY_MAX;
    
    hstry = &adxf_cmd_hstry[adxf_hstry_no];
   
    if (fg == 0) 
    {
        adxf_cmd_ncall[cmdid]++;
    }
    
    adxf_hstry_no++;
    
    hstry->cmdid = cmdid;
    
    hstry->fg = fg;
    
    hstry->ncall = adxf_cmd_ncall[cmdid];
    
    hstry->prm[0] = prm0;
    hstry->prm[1] = prm1;
    hstry->prm[2] = prm2;
}


// 100% matching!
Sint32 adxf_ChkPrmPt(Sint32 ptid, void *ptinfo)
{
    if ((Uint32)ptid >= ADXF_PART_MAX) 
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040801:'ptid' is range outside.(adxf_ChkPrmPt)");
        
        return ADXF_ERR_PRM;
    }
    
    if (ptinfo == NULL)
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040802:'ptinfo' is NULL.(adxf_ChkPrmPt)");
        
        return ADXF_ERR_PRM;
    }
    
    return ADXF_ERR_OK;
}




// 100% matching!
Sint32 ADXF_LoadPartitionNw(Sint32 ptid, Char8 *fname, void *dir, void *ptinfo) 
{
    Sint32 rqsct;
    Sint32 ret;

    ret = adxf_ChkPrmPt(ptid, ptinfo);
    
    if (ret >= ADXF_ERR_OK) 
    {
        if (adxf_ldptnw_ptid >= 0) 
        {
            ADXERR_CallErrFunc1((const Sint8*)"E0042401:multi-load partition.(ADXF_LoadPartitionNw)");
            
            return ADXF_ERR_FATAL;
        }
        
        adxf_ldptnw_hn = ADXF_Open(fname, dir);
        
        if (adxf_ldptnw_hn == NULL) 
        {
            ADXERR_CallErrFunc1((const Sint8*)"E9040804:can't open file.(ADXF_LoaddPartitionNw)");
            
            return ADXF_ERR_FATAL;
        }
        
        adxf_ldptnw_ptid = ptid;
        
        adxf_flno = 0;
        
        memset(ptinfo, 0, sizeof(ADXF_PTINFO));
        
        ((ADXF_PTINFO*)ptinfo)->next = NULL;
        
        adxf_ptinfo[ptid] = ptinfo;
        
        strncpy((char*)&((ADXF_PTINFO*)ptinfo)->fname, fname, ADXF_FNAME_MAX);
        
        ((ADXF_PTINFO*)ptinfo)->type = 0;
        
        ((ADXF_PTINFO*)ptinfo)->curdir = dir;
        
        wrk32 = (Sint8*)(((uintptr_t)work + ADXF_DEF_DMA_ALIGN) & ~(uintptr_t)0x3F);

        buf = (Sint32*)(((uintptr_t)work + ADXF_DEF_DMA_ALIGN) & ~(uintptr_t)0x3F);
        
        rqsct = ADXF_ReadNw32(adxf_ldptnw_hn, 1, buf);
        
        if (rqsct >= 0) 
        {
            ((ADXF_PTINFO*)ptinfo)->nfile = 0;
            
            ret = ADXF_ERR_OK;
        }
        else 
        {
            ADXF_Close(adxf_ldptnw_hn);
            
            return rqsct;
        }
    }
    
    return ret;
}

// 100% matching!
void adxf_CloseLdptnwHn(void) 
{
    ADXF_Close(adxf_ldptnw_hn);
    
    adxf_ldptnw_hn = NULL;
    
    adxf_ldptnw_ptid = -1;
    
    adxf_flno = 0;
}


// 100% matching!
Sint32 ADXF_GetPtStat(Sint32 ptid) 
{
    Uint16 *infotbl;
	Uint16 *ftbl;
	ADXF_PTINFO *info;
	Sint32 stat;
	Sint32 pos;

    if (ptid != adxf_ldptnw_ptid) 
    {
        ADXERR_CallErrFunc1((const Sint8*)"E0041303:illigal parameter 'ptid'.(ADXF_GetPtStat)");
        
        return ADXF_ERR_PRM;
    }
    
    stat = ADXF_GetStat(adxf_ldptnw_hn);
    
    if (stat == ADXF_STAT_READEND)
    {
        info = adxf_ptinfo[ptid];

        infotbl = (Uint16*)&info->top;
        
        ftbl = &infotbl[1];
        
        if (info->nfile == 0) 
        {
            if (memcmp(buf, "AFS", 3) != 0)
            {
                ADXERR_CallErrFunc1((const Sint8*)"E0040701:Illigal format(not AFS).(ADXF_GetPtStat)");
                
                adxf_CloseLdptnwHn();
                
                return ADXF_STAT_ERROR;
            }
            
            if (((Sint32*)buf)[1] > ADXF_FILE_MAX)
            {
                ADXERR_CallErrFunc1((const Sint8*)"E0040702:Illigal number of file.(ADXF_GetPtStat)");
                
                adxf_CloseLdptnwHn();
                
                return ADXF_STAT_ERROR;
            }
            
            info->nfile = info->nentry = ((Uint32*)buf)[1];
            
            info->size = (((Uint32)info->nfile + 140) / 2) * 4;
            
            *(Uint16*)&info->top = ((Sint32*)buf)[2] / ADXF_DEF_SCT_SIZE;
            
            pos = 3;
        }
        else 
        {
            pos = 1;
        }
        
        for ( ; pos < ADXF_DEF_REQ_RD_SCT; pos += 2)
        {
            ftbl[adxf_flno++] = (((Sint32*)buf)[pos] + (ADXF_DEF_SCT_SIZE - 1)) / ADXF_DEF_SCT_SIZE;
            
            if (adxf_flno >= info->nfile) 
            {
                stat = ADXF_STAT_READEND;
                
                adxf_CloseLdptnwHn();
                break;
            }
        }
        
        if (pos < ADXF_DEF_REQ_RD_SCT)
        {
            return stat;
        }
        
        if (ADXF_ReadNw32(adxf_ldptnw_hn, 1, buf) < 0) 
        {
            stat = ADXF_STAT_ERROR;
            
            adxf_CloseLdptnwHn();
        } 
        else 
        {
            stat = adxf_ldptnw_hn->stat;
        }
    }
    
    return stat;
}



// 100% matching!
ADXF adxf_AllocAdxFs(void) 
{
    Sint32 i;
    ADXF adxf;

    adxf = NULL;
    
    for (i = 0; i < ADXF_OBJ_MAX; i++)
    {
        if (adxf_obj[i].used == FALSE) 
        {
            adxf = &adxf_obj[i];
            break;
        }
    }

    return adxf;
}

// 100% matching!
ADXF adxf_CreateAdxFs(void) 
{
    ADXF adxf;

    adxf = adxf_AllocAdxFs();
    
    if (adxf == NULL)
    {
        return adxf;
    }
    
    adxf->rqrdsct = ADXF_DEF_REQ_RD_SCT;
    
    adxf->stat = ADXF_STAT_STOP;
    
    adxf->used = TRUE;
    
    adxf->stm = NULL;
    
    adxf->rdstpos = 0;
    
    adxf->rqsct = 0;
    adxf->rdsct = 0;
    
    adxf->sjflag = 0;
    
    adxf->sj = NULL;
    
    return adxf;
}

// 100% matching!
Sint32 adxf_SetFileInfoEx(ADXF adxf, Sint8 *fname, void *atr)
{
    Sint32 fnsct;
    Sint32 fsize;
    ADXSTM stm;
    Char8 dirname[24]; 

    if (fname == NULL)
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9081901:illigal parameter fname=null.(ADXF_Open)");
        
        return ADXF_ERR_FATAL;
    }
    
    dirname[0] = '\0';
    
    stm = ADXSTM_OpenFnameEx(fname, atr, 0);
    
    if (stm == NULL)
    {
        ADXERR_CallErrFunc1((const Sint8*)"E0110901:can't open file.(ADXF_Open)");
        
        return ADXF_ERR_FATAL;
    }
    
    adxf->stm = stm;
    
    fsize = ADXSTM_GetFileLen(stm);

    fnsct = (fsize + (ADXF_DEF_SCT_SIZE - 1)) / ADXF_DEF_SCT_SIZE;

    adxf->fnsct = fnsct; 

    adxf->fsize = fsize;
    
    return ADXF_ERR_OK;
}

// 100% matching!
ADXF ADXF_Open(Char8 *fname, void *atr)
{
    ADXF adxf;

    adxf_SetCmdHstry(1, 0, (Sint32)(uintptr_t)fname, (Sint32)(uintptr_t)atr, -1);
    
    ADXCRS_Lock();
    
    adxf = adxf_CreateAdxFs();
    
    if ((adxf != NULL) && (adxf_SetFileInfoEx(adxf, (Sint8*)fname, atr) < 0)) 
    {
        ADXF_Close(adxf);
        
        adxf = NULL;
    }
    
    ADXCRS_Unlock();
    
    adxf_SetCmdHstry(1, 1, (Sint32)(uintptr_t)fname, (Sint32)(uintptr_t)atr, -1);
    
    return adxf;
}

// 100% matching!
Sint32 adxf_SetAfsFileInfo(ADXF adxf, Sint32 ptid, Sint32 flid)
{
    Sint32 fnsct;
    Sint32 ofst;
    Sint8 fname[ADXF_FNAME_MAX];
    void *dir;

    if (ADXF_GetFnameRangeEx(ptid, flid, (Char8*)fname, (void**)&dir, &ofst, &fnsct) < 0) 
    {
        return ADXF_ERR_PRM;
    }
    
    adxf->ofst = ofst;
    
    adxf->stm = ADXSTM_OpenFileRangeEx(fname, dir, ofst, fnsct, NULL);
    
    if (adxf->stm == NULL) 
    {
        ADXERR_CallErrFunc1((const Sint8*)"E0110902:can't open file.(ADXF_OpenAfs)");
        
        return ADXF_ERR_FATAL;
    }
    
    adxf->fnsct = fnsct;
    
    adxf->fsize = fnsct * ADXF_DEF_SCT_SIZE;
    
    return ADXF_ERR_OK;
}

// 100% matching!
ADXF ADXF_OpenAfs(Sint32 ptid, Sint32 flid)
{
    ADXF adxf;

    adxf_SetCmdHstry(2, 0, ptid, flid, -1);
    
    ADXCRS_Lock();
    
    adxf = adxf_CreateAdxFs();
    
    if ((adxf != NULL) && (adxf_SetAfsFileInfo(adxf, ptid, flid) < 0)) 
    {
        ADXF_Close(adxf);
        
        adxf = NULL;
    }
    
    ADXCRS_Unlock();
    
    adxf_SetCmdHstry(2, 1, ptid, flid, -1);
    
    return adxf;
}

// 100% matching!
void adxf_CloseSjStm(ADXF adxf)
{
    if ((adxf->sj != NULL) && (adxf->sjflag == 0)) 
    {
        if (adxf_ocbi_fg == 1) 
        {
            ADXF_Ocbi(adxf->buf, adxf->bsize);
        }
        
        SJ_Destroy(adxf->sj);
        
        adxf->sj = NULL;
    }
}

// 100% matching!
void ADXF_Close(ADXF adxf)
{
    adxf_SetCmdHstry(3, 0, (Sint32)(uintptr_t)adxf, -1, -1);
    
    if (adxf != NULL) 
    {
        ADXCRS_Lock();
        
        if (adxf->stat == ADXF_STAT_READING) 
        {
            ADXF_Stop(adxf);
        }
        
        if (adxf->stm != NULL) 
        {
            ADXSTM_Close(adxf->stm);
        }
        
        memset(adxf, 0, sizeof(ADX_FS));
        
        ADXCRS_Unlock();
        
        adxf_SetCmdHstry(3, 1, (Sint32)(uintptr_t)adxf, -1, -1);
    }
}

// 100% matching!
void ADXF_CloseAll(void)
{
    Sint32 i;

    for (i = 0; i < ADXF_OBJ_MAX; i++)
    {
        if (adxf_obj[i].used == TRUE) 
        {
            ADXF_Close(&adxf_obj[i]);
        }
    }
}

// 100% matching!
Sint32 adxf_read_sj32(ADXF adxf, Sint32 nsct, SJ sj) 
{
    Sint32 ret;

    if (ADXSTM_GetStat(adxf->stm) != ADXF_STAT_STOP) 
    {
        ADXSTM_Stop(adxf->stm);
    }
    
    ADXCRS_Lock();
    
    adxf->rdsct = 0;
    
    adxf->rdstpos = adxf->ofst + adxf->skpos;
    
    adxf->rqsct = (nsct < (adxf->fnsct - adxf->skpos)) ? nsct : adxf->fnsct - adxf->skpos;
    
    if (adxf->rqsct == 0)
    {
        ret = 0;
        
        adxf->stat = ADXF_STAT_READEND;
    } 
    else 
    {
        ADXSTM_SetRdSct(adxf->stm, adxf->rqsct);
        ADXSTM_SetSj(adxf->stm, sj);
        ADXSTM_SetReqRdSize(adxf->stm, adxf->rqrdsct);
        
        adxf->stat = ADXF_STAT_READING;
        
        ADXSTM_Start(adxf->stm);
        
        ret = adxf->rqsct;
    }
    
    ADXCRS_Unlock();
    
    return ret;
}


// 100% matching!
Sint32 ADXF_ReadNw32(ADXF adxf, Sint32 nsct, void *buf)
{
    SJ sj;
    Sint32 ret;

    adxf_tcnt[0] = getRcnt0CountShort();
    
    adxf_SetCmdHstry(4, 0, (Sint32)(uintptr_t)adxf, nsct, (Sint32)(uintptr_t)buf);
    
    adxf_tcnt[1] = getRcnt0CountShort();
    
    adxf_chkp_tcnt[0] = getRcnt0CountShort();
    
    if (adxf == NULL)
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040816:'adxf' is NULL.(ADXF_ReadNw32)");
        
        return ADXF_ERR_PRM;
    }
    
    adxf_chkp_tcnt[1] = getRcnt0CountShort();
    
    if (nsct < 0)  
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040817:'nsct' is negative.(ADXF_ReadNw32)"); 
        
        return ADXF_ERR_PRM;
    }
    
    adxf_chkp_tcnt[2] = getRcnt0CountShort();
    
    if (buf == NULL) 
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040818:'buf' is NULL.(ADXF_ReadNw32)");
        
        return ADXF_ERR_PRM;
    }
    
    adxf_chkp_tcnt[3] = getRcnt0CountShort();
    adxf_chkp_tcnt[4] = getRcnt0CountShort();
    
    if (adxf->stat != ADXF_STAT_READING) 
    {
        adxf_chkp_tcnt[5] = getRcnt0CountShort(); 
        
        if (adxf->sj != NULL) 
        {
            ADXERR_CallErrFunc1((const Sint8*)"E9040821:'sj' is NULL.(ADXF_ReadNw32)"); 
            
            return ADXF_ERR_FATAL;
        }
        
        adxf_chkp_tcnt[6] = getRcnt0CountShort();
        
        adxf_tcnt[2] = getRcnt0CountShort();
        
        sj = SJRBF_Create(buf, nsct * ADXF_DEF_SCT_SIZE, 0);
        
        if (sj == NULL) 
        {
            return ADXF_ERR_INTERNAL;
        } 
        else 
        {
            adxf->bsize = nsct * ADXF_DEF_SCT_SIZE;
            
            adxf->buf = buf; 
            
            adxf_tcnt[3] = getRcnt0CountShort();
            
            ADXCRS_Lock();
            
            adxf_tcnt[4] = getRcnt0CountShort();
            
            if (adxf_ocbi_fg == 1) 
            {
                ADXF_Ocbi(adxf->buf, adxf->bsize);
            }
            
            adxf_tcnt[5] = getRcnt0CountShort();
            
            ret = adxf_read_sj32(adxf, nsct, sj);
            
            if (ret <= 0) 
            {
                SJ_Destroy(sj);
            } 
            else 
            {
                adxf->sj = sj;
            }
            
            adxf_tcnt[6] = getRcnt0CountShort();  
            
            adxf->sjflag = 0;
            
            ADXCRS_Unlock(); 
            
            adxf_SetCmdHstry(4, 1, (Sint32)(uintptr_t)adxf, nsct, (Sint32)(uintptr_t)buf); 
            
            adxf_tcnt[7] = getRcnt0CountShort();
            
            return ret;
        }
    }
    
    return ADXF_ERR_OK;
}


// 100% matching!
Sint32 ADXF_Stop(ADXF adxf)
{
    Sint32 rdsct;
    
    adxf_SetCmdHstry(5, 0, (Sint32)(uintptr_t)adxf, -1, -1);
    
    if (adxf == NULL)
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040822:'adxf' is NULL.(ADXF_Stop)");
        
        return ADXF_ERR_PRM;
    } 
    else 
    {
        switch (adxf->stat) 
        {                         
        case ADXF_STAT_READEND:
            adxf->stat = ADXF_STAT_STOP;
        case ADXF_STAT_STOP:
            return adxf->skpos;
        default:
            if (adxf->stm == NULL) 
            {
                ADXERR_CallErrFunc1((const Sint8*)"E9040823:'adxf->stm' is NULL.(ADXF_Stop)");
                
                return ADXF_ERR_FATAL;
            }
            
            ADXCRS_Lock();
            
            ADXSTM_Stop(adxf->stm);
            
            ADXSTM_GetCurOfst(adxf->stm, &rdsct);
            
            adxf->rdsct = rdsct;
            
            adxf_CloseSjStm(adxf);
            
            adxf->stat = ADXF_STAT_STOP;
            
            ADXCRS_Unlock();
            
            adxf_SetCmdHstry(5, 1, (Sint32)(uintptr_t)adxf, -1, -1);
            
            return adxf->skpos;
        }
    }
}

// 100% matching!
void adxf_ExecOne(ADXF adxf) 
{
    Sint32 rdsct;
    
    if (adxf->stat == ADXF_STAT_READING)
    {
        adxf->stat = ADXSTM_GetStat(adxf->stm);
        
        ADXSTM_GetCurOfst(adxf->stm, &rdsct);
        
        adxf->rdsct = rdsct;
        
        if ((adxf->stat == ADXF_STAT_READEND) || (adxf->stat == ADXF_STAT_ERROR)) 
        {
            adxf->skpos += rdsct;
        
            adxf_CloseSjStm(adxf);
        }
    }
}

// 100% matching!
void ADXF_ExecServer(void)
{
    Sint32 no;
    
    ADXCRS_Lock();

    for (no = 0; no < ADXF_OBJ_MAX; no++)
    {
        if (adxf_obj[no].used == TRUE)
        {
            adxf_ExecOne(&adxf_obj[no]);
        }
    }

    ADXCRS_Unlock();
}



// 100% matching!
Sint32 ADXF_GetFsizeSct(ADXF adxf)
{
    if (adxf == NULL) 
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040828:'adxf' is NULL.(ADXF_GetFsizeSct)");
        
        return ADXF_ERR_PRM;
    }
    
    return adxf->fnsct;
}

// 100% matching!
Sint32 ADXF_GetFsizeByte(ADXF adxf)
{
    if (adxf == NULL) 
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040829:'adxf' is NULL.(ADXF_GetFsizeByte)");
        
        return ADXF_ERR_PRM;
    }
    
    return adxf->fsize;
}



// 100% matching!
Sint32 ADXF_GetStat(ADXF adxf)
{
    if (adxf == NULL)
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040832:'adxf' is NULL.(ADXF_GetStat)");
        
        return ADXF_ERR_PRM;
    }
    
    return adxf->stat;
}

// 100% matching!
Sint32 adxf_ChkPrmGfr(Sint32 ptid, Sint32 flid)
{
    ADXF_PTINFO *info;

    if ((Uint32)ptid >= ADXF_PART_MAX) 
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040828:'ptid' is range outside.");
        
        return ADXF_ERR_PRM;
    }
    
    info = adxf_ptinfo[ptid];
    
    if (info == NULL) 
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040828:'ptid' is range outside.");
        
        return ADXF_ERR_PRM;
    }
    
    if ((flid < 0) || (flid >= info->nfile))
    {
        ADXERR_CallErrFunc1((const Sint8*)"E9040828:'flid' is range outside.");
        
        return ADXF_ERR_PRM;
    } 
    
    return ADXF_ERR_OK;
}


// 100% matching!
Sint32 ADXF_GetFnameRangeEx(Sint32 ptid, Sint32 flid, Char8 *fname, void **dir, Sint32 *ofst, Sint32 *fnsct)
{
    ADXF_PTINFO *info;
	Uint16 *org_ftbl;
	ADXF_ADD_INFO *add_itbl;
	ADXF_ADD_INFO *add_ftbl;
	Sint32 i;
	Sint32 fl_ofst;
	Sint32 ret;
    
    ret = adxf_ChkPrmGfr(ptid, flid);
    
    if (ret < 0)
    {
        *dir = 0;
        
        *ofst = -1;
        *fnsct = -1;
        
        return ret;
    }

    for (info = adxf_ptinfo[ptid]; info->next != NULL; info = info->next) 
    {
        add_itbl = (ADXF_ADD_INFO*)&info->top;

        for (i = 0; i < info->nentry; i++) 
        {
            add_ftbl = &add_itbl[i];
            
            if (add_ftbl->flid == flid) 
            {
                strncpy(fname, (char*)info->fname, ADXF_FNAME_MAX);

                *dir = info->curdir; 
                
                *ofst = add_ftbl->ofst;
                *fnsct = add_ftbl->fnsct;
                
                return ret;
            }
        }
    }

    fl_ofst = *(Uint16*)&info->top;
    org_ftbl = (Uint16*)&info->top + 1;

    for (i = 0; i < flid; i++) 
    {
        fl_ofst += org_ftbl[i];
    }

    strncpy(fname, (char*)info->fname, ADXF_FNAME_MAX);

    *dir = info->curdir; 
    
    *ofst = fl_ofst;
    *fnsct = org_ftbl[flid];
    
    return ret;
}


