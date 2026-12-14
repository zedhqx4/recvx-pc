#ifndef _ADX_AMP_H_
#define _ADX_AMP_H_

#include <../../../recvx-decomp-cri/cri/mwlib/ee/include/cri_xpt.h>
#include <../../../recvx-decomp-cri/cri/mwlib/include/sj.h>

typedef struct 
{ 
	Sint32 val;
	Sint32 time;
	Sint32 tunit;
	Sint32 frmlen;
} ADXAMP_VAL;

typedef struct 
{ 
	Sint8 used;
	Sint8 stat;
	Sint8 maxnch;
	Sint8 rsrv;
	SJ sji[2];
	SJ sjo[2];
	Sint32 total_exsmpl[2];
	Sint32 nch;
	Sint32 sfreq;
	Float32 frm_len;
	Float32 frm_prd;
	Sint32 frm_no;
} ADX_AMP;
typedef ADX_AMP *ADXAMP;

void ADXAMP_Destroy(ADXAMP amp);
void ADXAMP_SetSfreq(ADXAMP amp, Sint32 sfreq);

#endif
