/* Native TIM2 asset loader. Decodes source image/CLUT data directly into linear RGBA
 * and uploads a standalone OpenGL texture; it has no GS VRAM, TEX0 packet or GIF dependency. */
#include <stdint.h>

/* Parse the legacy EE/CRI declarations with pc_prefix.h's 64-bit long
 * emulation. Their Uint64/Sint64 typedefs must match SDL's fixed-width types. */
#include "../../include/ps2/veronica/prog/ps2_dummy.h"
#include "../../include/ps2/veronica/prog/ps2_loadtim2.h"

/* The decoder implementation below is host-side code: restore native Linux
 * types before including SDL and the PC platform headers. */
#undef long

#include <SDL3/SDL_atomic.h>
#include <SDL3/SDL_mutex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pc_renderer.h"
#include "pc_platform.h"
#include "../include/pc_texture.h"
#include "../include/pc_jobs.h"
#include "../include/pc_texreplace.h"
#include "../include/pc_hdtex.h"
#define XXH_INLINE_ALL
#include "../third_party/xxhash.h"
#include "../include/pc_game_profile.h"

#define PC_TEX_CACHE_MAX 4096

typedef struct {
    unsigned int gindex, bank;
    uint64_t image_hash, clut_hash;
    unsigned short width, height;
    unsigned char image_type, clut_type, pict_format;
    unsigned int texture;
    unsigned int last_frame;   /* frame of the last bind, for evicting the oldest entry when the table is full */
    int used;
    unsigned char prewarmed;   /* 1 = creada por pcTexturePrewarmRoom y aun sin enlazar en juego (sirve para contar aciertos) */
} PcNativeTextureEntry;

static PcNativeTextureEntry texture_cache[PC_TEX_CACHE_MAX];

#define PC_RENDER_TARGET_MAX 16
typedef struct {
    const unsigned char* image;
    unsigned int texture;
    unsigned short width, height, captured_rows;
    unsigned char used, copied, logged;
} PcRenderTargetEntry;

static PcRenderTargetEntry render_targets[PC_RENDER_TARGET_MAX];

static PcRenderTargetEntry* find_render_target(const unsigned char* image)
{
    int i;
    for (i = 0; i < PC_RENDER_TARGET_MAX; i++)
        if (render_targets[i].used && render_targets[i].image == image)
            return &render_targets[i];
    return NULL;
}

int pcTextureStoreScreenRect(const void* image, int x, int y, int width, int height,
                             int image_width, int image_height)
{
    PcRenderTargetEntry* entry;
    int i;

    if (image == NULL || width <= 0 || height <= 0 ||
        image_width <= 0 || image_height <= 0 || image_width > 512 || image_height > 512)
        return 0;

    entry = find_render_target((const unsigned char*)image);
    if (entry == NULL) {
        for (i = 0; i < PC_RENDER_TARGET_MAX; i++) {
            if (!render_targets[i].used) {
                entry = &render_targets[i];
                memset(entry, 0, sizeof(*entry));
                entry->used = 1;
                entry->image = (const unsigned char*)image;
                entry->width = (unsigned short)image_width;
                entry->height = (unsigned short)image_height;
                break;
            }
        }
    }
    if (entry == NULL) return 0;

    if (entry->width != image_width || entry->height != image_height) {
        if (entry->texture != 0) pcRendererDeleteTexture(entry->texture);
        memset(entry, 0, sizeof(*entry));
        entry->used = 1;
        entry->image = (const unsigned char*)image;
        entry->width = (unsigned short)image_width;
        entry->height = (unsigned short)image_height;
    }

    if (y == 0) {
        entry->captured_rows = 0;
        entry->copied = 0;
    }
    if (y != entry->captured_rows) return 0;
    if (!pcRendererCopyScreenRectToTexture(&entry->texture, x, y, width, height, image_width, image_height)) {
        entry->copied = 0;
        return 0;
    }

    entry->captured_rows = (unsigned short)(y + height);
    if (entry->captured_rows >= image_height) {
        entry->copied = 1;
        if (!entry->logged) {
            pcLog("render texture: GPU-only capture active image=%p logical=%dx%d physical=%dx%d",
                  image, image_width, image_height,
                  image_width * pcIniGetInt("render_texture_scale", 2),
                  image_height * pcIniGetInt("render_texture_scale", 2));
            entry->logged = 1;
        }
    }
    return 1;
}

void pcTextureCaptureScreen(void* image)
{
    static unsigned char rgba[512 * 512 * 4];
    unsigned char* out = (unsigned char*)image;
    int i;

    if (image == NULL) return;

    pcRendererFlushTransparent();
    pcTextureInvalidateSources();

    if (pcIniGetInt("rtt_gpu_copy", 1) != 0) {
        if (pcTextureStoreScreenRect(image, 0, 0, 512, 512, 512, 512)) return;
        pcLog("render texture: GPU capture failed; using full CPU readback fallback");
    }
    pcTextureInvalidateRenderTarget(image);

    if (!pcRendererReadScreenRect(0, 0, 512, 512, rgba)) return;
    for (i = 0; i < 512 * 512; i++) {
        out[i * 4] = rgba[i * 4];
        out[i * 4 + 1] = rgba[i * 4 + 1];
        out[i * 4 + 2] = rgba[i * 4 + 2];
        out[i * 4 + 3] = 0x80;
    }
}

void pcTextureInvalidateRenderTarget(const void* image)
{
    PcRenderTargetEntry* entry = find_render_target((const unsigned char*)image);
    if (entry != NULL) {
        entry->copied = 0;
        entry->captured_rows = 0;
    }
}

void pcTextureRemapRenderTarget(const void* old_image, const void* new_image)
{
    PcRenderTargetEntry* entry = find_render_target((const unsigned char*)old_image);
    if (entry != NULL && new_image != NULL)
        entry->image = (const unsigned char*)new_image;
}

void pcTextureForgetRenderTarget(const void* image)
{
    PcRenderTargetEntry* entry = find_render_target((const unsigned char*)image);
    if (entry == NULL) return;
    if (entry->texture != 0) pcRendererDeleteTexture(entry->texture);
    memset(entry, 0, sizeof(*entry));
}

static const unsigned char block32[4][8] = {
    {0,1,4,5,16,17,20,21},{2,3,6,7,18,19,22,23},
    {8,9,12,13,24,25,28,29},{10,11,14,15,26,27,30,31}
};
static const unsigned char block4[8][4] = {
    {0,2,8,10},{1,3,9,11},{4,6,12,14},{5,7,13,15},
    {16,18,24,26},{17,19,25,27},{20,22,28,30},{21,23,29,31}
};
static const unsigned char col32[8][8] = {
    {0,1,4,5,8,9,12,13},{2,3,6,7,10,11,14,15},
    {16,17,20,21,24,25,28,29},{18,19,22,23,26,27,30,31},
    {32,33,36,37,40,41,44,45},{34,35,38,39,42,43,46,47},
    {48,49,52,53,56,57,60,61},{50,51,54,55,58,59,62,63}
};
static const unsigned char col8_base[8][16] = {
    {0,4,16,20,32,36,48,52,2,6,18,22,34,38,50,54},
    {8,12,24,28,40,44,56,60,10,14,26,30,42,46,58,62},
    {33,37,49,53,1,5,17,21,35,39,51,55,3,7,19,23},
    {41,45,57,61,9,13,25,29,43,47,59,63,11,15,27,31},
    {96,100,112,116,64,68,80,84,98,102,114,118,66,70,82,86},
    {104,108,120,124,72,76,88,92,106,110,122,126,74,78,90,94},
    {65,69,81,85,97,101,113,117,67,71,83,87,99,103,115,119},
    {73,77,89,93,105,109,121,125,75,79,91,95,107,111,123,127}
};
static const unsigned short col4_base[8][32] = {
    {0,8,32,40,64,72,96,104,2,10,34,42,66,74,98,106,4,12,36,44,68,76,100,108,6,14,38,46,70,78,102,110},
    {16,24,48,56,80,88,112,120,18,26,50,58,82,90,114,122,20,28,52,60,84,92,116,124,22,30,54,62,86,94,118,126},
    {65,73,97,105,1,9,33,41,67,75,99,107,3,11,35,43,69,77,101,109,5,13,37,45,71,79,103,111,7,15,39,47},
    {81,89,113,121,17,25,49,57,83,91,115,123,19,27,51,59,85,93,117,125,21,29,53,61,87,95,119,127,23,31,55,63},
    {192,200,224,232,128,136,160,168,194,202,226,234,130,138,162,170,196,204,228,236,132,140,164,172,198,206,230,238,134,142,166,174},
    {208,216,240,248,144,152,176,184,210,218,242,250,146,154,178,186,212,220,244,252,148,156,180,188,214,222,246,254,150,158,182,190},
    {129,137,161,169,193,201,225,233,131,139,163,171,195,203,227,235,133,141,165,173,197,205,229,237,135,143,167,175,199,207,231,239},
    {145,153,177,185,209,217,241,249,147,155,179,187,211,219,243,251,149,157,181,189,213,221,245,253,151,159,183,191,215,223,247,255}
};

static unsigned char col8[16][16];
static unsigned short col4[16][32];
static int tables_ready;

static void init_tables(void)
{
    int y, x;
    if (tables_ready) return;
    for (y = 0; y < 16; y++) {
        for (x = 0; x < 16; x++)
            col8[y][x] = (unsigned char)(col8_base[y & 7][x] + ((y & 8) ? 128 : 0));
        for (x = 0; x < 32; x++)
            col4[y][x] = (unsigned short)(col4_base[y & 7][x] + ((y & 8) ? 256 : 0));
    }
    tables_ready = 1;
}

static size_t addr32(unsigned int bw, unsigned int x, unsigned int y)
{
    unsigned int page = (y >> 5) * bw + (x >> 6);
    unsigned int block = page * 32 + block32[(y >> 3) & 3][(x >> 3) & 7];
    return ((size_t)block * 64u + col32[y & 7][x & 7]) * 4u;
}

static size_t addr8(unsigned int bw, unsigned int x, unsigned int y)
{
    unsigned int page = (y >> 6) * (bw >> 1) + (x >> 7);
    unsigned int block = page * 32 + block32[(y >> 4) & 3][(x >> 4) & 7];
    return (size_t)block * 256u + col8[y & 15][x & 15];
}

static size_t addr4(unsigned int bw, unsigned int x, unsigned int y)
{
    unsigned int page = (y >> 7) * (bw >> 1) + (x >> 7);
    unsigned int block = page * 32 + block4[(y >> 4) & 7][(x >> 5) & 3];
    return (size_t)block * 512u + col4[y & 15][x & 31];
}

/* Detecta cambios de contenido de la imagen/CLUT en cada enlace de textura (el juego reusa los mismos buffers): un FNV byte a byte
 * costaba ~0.3 ms por MB y con cientos de enlaces por frame llevaba el menu a 2 fps; por palabras de 64 bits es ~8 veces mas rapido. */
#define HASH_ROTL32(x, r) (((x) << (r)) | ((x) >> (32 - (r))))
static uint64_t hash_bytes(const unsigned char* p, size_t n)
{
    /* 4 acumuladores de 32 bits independientes (estilo xxHash32): el build es x86 de 32 bits, donde el multiplicar de 64 bits del FNV
     * anterior se expande en varias imul encadenadas y la latencia manda (~0.1 ms por enlace de textura en un FX-8350). Aqui las
     * cuatro cadenas avanzan en paralelo con imul de 32 bits. Es solo deteccion de cambios de contenido dentro del proceso
     * (el hash no se guarda en disco); el resultado de 64 bits son dos plegados distintos de los 4 acumuladores. */
    const uint32_t P1 = 0x9E3779B1u, P2 = 0x85EBCA77u, P3 = 0xC2B2AE3Du, P4 = 0x27D4EB2Fu, P5 = 0x165667B1u;
    uint32_t v0 = P1 + P2, v1 = P2, v2 = 0u, v3 = 0u - P1, a, b, w;
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        memcpy(&w, p + i, 4);      v0 = HASH_ROTL32(v0 + w * P2, 13) * P1;
        memcpy(&w, p + i + 4, 4);  v1 = HASH_ROTL32(v1 + w * P2, 13) * P1;
        memcpy(&w, p + i + 8, 4);  v2 = HASH_ROTL32(v2 + w * P2, 13) * P1;
        memcpy(&w, p + i + 12, 4); v3 = HASH_ROTL32(v3 + w * P2, 13) * P1;
    }
    for (; i + 4 <= n; i += 4) { memcpy(&w, p + i, 4); v0 = HASH_ROTL32(v0 + w * P3, 17) * P4; }
    for (; i < n; i++) v1 = HASH_ROTL32(v1 + p[i] * P5, 11) * P1;
    a = HASH_ROTL32(v0, 1) + HASH_ROTL32(v1, 7) + HASH_ROTL32(v2, 12) + HASH_ROTL32(v3, 18) + (uint32_t)n;
    b = (v0 ^ HASH_ROTL32(v1, 9)) * P3 + (v2 ^ HASH_ROTL32(v3, 11)) * P4 + (uint32_t)(n >> 7);
    a ^= a >> 15; a *= P2; a ^= a >> 13; a *= P3; a ^= a >> 16;
    b ^= b >> 15; b *= P3; b ^= b >> 13; b *= P2; b ^= b >> 16;
    return ((uint64_t)b << 32) | a;
}

/* CLUT residente en la VRAM de la GS (CBP 0x3FF0, 1024 entradas RGBA con alfa 0..0x80). njSetPaletteData la sube desde palbuf; las
 * texturas PictFormat 5..8 NO usan el CLUT de su archivo: la GS lo lee de aqui con CBP = 0x3FF0 + (bank & 0x30) / 4 (juego de 256
 * entradas) y CSA = bank & 0xF (paleta de 16 para 4 bits). El orden de palbuf ya es el que ve la GS (ClutCopy deshace el swizzle). */
#define VRAM_CLUT_ENTRIES 1024u
static unsigned char vram_clut[VRAM_CLUT_ENTRIES * 4u];

static unsigned long long vram_clut_generation;

void pcTextureUploadVramClut(const unsigned int* entries)
{
    if (entries && memcmp(vram_clut, entries, sizeof(vram_clut)) != 0) {
        memcpy(vram_clut, entries, sizeof(vram_clut));
        vram_clut_generation++;
    }
}

/* Enlace repetido de la misma textura dentro de un frame (el menu dibuja cientos de quads con una textura de 512x512): la GS no
 * vuelve a leer nada, solo cambia TEX0; aqui se evita volver a hashear la imagen. Solo se salta la comprobacion si no hubo
 * recargas de texturas (pcTextureInvalidateSources), subidas de CLUT ni cambio de frame entre medias. */
static struct {
    const void* surface;
    unsigned int bank;
    unsigned long long frame, clut_generation;
    unsigned int texture;
    int valid;
} bind_memo;

/* Memoria del hash de la IMAGEN por frame, hasta 64 imagenes distintas. El hash del CLUT
 * (como mucho 1 KB) se recalcula SIEMPRE, asi un cambio de paleta se detecta exactamente igual que sin el memo; lo unico que se
 * omite es volver a recorrer la imagen (64 KB-1 MB) cada vez que el modelo de la sala cambia de textura (~100 veces por frame).
 * Misma suposicion documentada arriba para bind_memo: la imagen no cambia dentro de un frame sin una recarga de texturas
 * (pcTextureInvalidateSources). */
#define IMAGE_HASH_MEMO_N 64
static struct {
    const unsigned char* image;
    size_t size;
    unsigned long long frame;
    uint64_t hash;
    int valid;
} image_hash_memo[IMAGE_HASH_MEMO_N];

void pcTextureInvalidateSources(void)
{
    unsigned int k;
    bind_memo.valid = 0;
    for (k = 0; k < IMAGE_HASH_MEMO_N; k++) image_hash_memo[k].valid = 0;
}


static unsigned char clamp_byte(unsigned int x)
{
    return (unsigned char)(x > 255 ? 255 : x);
}

static void rgba32(const unsigned char* p, unsigned char* o)
{
    o[0] = p[0]; o[1] = p[1]; o[2] = p[2];
    o[3] = clamp_byte(((unsigned int)p[3] * 255u + 64u) / 128u);
}

static void color16(unsigned short v, unsigned char org_type, unsigned char* out)
{
    unsigned int r, g, b, a;
    if (org_type == 1) {
        r = (v & 31u) * 255u / 31u;
        g = ((v >> 5) & 63u) * 255u / 63u;
        b = ((v >> 11) & 31u) * 255u / 31u;
        a = 255;
    } else if (org_type == 2) {
        r = (v & 15u) * 17u;
        g = ((v >> 4) & 15u) * 17u;
        b = ((v >> 8) & 15u) * 17u;
        a = ((v >> 12) & 15u) * 17u;
    } else {
        r = (v & 31u) * 255u / 31u;
        g = ((v >> 5) & 31u) * 255u / 31u;
        b = ((v >> 10) & 31u) * 255u / 31u;
        a = (v & 0x8000u) ? 255u : 0u;
    }
    if (r == 0 && g == 0 && b == 0 && a != 0) a = 0;
    out[0] = clamp_byte(r); out[1] = clamp_byte(g); out[2] = clamp_byte(b);
    out[3] = (unsigned char)a;
}

static int build_palette(const TIM2_PICTUREHEADER* ph, const unsigned char* clut, int clut_in_vram,
                         unsigned char org_type, unsigned char* rgba, unsigned int palette_capacity)
{
    unsigned int i, n = ph->ClutColors;
    unsigned int type = clut_in_vram ? (unsigned int)TIM2_RGB32 : (ph->ClutType & 0x7Fu);
    /* CLUT de archivo en formato GS (CSM1): se permutan los bits 3 y 4 del indice (8 bits: 256 entradas; 4 bits: relleno a 32
     * palabras, ClutCopy toma 0..7 y 16..23). El CLUT de la VRAM ya esta en orden de indice. */
    int csm1 = !clut_in_vram && (ph->ClutType & 0x80u) == 0 &&
               ((ph->ImageType == TIM2_IDTEX8 && n >= 256) || (ph->ImageType == TIM2_IDTEX4 && ph->ClutSize >= 128));
    if (n == 0 || clut_in_vram) n = (ph->ImageType == TIM2_IDTEX4) ? 16u : 256u;
    if (n > palette_capacity) n = palette_capacity;
    if (type == TIM2_NONE || clut == NULL) return 0;

    for (i = 0; i < n; i++) {
        unsigned char* out = rgba + (size_t)i * 4u;
        const unsigned char* src;
        unsigned int si = csm1 ? ((i & 0xE7u) | ((i & 8u) << 1) | ((i & 16u) >> 1)) : i;
        if (type == TIM2_RGB32) {
            src = clut + (size_t)si * 4u;
            rgba32(src, out);
        } else if (type == TIM2_RGB24) {
            src = clut + (size_t)si * 3u;
            out[0] = src[0]; out[1] = src[1]; out[2] = src[2]; out[3] = 255;
        } else if (type == TIM2_RGB16) {
            unsigned short v;
            src = clut + (size_t)si * 2u;
            memcpy(&v, src, sizeof(v));
            color16(v, org_type, out);
        } else {
            return 0;
        }
    }
    return (int)n;
}

/* Clave de PCSX2 de una textura paletizada: XXH3-64 sobre los bloques de 256 bytes de la memoria de la GS que cubre la textura (en orden
 * de bloque: filas de bloques y, dentro, columnas), construidos aqui desde el raster de indices con las mismas tablas de columna que usa la
 * decodificacion. Bloques: 8 bits 16x16, 4 bits 32x16. Devuelve 0 si la textura no es multiplo de bloque o no es potencia de dos. */
static int hd_block_hash(const unsigned char* idx, unsigned int w, unsigned int h, int is8, unsigned long long* out)
{
    unsigned int bw = is8 ? 16u : 32u, x0, y0, xx, yy;
    XXH3_state_t* st;
    if (!idx || w < bw || h < 16u || (w % bw) || (h % 16u) || (w & (w - 1u)) || (h & (h - 1u))) return 0;
    st = XXH3_createState();
    if (!st) return 0;
    XXH3_64bits_reset(st);
    for (y0 = 0; y0 < h; y0 += 16u) for (x0 = 0; x0 < w; x0 += bw) {
        unsigned char blk[256];
        memset(blk, 0, sizeof blk);
        for (yy = 0; yy < 16u; yy++) for (xx = 0; xx < bw; xx++) {
            unsigned int v = idx[(size_t)(y0 + yy) * w + x0 + xx];
            if (is8) blk[col8[yy][xx]] = (unsigned char)v;
            else {
                unsigned int n = col4[yy][xx];
                blk[n >> 1] = (unsigned char)((n & 1u) ? (blk[n >> 1] | (unsigned)((v & 15u) << 4)) : (blk[n >> 1] | (v & 15u)));
            }
        }
        XXH3_64bits_update(st, blk, sizeof blk);
    }
    *out = XXH3_64bits_digest(st);
    XXH3_freeState(st);
    return 1;
}

/* Paleta tal como la ve la GS (32 bits crudos, orden de indice, alfa 0..0x80): la de la VRAM tal cual, o la del archivo TIM2 en RGB32 con
 * la misma permutacion CSM1 que build_palette. Devuelve el numero de entradas (16 u 256) o 0 si no se puede (paleta de 16/24 bits o corta). */
static unsigned int hd_raw_palette(const TIM2_PICTUREHEADER* ph, const unsigned char* clut, int clut_in_vram, unsigned char* out)
{
    int is8 = ph->ImageType == TIM2_IDTEX8;
    unsigned int want = is8 ? 256u : 16u, i;
    int csm1;
    if (!clut) return 0;
    if (clut_in_vram) { memcpy(out, clut, (size_t)want * 4u); return want; }
    if ((ph->ClutType & 0x7Fu) != (unsigned)TIM2_RGB32 || ph->ClutColors < want) return 0;
    csm1 = (ph->ClutType & 0x80u) == 0 && ((is8 && ph->ClutColors >= 256) || (!is8 && ph->ClutSize >= 128));
    for (i = 0; i < want; i++) {
        unsigned int si = csm1 ? ((i & 0xE7u) | ((i & 8u) << 1) | ((i & 16u) >> 1)) : i;
        memcpy(out + (size_t)i * 4u, clut + (size_t)si * 4u, 4);
    }
    return want;
}

static unsigned int hd_logged_lines;   /* lineas hd_textures: ya escritas (tope 3000) */

static unsigned int log2_pow2(unsigned int v) { unsigned int n = 0; while (v > 1u) { v >>= 1; n++; } return n; }

static int decode_tim2(const TIM2_PICTUREHEADER_EX* ext, const TIM2_PICTUREHEADER* ph,
                       const unsigned char* image, const unsigned char* clut, int clut_in_vram,
                       unsigned char* rgba, unsigned char* idx_out)
{
    unsigned int w = ph->ImageWidth, h = ph->ImageHeight, x, y;
    unsigned int bw = 0;
    size_t offset = 0;
    unsigned char palette[256 * 4];
    unsigned int palette_count = 0;

    if (w == 0 || h == 0 || w > 2048 || h > 2048 || image == NULL) return 0;
    init_tables();

    if (ph->ImageType == TIM2_IDTEX4 || ph->ImageType == TIM2_IDTEX8) {
        palette_count = (unsigned int)build_palette(ph, clut, clut_in_vram, ext->OrgColorType, palette,
                          ph->ImageType == TIM2_IDTEX4 ? 16u : 256u);
        if (palette_count == 0) return 0;
    }

    /* CLAUDE-FIX: Tim2_Image_Load sube la imagen con transferencias PSMT8/PSMT4/PSMCT32 desde memoria lineal; el swizzle
     * lo hace la GS al escribir. Los datos del archivo son raster LINEAL, no el layout de VRAM (antes se des-swizzleaba mal). */
    (void)bw; (void)offset;
    if (ph->ImageType == TIM2_RGB32) {
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            size_t o = ((size_t)y * w + x) * 4u;
            if (o + 4u > ph->ImageSize) return 0;
            rgba32(image + o, rgba + o);
        }
        return 1;
    }
    /* Ps2PxlconvCheck (ps2_loadtim2.c) convierte EN SITIO las texturas de 4/8 bits con 128 < w,h < 1024: el juego las sube luego
     * como imagen PSMCT32 (w/2 x h/2 para 8 bits, w/2 x h/4 para 4 bits, ver el antiguo cargador LoadToVram(...,0,...), ya retirado), de modo que
     * la memoria de la GS queda en layout PSMT8/PSMT4. Para decodificarlas: (1) swizzle PSMCT32 del raster -> memoria GS,
     * (2) lectura swizzle PSMT8/PSMT4 de esa memoria. Las pequenas (<=128) se suben lineales por PSMT8/PSMT4. */
    if ((ph->ImageType == TIM2_IDTEX8 || ph->ImageType == TIM2_IDTEX4) && w > 128 && h > 128 && w < 1024 && h < 1024) {
        int is8 = (ph->ImageType == TIM2_IDTEX8);
        unsigned int w32 = w / 2, h32 = is8 ? h / 2 : h / 4;
        unsigned int bw32 = w / 128;
        size_t mem_size = (size_t)w * h / (is8 ? 1u : 2u);
        size_t total = mem_size + 8192u;
        unsigned char* mem;
        if (bw32 == 0) bw32 = 1;
        if (ph->ImageSize < mem_size) return 0;
        mem = (unsigned char*)calloc(total, 1);
        if (!mem) return 0;
        for (y = 0; y < h32; y++) for (x = 0; x < w32; x++) {
            size_t o = addr32(bw32, x, y);
            if (o + 4u <= total) memcpy(mem + o, image + ((size_t)y * w32 + x) * 4u, 4);
        }
        bw = (w + 63u) / 64u;
        if (bw & 1u) bw++;
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            unsigned int index;
            size_t px = (size_t)y * w + x;
            if (is8) {
                offset = addr8(bw, x, y);
                index = (offset < total) ? mem[offset] : 0;
            } else {
                offset = addr4(bw, x, y);
                index = ((offset >> 1) < total) ? mem[offset >> 1] : 0;
                index = (offset & 1u) ? (index >> 4) : (index & 15u);
            }
            if (idx_out) idx_out[px] = (unsigned char)index;
            if (index >= palette_count) index = 0;
            memcpy(rgba + px * 4u, palette + (size_t)index * 4u, 4);
        }
        free(mem);
        return 1;
    }
    if (ph->ImageType == TIM2_IDTEX8) {
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            size_t o = (size_t)y * w + x;
            unsigned int index;
            if (o >= ph->ImageSize) return 0;
            index = image[o];
            if (idx_out) idx_out[o] = (unsigned char)index;
            if (index >= palette_count) index = 0;
            memcpy(rgba + o * 4u, palette + (size_t)index * 4u, 4);
        }
        return 1;
    }
    if (ph->ImageType == TIM2_IDTEX4) {
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            size_t o = (size_t)y * w + x;
            unsigned int index;
            if ((o >> 1) >= ph->ImageSize) return 0;
            index = image[o >> 1];
            index = (o & 1u) ? (index >> 4) : (index & 15u);
            if (idx_out) idx_out[o] = (unsigned char)index;
            if (index >= palette_count) index = 0;
            memcpy(rgba + o * 4u, palette + (size_t)index * 4u, 4);
        }
        return 1;
    }
    (void)ext;
    return 0;
}

static PcNativeTextureEntry* find_entry(unsigned int gindex, unsigned int bank)
{
    unsigned int i;
    for (i = 0; i < PC_TEX_CACHE_MAX; i++)
        if (texture_cache[i].used && texture_cache[i].gindex == gindex &&
            texture_cache[i].bank == bank) return &texture_cache[i];
    return NULL;
}

/* Entries are keyed by Gindex and bank and nothing frees them when a room is left, so after a few hours of play (about half
 * the game) the 4096 slots are all taken by textures of rooms that are gone. A full table used to make every later texture
 * fail: it was decoded, uploaded and thrown away again on every bind, and drawn with no texture (a room ran at a crawl). Now
 * the entry that was bound longest ago is evicted. Entries bound in the last 8 frames are never taken, so nothing the current
 * frame still draws goes away. */
static PcNativeTextureEntry* allocate_entry(void)
{
    unsigned int i, now, oldest_age = 0;
    PcNativeTextureEntry* oldest = NULL;
    static unsigned int evictions;

    for (i = 0; i < PC_TEX_CACHE_MAX; i++)
        if (!texture_cache[i].used) return &texture_cache[i];

    now = pcRendererFrameNumber();
    for (i = 0; i < PC_TEX_CACHE_MAX; i++) {
        unsigned int age = now - texture_cache[i].last_frame;
        if (age > 8u && (oldest == NULL || age > oldest_age)) {
            oldest = &texture_cache[i];
            oldest_age = age;
        }
    }
    if (oldest == NULL) return NULL;

    if (evictions++ == 0)
        pcLog("native texture: the %d-entry cache is full; evicting the least recently bound texture from now on", PC_TEX_CACHE_MAX);
    if (oldest->texture != 0) pcRendererDeleteTexture(oldest->texture);
    memset(oldest, 0, sizeof(*oldest));
    return oldest;
}

/* log each (gindex, reason) once: the same texture is requested every frame */
static int log_once(unsigned int gindex, unsigned int reason)
{
    static unsigned int seen[512][2];
    static unsigned int count;
    unsigned int i;
    for (i = 0; i < count; i++)
        if (seen[i][0] == gindex && seen[i][1] == reason) return 0;
    if (count < 512) { seen[count][0] = gindex; seen[count][1] = reason; count++; }
    return 1;
}

/* Diagnostico (desactivado por defecto): RECVX_TEXDUMP=1 vuelca las primeras 16 texturas decodificadas como BMP y registra
 * cabecera/paleta; RECVX_TEXDUMP=all hasta 400; RECVX_TEXDUMP_GINDEX=n las primeras 8 versiones de esa Gindex. */
static void debug_dump_texture(const TIM2_PICTUREHEADER_EX* ext, const TIM2_PICTUREHEADER* ph,
                               const unsigned char* image, const unsigned char* clut,
                               const unsigned char* rgba, unsigned int bank)
{
    static int dumped;
    char name[96];
    FILE* f;
    unsigned int w = ph->ImageWidth, h = ph->ImageHeight, y, x, k;
    const char* env = getenv("RECVX_TEXDUMP");
    unsigned char hdr[54];
    int row_bytes, pad;
    unsigned int fsize;
    char hex[3 * 32 + 1], chex[3 * 32 + 1];
    const char* want = getenv("RECVX_TEXDUMP_GINDEX");   /* volcar tambien las primeras 8 versiones de esta Gindex */
    static int dumped_want;
    int idx;
    int is_want = want && (unsigned int)strtoul(want, NULL, 10) == ext->Gindex && dumped_want < 8;
    if (is_want) { dumped_want++; }
    else if (dumped >= ((env && strcmp(env, "all") == 0) ? 400 : 16) || !env || env[0] == '0' || env[0] == 0) return;   /* RECVX_TEXDUMP=all: hasta 400 */
    if (!is_want) dumped++;
    idx = is_want ? 100 + dumped_want : dumped;
    for (k = 0; k < 32; k++) {
        snprintf(hex + k * 3, 4, "%02x ", image[k]);
        snprintf(chex + k * 3, 4, "%02x ", clut ? clut[k] : 0);
    }
    pcLog("texdump #%d: Gindex=%u PictFormat=%u ImageType=%u ClutType=%u ClutColors=%u ImageSize=%u ClutSize=%u HeaderSize=%u %ux%u bank=%u clampflag=%u",
          idx, ext->Gindex, (unsigned int)ext->PictFormat, (unsigned int)ph->ImageType, (unsigned int)ph->ClutType,
          (unsigned int)ph->ClutColors, (unsigned int)ph->ImageSize, (unsigned int)ph->ClutSize, (unsigned int)ph->HeaderSize,
          w, h, bank, (unsigned int)ext->ClampFlag);
    pcLog("texdump #%d: image[0..31]=%s", idx, hex);
    pcLog("texdump #%d: clut[0..31]=%s", idx, chex);
    {   /* bytes no nulos del TIM2 crudo por banda de 32 filas: distingue "el archivo no trae esas filas" de "las decodifique mal" */
        char bands[16 * 12 + 1];
        unsigned int per_row = h ? (unsigned int)ph->ImageSize / h : 0, b, n, i, len = 0;
        bands[0] = 0;
        for (b = 0; b < h / 32 && b < 16 && per_row; b++) {
            for (n = 0, i = 0; i < per_row * 32; i++) n += image[b * per_row * 32 + i] != 0;
            len += (unsigned int)snprintf(bands + len, sizeof(bands) - len, "%u ", n);
        }
        pcLog("texdump #%d: raw nonzero bytes per 32-row band: %s", idx, bands);
    }
    row_bytes = (int)(w * 3u); pad = (4 - (row_bytes & 3)) & 3;
    fsize = (unsigned int)(54 + (row_bytes + pad) * (int)h);
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M'; memcpy(hdr + 2, &fsize, 4); hdr[10] = 54; hdr[14] = 40;
    memcpy(hdr + 18, &w, 4); memcpy(hdr + 22, &h, 4); hdr[26] = 1; hdr[28] = 24;
    snprintf(name, sizeof(name), "recvx_tex_%02d_g%u_f%u.bmp", idx, ext->Gindex, (unsigned int)ext->PictFormat);
    f = fopen(name, "wb");
    if (!f) return;
    fwrite(hdr, 1, 54, f);
    for (y = h; y-- > 0;) {
        unsigned char zero[4] = {0, 0, 0, 0};
        for (x = 0; x < w; x++) {
            const unsigned char* px = rgba + ((size_t)y * w + x) * 4u;
            unsigned char bgr[3] = { px[2], px[1], px[0] };
            fwrite(bgr, 1, 3, f);
        }
        if (pad) fwrite(zero, 1, (size_t)pad, f);
    }
    fclose(f);
}

/* CLAUDE-NOTE[N9][TpFlag y PictFormat 5..8 ya no se rechazan]: puntos de rechazo que dejan bind(0) y hacen que los primitivos con textura se omitan o salgan planos:
 *   - pSurface NULL, FileId != "TIM2", FormatId > 1, PictFormat 5..8
 *   - ext->TpFlag != 0  <- el codigo original TRATABA este caso (Ps2_tex_load_tp_cancel + Ps2TexLoad), aqui se rechaza
 *   - cabecera mal formada / decode_tim2() sin soporte
 * Cada rechazo solo hace pcLog(); buscar "native texture:" en recvx.log. Si aparece para casi todo, esta es la causa.
 * CLAUDE-NOTE[N11]: pcRendererConfigureTexture() cambia filtro/wrap de la textura COMPARTIDA en cada carga, asi que el
 * sampler depende de quien la cargo ultima. */
static int native_texture_load_impl(NJS_TEXMEMLIST* addr);

/* Texturas nuevas (fallo de cache) repartidas entre la carga de sala (entre "bytes expanded" y "free after setup") y el juego. Solo cuentas: el
 * resumen sale en el log en la siguiente carga de sala. */
extern double pcOsTime(void);
static int room_phase;
static unsigned int new_load_n, new_play_n;
static double new_load_ms, new_play_ms, new_play_max_ms;

/* Precalentado de la sala (INI tex_prewarm, defecto 0): las texturas nativas se creaban de forma perezosa en el primer dibujo que las
 * usaba, ya con la sala en pantalla (el resumen por sala marcaba 0 durante la carga y decenas ya en juego, con tirones de hasta 100 ms).
 * pcTexturePrewarmRoom las crea al final de la carga. prewarm_mode hace que native_texture_load_impl cree y cachee la textura pero no
 * toque el estado de enlace del renderer. Contadores: creadas, usadas despues en juego (acierto) y recreadas porque la paleta o el
 * banco cambiaron (obsoletas). */
static int prewarm_mode;
static unsigned int prewarm_made, prewarm_hit, prewarm_stale;
static double prewarm_ms;
static unsigned int prewarm_queued, prewarm_late;

/* Asynchronous TIM2 decode jobs. The worker receives private snapshots only:
 * it never reads game-owned texture memory and never touches the renderer/cache. */
#define PC_TEX_PREWARM_MAX_JOBS 128u
#define PC_TEX_PREWARM_MAX_BYTES (64u * 1024u * 1024u)
/* External replacement images are optional worker outputs. Bound retained decoded
 * replacements separately so a room with many HD assets cannot consume unbounded RAM. */
#define PC_TEX_PREWARM_MAX_EXTRA_BYTES (64u * 1024u * 1024u)
#define PC_TEX_PREWARM_MAX_EXTRA_IMAGE_BYTES (32u * 1024u * 1024u)

enum
{
    PC_TEX_JOB_QUEUED = 0,
    PC_TEX_JOB_RUNNING = 1,
    PC_TEX_JOB_DONE = 2
};

typedef struct PcTextureDecodeJob
{
    struct PcTextureDecodeJob* next;
    TIM2_PICTUREHEADER_EX ext;
    TIM2_PICTUREHEADER ph;
    unsigned char* image;
    unsigned char* clut;
    unsigned char* rgba;
    unsigned char* hd_idx;
    unsigned char* hd_rgba;
    unsigned char* replace_rgba;
    size_t image_size;
    size_t clut_size;
    size_t pixels;
    size_t alloc_bytes;
    size_t external_alloc_bytes;
    int hd_width, hd_height;
    int replace_width, replace_height;
    int hd_lookup_done;
    double external_ms;
    uint64_t image_hash;
    uint64_t clut_hash;
    unsigned int gindex;
    unsigned int bank;
    int clut_in_vram;
    int decoded_ok;
    double decode_ms;
    SDL_AtomicInt state;
    SDL_AtomicInt discard;
} PcTextureDecodeJob;

extern double pcOsTime(void);

static PcTextureDecodeJob* texture_pending_jobs;
static size_t texture_pending_bytes;
static unsigned int texture_pending_count;
static int texture_pending_atexit_registered;
static SDL_Mutex* texture_external_mutex;
static size_t texture_external_bytes;

static int texture_external_reserve(PcTextureDecodeJob* job, size_t bytes)
{
    int ok = 0;

    if (job == NULL || texture_external_mutex == NULL || bytes == 0 ||
        bytes > PC_TEX_PREWARM_MAX_EXTRA_IMAGE_BYTES)
        return 0;

    SDL_LockMutex(texture_external_mutex);
    if (texture_external_bytes <= PC_TEX_PREWARM_MAX_EXTRA_BYTES &&
        bytes <= PC_TEX_PREWARM_MAX_EXTRA_BYTES - texture_external_bytes)
    {
        texture_external_bytes += bytes;
        job->external_alloc_bytes += bytes;
        ok = 1;
    }
    SDL_UnlockMutex(texture_external_mutex);

    return ok;
}

static void texture_external_release(size_t bytes)
{
    if (bytes == 0 || texture_external_mutex == NULL)
        return;

    SDL_LockMutex(texture_external_mutex);
    if (texture_external_bytes >= bytes)
        texture_external_bytes -= bytes;
    else
        texture_external_bytes = 0;
    SDL_UnlockMutex(texture_external_mutex);
}

static size_t texture_rgba_bytes(int width, int height)
{
    if (width <= 0 || height <= 0 ||
        (size_t)width > SIZE_MAX / (size_t)height / 4u)
        return 0;
    return (size_t)width * (size_t)height * 4u;
}

static void texture_decode_job_free(PcTextureDecodeJob* job)
{
    if (job == NULL) return;
    free(job->image);
    free(job->clut);
    free(job->rgba);
    free(job->hd_idx);
    free(job->hd_rgba);
    pcTexReplaceFree(job->replace_rgba);
    texture_external_release(job->external_alloc_bytes);
    free(job);
}

static void texture_pending_unlink(PcTextureDecodeJob** link)
{
    PcTextureDecodeJob* job = *link;
    *link = job->next;
    if (texture_pending_bytes >= job->alloc_bytes)
        texture_pending_bytes -= job->alloc_bytes;
    else
        texture_pending_bytes = 0;
    if (texture_pending_count != 0)
        texture_pending_count--;
    job->next = NULL;
}

static void texture_pending_cleanup_done(void)
{
    PcTextureDecodeJob** link = &texture_pending_jobs;

    while (*link != NULL)
    {
        PcTextureDecodeJob* job = *link;
        if (SDL_GetAtomicInt(&job->state) == PC_TEX_JOB_DONE &&
            SDL_GetAtomicInt(&job->discard))
        {
            texture_pending_unlink(link);
            texture_decode_job_free(job);
        }
        else
        {
            link = &job->next;
        }
    }
}

static void texture_pending_clear(void)
{
    PcTextureDecodeJob* job;

    /* The previous room's source buffers may already have been recycled. Jobs
     * only own snapshots, but finish them before releasing those snapshots. */
    pcJobsWaitIdle();

    while ((job = texture_pending_jobs) != NULL)
    {
        texture_pending_jobs = job->next;
        texture_decode_job_free(job);
    }

    texture_pending_bytes = 0;
    texture_pending_count = 0;
}

static void texture_pending_shutdown(void)
{
    texture_pending_clear();
    if (texture_external_mutex != NULL)
    {
        SDL_DestroyMutex(texture_external_mutex);
        texture_external_mutex = NULL;
        texture_external_bytes = 0;
    }
}

static int texture_pending_contains(unsigned int gindex, unsigned int bank)
{
    PcTextureDecodeJob* job;
    for (job = texture_pending_jobs; job != NULL; job = job->next)
        if (job->gindex == gindex && job->bank == bank)
            return 1;
    return 0;
}

static void texture_pending_discard(unsigned int gindex, unsigned int bank)
{
    PcTextureDecodeJob* job;
    for (job = texture_pending_jobs; job != NULL; job = job->next)
    {
        if (job->gindex == gindex && job->bank == bank)
        {
            SDL_SetAtomicInt(&job->discard, 1);
            break;
        }
    }
    texture_pending_cleanup_done();
}

static PcTextureDecodeJob* texture_pending_take(
    unsigned int gindex, unsigned int bank, uint64_t image_hash, uint64_t clut_hash,
    const TIM2_PICTUREHEADER_EX* ext, const TIM2_PICTUREHEADER* ph, int clut_in_vram)
{
    PcTextureDecodeJob** link = &texture_pending_jobs;

    while (*link != NULL)
    {
        PcTextureDecodeJob* job = *link;
        int state;

        if (job->gindex != gindex || job->bank != bank)
        {
            link = &job->next;
            continue;
        }

        state = SDL_GetAtomicInt(&job->state);
        if (state != PC_TEX_JOB_DONE)
        {
            SDL_SetAtomicInt(&job->discard, 1);
            prewarm_late++;
            return NULL;
        }

        texture_pending_unlink(link);

        if (SDL_GetAtomicInt(&job->discard) ||
            !job->decoded_ok ||
            job->image_hash != image_hash || job->clut_hash != clut_hash ||
            job->image_size != ph->ImageSize ||
            job->clut_in_vram != clut_in_vram ||
            job->ext.FormatId != ext->FormatId ||
            job->ext.PictFormat != ext->PictFormat ||
            job->ext.OrgColorType != ext->OrgColorType ||
            job->ph.ImageType != ph->ImageType ||
            job->ph.ClutType != ph->ClutType ||
            job->ph.ClutColors != ph->ClutColors ||
            job->ph.ImageSize != ph->ImageSize ||
            job->ph.ImageWidth != ph->ImageWidth ||
            job->ph.ImageHeight != ph->ImageHeight ||
            job->ph.ClutSize != ph->ClutSize)
        {
            prewarm_stale++;
            texture_decode_job_free(job);
            return NULL;
        }

        return job;
    }

    return NULL;
}

static void texture_decode_job_run(void* userdata)
{
    PcTextureDecodeJob* job = (PcTextureDecodeJob*)userdata;
    double t0;

    SDL_SetAtomicInt(&job->state, PC_TEX_JOB_RUNNING);

    if (!SDL_GetAtomicInt(&job->discard))
    {
        t0 = pcOsTime();
        job->image_hash = hash_bytes(job->image, job->image_size);
        job->clut_hash = hash_bytes(job->clut, job->clut_size);
        job->decoded_ok = decode_tim2(&job->ext, &job->ph, job->image, job->clut,
                                      job->clut_in_vram, job->rgba, job->hd_idx);
        job->decode_ms = (pcOsTime() - t0) * 1000.0;

        /* Continue preparing the texture off-thread. Only immutable TIM2 snapshots
         * and private output buffers are touched here; renderer/cache state stays main-thread. */
        if (job->decoded_ok && !SDL_GetAtomicInt(&job->discard))
        {
            t0 = pcOsTime();

            if (texture_external_mutex != NULL && job->hd_idx != NULL && pcHdTexWorkerEnabled())
            {
                unsigned long long tex_hash = 0;
                unsigned char hd_pal[1024];
                unsigned int pal_count = hd_raw_palette(&job->ph, job->clut,
                                                         job->clut_in_vram, hd_pal);
                if (pal_count != 0 &&
                    hd_block_hash(job->hd_idx, job->ph.ImageWidth, job->ph.ImageHeight,
                                  job->ph.ImageType == TIM2_IDTEX8, &tex_hash))
                {
                    unsigned long long clut_hash = XXH3_64bits(hd_pal, (size_t)pal_count * 4u);
                    unsigned int bits =
                        ((job->ph.ImageType == TIM2_IDTEX8) ? 0x13u : 0x14u) |
                        (log2_pow2(job->ph.ImageWidth) << 6) |
                        (log2_pow2(job->ph.ImageHeight) << 10);
                    int w = 0, h = 0;
                    unsigned char* px = pcHdTexLoadForWorker(tex_hash, clut_hash, bits, &w, &h);
                    size_t bytes = texture_rgba_bytes(w, h);

                    if (px != NULL && texture_external_reserve(job, bytes))
                    {
                        job->hd_rgba = px;
                        job->hd_width = w;
                        job->hd_height = h;
                        job->hd_lookup_done = 1;
                    }
                    else
                    {
                        free(px);  /* main thread retries lookup if the worker could not retain the image */
                    }
                }
            }

            if (texture_external_mutex != NULL && job->hd_rgba == NULL && !SDL_GetAtomicInt(&job->discard))
            {
                int w = 0, h = 0;
                unsigned char* px = pcTexReplaceLoadForWorker(
                    job->gindex, job->ext.PictFormat, job->bank, job->rgba,
                    job->ph.ImageWidth, job->ph.ImageHeight, (unsigned long long)job->image_hash,
                    &w, &h);
                size_t bytes = texture_rgba_bytes(w, h);

                if (px != NULL && texture_external_reserve(job, bytes))
                {
                    job->replace_rgba = px;
                    job->replace_width = w;
                    job->replace_height = h;
                }
                else
                {
                    pcTexReplaceFree(px);
                }
            }

            job->external_ms = (pcOsTime() - t0) * 1000.0;
        }
    }

    SDL_SetAtomicInt(&job->state, PC_TEX_JOB_DONE);
}

static PcTextureDecodeJob* texture_decode_job_create(NJS_TEXMEMLIST* addr)
{
    const TIM2_PICTUREHEADER_EX* ext;
    const TIM2_PICTUREHEADER* ph;
    const unsigned char* image;
    const unsigned char* clut;
    size_t pixels, bytes;
    size_t image_size, clut_size;
    int clut_in_vram = 0;
    int want_hd_idx = 0;
    PcTextureDecodeJob* job;

    if (addr == NULL || addr->texinfo.texsurface.pSurface == NULL)
        return NULL;

    ext = (const TIM2_PICTUREHEADER_EX*)addr->texinfo.texsurface.pSurface;
    if (memcmp(ext->FileId, "TIM2", 4) != 0 || ext->FormatId > 1)
        return NULL;

    ph = (const TIM2_PICTUREHEADER*)((const unsigned char*)ext + ((ext->FormatId != 0) ? 128 : 16));
    if (ph->HeaderSize < sizeof(TIM2_PICTUREHEADER) ||
        ph->ImageSize == 0 ||
        ph->ImageWidth == 0 || ph->ImageHeight == 0 ||
        ph->TotalSize < ph->HeaderSize ||
        ph->ImageSize > ph->TotalSize - ph->HeaderSize ||
        ph->ClutSize > ph->TotalSize - ph->HeaderSize - ph->ImageSize)
        return NULL;

    image = (const unsigned char*)ph + ph->HeaderSize;
    clut = image + ph->ImageSize;
    image_size = ph->ImageSize;
    clut_size = ph->ClutSize;

    if (ext->PictFormat >= 5 && ext->PictFormat <= 8 &&
        (ph->ImageType == TIM2_IDTEX4 || ph->ImageType == TIM2_IDTEX8))
    {
        unsigned int first = ((addr->bank >> 4) & 3u) * 256u +
            (ph->ImageType == TIM2_IDTEX4 ? (addr->bank & 0xFu) * 16u : 0u);
        clut = vram_clut + (size_t)first * 4u;
        clut_size = (size_t)(ph->ImageType == TIM2_IDTEX4 ? 16u : 256u) * 4u;
        clut_in_vram = 1;
    }

    pixels = (size_t)ph->ImageWidth * (size_t)ph->ImageHeight;
    if (pixels == 0 || pixels > (size_t)2048 * 2048 || pixels > SIZE_MAX / 4u)
        return NULL;

    if (pcHdTexWantKeys() &&
        (ph->ImageType == TIM2_IDTEX4 || ph->ImageType == TIM2_IDTEX8) &&
        (clut_in_vram || (ph->ClutType & 0x7Fu) == (unsigned)TIM2_RGB32))
        want_hd_idx = 1;
    /* Capture replacement settings and the executable-relative texture path on the main thread. */
    pcTexReplaceInit();

    bytes = sizeof(*job);
    if (image_size > SIZE_MAX - bytes) return NULL;
    bytes += image_size;
    if (clut_size > SIZE_MAX - bytes) return NULL;
    bytes += clut_size;
    if (pixels * 4u > SIZE_MAX - bytes) return NULL;
    bytes += pixels * 4u;
    if (want_hd_idx)
    {
        if (pixels > SIZE_MAX - bytes) return NULL;
        bytes += pixels;
    }

    if (texture_pending_count >= PC_TEX_PREWARM_MAX_JOBS ||
        texture_pending_bytes > PC_TEX_PREWARM_MAX_BYTES ||
        bytes > PC_TEX_PREWARM_MAX_BYTES - texture_pending_bytes)
        return NULL;

    job = (PcTextureDecodeJob*)calloc(1, sizeof(*job));
    if (job == NULL) return NULL;

    job->ext = *ext;
    job->ph = *ph;
    job->image_size = image_size;
    job->clut_size = clut_size;
    job->pixels = pixels;
    job->gindex = ext->Gindex;
    job->bank = addr->bank;
    job->clut_in_vram = clut_in_vram;

    job->image = (unsigned char*)malloc(image_size);
    job->clut = clut_size ? (unsigned char*)malloc(clut_size) : NULL;
    job->rgba = (unsigned char*)malloc(pixels * 4u);
    if (want_hd_idx)
        job->hd_idx = (unsigned char*)malloc(pixels);

    if (job->image == NULL || (clut_size != 0 && job->clut == NULL) ||
        job->rgba == NULL)
    {
        texture_decode_job_free(job);
        return NULL;
    }

    memcpy(job->image, image, image_size);
    if (clut_size != 0) memcpy(job->clut, clut, clut_size);
    job->alloc_bytes = sizeof(*job) + image_size + clut_size + pixels * 4u +
        (job->hd_idx != NULL ? pixels : 0u);

    SDL_SetAtomicInt(&job->state, PC_TEX_JOB_QUEUED);
    SDL_SetAtomicInt(&job->discard, 0);
    return job;
}

static void texture_pending_add(PcTextureDecodeJob* job)
{
    job->next = texture_pending_jobs;
    texture_pending_jobs = job;
    texture_pending_bytes += job->alloc_bytes;
    texture_pending_count++;
}

void pcTextureRoomPhase(int loading)
{
    if (loading && pcJobsEnabled())
    {
        /* Finish/free the previous room's private decode snapshots while the
         * game is already in its room-transition path. */
        texture_pending_clear();
    }
    room_phase = loading ? 1 : 0;
}


void pcTextureRoomSummary(void)
{
    if (new_load_n + new_play_n != 0u)
        pcLog("texturas nuevas desde la carga anterior: %u durante la carga (%.1f ms), %u ya en juego (%.1f ms, la peor %.1f ms)",
              new_load_n, new_load_ms, new_play_n, new_play_ms, new_play_max_ms);
    if (prewarm_queued != 0u)
        pcLog("texturas en segundo plano: encoladas %u; llegadas tarde al primer uso %u; obsoletas %u",
              prewarm_queued, prewarm_late, prewarm_stale);
    if (prewarm_made != 0u)
        pcLog("texturas precalentadas: %u decodificadas y subidas (%.1f ms CPU); usadas por el juego: %u",
              prewarm_made, prewarm_ms, prewarm_hit);
    new_load_n = new_play_n = 0u;
    new_load_ms = new_play_ms = new_play_max_ms = 0.0;
    prewarm_made = prewarm_hit = prewarm_stale = prewarm_queued = prewarm_late = 0u;
    prewarm_ms = 0.0;
}

/* Crea, al final de la carga de una sala, las texturas nativas de todas las entradas registradas por njLoadTexture que aun no estan en la
 * cache (decodifica y sube a la GPU, sin enlazar nada). Las entradas ya cacheadas se saltan sin hashear: el enlace normal las valida. Las de
 * paleta en la VRAM usan el banco y la CLUT que haya ahora; si despues cambian, el enlace normal recrea la textura (cuenta como obsoleta). */
extern NJS_TEXMEMLIST* Ps2_tex_info;
extern unsigned int Ps2_texmemlist_num;

void pcTexturePrewarmRoom(void)
{
    static int enabled = -1;
    unsigned int i, made = 0;
    double t0;

    if (enabled < 0) enabled = pcIniGetInt("tex_prewarm", pcJobsEnabled() ? pcIniGetInt("multithread", 0) : 0) != 0;
    if (!enabled || Ps2_tex_info == NULL) return;

    t0 = pcOsTime();

    if (pcJobsEnabled())
    {
        init_tables();
        if (!texture_pending_atexit_registered)
        {
            if (atexit(texture_pending_shutdown) == 0)
                texture_pending_atexit_registered = 1;
        }

        if (texture_external_mutex == NULL)
        {
            texture_external_mutex = SDL_CreateMutex();
            if (texture_external_mutex == NULL)
                pcLog("texturas: no se pudo crear el mutex de memoria auxiliar; solo se precalentara TIM2");
        }

        for (i = 0; i < Ps2_texmemlist_num; i++)
        {
            NJS_TEXMEMLIST* addr = &Ps2_tex_info[i];
            const TIM2_PICTUREHEADER_EX* ext;
            PcTextureDecodeJob* job;

            if (addr->count == 0 || addr->texinfo.texsurface.pSurface == NULL) continue;
            ext = (const TIM2_PICTUREHEADER_EX*)addr->texinfo.texsurface.pSurface;
            if (memcmp(ext->FileId, "TIM2", 4) != 0 || ext->FormatId > 1) continue;
            if (find_entry(ext->Gindex, addr->bank) != NULL) continue;
            if (texture_pending_contains(ext->Gindex, addr->bank)) continue;

            job = texture_decode_job_create(addr);
            if (job == NULL) continue;

            if (pcJobsSubmit(texture_decode_job_run, job))
            {
                texture_pending_add(job);
                made++;
            }
            else
            {
                texture_decode_job_free(job);
            }
        }

        prewarm_queued += made;
        pcLog("texturas: %u decodificaciones TIM2 en segundo plano encoladas de %u entradas (%.1f ms de preparacion)",
              made, Ps2_texmemlist_num, (pcOsTime() - t0) * 1000.0);
        return;
    }

    prewarm_mode = 1;
    for (i = 0; i < Ps2_texmemlist_num; i++) {
        NJS_TEXMEMLIST* addr = &Ps2_tex_info[i];
        const TIM2_PICTUREHEADER_EX* ext;
        if (addr->count == 0 || addr->texinfo.texsurface.pSurface == NULL) continue;
        ext = (const TIM2_PICTUREHEADER_EX*)addr->texinfo.texsurface.pSurface;
        if (memcmp(ext->FileId, "TIM2", 4) != 0 || ext->FormatId > 1) continue;
        if (find_entry(ext->Gindex, addr->bank) != NULL) continue;
        if (native_texture_load_impl(addr)) made++;
    }
    prewarm_mode = 0;
    prewarm_made += made;
    prewarm_ms += (pcOsTime() - t0) * 1000.0;
    pcLog("texturas precalentadas al final de la carga: %u de %u entradas (%.1f ms)", made, Ps2_texmemlist_num, (pcOsTime() - t0) * 1000.0);
}


/* Perfil (profile_game=1): CPU de pcNativeTextureLoad por frame, repartido en hash de contenido, decodificacion+subida y enlace. */
static double tex_ms_total, tex_ms_hash, tex_ms_new, tex_ms_bind;
static unsigned tex_calls, tex_calls_new, tex_logged_frame;

int pcNativeTextureLoad(NJS_TEXMEMLIST* addr)
{
    int result;
    double t0;
    if (pcPerfOn() && !pcGameProfileEnabled()) {
        extern double pcOsTime(void);
        t0 = pcOsTime();
        result = native_texture_load_impl(addr);
        t0 = (pcOsTime() - t0) * 1000.0;
        if (t0 > 2.0) pcPerfEvent("texture_load", t0, "");
        return result;
    }
    if (!pcGameProfileEnabled()) return native_texture_load_impl(addr);
    t0 = pcGameProfileNowMs();
    result = native_texture_load_impl(addr);
    tex_ms_total += pcGameProfileNowMs() - t0;
    tex_calls++;
    {
        unsigned int frame = pcRendererFrameNumber();
        if (frame % 120 == 0 && frame != tex_logged_frame) {
            tex_logged_frame = frame;
            pcLog("PROFILE texture bind (CPU, ms acumulados en 120 frames /120): total %.2f | hash %.2f | decodificar+subir %.2f (%u nuevas) | enlazar+sampler %.2f | %.1f binds/frame",
                  tex_ms_total / 120.0, tex_ms_hash / 120.0, tex_ms_new / 120.0, tex_calls_new, tex_ms_bind / 120.0, (double)tex_calls / 120.0);
            tex_ms_total = tex_ms_hash = tex_ms_new = tex_ms_bind = 0.0;
            tex_calls = tex_calls_new = 0;
        }
    }
    return result;
}

static int native_texture_load_impl(NJS_TEXMEMLIST* addr)
{
    TIM2_PICTUREHEADER_EX* ext;
    TIM2_PICTUREHEADER* ph;
    const unsigned char* image;
    const unsigned char* clut;
    unsigned char* rgba;
    size_t pixels, image_size, clut_size;
    uint64_t ih, ch;
    unsigned int gindex, bank;
    PcNativeTextureEntry* entry;
    unsigned int texture;
    int linear = 1, wrap_u = 1, wrap_v = 1;
    int clut_in_vram = 0;
    double bind_t0 = 0.0;
    int decoded_ok;
    int from_predecoded = 0;
    double predecoded_ms = 0.0;
    unsigned char* hd_idx = NULL;
    unsigned char* predecoded_hd = NULL;
    unsigned char* predecoded_replace = NULL;
    int predecoded_hd_w = 0, predecoded_hd_h = 0;
    int predecoded_replace_w = 0, predecoded_replace_h = 0;
    int predecoded_hd_lookup_done = 0;
    size_t predecoded_external_bytes = 0;
    PcTextureDecodeJob* decode_job;

    texture_pending_cleanup_done();

    if (addr == NULL || addr->texinfo.texsurface.pSurface == NULL) {
        pcRendererBindTexture(0);
        pcLog("native texture: null TIM2 source");
        return 0;
    }

    ext = (TIM2_PICTUREHEADER_EX*)addr->texinfo.texsurface.pSurface;
    if (memcmp(ext->FileId, "TIM2", 4) != 0 || ext->FormatId > 1) {
        /* TpFlag is a PS2 "already resident in VRAM" bookkeeping flag, not a texture property: never reject on it. */
        pcRendererBindTexture(0);
        if (log_once(ext->Gindex, 1))
            pcLog("native texture: bad TIM2 header (Gindex %u FileId %02x%02x%02x%02x FormatId %u PictFormat %u)",
                  ext->Gindex, ext->FileId[0], ext->FileId[1], ext->FileId[2], ext->FileId[3],
                  (unsigned int)ext->FormatId, (unsigned int)ext->PictFormat);
        return 0;
    }
    /* PictFormat 5..8 are the game's non-VQ textures. They used to be rejected outright (114k rejections per
     * 4600 frames in gameplay: characters/objects drew flat). Try to decode them as plain indexed/RGB TIM2. */

    ph = (TIM2_PICTUREHEADER*)((unsigned char*)ext + ((ext->FormatId != 0) ? 128 : 16));
    if (ph->HeaderSize < sizeof(TIM2_PICTUREHEADER) ||
        ph->ImageSize == 0 ||
        ph->ImageWidth == 0 || ph->ImageHeight == 0 ||
        ph->TotalSize < ph->HeaderSize ||
        ph->ImageSize > ph->TotalSize - ph->HeaderSize ||
        ph->ClutSize > ph->TotalSize - ph->HeaderSize - ph->ImageSize) {
        pcRendererBindTexture(0);
        if (log_once(ext->Gindex, 3)) pcLog("native texture: malformed TIM2 payload (Gindex %u)", ext->Gindex);
        return 0;
    }

    if (ext->PictFormat >= 5 && ext->PictFormat <= 8 && log_once(ext->Gindex, 2))
        pcLog("native texture: non-VQ PictFormat=%u Gindex=%u ImageType=%u ClutType=%u %ux%u bank=%u",
              (unsigned int)ext->PictFormat, ext->Gindex, (unsigned int)ph->ImageType, (unsigned int)ph->ClutType,
              (unsigned int)ph->ImageWidth, (unsigned int)ph->ImageHeight, (unsigned int)addr->bank);

    image = (const unsigned char*)ph + ph->HeaderSize;
    clut = image + ph->ImageSize;

    {
        PcRenderTargetEntry* render_target = find_render_target(image);
        if (render_target != NULL &&
            render_target->width == ph->ImageWidth && render_target->height == ph->ImageHeight &&
            ph->ImageType == TIM2_RGB32 &&
            (size_t)ph->ImageSize >= (size_t)ph->ImageWidth * (size_t)ph->ImageHeight * 4u &&
            render_target->copied && render_target->texture != 0) {
            texture = render_target->texture;
            goto bind;
        }
    }
    image_size = ph->ImageSize;
    clut_size = ph->ClutSize;
    gindex = ext->Gindex;
    bank = addr->bank;
    if (ext->PictFormat >= 5 && ext->PictFormat <= 8 && (ph->ImageType == TIM2_IDTEX4 || ph->ImageType == TIM2_IDTEX8)) {
        /* Paleta de la VRAM (ver vram_clut): juego de 256 entradas (bank & 0x30) y, con 4 bits, paleta de 16 (bank & 0xF). */
        unsigned int first = ((bank >> 4) & 3u) * 256u + (ph->ImageType == TIM2_IDTEX4 ? (bank & 0xFu) * 16u : 0u);
        clut = vram_clut + (size_t)first * 4u;
        clut_size = (size_t)(ph->ImageType == TIM2_IDTEX4 ? 16u : 256u) * 4u;
        clut_in_vram = 1;
    }
    if (bind_memo.valid && bind_memo.surface == (const void*)ext && bind_memo.bank == bank &&
        bind_memo.frame == pcRendererFrameNumber() && bind_memo.clut_generation == vram_clut_generation) {
        texture = bind_memo.texture;
        goto bind;
    }
    {
        double th0 = pcGameProfileEnabled() ? pcGameProfileNowMs() : 0.0;
        {
            unsigned int slot = (unsigned int)(((uintptr_t)image >> 4) % IMAGE_HASH_MEMO_N);
            if (image_hash_memo[slot].valid && image_hash_memo[slot].image == image && image_hash_memo[slot].size == image_size &&
                image_hash_memo[slot].frame == pcRendererFrameNumber()) {
                ih = image_hash_memo[slot].hash;
            } else {
                ih = hash_bytes(image, image_size);
                image_hash_memo[slot].image = image;
                image_hash_memo[slot].size = image_size;
                image_hash_memo[slot].frame = pcRendererFrameNumber();
                image_hash_memo[slot].hash = ih;
                image_hash_memo[slot].valid = 1;
            }
        }
        ch = hash_bytes(clut, clut_size);
        if (th0 != 0.0) tex_ms_hash += pcGameProfileNowMs() - th0;
    }

    entry = find_entry(gindex, bank);
    if (entry && entry->image_hash == ih && entry->clut_hash == ch &&
        entry->width == ph->ImageWidth && entry->height == ph->ImageHeight &&
        entry->image_type == ph->ImageType && entry->clut_type == ph->ClutType &&
        entry->pict_format == ph->PictFormat) {
        texture = entry->texture;
        entry->last_frame = pcRendererFrameNumber();
        texture_pending_discard(gindex, bank);
        if (entry->prewarmed && !prewarm_mode) { prewarm_hit++; entry->prewarmed = 0; }
    } else {
        if (entry && entry->prewarmed && !prewarm_mode) prewarm_stale++;   /* precalentada con otra paleta o imagen */
        double tn0 = pcGameProfileEnabled() ? pcGameProfileNowMs() : 0.0;
        double new_t0 = pcOsTime();
        pixels = (size_t)ph->ImageWidth * ph->ImageHeight;
        if (pixels > (size_t)2048 * 2048 || pixels > SIZE_MAX / 4u) {
            pcRendererBindTexture(0);
            return 0;
        }
        decode_job = texture_pending_take(gindex, bank, ih, ch, ext, ph, clut_in_vram);
        if (decode_job != NULL)
        {
            rgba = decode_job->rgba;
            hd_idx = decode_job->hd_idx;
            predecoded_hd = decode_job->hd_rgba;
            predecoded_replace = decode_job->replace_rgba;
            predecoded_hd_w = decode_job->hd_width;
            predecoded_hd_h = decode_job->hd_height;
            predecoded_replace_w = decode_job->replace_width;
            predecoded_replace_h = decode_job->replace_height;
            predecoded_hd_lookup_done = decode_job->hd_lookup_done;
            predecoded_external_bytes = decode_job->external_alloc_bytes;
            decode_job->rgba = NULL;
            decode_job->hd_idx = NULL;
            decode_job->hd_rgba = NULL;
            decode_job->replace_rgba = NULL;
            decode_job->external_alloc_bytes = 0;
            decoded_ok = decode_job->decoded_ok;
            predecoded_ms = decode_job->decode_ms + decode_job->external_ms;
            texture_decode_job_free(decode_job);
            decode_job = NULL;

            /* Match the old post-decode stability check before accepting the
             * immutable worker result. */
            if (decoded_ok && hash_bytes(image, image_size) == ih &&
                hash_bytes(clut, clut_size) == ch)
            {
                from_predecoded = 1;
            }
            else
            {
                free(rgba);
                free(hd_idx);
                free(predecoded_hd);
                pcTexReplaceFree(predecoded_replace);
                texture_external_release(predecoded_external_bytes);
                rgba = NULL;
                hd_idx = NULL;
                predecoded_hd = NULL;
                predecoded_replace = NULL;
                predecoded_external_bytes = 0;
                predecoded_hd_lookup_done = 0;
                decoded_ok = 0;
                prewarm_stale++;
            }
        }

        if (!from_predecoded)
        {
            rgba = (unsigned char*)malloc(pixels * 4u);
            if (rgba == NULL) return 0;
            {
                /* Doble comprobacion: tras decodificar, la imagen y la paleta de origen deben seguir dando el mismo hash que antes de decodificar
                 * (si el juego las estaba escribiendo, se decodifico un estado a medias). Hasta 3 intentos; si no se estabiliza no se cachea y el
                 * juego la vuelve a pedir en el siguiente frame. */
                int attempt, stable = 0;
                decoded_ok = 0;
                if (pcHdTexWantKeys()) {
                    if ((ph->ImageType == TIM2_IDTEX4 || ph->ImageType == TIM2_IDTEX8) && (clut_in_vram || (ph->ClutType & 0x7Fu) == (unsigned)TIM2_RGB32))
                        hd_idx = (unsigned char*)malloc(pixels);   /* raster de indices para la clave PCSX2 */
                    else if (pcHdTexLogKeys() && hd_logged_lines < 3000u) {
                        hd_logged_lines++;
                        pcLog("hd_textures: Gindex=%u bank=%u %ux%u ImageType=%u paleta_en_VRAM=%d: sin clave PCSX2 (solo se soportan 4 y 8 bits con paleta RGB32)",
                              gindex, bank, (unsigned)ph->ImageWidth, (unsigned)ph->ImageHeight, (unsigned)ph->ImageType, clut_in_vram ? 1 : 0);
                    }
                }
                for (attempt = 0; attempt < 3 && !stable; attempt++) {
                    decoded_ok = decode_tim2(ext, ph, image, clut, clut_in_vram, rgba, hd_idx);
                    if (!decoded_ok) break;
                    if (hash_bytes(image, image_size) == ih && hash_bytes(clut, clut_size) == ch) stable = 1;
                    else {
                        ih = hash_bytes(image, image_size);
                        ch = hash_bytes(clut, clut_size);
                        image_hash_memo[(unsigned int)(((uintptr_t)image >> 4) % IMAGE_HASH_MEMO_N)].valid = 0;
                    }
                }
                if (decoded_ok && !stable) {
                    free(rgba);
                    free(hd_idx);
                    pcRendererBindTexture(0);
                    pcPerfEvent("texture_unstable", 0.0, "source changed while decoding");
                    return 0;
                }
            }
        }
        if (!decoded_ok) {
            free(rgba);
            free(hd_idx);
            pcRendererBindTexture(0);
            if (log_once(gindex, 4))
                pcLog("native texture: unsupported TIM2 image Gindex=%u type=%u CLUT=%u format=%u size=%ux%u",
                      gindex, ph->ImageType, ph->ClutType, ph->PictFormat, ph->ImageWidth, ph->ImageHeight);
            return 0;
        }
        debug_dump_texture(ext, ph, image, clut, rgba, bank);
        if (clut_in_vram) {
            /* Diagnostico: paleta (RGBA crudos de la VRAM, alfa 0..0x80) con la que se decodifico cada textura paletizada */
            static int logged_clut;
            if (logged_clut < 400) {
                char hex[16 * 9 + 1];
                unsigned int k;
                for (k = 0; k < 16u; k++) snprintf(hex + k * 9, 10, "%02x%02x%02x%02x ", clut[k * 4], clut[k * 4 + 1], clut[k * 4 + 2], clut[k * 4 + 3]);
                logged_clut++;
                pcLog("vram clut: Gindex=%u bank=%u type=%u first 16 entries (rgba raw): %s", gindex, bank, (unsigned)ph->ImageType, hex);
            }
        }
        {
            int rw = 0, rh = 0;
            const unsigned char* hd = NULL;
            int hdw = 0, hdh = 0;
            unsigned char* rep = NULL;
            int rep_is_predecoded = 0;

            if (hd_idx) {
                /* Packs en formato PCSX2: <hash textura>-<hash paleta>-<bits>. */
                int is8 = ph->ImageType == TIM2_IDTEX8;
                unsigned long long th = 0;
                unsigned char hd_pal[1024];
                unsigned int hd_pal_n = hd_raw_palette(ph, clut, clut_in_vram, hd_pal);
                if (hd_pal_n && hd_block_hash(hd_idx, ph->ImageWidth, ph->ImageHeight, is8, &th)) {
                    unsigned long long chh = XXH3_64bits(hd_pal, (size_t)hd_pal_n * 4u);
                    unsigned int bits = (is8 ? 0x13u : 0x14u) | (log2_pow2(ph->ImageWidth) << 6) | (log2_pow2(ph->ImageHeight) << 10);
                    if (predecoded_hd != NULL) {
                        hd = predecoded_hd;
                        hdw = predecoded_hd_w;
                        hdh = predecoded_hd_h;
                        pcLog("hd_textures: Gindex=%u bank=%u -> reemplazo HD preparado en segundo plano (%dx%d)",
                              gindex, bank, hdw, hdh);
                    } else if (!predecoded_hd_lookup_done) {
                        hd = pcHdTexLookup(th, chh, bits, &hdw, &hdh);
                    }
                    if (pcHdTexLogKeys()) {
                        if (hd_logged_lines < 3000u) {
                            hd_logged_lines++;
                            pcLog("hd_textures: Gindex=%u bank=%u %ux%u clave PCSX2 %016llx-%016llx-%08x %s", gindex, bank,
                                  (unsigned)ph->ImageWidth, (unsigned)ph->ImageHeight, th, chh, bits, hd ? "(reemplazada)" : "");
                        }
                    }
                } else if (pcHdTexLogKeys() && hd_logged_lines < 3000u) {
                    hd_logged_lines++;
                    pcLog("hd_textures: Gindex=%u bank=%u %ux%u %d bits: sin clave PCSX2 (%s)",
                          gindex, bank, (unsigned)ph->ImageWidth, (unsigned)ph->ImageHeight, is8 ? 8 : 4,
                          hd_pal_n ? "ancho y alto deben ser potencia de dos y multiplo de un bloque (32x16 en 4 bits, 16x16 en 8)" : "paleta incompleta o no RGB32");
                }
            }

            if (hd) {
                rep = NULL;
            } else if (predecoded_replace != NULL) {
                rep = predecoded_replace;
                rw = predecoded_replace_w;
                rh = predecoded_replace_h;
                rep_is_predecoded = 1;
                pcLog("tex_replace: Gindex=%u formato=%u banco=%u -> reemplazo preparado en segundo plano (%dx%d, original %ux%u)",
                      gindex, (unsigned)ph->PictFormat, bank, rw, rh,
                      (unsigned)ph->ImageWidth, (unsigned)ph->ImageHeight);
            } else {
                rep = pcTexReplaceLoad(gindex, (unsigned)ph->PictFormat, bank, rgba,
                                       (int)ph->ImageWidth, (int)ph->ImageHeight,
                                       (unsigned long long)ih, &rw, &rh);
            }

            if (hd) {
                texture = pcRendererLoadTextureRGBA(hd, hdw, hdh, linear);
                if (texture) pcRendererSetTextureLogicalSize(texture, (int)ph->ImageWidth, (int)ph->ImageHeight);
            } else if (rep) {
                texture = pcRendererLoadTextureRGBA(rep, rw, rh, linear);
                if (texture) pcRendererSetTextureLogicalSize(texture, (int)ph->ImageWidth, (int)ph->ImageHeight);
                if (!rep_is_predecoded) pcTexReplaceFree(rep);
            } else {
                texture = pcRendererLoadTextureRGBA(rgba, ph->ImageWidth, ph->ImageHeight, linear);
            }
        }

        free(predecoded_hd);
        predecoded_hd = NULL;
        pcTexReplaceFree(predecoded_replace);
        predecoded_replace = NULL;
        texture_external_release(predecoded_external_bytes);
        predecoded_external_bytes = 0;

        free(rgba);
        free(hd_idx);
        hd_idx = NULL;
        if (texture == 0) {
            pcRendererBindTexture(0);
            return 0;
        }
        if (entry == NULL) entry = allocate_entry();
        if (entry == NULL) {
            pcRendererDeleteTexture(texture);
            pcRendererBindTexture(0);
            pcLog("native texture: cache full (Gindex=%u)", gindex);
            return 0;
        }
        if (entry->used && entry->texture != 0) pcRendererDeleteTexture(entry->texture);
        entry->used = 1;
        entry->gindex = gindex;
        entry->bank = bank;
        entry->image_hash = ih;
        entry->clut_hash = ch;
        entry->width = ph->ImageWidth;
        entry->height = ph->ImageHeight;
        entry->image_type = ph->ImageType;
        entry->clut_type = ph->ClutType;
        entry->pict_format = ph->PictFormat;
        entry->texture = texture;
        entry->last_frame = pcRendererFrameNumber();
        entry->prewarmed = (unsigned char)(prewarm_mode != 0);
        if (from_predecoded) {
            entry->prewarmed = 0;
            prewarm_made++;
            prewarm_hit++;
            prewarm_ms += predecoded_ms;
        }
        if (tn0 != 0.0) { tex_ms_new += pcGameProfileNowMs() - tn0; tex_calls_new++; }
        {
            double dt = (pcOsTime() - new_t0) * 1000.0;
            if (room_phase) { new_load_n++; new_load_ms += dt; }
            else { new_play_n++; new_play_ms += dt; if (dt > new_play_max_ms) new_play_max_ms = dt; }
        }
    }

    bind_memo.surface = ext;
    bind_memo.bank = bank;
    bind_memo.frame = pcRendererFrameNumber();
    bind_memo.clut_generation = vram_clut_generation;
    bind_memo.texture = texture;
    bind_memo.valid = 1;

bind:
    if (prewarm_mode) return 1;   /* precalentado: la textura ya esta creada y en la cache, sin tocar el enlace del renderer */
    bind_t0 = pcGameProfileEnabled() ? pcGameProfileNowMs() : 0.0;
    /* ClampFlag carries GS WMS/WMT in its low nibbles. */
    if (ext->ClampFlag != 0) {
        wrap_u = (int)(ext->ClampFlag & 3u);
        wrap_v = (int)((ext->ClampFlag >> 2) & 3u);
    }
    pcRendererConfigureTexture(texture, linear, wrap_u, wrap_v);
    pcRendererBindTexture(texture);
    /* TEX0 lo escribia el antiguo Ps2BindTextureState (ya retirado), no la cabecera TIM2 (su GsTex0.TFX/TCC es basura: se vio TFX=4): siempre MODULATE, y
     * TCC=1 para las texturas paletizadas / PictFormat 5..8 y TCC=0 para las RGBA32 (el alfa sale solo del vertice). */
    pcRendererSetTextureCombine(0 /* MODULATE */, ph->ImageType == TIM2_RGB32 ? 0 : 1);
    if (bind_t0 != 0.0) tex_ms_bind += pcGameProfileNowMs() - bind_t0;
    return 1;
}
