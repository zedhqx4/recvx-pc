#include "../../../cri/mwlib/ee/lib/libadxe/dtx.h"

#include <stdio.h>
//#include <string.h>

#include <sce_pc.h>

Char8* volatile dtx_build = "\nDTX Ver.0.95 Build:Jan 26 2001 09:57:12\n";
Sint32 dtx_rpc_id = 0x7D000000;
Sint32 volatile dtx_proc_init_flag = 0;
DTX_OBJ dtx_clnt[8] = { 0 };
DTX_OBJ dtx_svr[8] = { 0 }; /* unused */
sceSifClientData dtx_cd = { 0 };
sceSifServeData dtx_sd = { 0 };
u_long128 dtx_svrbuf[16] = { 0 };
sceSifRpcFunc dtx_urpc_fn[64] = { 0 };
void *dtx_urpc_obj[64] = { 0 }; 
static Uint32 dtx_sbuf[64] __attribute__((aligned(64))); 
static Uint32 dtx_rbuf[64] __attribute__((aligned(64)));














Sint32 dtx_init_cnt = 0;




