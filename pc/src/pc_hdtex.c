/* Packs de texturas HD en formato PCSX2.
 *
 * PCSX2 nombra cada reemplazo "<hash textura>-<hash paleta>-<bits>.<ext>": el hash de textura es XXH3-64 sobre los bloques de 256 bytes
 * de la memoria de la GS que cubre la textura (en orden de bloque), el de paleta XXH3-64 sobre la paleta de 32 bits (16 o 256 entradas)
 * y bits = PSM | TW << 6 | TH << 10. Los hashes los calcula pc_texture.c (tiene el layout de bloques de la GS); aqui solo se indexa la
 * carpeta (INI hd_textures=, relativa al exe si no es absoluta) y se cargan las imagenes: DDS (BC1/BC2/BC3/BC7 y RGBA/BGRA sin comprimir,
 * primer nivel de mip) y PNG/JPG/BMP/TGA.
 *
 * Los DDS comprimidos se descomprimen en la CPU (bcdec.h, dominio publico): una sola ruta de codigo sirve en cualquier GPU. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN   /* sin esto windows.h define "small" y rompe pc_platform.h */
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif
#include "pc_platform.h"
#include "../include/pc_hdtex.h"
#include "../third_party/stb_image.h"

#define BCDEC_IMPLEMENTATION
#include "../third_party/bcdec.h"

typedef struct {
    unsigned long long tex, clut;
    unsigned int bits;
    int has_clut;
    char* path;
    unsigned char* px;   /* RGBA8 ya cargada (si cabe en la cache) */
    int w, h;
    int failed, logged;
} HdRep;

static HdRep* reps;
static int nreps, repcap;
static int state = -1;   /* -1 sin iniciar, 0 desactivado, 1 con reemplazos */
static int log_keys;
static int any_palette = 1;   /* hd_textures_any_palette: si no hay reemplazo exacto, usar la misma imagen con otra paleta */
static unsigned long long cache_bytes;
#define HD_CACHE_MAX (192ull << 20)
static unsigned char* transient;

/* Glifos de mando (INI controller_glyphs=1): dos texturas fijas del juego que dibujan botones de PS2/Dreamcast se sustituyen por un atlas
 * completo hecho para el mando conectado: <carpeta>/<pantalla>_<familia>.<ext>. Si no hay archivo para esa familia se prueba el grupo
 * ("ps", "xbox", "nintendo"), luego "default", y si no hay ninguno se deja la textura del juego. */
typedef struct { unsigned long long tex; unsigned int bits; const char* slot; } GlyphSlot;
static const GlyphSlot glyph_slots[] = {
    { 0x2898f35ad5f8aa00ull, 0x1dd3u, "map" },        /* mapa: botones de accion y bloque ZOOM L1 R1 (128x128, 8 bits) */
    { 0x5ba3e22e4f39a94bull, 0x2653u, "keyconfig" },  /* KEY CONFIG: mando y etiquetas de botones (512x512, 8 bits) */
};
#define GLYPH_NSLOTS ((int)(sizeof glyph_slots / sizeof glyph_slots[0]))
static int glyphs_on;
static char glyph_dir[1000];
static char glyph_force[24];
static char glyph_logged[GLYPH_NSLOTS][64];   /* ultimo mensaje por pantalla, para no repetirlo */

static int cmp_rep(const void* a, const void* b)
{
    const HdRep* x = (const HdRep*)a;
    const HdRep* y = (const HdRep*)b;
    if (x->tex != y->tex) return x->tex < y->tex ? -1 : 1;
    if (x->bits != y->bits) return x->bits < y->bits ? -1 : 1;
    if (x->has_clut != y->has_clut) return x->has_clut < y->has_clut ? -1 : 1;
    if (x->clut != y->clut) return x->clut < y->clut ? -1 : 1;
    return 0;
}

static int ext_ok(const char* e)
{
    return !strcmp(e, "dds") || !strcmp(e, "png") || !strcmp(e, "jpg") || !strcmp(e, "jpeg") || !strcmp(e, "bmp") || !strcmp(e, "tga");
}

static void add_file(const char* dir, const char* name)
{
    unsigned long long a = 0, b = 0;
    unsigned int bits = 0;
    char ext[8];
    int has_clut = 0, i;
    size_t n;
    HdRep r;
    memset(ext, 0, sizeof ext);
    if (sscanf(name, "%16llx-%16llx-%8x.%7s", &a, &b, &bits, ext) == 4) has_clut = 1;
    else if (a = 0, b = 0, bits = 0, sscanf(name, "%16llx-%8x.%7s", &a, &bits, ext) == 3) has_clut = 0;   /* el primer sscanf pudo dejar b a medias */
    else return;
    for (i = 0; ext[i]; i++) if (ext[i] >= 'A' && ext[i] <= 'Z') ext[i] = (char)(ext[i] + 32);
    if (!ext_ok(ext)) return;
    if (nreps == repcap) {
        HdRep* nr;
        repcap = repcap ? repcap * 2 : 256;
        nr = (HdRep*)realloc(reps, (size_t)repcap * sizeof *reps);
        if (!nr) return;
        reps = nr;
    }
    memset(&r, 0, sizeof r);
    r.tex = a; r.clut = b; r.bits = bits; r.has_clut = has_clut;
    n = strlen(dir) + strlen(name) + 2;
    r.path = (char*)malloc(n);
    if (!r.path) return;
    snprintf(r.path, n, "%s/%s", dir, name);
    reps[nreps++] = r;
}

static void scan_dir(const char* dir, int depth)
{
#ifdef _WIN32
    char pattern[1100];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    snprintf(pattern, sizeof pattern, "%s/*", dir);
    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == '.') continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 4) {
                char sub[1100];
                snprintf(sub, sizeof sub, "%s/%s", dir, fd.cFileName);
                scan_dir(sub, depth + 1);
            }
        } else {
            add_file(dir, fd.cFileName);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(dir);
    struct dirent* e;
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        char full[1100];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { if (depth < 4) scan_dir(full, depth + 1); }
        else add_file(dir, e->d_name);
    }
    closedir(d);
#endif
}

static void hdtex_init(void)
{
    char folder[900], dir[1000], exe[900];
    int explicit_dir = 1;
    state = 0;
    log_keys = pcIniGetInt("hd_textures_log", 0) != 0;
    glyphs_on = pcIniGetInt("controller_glyphs", 0) != 0;
    if (glyphs_on) {
        char gf[900];
        glyph_force[0] = 0;
        if (pcIniGet("controller_glyphs_family", glyph_force, sizeof glyph_force) && glyph_force[0]) {
            char* c;
            for (c = glyph_force; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
        }
        if (!pcIniGet("controller_glyphs_dir", gf, sizeof gf) || !gf[0]) snprintf(gf, sizeof gf, "textures/controller_presets");
        if (gf[0] == '/' || gf[0] == '\\' || (gf[0] && gf[1] == ':')) snprintf(glyph_dir, sizeof glyph_dir, "%s", gf);
        else { char ex[900]; pcPlatformExeDir(ex, sizeof ex); snprintf(glyph_dir, sizeof glyph_dir, "%s/%s", ex, gf); }
        pcLog("controller_glyphs=1: carpeta %s, familia %s", glyph_dir, glyph_force[0] ? glyph_force : "del mando conectado");
    }
    any_palette = pcIniGetInt("hd_textures_any_palette", 1) != 0;
    folder[0] = 0;
    if (!pcIniGet("hd_textures", folder, sizeof folder) || !folder[0]) {
        const char* e = getenv("RECVX_HDTEX");
        if (e && e[0]) snprintf(folder, sizeof folder, "%s", e);
    }
    if (!folder[0]) { snprintf(folder, sizeof folder, "textures"); explicit_dir = 0; }   /* sin INI: la carpeta textures/ junto al exe */
    if (log_keys) pcLog("hd_textures_log=1: se escribira la clave PCSX2 de cada textura paletizada");
    if (folder[0] == '/' || folder[0] == '\\' || (folder[0] && folder[1] == ':')) snprintf(dir, sizeof dir, "%s", folder);
    else { pcPlatformExeDir(exe, sizeof exe); snprintf(dir, sizeof dir, "%s/%s", exe, folder); }
    scan_dir(dir, 0);
    if (nreps == 0) {
        if (explicit_dir) pcLog("hd_textures: no hay reemplazos con nombre PCSX2 (<hash>-<paleta>-<bits>.dds|png) en %s", dir);
        return;
    }
    qsort(reps, (size_t)nreps, sizeof *reps, cmp_rep);
    state = 1;
    pcLog("hd_textures: %d reemplazos en %s", nreps, dir);
}

int pcHdTexWantKeys(void)
{
    if (state < 0) hdtex_init();
    return state == 1 || log_keys || glyphs_on;
}

int pcHdTexLogKeys(void)
{
    if (state < 0) hdtex_init();
    return log_keys;
}

/* The background worker may only inspect the immutable index built by hdtex_init().
 * It deliberately does not touch HdRep cache fields (px/failed/logged), transient, or
 * controller glyph selection; those remain owned by the game thread. */
static unsigned char* load_file(const char* path, int* w, int* h);

int pcHdTexWorkerEnabled(void)
{
    return state == 1 && !glyphs_on;
}

unsigned char* pcHdTexLoadForWorker(unsigned long long tex_hash, unsigned long long clut_hash,
                                    unsigned int bits, int* w, int* h)
{
    HdRep key, *r;

    if (state != 1 || glyphs_on || w == NULL || h == NULL)
        return NULL;

    memset(&key, 0, sizeof key);
    key.tex = tex_hash;
    key.bits = bits;
    key.has_clut = 1;
    key.clut = clut_hash;

    r = (HdRep*)bsearch(&key, reps, (size_t)nreps, sizeof *reps, cmp_rep);
    if (r == NULL)
    {
        key.has_clut = 0;
        key.clut = 0;
        r = (HdRep*)bsearch(&key, reps, (size_t)nreps, sizeof *reps, cmp_rep);
    }

    if (r == NULL && any_palette)
    {
        int lo = 0, hi = nreps;
        while (lo < hi)
        {
            int mid = (lo + hi) / 2;
            if (reps[mid].tex < tex_hash ||
                (reps[mid].tex == tex_hash && reps[mid].bits < bits))
                lo = mid + 1;
            else
                hi = mid;
        }
        if (lo < nreps && reps[lo].tex == tex_hash && reps[lo].bits == bits)
            r = &reps[lo];
    }

    if (r == NULL)
        return NULL;

    /* load_file returns an independently owned malloc buffer. The worker never
     * installs it into the shared HD cache; ownership transfers with the job. */
    return load_file(r->path, w, h);
}

/* ---- carga de imagenes ------------------------------------------------------------------------------------------------ */

static unsigned int rd32(const unsigned char* p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) | ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static int mask_shift(unsigned int m)
{
    int s = 0;
    if (!m) return -1;
    while (!(m & 1u)) { m >>= 1; s++; }
    return s;
}

/* Un canal de un pixel sin comprimir, llevado a 8 bits segun el ancho de su mascara. */
static unsigned char chan(unsigned int px, unsigned int mask)
{
    int s = mask_shift(mask);
    unsigned int v, maxv;
    if (s < 0) return 255;
    v = (px & mask) >> s;
    maxv = mask >> s;
    if (maxv == 255u) return (unsigned char)v;
    if (maxv == 0) return 255;
    return (unsigned char)((v * 255u + maxv / 2u) / maxv);
}

static unsigned char* decode_dds(const unsigned char* d, size_t n, int* ow, int* oh)
{
    unsigned int w, h, flags, fourcc, bitcount, rm, gm, bm, am, dxgi = 0;
    size_t off = 128, bx, by, x, y;
    unsigned char* out;
    int kind = 0;   /* 1 BC1, 2 BC2, 3 BC3, 7 BC7, 10 sin comprimir */
    if (n < 128 || memcmp(d, "DDS ", 4) != 0) return NULL;
    h = rd32(d + 12); w = rd32(d + 16);
    flags = rd32(d + 80); fourcc = rd32(d + 84); bitcount = rd32(d + 88);
    rm = rd32(d + 92); gm = rd32(d + 96); bm = rd32(d + 100); am = rd32(d + 104);
    if (w == 0 || h == 0 || w > 8192u || h > 8192u) return NULL;
    if ((flags & 4u) && fourcc == 0x30315844u) {   /* "DX10" */
        if (n < 148) return NULL;
        dxgi = rd32(d + 128);
        off = 148;
        if (dxgi == 71 || dxgi == 72) kind = 1;
        else if (dxgi == 74 || dxgi == 75) kind = 2;
        else if (dxgi == 77 || dxgi == 78) kind = 3;
        else if (dxgi == 98 || dxgi == 99) kind = 7;
        else if (dxgi == 28 || dxgi == 29) { kind = 10; bitcount = 32; rm = 0xFFu; gm = 0xFF00u; bm = 0xFF0000u; am = 0xFF000000u; }
        else if (dxgi == 87 || dxgi == 91) { kind = 10; bitcount = 32; rm = 0xFF0000u; gm = 0xFF00u; bm = 0xFFu; am = 0xFF000000u; }
    } else if (flags & 4u) {
        if (fourcc == 0x31545844u) kind = 1;        /* DXT1 */
        else if (fourcc == 0x33545844u) kind = 2;   /* DXT3 */
        else if (fourcc == 0x35545844u) kind = 3;   /* DXT5 */
    } else if ((flags & 0x40u) && (bitcount == 32 || bitcount == 24)) {
        kind = 10;
        if (!(flags & 1u)) am = 0;
    }
    if (!kind) { pcLog("hd_textures: DDS no soportado (fourcc %08x dxgi %u)", fourcc, dxgi); return NULL; }
    out = (unsigned char*)malloc((size_t)w * h * 4u);
    if (!out) return NULL;
    if (kind == 10) {
        size_t bpp = bitcount / 8u;
        if (off + (size_t)w * h * bpp > n) { free(out); return NULL; }
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            const unsigned char* s = d + off + ((size_t)y * w + x) * bpp;
            unsigned int px = s[0] | ((unsigned int)s[1] << 8) | ((unsigned int)s[2] << 16) | (bpp == 4 ? ((unsigned int)s[3] << 24) : 0u);
            unsigned char* o = out + ((size_t)y * w + x) * 4u;
            o[0] = chan(px, rm); o[1] = chan(px, gm); o[2] = chan(px, bm); o[3] = am ? chan(px, am) : 255;
        }
        *ow = (int)w; *oh = (int)h;
        return out;
    }
    {
        size_t block_bytes = (kind == 1) ? 8u : 16u;
        bx = (w + 3u) / 4u; by = (h + 3u) / 4u;
        if (off + bx * by * block_bytes > n) { free(out); return NULL; }
        for (y = 0; y < by; y++) for (x = 0; x < bx; x++) {
            unsigned char tmp[4 * 4 * 4];
            const unsigned char* blk = d + off + (y * bx + x) * block_bytes;
            size_t yy, xx;
            if (kind == 1) bcdec_bc1(blk, tmp, 16);
            else if (kind == 2) bcdec_bc2(blk, tmp, 16);
            else if (kind == 3) bcdec_bc3(blk, tmp, 16);
            else bcdec_bc7(blk, tmp, 16);
            for (yy = 0; yy < 4u && y * 4u + yy < h; yy++)
                for (xx = 0; xx < 4u && x * 4u + xx < w; xx++)
                    memcpy(out + ((y * 4u + yy) * w + x * 4u + xx) * 4u, tmp + (yy * 4u + xx) * 4u, 4);
        }
    }
    *ow = (int)w; *oh = (int)h;
    return out;
}

static unsigned char* load_file(const char* path, int* w, int* h)
{
    FILE* f = fopen(path, "rb");
    long size;
    unsigned char* data;
    unsigned char* px;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > (256l << 20)) { fclose(f); return NULL; }
    data = (unsigned char*)malloc((size_t)size);
    if (!data) { fclose(f); return NULL; }
    if (fread(data, 1, (size_t)size, f) != (size_t)size) { fclose(f); free(data); return NULL; }
    fclose(f);
    if (size >= 4 && memcmp(data, "DDS ", 4) == 0) {
        px = decode_dds(data, (size_t)size, w, h);
    } else {
        int comp = 0;
        unsigned char* s = stbi_load_from_memory(data, (int)size, w, h, &comp, 4);
        px = NULL;
        if (s) {
            px = (unsigned char*)malloc((size_t)*w * (size_t)*h * 4u);
            if (px) memcpy(px, s, (size_t)*w * (size_t)*h * 4u);
            stbi_image_free(s);
        }
    }
    free(data);
    return px;
}

static const char* glyph_group(const char* family)
{
    if (!strcmp(family, "ps3") || !strcmp(family, "ps4") || !strcmp(family, "ps5")) return "ps";
    if (!strcmp(family, "xbox360") || !strcmp(family, "xboxone")) return "xbox";
    if (!strcmp(family, "switch") || !strcmp(family, "gamecube")) return "nintendo";
    return NULL;
}

/* Atlas de glifos para una de las texturas fijas; NULL si no es una de ellas o no hay archivo (se usa entonces la del juego). */
static const unsigned char* glyph_lookup(unsigned long long tex_hash, unsigned int bits, int* w, int* h)
{
    static const char* exts[] = { "png", "dds", "jpg", "tga", "bmp" };
    const char* chain[3];
    const char* family;
    int s, c, e, nchain = 0;
    for (s = 0; s < GLYPH_NSLOTS; s++) if (glyph_slots[s].tex == tex_hash && glyph_slots[s].bits == bits) break;
    if (s == GLYPH_NSLOTS) return NULL;
    family = glyph_force[0] ? glyph_force : pcPadGlyphFamily();
    if (!family || !family[0]) family = "default";
    chain[nchain++] = family;
    if (glyph_group(family)) chain[nchain++] = glyph_group(family);
    if (strcmp(family, "default") != 0) chain[nchain++] = "default";
    for (c = 0; c < nchain; c++) {
        for (e = 0; e < 5; e++) {
            char path[1100], msg[64];
            unsigned char* px;
            int pw = 0, ph = 0;
            snprintf(path, sizeof path, "%s/%s_%s.%s", glyph_dir, glyph_slots[s].slot, chain[c], exts[e]);
            px = load_file(path, &pw, &ph);
            if (!px) continue;
            free(transient);
            transient = px;
            *w = pw; *h = ph;
            snprintf(msg, sizeof msg, "%s_%s.%s", glyph_slots[s].slot, chain[c], exts[e]);
            if (strcmp(glyph_logged[s], msg) != 0) {
                snprintf(glyph_logged[s], sizeof glyph_logged[s], "%s", msg);
                pcLog("controller_glyphs: %s (%dx%d) para la pantalla %s, mando: %s", path, pw, ph, glyph_slots[s].slot, family);
            }
            return transient;
        }
    }
    if (strcmp(glyph_logged[s], "-") != 0) {
        snprintf(glyph_logged[s], sizeof glyph_logged[s], "-");
        if (strcmp(family, "default") != 0)
            pcLog("controller_glyphs: no hay %s_%s ni %s_default en %s; se usa la textura del juego", glyph_slots[s].slot, family, glyph_slots[s].slot, glyph_dir);
        else
            pcLog("controller_glyphs: no hay %s_default en %s (sin mando reconocido); se usa la textura del juego", glyph_slots[s].slot, glyph_dir);
    }
    return NULL;
}

const unsigned char* pcHdTexLookup(unsigned long long tex_hash, unsigned long long clut_hash, unsigned int bits, int* w, int* h)
{
    HdRep key, *r;
    if (state < 0) hdtex_init();
    if (glyphs_on) {
        const unsigned char* g = glyph_lookup(tex_hash, bits, w, h);
        if (g) return g;
    }
    if (state != 1) return NULL;
    memset(&key, 0, sizeof key);
    key.tex = tex_hash; key.bits = bits; key.has_clut = 1; key.clut = clut_hash;
    r = (HdRep*)bsearch(&key, reps, (size_t)nreps, sizeof *reps, cmp_rep);
    if (!r) {   /* sin paleta en el nombre: vale para cualquier paleta */
        key.has_clut = 0; key.clut = 0;
        r = (HdRep*)bsearch(&key, reps, (size_t)nreps, sizeof *reps, cmp_rep);
    }
    if (!r) {
        /* Misma imagen y bits pero otra paleta (fundidos, variantes de color): el primer archivo de ese hash. */
        int lo = 0, hi = nreps;
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (reps[mid].tex < tex_hash || (reps[mid].tex == tex_hash && reps[mid].bits < bits)) lo = mid + 1; else hi = mid;
        }
        if (lo < nreps && reps[lo].tex == tex_hash && reps[lo].bits == bits) {
            static unsigned long long seen[256];
            static int nseen;
            int i, known = 0;
            unsigned long long mark = clut_hash ^ (tex_hash * 0x9E3779B97F4A7C15ull);
            for (i = 0; i < nseen; i++) if (seen[i] == mark) { known = 1; break; }
            if (!known && nseen < 256) {
                seen[nseen++] = mark;
                pcLog("hd_textures: %016llx-%016llx-%08x no tiene reemplazo exacto; el pack tiene esa imagen con otra paleta (%s)%s",
                      tex_hash, clut_hash, bits, reps[lo].path, any_palette ? ", se usa igual" : ", hd_textures_any_palette=0: se ignora");
            }
            if (any_palette) r = &reps[lo];
        }
    }
    if (!r || r->failed) return NULL;
    if (!r->px) {
        unsigned char* px;
        int pw = 0, ph = 0;
        free(transient);
        transient = NULL;
        px = load_file(r->path, &pw, &ph);
        if (!px) { r->failed = 1; pcLog("hd_textures: no se pudo cargar %s", r->path); return NULL; }
        r->w = pw; r->h = ph;
        if (cache_bytes + (unsigned long long)pw * (unsigned long long)ph * 4ull <= HD_CACHE_MAX) {
            r->px = px;
            cache_bytes += (unsigned long long)pw * (unsigned long long)ph * 4ull;
        } else {
            transient = px;
        }
        if (!r->logged) {
            r->logged = 1;
            pcLog("hd_textures: usando %s (%dx%d)", r->path, pw, ph);
        }
        *w = pw; *h = ph;
        return r->px ? r->px : transient;
    }
    *w = r->w; *h = r->h;
    return r->px;
}
