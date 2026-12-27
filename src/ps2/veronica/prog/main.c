#include <stdio.h>
//#include <string.h>

// EE library
#include <sce_pc.h>

#include "../../../ps2/veronica/prog/override_katana.h"
// KATANA library
#include <ninja.h>
#include <../../../ps2/veronica/prog/katana_extra.h>

#include "../../../ps2/veronica/prog/types.h"
#include "../../../ps2/veronica/prog/enums.h"
#include "../../../ps2/veronica/prog/macros.h"

#include "../../../ps2/veronica/prog/main.h"
#include "../../../ps2/veronica/prog/backup.h"
#include "../../../ps2/veronica/prog/expand.h"
#include "../../../ps2/veronica/prog/fileview.h"
#include "../../../ps2/veronica/prog/flag.h"
#include "../../../ps2/veronica/prog/njplus.h"
#include "../../../ps2/veronica/prog/ps2_dummy.h"
#include "../../../ps2/veronica/prog/ps2_pxlconv.h"
#include "../../../ps2/veronica/prog/ps2_sg_maloc.h"
#include "../../../ps2/veronica/prog/ps2_sg_sybt.h"
#include "../../../ps2/veronica/prog/sbinit.h"
#include "../../../ps2/veronica/prog/sdfunc.h"
#include "../../../ps2/veronica/prog/sync.h"
#include "../../../ps2/veronica/prog/system.h"

#include "../../../../pc/src/pc_os.h"

typedef void(*bhSysTaskJumpTab_proc)();

NJS_TEXMEMLIST tbuf[256];
NJS_VIEW view;
HWS_WORK hwsp;
SYS_WORK sysp;
ROM_WORK romp;
CAM_WORK cam;
BH_PWORK ply;
BH_PWORK ene[128];
O_WRK eff[512];
unsigned char* freemem;
unsigned char* keepmem;
unsigned char* njpmemp __attribute__((aligned(64)));
unsigned char* vwbmemp;
unsigned char* vebmemp;
/* unused below:
char BIO_CURRENT[64];
unsigned char* fsize;*/

NJS_MATRIX* cmat = &crmat;
float BHD_ASPECT_X = 1.174f;
float BHD_ASPECT_Y = 1.0f;
int pd_port = -1;
HWS_WORK* hws = &hwsp;
SYS_WORK* sys = &sysp;
ROM_WORK* rom = &romp;
BH_PWORK* plp = &ply;
bhSysTaskJumpTab_proc bhSysTaskJumpTab[23] = 
{
    bhSysCallInit,
    bhSysCallWarning,
    bhSysCallIpl,
    bhSysCallFirstmovie,
    bhSysCallTitle,
    bhSysCallOpening,
    bhSysCallPad,
    bhSysCallGame,
    bhSysCallEvent, 
    bhSysCallItemselect, 
    bhSysCallMap,
    bhSysCallDoordemo,
    bhSysCallMovie,
    bhSysCallEnding,
    bhSysCallGameover,
    bhSysCallTypewriter,
    bhSysCallOption,
    bhSysCallCompEvent,
    bhSysCallDiscChange,
    bhSysCallSoundMuseum,
    bhSysCallMonitor,
    bhSysCallSndMonitor,
    bhSysCallScreenSaver
};

// 100% matching!
void njUserInit(void)
{
    pcOsStartupLog("njUserInit: entered");
    switch (syCblCheck())
    {              
    case 1:
        hws->mode = 0x31; 
        
        hws->frame = 0; 
        
        hws->count = 2; 
        break; 
    case 2:
        hws->mode = 0x60076; 
        
        hws->frame = 0; 
        
        hws->count = 1; 
        break; 
    default:
        hws->mode = 0x34; 
        
        hws->frame = 0; 
        
        hws->count = 1; 
    }
    
    hws->vtx_opq_a = 0xFFF70000; 
    hws->vtx_opq_b = 32768; 
    
    hws->vtx_trs_a = 327680; 
    hws->vtx_trs_b = 32768; 
    
    hws->vtx_punch = 32512; 
    
    hws->vtx_total = bhCalcVtxBuffer(327680, 32768, 0xFFF70000); 
    
    pcOsStartupLog("njUserInit: before InitFirstSofdec");
    InitFirstSofdec();
    pcOsStartupLog("njUserInit: after InitFirstSofdec");

    njSetBorderColor(0x00000000);
    
    pcOsStartupLog("njUserInit: before sbInitSystem");
    sbInitSystem(hws->mode, hws->frame, hws->count);
    pcOsStartupLog("njUserInit: after sbInitSystem");

    pcOsStartupLog("njUserInit: before pdSetMode");
    pdSetMode(0);
    pcOsStartupLog("njUserInit: after pdSetMode"); 
    
    pcOsStartupLog("njUserInit: before npSetMemory");
    npSetMemory((unsigned char*)sys, sizeof(SYS_WORK), 0);
    pcOsStartupLog("njUserInit: after npSetMemory"); 
    
    sys->ss_flg = 0x30000; 
   
    pcOsStartupLog("njUserInit: before main 12.8MB syMalloc");
    freemem = syMalloc(12845056);
    pcOsStartupLog((freemem != NULL) ? "njUserInit: main syMalloc succeeded" : "njUserInit: main syMalloc FAILED");
    if (freemem == NULL)
    {
        pcOsStartupLog("njUserInit: cannot continue without main memory block");
        return;
    } 
    
    pcOsStartupLog("njUserInit: before main memory pointer layout");
    njpmemp = freemem + (12255232 - hws->vtx_total); 
    
    Ps2_PXLCONV = njpmemp + 4294639616;
    
    vwbmemp = freemem + (12517376 - hws->vtx_total); 
    vebmemp = freemem + (12845056 - hws->vtx_total);
    pcOsStartupLog("njUserInit: after main memory pointer layout"); 
    
    pcOsStartupLog("njUserInit: before njInitTextureBuffer");
    njInitTextureBuffer((signed char*)vwbmemp, 327680);
    pcOsStartupLog("njUserInit: after njInitTextureBuffer");
    
    pcOsStartupLog("njUserInit: before njSetVertexBuffer");
    njSetVertexBuffer((unsigned int*)vebmemp, hws->vtx_total);
    pcOsStartupLog("njUserInit: after njSetVertexBuffer"); 

    pcOsStartupLog("njUserInit: before njInitVertexBuffer");
    njInitVertexBuffer(hws->vtx_opq_a, hws->vtx_opq_b, hws->vtx_trs_a, hws->vtx_trs_b, hws->vtx_punch);
    pcOsStartupLog("njUserInit: after njInitVertexBuffer");
    pcOsStartupLog("njUserInit: before njInit3D");
    njInit3D((NJS_VERTEX_BUF*)vwbmemp, 8192);
    pcOsStartupLog("njUserInit: after njInit3D"); 
    pcOsStartupLog("njUserInit: before njInitMatrix");
    njInitMatrix((NJS_MATRIX*)&mbuf, 128, 0);
    pcOsStartupLog("njUserInit: after njInitMatrix");
    pcOsStartupLog("njUserInit: before njInitPrint");
    njInitPrint(NULL, 0, 0);
    pcOsStartupLog("njUserInit: after njInitPrint"); 
    
    njPolygonCullingMode(0);
    
    njTextureShadingMode(2);
    
    njInitView(&view);
    
    pcOsStartupLog("njUserInit: before njSetView");
    njSetView(&view);
    pcOsStartupLog("njUserInit: after njSetView"); 
    
    njGetMatrix(&crmat); 
    
    pcOsStartupLog("njUserInit: before npPlusInit");
    npPlusInit();
    pcOsStartupLog("njUserInit: after npPlusInit"); 
    
    pcOsStartupLog("njUserInit: before njInitTexture");
    njInitTexture(tbuf, 256);
    pcOsStartupLog("njUserInit: after njInitTexture");

    njSetPaletteMode(2); 
    
    njPrintSize(13); 
    
    njSetAspect(BHD_ASPECT_X, BHD_ASPECT_Y); 
    
    njClipZ(-2.0f, -20000.0f); 
    
    njSetBackColor(0x00000000, 0x00000000, 0x00000000); 
    
    sys->ss_flg = 0;
    sys->tk_flg = 0x1; 

    BupInit(); 
  
    pcOsStartupLog("njUserInit: before InitSoundProgram");
    InitSoundProgram(0);
    pcOsStartupLog("njUserInit: after InitSoundProgram");
    pcOsStartupLog("njUserInit: before Init_Expand");
    Init_Expand();
    pcOsStartupLog("njUserInit: completed");
}

// 100% matching!
Sint32 njUserMain(void) 
{ 
    int i; 

    Ps2_sys_cnt++; 
  
    for (i = 0; i < 23; i++) 
    { 
        if (((sys->tk_flg & (1 << i))) && (!(sys->ts_flg & (1 << i)))) 
        { 
            bhSysTaskJumpTab[i](); 
        } 
    } 
    
    PS2_jikken(); 
    
    bhCheckSoftReset(); 
    
    return 0; 
} 

// 100% matching!
void njUserExit(void)
{ 
    ExitSoundProgram();
    
    BupExit(); 
    
    njExitTexture();
    njExitPrint(); 
    
    sbExitSystem(); 
    
    syBtExit(); 
} 
