/* Volcado y tabla de correcciones de UV de piezas 2D. Ver pc/include/pc_uvtable.h. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pc_platform.h"
#include "pc_uvtable.h"

extern int pcRendererBurstDiag(void);

typedef struct {
    uint64_t hash;
    int n;
    float uv[2 * PC_UIPIECE_MAX];
} UvEntry;

static UvEntry* entries;
static int entry_count;
static int table_loaded;   /* 0: sin cargar */

/* FNV-1a de 64 bits sobre los enteros de la pieza, cada uno como 4 bytes little endian. Mismo orden que pc/tools/uiuv_common.py. */
static uint64_t fnv_u32(uint64_t h, uint32_t v)
{
    int i;
    for (i = 0; i < 4; i++) {
        h ^= (uint64_t)((v >> (8 * i)) & 0xFFu);
        h *= 1099511628211ULL;
    }
    return h;
}

uint64_t pcUiPieceHash(const PcUiPiece* p)
{
    uint64_t h = 14695981039346656037ULL;
    int i;

    h = fnv_u32(h, p->gindex);
    h = fnv_u32(h, (uint32_t)p->tex_w);
    h = fnv_u32(h, (uint32_t)p->tex_h);
    h = fnv_u32(h, (uint32_t)p->topology);
    h = fnv_u32(h, (uint32_t)p->fst);
    h = fnv_u32(h, (uint32_t)p->n);
    for (i = 0; i < p->n; i++) {
        h = fnv_u32(h, (uint32_t)p->x16[i]);
        h = fnv_u32(h, (uint32_t)p->y16[i]);
        h = fnv_u32(h, (uint32_t)p->u16[i]);
        h = fnv_u32(h, (uint32_t)p->v16[i]);
    }
    return h;
}

/* Filas `E <hash> <mascara>`: bordes de la pieza que NO se acotan (la pieza vecina continua el mismo arte), ver uiuv_edges.py */
typedef struct EdgeEntry { uint64_t hash; int mask; } EdgeEntry;
static EdgeEntry* edges;
static int edge_count;

static int edge_cmp(const void* a, const void* b)
{
    const uint64_t x = ((const EdgeEntry*)a)->hash, y = ((const EdgeEntry*)b)->hash;
    return (x > y) - (x < y);
}

static int entry_cmp(const void* a, const void* b)
{
    const uint64_t x = ((const UvEntry*)a)->hash, y = ((const UvEntry*)b)->hash;
    return (x > y) - (x < y);
}

/* Tabla por defecto incrustada (mismas filas que coord/uiuv_out/ui_uv_table.edges.txt; ver UIUV_README). Un ui_uv_table.txt junto al exe
 * sustituye las filas con el mismo hash y anade las demas; INI ui_uv_table=0 desactiva todo. */
static const char* const default_rows[] = {
    "P bf6177ecdeab448a 2 24.0000 0.0000 320.0000 255.0000",
    "P d5d4d569cb54c9ab 2 0.0000 256.0000 296.0000 511.0000",
    "E 0093f5d93ffcc152 8",
    "E 048bb8a220774f32 2",
    "E 067eea8994dd09e5 4",
    "E 10b5dac780493270 4",
    "E 14200d127e10d802 8",
    "E 1c6972b9d1007251 4",
    "E 2495e199c49aadbc 1",
    "E 252627511506e742 8",
    "E 270f571c2e53a5d2 2",
    "E 2cd69ab3529d8ba2 1",
    "E 44775a43154d90b2 2",
    "E 4a8f184e449f79f1 5",
    "E 4e5bde2d82785642 14",
    "E 53e531cca5269ee2 8",
    "E 5ca1873f0c7fc891 1",
    "E 5cd490b15c490fd2 2",
    "E 5feda5b62e4d8082 8",
    "E 6304b008e2ca4a22 2",
    "E 7a57f414c073f112 11",
    "E 7c1cf2aeffd5aac2 2",
    "E 83dfcdd7ae728692 4",
    "E 87f4ddba23969942 4",
    "E 8b0f27dcae046342 4",
    "E 8f1ca788c7a54011 5",
    "E 92045bd4650c8212 1",
    "E 92b5341a3369c960 1",
    "E 98e8bf8d72654402 8",
    "E a41945870fbda022 2",
    "E a5467056164c2582 2",
    "E a5a912e957ab05c2 2",
    "E a9028cdabc007d82 10",
    "E a941cde8582198a2 8",
    "E ab5be1103345cc22 4",
    "E af9ba9d464f50312 8",
    "E b4fcc4899a7265c2 1",
    "E b672b6e5f0f63b42 14",
    "E b84b766a8191eca2 2",
    "E bcb75c53a8bf31b2 4",
    "E c98a06c91eed7bf2 8",
    "E cac3f66310912782 2",
    "E d59d99d75cba7052 11",
    "E d7c8353a645a2252 11",
    "E da13dec5e4c89642 8",
    "E dc4fce6e4ea54842 8",
    "E e4b12dc3d5285c05 1",
    "E ed929f5cb146b742 14",
    "E eead5c95fba556c2 1",
    "E efcf39019bc4e502 2",
    "E f6709ebdf396f39c 4",
    "E f93f28f7d1cf5d82 8",
    "E f94fe9c6bb432c62 2",
    "E fe6a47ff496dd6a2 1",
    "E ff14c0892210bd12 8",
};

static int entry_cap, edge_cap;

/* Anade o sustituye (mismo hash) una fila P/E. Devuelve 1 si la linea era valida, 0 si estaba mal formada, -1 si no era una fila. */
static int table_parse_line(char* line)
{
    char* hash_end;
    char* p;
    unsigned long long hash;
    int n, k, i;
    UvEntry e;

    p = strchr(line, '#');
    if (p != NULL) *p = 0;
    p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 'E')
    {
        int mask;

        p++;
        hash = strtoull(p, &hash_end, 16);
        if (hash_end == p) return 0;
        p = hash_end;
        mask = (int)strtol(p, &hash_end, 10);
        if (hash_end == p || mask <= 0 || mask > 15) return 0;
        for (i = 0; i < edge_count; i++)
            if (edges[i].hash == (uint64_t)hash) break;
        if (i == edge_count)
        {
            if (edge_count == edge_cap)
            {
                EdgeEntry* grown;

                edge_cap = edge_cap ? edge_cap * 2 : 256;
                grown = (EdgeEntry*)realloc(edges, (size_t)edge_cap * sizeof(EdgeEntry));
                if (grown == NULL) { edge_cap = edge_count; return 0; }
                edges = grown;
            }
            edge_count++;
        }
        edges[i].hash = (uint64_t)hash;
        edges[i].mask = mask;
        return 1;
    }
    if (*p != 'P') return -1;
    p++;
    hash = strtoull(p, &hash_end, 16);
    if (hash_end == p) return 0;
    p = hash_end;
    n = (int)strtol(p, &hash_end, 10);
    if (hash_end == p || n < 2 || n > PC_UIPIECE_MAX) return 0;
    p = hash_end;
    e.hash = (uint64_t)hash;
    e.n = n;
    for (k = 0; k < 2 * n; k++) {
        e.uv[k] = (float)strtod(p, &hash_end);
        if (hash_end == p) break;
        p = hash_end;
    }
    if (k < 2 * n) return 0;
    for (i = 0; i < entry_count; i++)
        if (entries[i].hash == e.hash) break;
    if (i == entry_count)
    {
        if (entry_count == entry_cap)
        {
            UvEntry* grown;

            entry_cap = entry_cap ? entry_cap * 2 : 256;
            grown = (UvEntry*)realloc(entries, (size_t)entry_cap * sizeof(UvEntry));
            if (grown == NULL) { entry_cap = entry_count; return 0; }
            entries = grown;
        }
        entry_count++;
    }
    entries[i] = e;
    return 1;
}

static void table_load(void)
{
    const char* path = getenv("RECVX_UI_UV_TABLE");
    FILE* f;
    char line[4096];
    int bad = 0, external = 0;
    size_t r;

    table_loaded = 1;
    if (path == NULL) path = "ui_uv_table.txt";
    if (pcIniGetInt("ui_uv_table", 1) == 0) return;

    for (r = 0; r < sizeof(default_rows) / sizeof(default_rows[0]); r++)
    {
        strncpy(line, default_rows[r], sizeof(line) - 1);
        line[sizeof(line) - 1] = 0;
        if (table_parse_line(line) == 0) bad++;
    }
    f = fopen(path, "r");
    if (f != NULL)
    {
        while (fgets(line, sizeof(line), f) != NULL)
        {
            int ok = table_parse_line(line);

            if (ok == 0) bad++;
            else if (ok > 0) external++;
        }
        fclose(f);
    }
    if (entry_count > 1) qsort(entries, (size_t)entry_count, sizeof(UvEntry), entry_cmp);
    if (edge_count > 1) qsort(edges, (size_t)edge_count, sizeof(EdgeEntry), edge_cmp);
    pcLog("UI UV table: %d piezas, %d con bordes abiertos (incrustadas + %d filas de %s, %d lineas descartadas)", entry_count, edge_count, external, path, bad);
}

int pcUiUvWanted(void)
{
    if (!table_loaded) table_load();
    return entry_count > 0 || edge_count > 0 || pcRendererBurstDiag();
}

int pcUiUvTableLookup(const PcUiPiece* piece, float* uv)
{
    UvEntry key;
    const UvEntry* hit;

    if (!table_loaded) table_load();
    if (entry_count == 0) return 0;
    key.hash = pcUiPieceHash(piece);
    hit = (const UvEntry*)bsearch(&key, entries, (size_t)entry_count, sizeof(UvEntry), entry_cmp);
    if (hit == NULL || hit->n != piece->n) return 0;
    memcpy(uv, hit->uv, sizeof(float) * 2u * (size_t)piece->n);
    return 1;
}

int pcUiUvEdgeMask(const PcUiPiece* piece)
{
    EdgeEntry key;
    const EdgeEntry* hit;

    if (!table_loaded) table_load();
    if (edge_count == 0) return 0;
    key.hash = pcUiPieceHash(piece);
    hit = (const EdgeEntry*)bsearch(&key, edges, (size_t)edge_count, sizeof(EdgeEntry), edge_cmp);
    return hit != NULL ? hit->mask : 0;
}

void pcUiUvCapture(const PcUiPiece* piece, const float* default_uv)
{
    static uint64_t seen[16384];
    static int seen_count;
    static int announced;
    const char* name = "recvx_uiuv.tsv";
    uint64_t h;
    FILE* f;
    int i;

    if (!pcRendererBurstDiag()) return;
    h = pcUiPieceHash(piece);
    for (i = 0; i < seen_count; i++)
        if (seen[i] == h) return;
    if (seen_count >= (int)(sizeof(seen) / sizeof(seen[0]))) return;
    seen[seen_count++] = h;

    f = fopen(name, "ab");
    if (f == NULL) return;
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0)
        fprintf(f, "# recvx ui uv dump v1: P hash gindex tex_w tex_h topology fst n, n*(x16 y16 u16 v16), n*(u v) por defecto\n");
    fprintf(f, "P\t%016llx\t%u\t%d\t%d\t%d\t%d\t%d", (unsigned long long)h, piece->gindex, piece->tex_w, piece->tex_h,
            piece->topology, piece->fst, piece->n);
    for (i = 0; i < piece->n; i++)
        fprintf(f, "\t%d\t%d\t%d\t%d", piece->x16[i], piece->y16[i], piece->u16[i], piece->v16[i]);
    for (i = 0; i < 2 * piece->n; i++)
        fprintf(f, "\t%.4f", (double)default_uv[i]);
    fputc('\n', f);
    fclose(f);
    if (!announced) {
        announced = 1;
        pcLog("UI UV dump: escribiendo %s (una linea por pieza 2D distinta durante la rafaga F8)", name);
    }
}
