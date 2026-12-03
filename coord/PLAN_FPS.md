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
- Latencia: con k presentaciones por fotograma logico, B se muestra ~(k-1)/k x 33.4 ms mas tarde que ahora: **k=2 (60 fps) = 16.7 ms**, k=4 = 25 ms, k=8 = 29 ms. Es opt-in (`frame_interp`), apagado por defecto.
- Escenas lentas: ninguna; el juego corre al tope de 30 fps en todas partes ("solo que corre a 30fps"). El problema es la cadencia, no el rendimiento: F0 se reduce a confirmar el margen del fotograma real (CPU/GPU < 33 ms) en las 5 escenas de siempre (menu, sala normal, sala del agua, combate, FMV) y a medir el coste de la captura/replay (F2), que es lo que decide si 60 fps interpolados caben.
- Con 60 Hz y CPU hilo unico, F0 decide ademas si el fotograma real cabe en 33 ms en todas las escenas (si no, el 60 interpolado tambien tropieza).

## 6. Reglas
Opt-in por INI y apagado por defecto; con la opcion apagada el programa es identico al actual (comprobar con hash de pantalla). Un commit por fase. Solo MSVC por CI de Windows del usuario; `pc_prefix.h` redefine `long` (ver `NATIVE_LONG`); GLSL nunca compilado localmente. Complementa (no sustituye) el hash de texturas en paralelo anotado tras 0.9.158 (`claude_notes.md`), util para reducir CPU si F0 muestra que el fotograma real no cabe en 33 ms en alguna escena.

## 7. F0 - protocolo de medicion (rama experimental `optimizacion-fps`, 0.9.237)
Implementado: linea `FRAMEBUDGET` en el log cada 5 s (`pc_platform.c`, medida alrededor de la espera de 2 VBLANK en `Ps2SwapDBuff`): CPU ocupada antes de la espera (media / p95 / max), espera ociosa, tiempo de presentacion, margen del presupuesto de 33.4 ms y fotogramas que se pasan (espera < 1 ms). Siempre activa, solo lee; no cambia el comportamiento.
El tiempo de GPU ya existia (`PROFILE gpu scene` / `PROFILE gpu passes`, con `debug=1` + `profile_game=1` en el INI; ver `pc_renderer.c` "Tiempo de GPU de la escena"): no se repite.
Protocolo para el usuario: arrancar con `debug=1` y `profile_game=1`, quedarse ~30 s en cada escena (menu, sala normal, sala del agua, combate, FMV) y enviar el log. Lectura: si `headroom` >= ~8 ms en todas las escenas, el fotograma real deja sitio para capturar y reproducir listas de dibujo (F2) en el mismo hilo; si no, F1 exige hilo de render.
