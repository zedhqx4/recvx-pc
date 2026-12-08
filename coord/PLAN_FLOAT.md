# Estado histórico: experimento Dreamcast-float (superado por PLAN_GAMECUBE.md)

> Este documento describe la primera hipótesis de la rama. La dirección activa de `milestone/0.9.267-float` es ahora el experimento GameCube GX-like documentado en [PLAN_GAMECUBE.md](PLAN_GAMECUBE.md). Los datos Dreamcast siguen como investigación comparativa, pero ya no definen el objetivo de la rama.

Rama de trabajo: `milestone/0.9.267-float`  
Base inmutable: `milestone/0.9.267` (`f0757bf7d333a7cc9b83992588faa92dbadcd68d`)

## Objetivo

Reproducir la ruta geometrica de Dreamcast en lugar de reproducir por defecto las limitaciones de rasterizacion de la GS de PS2. La regla es por operacion: retirar un redondeo/clamp solo cuando la ruta Dreamcast no lo haga; conservarlo si tambien existe en DC. No reemplazar la matematica original del juego por aproximaciones arbitrarias.

El primer objetivo de validacion es el z-fighting de la lampara de la sala 3130 (`rdmobj07`): sus caras son coplanares en el modelo, pero la ruta PS2/GS les puede asignar planos de profundidad ligeramente distintos.

## Hechos confirmados / evidencia

### 1. Entrada de vertices Dreamcast

El formato TA/PVR documentado por KallistiOS define `pvr_vertex_t.x`, `.y` y `.z` como `float`. La investigacion del formato TA de PowerVR2 tambien describe la posicion como tres floats IEEE-754 de 32 bits. Por tanto, no hay evidencia de que la aplicacion Dreamcast empaquete X/Y en el formato PS2 GS 12.4 antes de enviar cada vertice.

- KallistiOS: https://kos-docs.dreamcast.wiki/structpvr__vertex__t.html
- Cabecera PVR: https://github.com/KallistiOS/KallistiOS/blob/master/kernel/arch/dreamcast/include/dc/pvr.h
- Analisis del TA/PVR2: https://www.portthepast.com/reforge/research/dreamcast/

Esto no demuestra que el rasterizador interno del PVR nunca cuantice coordenadas subpixel. Solo confirma que la interfaz de vertices acepta floats y no impone el empaquetado 12.4 de GS.

### 2. PS2: discrepancia XY/Z medida

En la ruta PC original, `pcSubmitStrip3D` entrega los registros de la VU1 al shader. El shader simulaba:
- XY convertido a punto fijo 12.4 (1/16 de pixel).
- Z de vertice convertido a entero GS.
- Z de fragmento cuantizado a Z16.

En la sala 3130, el modelo de la lampara (`rdmobj07`) tiene caras coplanares, pero el volcado encontro residuos de aproximadamente +-0.018 Z16 en la cara grande y +-0.1..0.2 Z16 entre piezas pequenas. La pendiente medida era ~5.8 Z16 por pixel. La explicacion mas consistente es que la GS redondea XY pero conserva el Z calculado antes de ese redondeo; asi, los triangulos que deberian ser coplanares reciben planos ligeramente distintos.

La prueba `model_precise=1` ya fue validada en el trabajo anterior: elimina el z-fighting conocido de la lampara y mantiene las texturas. Ver `coord/PLAN_ZFIGHT.md` en la rama `optimizacion`.

### 3. Profundidad PVR y SH-4

El flujo PVR recibe Z en float; el formato de vertice y la documentacion de la ruta PVR usan Z como profundidad inversa (1/W). Esta rama comienza con un depth target float32 invertido y sin cuantizacion Z16 adicional, manteniendo una transformacion monotona de Q al rango de profundidad de OpenGL.

La precision exacta usada internamente por el comparador/HSR del PVR2 no esta establecida por las fuentes consultadas. Existe documentacion de la arquitectura PowerVR que describe entrada Z en floats con mantisa de 24 bits y comparadores internos potencialmente de menor precision; no debemos concluir que el PVR2 use un depth buffer float32 completo solo por la interfaz TA. Esta implementacion es una primera aproximacion de trabajo y debe medirse contra DC/GC.

Para la FPU del SH-4, el valor inicial documentado de FPSCR es `0x00040001`: RM=01 (round toward zero) y DN=1 (denormals to zero). Esto coincide con el modo que el port usa en `pcVuRoundEnter` para emular EE/VU. No se cambiara globalmente a round-to-nearest sin encontrar evidencia de que el juego/Katana modifica FPSCR o de que la secuencia de instrucciones Dreamcast redondea de forma diferente.

- SH-4 Software Manual, FPSCR y modos RM: https://www.renesas.com/en/document/mas/sh-4-software-manual?language=en
- PowerVR ISP depth-range precision (referencia general de arquitectura, no prueba especifica del PVR2 de Dreamcast): https://patents.google.com/patent/US9922450B2/en

## Primer cambio en esta rama (prototipo DC-float)

En `pc/src/pc_renderer.c` se cambian solo los valores predeterminados de los controles existentes:

| INI | Default PS2/milestone | Default en esta rama | Efecto |
|---|---:|---:|---|
| `model_precise` | 0 | 1 | No cuantizar XY a 1/16 ni truncar Z del vertice en modos 3/4 |
| `z_float` | 0 | 1 | Usar depth target float32 invertido |
| `z_quant` | 1 | 0 | No volver a cuantizar la profundidad de fragmento a Z16 |

Los tres valores siguen siendo configurables en `recvx.ini` para hacer A/B. El cambio no altera `pcVuRoundEnter`, la proyeccion, el near/far del juego, el algoritmo de clipping, la organizacion del OT, ni las reglas de alpha/blending.

Esta es la primera base de prueba, no la afirmacion de que el PVR2 use exactamente el mismo formato interno que GL_DEPTH_COMPONENT32F.

## Clasificacion pendiente

| Operacion | PS2 / implementacion actual | Dreamcast conocido | Estado |
|---|---|---|---|
| XY de vertice | GS 12.4, truncado a 1/16 px | TA recibe float32 | Retirado en el primer cambio |
| Z de vertice | Q convertido a GS Z y truncado | TA recibe Z float; PVR usa profundidad inversa | Conversion GS aun presente como mapeo monotono; revisar |
| Z de fragmento | Z16 GS | Comparador HSR interno PVR; precision exacta pendiente | Z16 extra desactivado; validar precision |
| Rounding de FPU | EE/VU truncation-to-zero + denormals a cero | SH-4 reset: round-to-zero + DN=1 | Mantener por ahora |
| Near/far | Clip planes configurados por el juego | DC usa `njClipZ(-2,-20000)` en init | Mantener; comparar implementacion |
| Clip XY / ADC / scissor | Historico VU/GS y scissor emulado | PVR TA tiene user-clip y clipping hardware | Pendiente de inspeccionar; no retirar aun |
| Orden de transparencia | OT PS2 y reglas GS | PVR dispone de listas opaque/translucent/punch-through | No mezclar con el trabajo de Z-fighting opaco |

## Protocolo de validacion

1. Compilar esta rama y confirmar en el log `model_precise=1 z_float=1 z_quant=0`.
2. Revisar la lampara de la sala 3130: caras coplanares, rejilla, pared y cambios de angulo/distancia.
3. Revisar otras salas con geometria coplanar, decals, objetos transparentes y sombras. Especialmente observar efectos que dependian de empates Z16.
4. Comparar con capturas de la version DC/GC cuando existan, no solo con el resultado visual "mas limpio".
5. Si hay regresiones, aislar los tres controles individualmente; no compensar con bias global ni reordenamiento de draws.

## Proximos pasos

1. Confirmar el resultado del prototipo float con el usuario.
2. Establecer el valor y la curva exactos de Z usados por Katana/PVR en esta version de CV:X, incluyendo near/far y depth compare.
3. Comparar el clipping VU/GS con el user clip y el clipping del TA/PVR.
4. Comparar las secuencias de transformacion: las instrucciones SH-4 (incluido FTRV) pueden redondear resultados intermedios de forma distinta a la secuencia EE/VU; comprobarlo antes de cambiar el modo de redondeo.
5. Mantener fuera de alcance cualquier cambio de OT/transparencias hasta cerrar geometria opaca y profundidad.

## Regla de seguridad del experimento

Todo el trabajo de este documento y sus cambios de codigo se limita a `milestone/0.9.267-float`. No mover ni modificar `pc-port`, `milestone/0.9.267` ni `optimizacion`.
