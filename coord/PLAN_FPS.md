# PLAN FPS - de 30 a 60 / 120 / 240 fps (preparado 2026-12-02, SIN ejecutar)

Base: rama `optimizacion`, 0.9.236. Objetivo del usuario: no quedarse en 60; explorar 120-240. Regla del proyecto: los fotogramas "reales" (los que calcula el juego) deben seguir siendo IDENTICOS a la GS; todo lo nuevo es opt-in por INI (por defecto apagado) y revertible.

## 1. Diagnostico (hechos medidos en el arbol, no hipotesis)
- El juego simula a **30 Hz**: `Ps2SwapDBuff` (`ps2_NaSystem.c:70`) espera `Ps2_vcount >= 2` (VBLANK emulado a 59.94 Hz por reloj real, `pc_kernel.c:40`) y llama una sola vez a `pcVideoPresent` (`pc_platform.c:975`, un unico `SDL_GL_SwapWindow`). **Presentacion = logica = 30 fps** (notas 0.9.135: todos los tramos a 33.4 ms, GPU esperando 0.1 ms).
- El coste esta en la **CPU, hilo unico**: sala del agua `draw-model` 23 ms medio / 35 max (room geometry 10.3, agua 6.2, CNK plist 9.8 con 113 chunks), hash de texturas 5.5 ms/frame, ~128 binds/frame. En escenas pesadas ya no cabe en 16.7 ms: **subir la tasa de simulacion es inviable** (todos los temporizadores del juego cuentan fotogramas de 30 Hz) y subir solo el render no basta sin atacar la CPU.
- Conclusion de arquitectura: 120-240 fps solo se alcanza **desacoplando presentacion y logica**: la logica sigue a 30 Hz y la GPU presenta N-1 fotogramas intermedios por cada fotograma real, **sin coste de CPU por fotograma intermedio**.

## 2. Diseno propuesto (interpolacion en GPU sobre listas de dibujo nativas)
El renderer ya recibe datos nativos (`PcNativeVertex` + `PcNativeDrawState`, posiciones ya transformadas por la VU nativa). Idea:
1. Capturar por fotograma real la lista de dibujos (estado + vertices) en buffers de GPU. Mantener los dos ultimos (N-1 y N).
2. Emparejar dibujos entre N-1 y N por clave estable: (indice en la lista, topologia, n. de vertices, textura/CLUT, hash de estado). Sin pareja -> sin interpolar (se usa N).
3. El vertex shader recibe posicion A (N-1) y B (N) y `uT` (0..1): `pos = mix(A,B,uT)`. Un fotograma intermedio = repetir los draw calls con otro `uT`: CPU casi nula.
4. Presentar a la cadencia del monitor (`fps_target` = multiplo de 30 o tasa del monitor): 60 = 1 intermedio, 120 = 3, 240 = 7. `uT` por tiempo real transcurrido, no por conteo.
5. Interpolacion (no extrapolacion): la imagen mostrada va ~1 fotograma logico (33 ms) por detras. El juego original ya tiene esa latencia a 30 Hz; se medira y se documentara.
Descartado: (a) subir la logica a 60/120 Hz (ver s.1); (b) extrapolar (artefactos, y camara fija con cortes); (c) interpolacion a nivel de matrices de objeto/huesos (requiere identificar cada objeto y re-animar; mucho mas invasivo que lo anterior).

## 3. Fases (un commit y version por paso; cada fase con prueba del usuario antes de la siguiente)
| Fase | Contenido | Cambia render real | Prueba |
|---|---|---|---|
| F0 Medicion | Tabla fija de escenas (menu, sala normal, sala del agua, combate, FMV) con `PROFILE` ya existente + tiempo de GPU (`ARB_timer_query`, GL 3.3) + histograma de tiempo de fotograma; log nuevo `FRAMEBUDGET`. `vsync=0` para ver el limite. | No | log del usuario; define si basta GPU-side o hace falta hilo de render |
| F1 Presentacion desacoplada | Bucle de presentacion independiente de `Ps2SwapDBuff`: re-presentar el ultimo fotograma a la tasa del monitor (sin interpolar). Hilo de render solo si F0 lo exige (GL en un unico hilo; productor de listas en otro). | No | presentacion = Hz del monitor, logica sigue en 29.97; imagen identica |
| F2 Captura/replay | Grabar lista de dibujos de N y rejugarla. Verificar replay del fotograma N == render directo (hash de pantalla, como F8). | No | A/B con captura de pantalla; 0 diferencias |
| F3 Interpolacion | Emparejado + `mix` en shader + `uT`; clave INI `frame_interp=0/1`. UI 2D: no se interpola (se dibuja la de N encima). Cortes de camara: detectar y no mezclar. | Solo intermedios | ojo + capturas en escenas con camara fija y cortes |
| F4 Tasa objetivo | `fps_target`, ritmo por vsync del monitor, mezcla `uT` por tiempo; limites 60/120/144/240 | Solo intermedios | monitor del usuario |
| F5 Casos especiales | RTT (agua/espejos/sombras), motion blur, copias de pantalla, transparentes con OT por Z media, FMV (se mantiene el fotograma), pantallas negras/fundidos | Solo intermedios | lista de escenas de F0 |

## 4. Riesgos conocidos
- **Camara fija con cortes** (CVX): al cambiar de camara no se debe mezclar; la senal fiable es el cambio de camara/sala del juego (a localizar en F3), no un umbral de desplazamiento solo.
- Dibujos cuyo numero cambia entre fotogramas (particulas, efectos): sin pareja -> se dibujan solo de N (aparecen sin fundido; aceptable).
- Orden de transparentes (OT por Z media) puede cambiar entre N-1 y N: se usa el orden de N.
- Texturas animadas / paletas subidas cada fotograma: los intermedios usan las de N (leve salto, no ghosting).
- Memoria de GPU/ancho de banda a escala alta (GTX 1050 Ti): medir en F0 con `scale` grande.
- Latencia de entrada +33 ms respecto al render directo: mostrar en F0/F3 y dejar `frame_interp` opcional.

## 5. Datos del usuario (respondidos 2026-12-02)
- Monitor: **60 Hz, sin G-Sync ni FreeSync**. Consecuencia: con vsync no se ve nada por encima de 60 y sin vsync hay tearing => **objetivo practico = 60 fps** (30 -> 60, 1 intermedio por fotograma real). 120/240 quedan en el diseno solo para otro monitor; F4 se simplifica a `fps_target=60` (y mantener 30 = apagado).
- (CORREGIDO por F0, ver s.8: la latencia extra es 0 ms mientras B este listo antes del 1er VBLANK.) Latencia teorica sin esa holgura: con k presentaciones por fotograma logico, B se muestra ~(k-1)/k x 33.4 ms mas tarde que ahora: **k=2 (60 fps) = 16.7 ms**, k=4 = 25 ms, k=8 = 29 ms. Es opt-in (`frame_interp`), apagado por defecto.
- Escenas lentas: ninguna; el juego corre al tope de 30 fps en todas partes ("solo que corre a 30fps"). El problema es la cadencia, no el rendimiento: F0 se reduce a confirmar el margen del fotograma real (CPU/GPU < 33 ms) en las 5 escenas de siempre (menu, sala normal, sala del agua, combate, FMV) y a medir el coste de la captura/replay (F2), que es lo que decide si 60 fps interpolados caben.
- Con 60 Hz y CPU hilo unico, F0 decide ademas si el fotograma real cabe en 33 ms en todas las escenas (si no, el 60 interpolado tambien tropieza).

## 6. Reglas
Opt-in por INI y apagado por defecto; con la opcion apagada el programa es identico al actual (comprobar con hash de pantalla). Un commit por fase. Solo MSVC por CI de Windows del usuario; `pc_prefix.h` redefine `long` (ver `NATIVE_LONG`); GLSL nunca compilado localmente. Complementa (no sustituye) el hash de texturas en paralelo anotado tras 0.9.158 (`claude_notes.md`), util para reducir CPU si F0 muestra que el fotograma real no cabe en 33 ms en alguna escena.

## 7. F0 - protocolo de medicion (rama experimental `optimizacion-fps`, 0.9.237)
Implementado: linea `FRAMEBUDGET` en el log cada 5 s (`pc_platform.c`, medida alrededor de la espera de 2 VBLANK en `Ps2SwapDBuff`): CPU ocupada antes de la espera (media / p95 / max), espera ociosa, tiempo de presentacion, margen del presupuesto de 33.4 ms y fotogramas que se pasan (espera < 1 ms). Siempre activa, solo lee; no cambia el comportamiento.
El tiempo de GPU ya existia (`PROFILE gpu scene` / `PROFILE gpu passes`, con `debug=1` + `profile_game=1` en el INI; ver `pc_renderer.c` "Tiempo de GPU de la escena"): no se repite.
Protocolo para el usuario: arrancar con `debug=1` y `profile_game=1`, quedarse ~30 s en cada escena (menu, sala normal, sala del agua, combate, FMV) y enviar el log. Lectura: si `headroom` >= ~8 ms en todas las escenas, el fotograma real deja sitio para capturar y reproducir listas de dibujo (F2) en el mismo hilo; si no, F1 exige hilo de render.

## 8. RESULTADO F0 (log del usuario, 0.9.237, 286 ventanas de 150 fotogramas = 42 744 fotogramas, escenas variadas, 1280x960 con render 640x480)
CPU (hilo unico), por fotograma logico de 33.4 ms:
- ocupada antes de la espera: media por ventana mediana **5.2 ms**, p90 10.1, peor ventana 15.1; p95 de fotograma: mediana <8 ms, p90 <13 ms. Margen de presupuesto (33.4 - busy - present): mediana 28.1, p10 23.1, **minimo estable ~18 ms** (la unica ventana negativa es el arranque: `present` 77 ms).
- overruns: 15 de 286 ventanas, 1-2 fotogramas de 150 (<=1.3%), todos en cargas puntuales (texturas/CLUT al cambiar de sala, inicio de FMV), nunca sostenidos.
GPU (`PROFILE gpu scene`, 356 ventanas): mediana 8.1 ms, p75 13.6, p90 19.7, pico 24.5 ms de media (59 ventanas > 16.7). OJO: `TIME_ELAPSED` abarca de BeginFrame al presentado e incluye los huecos en que la GPU espera a la CPU (el "CPU de la escena" medido es 33.28 ms = todo el intervalo), asi que NO es el coste real de la GPU. En las ventanas mas pesadas hay 12-18k vertices, ~2600 draws y 377 lotes por fotograma: carga minima para una GTX 1050 Ti a 640x480. El coste real de repetir un fotograma se mide en F2 (repetir la lista K veces seguidas con `GL_TIME_ELAPSED`).
CONCLUSIONES:
1. **No hace falta hilo de render (F1 hilo): se descarta.** La CPU termina el fotograma real en ~5 ms de media y se pasa ~28 ms esperando el 2o VBLANK.
2. **CORRECCION sobre la latencia** (s.5): el juego ya tiene B calculado casi siempre antes del 1er VBLANK de su intervalo (busy < 16.7 ms) y hoy lo deja esperando hasta el 2o. Con `A -> mid(A,B) -> B`, mid se presenta en el 1er VBLANK y B en el 2o, **exactamente cuando B se presenta hoy: latencia extra 0 ms**. Condicion: B listo (CPU + GPU) antes del 1er VBLANK. Si no (busy > ~15 ms, ~2-5% de fotogramas y las cargas), ese fotograma se presenta como hoy (sin intermedio) o repitiendo A.
3. El intermedio se genera dentro de la espera de `Ps2SwapDBuff` (`pcFrameWaitBegin/End`), en el mismo hilo y contexto GL.
4. Siguiente: F2 (captura/replay) con microbenchmark de GPU para confirmar que B + mid caben en 16.7 ms por intervalo; con los 18-28 ms de margen de CPU no es el cuello.

## 9. F2 implementado (rama `optimizacion-fps`, 0.9.238) - SIN COMPILAR ni probar
- Nuevo `pc/src/pc_frame_rec.c` + `pc/include/pc_frame_rec.h`: grabador de las llamadas publicas `pcRenderer*` (6 funciones de dibujo con copia de vertices y estado, ajustes de estado, flush transparente, sombras, copia a textura de render). El estado persistente (proyeccion, escala, color de limpieza, profundidad, scissor, niebla, mezcla 1 y 2, combinacion de textura, textura enlazada) se fotografia en `BeginFrame` y se reaplica al repetir. Ganchos `PCREC(...)` de una linea al inicio de cada funcion publica de `pc_renderer.c`; con `frame_replay=0` (defecto) cada gancho es un `if` sobre un entero.
- `pc_renderer.c`: el reinicio del destino de `BeginFrame` pasa a `frame_target_reset()` (mismas lineas, reutilizada por la repeticion). Verificador: al empezar `pcRendererPresent` lee el fotograma (A); al terminar lo repite en el mismo destino, lo lee (B) y compara RGB; luego repite 8 veces con `GL_TIME_ELAPSED`. Cada 60 fotogramas escribe `FRAMEREPLAY frame=.. cmds=.. draws=.. verts=.. arena=.. mutations=.. overflow=.. | RGB pixels differing N of M (max channel diff, bbox) | CPU replay .. ms | GPU .. ms per replay`.
- Lectura: `differing = 0` => la lista capturada reproduce el fotograma (base valida para interpolar). `mutations > 0` => se actualizo/copio una textura a mitad de fotograma (la repeticion final puede diferir en esos dibujos; es lo que mas probablemente produzca diferencias). `GPU ms per replay` = coste real de un fotograma extra; debe sumar con el del original por debajo de 16.7 ms.
- Prueba del usuario: compilar la rama, `frame_replay=1` en el INI, ~30 s por escena (menu, sala normal, agua, combate, FMV), enviar el log (solo lineas `FRAMEREPLAY` bastan).

## 10. RESULTADO F2 (log 9cfc5008, 0.9.238, 67 comprobaciones, render 1920x1440 = escala 3x)
- **Fidelidad**: 63 de 67 repeticiones dan **0 pixeles distintos** (de 2 764 800), con escenas de hasta 1 473 dibujos / 8 795 vertices. La lista grabada reproduce el fotograma.
- Las 4 diferentes (fotogramas 1320-1500, `mutations=1`): 2 425 px en una zona de 166x20 px arriba a la derecha (bbox 1709,41-1875,60), canal max 151-199. Causa: una textura actualizada a mitad de fotograma (`pcRendererUpdateTextureRGBA`); al repetir al final todos sus dibujos veian el contenido final. Otros 14 fotogramas con `mutations=1` salieron exactos (el orden actualizar->dibujar daba igual).
- **Coste real de GPU de una repeticion**: media 2.19 ms, **max 5.08 ms** a 3x (0.23-5.1 ms; peor caso 1 262-1 473 dibujos). Confirma que el "24 ms" de `PROFILE gpu scene` era espera de CPU. CPU de repeticion: 0.01-0.97 ms. Sin desbordes de memoria; arena maxima ~0.5 MB.
- Conclusion: B + intermedio caben de sobra en 16.7 ms de GPU (peor caso medido ~5 ms + el del fotograma original). **F2 cumple su objetivo.**
- 0.9.239 (F2.1): las actualizaciones de textura se graban con sus pixeles y se repiten EN ORDEN (`updates recorded` en la linea FRAMEREPLAY). Limite conocido: dibujos anteriores a la primera actualizacion de esa textura veran el contenido de salida del fotograma anterior solo si ya estaba asi; si aun asi quedan diferencias, hace falta fotografiar el contenido inicial de esa textura. Prueba: repetir el log con 0.9.239; esperado 0 diferencias, incluida la zona 1709,41-1875,60.

## 11. F2.1 resultado (log 05f2832f, 0.9.239) y F2.2 (0.9.240)
- 82 comprobaciones: **78 exactas, 4 con diferencias** (fotogramas 1320-1500, 2 418 px, misma zona 1709,41-1875,60), a pesar de grabar y repetir en orden la actualizacion de textura (`updates recorded 1`). Causa: los dibujos ANTERIORES a esa actualizacion usaron el contenido que la textura tenia al empezar el fotograma; al repetir al final solo existia el final. 27 de 31 fotogramas con mutaciones salieron exactos.
- GPU por repeticion: media 2.47 ms, max 5.33 ms (1 493 dibujos / 8 908 vertices max); CPU de repeticion max 1.27 ms; arena max 0.5 MB; sin desbordes.
- 0.9.240 (F2.2): el grabador guarda la ultima subida conocida de cada textura que el juego actualiza (hasta 64) y, en la primera actualizacion de una textura en el fotograma, guarda su contenido anterior como "contenido inicial"; `ApplyInitialState` lo restaura antes de repetir. Limite: solo funciona si esa textura ya se habia actualizado antes (dinamica que se sube cada fotograma: es el caso). Esperado: 0 diferencias.

## 12. F3 - DISENO (decisiones tomadas 2026-12-03) y estado
Hecho y probado en gcc (sin GL): `pc/src/pc_frame_interp.c` + `pc/include/pc_frame_interp.h` + `pc/tools/test_frame_interp.c` (9 casos: movimiento pequeno, insercion de un dibujo, corte por salto, cambio de escena, UI sin 3D, salto aislado, mezcla x,y con z/u de B, t=1 identico a B, sin fotograma previo). Comando: `gcc -I pc/include pc/tools/test_frame_interp.c pc/src/pc_frame_interp.c -lm -o test_frame_interp`. Aun NO lo usa el juego.
DECISIONES:
1. **Que se mezcla**: solo `x,y` de los vertices con `screen_space` 2, 3 y 4 (posicion de pantalla ya dividida => la mezcla lineal es valida). `z, q, u, v, color, niebla` = los de B. `screen_space` 0 (espacio de vista) y 1 (2D/UI) se dibujan tal cual en B: **la interfaz no se mueve**. Se hace en CPU (copia de los vertices con `pcInterpVertices`, ~0.1 ms): **sin tocar shaders** (GLSL sin compilar localmente = riesgo evitado).
2. **Emparejado**: clave (topologia, n. vertices, textura, screen_space, textured, mezcla, test y escritura de profundidad); busqueda hacia delante en A con ventana de 32 dibujos, monotona (una insercion/borrado no rompe el resto). Sin pareja => se usa B.
3. **Cortes de camara**: sin intermedio (se presenta como hoy) si menos del 50% de los dibujos 3D tienen pareja, o si mas del 35% de los emparejados se mueven >96 px de 640x480 entre fotogramas, o si no hay 3D / no hay fotograma previo. Un dibujo aislado con salto grande no se mezcla pero no provoca corte. Umbrales en `pc_frame_interp.h`.
4. **Latencia 0** (s.8): el intermedio se genera cuando B esta listo y el juego aun espera el 2o VBLANK; solo si B esta listo antes del 1er VBLANK (`Ps2_vcount == 0` al empezar la espera); si no, se omite ese intermedio.
INTEGRACION con GL (F3b, siguiente; necesita CI + prueba):
 a. Grabador con dos listas (anterior y actual) que se intercambian en `pcFrameRecFrameBegin`; el modo de grabacion pasa a bits (1 = verificar F2, 2 = grabar para interpolar); INI `frame_interp=0/1` (defecto 0).
 b. Segundo conjunto de destinos (framebuffer, color, profundidad, mascara de sombras) y `pcRendererSelectTargetSet(0/1)`; el intermedio se repite en el 1 y se presenta desde ahi; desactivar el desenfoque de movimiento durante el intermedio.
 c. En `Ps2SwapDBuff`, al empezar la espera: `pcRendererFlushTransparent()` (equivale al de `pcVideoPresent`, nada dibuja entre medias) y, si `Ps2_vcount == 0`: planificar, repetir con las listas mezcladas (t=0.5), `pcRendererPresent` + swap del conjunto 1; despues seguir la espera y presentar B desde el conjunto 0 como hoy. Cuidado: la cola de transparentes y la de textura de render son globales (el flush previo la deja vacia antes de repetir).
 d. Verificacion: con `t=1` el intermedio debe ser identico a B (comparacion como F2); linea de log `INTERP` cada 5 s: intermedios generados / cortes / omitidos por tarde, dibujos mezclados y rechazados.

## 13. F3b implementado (0.9.242) - COMPILA en gcc (sintaxis), SIN probar en juego
INI `frame_interp=1` (defecto 0; bits del modo de grabacion: 1 = verificar F2, 2 = interpolar). Flujo en `Ps2SwapDBuff`: `pcFrameWaitBegin` -> `pcFrameInterpPrepare(Ps2_vcount)`: si `vcount != 0` (fotograma tarde) no hay intermedio; si no: `pcRendererFlushTransparent` (completa B), plan (`pc_frame_interp`), si no es corte: `pcRendererSelectTargetSet(1)` (crea el 2o conjunto de destinos la primera vez; 33 MB a 3x), `pcRendererRenderInterp(0.5)` repite la lista de B con x,y de los dibujos 3D mezclados con los de A; se espera el 1er VBLANK y `pcFrameInterpShow` presenta (`pcVideoPresentMid`) y vuelve al conjunto 0; se espera el 2o VBLANK y `pcVideoPresent` presenta B como siempre.
Cambios: `pc_frame_rec.c` con dos listas (actual/anterior) intercambiadas en cada `FrameBegin`, replay con vertices mezclados, `pcFrameInterpPrepare/Show`; `pc_renderer.c`: `TargetSet`, `pcRendererSelectTargetSet`, `pcRendererRenderInterp`, el desenfoque de movimiento se omite en el intermedio, el verificador F2 no actua sobre el conjunto 1, `create_targets` destruye el 2o conjunto si cambia el tamano; `pc_platform.c`: `pcVideoPresentMid`; `ps2_NaSystem.c`: gancho de 8 lineas.
Comprobado aqui: sintaxis de `pc_renderer.c` y `pc_frame_rec.c` con gcc (-Wall: 0 avisos nuevos respecto a HEAD), prueba unitaria de `pc_frame_interp` (9 casos). NO comprobado: ejecucion (GL), MSVC.
Prueba del usuario: compilar `optimizacion-fps`, INI `frame_interp=1` (y opcionalmente `frame_replay=0`), jugar 1-2 minutos en: sala normal con camara fija y con cambios de camara, combate/movimiento de personajes, menus, un video; enviar el log (basta buscar `INTERP`). Lectura: `intermediates` alto y `too far` bajo = funciona; `cuts` en cada cambio de camara = bien; `late` alto = B no esta listo antes del 1er VBLANK (no se interpola esos fotogramas). Visual: fluidez a 60 fps, sin dobles imagenes ni tirones; si hay artefactos, describir donde y cuando. Aviso: el contador de FPS del titulo cuenta fotogramas del juego (30), no los intermedios.

## 14. RESULTADO F3b (log db65ffb2, 0.9.242, frame_interp=1, 51 ventanas de 150 fotogramas, 1280x960)
- Funciona mecanicamente: **5 533 intermedios generados**; 40 de 51 ventanas con 3D; en escenas 3D normales 145-150 de cada 150 fotogramas llevan intermedio. 97.5% de los dibujos 3D mezclados (4 980 964 de 5 073 502); 21 345 "too far" (0.4%) no mezclados.
- Cortes 2 113: las ventanas sin 3D (menus, carga, video: `3D draws 0`) = cortes esperados, se presentan como antes; en 3D, cortes en cambios de camara/sala (ventanas 8, 12-13, 28, 32, 36-40: 11-80 cortes). Tarde: 3 en total.
- **Sin coste en el ritmo del juego**: CPU ocupada mediana 5.7 ms (antes 5.2), p95 <9 ms, overruns 8 de 7 685 (0.10%, solo cargas); el log de fps sigue en 33.4 ms por fotograma (el intermedio se genera en la espera ociosa).
- NO medido por log: el aspecto visual (fluidez, dobles imagenes, tirones) -> pendiente de la valoracion del usuario.
- Pendiente de afinar si hay artefactos: umbral `PC_INTERP_FAR_PX` (96), fraccion de corte, interpolar tambien `screen_space` 0/1 si algun 3D no se mueve.

## 15. Flickering de geometria (prueba usuario 0.9.242) -> arreglo 0.9.243 (sin probar en juego)
Informe: "se ve mas fluido, pero la geometria sufre flickering, como si los calculos estuvieran mal". Hipotesis (no verificadas): (1) emparejado por orden entre dibujos con la misma clave (textura/n. vertices/estado) pero otra malla: el orden de los dibujos (OT/Z) cambia entre fotogramas y se mezclaba una malla con otra durante un fotograma; (2) dibujos "too far" dejados en B mientras sus vecinos van a medio camino -> grietas; (3) semantica de vertices en modos 3/4 (u,v premultiplicadas por Q).
Cambios: pareja solo si ademas las u,v (crudas o u/q) coinciden en todos los vertices (misma malla); `far_px` 96 -> 256 (con identidad confirmada un salto grande es movimiento real); corte del fotograma si la mediana del desplazamiento supera `cut_median_px` (48); parametros por INI para aislar la causa:
- `interp_modes` (bitmask decimal de screen_space a mezclar; defecto 28 = modos 2,3,4; 4 = solo 2, 8 = solo 3, 16 = solo 4, 0 = ninguno: debe verse igual que sin mezcla pero con el 2o fotograma duplicado)
- `interp_far_px` (256), `interp_cut_px` (48), `interp_uv_check` (1; 0 = emparejado antiguo), `interp_t_percent` (50; 100 = intermedio identico a B, prueba de identidad)
Log: `INTERP` ahora incluye `other mesh` (rechazados por malla distinta) y la mediana media de desplazamiento; al arrancar se loguea la configuracion.
Pruebas diagnosticas sugeridas si persiste: `interp_modes=0` (si parpadea => no es la mezcla: es el 2o fotograma/render), `interp_t_percent=100` (si parpadea => replay/estado, no el calculo), luego modos de uno en uno.
Comprobado: test unitario (14 casos) y sintaxis gcc de `pc_frame_rec.c`; MSVC/GL no.
