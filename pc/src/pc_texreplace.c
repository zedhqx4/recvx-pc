/* Reemplazo opcional de texturas (INI tex_replace=1). Busca en la carpeta "textures" junto al exe un archivo
 * g<Gindex>_f<PictFormat>[_b<banco>].(png|jpg|bmp|tga) y lo usa en lugar de la textura decodificada del juego.
 * Si la imagen no trae alfa (jpg, bmp, png RGB) el alfa se toma de la textura original por muestreo al vecino mas cercano.
 * Limitacion: el reemplazo es RGBA fijo; una textura paletizada cuyo juego cambia la paleta (colores del texto) se vera siempre igual. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pc_platform.h"
#include "../include/pc_texreplace.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_NO_SIMD
#define STBI_NO_STDIO_FAILURE_STRINGS
#include "../third_party/stb_image.h"

#define TR_MEMO 64

typedef struct { unsigned int g, f, bank; unsigned long long hash; int absent; } TexReplaceMemo;
static TexReplaceMemo memo[TR_MEMO];
static int memo_count;
static int enabled = -1;
static int si_enabled = -1;

/* Textura de la pantalla de estado (altura y peso): el cambio a unidades SI es una opcion propia (units_si) y no depende de tex_replace. */
#define SI_GINDEX 2147683652u
#define SI_FORMAT 7u

static int memo_absent(unsigned int g, unsigned int f, unsigned int bank, unsigned long long hash)
{
    int i;
    for (i = 0; i < memo_count; i++)
        if (memo[i].g == g && memo[i].f == f && memo[i].bank == bank && memo[i].hash == hash) return memo[i].absent;
    return 0;
}

static void memo_set_absent(unsigned int g, unsigned int f, unsigned int bank, unsigned long long hash)
{
    if (memo_count < TR_MEMO) {
        memo[memo_count].g = g; memo[memo_count].f = f; memo[memo_count].bank = bank; memo[memo_count].hash = hash; memo[memo_count].absent = 1;
        memo_count++;
    }
}

static unsigned char* try_load(unsigned int g, unsigned int f, unsigned int bank, unsigned long long hash, int hash_only, int* w, int* h, int* has_alpha, char* used, size_t used_n)
{
    static const char* const ext[] = { "png", "jpg", "bmp", "tga" };
    int pass, e;
    for (pass = 0; pass < 3; pass++) {
        if (hash_only && pass != 0) break;   /* la pantalla de estado solo acepta el nombre con el hash de la imagen original */
        for (e = 0; e < 4; e++) {
            char path[1100], dir[900];
            FILE* fp;
            pcPlatformExeDir(dir, sizeof dir);   /* junto al exe, no relativo al directorio de trabajo */
            if (pass == 0) snprintf(path, sizeof path, "%s/textures/g%u_f%u_i%016llx.%s", dir, g, f, hash, ext[e]);
            else if (pass == 1) snprintf(path, sizeof path, "%s/textures/g%u_f%u_b%u.%s", dir, g, f, bank, ext[e]);
            else snprintf(path, sizeof path, "%s/textures/g%u_f%u.%s", dir, g, f, ext[e]);
            fp = fopen(path, "rb");
            if (fp) {
                int comp = 0;
                unsigned char* px;
                fclose(fp);
                px = stbi_load(path, w, h, &comp, 4);
                if (px) {
                    *has_alpha = (comp == 2 || comp == 4);
                    snprintf(used, used_n, "%s", path);
                    return px;
                }
                pcLog("tex_replace: no se pudo leer %s", path);
            }
        }
    }
    return NULL;
}

unsigned char* pcTexReplaceLoad(unsigned int gindex, unsigned int pict_format, unsigned int bank,
                                const unsigned char* orig_rgba, int orig_w, int orig_h, unsigned long long image_hash, int* out_w, int* out_h)
{
    int w = 0, h = 0, has_alpha = 0;
    char used[1100];
    unsigned char* px;
    int is_si = gindex == SI_GINDEX && pict_format == SI_FORMAT;
    if (enabled < 0) {
        enabled = pcIniGetInt("tex_replace", 0) != 0;
        si_enabled = pcIniGetInt("units_si", 0) != 0;
        if (enabled) pcLog("tex_replace=1: carpeta textures/ (g<Gindex>_f<PictFormat>.png|jpg|bmp|tga)");
        if (si_enabled) pcLog("units_si=1: pantalla de estado en unidades SI (textures/g%u_f%u_i<hash>.*; el hash sale en el log)", SI_GINDEX, SI_FORMAT);
    }
    if (!(is_si ? si_enabled : enabled) || !orig_rgba || orig_w <= 0 || orig_h <= 0) return NULL;
    if (memo_absent(gindex, pict_format, bank, image_hash)) return NULL;
    px = try_load(gindex, pict_format, bank, image_hash, is_si, &w, &h, &has_alpha, used, sizeof used);
    if (!px) {
        memo_set_absent(gindex, pict_format, bank, image_hash);
        if (is_si)
            pcLog("units_si: la textura Gindex=%u formato=%u con image_hash=%016llx no tiene reemplazo. Si es la pantalla de estado, nombra tu imagen textures/g%u_f%u_i%016llx.png",
                  gindex, pict_format, image_hash, gindex, pict_format, image_hash);
        return NULL;
    }
    if (!has_alpha) {
        int x, y;
        for (y = 0; y < h; y++) {
            int oy = (int)(((long long)y * orig_h) / h);
            for (x = 0; x < w; x++) {
                int ox = (int)(((long long)x * orig_w) / w);
                px[((size_t)y * w + x) * 4u + 3u] = orig_rgba[((size_t)oy * orig_w + ox) * 4u + 3u];
            }
        }
    }
    pcLog("tex_replace: Gindex=%u formato=%u banco=%u -> %s (%dx%d, original %dx%d, alfa %s)", gindex, pict_format, bank, used,
          w, h, orig_w, orig_h, has_alpha ? "propio" : "del original");
    *out_w = w;
    *out_h = h;
    return px;
}

void pcTexReplaceFree(unsigned char* px)
{
    if (px) stbi_image_free(px);
}
