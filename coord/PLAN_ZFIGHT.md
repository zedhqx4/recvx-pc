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
