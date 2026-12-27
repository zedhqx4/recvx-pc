/* PC port: startup code of ps2_dummy.c (Ps2Init and friends). Everything that is not about
 * PS2 hardware/IOP setup is kept as in the original. */
#include "../../include/ps2/veronica/prog/ps2_NaSystem.h"
#include "../../include/ps2/veronica/prog/ps2_dummy.h"
#include "../../include/ps2/veronica/prog/ps2_loadtim2.h"
#include "../../include/ps2/veronica/prog/ps2_NaTextureFunction.h"
#include "../../include/ps2/veronica/prog/main.h"
#include "../../include/ps2/veronica/prog/adv.h"

#include "pc_platform.h"
#include "pc_os.h"
#include "pc_renderer.h"

extern unsigned char Ps2_tex_mem[10485760];

void _builtin_set_imask(int mask)
{
}

void Ps2Init()
{
    Ps2_tex_buff = &Ps2_tex_mem;
    pcOsStartupLog("Ps2Init: before pcVideoInit");
    pcVideoInit();
    pcOsStartupLog("Ps2Init: native renderer ready");

    pcOsStartupLog("Ps2Init: before pcCdOpen");
    pcCdOpen();
    pcOsStartupLog("Ps2Init: after pcCdOpen");

    pcOsStartupLog("Ps2Init: before Ps2SetVSyncCounter");
    Ps2SetVSyncCounter();
    pcOsStartupLog("Ps2Init: after Ps2SetVSyncCounter");
    Ps2InitFunc();
    pcOsStartupLog("Ps2Init: after Ps2InitFunc");

    pcOsStartupLog("Ps2Init: before pcRendererSetClearColor");
    pcRendererSetClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    pcOsStartupLog("Ps2Init: after pcRendererSetClearColor");

    pcOsStartupLog("Ps2Init: before pcRendererSetScissor");
    pcRendererSetScissor(0, 0, 0, 0, 0);
    pcOsStartupLog("Ps2Init: after pcRendererSetScissor");

    /* state initialised by the original Ps2Init that the native-renderer rewrite dropped */
    pcOsStartupLog("Ps2Init: before Ps2InitTexCache");
    Ps2InitTexCache();
    pcOsStartupLog("Ps2Init: after Ps2InitTexCache");

    pcOsStartupLog("Ps2Init: before njColorBlendingMode 0");
    njColorBlendingMode(0, 8);
    pcOsStartupLog("Ps2Init: after njColorBlendingMode 0");
    pcOsStartupLog("Ps2Init: before njColorBlendingMode 1");
    njColorBlendingMode(1, 6);
    pcOsStartupLog("Ps2Init: after njColorBlendingMode 1");

    pcOsStartupLog("Ps2Init: before njUserClipping");
    njUserClipping(0, NULL);
    pcOsStartupLog("Ps2Init: after njUserClipping");

    pcOsStartupLog("Ps2Init: before _Make_SinTable");
    _Make_SinTable();
    pcOsStartupLog("Ps2Init: after _Make_SinTable");
}

void PS2_jikken()
{
    pdGetPeripheral(PDD_PORT_A0);

    Ps2SwapDBuff();
}

/* debug: one line of game state for the periodic log */
void pcGameStateLog(void)
{
    extern SYS_WORK* sys;

    pcLog("state tk %06x ts %06x gm %08x st %08x stg %d rom %d gm_mode %d", sys->tk_flg, sys->ts_flg, sys->gm_flg,
          sys->st_flg, sys->stg_no, sys->rom_no, sys->gm_mode);
    {
        extern ADV_WORK AdvWork;
        pcLog("adv: mode %d next %d active %d fadeType %d fadeRate %.3f fadeSpeed %.4f count %d timer %.1f",
              AdvWork.Mode, AdvWork.NextMode, (int)AdvWork.Active, (int)AdvWork.FadeType, AdvWork.FadeRate,
              AdvWork.FadeSpeed, (int)AdvWork.Count, AdvWork.Timer);
    }
}

/* debug: nonzero while the title screen task is running */
int pcGameInTitle(void)
{
    extern SYS_WORK* sys;

    return ((sys->tk_flg & ~sys->ts_flg) & (1 << 3)) != 0;
}

/* Estado de salud del jugador actual, el mismo que muestra el electrocardiograma del HUD
 * (sub1.c): 0 Fine (hp >= 120), 1 Caution amarillo (>= 60), 2 Caution naranja (>= 30),
 * 3 Danger, 4 Poison (stflg 0x280000, tiene prioridad). La vida maxima del juego es 160.
 * -1 si el juego no esta en modo JUGANDO: titulo, menus de arranque, cargas entre salas y
 * DEMO PLAY. "Jugando" = estan activas todas las tareas de juego (tk_flg 0x73DFC0, lo que pone
 * system.c al empezar la partida), gm_flg tiene el bit 2 que pone room.c al montar la sala, y
 * NO es una demostracion. DEMO PLAY usa el mismo tk_flg que una partida real, pero system.c
 * (bhSysCallFirstmovie, caso 1) activa ss_flg 0x400000 y pad.c lee entonces la tabla de pad
 * grabada (pdm_pd) en vez del mando, asi que ese bit lo distingue. Lo usa gamepad_led. */
int pcGamePlayerHudState(void)
{
    extern SYS_WORK* sys;

    if ((sys == NULL) || (plp == NULL) || ((sys->tk_flg & 0x73DFC0) != 0x73DFC0) || ((sys->gm_flg & 0x2) == 0) ||
        ((sys->ss_flg & 0x400000) != 0))
    {
        return -1;
    }
    if ((plp->stflg & 0x280000) != 0)
    {
        return 4;
    }
    if (plp->hp >= 120)
    {
        return 0;
    }
    if (plp->hp >= 60)
    {
        return 1;
    }
    return (plp->hp >= 30) ? 2 : 3;
}

/* debug: nonzero while the status screen (item select task) is running */
int pcGameInStatusScreen(void)
{
    extern SYS_WORK* sys;

    return ((sys->tk_flg & ~sys->ts_flg) & (1 << 9)) != 0;
}
