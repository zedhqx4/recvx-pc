#include "../../../ps2/veronica/prog/njloop.h"

#include "../../../../pc/src/pc_os.h"

// 100% matching!
int main(int argc, char *argv[])
{
    /* Install diagnostics before the PS2 initialization path. */
    pcOsInstallDiagnostics();
    njUserInit();

    while (TRUE)
    {
        if (njUserMain() < NJD_USER_CONTINUE)
        {
            break;
        }

        njWaitVSync();
    }

    njUserExit();
    return 0;
}
