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
static int initialized;
static char texture_dir[900];

/* Textura de la pantalla de estado (altura y peso): el cambio a unidades SI es una opcion propia (units_si) y no depende de tex_replace.
 * Se reconoce por Gindex, formato e image_hash (todos fijos en el juego), asi que el archivo se llama simplemente textures/units_si.png|jpg|bmp|tga. */
#define SI_GINDEX 2147683652u
#define SI_FORMAT 7u
#define SI_HASH 0x949b409d1fc651cdull
static int si_absent;

void pcTexReplaceInit(void)
{
    char dir[900];

    if (initialized)
        return;

    enabled = pcIniGetInt("tex_replace", 0) != 0;
    si_enabled = pcIniGetInt("units_si", 0) != 0;
    pcPlatformExeDir(dir, sizeof(dir));
    snprintf(texture_dir, sizeof(texture_dir), "%s/textures", dir);
    initialized = 1;

    if (enabled) pcLog("tex_replace=1: carpeta textures/ (g<Gindex>_f<PictFormat>.png|jpg|bmp|tga)");
    if (si_enabled) pcLog("units_si=1: pantalla de estado en unidades SI (textures/units_si.png|jpg|bmp|tga; tiene prioridad sobre tex_replace)");
}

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

/* Busca textures/<name>.(png|jpg|bmp|tga) junto al exe. */
static unsigned char* load_named(const char* name, int* w, int* h, int* has_alpha, char* used, size_t used_n)
{
    static const char* const ext[] = { "png", "jpg", "bmp", "tga" };
    int e;
    for (e = 0; e < 4; e++) {
        char path[1100];
        FILE* fp;
        snprintf(path, sizeof path, "%s/%s.%s", texture_dir, name, ext[e]);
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
    return NULL;
}

static unsigned char* try_load(unsigned int g, unsigned int f, unsigned int bank, unsigned long long hash, int* w, int* h, int* has_alpha, char* used, size_t used_n)
{
    int pass;
    for (pass = 0; pass < 3; pass++) {
        char name[96];
        unsigned char* px;
        if (pass == 0) snprintf(name, sizeof name, "g%u_f%u_i%016llx", g, f, hash);
        else if (pass == 1) snprintf(name, sizeof name, "g%u_f%u_b%u", g, f, bank);
        else snprintf(name, sizeof name, "g%u_f%u", g, f);
        px = load_named(name, w, h, has_alpha, used, used_n);
        if (px) return px;
    }
    return NULL;
}

unsigned char* pcTexReplaceLoad(unsigned int gindex, unsigned int pict_format, unsigned int bank,
                                const unsigned char* orig_rgba, int orig_w, int orig_h, unsigned long long image_hash, int* out_w, int* out_h)
{
    int w = 0, h = 0, has_alpha = 0;
    char used[1100];
    unsigned char* px;
    pcTexReplaceInit();
    if (!orig_rgba || orig_w <= 0 || orig_h <= 0) return NULL;
    px = NULL;
    /* units_si va primero y tiene prioridad sobre tex_replace para esa misma textura. */
    if (si_enabled && !si_absent && gindex == SI_GINDEX && pict_format == SI_FORMAT && image_hash == SI_HASH) {
        px = load_named("units_si", &w, &h, &has_alpha, used, sizeof used);
        if (!px) {
            si_absent = 1;
            pcLog("units_si: no hay textures/units_si.png (ni jpg, bmp, tga); se usa tex_replace si esta activo, o la textura del juego");
        }
    }
    if (!px) {
        if (!enabled) return NULL;
        if (memo_absent(gindex, pict_format, bank, image_hash)) return NULL;
        px = try_load(gindex, pict_format, bank, image_hash, &w, &h, &has_alpha, used, sizeof used);
        if (!px) {
            memo_set_absent(gindex, pict_format, bank, image_hash);
            return NULL;
        }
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


/* Worker variant: same file resolution and alpha preparation, but no writes to the
 * game-thread memo table or the one-shot units_si diagnostic state. Configuration and
 * texture_dir are initialized on the main thread before jobs are submitted. */
unsigned char* pcTexReplaceLoadForWorker(unsigned int gindex, unsigned int pict_format, unsigned int bank,
                                         const unsigned char* orig_rgba, int orig_w, int orig_h,
                                         unsigned long long image_hash, int* out_w, int* out_h)
{
    int w = 0, h = 0, has_alpha = 0;
    char used[1100];
    unsigned char* px = NULL;

    pcTexReplaceInit();

    if (!orig_rgba || orig_w <= 0 || orig_h <= 0 || out_w == NULL || out_h == NULL)
        return NULL;

    if (si_enabled && gindex == SI_GINDEX && pict_format == SI_FORMAT && image_hash == SI_HASH)
        px = load_named("units_si", &w, &h, &has_alpha, used, sizeof used);

    if (!px && enabled)
        px = try_load(gindex, pict_format, bank, image_hash, &w, &h, &has_alpha, used, sizeof used);

    if (!px)
        return NULL;

    if (!has_alpha)
    {
        int x, y;
        for (y = 0; y < h; y++)
        {
            int oy = (int)(((long long)y * orig_h) / h);
            for (x = 0; x < w; x++)
            {
                int ox = (int)(((long long)x * orig_w) / w);
                px[((size_t)y * w + x) * 4u + 3u] = orig_rgba[((size_t)oy * orig_w + ox) * 4u + 3u];
            }
        }
    }

    pcLog("tex_replace: Gindex=%u formato=%u banco=%u -> %s (%dx%d, original %dx%d, alfa %s)",
          gindex, pict_format, bank, used, w, h, orig_w, orig_h, has_alpha ? "propio" : "del original");
    *out_w = w;
    *out_h = h;
    return px;
}

void pcTexReplaceFree(unsigned char* px)
{
    if (px) stbi_image_free(px);
}
