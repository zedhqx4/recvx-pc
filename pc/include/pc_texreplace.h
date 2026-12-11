/* Reemplazo opcional de texturas (INI tex_replace=1). Solo tipos C simples. */
#ifndef PC_TEXREPLACE_H
#define PC_TEXREPLACE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Devuelve un RGBA8 (liberar con pcTexReplaceFree) si existe textures/g<gindex>_f<fmt>[_b<banco>].(png|jpg|bmp|tga); NULL si no. */
unsigned char* pcTexReplaceLoad(unsigned int gindex, unsigned int pict_format, unsigned int bank,
                                const unsigned char* orig_rgba, int orig_w, int orig_h, int* out_w, int* out_h);
void pcTexReplaceFree(unsigned char* px);

#ifdef __cplusplus
}
#endif

#endif
