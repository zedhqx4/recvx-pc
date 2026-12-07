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
- 2026-12-05 sombra (8 capturas PC/DC/PS2/GC, sala de la escalera): PC = PS2 (ovalo oscuro de borde duro: volumen de sombra en mascara de 1 bit, `Ps2ShadowDraw` resta `Ps2_shadow_fog*3/16` sobre el framebuffer DESPUES de la niebla); DC = GC (mas clara ~la mitad, borde suave). Medicion rapida: PC baja ~4 niveles en la escena 1, DC/GC ~2; escena 2 (mas niebla) casi sin diferencia. Hipotesis del usuario: orden de mezcla con niebla. 0.9.245: INI `shadow_strength` (defecto 100) para probar intensidad; borde suave (desenfoque de la mascara) pendiente.
- 0.9.246 (sin probar): INI `shadow_mode=1` (sombra proporcional Cd*(1-shade/255) en vez de la resta absoluta). Razonamiento: la resta de PS2 `F*3/16` ya es EQUIVALENTE a restar 47.8 niveles ANTES de la niebla (niebla(c-k) = niebla(c) - F*k), asi que cambiar el orden no cambia nada con esa formula; lo que puede diferir con DC/GC es resta absoluta (se come las superficies oscuras) vs proporcional. Usuario: DC/GC tampoco tienen borde suave (descartado el desenfoque). Probar shadow_mode=1 solo y con shadow_strength.


## 0.9.248 - shadow_mode=2 (niebla aditiva)
Usuario: la niebla en DC/GC es aditiva; se resta la interseccion con el mundo y despues se suma la niebla. shadow_mode=2 lo emula: Cd*(1-d) + d*(1-F)*FOGCOL (d=0.35*shadow_strength/100; F del ultimo vertice del volumen). Supone que la mascara tiene RGB~0.5 (Cs=rgb del vertice). Pendiente de prueba del usuario.

## 0.9.249 - shadow_mode 1/2: cobertura binaria de la mascara
Captura del usuario con shadow_mode=2: forma rara (no era interseccion). Causa probable: usaba alfa y RGB acumulados de la mascara (Cs+Cd / Cd-Cs) como peso/color. Ahora funcion de textura 5 (la 4 ya la usa otro codigo): ignora RGB de la mascara y usa su alfa solo como cobertura binaria (>0.004).

## 0.9.251 - shadow_mode=2: d = strength/100 (antes 0.35*)
Usuario: la interseccion llega a 0 (negro) y a eso se le suma la niebla; (albedo+niebla)-sombra tambien le quita a la niebla. Con d=1: Cd*(1-d)+d*(1-F)*FOGCOL = (1-F)*FOGCOL, o sea solo queda la niebla. Aproximacion: F de un vertice, no por pixel.

## 0.9.252 - sombra modos 1/2: la cobertura esta en el RGB de la mascara, no en el alfa
Captura del usuario (modo 2): troncocono negro sobre la alfombra, no la interseccion. El alfa de la mascara cubre toda la silueta del volumen; lo que distingue la interseccion (frente-menos-atras tras prueba de Z) es el RGB. El modo 0 ya lo respetaba (Cd - Cs con Cs ~ mascara.rgb*shade). Funcion de textura 5 ahora: cobertura = max(rgb)*1.992 clamp 0..1.

## 0.9.253 - shadow_strength hasta 200 en modo 2
Usuario: mejoro bastante, pero con shadow_mode=2 la sombra es menos oscura que en DC; pide strength hasta 200. El alfa del vertice se satura en 1, asi que 0..100 = d de la mezcla con niebla; 101..200 = segunda pasada Cd*(1-e), e=(strength-100)/100 (a 200: negro).

## 0.9.254 (optimizacion) - diagnostico de la sombra: valores reales de la mascara
Log del usuario (F8, escena oscura con niebla): `shadow compose: shade=10 (F=53) mode=0 strength=100`; vertices del volumen F=56.7..65. Es decir la PS2 resta solo shade=10/255 en esa zona, y el volumen se dibuja con color vertice rgb=32 (0x42000000 float), a=128. Ojo: Cs del compose = mascara.rgb * shade * 1.99 -> el RGB real de la mascara (que supuse ~0.5) escala la sombra del modo 0 y la "cobertura" del modo 2 (cov = max(rgb)*1.99; si la mascara fuera 32/255 -> cov 0.25, lo que explicaria que el modo 2 saliera "menos oscuro" que lo esperado). Nuevas lineas en rafaga F8: `shadow diag:` con cobertura de la mascara (min/max rgb, media rgba, histograma /32) y media de pantalla dentro/fuera antes y despues de componer. Sin compilar.

## 0.9.255 (optimizacion) - cobertura de la mascara normalizada (medido)
Log con 0.9.254 (modo 0, dos sombras): la mascara vale EXACTAMENTE 32 por pixel de interseccion (1 capa; hist todo en 32..63), no ~128. Pantalla antes/despues dentro: (33,31,22)->(31,29,20) con shade=10 y (31,27,19)->(27,23,15) con shade=15: la PS2/PC restan solo 2 y 4 niveles (32*shade/128), mas debil que el 25-40% de DC. En el modo 1/2 la cobertura usaba max(rgb)*1.992 = 0.25, por eso el modo 2 salia "menos oscuro" y se pedia strength 200. Ahora cov = max(rgb)*255/32 (1 capa = 1.0): strength S nuevo equivale a S/4 del anterior (el 100 anterior ~ 25 ahora; 200 ~ 50). DC ~ 25-40% -> prueba shadow_mode=2 con shadow_strength 25..40. Sin compilar.

## Sombra: medicion DC vs PC (modo 0), 8 escenas (usuario)
Luminancia dentro/fuera del disco (cajas a mano, solo las 2 escenas de suelo uniforme son fiables): suelo piedra: DC 43.7->29.1 (ratio 0.67, baja 14.6) vs PC 41.1->39.7 (0.96, baja 1.5); suelo claro: DC 62.3->35.9 (0.58, baja 26.3) vs PC 60.5->54.8 (0.91, baja 5.7). La sombra de DC baja MAS en el suelo mas claro (26 vs 15), asi que no es una resta fija: apoya oscurecimiento proporcional al albedo (~33-42%, con niebla de por medio). PC modo 0 (PS2) es 5-10 veces mas debil que DC en todas las escenas (visual y medido). Conclusion: shadow_mode=2 con shadow_strength ~35-40. El codigo de DC/GC no esta en los decomp (effect.c del GC solo comentarios; DC solo simbolos, p.ej. njSetCheapShadowMode).

## Sombra: shadow_mode=2 shadow_strength=50 coincide con DC (medido, usuario)
Mismas 2 escenas de suelo liso (cajas a mano): piedra: modo 2/50 ratio 0.66 (DC 0.67), baja 15.3 (DC 14.6); baldosa clara: ratio 0.59 (DC 0.58), baja 23.6 (DC 26.3). Con 40: 0.75 y 0.65. La escala de strength en modo 2 es lineal 1:1 (100 = albedo a 0, 50 = quita la mitad del albedo sin niebla). Valor recomendado para igualar a DC: shadow_mode=2, shadow_strength=50. Defaults sin cambiar (decide el usuario).

## 0.9.256 (optimizacion) - sombra por defecto: shadow_mode=2, shadow_strength=50
Decision del usuario: valor por defecto estilo DC/GC (modo 2, strength 50 = iguala a DC en las escenas medidas). Modo 0 (PS2 original) sigue disponible con shadow_mode=0 (strength por defecto 100 en modos 0/1). Idea del usuario (sin verificar): en los juegos prerenderizados (PSX, y PC/otros ports, Dino Crisis) la sombra seria sustractiva en PSX y multiplicativa en los ports; no se sabe por que en PS2 no se uso multiplicativa tambien. Milestone pendiente de que el usuario valide el build con este defecto.

## Sombra: DC vs PC en niebla densa (escena 3, usuario) -> 0.9.257 shadow_mode=3
Escena del hueco de madera (niebla densa), razon luminancia dentro/fuera del disco, comparando por franjas del suelo (mascara a mano, margen ~2-3%): DC 0.93 (oscurece 7%), PC modo 2 s50 1.025 y s30 1.02 (ACLARA). Causa probable: el modo 2 suma (1-F_apex)*FOGCOL con la F de un solo vertice; si el pixel tiene menos niebla que el apex, se suma mas niebla de la que hay. En escenas de piso claro DC daba 0.58-0.67, asi que una multiplicacion con d fijo (constante) NO encaja: DC oscurece menos cuanta mas niebla hay. Modo 3 (opt-in): `Cd*(1-d*F*cov)`, d=strength/100 (defecto 40), F=shade*16/3/255 (1 sin niebla); un solo blend ZERO/CD, sin sumar niebla, no puede aclarar. Pendiente: que el usuario lo pruebe (shadow_mode=3) y decida defecto.

## 0.9.258 (WIP, SIN COMPILAR NI PROBAR): shadow_mode=4, F por pixel
Idea del usuario: multiplicar la sombra ANTES de la niebla. Implementacion: segundo objetivo de color R8 (`fog_target`, ATT1 del FBO principal) donde el shader escribe el F de cada pixel (solo draws sin mezcla); la composicion lo lee (unidad 1, `uFogBuf=1`) y mezcla `Cd*(1-d*cov) + d*cov*(1-F_pixel)*FOGCOL`. Diagnostico en la rafaga F8: F medio por pixel dentro de la sombra frente al F del vertice apex. Se necesitan en pc_gl.h glColorMaski/glDrawBuffers/glClearBufferfv/glGetTexImage. Pendiente: compilar en CI, probar y comparar con DC. Rama movida desde `optimizacion` el 2026-12-06: el usuario comprobo en CRT+PS2 que la sombra original no se ve tan mal; se prioriza el rendimiento y el postproceso de salida (ver abajo).
Estado de las pruebas de sombra (para retomar): el modo 2 strength 50 iguala DC en piso claro pero aclara en niebla densa (escena del hueco de madera: DC 0.93, PC 1.025); el modo 3 (Cd*(1-d*F*cov)) sale igual que el modo 0 porque el F del apex es 0.2-0.3.
