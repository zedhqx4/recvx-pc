#include "../../../cri/mwlib/ee/lib/libadxe/sjx.h"
#include "../../../cri/mwlib/ee/lib/libadxe/dtx.h"

#include <stdio.h>
//#include <string.h>

Char8* volatile sjx_build = "\nSJX Ver 1.00 Build:Jan 26 2001 09:59:55\n";
Sint32 sjx_init_cnt = 0;
void *sjx_eewk = NULL;
void *sjx_iopwk = NULL;
SJX_OBJ sjx_obj[16] = { 0 };
DTX sjx_dtx = NULL;
Sint32 sjx_wklen = 0;
Sint8 sjx_ee_work[2256] = { 0 };








