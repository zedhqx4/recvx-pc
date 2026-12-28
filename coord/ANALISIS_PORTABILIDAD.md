# Analisis de portabilidad del codigo del juego (2026-12-27)

Objetivo: que el mismo codigo se comporte igual con gcc, MSVC, clang, 32 y 64 bits, x86 y ARM. Este documento es el resultado de
un analisis estatico. No se ejecuto el juego: lo que dice "probado" se probo con programas de prueba aparte, y lo demas es lectura
de avisos del compilador.

## 1. Como se midio

| Vista | Comando base | Para que sirve |
|---|---|---|
| gcc 13, `-m32 -O2`, sin `-w` | el del Makefile | avisos de comportamiento indefinido que ve el compilador real de Linux |
| clang 18, `--target=i386-linux-gnu -m32`, `-fsyntax-only` | mismas banderas | segunda opinion con otros diagnosticos (secuencia, `fabsf` sobre enteros, truncamientos) |
| clang 18, `--target=aarch64-linux-gnu`, `-fsyntax-only` | sin SSE | proxy de 64 bits y de ARM (Mac Apple Silicon, Android, Raspberry Pi) |

Los 195 archivos de `src/` pasaron por las tres. Limites: no hay MSVC aqui, `-fsyntax-only` no detecta nada que dependa de optimizar,
y los avisos de clang cuentan una vez por cada expansion de macro (por eso 1074 conversiones entero-a-puntero frente a los 299 sitios
unicos de `AUDITORIA_64BIT.md`).

## 2. Hallazgos por familia

### A. Conversiones float a entero (ya causo un fallo)
`(unsigned int)` de un float negativo es indefinido. gcc `-O2` lo resuelve a 0 cuando ve la constante; x86 en ejecucion y MSVC dan el
patron de bits del negativo; ARM satura a 0. Corregido en 0.9.356 para los 10 sitios de `adv.c` (menu de titulo). Un barrido de
"variable float con asignacion de constante negativa, luego conversion a sin signo" no encontro mas. No cubre negativos que no
pasen por una constante. Pendiente: pasada con UBSan `-fsanitize=float-cast-overflow` para listar los sitios reales.

### B. Modificaciones sin secuencia (clang 29, gcc 39)
`x = ++x % 128`, `*p = 32768 + *p++`, etc. Los de `Motion.c` eran un fallo real y se arreglaron en 0.9.354. Pendientes:
`ps2_snddrv.c` (20 sitios, indices `sque_w_idx` y `r_idx` de la cola de sonido), `en21.c` (3, `mtx12..14`), `ps2_NaTextureFunction.c` (2),
`playpch.c` (2), y uno en cada uno de `effsub0.c`, `en11.c`, `face_bh.c`, `sdfunc.c`.
Probado: `idx = ++idx % 128` da el resultado correcto en gcc y clang a `-O0` y `-O2` (300 vueltas, 0 desviaciones), asi que la cola de
sonido no se ve afectada hoy, pero sigue siendo indefinido y corregirlo es trivial (`idx = (idx + 1) % 128`).

### C. Valores sin inicializar
gcc: 131 "may be used uninitialized" en total; en graficos/efectos/texturas quedan 23. clang: 20 "sometimes uninitialized" y 5 "uninitialized".
Es la familia del fallo de la cabecera TIM2 con basura (commit `8006482`): el resultado depende de lo que haya en la pila, que cambia
con el compilador. Pendiente: revisar uno por uno, empezando por los de `effsub1.c` (`argb`, `ct`, `r`, `spd`) y `effsub5.c` (`pInfo`).

### D. Accesos fuera de rango (clang 10, gcc 22)
`en09.c:7465-7474` indexa un `Float[3]` con 13, 26 y 39 (acceso al registro por desplazamientos fijos). Depende de como el compilador
distribuya los campos. Mismo tipo que lo corregido en `njplus.c` (0.9.354).

### E. `fabsf` aplicado a enteros (6) y constantes truncadas (9)
`adv.c:3266,3296` y `player.c:1980,1984,4506,4510` llaman a `fabsf` con un argumento entero. Constantes de 64 bits que se truncan a
32: `en09.c:5430-5432`, `zonzon.c:485,491,626`, `en15.c:3720`; y `ps2_NinjaCnk.c:189,196` (un float 1.4012985 asignado a `unsigned int`
queda en 1). Son candidatas a error de decompilacion: ninguna de ellas se ha mirado todavia en el contexto del juego.

### F. `char` como indice (342) y desbordamiento de enteros (153)
`char` tiene signo en x86 y no lo tiene en ARM: `tabla[c]` con `c` negativo cambia de sentido. Concentrado en `player.c` (40), `en15.c` (27),
`game.c` (24), `event.c` (22), `Motion.c` (21). Para ARM basta `-fsigned-char`. Los 153 desbordamientos son constantes que no caben en `int`
(`en05.c` 41, `en06.c` 38, `en07.c` 27): con `-fwrapv` dan lo mismo que MSVC, pero conviene confirmar que son mascaras y no calculos.

### G. Declaraciones implicitas (76 funciones)
Sin prototipo, C asume que devuelve `int`. En 32 bits funciona; en 64 bits trunca punteros. Dos devuelven punteros:
`bhSetEffParticle` (`O_WRK*`) y `bhEne03_Collision` (`ATR_WORK*`). Clang 18 en modo C trata esto como error en C99 estricto, asi que
en cuanto se use `-std=c99` o superior sin `-Wno-error` el build se rompe.

### H. 64 bits y punteros
Ver `AUDITORIA_64BIT.md` (522 conversiones, 58 archivos). Clang aarch64 las ve como 1074 + 416 avisos por expansion de macro.

### I. SIMD solo de x86 (bloqueo de ARM)
Los intrinsecos SSE (`_mm_*`) se usan en tres archivos propios: `ps2_NinjaCnk.c` (52 llamadas), `pc/src/vu/vu0_calcpoint.c` (25) y
`pc/include/pc_vu.h` (3). Son el nucleo de geometria. En aarch64 los 20 errores de compilacion salen todos de `emmintrin.h`,
`xmmintrin.h` y `mmintrin.h`. Hace falta una capa (`pc_simd.h`) o una libreria como SIMDe antes de poder compilar para ARM.

### J. Otras diferencias que no dan avisos
- Contraccion de multiplicacion y suma (FMA): gcc la permite por defecto (`-ffp-contract=fast`), clang en ARM tambien. MSVC en x86 de 32 bits no. Cambia el ultimo bit de los
  flotantes en fisica y camara. Recomendacion: `-ffp-contract=off`.
- Signo de `char`: `-fsigned-char`.
- `long` de 64 bits: el codigo del juego usa una macro (`long` pasa a `long long`) y los archivos de plataforma usan `PC_NATIVE_LONG`.
  Ya esta separado; hay que mantenerlo asi en todos los destinos.
- `rand()`: ya esta unificado por `pc_prefix.h` (mismo generador en todas las plataformas).

## 3. Como separar el comportamiento en la compilacion

1. **Una sola cabecera `pc/include/pc_portable.h`**, incluida a la fuerza como `pc_prefix.h`. Contiene helpers definidos y no `#ifdef` en el
   codigo del juego: `PC_F2I(x)`, `PC_F2U32(x)` (via `int`), `PC_F2U8(x)` (con saturacion explicita), `PC_IDX(c)` (`(unsigned char)` para indices) y
   macros para los patrones de secuencia. El codigo decompilado solo llama a esas funciones; lo especifico de cada compilador vive en la cabecera.
2. **Un perfil comun de banderas**, igual en Makefile (gcc/clang) y en `common.py` (MSVC): `-fwrapv`, `-fno-strict-aliasing`, `-fsigned-char`,
   `-ffp-contract=off` (MSVC: `/fp:precise`, ya por defecto), y para 64 bits `-Werror=implicit-function-declaration`.
3. **Capas por carpeta, no por `#ifdef`**: `pc/src/os/` (win32, posix), `pc/src/gfx/` (gl, sdlgpu, y los que vengan) y `pc/src/simd/` (x86, neon via SIMDe).
   Ya existe el patron para `os` y `gfx`; falta `simd`.
4. **Una matriz de verificacion** en CI: gcc i386 (existe), MSVC x86 (existe), clang aarch64 `-fsyntax-only` (barato, detecta SIMD y punteros), gcc x86_64.
   Mas un modo `SANITIZE=1` para UBSan que se ejecuta a mano.
5. **Red de seguridad para no romper nada**: el juego ya graba y reproduce entradas (`RECVX_RECORD`, `RECVX_REPLAY`, `RECVX_SHOTS`) y la rafaga F8
   vuelca cada dibujo con su color y su mezcla. Se graba una partida corta en Windows, se reproduce igual en Linux y se comparan los
   logs de rafaga: asi aparecieron el parpadeo del menu y es la via para el resto. Cada arreglo debe dar el valor que MSVC daba hoy.

## 4. Orden propuesto

1. Revision con UBSan en Linux (lista real de conversiones fuera de rango y desbordamientos con archivo y linea).
2. Familia B (sin secuencia), mecanica y de bajo riesgo.
3. Familias C, D y E, una por una con contexto del juego (pueden ser errores de decompilacion).
4. `pc_portable.h` y el perfil de banderas; CI con clang aarch64.
5. Familia G (prototipos) y la capa SIMD; despues los pasos de `AUDITORIA_64BIT.md`.

## 5. SDL_GPU en Windows con la rama `linux/build-32`

No hay nada especifico del backend SDL_GPU en el diff de la rama frente a `optimizacion`: los cambios del sitio de Windows son
el arranque de audio (ahora despues de video, y opcional), las comprobaciones de limites, el logger y el flujo de CI. El humo de CI
de Windows solo corre con OpenGL, asi que SDL_GPU no tiene ninguna comprobacion automatica. Para localizarlo hace falta un `recvx.log`
(con `log=1`) del exe SDL_GPU de esa rama: la ultima linea dice en que paso se queda.
