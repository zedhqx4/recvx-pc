# Plan: separar nucleo y backend grafico

Objetivo: poder construir backends distintos de OpenGL 3.3 (primero SDL_GPU: Vulkan/D3D12/Metal; luego GLES, etc.).
Entrega elegida: **un exe por backend** (el backend se elige al compilar/enlazar, sin tabla de funciones en runtime).
Plataformas a probar primero: Windows y Linux.

## Estado del codigo (0.9.329)
- Todo el GL esta en `pc/src/pc_renderer.c` (~2 880 lineas, ~433 llamadas `gl*`, 8 shaders GLSL 3.30).
- El juego solo usa las ~55 funciones de `pc/include/pc_renderer.h`; no llama a GL directo.
- La logica propia (batching, cola de transparencias y su orden, `ot_back_*`, cuantizacion Z, burst/log, contadores) vive
  mezclada con las llamadas GL y con variables compartidas (`render_width`, `framebuffer`, `program`, `u_*`, cache `gls`).

## Diseno
- `pc/include/pc_gfx.h`: interfaz del backend, funciones simples `gfx*`. Un solo backend se enlaza en cada exe.
- `pc/src/pc_gfx_gl.c`: backend OpenGL 3.3 (mueve el codigo GL tal cual, sin cambiar su comportamiento).
- El nucleo arma datos puros (paquete de dibujo: target, viewport, profundidad, blend, cull, scissor, bloque de uniforms,
  textura) y el backend los ejecuta. Los backends modernos hornean el estado en pipelines, por eso `apply_state` es el corte.
- Operaciones gruesas donde convenga (blur, present, copias RTT): se mueven enteras y cada backend las reimplementa.

## Orden de trabajo (cada rebanada compila y no cambia lo que se ve)
1. Texturas: crear/actualizar/borrar/configurar.  <- hecho en esta rama
2. Targets (escena, mascara de sombra, profundidad): creacion y destruccion.  <- hecho (`gfxTargetsCreate/Destroy`).
   Queda para la rebanada 3 todo lo que *usa* esos targets (bind, clear, viewport, frame begin/end), porque va dentro de `apply_state`.
3. Paquete de dibujo (`build_packet` + `gfxDraw`), programa principal, shaders, VBO de streaming.  <- hecho
4. Inicio de frame, limpiezas y sombras (`gfxFrameBegin/Clear/ClearRect/TargetBind`).  <- hecho
5. Textura de render y copias: `ensure_render_texture`, `copy_to_render_texture_impl`, `rtt_draw_*`, lectura de pantalla
   (`pcRendererReadScreenRect`), `pcRendererCopyScreenRectToTexture`, volcado de depuracion. (~115 llamadas GL, la mas grande.)
   <- hecho (`gfxRenderTextureCreate/Destroy/Blit`, `gfxSceneRestore`, `gfxCopyBegin/Clear/Blit/Alpha`, `gfxReadPixels/ReadRect`).
6. Desenfoque (`blur_*`) y presentacion (`post_*`, `present_post`, `pcRendererPresent`: NTSC, dither, rango RGB, brillo/contraste/gamma).
   <- hecho (`gfxBlurApply`, `gfxPresentBegin/Post/Blit/End`; el `compile_shader` del nucleo desaparecio).
7. Timers GPU, informacion del driver, `compile_shader` restante y el resto del cierre.
   <- hecho (`gfxTimer*`, `gfxDriverStrings`, `gfxTargetBindViewport`, `gfxLoad`). `pc_renderer.c` ya no incluye `pc_gl.h` ni llama a OpenGL:
   si alguien vuelve a meter una llamada `gl*` en el nucleo, no compila.
Despues: backend SDL_GPU (shaders SPIR-V; hay que verificar el soporte real en SDL 3.4.18 antes de comprometerse).

## Verificacion de cada rebanada
- El cuerpo movido es identico al original (diff de texto).
- `gcc -fsyntax-only` de los archivos tocados sin warnings nuevos (linea base de `pc_renderer.c`: 5 warnings previos).
- Ninguna llamada `gl*` de la rebanada queda fuera del backend.
- Los archivos nuevos que usan GL/SDL se agregan a `NATIVE_LONG` en `pc/tools/common.py`.
- El usuario compara capturas F8 antes/despues (no se puede ejecutar el juego ni el CI desde aqui).
- Para la rebanada 3: opcionalmente, un arnes con GL falso que compare la traza de llamadas vieja vs nueva.

## Pendiente de build
Con varios backends, `pc_sources()` tendra que elegir el backend por opcion y los backends iran en subcarpetas que no se
incluyan por glob por defecto.

## Herramienta de verificacion: `pc/tools/gfx_trace/`
GL falso que registra cada llamada `gl*` (se genera desde `pc_gl.h`), un guion que ejercita el renderer (texturas, todos los modos de
dibujo, mezclas, scissor, sombras, copias, presentacion, cambio de escala, relleno del flujo de vertices) y `run.sh`, que lo compila
contra una referencia de git (por defecto `origin/optimizacion`) y contra la rama, y compara las trazas en 5 configuraciones del INI y
5 escenarios de fallo (framebuffer incompleto, shader o enlace que fallan). Hay que ejecutarlo tras CADA rebanada:
`SDL3_INCLUDE=<carpeta con SDL3/SDL.h> pc/tools/gfx_trace/run.sh`. Un cambio deliberado de una sola llamada se detecta.
Limite: comprueba QUE llamadas GL se hacen y en que orden, no que se vean bien; eso sigue siendo la comparacion de capturas F8.

## SDL_GPU: lo comprobado antes de empezar (2026-12-25)
- `SDL_gpu.h` de SDL 3.4.18 ofrece formatos de shader SPIR-V (Vulkan), DXBC/DXIL (D3D12) y MSL/metallib (Metal); textura RGBA16F; profundidad D16/D24/D32; factor de mezcla con color constante (`SDL_SetGPUBlendConstants`); modos de presentacion VSYNC/IMMEDIATE/MAILBOX.
- SDL_shadercross existe como biblioteca aparte para convertir shaders (HLSL/SPIR-V a DXBC/DXIL/MSL/SPIR-V). No la he usado todavia.
- `pc_platform.c` crea la ventana con `SDL_WINDOW_OPENGL`, el contexto GL y llama `SDL_GL_SwapWindow` en 4 sitios: con SDL_GPU esas rutas deben depender del backend (ventana sin OpenGL, swapchain propio).
- D3D12 no es D3D11: con SDL_GPU quedan Vulkan, D3D12 y Metal; DirectX 11 y OpenGL ES necesitarian otro backend.
- Sin verificar: SDL_GPU en un proceso x86 de 32 bits en Windows, y que el driver traiga Vulkan de 32 bits.

## Peticion del usuario (2026-12-25): cubrir tambien DirectX 9
- DX9 seria un backend aparte (no sale de SDL_GPU). Implica reescribir los 8 shaders para Shader Model 3.0 y limites de esa generacion. Sin decidir: si se escribe a mano o se genera desde una sola fuente de shaders (por ejemplo SPIRV-Cross hacia HLSL; no verificado que cubra SM 3.0 con nuestros shaders).
- Por resolver con el usuario: objetivo de DX9 (GPU muy antiguas sin OpenGL 3.3, o drivers de OpenGL problematicos en Windows).

- Fase 1 de SDL_GPU hecha (0.9.341): ventana, dispositivo, swapchain, presentacion con color de prueba. Siguiente: texturas y objetivos de render, luego dibujo con shaders (SPIR-V/DXIL).

## Resultado de la fase 1 (2026-12-25, GTX 1050 Ti, Windows, exe de 32 bits)
- Direct3D 12: dispositivo y swapchain creados, juego en marcha (log: `driver=direct3d12`, driver 32.0.15.8266). Arranque: ~3 s para crear el dispositivo.
- Vulkan (`gpu_driver=vulkan`): dispositivo y swapchain creados, juego en marcha, incluida la carga de una pelicula (log: `driver=vulkan`, NVIDIA 582.66). Arranque: ~2 s. Queda comprobado que el driver de NVIDIA ofrece Vulkan para procesos de 32 bits.
- Ambos: 33.4 ms por cuadro, 0.2 a 0.5 ms esperando a la GPU, audio y mando sin cambios.

## Herramienta de shaders para la fase 2 (comprobado en este contenedor)
- `glslangValidator` 15.1 y `spirv-val` se instalan con apt (GLSL a SPIR-V y validacion). `spirv-cross` figura en apt, sin instalar todavia. No hay `dxc`.
- Camino propuesto: una sola fuente GLSL 450 por shader, compilada a SPIR-V con glslang; para D3D12, SPIR-V a HLSL con SPIRV-Cross y a DXBC (SM 5.1) con `fxc` en el runner de Windows. Sin verificar: que `fxc` este en el runner windows-2022 y que SPIRV-Cross traduzca nuestros 8 shaders (en especial `gl_FragDepth`).
- Los binarios compilados se guardan en el repo para que compilar el juego no dependa de esas herramientas.

- Rebanada 1 de la fase 2 hecha (0.9.343): texturas, objetivos, limpiezas, copia final. Siguientes: 2 shader principal y gfxDraw (en dos pasos: 2D/UI y luego 3D), 3 copias y lectura de pixeles (render texture, F8), 4 post-proceso y desenfoque.

## Resultado de la rebanada 2 (0.9.344, sin probar)
- Hecho en codigo: shaders GLSL 450 -> SPIR-V, cola de dibujos con una subida de vertices por vaciado, pipelines en cache, muestreadores en cache, `gfxClearRect` como cuadrilatero.
- Por comprobar con el exe (Vulkan, `gpu_driver=vulkan`): que dibuje algo; orientacion; caras (`cull_back`); mezcla con `blend_fix`; rendimiento (ver la linea de 600 cuadros).
- Siguiente: rebanada 3 (texturas de render, copias, lectura de pixeles) y 4 (pase final y desenfoque); luego los shaders de D3D12 (SPIR-V -> HLSL con SPIRV-Cross -> DXBC con `fxc`).

- [2026-12-26] R4 (0.9.347) escrita: pase final y desenfoque de movimiento en SDL_GPU (Vulkan). Sin probar en pantalla. Siguiente: shaders de D3D12 (SPIR-V -> HLSL -> DXBC), temporizadores de GPU, comprobar `cull_back`.
- [2026-12-26] R5 (0.9.348) escrita: D3D12 con HLSL (SPIRV-Cross) compilado al arrancar con d3dcompiler_47. Sin probar. Siguiente: temporizadores de GPU y comprobar `cull_back`; despues DX9.
- [2026-12-26] R5 probada en D3D12 por el usuario: dibuja todo, pero el pipeline del pase final es rechazado (E_INVALIDARG). 0.9.349 agrega variantes y diagnostico; pendiente de otro log.
- [2026-12-26] D3D12: el pipeline del blur se crea y el de post no => culpa de post.frag. 0.9.350 le quita la lectura de SV_Position (hipotesis). Probar en D3D12 y confirmar que Vulkan se ve igual.
- [2026-12-26] Cerrados: temporizadores de GPU (no hay consultas de tiempo en SDL_GPU; el backend lo avisa en el log) y `cull_back` (sentido de caras verificado en el codigo de SDL; el juego no lo usa en esta rama). Siguiente: DX9.
