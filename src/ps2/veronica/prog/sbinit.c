#include "../../../ps2/veronica/prog/sbinit.h"
#include "../../../ps2/veronica/prog/gdlib.h"
#include "../../../ps2/veronica/prog/ps2_dummy.h"
#include "../../../ps2/veronica/prog/ps2_NaSystem.h"
#include "../../../ps2/veronica/prog/ps2_sg_maloc.h"
#include "../../../ps2/veronica/prog/ps2_sg_pad.h"
#include "../../../ps2/veronica/prog/ps2_sg_sybt.h"
#include "../../../ps2/veronica/prog/ps2_sg_syhw.h"
#include "../../../ps2/veronica/prog/ps2_sg_syrtc.h"

/* Native PC startup diagnostics; keep this decomp unit independent of PC headers. */
extern void pcOsStartupLog(const char* message);

unsigned char gMapleRecvBuf[1024 * 24 * 2 + 32];
unsigned char gMapleSendBuf[1024 * 24 * 2 + 32];

// 100% matching!
void sbInitSystem(Int mode, Int frame, Int count)
{
    pcOsStartupLog("sbInitSystem: before set_imask 15");
    set_imask(15);
    pcOsStartupLog("sbInitSystem: after set_imask 15");

    pcOsStartupLog("sbInitSystem: before syHwInit");
    syHwInit();
    pcOsStartupLog("sbInitSystem: after syHwInit");

    pcOsStartupLog("sbInitSystem: before syMallocInit");
    syMallocInit(HEAP_AREA, HEAP_SIZE);
    pcOsStartupLog("sbInitSystem: after syMallocInit");

    njSetTextureMemorySize(1310720);

    pcOsStartupLog("sbInitSystem: before njInitSystem");
    njInitSystem(mode, frame, count);
    pcOsStartupLog("sbInitSystem: after njInitSystem");

    pcOsStartupLog("sbInitSystem: before syHwInit2");
    syHwInit2();
    pcOsStartupLog("sbInitSystem: after syHwInit2");

    pcOsStartupLog("sbInitSystem: before pdInitPeripheral");
    pdInitPeripheral(PDD_PLOGIC_ACTIVE, &gMapleRecvBuf, &gMapleSendBuf);
    pcOsStartupLog("sbInitSystem: after pdInitPeripheral");

    pcOsStartupLog("sbInitSystem: before syRtcInit");
    syRtcInit();
    pcOsStartupLog("sbInitSystem: after syRtcInit");

    pcOsStartupLog("sbInitSystem: before set_imask 0");
    set_imask(0);
    pcOsStartupLog("sbInitSystem: after set_imask 0");

    pcOsStartupLog("sbInitSystem: before InitGdSystemEx");
    if (InitGdSystemEx(256) != 0)
    {
        pcOsStartupLog("sbInitSystem: InitGdSystemEx failed; before cleanup");
        sbExitSystem();
        syBtExit();
    }
    pcOsStartupLog("sbInitSystem: after InitGdSystemEx");
}

// 100% matching!
void sbExitSystem(void)
{ 
    ExitGdSystem(); 
    
    syRtcFinish(); 
    
    pdExitPeripheral(); 
    
    njExitSystem(); 
    
    syMallocFinish(); 
    syHwFinish(); 
    
    set_imask(15); 
} 
