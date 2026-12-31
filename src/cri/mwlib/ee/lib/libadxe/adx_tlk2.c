#include "../../../cri/mwlib/ee/lib/libadxe/adx_tlk2.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_crs.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_errs.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_fs.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_stmc.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_tlk.h"
#include "../../../cri/mwlib/ee/lib/libadxe/lsc.h"

// 100% matching! 
void ADXT_StartAfs(ADXT adxt, Sint32 patid, Sint32 fid)
{
    Sint32 ofst;
	Sint32 nsct;
	static Sint8 fname[256];
	void *dir;
	Sint8 msg[16];

    if (0) {
        printf("\nADXT Ver.6.24 Build:Mar 14 2001 14:23:32\n");
    }

    ADXT_Stop(adxt);
    
    ADXCRS_Lock();
    
    if (ADXF_GetFnameRangeEx(patid, fid, (Char8*)fname, &dir, &ofst, &nsct) == 0) 
    {
        adxt->stm = ADXSTM_OpenFileRangeExRt(fname, dir, ofst, nsct, adxt->sjf);
        
        if (adxt->stm == NULL) 
        {
            ADXCRS_Unlock();
            
            ADXERR_ItoA2(patid, fid, msg, sizeof(msg));
            ADXERR_CallErrFunc2((const Sint8*)"E8101202 ADXT_StartAfs: can't open ", msg);
        } 
        else 
        {
            adxt_start_stm(adxt);
            
            adxt->lnkflg = 0;
        }
    }
    
    ADXCRS_Unlock();
}




