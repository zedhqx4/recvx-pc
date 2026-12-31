# Registro de avance (lo mantiene Claude; leer esto primero al retomar)

> Tema activo: UVs de la interfaz 2D -> leer `coord/UIUV.md` (estado, hechos, plan). Ultimo codigo: 0.9.222.

Ultima actualizacion: 0.9.201 (sin probar). Base validada: 0.9.199. Hecho G4 pasos 5,6 + Ps2AddPrim/Ps2AddOT. Pendiente G4: Ps2_tp_tag/Ps2InitPS2_GS_SAVE tags, setImageTag (dudoso), pasos 1-4 (tipar PRIM/ALPHA/estados), 7.
Milestones: `milestone/0.9.181` (ultimo bueno), `0.9.180`, `0.9.171`... El hook "unpushed commits" es falso: comprobar con `git ls-remote origin optimizacion`.

## Hecho (resumen)
- 3d completo: pcVu0 eliminado; scissor/clip/color VU1 en C plano con estado propio (0.9.175-0.9.180).
- G1/G2/G3 de GPT integrados (coord/TASKS.md). Ramas PS2 retiradas (0.9.181, -6412 lineas).

## En curso (orden de trabajo acordado con el usuario)
1. Interruptores INI: HECHOS 0.9.183-0.9.191 (gl_shadow, gl_batch, rtt_blit_draw, tex_frame_memo, vu_trunc, gs_int, ui_snap_uv, ui_uv_crop_debug borrado, RECVX_CV_VN_BATCH). gpu_vertex HECHO 0.9.192 (solo se quita el interruptor; la conversion CPU sigue para sprites). Se quedan: rtt_gpu_copy, render_texture_scale, movies_hd, scale/vsync/etc (ajustes de usuario). Las claves vu0_native/floating_color/depth_float/vu1_color_native/ui_graphics_debug del INI del usuario ya no existen en el codigo.
2. Shims `sceGs*`/`sceDma*`/headers EE sin llamadores.
Cada paso: commit propio, version sube 1, notas en claude_notes.md, push, milestone si es riesgoso.

## Reglas
- Sin parches; referencia hasta validar; un commit por cambio revertible; no builds de diagnostico sueltos.
- Cambios sin efecto visual: validar con preprocesado (pc/tools/check_pp_equal.py) o harness gcc; los que tocan codigo vivo, harness o log del usuario.

## Registro cronologico
- 0.9.182 (2026-11-21): paso 2 parte 1 hecha: borrados 6 shims sin llamadores (ver claude_notes.md). Quedan con llamadores: sceGsSyncPath, Set/ExecLoadImage, sceDmaSend/Sync (ps2_dummy.c 3559-3572, evaluar si esas rutas son codigo muerto). Siguiente: paso 1 (INI) - pedir recvx.ini al usuario.
- 0.9.183-0.9.191 (2026-11-21): colapsados 8 interruptores INI + 1 env (un commit y version cada uno; detalle en claude_notes.md). Con el INI del usuario el comportamiento debe ser identico. Riesgo mayor: 0.9.188 (GLSL sin compilar aqui). Si algo falla, revertir ese commit.
- 0.9.192: gpu_vertex colapsado. Siguientes: rtt_gpu_copy (respaldo), revisar sprites->GPU para poder borrar la conversion CPU, luego G3 pasos 3-7.
- 0.9.192 validada por el usuario (2026-11-21). milestone/0.9.192.
- 2026-11-21: G3 paso 3 delegado a GPT como G4 (coord/TASKS.md, solo analisis -> coord/reports/G4.md). Al volver: `git fetch origin optimizacion-gpt:refs/remotes/origin/optimizacion-gpt`, leer G4.md, corregir, y ejecutar los pasos propuestos uno por uno.
- 0.9.193-0.9.196 (2026-11-21): G4 paso 5 (colas muertas + funciones huerfanas, ~-1700 lineas) hecho; sin validar por usuario ni CI. Siguiente segun G4.md: pasos de retirada de macros GIF (clases A/B/C), ver coord/reports/G4.md (rama origin/optimizacion-gpt).
- 0.9.197 validada (2026-11-21): CI ok tras restaurar Ps2BitCount; log sin errores. milestone/0.9.197. Siguiente: pasos de retirada de macros GIF segun coord/reports/G4.md (rama origin/optimizacion-gpt), clases A->B->C, con comprobacion de definiciones antes/despues en cada borrado.
- 0.9.200-0.9.201 (2026-11-21): Ps2AddPrim->Ps2AddPrim2D (clip_3d_on era constante 0), OT antiguo borrado. Probar CI + juego. Siguiente: tipar PRIM (G4 paso 1) con harness 2048 valores.
- 0.9.202 ok (usuario: funciona bien).
- 0.9.203-0.9.204 ok (usuario: funciona bien). G4 pasos 1,3,5,6 hechos. Quedan G4 2 (TEX0/CLAMP/TEST/ZBUF estado de textura/profundidad tipado), 4 (PC_GIF/ps2_MovieFunc paquete), 7.
- 0.9.208-0.9.209 ok (usuario: todo bien en 0.9.209).
- 0.9.211: borrados Ps2Vu*ProgSend, sceDma*, LoadImage (sin llamadores). Siguiente: reemplazar StoreImage por API tipada de captura, luego sceGsSyncV/SyncPath y poda de macros GS.
- 0.9.211 validada (log sin errores). 0.9.212: StoreImage -> pcTextureCaptureScreen (toca ruta viva: render textures; validar visualmente). Siguiente: sceGsSyncV/SyncPath, poda macros GS.
- 0.9.212 validada (log limpio, GPU-only capture 4x).
- 0.9.213: borrado pc_libgraph.c (shims inertes SyncPath etc). Siguiente: sceGsSyncV/Callback -> API vsync neutra; poda macros GS de headers.
- 0.9.213 validada (log limpio).
- 0.9.214: sceGsSyncV/Callback -> pcKernelWaitVblank/SetVblankCallback. Siguiente: poda de macros/tipos GS en libgraph.h, types.h, macros.h, sce_pc.h (sceGsDBuffDc sin uso etc).
- 0.9.214 validada (log limpio, 32k lineas). Siguiente: poda macros GS (types.h, macros.h, libgraph.h, sce_pc.h).
- 0.9.215: borrado libgraph.h; podados types.h/macros.h/sce_pc.h (macros GS/DMA/VIF/CD sin uso). Siguiente: Ps2ClearOT (15 llamadas), headers EE (eekernel/eeregs/libdma...), opcional renombrar sceVu0* tipos.
- 0.9.215 validada (log limpio).
- 0.9.216: Ps2ClearOT borrada. Siguiente: headers EE (eekernel/eeregs/libdma/...), opcional tipos sceVu0*.
- 0.9.216 validada (log limpio).
- 0.9.217: 21 headers EE de pega borrados (todos = sce_pc.h). Etapa GS/EE casi cerrada; queda opcional renombrar sceVu0*/sce* en sce_pc.h y revisar ADX/SFD (libs terceros).
- 0.9.217 validada (log limpio).
- 0.9.218: ui_uv_clamp (acotado UV 2D, estilo pc-port; INI, defecto 0). Probar ui_uv_clamp=1 con INI en blanco y con tus crop; milestone/0.9.217 es el punto seguro.
- 0.9.219: diag UIUV en rafaga F8 (sin cambio de comportamiento). 0.9.218 ui_uv_clamp NO corrige el menu: pendiente analizar UV/pixel con el log.
- 0.9.220: ui_uv_gs_sample (causa raiz: GS evalua UV en el pixel entero; UV del juego = texel+0.5). Probar ui_uv_gs_sample=1 (+ ui_uv_clamp=1 opcional) a 1x y escala alta, INI sin crop.
- 0.9.221: log de los ajustes UI UV. Prueba 5x con gs_sample=1: 1x bien sin crop; quedan costuras finas en bordes de teselas (cada 24px): probar ui_uv_clamp=1 a la vez.
- 0.9.222: fix C2371 de 0.9.221 (extern pcLog). Usar 0.9.222.
- 0.9.238 (2026-12-05): `model_precise` (opt-in) corrige el z-fight de objetos; validada en la lampara de 3130. Merge a `optimizacion` (cc5792df) y `milestone/0.9.238`. Ramas: `optimizacion-fps` (pausada, 0.9.243), `zfight-experimentos` (archivo).
- Pendientes tras el milestone (en este orden, sin tocar codigo aun): (1) niebla con monitor en rango limitado (PC vs DC/PS2: algo visible en PC que DC no muestra; PS2 con operaciones saturadas se parece a PC), (2) lineas del grid del mapa menos brillantes en PC que en DC/PS2, (3) puntos blancos en bordes (menor, no urgente; z_float los quita pero empeora el z-fight).
- 2026-12-05 grid del mapa (zoom, PALACE 2F; capturas PC/DC/PS2, medido con los pixeles): (a) dentro de la ventana PC y PS2 son iguales (linea 18-38-38-18 sobre fondo 8; DC 48-48 sin filtro): el brillo de las lineas NO es un bug de PC. (b) FUERA del marco del zoom, PS2 atenua el grid (cae bajo 25) y PC no (37-45, igual que dentro): falta el oscurecido. Codigo: `FsubZoomScreen` (map.c) dibuja `MapDrawPolyFill(pnt, -8.0f, 0x80000000)` (negro, alpha 0x80 -> 0.5) sobre el grid (-1580 a -1600); marco verde -7. Si el marco verde se ve, los poligonos se emiten; sospecha: ecuacion de blend ambiente (aditiva con negro = sin efecto) o Z; orden poco probable. Falta log F8 en la pantalla de zoom (buscar rgba=(0.00,0.00,0.00,0.50): blend/eq/src/dst/z).
- 0.9.239 (2026-12-05, sin probar): causa probable del grid sin atenuar en el zoom del mapa (log 917c4ef4): el overlay (negro 0.5, z .875) SI se emite con blend correcto (eq 0x8006, src 0x302, dst 0x303) pero las lineas del grid (z .999) salen DESPUES; el overlay con ABE no escribe Z en el OT, asi que el grid lo repinta. `njDrawLine2D` pasa n+1 entradas y la ultima nunca se escribe (en el log: vN=(-1728,-1808) = XY 0, pri 0): `Ps2AddPrim2D` tomaba de ahi la clave del OT (ps2_dummy.c, `use_last_pri`). Ahora en lineas se usa el ultimo vertice real (count-2). Esperado: grid atenuado fuera del marco como PS2/DC. Revertir = volver `key_vertex` a count-1. Pendiente confirmar con captura y log si el orden de otras lineas (calibradores, cruz del zoom) cambia algo.
- 0.9.239 validada por el usuario: el grid del zoom ya se atenua fuera del marco ("mejor"). Queda: con escala de render alta el grid se ve mas tenue (GL_LINES = 1 pixel del buffer, no escala).
- 0.9.240 (sin probar): INI `line_quads=1` (defecto 0): lineas 2D como rectangulo de 1 unidad de juego (640x480) de ancho, extremos alargados 0.5 (cubre de pixel a pixel como la GS). Motivo: DC no tiene primitiva de linea (PowerVR = triangulos), y glLineWidth>1 no es portable (core GL opcional, D3D/Metal no, Vulkan wideLines opcional). Solo `pcRendererDrawLines` con screen_space==1 y <=256 segmentos; tiras de lineas siguen con GL_LINE_STRIP. Probar con escala de render alta y line_quads=1: el grid debe verse como a 1x. Ojo con las lineas del marco en coordenadas enteras (sin +0.5): el rectangulo queda a caballo de dos pixeles a 1x.
- 0.9.240 probada (usuario): en general bien, pero el alargado de 0.5 en los extremos hacia sobresalir las lineas (octagono de la cabeza, cruz del zoom pasando del cuadro interior). 0.9.241: `line_quads` con extremos exactos (sin alargar). Una linea +0.5 horizontal cubre exactamente su fila de pixeles; los extremos quedan en el centro del pixel final. Probar de nuevo octagono y cruz.
- 0.9.241 probada por el usuario (scale 1 y 6): luce bien. Pantallas de ajuste de monitor/pantalla: la linea roja se pasa ~1 px por la derecha y no llega al borde derecho; igual con line_quads=0, en builds anteriores y en DC -> es el original, no es bug. milestone/0.9.241. Pendientes: niebla en rango limitado, puntos blancos en bordes (z_float), model_precise por defecto?, optimizacion-fps (pausada).
- 2026-12-05: usuario probo PS2 SIN motion blur y concluye que la aritmetica "igualada" (niebla/modulate enteros) empeoro lo que ya estaba bien; ve un corte muy tajante en la niebla (captura sala oscura con barandal). 0.9.242 (sin probar): INI `gs_int_fog=0` y `gs_int_mod=0` devuelven la coma flotante de antes de la 0.9.131 (niebla `mix(FOGCOL, Cs, F)`; MODULATE `Ct*Cv*1.9921875`), defecto 1 = sin cambio. Son uniformes (no #define). Rama vieja recuperada de origin/milestone/0.9.171. Pendiente: que el usuario compare con cada uno en 0 y decida el defecto (el motion blur del port ya es opt-in y estaba apagado).
- 0.9.243: por decision del usuario `gs_int_fog` y `gs_int_mod` quedan en 0 por defecto (coma flotante como antes de la 0.9.131; no vio diferencia con gs_int_mod). La aritmetica entera de la GS sigue disponible con =1. milestone/0.9.241 es el punto con enteros por defecto.
- 0.9.243 validada por el usuario: con gs_int_fog=0 / gs_int_mod=0 la niebla queda mas acorde a DC. milestone/0.9.243. Pendientes: niebla en rango limitado (revisar si sigue), puntos blancos en bordes, model_precise/line_quads por defecto?, optimizacion-fps (pausada).


## 2026-12-06: la sombra de volumen vuelve al comportamiento original (0.9.244)
El usuario probo el juego en una PS2 con CRT: la sombra original no se ve tan mal en un CRT, y el juego se hizo para ese medio. Se revierte `optimizacion` a f864fbd9 (0.9.244, antes de shadow_strength/shadow_mode). Todo el trabajo de sombras (shadow_strength, shadow_mode 1-4, diagnosticos F8, mediciones DC vs PC) queda en `experimental/shadows-blending` (0.9.258) y en `milestone/0.9.256` (0ba2801f). Mediciones y conclusiones en esa rama: coord/PROGRESS.md.
Siguiente: rendimiento (frametime irregular, "arrastres") y, mas adelante, postproceso de salida tipo CRT (NTSC, rango de video, saturacion, luminancia, brillo, contraste, gamma). Ya existe en el remoto `experimental/RGB_Range`.

## 2026-12-07: mejoras de rendimiento traidas a `optimizacion` (sin las sombras)
Desde `perf-profile` (0.9.254-0.9.267, probado por el usuario en 3 grabaciones): `vsync_lock` (opt-in), `perf_log` (opt-in), `log=0` por defecto + `log_debug`, y la subida de texturas verificada (`glGetError`, re-hash de la fuente, `tex_verify` opcional). Las sombras (0.9.245-253) NO se traen: siguen en `experimental/shadows-blending`. Las notas '(rama perf-profile)' de abajo son del historial de esa rama.

## 0.9.254 (rama perf-profile, desde optimizacion 0.9.253) - perf_log
Objetivo del usuario: frames estables de 33.3 ms (30 fps en 60 Hz, vsync=1, scale automatico), sin atragantamientos puntuales. Primera entrega solo MIDE: INI perf_log=1 escribe perf_frames.csv (una fila por frame: intervalo, CPU fuera de present, present, swap, texturas subidas y KB, resolucion de render) y tools/perf_summary.py da % de frames en 33.3+-1 ms, histograma en vsyncs y los 15 peores. Plan de medicion: misma escena con la config actual y con scale=1 fijo para separar GPU de CPU. Sin compilar (Windows CI).

## 0.9.257 (rama perf-profile) - marca F9 y vblanks
Resultado de las 2 grabaciones (scale1x / auto, vsync): 99.7-99.8 % de frames en 33.3+-1 ms; picos raros (32 texturas = 15 MB en un frame -> 66-75 ms; un frame de 48 ms sin subidas). El usuario SI noto tirones durante ellas pero no sabe cuando -> perf_frames.csv gana: columna mark (F7 marca el frame actual; F9 era el de volver al titulo) y vblanks (vblanks de juego emulados por frame presentado, para ver si la logica avanza irregular aunque la presentacion sea estable). tools/perf_summary.py imprime ambos y el contexto de cada marca.

## 0.9.259 (rama perf-profile) - perf_log desglosa pcVideoPresent
Grabacion con F7 (3083 frames): 99.6 % en 33.3+-1 ms, vblanks 2 en todos salvo uno. UN congelamiento de 3078 ms en el frame 2727 (el marcado con F7): casi todo (3044 ms) dentro de pcVideoPresent (no en el swap ni fuera), con 38 texturas subidas (1.4 MB) y la logica sin avanzar (vblanks=2). Otros: 51.8 ms con 32 texturas/15 MB, 40.7 ms con 2 texturas, 39.9 ms sin subidas. Siguiente: columnas pump_ms, misc_ms (pad/heartbeat/fps_tick), flush_ms (FlushTransparent), rpresent_ms (RendererPresent) para ubicar el congelamiento.

## 0.9.260 (rama perf-profile) - instrumentacion completa en una sola corrida
El usuario esta harto de repetir pruebas por falta de datos. perf_log=1 ahora registra de una vez: (CSV) ciclos de CPU del hilo principal por frame (bloqueado vs trabajando), sleep y su sobrepaso, work_ms, page faults, working set, voces de audio secas, flag slow (>45 ms), sub-tiempos de pcVideoPresent; (perf_events.txt) muestreo de la pila del hilo principal cada ~40 ms mientras un frame tarda >90 ms (con modulo+RVA si no hay simbolos), lecturas de disco >2 ms, cargas de textura >2 ms, eventos de ventana/gamepad (focus perdido, etc.), audio seco, marcas F7; (perf_env.txt) GL vendor/renderer/version, CPU, RAM, copia de recvx.ini. Observacion previa: el congelamiento de 3 s estaba en pcVideoPresent; pcVideoPumpEvents tiene pause_until_active() cuando se pierde el foco -> hipotesis a descartar con window/focus_lost. Sin compilar (Windows CI): cambios en pc_os_win32.c (QueryThreadCycleTime, psapi, hilo perf_watchdog), pc_platform.c, pc_renderer.c (glGetString nuevo en el cargador), pc_cdvd.c, pc_texture.c, pc_audio.c.

## 0.9.261 (perf-profile) - fix de compilacion en MSVC
CI: pc_os.h(20) error C2632 '__int64' followed by 'long' (game.c, main.c, njloop.c, pc_system.c): pc_os.h lo incluye el codigo del juego, donde `long` es una macro a __int64, asi que `unsigned long long` falla. pcOsThreadCycles() (u64) -> pcOsThreadMcycles() (double, millones de ciclos). Regla: en cabeceras que ve el codigo del juego no usar `long`/`long long`. La columna cpu_mcyc del CSV pasa a decimal (%.1f).

## 0.9.262 (perf-profile): enlace en CI
`SDL_GetNumLogicalCPUs` no existe en SDL3 (se llama `SDL_GetNumLogicalCPUCores`); `perf_write_env` lo usaba -> "1 unresolved symbols" al enlazar. Regla: toda API de SDL nueva se verifica contra los encabezados de SDL3 (3.4.x) antes de usarla, no por memoria de SDL2.

## 0.9.263 (perf-profile): vsync_lock=1 (opt-in) + diagnostico de vblanks reales
Datos (perf_frames.csv del usuario, 3913 frames): intervalos planos (99.7% en 33.3+-1 ms) incluso alrededor de las 4 marcas F7; SwapWindow nunca bloquea (max 0.64 ms); trabajo del juego ~7 ms/frame. El 8.3 s del frame 1388 = `focus_lost` (usuario cambio de ventana); las pilas de STALL de perf_events.txt son del arranque (carga de nvoglv32.dll). Hipotesis: el vblank virtual (pc_kernel.c, 59.94 Hz fijo por temporizador) y el del monitor derivan; con un monitor a 60.00 Hz el desfase suma un vblank cada 1/(60.00-59.94)=16.7 s; marcas F7 a 505 y 525 frames (16.9 y 17.5 s) lo apoyan. Pendiente de confirmar con `dwm_refresh` (3 = frame mostrado un vblank tarde) y la frecuencia real en perf_env.txt.
Implementacion: `pcOsDwm*` (dwmapi dinamico), `pcKernelSetDisplayLock`: periodo virtual = k/Hz_real; en `kernel_idle_wait` cada espera hasta el vblank es DwmFlush y se re-ancla next_vblank a ese despertar (mantiene el catch-up del temporizador si el frame se alarga). Cae al temporizador si la frecuencia no es ~k*59.94 (k=1..4), DwmFlush falla o 5 esperas seguidas no duran ~1 refresco. Sin compilar ni probar.

## 0.9.264 (perf-profile): CI: `small` (rpcndr.h) rompia pcOsSetWindowIcon
`#include <dwmapi.h>` arrastra rpcndr.h, que define `small` como `char`; choca con la variable `HICON small` (C2628). Solucion: `#undef small` tras el include. Regla: en pc_os_win32.c los includes de SDK de Windows pueden definir macros de una letra/palabra comun (small, near, far, interface). Ademas la API se renombro a `pcOsVblank*` (neutral): cada OS aporta su backend (Windows=DWM; previstos Linux/Wayland o GLX_SGI_video_sync, macOS CVDisplayLink, Android Choreographer, Vita sceDisplayWaitVblankStart); sin backend, temporizador 59.94 Hz.

## 0.9.265 (perf-profile): analisis de la grabacion de 12 min con vsync_lock=1 y diagnostico completo
Datos (21846 frames, 729 s, lock=1): el judder de 17 s desaparece (en lock=0 las marcas F7 caian cada ~500 frames); queda 1 marca del usuario. 35 frames de ~50 ms (3 vblanks) con cpu_mcyc ~60 (el doble de lo normal en lock=1, ~26): varios separados por multiplos exactos de 120 frames (4 s: 2998/3238/3478, 20518/20638/20758) => evento periodico del propio juego; no ocurrian en lock=0. Ademas frames con carga masiva de texturas (34 tex / 26 MB = 98 ms) y un frame de 61.7 ms + 6.3 ms (audio_dry). Las columnas dwm_* de 0.9.263 NO sirven (miden la composicion de nuestra ventana: siempre 1 por frame, 0.03 ms desde el vblank): se quitan.
Nuevo diagnostico (todo en una corrida): CSV `vwaits,vwait_ms,vwait_max_ms,catchup_ticks,late_max_ms,tick_to_present_ms` (planificador del kernel) y en perf_events.txt `gpu_slow` (frame con GPU > 16 ms, con cpu de escena, vertices, draws) y `gpu_stats` cada 600 frames (p50/p95/p99/max). Con perf_log=1 se activa la medicion de GPU sin escribir las lineas PROFILE. Hipotesis a decidir con estos datos: los frames de 50 ms son GPU (1050 Ti a 1920x1440) o CPU (evento de 4 s) que cruza el limite de 2 vblanks. Sin compilar ni probar.
## 0.9.255 (rama log-limpieza, desde optimizacion 0.9.253) - log_debug
El usuario pidio apagar/mandar a debug los logs periodicos. INI log_debug=0 (defecto) silencia: "native draw #"/fog (cada 120 frames), "last frame draws", "ALPHA registers", "texture alpha (load/update)" (y se evita recorrer los pixeles de cada textura), "OT: mitad translucida OMITIDA", "tiras 3D nativas", "Ps2AddPrim", "state tk/adv". Se mantienen: linea de frame cada 5 s, discos/salas/audio, F8 en rafaga y perf_log. Comprobado con perf_frames.csv que estos logs NO causaban picos (frames %120 no son mas lentos). Pendiente de compilar en CI.

## 0.9.256 (rama log-limpieza) - log=0 por defecto
El usuario no quiere escribir NINGUN log (ni cada 5 s) si el INI no lo activa. Nueva clave log=0|1 (defecto 0): pcLog no hace nada (ni abre recvx.log, ni formatea) salvo lineas FATAL; pcOsStartupLog (recvx-startup.log, con FlushFileBuffers en cada linea) tambien se omite. log_debug solo cuenta si log=1. perf_log sigue siendo independiente (escribe su CSV). Aviso: para diagnosticar un problema hay que poner log=1.

## 0.9.267 (perf-profile): subida de texturas verificada (texturas que no se cargaban, sin causa registrada)
- Motivo: en un run (log=0) dos texturas no se cargaron (techo negro en 3130 y otra) a la vez que Brave perdia una pestana: sospecha de memoria de video llena. NO hay evidencia en los archivos (sin recvx.log, el codigo nunca llamaba glGetError); fallo no reproducible a voluntad.
- Hecho (solo actua si hay fallo; sin fallo el comportamiento es identico): (1) `pcRendererLoadTextureRGBA` llama a `glGetError` tras `glTexImage2D`; con error borra la textura y devuelve 0, el cargador no la cachea y el juego la pide otra vez en el siguiente frame. (2) `native_texture_load_impl` vuelve a hashear imagen y paleta de origen tras decodificar; si cambiaron (el juego escribia) repite hasta 3 veces y si no se estabiliza no cachea. (3) `tex_verify=1` (opcional, defecto 0) lee la textura de vuelta y la compara. Eventos `texture_upload_failed`/`texture_unstable` en perf_events.txt.
- Sin tocar: logica funcional del cargador, `rgba_has_partial_alpha`, cache, hashes.
- Sin compilar en MSVC; gcc -fsyntax-only de pc_renderer.c sin errores (pc_texture.c no se puede comprobar aqui: faltan los SDK headers sg_gd.h/ninja.h).

## 0.9.266 (perf-profile): los frames de 50 ms periodicos eran logs de depuracion cada 120 frames
Grabacion de 35 min (63852 frames, vsync_lock=1, sin marcas F7): 22 frames de ~50 ms sin cargas de texturas, 18 de ellos en la fase 118 (mod 120) del contador de frames, con cpu ~65 Mcyc (+10 ms de CPU del hilo principal) y 2 esperas de vblank completas despues: el frame de trabajo cruza el limite de 2 vblanks y el juego se presenta en 3. Causa: `pc_renderer.c` registraba cada 120 frames (frame_number % 120 == 119, y solo en escenas con <=150 draws: por eso en cuentos "racimos") una linea por draw ademas del resumen, con printf + fichero; el cargador de texturas tambien recorria los pixeles de cada textura subida para el texdump. Solucion: se traen de `log-limpieza` (cherry-pick de 0.9.255 y 0.9.256; rama `log-limpieza` intacta) `log=0` por defecto (no se escribe recvx.log ni recvx-startup.log salvo FATAL) y `log_debug`.
Otras conclusiones: GPU no limita (GL_TIME_ELAPSED p50 1.3-2.6 ms a 1920x1440; el resto de gpu_slow, ~25% de los frames con ~30 ms, es un artefacto: la consulta incluye la espera del vsync); 3 cargas masivas de texturas (32-37 texturas, 15-26 MB) de 48-78 ms; un frame con swap bloqueado 33 ms (8030) y otro de 56 ms (62808) sin explicar; 250 frames con presentacion a ~17 ms y 4 vblanks de juego (t=106 s; no causa molestia). Sin compilar ni probar.

## 2026-12-07: 0.9.267 validada por el usuario -> milestone/0.9.267
Rendimiento (vsync_lock, perf_log, log=0 por defecto, subida de texturas verificada) ya en `optimizacion`; 3 grabaciones sin fallos de textura (0 eventos texture_upload_failed/unstable), ritmo 99.96 % de frames con 2 vblanks de juego. Pendientes: 90 frames >45 ms sin localizar por escena, decidir `vsync_lock=1` por defecto en Windows, subidas masivas de texturas (frames de 57-177 ms en cargas de 16+ texturas), splat de 3130 (fiel a PS2, sin cambio), postproceso de salida tipo CRT, sombras en `experimental/shadows-blending`.

## 2026-12-09: 0.9.277 milestone - orden de capas translucidas (ventana 3130 y farola)
Validado por el usuario ("sin fallo"). Todo en `pc_renderer.c`, solo clave de orden del OT, texturas reconocidas por contenido (INI `ot_back`, defecto 1; `ot_glass_tags`, `ot_blood_tags`, `ot_behind_tags`):
- Sala 3130 (sangre sobre la ventana): el cristal (`aee2ac75...`, `b5cac401...`) sube justo por encima de la sangre mas cercana (`e127a6df...`, no se toca); los materiales translucidos del zombi (`c7dfbd61`, `7c0b3979`, `55a7ca1b`, `bcf5a46f`, `fd250e03`) van detras de todo el cristal/sangre.
- Farola del jardin: los halos (`c1544817...`, `ec2ad6da...`) suben por encima del cristal de la linterna (`1992b0e8...`, no se toca) y comparten cubo (orden de envio).
- Volcado de la rafaga F8: `tag=`, `k=`, `seq=` por pieza; opciones `burst_log_frames` (2, max 240), `burst_every`, `burst_ot_only`.
- Descartado (no repetir): ordenar por Z exacta (`ot_exact`, rompe el halo de la farola), clave fija 7000 para el cristal (rompia particulas), histeresis de cubos, empujar la sangre hacia atras (`ot_back_mode=1`, tapaba la sangre con el zombi), mover el cristal hacia atras. Todo ello sigue en `backup/optimizacion-0.9.280`.
- Pendiente: probar otras salas con sangre/ventanas/luces; el salto pelo de Claire vs cuadrado `aee2ac75` (129->130 y 189->190) no se trata; rendimiento (frames lentos, `vsync_lock`).

## 2026-12-09: 0.9.278 cpu_depth_precise (prueba del banding)
Con `model_precise=1`, `z_float=1`, `z_quant=0` el banding de los pasillos oscuros seguia en `optimizacion`, pero las ramas `milestone/0.9.267-float` (gc_pipeline) y `debug/depth-q-precision` (depth_from_q) lo quitaban. Esas ramas, ademas del mapeo near=2/far=20000, alimentan la Z de los draws CPU (sprites y tiras con mezcla) desde la Q sin cuantizar; aqui esos draws seguian truncando la Z (entero de la GS o 1/16) aunque los modelos por shader ya iban sin truncar. Opt-in `cpu_depth_precise=1` aisla solo ese cambio, con el mapeo de profundidad de la GS. `ps2_dummy.c` no se pudo compilar localmente (falta ninja.h); pc_renderer.c si pasa gcc -fsyntax-only. Sin validar en juego.

## 2026-12-09: 0.9.279 zspace_log (diagnostico del banding)
Hallazgos: (1) `cpu_depth_precise=1` no corrige el banding. (2) En `milestone/0.9.267-float` `gc_pipeline=0` con z_float=1/z_quant=0/model_precise=1 conserva el banding y `gc_pipeline=1` lo quita (usuario). (3) La Z de la GS 3D sale de `CalcPs2ZbuffAB` con el near/far de cada vista (`njClipZ`: -1/-65535 por defecto, -2/-20000 en juego, otros), asi que para la vista -2/-20000 el mapeo PS2 y el de GC son casi identicos (offset ~2e-4): el rango por si solo no lo explica. (4) La niebla F por vertice sale de una tabla de 128 entradas (`njCalcFogPower`, estilo DC). Pendiente: prueba A (z_float=0, z_quant=0, model_precise=1) y prueba B (`zspace_log` en el pasillo).

## 2026-12-09: 0.9.280 depth_near (prueba, apagada)
- Pruebas A-D: z_float 0/1 y cpu_depth_precise 0/1, todas con banding. Descartados: tipo de buffer, Z16 y Z de sprites/tiras.
- ZSPACE: el pasillo (ultimo cuarto visitado) usa near=-1/far=-20000 (a=-3.277); la vista normal es -2. Con GC (2/20000 fijo) la pendiente de profundidad es el doble en ese cuarto.
- `depth_near=2` fuerza near=2 en la formula GS de los modelos de shader. Si quita el banding, la causa es esa pendiente; si no, queda el recorte previo de sz a 0..65534.

## 2026-12-09: 0.9.281 depth_noclamp (prueba, apagada)
- `depth_near=2` (0.9.280) no quito el banding: la pendiente de profundidad no es la causa.
- `depth_noclamp=1`: sin saturar sz ni depth antes del recorte en los modelos de shader (lo que hace gc_pipeline).

## 2026-12-09: 0.9.282 depth_view_gc (prueba, apagada)
- `depth_noclamp=1` tampoco quito el banding (0.9.281). En el pasillo solo hay draws screen_space 3 (138), 4 (8) y 1 (1, 2D por prioridad con depth_view en 1/65535).
- `depth_view_gc=1` + `depth_near=2` unifica modelos y 2D en 2/20000, como gc_pipeline.

## 2026-12-09: 0.9.283 depth_q_models (corrige el banding del pasillo, opt-in)
- Biseccion en debug/gc-bisect (gc_pipeline=1): el banding vuelve con gcp_vs=0 y con gcp_uf=0 (ambos tocan la formula de profundidad de los modelos). No vuelve con gcp_fs, gcp_cpu ni gcp_view.
- La formula GC desde Q (2/20000) y la GS con near=2 solo difieren en un desplazamiento constante de 2e-4 y en la saturacion previa; no se sabe cual de las dos cosas importa.
- `depth_q_models=1` reproduce la formula GC exacta en los modelos de shader. Se retiran las pruebas negativas depth_near, depth_noclamp y depth_view_gc.

## 2026-12-10: 0.9.284 color_buffer_bits (prueba, apagada)
- Usuario: depth_q_models=1 con z_float=0 y z_quant=0 quita el banding; con z_float=1 o z_quant=1 vuelve. (PS2 y DC lo muestran, GC no.)
- Prueba pedida: depth_q_models=0 y buffer de color de la escena a 16 bits (`color_buffer_bits=16`, RGBA16F). Si no cambia, se vuelve a depth_q_models=1.

## 2026-12-10: 0.9.285 present_dither / present_ntsc (pruebas, apagadas)
- Pase de shader de presentacion en lugar del blit: Bayer 8x8 (`present_dither`) y conversion NTSC->sRGB (`present_ntsc`, matrices de colorspace-tools.h). Solo con motion blur apagado.
- Sin tocar Z ni Q. El dither solo tiene sentido con `color_buffer_bits=16`; sobre un buffer de 8 bits los escalones ya estan en la fuente.
- Nota de licencia: el codigo NTSC viene de un shader GPL v2+ de libretro; revisar compatibilidad con la licencia del repo antes de un release.

## 2026-12-10: 0.9.286 se retira depth_q_models
- `color_buffer_bits=16` (RGBA16F) ya mejora el banding del pasillo y con `present_dither=1` desaparece. El usuario vio un defecto visual con depth_q_models=1; se retira.
- El banding se debia a redondeos de 8 bits acumulados entre capas, no solo a la formula de profundidad (hipotesis: la formula GC cambiaba cuantas pasadas se aplican).
- Pendiente: medir el coste de RGBA16F en la GTX 1050 Ti. `color_buffer_bits=10` no existe (solo 8 o 16).

## 2026-12-10: 0.9.288 limpieza
- Se retiran `cpu_depth_precise` y `zspace_log` (no arreglaron nada). `ps2_dummy.c` y `pc_renderer.h` quedan identicos a milestone/0.9.277.
- Queda en optimizacion sobre el milestone: `color_buffer_bits=16` (con vuelta a RGBA8 si la GPU no lo admite), `present_dither` y `present_ntsc`.

- 0.9.289 (optimizacion): `tex_replace=1` opt-in, carpeta `textures/`, ver DEVELOPMENT_LOG. Archivos nuevos: pc/src/pc_texreplace.c, pc/include/pc_texreplace.h, pc/third_party/stb_image.h (v2.34, dominio publico/MIT). Gancho en pc_texture.c tras debug_dump_texture; `pcRendererSetTextureLogicalSize` conserva el tamano original para los UV 2D. Sin compilar en MSVC ni probado en juego (pc_texture.c no se puede revisar con gcc aqui).

- 0.9.290 (optimizacion): arregla build MSVC de pc_texreplace.c (en NATIVE_LONG de pc/tools/common.py + STBI_NO_SIMD); `units_si=1` separa la textura de estado (g2147683652_f7) de `tex_replace`.

- 0.9.291 (optimizacion): el filtro premultiplicado 2D (texelFetch) usa el tamano real de la textura (textureSize) y no el logico, para que un reemplazo HD no se vea recortado; `textures/` se busca junto al exe (pcPlatformExeDir); units_si loguea si no encuentra el archivo.

- 0.9.292 (optimizacion): si 0x70000000 (scratchpad) esta ocupado por una DLL (p. ej. libusb-1.0.dll cargada por ASLR antes de main), el exe se relanza solo hasta 8 veces (`pcOsRelaunchSelf`, variable RECVX_RELAUNCH) en vez de mostrar el error fatal. Causa de fondo sin resolver: SDL3.dll/libusb se importan estaticamente y cargan antes de poder reservar la direccion; la solucion definitiva seria /DELAYLOAD:SDL3.dll y reservar al inicio de main. Sin compilar en MSVC.

- 0.9.292+docs (optimizacion): analisis de purga PS2 en coord/ANALISIS_PURGA_PS2.md (solo lectura; el scratchpad parece no usarse, sin cambios de codigo).

- 0.9.293 (limpieza-ps2): rama de prueba, quita la reserva del scratchpad en 0x70000000 (y el reintento de 0.9.292), shadow_head/tail, crt0.s, 5 stubs sin uso. Ver coord/ANALISIS_PURGA_PS2.md seccion 6. Si falla se borra la rama; si no, merge a optimizacion.

- limpieza-ps2: pc/tools/scan_spr.py (escaner de direcciones de scratchpad en los datos del juego), ver ANALISIS_PURGA_PS2.md seccion 7.

- limpieza-ps2: resultado del escaner (ANALISIS_PURGA_PS2.md seccion 8): sin referencias reales al scratchpad en datos legibles.

- 0.9.294 (limpieza-ps2): borra 28 archivos no compilados (JPN, users, cri/ps2, src/*.c, gcc_wrapper.c) y 39 shims del SDK sin llamadas en pc/src (+31 prototipos). Ver ANALISIS_PURGA_PS2.md seccion 9.
