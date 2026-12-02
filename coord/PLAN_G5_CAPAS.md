# PLAN G5 — Retirada de capas de emulacion GIF/GS (preparado 2026-12-02, SIN ejecutar)

Base verificada: rama `optimizacion`, HEAD `7d60eb98` (0.9.231). Fuente: informe G4 de GPT (`origin/optimizacion-gpt:coord/reports/G4.md`, escrito sobre 0.9.192)
contrastado con el arbol ACTUAL. Regla: un commit por paso, revertible; el usuario valida por log/juego antes del siguiente; sin commit sin su autorizacion.

## 0. Lo que G4 proponia y YA ESTA HECHO (no repetir)
| G4 | Estado actual (comprobado con git grep) |
|---|---|
| Paso 1 descriptor PRIM tipado | HECHO: `pc/include/pc_prim.h` (`PC_PRIM_*`, 114 usos), `PC_GIF_PRIM_*` = 0 usos, harness `pc/tools/test_prim_desc.c` |
| Paso 3 ALPHA tipado | HECHO: `PcBlendEquation` (16 usos), `pcRendererSetGsAlpha*` = 0 usos, harness `pc/tools/test_blend_equation.c` |
| Paso 5 tails muertos tras `return` PC | HECHO: `SCE_GIF_*`/`SCE_GS_*` bajan de 946 apariciones (0.9.192) a 19 lineas (todas en `types.h` y comentarios/tests); `sceDma*` = 0; `WORKBASE`, `loadImage`, `SyncPath` casi sin usos |
| Paso 6 (parcial) texturas/OT antiguos | HECHO en gran parte: `PS2_swap`, `Ps2EnsureTextureImage`, `Send_Tim2_dataExClutOnly` = 0 apariciones; `ps2_loadtim2.c` 143 lineas |
=> El "paso 3 de G3" y los ~5 300 lineas de codigo muerto estan en su mayor parte consumidos. Lo que queda es residual (seccion 1) y capas de otro tipo (seccion 2).

## 1. Residuo GIF/GS por retirar (ordenado de menor a mayor riesgo)
1. **HECHO en 0.9.232** - **`GIF_REGLIST_1..16` + `PP_NARG`/`CAT` en `include/ps2/veronica/prog/types.h` (~170 lineas, lineas ~2419-2590)**: 0 usuarios (los 18 hallazgos son las propias definiciones). Comprobar `git grep -nw 'GIF_REGLIST\|PP_NARG\|CAT'` antes; borrar PP_NARG/CAT solo si nadie mas los usa. Riesgo: nulo si el grep da solo definiciones.
2. **HECHO en 0.9.234** - **`PcPrim3D` -> `PcPrim3DMode`** (`ps2_dummy.c:840`, 5 inicializadores posicionales en 1342, 1386, 1437, 1449, 1880): campos con nombre (C89: asignacion tras declarar). Mismo comportamiento: floating_color, shadow_mask, ot, ot_z. Prueba: `check_defs.py HEAD`, revision de los 5 sitios; no cambia render.
3. **HECHO en 0.9.233** - **Comentarios y etiquetas obsoletas**: referencias a `Ps2BindTextureState`, `LoadToVram`, `Send_Tim2_dataEx` en `pc_texture.c:416,789`, `pc_renderer.c:1873`, `ps2_dummy.c:1458,1536,1893`, y la etiqueta del log de perfil en `game.c:413`. Solo texto.
4. **Movie `setImageTag`** (`ps2_sfd_mw.c:118` llama con `test_tag`; define `pc_movie.c:207`; prototipo en `ps2_MovieFunc.h:29`): G4 lo marco DUDOSO. Verificar que `mwPlyExecServer` sigue siendo el callback de actualizacion de fotograma; si si, renombrar a una API neutra (`pcMovieUpdateFrame`) y quitar `test_tag`/`voBuf` residuales. Requiere prueba de video por el usuario (intro y FMV).
5. **`sceGsTex0/sceGsTex1` en `types.h:1558,1559,1599,1600`** (cabeceras TIM2; definidos en `pc/include/sce_pc.h:38,43`): el layout debe conservarse (offsets 0x18/0x20, 0x98/0xA0). Opcional: sustituir por `u_long64_t GsTex0` + comentario. Baja prioridad.
6. Verificar con grep global que ya no hay `ps2_loadtim2.c`/`sub1.c` helpers huerfanos: `Ps2DrawOTagSub` (1 aparicion = solo comentario), `LoadToVram` (1 = comentario), `Ps2BindTextureState` (4 = comentarios).

## 2. Capas que NO son GS pero siguen siendo "emulacion PS2" (decidir con el usuario; ninguna es urgente)
| Capa | Tamano | Nota |
|---|---|---|
| `sceVu0*` / `u_long128` (math VU0 como tipos) | 137 y 77 usos | El usuario ya rechazo el renombrado cosmetico (hecho: VU0 nativo en C). Solo tocar si se migra a otro tipo de vector. |
| `sceCd*`, `sceMc*`, `sceSif*`, `scePad*`, `sceMpeg` | cientos | Shims de disco/memory card/IOP/pad: otro hito ("plataforma"), no GS. |
| `Ps2_DRAW_TMP` + `VU1_PRIM_BUF` (`ps2_Vu1Strip.c`, 14 usos) | 1 archivo | Buffer de strips con formato de VU1; candidato a estructura nativa de strip (continuacion de la nativizacion VU1). |
| Prefijo `Ps2*` (220 llamadas) y `PS2_*` (247) | cosmetico | Renombrar solo con una API destino clara. |
| Estados semanticos G4 paso 4 (`PcScissorRect`, `PcDepthMode`, `PcFogState`, `PcRenderTargetRect`, `PcTextureSamplerState`) | ver G4 s.5.2-5.3 | Ya hay `pc_scissor.h`; evaluar si merece estructuras o basta la API actual. |

## 3. Medicion antes de borrar mas "codigo muerto" (HERRAMIENTA LISTA en 0.9.235: `pc/tools/unreachable.py`, workflow `unreachable-report.yml`)
No hay una cifra actual de codigo inalcanzable. Metodo propuesto (sin ejecutar nada): (a) activar `/w44702` (C4702, codigo inalcanzable) en la CI y recoger la lista de avisos; (b) `git grep -nE 'return;' -A3` en las funciones `Ps2*`/`nj*` del renderer para localizar tails tras `return`; (c) comparar contra G4 s.7. Cualquier borrado respeta lo anterior al `return` (G4 s.7 "No mezclar con codigo vivo").

## 4. Pruebas y reglas por paso
- Antes de cada paso: `git status`, `python3 pc/tools/check_defs.py HEAD` despues del cambio (definiciones desaparecidas = solo las intencionadas), balance de llaves/parentesis, `git grep -nw` del simbolo en `src pc include`.
- Recordar: `pc_prefix.h` redefine `long`; no escribir `long long` fuera de `NATIVE_LONG` (`pc/tools/common.py`); no redeclarar `pcLog`; C89 (declaraciones al inicio del bloque).
- Compilacion real solo por CI de Windows del usuario; cada paso termina con version nueva en `pc/res/version.h`, nota en `claude_notes.md` y prueba corta del usuario (menus, 3D, sombras, video si se toca movie).
- Orden recomendado: 1 -> 3 -> 2 -> (medicion s.3) -> 6 -> 4 -> 5. Los pasos 1 y 3 no cambian codigo ejecutable.
- Asistente GPT (`optimizacion-gpt`): puede encargarse del paso 1 y de la medicion s.3 con el mismo formato de informe en `coord/reports/G5.md`.

## 5. RESULTADO de la medicion C4702 (CI run 46879592729, 0.9.235, 2026-12-02)
34 lineas en 7 archivos, 0 fuentes sin compilar. Cada linea = inicio de un tramo inalcanzable (el tamano del tramo NO esta medido):
| Archivo | Lineas marcadas |
|---|---|
| `ps2_SaveScreen.c` | 15 (466 832 1740 1761 1766 1768 1779 1782 1784 1793 1795 1807 1819 1821 1829) |
| `ps2_LoadScreen.c` | 14 (357 1040 1061 1066 1068 1079 1082 1084 1093 1095 1107 1119 1121 1129) |
| `en01.c` 4860, `en09.c` 2575, `ps2_NaTextureFunction.c` 805, `ps2_SystemLoadScreen.c` 451, `ps2_SystemSaveScreen.c` 527 | 1 cada uno |
Lectura: las marcas de Load/SaveScreen son stubs de memory card con `return;` al inicio (p.ej. `SetDispLoadSelectMessage`, `CheckDispLoadMemoryCard`): el cuerpo original queda detras del `return`. Es el patron "colas tras return PC" de G4 s.7; el resto del arbol ya esta limpio (no hay mas tramos que el compilador pueda probar inalcanzables).
Limites: C4702 no ve codigo detras de condiciones en tiempo de ejecucion (`if (0)`-style por flags) ni funciones sin llamadores. Para eso: grep de funciones sin referencias (siguiente paso opcional).
Decision pendiente del usuario: borrar los cuerpos tras `return;` en esas pantallas (referencia de decompilacion perdida; sin efecto en el juego) o dejarlos como documentacion del original.

## 6. CIERRE G5 (2026-12-02)
Hechos: pasos 1, 2, 3 (0.9.232-0.9.234, verificados por el usuario), medicion C4702 (0.9.235) y retirada de restos sin referencias (0.9.236).
DECIDIDO DEJAR (no volver a plantear salvo migracion de API):
- Cuerpos tras `return;` en pantallas de memory card (documentacion del original).
- `setImageTag` (`pc_movie.c`) y `test_tag`: ya es subida nativa a OpenGL; solo el nombre y 2 parametros ignorados son residuo de PS2 (~22 KB estaticos). Renombrar a `pcMovieUploadFrame(void)` cuando se migre el renderer.
- `sceGsTex0/1` en cabeceras TIM2: el layout debe conservarse; el cambio seria solo de nombre.
- Shims `sceSif*`/`sceFs*` de `pc_iop.c`, `ADXT_Entry*`, `pcWritePng`, `pcOsLogStack`.
