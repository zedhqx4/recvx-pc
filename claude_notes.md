# claude_notes.md — Revisión de la rama `render-nativo`

Revisión estática de los commits `dff3bdb` … `e65174d` (render nativo OpenGL 3.3 que reemplaza al emulador GS).

> **Alcance y límites.** Solo leí código. No pude ejecutar el juego (necesita la ISO, el build MSVC/Windows y una GPU),
> así que **no hay una causa raíz de la pantalla negra confirmada en runtime**. Lo marcado **[CONFIRMADO]** es un defecto
> verificable leyendo el código; lo marcado **[SOSPECHA]** hay que comprobarlo con el diagnóstico de la sección 2.
> En el código dejé comentarios `CLAUDE-NOTE[Nx]` que remiten a los puntos de este archivo. No cambié ninguna lógica.

---

## 1. Diagnóstico general

La idea es correcta (FBO 640x480 + shader que reproduce la proyección de la VU1 + blit al final), y el bucle sí funciona:
`pcVideoPresent()` → `pcRendererPresent()` → `SDL_GL_SwapWindow()` → `pcRendererBeginFrame()` corre cada frame.
Eso explica los **60 fps**: se está presentando un FBO que está negro (o limpio).

El problema de fondo es de método: ChatGPT sustituyó el **punto de salida** de los primitivos (VU1 / `Ps2AddPrim*`
→ `pcRenderer*`), pero el emulador GS aportaba además un **contrato implícito** que nadie reemplazó:

| Lo que daba el emulador GS | Qué pasa ahora |
|---|---|
| Ordering Table (OT) de 4096 buckets, se dibujaba en `Ps2DrawOTag` | Se dibuja **inmediato**, en orden de envío; `Ps2DrawOTag` solo vacía la cola de transparencias (N8) |
| Estado GS **por primitivo** (ALPHA, TEST, FOGCOL, SCISSOR, ZBUF) | Estado **global** que se lee **tarde**, al vaciar la cola de transparencias (N3) |
| Clipping de la VU1 (`ScissorTriangle`) y culling por `fNz` | Se omiten; el shader tampoco recorta bien contra el plano cercano (N5, N6) |
| `sceGsExecStoreImage` / render-to-texture | `sceGsExecStoreImage` es un no-op y `StoreRenderTex` aún llama a `Ps2ScreenClear` (N7) |
| Escala de fog GS 0..255 | Se interpreta con escalas distintas en cada ruta (N4) |
| Cualquier fallo era visible en el volcado `RECVX_GSDUMP` | No hay **ninguna** instrumentación: ni `glGetError`, ni contadores, ni `glReadPixels` (N1) |

---

## 2. Cómo encontrar la causa en minutos (hacer esto primero)

1. **Clear color magenta** en `pcRendererBeginFrame()` (y en `pcRendererClear` solo para probar).
   - Pantalla magenta → el blit funciona y **no se dibuja nada** (o algo lo limpia): ir a N2/N7/N9.
   - Sigue negra → se dibuja algo negro encima (fade/overlay, fog, textura negra) o el blit no usa el FBO correcto.
2. **Contadores por frame** (2D / VU1 / 3D preparado / transparentes encoladas) logueados cada 60 frames en `recvx.log`.
   Si son 0, el problema está **antes** del renderer (descartes silenciosos, N9). Si son > 0, está en el renderer.
3. `glReadPixels` de un píxel del FBO **antes** del blit y otro del framebuffer por defecto **después**.
4. `glGetError()` tras `draw_immediate`, `create_targets` y el blit (solo en `debug=1`).
5. Leer `recvx.log` buscando: `native texture: ...` (rechazos de textura), `native projection: ...` (valores de cámara
   absurdos), `native renderer: shader ...`.
6. Experimentos de aislamiento: forzar `uFogEnabled=0`; ignorar `depth_override_*`; saltar `pcRendererFlushTransparent()`.
7. RenderDoc / apitrace sobre un frame: muestra en 1 captura si hay draws, con qué estado y contra qué FBO.

---

## 3. Hallazgos

### N1 — No hay forma de ver qué pasa [CONFIRMADO]
`grep` no encuentra `glGetError` ni `glReadPixels` en `pc/src`. `RECVX_GSDUMP` y probablemente `RECVX_SHOTS` dependían del GS
eliminado. Antes de seguir portando hay que añadir observabilidad (sección 2).

### N2 — `Ps2ScreenClear` / `Ps2DispScreenClear` borran el frame a mitad de dibujo [CONFIRMADO + SOSPECHA de impacto]
En PC ambas llaman a `pcRendererClear()` **inmediatamente**. En PS2 esas funciones enviaban un paquete GIF también inmediato, pero
los primitivos estaban **diferidos en el OT** y se dibujaban después. Ahora el dibujo es inmediato, así que todo lo que se haya
dibujado antes del clear se pierde. Llamadores relevantes: `StoreRenderTex()` (`ps2_loadtim2.c`) y `PS2_Render_Tex_Sub()`
(`ps2_dummy.c`) terminan con `Ps2ScreenClear()`. Si algún camino del bucle principal llama a un clear después de dibujar, la
pantalla queda negra. **Candidato fuerte** para "negro a 60 fps".

### N3 — Estado diferido: las transparencias se dibujan con el estado de *después* [CONFIRMADO]
`NativeQueuedDraw` copia `PcNativeDrawState`, pero `apply_state()` lee **globales** en el momento del flush:
`blend_src/dst_*`, `projection_value`, `aspect`, `offset`, `near/far`, `global_fog_*`, `scissor_*`, `depth_override_*`.
Consecuencias: cualquier cambio de cámara, fog, blend mode o scissor entre el envío y `FlushTransparent()` altera cómo se
dibujan las transparencias ya encoladas. El juego cambia de cámara/pantalla varias veces por frame (espejo, mini-pantalla,
overlays), así que esto **no es teórico**. Un fade a negro con otro modo de blend puede acabar aplicándose a todo lo encolado.
Arreglo: guardar el estado completo (incluida proyección, fog, blend factors, scissor) dentro de `NativeQueuedDraw`.

### N4 — Escala de fog incorrecta y distinta en cada ruta [CONFIRMADO]
La tabla de fog (`fNaFogTbl`, `njCalcFogPower`) produce valores **0..255** (255 = sin niebla, 0 = niebla total).
- Ruta VU1 (`pcNativeSubmitVu1Strip`): `clamp(fFog, 0, 1)` sin dividir → casi siempre 1.0, la niebla prácticamente no existe.
- Ruta 3D preparada (`pcNativeSubmitPrepared3D`): `source[11] / 128` → escala equivocada (debería ser 255).
Debe ser `fog / 255.0f` en ambas. Además la niebla global se aplica a las transparencias con el estado de N3.

### N5 — El shader pierde la geometría que cruza el plano de cámara [CONFIRMADO]
`float z = max(aViewPosition.z, 0.00001)` y luego `gl_Position = vec4(n*z, depth*z, z)`. Un vértice con z ≤ 0 se **mueve** a
z=1e-5, así que un triángulo que cruza el plano de la cámara cambia de forma en lugar de recortarse. Además el camino VU1 saltó
`ScissorTriangle` (el recorte original). Solución estándar: no dividir en el vertex shader; calcular directamente coordenadas
de clip: `clip.xy = (x*proj*aspect.xy)*2/target + (offset*2/target - 1)*z`, `clip.z = A*z + B`, `clip.w = z`, y dejar que la GPU recorte.

### N6 — Sin culling de caras traseras [CONFIRMADO]
El original marcaba como no dibujable (`ulKick = 32768`) el triángulo cuando `0 < fNz` en sus tres vértices. La ruta nativa
fija `cull_backfaces = 0` e ignora `fNz`: se dibujan caras traseras (z-fighting, modelos "por dentro", sombras raras).
Hay que emular el criterio de `fNz` por triángulo o activar `GL_CULL_FACE` con el winding correcto (ojo con el flip de Y).

### N7 — Render-to-texture sin implementar [CONFIRMADO]
`sceGsExecStoreImage()` es un no-op (`pc_libgraph.c`) y `StoreRenderTex()` solo rellena una cabecera y limpia la pantalla. La
textura de render nunca existe en GL, así que `bhDrawFullScreenRenderTexture()` (`gm_flg & 0x100`: trampa de gas, agua) y
`bhDrawSmallScreenRenderTexture()` (`0x200`) dibujan nada o basura **y además borran el frame** (N2). Hace falta: copiar el FBO a
una textura GL (`glBlitFramebuffer`/`glCopyTexSubImage2D`) y asociarla al `NJS_TEXMEMLIST` de la textura de render.

### N8 — Se perdió el ordering table [CONFIRMADO]
`Ps2DrawOTag()` en PC solo hace `pcRendererFlushTransparent()`. Todo el orden de pintado de 2D/UI que dependía de la prioridad
del OT ahora es orden de llamada. Las transparencias se ordenan por `sort_depth`, pero eso mezcla **espacios distintos**:
z de vista en unidades de mundo (3D) contra profundidad 0..1 (screen-space/2D), con lo que UI translúcida y 3D translúcido se
ordenan arbitrariamente. Además las transparencias 2D (fades, paneles) se dibujan **después** de todo el 2D opaco aunque el
juego las enviara antes.

### N9 — Descartes silenciosos de primitivos con textura [SOSPECHA fuerte]
- `Ps2AddPrim`: si `textured && Ps2_now_tex == NULL` hace `return` sin log.
- `pcNativeTextureLoad` rechaza `TpFlag != 0`, `PictFormat` 5..8, cabeceras "raras", y deja `bind(0)`.
- `pcNativeSubmitPrepared3D`: `textured && texture == 0` → `return`. Las rutas 2D y VU1 en cambio dibujan **sin textura**
  (un cuadro plano con el color de vértice) cuando falta la textura.
Un filtro demasiado agresivo aquí vacía la escena o la rellena de colores planos. Revisar `recvx.log` para las líneas
`native texture:`; si salen para casi todo, esta es la causa.
Nota: la ruta original tenía un manejo especial de `TpFlag` (recargaba con `Ps2_tex_load_tp_cancel`); el nativo lo trata como error.

### N10 — Estado de profundidad global que se queda pegado [CONFIRMADO + SOSPECHA]
`Ps2ZbuffOff/Off2/On` ahora llaman a `pcRendererSetDepthMode()`, que fija un **override global** que tiene prioridad sobre el
estado de cada draw. `Ps2ZbuffOn()` fuerza `depth_write=1` incluso para primitivos transparentes (escriben profundidad y se
tapan entre sí) y `depth_test=1` incluso para 2D. En PS2 `Ps2DrawOTag` envolvía la OT con Off/On; en PC ya no lo hace, así que
el override depende de quién llame (`sub1.c` los llama sueltos). Mejor: que el override sea un parámetro de la pasada, no global.

### N11 — Defectos menores [CONFIRMADO]
- 2D (`Ps2AddPrim`, ruta no-sprite): `vertices[i].q` queda **sin inicializar** (malloc sin memset). Hoy no se usa porque
  `texture_perspective = 0`, pero es UB latente.
- El estado de combine de textura (`current_texture_function/alpha`) y la textura actual son globales y se copian al
  `PcNativeDrawState` en el momento del envío (bien), pero `pcRendererSetTextureCombine` recorta a 0..3.
- `pcRendererShutdown` no borra el VAO, el programa ni las texturas nativas.
- `draw_immediate` hace `malloc/free` y `glBufferData` por cada draw (cientos por frame): lento, no es la causa del negro.
- `pcRendererConfigureTexture` cambia parámetros de la textura **compartida** en cada `Ps2TexLoad` (el estado de sampler
  depende del último que cargó la textura).

### N12 — Lo que sí está bien (no tocar)
- La fórmula de proyección del shader coincide con la de la VU1 (`x*proj/z*aspect + offset`) y la conversión
  `offset - 1728/1808` es coherente con `njSetScreen` (`fNaViwOffsetX = cx + 1728`).
- Flip de Y y blit al final son correctos (el FBO se muestra derecho).
- `fog`/colores 0..255 → 0..1 y el factor `1.9921875` (=255/128) del shader son correctos para MODULATE/DECAL.
- Capa de carga dinámica de GL (`pc_gl.c`) y la creación del FBO están bien.

---

## 3b. Correcciones ya aplicadas (sin poder ejecutar el juego: verificar en runtime)

| Nota | Qué se cambió |
|---|---|
| N1 | Contadores de draws por frame (log cada 120 frames: `native renderer: last frame draws=...`) y `RECVX_CLEAR_DEBUG=1` (clear magenta) |
| N2 | `Ps2ScreenClear()` ya no limpia el FBO en PC (el frame se limpia en `BeginFrame`) |
| N3 | Cada transparencia guarda proyección, fog, blend, scissor y override de profundidad y se dibuja con ese estado |
| N4 | Fog `/255` en las rutas VU1 y 3D preparada |
| N5 | Vertex shader en espacio de clip real (sin `max(z,…)`, sin división): la GPU recorta contra el plano cercano |
| N9 | `pcNativeTextureLoad` ya no rechaza por `TpFlag` (es una marca de VRAM de la PS2) |
| N10 | El override de `Ps2Zbuff*` ya no activa profundidad en 2D ni hace escribir profundidad a las transparencias |
| N11 | `q` inicializado en 2D; `Shutdown` borra el VAO |

**Siguen pendientes:** N6 (culling por `fNz`), N7 (render-to-texture real), N8 (orden de pintado / OT), y el resto de N9
(que el 3D preparado descarte sin log cuando falta la textura). La pantalla negra **no está verificada como resuelta**.

## 3c. Análisis del primer `recvx.log` (build con contadores)

- `native renderer: last frame draws=1 (2D=1) vertices=4 queued_blend=1` en **todos** los frames: el renderer recibe una única
  primitiva por frame, un quad 2D de 4 vértices con blend (un fade o panel). **El renderer no está recibiendo nada más**,
  así que el fallo está antes de él (el juego no envía, o `Ps2AddPrim` descarta).
- `tk 300002` constante durante ~1200 frames: el juego no sale de `bhSysCallWarning()` → `Adv_FirstWarningMessage()`
  (pantalla de advertencia / carga de datos de sistema / mensaje "Press START"). No es la pantalla de título ni gameplay.
- No hay líneas `native texture:` → ninguna textura fue rechazada (o `pcNativeTextureLoad` nunca se llamó).
- Frames de 4–11 s (`worst ...`) y el watchdog en `ZwFlushBuffersFile`: bloqueos de E/S de disco (probablemente el volcado de
  `last_run_input.txt` o la memory card en `saves`), independientes del render pero que agravan la sensación de cuelgue.
- Añadido para el próximo log: `adv: mode ...` (modo de la pantalla Adv), `Ps2AddPrim: prim=... tex=...` (muestreo) y
  `Ps2AddPrim DROP (...)` (razón de cada descarte), y `native draw #n` (estado de cada draw).

## 3d. CAUSA RAÍZ del "pantalla negra" (segundo log)

`adv: mode 2 ... active 1` constante en miles de frames: `Adv_FirstWarningMessage` esperaba (modo 2) a que terminara
`RequestReadInsideFile(SYSTEM.AFS)`, y **la lectura nunca terminaba**. No era un problema de render.

El commit `d00e17a` ("start and present through native OpenGL") reescribió `Ps2SwapDBuff` y `Ps2Init` y perdió:
- `while (Ps2_vcount < 2) pcKernelBusyWait();` — el kernel EE emulado (`pc_kernel.c`: fibers, VBLANK, hilos del servidor ADX, IOP)
  **solo se ejecuta cuando se entra en él**. Sin esta espera nunca corren el VBLANK ni los hilos de ADX y toda lectura de
  archivo queda pendiente para siempre.
- `Ps2InitTexCache()`, `Ps2InitPS2_GS_SAVE()`, `njColorBlendingMode(0,8)`, `njColorBlendingMode(1,6)`, `njUserClipping(0,NULL)`.

Restaurado. El único draw por frame era el quad de fade (alpha 0) de la pantalla de advertencia: todo el resto no se
dibujaba porque la pantalla ni siquiera había cargado sus datos.

## 3e. Tercer log (ya hay gameplay)

- El juego llega a `rom 4/9`, `gm 2`; el renderer dibuja hasta ~925 draws/frame con textura y profundidad. El render nativo funciona.
- 114 504 líneas `native texture: invalid/unsupported TIM2 header`: Gindex 100044 (76 834×), 101017, 107140, 101015 → son texturas con
  `PictFormat` 5..8 (las "no-VQ", ver `isVQ()` en `ps2_texture.c`), que el cargador nativo rechazaba. Con textura 0 los draws
  salían planos o se omitían (personajes/objetos). Además hay Gindex "basura" (1073941826, 2147683650…): esos tienen `FileId != "TIM2"`.
- Cambio: `PictFormat` 5..8 ya no se rechaza; se intenta decodificar como TIM2 normal y se loguea **una vez por Gindex** con
  ImageType/ClutType/tamaño/bank. Los rechazos reales (FileId/FormatId) también se loguean una sola vez, con el motivo.
  Si la decodificación sale mal (colores raros), esas líneas dicen qué formato es para escribir un decoder correcto.
- Frames de ~33 ms: el juego corre a 30 fps (espera `Ps2_vcount >= 2`), coherente con el original.

## 4. Orden de trabajo sugerido

1. Instrumentar (sección 2). Confirmar si hay draws y si el FBO sale magenta/negro.
2. N9: log de rechazos de textura; arreglar `TpFlag` y formatos hasta que haya 0 rechazos en el título.
3. N2/N7: quitar `Ps2ScreenClear()` de `StoreRenderTex`/`PS2_Render_Tex_Sub` y no limpiar a mitad de frame.
4. N3: guardar estado completo en `NativeQueuedDraw` (proyección, fog, blend, scissor, depth).
5. N4, N5, N6: fog /255, shader con clip-space correcto, culling con `fNz`.
6. N8: reintroducir un orden de pintado para 2D (capas por prioridad) y ordenar transparencias en un único espacio.
7. N7 completo: render-to-texture real.
8. Rendimiento: un VBO persistente / buffer mapeado en lugar de `malloc + glBufferData` por draw.

---

## 5. Auditoria GS -> OpenGL (que hacia la GS y que hace hoy el renderer nativo)

Objetivo acordado: el renderer debe reproducir el **comportamiento** de la GS (estado de registros + orden de pintado), no
parchear sintomas. Registros que el juego escribe realmente (conteo de `SCE_GS_SET_*` en `src/`): TEST_1/2 (25), TEX0_1/2 (18),
PRIM (18), RGBAQ (10), UV (8), FRAME_2 (8), ALPHA_2 (3), TRX* (3), ZBUF_1/2 (4), TEX1_1/2 (4), CLAMP_1 (2), PABE (2), SCISSOR (2), TEXA (1).

| Registro / mecanismo | Que hacia la GS | Estado en PC |
|---|---|---|
| TEST (ATE/ATST/AREF/AFAIL) | alpha test por pixel (GREATER 0 para mascaras; GEQUAL 128 en ZbuffOff; AFAIL_FB_ONLY) | **Parcial**: ahora GREATER~0 en 3D/2D. Falta GEQUAL 128 (+AFAIL) y DATE/DATM |
| TEST (ZTE/ZTST) + ZBUF.ZMSK | test de Z siempre activo, ZbuffOn/Off solo cambian la mascara de escritura | **Corregido** (commits 3fcac93, 4d6de8b) |
| Z de 2D | sz = f(pri) en el mismo espacio que el 3D | **Corregido** |
| OT (Ps2AddOT/Ps2DrawOTag) | transparentes a 4096 buckets por sz>>4, FIFO dentro del bucket, pintados con ZbuffOff | **Corregido** (cola por bucket) |
| ALPHA (A,B,C,D,FIX) | ecuacion de blend general | **Hecho** (`pcRendererSetGsAlpha`): (A-B)*C/128+D descompuesto en factores GL + SUBTRACT/REVERSE_SUBTRACT + glBlendColor para FIX |
| PABE | blend por pixel segun alfa MSB | **Falta** |
| TEX0 TFX/TCC | MODULATE/DECAL/HIGHLIGHT, alfa de textura | Parcial (modulate/decal con TCC) |
| TEX0 CLUT / CSM1 / bank | seleccion de paleta (CLD, CBP) | Parcial: 8 bits permutado; `bank` ignorado para 8 bits (hay texturas con 512 colores) |
| TEXA | expansion de alfa en formatos 16/24 bits (AEM, TA0/TA1) | **Falta** (solo se usa en el sistema de sombras) |
| TEX1 (MMAG/MMIN/L/K) + MIPTBP | filtro y mipmaps | Parcial: lineal/nearest, sin mipmaps |
| CLAMP | repeat/clamp/region-clamp (MINU/MAXU) | Parcial (region clamp no) |
| FOG/FOGCOL, FGE | niebla por vertice | Parcial (global fog) |
| SCISSOR | recorte | Implementado (njUserClipping). Las coordenadas llegan /32 (SCISSOR = p*32, x1/y1 = p*32+32, inclusivo): hasta 0.9.105 el PC las usaba como pixeles y recortaba casi todo el visor de objetos |
| TEST_1 por pasada del OT (Ps2ZbuffOffI / Off2) | Ps2DrawOTagI recorre el OT dos veces: alfa >= 128 con Z, despues alfa < 128 con ZMSK=1 | Hecho (`pcRendererFlushTransparentI`, uniform `uAlphaPass`). `Ps2DrawOTag` (Off): por primitivo, fragmentos con alfa >= 128 escriben color y Z y los de alfa < 128 solo color (FB_ONLY); la mitad translucida solo se dibuja si el primitivo puede tenerla (alfa de vertice < 1 o textura con algun texel de alfa < 128: los bordes filtrados de una mascara tienen alfa intermedio). Antes ningun primitivo con ABE escribia Z: lo dibujado despues y mas lejos (fondo del menu) lo tapaba y las caras traseras de los personajes se pintaban encima |
| Z-buffer PSMZ16 | Z de 16 bits (casi-coplanares dan el mismo Z, gana el ultimo) | Hecho en el fragment shader (`gl_FragDepth` cuantizado a 65535 niveles) |
| OT del 2D opaco | Todo 2D pasaba por el OT (bucket de Z, despues orden de envio) | `ot_queue`: el 2D opaco se encola y se pinta en el flush, ordenado igual que el ABE |
| **FRAME_2 + ZBUF_2 (contexto 2)** | **render a buffers fuera de pantalla** (FBP 150, 380, 476) | **Falta por completo** |
| Ps2ShadowStart/Draw/End/Main0/Main1 | sombras: se dibujan a un buffer 16 bits (FBP 380) y luego se aplican a la escena | **Falta** (sin rama PC): explica la sombra gris del personaje |
| PS2_Render_Tex_Sub (FRAME_2 476) | copia reducida de la pantalla a 256x256 usada como textura por efectos de pantalla | **Hecho** (`pcRendererCopyScreenToRenderTexture` + enlace en `Ps2TexLoad` con el flag). Pendiente: `sceGsExecStoreImage` (lectura de VRAM) |
| PS2_swap contexto 2 (FBP 150) | efectos de post-proceso al cambiar de buffer (fades/blur) | **Falta** |
| TRXPOS/TRXREG/TRXDIR + loadImage/sceGsExecLoadImage | subida/lectura de VRAM (texto dinamico, framebuffer->textura) | **No-op**: todo texto generado en runtime y todo render-to-texture queda vacio |

Conclusion: ya no quedan "parches de color"; lo que falta son **tres subsistemas completos** que escriben en contexto 2
(sombras, render-to-texture, post-proceso) y la **ecuacion de blend general** (ALPHA+PABE). Orden propuesto de trabajo:
1. ALPHA/PABE generales (reemplazar la tabla por la ecuacion de la GS con shader de blend en dos pasos / dual-source).
2. Framebuffers fuera de pantalla (FRAME_2/ZBUF_2) como FBO + `loadImage` de lectura (`sceGsExecStoreImage`).
3. Sombras sobre esa base.
4. Render-to-texture / post-proceso.
5. Texto dinamico (TRX* de subida).

## VU1 emulada (0.9.120)

- `vsm/ps2_vu1.vsm` -> `pc/src/vu/vu1_micro.c` (generado por `pc/tools/vu_micro2c.py`, igual que la VU0). `pcVu1Micro(addr)`: 0 = DoubleMain, 700 = SingleMain.
- `pc/src/vu/pc_vif1.c`: VIF1 (cadena DMA cnt/end, BASE/OFFSET con TOPS, UNPACK V4-32, MSCAL) y `XGKICK` -> `pcVu1GifSink`.
- `ps2_dummy.c::pcVu1GifPacket`: decodifica el paquete GIF PACKED (ST/RGBAQ/XYZF2) y lo manda por `pcSubmitVertices`, **inmediato** (sin OT): como el original, solo `TransDouble` pasaba por el EE + OT.
- `njCnkCsUvh` (ps2_NinjaCnk.c) usa la VU1 salvo `TransDouble[I]`. `RECVX_VU1=1` activa la VU1 (por defecto OFF desde 0.9.122: mismo resultado visual que el EE, mas lenta).
- `njCnkCs` (tiras sin textura) NO usa la VU1: son funciones C del EE (`vu1DrawTriangleStrip*`).
- Punto de retorno si algo se rompe: rama `pre-vu1-backup` (cf41cec, 0.9.116).

## Nativizacion de las tiras 3D (0.9.123)

Objetivo: quitar capas de compatibilidad PS2 (GS/VU1/VU0/EE/GIF) donde no aportan comportamiento.
- **Hecho**: las tiras de los modelos (`vu1DrawTriangleStrip*` -> `Ps2AddPrim3DEx/1P/I`) ya NO pasan por `pcPs2Prim3DCore` (empaquetado GIF,
  punto fijo 12.4, ADC por recorte), ni por polígonos de scissor, ni por `_Clip_ViewVolume2` (VU0). `pcSubmitStrip3D` (ps2_dummy.c) manda
  floats al renderer en pantalla homogenea (`screen_space = 2`, w = 1/Q): la GPU recorta cercano/lejano/lados; Z = Z16 de la GS (afin en Q);
  color y niebla `noperspective` (la GS los interpola lineal en pantalla), UV con perspectiva de la GPU.
- Se conserva (comportamiento del juego): kick por cara trasera (`ulKick`, Single), politicas de OT (promedio / por triangulo / fija).
- **REVERTIDO en 0.9.124**: `_Check_DisplayAreaPoint` y `_Clip_ViewVolume2` vuelven al original (iguales a 0.9.116). Desactivarlos rompio las
  escaleras de la pantalla de carga (mitad inferior cortada, tambien con RECVX_VU1=1): los poligonos que cruzan borde/plano cercano se
  descartaban en vez de recortarse. Hasta entender por que el recorte homogeneo no los cubre, el scissor del juego sigue activo.
- **Pendiente**: color (VU0_CALC_COLOR / pColorCalcFuncTbl: ojo, las 11 funciones EE y los programas VU0 difieren en modos 5, 7, 8 y 10),
  CALCPOINT (transformacion de vertices en VU0), el resto de Ps2AddPrim* (2D, NaGraphics3D) y retirar la VU1 emulada (vu1_micro.c, pc_vif1.c)
  cuando se verifique la ruta nativa.

- **0.9.125**: causa real de las escaleras de la carga: `pcSubmitStrip3D` omitio el filtro ADC del empaquetador original (`pcPs2Prim3DCore`:
  vertice fuera de ventana 4096 / rango Z => triangulo descartado, el juego dibuja los poligonos de scissor). Reproducido exacto en la ruta nativa.
  La 0.9.121 funcionaba porque tenia la VU1 por defecto; la ruta EE/OT (TransDouble) siempre uso este filtro.

- **0.9.126**: la causa de las escaleras (confirmada en el log del usuario: draws con z=-0.27 que no aparecian): `pcSubmitStrip3D` usaba el Z sin
  fijar, asi que la GPU recortaba lo cercano al plano cercano. El original fija sz a 0..65534 por vertice (aplasta, no recorta). Ahora
  usa `pcRendererDepthFromGsZ(zc)`, igual que `pcSubmitPrepared3D`. Nota: la premisa 'recorte homogeneo de Z exacto' era falsa por ese fijado.

- **0.9.127**: niebla en `pcSubmitPrepared3D` para todas las rutas (antes fog=1.0 salvo color flotante: Ps2AddPrim3D -> particulas njPtcl*,
  NaDraw, NaGraphics3D no recibian niebla aunque PRIM.FGE estuviera activo). Es lo que se ve como motas blancas brillantes en niebla.

- **0.9.128**: SPRITE (tipo 6, 2 vertices) en las rutas 3D preparadas. `pcAssemblePrepared` no tenia caso 6 y los sprites caian en 'lista de
  triangulos': vertices de particulas distintas se mezclaban (los 'palitos' de la tierra, la sangre al recibir dano). Ahora cada par es un
  rectangulo alineado (2 triangulos) con color/Z/niebla del 2o vertice y UV de esquina a esquina, como la GS. Origen: njPtclDrawPolygon/Sprite
  (prim 0x13/0x33/0x1B/0x3B -> tipo 6) via Ps2AddPrim3D.

- **0.9.129**: diagnostico `pcPrimDiag` (ps2_dummy.c): en los 2 primeros frames de la rafaga F8 (pcRendererBurstDiag) loguea cada llamada de
  Ps2AddPrim3D / Ps2AddPrim3DMod / Ps2AddPrim(2D) con PRIM decodificado (tipo, TME, ABE, FGE, FST) y los 4 primeros vertices crudos
  (stq, color, xyz, F). Sirve para identificar quien emite las particulas (palitos, sangre, llamas) y que niebla llega.

- **PENDIENTE (niebla, distinto de las particulas)**: en GL la niebla deja ver geometria lejana que en la GS queda tapada ("le falta thickness").
  No es brillo ni opacidad de efectos. Revisado: njCalcFogPower/Ex, copia de fFog a las tiras (rec[11]) y la mezcla del shader coinciden con la
  GS; falta comparar valores de F por vertice y FOGCOL con los de la GS (el diagnostico 0.9.129 imprime F). Dejado para despues.

- **0.9.130 (niebla)**: verificado en x86 que njGenerateFogTable3 + njCalcFogPower dan niebla lineal entre near y far (F=255 a near, 0 a far; difiere
  <1 de la formula lineal): la matematica del juego NO es la causa. Shader: la GS satura Cs (0..255) tras la funcion de textura y ANTES de la niebla;
  ahora tambien (antes Cs hasta 2.0 con vertice sobreexpuesto entraba sin saturar). Diagnosticos en la rafaga F8: `FOGDIAG` (estado, color, near/far,
  densidad y F a 12 distancias), linea `fog:` por draw (FGE, niebla global, color, rango de F de sus vertices) y `tiras ADC` (vertices fuera por
  z lejano / z cercano / xy). Hipotesis abierta: la GS no dibuja lo que pasa del plano lejano (ADC por z) y GL lo dibuja con FOGCOL.

- **0.9.131 (aritmetica entera de la GS en el shader)**: medido en las capturas de la escena de los barriles: la region totalmente nublada es (17,17,27)
  en el 100 % de los pixeles de la GS y (17,17,27)/(18,18,28) 58/41 % en GL; FOGCOL=(18,18,28) -> la GS hace `(F*Cs + (255-F)*FOGCOL) >> 8` con enteros
  (F=0 -> floor(255*18/256)=17; con F=255 resta 1). Ahora el shader reproduce en enteros de 8 bits: MODULATE `min((Ct*Cv)>>7, 255)` y la niebla
  `(F*Cs+(255-F)*FOGCOL)>>8`. Descartado con el log 0.9.130: densidad/estado de niebla (FOGDIAG coincide con la tabla del juego, F por vertice
  correcta, FGE/global bien), plano lejano (toda la escena tiene profundidad GL 0.93..0.992, nada se satura). PENDIENTE: la mezcla alfa de la GS
  (`(A-B)*C>>7 + D`, floor) sigue siendo mezcla fija en flotante de GL (redondeo al mas cercano): candidato a las barras de cinematicas que no son
  100 % negras; falta un F8 de una cinematica con barras para ver su alfa/ecuacion.

- **0.9.132**: `RECVX_GS_INT=0` desactiva la aritmetica entera de la GS (0.9.131) para comparar A/B contra la GS sin recompilar (log: 'aritmetica entera de la GS').
  Barras de cinematicas (log ff7ba64a): 4 draws negros, SRC_ALPHA/ONE_MINUS_SRC_ALPHA, Cs=0, alfa 0.95 (frame 1378) -> 0.99 (frame 1420): hacen fade-in,
  no estan fijas en 1.0. Con As=127/128 la GS da `Cd + ((0-Cd)*127 >> 7)` = floor(Cd/128) (0 para Cd<128) y GL redondea Cd*(1/128) al mas cercano
  (hasta 2 de 255): fuga <=1-2 LSB por el truncado de la mezcla alfa, que GL no puede hacer en funcion fija. Opciones: mezcla en shader leyendo el destino
  (copia del framebuffer, costosa) o dejarlo.

- **0.9.133 (motion blur opcional)**: `motion_blur=1` en recvx.ini (casilla en recvx-config.exe) y `motion_blur_strength=0..90` (defecto 50). Acumulacion temporal en
  `pcRendererPresent` (pc_renderer.c: blur_prepare/blur_apply): dos texturas RGBA8 ping-pong, salida = mix(actual, historia, k) con k=intensidad, y k cae a 0 donde
  la diferencia con la historia es enorme (cortes de camara sin fantasma). Solo afecta lo que se ve en la ventana: el Z, la niebla, la aritmetica de la GS y las
  capturas F8 quedan intactos. Limites conocidos: mezcla tambien la UI/menus (estela en texto que se mueve); como todo desenfoque por mezcla de frames, se nota
  mas cuanto mayor sea la tasa de presentado respecto a la del juego. Un desenfoque real por velocidad (solo 3D) exigiria vectores de movimiento por vertice.

## Milestone y rama de optimizacion (15 nov)

- `milestone/0.9.131` y tag `milestone-0.9.131` = commit 05f9663 (aritmetica entera de la GS). Punto estable al que volver; no se hizo revert destructivo: 0.9.132-0.9.134 siguen en `render-nativo` (3c85081).
- `optimizacion` parte de 3c85081 (0.9.134). `render-nativo` queda como estaba.
- Motion blur: ya es `motion_blur=0` por defecto (pc_renderer.c, recvx_config.c quita la clave al desmarcar). El log 492e3171 dice "motion blur desactivado".
- Log 492e3171 (blur apagado): todos los tramos a 33.4 ms (tope de 30 fps), GPU esperando 0.1 ms. El coste esta en CPU: `draw-model` hasta 23/35 ms de media/max en la sala con agua (room geometry 10.3 ms, water 6.2 ms, CNK plist 9.8 ms con 113 chunks/frame). Los 24 fps del blur son esos ~41 ms: CPU ya al limite + pasada extra de pantalla completa.
- Objetivos de optimizacion: (1) CNK plist/room geometry, (2) agua, (3) blur a media resolucion y sin copias extra.

### 0.9.135 (rama `optimizacion`): primeros pasos hacia quitar VU0
- Hallazgo: la ruta por defecto de njCnkCsUvh/Uvn (RECVX_VU1=0) es la del EE: copia por vertice + `_CVV` (recorte) + `pVu1Func` (vu1Draw*, ~3500 lineas de asm2c sobre `pcVu0.vf`). El bucle traducido de la ruta VU1 solo corre con RECVX_VU1=1.
- `_CVV` nativo: x*M0+y*M1, +z*M2, +M3 con `vu_f` y los 6 bits de recorte, sin `vu_clip`/historial de banderas (solo se leen los 6 bits bajos). Mismo resultado.
- `pcVu0StripPack` (vu0_calcpoint.c): empaquetado nativo de tiras (UV 12.4->float, Z de la GS fijado a 0..65534) que sustituye al bucle traducido en las dos rutas VU1.
- No verificado en ejecucion (solo revision de codigo; sin compilar con MSVC). Si algo cambia visualmente, volver a `milestone/0.9.131` o revertir este commit.
- Siguiente: nativizar `vu1Draw*`/`pColorCalcFuncTbl` (vf24-27 como struct C estatica en vez de `pcVu0.vf`), luego retirar VU1 emulada.
- Sobre el EE: no hay que "nativizarlo" aparte; el juego ya corre como C en x86. Lo que sobra son las capas (`PcGpr`, `A2C_*`, `a2c_ldl/ldr`) de las zonas traducidas de asm; se eliminan al nativizar cada funcion.

### Medicion 0.9.135 (log 26fbbd70, perfil activo con debug=1 + profile_game=1)
- plist por chunk CNK: 31-93 us (antes de 0.9.135: 28-95 us). `_CVV` nativo no cambia nada medible: NO era el cuello.
- Cuello real (por lectura de codigo): por cada vertice de tira, `vu1DrawTriangleStrip*` llama a `pFunc` (vu1GetVertexColor*), `_Clip_ViewVolume2` (pcVu0Micro 269, 2 vertices) / `_Check_ClipViewAll` (pcVu0Micro 237, el resto) y `_Get_ClipViewVolume2`; ~1 us/vertice con ~60 vertices por chunk.
- OJO al nativizar 237: `VU0_CLIP_VIEW_VOLUME_ALL` hace `ILW vi01,187(vi00); JALR vi15,vi01`, es decir salta a la rutina de color VU0 elegida en tiempo de ejecucion (`vu0GetVertexColor*`, escrita en mem[187] por la rutina de init de 0x0C48-0C58 con la tabla en mem[176+modo]) y vuelve por `JR vi15` a 0x07D0. Es recorte + iluminacion en una sola llamada. Hay que nativizar la familia vu0GetVertexColor* a la vez (pendiente "colour calc VU0_CALC_COLOR"), y verificar vi02 (plano) con los FCOR: constantes 0xDF7DF, 0xEFBEF, 0x7DF7, 0xBEFB, 0xDF7D, 0xEFBE sobre el clip visto (|imm)&0xFFFFFF==0xFFFFFF.
- 269 (VU0_CLIP_VIEW_VOLUME) es sencillo (vf19<-vf18<-vf15; vf15 = M*vf14; 3 CLIPw) pero solo afecta a 2 vertices por tira: ganancia pequena.

### 0.9.136 (rama `optimizacion`): VU0 por vertice nativo, verificado
- `pc/src/vu/vu0_native.c`: `VU0_CLIP_VIEW_VOLUME_ALL` (237), `VU0_CLIP_VIEW_VOLUME` (269) y `VU0_CALC_COLOR` (394) en C, con las 11 rutinas `vu0GetVertexColor*` (el salto indirecto de mem[187] se resuelve buscando el valor en la tabla mem[176..186]; si la tabla no esta inicializada cae al interprete). `pcVu0Micro` (generado por vu_micro2c.py, que ya emite el gancho) llama primero a `pcVu0NativeMicro`.
- Reglas de float iguales al interprete: un redondeo por operacion, `vu_f` (denormal->0, inf/NaN->max), MINI/MAX con comparacion explicita (max(-0,+0)=+0 como la VU), ACC por etapas, huecos de retardo de JR/JALR, FCOR con las seis constantes, vi01/vi02/vi15, CLIP de 24 bits.
- Verificacion hecha aqui (no hace falta correr el juego): `pc/tools/test_vu0_native.c`, 200.000 casos aleatorios (denormales, inf, ceros) en los 3 microprogramas x 11 modos: 0 diferencias en vf, ACC, vi, CLIP e I (solo se tolera el signo de cero), con redondeo normal y con truncacion. Microbenchmark gcc -O2: 1.9-2.5x mas rapido por llamada (63->25 ns en Dif, 310->167 ns en DifSpe3).
- Interruptor: `RECVX_VU0_NATIVE=0` interprete, `1` nativo (defecto), `2` A/B en el juego (corre las dos y escribe `vu0 native MISMATCH ...` en recvx.log).
- Hallazgo sobre redondeo: la FPU del EE y las FMAC de la VU truncan hacia cero y vacian denormales; el port usa redondeo al mas cercano (los dos caminos, interprete y nativo). `vu_trunc=1` en recvx.ini (o `RECVX_VU_TRUNC=1`) pone MXCSR en RC=11+FTZ+DAZ SOLO dentro de las funciones `vu1Draw*` y lo restaura antes de enviar a GL. Apagado por defecto hasta compararlo visualmente (puede mover 1 LSB en colores/niebla; es lo que haria el hardware).
- Perfil nuevo `PROFILE vu1Draw <tipo>: ... us/vertex total / submit / color+clip+rest` cada 4000 tiras (debug=1, profile_game=1). El microbenchmark indica que VU0 es solo ~60-300 ns de ~1 us por vertice; este log dira donde esta el resto (submit vs. traduccion asm2c de vu1Draw*).
- Sin compilar con MSVC; solo gcc sobre vu0_native.c/vu0_micro.c y revision de ps2_Vu1Strip.c.

### 0.9.137: truncar como el hardware, de punta a punta (rama `optimizacion`)
Principio: EE/VU/GS truncan hacia cero y nunca redondean al mas cercano; el port debe dar el mismo entero en cada paso.
- Modo de redondeo VU/EE ACTIVO por defecto (`vu_trunc=0` o `RECVX_VU_TRUNC=0` para comparar): MXCSR RC=trunc + FTZ + DAZ mientras corre matematica de VU: `pcVu0Micro` (generado: el gancho esta en vu_micro2c.py), `pcVu0StripClip`, `pcVu0CalcPointN`, `pcVu0StripPack`, `_CVV` y las cuatro `vu1Draw*`; se restaura antes de enviar a GL/SDL. NO cubierto aun: la matematica del EE fuera de esas rutas (animacion, camara, matrices del juego). Hacerlo global exige quitar el modo alrededor de cada llamada a GL/SDL/driver (riesgo de conversiones raras en el driver); queda como paso aparte.
- CPU (pcSubmitStrip3D / pcSubmitPrepared3D): color RGBA y F de niebla = FTOI0 (floor tras saturar 0..255) en vez de pasar el float; Z entero (floor); XY a 1/16 px con floor (FTOI4 / XYZ2 12.4). Antes pasaban fraccionarios y el shader los redondeaba al mas cercano. Recorte propio de sprites: la interpolacion de color ya no suma 0.5.
- Shader (modo `uGsInt`): `floor(x*255+0.5)` -> `floor(x*255+0.001)` para color interpolado, textura, F y FOGCOL (el 0.001 solo absorbe el error del float al reconstruir enteros exactos, no redondea); Z de 16 bits: `floor(... + 0.01)` en lugar de +0.5.
- Sin tocar y pendiente: mezcla alfa (la hace GL con redondeo; la GS trunca con >>7, hay que hacerla en shader con copia del framebuffer), comparacion de alfa en enteros 0..255, `ps2_dummy.c` ~500: snapping de UV de sprites (heuristica propia, no matematica GS), division S/Q.

### 0.9.138: criterio por operacion (no "truncar todo")
Regla: cada paso hace lo que hace el hardware. Truncar: FMAC de VU/FPU del EE (chop), FTOI0/FTOI4, MODULATE `>>7`, niebla `>>8`, mezcla `>>7`, Z entero, interpolacion de color/F/Z en la GS. Redondear: solo donde el original redondea (hay que comprobarlo en el codigo del juego, p. ej. sumas de 0.5 antes de FTOI). Natural (float sin tocar): ST/Q, calculos propios del port que no existen en la GS (vertices sinteticos del recorte propio, escalado de ventana, viewport). Revertido: el `+0.5` en la interpolacion de color del recorte propio de sprites (no es hardware). Por verificar contra el codigo/hardware antes de darlo por bueno: truncado del resultado del filtro bilineal, y cuantizacion de F interpolado.

### 0.9.139: opciones tambien en recvx.ini
Las opciones de depuracion solo existian como variable de entorno (`getenv`), incomodas en Windows. Ahora el entorno manda y, si no existe, se lee `recvx.ini`: `vu1=1` (RECVX_VU1), `vu0_native=0|1|2` (RECVX_VU0_NATIVE), `gs_int=0|1` (RECVX_GS_INT), `vu_trunc=0|1` (ya leia el ini). Siguen solo por entorno: RECVX_VU0_BATCH, RECVX_CV_VN_BATCH, RECVX_FRAME_DUMP y las de volcado/diagnostico.

### 0.9.140: lo que dicen los logs vu0_native=2 y =1 (usuario, 16 nov)
- A/B (`vu0_native=2`): 0 `vu0 native MISMATCH` sobre ~6.8 millones de vertices reales (OpaqueDouble/TransDouble) con truncacion activa: el VU0 nativo da el mismo estado que el interprete en datos de juego. Con `vu0_native=1` va a 33,4 ms (tope 30 fps), ventanas de hasta 38 ms en 5 de 59.
- Perfil vu1Draw (nativo): ~0.95 us/vertice, de los que 0.63 son el envio (`Ps2AddPrim3DEx`: 5 malloc/free + `draw_immediate`, un draw call por tira de ~6 vertices, ~550 tiras/frame = ~2 ms/frame) y 0.31 color+recorte+resto (~1 ms/frame). Total vu1Draw ~3 ms/frame; el tipo 8 de CNK cuesta ~12 ms/frame, o sea ~9 ms estan FUERA de vu1Draw: bucle por vertice de la ruta del EE (`copia 48 B + _CVV`) sobre tiras que luego se descartan por frustum.
- 0.9.137 puso LDMXCSR (enter/leave del modo de redondeo) dentro de `_CVV`, es decir POR VERTICE: caro. Ahora se hace una vez por chunk (bucle por defecto de njCnkCsUvh/Uvn).
- Perfil nuevo `PROFILE cnk strips`: tiras vistas / descartadas por frustum / vertices por _CVV. Si el % descartado es alto, el siguiente paso es el descarte por chunk (caja envolvente) antes de tocar vertices.

## 0.9.141 (rama optimizacion): coste de envio por tira
Medicion previa (escena pesada): ~11.9us/tira, ~1.6us/vertice en el envio, ~527 tiras/frame, tiras de ~6 vertices => un draw GL por tira con 15-20 llamadas GL de estado y 4-5 malloc/free.
- `apply_state()` ahora lleva una sombra del estado GL (FBO, viewport, prueba/mascara de profundidad, mezcla, culling, scissor, programa) y solo emite lo que cambia. Las funciones que tocan estado fuera de apply_state (clear, sombras, copias, lectura, desenfoque, present, creacion de targets) invalidan la sombra. `gl_shadow=0` en recvx.ini la desactiva para comparar. Resultado de imagen identico: solo se omiten llamadas redundantes.
- ps2_dummy.c: buffers de trabajo reutilizados (`pcScratch`) en lugar de malloc/free por tira.
- Pendiente: medir con debug=1 + profile_game=1 (PROFILE vu1Draw submit us/vertice; antes 0.63 y 1.6); despues, agrupar tiras contiguas compatibles.

## 0.9.142 (optimizacion): agrupacion de draws inmediatos
Log 038a2a65 (0.9.141): el coste de envio NO bajo (1.6us/vertice, ~3950 tiras por ventana). Sombra de estado + buffers no eran el cuello: queda el glBufferSubData+glDrawArrays por tira de ~6 vertices (llamadas de driver) -> se agrupan.
- `draw_immediate` acumula draws consecutivos TRIANGLE_STRIP/TRIANGLES con estado identico (memcmp de PcNativeDrawState + destino) y los emite en un draw; las tiras se unen con vertices repetidos (degenerados) y paridad par, asi cada triangulo conserva orden y sentido (verificado con harness /tmp: 20000 casos aleatorios, 0 diferencias). Mismo orden de envio => misma profundidad/mezcla por pixel.
- Se vacia el lote antes de cualquier cambio de estado global o GL (setters, sombras, copias, texturas, clear, present) y durante el vaciado del OT no se agrupa (`batch_lock`). `gl_batch=0` en recvx.ini lo apaga.
- El log "last frame draws=N (GL batches=M)" compara draws logicos contra draws GL reales.
- Dato nuevo del log: en la sala del gas "render-texture" (17.6 ms) es bhAllDrawModel dentro de bhDrawFullScreenRenderTexture, no una copia: es la misma geometria. plist de sala 15 ms/frame (123us/chunk).

## 0.9.143: el redondeo de la VU ya no envuelve el envio a GL
Reporte (agua): 0.9.131 ~29 fps, 0.9.141 cae a ~20 fps. Revision del codigo:
- DEFECTO: en 0.9.140 puse pcVuRoundEnter() una vez por chunk alrededor de TODO el bucle de tiras de njCnkCsUvh/Uvn. Como los enter de vu1Draw* anidaban sobre ese, su "leave" restauraba el estado YA truncado: Ps2AddPrim3DEx, el renderer y el driver de GL corrian con RC=truncar + FTZ + DAZ. Contradice el invariante de pc_vu.h ("solo mientras corre matematica de VU; el driver de GL, SDL y el resto siguen con el redondeo normal").
- Ahora el enter/leave envuelve solo el bucle de vertices (_CVV + U/V) y las funciones vu1Draw* hasta justo antes del envio. Sin cambio de resultados de VU (mismas operaciones, mismo modo).
- No esta demostrado que esto explique los ~9 fps; pendiente medir con vu_trunc=0 / gl_batch=0 / gl_shadow=0 / vu0_native=0 en la misma sala.
- Dato del log f8f5fe28 (agua): ~1270 draws GL por frame, ~8000 vertices (6.4 por draw) => el coste esta en la cantidad de draws (llamadas de driver en un FX-8350), no en la matematica de VU.
- Acoplamiento a OpenGL: la interfaz publica (pc_renderer.h) ya es neutra (PcNativeVertex/PcNativeDrawState, handles de textura enteros, registro ALPHA de la GS); GL vive en pc_renderer.c (1872 lineas), pc_gl.c/pc_gl.h (cargador), pc_platform.c (contexto SDL) y el legado gs/gs_gl.c (3112 lineas, GS emulada, deprecado). Fugas a limpiar para otro backend: GLSL embebido, estado GL mezclado con el estado del juego en apply_state, uso directo de FBO para mascara de sombra y render-texture.

## 0.9.144: render target por GPU (rama optimizacion-rtt-135) integrado
Revision de 7ba674d (base 0.9.135): StoreRenderTex ya no hace glReadPixels de 512x512 + subida a textura (parada sincrona de la GPU por cada captura del agua/gas); copia por franjas (255/255/2 filas) con glBlitFramebuffer a UNA textura GL persistente ligada al payload TIM2 (pcTextureStoreScreenRect), con alfa 0x80 => 1, y mapa imagen->textura con remapeo al compactar la memoria de texturas (Ps2TextureGarbageCollectionAll) y olvido al liberarla. Fallback a lectura por CPU si falla el blit (`rtt_gpu_copy=0` lo fuerza). La textura de render del juego (256x256) pasa a tener almacenamiento fisico escalable (`render_texture_scale`, defecto 2; UV logicas sin cambio).
- Correcto en lo revisado: orden de franjas validado (y == filas capturadas), cambio de tamano reinicia la entrada, 16 entradas maximas, fallback no mezcla franjas.
- Integracion con esta rama: pcRendererCopyScreenRectToTexture hace batch_flush() + gl_shadow_invalidate() (cambia FBO/viewport/scissor/colormask fuera de apply_state); pcRendererFlushTransparent{,I} vacian el lote aunque el OT este vacio.
- A vigilar: render_texture_scale=2 amplia con filtro lineal desde 640x480 (doble filtrado, algo mas suave que la copia 1:1 de la GS); scale=1 es lo exacto con render 640x480. Mismo comportamiento que en la rama probada por el usuario.

## 0.9.145: medicion de 0.9.144 y arreglo del contador de lotes
Log 8d44cc06 (0.9.144, render_texture_scale=4, GPU-only capture activa): 91 ventanas de 60 frames, promedio 19.3 ms (mediana 20.7, la peor ventana 28.5 ms), 0 ventanas por encima de 33 ms. Envio de tiras opacas: 0.34 us/vertice (antes 1.5 en 0.9.141 con 1.6/0.63 segun escena) => ~4x menos. plist 74.6 us/chunk.
- Contador "GL batches" del log era acumulado (no se reiniciaba por frame): ahora se reinicia junto con los demas de stat_*.

## 0.9.146: ruta GPU paralela para la conversion de vertices 3D (gpu_vertex) + mediciones separadas
Objetivo del usuario: datos del juego -> geometria nativa -> GPU, sin conversiones/emulacion PS2 innecesarias; NO sustituir la ruta actual: ruta paralela activable por INI para comparar con F8; medir por separado CPU por vertice, envio y GPU.
- Opcion: `gpu_vertex=0|1` en recvx.ini (o RECVX_GPU_VERTEX). Defecto 0 = ruta CPU de siempre, intacta. Reiniciar el juego para alternar; F8 en cada modo y comparar.
- Ruta GPU (`screen_space=3`): pcSubmitStrip3D copia el registro crudo de la VU1 (S,T,Q,R,G,B,A,X,Y,Z,F; 11 floats = mismo PcNativeVertex) y calcula en CPU solo lo que es logica de ensamblado: el filtro de recorte ADC (kick) y, SOLO en tiras con mezcla (para ordenar el OT), la Z entera. El vertex shader hace con las mismas operaciones y orden que la CPU: XY punto fijo 12.4 (floor(x*16)/16 - 1728/1808), Z de 16 bits (sz=-a+q*-b, clamp 0..65534, floor, 1-zc/65535), FTOI0 de color/niebla (floor(clamp(x,0,255))/255, alfa /128 con tope 1), S/Q*tam en texels, w=1/q. Constantes de Z de la GS (Ps2_zbuff_a/b) viajan en PcNativeDrawState (entran en la clave de agrupacion de draws).
- Verificacion (pc/tools/test_gpu_vertex.c, 10M vertices, 5 camaras, incl. Q~0, colores fuera de rango): GLSL transcrito vs CPU = 0 diferencias. Variante "GPU" (multiplicar-sumar fusionado + division como reciproco), tras la cuantizacion del fragment shader: 0 diferencias de Z de 16 bits, color y niebla; U/V hasta 1 ulp. LIMITE: es una transcripcion y una simulacion de libertades de la GPU, no ejecuta el driver; la confirmacion real es F8 en ambos modos.
- Mediciones (debug=1 + profile_game=1), tres lineas separadas:
  1. `PROFILE strips3D [CPU|GPU]`: CPU por vertice ("convert": conversion o copia + recorte ADC) y envio por vertice (ensamblado + cola/lote + GL).
  2. `PROFILE gpu scene`: tiempo de GPU de la escena con GL_TIME_ELAPSED en anillo de 6 consultas (lectura sin bloquear), junto a vertices/draws/lotes por frame y ns/vertice.
  3. `PROFILE vu1Draw ...` y `PROFILE CNK ...` (ya existentes).
- Que NO hace todavia (siguiente): colores de vu1Draw*/iluminacion siguen en CPU (la VU1 emulada en C), el filtro ADC sigue en CPU, el OT de transparencias sigue ordenando en CPU, y las tiras 2D/sprites (pcSubmitPrepared3D) no pasan por la ruta cruda.

## 0.9.147 - gpu_vertex: la cola de transparencias leia el alfa crudo
`item_may_be_translucent()` (pc_renderer.c) decidia si un item del OT tiene fragmentos con alfa < 1 leyendo `vertices[i].a < 0.9961`.
Con `gpu_vertex=1` (screen_space 3) `a` es el registro crudo de la GS (0..128+), asi que 63.75 contaba como opaco: los paneles
translucidos (tex 45, alfa 0.49) se dibujaban en la pasada opaca (con escritura de Z) y salian lechosos. Ahora se aplica la misma
conversion que el vertex shader (floor/clamp/128) antes de comparar. Leccion: ningun codigo del renderer puede leer r,g,b,a,x,y,z,u,v
de un vertice en modo 3 sin convertirlo; auditado, solo existia esta lectura con efecto (el resto es log).

## 0.9.148 - gpu_vertex: auditoria de consumidores de vertices
Tras el fallo del alfa (0.9.147) se audito todo lo que lee PcNativeVertex despues de pcSubmitStrip3D: renderer (draw_immediate,
queue_transparent, item_may_be_translucent, logs), pcAssemblePrepared, pc_movie.c. Hallazgo: los sprites (topologia 6) copian
Z/color/niebla del 2o vertice pero la Q del 1o en dos esquinas; con vertices crudos la Z sale de la Q en el shader, asi que el
resultado cambiaba. Las tiras de topologia 6 se envian por la conversion CPU aunque gpu_vertex=1. El resto es equivalente.

## 0.9.149 - gpu_vertex tambien para el empaquetador del EE (Ps2AddPrim3D / Ps2AddPrim3DMod)
Commit independiente (revertible solo): `pcSubmitPrepared3DGpu` + `screen_space 4`. Con gpu_vertex=1 la CPU ya no ejecuta
pcPs2Prim3DCore ni la conversion por vertice de pcSubmitPrepared3D; copia el registro de 12 floats y el vertex shader hace lo
mismo que la ruta CPU: XY=(int)(X*16)/16 (trunca hacia cero, NO floor como el modo 3), Z=(int)(sz*16)/16 (con fracciones de 1/16,
distinto del Z entero del modo 3), color/niebla FTOI0, S,T*tam. Posicion NO homogenea (w=1) y S/Q en el fragmento, como el modo 1.
La CPU conserva solo el kick (ADC de 6 bits, copiado de pcPs2Prim3DCore) y la Z media del OT (solo con ABE). Color entero
(floating_color=0): la CPU pasa (bits&0xFF) como float 0..255. Sprites (topologia 6) siguen por la ruta CPU.
Consumidores auditados: item_may_be_translucent (convierte alfa en modos 3 y 4), pcSubmitVertices (zbuff y texture_perspective para 4),
queue_transparent (solo lee z si !screen_space), pcAssemblePrepared (solo copia; sprites excluidos), logs. Perfil: "PROFILE prepared3D".
Prueba numerica: pc/tools/test_gpu_vertex4.c, 0 diferencias en 2M casos (sin FMA). La ruta CPU sigue siendo referencia y fallback.

## 0.9.150 - OT: items consecutivos con el mismo contexto salen en un solo draw
Commit independiente. Antes, `flush_transparent` ponia `batch_lock` y emitia un draw por item de la cola. Ahora `draw_queued_item`
compara el item con el anterior (`queue_same_context`: estado de dibujo, estado global capturado, topologia y mitad de alfa efectiva)
y, si coincide, lo acumula en el lote de draws inmediatos. Si el contexto cambia, `batch_flush()` ANTES de `restore_frame_state`,
porque el lote se emite con los globales vigentes (alpha_pass, ot_writes_depth, mezcla, scissor, niebla, Z). El orden del OT no
cambia nunca. `batch_lock` desaparece (ya nadie lo usa). Se ve en el log: "GL batches" baja frente a "draws" y a `queued`.
Reversible con `git revert` de este commit. gl_batch=0 tambien lo desactiva (cada item emite su draw).

## 0.9.151 - Perfil de GPU por pasada (solo con debug=1 + profile_game=1)
Commit independiente, solo medicion: no cambia lo que se dibuja. Marcas `glQueryCounter(GL_TIMESTAMP)` (nucleo de GL 3.3) entre
categorias: directo (limpiar, tiras opacas, 2D), OT (flush_transparent), sombras (ShadowBegin..End y Compose) y copia a textura
(CopyScreenToRenderTexture / CopyScreenRectToTexture). `gpu_mark()` vacia el lote antes de marcar. El intervalo entre dos marcas se
atribuye a la categoria activa. Nueva linea cada 120 frames: "PROFILE gpu passes". Incluye tambien el tiempo de CPU de la escena
(begin..end): `GL_TIME_ELAPSED` cuenta tambien los huecos en que la GPU espera a la CPU, asi que si el total de GPU ~ el CPU de la
escena, el "GPU scene" estaba inflado por espera y no es coste real de GPU. Es la primera cosa a mirar en el log.

## 0.9.152 - Copia a textura (render_texture_scale): desglose y menos relleno de alfa
Log f5286098 (cuarto del agua, scale 4, gpu_vertex=1): por frame directo 1-7 ms, OT 0.5-1.7, sombras 0.07, **copia a textura 9-19 ms
(3 copias de 2048x2048)**. En los frames de captura el CPU de bhMainSequence "render-texture" tambien marca ~20 ms: la CPU espera a esa GPU.
Cambios: (1) el perfil parte la copia en preparar / limpiar / blit / alfa. (2) la limpieza de alfa (A=1, mascara de color solo A) se
hacia sobre TODA la textura en cada una de las 3 bandas; ahora solo sobre el rectangulo recien copiado (scissor x*scale, y*scale,
vw*scale, vh*scale). Resultado identico: y==0 ya limpia RGBA=(0,0,0,1) y las bandas anteriores ya repusieron su alfa.
No se asume que esto explique los 6 ms por copia; el siguiente log dira que fase pesa (linea "PROFILE gpu passes").

## 0.9.153 - Copia a textura: el coste no es de relleno, es de espera (orphaning al inicio de captura)
Logs de114157f9 (scale 4) y 0104dfe3 (scale 2), cuarto del agua: por frame de captura el "blit" cuesta 8-17 ms para 3 copias y es IGUAL con
escala 2 (1024x1024) que con 4 (2048x2048); preparar/limpiar/alfa suman < 0.3 ms. Un blit de 640x480 a 1024^2 no puede costar 3-6 ms
de GPU: el coste no depende de los pixeles, asi que es una espera (la textura destino sigue en uso por los draws del frame anterior,
o el driver la prepara). Cambio: al empezar una captura (y==0) se re-especifica la textura con glTexImage2D(NULL) del mismo tamano
("orphaning"): el contenido viejo ya no sirve porque la limpieza de y==0 rellena toda la textura, asi que el resultado es identico.
Tambien se mide el CPU dentro de glBlitFramebuffer ("CPU dentro de glBlitFramebuffer" en PROFILE gpu passes): si es ~ el tiempo de
blit, la CPU espera dentro de la llamada (sincronizacion); si es ~0, el tiempo es de GPU. Si el orphaning no lo arregla, el
siguiente paso es doble buffer (ping-pong) de la textura destino por render target.

## 0.9.154 - rtt_blit_draw=1: copia a textura por draw (ruta paralela, opt-in)
Log 5eb925c7 (0.9.153, scale 4): el orphaning NO bajo el blit (6-18 ms por frame de captura) y "CPU dentro de glBlitFramebuffer" = 0.00,
asi que no es una espera de CPU ni de relleno (el coste era igual a escala 2 y 4). Hipotesis que queda: el blit escalado/invertido con
LINEAR de glBlitFramebuffer toma una via lenta del driver (NVIDIA GTX 1050 Ti). Para comprobarlo sin tocar la ruta de referencia:
INI `rtt_blit_draw=1` dibuja un triangulo sobre el rectangulo destino y el fragmento muestrea color_target con el mismo mapeo
(centro de pixel destino -> origen + (px+0.5)*(ancho_origen/ancho_destino), Y invertido, LINEAR, borde fijado). Por defecto 0 (blit).
Se compara con F8 (misma escena, 0 vs 1) y con "blit X ms" de PROFILE gpu passes. Si no cambia el tiempo, el coste no esta en el
blit sino en otra cosa (p.ej. reloj de la GPU en frames ligeros) y la ruta se descarta. El orphaning de 0.9.153 queda (inofensivo).

## 0.9.155 - rtt_blit_draw=1 por defecto
Log 4b6f76c2 (0.9.154, scale 4, rtt_blit_draw=1): blit 8-18 ms -> 0.2 ms por frame de captura; GPU de escena (~4300 vertices) 18-20 -> 7.2 ms.
Usuario: F8 sin diferencias visibles. `rtt_blit_draw=0` vuelve a glBlitFramebuffer (referencia). El CPU de la seccion render-texture
(~21 ms, redibujo de la escena) no cambia: el siguiente cuello es CPU. Los picos de 144 ms GPU / 38 ms CPU eran el volcado de la rafaga F8.

## 0.9.156 - Perfil de CPU: draws GL y enlace de texturas (solo medicion)
Log 4b6f76c2 (cuarto del agua): en los frames de captura bhMainSequence "render-texture" = ~22 ms de CPU = bhAllDrawModel (room 11.8 ms,
objetos 6.7, jugador 1.75). Dentro de room, "PROFILE CNK type": tipo 8 (njCnkCtTid = cambio de textura, 42 llamadas/frame) = 10 ms
(0.24 ms por llamada) y tipo 66 (tiras) solo 1.3-1.7 ms. El chunk de textura solo llama a njSetTextureNumSys -> Ps2TexLoad ->
pcNativeTextureLoad (los contadores "PROFILE TEX" de Ps2TexLoad estan en la rama #else de PC y siempre salen 0). Candidatos:
(a) hash_bytes de imagen+CLUT en cada enlace (bind_memo solo recuerda UNA superficie por frame), (b) vaciado del lote GL pendiente
al cambiar de textura (CPU del driver), (c) pcRendererConfigureTexture (glTexParameteri en cada carga), (d) decodificar+subir.
Nuevos contadores (solo con profile_game=1): "PROFILE texture bind" (total / hash / decodificar+subir / enlazar+sampler, binds/frame) y,
en "PROFILE gpu passes", "CPU en draws GL X ms (N draws/frame)". No cambia lo que se dibuja.

## 0.9.157 - Enlace de texturas: hash de contenido mas rapido + memo por frame opcional
Log d419d0ed (cuarto del agua, 0.9.156): "PROFILE texture bind" total 8.8-14.0 ms/frame, de los cuales **hash 8.7-13.8 ms** (99%),
decodificar+subir 0.00, enlazar+sampler 0.07-0.17, ~100-137 enlaces/frame; "CPU en draws GL" solo 0.21-0.37 ms (125-155 draws/frame).
O sea: el coste de CPU de los chunks de textura (CtTid) era hash_bytes de imagen+CLUT en cada enlace (bind_memo recordaba una sola superficie).
1) `hash_bytes` ahora usa 4 acumuladores de 32 bits independientes (estilo xxHash32), pensado para el build x86 de 32 bits
   (el FNV de 64 bits se expande en imul encadenadas). Mismo criterio exacto (contenido completo), solo cambia la funcion;
   el hash no se guarda en disco. pc/tools/test_texture_hash.c: 0 fallos en cambios de 1 byte, bloques intercambiados, +x/-x, desplazados.
   En x86-64 (host de pruebas) 1.5x mas rapido; el beneficio esperado en 32 bits es mayor, sin medir.
2) `tex_frame_memo=1` (INI, por defecto 0): bind_memo pasa de 1 a 64 entradas por frame (misma suposicion ya documentada: sin recargas
   ni subidas de CLUT entre medias). Ruta paralela, se compara con F8. Con 0 el comportamiento es el de siempre.

## 0.9.158 - tex_frame_memo: memorizar el hash de la IMAGEN, no el enlace completo
Logs b0e7bf80 (tex_frame_memo=0) y ffdc6f1f (tex_frame_memo=1), cuarto del agua, 0.9.157. Hash de contenido (ventanas con ~110-137 enlaces/frame):
0.9.156 8.7-13.8 ms -> 0.9.157 con memo=0 **6.0 ms** (hash de 4 acumuladores de 32 bits, ~2x); render-texture de CPU 21.9 -> 12.1-12.7 ms.
El memo de 64 entradas de 0.9.157 apenas ayudo (5.45 ms con 110 enlaces): la clave incluia vram_clut_generation, que cambia con cada
subida de paleta (el juego sube la paleta de cada textura paletizada), asi que casi nunca acertaba.
Ahora `tex_frame_memo=1` memoriza solo el hash de la imagen por (puntero, tamano, frame), hasta 64 imagenes; el hash del CLUT (<=1 KB) se
recalcula siempre, de modo que los cambios de paleta se detectan exactamente igual. bind_memo vuelve a una sola entrada (como siempre).

## Pendiente anotado (tras 0.9.158): hash de texturas en paralelo
- Medido (sala del agua, `tex_frame_memo=1`, 0.9.158): hash 5.5 ms/frame de ~12 ms de CPU en `render-texture`; ~128 binds/frame, ~43 us/bind. El memo por frame solo ahorra ~0.5 ms (casi todas las imagenes son distintas).
- Idea aceptada por el usuario, NO implementada: pre-hashear las imagenes del frame en hilos de trabajo (resultado identico bit a bit), opt-in por INI, comparable con F8. Descartada la via "texturas estaticas sin hash" (riesgo de congelar animadas).
- Antes de hacerlo: medir el frame completo contra 16.7 ms; solo importa para 60 fps (Task #8).

## 0.9.159 - color por vertice de vu1Draw* sin la unidad vectorial (opt-in `vu1_color_native`)
- Auditoria: `vu1DrawTriangleStrip*` (ps2_Vu1Strip.c) calcula por vertice el color con una de 11 `vu1GetVertexColor*` (indice `usMode & 0xF`), despues clip de volumen, S/T/Q = U*Iz, V*Iz, Iz y posicion. Las 11 son matematica pura de (color del vertice fIr..fA, `vu1Ambient/Diffuse/Specula`, `fVu1AlphaRatio`) -> fR..fA; en PC se ejecutaban como macro-codigo VU0 transpilado (memcpy a `pcVu0.vf[]`, `vu_f`, banderas MAC que nadie lee): ese era el coste de ~0.33-0.43 us/vertice.
- Nuevo `pc/include/pc_vu1_color.h`: las 11 como C escalar, misma secuencia de operaciones, cada resultado por `vu_f` (inf/NaN -> max, denormal -> 0). Funciones puras: no tocan `pcVu0`. Modos 7 y 10 (Spe3): potencia 17 = 17 multiplicaciones sucesivas redondeadas una a una, como el bucle de la VU. Modo 4 (DifAmb) usaba vf20/vf22 (registros fijados por `vu1SetDiffuseMaterial/SetAmbient`): la ruta nueva lee `vu1Diffuse/vu1Ambient` (vf20 = vu_f(128*d) = vu_f(vu1Diffuse.rgb); vf22 = copia de vu1Ambient).
- Cero con signo: `max(-0,0)` en C (`fmaxf`) esta sin definir (cada libm/compilador elige; glibc daba -0). La VU ordena -0 < +0, asi que `pcvc_max0` fija +0. Solo cambia el signo de un cero en el float de color; el entero resultante (FTOI/GS) es el mismo.
- `pc/tools/test_vu1_color.py` (+ `.c`): extrae las 11 funciones transpiladas del fuente, las compara con la ruta nueva: 4 400 000 comparaciones (400 000 entradas x 11 modos, con inf, NaN, denormales, +-0, valores fuera de rango): 0 diferencias reales, 18 434 que solo difieren en el signo de un cero.
- INI `vu1_color_native` (env `RECVX_VU1_COLOR_NATIVE`): 0 = transpiladas (por defecto), 1 = C escalar, 2 = ejecuta ambas, devuelve la de referencia y escribe en recvx.log "vu1_color verify: DIFERENCIA ..." (primeras 16) y un resumen cada 4M vertices. Indices >10 siguen yendo a la tabla original (igual que antes).
- No retirado nada: las 11 funciones transpiladas y la tabla `pColorCalcFuncTbl` siguen siendo la referencia.
- Sin compilar con MSVC (no disponible aqui). Revisado: arnes standalone con gcc (0 diferencias) y el bloque de integracion compilado aislado con los mismos tipos (ps2_Vu1Strip.c entero no se puede revisar aqui: falta ninja.h del SDK).

## Inventario de emulacion retirable (tras 0.9.159) - sin cambios de codigo
- **A. `pc/src/gs/` (gs.c 963, gs_gl.c 3112, gs_mem.c 912, gs_replace.c 364 + cabeceras), `pc_gs_selftest.c`, `pc/tests/gs_mem_blockpath_test.c`, `pc_gs.h`:** NO se compilan (`pc/tools/common.py:pc_sources()` solo globbea `pc/src/*.c` y `pc/src/vu/*.c` y excluye el selftest: "The native renderer replaces the complete PC GS interpreter"). `pcGsInit` no la llama nadie. Borrado = efecto cero en el binario. Unica funcion perdida: `gs_replace.c` = packs de texturas HD de PCSX2 (`hd_textures=`, documentado en README y en recvx-config) que NO funciona en el renderer nativo (hash sobre bloques de memoria GS, que ya no existen). Decidir: portar (hash de imagen+CLUT nativo) o quitar la opcion de README/config.
- **B. Ruta VU1 emulada (`vu1=1`, default 0; `pcVu1Enabled()` en ps2_dummy.c):** `pc/src/vu/vu1_micro.c` 6218, `pc_vif1.c` 84, `vsm/ps2_vu1.vsm` 1085 (fuente del generado), `pcVu1GifPacket` y `pcVu1GifSink` en ps2_dummy.c, y 2 ramas `if (pcVu1Enabled() ...)` con sus `pcVif1Dma` en ps2_NinjaCnk.c (lineas ~2395 y ~2869). Es la unica ruta que usa GIF/VIF. Ayuda compartida con el empaquetador del EE (comentario en ps2_dummy.c ~1831): hay que conservar lo comun. Era el oraculo de verificacion (0.9.120/121).
- **C. VU0 (siempre en uso):** `vu0_micro.c` 3777 (interprete generado de `vsm/ps2_vu0.vsm`). `pcVu0Micro()` despacha a C nativo para 237/269/394 (`vu0_native.c`, default 1) y 49 CALCPOINT (`vu0_calcpoint.c`, SIMD); el resto pasa por el interprete: 7/42 (CALCPOINT init/end), 302/327/333/339 (SCISSOR work, solo al recortar), 365 (init calc). Aun dependen del estado `pcVu0` (vf04/05/15/18/19, CLIP, vi02). Nativizar de verdad = funciones puras sin registros VU0 en el C del juego (ps2_Vu1Strip.c, ps2_Vu1Scissor2.c, ps2_NinjaCnk.c, ps2_NaMatrix.c).
- **D. GIF/VIF:** en la ruta por defecto no existen (el empaquetador del EE va directo a `pcSubmitVertices`); solo viven dentro de B.
- **E. Interruptores de rutas paralelas** (colapsables cuando se validen): `gpu_vertex`, `vu1_color_native`, `vu0_native`, `gs_int`, `gl_shadow`, `gl_batch`, `rtt_gpu_copy`, `rtt_blit_draw`, `tex_frame_memo`, `vu_trunc`.
- Orden propuesto (un commit cada uno): 1) borrar A (tras decidir HD), 2) borrar B, 3) nativizar C micro a micro con arnes, 4) colapsar E.

## Paso 1 de retirada: emulador de GS borrado (sin cambio de binario, version sigue 0.9.159)
- Milestone creado antes: rama `milestone/0.9.159` en `f26ac7dd` (el tag `milestone-0.9.159` no se pudo subir: 403, solo local).
- Decision del usuario: texturas HD de PCSX2 (`hd_textures=`) NO se portan ("demasiado trabajo por algo innecesario"); solo las fuentes en HD se podran meter despues. La opcion queda en el INI y en recvx-config (campo "HD texture pack") para eso; README lo dice. `pc/third_party/xxhash.h` queda sin uso (por si las fuentes HD lo quieren).
- Borrado: `pc/src/gs/` (gs.c, gs_gl.c, gs_mem.c, gs_replace.c, gs_internal.h, gl_funcs.h), `pc_gs_selftest.c`, `pc/tests/gs_mem_blockpath_test.c`, `.github/workflows/test-gs-block-transfer.yml`, `pc/include/pc_gs.h`, `pc/include/pc_texture_cache.h`. `pc/tools/common.py:pc_sources()` ya no filtra el selftest. Conjunto compilado identico (29 fuentes de pc/src). READMEs y handoff de rando actualizados.
- Queda codigo MUERTO que aun nombra la API borrada: en `ps2_dummy.c` la rama `#else` de `Ps2TexLoad` (subida de texturas estilo PS2 + "asset cache": `pcGs*`, `pc_ps2_texture_bind_cache`, `PcPs2TextureBindCache`, `Ps2EnsureTextureImage` con argumentos PC). No se compila en PC; es un paso aparte (cortar con cuidado: parte esta entrelazada con funciones compiladas como `Ps2PcTextureSourceCacheReset`).

## 0.9.160 - paso 2: ruta VU1 emulada (VIF1/GIF/microcodigo) retirada
- `ps2_NinjaCnk.c` (`njCnkCsUvh` y `njCnkCsUvn`): el bloque de la VU1 (DMA al VIF1 + MSCAL, ~330 lineas cada uno) queda solo bajo `#ifndef TARGET_PC` (compilacion PS2 original); en PC solo existe la ruta del EE (`vu1Draw*`), la que se usaba con `vu1=0`. Se quitaron las mitades `TARGET_PC` anidadas del bloque (`pcVif1Dma`, `pcVu0StripClip`, `pcVu0StripPack`, carga de vf8) y los `extern pcVu1Enabled/pcVif1Dma`.
- Borrado: `pc/src/vu/vu1_micro.c` (6218 lineas, generado), `pc/src/vu/pc_vif1.c`, en `ps2_dummy.c` `pcVu1GifPacket` y `pcVu1Enabled` (y su log "VU1: emulacion ..."), en `vu0_calcpoint.c` `pcVu0StripClip/Pack` (solo servian a ese bloque), en `pc_vu.h` `PcVu1/pcVu1/pcVu1Micro/pcVu1XgKick/pcVif1*/pcVu1GifSink`. `vu_micro2c.py` ya solo genera VU0. Fuentes compiladas: 29 -> 27.
- Conservado a proposito: `vsm/ps2_vu1.vsm` y su entrada en `compile_config.json` (programa VU1 original del juego, necesario para la compilacion PS2 y como documentacion). INI `vu1=` / `RECVX_VU1` ya no hacen nada.
- Pendiente menor: `PcVu0` aun reserva `mem[1024]` (16 KB, de la VU1) y `top/itop`; VU0 usa 256 qw. Se puede reducir cuando se nativice VU0. Sin compilar con MSVC; revisado: balance de `#if/#endif` y llaves, `vu0_*.c` con gcc `-fsyntax-only` sin errores (ps2_dummy.c / ps2_NinjaCnk.c enteros no se pueden revisar aqui: falta ninja.h).

## 0.9.161 - `vu1_color_native` pasa a 1 por defecto
- Evidencia: `=2` (compara con la transpilada) sobre 54.5M vertices, 0 diferencias reales (0.9.159); el usuario juega con `=1` desde la 0.9.159 y validó la 0.9.160 con `=1` sin defectos. `milestone/0.9.160` (f3b2764a) queda como retorno con la ruta antigua. `=0` sigue disponible (transpiladas).
- Hallazgo al preparar el paso 3 (VU0): `VU0_CALCPOINT_INIT/END` (micros 7 y 42) NO son calculo: guardan/restauran vf04..vf14, vf17, vf24..vf31 en la memoria de la VU0 (SQ/LQ) alrededor de CALCPOINT; solo existen porque el micro usa el archivo de registros. No se "nativizan" aparte: desaparecen cuando CALCPOINT sea una funcion pura. Acoplamiento medido: `pcVu0.vf[]` aparece 417 veces en 5 ficheros del juego: ps2_Vu1Strip.c 356 (las 11 vu1GetVertexColor* transpiladas son la mayoria), ps2_Vu1Scissor2.c 25, ps2_NinjaCnk.c 24, ps2_NaMatrix.c 11, ps2_NaView.c 1.
- Plan paso 3 (un commit cada unidad): 3a retirar las 11 color transpiladas + registros vf20/vf22 y `INIT_CALC_COLOR` (365 en Vu1Strip); 3b CALCPOINT (7/49/42) como funcion pura con las matrices en una estructura de contexto (carga en NaMatrix/NaView); 3c clip (237/269/394) y scissor (302/327/333/339) como funciones puras; 3d borrar `pcVu0`, `vu0_micro.c`, `vu0_native.c` y la generacion de VU0.

## 0.9.162 - paso 3, unidad 1: color por vertice transpilado retirado de PC
- `ps2_Vu1Strip.c`: las 11 `vu1GetVertexColor*` quedan solo bajo `#ifndef TARGET_PC` (version PS2 original, con su asm); en PC `pColorCalcFuncTbl` apunta a las 11 funciones de `pc/include/pc_vu1_color.h`. Se quitan el modo de verificacion (`vu1_color_native=2`), el interruptor `vu1_color_native` / `RECVX_VU1_COLOR_NATIVE` (ya no existe: siempre nativo) y el arnes `pc/tools/test_vu1_color.{c,py}` (necesitaba las transpiladas; vive en `milestone/0.9.160`). Usos de `pcVu0.vf[]` en ese fichero: 356 -> 232.
- NO se tocan todavia, porque aun los consume otra ruta: los bloques de `vu1SetDiffuseMaterial/SetSpeculaMaterial/SetAmbient` que escriben `pcVu0.vf[20..22]` y la llamada `pcVu0Micro(365)` (INIT_CALC_COLOR). Hallazgo: `vu1DrawTriangleStripTransDouble` y variantes (5 sitios) NO usan `pColorCalcFuncTbl`: calculan color + clip con el micro VU0 394 (`VU0_CALC_COLOR`, nativo en `vu0_native.c:color_routine`), que lee vf20..vf22 y la tabla de modos fijada por 365. Esos registros y el 365 se retiran en la unidad 3c (clip+color como funcion pura). `color_routine` es una segunda implementacion de las mismas 11 formulas: al nativizar 394 debe reusar `pc_vu1_color.h`.
- Sin compilar con MSVC. Revisado: balance `#if/#endif` y llaves, bloque nativo compilado aislado con gcc `-Wall -Wextra` sin avisos y ejecutado.

## Diseno paso 3, unidad 2 (CALCPOINT puro) - SIN codigo todavia
- Funcion del juego: `njCnkCvVnPs2` (ps2_NinjaCnk.c ~1546): vertice+normal -> posicion de vista, proyeccion, iluminacion de hasta 4 luces, flags de clip. Por vertice el micro 49 (CALCPOINT) hace: `vf18 = CN * pos` (CN = matriz actual de Ninja, vf28..31), `vf19 = CN * normal`, `Q = 1/vf18.z`, `vf06 = (vf18.xy * vf17.xy * Q, vf01.z * Q, vf19.z)`, 4 luces (puntual o paralela segun mascaras vi07/08/09/10, datos de luz en vf24/25/26/27/12/13), color = sum(luz_k * colores vf07,09,10,11 de `v[7..10]`), `vf05 = M2 * vf18` (M2 = matriz de vista a clip, vf24..27 cargada en ps2_NaView.c:282) y 6 bits de clip por vertice en un historial de 24 bits (`vi11`/`Vu0ClipFlag`, solo cuenta el ultimo valor).
- INIT (7) y END (42) solo guardan/restauran vf04..14, vf17, vf24..31 en mem[56..74] y copian los parametros de luces `v[11][4]` (vf4..vf14) a vf24-27/12/13 -> se vuelven innecesarios.
- Estado compartido que hay que sacar de `pcVu0.vf[]` a una estructura propia (`PcViewCtx`): CN (vf28..31; ya abstraido como `pcVu0CN` en pc_vu0.h, escrito en NaMatrix.c: lineas 442/1632/2106-2111/2170-2172/2398), M2 (vf24..27, NaView.c:282, tambien lo lee ps2_NinjaCnk.c:2269 y las rutinas de color/clip de Vu1Strip), escala de pantalla vf17.xy (`vu1SetScreenAspect`, Vu1Strip ~257), vf01 (NaMatrix.c:38), vf16/vf23 (offset, near/far; `vu1SetScreenOffset/NearFarClip/Projection`). Los mismos datos los usan el clip (237/269/394) y el scissor: por eso la unidad 3c reutiliza `PcViewCtx`.
- `pcVu0CalcPointSoA` (vu0_calcpoint.c, SSE2, 4 vertices en paralelo) ya contiene toda la matematica; se vuelve funcion pura `pcCalcPoint(const PcViewCtx*, const PcLightBlock*, const float* in, VU1_STRIP_BUF* out, int n, uint32_t* clip_hist, float* fog)`; el primer y ultimo vertice dejan de pasar por el micro (ya no hay estado VU que preservar).
- Verificacion: modo paralelo `calcpoint_native=0/1/2` como `vu1_color_native` tuvo (2 = micro y pura, compara salida byte a byte: posicion, normal/luz, proyeccion, fog y historial de clip). Se prueba en las mismas escenas con luces puntuales (sala del agua, interiores).
- Etapas (cada una con su commit y validacion): A) `PcViewCtx` + alimentarla en paralelo desde los puntos que hoy escriben vf24-27/17/1/16/23 y CN (sin cambiar ningun consumidor); B) `pcCalcPoint` puro + modo 2 de comparacion; C) hacerlo por defecto y retirar micro 7/49/42 y `vu0_calcpoint.c`.

## 0.9.163 - CALCPOINT puro (etapas A+B)
- `pc/include/pc_calcpoint.h` + `pcCalcPoint()` en vu0_calcpoint.c: SoA SSE2 sin registros VU0. Hallazgo: INIT pone vi11=0x3F, asi que el flag de clip es el AND de los 6 bits de todos los vertices (el historial previo no influye); no se escribe `Vu0ClipFlag` si n==1 (igual que antes).
- Estado fuera de pcVu0: matriz de vista copiada en `pcViewSetClipMatrix` (NaView.c), aspecto/proyeccion de `fVu1AspectW/H`, `fVu1Projection`, CN = pcVu0CN, luces = bloque `v[11][4]`.
- INI `calcpoint_native` (o RECVX_CALCPOINT_NATIVE): 0 = micro (default), 1 = nativa, 2 = ambas y compara (log "calcpoint MISMATCH"/"calcpoint verify").
- Pendiente: validar con el usuario en modo 2; luego default 1 y retirar micros 7/49/42 y la ruta SoA vieja.

## 0.9.166 - CALCPOINT nativo como unica ruta (etapa C)
- Validacion con calcpoint_native=2 (milestone/0.9.165): posicion de vista, proyeccion, fog y clip sin diferencias reales; solo ULPs: proyeccion x/y 1 ULP y canal azul del color 2-3 ULP (~2e-7) en el primer/ultimo vertice del chunk, que en la referencia pasaban por el micro escalar (no reproducible en gcc: 0/20000 contra el micro real).
- `njCnkCvVnPs2` (PC) llama solo a `pcCalcPoint`; retirados micros 7/49/42 de esa ruta, la antigua SoA, `pcVu0CalcPointN`, RECVX_VU0_BATCH y `calcpoint_native`.
- Pendiente 3c: clip (237/269/394) y scissor (302/327/333/339); 3d: borrar pcVu0 y el interprete.

## 0.9.167 - Clip de volumen de vista puro (3c, paso 1)
- `pc/include/pc_clip.h`, `pc/src/vu/pc_clip.c`: `pcClipStep(PcClipState*, p4, view, all)` replica micros 269/237 (historial de 3 vertices vf15/18/19, historial de clip 24 bits, vi1/vi2 con las mascaras fcor). Harness gcc contra el micro real (tabla de color inicializada con micro 365): 20000 casos de 269 y 20000 de 237, 0 diferencias.
- `_Clip_ViewVolume2` y `_Check_ClipViewAll` (ps2_Vu1Scissor2.c) pasan por `pcClipViewVolume`; INI `clip_native` (o RECVX_CLIP_NATIVE): 0 = micro (default), 1 = nativa (vuelca el resultado a vf15/18/19, clip, vi1/vi2 para el scissor que aun usa registros), 2 = ambas y compara (log "clip MISMATCH"/"clip verify").
- El sitio de ps2_Vu1Strip.c ~2276 (micro 237 con color real) queda en micro hasta el paso 2 (394 + color).

## 0.9.168 - clip_native=1 por defecto
- Validacion del usuario con clip_native=2: 81.674.241 llamadas, 0 diferencias (byte a byte). La ruta nativa pasa a ser la de por defecto (clip_native=0 vuelve al micro, 2 compara).

## 0.9.169 - Micros 237 (con color) y 394 puros (3c, paso 2)
- `pcClipStep(kind 0/1/2)` cubre 269/237/394 (394: un solo flag de clip, el del vertice nuevo); `PcClipState` incluye `p14` (ultimo vertice enviado a clip) porque 394 en 3 sitios (strips TransDouble, 2º vertice en adelante) NO recarga vf14 y vuelve a transformar el ultimo vertice de `_Clip_ViewVolume2` (se replica con `pcClipColorVertex(NULL, 2)`).
- Color de los micros: `color_mode()` en pc_clip.c (rutinas vu0GetVertexColor*, distintas de las vu1GetVertexColor* de pc_vu1_color.h: otros registros: dif=vf20, spe=vf21 (x31), amb=vf22, alpha=vf23.w, y el modo 8 suma vf18=h18). Materiales en `mat` alimentados por los setters vu1Set* (`pcColorSet*`, con truncado de la VU) y el modo por `pcClipSetColorMode` en el INIT_CALC_COLOR.
- Harness gcc contra el micro real: 60000 casos (11 modos, kinds 1 y 2, con/sin vf14 reutilizado), 0 diferencias en vf4, vf15/18/19, vf14, clip.
- `clip_native` (default 1) tambien gobierna estas rutas: 0 = micro, 2 = ambas y compara. La entrada/salida del color sigue viajando por pcVu0.vf[4] (espejo) hasta 3d.
- Pendiente: quitar setters vf20-22 y micro 365 (ahora ya innecesarios salvo modo 0/2), scissor (302/327/333/339), 3d.

## Validacion 0.9.169
- clip_native=2 con el color de 237/394: 70.746.113 llamadas, 0 diferencias (vf4, historial, clip, vi1/vi2). Rutas nativas validadas con los materiales reales. milestone/0.9.169.

## 0.9.170 - Scissor puro (3c, paso 3): micros 302/327/333/339
- `pc/include/pc_scissor.h`, `pc/src/vu/pc_scissor.c`: poligono en dos buffers de 4 cuartetos por vertice (los de la memoria VU0 80/128), `pcScissorSetNode` (302), `pcScissorClipPlane` (Sutherland-Hodgman por plano; 327/333/339 solo cargaban/guardaban cuartetos), `pcScissorEmit` (proyeccion final de DrawScissorPolygonOpaque2).
- Harness gcc contra los micros reales (copia literal de la rama PC de _ClipInter y del bucle de emision): 164.925 pasos de plano y 22.881 salidas, 0 diferencias, siempre que la referencia corra con truncado de la VU (como dentro de las funciones PCSP_BEGIN de vu1Draw*, que es desde donde se llama). Con redondeo al mas cercano en la referencia hay 1-14 ULP de diferencia: el codigo C de _ClipInter hereda el modo ambiente.
- INI `scissor_native` (RECVX_SCISSOR_NATIVE): 0 = micros (default), 1 = nativo, 2 = ambos y compara (log "scissor MISMATCH"/"scissor verify"). Compara carga inicial, cada plano (vertices + cuartetos) y la salida.
- Entradas que aun vienen de registros: vf15/18/19 (historial de clip), vf16/vf17/vf23.z (offset, aspecto, proyeccion). Se resuelven en 3d.

## 0.9.171 - scissor_native=1 por defecto
- Validacion del usuario con scissor_native=2: ~1.83M comprobaciones de poligono y >53K de salida, 0 diferencias. Ruta nativa por defecto. Con esto todos los micros VU0 usados por el juego (7/49/42, 237/269/394, 302/327/333/339) tienen ruta pura validada; falta 3d (borrar pcVu0, interprete y generacion).

## 0.9.172 - Retiradas las rutas de micro de clip y scissor (3d, paso 2)
- Con clip_native/scissor_native validados (0.9.169, 0.9.171) se eliminan los modos 0/2 y los verificadores: `pcClipViewVolume`, `pcClipColorVertex`, `pcScissorSetNode/ClipPlane/Emit` son la unica ruta. Respaldo: milestone/0.9.171.
- El micro 365 (INIT_CALC_COLOR / INIT_CALC_PROCESS) ademas de llenar la tabla de modos reiniciaba el historial de clip (vf15/18/19 = vf0): ahora `pcClipResetHistory()`.
- Ya no queda ninguna llamada a `pcVu0Micro` fuera del interprete. Siguiente: borrar `vu0_micro.c`, `vu0_native.c` y su generacion; despues, estado propio en vez de pcVu0 (depende del analisis G1 de ps2_Vu1Strip.c, delegado a GPT en coord/TASKS.md).

## 0.9.173 - Borrado el interprete de micros VU0 (3d, paso 3)
- Eliminados `vu0_micro.c` (generado), `vu0_native.c`, `pc/tools/vu_micro2c.py` y `pc/tools/test_vu0_native.c`. `pcVu0` y `pcVuTruncEnabled` pasan a `pc/src/vu/pc_vu0_state.c`. Quitados de `PcVu0`: `mem[1024]` (16 KB), `top`, `itop`; fuera `pcVu0Micro`.
- `vsm/ps2_vu0.vsm` y `vsm_parse.py` se conservan: `asm2c.py` los usa para resolver etiquetas al traducir ensamblador (herramienta de port; ya no genera llamadas utiles a pcVu0Micro).
- Respaldo: milestone/0.9.171 (con interprete y rutas de comparacion).
- Queda el uso de `pcVu0` como archivo de registros en ps2_Vu1Strip.c (234 usos: ScissorTriangle/DrawScissorPolygon* viejos, _Clip_ViewVolume, _Clip_Screen, rutas vu1Draw*, setters) y ps2_NaMatrix.c (macros pcVu0CN/pcVu0Last y constantes); depende del analisis G1.

## 0.9.174 - Integrado el trabajo de GPT (G1/G2)
- G2: `Ps2TexLoad` sin rama `#else` PS2 (revisado, correcto). G1: inventario util, con un error (`_Clip_Screen` si se llama, NaDraw.c:337); corregido en coord/TASKS.md. Todo el scissor/clip viejo de ps2_Vu1Strip.c esta vivo.
- Pendiente: reescritura del scissor de triangulos viejo y estado propio (sustituir pcVu0).

## 0.9.175 - ScissorTriangle en C plano (3d)
- Nuevo `pc/include/pc_tri_scissor.h` + `pc/src/vu/pc_tri_scissor.c`: `pcTriScissorPlane` recorta una lista de nodos (vertex/color/texUV/clipV) contra un plano (Sutherland-Hodgman, misma aritmetica truncada que la VU) y actualiza el historial de flags de clip de 24 bits (vi18).
- `ScissorTriangle` (ps2_Vu1Strip.c) pasa de ~780 lineas de VU0 transpilado a ~25 lineas de C: bucle de planos + alternancia de narray con flipflag. Sin `pcVu0` salvo el registro de flags, ahora accesible por `pcClipFlagsGet/Set` (pc_clip.c).
- Validacion: harness gcc contra el ScissorTriangle transpilado de 0.9.174 (1M triangulos aleatorios: 185K vacios, 40K intactos, 774K recortados): 0 diferencias en nodos de salida, nodeNum y historial de clip. Respaldo: 0.9.174.
- Rutas que lo usan: vu1DrawTriangleStripTransDoubleI (visor de items) y vu1DrawTriangleStripTransDouble1P (NaDraw 1P).

## 0.9.176 - _Clip_ViewVolume, _Clip_Screen, PushTriangleNodeArray y _CVV sin pcVu0 (3d)
- `pcClipViewVertex(out,in)` (matriz de vista -> clip + flags, devuelve el registro de flags de 24 bits) y `pcClipScreen(p4)` (flags contra el area de pantalla centro 2048, escala .75/1, semiancho 240) en pc_clip.c; `flags_push` unico para el registro compartido.
- `_Clip_ViewVolume`/`_Clip_Screen` quedan en una linea; `PushTriangleNodeArray` en C plano (nodo -> triangle.node[rotflag], rotflag cicla 0..2). `_CVV` (ps2_NinjaCnk.c) lee `pcViewClipMatrix()` en vez de pcVu0.vf[24..27] y usa `pcClipFlagsGet/Set`.
- Validacion: harness gcc contra los transpilados de 0.9.175, 1M casos aleatorios con historial de clip aleatorio: 0 diferencias en salida, valor devuelto e historial.

## 0.9.177 - vu1DrawTriangleStripTransDouble en C plano (3d)
- `pcClipColorVertex(p4, kind, color)`: el color entra y sale por parametro (antes viajaba por pcVu0.vf[4]).
- La tira principal pasa de ~590 lineas de VU0 transpilado a ~70: `StripPrimVertex` (color + clip + campos de VU1_PRIM_BUF) y el bucle con scissor nativo. Se quita la rama `clipswitch != 0` (muerta: clipswitch es constante 0).
- Validacion: harness gcc contra el transpilado de 0.9.176 (100K tiras aleatorias de 3..8 vertices, modos de color 0..8, matriz/materiales aleatorios): 0 diferencias en VU1_PRIM_BUF, historial de clip y secuencia de llamadas a scissor (52K con _Set_NodeArray, 21K con DrawScissorPolygonOpaque2).

## 0.9.178 - estado de pantalla propio, setters y emisores de poligono sin pcVu0 (3d)
- `PcScreen` (offset, aspecto, proyeccion) en pc_scissor.c con `pcScreenSetOffset/Aspect/Projection` (misma normalizacion `vu_f(0+x)` que el registro) y `pcScreen()`; sustituye a vf16/vf17/vf23.z. `pcScissorEmit(out,stride,count)` ya no recibe punteros a registros.
- `pcScissorProject(...)` generico (origen = 4 cuartetos con offsets/stride) lo usan pcScissorEmit (zFirst=0) y los emisores del scissor de triangulos (zFirst=1): las dos rutas del juego multiplican en distinto orden, con 1 ULP de diferencia en ~3% de los casos.
- Setters (Projection/NearFar/Offset/Aspect/Diffuse/Specula/Ambient/AlphaRatio) sin escritura a registros: vf20/21/22 y vf23.x/y/w no los lee nadie.
- `DrawScissorPolygonOpaque` y `DrawScissorPolygonTrans1P` en C plano (~10 lineas c/u).
- Validacion: harness gcc contra los transpilados de 0.9.177 (300K poligonos de 3..8 nodos, incluyendo z=0 y valores enormes): 0 diferencias en VU1_PRIM_BUF y argumentos de Ps2AddPrim3DEx/1P.

## 0.9.179 - vu1DrawTriangleStripTransDoubleI, InitNodeArraySet y ResetNodeArraySet en C plano (3d)
- ps2_Vu1Strip.c ya no tiene ningun `pcVu0`.
- `vu1DrawTriangleStripTransDoubleI` (visor de items): ~170 lineas de VU0 transpilado -> ~60 de C. Usa `pcClipViewVertex` para clip + nodo, `pcScreen()->offset` para el offset.
- Validacion: harness gcc contra el transpilado de 0.9.178 (100K tiras, 16 modos de color, 99% con ScissorTriangle): 0 diferencias en VU1_PRIM_BUF, nodos/rotflag/in/out del SCISSOR, historial de clip y secuencia de llamadas.
- Nota de fidelidad: TransDoubleI y TransDouble1P corren con el redondeo normal del host (no hay PCSP_BEGIN), asi que el transpilado anterior hacia la matriz de clip con redondeo al mas cercano; `pcClipViewVertex` (desde 0.9.176) trunca como la VU. La diferencia es de 1 ULP en coordenadas de clip y solo cambia un flag de recorte justo en el borde del volumen.

## 0.9.180 - se elimina PcVu0 (fin del 3d)
- `pcClipRegs` (PcClipState global en pc_clip.c) guarda lo que eran vf14/15/18/19, vi1/vi2 y el registro de flags de clip; `pcCN[16]` (vu0_calcpoint.c) la matriz CN (vf28..31). `pcVu0Last` sigue siendo h18 (registro compartido, como en el hardware).
- ps2_Vu1Scissor2.c: `InitNodeArraySet2`, `_Clip_ViewVolume2`, `_Get_ClipViewVolume2`, `_Get_ClipVolumePlane`, `_Check_ClipViewAll` en C plano; `pcScissorSetNode` lee pcClipRegs.
- ps2_NaMatrix.c: se borran las constantes VU0 (vf1/2/3/4/9/10/11/16.z y Q), que ya no lee nadie; ps2_NaView.c: se borra la copia de la matriz de vista a vf24..27 (queda pcViewSetClipMatrix).
- pc_vu.h: sin `PcVu0`, flags MAC/clip, Q ni historial; pc_asm2c.h sin cfc2/ctc2; pc_vu0_state.c -> pc_vu_round.c (solo pcVuTruncEnabled).
- Las herramientas `pc/tools/asm2c.py` y `port_vu.py` siguen generando codigo con pcVu0: ya no sirven para codigo nuevo.
- Equivalencia: el estado de clip se movio sin cambios de logica (state_load/store copian la misma estructura); verificado por compilacion (-fsyntax-only de todo pc/src, enlace de pc/src/vu sin simbolos duplicados) y revision; los harness anteriores ya no compilan porque comparaban contra el transpilado con pcVu0.

## 0.9.181 - se retiran las ramas solo-PS2 (-6 412 lineas)
- Herramientas nuevas: `pc/tools/strip_ps2_branches.py` (aplica `#ifdef TARGET_PC A #else B #endif -> A` y `#ifndef TARGET_PC B #endif -> nada`, respetando los demas condicionales) y `pc/tools/check_pp_equal.py` (compara el preprocesado `gcc -E -P -DTARGET_PC` antes/despues, con los includes que faltan sustituidos por archivos vacios).
- 67 archivos de src/ e include/, un commit por archivo (revertible por separado). En los 67 el preprocesado con -DTARGET_PC es identico, es decir, el codigo que compila la build PC no cambia: solo desaparece lo que nunca se compilaba (ramas PS2, asm MIPS, `.set noreorder`...). Mayores: ps2_NaMatrix.c -1552, ps2_dummy.c -798, ps2_NinjaCnk.c -885, njplus.c -451, ps2_NaMath.c -375, ps2_Vu1Strip.c -375, face_bh.c -327, ps2_Vu1Scissor2.c -285.
- Referencia PS2: milestone/0.9.180 (y el historial de git) conserva todo el codigo PS2.
- Pendiente de comprobar por el usuario: que el CI de MSVC compila y el juego arranca igual (no deberia cambiar nada).

## 0.9.182 - shims GS/DMA sin llamadores
- pc_libgraph.c / libgraph.h: se borran `sceDmaReset`, `sceVpu0Reset`, `sceGsResetGraph`, `sceGsResetPath`, `sceGsSetDefDBuffDc`, `sceGsSwapDBuffDc` (git grep -w: cero llamadores en src/include/pc). Se conservan los que tienen llamadores: sceGsSyncPath, sceGsSetDef/ExecLoadImage (ps2_loadtim2.c), sceDmaSend/Sync (ps2_dummy.c:3559-3572), sceGsSetDef/ExecStoreImage (vivo, StoreRenderTex).
- Sin cambio de comportamiento: solo se quita codigo que nadie llamaba. Validacion: git grep + balance de llaves; enlace lo comprueba el CI.

## 0.9.183 - gl_shadow ya no es interruptor (siempre activo)
- pc_renderer.c: se borra gl_shadow_on; la sombra del estado GL se usa siempre (era el valor por defecto y el que usa el usuario). Sin cambio de comportamiento con el INI por defecto.

## 0.9.184 - gl_batch ya no es interruptor (siempre activo)
- pc_renderer.c: se borra gl_batch_on(); la agrupacion de draws inmediatos se usa siempre.

## 0.9.185 - rtt_blit_draw ya no es interruptor
- La copia de la pantalla a textura se hace siempre por draw (rtt_draw_copy). glBlitFramebuffer queda solo como respaldo si el programa no enlaza (ya existia: rtt_draw_copy devuelve 0).

## 0.9.186 - tex_frame_memo ya no es interruptor (siempre activo)
- pc_texture.c: la memoria del hash de imagen por frame se usa siempre (el usuario la corre en 1; era 0 por defecto).

## 0.9.187 - vu_trunc ya no es interruptor (siempre trunca)
- pc_vu.h: pcVuRoundEnter siempre activa truncado + FTZ/DAZ; se borra pc_vu_round.c (pcVuTruncEnabled). Los helpers siguen devolviendo 0xFFFFFFFF solo en plataformas sin SSE.

## 0.9.188 - gs_int ya no es interruptor (aritmetica entera de la GS siempre)
- Shader de fragmento: se borra uniforme uGsInt y las ramas en coma flotante de MODULATE y niebla; queda la aritmetica entera (era el valor por defecto). Se borra el bloque de init que leia RECVX_GS_INT/gs_int.
- No pude compilar GLSL aqui: revisar en el log del usuario que no aparezca "shader compile failed".

## 0.9.189 - ui_snap_uv ya no es interruptor
- ps2_dummy.c: pc_snap_uv se aplica siempre (era el valor por defecto). pc/README.md actualizado.

## 0.9.190 - se borra ui_uv_crop_debug (log de diagnostico del recorte UV de UI)
- ps2_dummy.c: se quitan pc_ui_uv_crop_debug_enabled/hash_add/log, sus 2 llamadas y las variables fail_* que solo alimentaban el log. El recorte no cambia (el log no modificaba el render).

## 0.9.191 - RECVX_CV_VN_BATCH ya no existe
- ps2_NinjaCnk.c: el camino SSE2 de vertices CNK con luces direccionales se usa siempre (era el valor por defecto).

## 0.9.192 - gpu_vertex ya no es interruptor (vertex shader siempre)
- ps2_dummy.c: se borra pcGpuVertexEnabled (INI gpu_vertex / env RECVX_GPU_VERTEX). Las tiras 3D y el empaquetador del EE usan siempre la conversion en el vertex shader (screen_space 3/4), salvo los sprites (topologia 6), que siguen convirtiendo en la CPU (screen_space 2) como ya hacia la ruta GPU. Por eso el codigo de conversion CPU del bucle no se borra: sigue vivo para sprites.
- Con gpu_vertex=1 (lo que corre el usuario) el comportamiento es identico.

## 0.9.193 - G4 paso 5a: se borran los constructores GIF/GS inalcanzables de ps2_dummy.c (-642 lineas)
- Informe de GPT: coord/reports/G4.md (clasificacion A/B/C). Aqui solo el codigo que quedaba DESPUES de un `return` incondicional del camino PC: colas de Ps2AddPrim3D/Ex/Ex1P/Mod/ExI, Ps2SetFogColor/Sys, Ps2ScreenClear, Ps2DispScreenClear, Ps2ZbuffOff/Off2/On, Ps2ShadowStart/Draw/Main0/Main1/End, PS2_Render_Tex_Sub. Los preambulos vivos (comprobacion de textura TME/ABE, llamadas pcRenderer*) se conservan.
- Tambien variables locales que solo usaba el codigo muerto (p, pp, p128, zsum, clip_vec, zbuff_ab_vec, ...). Las etiquetas l_00xxxx no tenian goto.
- Validacion: el codigo es inalcanzable (return incondicional antes); balance de llaves/parentesis 0/0; solo se anaden 4 lineas en blanco. No se pudo compilar (SDK).

## 0.9.194 - G4 paso 5b: colas muertas de njColorBlendingModeSys y njUserClipping (ps2_NaSystem.c, -64 lineas)
- Quedaba detras de `return;` el constructor GIF (ALPHA/PABE/FBA y SCISSOR). Los llamadores vivos usan pcRendererSetGsAlpha / pcRendererSetScissor, que no cambian.

## 0.9.195 - G4 paso 5c: colas muertas de Ps2DrawOTagI (sub1.c) y StoreRenderTex (ps2_loadtim2.c)
- Ps2DrawOTagI: se quita la segunda pasada del OT (Ps2ZbuffOffI/Ps2DrawOTagSub/Ps2ZbuffOff2/Ps2ZbuffOn) que estaba tras el return PC. StoreRenderTex: se quita `Ps2ScreenClear()` tras el return (la limpieza real es pcRendererClear, antes).

## 0.9.196 - G4 paso 5d: funciones huerfanas tras 5a-5c (-424 lineas)
- Sin llamadores (git grep -w en src/include/pc): Ps2ScreenClear, Ps2DispScreenClear, Ps2ZbuffOff, Ps2ZbuffOff2, Ps2ZbuffOn, Ps2DrawOTagSub (215 lineas), Ps2ZbuffOffI (sub1.c) y los static Ps2EnsureTextureImage y pc_tim2_source_hashes. Declaraciones borradas de ps2_dummy.h/sub1.h.
- Ojo: la profundidad/alfa del OT siguen modeladas en pc_renderer (pcRendererSetDepthMode etc. no se tocan).

## 0.9.197 - fix de 0.9.196: Ps2BitCount borrada por error
- Mi script de borrado de Ps2DrawOTagSub buscaba "\n}\n" pero su cierre era "} " (espacio final), asi que arrastro Ps2BitCount (usada por ps2_NaSprite.c). El CI lo detecto: "unresolved symbol Ps2BitCount". Restaurada. Comprobado comparando todas las definiciones de funciones antes/despues (solo faltan las huerfanas previstas). Leccion: los borrados por script deben comprobar el conjunto de definiciones, no solo llaves.

## 0.9.198 - G4 paso 6: cluster de carga TIM2/VRAM sin llamadores (-~540 lineas)
- Borrados (sin llamadores en src/include/pc): Send_Tim2_dataEx, Send_Tim2_dataExClutOnly, Set_GsTex, Clut_Load_Func, P32_Image_Load, Tim2_Image_Load, LoadToVram, Tim2CalcBufWidth, ClearVram (ps2_loadtim2.c); Ps2BindTextureState, PS2_swap (ps2_dummy.c); prototipos en headers. Send_1024_Clut_data queda solo con pcTextureUploadVramClut (el bucle DMA/GIF era inerte: loadImage/D2_SyncTag/SyncPath son no-ops). clear_buff (sin usos) fuera.
- Herramienta nueva: pc/tools/remove_funcs.py (borrado de funciones con emparejado de llaves; evita el fallo de 0.9.196).
- Comprobado: conjunto de definiciones antes/despues = solo las previstas; llaves/parentesis 0/0.

## 0.9.199 - fix de 0.9.198: Ps2PxlconvCheck restaurada
- El borrado de 0.9.198 se llevo Ps2PxlconvCheck (la llama Ps2TexLoad en ps2_dummy.c). Detectado con la comprobacion global de definiciones (src + pc/src, 58856c94 vs HEAD): ahora solo faltan las 20 funciones huerfanas previstas. El script remove_funcs.py se uso con nombres exactos; la causa mas probable es el `#pragma divbyzerocheck on/off` entre funciones; revisar antes de usarlo de nuevo.

## 0.9.200 - G4: Ps2AddPrim colapsada en Ps2AddPrim2D (el parametro clip_3d_on siempre era 0)
- El unico llamador era el envoltorio Ps2AddPrim2D con clip_3d_on=0, asi que la ruta 2D nativa (que termina en `return`) era la unica que se ejecutaba. Ps2AddPrim2D es ahora la funcion real; se borra el resto del cuerpo (~130 lineas: paquete GIF/REGLIST, clip_3d_on!=0, llamada a Ps2AddOT) y las variables locales que solo usaba. Header: se quita Ps2AddPrim.
- Sin cambio de comportamiento: se quitan condiciones constantes (clip_3d_on == 0 -> bloque directo). Comprobacion: check_defs.py (solo desaparece Ps2AddPrim), llaves 0/0.

## 0.9.201 - G4: se retira el OT antiguo (Ps2AddOT y estructuras)
- Ps2AddOT (94 lineas) ya no tenia llamadores tras 0.9.200. Se borran Ps2AddOT, Ps2_OT, Ps2_ot_list(_no), Ps2_PP, Ps2_tp_tag y los tipos PS2_OT_LIST/PS2_OT/PS2_TP_TAG. Ps2ClearOT queda como funcion vacia (17 llamadores del juego; se podran quitar luego).

## 0.9.202 - G4 paso 3: ecuacion de mezcla tipada (PcBlendEquation)
- pcRendererSetGsAlpha/SetGsAlpha2(uint64_t) -> pcRendererSetBlend/SetBlend2(const PcBlendEquation*) con enums PC_BLEND_CS/CD/ZERO y PC_BLEND_AS/AD/FIX. gs_alpha_decode -> blend_decode (mismo cuerpo, campos en vez de bits). La tabla alpha_tbl de njColorBlendingModeSys y las llamadas de sombra usan structs; el centinela 0xFFFFFFFF es PC_BLEND_NONE (a=0xFF).
- Validacion: pc/tools/test_blend_equation.c compara el decodificador viejo (registro) con el nuevo (struct) en los 65536 casos A/B/C/D x FIX: 0 diferencias; la tabla de 156 entradas convertida coincide con los valores originales (script).

## 0.9.203 - G4 paso 1a: constantes PRIM con nombre (pc/include/pc_prim.h)
- PC_PRIM_TME/FGE/ABE/FST y PC_PRIM_TOPOLOGY(prim) + enum de topologias sustituyen 59 literales (0x8000000000000, 0x20000000000000, 0x80000000000000, (prim>>47)&7) y las 4 mascaras SCE_GIF_SET_TAG(...PRIM ABE...) en ps2_dummy.c, ps2_NaDraw*.c, ps2_NaGraphics3D.c, ps2_NinjaCnk.c. Sustitucion mecanica, mismos valores: comprobado revirtiendo la sustitucion y comparando con el original (0 diferencias aparte de las 4 mascaras, equivalentes: SET_PRIM(...,abe=1) en el campo PRIM del tag = bit 53).
- Pendiente del paso 1: los productores (macros SCE_GIF_SET_TAG/SCE_GS_SET_PRIM en ps2_NaSprite.c y ps2_NinjaCnk.c) aun codifican el descriptor con macros GIF; migrarlos a PC_PRIM_* requiere un harness de los 2048 valores.

## 0.9.204 - G4 paso 1b: los productores PRIM usan pc_prim.h
- ps2_NaSprite.c (2 expresiones) y ps2_NinjaCnk.c (Ps2AddPrim3DMod + 10 en njCnkCsUvh/Uvn) dejan de usar SCE_GIF_SET_TAG/SCE_GIF_PRIM/SCE_GS_SET_PRIM; ahora PC_PRIM_SET_TOPOLOGY(...) | PC_PRIM_*. Nuevas constantes IIP/AA1/CTXT/FIX para conservar bit a bit el valor.
- Validacion: pc/tools/test_prim_desc.c (gcc -I pc/include): los 2048 valores del campo PRIM reconstruidos y leidos con las constantes nuevas = macros GS originales, y las 6 expresiones de los productores iguales a las originales: 2048 casos, 0 fallos.
- Queda en el juego un uso de SCE_GS_SET_PRIM: ps2_MovieFunc.c:347 (paquete real de transferencia de video, clase A, aparte).

## 0.9.205 - G4: PS2_GS_SAVE reducido a los campos que se usan
- Ps2InitPS2_GS_SAVE no tenia llamadores (solo definicion y prototipo): borrada. La estructura PS2_GS_SAVE pierde SC_TAG/GIF_TAG/TEX0/TEX1/CLAMP/TEST/FOGCOL/ALPHA/FBA/SCISSOR (+tags) que solo se escribian ahi; quedan mode_bk[2], set_last y dc_alpha (njColorBlendingModeSys/njSetBlendingMode).

## 0.9.206 - fix de 0.9.205: quedaba una llamada a Ps2InitPS2_GS_SAVE en pc/src/pc_system.c
- Mi grep de llamadores solo miraba src/include (no pc/src). check_defs.py lo detecto (REF). Se quita la llamada: Ps2_gs_save es global (cero al inicio), y la funcion solo ponia a cero esos campos. Leccion: grep de llamadores SIEMPRE incluye pc/src y pc/include.

## 0.9.207 - G4: se elimina el doble buffer GS (Db)
- Db (sceGsDBuffDc) solo se escribia: njSetBackColor (clear0/1.rgbaq; el color real ya iba a pcRendererSetClearColor) y njAdjustDisplay (DISPLAY.DX/DY, sin efecto en PC). Se borran la variable, su extern y las escrituras; njAdjustDisplay queda con (void) y comentario. El tipo sceGsDBuffDc de libgraph.h queda sin uso (se borra con el resto de libgraph.h).
- grep de llamadores incluyendo pc/src y pc/include; check_defs.py sin desapariciones inesperadas.

## 0.9.208 - fix de 0.9.204: `unsigned long long` no compila en los archivos del juego
- pc_prefix.h redefine `long` (long -> __int64), asi que `unsigned long long` da C2632 en MSVC dentro de src/ps2. PC_PRIM_SET_TOPOLOGY usa uint64_t. Los literales ULL son validos (sufijo, no tipo). Regla: en codigo incluido por archivos del juego, nunca escribir `long long`; usar uint64_t.

## 0.9.209 - PC_PRIM_SET_TOPOLOGY sin ningun tipo
- 0.9.208 (cast a uint64_t) podria no haber sido la compilacion que fallo, o el fallo persiste por otra via; se elimina cualquier nombre de tipo: (topologia) * 0x0000800000000000ULL. Preprocesado simulando `#define long long long`: sin tipos en la expansion.

## 0.9.210 - se borran del arbol las fuentes PS2 que el PC ya reemplazaba (EXCLUDE vacio)
- Borrados: src/ps2/veronica/prog/ps2_MovieFunc.c (1510 lineas; reemplazado por pc/src/pc_movie.c + pc_mpeg.c), libadxe/adx_rnap.c y ps2_rna.c (reemplazados por pc_adx_rna.c), libadxe/htci.c y htci_sub.c (sistema de archivos del host devkit). Ya estaban excluidos de la build: el numero de archivos compilados no cambia (194 juego + 28 pc = 222). El historial git los conserva.
- Se conserva ps2_MovieFunc.h (tipos y prototipos que usan pc_movie.c/pc_stubs.c/sfd/sg_sd/sdfunc). compile_config.json/report.json (herramientas de la decompilacion PS2) quedan sin tocar: ya no pueden reconstruir la build PS2.

## 0.9.211 - se borran envios de programas VU, shims sceDma* y LoadImage (sin llamadores)
- Ps2Vu0ProgSend/Ps2Vu1ProgSend (solo definicion + prototipo; nunca llamadas), sceDmaSend/sceDmaSync, los simbolos ps2_vu0sub0/ps2_vu1sub0/ps2_vu1sub1, sceGsSetDefLoadImage/sceGsExecLoadImage, y los tipos sceGsLoadImage y sceDmaChan. check_defs.py: 6 desapariciones esperadas, 0 referencias restantes (grep incluye pc/src y pc/include).
- Queda por retirar: StoreImage (viva, necesita API tipada de captura), sceGsSyncV/SyncPath, macros GS de libgraph.h/types.h.

## 0.9.212 - StoreImage GS sustituido por pcTextureCaptureScreen (pc/include/pc_texture.h)
- StoreRenderTex ya no usa sceGsStoreImage/SetDefStoreImage/ExecStoreImage (3 franjas 255/255/2 con maquina de estado en pc_libgraph.c). Ahora una sola llamada pcTextureCaptureScreen(imagen): vacia transparentes, invalida fuentes, copia GPU->GPU de 512x512 (INI rtt_gpu_copy, defecto 1) y, si falla o esta a 0, lectura completa por CPU con alfa 0x80 (mismo respaldo que antes). Se borran el tipo sceGsStoreImage y la rama de captura no-render-texture (sin llamadores).
- Cambio de comportamiento posible: la copia GPU es una sola de 512 filas en vez de 3 franjas; mismo resultado esperado. Si las texturas de render (espejos/pantallas, fondos de menu) salen mal, revertir 0.9.212. Funcion nueva comprobada sintacticamente en aislamiento (ninja.h no esta aqui).
- Queda en pc_libgraph.c solo sceGsSyncPath + loadImage/SyncPath/D2_SyncTag.

## 0.9.213 - se borra pc/src/pc_libgraph.c (SyncPath/D2_SyncTag/loadImage/sceGsSyncPath inertes)
- Funciones vacias (ya sin StoreImage/LoadImage/DMA tras 0.9.211-212). Se quitan sus 6 llamadas (screen.c 1, sub1.c 4, ps2_sfd_mw.c 1), prototipos (ps2_loadtim2.h, libgraph.h) y el archivo entero. Build: 27 archivos pc + 194 juego (pc_libgraph.c era el 28o). Grep de llamadores (src include pc/src pc/include) limpio.
- Quedan sceGsSyncV/sceGsSyncVCallback (en pc_kernel.c; hacen trabajo real de espera de vblank): renombrar a API neutra en el siguiente paso.

## 0.9.214 - sceGsSyncV/sceGsSyncVCallback -> pcKernelWaitVblank/pcKernelSetVblankCallback
- API neutra de vblank en pc/include/pc_kernel.h (implementacion en pc_kernel.c, mismo cuerpo). 6 llamadas renombradas (adxwrap.c 2, ps2_sfd_mw.c 2, adx_mps2.c 1 + el retorno ahora es el puntero de funcion real, sin cast a int: el valor de retorno de sceGsSyncV (paridad) no lo usaba nadie). Declaraciones PS2 borradas de libgraph.h y sce_pc.h. Grep (src include pc/src pc/include) limpio.

## 0.9.215 - poda de headers GS: libgraph.h borrado, types.h/macros.h/sce_pc.h limpios
- pc/include/libgraph.h (365 lineas: registros GS, encoders SCE_GS_SET_*, tags GIF, structs sceGs*, DBuffDc, GSL/u_long64_t) borrado entero: ningun simbolo tenia uso fuera del propio header salvo SCE_GS_MODULATE (solo en un comentario de pc_texture.c). types.h y adx_mps2.c incluian <libgraph.h> para obtener sce_pc.h; ahora incluyen <sce_pc.h> directamente.
- types.h: 37 #define sin uso (SCE_GS_*, GS_X/Y_COORD(_MOD), GS_COORD, SCR_WIDTH/HEIGHT, WORKBASE, DMA*, UNCACHED_BASE, DISP_*), macros.h: SCE_GIF_PRIM. Se conservan SCR_WIDTH2/HEIGHT2 (los usa ps2_dummy.c).
- sce_pc.h: D0..D4_CHCR, SCE_VIF1_SET_*, 34 SCECd* sin uso. Se conservan sceGsTex0/sceGsTex1 (campos GsTex0/GsTex1 de la cabecera TIM2: formato de datos) y las constantes SCECd usadas.
- Comprobacion: grep -w de cada nombre en src include pc/src pc/include = 0 referencias; sce_pc.h compila solo con gcc. No se pudo compilar la cadena types.h completa aqui (falla igual sin los cambios por intrinsics con `long` redefinido).

## 0.9.216 - Ps2ClearOT borrada (funcion vacia, 15 llamadas)
- Sin OT en PC, Ps2ClearOT() no hacia nada. Se borran definicion, prototipo y las 15 llamadas (door, event, map, ps2_NaSystem, screen x2, sub1 x2, system x5, pc_system). Cada llamada era una sentencia suelta (comprobado por script: la sentencia anterior termina en ; { o }, no hay if/else sin llaves). Grep de llamadores limpio.

## 0.9.217 - 21 headers EE de pega borrados; los includes apuntan a <sce_pc.h>
- eekernel, eeregs, eestruct, eetypes, libcdvd, libdev, libdma, libipu, libmc, libmpeg, libpad, libsdr, libssyn, libvu0, csl, sdmacro, sdrcmd, sif, sifdev, sifrpc, PREFIX_PS2_DEBUG: cada uno era exactamente `#pragma once` + `#include "sce_pc.h"`. Se sustituyen las 43 lineas #include de 15 archivos por un unico `#include <sce_pc.h>` por archivo (types.h pasa de 17 includes a 1). Sin cambio de contenido efectivo: mismas declaraciones, mismo orden relativo. Grep de nombres de los headers borrados = 0 fuera de notas.

## 0.9.218 - ui_uv_clamp: acotado del muestreo de piezas 2D a su rectangulo UV (experimento, por defecto 0 = sin cambio)
- Hallazgo (ramas pc-port / reconstruction/3-UI_Fixes): el renderer GS de pc-port ya limitaba cada pieza 2D con UV enteras (FST+TME) a su propio rectangulo UV, desde medio texel dentro (gs.c: cu0/cv0/cu1/cv1 por vertice, `clamp(vUV, vClamp.xy, vClamp.zw)` en el fragmento). pc_snap_uv tambien viene de pc-port. El renderer nativo (dff3bdb5, 2026-11-08) NO tenia ese acotado; el recorte por bordes (ui_uv_crop_*) se calibro con el acotado activo, de ahi que sin el haga falta ajustar a mano.
- Implementacion: PcNativeDrawState.uv_clamp + uv_clamp_rect[4] (texels); uniforms uUvClamp/uUvClampOn en el fragment shader; la ruta 2D de Ps2AddPrim2D calcula el rectangulo sobre los vertices ya recortados (mismo orden que en pc-port: crop -> clamp) con INI ui_uv_clamp (0 = igual que antes, 1 = activo). El rectangulo va en el estado, no en el vertice: no cambia el formato de vertice y los draws 2D con rectangulos distintos no se agrupan (decenas-cientos por frame).
- Prueba prevista: ui_uv_clamp=1 con (a) tu INI actual y (b) ui_uv_crop_*=0 / INI en blanco, a 1x y a escala alta. Si (b) queda bien: se borran crop, afinador y rot90 (~400 lineas) y la clave.
- Sin compilar el GLSL aqui (no hay validador); el cambio es una linea `uv=clamp(uv,uUvClamp.xy,uUvClamp.zw)`.

## 0.9.219 - diagnostico UIUV (rafaga F8): UV del juego frente a pixeles de pantalla en piezas 2D
- Prueba de 0.9.218 (ui_uv_clamp=1): no corrige el menu/inventario. A 1x el usuario necesita (0,17,-16,16) y CW (0,8,0,8) (mejor: 0,19,-16,16 y CW 3,64,12,12): no es un simple sangrado de bordes (el acotado a medio texel no lo arregla), hay un desfase de ~1 texel que el renderer GS de pc-port no tenia.
- pcUiUvDiag: en la rafaga F8 (2 primeros frames) cada pieza 2D con FST se registra como "UIUV raw" (tal como llega) y "UIUV fix" (tras pc_snap_uv + recorte): n, textura, y por vertice (x,y en pantalla sin offset) -> (u,v en texels). Con ello se ve la relacion exacta UV/pixel para decidir la formula, en vez de afinar a ojo. Sin cambio de comportamiento.

## 0.9.220 - ui_uv_gs_sample: UV evaluadas en el punto de muestreo de la GS (causa raiz del desfase de las UV 2D)
- Datos del log UIUV (inventario, 200 piezas): TODAS las UV crudas del juego terminan en .5 (199 de 200 cambian con pc_snap_uv), y el ancho UV = ancho en pantalla (40..104 px <-> u 4.5..68.5). Es la convencion de la GS: la GS evalua UV en la coordenada entera del pixel; el juego pone UV = texel + 0.5 para caer en el centro del texel. GL evalua en el centro del pixel (i+0.5): lee medio texel adelantado (mezcla de 2 texels = borroso/sangrado), y pc_snap_uv (+0.5 hasta el entero) lo adelanta un texel entero -> de ahi el desfase de ~1 texel que el usuario compensaba con ui_uv_crop_* a mano (top -16 / bottom +16 = -1 texel) y por que dependia de la escala.
- Correccion: uv' = uv(X-0.5, Y-0.5) = uv - 0.5*(duv/dx + duv/dy), gradiente por primitiva en pixeles del juego (de los 3 primeros vertices no degenerados; sprites: de las dos esquinas). Validado con harness sobre 3 piezas reales del log: normal (-0.5,-0.5), espejo en U (+0.5,-0.5), rot90 (-0.5,+0.5). Sirve para cualquier escala/orientacion/espejo sin perfiles (sustituye pc_snap_uv, recorte y el perfil rot90).
- INI ui_uv_gs_sample (defecto 0 = ruta anterior; 1 = correccion, desactiva pc_snap_uv y el recorte ui_uv_crop_*). Se puede combinar con ui_uv_clamp=1 (acotado a medio texel del rectangulo ya corregido). Si queda bien a 1x y a escala alta: borrar pc_snap_uv, pc_crop_uv_edges, afinador F10, rot90 y las 8 claves ui_uv_crop_*.

## 0.9.221 - log de ui_uv_gs_sample / ui_uv_clamp al primer uso (para saber con que ajustes se hizo cada captura). Sin cambio de comportamiento.

## 0.9.222 - fix de compilacion de 0.9.221 (C2371 pcLog)
- 0.9.221 anadio `extern void pcLog(...)` dentro de pcUiGsSample; en los archivos del juego pcLog ya esta declarado (pc_platform.h con otro tipo base por el `#define long`), de ahi C2371 "redefinition; different basic types". Era la misma advertencia que ya figura en el comentario de pcPrimLog ("no extern pcLog aqui"); se elimina la declaracion. Leccion: en ps2_dummy.c no redeclarar funciones de pc_platform.h.

## 0.9.223 - volcado de piezas 2D y tabla de correcciones de UV (pc_uvtable)
- Respuesta a "las UV estan mal" en menu de opciones y terminal: los 3 logs UIUV disponibles son solo del inventario (200 piezas n=4 FST), no hay datos de esas pantallas. El diagnostico de 0.9.219 solo veia FST, <=200 piezas y sin Gindex.
- Nuevo: pc/src/pc_uvtable.c (+ pc_uvtable.h): clave de pieza = FNV-1a64(gindex, tex w/h, topologia, fst, n, x16,y16,u16,v16 crudos, antes de pantalla ancha/ajustes); volcado `recvx_uiuv.tsv` en la rafaga F8 (todas las piezas 2D texturizadas: FST/ST, sprites, n<=64, sin duplicados) y tabla `ui_uv_table.txt`. Ps2AddPrim2D: construye la pieza cruda solo si hay tabla o rafaga (pcUiUvWanted), vuelca con las UV por defecto y, si hay entrada y la pieza no fue recortada por pantalla ancha, sustituye las UV de los vertices (sprite: esquinas 0 y 2) y la acota. ui_uv_clamp tambien acota ST.
- Herramientas: pc/tools/uiuv_common.py, uiuv_dump_to_obj.py, uiuv_obj_to_table.py; prueba pc/tools/test_uiuv_tools.py (+ test_uiuv.c): clave C = Python en 6 piezas sinteticas, OBJ sin editar -> tabla vacia, edicion de quad y sprite llega al lookup. Sin compilar ps2_dummy.c (balance llaves 0/0) ni MSVC.
- Registro del tema: coord/UIUV.md.

## 0.9.224 - fix de compilacion de 0.9.223: pc_uvtable.c con `long` nativo
- CI: C2632 `'__int64' followed by 'long'` en pc_uvtable.c (lineas 76 y 155: `unsigned long long`). pc_prefix.h redefine `long` (long -> long long) en todo archivo salvo los de la lista NATIVE_LONG de pc/tools/common.py. pc_uvtable.c habla con el runtime de C (fopen/strtoull/%llx) y no estaba en la lista. Se anade (como pc_renderer.c y pc_texture.c). Su cabecera solo usa int/float/unsigned, asi que no afecta a los archivos del juego.
- Regla (ya anotada en 0.9.208): en pc/src/*.c que NO estan en NATIVE_LONG no se puede escribir `long long`; si un archivo nuevo necesita tipos de 64 bits con nombre o printf %ll, anadirlo a NATIVE_LONG.

## 0.9.225 - UV 2D: ui_uv_gs_sample y ui_uv_clamp por defecto, acotado a los limites de la textura
- Datos reales (volcados F8 de inventario, OPCIONES y terminal): fuera del inventario TODO son sprites con ST; las texturas del juego se crean con GL_REPEAT (pc_renderer.c:1510) y 26 piezas llegan a u=513 en atlas de 512 (envuelven al borde opuesto; la GS hacia CLAMP).
- ps2_dummy.c: `ui_uv_gs_sample` 0 -> 1 (justificado en UV enteras por la prueba a 1x del usuario); `ui_uv_clamp` 0 -> 1 (justificado en FST; en ST sin probar en juego); si el bbox UV se pasa del borde de la textura <=2 texels se acota a [0.5, tw-0.5].
- NO incluye gs_sample para ST (decision tras probar) ni las 28 correcciones de uiuv_autofix: solo 2 validas (fondo de OPCIONES, 24..321 -> 320 y 0..297 -> 296), en coord/uiuv_out/ui_uv_table.validated.txt, sin instalar. Detalle y pruebas en coord/UIUV.md.
- Sin compilar con MSVC ni probado en el juego.

## 0.9.226 - UV 2D: bordes abiertos (filas E) para costuras entre piezas contiguas
- Prueba del usuario con 0.9.225 + `ui_uv_table.txt` (2 filas validadas): la linea central de OPCIONES queda corregida. Pendiente solo en el menu de estado a escala != 1x: botones EXIT/FILE/MAP/ITEM y ~1 px de desfase entre piezas.
- Datos: las piezas crudas de los botones son identicas a 1x y a escala alta (233/238 hashes iguales) => el fallo es de renderizado a escala. Las "copias derechas" de los marcos llevan u-1 / v-1 respecto a su gemela izquierda EN LOS DATOS DEL JUEGO (la GS tambien da ese desfase de 1 texel); no se toca.
- Hipotesis (sin probar): el acotado por pieza (inset 0.5 texel) deja escalones duros en las costuras entre piezas del mismo arte (botones = 9 piezas); a 1x no se ve. Nuevo: filas `E <hash16> <mascara>` en `ui_uv_table.txt` (1 umin, 2 vmin, 4 umax, 8 vmax) = bordes que NO se acotan porque la pieza vecina continua exactamente el arte (mismo u/v y misma pendiente en la costura). Las genera `pc/tools/uiuv_edges.py` desde los volcados; `pc_uvtable.c` las carga (`pcUiUvEdgeMask`) y `ps2_dummy.c` las aplica en el bloque de acotado (solo si la pieza no fue recortada por pantalla ancha).
- Sin las filas E el comportamiento es el de 0.9.225. Tabla lista: `coord/uiuv_out/ui_uv_table.edges.txt` (2 filas P validadas + 53 filas E) -> copiar junto al exe como `ui_uv_table.txt`. Probado: carga/consulta de filas E con gcc; sin compilar con MSVC ni probado en el juego.

## 0.9.227 - Filtro bilineal premultiplicado en piezas 2D (ui_premul_filter, 1 por defecto)
- Causa probable de los botones "mal" a escala alta (el usuario: GC/DC usan las mismas texturas; las combinaciones gs_sample x clamp y la tabla labels_trim no cambian nada; las piezas llevan MASCARA ALPHA, cuerpo = marco con interior alfa 0, rotulo = texto por mascara): GL filtra RGB y alfa por separado (no premultiplicado). Junto a un texel alfa 0 con RGB negro la linea clara cae como (1-t)^2 en vez de (1-t) => linea debil / halo oscuro al ampliar. A 1x (centro de texel) no se ve.
- Cambio: `uUiPremul` en el fragment shader (solo piezas 2D con textura que usa alfa): 4 `texelFetch` ponderados por alfa y des-premultiplicado; en el centro de un texel el resultado es identico al de `texture()` (1x intacto). Campo `ui_premul_filter` en `PcNativeDrawState`; INI `ui_premul_filter=0` lo desactiva.
- NO verificado: el GLSL no se ha podido compilar aqui (sin validador) ni MSVC ni juego. Los volcados JPG del atlas no llevan alfa: no sacar conclusiones de RGB.
- 0.9.228 (prueba tras 0.9.227): el usuario ve que el filtro premultiplicado "mejora y mucho" frente a GC/DC pero queda una linea doble, "como si la mascara tuviera filtrado bilineal". HD atlas (alfa real): cuerpo = alfa 128 en el marco y 0 en el hueco (v21..34, u8..62), rotulo = alfa 128 en todo el rotulo (negro opaco + texto); el rotulo cubre 1 fila del hueco por arriba y 2 por abajo. Nuevo `ui_premul_filter=2`: ademas la MASCARA (alfa) se toma del texel mas cercano (borde duro), el color sigue premultiplicado. Defecto sigue en 1. Sin compilar GLSL/MSVC ni probar.
- 0.9.229: el usuario confirma que `ui_premul_filter=2` arregla los botones del menu de estado a escala alta (linea doble) => pasa a ser el valor por defecto (0 = apagado, 1 = solo premultiplicado).
- 0.9.230: la tabla de UV 2D (2 filas P validadas + 53 filas E) va INCRUSTADA en `pc_uvtable.c` (`default_rows[]`, mismo contenido que `coord/uiuv_out/ui_uv_table.edges.txt`). Un `ui_uv_table.txt` junto al exe sustituye las filas con el mismo hash y anade las demas; `ui_uv_table=0` en el INI lo desactiva todo. Ya no hace falta copiar el archivo. Probado con gcc: 2 P + 53 E cargadas sin archivo; una fila externa del mismo hash sustituye a la incrustada. Sin MSVC ni juego.

## 0.9.231 - Limpieza del trabajo temporal de UV 2D
- Retirado de `ps2_dummy.c` (-540 lineas): `pc_snap_uv`, recorte por bordes (`pc_ui_uv_crop_*`, `pc_crop_uv_edges`, perfil rot90_cw), claves INI `ui_uv_crop*`, `pcUiUvDiag` (diagnostico "raw/fix") y la declaracion `pcIniSet`. Con `ui_uv_gs_sample=0` las UV quedan como llegan del juego.
- Retirado de `pc_platform.c`/`.h`: afinador en vivo F10/F12 (`ui_uv_crop_handle_event` y `pcUiUvCrop*`), y `pc_debug_mode_enabled` (sin usos). F10/F12 ya no se reservan.
- Retirada la herramienta `pc/tools/uiuv_autotrim.py` (redundante con autofix). Se conservan: `uiuv_common/dump_to_obj/obj_to_table/edges/analyze/autofix`, tests y `UIUV_README.md`, y el volcado de piezas (`pcUiUvCapture`, rafaga F8) para futuras tablas.
- `pc/README.md` y `DEVELOPMENT_LOG.md` (seccion 3, tabla de claves) actualizados. check_defs.py: 23 definiciones desaparecidas, todas intencionadas, sin referencias colgantes. Balance de llaves/parentesis OK. Sin MSVC ni juego.

## 2026-12-02 - Preparacion G5 (solo plan, sin cambios de codigo)
- Escrito `coord/PLAN_G5_CAPAS.md` y entrada en `coord/TASKS.md`. HEAD `7d60eb98` (0.9.231), sin cambios en src/pc/include.
- Hallazgo: G4 (base 0.9.192) esta casi consumido: PC_PRIM_*, PcBlendEquation, colas muertas y sceDma* ya hechos. Queda: GIF_REGLIST en types.h (~170 lineas), PcPrim3D->PcPrim3DMode, comentarios obsoletos, movie setImageTag, sceGsTex0/1 (opcional) y medicion de codigo inalcanzable (C4702).
- Orden recomendado: 1 -> 3 -> 2 -> medicion -> 6 -> 4 -> 5. Un commit por paso, con autorizacion del usuario.

## 0.9.232 - G5 paso 1: fuera los macros GIF_REGLIST
- `include/ps2/veronica/prog/types.h`: eliminados `PP_NARG*`, `PP_ARG_N`, `PP_RSEQ_N`, `CAT/CAT_` y `GIF_REGLIST` + `GIF_REGLIST_1..16` (194 lineas). Verificado antes: 0 usuarios en src/pc/include. `check_defs.py HEAD`: 0 definiciones desaparecidas distintas de estas.
- Solo preprocesador: no cambia codigo ejecutable. Si la CI da "identificador no definido" sobre alguno de estos nombres, revertir este commit.
- Siguiente: paso 3 (comentarios obsoletos), luego paso 2 (PcPrim3DMode). Ver `coord/PLAN_G5_CAPAS.md`.

## 0.9.233 - G5 paso 3: comentarios y etiqueta de log obsoletos
- Comentarios que nombraban helpers ya retirados (`Ps2BindTextureState`, `LoadToVram`, `Ps2DrawOTagSub`, `SCE_GS_MODULATE`) ahora dicen "antiguo ... (retirado)". Etiqueta del log de perfil: `Send_Tim2_dataEx ms` -> `Upload ms` (game.c:413). Nada ejecutable cambia.
- Siguiente: paso 2 (PcPrim3D -> PcPrim3DMode con campos con nombre).

## 0.9.234 - G5 paso 2: PcPrim3D -> PcPrim3DMode con constructor
- `ps2_dummy.c`: tipo renombrado a `PcPrim3DMode`; nuevo `pcPrim3DModeMake(floating_color, shadow_mask, ot, ot_z)` y los 5 inicializadores posicionales (Ps2AddPrim3D, ...Strip, ...Prio/albinoid, ...Mod, ...ExI) lo usan con los mismos valores. Sin cambios de comportamiento; C89 (sin inicializadores designados).
- Si la CI falla aqui: revertir este commit. Siguiente: medicion de codigo inalcanzable (C4702) y pasos 6/4/5 del plan.

## 2026-12-02 - Verificacion usuario de 0.9.234
- El usuario compilo y probo 0.9.234 (incluye pasos G5 1, 2 y 3): "todo bien aparentemente". Pasos 1-3 cerrados.
- Pendiente del plan G5: medicion C4702, movie setImageTag (requiere prueba de intro), sceGsTex0/1 (opcional).

## 0.9.235 - G5 medicion de codigo inalcanzable (sin tocar codigo del juego)
- Nuevo `pc/tools/unreachable.py`: compila todo con `/O2 /w34702` a una carpeta temporal y escribe `build_pc/unreachable_c4702.txt` (total, por archivo, lineas). Nuevo workflow `.github/workflows/unreachable-report.yml` (manual y al subir cambios de esos dos archivos a `optimizacion`): ejecuta la herramienta, imprime las primeras 60 lineas en el log y sube el informe como artefacto `unreachable-c4702`.
- No ejecutado localmente (sin MSVC). Cada linea del informe = inicio de un tramo inalcanzable; revisar a mano antes de borrar (G4 s.7: no mezclar con codigo vivo). Siguiente: con el informe, borrar por archivo en commits separados.

## 2026-12-02 - Resultado medicion C4702 (0.9.235)
- CI run 46879592729: 34 lineas en 7 archivos (ps2_SaveScreen.c 15, ps2_LoadScreen.c 14, 5 archivos con 1). Son stubs de memory card con `return;` inicial. Detalle y decision pendiente en `coord/PLAN_G5_CAPAS.md` s.5. El artefacto no se pudo bajar (proxy); se leyo el log con `gh run view --log`.

## 0.9.236 - G5: restos sin uso (pasada de funciones sin referencias)
- Metodo: script que cuenta apariciones de cada funcion definida en src/pc/include (sin comentarios); solo 14 sin ninguna referencia. 8 son shims del SDK en `pc_iop.c` y 2 `ADXT_Entry*` de libadxe (API de libreria): se dejan. `pcWritePng` y `pcOsLogStack` son utilidades de depuracion: se dejan.
- Borrado (0 referencias, verificado con grep y `check_defs.py`): `pc_tim2_hash_bytes`, `PcTim2SourceFingerprint`/`pc_tim2_fingerprints`/`PC_TIM2_FINGERPRINT_SLOTS`, `PcPs2TextureBindCache`/`pc_ps2_texture_bind_cache` (solo se ponian a cero) en `ps2_dummy.c`, y `pcTextureReleaseRenderTargets` en `pc_texture.c`. `Ps2PcTextureSourceCacheReset` conserva el reset real de `Ps2_tex_cache_*`.
- Usuario decidio dejar los cuerpos tras `return;` de las pantallas de memory card (documentacion del original).
- Siguiente (opcional): movie `setImageTag` (requiere prueba de video) y `sceGsTex0/1`.

## 2026-12-02 - Cierre G5
- Usuario: dejar `setImageTag`/`test_tag` y `sceGsTex0/1` (no afectan ni son mala practica). Registrado en `coord/PLAN_G5_CAPAS.md` s.6. G5 cerrado; sin pendientes de codigo.

## 2026-12-02 - Plan de framerate preparado (sin cambios de codigo)
- `coord/PLAN_FPS.md`: la logica es 30 Hz y la presentacion tambien (un SwapWindow por `Ps2SwapDBuff`); CPU en hilo unico es el limite en escenas pesadas. 120-240 solo por interpolacion en GPU de listas de dibujo (A/B + `mix` en vertex shader), logica a 30 Hz. Fases F0..F5, todo opt-in. Siguiente: F0 medicion; esperar datos del usuario (Hz monitor, VRR).

## 2026-12-02 - Datos de monitor para el plan FPS
- Usuario: monitor 60 Hz sin VRR. Objetivo practico 60 fps (1 intermedio). Latencia extra a 60 fps ~16.7 ms (no 33). Registrado en `coord/PLAN_FPS.md` s.5.
- Usuario: ninguna escena lenta, solo la cadencia de 30 fps. F0 reducido a confirmar margen y medir coste de captura/replay (`coord/PLAN_FPS.md` s.5). Plan FPS listo; no se ha tocado codigo.

## 2026-12-05 - Merge zfight y milestone 0.9.238
- Usuario valido 0.9.238 (`model_precise=1`). `optimizacion-zfight` incluia un commit del usuario (e2311388, offsets de texel de glifos a 0; tambien toco la rama `#else` no-PC de ps2_NaDraw2D.c). Merge --no-ff a `optimizacion` = cc5792df; `milestone/0.9.238` en cc5792df. Diff neto del merge: 4 archivos (PLAN_ZFIGHT, version.h, pc_renderer.c, ps2_NaDraw2D.c); los experimentos de la rama quedan solo en el historial.
- Pendientes nuevos del usuario (capturas PC/DC/PS2): niebla en rango limitado, brillo del grid del mapa PRISON 1F, puntos blancos en bordes. Ver coord/PROGRESS.md. Sin cambios de codigo todavia.



## 2026-12-22 - Diagnóstico CNK: winding flag por strip (conclusiones; sin corrección aplicada)

### Contexto y artefacto
- Rama de diagnóstico: `experiment/cnk-winding-trace`.
- Base de la rama: `67d227ad4944e7841c8f44af0e440af05f20da7c`.
- Captura del usuario: `cnk_001.log`, schema 2, frame 1786. El ZIP contiene un único log de 18,758,153 bytes. El log no se incorpora al repositorio; conservar el archivo original fuera de Git para poder repetir el análisis.
- Modelo afectado investigado: `MODEL id=107`, líneas 91050–112909 del log.
- Esta sección documenta evidencia y el siguiente experimento. No se ha aplicado ninguna corrección de winding en esta rama.

### Evidencia cuantitativa del modelo 107
- VLIST: 738 registros `VLIST_VERTEX` de formato `CV_VN_PS2` (log líneas 91073–91810), con posición y normal de origen.
- PLIST: 302 tiras `CS_UVH` (líneas 93374–112631), 2,002 pares índice/UV y 1,398 triángulos expandidos (`sum(vertex_count - 2)`). Los 2,002 registros `STRIP_INDEX` coinciden con los conteos decodificados; no hay índices ausentes en esta captura.
- En el límite de envío hay 302 `PC_SUBMIT_BEGIN`, todos `route=VU1`, `topology=4` (triangle strip) y `cull_backfaces=0`. Los registros `PC_SUBMIT_TRIANGLE` contienen exactamente 1,398 triángulos: `vertex_count - 2` por cada submit.
- Distribución del bit 15 del WORD de longitud de cada tira:
  - bit 15 = 0: 193 tiras, 683 triángulos.
  - bit 15 = 1: 109 tiras, 715 triángulos.
- Ejemplo consecutivo en el log:
  - línea 93374: `raw_length_word=0x0006`, bit15=0, 6 vértices.
  - línea 93403: `raw_length_word=0xFFFA`, bit15=1, 6 vértices.
  - Para `0xFFFA`, el código obtiene la magnitud 6 y conserva por separado el bit 15.
- Importante: `flags=0x02` y `flags=0x12` en `STRIP_BEGIN` son los flags del header del chunk; NO son el winding flag del word de longitud. El winding flag es el bit 15 de `raw_length_word`.

### Correlación entre el winding y las normales
Se calculó fuera del juego usando los datos del log:
1. Posiciones transformadas `vu1_pos` de los VLIST para calcular la normal geométrica por producto cruzado.
2. Normales de origen `raw_normal4`, transformadas por la matriz 3x3 del modelo (la transformación registrada tiene `determinant3x3=+0.999920607)).
3. Expansión de cada triangle strip con la paridad que registra el submit: triángulo par `(i, i+1, i+2)`, impar `(i+1, i, i+2)`.
4. Coseno entre la normal geométrica normalizada y el promedio normalizado de las tres normales de vértice transformadas.

Resultados:
- Bit 15 = 0: N=683, coseno medio=+0.9265629, mediana=+0.9757209; 681 positivos y 2 negativos.
- Bit 15 = 1: N=715, coseno medio=-0.9014575, mediana=-0.9782723; 699 negativos y 16 positivos.
- Por tanto, 99.7% de los triángulos sin flag se alinean con las normales de vértice y 97.8% de los triángulos con flag tienen orientación opuesta.
- Esto es una correlación offline derivada de VLIST + índices; NO es un GPU readback ni una lectura de normales en `PC_SUBMIT`. El propio submit indica `source_normal_available=NO_VU1_PRIM_LAYOUT`, porque `VU1_PRIM_BUF` no conserva XYZ de la normal.
- Los 2 y 16 casos atípicos no se deben ocultar: revisar si son triángulos degenerados, normales interpoladas en costuras u otra condición antes de usar el porcentaje como criterio de aceptación. La correlación global es fuerte, pero no equivale a que cada triángulo individual esté perfecto.

### Contraste con la especificación del formato
La documentación Ninja Chunk describe el encabezado de strip como:
- bits 0–14: cantidad de vértices;
- bit 15: `Winding flag`;
- si está activo, invertir el orden.
También identifica `NJD_CS_UVH` como tira con UV de rango 0–1023.
Referencia: https://sadocs.unreliable.network/wiki/Ninja_Model_Formats (sección “Strip Chunks”, tabla de encabezado y tipos).

### Dónde se pierde el indicador en el código actual
- `src/ps2/veronica/prog/ps2_NinjaCnk.c`, función `njCnkCsUvh()` (aprox. líneas 2458–2627):
  - `pcRawLen = *uspCnk`;
  - `usClip = pcRawLen & 0x8000`;
  - `usNum = (usClip != 0) ? ~pcRawLen + 1 : pcRawLen`;
  - lee índice, U y V y los copia al buffer en el orden del stream original;
  - al someter llama `pVu1Func(..., usClip | usColorCalc)`.
  La magnitud se decodifica correctamente, pero el bit se transporta como parte de `usMode` sin que la ruta de dibujo aplique una inversión.
- `pCnkCsVu1FuncTbl` se selecciona a partir de `(ucFlag & 0x18) | ulCnkCurrentDrawMode`; eso usa flags del chunk/draw mode, no el bit 15 del word de longitud.
- Para el modelo 107 y draw_mode=1, los flags de chunk 0x02 y 0x12 seleccionan `vu1DrawTriangleStripOpaqueDouble` (índices 1 y 17 de la tabla, ambos apuntan a esa función).
- `src/ps2/veronica/prog/ps2_Vu1Strip.c`, `vu1DrawTriangleStripOpaqueDouble()` (líneas 408–519):
  - `usMode` solo participa en `pcColorCalcFunc((usMode & 0xFFFF) & 0xF)`, que conserva los cuatro bits bajos para elegir color y descarta el bit 15;
  - construye los vértices en el orden recibido;
  - termina con `Ps2AddPrim3DEx(ulType, Ps2_DRAW_TMP, usStripMax)`;
  - no hay rama que utilice el bit 15 ni reordenamiento de vértices.
- En consecuencia, en esta ruta el parser reconoce y preserva temporalmente el bit, pero la función que convierte el buffer a la primitiva enviada no lo aplica. Esta es la causa raíz mejor respaldada para la inversión observada en el modelo 107.
- El determinante positivo del modelo descarta una reflexión global como explicación de esta correlación. Además, todos los submits del modelo tienen `cull_backfaces=0`; no es un descarte por back-face culling.

### Diagnóstico y alcance
**Diagnóstico:** la ruta `CS_UVH -> vu1DrawTriangleStripOpaqueDouble -> Ps2AddPrim3DEx` ignora el winding flag por tira (bit 15 del word de longitud). El resultado es que la orientación de los triángulos enviados no respeta la orientación declarada por el stream CNK. La correlación de normales del modelo 107 respalda fuertemente que esto explica las caras invertidas observadas.

Esto todavía NO demuestra que sea la única causa de todos los artefactos ni que todas las otras variantes (`CS`, `CS_UVN`, transparentes, single, clipping, multi-pass) tengan exactamente el mismo punto de pérdida. El siguiente experimento comienza específicamente por `CS_UVH` opaco del modelo 107.

### Plan para la rama experimental hija
1. Crear una rama de prueba desde el commit que contiene estas conclusiones, sin modificar `experiment/cnk-winding-trace` excepto este apunte.
2. Aplicar el winding flag individualmente por tira cuando bit15=1; dejar bit15=0 sin cambios.
3. Preservar el conjunto de triángulos, sus índices y las asociaciones UV. Solo debe cambiar la paridad/orientación de cada triángulo.
4. No invertir ciegamente todo el array de vértices: una tira se expande con paridad alterna y el resultado debe ser correcto tanto para longitudes pares como impares. Verificar un caso mínimo con 3, 4, 5 y 6 vértices, comparando el conjunto de triángulos antes/después: mismas caras, cada una con una permutación impar del orden.
5. Mantener `cull_backfaces=0`, transformaciones y normales sin cambios durante la prueba. No tocar `glFrontFace`, culling global ni matrices.
6. Repetir la captura sobre el modelo 107 y comparar, por separado, tiras con bit15=0 y bit15=1. Deben permanecer iguales las no marcadas y quedar invertidas solo las marcadas. Volver a calcular la alineación de normales y revisar explícitamente los outliers.
7. Solo después de validar el caso opaco `CS_UVH`, evaluar las demás funciones/tipos de strip. No generalizar la corrección antes de esa prueba.

Enlaces al código:
- https://github.com/zedhqx4/recvx-pc/blob/experiment/cnk-winding-trace/src/ps2/veronica/prog/ps2_NinjaCnk.c#L2458-L2627
- https://github.com/zedhqx4/recvx-pc/blob/experiment/cnk-winding-trace/src/ps2/veronica/prog/ps2_Vu1Strip.c#L408-L520


## 2026-12-22 - Nota preliminar sobre el primer resultado del winding test (captura visual pendiente)

### Estado exacto
- Rama de prueba: `experiment/cnk-winding-flag-test`.
- Commit de código revisado: `d19bbc6f02f5586fec40b18e5774c08d7af3e119`.
- El usuario informa que ocurrió un detalle visual después de probar esta rama y sospecha que podría estar relacionado con "vertex culling", pero todavía no ha compartido la captura de pantalla. **No hay descripción visual suficiente para identificar el síntoma ni confirmar su causa.**
- Archivo general recibido: `recvx(20261222-223923).log`. Se buscaron las etiquetas `STRIP_BACKEND`, `VU1_WINDING_BACKEND`, `PC_WINDING_REWRITE`, `PC_SUBMIT_BEGIN`, `cull_backfaces`, `vertex cull`, `kick` y `CNK`; no aparecen en ese log general. Esto NO significa que no se haya ejecutado el test: la traza geométrica detallada pertenece al log F6 (`cnk_00x.log`), no a `recvx.log`. No sacar conclusiones de geometría a partir del log general.

### Observaciones confirmadas por lectura del código de la rama
1. En `njCnkCsUvh()`, el marcador experimental se activa cuando `pVu1Func == vu1DrawTriangleStripOpaqueDouble`. No está restringido al MODEL 107. Por tanto, el experimento afecta a cualquier chunk `CS_UVH` que llegue a esa misma función. Tenerlo presente al interpretar una captura: un cambio visual en otro objeto también podría venir de esta prueba.
2. En `vu1DrawTriangleStripOpaqueDouble()`, el marcador añade `PC_PRIM_PC_CNK_WINDING_CULL`; si el bit 15 del word de longitud está activo, también añade `PC_PRIM_PC_CNK_WINDING_REVERSE`.
3. En `pcSubmitVertices()`, el marcador activa `state.cull_backfaces = 1`. Para las tiras marcadas con bit 15, el backend expande la tira y permuta dos índices por triángulo para invertir su winding. Así que el experimento mezcla dos operaciones distintas: **corrección de winding por bit 15** y **back-face culling de OpenGL**. Si algo desaparece, todavía no podemos atribuirlo automáticamente a la inversión.
4. Hay una diferencia histórica relevante entre las dos funciones VU1:
   - `vu1DrawTriangleStripOpaqueSingle()` sí tiene la condición `(0 < pS0->fNz) && (0 < pS1->fNz) && (0 < pS2->fNz)`, que marca `pP->ulKick = 32768` para ese triángulo.
   - `vu1DrawTriangleStripOpaqueDouble()` no contiene esa condición; sus `ulKick` se activan en la lógica de clipping/scissor.
   - Por eso, no llamar "vertex culling" al nuevo `GL_CULL_FACE` como si fuera equivalente al comportamiento original. La prueba actual no reproduce directamente el criterio `fNz` de OpaqueSingle.
5. La configuración observada en el log F6 previo del submit era `GL_BACK` / `GL_CCW`. La orientación que decide OpenGL depende de los triángulos después de todas las transformaciones hasta NDC; no inferir el lado frontal únicamente desde la normal del modelo o desde el orden en el buffer antes del shader.

### Hipótesis abiertas (NO confirmadas)
- La desaparición de partes podría deberse al back-face culling nuevo, a una convención de winding/front-face tras la transformación de pantalla, a la aplicación demasiado amplia del marcador, o a otra etapa del pipeline.
- La sospecha del usuario de "vertex culling" queda pendiente de contrastarse con la captura. No modificar aún el algoritmo de `fNz`, no añadir descartes por vértice y no cambiar `glFrontFace`/estado global por intuición.

### Próximo paso
Esperar y analizar la captura de pantalla del usuario junto con la escena/objeto visible. Después, correlacionar el síntoma con el log F6 correspondiente (`cnk_00x.log`) y separar primero el efecto de `cull_backfaces` del efecto de `winding_reverse`. No pedir otra compilación ni proponer un cambio adicional antes de entender la imagen. El usuario hará llegar la captura en el siguiente mensaje.


## 2026-12-22 - Aclaración O/P: triángulo original + polígono scissored (confirmado en código)

Esta sección precisa y corrige cualquier lectura anterior que confundiera P con el scissor real.

### Significado correcto de O y P
- **O** controla si `pcSubmitStrip3D()` respeta el bit `0x8000` del campo `ulKick` que viene en `VU1_PRIM_BUF` (source kick). Es un descarte por **triángulo que cierra en ese vértice**, no un descarte de vértices aislados.
- **P** controla un segundo filtro experimental del port PC: `pcKickClipOutcode()` + `pcKickClipHistoryAdd()`, que calcula un rechazo aproximado a partir de las coordenadas del stream. **P no desactiva ni activa el scissor original de VU1**.
- **U** dibuja el contorno de triángulos marcados por source kick; **I** dibuja los marcados por el filtro PC. Los overlays solo aparecen mientras el filtro correspondiente está habilitado.

### Ruta de scissor confirmada para OpaqueDouble
En `vu1DrawTriangleStripOpaqueDouble()`:
1. Para un triángulo que intersecta los planos del volumen, la condición `((flg & 0x7) && (clipflag & 0x3FFFF))` entra al bloque de clipping.
2. Se establece `pP->ulKick = 32768`: el triángulo del strip original queda marcado para no dibujarse.
3. Si `_Get_ClipVolumePlane() != 0`, se llama `_Set_NodeArray()`, `_Check_ScissorPlane()` y, si el resultado no es vacío, `DrawScissorPolygonOpaque2(count, ulType)`.
4. `DrawScissorPolygonOpaque2()` llama a `pcScissorEmit()`, cambia el descriptor PRIM a `PC_PRIM_TRIANGLE_FAN` (topology 5; constante `0x6800000000000`) y envía la geometría recortada con `Ps2AddPrim3DEx()`.
5. Al terminar el strip, `vu1DrawTriangleStripOpaqueDouble()` también envía el strip original completo con `Ps2AddPrim3DEx()`. El source kick es lo que impide que los triángulos reemplazados por el polígono scissored vuelvan a dibujarse.

### Interpretación de la observación visual del usuario
- Con **O=ON**, los triángulos originales marcados por VU1 se descartan y queda el polígono/fan generado por scissor. Esta es la pareja prevista por la ruta de clipping.
- Con **O=OFF**, se dibujan también los triángulos originales que debían ser sustituidos, mientras que el polígono scissored se sigue enviando. Pueden coexistir la cara original y su versión recortada; al moverse cámara/objeto y cambiar los cruces de los planos, el contorno resultante cambia por frame. Esto puede parecer una subdivisión/deformación dinámica, pero no es tessellation adaptativa: es geometría original no descartada coexistiendo con la geometría de reemplazo.
- Por tanto, **no se debe desactivar O para “evitar culling”** en la ruta de scissor. Se estaría anulando el descarte que hace posible el reemplazo correcto.
- P=OFF elimina solo el filtro heurístico adicional del port PC. El scissor VU1 y sus polígonos generados siguen activos. Para aislar el comportamiento original de clipping, la combinación más informativa es inicialmente **O=ON, P=OFF**.
- El back-face culling experimental de OpenGL continúa siendo otro mecanismo independiente. O/P no lo cambian. No confundir source kick, PC clip heurístico y GL back-face culling.

### Referencias de código revisadas en `experiment/cnk-winding-flag-test`
- `src/ps2/veronica/prog/ps2_Vu1Strip.c`: `vu1DrawTriangleStripOpaqueDouble()`, bloque de kick/scissor y submit final (aprox. líneas 408–523).
- `src/ps2/veronica/prog/ps2_Vu1Scissor2.c`: `DrawScissorPolygonOpaque2()`; `pcScissorEmit()` seguido de PRIM triangle fan y `Ps2AddPrim3DEx()` (líneas 18–30).
- `pc/src/vu/pc_scissor.c`: `pcScissorClipPlane()` genera intersecciones al pasar dentro/fuera de cada plano y `pcScissorEmit()` proyecta el polígono resultante (líneas 27–142).
- `src/ps2/veronica/prog/ps2_dummy.c`: source kick y PC clip se calculan por separado en `pcSubmitStrip3D()`; el kick efectivo es la unión filtrada por O/P (aprox. líneas 1636–1745).
- `pc/src/pc_platform.c`: el mapa de teclas O/P/U/I está documentado en el encabezado de `kick_###.log` y en `pc_kick_diag_handle_event()`.

**Estado:** diagnóstico estático confirmado por el código; la interpretación de la captura visual concreta sigue pendiente. No se modificó código ejecutable ni se realizó build.

## 2026-12-22 - Prueba B: aislar GL back-face culling sin tocar winding ni clipping

### Rama y base
- Rama: `experiment/cnk-winding-backface-toggle`.
- Base exacta: `7c6454555cc58e5a0de5753d105e5137533c1e70` (`experiment/cnk-winding-flag-test)).
- Esta rama añade un control runtime para comparar el back-face culling experimental. No modifica la rama `experiment/cnk-winding-flag-test` ni otras ramas de trabajo.

### Qué hace B
- **B=OFF** (estado inicial corregido): conserva el comportamiento two-sided de `OpaqueDouble`, `state.cull_backfaces=0` para los submits marcados.
- **B=ON**: override diagnóstico que pone `state.cull_backfaces=1` exclusivamente para esos submits CNK marcados; no representa el comportamiento two-sided original.
- El bit 15 y `PC_PRIM_PC_CNK_WINDING_REVERSE` siguen funcionando igual en ambos estados. No se desactiva ni altera la reescritura de winding.
- O, P, U e I no cambian. Tampoco se cambia `ulKick`, el outcode/historial PC, los planos de scissor, `DrawScissorPolygonOpaque2()`, matrices, `glFrontFace()` ni el orden de geometría.
- El gate B afecta al estado GL de los draws que llevan el marcador experimental; no cambia el estado global de otras primitivas del juego.
- La metadata del marcador se conserva al convertir el polígono generado por scissor en triangle fan, por lo que B también permite comprobar el efecto del culling sobre esa geometría de reemplazo.

### Controles y diagnóstico
- O: kick original de VU1.
- P: heurística adicional de clipping del port PC.
- U/I: contornos de los triángulos marcados por O/P.
- **B: OpenGL back-face culling en los draws CNK del experimento.**
- La tecla B se consume en el handler de diagnóstico y no se envía al juego.
- El aviso en pantalla muestra `CNK BACKFACE CULL: ON/OFF`; `kick_###.log` registra B en `HOTKEY` y en los resúmenes `FRAME`.
- `PC_SUBMIT_BEGIN` informa tanto `cull_backfaces` (estado efectivo) como `cnk_winding_cull_enabled` (toggle B). `PC_WINDING_REWRITE_END` también registra el estado efectivo, no un valor fijo.

### Prueba runtime solicitada
1. Cargar la misma escena y mantener **O=ON, P=OFF, U=OFF, I=OFF**.
2. Observar el área afectada con **B=OFF** (estado correcto por defecto).
3. Solo como comparación diagnóstica, pulsar **B** para pasar a **B=ON**; esto activa culling artificial y puede ocultar una de las caras.
4. Comprobar que con B=OFF se conservan ambas caras. Volver a B=OFF antes de evaluar el comportamiento CNK normal.
5. Reportar si la cara aparece solo con B=OFF, si no cambia, o si cambia otra geometría.

### Interpretación
- Si la cara reaparece al apagar B, el back-face culling experimental está descartando esa cara; el resultado no demostraría por sí solo que la orientación del bit 15 esté mal, pero sí que el culling GL es el mecanismo inmediato de desaparición.
- Si la cara no reaparece, esta prueba descarta B como causa inmediata de ese síntoma en esa escena. Entonces retomamos la hipótesis del usuario sobre clipping/kick, separando O del filtro P y sin tocar todavía los límites.
- Esta prueba no demuestra ni corrige el comportamiento del clipping original. Es solo un aislamiento A/B del estado GL de culling.

**Estado:** cambios de código y documentación enviados a la rama de prueba. No se compiló, no se ejecutó el juego y no hay resultado runtime todavía.



## Correccion del estado inicial de B (Double debe conservar two-sided)

- La ruta CNK `OpaqueDouble` se utiliza para conservar ambas caras; no debe recibir back-face culling de OpenGL por defecto.
- `pc_cnk_winding_cull_enabled` inicia ahora en `0` (B=OFF). Esto conserva el winding bit-15 experimental, pero no permite que el test GL oculte una de las caras de `OpaqueDouble` durante la prueba normal.
- La tecla B sigue disponible únicamente como override diagnóstico explícito: B=ON vuelve a activar GL back-face culling sobre los submits marcados. No es un estado válido para comprobar el comportamiento two-sided original.
- La selección Single/Double no se fuerza ni se modifica: continúa determinada por `(ucFlag & 0x18) | ulCnkCurrentDrawMode`. Un chunk que llegue a Single pese a requerir Double sigue pendiente de comprobar con su `ucFlag` y su draw mode reales; no se cambia sin esa evidencia.
