# DEVLOG — CNK Geometry B13

**Rama:** `work/cnk-geometry-b13`  
**Snapshot documentado:** `fb8bc3bdcf4f122ef12491c33d497beaffa608fb` (`CNK geometry pipeline B13 snapshot`)  
**Estado:** experimental / diagnóstico. No considerar una implementación validada ni lista para integrar.

## Objetivo

Investigar una ruta alternativa para procesar la geometría CNK de Code: Veronica X en PC, especialmente el problema de orientación de caras cuando uno o más vértices quedan fuera del volumen visible o cruzan el plano de cámara.

La regla que guía este trabajo es que **el orden de los vértices de una cara procede de los datos originales y no debe cambiar como efecto secundario del clipping o de la proyección**. La ruta B13 intenta conservar esa información hasta la presentación nativa.

## Qué se implementó

### 1. Nueva ruta seleccionable

- Se añadió la opción INI `geometry_opt=1`.
- El valor predeterminado continúa siendo `0`: la ruta normal permanece como comportamiento por defecto.
- La ruta experimental mantiene un buffer propio de vértices nativos CNK (`PcNativeVertex`) y evita depender de la conversión tradicional a vértices VU1 para el envío de la geometría optimizada.
- Se añadió el indicador `cnk_geometry` al estado de dibujo para identificar las llamadas procedentes de esta ruta.

### 2. Orientación geométrica independiente de la proyección 2D

- Se añadió `pc/include/pc_cnk_winding.h`.
- `pcCnkFaceOrientation()` calcula un producto triple firmado a partir de las posiciones en view-space y del orden original de los tres vértices.
- La decisión de visibilidad de la cara en la ruta experimental se toma con esa orientación 3D, en vez de depender exclusivamente del área calculada a partir de coordenadas proyectadas.
- Se añadió `pcCnkStripTriangleIndices()` para expandir un triangle strip respetando la alternancia de winding entre triángulos.

**Resultado buscado:** que una excursión fuera de los límites XY de la pantalla no altere por sí sola la orientación lógica de la cara. La prueba matemática también documenta el caso en el que un vértice queda detrás de la cámara y la orientación calculada después de dividir por Z puede diferir.

### 3. Envío de triángulos en espacio de vista

- La ruta B13 conserva posiciones 3D en view-space y envía los triángulos mediante la interfaz nativa del renderer con `screen_space=0`.
- Se amplió el formato de vértice para transportar normales CNK.
- Se añadieron los atributos correspondientes a los backends OpenGL y SDL_GPU, y se actualizó el shader de vértices y su representación SPIR-V.
- Esto permite que el clipping homogéneo de la GPU actúe sobre la geometría antes de la división perspectiva, en lugar de depender de la ruta tradicional que entrega vértices ya proyectados.

### 4. Expansión de strips y sombreado

- Se añadió una ruta de expansión de strips CNK a listas de triángulos.
- La expansión intenta conservar el orden lógico de cada triángulo, incluida la alternancia propia de los strips.
- Se incorporó una rutina de sombreado nativa (`pcCnkOptShade()`) que consume el estado de iluminación y material CNK.
- Se añadieron helpers de color y culling en `ps2_Vu1Strip.c` como parte de la exploración; en este snapshot no son la implementación usada por la ruta optimizada.

### 5. Diagnóstico independiente

- Se añadió `cnk_winding_trace=1` como opción de diagnóstico independiente.
- Cuando está habilitada, escribe en `recvx_cnk_trace.log`, separado de `recvx.log`.
- El trace registra envíos CNK seleccionados, con información de frame, topología, cantidad de vértices, culling, espacio de pantalla, posiciones y normales.
- El registro tiene un límite inicial de 256 envíos en el punto instrumentado para evitar convertir el diagnóstico en un log ilimitado.

### 6. Prueba matemática

Se añadió `pc/tools/test_cnk_winding.c`, ejecutable de forma independiente:

```sh
gcc -std=c11 -I pc/include pc/tools/test_cnk_winding.c -o /tmp/test_cnk_winding
/tmp/test_cnk_winding
```

La prueba cubre:
- signo de orientación y cambio al intercambiar dos índices;
- triángulos fuera de los cuatro bordes XY;
- diferencia entre winding proyectado y orientación 3D en un caso con un vértice detrás de cámara;
- triángulo degenerado y caso casi de canto;
- alternancia de índices al expandir un triangle strip.

Esta prueba valida helpers matemáticos y el orden de expansión. **No es una prueba integral del pipeline CNK.**

## Archivos principales tocados

| Área | Archivos |
|---|---|
| Lógica CNK | `src/ps2/veronica/prog/ps2_NinjaCnk.c`, `src/ps2/veronica/prog/ps2_Vu1Strip.c`, `include/ps2/veronica/prog/ps2_Vu1Strip.h` |
| Regla de winding y test | `pc/include/pc_cnk_winding.h`, `pc/tools/test_cnk_winding.c` |
| Renderer y formato de vértice | `pc/include/pc_gfx.h`, `pc/include/pc_renderer.h`, `pc/src/pc_renderer.c`, `pc/src/ps2_dummy.c` (ruta preparada) |
| Backends / shader | `pc/src/gfx/gl/pc_gfx_gl.c`, `pc/src/gfx/sdlgpu/pc_gfx_sdlgpu.c`, `pc/src/gfx/sdlgpu/shaders/main.vert`, `pc/src/gfx/sdlgpu/shaders_spirv.c` |
| Instrumentación y versión | `pc/include/pc_platform.h`, `pc/src/pc_platform.c`, `pc/res/version.h`, `src/ps2/veronica/prog/main.c`, `src/ps2/veronica/prog/ps2_NaView.c` |

## Qué se consiguió en este snapshot

1. Existe una segunda ruta CNK seleccionable sin reemplazar todavía la ruta normal.
2. La ruta experimental dispone de una representación de orientación basada en geometría 3D y orden de índices, independiente del área de pantalla.
3. Se implementó la expansión de strips con alternancia explícita de winding.
4. Se conectó el envío de geometría en view-space al renderer nativo, habilitando clipping homogéneo por GPU.
5. Se incorporó instrumentación específica para observar la geometría que llega al renderer.
6. Se añadieron pruebas unitarias matemáticas para los casos básicos de winding.

Esto constituye una **base de experimentación y comparación**, no una demostración de que el fallo original esté corregido en todas las escenas.

## Pendiente / limitaciones detectadas en revisión

Los siguientes puntos deben resolverse o verificarse antes de considerar B13 estable:

- **Equivalencia del sombreado:** `pcCnkOptShade()` reproduce fórmulas por separado, pero no coincide en todos los modos con las funciones VU1 ya existentes en `pc_vu1_color.h`. En particular, hay discrepancias de escala en el modo 5 y en el componente especular de los modos 6–10. Debe reutilizarse la implementación validada o demostrarse equivalencia numérica.
- **Datos legacy potencialmente obsoletos:** partes de `njCnkCoP3()` todavía consultan campos del buffer VU1 tradicional aunque la ruta optimizada transforma los datos a buffers propios. Hay que revisar y aislar esos efectos laterales (incluidos datos de sombra/fog) para que no dependan de valores no actualizados.
- **Recuperación del parser:** en `njCnkCs()`, los caminos de fallo de reserva de memoria y de índice inválido necesitan consumir o saltar correctamente el payload del strip. Continuar desde una posición incorrecta puede interpretar índices como cabeceras del siguiente strip.
- **Validación de índices:** la ruta `njCnkCvVn()` necesita la misma protección de límites que las otras rutas de conversión antes de escribir en el buffer optimizado.
- **Semántica del culling:** el culling geométrico de B13 no es equivalente al criterio normal basado en las componentes Z de las normales de los tres vértices (`pcNzCulled()`). Puede cambiar qué caras se muestran incluso cuando todos los vértices están delante de cámara. Hay que decidirlo a partir de la semántica CNK original y pruebas visuales, no asumir equivalencia.
- **Coste de expansión:** convertir strips a listas duplica vértices compartidos y puede elevar el tráfico CPU/GPU. No hay mediciones que demuestren una mejora de rendimiento.
- **Datos redundantes:** `pcCnkOptNormals` parece duplicar normales que ya están en `PcNativeVertex`; además, el atributo `aNormal` se transporta al shader, pero no participa en el cálculo actual de iluminación. Revisar si es necesario.
- **Cobertura de pruebas:** el test actual no integra `njCnkCoP3()`, `njCnkCs()`, clipping, parser, sombras, fog, UV, alpha ni los dos backends gráficos.

## Validación que NO debe darse por hecha

En este snapshot no se documenta una ejecución completa de compilación, pruebas de integración, comparación visual de escenas ni benchmark. Por tanto:

- no afirmar que B13 compila en todas las configuraciones;
- no afirmar que OpenGL y SDL_GPU producen resultados equivalentes;
- no afirmar que el fallo de winding original está corregido;
- no afirmar que `geometry_opt=1` es más rápido;
- no sustituir todavía la ruta normal ni cambiar el valor predeterminado.

## Próxima etapa recomendada

1. Corregir primero la seguridad del parser y los límites de índices.
2. Eliminar dependencias de datos VU1 obsoletos en la ruta optimizada.
3. Unificar el sombreado con las funciones VU1 verificadas.
4. Definir y probar la semántica correcta de culling CNK.
5. Ejecutar pruebas de integración con geometría dentro/fuera de XY, near plane, detrás de cámara, degenerada y strips de distintas longitudes.
6. Comparar la misma escena con `geometry_opt=0` y `geometry_opt=1` en OpenGL y SDL_GPU; registrar diferencias visuales y coste real antes de decidir si se conserva la ruta.

---

**Resumen:** B13 introduce una ruta CNK experimental que conserva geometría en view-space, calcula orientación a partir del orden original de vértices y delega clipping homogéneo al renderer GPU. También incorpora trazas y pruebas matemáticas. Es un avance arquitectónico útil para investigar el problema, pero el snapshot todavía presenta riesgos de equivalencia, parser y dependencias legacy que impiden marcarlo como solución terminada.
