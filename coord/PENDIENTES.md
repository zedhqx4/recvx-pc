# Pendientes (2026-12-11, rama limpieza-ps2, 0.9.294)

## A. Necesita tu prueba o tu decision
1. **Fusionar `limpieza-ps2` con `optimizacion`.** Una sesion de 44 min (28 salas, 3 videos) sin fallos; falta decidir si se juega mas.
2. **Build de Windows (CI) de 0.9.286 a 0.9.294.** No hay ejecucion para esas versiones (el workflow no escucha `optimizacion` ni `limpieza-ps2`; solo disparo manual). Todo lo hecho desde 0.9.286 se probo compilando en tu maquina.
3. **Reemplazo de texturas (`tex_replace`, `units_si`).** La correccion del filtro 2D para texturas HD (0.9.291) y la ruta `textures/` junto al exe no estan confirmadas por ti.
4. **Valores por defecto:** `color_buffer_bits=16` y `present_dither=1` (hoy apagados).
5. **Licencia del shader NTSC** (GPL v2+) frente al repo (MIT) antes de publicar un release.
6. **Probar otras salas** con las reglas de sangre/cristal/halo (`ot_back`), por si afectan fuera de 3130 y de la farola.

## B. Codigo
1. Purga del segundo grupo: ~190 funciones sin llamadas en el juego y en `libadxe` (lista en `coord/ANALISIS_PURGA_PS2.md`, seccion 9). Necesita el CI de A2 antes.
2. Limpiar tu `recvx.ini`: quedan claves que ya no se leen (`ot_back_mode`, `shadow_mode`, `depth_near`, `depth_view_gc`, `cpu_depth_precise`, `depth_noclamp`, `ot_exact`, `gc_pipeline`, `depth_from_q`, `z_exact`, ...). Solo siguen `z_float` y `z_quant`.
3. Milestone nuevo cuando A1 y A2 esten hechos.

## C. Rendimiento y audio (sin diagnostico cerrado)
1. Unos 90 frames lentos por escena en el log largo; `vsync_lock` como valor por defecto en Windows.
2. Subidas masivas de texturas: 57 a 177 ms por frame.
3. Picos al abrir una sala o un video (58 a 105 ms) y avisos `ran dry` del audio: ver abajo.
   - 28 de 43 informes con un pico >45 ms traen avisos de audio (65%); 86 de 485 sin pico (18%).
   - El contador cuenta una vez cuando un sonido termina, asi que una parte es normal.
   - Pendiente: marcar en el log que voz es cada una y cuando termina un sonido, para separar fin normal de hambre real.

## D. Descartado o sin seguimiento
- Salto del pelo de Claire contra el cuadrado `aee2ac...` (no lo ves).
- Escalonado en el pasillo oscuro: resuelto (`color_buffer_bits=16`).
