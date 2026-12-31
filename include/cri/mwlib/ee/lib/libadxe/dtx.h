#ifndef _DTX_H_
#define _DTX_H_

#include <../../../recvx-decomp-cri/cri/mwlib/ee/include/cri_xpt.h>
#include <../../../recvx-decomp-cri/cri/mwlib/include/sj.h>
#include <sce_pc.h>

// TODO: move this define somewhere else
#define UNCBASE 0x20000000

// TODO: use this
typedef enum
{
	DTX_FNO_INIT = 0,
	DTX_FNO_FINISH = 1,
	DTX_FNO_CREATE = 2,
	DTX_FNO_DESTROY = 3
} DTX_RPCFNO;

typedef struct 
{
	Sint32 ftlen;
	Sint32 dtlen;
	Sint32 rsv2;
	Sint32 rsv3;
	Sint32 rsv4;
	Sint32 rsv5;
	Sint32 rsv6;
	Sint32 rsv7;
	Sint32 rsv8;
	Sint32 rsv9;
	Sint32 rsv10;
	Sint32 rsv11;
	Sint32 rsv12;
	Sint32 rsv13;
	Sint32 rsv14;
	Sint32 ticket_no;
} DTX_FOOTER;

typedef void (*DTX_RCVCBF)(void *obj, void *dt, Sint32 dtlen);
typedef void (*DTX_SNDCBF)(void *obj, void *dt, Sint32 dtlen);

typedef struct dtx_obj 
{ 
	Sint8 used;
	Sint8 wait_flag;
	Sint8 send_flag;
	Sint8 rsv;
	struct dtx_obj *dtxsvr;
	Sint32 ticket_no;
	Sint8 *dt;
	Sint32 dtlen;
	DTX_FOOTER *ftr;
	Sint8 *trdt;
	Sint32 trlen;
	DTX_RCVCBF rcvcbf;
	void *rcvcbo;
	DTX_SNDCBF sndcbf;
	void *sndcbo;
	sceSifDmaData dma;
	Sint32 dma_id;
} DTX_OBJ;
typedef DTX_OBJ *DTX;


#endif
