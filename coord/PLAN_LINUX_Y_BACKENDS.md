# Plan: mas backends graficos y version Linux

Estado de partida: la separacion nucleo/backend esta terminada (rebanadas 1 a 7, 0.9.336). `pc_renderer.c` no incluye `pc_gl.h` ni llama a
OpenGL; todo lo grafico pasa por `pc/include/pc_gfx.h` y lo implementa `pc/src/pc_gfx_gl.c`. Decisiones tomadas: un exe por backend, primer
backend nuevo SDL_GPU, plataformas de prueba Windows y Linux.

## Lo que se midio (en el contenedor, con gcc 13, sin ejecutar el juego)
- SDL 3.4.18 trae `SDL_gpu.h` con tres drivers: Vulkan, D3D12 y Metal (`src/gpu/{vulkan,d3d12,metal}`). NO trae D3D11 ni OpenGL ES.
  Formatos de shader aceptados: SPIR-V, DXBC, DXIL, MSL y metallib. SDL_shadercross (convertidor) es una libreria aparte: no verificada.
- Juego (194 fuentes) con gcc, solo sintaxis, en 64 bits y con dos ayudas: (1) precargar los encabezados de intrinsecos (`xmmintrin.h`...) antes
  de que `pc_prefix.h` redefina `long` y `__attribute__`, y (2) un directorio de enlaces simbolicos que resuelva los `#include` por mayusculas/
  minusculas (Windows no distingue; Linux si: `SG_MWPLY.H` vs `sg_mwply.h`, 19 nombres). Resultado: 190 de 194 compilan y los 4 restantes tienen un
  error trivial cada uno: `effect.c` (`bhDrawThunder` static tras extern), `dvci.c` (`dvci_wait`, igual), `ps2_NaTextureFunction.c` (`index` choca
  con `strings.h`), `ps2_texture.c` (incremento de un lvalue que MSVC acepta y gcc no).
- Con `-m32` (el modo que importa) NO se pudo confirmar: el tipo `Uint128` de `cri_xpts.h` usa `mode(TI)`, que gcc no emula en 32 bits. En MSVC
  `pc_prefix.h` borra `__attribute__` y el tipo queda en `unsigned int`. En la sonda el borrado no estaba activo en ese punto porque un
  `-include` mio arrastraba `cri_xpts.h` antes del prefijo: es un problema de orden de inclusion del script, no del juego, pero esta sin resolver.
- `pc/src` (31 archivos): lo especifico de Windows esta concentrado en `pc_os_win32.c` (637 lineas: fibras, hilos, heap, tiempo, excepciones),
  `pc_overlay.c` (174, texto con GDI), `pc_platform.c` (`io.h`), `pc_mc.c` (`direct.h`/`_mkdir`), `pc_cdvd.c` (`_stat`, `_S_IFDIR`) y `pc_hdtex.c`
  (`FindFirstFile`). El resto compila con las cabeceras de SDL.
- El port es de 32 bits a proposito: los cargadores de datos parchean desplazamientos de archivo dentro de campos de puntero (`binfunc.c`, `door.c`...).

## Parte A: backends
A1. [HECHO 0.9.337] Seleccion en compilacion: mover `pc_gl.c` y `pc_gfx_gl.c` a `pc/src/gfx/gl/`, quitarlos del glob de `pc_sources()` y elegir carpeta con
    `build.py --backend=gl|sdlgpu` (mismo flag en la futura `build_linux.py`). Mecanico; el arnes `gfx_trace` sigue valiendo para GL.
A2. SDL_GPU (Vulkan, D3D12, Metal), por fases:
    1. Dispositivo, swapchain, un triangulo, y la presentacion (`gfxPresent*`).
    2. Texturas y targets (`gfxTexture*`, `gfxTargets*`): RGBA16F/RGBA8 y profundidad D24/D32F.
    3. Dibujo: cache de pipelines por (mezcla, profundidad, cull, topologia, formatos, variante de shader); los ~25 uniformes como push constants;
       ring buffer para el flujo de vertices. Los 8 shaders GLSL 3.30 se reescriben una vez (GLSL 450) y se compilan a SPIR-V/DXIL/MSL **antes** de
       publicar: los blobs viajan en el repo para que nadie necesite herramientas.
    4. Copias y lecturas (`gfxCopy*`, `gfxRead*`): cada cambio de destino cierra el pase de render; las lecturas de pantalla (F8) bajan la imagen y
       esperan una valla. Es el punto mas lento y mas delicado.
    5. Cosas sin equivalente directo: los timers de GPU (`gfxTimer*` devolveran "no disponible", asi que `perf_log` perdera el tiempo de GPU) y la
       escritura de profundidad desde el shader (`gl_FragDepth`, funciona pero desactiva el early-Z).
    No verificado todavia: mezcla con constante (`fix`), que SDL_GPU soporte todos los factores de mezcla que usa el nucleo, y SDL_GPU en Windows de 32 bits
    (los dos drivers dependen de `vulkan-1.dll`/D3D12 en WOW64).
    Verificacion: no hay traza de llamadas comparable; se comparan imagenes (captura F8 del mismo frame en GL y en SDL_GPU).
A3. OpenGL ES 3.0 (Android, Raspberry Pi, Linux ARM): variante del backend GL con `#version 300 es` y precision. Sin `TIME_ELAPSED` (timers fuera). Es la
    vara de medir mas barata para ver si la separacion aguanta otra API.
A4. DirectX 11 y Metal nativo: solo si SDL_GPU no alcanza. Metal ya llega por SDL_GPU.

## Parte B: Linux (32 bits, nativo)
B1. [HECHO 0.9.338, rama `linux/build-32`; falta la prueba en Windows] `pc/tools/build_linux.py`: gcc o clang con `-m32`, SDL3 compilado en i386, atajo de includes por mayusculas (generado en `build_pc/ci_inc`
    como ya hace `sync_katana`), orden de inclusion arreglado, y las 4 correcciones de fuente protegidas para que MSVC siga compilando.
B2. Capa de sistema: separar `pc_os_win32.c` en `pc_os.h` + `pc_os_win32.c` + `pc_os_posix.c`. Fibras con `ucontext` (`makecontext/swapcontext`),
    hilos y tiempo con SDL o pthreads, scratchpad con `mmap`.
B3. Cosas pequeñas: `io.h`/`direct.h`/`_stat`/`_stricmp` tras un `pc_compat.h`; `pc_hdtex.c` con `SDL_EnumerateDirectory`; rutas y mayusculas de
    `textures/`, `saves/portN` y el INI.
B4. Texto del overlay sin GDI: una fuente de mapa de bits propia (sin dependencias).
B5. CI en Ubuntu (contenedor con multilib) que compile y corra el arnes de trazas; no puede jugar, pero detecta roturas.
B6. Distribucion: Flatpak con el runtime `org.freedesktop.Platform.Compat.i386` (la opcion mas limpia para usuarios) o AppImage con librerias de 32 bits.
    Alternativa que ya existe sin trabajo: el exe de Windows bajo Proton/Wine (sin probar).
B7. Un build de 64 bits (Windows y Linux) sustituiria los parches de puntero por desplazamientos. El usuario lo quiere despues del de 32 bits; no
    esta medido ni planificado todavia.

## Decisiones del usuario (2026-12-24)
Pruebas Linux en un PC Linux o dual boot; distribucion con Flatpak y runtime i386; empezar por A1 y B1; build de 64 bits mas adelante.

## Orden propuesto
A1 -> B1 (con las 4 correcciones) -> B3 -> B2 -> B4 -> primer arranque en Linux con el backend GL -> A2 fase 1 en Linux y Windows -> A3.
Cada paso se entrega en su rama, sin tocar `optimizacion`, y tu lo compilas y comparas como hasta ahora.

## Limites de lo que puedo hacer aqui
No puedo ejecutar el juego ni abrir una ventana: valido compilacion, el arnes de trazas y comparaciones de imagen que tu me pases. Para Linux
necesito que alguien lo arranque en una maquina Linux de 32 bits utilizable.

## Resultado de B1 (gcc 13, `-m32 -O2`, en el contenedor)
`python3 pc/tools/build_linux.py --sdl-include <SDL3>/include` compila 220 de 225 archivos (los 194 del juego y 26 de `pc/src`). Los 5 que fallan son
exactamente los que usan la API de Windows: `pc_os_win32.c` y `pc_overlay.c` (`windows.h`), `pc_platform.c` (`io.h`), `pc_mc.c` (`direct.h`) y
`pc_cdvd.c` (`struct _stat`, `_S_IFDIR`). Combinando los 220 objetos, quedan sin definir 149 simbolos: 75 son de libc/libm, 11 de SDL y el resto
(63) son los que definen esos cinco archivos mas `_stricmp`: `pcOs*` (fibras, sueño, tiempo, vblank, diagnostico), `pcVideo*`, `pcPad*`, `pcIni*`,
`pcLog*`, `pcPerf*`, `pcPlatform*`, `sceMc*`, `sceCd*` y `pcOverlay*`. Esa es la lista de trabajo de B2 a B4. No se intento enlazar (no hay SDL3 de 32 bits aqui).

- B3 hecho (0.9.339): `pc_compat.h` con los nombres de la CRT de Windows; 223/225 compilan con gcc -m32. Quedan B2 (`pc_os_win32.c`) y B4 (`pc_overlay.c`).

- B2 hecho (0.9.340): `pc_os_posix.c` (fibras ucontext, tiempo, sleep, log de arranque); sin diagnosticos ni vblank real. 225/226 compilan con gcc -m32. Queda B4 (`pc_overlay.c`).
