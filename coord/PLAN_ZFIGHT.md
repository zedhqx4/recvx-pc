# Z-fighting en objetos (sala 3130, lampara) - estado y hallazgos

Rama `optimizacion-zfight` (creada desde `optimizacion`). Las 0.9.237-0.9.247 (experimentos con parametros INI) se REVIRTIERON a peticion del
usuario: "no dejaria NADA por defecto ... parece empeorar mas cosas de las que corrige". El codigo de los experimentos queda archivado,
sin tocar, en la rama `zfight-experimentos` (commit a1743100) por si hace falta consultarlo. Esta rama vuelve al estado de `optimizacion`.

## Hechos medidos
- El defecto tambien aparece, sutil, en emulador PS2 (usuario) => es del original en PS2; NO aparece en Dreamcast.
- Constantes: near=2, far=20000 (log `zbuf:`); sz = 6.554 + 131085*q; a w~60 hay ~36 unidades Z16 por unidad de distancia.
- Volcado de draws (fotograma estatico de 1179 draws, camara cerca, sz 2000-7000): grupos de quads superpuestos casi coplanares, p. ej.
  4 quads (tex 328, caja 521-557 x 138-148, probable lampara) con diferencia de Z de la GS entre -0.17 y +0.14 Z16 y CAMBIO DE SIGNO en el
  solape (los planos se cruzan). Otros pares 0.02-0.2 Z16 (tex 31, 307, 333, 334). Pares con diferencia 0.000 = geometria duplicada con el mismo Z.
- Ese ruido (~0.003 unidades de mundo a w=60, ~5e-5 relativo) es ~500 veces el error de coma flotante de la cadena: NO es aritmetica, o son los
  datos del modelo (posiciones comprimidas/redondeadas) o un error de transformacion nuestro. SIN RESOLVER.
- Con `z_float` + sin cuantizar (24 bit -> float32 invertido) se corrige un artefacto de puntitos blancos en bordes (usuario), pero el z-fighting se
  nota mas (sale el cruce real de los planos). La rejilla Z16 de la GS lo esconde con empates (gana el ultimo dibujado).
- Aplicar un desempate global por orden de dibujo exige afinar parametros a ciegas y puede romper otras escenas: DESCARTADO.

## Pendiente (decision del usuario: camino 2, y el 1 para entender la raiz)
1. Raiz: con el OBJ de la lampara (posiciones tal cual exporta Noesis, sin escalar) ajustar la proyeccion (DLT 3D->pantalla con x,y,q del volcado) y ver si el
   ruido de q esta en los datos o lo anade nuestra cadena.
2. Arreglo explicito por objeto: tabla en el perfil del juego (`pcGameProfile*`) que fije el orden/offset de capas de un modelo/textura concretos
   (p. ej. lampara sala 3130, tex 328). Determinista; cada entrada verificable con captura; no afecta al resto.
3. Revisar TODAS las salas buscando mas casos (no se ha hecho).

## Raiz (OBJ de la sala 3130 + volcado, 2026-12-04)
- La lampara es `rdmobj07` del OBJ (tex njtex057): una cara grande y piezas pequenas (rejilla) TODAS en el plano x=80.0011, pegadas a la pared en x=80.0
  (separacion 0.0011; ademas hay una cara inclinada de 80.001 a 80.3). Los datos son coplanares exactos.
- En el volcado (log 50076481, f=6900, draws #508-#513, tex 328): los 4 vertices de la cara grande (deberia ser plana) tienen residuos de +-0.018 Z16 contra su
  propio plano, y las piezas pequenas +-0.1-0.2 Z16 contra el plano de la grande. Pendiente de sz ~5.8 Z16 por pixel de pantalla en esa zona.
- Explicacion: la GS redondea XY del vertice a 1/16 de pixel (12.4) pero el Z se calculo en la posicion EXACTA. Error de posicion hasta 0.06 px x 5.8 Z16/px = hasta
  ~0.36 Z16 (medio ~0.1): cada triangulo recibe un plano inclinado distinto y capas coplanares se cruzan. El mismo mecanismo existe en la PS2 real y en el emulador
  (por eso se ve sutil alli) y no en Dreamcast (vertices float). Sigue siendo una explicacion respaldada por los numeros, NO demostrada: la prueba es la opcion de abajo.
- Opcion opt-in `model_precise=1` (0.9.237, defecto 0): en los modos 3 y 4 no se redondea XY (1/16) ni se trunca el Z de vertice. Sin ruido de plano, la pieza mas cercana (+0.04 Z16
  a w=60) gana siempre con la cuantizacion normal del fragmento (monotona). Efecto secundario esperado: posicion sub-pixel mas suave que la PS2 (como DC). No toca el resto.

## 0.9.237 con model_precise=1: texturas perdidas en algunos angulos de la sala 3130 (usuario, logs 610bddc9 y 6758bf5e)
- Superficies planas grises (sin textura) desde ciertos angulos de camara; el log no muestra errores de shader y los draws llevan textured=1 con texturas cargadas.
- En un contexto GL por software (Mesa llvmpipe, `moderngl` + EGL) los shaders reales, con y sin MODEL_PRECISE, texturizan bien un quad en modos 3 y 4: el fallo NO se reproduce
  aqui. Sospecha sin confirmar: una variante de shader con `#define` inyectado se compila mal en el driver NVIDIA del usuario (algo parecido ocurrio con el varying `vQn` en la
  rama de experimentos).
- 0.9.238: `model_precise` pasa a UNIFORM (`uModelPrecise`, fijado una vez tras crear el programa); el texto del shader es identico con 0 y con 1 y se elimina la inyeccion de #define.
  Si con esto siguen faltando texturas, la causa esta en el comportamiento (no en la variante del shader) y hay que separar XY y Z para aislarla.

## Resultado (2026-12-05)
- 0.9.238 con `model_precise=1` validada por el usuario: desaparece el z-fight de la lampara (room 3130), que era la unica pieza conocida con el problema; texturas correctas.
- Mergeada en `optimizacion` (cc5792df); `milestone/0.9.238` en el mismo commit. `model_precise` sigue en defecto 0 (opt-in); el usuario revisa mas cuartos antes de decidir el defecto.
- Si aparece otra pieza con z-fight y `model_precise=1` no basta: camino 2 (tabla explicita por objeto via `pcGameProfile*`).
- Log ae56aad2 (version anterior, `model_precise=1`): sin errores de shader ni de GL.
- (Al escribir esto) `z_float`/`z_quant` no existian en esta rama; desde 0.9.244 existen como opt-in. Entonces, los puntos blancos en bordes (visibles de nuevo) son el comportamiento base con Z16.

## Combinacion elegida por el usuario (2026-12-05)
- `model_precise=1` + `z_float=1` + `z_quant=0` (probada con 0.9.244): la combinacion "ganadora" segun el usuario (z-fight de la lampara resuelto por model_precise; z_float sin cuantizar quita ademas los puntos blancos de los bordes sin devolver el z-fight, que antes salia por el ruido de vertices).
- Los tres siguen en 0 / 0 / 1 (z_quant) por defecto = comportamiento 0.9.243. Decision de ponerlos por defecto: del usuario.

## 0.9.244 (rama optimizacion-zfloat): z_float de nuevo, sobre model_precise (2026-12-05)
- Motivo: `z_float` (con `z_quant=0`) quitaba los puntos blancos de los bordes pero exponia el ruido de vertices (z-fight peor). Con `model_precise=1` ese ruido ya no existe en los modelos 3D, asi que se reintenta SIN el resto de experimentos (z_exact, z_frac_bits, bias, orden).
- Implementacion minima por uniformes (`uZFloat`, `uZQuant`), sin #define: buffer GL_DEPTH_COMPONENT32F, GL_GEQUAL, borrado a 0, `gl_FragDepth = zs` (cercano mayor). Con z_float=0 z_quant=1 la salida es identica a la 0.9.243.
- Pruebas: (a) `model_precise=1 z_float=1 z_quant=1` (solo buffer float; no debe cambiar nada visible), (b) `model_precise=1 z_float=1 z_quant=0` (sin cuantizar): mirar la lampara de 3130 (z-fight) y los puntos blancos en bordes; (c) las mismas sin model_precise para ver que aporta cada una.

## Observacion del usuario (2026-12-05): la cuantizacion es la causa de los puntos blancos, no el float
- Con `model_precise=1 z_float=0 z_quant=0` (buffer de 24 bits normal, Z sin cuantizar a Z16) tampoco aparecen los puntos blancos de los bordes. Entonces `z_float` no hace falta para eso; lo que los producia era la cuantizacion Z16 (empates -> gana el dibujado despues).
- Opcion mas simple a considerar como defecto: `model_precise=1 z_quant=0` (sin buffer float ni GEQUAL). `z_float` aporta precision extra de lejos (~1e-5 vs ~0.004 unidades Z16 a w=1000); queda opt-in por si aparece z-fight lejano.
- Nota: el log 3fbbfe5a adjunto corresponde a la corrida con `z_float=1 z_quant=0` (sin errores, 33 ms/frame = 30 fps); la corrida con z_float=0 es observacion del usuario, sin log.

## Decals y cuantizacion (usuario, log 13c1f847, 2026-12-05)
- Con `z_quant=1` (Z16) un decal mal colocado en el modelo, unos centesimos DETRAS de la pared, se ve (empata en Z16 y gana el dibujado despues: es el "arreglo" de decals). Con `z_quant=0` queda oculto, que es el comportamiento "real" del modelo/juego (en DC tampoco se veria). No se ha visto ningun otro caso; se deja como esta (decision del usuario). Tenerlo presente si se pone `z_quant=0` por defecto: es el unico efecto conocido.


## Splat de sangre en sala 3130 (usuario, 2026-12-07) - ANALISIS INICIAL, sin cambios de codigo
- Escena: cinematica con Claire y la mano amarilla de Steve a la derecha. Un splat de sangre (decal/efecto) aparece CORTADO por el borde del panel de la puerta y con triangulos
  dentados en el corte. En DC (captura YouTube) se dibuja entero, en estrella, delante del panel. En el repo de aikatore: otro fallo (splat borroso y ancho, no cortado). Segun el usuario "siempre ha estado" en nuestro port.
- Lectura de la captura: el corte es una linea con dientes de sierra = la INTERSECCION del plano del splat con el plano del panel (parte del splat queda detras). Eso es test de profundidad, no UV.
- Mecanismo en el renderer (pc_renderer.c ~l.861): la GS siempre hace test GEQUAL; solo cambia ZMSK. Un decal con ABE no escribe Z pero SI se testea contra la pared.
  Con z_quant=1 (Z16) un decal a pocas centesimas detras empata y gana el dibujado despues; con z_quant=0 (INI actual del usuario) queda oculto (ver "Decals y cuantizacion").
- Hipotesis a separar (sin confirmar): (a) el splat esta ligeramente DETRAS del panel en los datos y z_quant=0/model_precise=1 lo recortan; (b) el splat es un quad inclinado que realmente cruza el panel
  (entonces en PS2 tambien se recortaria y DC lo dibuja distinto); (c) es un sprite/efecto cuyo Z viene de otro calculo (ver bhEff_* en effsub4.c).
- Pruebas pedidas (solo INI, sin compilar): misma escena con (1) z_quant=1, (2) model_precise=0, (3) ambos; mas una rafaga F8 en el momento del splat para localizar el draw (tex, Z, flags).
- CORRECCION (usuario, 2026-12-07): el splat NO esta sobre el panel; esta DETRAS DE UN CRISTAL (por eso en DC se ve mas oscuro: lo cubre el cristal). Defecto presente en nuestro repo desde siempre (antes de z_quant/model_precise).
  Las hipotesis (a)-(c) y las pruebas de INI de arriba quedan DESCARTADAS. Hipotesis vigente: el cristal (translucido) tiene fragmentos con alfa>=128 que escriben Z en la pasada opaca del OT (ALPHA_PASS_OPAQUE) y rechazan el splat
  que va detras, dando un corte dentado segun triangulos/textura del cristal. Falta confirmarlo con una rafaga F8: alfa de textura, blend, ZMSK, pasada y orden de dibujo del cristal frente al splat.
- Datos del F8 (log f0fe9e63, dos rafagas: renderer frames 4717 y 8653):
  * Splat = piezas en el OT con texturas 57 (256), 436 (128), 437 (64), 438 (32), tiras topo=0x5 de 3-20 vertices, alfa 128, dep=1/0 (test de Z, SIN escritura). Z (w) ~3.6-6 en la rafaga 1, ~9-10.7 en la 2.
  * CRISTAL = textura 399 (128x128), alfa 63.75 (0.5), topo=0x4, dep=1/0, en el OT: quads de pantalla completa en vertical (y 1808..2288) inclinados: w de 3.0 (derecha) a 11.5-18.9 (izquierda).
    Solo aparece en la rafaga 2 (la 1 no tiene tex 399 en el OT). Cubo del OT (ascendente = lejos->cerca): cristal lejano 740, splat 777-899, cristal cercano 1791 => el cristal se dibuja DESPUES del splat (oscurece), correcto.
  * La textura 434 (313 draws directos en ambas rafagas, Z escribible) NO es el splat: es geometria fija (probablemente Claire).
  * Aun sin explicar el recorte: el splat (dep=1/0) se testea contra el Z de lo opaco; en su zona izquierda hay draws directos (tex 59 etc., w<10.5) que escriben Z. Falta confirmar con la captura de la rafaga 2.
- RESOLUCION (usuario, 2026-12-07): el recorte/dientes del splat de la sala 3130 vienen MAL de origen en la PS2 real (probado en consola; la captura de YouTube que aporta tambien lo muestra).
  Es comportamiento fiel del original, no un bug del port. Se deja como esta, sin cambios de codigo. Las burst 0-7 (log f0fe9e63) muestran la secuencia: la sangre aparece en burst 6 y el recorte en burst 7.
  Nota: DC/GC (vertices float, sin redondeo GS) lo dibujan limpio; si algun dia se quiere, seria un arreglo opt-in en la linea de `model_precise`, pero no se toca ahora.

### Sala 3130: orden cristal/sangre (cierre, 0.9.272)
`ot_exact` (orden por Z exacta) no arreglo el salto y rompio el brillo de la farola; retirado. El salto viene de la `sz` propia del juego (ot_z) que cruza la del cristal; fiel a PS2, sin cambios.

### Sala 3130: salto cristal/sangre - CERRADO como fiel a PS2 (usuario, 2026-12-08)
Verificado por el usuario en PCSX2: la pieza salta igual entre frames. Causa: el clipper del juego parte el cristal en 7 poligonos (n=5,5,8,9,10,11,15; sz 2434-2998 en el log 9bbfd22e) y la sangre (sz 2826-2941) queda intercalada entre ellos; la camara mueve el sz de cada trozo unas unidades por frame y el orden cambia (burst 95->96: cristal n=11 2928.8 -> 2932.7 contra triangulos de sangre en 2926.7/2930.0/2935.0). Descartado: cubos de 16 (`ot_exact`, retirado en 0.9.272), reglas por textura, logica del OT (la clave es la del empaquetador original) y el clipper (validado 0 diferencias contra los micros). Sin cambios de codigo. Defectos sin cambios.
