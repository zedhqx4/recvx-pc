# Experimento de pipeline GameCube GX-like

Rama: `milestone/0.9.267-float`  
Base estable preservada: `milestone/0.9.267`  
Objetivo de referencia: la versión GameCube de Resident Evil: Code: Veronica X.

## Objetivo del experimento

La versión GC es la referencia visual elegida para esta rama. El objetivo inmediato no es convertir todo el port a GameCube ni afirmar que el hardware GX está reproducido exactamente. Es sustituir el modelo de profundidad heredado de la GS de PS2 por una proyección y un buffer de profundidad del tipo utilizado por el modo EFB GameCube sin antialiasing, para comprobar si desaparecen los artefactos de profundidad como el z-fighting de la lámpara de la sala 3130.

La rama es experimental y desechable. La ruta anterior queda disponible para A/B mediante `gc_pipeline=0`.

## Diferencias entre las tres plataformas

### PlayStation 2

- El Emotion Engine contiene VU0/VU1 programables. En el juego, las rutinas de geometría transforman, iluminan, proyectan y preparan tiras antes de enviarlas a la GS.
- La GS es un rasterizador/pixel engine fijo. Recibe coordenadas empaquetadas y parámetros de primitivas; no ejecuta la transformación general de modelos como una GPU moderna.
- La ruta que emula el port reproduce características de la GS: XY de pantalla 12.4, profundidad derivada de Q mediante `Ps2_zbuff_a/b`, límites de Z y ordenamiento OT.
- En el renderer PC, la cuantización de profundidad Z16 se había reproducido explícitamente para mantener el comportamiento PS2.

### Dreamcast

- El SH-4/Ninja prepara los vértices y los entrega al Tile Accelerator del PowerVR2.
- El TA clasifica primitivas por tiles; el ISP hace hidden-surface removal y pruebas de profundidad antes del texturizado del TSP.
- La estructura de vértice del TA expone X/Y/Z como floats. Eso no demuestra que la precisión interna del comparador de profundidad sea FP32.
- Dreamcast es arquitectónicamente muy distinto de la GS, pero dejó de ser la referencia principal de esta rama al elegir la versión GameCube como objetivo visual.

### GameCube

- La GPU Flipper contiene una unidad XF para operaciones de vértices, transformación y clipping; el Pixel Engine se encarga de las pruebas de Z, blending y salida al EFB.
- En modo no-AA, la documentación técnica describe color de 24 bits y Z de 24 bits en el EFB.
- En el modo AA, se usan tres submuestras por píxel y la precisión de Z se reduce a 16 bits flotantes. El experimento inicial usa el modo no-AA D24.
- La inicialización reconstruida de Code: Veronica X configura `njSetAspect(1.174f, 1.0f)` y `njClipZ(-2.0f, -20000.0f)`.
- El código de inicialización de Ninja/GX que selecciona el formato EFB real no está reconstruido en el decompilado. D24 no-AA es, por tanto, la hipótesis de partida basada en el modo documentado, no una afirmación de que el juego haya sido observado seleccionándolo.

## Qué hace ahora el código de esta rama

Con `gc_pipeline=1` (default):

1. Usa `GL_DEPTH_COMPONENT24`, aproximación al EFB D24 no-AA.
2. Usa profundidad convencional: cercano = 0, lejano = 1, `GL_LEQUAL` y clear depth = 1.
3. Para rutas de geometría que llegan con `Q=1/z`, calcula la profundidad proyectada con los planos GC:
   `depth = far/(far-near) - (far*near/(far-near))*Q`.
4. Usa near = 2 y far = 20000, los valores de `njClipZ` de la inicialización GC.
5. Mantiene `model_precise=1` como default: no vuelve a cuantizar XY a 1/16 de píxel ni Z a los enteros de la GS antes de esta proyección.
6. Conserva los filtros ADC, kicks y polígonos scissor originales de VU1/PS2. Se intentó delegar todo el clipping al clipper de OpenGL, pero alteró la geometría (entre otros efectos, el splat podía quedar delante del cristal) y se retiró esa modificación.
7. Las rutas raw de geometría `screen_space=3/4` calculan Z desde Q sin saturarla antes del clipping; los valores fuera del near/far deben ser recortados por el clipper, no aplastados sobre los planos. La ruta CPU de sprites `screen_space=2` conserva la Z de vértice preparada por el juego (Z del segundo vértice para todo el sprite) y usa Q solo para las UV.
8. Los helpers de profundidad usados por prioridades 2D aplican también near/far 2/20000. Para sprites CPU que todavía entregan Z de GS, se pasa además el Q original sin cuantizar y se usa exactamente la misma curva GC que el 3D crudo; el modo legacy sigue usando el Z empaquetado.

Con `gc_pipeline=0`, se conserva la ruta experimental anterior: profundidad float32 invertida cuando `z_float=1`, junto con la opción de cuantización de fragmento Z16 mediante `z_quant`.

## Qué NO se ha convertido todavía

- La transformación de vértices todavía llega desde la ruta PS2/VU1 del port. No se ha reemplazado por la ejecución GX XF del juego.
- El cálculo de transformación/proyección previo sigue siendo el de la ruta PS2/VU1. Se conservan a propósito sus decisiones ADC/scissor y kicks para no cambiar la geometría y el comportamiento de decals/sombras durante el experimento de profundidad.
- Las operaciones de color, texturas, alpha test, blending, niebla y orden de primitivas todavía siguen en gran medida el modelo PS2/GS emulado.
- No se ha recuperado si el juego selecciona RGB8_Z24 o RGBA6_Z24, qué configuración de Z compression usa, ni qué estado de Z compara GX para cada pasada.
- No se está emulando el modo EFB AA de tres submuestras ni su Z16 flotante.
- El depth buffer OpenGL D24 tiene la misma anchura nominal que el EFB no-AA, pero no garantiza que la distribución interna de bits, compresión, clipping y empates coincidan con Flipper.
- El clipping del juego sigue siendo el de VU1/PS2. El clipper de GL actúa como límite final, pero no pretendemos todavía reproducir el XF de GameCube.

Este cambio es deliberadamente un experimento de profundidad. No debe describirse como una implementación completa de GameCube.

## Prueba visual

1. Compilar esta rama y verificar en el log: `gc_pipeline=1`, `model_precise=1`.
2. Inspeccionar la lámpara `rdmobj07` en la sala 3130 desde varios ángulos y distancias.
3. Revisar paredes/caras coplanares, decals, objetos cercanos al plano near, transparencias y sombras.
4. Comparar con la versión GC usando la misma resolución/aspecto cuando sea posible.
5. Ejecutar A/B con `gc_pipeline=0` para comparar la ruta anterior.
6. No compensar resultados con bias global de Z ni cambios arbitrarios al orden de dibujo; primero aislar qué comportamiento de profundidad cambió.
7. Comprobar específicamente el splat tras el cristal y los volúmenes de sombra: el modo de profundidad debe mantener sus oclusiones y la composición de máscara.

## Fuentes técnicas consultadas

- Nintendo, *GameCube Architecture*: XF, clipping, Pixel Engine, EFB y reducción de precisión Z durante AA.
- `fmil95/recvx-gc-decomp`: `src/ngc/veronica/prog/main.c`, inicialización de aspecto y planos near/far.
- `fmil95/recv-dc-decomp` y KallistiOS: comparación de la entrada de vértices y organización TA/ISP/TSP de Dreamcast.
- Código del port: `ps2_NaView.c`, `ps2_NaDraw2D.c`, `ps2_Vu1Strip.c`, `ps2_dummy.c` y `pc/src/pc_renderer.c`.

