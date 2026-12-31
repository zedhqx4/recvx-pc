# Registro: UVs de la interfaz 2D (LEER PRIMERO al retomar este tema)

> ## >>> PUNTO DE RECUPERACION 2026-11-30 (LEER ESTO PRIMERO; lo de mas abajo es historial) <<<
> Regla del usuario: no volver a investigar. Continuar desde "9. Siguiente paso concreto". No commit sin autorizacion. No cambiar de rama.

> ## >>> ACTUALIZACION 2026-12-01 (prueba del usuario con 0.9.225 + tabla) <<<
> - RESULTADO: con `ui_uv_table.txt` (las 2 filas validadas) la linea central de OPCIONES queda corregida. "Ya casi esta todo".
> - Pendiente (solo menu de estado, cuando la escala no es 1x): (a) botones EXIT/FILE/MAP/ITEM ligeramente mal; (b) desfase de ~1 px entre piezas
>   (pestana "STATUS" y piezas de la derecha). Volcados nuevos: `coord/uiuv_out/dumps/{OptionsMenu1x,OptionsDefaultScale,StatusScreen1x,StatusScreenDefaultScale}.tsv`.
> - DATOS (no repetir): las piezas crudas de los botones son IDENTICAS a 1x y a escala alta (233 de 238 hashes iguales; las 5 distintas son tiras ST del
>   fondo), asi que el fallo es de renderizado a escala, no de datos. Todas las posiciones son enteras y las UV FST son .5 (o .0).
> - (b) es DATO DEL JUEGO: 20+ piezas "copia derecha" de los marcos (x412, x596, x536, x492, y288...) llevan u-1 (o v-1) respecto a su gemela izquierda
>   (u23.5 vs 24.5, 75.5 vs 76.5, 35.5 vs 36.5, 439.5 vs 440.5, v55.5 vs 56.5, v371.5 vs 372.5); el arte del atlas NO es espejo, asi que no se puede
>   decidir cual es la "buena" sin vista: la GS a 1x produce el mismo desfase de 1 texel (a escala x3 son 3 px).
> - (a) hipotesis de trabajo: el acotado por pieza (ui_uv_clamp, inset 0.5 texel) deja escalones duros en las costuras entre piezas contiguas del
>   mismo arte (los botones son 9 piezas: tiras + cuerpo + bordes con UV contiguas); a 1x no se nota (el centro de pixel cae en el centro del texel).
>   Solucion en curso: NO acotar (abrir) los bordes de una pieza que tocan en pantalla a otra cuyo arte CONTINUA en el atlas (mismo u/v en la costura).
>   Se generaran filas `E <hash16> <mascara>` en la tabla (mascara: 1 izq, 2 arriba, 4 der, 8 abajo) con `pc/tools/uiuv_edges.py`; el juego las lee en pc_uvtable.c.
> - HECHO (sin commit al escribir esto): `pc/tools/uiuv_edges.py` (genera filas E), `pc_uvtable.c/.h` (`pcUiUvEdgeMask`), `ps2_dummy.c` (bloque de acotado respeta la mascara),
>   0.9.226, `claude_notes.md`. Tabla lista para probar: `coord/uiuv_out/ui_uv_table.edges.txt` (2 P validadas + 53 E) -> como `ui_uv_table.txt` junto al exe.
>   Probado: gcc compila `pc_uvtable.c`, carga/consulta E OK, `test_uiuv_tools.py` TODO BIEN. NO compilado con MSVC ni en juego.
> - PRUEBA PENDIENTE: (1) CI 0.9.226; (2) con la tabla `.edges.txt`, menu de estado a escala 3: botones y costuras; si mejora -> fin de (a). Si NO: foto ampliada
>   del boton a 3x y a 1x ampliado, y no repetir esta hipotesis. (b) sigue siendo dato del juego: si se quiere igualar, filas P con u+1 en las copias derechas (lista en este bloque).
> - 2026-12-01 17:50 (tras 0.9.226 + tabla E): el usuario dice que el TEXTO de los botones ya esta bien; lo que sigue mal son los CUERPOS de los botones:
>   rojo = atlas g1073941826 (0,5)-(68,50) (boton sin pulsar: bordes + cuerpo u4..68 v12..44) y verde = (60,264)-(124,296) (boton pulsado, UV 60.5-124.5 v264.5-296.5).
>   Comprobado (no repetir): (1) pixeles del atlas: cuerpo sin pulsar u4..67 simetrico (46,12,29,162,negro...,163,27,7,47; la linea clara es el texel 7 y el 64);
>   el pulsado 60..123 lleva su propio marco (34,12,32,136 ... 137,32,10,35). Los bordes derechos (u68 / u124) son arte vecino: cerrados es correcto.
>   (2) Simulacion a x3 de las 5 piezas del boton con el acotado cerrado vs sin acotar (scratchpad/st/btn_cmp.png): IDENTICAS a simple vista => la causa NO es el acotado/costura.
>   (3) Las dos capturas del usuario difieren en la nitidez de la linea clara vertical interior (izq/der) del cuerpo; apunta a muestreo de una linea de 1 texel
>   (fase sub-texel o escala no entera), no a UV mal asignadas. Falta saber: escala/ventana usada y cual captura es 1x. NO tocar mas codigo hasta tener ese dato.
> - 2026-12-01 18:00 DATO DEL USUARIO: `1796167858274_image.png` (9f4a09f7) = 3x; `1796168024723_image.png` (859ff3ef) = 1x; ventana probablemente 1280x960 (por defecto, sin confirmar).
>   Alineadas (corr. por busqueda, desplazamiento dx=3,dy=7) las dos capturas del boton EXIT son CASI IDENTICAS: diferencia media 1.25/255. Solo difiere un contorno finisimo
>   (la linea clara de 1 texel alrededor del negro): a 3x la linea derecha sale ~40% mas debil (68 frente a 113 en el pico) y la izquierda igual => desfase sub-pixel, no UV mal
>   asignadas. Una simulacion simple (render a 3x + reescalado lineal 1920->1280) NO reproduce la asimetria (izq 128, der 129), asi que la causa exacta sigue sin probar.
>   PRUEBA PROPUESTA (sin codigo): scale=2 con ventana 1280x960 (blit 1:1, sin reescalado final). Si ahi coincide con 1x, la diferencia viene del reescalado final 1.5:1, no del mapeo.
> - 2026-12-01 18:20: prueba del usuario: scale=2 + ventana 1280x960 se ve "mal" (5762a796); scale=3 + ventana 640x480 se ve bien (dbef3ccc). Perfil de pixeles de la captura 1280
>   frente a una simulacion bilineal ideal 2x del atlas (fila v28): la POSICION de la linea clara coincide (pico en el mismo indice), pero la captura muestra un segundo bulto
>   (73 en el texel 6, donde el atlas tiene 29) => linea "doble". No es un fallo de mapeo del cuerpo: la pieza de rotulo (u400..456,v424..440) lleva su propio marco claro y se
>   dibuja encima. A 640 con render x3 la linea de 1 texel queda en 1 px y se funde; a 2 px/texel se ve. No se ha encontrado error de UV en cuerpos de botones. Falta una captura de
>   REFERENCIA (GS/emulador) del mismo recorte para saber que aspecto es el esperado. No repetir esta comprobacion.
> - 2026-12-01 18:40: el usuario aporta capturas de Dolphin (GameCube, 1920x1580, interno 640x528) y Flycast (Dreamcast, 1280x960 entero): en ambos los botones salen limpios; en emuladores
>   de PS2 se ve igual de "mal" que en el port. => la causa esta en los DATOS/ARTE de PS2 (el rotulo u400..456 incluye 1 texel de marco claro por lado: doble linea a escala), no en el render del port.
>   Preparada (OPCIONAL, estetica, sin codigo): `coord/uiuv_out/ui_uv_table.labels_trim.txt` = tabla E + 4 filas P que recortan 1 texel por lado de los 4 rotulos (56 -> 54 texels sobre 56 px, +3.7%).
> > - 2026-12-01 18:50 CORRECCION del usuario: GC/DC usan las MISMAS texturas => mi conclusion "es arte de PS2" era incompleta. El juego (ps2_NaDraw2D.c) solo pasa las UV tal cual; lo que cambia
>   es la CONVENCION DE MUESTREO del renderizador. Experimento propuesto (solo INI, sin compilar): 4 combinaciones `ui_uv_gs_sample` {0,1} x `ui_uv_clamp` {0,1}, SIN `ui_uv_table.txt`
>   (o con ui_uv_table=0), en scale=2 + ventana 1280x960; ver cual se parece a Flycast/Dolphin. (0,0) = GL natural, como un emulador DC/GC. Esperado: gs_sample=0 desplaza todo ~medio pixel de
>   juego (y a 1x emborrona); lo que interesa es si desaparece la linea doble del cuerpo/rotulo. Resultado pendiente: anotar aqui.
> > - 2026-12-01 21:50 USUARIO: las 4 combinaciones gs_sample x clamp NO arreglan nada; la tabla labels_trim NO sirve (no corrige y al pulsar el boton cambia el mapeo: el pulsado usa otras piezas).
>   Aporta `main_full.png` (textura HD de Code Veronica X HD, mismo atlas 1073941826): las piezas de boton/rotulo tienen MASCARA ALPHA (cuerpo = marco con interior alpha 0; rotulo = texto por mascara).
>   NUEVA HIPOTESIS (la mas solida, explica escala-dependencia, GC/DC limpios con el mismo arte, y la linea clara mas debil a escala): filtrado bilineal NO premultiplicado. En el borde
>   entre un texel opaco (linea clara) y uno alpha 0 con RGB negro, GL mezcla RGB y alpha por separado => halo oscuro / linea debil (cae como (1-t)^2 en vez de (1-t)). A 1x no se ve (centro de texel).
>   Los volcados JPG del atlas NO tienen alpha, por eso mis analisis de pixeles RGB (marco del rotulo, texel 6/7) eran enganosos: NO repetirlos. Solucion planeada: en el shader de piezas 2D,
>   filtrado bilineal con 4 texelFetch ponderados por alpha (premultiplicado) y des-premultiplicado; en el centro de texel da el mismo resultado que hoy (1x intacto).
> > - HECHO 2026-12-01 22:10 (sin commit): 0.9.227 = filtro premultiplicado en piezas 2D: `pc_renderer.c` (uniform uUiPremul, shader con 4 texelFetch ponderados por alfa),
>   `pc_renderer.h` (`ui_premul_filter`), `ps2_dummy.c` (`pcUiPremul()`, INI `ui_premul_filter` = 1 por defecto, log "UI UV: ui_premul_filter=").
>   PRUEBA: CI + scale=2/ventana 1280x960 y 3x, boton EXIT/pulsado; si empeora algo, `ui_premul_filter=0`. Si no cambia nada, la hipotesis alfa tambien falla: pedir captura de referencia.
> > - 2026-12-01 23:00 RESULTADO 0.9.227: "mejora y mucho" frente a la anterior, pero queda linea doble (hairline claro alrededor del interior negro, ausente en GC/DC; capturas GC/DC/PC del usuario).
>   Alfa REAL (main_full.png 2048px = 4x, usar `px(u,v)=a[(v+.5)*4,(u+.5)*4]`): cuerpo: alfa 128 u0..7 y 0 u8..62 (fila 28); en columna u36: alfa 0 en v21..34 (hueco), brillo claro en v19-20 y v35-36 (lineas interiores);
>   rotulo u400..455: alfa 128 en TODO (negro opaco), texel u400 claro (184), v424 oscuro, v439 claro-ish (57). Rotulo y56..76 cubre el hueco (y61..74) y 1 fila arriba / 2 abajo.
>   Hecho 0.9.228 (sin commit): `ui_premul_filter=2` (mascara alfa sin filtrar, del texel mas cercano). PRUEBA: poner ui_premul_filter=2 en el INI y comparar con 1. Si no quita la linea doble,
>   falta explicar la diferencia de ORDEN/posicion del rotulo respecto al cuerpo (el rotulo cubre filas de la linea interior) -> pedir captura GC/DC mas ampliada o logs de orden de dibujo.
> > - 2026-12-01 23:15 RESULTADO: `ui_premul_filter=2` ARREGLA los botones (usuario: "parece que se arreglo"). 0.9.229 lo deja como defecto. Resuelto (a). Pendiente solo: (b) desfase 1 px de piezas
>   (dato del juego, opcional), confirmar inventario/terminal/opciones con el nuevo filtro, y si todo OK retirar pc_snap_uv / F10 / ui_uv_crop_* y herramientas de diagnostico.
> > - 2026-12-01 23:35 (usuario eligio incrustar): 0.9.230 = tabla por defecto dentro de `pc_uvtable.c` (`default_rows[]`, 2 P + 53 E). El archivo externo `ui_uv_table.txt` solo sustituye/anade filas. Para
>   regenerarla: `uiuv_edges.py ... -o ui_uv_table.edges.txt --base ui_uv_table.validated.txt` y pegar las filas en `default_rows[]`. PENDIENTE: confirmar que las filas E siguen haciendo falta con ui_premul_filter=2.
> > - 2026-12-02 LIMPIEZA HECHA (0.9.231, sin commit al escribir esto): ver claude_notes.md "0.9.231". Retirados pc_snap_uv, crop ui_uv_crop*, afinador F10/F12, pcUiUvDiag, uiuv_autotrim.py;
>   docs actualizados. Estado final del tema UV 2D: defaults gs_sample=1, clamp=1, premul=2, tabla incrustada (2 P + 53 E). Pendiente: probar CI + INI en blanco; opcional quitar filas E.
> > - Atlas 1073941826 = `a7641b7e-image.jpg` (recvx_tex_50), 3221425472 etc. ver seccion 2. Compuesto GS-1x generado en scratchpad/st (no repo).

### 1. Estado del repositorio
- Rama `optimizacion`, HEAD `99853b86` (0.9.224, el remoto es igual). Nada preparado (`git diff --cached` vacio), sin stash.
- SIN COMMIT (todo hecho tras recibir los volcados):
  - `M src/ps2/veronica/prog/ps2_dummy.c`: `ui_uv_gs_sample` y `ui_uv_clamp` pasan a 1 por defecto; el acotado tambien limita las UV a la textura (exceso <=2 texels).
  - `M pc/tools/uiuv_common.py` (+68, `find_atlas` con preferencia de tamano) y `M pc/tools/uiuv_dump_to_obj.py` (usa ese `find_atlas`).
  - `?? pc/tools/uiuv_analyze.py`, `uiuv_autofix.py`, `uiuv_autotrim.py` (autotrim solapa con autofix; no se ha borrado, decidir).
  - `?? coord/uiuv_out/` (copia durable): `dumps/` (los 3 volcados), `uiuv_autofix_report.txt`, `ui_uv_table.auto.txt` (28 propuestas SIN validar en conjunto), `ui_uv_table.validated.txt` (solo 2 filas validadas, NO instalada en el juego).
- La CI compila solo lo que esta en GitHub: nada de lo anterior se puede probar en el juego hasta hacer commit + push (pendiente de autorizacion).

### 2. Entradas y salidas conservadas (no borrar, no regenerar)
- Originales: `/mnt/user-data/attachments/f521b529-4edc-52da-ae06-7104cf27c5e5/` -> `aeb78985-recvx_uiuvStatusMenu.tsv`, `0a7f3d8f-recvx_uiuvOPTIONS.tsv`, `4c23204a-recvx_uiuvIngamePC.tsv`, `275f21d1-recvx.log`.
- Atlas: `/tmp/claude-0/-home-claude/f521b529-4edc-52da-ae06-7104cf27c5e5/scratchpad/atlas` (44 archivos `recvx_tex_NN_g<Gindex>_f<fmt>.jpg`). Las 7 imagenes nuevas llegaron con nombre generico y se copiaron asi:
  `62bdb08d-image.jpg`->`recvx_tex_84_g1073941826_f7`, `40dc4364`->`recvx_tex_09_g2222002_f0`, `b52ed8cc`->`recvx_tex_52_g2147683652_f7`, `05107945`->`recvx_tex_53_g3221425472_f7`,
  `d918a251`->`recvx_tex_54_g3221425473_f7`, `c2a28743`->`recvx_tex_233_g1073851826_f7`, `839a659f`->`recvx_tex_232_g134327728_f5`; los volcados antiguos con su nombre original quitando el prefijo.
- Salida de la herramienta: `.../scratchpad/out` (10 `overlay_g*.png`, `ui_uv_table.auto.txt`, `uiuv_autofix_report.txt`).
  Comando: `python3 pc/tools/uiuv_autofix.py <los 3 tsv> --atlas-dir <scratchpad>/atlas --out-dir <scratchpad>/out`.

### 3. Datos recibidos (resumen; no volver a analizar)
- Status menu 484 piezas: 454 quads FST, 10 tiras ST, 20 abanicos ST. Gindex: 1073941826 (376), 2147683652 (44), 335744323 (28, 256x256), 3221425472 (22), 100044 (12), 3221425473 (2).
- OPCIONES 37 piezas, TODAS sprites ST (topologia 6, fst 0, n 2): 2222000 (1024x512, 10 rotulos de texto 287x31), 2222001 (1), 2222002 (26: 24 tiras de pelicula + 2 mitades de fondo).
- Terminal 54 piezas, TODAS sprites ST: 134327728 (30, teclado/fuente), 1073851826 (23, ventanas), 110001 (1, fondo a pantalla completa).
- El log de las capturas dice `UI UV: ui_uv_gs_sample=1 ui_uv_clamp=1` (el usuario los activo en el INI).
- CONCLUSION: se confirma la hipotesis 5. Todo lo que no es el inventario son sprites con ST; `ui_uv_gs_sample` y el recorte (hasta 0.9.222) solo actuaban sobre UV enteras (FST).

### 4. Validacion de las 28 correcciones de `uiuv_autofix` (informe + tabla + overlays + pixeles del atlas g2222002)
| Cuantas | Piezas | Veredicto | Motivo |
|---|---|---|---|
| 2 | `bf6177ecdeab448a` (fondo izq. de OPCIONES, UV 24..321 -> 24..320) y `d5d4d569cb54c9ab` (fondo der., 0..297 -> 296) | VALIDAS | Isla superior: luma ~78 hasta la col 319 y 0-1 desde la 320. Isla inferior: arte hasta la col 295, negro desde la 296. El rectangulo UV incluye 1 texel de negro: es la linea negra vertical del centro. Overlay: el cian abraza el arte. En la GS no se veia porque la mitad derecha empieza en x=320 y tapa esa columna, y se muestreaba en pixel entero. |
| 5 | `40fa7cd47e7d743b`, `53a4c15f6ff0db7b`, `9298630b94701565`, `79b6e7cecaa2d605` (tiras de pelicula) y `556199dab09f2ff0` (tira del estado) | NO NECESARIAS | Solo "fuera del atlas" (u 513 -> 512). Lo cubre el acotado a la textura de `ps2_dummy.c`; reescribir UV cambia la escala un 0.9%. |
| 20 | resto de tiras de pelicula (`izq3` y/o `arr1`) | NO VALIDAS | Los 3 texels izquierdos (luma 2, 11, 11) y la fila superior (luma 11) son el BORDE OSCURO DEL FOTOGRAMA (arte), no relleno negro puro (0-1). Recortarlos quita el borde que mostraba la GS y rompe la simetria (la col 511, luma 11, se queda). |
| 1 | `6f5d256eea87a0a0` (recuadro rojo del estado, UV 432.2..508.2 -> 433..506) | NO VALIDA | Margen negro sobre panel negro; con escala 144/76 (~1.9x) recortar 1+3 texels movería el borde derecho del contorno ~6 px. |

### 5. Las 15 piezas sin atlas utilizable
- Faltan imagenes de atlas para: Gindex `335744323` (256x256, 28 piezas del menu de estado) y Gindex `110001` (512x512, 1 pieza: fondo de pantalla completa de la terminal, UV 0..320 x 0..240 sobre 640x480). El autofix solo evalua rectangulos alineados; sus 15 caen ahi.
- INFORMACION QUE FALTA: volcados de textura `recvx_tex_*_g335744323_*` y `recvx_tex_*_g110001_*` (los mismos que el usuario ya sabe generar).

### 6. Revision del diff de `ps2_dummy.c` y si los defaults estan justificados
- `ui_uv_gs_sample` 0 -> 1: JUSTIFICADO para UV enteras (el usuario vio el inventario bien a 1x sin `ui_uv_crop_*`; datos: 197/200 piezas FST con bordes .5).
- `ui_uv_clamp` 0 -> 1: JUSTIFICADO para FST (el usuario: "mejora el menu de status"). Para ST (opciones, terminal) NO esta probado en el juego: la hipotesis la apoya (piezas pegadas al borde del atlas con GL_REPEAT) pero falta prueba visual.
- UV fuera de textura (si exceso <= 2 texels se acota a [0.5, tw-0.5]): JUSTIFICADO por datos (26 piezas con u=513 en atlas de 512) y por el codigo (`pc_renderer.c:1510`: las texturas del juego se crean con `GL_REPEAT`; la GS las dejaba en el ultimo texel). Sin probar en el juego. Riesgo bajo.
- Revisado en el diff: con `inset`=0 y solo `past_edge` el rectangulo es el bbox sin inset (no-op por dentro).
- NO hecho (decision del usuario tras probar): `ui_uv_gs_sample` para ST (`ps2_dummy.c` ~1175 sigue con `use_uv`). Los datos no lo exigen: los rotulos ST con u entera salen nitidos con GL a centro de pixel; la GS exacta los suavizaria.

### 7. Pruebas realizadas
- `python3 pc/tools/test_uiuv_tools.py` tras los cambios: TODO BIEN (con y sin gcc).
- `uiuv_autofix` sobre los 3 volcados: 337 piezas rectangulares, 15 sin atlas, 28 propuestas (validadas arriba).
- Pixeles del atlas g2222002: columnas 18..26, 316..324, 292..300, 396..408, 509..511; filas 76..83 y 156..163.
- Overlays `g2222002` y `g2147683652` revisados a ojo. Comprobado `GL_REPEAT` en `pc_renderer.c:1510`.
- NO compilado con MSVC ni probado en el juego: el diff de `ps2_dummy.c` esta sin commit.

### 8. Terminal: linea vertical en la barra inferior (x ~ 127.5)
Dos sprites ST contiguos en g1073851826: izquierdo x 0..128, UV (0,432)-(128,472); derecho x 128..640, UV (0,472)-(512,512). La costura esta en x=128, donde el derecho empieza en u=0.0 del atlas. Hipotesis: bilinear a escala sobre el borde del atlas + `GL_REPEAT` mezcla con la columna 511. La cubre `ui_uv_clamp` en ST (desde 0.9.223). Por verificar en el juego.

### 9. SIGUIENTE PASO CONCRETO
- HECHO 2026-11-30 (autorizado por el usuario): commits en `optimizacion` (a) herramientas + `coord/uiuv_out` + registro, (b) `ps2_dummy.c` + version 0.9.225, y push. Ver `git log`. Quedan los puntos 3 a 5.
1. Usuario: AUTORIZAR commit + push en `optimizacion` (nada mas). Sin push la CI no puede compilar el diff.
2. Claude, con autorizacion: dos commits: (a) herramientas + `coord/uiuv_out` + este registro; (b) `ps2_dummy.c` con version 0.9.225. Decidir si se borra `uiuv_autotrim.py` (redundante).
3. Usuario prueba 0.9.225 con INI en blanco (sin `ui_uv_crop_*`): OPCIONES (linea central, tiras de pelicula), TERMINAL (barra inferior) e INVENTARIO a 1x y a escala alta. Despues copia `coord/uiuv_out/ui_uv_table.validated.txt` como `ui_uv_table.txt` junto al exe y compara la linea central de OPCIONES.
4. Si va bien: borrar `pc_snap_uv`, el recorte F10, las claves `ui_uv_crop_*` y los archivos de diagnostico. Si no: captura + `recvx.log` + `recvx_uiuv.tsv` de esa pantalla.
5. Pendiente de datos: volcados de textura de los Gindex 335744323 y 110001.
- No generar mas herramientas de diagnostico.

---
## Historial anterior

(historial) Ultima actualizacion: 2026-11-24 (tarde). Version de codigo: 0.9.223 (rama optimizacion). Usuario prueba en el cuarto de agua / menus.

## Objetivo del usuario
UVs de las piezas 2D (menus, inventario, opciones, terminal Umbrella) correctas a 1x Y a escala alta, sin valores `ui_uv_crop_*` generales.
Decision del usuario: la solucion definitiva es reconstruir las piezas en un OBJ editable en Blender, corregir UVs a mano y exportarlas a una
tabla que el juego importe. "200 quads no son nada".

## Hechos establecidos (NO volver a analizar)
1. Convencion GS: el juego pone UV = texel + 0.5 y la GS evalua en el pixel ENTERO. GL evalua en el centro (+0.5). 0.9.220 `ui_uv_gs_sample=1`
   resta medio pixel (gradiente por primitiva). A 1x el inventario queda bien sin recorte manual.
2. 0.9.218 `ui_uv_clamp=1` acota el muestreo al rectangulo UV de CADA PRIMITIVA (bbox, medio texel dentro). Mejora el menu de Status, no otras pantallas.
3. Los 3 logs UIUV que tengo (76c34952, 8c7639f9, be02afd6) son TODOS del inventario: 200 piezas, todas n=4 FST, 197 con bordes UV .5/.5, 3 piezas
   (143,145,169: columnas de 8 px en x=540) con u 7.5 -> 0.0 espejadas y 7.5 de ancho UV para 8 px. Escala UV = pantalla salvo 141 y 194 (rellenos).
   Con estos datos NO se puede ver el fallo del menu de opciones (linea negra central, 2 islas) ni de la terminal (linea vertical en la barra inferior).
4. Limite del diagnostico actual (0.9.219): solo FST, num<=64, 200 piezas por rafaga, sin Gindex, sin sprites ni piezas ST (float). Insuficiente.
5. Posible causa en otras pantallas: (a) piezas ST (FST=0) no pasan por gs_sample ni clamp; (b) tiras con varios quads (n>4) usan un solo bbox para el
   clamp; (c) sprites. Sin datos no se sabe: HACE FALTA EL VOLCADO NUEVO.

## Plan (en orden; marcar al terminar)
- [x] 0.9.223 (HECHO, sin compilar con MSVC) modulo `pc/src/pc_uvtable.c`: volcado `recvx_uiuv.tsv` de TODAS las piezas 2D texturizadas (FST y ST, sprites, cualquier n<=64, con Gindex y
      sin tope de 200) en la rafaga F8 + tabla de correcciones `ui_uv_table.txt` (INI `ui_uv_table`), clave = hash(gindex, tex, topologia, fst, n, x,y,u,v crudos).
- [x] (HECHO, probado con gcc: `python3 pc/tools/test_uiuv_tools.py` -> TODO BIEN) tools: `pc/tools/uiuv_dump_to_obj.py` (volcado -> OBJ+MTL con atlas), `pc/tools/uiuv_obj_to_table.py` (OBJ editado -> tabla), `pc/tools/test_uiuv_tools.py`.
- [ ] Usuario: F8 en cada pantalla problematica (opciones, terminal, inventario, mapa...) -> `recvx_uiuv.tsv` + `recvx.log` + volcado de texturas.
- [ ] Segun el volcado: si el fallo es sistematico (ST sin shift, multi-quad), corregirlo en el codigo y reducir la tabla a excepciones.
- [ ] Usuario edita UVs en Blender -> tabla -> el juego la carga. Validar a 1x y escala alta. Borrar pc_snap_uv, recorte, afinador F10 y claves ui_uv_crop_*.

## Reglas para no atascarse
- Los logs UIUV viejos ya estan analizados: no repetir.
- Cada paso termina en un commit con entregable; no mas de 3 comandos de exploracion seguidos sin escribir codigo o documentacion.
- Actualizar ESTE archivo al terminar cada paso.

## Estado actual (0.9.223)
- Codigo: `pc/src/pc_uvtable.c` + `pc/include/pc_uvtable.h`; integracion en `Ps2AddPrim2D` (ps2_dummy.c): pieza cruda -> volcado (rafaga F8) -> tabla.
  Las piezas con entrada en la tabla usan sus UV finales y SIEMPRE se acotan (medio texel dentro de su bbox). INI nuevo: `ui_uv_table` (1 por defecto; 0 la ignora);
  archivo `ui_uv_table.txt` junto al exe (o env RECVX_UI_UV_TABLE). `ui_uv_clamp` ahora tambien acota piezas ST (FST=0).
- Flujo del usuario: F8 en cada pantalla -> `recvx_uiuv.tsv` (se acumula, sin duplicados) -> `uiuv_dump_to_obj.py recvx_uiuv.tsv m.obj --atlas-dir <carpeta con recvx_tex_*>`
  -> Blender (editar UV; exportar con "Objects as OBJ Objects" + UV, sin triangular) -> `uiuv_obj_to_table.py editado.obj recvx_uiuv.tsv ui_uv_table.txt` -> copiar junto al exe.
- PENDIENTE (usuario): compilar 0.9.223 en el CI; F8 en opciones, terminal Umbrella, inventario, mapa...; mandar `recvx_uiuv.tsv` + `recvx.log` (+ volcados de textura de los Gindex que salgan).
- PENDIENTE (Claude): con el volcado real, ver n/FST/ST de las piezas problematicas (hipotesis 5 de arriba) y corregir lo sistematico en codigo antes de editar a mano.

## Actualizacion 2026-11-25
- El usuario NO puede probar hasta el sabado (fuera de casa). Se reforzo `pc/tools/test_uiuv_tools.py` para que corra con solo Python 3 (sin gcc) y se escribio `pc/tools/UIUV_README.md`
  (guia paso a paso con comandos de Windows). Probado aqui con y sin gcc: TODO BIEN.
- Nada mas que hacer de mi lado hasta recibir `recvx_uiuv.tsv` + `recvx.log` (+ CI compilando 0.9.223). No tocar el codigo del juego antes de ver esos datos.

## Actualizacion 2026-11-27
- CI de 0.9.223 FALLO: C2632 en pc_uvtable.c (`long long`, el archivo no estaba en NATIVE_LONG de pc/tools/common.py). Corregido en 0.9.224 (solo se anade a la lista). Pendiente: que el CI compile 0.9.224.
