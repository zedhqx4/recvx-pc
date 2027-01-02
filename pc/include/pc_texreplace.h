/* Reemplazo opcional de texturas (INI tex_replace=1). Solo tipos C simples. */
#ifndef PC_TEXREPLACE_H
#define PC_TEXREPLACE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Inicializa la configuracion y fija la carpeta base en el hilo principal antes de enviar trabajos. */
void pcTexReplaceInit(void);

/* Worker-only: resuelve, lee y decodifica sin modificar la memoizacion mutable del hilo principal.
 * Devuelve RGBA8 (liberar con pcTexReplaceFree), o NULL si no hay reemplazo. */
unsigned char* pcTexReplaceLoadForWorker(unsigned int gindex, unsigned int pict_format, unsigned int bank,
                                         const unsigned char* orig_rgba, int orig_w, int orig_h,
                                         unsigned long long image_hash, int* out_w, int* out_h);

/* Devuelve un RGBA8 (liberar con pcTexReplaceFree) si existe textures/g<gindex>_f<fmt>_i<hash16>, _b<banco> o sin sufijo (.png|jpg|bmp|tga); NULL si no. La pantalla de estado (units_si) solo acepta el nombre con hash. */
unsigned char* pcTexReplaceLoad(unsigned int gindex, unsigned int pict_format, unsigned int bank,
                                const unsigned char* orig_rgba, int orig_w, int orig_h, unsigned long long image_hash, int* out_w, int* out_h);
void pcTexReplaceFree(unsigned char* px);

#ifdef __cplusplus
}
#endif

#endif
