# Auditoria del renderer y del rendimiento (2026-12-31)

Objetivo: separar lo que el juego necesita de lo que es herencia de la PS2, antes de reescribir nada. Este documento no cambia codigo.
Regla: solo se afirma lo que sale del codigo o de un log. Lo demas va en "No verificado".

## 1. Mediciones

Cuatro corridas con `perf_log=1` (columna `interval_ms` = tiempo entre presentaciones; 33.37 ms = 2 refrescos a 59.94 Hz = cadencia normal).

| Corrida | Frames | En cadencia (25-41 ms) | Frames >= 41 ms | De esos, con subidas de textura | Peor |
|---|---|---|---|---|---|
| 0.9.336 GL (7384fe5f) | 20 968 | 99.8 % | 28 | 18 (64 %) | 131 ms |
| 0.9.336 GL (19cfbcf5) | 20 121 | 99.8 % | 24 | 19 (79 %) | 115 ms |
| 0.9.336 GL (c5bf2b21) | 3 914 | 99.2 % | 15 | 9 (60 %) | 96 ms |
| 0.9.384 Vulkan, `profile_game=1` (44947836) | 20 150 | 97.3 % | 546 | 38 (7 %) | 135 ms (+ una pausa de 24 s en la ventana) |

- **En las tres corridas GL, los tirones grandes son rafagas de subidas de textura.** Los peores frames (94-131 ms) suben entre 31 y 74 texturas, 6-26 MB, en un solo frame. En las dos corridas largas las subidas suman ~1 600-1 900 (~360-400 MB) repartidas en ~900-1 200 frames; en la corta, 602 (108 MB).
- **La columna `faults` del CSV es un contador acumulado, no por frame.** No se usa como evidencia.
- **Corrida Vulkan:** 508 frames lentos (41-100 ms) no tienen subidas. `tick_to_present_ms` mediano 2.8 ms (p90 5.6): el trabajo del juego es pequeno, el frame pierde un vblank. Se concentran en ciertos bloques de frames (hasta 86 por cada 1 000). Esta corrida **no es comparable** con las anteriores: usa el ritmo por `vsync_lock` (`vwaits=2`) en lugar de dormir, otro backend, `profile_game=1`, `log=1` y rafagas de 16 frames. Causa sin determinar (ver seccion 5).
- **El backend SDL_GPU no mide tiempo de GPU** (los temporizadores son stubs), asi que un frame limitado por GPU no se distingue de uno limitado por vblank.

## 2. Ciclo de vida de una textura (pc_texture.c, `native_texture_load_impl`)

Se ejecuta en **cada enlace** de textura (cientos por frame en algunas salas).

| Etapa | Que hace hoy | Necesaria en PC? |
|---|---|---|
| Atajo por frame | `bind_memo`: si es la misma superficie y banco en este frame y la CLUT no cambio, se reutiliza | Si, pero su validez se reinicia cada frame |
| Hash de la imagen | `hash_bytes` de la imagen completa (64 KB-1 MB), memoizado **por frame**, hasta 64 imagenes | **Residuo PS2.** Detecta que la VRAM cambio; en PC el origen solo cambia cuando el juego recarga texturas |
| Hash de la CLUT | `hash_bytes` de hasta 1 KB en **cada** enlace, sin memo | Solo hace falta si `vram_clut_generation` cambio |
| Busqueda en cache | `find_entry(gindex, bank)`: recorrido lineal hasta 4 096 entradas | No: deberia ser una tabla hash |
| Decodificar | indices + paleta -> RGBA32 en un `malloc` nuevo | Una vez por imagen, no por paleta |
| Doble comprobacion | tras decodificar, 2 hashes mas de imagen y CLUT (hasta 3 intentos) | Residuo PS2 (el juego podia escribir mientras se leia) |
| Subida a GPU | `pcRendererLoadTextureRGBA` con el RGBA completo | Si, una vez |
| CLUT cambia | se borra la textura y se decodifica y sube otra vez **entera** | **No.** Una imagen indexada (1 byte/pixel) mas una paleta pequena evitaria toda la re-subida |
| Cache | 4 096 entradas por (Gindex, banco); nada se libera al salir de una sala; se expulsa por antiguedad (> 8 frames) | Necesita limite de memoria y liberacion por sala |

Puntos de invalidacion existentes: `ps2_NaTextureFunction.c` lineas 217, 405, 417 y 554 llaman a `pcTextureInvalidateSources()`. Son los sitios donde el juego recarga texturas, y son el gancho natural para "esto cambio".

## 3. Texturas nuevas en gameplay (dato, no hipotesis)

`pcTextureRoomSummary` del log 0.9.384 (19 salas): **869 texturas nuevas, todas "ya en juego", 0 durante la carga.**
Por sala: 1-89 texturas, 2.6-218 ms de CPU en total, la mas lenta una sola textura 25 ms.

Por que: la fase "carga" se marca entre el fin de la lectura de la sala y `bhFinishRoom` (`system.c` 1740-1801), pero en esa fase **nunca se crea una textura nativa**. Se crean de forma perezosa, en el primer dibujo que la usa (`pcNativeTextureLoad`), ya con la sala en pantalla. Es el comportamiento que la PS2 no tenia: alli la subida a VRAM ocurria durante la carga.

## 4. Geometria y pasadas (parcial)

Visto, no medido:
- La geometria CNK pasa por una emulacion en C de las tiras y el recorte de la VU1 (`ps2_Vu1Strip.c` 919 lineas, `ps2_NinjaCnk.c` 2 350, `pc/src/vu/` 726). Es fiel, validada bit a bit en su mayor parte, y es la fuente de los ~760 draws por frame; `work/cnk-geometry-b13` da ~950 porque emite triangulos sueltos.
- Copias pantalla->textura (`pcRendererCopyScreenRectToTexture`) usan un blit en GPU; los `glReadPixels` ya se eliminaron (`pc_renderer.c` 1714). Se disparan desde `ps2_loadtim2.c:90`.
- El orden de capas translucidas usa etiquetas por contenido (`ot_back`), no profundidad.
- **No se ha medido el coste por frame de la emulacion VU1/CNK.** Sin ese numero no se puede decir que sea un problema.

## 5. No verificado / pendiente

- Cuanto cuesta de verdad hashear las imagenes cada frame. `profile_game=1` no emitio lineas `PROFILE texture bind` en el log de la 0.9.384 (0 lineas); hay que averiguar por que antes de confiar en ese desglose.
- Si el juego escribe en el origen de una textura sin pasar por los 4 sitios de invalidacion (texturas animadas, video). De eso depende si se puede dejar de hashear cada frame.
- Causa de los frames de 50 ms de la corrida Vulkan. Hace falta una comparacion controlada: misma sala y guardado, `gpu_driver=opengl|vulkan|direct3d12`, `profile_game=0`, `log=0`.
- El cuadro del borde inferior de la consola: no investigado en esta ronda. No se resolvera cambiando culling ni winding.

## 6. Orden propuesto (nada de esto esta hecho)

1. **Medir antes de tocar:** temporizar en SDL_GPU con una valla por frame (tiempo de GPU aproximado) y arreglar el desglose `PROFILE`. Un modo `tex_verify` que compare "saltar el hash" contra "hashear" y registre discrepancias para responder la pregunta del punto 5.
2. **Precalentar las texturas de la sala:** crear las texturas nativas de la sala dentro de la fase de carga, en los 4 sitios de recarga o al final de `bhFinishRoom`. Elimina las 869 creaciones en gameplay y la mayoria de los tirones de la seccion 1. Limite: las de paleta en VRAM dependen del banco, que solo se conoce al dibujar.
3. **Imagen indexada + paleta:** subir el indice una vez por Gindex y la paleta por banco; un cambio de CLUT deja de costar una re-subida y el precalentado no necesita conocer los bancos. Toca el shader en GL y SDL_GPU y el camino de `hd_textures`.
4. **Cache:** tabla hash en lugar de recorrido lineal, limite por memoria, liberacion al salir de sala.
5. Solo despues: decidir sobre la emulacion VU1/CNK con numeros en la mano.
