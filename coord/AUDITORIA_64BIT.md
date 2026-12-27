# Auditoria de 64 bits (2026-12-26)

Objetivo acordado: **32 y 64 bits conviven** (no se reemplaza uno por otro). macOS ya no ejecuta 32 bits, asi que el
de 64 bits es necesario para Mac y util para Linux/Windows. Se hace "bien" (cambiar los sitios), no con un parche global.

## Como se midio
`gcc 13 -m64 -fsyntax-only -Wpointer-to-int-cast -Wint-to-pointer-cast` sobre las 226 fuentes del backend GL, deduplicando
por archivo y linea (las cabeceras se repetian). Es un **minimo**: solo ve conversiones explicitas con distinto tamano.
La clasificacion es por el texto de la linea (aproximada). Sondeo: sintaxis solamente; no se ha compilado, enlazado ni
ejecutado nada en 64 bits. Medido sobre el arbol de la 0.9.352; los commits de arranque en Linux posteriores no estan
incluidos, asi que las cifras pueden haber cambiado un poco.

## Resultado: 522 sitios en 58 archivos (299 entero->puntero, 223 puntero->entero)

| # | Familia | Sitios | Donde | Riesgo |
|---|---------|-------:|-------|--------|
| 1a | Alineacion `((int)p + 63) & ~63` | 65 | `dread.c`, `bup_00.c`, `ranking.c`, `pwksub.c` | bajo, mecanico (`uintptr_t`) |
| 1b | Aritmetica de direcciones / resto | 190 | `system.c`, `ps2_NaTextureFunction.c`, `effect.c`, `ps2_sg_sd.c` | bajo a medio, mecanico |
| 2 | Ranuras `EXP0_I(n)` y desplazamientos fijos | 153 | `en03.c`, `en01sub.c`, `en05.c`, `en16.c` | medio, estructural (ver abajo) |
| 3 | Datos de archivo relocalizados en el sitio | 80 | `binfunc.c`, `door.c`, `map.c`, `adv.c` | **alto**, estructural (ver abajo) |
| 4 | libadxe (CRI) pasa direcciones como `Sint32` | 34 | `adx_fs.c`, `sj_rbf.c`, `adx_bau.c` | medio |

## Lo que el compilador NO detecta (lo peligroso)
El tamano de un puntero cambia de 4 a 8 bytes, y eso cambia la **disposicion** de toda estructura que lo contiene.
Eso compila sin ninguna advertencia y falla en silencio.

- **Campos de puntero en estructuras que vienen de archivo** (familia 3). Los cargadores leen el archivo (formato PS2,
  punteros de 4 bytes) y le suman la direccion base a cada campo *en el sitio*, p. ej. `binfunc.c:45`:
  `objP->child = (void*)((int)objP->child + (int)bin_datP);`. En 64 bits `NJS_CNK_OBJECT` mide mas que en el archivo y los
  campos ya no coinciden. Hay **423 campos de puntero** declarados en las cabeceras del juego (cota superior: no todos
  se cargan de archivo). Habra que convertir el archivo a una copia de 64 bits al cargarlo (un paso de reubicacion que
  lea el diseno de 32 bits y escriba el de 64), o declarar esos campos como desplazamientos de 32 bits.
- **Ranuras `EXP0_I(n)`** (familia 2): `epw->exp0` es un bloque de bytes al que el juego accede por desplazamiento fijo,
  con ranuras de 4 bytes. Hay **2 356 usos**; los que guardan un puntero en la ranura (p. ej. `(ATR_WORK*)EXP0_I(96)`)
  pisarian la ranura vecina en 64 bits. Los usos con enteros o `float` no cambian. Solucion prevista: macros tipadas
  `EXP0_PTR(T, n)` que guarden un identificador de 32 bits en la ranura (tabla de punteros) y dejen todos los
  desplazamientos intactos.
- **Desplazamientos fijos `(char*)x + 0xNN`**: 14 sitios (`en06.c` 8, `en01.c` 4). Suponen el tamano de la estructura.
- **Formatos de guardado**: si alguna estructura que se graba en la tarjeta de memoria contiene punteros, el formato
  cambiaria. NO auditado todavia; hay que revisarlo antes de tocar nada de `mc`.
- `sizeof(int|long|void*|char*)` explicito: 3 sitios.

## `long`
`pc_prefix.h` hace `#define long long long` porque el juego espera el `long` de 64 bits de la EE. En Linux/macOS de 64
bits `long` ya mide 64 bits y la macro **sobra** (ademas rompe las cabeceras del sistema: 192 de los errores del sondeo).
En Windows de 64 bits (LLP64) `long` mide 32 y la macro se mantiene. Hay que condicionarla (`__LP64__`).

## Correccion de una estimacion anterior
Dije que dejar toda la memoria del juego en los primeros 4 GB (arena baja) seria "rapido". Eso solo evita el truncado
en las conversiones (familias 1, 4 y parte de la 3). **No arregla** la disposicion de las estructuras (campos de
puntero de 8 bytes, ranuras EXP), que es el nucleo del trabajo. Se descarta como solucion global.

## Estrategia propuesta
1. **Red de seguridad para 32 bits**: los objetos de 32 bits salen identicos byte a byte entre compilaciones
   (comprobado con `binfunc.c`). Una herramienta que guarde el hash de cada `.o` antes de empezar y lo compare despues
   permite demostrar que un cambio de 64 bits no altera el codigo de 32 bits (las macros nuevas deben expandirse igual
   que el codigo actual cuando `sizeof(void*) == 4`).
2. Familias 1 y 4 (mecanicas): `uintptr_t` y tipos de identificador.
3. Familia 2: `EXP0_PTR` y tabla de punteros.
4. Familia 3: reubicacion al cargar, tipo por tipo, empezando por `binfunc.c` (`NJS_CNK_OBJECT`).
5. Auditar los formatos de guardado.
6. Condicionar `#define long`. Primer arranque de 64 bits solo con el backend GL.
No se toca el comportamiento de 32 bits: cualquier diferencia en la red de seguridad se revisa a mano.
