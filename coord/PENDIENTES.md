# Pendientes (2026-12-11, rama optimizacion, 0.9.295)

## Hecho
- limpieza-ps2 fusionada con optimizacion (fast-forward). CI de Windows: compila 223/223; solo falla el smoke-test, que falla igual en versiones validadas.
- `color_buffer_bits=16` y `present_dither=1` son el valor por defecto (0.9.295). RGBA8 si la GPU rechaza RGBA16F.

## En pausa (decision del usuario)
- Reemplazo de texturas (`tex_replace`, `units_si`): funciona, pero sin comprobacion de hash del original. Pendiente, requiere mas trabajo.
- Licencia GPL v2+ del shader NTSC: se evita por ahora (`present_ntsc` sigue apagado por defecto). Revisar antes de cualquier release.
- Probar otras salas con las reglas de sangre, cristal y halo: faltan muchos cuartos del juego por jugar.

## Codigo (acordado)
1. Purga del segundo grupo (~190 funciones sin llamadas, lista en ANALISIS_PURGA_PS2.md seccion 9). Rama propia, con CI antes de fusionar.
2. Limpiar las claves viejas del recvx.ini (solo siguen vivas `z_float` y `z_quant`).
3. Milestone nuevo cuando 1 y 2 esten hechos.

## Rendimiento y audio (por investigar)
- Timing interno 29.97 contra 30: ver si cambiarlo perjudica (videos, audio, vsync_lock). Sin decidir.
- ~90 frames lentos por escena y valor por defecto de `vsync_lock`.
- Subidas masivas de texturas (57 a 177 ms por frame): averiguar por que.
- Picos al abrir una sala o un video, ligados a los avisos `ran dry`. Falta que el log identifique la voz y el fin de sonido para separar fin normal de hambre real.

## Descartado
- Salto del pelo de Claire (el usuario no lo ve) y el escalonado del pasillo (resuelto con color 16 bits + dither).

## Bug: un frame de otra escena al cambiar de camara (anotado 2026-12-16, sin investigar)
- Lo ve el usuario en cada corte de camara, no una sola vez. Cree que es del render target: un frame que no debe va al render principal y luego el correcto va a su sitio.
- Log `39251304-recvx.log` (ultima sala cargada: rm_1050), rafaga de 8 frames (renderer 13412 a 13419) con capturas `recvx_burst_0..7`:
  - Frames 0 a 3: unos 986 a 988 draws, 9 en cola (cuarto de Claire, camara 1).
  - Frames 4, 6 y 7: 1593 draws, 34 en cola (camara nueva).
  - **Frame 5: 2765 draws, 147 en cola, y la imagen es otra escena distinta** (personaje con dos pistolas visto desde arriba, frente a una puerta).
- Hipotesis, sin comprobar: durante un frame del corte se dibuja en el framebuffer principal contenido que debia ir a un render target o a una copia de fondo, o se muestra una textura de la camara anterior o siguiente.
- Por hacer: comparar los draws del frame 5 con los de 4 y 6 (el log trae el volcado de cada frame de la rafaga con `burst_log_frames`), ver que texturas y destinos de render usa el frame 5 y desde que punto del juego se manda. No se sabe si pasa tambien en la PS2 original.

## Entrada y mandos (pendiente de decidir y hacer; discusion del 2026-12-16)
- Rama `feat/controller-glyphs` (0.9.316, `controller_glyphs`): sin fusionar hasta probar los atlas del usuario. La familia se lee al crear la textura; falta refrescarla si cambia el mando activo (invalidar las dos entradas del cache).
- Mando activo = el ultimo que dio una pulsacion o un stick fuerte. Solo ese vibra, lleva la barra de luz y da la familia de glifos. Cualquier mando puede mover al jugador 1. El teclado queda fuera. Opt propuesto: `gamepad_primary=first|last_used` (por defecto `first`).
- Barra de luz: si no se ve al conectar un mando con el juego abierto, probable que el driver HIDAPI pise el color. Idea: reenviar el color cada 2 a 3 s. Falta un log de una conexion en caliente para confirmarlo.
- Presets de GameCube dentro del juego (el usuario no quiere un mapeo estandar):
  - El juego ya tiene la capa de acciones: `pad_tab_a/b/c/d` en `pad.c:8-12`, usada en `pad.c:150`; los menus usan `ButtonDef` fijos en `adv.c:562/570` y `ps2_SystemSaveScreen.c:1294/1302`; el mapa elige la pieza del boton con `spr + typ` en `map.c:2804`.
  - Idea: tablas por familia en archivos de texto, con `keytype` 0, 1 y 2 = tipos A, B y C de GameCube, con contexto para START (logica de `experimental/gamecube-start-context`).
  - Pantalla KEY CONFIG (`DisplayOptionPlateLevel1`, `adv.c:2990`): 12 etiquetas con posiciones fijas. Decision pendiente: una imagen completa por tipo, o armarla por piezas desde el atlas de GameCube.
  - Por verificar: nombres de las 18 acciones, donde se lee SELECT (no esta en las tablas A a C), y el tipo C (el gatillo R hace de forward y run, necesita emular un stick analogico).
- Capa de acciones tipo Steam Input, mas general: para despues de los glifos y los presets de GameCube.

## Notas 2026-12-18 (rama fix/map-ui, de optimizacion)

### Pantalla de ajuste (feat/ingame-tuning, sin tocar por ahora; el usuario retoca el atlas)
- Izquierda/derecha no deben ciclar: en "ADJUST VIA TV MONITOR" izquierda no hace nada y derecha va a GAME; en "ADJUST VIA GAME" derecha no hace nada e izquierda va a TV. (L1/R1 igual.)
- Opt para que el valor por defecto de NTSC al restablecer sea 100 en vez de 0 (el defecto sigue siendo 0).
- Brillo del texto: viene del atlas (seleccionado = pixeles del atlas sin tocar; no seleccionado = alfa al 50 %); se arregla bajando el brillo en el atlas.
- "Complete", "Limited", "default", la pregunta y YES/NO: el usuario retoca el atlas por la mascara.

### Mapa del juego (esta rama)
1. [0.9.326, rama fix/map-tex-key, SIN PROBAR] Causa hallada: `njLoadTexture` comparte la entrada de la tabla con otra textura de Gindex 0 ya cargada (SearchNumber con banco -1); el mapa tiene ahora clave propia. Texto original del pendiente: La textura 2898f35ad5f8aa00-1fdbe140dfe539c9-00001dd3 (mapa, Gindex 0, 128x128) en un cuarto se sustituye por otra cosa: los graficos de la textura no salen. Hipotesis (sin confirmar): colision de Gindex 0 / banco -1 en la tabla de texturas, o la textura se registra con bhSetMemPvpTexture desde un puntero a un buffer (map_bufP) que se reutiliza. Hace falta el cuarto y un log con hd_textures_log=1 abriendo el mapa.
2. Orden de profundidad del mapa: las lineas magenta de las escaleras tienen problema de profundidad/OT en un cuarto, y los marcadores de puertas, puntos de guardado y baules parpadean al entrar o salir del zoom en algunos mapas. Se ve tambien (segun el usuario) fuera del port. Hace falta una rafaga (burst) con el zoom.

- [2026-12-19] Mapa: parpadeo de puertas, rombo y escalones, y escalones sobre muro (PRISON 1F, MILITARY TRAINING 1F). Causa hallada en la rafaga d53589b8: model_precise=1 deja el Z de screen_space=3 decimal; 0.9.320 lo trunca a entero solo mientras corre el mapa (`map_z_int`). 0.9.321: los draws del mapa ya no hacen test ni escritura de Z; el usuario confirmo que el parpadeo se corrigio. Sigue abierto: textura 2898f35a... sobrescrita en un cuarto.
- [2026-12-19] Mapa: escaleras corridas su ancho (MILITARY TRAINING 1F, y otras segun el usuario). RESUELTO en 0.9.325, confirmado por el usuario con el log 587b0a9f: ahora todos los objetos con Y=90 salen con `ang=(0,16384,0)`. Causa: ver DEVELOPMENT_LOG.md, seccion 0.9.325. Un intento previo (`map_rot_zyx`, otro orden de giros) no servia y se revirtio.
- Mapa, pendiente para quien siga: un objeto del cuarto 7 sale con `ang=(32768,0,32768)` (paletas 4 y 6). Con Y=0 no hay gimbal lock, asi que probablemente es el dato real; no se ha mirado.
- [2026-12-19] Texturas globales con la misma Gindex: la textura del mapa (Gindex 0) tiene clave propia desde 0.9.326 (`pcTexGindexOverride`, 0x3FFFFF0 en map.c). Si otra textura global se ve sustituida por otra al cambiar de cuarto, sospechar lo mismo: (1) `njLoadTexture` comparte la entrada cuando `SearchNumber` coincide (banco -1 coincide con cualquiera) y (2) `Ps2ReplaceTexAddr(gindex, dir)` actualiza TODAS las entradas con esa Gindex al compactar la memoria de texturas (deduccion por lectura, no visto en un log). Posible mejora, no hecha por riesgo: pasar el numero fijo a una constante con nombre en un encabezado y aplicarlo a otros recursos globales.

## Notas 2026-12-22 (por hacer)

- **Fusionar `feat/ingame-tuning` a `optimizacion` cuando este lista** (0.9.325, sin fusionar; el usuario retoca el atlas). Antes: arreglar que izquierda/derecha no ciclen entre ADJUST VIA TV MONITOR y GAME, y el opt para que NTSC se restablezca a 100 (ver notas del 2026-12-18). Hoy `ingame_tuning` no hace nada en `optimizacion`.
- **Volver a tener dos tarjetas de memoria, para 30 slots en total** (no para leer archivos MCR; el formato de datos no cambia). Estado actual: `pc/src/pc_mc.c` simula una sola tarjeta siempre presente y formateada en el puerto 0 (la carpeta `saves/`, o `saves=` del INI, o `RECVX_SAVES`); el resto de puertos se rechaza (`sceMcGetInfo` devuelve sin tarjeta si `port != 0`). El commit `f61cbc05` ("PC: saving and loading without memory cards") ademas se salta las pantallas de seleccion de tarjeta y crea el primer guardado sin preguntar.
  - Idea: una segunda carpeta como segunda tarjeta (por ejemplo `saves2`, con clave propia en el INI), mapeada al puerto 1 o al slot 2, con las mismas reglas (archivo temporal y renombrado al cerrar).
  - Por verificar: cuantos slots usa el juego por tarjeta (el usuario habla de 30 en total, o sea 15 por tarjeta), como elige la tarjeta la pantalla de guardar/cargar (`ps2_MemoryCard..c`, `ps2_SystemSaveScreen.c`) y si hay que recuperar la pantalla de seleccion de tarjeta que `f61cbc05` omite o basta con un selector propio de PC.
  - Cuidado: no romper las partidas existentes de `saves/`; la tarjeta 1 debe seguir siendo esa carpeta.


- [2026-12-25] Idea del usuario: ordenar por CPU (OT con orden por software, como los ports de PC de los RE antiguos) en lugar de los microajustes de profundidad. Sin hacer. Comprobaciones previas: (1) ya hay una cola con orden por CPU para lo transparente; la idea seria extenderla; (2) el orden por poligono no resuelve geometria que se cruza, asi que el z-buffer se queda y lo que se ordenaria seria el desempate; (3) no arregla los puntos blancos de doble cara (el hueco deja ver la cara interior, el orden no cambia eso). Experimento barato: simular el orden por CPU sobre las rafagas F8 ya capturadas y contar que pares de dibujos cambian de orden respecto al actual, antes de tocar el juego.

## Notas 2026-12-28 (orden de trabajo acordado)

1. **Ahora: pasada con UBSan en Linux** (`make SANITIZE=1`, ver `DEVELOPMENT_LOG.md`). El usuario la juega y pasa la salida de `pc/tools/ubsan_summary.py`; despues se arreglan los lugares reales.
2. **Cerrar lo casi listo en 32 bits**: `feat/ingame-tuning` (pestanas, valores 0 a 100 con filtro NTSC; faltan los activos del atlas), ajuste de scanlines por textura, y el sistema de controles con remapeo mas completo (glifos por familia ya hechos; falta la capa de acciones y el remapeo de GameCube). Merge de `linux/build-32` a `optimizacion` cuando el usuario lo apruebe (es un avance rapido; mirar en Windows el recorte de bordes y los giros de 180 grados).
3. **Al final: 64 bits** (decision del usuario, 2026-12-28). Misma rama y mismo codigo: 32 y 64 bits conviven, y la unica diferencia es con que se compila. Plan y cifras en `coord/AUDITORIA_64BIT.md` (red de seguridad con el hash de los `.o` de 32 bits, luego familias 1 y 4, `EXP0_PTR`, reubicacion de archivos tipo por tipo, formato de partidas guardadas, `#define long`). Mac arm64 ademas pide la capa SIMD de `coord/ANALISIS_PORTABILIDAD.md`.
   - **Regla para el codigo nuevo desde ya:** nada de `(int)puntero` ni `(int)` sobre direcciones (usar `uintptr_t`), y nada de punteros dentro de estructuras que se leen de archivo. Asi lo nuevo no suma sitios a los 522 de la auditoria.
   - Las partidas guardadas tienen que ser identicas en 32 y 64 bits (por auditar).
- [2026-12-31] RESUELTO (0.9.384/0.9.385): triangulos con color distinto en los bordes de pantalla (cuarto de la bocina, esquina del pasillo). Eran poligonos
  recortados por el scissor: `pcScissorClipPlane` interpolaba color y niebla con el parametro de espacio de vista y la GS lo hace lineal en pantalla.
  Ahora usa el parametro de pantalla (`scissor_color`, defecto 1). Hipotesis descartadas en el camino (con prueba del usuario): filtro ADC, descarte por
  fNz, orientacion con perspectiva, ambiente del modo 8, sombreado plano; sus interruptores se quitaron en la 0.9.385 (siguen en el historial de git).
  Se conservan `scissor_tint` (poligonos recortados en magenta) y `burst_dump_verts` (todos los vertices en la rafaga), ambos desactivados por defecto.
- [2026-12-31] ABIERTO: el cuadro del borde inferior de la consola en esa misma cinematica. Se ve igual en PS2, pero no deberia aparecer en escena;
  `scissor_color` no lo cambia. Sin investigar. De work/cnk-geometry-b13 sin revisar: `pcCnkOptShade` escribe distinto los modos 5, 7 y 10 que nuestro `color_mode`.
- [2027-01-01] Cortes de audio ADX en GL (Linux) en rm_5000 y rm_5001: la causa era `-flto` en el build local del usuario (gcc 16.2.1, `-O3 -march=bdver2 -mtune=bdver2`). Con las mismas banderas sin `-flto` desaparecen el problema y los avisos. El Makefile y el CI del repo no usan `-flto`, asi que los ejecutables de CI no estaban afectados. Hipotesis descartadas por los logs de 0.9.391: servidor ADX ocupado (0 despertares perdidos), limitador del mezclador (2..16 muestras por resumen) y colchon de audio. Las ramas `diag/audio-limiter` (0.9.390) y `fix/adx-queue` (0.9.391/0.9.392) se hicieron sobre esas hipotesis y no se fusionaron; no hacen falta.
- [2027-01-01] Con `-flto` gcc avisa `-Wlto-type-mismatch` en 7 simbolos cuya declaracion no coincide con su definicion: `syTmrGetCount`, `syRtcInit`, `syRtcGetDate`, `sceSifAllocIopHeap` (int frente a void*), `njUserMain`, `bhEne03_Collision` (void frente a ATR_WORK*) y `bhSetEffParticle` (void frente a O_WRK*). En i386 suelen ser inocuos sin LTO, pero con LTO el compilador puede optimizar suponiendo un tipo u otro. No se sabe cual de ellos rompia el audio: no se probo. Corregirlos tambien hace falta para los 64 bits (un puntero no cabe en un int) y permitiria usar `-flto` de forma segura.
- [2027-01-01] `en06.c:348-358`: el bucle da 14 vueltas sobre `BrokenParts`, que tiene 12 elementos (`static char BrokenParts[12]`), asi que lee 2 fuera del arreglo (gcc avisa `-Waggressive-loop-optimizations`). Con `-O3` puede recortar el bucle. Es codigo de un enemigo, no de audio; revisar cuantas piezas debe tener la tabla.
- [2027-01-01] Correccion a la nota de audio ADX de arriba: las ventanas `adx: voz 2 ... sin muestras en N de M llamadas` NO son la firma del defecto audible. El log del multihilo (0.9.389 con `multithread=1`, SDL_GPU, compilado sin `-flto`, `-O3 -march=bdver2`) tiene el mismo patron (38 de 61 ventanas de la voz 2 con mas del 20 % de llamadas sin muestras, 24 con 300 de 300, 14 con hueco maximo de 100 ms) en un build que suena bien. Lo unico comprobado es que el defecto audible desaparece al quitar `-flto`. Que hace la voz 2 en esas ventanas (si es un flujo en PLAYING que reproduce silencio, o uno detenido) sigue sin saberse; no hace falta resolverlo salvo que vuelva a oirse mal.
