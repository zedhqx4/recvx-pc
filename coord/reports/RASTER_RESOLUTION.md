# Nota técnica: resolución de raster frente a resolución lógica

**Tema:** semántica de `render=WxH`, rutas GS y renderer OpenGL nativo  
**Fecha:** 2026-12-24  
**Estado:** nota de arquitectura; no implica cambios de código ni de configuración.

## Terminología

Conviene distinguir tres dimensiones que suelen confundirse:

- **Resolución lógica de salida:** el espacio de coordenadas del juego, actualmente 640×480.
- **Resolución de raster (raster resolution):** las dimensiones de la cuadrícula de muestras del framebuffer/FBO donde se rasteriza la geometría.
- **Resolución de presentación:** el viewport final de la ventana o pantalla al que se copia o escala el framebuffer.

La nota trata de las muestras del raster completo. No se refiere al filtrado de texturas ni a un sampler de texturas.

## Ruta que emula el GS

La ruta GS conserva particularidades del render target del GS: el backing target tiene 512 líneas, aunque la región lógica visible del juego usa 480. La presentación selecciona la región correspondiente a esas 480 líneas; no debe confundirse el backing target completo con el área activa.

En esta ruta, `render=512x448` modifica los factores de escala del raster GS. Como resultado, el backing físico queda aproximadamente en 512×478 y la región lógica de 640×480 ocupa aproximadamente 512×448 muestras físicas. El ajuste está ligado a cómo esta ruta mapea y vuelve a leer/presenta el contenido del GS. No describe la resolución de las texturas del juego ni una forma física distinta del píxel.

## Renderer OpenGL nativo

La ruta nativa mantiene el espacio lógico de 640×480 y rasteriza directamente en un FBO cuyas dimensiones físicas dependen de `render=` y `scale`.

- `render=640x480` usa un FBO de 640×480 a escala 1.
- `render=512x448` usa un FBO de 512×448 a escala 1.
- `scale` aumenta proporcionalmente las dimensiones de rasterizado.
- La presentación copia el FBO completo al viewport final; no reproduce el recorte GS de 480/512 líneas.

Por tanto, 512×448 no es un requisito general del renderer nativo. En esa ruta sería simplemente una resolución interna de rasterizado más baja, con una proporción distinta de 640×480.

## Observación de calidad a escala 1×

Se observó que, usando `render=640x480` en la ruta nativa, el defecto visual aparece a escala 1× y deja de ser visible al superar 2×.

Esto es compatible con un problema que depende de la distribución o densidad de muestras del raster —por ejemplo, cobertura, posición de muestras, redondeo o cuantización— y con que el sobremuestreo lo disimule al presentar la imagen reducida.

**La causa concreta no está identificada.** Que el defecto desaparezca con más muestras no demuestra por sí solo qué etapa está equivocada ni que el GS esté implementado incorrectamente. Tampoco apunta a un problema de aspecto de píxel: el comportamiento se reproduce con `render=640x480`.

## Terminología futura para la configuración

El nombre `render=WxH` es habitual, pero ambiguo: puede entenderse como resolución final. **`raster=WxH` sería más preciso** para expresar que la opción controla el tamaño del raster interno.

Queda como posible limpieza futura de nombres/documentación. Esta nota no propone renombrar ahora la clave INI ni cambiar su comportamiento. Si se decide hacerlo, habrá que considerar compatibilidad con configuraciones existentes.

## Referencias de implementación

- Ruta nativa: `pc/src/pc_renderer.c` — `pcRendererSetRenderScale()`, creación de targets y `pcRendererPresent()`.
- Configuración/escalas GS: `pc/src/pc_platform.c`.
- Render targets y presentación GS: `pc/src/gs/gs_gl.c` — creación del RT y selección de la región presentada.
