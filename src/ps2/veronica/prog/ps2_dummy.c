#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include "../../../../pc/include/pc_vu.h"
#include "../../../../pc/include/pc_game_profile.h"
#include "../../../ps2/veronica/prog/ps2_dummy.h"
#include "../../../ps2/veronica/prog/ps2_loadtim2.h"
#include "../../../ps2/veronica/prog/ps2_NaDraw2D.h"
#include "../../../ps2/veronica/prog/ps2_NaMath.h"
#include "../../../ps2/veronica/prog/ps2_NaSystem.h"
#include "../../../ps2/veronica/prog/ps2_NaTextureFunction.h"
#include "../../../ps2/veronica/prog/ps2_sg_pad.h"
#include "../../../ps2/veronica/prog/ps2_texture.h"
#include "../../../ps2/veronica/prog/sdfunc.h"
#include "../../../ps2/veronica/prog/main.h"
#include "pc_renderer.h"
#include "pc_prim.h"
#include "pc_platform.h"
#include "pc_uvtable.h"

extern void* Ps2_tex_cache_buff[4];
extern unsigned int Ps2_tex_cache_beflag[4];


/* Kick / CNK diagnostic controls:
 * O = honor original source kick (ulKick / ADC)
 * P = honor the questionable PC-side 4096-window clipping heuristic
 * U/I = draw wireframes for triangles actually rejected by O/P respectively
 * B = diagnostic override: enable GL back-face culling on CNK winding-test draws only (default OFF to preserve Double/two-sided).
 * B does not affect the bit-15 winding rewrite or either kick source. */
static int pc_kick_original_enabled = 1;
static int pc_kick_pc_clip_enabled = 1;
static int pc_kick_show_original = 0;
static int pc_kick_show_pc_clip = 0;
static int pc_cnk_winding_cull_enabled = 0;

typedef struct {
    uint64_t submissions, vertices, triangles;
    uint64_t source_flags, pc_clip_flags, both_flags;
    uint64_t source_rejected, pc_clip_rejected, total_rejected, kept;
    uint64_t wire_original, wire_pc_clip;
} PcKickDiagStats;

static PcKickDiagStats pc_kick_stats[2]; /* 0 = direct VU1 strips, 1 = EE Ps2AddPrim3D */
static uint64_t pc_kick_draw_sequence;
static uint64_t pc_kick_flush_sequence;
static uint64_t pc_kick_stats_frame;
static int pc_kick_stats_valid;
static unsigned int pc_kick_detail_lines;
static int pc_kick_detail_limit_logged;
static int pc_kick_frame_original_enabled, pc_kick_frame_pc_clip_enabled;
static int pc_kick_frame_show_original, pc_kick_frame_show_pc_clip;
static int pc_kick_frame_cnk_winding_cull_enabled;
static uint64_t pc_cnk_pc_submit_sequence;

int pcPs2KickDiagToggle(int option)
{
    int* value = NULL;
    switch (option) {
    case 0: value = &pc_kick_original_enabled; break;
    case 1: value = &pc_kick_pc_clip_enabled; break;
    case 2: value = &pc_kick_show_original; break;
    case 3: value = &pc_kick_show_pc_clip; break;
    case 4: value = &pc_cnk_winding_cull_enabled; break;
    default: return 0;
    }
    *value = !*value;
    return *value;
}

void pcPs2KickDiagGet(int* original, int* pc_clip, int* show_original, int* show_pc_clip,
                      int* cnk_winding_cull)
{
    if (original) *original = pc_kick_original_enabled;
    if (pc_clip) *pc_clip = pc_kick_pc_clip_enabled;
    if (show_original) *show_original = pc_kick_show_original;
    if (show_pc_clip) *show_pc_clip = pc_kick_show_pc_clip;
    if (cnk_winding_cull) *cnk_winding_cull = pc_cnk_winding_cull_enabled;
}

void pcPs2KickDiagFlush(void)
{
    if (!pc_kick_stats_valid)
        return;

    pcKickLog("FRAME frame=%" PRIu64 " flush=%" PRIu64 " O=%d P=%d U=%d I=%d B=%d | "
              "VU1 draws=%" PRIu64 " verts=%" PRIu64 " tris=%" PRIu64 " src=%" PRIu64 " pc=%" PRIu64 " both=%" PRIu64 " O_rej=%" PRIu64 " P_rej=%" PRIu64 " reject=%" PRIu64 " kept=%" PRIu64 " wireU=%" PRIu64 " wireI=%" PRIu64 " | "
              "EE draws=%" PRIu64 " verts=%" PRIu64 " tris=%" PRIu64 " src=%" PRIu64 " pc=%" PRIu64 " both=%" PRIu64 " O_rej=%" PRIu64 " P_rej=%" PRIu64 " reject=%" PRIu64 " kept=%" PRIu64 " wireU=%" PRIu64 " wireI=%" PRIu64 "",
              pc_kick_stats_frame, ++pc_kick_flush_sequence,
              pc_kick_frame_original_enabled, pc_kick_frame_pc_clip_enabled,
              pc_kick_frame_show_original, pc_kick_frame_show_pc_clip,
              pc_kick_frame_cnk_winding_cull_enabled,
              pc_kick_stats[0].submissions, pc_kick_stats[0].vertices, pc_kick_stats[0].triangles,
              pc_kick_stats[0].source_flags, pc_kick_stats[0].pc_clip_flags, pc_kick_stats[0].both_flags,
              pc_kick_stats[0].source_rejected, pc_kick_stats[0].pc_clip_rejected,
              pc_kick_stats[0].total_rejected, pc_kick_stats[0].kept,
              pc_kick_stats[0].wire_original, pc_kick_stats[0].wire_pc_clip,
              pc_kick_stats[1].submissions, pc_kick_stats[1].vertices, pc_kick_stats[1].triangles,
              pc_kick_stats[1].source_flags, pc_kick_stats[1].pc_clip_flags, pc_kick_stats[1].both_flags,
              pc_kick_stats[1].source_rejected, pc_kick_stats[1].pc_clip_rejected,
              pc_kick_stats[1].total_rejected, pc_kick_stats[1].kept,
              pc_kick_stats[1].wire_original, pc_kick_stats[1].wire_pc_clip);

    memset(pc_kick_stats, 0, sizeof(pc_kick_stats));
    pc_kick_stats_valid = 0;
    pc_kick_detail_lines = 0;
    pc_kick_detail_limit_logged = 0;
}

static unsigned int pcKickClipOutcode(float x, float y, float z)
{
    const float cx = x - 2048.0f;
    const float cy = y - 2048.0f;
    const float cz = (z - 2048.0625f) + z * 0.062501907f;
    unsigned int f = 0;
    if (cx > 2047.0f) f |= 0x01;
    if (cx < -2047.0f) f |= 0x02;
    if (cy > 2047.0f) f |= 0x04;
    if (cy < -2047.0f) f |= 0x08;
    if (cz > 2047.0f) f |= 0x10;
    if (cz < -2047.0f) f |= 0x20;
    return f;
}

static int pcKickClipHistoryAdd(unsigned int* history, float x, float y, float z)
{
    *history = ((*history << 6) | pcKickClipOutcode(x, y, z)) & 0xFFFFFFu;
    return (*history & 0x3FFFFu) != 0;
}


void Ps2PcTextureSourceCacheReset(void)
{
    unsigned int i;

    /* Registration may reuse a source address for different bytes. The legacy pointer cache
     * must not report that new source as already transferred. */
    for (i = 0; i < 4; i++)
    {
        Ps2_tex_cache_buff[i] = NULL;
        Ps2_tex_cache_beflag[i] = 0;
    }
    Ps2_current_texbreak = 1;
}
// the three vars below were originally defined as unsigned int in ps2_NaFog.c, and redeclared as unsigned long here
extern unsigned long ulNaFogR;
extern unsigned long ulNaFogG;
extern unsigned long ulNaFogB;

void (*EorFunc)();
void (*VsyncFunc)();
unsigned int Ps2_vcount;
unsigned int Ps2_dbuff;
unsigned int Ps2_njControl3D_flag;
unsigned int Ps2_sys_cnt;
unsigned char Ps2_DRAW_TMP[16384];
NJS_SCREEN _nj_screen_;
unsigned int _nj_control_3d_flag_;
NJS_VERTEX_BUF* _nj_vertex_buf_;
Uint8* _BSG_END;
unsigned int Ps2_use_pt_flag;
NJS_MATRIX crmat;
float cmmat[2][16]; 
NJS_MATRIX lcmat[12];
float mbuf[128][16];
unsigned int palbuf[4096];
unsigned char Ps2_tex_mem[10485760];
unsigned char Ps2_PBUFF[1835008] __attribute__((aligned(64)));
PS2_TP_CACHE ps2_tp_cache[64];
float Ps2_shadow_vec[4];
float Ps2_shadow_fog;
int Ps2_shadow_z;
void* Ps2_tex_cache_buff[4];
unsigned int Ps2_tex_cache_beflag[4];
unsigned int Ps2_tex_cache_num;
PS2_GS_SAVE Ps2_gs_save;
NJS_TEXMEMLIST* Ps2_now_tex;
unsigned int Ps2_now_bank;
float Ps2AddPrimPrio;
int ViewType;
unsigned int Ps2_albinoid_flag;
unsigned int Ps2_ice_flag;
unsigned int PS2_Render_tex_sub_flag;
unsigned int Ps2_tex_load_tp_cancel;
/* unused below
unsigned int Ps2_highlight;
float Ps2_rand_seed[4];
unsigned int Ps2_divide_flag;
int _nj_tex_count;*/

unsigned char* Ps2_MOVIE = &Ps2_PBUFF[1179648]; 









// 99.93% matching
extern int pcIniGetInt(const char* key, int def);

int pcWide2DUnclipped;   /* widescreen: 2D drawn into the side areas on purpose (backgrounds) */
int pcWide2DFullWidth;   /* widescreen: full-width 2D that covers the picture (screen filters) */
int pcWide2DKeep43;      /* widescreen: full screen 2D that is 4:3 art although translucent */
int pcWide2DTrimRight;   /* widescreen: leave out the piece's last texel column (a screen-edge border) */
int pcWide2DStretch;     /* widescreen: 2D that is the 3D view itself (drawn back from a render texture) */

/* widescreen: clip a 2D rectangle (sprite, or quad with two distinct x values) to the 4:3
 * frame, 1728..2368 in GS coordinates. Vertices are 3 qwords: ST/Q (or UV), RGBA, XYZ. */
static void pc_wide_clip(unsigned int* v, unsigned int num, int uv)
{
    static unsigned int orig[64 * 12];
    float xa = ((float*)v)[8], xb = xa;
    unsigned int i, j, k;

    for (i = 0; i < num; i++)
    {
        float x = ((float*)v)[(i * 12) + 8];

        if ((x != xa) && (xb == xa))
        {
            xb = x;
        }
        else if ((x != xa) && (x != xb))
        {
            return;   /* not a rectangle: leave it */
        }
    }

    memcpy(orig, v, num * 48);   /* interpolate from the unclipped corners */

    for (i = 0; i < num; i++)
    {
        unsigned int* a = &v[i * 12];
        float x = ((float*)a)[8];
        float e = (x < 1728.0f) ? 1728.0f : (x > 2368.0f) ? 2368.0f : x;
        unsigned int* b = NULL;
        float t;

        if (e == x)
        {
            continue;
        }

        /* the vertex across the rectangle on the same row (a sprite has just two) */
        for (j = 0; j < num; j++)
        {
            unsigned int* c = &orig[j * 12];

            if ((((float*)c)[8] != x) && ((num == 2) || (((float*)c)[9] == ((float*)a)[9])))
            {
                b = c;
                break;
            }
        }

        if (b == NULL)
        {
            continue;
        }

        t = (e - x) / (((float*)b)[8] - x);

        /* a sprite's other vertex is the opposite corner: only the horizontal texture
         * coordinate follows x there */
        if (uv)
        {
            for (k = 0; k < ((num > 2) ? 2u : 1u); k++)
            {
                a[k] = (unsigned int)((int)a[k] + (int)(t * ((int)b[k] - (int)a[k])));
            }
        }
        else
        {
            for (k = 0; k < ((num > 2) ? 3u : 1u); k++)
            {
                ((float*)a)[k] += t * (((float*)b)[k] - ((float*)a)[k]);
            }
        }

        /* sprites are flat shaded from their last vertex; the first one's color is unset */
        for (k = 4; (num > 2) && (k < 8); k++)
        {
            a[k] = (unsigned int)((int)a[k] + (int)(t * ((int)b[k] - (int)a[k]) + 0.5f));   /* vertice sintetico del recorte propio: no existe en la GS, se aproxima el valor exacto (natural) */
        }

        ((float*)a)[8] = e;

        if (num > 2)
        {
            ((float*)a)[10] += t * (((float*)b)[10] - ((float*)a)[10]);
        }
    }
}

/* CLAUDE-NOTE[N9]: dos descartes silenciosos al principio: (1) textured && Ps2_now_tex == NULL -> return sin log;
 * (2) mas abajo, en la ruta nativa 2D: count<1 || count>16384 -> return. Anadir contadores/log aqui.
 * CLAUDE-NOTE[N8]: la ruta nativa (clip_3d_on == 0) dibuja INMEDIATAMENTE en orden de llamada. El original metia el 2D en
 * el OT (Ps2AddOT, 4096 buckets por z) y lo pintaba en Ps2DrawOTag; esa prioridad se perdio. Los 2D con blend, ademas, se
 * difieren al flush (ver pc_renderer.c queue_transparent). Con clip_3d_on != 0 se cae al codigo PS2 original, que termina
 * en Ps2AddOT (inerte en PC): esos primitivos no se dibujan.
 * CLAUDE-NOTE[N11]: en la rama no-sprite de la ruta nativa, vertices[i].q no se inicializa (malloc sin memset). */
/* pri de njDraw*2D (<= -1; -1 = mas cerca): la GS lo convertia con sz = a + b/pri, equivalente a un Z de vista = -pri */
static float pcPriToViewZ(float pri)
{
    float z = -pri;
    if (!(z >= 1.0f)) z = 1.0f;
    if (z > 65535.0f) z = 65535.0f;
    return z;
}

static void pcPrimLog(const char* what, unsigned long prim, unsigned int num)
{
    static unsigned calls, drops;
    /* no "long long" / extern pcLog here: "long" is a 64-bit macro in game code under MSVC */
    unsigned int hi = (unsigned int)(prim >> 32), lo = (unsigned int)prim;
    if (what == NULL) { if (pcLogDebug() && (calls++ % 300) < 6) pcLog("Ps2AddPrim: prim=%08x%08x num=%u tex=%s", hi, lo, num, Ps2_now_tex ? "set" : "NULL"); }
    else if (drops++ < 40) pcLog("Ps2AddPrim DROP (%s): prim=%08x%08x num=%u", what, hi, lo, num);
}

/* Diagnostico (solo en los 2 primeros frames de la rafaga F8): cada llamada de dibujo 3D/2D con su PRIM decodificado y los
 * primeros vertices CRUDOS tal como los dejo el juego (3 qwords por vertice: S,T,Q,flags / RGBA / X,Y,Z,F). Sirve para
 * saber QUIEN emite una primitiva (los vertices y la PRIM delatan al llamador) y comprobar el tipo (6 = sprite: 2 vertices por
 * rectangulo), el numero de vertices, la textura y la niebla (F, ultima palabra) que llega al renderer. */
static void pcPrimDiag(const char* who, unsigned long prim, const void* dp, unsigned int num)
{
    extern int pcRendererBurstDiag(void);
    static unsigned int lines;
    const float* v = (const float*)dp;
    unsigned int i, n = num < 4 ? num : 4;

    if (!pcRendererBurstDiag()) { lines = 0; return; }
    if (lines == 0) {
        extern void pcFogDiag(void);
        pcFogDiag();
    }
    if (lines++ >= 220 || dp == NULL)
        return;
    pcLog("P3D %s: prim=%08x%08x type=%u TME=%u ABE=%u FGE=%u FST=%u IIP=%u num=%u tex=%s", who,
          (unsigned int)(prim >> 32), (unsigned int)prim, PC_PRIM_TOPOLOGY(prim), (unsigned int)((prim >> 51) & 1u),
          (unsigned int)((prim >> 53) & 1u), (unsigned int)((prim >> 52) & 1u), (unsigned int)((prim >> 55) & 1u),
          (unsigned int)((prim >> 50) & 1u), num, Ps2_now_tex ? "set" : "NULL");
    for (i = 0; i < n; i++, v += 12) {
        unsigned int c[4];
        memcpy(c, v + 4, sizeof(c));
        pcLog("    v%u: stq=(%.4f %.4f %.4f) col=%08x %08x %08x %08x  xyz=(%.1f %.1f %.1f) F=%.1f", i, v[0], v[1], v[2],
              c[0], c[1], c[2], c[3], v[8], v[9], v[10], v[11]);
    }
}

/* Coordenada U o V de una primitiva con PRIM.FST=1 (registro UV de la GS): 14 bits, punto fijo 12.4 -> texels. La palabra llega
 * como float en el buffer de vertices; se reinterpreta su patron de bits. */
static float pcFixedUv(float word)
{
    unsigned int bits;
    memcpy(&bits, &word, sizeof(bits));
    return (float)(bits & 0x3FFFu) / 16.0f;
}

/* Punto de muestreo de la GS. La GS evalua UV en la coordenada ENTERA del pixel (su centro esta en i, no en i+0.5); el juego lo
 * sabe: sus piezas 2D traen UV = texel + 0.5 en el borde (40..104 px <-> u 4.5..68.5: el borde izquierdo muestrea el centro
 * del texel 4). GL evalua en el centro del pixel (i+0.5): sin corregir, lee medio texel adelantado (mezcla de dos texels, y con
 * un recorte de un texel entero, ya retirado). Se evalua en el mismo punto que la GS: uv' = uv(X - 0.5, Y - 0.5) = uv - 0.5 * (duv/dx + duv/dy),
 * con el gradiente en pixeles del juego (antes del ajuste de widescreen). Vale para cualquier escala, orientacion o espejo.
 * ui_uv_gs_sample=1 (por defecto) lo activa; 0 deja las UV tal como llegan del juego. */
/* Filtro bilineal premultiplicado en las piezas 2D (INI ui_premul_filter: 0 no, 1 si, 2 si + mascara alfa sin filtrar (defecto)): quita los halos oscuros junto a texels alfa 0 al ampliar */
static int pcUiPremul(void)
{
    static int mode = -1;

    if (mode < 0)
    {
        mode = pcIniGetInt("ui_premul_filter", 2);
        if (mode < 0 || mode > 2) mode = 2;   /* 0 = off, 1 = bilineal premultiplicado, 2 = ademas la mascara (alfa) del texel mas cercano */
        pcLog("UI UV: ui_premul_filter=%d", mode);
    }
    return mode;
}

static int pcUiGsSample(void)
{
    static int mode = -1;

    if (mode < 0)
    {
        mode = pcIniGetInt("ui_uv_gs_sample", 1) != 0;
        pcLog("UI UV: ui_uv_gs_sample=%d ui_uv_clamp=%d", mode, pcIniGetInt("ui_uv_clamp", 1));
    }
    return mode;
}

/* Desplazamiento de UV (du, dv) para una pieza de n vertices; dp: 12 floats por vertice (UV en palabras 0/1, XY en 8/9) */
static void pcUiGsSampleShift(const float* dp, unsigned int n, float* du, float* dv)
{
    const unsigned int* w = (const unsigned int*)dp;
    unsigned int t;

    *du = *dv = 0.0f;
    for (t = 0; t + 2 < n; t++)
    {
        const float x0 = dp[(t * 12) + 8], y0 = dp[(t * 12) + 9];
        const float x1 = dp[((t + 1) * 12) + 8] - x0, y1 = dp[((t + 1) * 12) + 9] - y0;
        const float x2 = dp[((t + 2) * 12) + 8] - x0, y2 = dp[((t + 2) * 12) + 9] - y0;
        const float det = x1 * y2 - x2 * y1;
        float u1, u2, v1, v2;

        if (fabsf(det) < 1e-3f)
            continue;
        u1 = (float)(w[((t + 1) * 12) + 0] & 0x3FFFu) / 16.0f - (float)(w[(t * 12) + 0] & 0x3FFFu) / 16.0f;
        u2 = (float)(w[((t + 2) * 12) + 0] & 0x3FFFu) / 16.0f - (float)(w[(t * 12) + 0] & 0x3FFFu) / 16.0f;
        v1 = (float)(w[((t + 1) * 12) + 1] & 0x3FFFu) / 16.0f - (float)(w[(t * 12) + 1] & 0x3FFFu) / 16.0f;
        v2 = (float)(w[((t + 2) * 12) + 1] & 0x3FFFu) / 16.0f - (float)(w[(t * 12) + 1] & 0x3FFFu) / 16.0f;
        *du = -0.5f * (((u1 * y2 - u2 * y1) + (u2 * x1 - u1 * x2)) / det);
        *dv = -0.5f * (((v1 * y2 - v2 * y1) + (v2 * x1 - v1 * x2)) / det);
        return;
    }
}

/* Pieza 2D cruda para el volcado/tabla de UV (pc_uvtable.h): lo que llega del juego, antes de cualquier ajuste de UV o de pantalla ancha.
 * Los sprites (topologia 6) solo usan sus dos primeras esquinas. Devuelve 0 si la pieza no se puede describir. */
static int pcUiPieceFromPrim(PcUiPiece* p, unsigned long prim, const void* dp, unsigned int num)
{
    const float* f = (const float*)dp;
    const unsigned int* w = (const unsigned int*)dp;
    float tw = 1.0f, th = 1.0f;
    unsigned int i, n = num;
    TIM2_PICTUREHEADER_EX* ext;

    if ((Ps2_now_tex == NULL) || (n < 1) || (n > PC_UIPIECE_MAX))
        return 0;
    ext = (TIM2_PICTUREHEADER_EX*)(Ps2_now_tex->texinfo.texsurface.pSurface);
    if (ext == NULL)
        return 0;
    pcRendererCurrentTextureSize(&tw, &th);
    p->gindex = (unsigned int)ext->Gindex;
    p->tex_w = (int)(tw + 0.5f);
    p->tex_h = (int)(th + 0.5f);
    p->topology = (int)PC_PRIM_TOPOLOGY(prim);
    p->fst = (prim & PC_PRIM_FST) != 0;
    if (p->topology == PC_PRIM_SPRITE)
    {
        if (n < 2)
            return 0;
        n = 2;
    }
    p->n = (int)n;
    for (i = 0; i < n; i++, f += 12, w += 12)
    {
        p->x16[i] = (int)floorf((f[8] - 1728.0f) * 16.0f + 0.5f);
        p->y16[i] = (int)floorf((f[9] - 1808.0f) * 16.0f + 0.5f);
        if (p->fst)
        {
            p->u16[i] = (int)(w[0] & 0x3FFFu);
            p->v16[i] = (int)(w[1] & 0x3FFFu);
        }
        else
        {
            p->u16[i] = (int)floorf(f[0] * tw * 16.0f + 0.5f);
            p->v16[i] = (int)floorf(f[1] * th * 16.0f + 0.5f);
        }
    }
    return 1;
}

void Ps2AddPrim2D(unsigned long prim, void* dp, unsigned int num)
{
    PcUiPiece ui_piece;
    int ui_piece_valid = 0;
    unsigned int i;             
    float x;                   
    float y;                    
    float wide_2d = 1.0f;
    static unsigned int wide_buf[64 * 12];

    pcPrimLog(NULL, prim, num);
    
    if ((prim & PC_PRIM_TME))
    { 
        if (Ps2_now_tex == NULL) 
        { 
            pcPrimLog("textured, no current texture", prim, num);
            return;
        }
        
        if (((prim & PC_PRIM_ABE)) && (Ps2_use_pt_flag != 0)) 
        { 
            prim &= ~PC_PRIM_ABE; 
        }
        
        if ((!(prim & PC_PRIM_ABE)) && (((TIM2_PICTUREHEADER_EX*)(Ps2_now_tex->texinfo.texsurface.pSurface))->TpFlag != 0)) 
        { 
            Ps2_tex_load_tp_cancel = 1; 
            
            Ps2TexLoad(Ps2_now_tex);
            
            Ps2_tex_load_tp_cancel = 0; 
        }
    } 
    
    if ((prim & PC_PRIM_TME) && pcUiUvWanted())
        ui_piece_valid = pcUiPieceFromPrim(&ui_piece, prim, dp, num);

    if ((prim & PC_PRIM_TME) && (prim & PC_PRIM_FST) && (num <= 64))
    {
        memcpy(wide_buf, dp, num * 48);
        dp = wide_buf;
        if (pcWide2DTrimRight)
        {
            unsigned int i2, umax = 0;

            for (i2 = 0; i2 < num; i2++)
            {
                if ((wide_buf[i2 * 12] & 0x3FFF) > umax) umax = wide_buf[i2 * 12] & 0x3FFF;
            }

            for (i2 = 0; i2 < num; i2++)
            {
                if ((wide_buf[i2 * 12] & 0x3FFF) == umax) wide_buf[i2 * 12] -= 16;
            }
        }
    }

    /* widescreen: 2D keeps its 4:3 layout in the middle of the stretched frame. Primitives
     * that cover the whole width stay full width when they are untextured (fades, flashes) or
     * translucent full screen overlays (room darkness filters); opaque full screen pictures
     * (logos, title) are 4:3 art and get pillarboxed like the rest. */
    {
        extern float pcVideoWideScale(void);

        wide_2d = pcVideoWideScale();

        if (wide_2d < 1.0f)
        {
            float x0 = 4096.0f, x1 = -4096.0f, y0 = 4096.0f, y1 = -4096.0f;

            for (i = 0; i < num; i++)
            {
                float vx = ((float*)dp)[(i * 12) + 8];
                float vy = ((float*)dp)[(i * 12) + 9];

                if (vx < x0) x0 = vx;
                if (vx > x1) x1 = vx;
                if (vy < y0) y0 = vy;
                if (vy > y1) y1 = vy;
            }

            if (pcWide2DStretch)
            {
                /* the room drawn into a texture already has the wider view, squeezed into the 640
                 * wide frame like the screen itself: stretched back, whatever its outline */
                wide_2d = 1.0f;
            }
            else if ((x0 <= 1728.0f + 1.0f) && (x1 >= 2368.0f - 1.0f) && !pcWide2DKeep43)
            {
                if (pcWide2DFullWidth || !(prim & PC_PRIM_TME) ||
                    ((prim & PC_PRIM_ABE) && (y0 <= 1808.0f + 1.0f) && (y1 >= 2288.0f - 1.0f)))
                {
                    wide_2d = 1.0f;
                }
            }

            /* 2D beyond the 4:3 edges (panels parked off screen or sliding in) was hidden by
             * the screen edge; squeezed, it would show in the side areas. Backgrounds the
             * game code extends into those areas on purpose set pcWide2DUnclipped. */
            /* Pieces reaching at most 32 pixels past an edge belong to panels drawn running off
             * the edge of the screen: they are drawn whole, so the panel continues instead of
             * ending in a hard cut. */
            if ((wide_2d < 1.0f) && !pcWide2DUnclipped && (x0 >= 1728.0f - 32.0f) && (x1 <= 2368.0f + 32.0f))
            {
            }
            else if ((wide_2d < 1.0f) && !pcWide2DUnclipped)
            {
                if ((x1 <= 1728.0f) || (x0 >= 2368.0f))
                {
                    pcPrimLog("wide2D off-screen", prim, num);
                    return;
                }

                if (((x0 < 1728.0f) || (x1 > 2368.0f)) && (num <= 64))
                {
                    if (dp != wide_buf)
                    {
                        memcpy(wide_buf, dp, num * 48);
                        dp = wide_buf;
                    }

                    pc_wide_clip((unsigned int*)wide_buf, num, (prim & PC_PRIM_FST) != 0);
                }
            }
        }
    }

    /* Native 2D path: consume Ninja's screen-space vertices directly. No VU1 packet,
       GIF tag, scratchpad DMA, GS register write or GS ordering-table submission. */
    {
        PcNativeVertex* vertices;
        PcNativeVertex sprite[6];
        PcNativeDrawState state;
        unsigned int topology = PC_PRIM_TOPOLOGY(prim);
        unsigned int i;
        int textured = (prim & PC_PRIM_TME) != 0;
        int transparent = (prim & PC_PRIM_ABE) != 0;
        int use_uv = (prim & PC_PRIM_FST) != 0;
        int count = (int)num;
        int owned = 0;
        int sprite_expanded = 0;
        int ui_table_hit = 0;
        int ui_edge_mask = 0;   /* bordes UV sin acotar (fila E de la tabla): la pieza vecina continua el arte */
        float texture_width = 1.0f, texture_height = 1.0f;
        /* njDrawLine2D pasa n+1 entradas: la ultima nunca se escribe (pila sin inicializar, en el mapa XY=0 y pri=0), y daba una clave de OT
         * basura que mandaba la rejilla del mapa DESPUES del oscurecido del zoom (la repintaba sin atenuar). En lineas la clave sale
         * del ultimo vertice real (count - 2). */
        const int key_vertex = (((topology == 1u) || (topology == 2u)) && (count >= 2)) ? (count - 2) : (count > 0 ? count - 1 : 0);
        float use_last_pri = ((const float*)dp)[(size_t)key_vertex * 12u + 10u];

        pcPrimDiag("Ps2AddPrim(2D)", prim, dp, num);
        if (count < 1 || count > 16384)
            { pcPrimLog("bad count", prim, num); return; }
        if (textured && (Ps2_now_tex == NULL))
            { pcPrimLog("native textured, no texture", prim, num); return; }

        if ((topology == 6u) && (count >= 2))
        {
            const float* a = (const float*)dp;
            const float* b = a + 12;
            float x0 = a[8], y0 = a[9], x1 = b[8], y1 = b[9];
            float u0, v0, u1, v1;
            const float* color = b + 4;
            float cf[4];
            float pri_depth = pcRendererDepthFromViewZ(pcPriToViewZ(b[10]));
            unsigned int ci[4];

            /* CLAUDE-FIX: njDraw*2D guarda el color como ENTEROS (0..255, alfa 0..128) en esas palabras, no como float.
             * Leerlos como float daba ~0 (UI negra/transparente). Las UV (ST) van normalizadas como u/256 (ITOF12). */
            pcRendererCurrentTextureSize(&texture_width, &texture_height);
            memcpy(ci, color, sizeof(ci));
            cf[0] = (float)(ci[0] & 0xFFu); cf[1] = (float)(ci[1] & 0xFFu);
            cf[2] = (float)(ci[2] & 0xFFu); cf[3] = (float)(ci[3] & 0xFFu);
            if (use_uv) {
                /* PRIM.FST=1: palabras 0 y 1 = U,V en punto fijo 12.4 (texels * 16), no ST flotantes */
                u0 = pcFixedUv(a[0]); v0 = pcFixedUv(a[1]); u1 = pcFixedUv(b[0]); v1 = pcFixedUv(b[1]);
            } else {
                u0 = a[0] * texture_width;  v0 = a[1] * texture_height;
                u1 = b[0] * texture_width;  v1 = b[1] * texture_height;
            }
            color = cf;

            if (wide_2d < 1.0f) {
                x0 = 2048.0f + (x0 - 2048.0f) * wide_2d;
                x1 = 2048.0f + (x1 - 2048.0f) * wide_2d;
            }
            memset(sprite, 0, sizeof(sprite));
            for (i = 0; i < 6; i++) {
                static const unsigned char corner_map[6] = { 0, 1, 2, 0, 2, 3 };
                unsigned int corner = corner_map[i];
                float x, y, u, v;
                if (corner == 0) { x=x0; y=y0; u=u0; v=v0; }
                else if (corner == 1) { x=x1; y=y0; u=u1; v=v0; }
                else if (corner == 2) { x=x1; y=y1; u=u1; v=v1; }
                else { x=x0; y=y1; u=u0; v=v1; }
                sprite[i].x = x - 1728.0f;
                sprite[i].y = y - 1808.0f;
                sprite[i].z = pri_depth;
                sprite[i].r = fminf(fmaxf(color[0] / 255.0f, 0.0f), 1.0f);
                sprite[i].g = fminf(fmaxf(color[1] / 255.0f, 0.0f), 1.0f);
                sprite[i].b = fminf(fmaxf(color[2] / 255.0f, 0.0f), 1.0f);
                sprite[i].a = fminf(fmaxf(color[3] / 128.0f, 0.0f), 1.0f);
                sprite[i].u = u;
                sprite[i].v = v;
                sprite[i].q = 1.0f;
                sprite[i].fog = 1.0f;
            }
            vertices = sprite;
            count = 6;
            topology = 3u;
            sprite_expanded = 1;
        }
        else
        {
            const float* source = (const float*)dp;
            vertices = (PcNativeVertex*)malloc((size_t)count * sizeof(*vertices));
            if (vertices == NULL)
                return;
            owned = 1;

            pcRendererCurrentTextureSize(&texture_width, &texture_height);
            for (i = 0; i < (unsigned int)count; i++, source += 12) {
                float x = source[8];
                float y = source[9];
                unsigned int ci[4];
                memcpy(ci, source + 4, sizeof(ci));
                if (wide_2d < 1.0f)
                    x = 2048.0f + (x - 2048.0f) * wide_2d;
                vertices[i].x = x - 1728.0f;
                vertices[i].y = y - 1808.0f;
                vertices[i].z = pcRendererDepthFromViewZ(pcPriToViewZ(source[10]));
                vertices[i].r = fminf(fmaxf((float)(ci[0] & 0xFFu) / 255.0f, 0.0f), 1.0f);
                vertices[i].g = fminf(fmaxf((float)(ci[1] & 0xFFu) / 255.0f, 0.0f), 1.0f);
                vertices[i].b = fminf(fmaxf((float)(ci[2] & 0xFFu) / 255.0f, 0.0f), 1.0f);
                vertices[i].a = fminf(fmaxf((float)(ci[3] & 0xFFu) / 128.0f, 0.0f), 1.0f);
                if (use_uv) {
                    vertices[i].u = pcFixedUv(source[0]);
                    vertices[i].v = pcFixedUv(source[1]);
                } else {
                    vertices[i].u = source[0] * texture_width;
                    vertices[i].v = source[1] * texture_height;
                }
                vertices[i].fog = 1.0f;
                vertices[i].q = 1.0f;
            }
        }

        memset(&state, 0, sizeof(state));
        state.texture = pcRendererCurrentTexture();
        pcRendererCurrentTextureSize(&texture_width, &texture_height);
        state.texture_width = texture_width;
        state.texture_height = texture_height;
        pcRendererCurrentTextureCombine(&state.texture_function, &state.texture_alpha);
        state.textured = textured && (state.texture != 0);
        state.blend = transparent;
        /* GS: 2D con ZTE=1/GEQUAL y Z = f(pri) (mismo espacio que el 3D); la prioridad decide quien queda delante. */
        state.depth_test = 1;
        state.depth_write = 1;
        state.alpha_test = 1;
        state.alpha_ref = 0.004f;
        state.linear_filter = 1;
        state.ui_premul_filter = pcUiPremul();
        state.screen_space = 1;
        state.cull_backfaces = 0;
        if (textured && use_uv && pcUiGsSample() && count > 0)
        {
            float du, dv;
            int k;

            if (sprite_expanded)   /* sprite ya expandido a dos triangulos: dp trae solo 2 vertices */
            {
                const float* sa = (const float*)dp;
                const float sx = sa[12 + 8] - sa[8], sy = sa[12 + 9] - sa[9];
                const float su = pcFixedUv(sa[12]) - pcFixedUv(sa[0]), sv = pcFixedUv(sa[13]) - pcFixedUv(sa[1]);

                du = (fabsf(sx) >= 1e-3f) ? -0.5f * su / sx : 0.0f;
                dv = (fabsf(sy) >= 1e-3f) ? -0.5f * sv / sy : 0.0f;
            }
            else
            {
                pcUiGsSampleShift((const float*)dp, num, &du, &dv);
            }
            for (k = 0; k < count; k++)
            {
                vertices[k].u += du;
                vertices[k].v += dv;
            }
        }
        if (ui_piece_valid && state.textured && count > 0)
        {
            /* Volcado (rafaga F8) y tabla de correcciones: la pieza se identifica por su geometria cruda (pc_uvtable.h). */
            float def_uv[2 * PC_UIPIECE_MAX], tab_uv[2 * PC_UIPIECE_MAX];
            const float* chk = (const float*)dp;
            int j, unchanged = 1;

            for (j = 0; j < ui_piece.n; j++)
            {
                const int vi = sprite_expanded ? (j ? 2 : 0) : j;   /* sprite expandido: esquina 0 -> vertice 0, esquina 2 -> vertice 2 */
                def_uv[2 * j] = vertices[vi].u;
                def_uv[2 * j + 1] = vertices[vi].v;
            }
            pcUiUvCapture(&ui_piece, def_uv);
            /* una pieza recortada por el ajuste de pantalla ancha ya no es la medida: se deja como esta */
            for (j = 0; j < ui_piece.n && unchanged; j++)
            {
                if (((int)floorf((chk[j * 12 + 8] - 1728.0f) * 16.0f + 0.5f) != ui_piece.x16[j]) ||
                    ((int)floorf((chk[j * 12 + 9] - 1808.0f) * 16.0f + 0.5f) != ui_piece.y16[j]))
                    unchanged = 0;
            }
            if (unchanged && pcUiUvTableLookup(&ui_piece, tab_uv))
            {
                if (sprite_expanded)
                {
                    static const unsigned char corner_map[6] = { 0, 1, 2, 0, 2, 3 };
                    for (j = 0; j < 6; j++)
                    {
                        const int c = corner_map[j];   /* 0:(u0,v0) 1:(u1,v0) 2:(u1,v1) 3:(u0,v1) */
                        vertices[j].u = tab_uv[(c == 1 || c == 2) ? 2 : 0];
                        vertices[j].v = tab_uv[(c == 2 || c == 3) ? 3 : 1];
                    }
                }
                else
                {
                    for (j = 0; j < count; j++)
                    {
                        vertices[j].u = tab_uv[2 * j];
                        vertices[j].v = tab_uv[2 * j + 1];
                    }
                }
                ui_table_hit = 1;
            }
            if (unchanged)
                ui_edge_mask = pcUiUvEdgeMask(&ui_piece);
        }
        if (state.textured && count > 0)
        {
            /* Piezas 2D cortadas de un atlas. Ampliadas, el filtrado en su borde mezclaria la pieza vecina: solo pueden muestrear sus
             * propios texels, desde medio texel dentro de su rectangulo UV (lo que hacia el renderer GS de pc-port). Se hace con
             * ui_uv_clamp (1 por defecto) y siempre con las piezas de la tabla de UV.
             * Ademas ninguna pieza muestrea fuera de la textura: varias (la tira de pelicula del menu de opciones, el texto lateral del
             * menu de estado) llegan a u = 513 en una textura de 512 y GL las envolvia (REPEAT) hacia el borde opuesto del atlas; la GS
             * las dejaba en el ultimo texel (CLAMP). Sobrepasar el borde por poco (2 texels como mucho) es un CLAMP, no un REPEAT. */
            static int uv_clamp_mode = -1;
            float u0 = vertices[0].u, v0 = vertices[0].v, u1 = u0, v1 = v0;
            const float tw = texture_width, th = texture_height;
            int k, inset, past_edge;

            if (uv_clamp_mode < 0)
                uv_clamp_mode = pcIniGetInt("ui_uv_clamp", 1);
            for (k = 1; k < count; k++)
            {
                if (vertices[k].u < u0) u0 = vertices[k].u;
                if (vertices[k].u > u1) u1 = vertices[k].u;
                if (vertices[k].v < v0) v0 = vertices[k].v;
                if (vertices[k].v > v1) v1 = vertices[k].v;
            }
            past_edge = ((u1 > tw + 0.01f) && (u1 <= tw + 2.0f)) || ((v1 > th + 0.01f) && (v1 <= th + 2.0f)) ||
                        ((u0 < -0.01f) && (u0 >= -2.0f)) || ((v0 < -0.01f) && (v0 >= -2.0f));
            inset = (uv_clamp_mode != 0) || ui_table_hit;
            if (inset || past_edge)
            {
                if (inset)
                {
                    /* un borde abierto (mascara E) no se acota: el filtro bilineal mezcla con el texel vecino, que es el que
                     * muestra la pieza contigua (sin escalon duro en la costura a escala > 1x) */
                    if (u1 - u0 >= 1.0f)
                    {
                        if (!(ui_edge_mask & 1)) u0 += 0.5f;
                        if (!(ui_edge_mask & 4)) u1 -= 0.5f;
                    }
                    else { u0 = u1 = (u0 + u1) * 0.5f; }
                    if (v1 - v0 >= 1.0f)
                    {
                        if (!(ui_edge_mask & 2)) v0 += 0.5f;
                        if (!(ui_edge_mask & 8)) v1 -= 0.5f;
                    }
                    else { v0 = v1 = (v0 + v1) * 0.5f; }
                }
                if (tw > 1.0f && th > 1.0f)
                {
                    if (u0 < 0.5f) u0 = 0.5f;
                    if (u0 > tw - 0.5f) u0 = tw - 0.5f;
                    if (u1 < 0.5f) u1 = 0.5f;
                    if (u1 > tw - 0.5f) u1 = tw - 0.5f;
                    if (v0 < 0.5f) v0 = 0.5f;
                    if (v0 > th - 0.5f) v0 = th - 0.5f;
                    if (v1 < 0.5f) v1 = 0.5f;
                    if (v1 > th - 0.5f) v1 = th - 0.5f;
                }
                state.uv_clamp = 1;
                state.uv_clamp_rect[0] = u0; state.uv_clamp_rect[1] = v0;
                state.uv_clamp_rect[2] = u1; state.uv_clamp_rect[3] = v1;
            }
        }
        {
            /* Ps2AddOT usa el sz del ultimo vertice como clave del OT */
            float zv = pcPriToViewZ(use_last_pri);
            state.ot_z_valid = 1;
            state.ot_z = 65537.0f / zv + 1.0f;
            /* el 2D opaco tambien pasaba por el OT: fondo y rejilla del mapa comparten Z16 y solo los separa el orden */
            state.ot_queue = 1;
        }

        switch (topology) {
        case 0: pcRendererDrawPoints(vertices, count, &state); break;
        case 1: pcRendererDrawLines(vertices, count, &state); break;
        case 2: pcRendererDrawLineStrip(vertices, count, &state); break;
        case 3: pcRendererDrawTriangles(vertices, count, &state); break;
        case 4: pcRendererDrawTriangleStrip(vertices, count, &state); break;
        case 5:
            if (count >= 3) {
                PcNativeVertex* fan = (PcNativeVertex*)malloc((size_t)(count - 2) * 3u * sizeof(*fan));
                if (fan != NULL) {
                    unsigned int t, n = 0;
                    for (t = 1; t + 1 < (unsigned int)count; t++) {
                        fan[n++] = vertices[0]; fan[n++] = vertices[t]; fan[n++] = vertices[t + 1];
                    }
                    pcRendererDrawTriangles(fan, (int)n, &state);
                    free(fan);
                }
            }
            break;
        default:
            pcRendererDrawTriangles(vertices, count, &state);
            break;
        }

        if (owned)
            free(vertices);
        return;
    }
}


/* Etapa final del pipeline 3D (Ps2AddPrim3D*): lo que la GS recibia tras el empaquetador VU0.
 *
 * El juego (vu1DrawTriangleStrip*, njCnk*) entrega vertices ya proyectados a coordenadas de la GS: ST/Q, color y XYZ + fog,
 * con el "kick" por vertice en la cuarta palabra (32768 = el vertice no cierra triangulo: cara trasera o triangulo que el
 * recorte reemplazo por otros). pcPs2Prim3DCore es el empaquetador original: calcula el Z de la GS, el XY en 12.4, los
 * flags de recorte (ADC) y la Z media. Aqui se dibuja exactamente ese resultado: nada se reproyecta ni se reordena.
 *
 * Orden de los primitivos con ABE (Ps2AddOT):
 *   PC_OT_AVERAGE      Z media de los vertices
 *   PC_OT_FIXED        Z dada por quien llama (Ps2AddPrimPrio)
 *   PC_OT_PER_TRIANGLE Ps2AddPrim3DExI: un item por triangulo con Z minima/media/maxima segun ViewType
 *   PC_OT_IMMEDIATE    sin OT: la GS lo dibujaba al momento */
typedef enum { PC_OT_IMMEDIATE, PC_OT_AVERAGE, PC_OT_FIXED, PC_OT_PER_TRIANGLE } PcOtPolicy;

typedef struct {
    int floating_color;     /* RGBA en float (0..255) en lugar de enteros */
    int shadow_mask;        /* contexto 2 (volumen de sombra): sin prueba de alfa ni niebla, siempre inmediato */
    PcOtPolicy ot;
    float ot_z;             /* PC_OT_FIXED */
} PcPrim3DMode;

/* Constructor con nombre: evita inicializadores posicionales (el orden de los campos ya no importa a quien llama). */
static PcPrim3DMode pcPrim3DModeMake(int floating_color, int shadow_mask, PcOtPolicy ot, float ot_z)
{
    PcPrim3DMode m;
    m.floating_color = floating_color;
    m.shadow_mask = shadow_mask;
    m.ot = ot;
    m.ot_z = ot_z;
    return m;
}


/* Ps2AddOT: con Ps2_ice_flag las texturas de hielo se ordenan con Z >> 12 en lugar de Z >> 4. */
static int pcOtCoarse(void)
{
    unsigned int id;
    if (Ps2_ice_flag == 0 || Ps2_now_tex == NULL)
        return 0;
    id = Ps2_now_tex->globalIndex & 0xFFFFF;
    return ((id >= 26510) && (id <= 26614)) || (id == 107170);
}

/* Ensambla los vertices en una lista respetando el kick (ADC) de la GS: el primitivo que cierra un vertice con kick no se
 * dibuja, pero el vertice sigue contando para los siguientes. Devuelve el numero de vertices de salida. */
static unsigned int pcAssemblePrepared(const PcNativeVertex* v, const unsigned char* kick, unsigned int count,
                                       unsigned int topology, PcNativeVertex* out, int reverse_winding)
{
    unsigned int i, n = 0;
    switch (topology) {
    case 0: /* puntos */
        for (i = 0; i < count; i++) if (!kick[i]) out[n++] = v[i];
        break;
    case 1: /* lineas */
        for (i = 1; i < count; i += 2) if (!kick[i]) { out[n++] = v[i - 1]; out[n++] = v[i]; }
        break;
    case 2: /* tira de lineas */
        for (i = 1; i < count; i++) if (!kick[i]) { out[n++] = v[i - 1]; out[n++] = v[i]; }
        break;
    case 4: /* strip: conserva la paridad alterna; opcionalmente invierte cada cara individual */
        for (i = 2; i < count; i++) if (!kick[i]) {
            if (i & 1u) {
                out[n++] = v[reverse_winding ? i - 2 : i - 1];
                out[n++] = v[reverse_winding ? i - 1 : i - 2];
            } else {
                out[n++] = v[reverse_winding ? i - 1 : i - 2];
                out[n++] = v[reverse_winding ? i - 2 : i - 1];
            }
            out[n++] = v[i];
        }
        break;
    case 5: /* fan */
        for (i = 2; i < count; i++) if (!kick[i]) {
            out[n++] = v[reverse_winding ? i - 1 : 0];
            out[n++] = v[reverse_winding ? 0 : i - 1];
            out[n++] = v[i];
        }
        break;
    case 6: /* sprite: 2 vertices = esquina y esquina opuesta; rectangulo alineado a los ejes (2 triangulos) */
        for (i = 1; i < count; i += 2) {
            PcNativeVertex c0, c1, c2, c3;
            if (kick[i])
                continue;
            /* La GS pinta el sprite con el color, la Z y la niebla del SEGUNDO vertice (sin gradiente); las coordenadas de
             * textura van de la primera esquina a la opuesta. */
            c0 = v[i]; c1 = v[i]; c2 = v[i]; c3 = v[i];
            c0.x = v[i - 1].x; c0.y = v[i - 1].y; c0.u = v[i - 1].u; c0.v = v[i - 1].v; c0.q = v[i - 1].q;
            c1.x = v[i].x;     c1.y = v[i - 1].y; c1.u = v[i].u;     c1.v = v[i - 1].v;
            c2.x = v[i].x;     c2.y = v[i].y;     c2.u = v[i].u;     c2.v = v[i].v;
            c3.x = v[i - 1].x; c3.y = v[i].y;     c3.u = v[i - 1].u; c3.v = v[i].v;     c3.q = v[i - 1].q;
            out[n++] = c0; out[n++] = c1; out[n++] = c2;
            out[n++] = c0; out[n++] = c2; out[n++] = c3;
        }
        break;
    default: /* lista de triangulos */
        for (i = 2; i < count; i += 3) if (!kick[i]) {
            out[n++] = v[reverse_winding ? i - 1 : i - 2];
            out[n++] = v[reverse_winding ? i - 2 : i - 1];
            out[n++] = v[i];
        }
        break;
    }
    return n;
}

/* Buffers de trabajo de los envios nativos: crecen una vez y se reutilizan (antes, 4-5 malloc/free POR TIRA, ~550 tiras por
 * frame). El juego envia desde un solo hilo y estos envios no se anidan entre si (cada ranura la usa un solo nivel). */
static void* pcScratch(int slot, size_t bytes)
{
    static void* buf[7];
    static size_t cap[7];
    if (bytes > cap[slot])
    {
        size_t want = bytes * 2u + 256u;
        void* grown = realloc(buf[slot], want);
        if (grown == NULL)
            return NULL;
        buf[slot] = grown;
        cap[slot] = want;
    }
    return buf[slot];
}


static void pcKickDiagAppendEdge(PcNativeVertex* out, int* count,
                                 const PcNativeVertex* a, const PcNativeVertex* b,
                                 int raw_color, int channel)
{
    PcNativeVertex va = *a, vb = *b;
    if (raw_color) {
        va.r = vb.r = channel == 0 ? 255.0f : 0.0f;
        va.g = vb.g = channel == 0 ? 48.0f : 255.0f;
        va.b = vb.b = channel == 0 ? 0.0f : 255.0f;
        va.a = vb.a = 255.0f;
    } else {
        va.r = vb.r = channel == 0 ? 1.0f : 0.0f;
        va.g = vb.g = channel == 0 ? 0.18f : 1.0f;
        va.b = vb.b = channel == 0 ? 0.0f : 1.0f;
        va.a = vb.a = 1.0f;
    }
    out[(*count)++] = va;
    out[(*count)++] = vb;
}

static void pcKickDiagAppendTriangle(PcNativeVertex* out, int* count,
                                     const PcNativeVertex* a, const PcNativeVertex* b,
                                     const PcNativeVertex* c, int raw_color, int channel)
{
    pcKickDiagAppendEdge(out, count, a, b, raw_color, channel);
    pcKickDiagAppendEdge(out, count, b, c, raw_color, channel);
    pcKickDiagAppendEdge(out, count, c, a, raw_color, channel);
}

/* Record the two flag sources independently. A strip triangle is attributed to the vertex that closes it. */
static void pcKickDiagRecordOne(int route, unsigned int topology, unsigned int tri_index,
                                unsigned int ia, unsigned int ib, unsigned int ic, unsigned int end,
                                const PcNativeVertex* v, const unsigned char* source_kick,
                                const unsigned char* clip_kick, const unsigned char* effective_kick,
                                uint64_t sequence,
                                uint64_t* source_count, uint64_t* clip_count,
                                uint64_t* both_count, uint64_t* rejected_count,
                                uint64_t* source_rejected_count, uint64_t* clip_rejected_count)
{
    PcKickDiagStats* s = &pc_kick_stats[route];
    const int src = source_kick[end] != 0;
    const int clip = clip_kick[end] != 0;
    const int rejected = effective_kick[end] != 0;

    s->triangles++;
    if (src) { s->source_flags++; (*source_count)++; }
    if (clip) { s->pc_clip_flags++; (*clip_count)++; }
    if (src && clip) { s->both_flags++; (*both_count)++; }
    if (src && pc_kick_original_enabled) { s->source_rejected++; (*source_rejected_count)++; }
    if (clip && pc_kick_pc_clip_enabled) { s->pc_clip_rejected++; (*clip_rejected_count)++; }
    if (rejected) { s->total_rejected++; (*rejected_count)++; }
    else s->kept++;

    if (src || clip) {
        if (pc_kick_detail_lines < 512u) {
            pc_kick_detail_lines++;
        } else {
            if (!pc_kick_detail_limit_logged) {
                pcKickLog("DETAIL_LIMIT frame=%" PRIu64 " max=512 candidate triangles; per-frame counters remain complete",
                          (uint64_t)pcRendererFrameNumber());
                pc_kick_detail_limit_logged = 1;
            }
            return;
        }
        if (topology == 6u) {
            const float x0 = v[ia].x, y0 = v[ia].y, x1 = v[ib].x, y1 = v[ib].y;
            if (tri_index & 1u)
                pcKickLog(" TRI frame=%" PRIu64 " draw=%" PRIu64 " route=%s topo=sprite tri=%u pair=%u,%u source=%d pc_clip=%d rejected=%d O=%d P=%d xy=(%.1f,%.1f)(%.1f,%.1f)(%.1f,%.1f)",
                          (uint64_t)pcRendererFrameNumber(), sequence, route == 0 ? "VU1" : "EE",
                          tri_index, ia, ib, src, clip, rejected, pc_kick_original_enabled, pc_kick_pc_clip_enabled,
                          x0, y0, x1, y1, x0, y1);
            else
                pcKickLog(" TRI frame=%" PRIu64 " draw=%" PRIu64 " route=%s topo=sprite tri=%u pair=%u,%u source=%d pc_clip=%d rejected=%d O=%d P=%d xy=(%.1f,%.1f)(%.1f,%.1f)(%.1f,%.1f)",
                          (uint64_t)pcRendererFrameNumber(), sequence, route == 0 ? "VU1" : "EE",
                          tri_index, ia, ib, src, clip, rejected, pc_kick_original_enabled, pc_kick_pc_clip_enabled,
                          x0, y0, x1, y0, x1, y1);
        } else {
            pcKickLog(" TRI frame=%" PRIu64 " draw=%" PRIu64 " route=%s topo=%u tri=%u end=%u v=%u,%u,%u source=%d pc_clip=%d rejected=%d O=%d P=%d "
                      "xy=(%.1f,%.1f)(%.1f,%.1f)(%.1f,%.1f)",
                      (uint64_t)pcRendererFrameNumber(), sequence, route == 0 ? "VU1" : "EE",
                      topology, tri_index, end, ia, ib, ic, src, clip, rejected,
                      pc_kick_original_enabled, pc_kick_pc_clip_enabled, v[ia].x, v[ia].y, v[ib].x, v[ib].y, v[ic].x, v[ic].y);
        }
    }
}

static void pcKickDiagRecord(const PcNativeVertex* v, unsigned int count, unsigned int topology,
                             const unsigned char* source_kick, const unsigned char* clip_kick,
                             const unsigned char* effective_kick, int route)
{
    unsigned int i, tri = 0;
    uint64_t src_n = 0, clip_n = 0, both_n = 0, rejected_n = 0;
    uint64_t source_rejected_n = 0, clip_rejected_n = 0;
    const uint64_t sequence = ++pc_kick_draw_sequence;
    PcKickDiagStats* s = &pc_kick_stats[route];
    const uint64_t frame = (uint64_t)pcRendererFrameNumber();

    if (pc_kick_stats_valid && frame != pc_kick_stats_frame)
        pcPs2KickDiagFlush();
    if (!pc_kick_stats_valid) {
        pc_kick_stats_valid = 1;
        pc_kick_stats_frame = frame;
        pc_kick_frame_original_enabled = pc_kick_original_enabled;
        pc_kick_frame_pc_clip_enabled = pc_kick_pc_clip_enabled;
        pc_kick_frame_show_original = pc_kick_show_original;
        pc_kick_frame_show_pc_clip = pc_kick_show_pc_clip;
        pc_kick_frame_cnk_winding_cull_enabled = pc_cnk_winding_cull_enabled;
    }

    s->submissions++;
    s->vertices += count;

    if (topology == 4u) {
        for (i = 2; i < count; i++, tri++) {
            if (i & 1u)
                pcKickDiagRecordOne(route, topology, tri, i - 1, i - 2, i, i, v,
                                    source_kick, clip_kick, effective_kick, sequence,
                                    &src_n, &clip_n, &both_n, &rejected_n, &source_rejected_n, &clip_rejected_n);
            else
                pcKickDiagRecordOne(route, topology, tri, i - 2, i - 1, i, i, v,
                                    source_kick, clip_kick, effective_kick, sequence,
                                    &src_n, &clip_n, &both_n, &rejected_n, &source_rejected_n, &clip_rejected_n);
        }
    } else if (topology == 5u) {
        for (i = 2; i < count; i++, tri++)
            pcKickDiagRecordOne(route, topology, tri, 0, i - 1, i, i, v,
                                source_kick, clip_kick, effective_kick, sequence,
                                &src_n, &clip_n, &both_n, &rejected_n, &source_rejected_n, &clip_rejected_n);
    } else if (topology == 3u) {
        for (i = 2; i < count; i += 3, tri++)
            pcKickDiagRecordOne(route, topology, tri, i - 2, i - 1, i, i, v,
                                source_kick, clip_kick, effective_kick, sequence,
                                &src_n, &clip_n, &both_n, &rejected_n, &source_rejected_n, &clip_rejected_n);
    } else if (topology == 6u) {
        /* Each sprite pair expands to two triangles; both are accepted/rejected by the second vertex. */
        for (i = 1; i < count; i += 2, tri += 2) {
            pcKickDiagRecordOne(route, topology, tri, i - 1, i, i, i, v,
                                source_kick, clip_kick, effective_kick, sequence,
                                &src_n, &clip_n, &both_n, &rejected_n, &source_rejected_n, &clip_rejected_n);
            pcKickDiagRecordOne(route, topology, tri + 1, i - 1, i, i - 1, i, v,
                                source_kick, clip_kick, effective_kick, sequence,
                                &src_n, &clip_n, &both_n, &rejected_n, &source_rejected_n, &clip_rejected_n);
        }
    }

    if (src_n || clip_n) {
        pcKickLog("DRAW frame=%" PRIu64 " id=%" PRIu64 " route=%s topo=%u vertices=%u triangles=%u source=%" PRIu64 " pc_clip=%" PRIu64 " both=%" PRIu64 " O_rej=%" PRIu64 " P_rej=%" PRIu64 " rejected=%" PRIu64 "",
                  frame, sequence, route == 0 ? "VU1" : "EE", topology, count, tri,
                  src_n, clip_n, both_n, source_rejected_n, clip_rejected_n, rejected_n);
    }
}

static void pcKickDiagDrawWireChannel(const PcNativeVertex* v, unsigned int count, unsigned int topology,
                                      const unsigned char* source_kick, const unsigned char* clip_kick,
                                      const PcNativeDrawState* source_state, int route, int channel)
{
    PcNativeVertex* wire;
    PcNativeDrawState state;
    unsigned int i;
    int n = 0;
    const int enabled = channel == 0 ? (pc_kick_original_enabled && pc_kick_show_original)
                                     : (pc_kick_pc_clip_enabled && pc_kick_show_pc_clip);
    const unsigned char* flags = channel == 0 ? source_kick : clip_kick;
    const int raw_color = source_state->screen_space == 3 || source_state->screen_space == 4;

    if (!enabled || count < 2 || source_state->blend)
        return;
    wire = (PcNativeVertex*)pcScratch(0, (size_t)count * 6u * sizeof(*wire));
    if (wire == NULL)
        return;

#define KICK_WIRE_TRI(a,b,c,end) \
    do { if (flags[(end)]) pcKickDiagAppendTriangle(wire, &n, &v[(a)], &v[(b)], &v[(c)], raw_color, channel); } while (0)

    if (topology == 4u) {
        for (i = 2; i < count; i++) KICK_WIRE_TRI(i - 2, i - 1, i, i);
    } else if (topology == 5u) {
        for (i = 2; i < count; i++) KICK_WIRE_TRI(0, i - 1, i, i);
    } else if (topology == 3u) {
        for (i = 2; i < count; i += 3) KICK_WIRE_TRI(i - 2, i - 1, i, i);
    } else if (topology == 6u) {
        for (i = 1; i < count; i += 2) {
            PcNativeVertex c0 = v[i], c1 = v[i], c2 = v[i], c3 = v[i];
            if (flags[i]) {
                c0.x = v[i - 1].x; c0.y = v[i - 1].y; c0.u = v[i - 1].u; c0.v = v[i - 1].v; c0.q = v[i - 1].q;
                c1.x = v[i].x;     c1.y = v[i - 1].y; c1.u = v[i].u;     c1.v = v[i - 1].v;
                c2.x = v[i].x;     c2.y = v[i].y;     c2.u = v[i].u;     c2.v = v[i].v;
                c3.x = v[i - 1].x; c3.y = v[i].y;     c3.u = v[i - 1].u; c3.v = v[i].v; c3.q = v[i - 1].q;
                pcKickDiagAppendTriangle(wire, &n, &c0, &c1, &c2, raw_color, channel);
                pcKickDiagAppendTriangle(wire, &n, &c0, &c2, &c3, raw_color, channel);
            }
        }
    }

#undef KICK_WIRE_TRI

    if (n <= 0)
        return;

    state = *source_state;
    state.texture = 0;
    state.textured = 0;
    state.texture_width = state.texture_height = 1.0f;
    state.blend = 0;
    state.premultiplied_alpha = 0;
    state.alpha_test = 0;
    state.alpha_ref = 0.0f;
    state.depth_test = 0;
    state.depth_write = 0;
    state.cull_backfaces = 0;
    state.fog = 0;
    state.immediate = 1;
    state.ot_queue = 0;
    state.ot_z_valid = 0;
    state.linear_filter = 0;
    pcRendererDrawLines(wire, n, &state);

    if (channel == 0) pc_kick_stats[route].wire_original++;
    else pc_kick_stats[route].wire_pc_clip++;
}

static void pcKickDiagDrawWire(const PcNativeVertex* v, unsigned int count, unsigned int topology,
                               const unsigned char* source_kick, const unsigned char* clip_kick,
                               const PcNativeDrawState* state, int route)
{
    pcKickDiagDrawWireChannel(v, count, topology, source_kick, clip_kick, state, route, 0);
    pcKickDiagDrawWireChannel(v, count, topology, source_kick, clip_kick, state, route, 1);
}

/* FTOI0 de la VU1 (truncar hacia cero) tras fijar al rango del campo de 8 bits: asi llegan a la GS el color RGBA y la F de
 * la niebla. El float de la VU se queda en el entero de abajo; no se redondea al mas cercano. */
static float pcFtoi0Sat(float x)
{
    return floorf(fminf(fmaxf(x, 0.0f), 255.0f));
}

/* Cola final: vertices ya en pantalla (+ kick y Z de la GS por vertice) -> renderer nativo.
 * La usan el empaquetador del EE (pcSubmitPrepared3D) y pcSubmitStrip3D. */
static void pcSubmitVertices(unsigned long prim, const PcNativeVertex* vertices, const unsigned char* kick,
                             const unsigned char* source_kick, const unsigned char* clip_kick, const float* gs_z,
                             unsigned int count, const PcPrim3DMode* mode, float average_z, float tex_width, float tex_height,
                             unsigned int texture, int screen_space, int diag_route)
{
    PcNativeVertex* assembled;
    PcNativeDrawState state;
    unsigned int i, n, topology = PC_PRIM_TOPOLOGY(prim);
    int textured = (prim & PC_PRIM_TME) != 0;
    int blend = (prim & PC_PRIM_ABE) != 0;
    int cnk_winding_test = (prim & PC_PRIM_PC_CNK_WINDING_CULL) != 0;
    int reverse_winding = (prim & PC_PRIM_PC_CNK_WINDING_REVERSE) != 0;
    uint64_t submit_trace_id = 0;

    assembled = (PcNativeVertex*)pcScratch(0, (size_t)count * 6u * sizeof(*assembled));
    if (assembled == NULL)
        return;

    memset(&state, 0, sizeof(state));
    state.texture = texture;
    state.texture_width = tex_width;
    state.texture_height = tex_height;
    pcRendererCurrentTextureCombine(&state.texture_function, &state.texture_alpha);
    state.textured = textured;
    state.blend = blend;
    state.immediate = blend && (mode->shadow_mask || mode->ot == PC_OT_IMMEDIATE);
    state.depth_test = 1;
    state.depth_write = !blend;
    state.alpha_test = !mode->shadow_mask;   /* TEST_1: ATE=1 GREATER 0; TEST_2 del volumen de sombra: ATE=0 */
    state.alpha_ref = 0.004f;
    state.linear_filter = 1;
    state.screen_space = screen_space;
    if (screen_space == 3 || screen_space == 4) {   /* vertices crudos: el vertex shader necesita las constantes de Z de la GS */
        state.zbuff_a = Ps2_zbuff_a;
        state.zbuff_b = Ps2_zbuff_b;
    }
    state.fog = !mode->shadow_mask && (prim & PC_PRIM_FGE) != 0;
    /* espacio 1: el fragmento divide S/Q a mano; espacio 2 (homogeneo): la GPU ya interpola UV con correccion de perspectiva */
    state.texture_perspective = (screen_space == 1 || screen_space == 4) && (prim & PC_PRIM_FST) == 0;
    state.cull_backfaces = cnk_winding_test && pc_cnk_winding_cull_enabled;

    /* Full native boundary snapshot: after VU1_PRIM conversion, before any GL batching/queueing. */
    if (pcCnkLogActive()) {
        unsigned int ti;
        submit_trace_id = ++pc_cnk_pc_submit_sequence;
        pcCnkLog("PC_SUBMIT_BEGIN id=%" PRIu64 " model=%" PRIu64 " frame=%" PRIu64 " route=%s prim=0x%016" PRIX64 " topology=%u count=%u texture=%u size=(%.9g,%.9g) "
                 "screen_space=%d blend=%d textured=%d fog=%d ot_policy=%d ot_z=%.9g depth_test=%d depth_write=%d alpha_test=%d "
                 "texture_function=%d texture_alpha=%d perspective=%d cull_backfaces=%d cnk_winding_test=%d cnk_winding_reverse=%d cnk_winding_cull_enabled=%d shadow_mask=%d source_normal_available=NO_VU1_PRIM_LAYOUT",
                 (uint64_t)submit_trace_id, pcCnkDiagCurrentModelId(), (uint64_t)pcRendererFrameNumber(),
                 diag_route == 0 ? "VU1" : "EE", (uint64_t)prim, topology, count, texture,
                 tex_width, tex_height, screen_space, state.blend, state.textured, state.fog, (int)mode->ot,
                 state.ot_z, state.depth_test, state.depth_write, state.alpha_test,
                 state.texture_function, state.texture_alpha, state.texture_perspective, state.cull_backfaces,
                  cnk_winding_test, reverse_winding, pc_cnk_winding_cull_enabled, mode->shadow_mask);
        for (ti = 0; ti < count; ti++) {
            pcCnkLog("PC_SUBMIT_VERTEX id=%" PRIu64 " i=%u kick=%u source_kick=%u pc_clip_kick=%u gs_z=%.9g "
                     "pos=(%.9g,%.9g,%.9g) rgba=(%.9g,%.9g,%.9g,%.9g) uv=(%.9g,%.9g) q=%.9g fog=%.9g",
                     (uint64_t)submit_trace_id, ti, kick ? kick[ti] : 0,
                     source_kick ? source_kick[ti] : 0, clip_kick ? clip_kick[ti] : 0,
                     gs_z ? gs_z[ti] : -1.0f,
                     vertices[ti].x, vertices[ti].y, vertices[ti].z,
                     vertices[ti].r, vertices[ti].g, vertices[ti].b, vertices[ti].a,
                     vertices[ti].u, vertices[ti].v, vertices[ti].q, vertices[ti].fog);
        }
        if (topology == 4u || topology == 5u) {
            for (ti = 2; ti < count; ti++) {
                unsigned int ia, ib, ic;
                float e1x, e1y, e1z, e2x, e2y, e2z, nx, ny, nz, area2;
                if (topology == 5u) { ia = 0; ib = ti - 1; ic = ti; }
                else if (ti & 1u) { ia = ti - 1; ib = ti - 2; ic = ti; }
                else { ia = ti - 2; ib = ti - 1; ic = ti; }
                e1x = vertices[ib].x - vertices[ia].x;
                e1y = vertices[ib].y - vertices[ia].y;
                e1z = vertices[ib].z - vertices[ia].z;
                e2x = vertices[ic].x - vertices[ia].x;
                e2y = vertices[ic].y - vertices[ia].y;
                e2z = vertices[ic].z - vertices[ia].z;
                nx = e1y * e2z - e1z * e2y;
                ny = e1z * e2x - e1x * e2z;
                nz = e1x * e2y - e1y * e2x;
                area2 = (vertices[ib].x - vertices[ia].x) * (vertices[ic].y - vertices[ia].y) -
                        (vertices[ib].y - vertices[ia].y) * (vertices[ic].x - vertices[ia].x);
                pcCnkLog("PC_SUBMIT_TRIANGLE id=%" PRIu64 " tri=%u order=(%u,%u,%u) accepted=%d closing_kick=%u source_kick=%u pc_clip_kick=%u "
                         "face_normal_native=(%.9g,%.9g,%.9g) projected_signed_area2=%.9g",
                         (uint64_t)submit_trace_id, ti - 2u, ia, ib, ic,
                         kick ? !kick[ti] : 1, kick ? kick[ti] : 0,
                         source_kick ? source_kick[ti] : 0, clip_kick ? clip_kick[ti] : 0,
                         nx, ny, nz, area2);
            }
        } else if (topology == 3u) {
            for (ti = 2; ti < count; ti += 3) {
                unsigned int ia = ti - 2, ib = ti - 1, ic = ti;
                float e1x = vertices[ib].x - vertices[ia].x;
                float e1y = vertices[ib].y - vertices[ia].y;
                float e1z = vertices[ib].z - vertices[ia].z;
                float e2x = vertices[ic].x - vertices[ia].x;
                float e2y = vertices[ic].y - vertices[ia].y;
                float e2z = vertices[ic].z - vertices[ia].z;
                pcCnkLog("PC_SUBMIT_TRIANGLE id=%" PRIu64 " tri=%u order=(%u,%u,%u) accepted=%d closing_kick=%u "
                         "face_normal_native=(%.9g,%.9g,%.9g)",
                         (uint64_t)submit_trace_id, (ti - 2u) / 3u, ia, ib, ic,
                         kick ? !kick[ic] : 1, kick ? kick[ic] : 0,
                         e1y * e2z - e1z * e2y, e1z * e2x - e1x * e2z, e1x * e2y - e1y * e2x);
            }
        }
        pcCnkLog("PC_SUBMIT_END id=%" PRIu64 "", (uint64_t)submit_trace_id);
    }
    if (!mode->shadow_mask)
        pcKickDiagRecord(vertices, count, topology, source_kick, clip_kick, kick, diag_route);
    if (blend && !state.immediate) {
        state.ot_z_valid = 1;
        state.ot_z = (mode->ot == PC_OT_FIXED) ? mode->ot_z : average_z;
        state.ot_coarse = pcOtCoarse();
    }

    if (mode->ot == PC_OT_PER_TRIANGLE && blend && topology == 4 && count > 3 && ViewType < 3 && ((count * 3) - 6) < 167) {
        /* Ps2AddPrim3DExI: cada triangulo de la tira es un item del OT con su propia Z */
        for (i = 2; i < count; i++) {
            const float z0 = gs_z[i - 2], z1 = gs_z[i - 1], z2 = gs_z[i];
            if (kick[i])
                continue;
            if (ViewType == 0)
                state.ot_z = fminf(fminf(z0, z1), z2);
            else if (ViewType == 1)
                state.ot_z = 0.33333334f * (z0 + z1 + z2);
            else
                state.ot_z = fmaxf(fmaxf(z0, z1), z2);
            if (i & 1u) {
                assembled[0] = vertices[i - 1]; assembled[1] = vertices[i - 2];
            } else {
                assembled[0] = vertices[i - 2]; assembled[1] = vertices[i - 1];
            }
            assembled[2] = vertices[i];
            pcRendererDrawTriangles(assembled, 3, &state);
        }
        goto done;
    }

    if (topology == 4) {
        if (reverse_winding) {
            unsigned int source_triangles = count >= 3 ? count - 2u : 0u;
            unsigned int emitted_triangles = 0;
            if (pcCnkLogActive())
                pcCnkLog("PC_WINDING_REWRITE_BEGIN id=%" PRIu64 " model=%" PRIu64 " source_triangles=%u reverse=1",
                         submit_trace_id, pcCnkDiagCurrentModelId(), source_triangles);
            for (i = 2; i < count; i++) {
                unsigned int ia, ib, ic = i;
                if (i & 1u) { ia = i - 1u; ib = i - 2u; }
                else        { ia = i - 2u; ib = i - 1u; }
                if (kick && kick[i]) {
                    if (pcCnkLogActive())
                        pcCnkLog("PC_WINDING_REWRITE_TRIANGLE id=%" PRIu64 " source_tri=%u source_order=(%u,%u,%u) output=SKIPPED kick=%u",
                                 submit_trace_id, i - 2u, ia, ib, ic, (unsigned)kick[i]);
                    continue;
                }
                assembled[emitted_triangles * 3u + 0u] = vertices[ib];
                assembled[emitted_triangles * 3u + 1u] = vertices[ia];
                assembled[emitted_triangles * 3u + 2u] = vertices[ic];
                if (pcCnkLogActive())
                    pcCnkLog("PC_WINDING_REWRITE_TRIANGLE id=%" PRIu64 " source_tri=%u source_order=(%u,%u,%u) output_order=(%u,%u,%u)",
                             submit_trace_id, i - 2u, ia, ib, ic, ib, ia, ic);
                emitted_triangles++;
            }
            if (pcCnkLogActive())
                pcCnkLog("PC_WINDING_REWRITE_END id=%" PRIu64 " emitted_triangles=%u output_vertices=%u topology=TRIANGLES cull_backfaces=%d",
                         submit_trace_id, emitted_triangles, emitted_triangles * 3u, state.cull_backfaces);
            if (emitted_triangles != 0u)
                pcRendererDrawTriangles(assembled, (int)(emitted_triangles * 3u), &state);
            goto done;
        }
        for (i = 2; i < count && !kick[i]; i++) { }
        if (i == count) {                    /* ningun kick: la tira se dibuja tal cual */
            pcRendererDrawTriangleStrip(vertices, (int)count, &state);
            goto done;
        }
    }

    n = pcAssemblePrepared(vertices, kick, count, topology, assembled, reverse_winding);
    if (n == 0)
        goto done;
    switch (topology) {
    case 0: pcRendererDrawPoints(assembled, (int)n, &state); break;
    case 1:
    case 2: pcRendererDrawLines(assembled, (int)n, &state); break;
    default: pcRendererDrawTriangles(assembled, (int)n, &state); break;
    }

done:
    if (!mode->shadow_mask)
        pcKickDiagDrawWire(vertices, count, topology, source_kick, clip_kick, &state, diag_route);
    return;
}

static void pcSubmitPrepared3DGpu(unsigned long prim, const void* data, unsigned int count, const PcPrim3DMode* mode);

static void pcSubmitPrepared3D(unsigned long prim, const void* data, unsigned int count, const PcPrim3DMode* mode)
{
    const float* source = (const float*)data;
    uint32_t* packed;
    PcNativeVertex* vertices;
    unsigned char* kick;
    unsigned char* source_kick;
    unsigned char* clip_kick;
    float* gs_z;
    unsigned int i, clip_hist = 0;
    float tex_width = 1.0f, tex_height = 1.0f, average_z;
    int textured = (prim & PC_PRIM_TME) != 0;
    unsigned int texture = pcRendererCurrentTexture();

    if (source == NULL || count < 1 || count > 16384)
        return;
    if (textured && texture == 0)
        return;
    /* Conversion en el vertex shader. Los sprites (topologia 6) siguen aqui: copian Z/color/niebla del segundo
     * vertice y la Q del primero, y con vertices crudos la Z sale de la Q. */
    if (PC_PRIM_TOPOLOGY(prim) != 6u) {
        pcSubmitPrepared3DGpu(prim, data, count, mode);
        return;
    }

    packed = (uint32_t*)pcScratch(1, ((size_t)count * 12u + 4u) * sizeof(*packed));
    vertices = (PcNativeVertex*)pcScratch(2, (size_t)count * sizeof(*vertices));
    kick = (unsigned char*)pcScratch(3, count);
    gs_z = (float*)pcScratch(4, (size_t)count * sizeof(*gs_z));
    source_kick = (unsigned char*)pcScratch(5, count);
    clip_kick = (unsigned char*)pcScratch(6, count);
    if (packed == NULL || vertices == NULL || kick == NULL || gs_z == NULL || source_kick == NULL || clip_kick == NULL)
        goto done;

    pcPs2Prim3DCore(data, packed, count, mode->floating_color);
    average_z = ((const float*)packed)[(size_t)count * 12u + 3u];
    pcRendererCurrentTextureSize(&tex_width, &tex_height);

    for (i = 0; i < count; i++, source += 12) {
        const uint32_t* d = packed + (size_t)i * 12u;
        float r, g, b, a;
        if (mode->floating_color) {
            r = pcFtoi0Sat(source[4]); g = pcFtoi0Sat(source[5]); b = pcFtoi0Sat(source[6]); a = pcFtoi0Sat(source[7]);
        } else {
            uint32_t rgba[4];
            memcpy(rgba, source + 4, sizeof(rgba));
            r = (float)(rgba[0] & 0xFFu);
            g = (float)(rgba[1] & 0xFFu);
            b = (float)(rgba[2] & 0xFFu);
            a = (float)(rgba[3] & 0xFFu);
        }

        gs_z[i] = (float)(int32_t)d[10] / 16.0f;
        vertices[i].x = (float)(int32_t)d[8] / 16.0f - 1728.0f;
        vertices[i].y = (float)(int32_t)d[9] / 16.0f - 1808.0f;
        vertices[i].z = pcRendererDepthFromGsZ(gs_z[i]);
        vertices[i].r = fminf(fmaxf(r / 255.0f, 0.0f), 1.0f);
        vertices[i].g = fminf(fmaxf(g / 255.0f, 0.0f), 1.0f);
        vertices[i].b = fminf(fmaxf(b / 255.0f, 0.0f), 1.0f);
        vertices[i].a = fminf(fmaxf(a / 128.0f, 0.0f), 1.0f);
        vertices[i].u = source[0] * tex_width;   /* ST normalizado -> texels */
        vertices[i].v = source[1] * tex_height;
        vertices[i].q = source[2];
        /* F de la GS: todos los llamadores (particulas njPtcl*, NaDraw, NaGraphics3D...) dejan scr.fog (0..255) en el .w del
         * 3er qword y el empaquetador original lo mete en XYZF2.F (bits 4..11). Antes solo se leia con color flotante y el
         * resto quedaba en 1.0 (sin niebla): las particulas con PRIM.FGE no se perdian en la niebla. */
        vertices[i].fog = pcFtoi0Sat(source[11]) / 255.0f;
        {
            uint32_t original_flags;
            memcpy(&original_flags, &source[3], sizeof(original_flags));
            source_kick[i] = (original_flags & 0x8000u) != 0;
            clip_kick[i] = pcKickClipHistoryAdd(&clip_hist, source[8], source[9], source[10]) != 0;
            kick[i] = mode->shadow_mask ? (source_kick[i] || clip_kick[i]) :
                      ((source_kick[i] && pc_kick_original_enabled) ||
                       (clip_kick[i] && pc_kick_pc_clip_enabled));
        }
    }

    pcSubmitVertices(prim, vertices, kick, source_kick, clip_kick, gs_z, count, mode, average_z,
                     tex_width, tex_height, texture, 1, 1);

done:
    return;
}

/* Tiras 3D de los modelos (vu1DrawTriangleStrip*): registros VU1_PRIM_BUF de 12 floats que el juego ya dejo proyectados
 * (S,T,Q, kick, RGBA, X,Y,Z, F). Esta ruta NO empaqueta GIF ni usa punto fijo 12.4 ni flags ADC de recorte ni poligonos de
 * scissor: los vertices pasan como floats en pantalla homogenea (x*w, y*w, z*w, w con w = 1/Q) y la GPU recorta contra los
 * planos cercano/lejano y los lados. Lo que el juego decide se conserva: el kick por cara trasera (ulKick, tiras Single), las
 * politicas de OT y la profundidad de la GS (afin en Q, cuantizada a 16 bits en el fragmento). */
/* Conversion de vertices: la CPU solo copia el registro crudo de la VU1 y el vertex shader (screen_space 3 del renderer) hace la
 * conversion a lo que ve la GS: punto fijo 12.4, Z de 16 bits, FTOI0 de color/niebla, S/Q en texels (ver pc/tools/test_gpu_vertex.c y
 * notas 0.9.146). Solo los sprites (topologia 6) siguen convirtiendo en la CPU (screen_space 2). */

/* Perfil (debug=1 + profile_game=1): costes por separado de las tiras 3D. "convert" = CPU por vertice (bucle de conversion o de
 * copia + recorte ADC); "submit" = ensamblado + cola/lote + llamadas a GL hasta volver. El tiempo de GPU sale en
 * "PROFILE gpu scene" (pc_renderer.c). */
static struct { double convert, submit; unsigned int strips, verts; } pcs3d_acc[2];
static void pcStrips3DRecord(int kind, int gpu, double convert_ms, double submit_ms, unsigned int verts)
{
    /* kind 0 = tiras de los modelos (vu1Draw*), 1 = empaquetador del EE (Ps2AddPrim3D / Ps2AddPrim3DMod) */
    pcs3d_acc[kind].convert += convert_ms;
    pcs3d_acc[kind].submit += submit_ms;
    pcs3d_acc[kind].verts += verts;
    if (++pcs3d_acc[kind].strips >= 4000) {
        pcLog("PROFILE %s [%s]: %u strips %u verts | CPU por vertice (convert) %.3f us | envio (ensamblado+cola/lote+GL) %.3f us",
              kind ? "prepared3D" : "strips3D", gpu ? "GPU" : "CPU", pcs3d_acc[kind].strips, pcs3d_acc[kind].verts,
              pcs3d_acc[kind].convert * 1000.0 / pcs3d_acc[kind].verts, pcs3d_acc[kind].submit * 1000.0 / pcs3d_acc[kind].verts);
        memset(&pcs3d_acc[kind], 0, sizeof(pcs3d_acc[kind]));
    }
}

/* Ruta GPU del empaquetador del EE (Ps2AddPrim3D / Ps2AddPrim3DMod), screen_space 4. La CPU ya no ejecuta pcPs2Prim3DCore ni la
 * conversion por vertice: copia el registro de 12 floats (S,T,Q,flags,R,G,B,A,X,Y,Z,F) y el vertex shader hace lo mismo que la
 * ruta CPU de pcSubmitPrepared3D: XY = (int)(X*16)/16 (FTOI4 trunca hacia cero), Z de la GS = (int)(sz*16)/16 con sz = -a - b*Q
 * entre 0 y 65534, color y niebla FTOI0 saturados, S,T en texels. En la CPU quedan solo lo que decide el CPU de verdad: el kick
 * (filtro de recorte ADC de 6 bits) y, solo con ABE, la Z media del OT. El color entero (floating_color=0) se pasa como float
 * 0..255 (mascara 0xFF) para no depender de que la GPU conserve patrones de bits denormales. */
static void pcSubmitPrepared3DGpu(unsigned long prim, const void* data, unsigned int count, const PcPrim3DMode* mode)
{
    const float* s = (const float*)data;
    PcNativeVertex* vertices;
    unsigned char* kick;
    unsigned char* source_kick;
    unsigned char* clip_kick;
    float* gs_z;
    unsigned int i, clip_hist = 0, texture = pcRendererCurrentTexture();
    float tex_width = 1.0f, tex_height = 1.0f, zsum = 0.0f;
    const int blend = (prim & PC_PRIM_ABE) != 0;
    const int profile = pcGameProfileEnabled();
    double t_start = profile ? pcGameProfileNowMs() : 0.0, t_conv = 0.0;

    if (s == NULL || count < 1 || count > 16384)
        return;
    if ((prim & PC_PRIM_TME) && texture == 0)
        return;

    vertices = (PcNativeVertex*)pcScratch(2, (size_t)count * sizeof(*vertices));
    kick = (unsigned char*)pcScratch(3, count);
    gs_z = (float*)pcScratch(4, (size_t)count * sizeof(*gs_z));
    source_kick = (unsigned char*)pcScratch(5, count);
    clip_kick = (unsigned char*)pcScratch(6, count);
    if (vertices == NULL || kick == NULL || gs_z == NULL || source_kick == NULL || clip_kick == NULL)
        return;
    pcRendererCurrentTextureSize(&tex_width, &tex_height);

    for (i = 0; i < count; i++, s += 12) {
        uint32_t flags;
        memcpy(&flags, &s[3], sizeof(flags));
        /* Keep the source ADC/kick separate from the PC-side rolling clip heuristic. */
        source_kick[i] = (flags & 0x8000u) != 0;
        clip_kick[i] = pcKickClipHistoryAdd(&clip_hist, s[8], s[9], s[10]) != 0;
        kick[i] = mode->shadow_mask ? (source_kick[i] || clip_kick[i]) :
                  ((source_kick[i] && pc_kick_original_enabled) ||
                   (clip_kick[i] && pc_kick_pc_clip_enabled));

        memcpy(&vertices[i].u, &s[0], 3 * sizeof(float));
        if (mode->floating_color) {
            memcpy(&vertices[i].r, &s[4], 4 * sizeof(float));
        } else {
            uint32_t rgba[4];
            memcpy(rgba, &s[4], sizeof(rgba));
            vertices[i].r = (float)(rgba[0] & 0xFFu);
            vertices[i].g = (float)(rgba[1] & 0xFFu);
            vertices[i].b = (float)(rgba[2] & 0xFFu);
            vertices[i].a = (float)(rgba[3] & 0xFFu);
        }
        memcpy(&vertices[i].x, &s[8], 3 * sizeof(float));
        vertices[i].fog = s[11];

        if (blend) {                                   /* la Z entera solo la usa el OT de las primitivas con mezcla */
            float sz = -Ps2_zbuff_a + s[2] * -Ps2_zbuff_b;
            sz = sz < 0.0f ? 0.0f : sz > 65534.0f ? 65534.0f : sz;
            zsum += sz;
            gs_z[i] = (float)(int32_t)(sz * 16.0f) / 16.0f;
        } else gs_z[i] = 0.0f;
    }
    if (profile) t_conv = pcGameProfileNowMs();

    pcSubmitVertices(prim, vertices, kick, source_kick, clip_kick, gs_z, count, mode,
                     blend ? zsum / (float)count : 0.0f, tex_width, tex_height, texture, 4, 1);
    if (profile) pcStrips3DRecord(1, 1, t_conv - t_start, pcGameProfileNowMs() - t_conv, count);
}

static void pcSubmitStrip3D(unsigned long prim, const void* data, unsigned int count, const PcPrim3DMode* mode)
{
    const float* rec = (const float*)data;
    PcNativeVertex* vertices;
    unsigned char* kick;
    unsigned char* source_kick;
    unsigned char* clip_kick;
    float* gs_z;
    unsigned int i, texture = pcRendererCurrentTexture();
    float tex_width = 1.0f, tex_height = 1.0f, zsum = 0.0f;
    unsigned int clip_hist = 0;
    /* Sprite (topologia 6): la GS usa Z/color/niebla del SEGUNDO vertice y la Q del primero para dos esquinas; el vertex shader
     * saca Z de la Q del vertice, asi que no puede expresar eso. Ese caso sigue por la conversion de la CPU (mismo resultado). */
    const int gpu = PC_PRIM_TOPOLOGY(prim) != 6u;
    const int need_z = !gpu || (prim & PC_PRIM_ABE) != 0;   /* en GPU, la Z entera solo hace falta en CPU para ordenar el OT */
    const int profile = pcGameProfileEnabled();
    double t_start = profile ? pcGameProfileNowMs() : 0.0, t_conv = 0.0;

    if (rec == NULL || count < 3 || count > 16384)
        return;
    if ((prim & PC_PRIM_TME) && texture == 0)
        return;

    vertices = (PcNativeVertex*)pcScratch(2, (size_t)count * sizeof(*vertices));
    kick = (unsigned char*)pcScratch(3, count);
    gs_z = (float*)pcScratch(4, (size_t)count * sizeof(*gs_z));
    source_kick = (unsigned char*)pcScratch(5, count);
    clip_kick = (unsigned char*)pcScratch(6, count);
    if (vertices == NULL || kick == NULL || gs_z == NULL || source_kick == NULL || clip_kick == NULL)
        goto done;

    pcRendererCurrentTextureSize(&tex_width, &tex_height);
    {
        static unsigned int strips;
        if (pcLogDebug() && (strips++ < 3 || strips % 20000 == 0))
            pcLog("tiras 3D nativas (homogeneas): #%u n=%u prim=0x%x q0=%.5f xy0=(%.1f,%.1f)", strips, count,
                  (unsigned)(prim >> 47), rec[2], rec[8], rec[9]);
    }

    for (i = 0; i < count; i++, rec += 12) {
        uint32_t flags;
        float q = rec[2], sz, zc;

        memcpy(&flags, &rec[3], sizeof(flags));
        /* Recompute only the PC-side candidate flag; do not merge it with the source ulKick bit. */
        {
            const unsigned int f = pcKickClipOutcode(rec[8], rec[9], rec[10]);
            clip_hist = ((clip_hist << 6) | f) & 0xFFFFFFu;
            clip_kick[i] = (clip_hist & 0x3FFFFu) != 0;
            if (f) {
                static unsigned int n_out, n_far, n_near, n_xy;
                extern int pcRendererBurstDiag(void);
                n_out++;
                if (f & 0x10) n_far++;
                if (f & 0x20) n_near++;
                if (f & 0x0F) n_xy++;
                if (pcRendererBurstDiag() && (n_out % 64) == 1)
                    pcLog("tiras ADC: fuera=%u (z lejano=%u z cercano=%u xy=%u)", n_out, n_far, n_near, n_xy);
            }
        }
        source_kick[i] = (flags & 0x8000u) != 0;
        kick[i] = mode->shadow_mask ? (source_kick[i] || clip_kick[i]) :
                  ((source_kick[i] && pc_kick_original_enabled) ||
                   (clip_kick[i] && pc_kick_pc_clip_enabled));
        if (gpu) {
            /* Ruta GPU: el registro (S,T,Q, flags, R,G,B,A, X,Y,Z, F) pasa tal cual al vertex shader. PcNativeVertex lleva
             * u,v,q = S,T,Q; r,g,b,a = RGBA crudo; x,y,z = X,Y,Z; fog = F. Sin conversion por vertice en la CPU. */
            memcpy(&vertices[i].u, &rec[0], 3 * sizeof(float));
            memcpy(&vertices[i].r, &rec[4], 4 * sizeof(float));
            memcpy(&vertices[i].x, &rec[8], 3 * sizeof(float));
            vertices[i].fog = rec[11];
            if (need_z) {                               /* solo tiras con mezcla (OT): su orden necesita la Z entera de la GS */
                if (q > -1e-9f && q < 1e-9f)
                    q = 1e-9f;
                sz = -Ps2_zbuff_a + q * -Ps2_zbuff_b;
                zc = sz < 0.0f ? 0.0f : sz > 65534.0f ? 65534.0f : sz;
                zc = floorf(zc);
                gs_z[i] = zc;
                zsum += zc;
            } else gs_z[i] = 0.0f;
            continue;
        }
        if (q > -1e-9f && q < 1e-9f)
            q = 1e-9f;                                  /* w = 1/q finita */

        sz = -Ps2_zbuff_a + q * -Ps2_zbuff_b;           /* Z de la GS: afin en Q, por eso el recorte homogeneo es exacto */
        zc = sz < 0.0f ? 0.0f : sz > 65534.0f ? 65534.0f : sz;
        zc = floorf(zc);                                /* Z de 32 bits entero (FTOI0): se trunca, no se redondea */
        gs_z[i] = zc;
        zsum += zc;

        /* XYZ2 de la GS es punto fijo 12.4: FTOI4 trunca a 1/16 de pixel */
        vertices[i].x = floorf(rec[8] * 16.0f) / 16.0f - 1728.0f;
        vertices[i].y = floorf(rec[9] * 16.0f) / 16.0f - 1808.0f;
        /* Z de la GS con el MISMO fijado por vertice que el empaquetador original (0..65534): lo que quedaba mas cerca que el
         * plano cercano se dibujaba aplastado contra el, no recortado. Con el Z sin fijar (0.9.123-125) la GPU recortaba la
         * geometria cercana: escaleras de la pantalla de carga (z = -0.27) desaparecian. */
        vertices[i].z = pcRendererDepthFromGsZ(zc);
        vertices[i].q = q;
        vertices[i].u = rec[0] / q * tex_width;         /* S = U*Q: con la interpolacion de la GPU ya no se divide por Q */
        vertices[i].v = rec[1] / q * tex_height;
        vertices[i].r = pcFtoi0Sat(rec[4]) / 255.0f;
        vertices[i].g = pcFtoi0Sat(rec[5]) / 255.0f;
        vertices[i].b = pcFtoi0Sat(rec[6]) / 255.0f;
        vertices[i].a = fminf(pcFtoi0Sat(rec[7]) / 128.0f, 1.0f);
        vertices[i].fog = pcFtoi0Sat(rec[11]) / 255.0f;
    }
    if (profile) t_conv = pcGameProfileNowMs();

    pcSubmitVertices(prim, vertices, kick, source_kick, clip_kick, gs_z, count, mode,
                     need_z ? zsum / (float)count : 0.0f, tex_width, tex_height, texture,
                     gpu ? 3 : 2, 0);
    if (profile) pcStrips3DRecord(0, gpu, t_conv - t_start, pcGameProfileNowMs() - t_conv, count);

done:
    return;
}

void Ps2AddPrim3D(unsigned long prim, void* dp, unsigned int num)
{
    TIM2_PICTUREHEADER_EX* timp;  
    
    
    if ((prim & PC_PRIM_TME)) 
    {
        if (Ps2_now_tex == NULL) 
        {
            return;
        }

        if ((prim & PC_PRIM_ABE)) 
        {
            if (Ps2_use_pt_flag != 0)
            {
                prim &= ~PC_PRIM_ABE;
            }
        }
        
        if (!(prim & PC_PRIM_ABE)) 
        {
            timp = (TIM2_PICTUREHEADER_EX*)Ps2_now_tex->texinfo.texsurface.pSurface;
            
            if (timp->TpFlag != 0) 
            {
                Ps2_tex_load_tp_cancel = 1;
                
                Ps2TexLoad(Ps2_now_tex);
                
                Ps2_tex_load_tp_cancel = 0;
            }
        }
    } 

    {
        PcPrim3DMode mode = pcPrim3DModeMake(0, 0, PC_OT_AVERAGE, 0.0f);
        pcPrimDiag("Ps2AddPrim3D", prim, dp, num);
        pcSubmitPrepared3D(prim, dp, num, &mode);
        return;
    }
}

// 100% matching!
void Ps2AddPrim3DEx(unsigned long prim, void* dp, unsigned int num)
{
    TIM2_PICTUREHEADER_EX* timp;  
    
    
    if ((prim & PC_PRIM_TME)) 
    {
        if (Ps2_now_tex == NULL) 
        {
            return;
        }

        if ((prim & PC_PRIM_ABE)) 
        {
            if (Ps2_use_pt_flag != 0)
            {
                prim &= ~PC_PRIM_ABE;
            }
        }
        
        if (!(prim & PC_PRIM_ABE)) 
        {
            timp = (TIM2_PICTUREHEADER_EX*)Ps2_now_tex->texinfo.texsurface.pSurface;
            
            if (timp->TpFlag != 0) 
            {
                Ps2_tex_load_tp_cancel = 1;
                
                Ps2TexLoad(Ps2_now_tex);
                
                Ps2_tex_load_tp_cancel = 0;
            }
        }
    } 

    {
        PcPrim3DMode mode = pcPrim3DModeMake(1, 0, PC_OT_AVERAGE, 0.0f);
        pcSubmitStrip3D(prim, dp, num, &mode);
        return;
    }
}

// 100% matching!
void Ps2AddPrim3DEx1P(unsigned long prim, void* dp, unsigned int num)
{
    TIM2_PICTUREHEADER_EX* timp;  
    
    
    if ((prim & PC_PRIM_TME)) 
    {
        if (Ps2_now_tex == NULL) 
        {
            return;
        }

        if ((prim & PC_PRIM_ABE)) 
        {
            if (Ps2_use_pt_flag != 0)
            {
                prim &= ~PC_PRIM_ABE;
            }
        } 
        
        if (!(prim & PC_PRIM_ABE)) 
        {
            timp = (TIM2_PICTUREHEADER_EX*)Ps2_now_tex->texinfo.texsurface.pSurface;
            
            if (timp->TpFlag != 0) 
            {
                Ps2_tex_load_tp_cancel = 1;
                
                Ps2TexLoad(Ps2_now_tex);
                
                Ps2_tex_load_tp_cancel = 0;
            }
        } 
        else if (Ps2_albinoid_flag != 0) 
        {
            Ps2_tex_load_tp_cancel = 1;
                
            Ps2TexLoad(Ps2_now_tex);
            
            Ps2_tex_load_tp_cancel = 0;
        }
    } 

    {
        PcPrim3DMode mode = pcPrim3DModeMake(1, 0, (Ps2_albinoid_flag == 0) ? PC_OT_FIXED : PC_OT_IMMEDIATE, Ps2AddPrimPrio);
        pcSubmitStrip3D(prim, dp, num, &mode);
        return;
    }
}

// 100% matching!
void Ps2AddPrim3DMod(unsigned long prim, void* dp, unsigned int num)
{
    
    
    {
        PcPrim3DMode mode = pcPrim3DModeMake(1, 1, PC_OT_IMMEDIATE, 0.0f);
        pcPrimDiag("Ps2AddPrim3DMod", prim, dp, num);
        pcSubmitPrepared3D(prim, dp, num, &mode);
        return;
    }
}

// 100% matching! 
/* CLAUDE-NOTE[N8]: en PC esto ya NO recorre el OT; solo vacia la cola de transparencias. El orden de pintado por prioridad
 * (otz) que implementaba el antiguo Ps2DrawOTagSub (retirado) no existe. Ademas ya no envuelve el dibujo con Ps2ZbuffOff()/Ps2ZbuffOn(). */
void Ps2DrawOTag()
{
    pcRendererFlushTransparent();
    Ps2_current_texbreak = 1;
}

// 100% matching!
unsigned int Ps2BitCount(register unsigned int value)
{
    {
        unsigned int v = value - 1;
        unsigned int n = 0;

        if (value == 0)
        {
            return 0;
        }

        while (v != 0)
        {
            n++;
            v >>= 1;
        }

        return n;
    }
}

// 100% matching!
void Ps2InitTexCache()
{
    unsigned int i;

    for (i = 0; i < 4; i++) 
    {
        Ps2_tex_cache_buff[i] = NULL;
        
        Ps2_tex_cache_beflag[i] = 0;
    } 
    
    Ps2_tex_cache_num = 4;
    Ps2PcTextureSourceCacheReset();
    pcRendererBindTexture(0);
}

// 100% matching!
int Ps2GlobalIndexTexLoad(unsigned int index)
{
	int no;

	no = SearchNumber(index, -1);

    if (no >= 0) 
	{
        Ps2TexLoad(&Ps2_tex_info[no]);
    }
	else 
	{
    	printf("Ps2GlobalIndexTexLoad ERROR!!! %08x\n", index);
	}
    return 0;
}

// 97.17% matching
int Ps2TexLoad(NJS_TEXMEMLIST* addr)
{
    extern int pcNativeTextureLoad(NJS_TEXMEMLIST* source);
    if (addr == NULL) {
        Ps2_now_tex = NULL;
        Ps2_now_bank = 0;
        pcRendererBindTexture(0);
        return 0;
    }
    Ps2_now_tex = addr;
    Ps2_now_bank = addr->bank;
    {
        /* Con el flag de render-tex activo, una textura RGB32 (no paletizada y no PictFormat 5..8) se sustituye por la copia
         * de pantalla y el flag se consume (rama final del antiguo bind de textura). */
        const TIM2_PICTUREHEADER_EX* timp = (const TIM2_PICTUREHEADER_EX*)addr->texinfo.texsurface.pSurface;
        if (PS2_Render_tex_sub_flag != 0 && timp != NULL &&
            !((timp->PictFormat >= 5) && (timp->PictFormat <= 8)) && timp->ImageType != 4 && timp->ImageType != 5)
        {
            pcRendererBindRenderTexture();
            PS2_Render_tex_sub_flag = 0;
            return 0;
        }
    }
    return pcNativeTextureLoad(addr);
}

// 100% matching!
void Ps2SetFogColor()
{
    extern float fNaFogR, fNaFogG, fNaFogB;
    extern unsigned int ulNaFogState;
    pcRendererSetGlobalFog(ulNaFogState != 0, fNaFogR, fNaFogG, fNaFogB);
    return;
}

// 100% matching!
void Ps2SetFogColorSys(unsigned int r, unsigned int g, unsigned int b)
{
    extern unsigned int ulNaFogState;
    pcRendererSetGlobalFog(ulNaFogState != 0, r / 255.0f, g / 255.0f, b / 255.0f);
    return;
}

// 100% matching!
void Ps2AlphaIs000(unsigned int* cp, unsigned int num)
{
    unsigned int i;
    
    for (i = 0; i < num; i++, cp++)
    {
        if ((((unsigned char*)cp)[3] != 0) && (((unsigned char*)cp)[0] == 0) && (((unsigned char*)cp)[1] == 0) && (((unsigned char*)cp)[2] == 0)) 
        {
            ((unsigned char*)cp)[3] = 0;
        }
    }
}

// 100% matching!
unsigned int Ps2AlphaIsHalf(unsigned int* cp, unsigned int num)
{
    unsigned int i;
    
    for (i = 0; i < num; i++, cp++)
    {
        ((unsigned char*)cp)[3] = (((unsigned char*)cp)[3] + 1) >> 1;
    }
    return 0;
}

// 100% matching!
unsigned int Ps2Alpha4to8(unsigned int* cp, unsigned int num)
{
    unsigned int i;
    unsigned int val;
    
    for (i = 0; i < num; i++, cp++)
    {
        val = ((unsigned char*)cp)[3];
        
        ((unsigned char*)cp)[3] = val | (val >> 4);
    }
    return 0;
}

// 100% matching!
int Ps2CheckTextureAlpha(void* pp)
{
    unsigned int *cp;  
    unsigned int num;  
    unsigned int flag; 
    unsigned int temp; // not from the debugging symbols
    TIM2_PICTUREHEADER_EX* temp2; // not from the debugging symbols

    temp2 = pp;
    
    if (temp2->ClutChange != 0)
    {
        return (unsigned short)temp2->ClutChange;
    }
    
    cp = (unsigned int*)((int)pp + temp2->ImageSize + 256);
    
    num = temp2->ClutSize >> 2;
    
    if (isVQ(temp2->PictFormat) != 0) 
    {
        switch (temp2->OrgColorType) 
        {                       
        case 0:                                     
            flag = 0x8000;
            
            printf("ARGB1555\n", temp2->OrgColorType);
            break;
        case 1:                                    
            flag = 0x8000;
            
            printf("RGB565\n", temp2->OrgColorType);
            break;
        case 2:                                    
            flag = 0x8000;
            
            Ps2Alpha4to8(cp, num);
            Ps2AlphaIsHalf(cp, num);
            
            printf("ARGB4444\n");
            break;
        case 6:                                  
            flag = 0x8000;
            
            Ps2AlphaIsHalf(cp, num);
            
            printf("ARGB8888\n");
            break;
        default:                                   
            printf("ERROR ERROR ERROR ERROR ERROR %04x\n", temp2->OrgColorType);
            break;
        }
    } 
    else 
    {
        switch (temp2->OrgColorType)
        {                       
        case 0:
            flag = 0x8000;
            
            Ps2AlphaIs000(cp, num);
            
            printf("ARGB1555\n");
            break;
        case 1:
            flag = 0x8000;
            
            Ps2AlphaIs000(cp, num);
            
            printf("RGB565\n");
            break;
        case 2:
            flag = 0x8000;
            
            Ps2AlphaIs000(cp, num);
            Ps2Alpha4to8(cp, num);
            Ps2AlphaIsHalf(cp, num);
            
            printf("ARGB4444\n");
            break;
        case 6:
            flag = 0x8000;
            
            Ps2AlphaIs000(cp, num);
            Ps2AlphaIsHalf(cp, num);
            
            printf("ARGB8888\n");
            break;
        default:
            printf("ERROR ERROR ERROR ERROR ERROR %04x\n", temp2->OrgColorType);
            break;
        }
    }
    
    temp2->ClutChange = flag;
    
    temp = temp2->Gindex & 0xFFFFF;
    
    if ((temp == 20500) || (temp == 15205) || (temp == 15206) || (temp == 15207) || (temp == 15208) || (temp == 15209))
    {
        temp2->ClampFlag = 0xFF000FF0;
    }
    else 
    {
        temp2->ClampFlag = 0xFF000FF5;
    }
 
    Ps2PxlconvCheck(pp);
    
    return flag;
}

// 100% matching! 
void Ps2ShadowStart()
{
	Ps2_current_texbreak = 1;
    
    /* FRAME_2 = mascara de 16 bits (FBP 380) con la Z de la escena (ZBUF_2.ZMSK=1); se limpia a 0 */
    pcRendererShadowBegin();
    return;
}

// 100% matching!
void Ps2ShadowDraw()
{

    if ((Ps2_shadow_vec[0] < 1536.0f) || (Ps2_shadow_vec[0] >= 2560.0f))
    {
        return;
    }

    if ((Ps2_shadow_vec[1] < 1536.0f) || (Ps2_shadow_vec[1] >= 2560.0f))
    {
        return;
    }

    if ((Ps2_shadow_vec[2] < 1536.0f) || (Ps2_shadow_vec[2] >= 2560.0f))
    {
        return;
    }

    if ((Ps2_shadow_vec[3] < 1536.0f) || (Ps2_shadow_vec[3] >= 2560.0f))
    {
        return;
    }

    if (Ps2_shadow_vec[0] < 1728.0f) 
    {
        Ps2_shadow_vec[0] = 1728.0f;
    }
    
    if (Ps2_shadow_vec[0] > 2368.0f) 
    {
        Ps2_shadow_vec[0] = 2368.0f;
    }
    
    if (Ps2_shadow_vec[1] < 1808.0f) 
    {
        Ps2_shadow_vec[1] = 1808.0f;
    }
    
    if (Ps2_shadow_vec[1] > 2288.0f) 
    {
        Ps2_shadow_vec[1] = 2288.0f;
    }
    
    if (Ps2_shadow_vec[2] < 1728.0f) 
    {
        Ps2_shadow_vec[2] = 1728.0f;
    }
    
    if (Ps2_shadow_vec[2] > 2368.0f)
    {
        Ps2_shadow_vec[2] = 2368.0f;
    }
    
    if (Ps2_shadow_vec[3] < 1808.0f) 
    {
        Ps2_shadow_vec[3] = 1808.0f;
    }
    
    if (Ps2_shadow_vec[3] > 2288.0f) 
    {
        Ps2_shadow_vec[3] = 2288.0f;
    }
    
    if (Ps2_shadow_z != 0)
    {
        Ps2_shadow_vec[0] = 0;
        Ps2_shadow_vec[1] = 0;
        Ps2_shadow_vec[2] = 0;
        Ps2_shadow_vec[3] = 0;
    }
    
    /* sprite con la mascara como textura, RGB = fog*3/16, mezcla (Cd - Cs); despues se limpia el rectangulo de la mascara */
    pcRendererShadowCompose(Ps2_shadow_vec[0] - 1728.0f, Ps2_shadow_vec[1] - 1808.0f,
                            Ps2_shadow_vec[2] - 1728.0f, Ps2_shadow_vec[3] - 1808.0f,
                            (int)(((unsigned int)Ps2_shadow_fog * 3) / 16));
    return;
}

// 100% matching! 
void Ps2ShadowMain0()
{
	Ps2_shadow_vec[0] =  65536.0f;
	Ps2_shadow_vec[1] =  65536.0f;

	Ps2_shadow_vec[2] = -65536.0f;
	Ps2_shadow_vec[3] = -65536.0f;

    /* cabecera del paquete: ZBUF_2 (ZMSK=1) y ALPHA_2 = 0x8000000029 -> Cs + Cd (suma las caras del volumen) */
    { static const PcBlendEquation eq = { PC_BLEND_CD, PC_BLEND_ZERO, PC_BLEND_FIX, PC_BLEND_CS, 128 }; pcRendererSetBlend2(&eq); }
    return;
}

// 100% matching! 
void Ps2ShadowMain1()
{
    /* ALPHA_2 = 0x80000000A1 -> Cd - Cs (resta las caras del otro sentido) */
    { static const PcBlendEquation eq = { PC_BLEND_CD, PC_BLEND_CS, PC_BLEND_FIX, PC_BLEND_ZERO, 128 }; pcRendererSetBlend2(&eq); }
    return;
}

// 100% matching! 
void Ps2ShadowEnd()
{
    pcRendererShadowEnd();
    { static const PcBlendEquation eq = { PC_BLEND_CS, PC_BLEND_CS, PC_BLEND_AS, PC_BLEND_CS, 0 }; pcRendererSetBlend2(&eq); }   /* (Cs - Cs) * As + Cs: sin mezcla */
    return;
}

// 100% matching!
void Ps2AddPrim3DExI(unsigned long prim, void* dp, unsigned int num)
{
    TIM2_PICTUREHEADER_EX* timp;      

    
    if ((prim & PC_PRIM_TME)) 
    {
        if (Ps2_now_tex == NULL) 
        {
            return;
        }

        if ((prim & PC_PRIM_ABE)) 
        {
            if (Ps2_use_pt_flag != 0)
            {
                prim &= ~PC_PRIM_ABE;
            }
        }
        
        if (!(prim & PC_PRIM_ABE)) 
        {
            timp = (TIM2_PICTUREHEADER_EX*)Ps2_now_tex->texinfo.texsurface.pSurface;
            
            if (timp->TpFlag != 0) 
            {
                Ps2_tex_load_tp_cancel = 1;
                
                Ps2TexLoad(Ps2_now_tex);
                
                Ps2_tex_load_tp_cancel = 0;
            }
        }
    } 

    {
        PcPrim3DMode mode = pcPrim3DModeMake(1, 0, PC_OT_PER_TRIANGLE, 0.0f);
        pcSubmitStrip3D(prim, dp, num, &mode);
        return;
    }
}

// 100% matching!
/* PC: el target de PS2_Render_Tex_Sub es una textura GPU escalable; las UV lógicas siguen siendo 256x256. */
void PS2_Render_Tex_Sub() 
{
    PS2_Render_tex_sub_flag = 1;

    /* La GS copiaba la pantalla (sprite UV 0..640x480 -> XY 0,-16..320,240) a la zona de VRAM de 256x256 que despues se
     * enlazaba como textura (bind de textura PS2 con el flag activo, ya retirado). Ver pcRendererCopyScreenToRenderTexture. */
    pcRendererCopyScreenToRenderTexture(0, 0, SCR_WIDTH2, SCR_HEIGHT2, 0, -16, SCR_WIDTH2 / 2, SCR_HEIGHT2 / 2);
    /* El original termina con Ps2ScreenClear(): la escena de la camara de corte
     * se dibujaba en un buffer oculto de la GS. Aqui va al framebuffer principal,
     * asi que hay que limpiar color y profundidad tras copiarla o la escena real
     * (dibujada despues en el mismo frame) falla el test de profundidad contra ella.
     * Igual que StoreRenderTex. */
    {
        extern void pcRendererClear(float r, float g, float b, float a, int clear_depth);
        pcRendererClear(0.0f, 0.0f, 0.0f, 0.0f, 1);
    }
    return;
}
