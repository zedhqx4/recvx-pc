#include "../../../cri/mwlib/ee/lib/libadxe/adx_amp.h"
#include "../../../cri/mwlib/ee/lib/libadxe/adx_crs.h"

//#include <string.h>

Sint32 adxsmp_init_cnt = 0;
ADX_AMP adxamp_obj[8] = { 0 };




// 100% matching!
void ADXAMP_Destroy(ADXAMP amp) 
{
    if (amp != NULL)
    {
        ADXCRS_Lock();
        
        memset(amp, 0, sizeof(ADX_AMP));
        
        ADXCRS_Unlock();
    }
}








// 100% matching!
void ADXAMP_SetSfreq(ADXAMP amp, Sint32 sfreq) 
{
    amp->sfreq = sfreq;
}





