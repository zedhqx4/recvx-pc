# Pendientes (2026-12-11, rama optimizacion, 0.9.295)

## Hecho
- limpieza-ps2 fusionada con optimizacion (fast-forward). CI de Windows: compila 223/223; solo falla el smoke-test, que falla igual en versiones validadas.
- `color_buffer_bits=16` y `present_dither=1` son el valor por defecto (0.9.295). RGBA8 si la GPU rechaza RGBA16F.

## En pausa (decision del usuario)
- Reemplazo de texturas (`tex_replace`, `units_si`): funciona, pero sin comprobacion de hash del original. Pendiente, requiere mas trabajo.
- Licencia GPL v2+ del shader NTSC: se evita por ahora (`present_ntsc` sigue apagado por defecto). Revisar antes de cualquier release.
- Probar otras salas con las reglas de sangre, cristal y halo: faltan muchos cuartos del juego por jugar.

## Codigo (acordado)
1. Purga del segundo grupo (~190 funciones sin llamadas, lista en ANALISIS_PURGA_PS2.md seccion 9). Rama propia, con CI antes de fusionar.
2. Limpiar las claves viejas del recvx.ini (solo siguen vivas `z_float` y `z_quant`).
3. Milestone nuevo cuando 1 y 2 esten hechos.

## Rendimiento y audio (por investigar)
- Timing interno 29.97 contra 30: ver si cambiarlo perjudica (videos, audio, vsync_lock). Sin decidir.
- ~90 frames lentos por escena y valor por defecto de `vsync_lock`.
- Subidas masivas de texturas (57 a 177 ms por frame): averiguar por que.
- Picos al abrir una sala o un video, ligados a los avisos `ran dry`. Falta que el log identifique la voz y el fin de sonido para separar fin normal de hambre real.

## Descartado
- Salto del pelo de Claire (el usuario no lo ve) y el escalonado del pasillo (resuelto con color 16 bits + dither).
