/* Packs de texturas HD en formato PCSX2 (INI hd_textures=<carpeta>). Solo tipos C simples. */
#ifndef PC_HDTEX_H
#define PC_HDTEX_H

#ifdef __cplusplus
extern "C" {
#endif

/* 1 si hay carpeta con reemplazos o hd_textures_log=1 (hace falta calcular las claves PCSX2 de las texturas paletizadas). */
int pcHdTexWantKeys(void);
/* 1 si hd_textures_log=1: pc_texture.c escribe en el log la clave PCSX2 de cada textura paletizada. */
int pcHdTexLogKeys(void);

/* Worker-only: the immutable HD pack index is queried and the matching image is read/decoded
 * into a caller-owned malloc buffer. Returns NULL when no pack match exists. Disabled for
 * controller glyph overrides, whose selection depends on live input state. */
int pcHdTexWorkerEnabled(void);
unsigned char* pcHdTexLoadForWorker(unsigned long long tex_hash, unsigned long long clut_hash,
                                    unsigned int bits, int* w, int* h);

/* Busca "<tex>-<clut>-<bits>.<ext>" (o "<tex>-<bits>.<ext>", valido para cualquier paleta). Devuelve RGBA8 o NULL.
 * El puntero es del modulo y vale hasta la siguiente llamada; no se libera. */
const unsigned char* pcHdTexLookup(unsigned long long tex_hash, unsigned long long clut_hash, unsigned int bits, int* w, int* h);

#ifdef __cplusplus
}
#endif

#endif
