/* Grabador de comandos del renderer: ver pc/include/pc_frame_rec.h. Solo int/float/unsigned (sin `long`). */
#include <stdlib.h>
#include <string.h>

#include "pc_frame_rec.h"
#include "pc_frame_interp.h"
#include "pc_platform.h"

extern int pcIniGetInt(const char* key, int def);

int pc_frame_rec_mode;
int pc_frame_rec_replaying;

enum {
    OP_PROJ, OP_RSCALE, OP_CLEARCOLOR, OP_DEPTH, OP_SCISSOR, OP_FOG, OP_BLEND, OP_BLEND2, OP_TEXCOMB, OP_BIND, OP_BINDRTT,
    OP_CLEAR, OP_DRAW, OP_FLUSH, OP_SHADOW, OP_COPYRTT, OP_CONFIGTEX, OP_UPDATETEX
};
/* Los ajustes de estado persistentes (los que sobreviven de un fotograma al siguiente) tienen una casilla en la fotografia. */
enum { SLOT_PROJ, SLOT_RSCALE, SLOT_CLEARCOLOR, SLOT_DEPTH, SLOT_SCISSOR, SLOT_FOG, SLOT_BLEND, SLOT_BLEND2, SLOT_TEXCOMB, SLOT_BIND, SLOT_COUNT };

typedef struct {
    int op;
    int i[8];
    float f[8];
    size_t off;      /* OP_DRAW: posicion de [estado][vertices] en el arena */
} Cmd;

#define ARENA_LIMIT ((size_t)256 * 1024 * 1024)

/* Dos listas: la que se graba (L) y la del fotograma anterior (P), que se intercambian en cada fotograma (para interpolar). */
typedef struct { Cmd* c; unsigned int n, cap; unsigned char* a; size_t used, acap; } FrameList;
static FrameList lists[2];
static FrameList* L = &lists[0];
static FrameList* P = &lists[1];
#define rec_cmds (L->c)
#define cmd_count (L->n)
#define cmd_cap (L->cap)
#define arena (L->a)
#define arena_used (L->used)
#define arena_cap (L->acap)
static Cmd shadow[SLOT_COUNT];
static int shadow_valid[SLOT_COUNT];
static Cmd header[SLOT_COUNT];
static int header_valid[SLOT_COUNT];
static int recording;
static PcFrameRecStats stats;

/* Contenido de las texturas que el juego actualiza (ultima subida conocida). Cuando una textura se actualiza a mitad de fotograma,
 * los dibujos anteriores a la actualizacion usaron el contenido que tenia al empezar el fotograma: se guarda para restaurarlo al
 * repetir (despues las actualizaciones grabadas se aplican en orden y dejan el contenido final). */
#define TEX_SHADOW_MAX 64
typedef struct { unsigned int texture; int w, h; unsigned char* px; unsigned int last_frame; } TexShadow;
typedef struct { unsigned int texture; int w, h; size_t off; } InitTex;
static TexShadow tex_shadow[TEX_SHADOW_MAX];
static int tex_shadow_n;
static InitTex* init_tex;
static unsigned int init_tex_n, init_tex_cap;
static unsigned int frame_index;

static PcInterpParams interp_params;
static float interp_t_cfg = 0.5f;

void pcFrameRecInit(void)
{
    pc_frame_rec_mode = (pcIniGetInt("frame_replay", 0) != 0 ? 1 : 0) | (pcIniGetInt("frame_interp", 0) != 0 ? 2 : 0);
    if (pc_frame_rec_mode & 1)
        pcLog("frame_rec: frame_replay=1 (grabar y verificar la repeticion de fotogramas; solo diagnostico)");
    if (pc_frame_rec_mode & 2) {
        int pct;
        pcInterpDefaults(&interp_params);
        interp_params.far_px = (float)pcIniGetInt("interp_far_px", (int)interp_params.far_px);
        interp_params.cut_median_px = (float)pcIniGetInt("interp_cut_px", (int)interp_params.cut_median_px);
        interp_params.uv_check = pcIniGetInt("interp_uv_check", interp_params.uv_check) != 0;
        interp_params.mode_mask = pcIniGetInt("interp_modes", interp_params.mode_mask);
        pct = pcIniGetInt("interp_t_percent", 50);
        interp_t_cfg = (float)(pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100.0f;
        pcLog("frame_rec: interp far_px=%.0f cut_px=%.0f uv_check=%d modes=0x%x t=%.2f", (double)interp_params.far_px, (double)interp_params.cut_median_px, interp_params.uv_check, (unsigned)interp_params.mode_mask, (double)interp_t_cfg);
    }
    if (pc_frame_rec_mode & 2)
        pcLog("frame_rec: frame_interp=1 (experimental: fotograma intermedio entre cada par de fotogramas del juego, 30 -> 60 fps)");
}

static int slot_of(int op)
{
    switch (op) {
    case OP_PROJ: return SLOT_PROJ;
    case OP_RSCALE: return SLOT_RSCALE;
    case OP_CLEARCOLOR: return SLOT_CLEARCOLOR;
    case OP_DEPTH: return SLOT_DEPTH;
    case OP_SCISSOR: return SLOT_SCISSOR;
    case OP_FOG: return SLOT_FOG;
    case OP_BLEND: return SLOT_BLEND;
    case OP_BLEND2: return SLOT_BLEND2;
    case OP_TEXCOMB: return SLOT_TEXCOMB;
    case OP_BIND: case OP_BINDRTT: return SLOT_BIND;   /* la ultima textura enlazada, sea normal o la de render */
    default: return -1;
    }
}

static void push(const Cmd* c)
{
    int slot = slot_of(c->op);
    if (slot >= 0) { shadow[slot] = *c; shadow_valid[slot] = 1; }
    if (!recording) return;
    if (cmd_count == cmd_cap) {
        unsigned int cap = cmd_cap ? cmd_cap * 2 : 4096;
        Cmd* p = (Cmd*)realloc(rec_cmds, (size_t)cap * sizeof(Cmd));
        if (!p) { stats.overflow = 1; return; }
        rec_cmds = p; cmd_cap = cap;
    }
    rec_cmds[cmd_count++] = *c;
    stats.cmds++;
}

void pcFrameRecFrameBegin(void)
{
    int s;
    { FrameList* t = P; P = L; L = t; }   /* el fotograma que acaba de terminar pasa a ser el anterior */
    for (s = 0; s < SLOT_COUNT; s++) { header[s] = shadow[s]; header_valid[s] = shadow_valid[s]; }
    cmd_count = 0;
    arena_used = 0;
    init_tex_n = 0;
    frame_index++;
    memset(&stats, 0, sizeof(stats));
    recording = 1;
}

void pcFrameRecGetStats(PcFrameRecStats* out)
{
    stats.bytes = (unsigned int)(arena_used > 0xFFFFFFFFu ? 0xFFFFFFFFu : arena_used);
    *out = stats;
}

static Cmd mk(int op)
{
    Cmd c;
    memset(&c, 0, sizeof(c));
    c.op = op;
    return c;
}

void pcFrameRecSetProjection(float projection, float aw, float ah, float ox, float oy, float near_value, float far_value)
{
    Cmd c = mk(OP_PROJ);
    c.f[0] = projection; c.f[1] = aw; c.f[2] = ah; c.f[3] = ox; c.f[4] = oy; c.f[5] = near_value; c.f[6] = far_value;
    push(&c);
}
void pcFrameRecSetRenderScale(float sx, float sy) { Cmd c = mk(OP_RSCALE); c.f[0] = sx; c.f[1] = sy; push(&c); }
void pcFrameRecSetClearColor(float r, float g, float b, float a)
{
    Cmd c = mk(OP_CLEARCOLOR);
    c.f[0] = r; c.f[1] = g; c.f[2] = b; c.f[3] = a;
    push(&c);
}
void pcFrameRecClear(float r, float g, float b, float a, int clear_depth)
{
    Cmd c = mk(OP_CLEAR);
    c.f[0] = r; c.f[1] = g; c.f[2] = b; c.f[3] = a; c.i[0] = clear_depth;
    push(&c);
}
void pcFrameRecSetDepthMode(int depth_test, int depth_write)
{
    Cmd c = mk(OP_DEPTH);
    c.i[0] = depth_test; c.i[1] = depth_write;
    push(&c);
}
void pcFrameRecSetScissor(int enabled, int x, int y, int width, int height)
{
    Cmd c = mk(OP_SCISSOR);
    c.i[0] = enabled; c.i[1] = x; c.i[2] = y; c.i[3] = width; c.i[4] = height;
    push(&c);
}
void pcFrameRecSetGlobalFog(int enabled, float r, float g, float b)
{
    Cmd c = mk(OP_FOG);
    c.i[0] = enabled; c.f[0] = r; c.f[1] = g; c.f[2] = b;
    push(&c);
}
void pcFrameRecSetBlend(int second_context, const PcBlendEquation* e)
{
    Cmd c = mk(second_context ? OP_BLEND2 : OP_BLEND);
    c.i[0] = e->a; c.i[1] = e->b; c.i[2] = e->c; c.i[3] = e->d; c.i[4] = e->fix;
    push(&c);
}
void pcFrameRecSetTextureCombine(int function, int texture_alpha)
{
    Cmd c = mk(OP_TEXCOMB);
    c.i[0] = function; c.i[1] = texture_alpha;
    push(&c);
}
void pcFrameRecBindTexture(unsigned int texture, int render_texture)
{
    Cmd c = mk(render_texture ? OP_BINDRTT : OP_BIND);
    c.i[0] = (int)texture;
    push(&c);
}
void pcFrameRecConfigureTexture(unsigned int texture, int linear, int wrap_u, int wrap_v)
{
    Cmd c = mk(OP_CONFIGTEX);
    c.i[0] = (int)texture; c.i[1] = linear; c.i[2] = wrap_u; c.i[3] = wrap_v;
    push(&c);
}
/* Reserva `need` bytes en el arena; devuelve su posicion o (size_t)-1 si no cabe (el fotograma queda marcado como desbordado). */
static size_t arena_alloc(size_t need)
{
    size_t at;
    if (arena_used + need > arena_cap) {
        size_t cap = arena_cap ? arena_cap : (size_t)4 * 1024 * 1024;
        unsigned char* p;
        while (cap < arena_used + need) cap *= 2;
        if (cap > ARENA_LIMIT || !(p = (unsigned char*)realloc(arena, cap))) { stats.overflow = 1; return (size_t)-1; }
        arena = p; arena_cap = cap;
    }
    at = arena_used;
    arena_used += need;
    return at;
}

void pcFrameRecDraw(int topology, const PcNativeVertex* vertices, int count, const PcNativeDrawState* state)
{
    Cmd c = mk(OP_DRAW);
    size_t at;
    if (!recording) return;
    if (count < 0) count = 0;
    at = arena_alloc(sizeof(PcNativeDrawState) + (size_t)count * sizeof(PcNativeVertex));
    if (at == (size_t)-1) return;
    c.i[0] = topology; c.i[1] = count; c.i[2] = state != NULL;
    c.off = at;
    if (state) memcpy(arena + at, state, sizeof(PcNativeDrawState));
    else memset(arena + at, 0, sizeof(PcNativeDrawState));
    if (count > 0 && vertices) memcpy(arena + at + sizeof(PcNativeDrawState), vertices, (size_t)count * sizeof(PcNativeVertex));
    stats.draws++;
    stats.vertices += (unsigned int)count;
    push(&c);
}

void pcFrameRecUpdateTexture(unsigned int texture, const unsigned char* rgba, int width, int height)
{
    Cmd c = mk(OP_UPDATETEX);
    size_t bytes, at;
    TexShadow* e = NULL;
    int k;
    if (!rgba || width <= 0 || height <= 0) { if (recording) stats.overflow = 1; return; }
    bytes = (size_t)width * (size_t)height * 4;
    for (k = 0; k < tex_shadow_n; k++) if (tex_shadow[k].texture == texture) { e = &tex_shadow[k]; break; }
    /* Primera actualizacion de esta textura en el fotograma y contenido anterior conocido: guardarlo como contenido inicial. */
    if (recording && e && e->px && e->last_frame != frame_index) {
        size_t prev = (size_t)e->w * (size_t)e->h * 4;
        size_t pat = arena_alloc(prev);
        if (pat != (size_t)-1) {
            if (init_tex_n == init_tex_cap) {
                unsigned int cap = init_tex_cap ? init_tex_cap * 2 : 16;
                InitTex* p = (InitTex*)realloc(init_tex, (size_t)cap * sizeof(InitTex));
                if (p) { init_tex = p; init_tex_cap = cap; }
            }
            if (init_tex_n < init_tex_cap) {
                memcpy(arena + pat, e->px, prev);
                init_tex[init_tex_n].texture = texture; init_tex[init_tex_n].w = e->w; init_tex[init_tex_n].h = e->h;
                init_tex[init_tex_n].off = pat;
                init_tex_n++;
            }
        }
    }
    /* Actualizar el contenido conocido (siempre, grabando o no). */
    if (!e && tex_shadow_n < TEX_SHADOW_MAX) { e = &tex_shadow[tex_shadow_n++]; memset(e, 0, sizeof(*e)); e->texture = texture; }
    if (e) {
        if ((size_t)e->w * (size_t)e->h * 4 != bytes || !e->px) {
            unsigned char* np = (unsigned char*)realloc(e->px, bytes);
            if (np) e->px = np;
        }
        if (e->px) { memcpy(e->px, rgba, bytes); e->w = width; e->h = height; }
        e->last_frame = frame_index;
    }
    if (!recording) return;
    stats.mutations++;
    at = arena_alloc(bytes);
    if (at == (size_t)-1) return;
    memcpy(arena + at, rgba, bytes);
    c.i[0] = (int)texture; c.i[1] = width; c.i[2] = height;
    c.off = at;
    stats.updates++;
    push(&c);
}
void pcFrameRecFlush(int two_pass) { Cmd c = mk(OP_FLUSH); c.i[0] = two_pass; push(&c); }
void pcFrameRecShadow(int what, float x0, float y0, float x1, float y1, int shade)
{
    Cmd c = mk(OP_SHADOW);
    c.i[0] = what; c.i[1] = shade; c.f[0] = x0; c.f[1] = y0; c.f[2] = x1; c.f[3] = y1;
    push(&c);
}
void pcFrameRecCopyToRenderTexture(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1)
{
    Cmd c = mk(OP_COPYRTT);
    c.i[0] = sx0; c.i[1] = sy0; c.i[2] = sx1; c.i[3] = sy1; c.i[4] = dx0; c.i[5] = dy0; c.i[6] = dx1; c.i[7] = dy1;
    push(&c);
}
void pcFrameRecMutation(void)
{
    if (recording) stats.mutations++;
}

/* ---- interpolacion (F3b) ---- */
static PcInterpDraw* meta_prev; static const PcNativeVertex** prev_verts; static int prev_cap;
static PcInterpDraw* meta_cur; static const PcNativeVertex** cur_verts; static int cur_cap;
static int* i_pair; static unsigned char* i_lerp; static int i_cur_n;
static int interp_active, interp_draw_counter;
static float interp_t;
static PcNativeVertex* scratch; static int scratch_cap;
static unsigned int n_considered, n_late, n_cuts, n_mids, n_draws3d, n_lerped, n_far, n_uv;
static float n_med_sum;

static void run(const Cmd* c)
{
    switch (c->op) {
    case OP_PROJ: pcRendererSetProjection(c->f[0], c->f[1], c->f[2], c->f[3], c->f[4], c->f[5], c->f[6]); break;
    case OP_RSCALE: pcRendererSetRenderScale(c->f[0], c->f[1]); break;
    case OP_CLEARCOLOR: pcRendererSetClearColor(c->f[0], c->f[1], c->f[2], c->f[3]); break;
    case OP_CLEAR: pcRendererClear(c->f[0], c->f[1], c->f[2], c->f[3], c->i[0]); break;
    case OP_DEPTH: pcRendererSetDepthMode(c->i[0], c->i[1]); break;
    case OP_SCISSOR: pcRendererSetScissor(c->i[0], c->i[1], c->i[2], c->i[3], c->i[4]); break;
    case OP_FOG: pcRendererSetGlobalFog(c->i[0], c->f[0], c->f[1], c->f[2]); break;
    case OP_BLEND: case OP_BLEND2: {
        PcBlendEquation e;
        e.a = (unsigned char)c->i[0]; e.b = (unsigned char)c->i[1]; e.c = (unsigned char)c->i[2]; e.d = (unsigned char)c->i[3];
        e.fix = (unsigned char)c->i[4];
        if (c->op == OP_BLEND) pcRendererSetBlend(&e); else pcRendererSetBlend2(&e);
        break; }
    case OP_TEXCOMB: pcRendererSetTextureCombine(c->i[0], c->i[1]); break;
    case OP_BIND: pcRendererBindTexture((unsigned int)c->i[0]); break;
    case OP_BINDRTT: pcRendererBindRenderTexture(); break;
    case OP_UPDATETEX: pcRendererUpdateTextureRGBA((unsigned int)c->i[0], arena + c->off, c->i[1], c->i[2]); break;
    case OP_CONFIGTEX: pcRendererConfigureTexture((unsigned int)c->i[0], c->i[1], c->i[2], c->i[3]); break;
    case OP_FLUSH: if (c->i[0]) pcRendererFlushTransparentI(); else pcRendererFlushTransparent(); break;
    case OP_SHADOW:
        if (c->i[0] == 0) pcRendererShadowBegin();
        else if (c->i[0] == 1) pcRendererShadowEnd();
        else pcRendererShadowCompose(c->f[0], c->f[1], c->f[2], c->f[3], c->i[1]);
        break;
    case OP_COPYRTT: pcRendererCopyScreenToRenderTexture(c->i[0], c->i[1], c->i[2], c->i[3], c->i[4], c->i[5], c->i[6], c->i[7]); break;
    case OP_DRAW: {
        PcNativeDrawState st;
        const PcNativeVertex* v = (const PcNativeVertex*)(arena + c->off + sizeof(PcNativeDrawState));
        const PcNativeDrawState* sp = NULL;
        memcpy(&st, arena + c->off, sizeof(st));
        if (interp_active) {
            int idx = interp_draw_counter++;
            if (idx < i_cur_n && i_lerp[idx] && c->i[1] > 0) {
                if (c->i[1] > scratch_cap) {
                    PcNativeVertex* np = (PcNativeVertex*)realloc(scratch, (size_t)c->i[1] * sizeof(PcNativeVertex));
                    if (np) { scratch = np; scratch_cap = c->i[1]; }
                }
                if (c->i[1] <= scratch_cap) {
                    pcInterpVertices(prev_verts[i_pair[idx]], v, c->i[1], interp_t, scratch);
                    v = scratch;
                }
            }
        }
        if (c->i[2]) sp = &st;
        switch (c->i[0]) {
        case PCREC_STRIP: pcRendererDrawTriangleStrip(v, c->i[1], sp); break;
        case PCREC_TRIANGLES: pcRendererDrawTriangles(v, c->i[1], sp); break;
        case PCREC_POINTS: pcRendererDrawPoints(v, c->i[1], sp); break;
        case PCREC_LINES: pcRendererDrawLines(v, c->i[1], sp); break;
        case PCREC_LINESTRIP: pcRendererDrawLineStrip(v, c->i[1], sp); break;
        default: pcRendererDrawScreenTriangles(v, c->i[1], sp); break;
        }
        break; }
    default: break;
    }
}

void pcFrameRecApplyInitialState(void)
{
    unsigned int k;
    int s;
    int was = pc_frame_rec_replaying;
    pc_frame_rec_replaying = 1;
    for (k = 0; k < init_tex_n; k++)
        pcRendererUpdateTextureRGBA(init_tex[k].texture, arena + init_tex[k].off, init_tex[k].w, init_tex[k].h);
    for (s = 0; s < SLOT_COUNT; s++)
        if (header_valid[s]) run(&header[s]);
    /* La limpieza del destino la hace quien llama despues de esto y antes de repetir los comandos, igual que BeginFrame. */
    pc_frame_rec_replaying = was;
}

void pcFrameRecReplayCommands(void)
{
    unsigned int k;
    int was = pc_frame_rec_replaying;
    pc_frame_rec_replaying = 1;
    for (k = 0; k < cmd_count; k++) run(&rec_cmds[k]);
    pc_frame_rec_replaying = was;
}

/* Reune los dibujos de una lista (metadatos y punteros a sus vertices). Con meta == NULL solo los cuenta. */
static int collect(const FrameList* f, PcInterpDraw* meta, const PcNativeVertex** verts)
{
    int n = 0;
    unsigned int k;
    for (k = 0; k < f->n; k++) {
        const Cmd* c = &f->c[k];
        if (c->op != OP_DRAW) continue;
        if (meta) {
            PcNativeDrawState st;
            memcpy(&st, f->a + c->off, sizeof(st));
            meta[n].topology = c->i[0]; meta[n].count = c->i[1]; meta[n].texture = st.texture;
            meta[n].screen_space = st.screen_space; meta[n].textured = st.textured; meta[n].blend = st.blend;
            meta[n].depth_test = st.depth_test; meta[n].depth_write = st.depth_write;
            verts[n] = (const PcNativeVertex*)(f->a + c->off + sizeof(PcNativeDrawState));
            meta[n].v = verts[n];
        }
        n++;
    }
    return n;
}

static int grow_arrays(int np, int nc)
{
    if (np > prev_cap) {
        PcInterpDraw* m = (PcInterpDraw*)realloc(meta_prev, (size_t)np * sizeof(PcInterpDraw));
        const PcNativeVertex** v;
        if (!m) return 0;
        meta_prev = m;
        v = (const PcNativeVertex**)realloc(prev_verts, (size_t)np * sizeof(*prev_verts));
        if (!v) return 0;
        prev_verts = v; prev_cap = np;
    }
    if (nc > cur_cap) {
        PcInterpDraw* m = (PcInterpDraw*)realloc(meta_cur, (size_t)nc * sizeof(PcInterpDraw));
        const PcNativeVertex** v;
        int* pr;
        unsigned char* lp;
        if (!m) return 0;
        meta_cur = m;
        v = (const PcNativeVertex**)realloc(cur_verts, (size_t)nc * sizeof(*cur_verts));
        if (!v) return 0;
        cur_verts = v;
        pr = (int*)realloc(i_pair, (size_t)nc * sizeof(int));
        if (!pr) return 0;
        i_pair = pr;
        lp = (unsigned char*)realloc(i_lerp, (size_t)nc);
        if (!lp) return 0;
        i_lerp = lp; cur_cap = nc;
    }
    return 1;
}

int pcFrameRecPlanInterp(PcInterpStats* out)
{
    int np = collect(P, NULL, NULL), nc = collect(L, NULL, NULL);
    PcInterpStats st;
    int cut;
    memset(&st, 0, sizeof(st));
    i_cur_n = 0;
    if (out) *out = st;
    if (np == 0 || nc == 0 || stats.overflow) { if (out) out->cut = 1; return 1; }
    if (!grow_arrays(np, nc)) { if (out) out->cut = 1; return 1; }
    collect(P, meta_prev, prev_verts);
    collect(L, meta_cur, cur_verts);
    cut = pcInterpPlan(meta_prev, np, meta_cur, nc, &interp_params, i_pair, i_lerp, &st);
    i_cur_n = nc;
    if (out) *out = st;
    return cut;
}

void pcFrameRecReplayCommandsInterp(float t)
{
    interp_active = 1;
    interp_t = t;
    interp_draw_counter = 0;
    pcFrameRecReplayCommands();
    interp_active = 0;
}

int pcFrameInterpPrepare(unsigned int vcount)
{
    PcInterpStats st;
    if (!(pc_frame_rec_mode & 2)) return 0;
    n_considered++;
    if (n_considered % 150 == 0) {
        pcLog("INTERP last 150 frames: %u intermediates, %u cuts, %u late (busy past the 1st VBLANK) | 3D draws %u, mixed %u, too far %u, other mesh %u, mean median %.1f px",
              n_mids, n_cuts, n_late, n_draws3d, n_lerped, n_far, n_uv, (double)(n_med_sum / 150.0f));
        n_mids = n_cuts = n_late = n_draws3d = n_lerped = n_far = n_uv = 0; n_med_sum = 0.0f;
    }
    if (vcount != 0) { n_late++; return 0; }
    pcRendererFlushTransparent();   /* completa el fotograma nuevo: equivale al de pcVideoPresent (nada dibuja entre medias) */
    if (pcFrameRecPlanInterp(&st)) { n_cuts++; n_med_sum += st.median_px; return 0; }
    n_med_sum += st.median_px;
    if (!pcRendererSelectTargetSet(1)) {
        pc_frame_rec_mode &= ~2;
        pcLog("frame_rec: could not create the second render target set; frame_interp disabled");
        return 0;
    }
    pcRendererRenderInterp(interp_t_cfg);
    n_mids++; n_draws3d += (unsigned int)st.draws_3d; n_lerped += (unsigned int)st.lerped; n_far += (unsigned int)st.rejected_far; n_uv += (unsigned int)st.rejected_uv;
    return 1;
}

void pcFrameInterpShow(void)
{
    pcVideoPresentMid();
    pcRendererSelectTargetSet(0);
}
