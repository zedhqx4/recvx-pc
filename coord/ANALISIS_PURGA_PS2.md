# Analisis para la purga de codigo PS2 (solo lectura, sin cambios de codigo)

Fecha: 2026-12-11, rama `optimizacion` (0.9.292). Hecho por lectura y busquedas en el codigo; nada se compilo ni se probo en juego.
Lo que sigue esta separado en: verificado (con la busqueda que lo respalda), no verificado, y orden propuesto.

## 1. Scratchpad (0x70000000)

**Verificado**
- `pcOsAllocScratchpad()` (pc/src/pc_os_win32.c) reserva 16 KB en 0x70000000 y `pcVideoInit` (pc/src/pc_platform.c ~756-768) solo comprueba que el puntero no sea NULL: la variable `spr` no se usa en ningun otro sitio.
- `SPR_ADDR` (include/ps2/veronica/prog/macros.h:27) esta definida y no la usa nadie en todo el arbol.
- Busqueda de constantes `0x70xxxxxx` en src/include/pc: solo aparecen
  - `en19.c:422`: `fwP->status |= 0x70000000` (mascara de banderas de un campo de estado, no una direccion);
  - `ps2_dummy.c:1795` y `:1811`: `shadow_head`/`shadow_tail` (primera palabra `0x70000003`/`0x70000002`). Son tablas `static const` que ya no se leen: `Ps2ShadowMain0/1` solo usan `pcRendererSetBlend2` y los comentarios describen su contenido (ZBUF_2, ALPHA_2). Son datos muertos.
- `ps2_dummy.c:487` ya dice que la ruta 2D nativa no usa "GIF tag, scratchpad DMA, GS register write" y `coord/reports/G3.md` marca la semantica fisica del EE como muerta en PC.
- No hay referencias a `sceDma*`, `DmaChan`, `sceVif*`, `sceGif*` en el codigo del juego. `FlushCache`/`SyncDCache` existen como funciones vacias en `pc_kernel.c:1057-1060` (se llaman en adxwrap.c, system.c, ps2_sg_sd.c, dtr.c, dtx.c).

**Por que importa:** esa reserva es la causa del error fatal de `libusb-1.0.dll` sobre 0x70000000 (0.9.292 lo parcha con reintentos). Si el scratchpad no se usa, quitarlo elimina la clase de error completa.

**No verificado**
- Que ninguna ruta lea/escriba esa direccion con una aritmetica que mi busqueda no vea (punteros calculados en tiempo de ejecucion). Falta una prueba real: arrancar y jugar un rato con la reserva desactivada.
- Si algun codigo del juego toma una direccion de tipo SPR de un campo de datos de los modelos.

**Plan propuesto (en este orden)**
1. Hacer la reserva no fatal: si falla, solo log. Probar una sesion normal. Si no pasa nada, 
2. Borrar: `pcOsAllocScratchpad`, `pcOsRelaunchSelf`, el bloque en `pcVideoInit`, `SPR_ADDR`, el texto fatal y `shadow_head`/`shadow_tail`.

## 2. Estructura del codigo PS2

- `TARGET_PC`: solo 4 usos; no hay bloques `#if 0` ni ensamblador en linea en el codigo del juego. Las ramas PS2 ya se retiraron: lo que queda por purgar es por funcion o archivo, no por `#ifdef`.
- `src/sce/ee/lib/crt0.s` (125 lineas): no entra en la compilacion (el build solo toma `*.c`). Candidato a borrar.
- `vsm/ps2_vu0.vsm` y `vsm/ps2_vu1.vsm`: microcodigo VU de referencia. El port lo reescribio en C (pc/src/vu). Se conservan como referencia de validacion; no se compilan.
- `ps2_Vu1Scissor2.c` se excluye de la lista de fuentes porque otro archivo lo incluye; `gcc_wrapper.c` (helpers de coma flotante del EE) tambien se excluye. No son codigo muerto del todo.
- `ps2_Vu1Strip.c` (916 lineas): sus funciones auxiliares tienen llamadas externas, asi que esta en uso.

## 3. API del SDK de PS2 que el juego aun llama (frontera del port)

Conteo de llamadas en el codigo del juego (aprox.): `sceMcSync` 17, `sceVu0*` (matematica de vectores) ~40, `sceSif*` ~20, `scePad*` ~25, `sceMc*` ~12, `sceCd*` ~9, `sceSSyn_SetOutputMode` 2.
- Esas llamadas las implementan `pc_mc.c`, `pc_cdvd.c`, `pc_iop*.c`, `pc_sce_misc.c`. No se pueden quitar sin tocar los sitios de llamada.
- `sceVu0*` es matematica simple: se podria sustituir por funciones C propias, pero es cosmetico.
- Declaradas y sin llamadas fuera de su declaracion (corregido: `sceSdRemoteInit` SI se llama, en ps2_sg_sd.c:183, y se queda): `scePadEnd`, `scePadExitPressMode`, `scePadInfoAct`, `sceVu0FTOI4Vector`, `sceVu0ITOF4Vector`. Candidatas a quitar (riesgo bajo).

## 4. Lo que no se analizo

- Codigo muerto dentro de los 153 archivos de `src/ps2/veronica/prog` (hay logica real del juego; requiere un grafo de llamadas).
- La emulacion del IOP/SPU (`pc_iop_tsnddrv.c`, 1604 lineas) y las bibliotecas CRI.
- Tipos y structs de GS en `types.h` (`sceGsTex0`, `sceGsTex1`) que aun se usan en las cabeceras de texturas TIM2.
- Cuanto se podria quitar de `pc_renderer.c` (2753 lineas) y `pc_platform.c` (2062).

## 5. Orden sugerido

1. Scratchpad (seccion 1), por ser la causa de un error real.
2. Datos y archivos muertos seguros: `shadow_head`/`shadow_tail`, `crt0.s`, los 6 stubs sin uso.
3. Un grafo de llamadas del codigo del juego para ver funciones sin referencias, antes de borrar nada mas.

## 6. Estado (rama `limpieza-ps2`, 0.9.293)

Hecho en la rama, sin probar en juego ni compilar en MSVC:
- Quitada la reserva del scratchpad (`pcOsAllocScratchpad`, `pcOsRelaunchSelf`, el bloque en `pcVideoInit`, el texto fatal) y la macro `SPR_ADDR`.
- Quitadas `shadow_head`/`shadow_tail` de ps2_dummy.c y `src/sce/ee/lib/crt0.s`.
- Quitados 5 stubs sin llamadas: `scePadEnd`, `scePadExitPressMode`, `scePadInfoAct`, `sceVu0FTOI4Vector`, `sceVu0ITOF4Vector`.
Criterio para fusionar: arranca, se juega una sesion con salas, videos y menus sin fallos, y el log no muestra errores nuevos.

## 7. Escaner de datos del juego

`pc/tools/scan_spr.py <carpeta|archivo>...` busca palabras de 32 bits alineadas entre 0x70000000 y 0x70003FFF en los archivos extraidos del juego y las lista por archivo, con una marca TAG si parecen la mitad alta de una etiqueta DMA. Probado solo con archivos sinteticos (50 MB en ~1 s; en datos aleatorios salen ~1 coincidencia por MB y 0 marcas TAG). No descomprime nada: las salas `.rdx` y lo empaquetado dentro de los `.AFS` no se ven; ahi la prueba real es el log de fallos de la rama.

## 8. Resultado del escaner sobre los datos del juego (2026-12-11)

Salida: 88 archivos, 77 con coincidencias (lista del usuario, `listascratchpadquizas.txt`). Lectura de las coincidencias; es una interpretacion por contexto, no una prueba:
- **SYSTEM.AFS, SYSEFF.ALD, ITEM1/2.AFS**: el contexto son bytes como `77 77 00 00 ... 70 77` y repeticiones cada 0x200: datos de imagen de 4 bits (indices de paleta 0x0/0x7). No son direcciones.
- **RDX_LNK.AFS, BGM/VOICE/MULTSPQ.AFS, MPG/PSS, IRX**: bytes de alta entropia (datos comprimidos, audio, video) con el rango por casualidad.
- **SLUS_201.84** (el ejecutable de PS2): la palabra `0x700014A9` y parecidas son instrucciones MMI del R5900 (opcode 0x1C, byte alto 0x70), no direcciones. El port se compila desde el fuente C y no usa ese ELF.
- Las marcas TAG (95 en el log por el tope de 20 lineas por archivo) son falsos positivos del heuristico: ej. ITEM1.AFS +0x9EE39C es la secuencia `0b000050 0b000060 0b000070`.
No aparece ninguna referencia real al scratchpad en datos legibles. Limites: lo que viene comprimido (salas .rdx) no se pudo ver; el criterio TAG es debil. La prueba que falta es jugar la rama limpieza-ps2.

## 9. Tanda 2 y 3 de la purga (rama limpieza-ps2, 0.9.294)

**Tanda 2, archivos que no se compilan ni se incluyen** (verificado por nombre en todo `#include`, y la lista de fuentes del build): `src/JPN`, `src/users`, `src/cri/ps2` (marcadores `{}` de la decompilacion del IOP), `src/{atick,putsts,sdd_com,tq,tsnddrv}.c`, `src/ps2/veronica/prog/gcc_wrapper.c` (+ su exclusion en `pc/tools/common.py`). 28 archivos.

**Tanda 3, shims del SDK sin ninguna llamada** (criterio: el nombre solo aparece en su definicion y en su prototipo, sin comentarios) en la capa del port: 39 funciones y 31 prototipos. `pc_adx_rna.c` (ADXRNA_Start/Stop/GetStat/SetStartSmpl/ClearBuf), `pc_cdvd.c` (pcCdLoadFile, sceCdMmode/Standby/GetDiskType/StRead/StStop/StSeek/StPause/StResume), `pc_iop.c` (sceSifInitRpc/RebootIop/SyncIop/InitIopHeap/LoadModule/FreeIopHeap/CheckStatRpc, sceFsReset), `pc_kernel.c` (TerminateThread, RotateThreadReadyQueue, WakeupThread, DeleteSema, ReferSemaStatus, Release/iReleaseAlarm, RemoveIntcHandler, DIntr, EIntr, iSyncDCache, iInvalidDCache), `pc_mc.c` (sceMcDelete), `pc_system.c` (Ps2LoadModule, Snd_init, Cd_init, Card_init).
Comprobacion: `gcc -fsyntax-only` sobre cada archivo da el mismo numero de errores que antes (los errores previos vienen de los stubs de SDL locales) y no aparecen avisos nuevos de funcion o variable sin usar. Sin compilar en MSVC.

**Pendiente (no tocado, no se puede comprobar aqui):** ~190 funciones sin llamadas en el codigo del juego y en `libadxe` (la mayoria API de la biblioteca CRI: adx_tlk 35, adx_bsc 16, adx_amp 13, lsc 13, sjr_clt 13, adx_sjd 11, adx_stmc 10...), y en el juego `pdVibMx*`, `UncAddr`, `DisplayOptionPlateLevel0-3`, `ExecuteMemoryCardStandby`, etc. Son codigo compilado del juego: borrarlos sin MSVC es arriesgado; mejor tras confirmar que el build de esta rama pasa.

## 10. Purga del segundo grupo (rama purga-2, 0.9.296)

Se borraron **218 funciones** sin llamadas (y sus prototipos) de los .c del juego y de libadxe, en 5 pasadas hasta punto fijo (177 + 28 + 8 + 5, mas las que solo usaban las ya borradas). 4254 lineas menos en 52 archivos.

Criterio: el nombre solo aparece en su definicion y en prototipos de nivel superior, contando todo el codigo del repo (.c, .h, .s, .py, .json, sin comentarios, sin config/ ni docs). Excluidas a proposito: `pcGameProfile*` de game.c (ganchos de medicion de subidas de texturas para la investigacion de rendimiento). Archivos: casi todo libadxe (adx_tlk 36, cri_cvfs 20, sjr_clt 13, lsc 13, adx_fs 13, adx_amp 13...), mas `UncAddr` (ps2_loadtim2.c) y `Pad_init` (ps2_sg_pad.c).

Comprobado: ningun nombre borrado aparece ya en el repo; llaves y parentesis balanceados en los 52 archivos; las guardas de los encabezados siguen; el diff no quita ninguna linea de preprocesador. No se pudo compilar nada localmente (gcc falla igual antes y despues por falta de cabeceras del SDK), asi que la prueba real es el CI: un nombre referenciado de forma que mi busqueda no ve (pegado de tokens, por ejemplo) saldria como error de enlace.

Primer intento descartado: el script quitaba tambien lineas #include/#ifndef pegadas encima de un prototipo; se detecto por el diff y se repitio desde cero con el inicio de sentencia corregido.

Lista completa: coord/purga2_funciones.txt
