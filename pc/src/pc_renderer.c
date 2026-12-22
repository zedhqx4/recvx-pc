/* Native OpenGL renderer: view-space geometry, GPU projection, rasterization and presentation. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>

#include "pc_gl.h"
#include "pc_renderer.h"
#include "pc_platform.h"
#include "pc_game_profile.h"

typedef struct {
    float x, y, z;
    float r, g, b, a;
    float u, v;
    float q;
    float fog;
} NativeGpuVertex;

/* Buffer circular de vertices (ver draw_immediate). */
#define STREAM_VERTICES (1u << 18)
static unsigned stream_cursor;
static NativeGpuVertex* scratch;
static int scratch_capacity;

/* Diagnostico: registros ALPHA distintos usados en el frame (se vuelcan junto a las estadisticas). */
#define ALPHA_HISTOGRAM 24
static struct { uint64_t reg; unsigned count; } alpha_histogram[ALPHA_HISTOGRAM];
static int alpha_histogram_used;

/* Estado de mezcla equivalente al registro ALPHA de la GS (ver pcRendererSetBlend). */
typedef struct {
    GLenum equation;           /* GL_FUNC_ADD / GL_FUNC_SUBTRACT / GL_FUNC_REVERSE_SUBTRACT */
    GLenum src, dst;           /* factores sobre Cs y Cd */
    float fix;                 /* ALPHA.FIX normalizado (128 = 1.0) */
} GsBlend;
typedef struct {
    float projection, aspect_w, aspect_h, offset_x, offset_y, near_clip, far_clip;
    int fog_enabled;
    float fog_color[3];
    GsBlend blend;
    int scissor_enabled, scissor_rect[4];
    int depth_test, depth_write;
} NativeFrameState;

typedef struct {
    PcNativeVertex* vertices;
    int count;
    NativeFrameState frame;
    PcNativeDrawState state;
    float sort_depth;
    int ot_kind;               /* ot_back: 0 normal, 1 cristal (referencia), 2 sangre */
    GLenum topology;
    unsigned long long sequence;
} NativeQueuedDraw;

/* translucent: la textura tiene algun texel con alfa < 128 (escala GS), incluido 0: el filtro bilineal mezcla esos texels con los
 * opacos y da fragmentos de alfa intermedio en los bordes. */
typedef struct { GLuint id; int width, height; int translucent; } NativeTextureInfo;
static NativeQueuedDraw* transparent_queue;
static int transparent_count, transparent_capacity;
static unsigned long long transparent_sequence;
static NativeTextureInfo* native_textures;
static int native_texture_count, native_texture_capacity;
static float current_texture_width = 1.0f, current_texture_height = 1.0f;
static int current_texture_function, current_texture_alpha = 1;

static GLuint framebuffer;
static GLuint render_texture, render_texture_fbo;   /* copia reducida de la pantalla usada como textura */
static GLuint render_copy_fbo;                     /* FBO reutilizable para copias GPU -> texturas dinamicas */
static int render_texture_scale = -1;
static GLuint color_target;
static GLuint depth_target;
static GLuint mask_target, mask_framebuffer;   /* contexto 2 de la GS: mascara de sombras, comparte la profundidad */
enum { TARGET_SCREEN = 0, TARGET_MASK = 1 };
static int active_target = TARGET_SCREEN;
static GLuint vertex_array;
static GLuint vertex_buffer;
static GLuint program;
static GLint u_target, u_projection, u_aspect, u_offset, u_near, u_far;
static GLint u_textured, u_texture, u_fog_enabled, u_fog_color, u_alpha_test, u_alpha_ref;
static GLint u_uv_clamp, u_uv_clamp_on, u_ui_premul;
static GLint u_z_int, u_zbuf, u_screen_space, u_texture_size, u_texture_function, u_texture_alpha, u_texture_perspective, u_alpha_pass;
static int output_width = 640;
static int output_height = 480;
static int render_width = 640;
static int render_height = 480;
static float projection_value = 1.0f;
static float aspect_w = 1.0f, aspect_h = 1.0f;
static float offset_x, offset_y;
extern int pcIniGetInt(const char* key, int def);
static float near_clip = 1.0f, far_clip = 65535.0f;
static float clear_color[4] = { 0, 0, 0, 1 };
static int global_fog_enabled;
static float global_fog_color[3];
static int ready;
static GLuint current_texture;
static int depth_override_test = -1;
static int depth_override_write = -1;
static int burst_remaining, burst_index;   /* captura en rafaga (F8), ver pcRendererCaptureBurst */
static int burst_wait, burst_every = 1;    /* INI burst_every: solo se guarda/loguea 1 de cada N frames de la rafaga */
static int burst_ot_only = 0;              /* INI burst_ot_only=1: la rafaga solo vuelca el OT (no los draws inmediatos): log ~10 veces menor */
static int burst_log_frames = 2;           /* INI burst_log_frames (defecto 2, max 240): cuantos frames de la rafaga vuelcan el detalle al log */

/* diagnostico para codigo del juego: hay una rafaga F8 en sus dos primeros frames */
/* ---- Sonda de pixel (diagnostico, solo con INI probe_x/probe_y y durante una rafaga con detalle) --------------------------------
 * Para identificar que dibujos se pelean por un pixel concreto (empates de profundidad, orden del OT). Con la sonda activa se desactiva
 * la agrupacion de draws (un draw GL por primitiva) y, tras cada uno, se lee el color y la profundidad del pixel; solo se escribe al
 * log cuando alguno cambia. Un dibujo que cubre el pixel pero falla el test de profundidad no deja linea: se deduce por ausencia.
 * Las coordenadas son las del juego (640x480, origen arriba a la izquierda). */
static int probe_x = -1, probe_y = -1;     /* INI probe_x / probe_y (defecto -1 = sonda apagada) */
static int probe_in_ot;                    /* 1 mientras se vuelca la cola de transparencias (para distinguir inmediato de OT) */
static unsigned probe_draw_seq;            /* contador de draws sondeados dentro del frame de la rafaga */
static int probe_frame = -1;               /* frame de la rafaga al que pertenece probe_draw_seq */
static float probe_last_rgba[4];
static float probe_last_depth;
static int probe_have_last;
/* INI probe_win=N (0..6, defecto 0): en vez de UN pixel se sondea un bloque de (2N+1)x(2N+1) PIXELES DE RENDER (no del juego: el buffer
 * de render es mas grande que 640x480, p. ej. 768x672) centrado en el de probe_x/probe_y. Sirve para encontrar el pixel exacto de una
 * linea de 1 px cuando la conversion juego->render deja la sonda una fila o columna al lado. Cada linea del log lleva dx/dy (dy positivo =
 * hacia abajo en pantalla). Con 0 el formato y el comportamiento son los de siempre. */
static int probe_win;
static float probe_last_blk[13 * 13][4];
static float probe_last_blk_depth[13 * 13];
static int probe_have_blk;

/* ---- tall_quad_bias: desempate explicito de las barras de la celda (sala rm_0000, escena inicial) -------------------------------
 * Medido con la sonda de pixel (log 1115cd19): una barra vertical y un travesaño se cruzan en un punto donde sus planos de Z coinciden con
 * 0.002-0.006 Z16 de diferencia (paso del buffer de 24 bits = 0.0039), con signo que cambia con el vaiven de la camara; la GPU acierta el signo
 * en 2 de 7 frames (su Z se desvia hasta ~5 pasos del valor exacto). El orden correcto (usuario) es la barra por delante. Arreglo determinista:
 * los cuadros altos y estrechos del modo 3 (barras/columnas: mas de 1000 px de GS de alto y menos de 150 de ancho) se acercan a la camara
 * tall_quad_bias centesimas de Z16 (un cambio de Q de bias/131085, del orden de 1e-5 unidades de mundo), mas que el ruido medido y mucho menos que
 * cualquier separacion real (la lampara de 3130 tiene 0.04 Z16). INI tall_quad_bias=N (defecto 0 = apagado; propuesta 8 = 0.08 Z16). */
static int tall_quad_bias;

/* ---- depth_exact: profundidad del modo 3 sin pasar por la posicion de clip -------------------------------------------------------
 * Hoy el vertice mete la profundidad en gl_Position.z como depth*w y la GPU la divide, la interpola y la convierte; la sonda midio hasta
 * ~5 pasos de 24 bits de desviacion respecto al plano exacto en las barras de la celda (la diferencia real entre las dos piezas es de
 * 0.002 a 0.006 pasos de Z16). Con depth_exact=1 el vertice tambien manda la profundidad como varying `noperspective` (afin en pantalla,
 * igual que el Z de la GS) y el fragmento la escribe tal cual en gl_FragDepth, sin pasar por gl_FragCoord.z. La cuantizacion de z_quant
 * (si esta activa) se aplica igual. Solo afecta al modo 3. INI depth_exact=1 (defecto 0). */
static int depth_exact;

/* ---- z_quant_bits: ancho de la cuantizacion de z_quant=1 ---------------------------------------------------------------------------
 * 16 = Z16 de la GS (defecto, comportamiento de siempre). Un paso de Z16 son 256 pasos de un buffer de 24 bits. Con mas bits el escalon
 * se estrecha: dos piezas casi coplanares (<~1 paso de 24 bits) siguen empatando, y un cuadro duplicado que queda 4e-6 detras (~67 pasos
 * de 24 bits; linea clara de la rejilla del submarino) deja de empatar. 24 equivale a z_quant=0. INI z_quant_bits=16..24. */
static int z_quant_bits = 16;

/* ---- dup_quad_bias: cuadro duplicado que gana un empate de Z16 y deja una linea clara (cubierta del submarino) ---------------
 * Dos cuadros opacos de la misma textura con dos vertices identicos y los otros dos a pocos pixeles (el juego pinta el mismo borde dos
 * veces, uno oscuro y otro claro). Con z_quant=1 los dos se redondean al mismo Z16, empatan y gana el dibujado despues: una linea
 * de 1 px mucho mas clara. Con profundidad exacta el segundo queda ~4e-6 detras y no pinta (sonda, 8 de 49 pixeles, 0 con z_quant=0).
 * Aqui el SEGUNDO cuadro se aleja dup_quad_bias centesimas de Z16 para que pierda el empate. El resto del mundo no cambia.
 * INI dup_quad_bias=N (defecto 0 = apagado; propuesta 150 = 1.5 Z16, algo mas que un paso de cuantizacion). */
#define DUP_RING 16
static int dup_quad_bias, dup_logged;
static struct { unsigned tex; float x[4], y[4], q[4]; } dup_ring[DUP_RING];
static int dup_ring_n, dup_ring_head;
static unsigned tall_quad_logged;
static unsigned long long ot_texture_hash(GLuint id);   /* definida mas abajo (volcado de la rafaga F8) */

int pcRendererBurstDiag(void) { return burst_remaining > 0 && burst_index < burst_log_frames && burst_wait == 0; }

/* Prueba de alfa por fragmento de la pasada del OT en curso (TEST_1 de Ps2ZbuffOffI / Ps2ZbuffOff2):
 *   ALPHA_PASS_ALL          sin filtro
 *   ALPHA_PASS_OPAQUE       ATST=GEQUAL AREF=128 AFAIL=KEEP: solo fragmentos con alfa >= 128 (1.0), escriben Z
 *   ALPHA_PASS_TRANSLUCENT  ATST=LESS   AREF=128 AFAIL=KEEP: solo fragmentos con alfa <  128, con ZMSK=1 (no escriben Z) */
enum { ALPHA_PASS_ALL = 0, ALPHA_PASS_OPAQUE = 1, ALPHA_PASS_TRANSLUCENT = 2 };
static int alpha_pass = ALPHA_PASS_ALL;
static int ot_writes_depth;   /* durante el vaciado del OT los primitivos con ABE escriben Z (ZMSK=0) si la pasada lo indica */
static GsBlend gs_blend = { GL_FUNC_ADD, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, 1.0f };    /* ALPHA_1 */
static GsBlend gs_blend2 = { GL_FUNC_ADD, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, 1.0f };   /* ALPHA_2 */
static int scissor_enabled;
static int scissor_rect[4];
static unsigned long long frame_number;

uint64_t pcRendererFrameNumber(void) { return (uint64_t)frame_number; }
static void flush_pending_deletes(void);
static unsigned stat_immediate, stat_queued, stat_vertices, stat_screen_space;
static int debug_magenta = -1;

/* CLAUDE-NOTE[N5][CORREGIDO]: vertex shader con problemas de clipping.
 *  - max(z, 0.00001) MUEVE los vertices con z<=0 en vez de recortarlos: un triangulo que cruza el plano de la
 *    camara cambia de forma. El recorte original (ScissorTriangle de la VU1) tampoco se ejecuta en la ruta nativa.
 *  - Correcto: no dividir aqui. clip.xy = (x*proj*aspect)*2/target + (offset*2/target - 1)*z ; clip.z lineal en z ;
 *    clip.w = z. La GPU recorta contra near/far sola.
 * CLAUDE-NOTE[N12]: la formula de proyeccion en si SI coincide con la de la VU1 (x*proj/z*aspect + offset). */
static const char* vertex_shader =
    "#version 330 core\n"
    "layout(location=0) in vec3 aViewPosition;\n"
    "layout(location=1) in vec4 aColor;\n"
    "layout(location=2) in vec2 aTexCoord;\n"
    "layout(location=3) in float aFog;\n"
    "layout(location=4) in float aQ;\n"
    "uniform vec2 uTarget; uniform float uProjection; uniform vec2 uAspect; uniform vec2 uOffset;\n"
    "uniform float uNear; uniform float uFar; uniform int uScreenSpace; uniform vec2 uZbuf; uniform vec2 uTextureSize; uniform int uModelPrecise; uniform int uZInt;\n"
    /* La GS interpola color y niebla linealmente en pantalla (sin correccion de perspectiva); solo ST lleva Q */
    "noperspective out vec4 vColor; out vec2 vTexCoord; noperspective out float vFog; out float vQ; noperspective out float vDepth;\n"
    "void main(){ vDepth=0.0;\n"
    /* uScreenSpace==3: vertices CRUDOS de la VU1. Mismas operaciones, en el mismo orden, que pcSubmitStrip3D en la CPU
     * (ruta CPU de los sprites): XYZ2 es punto fijo 12.4 (FTOI4 trunca a 1/16 de pixel), el Z de la GS es entero de 16 bits afin
     * en Q (FTOI0 trunca), color y niebla se saturan a 0..255 y se truncan (FTOI0), y S/Q se pasa a texels. */
    "  if(uScreenSpace==3){\n"
    "    float q=aQ; if(q>-1e-9&&q<1e-9)q=1e-9;\n"
    "    float sz=-uZbuf.x+q*-uZbuf.y;\n"
    "    float zc=(uModelPrecise!=0&&uZInt==0)?clamp(sz,0.0,65534.0):floor(clamp(sz,0.0,65534.0));\n"
    "    float depth=clamp(1.0-zc/65535.0,0.0,1.0); vDepth=depth;\n"
    "    vec2 p=((uModelPrecise!=0)?aViewPosition.xy:floor(aViewPosition.xy*16.0)/16.0)-vec2(1728.0,1808.0);\n"
    "    vec4 c=floor(clamp(aColor,0.0,255.0));\n"
    "    vColor=vec4(c.rgb/255.0,min(c.a/128.0,1.0));\n"
    "    vTexCoord=aTexCoord/q*uTextureSize; vFog=floor(clamp(aFog,0.0,255.0))/255.0; vQ=q;\n"
    "    float w=1.0/q; vec2 n=vec2(p.x/uTarget.x*2.0-1.0, 1.0-p.y/uTarget.y*2.0);\n"
    "    gl_Position=vec4(n*w,(depth*2.0-1.0)*w,w); return; }\n"
    /* uScreenSpace==4: registros crudos del empaquetador del EE (pcSubmitPrepared3D). Misma conversion que su ruta CPU: XY = (int)(X*16)/16
     * (FTOI4 trunca hacia cero), Z de la GS = (int)(sz*16)/16 con sz = -a - b*Q entre 0 y 65534, color y niebla FTOI0 saturados, S,T en
     * texels. A diferencia del 3, la posicion NO es homogenea (w=1): la GS interpola Z en pantalla y la division S/Q va en el fragmento. */
    "  if(uScreenSpace==4){\n"
    "    float sz=clamp(-uZbuf.x+aQ*-uZbuf.y,0.0,65534.0);\n"
    "    float gz=(uModelPrecise!=0)?sz:trunc(sz*16.0)/16.0;\n"
    "    float depth=clamp(1.0-gz/65535.0,0.0,1.0);\n"
    "    vec2 p=((uModelPrecise!=0)?aViewPosition.xy:trunc(aViewPosition.xy*16.0)/16.0)-vec2(1728.0,1808.0);\n"
    "    vec4 c=floor(clamp(aColor,0.0,255.0));\n"
    "    vColor=vec4(clamp(c.rgb/255.0,0.0,1.0),clamp(c.a/128.0,0.0,1.0));\n"
    "    vTexCoord=aTexCoord*uTextureSize; vFog=floor(clamp(aFog,0.0,255.0))/255.0; vQ=aQ;\n"
    "    gl_Position=vec4(p.x/uTarget.x*2.0-1.0, 1.0-p.y/uTarget.y*2.0, depth*2.0-1.0, 1.0); return; }\n"
    "  vColor=aColor; vTexCoord=aTexCoord; vFog=aFog; vQ=aQ;\n"
    /* uScreenSpace==2 (modelos 3D): x,y en pixeles, z = profundidad GS sin recortar, q = 1/w. Coordenadas homogeneas
     * (x*w, y*w, z*w, w): la GPU recorta contra cercano/lejano y los lados sin generar poligonos de scissor, y UV, Z y
     * color salen como los de la GS. w>0 al frente (q>0), un vertice con q<=0 queda detras de la camara. */
    "  if(uScreenSpace==2){ float w=1.0/aQ; vec2 n=vec2(aViewPosition.x/uTarget.x*2.0-1.0, 1.0-aViewPosition.y/uTarget.y*2.0);\n"
    "    gl_Position=vec4(n*w,(aViewPosition.z*2.0-1.0)*w,w); return; }\n"
    "  if(uScreenSpace!=0){ vec2 n=vec2(aViewPosition.x/uTarget.x*2.0-1.0, 1.0-aViewPosition.y/uTarget.y*2.0);\n"
    "    gl_Position=vec4(n,aViewPosition.z*2.0-1.0,1.0); return; }\n"
    "  float z=aViewPosition.z;\n"
    "  vec2 sp=vec2(aViewPosition.x*uProjection*uAspect.x, aViewPosition.y*uProjection*uAspect.y);\n"
    "  float cx=sp.x*2.0/uTarget.x + (uOffset.x*2.0/uTarget.x-1.0)*z;\n"
    "  float cy=z*(1.0-uOffset.y*2.0/uTarget.y) - sp.y*2.0/uTarget.y;\n"
    "  float k=uFar/(uFar-uNear);\n"
    "  float cz=2.0*(k*z-k*uNear)-z;\n"
    "  gl_Position=vec4(cx,cy,cz,z);\n"
    "}\n";

static const char* fragment_shader =
    "#version 330 core\n"
    "noperspective in vec4 vColor; in vec2 vTexCoord; noperspective in float vFog; in float vQ; noperspective in float vDepth;\n"
    "uniform sampler2D uTexture; uniform int uTextured; uniform int uFogEnabled;\n"
    "uniform vec4 uUvClamp; uniform int uUvClampOn, uUiPremul;\n"
    "uniform vec3 uFogColor; uniform int uAlphaTest; uniform float uAlphaRef; uniform vec2 uTextureSize; uniform int uTextureFunction, uTextureAlpha, uTexturePerspective, uScreenSpace, uAlphaPass, uGsIntMod, uGsIntFog, uZFloat, uZQuant, uDepthExact; uniform float uZQuantScale;\n"
    "out vec4 oColor;\n"
    "void main(){ vec4 c=vColor; if(uTextured!=0){ vec2 uv=vTexCoord; if(uScreenSpace!=0 && uTexturePerspective!=0)uv/=max(vQ,0.000001); if(uUvClampOn!=0)uv=clamp(uv,uUvClamp.xy,uUvClamp.zw); vec4 t;\n"
    /* Filtro bilineal premultiplicado (piezas 2D con ui_premul): GL mezcla RGB y alfa por separado, asi que junto a un texel alfa 0 con RGB negro
     * una linea clara se oscurece como (1-t)^2 en vez de (1-t) y sale un halo al ampliar. Ponderando el color por el alfa de cada texel el borde
     * queda como en un emulador DC/GC; en el centro de un texel (1x) el resultado es identico al de texture(). */
    "    if(uUiPremul!=0 && uTextureAlpha!=0){ vec2 rs=vec2(textureSize(uTexture,0)); uv*=rs/uTextureSize; vec2 tp=uv-vec2(0.5); vec2 f=fract(tp); ivec2 i0=ivec2(floor(tp)); ivec2 ts=ivec2(rs)-ivec2(1);\n"
    "      vec4 a=texelFetch(uTexture,clamp(i0,ivec2(0),ts),0); vec4 b=texelFetch(uTexture,clamp(i0+ivec2(1,0),ivec2(0),ts),0);\n"
    "      vec4 d=texelFetch(uTexture,clamp(i0+ivec2(0,1),ivec2(0),ts),0); vec4 e=texelFetch(uTexture,clamp(i0+ivec2(1,1),ivec2(0),ts),0);\n"
    "      float wa=(1.0-f.x)*(1.0-f.y), wb=f.x*(1.0-f.y), wd=(1.0-f.x)*f.y, we=f.x*f.y;\n"
    "      float al=wa*a.a+wb*b.a+wd*d.a+we*e.a; vec3 pm=wa*a.a*a.rgb+wb*b.a*b.rgb+wd*d.a*d.rgb+we*e.a*e.rgb;\n"
    "      t.a=al; t.rgb=al>0.00001 ? pm/al : wa*a.rgb+wb*b.rgb+wd*d.rgb+we*e.rgb;\n"
    /* modo 2: la mascara (alfa) NO se filtra, se toma del texel mas cercano (borde duro como la GS/DC); el color sigue ponderado por alfa */
    "      if(uUiPremul==2) t.a=texelFetch(uTexture,clamp(ivec2(floor(uv)),ivec2(0),ts),0).a; }\n"
    "    else t=texture(uTexture,uv/uTextureSize);\n"
    /* MODULATE de la GS en enteros: Cs = min((Ct*Cv) >> 7, 255), con Ct y Cv de 8 bits */
    "    if(uTextureFunction==0){ c.rgb=(uGsIntMod!=0)?min(floor(floor(t.rgb*255.0+0.001)*floor(c.rgb*255.0+0.001)/128.0),vec3(255.0))/255.0:t.rgb*c.rgb*1.9921875; if(uTextureAlpha!=0)c.a=t.a*c.a; }\n"
    "    else if(uTextureFunction==1){ c.rgb=t.rgb; if(uTextureAlpha!=0)c.a=t.a; }\n"
    "    else if(uTextureFunction==2){ c.rgb=clamp(t.rgb*c.rgb*1.9921875+vec3(c.a*0.5019608),0.0,1.0); if(uTextureAlpha!=0)c.a=clamp(t.a+c.a,0.0,1.0); }\n"
    "    else if(uTextureFunction==3){ c.rgb=clamp(t.rgb*c.rgb*1.9921875+vec3(c.a*0.5019608),0.0,1.0); if(uTextureAlpha!=0)c.a=t.a; }\n"
    "    else { c=t; } }\n"
    "  if(uAlphaTest!=0 && c.a<uAlphaRef)discard;\n"
    "  if(uAlphaPass==1 && c.a<0.99609375)discard;\n"   /* alfa entero >= 128 (con medio escalon de margen) */
    "  if(uAlphaPass==2 && c.a>=0.99609375)discard;\n"
    /* Niebla de la GS en enteros: C = (F*Cs + (255-F)*FOGCOL) >> 8 con Cs, F y FOGCOL de 8 bits (Cs ya saturado). Es 255/256 de la
     * mezcla "real" con truncado: F=0 da floor(255*FOGCOL/256) = FOGCOL-1 (la GS pinta (17,17,27) con FOGCOL (18,18,28)) y hasta con
     * F=255 resta 1. En escenas oscuras ese escalon se ve como brillo/negros distintos y como siluetas de lo totalmente nublado. */
    "  if(uFogEnabled!=0){ if(uGsIntFog!=0){ vec3 cs=clamp(floor(c.rgb*255.0+0.001),0.0,255.0); float F=floor(clamp(vFog,0.0,1.0)*255.0+0.001); vec3 fc=floor(uFogColor*255.0+0.001);\n"
    "      c.rgb=floor((F*cs+(255.0-F)*fc)/256.0)/255.0; }\n"
    "    else c.rgb=mix(uFogColor,clamp(c.rgb,0.0,1.0),clamp(vFog,0.0,1.0)); }\n"
    "  oColor=c;\n"
    /* El Z-buffer de la GS es PSMZ16 (ZBUF_1 = PSMCT16S/Z16): el Z interpolado se guarda entero de 16 bits (sz = 0..65535). Dos
     * superficies casi coplanares dan el MISMO Z y gana la dibujada despues (ZTST=GEQUAL). Con la profundidad de 24 bits de GL
     * se peleaban (z-fighting); se reproduce la cuantizacion de la GS. */
    "  float zs=1.0-((uDepthExact!=0 && uScreenSpace==3)?vDepth:gl_FragCoord.z); if(uZQuant!=0)zs=floor(zs*uZQuantScale+0.01)/uZQuantScale; gl_FragDepth=(uZFloat!=0)?zs:1.0-zs; }\n";

/* INI model_precise=1 (opt-in): modelos 3D (modos 3 y 4) con XY y Z de vertice SIN redondeo de la GS (12.4 / entero). Causa raiz medida del
 * z-fighting de piezas coplanares (lampara sala 3130): el Z se calcula en la posicion exacta pero el vertice se coloca en la posicion
 * redondeada a 1/16 px, y con ~6 Z16 de pendiente por pixel el plano de cada triangulo se inclina +-0.1-0.2 Z16 distinto => capas
 * coplanares se cruzan. Ver coord/PLAN_ZFIGHT.md. */
static int model_precise;
/* INI line_quads=1 (opt-in): las lineas 2D (grid del mapa, marcos, calibradores) se dibujan como un rectangulo de 1 pixel de juego de ancho
 * (640x480) en vez de GL_LINES. GL_LINES mide siempre 1 pixel del buffer: a escala de render N la linea queda N veces mas fina y
 * se ve tenue (el grid del mapa). La Dreamcast no tiene primitiva de linea (PowerVR dibuja triangulos/quads), asi que su linea
 * escala con la resolucion; el rectangulo reproduce eso y es identico en cualquier GPU/API (el ancho de linea >1 no esta
 * garantizado en OpenGL core, no existe en D3D/Metal y en Vulkan es opcional). */
static int line_quads;
/* INI gs_int_mod / gs_int_fog (defecto 0 desde la 0.9.243 = coma flotante, como antes de la 0.9.131; 1 = aritmetica entera de la GS):
 * MODULATE (Ct*Cv >> 7) y niebla ((F*Cs + (255-F)*FOGCOL) >> 8). Uniformes de ejecucion, no #define (ver model_precise). */
static int gs_int_mod = 0, gs_int_fog = 0;
/* perf_log: contadores por frame (se leen y ponen a 0 con pcRendererPerfTake) */
static unsigned perf_tex_uploads, perf_tex_kb, perf_draw_calls;
/* INI z_float=1 (opt-in): buffer de profundidad float32 INVERTIDO (cercano = mayor, GL_GEQUAL, borrado a 0). Los lejanos quedan cerca de 0, donde
 * el float tiene mas precision. INI z_quant (defecto 1): 1 = se mantiene la cuantizacion Z16 de la GS (empates -> gana el dibujado despues);
 * 0 = Z sin cuantizar (como la PVR de Dreamcast). Todo por uniformes de ejecucion (los #define de shader hicieron desaparecer las texturas).
 * Historial: probado antes de model_precise: z_quant=0 quitaba los puntos blancos de los bordes pero exponia el ruido de vertices (z-fight);
 * ver rama zfight-experimentos y coord/PLAN_ZFIGHT.md. */
static int z_float = 0, z_quant = 1;

static GLuint compile_shader(GLenum type, const char* source)
{
    GLuint shader = glCreateShader(type);
    GLint ok = 0;
    GLchar log[2048];
    GLsizei length = 0;

    if (!shader) return 0;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(shader, (GLsizei)sizeof(log), &length, log);
        pcLog("native renderer: shader compilation failed: %.*s", (int)length, log);
        return 0;
    }
    return shader;
}

static GLuint create_program(void)
{
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vertex_shader);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fragment_shader);
    GLuint p;
    GLint ok = 0;
    GLchar log[2048];
    GLsizei length = 0;

    if (!vs || !fs) return 0;
    p = glCreateProgram();
    if (!p) return 0;
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "aViewPosition");
    glBindAttribLocation(p, 1, "aColor");
    glBindAttribLocation(p, 2, "aTexCoord");
    glBindAttribLocation(p, 3, "aFog");
    glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        glGetProgramInfoLog(p, (GLsizei)sizeof(log), &length, log);
        pcLog("native renderer: program link failed: %.*s", (int)length, log);
        return 0;
    }
    return p;
}

/* Sombra del estado GL que apply_state fija en cada draw. En escenas de ~550 tiras por frame, 15-20 llamadas GL por tira
 * (FBO, viewport, profundidad, mezcla, culling, scissor, programa) eran la mayor parte del coste de envio, y casi todas
 * repetian el valor anterior. Solo se emite lo que cambia. Cualquier funcion que toque ese estado fuera de apply_state
 * (limpiar, sombras, copias, lectura, desenfoque, presentar...) invalida la sombra al entrar y al salir. */
typedef struct {
    int valid;
    GLuint fbo, program;
    int vw, vh;
    int depth_test, depth_mask, blend, cull, scissor;
    int zq;
    int premult;
    GLenum eq, src, dst;
    float fix;
    int sc[4];
} GlShadow;
static GlShadow gls;
static GLint loc_zquant = -1;   /* uniforme uZQuant: por dibujo, un depth_push < 0 pide profundidad exacta para ese dibujo (cnk_back_exact) */
static void gl_shadow_invalidate(void) { gls.valid = 0; }
static unsigned stat_batches;
static void batch_flush(void);   /* agrupacion de draws inmediatos, mas abajo */


/* INI color_buffer_bits=16 (opt-in, defecto 8): el buffer de color de la ESCENA se crea RGBA16F en vez de RGBA8, para que las capas acumulen sin
 * redondear a 8 bits. La salida a la ventana sigue siendo de 8 bits. Prueba para el banding de los pasillos oscuros. */
static int color_buffer_bits = 8;
/* Presentacion final (ver present_post mas abajo): present_dither, present_dither_amp (%), present_ntsc, present_ntsc_pct (%). */
static int present_dither = 0, present_ntsc = 0;
static float present_dither_amp = 1.0f, present_ntsc_mix = 1.0f;
/* Rango RGB de salida (INI RGBRange, tambien con teclas si RGBRangedebug=1): 0 = sin cambio, 1 = expande 16..235 a 0..255, 2 = comprime 0..255 a 16..235.
 * Brillo, contraste y gamma (INI image_brightness -0.5..0.5, image_contrast 0..2, image_gamma 0.5..2; teclado numerico si image_adjustment_debug=1)
 * se aplican en el pase final de presentacion, nunca al framebuffer del juego ni a las capturas. De la rama experimental/RGB_Range. */
static int RGBRange = 0;
static float image_brightness = 0.0f, image_contrast = 1.0f, image_gamma = 1.0f;

static float read_ini_float(const char* key, float fallback)
{
    char text[64], *end;
    double value;
    if (!pcIniGet(key, text, sizeof(text))) return fallback;
    value = strtod(text, &end);
    if (end == text || value != value || value > 1e9 || value < -1e9) return fallback;
    return (float)value;
}

static float clamp_adjustment(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int image_adjustments_active(void)
{
    return fabsf(image_brightness) > 0.0001f || fabsf(image_contrast - 1.0f) > 0.0001f || fabsf(image_gamma - 1.0f) > 0.0001f;
}

static int post_needed(void)
{
    return present_dither || present_ntsc || RGBRange != 0 || image_adjustments_active();
}

static int create_targets(int width, int height)
{
    GLenum status;
    batch_flush();
    render_width = width;
    render_height = height;

    if (framebuffer) glDeleteFramebuffers(1, &framebuffer);
    if (mask_framebuffer) glDeleteFramebuffers(1, &mask_framebuffer);
    if (color_target) glDeleteTextures(1, &color_target);
    if (mask_target) glDeleteTextures(1, &mask_target);
    if (depth_target) glDeleteTextures(1, &depth_target);

    glGenTextures(1, &color_target);
    glBindTexture(GL_TEXTURE_2D, color_target);
    if (color_buffer_bits == 16) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &depth_target);
    glBindTexture(GL_TEXTURE_2D, depth_target);
    if (z_float) glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, width, height, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_target, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth_target, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pcLog("native renderer: framebuffer incomplete (0x%04x)", (unsigned int)status);
        if (color_buffer_bits == 16) {   /* la GPU no admite RGBA16F como destino: se reintenta con RGBA8 */
            color_buffer_bits = 8;
            pcLog("native renderer: color_buffer_bits=16 no disponible, se usa RGBA8");
            return create_targets(width, height);
        }
        return 0;
    }

    /* Mascara de sombras: mismo tamano que la escena y la MISMA textura de profundidad (ZBUF_2 = ZBUF_1 en la GS). */
    glGenTextures(1, &mask_target);
    glBindTexture(GL_TEXTURE_2D, mask_target);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &mask_framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, mask_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mask_target, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth_target, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        pcLog("native renderer: shadow mask framebuffer incomplete (0x%04x)", (unsigned int)status);
        return 0;
    }
    gl_shadow_invalidate();
    return 1;
}

int pcRendererInit(int width, int height)
{
    GLuint vs;
    if (ready) return 1;
    if (!pcGlLoad()) {
        pcPlatformFatal("The graphics driver does not expose the OpenGL 3.3 functions required by the native renderer.");
        return 0;
    }
    if (width < 1 || height < 1) return 0;

    output_width = width;
    output_height = height;
    offset_x = (float)width * 0.5f;
    offset_y = (float)height * 0.5f;

    present_dither = pcIniGetInt("present_dither", 1) != 0;
    present_dither_amp = (float)pcIniGetInt("present_dither_amp", 100) / 100.0f;
    present_ntsc = pcIniGetInt("present_ntsc", 0) != 0;
    present_ntsc_mix = (float)pcIniGetInt("present_ntsc_pct", 100) / 100.0f;
    if (present_ntsc_mix < 0.0f) present_ntsc_mix = 0.0f;
    if (present_ntsc_mix > 1.0f) present_ntsc_mix = 1.0f;
    RGBRange = pcIniGetInt("RGBRange", 0);
    if (RGBRange < 0 || RGBRange > 2) RGBRange = 0;
    image_brightness = clamp_adjustment(read_ini_float("image_brightness", 0.0f), -0.5f, 0.5f);
    image_contrast = clamp_adjustment(read_ini_float("image_contrast", 1.0f), 0.0f, 2.0f);
    image_gamma = clamp_adjustment(read_ini_float("image_gamma", 1.0f), 0.5f, 2.0f);
    if (RGBRange != 0 || image_adjustments_active())
        pcLog("native renderer: RGBRange=%d brillo=%.3f contraste=%.3f gamma=%.3f (pase final de presentacion)", RGBRange, image_brightness, image_contrast, image_gamma);
    if (present_dither) pcLog("native renderer: present_dither=1 amp=%.2f (Bayer 8x8)", present_dither_amp);
    if (present_ntsc) pcLog("native renderer: present_ntsc=1 mezcla=%.2f (prueba)", present_ntsc_mix);
    color_buffer_bits = (pcIniGetInt("color_buffer_bits", 16) == 16) ? 16 : 8;
    if (color_buffer_bits == 16) pcLog("native renderer: color_buffer_bits=16 (escena en RGBA16F)");
    model_precise = pcIniGetInt("model_precise", 0) != 0;
    burst_ot_only = pcIniGetInt("burst_ot_only", 0) != 0;
    burst_every = pcIniGetInt("burst_every", 1);
    if (burst_every < 1) burst_every = 1;
    if (burst_every > 120) burst_every = 120;
    burst_log_frames = pcIniGetInt("burst_log_frames", 2);
    if (burst_log_frames < 1) burst_log_frames = 1;
    if (burst_log_frames > 240) burst_log_frames = 240;
    tall_quad_bias = pcIniGetInt("tall_quad_bias", 0);
    if (tall_quad_bias < 0) tall_quad_bias = 0;
    if (tall_quad_bias > 1000) tall_quad_bias = 1000;
    z_quant_bits = pcIniGetInt("z_quant_bits", 16);
    if (z_quant_bits < 16) z_quant_bits = 16;
    if (z_quant_bits > 24) z_quant_bits = 24;
    if (z_quant_bits != 16) pcLog("native renderer: z_quant_bits=%d (escalon de %.0f pasos de 24 bits, Z16 = 256)", z_quant_bits, (double)(1u << (24 - z_quant_bits)));
    depth_exact = pcIniGetInt("depth_exact", 0) != 0;
    if (depth_exact) pcLog("native renderer: depth_exact=1 (profundidad del modo 3 por varying, sin gl_FragCoord.z)");
    dup_quad_bias = pcIniGetInt("dup_quad_bias", 0);
    if (dup_quad_bias < 0) dup_quad_bias = 0;
    if (dup_quad_bias > 1000) dup_quad_bias = 1000;
    if (dup_quad_bias) pcLog("native renderer: dup_quad_bias=%d (%.2f Z16 hacia atras para el segundo de dos cuadros casi iguales)", dup_quad_bias, dup_quad_bias / 100.0);
    if (tall_quad_bias) pcLog("native renderer: tall_quad_bias=%d (%.2f Z16 hacia la camara para barras altas del modo 3)", tall_quad_bias, tall_quad_bias / 100.0f);
    probe_x = pcIniGetInt("probe_x", -1);
    probe_y = pcIniGetInt("probe_y", -1);
    if (probe_x < 0 || probe_y < 0 || probe_x > 639 || probe_y > 479) probe_x = probe_y = -1;
    probe_win = pcIniGetInt("probe_win", 0);
    if (probe_win < 0) probe_win = 0;
    if (probe_win > 6) probe_win = 6;
    if (probe_x >= 0) pcLog("native renderer: sonda de pixel en (%d,%d) del juego (solo durante una rafaga con detalle), bloque %dx%d pixeles de render", probe_x, probe_y, 2 * probe_win + 1, 2 * probe_win + 1);
    pcLog("native renderer: model_precise=%d", model_precise);
    line_quads = pcIniGetInt("line_quads", 0) != 0;
    pcLog("native renderer: line_quads=%d", line_quads);
    program = create_program();
    z_float = pcIniGetInt("z_float", 0) != 0;
    z_quant = pcIniGetInt("z_quant", 1) != 0;
    pcLog("native renderer: z_float=%d z_quant=%d", z_float, z_quant);
    gs_int_mod = pcIniGetInt("gs_int_mod", 0) != 0;
    gs_int_fog = pcIniGetInt("gs_int_fog", 0) != 0;
    pcLog("native renderer: gs_int_mod=%d gs_int_fog=%d", gs_int_mod, gs_int_fog);
    if (program) {
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "uModelPrecise"), model_precise);
        glUniform1i(glGetUniformLocation(program, "uGsIntMod"), gs_int_mod);
        glUniform1i(glGetUniformLocation(program, "uGsIntFog"), gs_int_fog);
        glUniform1i(glGetUniformLocation(program, "uZFloat"), z_float);
        glUniform1i(glGetUniformLocation(program, "uZQuant"), z_quant);
        loc_zquant = glGetUniformLocation(program, "uZQuant");
        glUniform1i(glGetUniformLocation(program, "uDepthExact"), depth_exact);
        glUniform1f(glGetUniformLocation(program, "uZQuantScale"), (float)((1u << z_quant_bits) - 1u));
    }
    if (!program) return 0;

    u_target = glGetUniformLocation(program, "uTarget");
    u_projection = glGetUniformLocation(program, "uProjection");
    u_aspect = glGetUniformLocation(program, "uAspect");
    u_offset = glGetUniformLocation(program, "uOffset");
    u_near = glGetUniformLocation(program, "uNear");
    u_far = glGetUniformLocation(program, "uFar");
    u_textured = glGetUniformLocation(program, "uTextured");
    u_texture = glGetUniformLocation(program, "uTexture");
    u_fog_enabled = glGetUniformLocation(program, "uFogEnabled");
    u_fog_color = glGetUniformLocation(program, "uFogColor");
    u_alpha_test = glGetUniformLocation(program, "uAlphaTest");
    u_alpha_ref = glGetUniformLocation(program, "uAlphaRef");
    u_screen_space = glGetUniformLocation(program, "uScreenSpace");
    u_uv_clamp = glGetUniformLocation(program, "uUvClamp");
    u_uv_clamp_on = glGetUniformLocation(program, "uUvClampOn");
    u_ui_premul = glGetUniformLocation(program, "uUiPremul");
    u_zbuf = glGetUniformLocation(program, "uZbuf");
    u_z_int = glGetUniformLocation(program, "uZInt");
    u_texture_size = glGetUniformLocation(program, "uTextureSize");
    u_texture_function = glGetUniformLocation(program, "uTextureFunction");
    u_texture_alpha = glGetUniformLocation(program, "uTextureAlpha");
    u_texture_perspective = glGetUniformLocation(program, "uTexturePerspective");
    u_alpha_pass = glGetUniformLocation(program, "uAlphaPass");
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    glGenBuffers(1, &vertex_buffer);
    glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(STREAM_VERTICES * sizeof(NativeGpuVertex)), NULL, GL_STREAM_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(NativeGpuVertex), (void*)offsetof(NativeGpuVertex, x));
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(NativeGpuVertex), (void*)offsetof(NativeGpuVertex, r));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(NativeGpuVertex), (void*)offsetof(NativeGpuVertex, u));
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(NativeGpuVertex), (void*)offsetof(NativeGpuVertex, fog));
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(NativeGpuVertex), (void*)offsetof(NativeGpuVertex, q));
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glEnableVertexAttribArray(3);
    glEnableVertexAttribArray(4);
    glBindVertexArray(0);

    if (!create_targets(width, height)) return 0;
    ready = 1;
    pcLog("native renderer: OpenGL 3.3 initialized (%dx%d render target)", width, height);
    return 1;
}

/* CLAUDE-NOTE[N11]: no borra vertex_array, program ni las texturas de native_textures (fugas al cerrar/recrear). */
void pcRendererShutdown(void)
{
    batch_flush();
    if (!ready) return;
    glDeleteBuffers(1, &vertex_buffer);
    glDeleteVertexArrays(1, &vertex_array);
    if (render_texture_fbo) glDeleteFramebuffers(1, &render_texture_fbo);
    if (render_copy_fbo) glDeleteFramebuffers(1, &render_copy_fbo);
    render_copy_fbo = 0;
    if (render_texture) glDeleteTextures(1, &render_texture);
    render_texture = render_texture_fbo = 0;
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteFramebuffers(1, &mask_framebuffer);
    glDeleteTextures(1, &color_target);
    glDeleteTextures(1, &mask_target);
    glDeleteTextures(1, &depth_target);
    vertex_buffer = framebuffer = color_target = depth_target = mask_framebuffer = mask_target = 0;
    ready = 0;
}

/* CLAUDE-NOTE[N1]: para distinguir "no se dibuja nada" de "se dibuja negro", poner temporalmente clear_color a magenta
 * (1,0,1,1) aqui. Si la pantalla sale magenta el blit funciona y el problema esta en lo que se dibuja o en quien limpia
 * despues (ver N2). Tambien conviene contar draws por frame y hacer glGetError()/glReadPixels() en debug=1. */
/* ---- Tiempo de GPU de la escena (solo con debug=1 + profile_game=1) -------------------------------------------------------
 * GL_TIME_ELAPSED alrededor de todo lo que se dibuja en el frame (limpiar, tiras, OT, sombras; sin el presentado ni el desenfoque).
 * Los resultados se leen sin bloquear, unos frames despues (anillo de consultas), para no meter una parada de GPU que falsee la
 * medicion. Se reporta junto a vertices y draws del frame para separar tres costes: CPU por vertice (PROFILE strips3D), envio
 * (draws/lotes GL) y GPU (aqui). */
#define GPUQ_RING 6
static GLuint gpuq_id[GPUQ_RING];
static int gpuq_state[GPUQ_RING];           /* 0 libre, 1 en curso, 2 cerrada, esperando resultado */
static unsigned gpuq_verts[GPUQ_RING], gpuq_draws[GPUQ_RING], gpuq_batches[GPUQ_RING];
static int gpuq_head = -1, gpu_prof = -1;
/* Desglose por pasada: marcas GL_TIMESTAMP entre categorias. El intervalo entre dos marcas se atribuye a la categoria que estaba
 * activa al cerrarlo. TIME_ELAPSED solo da el total; ademas cuenta los huecos en que la GPU espera a la CPU, por eso se mide
 * tambien el tiempo de CPU que tarda la escena (begin..end) para compararlo con el de GPU. */
enum { GPUCAT_DIRECT, GPUCAT_OT, GPUCAT_SHADOW, GPUCAT_RTT, GPUCAT_RTT_CLEAR, GPUCAT_RTT_BLIT, GPUCAT_RTT_ALPHA, GPUCAT_COUNT };
#define GPUQ_TS_MAX 96
static GLuint gpuq_ts[GPUQ_RING][GPUQ_TS_MAX];
static unsigned char gpuq_ts_cat[GPUQ_RING][GPUQ_TS_MAX];
static int gpuq_ts_n[GPUQ_RING], gpu_cat_cur;
static double gpuq_cpu0[GPUQ_RING], gpuq_cpu_span[GPUQ_RING];
static double gpu_cat_ms[GPUCAT_COUNT], gpu_cat_ivl[GPUCAT_COUNT], gpu_cpu_span_sum, gpu_blit_cpu_ms;
static double emit_cpu_ms;      /* CPU dentro de emit_draw, mas abajo */
static unsigned emit_cpu_calls;
static double gpu_sum_ms, gpu_max_ms, gpu_sum_verts, gpu_sum_draws, gpu_sum_batches;
static unsigned gpu_frames;

static int gpu_perf_only;   /* perf_log=1 sin profile_game: se mide la GPU para perf_events.txt pero sin escribir las lineas PROFILE */
static unsigned gpuq_fid[GPUQ_RING], gpu_begin_count;
static double perf_gpu_hist[600];
static int perf_gpu_n;

static int gpu_profile_on(void)
{
    if (gpu_prof < 0) {
        gpu_perf_only = pcPerfOn() != 0 && pcGameProfileEnabled() == 0;
        gpu_prof = pcGameProfileEnabled() != 0 || pcPerfOn() != 0;
    }
    return gpu_prof;
}

static int perf_cmp_double(const void* a, const void* b)
{
    const double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

/* perf_log: tiempo de GPU de cada frame (GL_TIME_ELAPSED, leido unos frames despues): evento si pasa de 16 ms y resumen cada 600 frames */
static void perf_gpu_note(int slot, double ms)
{
    char detail[160];
    if (ms > 16.0) {
        snprintf(detail, sizeof(detail), "frame~%u cpu_scene=%.1f ms verts=%u draws=%u batches=%u", gpuq_fid[slot], gpuq_cpu_span[slot], gpuq_verts[slot], gpuq_draws[slot], gpuq_batches[slot]);
        pcPerfEvent("gpu_slow", ms, detail);
    }
    perf_gpu_hist[perf_gpu_n++] = ms;
    if (perf_gpu_n >= 600) {
        int k, over17 = 0, over25 = 0, over33 = 0;
        double mx = 0.0;
        for (k = 0; k < perf_gpu_n; k++) {
            if (perf_gpu_hist[k] > 16.7) over17++;
            if (perf_gpu_hist[k] > 25.0) over25++;
            if (perf_gpu_hist[k] > 33.3) over33++;
            if (perf_gpu_hist[k] > mx) mx = perf_gpu_hist[k];
        }
        qsort(perf_gpu_hist, (size_t)perf_gpu_n, sizeof(double), perf_cmp_double);
        snprintf(detail, sizeof(detail), "600 frames: p50=%.2f p95=%.2f p99=%.2f max=%.2f ms; >16.7ms: %d  >25ms: %d  >33.3ms: %d", perf_gpu_hist[perf_gpu_n / 2],
                 perf_gpu_hist[perf_gpu_n * 95 / 100], perf_gpu_hist[perf_gpu_n * 99 / 100], mx, over17, over25, over33);
        pcPerfEvent("gpu_stats", perf_gpu_hist[perf_gpu_n / 2], detail);
        perf_gpu_n = 0;
    }
}

static void gpu_timer_begin(void)
{
    int i, slot = -1;
    if (!gpu_profile_on()) return;
    if (gpuq_head >= 0 && gpuq_state[gpuq_head] == 1) return;   /* otro BeginFrame sin presentado: ya hay una consulta abierta */
    if (!gpuq_id[0]) glGenQueries(GPUQ_RING, gpuq_id);
    for (i = 0; i < GPUQ_RING; i++) if (gpuq_state[i] == 0) { slot = i; break; }
    if (slot < 0) { gpuq_head = -1; return; }    /* anillo lleno: este frame no se mide */
    if (!gpuq_ts[0][0]) glGenQueries(GPUQ_RING * GPUQ_TS_MAX, &gpuq_ts[0][0]);
    glBeginQuery(GL_TIME_ELAPSED, gpuq_id[slot]);
    gpuq_fid[slot] = ++gpu_begin_count;
    glQueryCounter(gpuq_ts[slot][0], GL_TIMESTAMP);
    gpuq_ts_n[slot] = 1;
    gpu_cat_cur = GPUCAT_DIRECT;
    gpuq_cpu0[slot] = pcGameProfileNowMs();
    gpuq_state[slot] = 1;
    gpuq_head = slot;
}

/* Cierra el intervalo de la categoria activa y activa 'next'. Vacia el lote antes: lo que se acumulo hasta aqui debe quedar
 * por delante de la marca en la cola de la GPU. */
static void gpu_mark(int next)
{
    if (!gpu_profile_on()) return;
    if (gpuq_head >= 0 && gpuq_state[gpuq_head] == 1 && gpuq_ts_n[gpuq_head] < GPUQ_TS_MAX) {
        int n = gpuq_ts_n[gpuq_head];
        batch_flush();
        glQueryCounter(gpuq_ts[gpuq_head][n], GL_TIMESTAMP);
        gpuq_ts_cat[gpuq_head][n] = (unsigned char)gpu_cat_cur;
        gpuq_ts_n[gpuq_head] = n + 1;
    }
    gpu_cat_cur = next;
}

static void gpu_timer_end(void)
{
    int i;
    if (!gpu_profile_on()) return;
    if (gpuq_head >= 0 && gpuq_state[gpuq_head] == 1) {
        gpu_mark(GPUCAT_DIRECT);   /* cierra el ultimo intervalo */
        gpuq_cpu_span[gpuq_head] = pcGameProfileNowMs() - gpuq_cpu0[gpuq_head];
        glEndQuery(GL_TIME_ELAPSED);
        gpuq_state[gpuq_head] = 2;
        gpuq_verts[gpuq_head] = stat_vertices; gpuq_draws[gpuq_head] = stat_immediate; gpuq_batches[gpuq_head] = stat_batches;
        gpuq_head = -1;
    }
    for (i = 0; i < GPUQ_RING; i++) {
        GLint ready_flag = 0;
        if (gpuq_state[i] != 2) continue;
        glGetQueryObjectiv(gpuq_id[i], GL_QUERY_RESULT_AVAILABLE, &ready_flag);
        if (!ready_flag) continue;
        {
            uint64_t ns = 0;
            double ms;
            glGetQueryObjectui64v(gpuq_id[i], GL_QUERY_RESULT, &ns);
            ms = (double)ns / 1.0e6;
            if (pcPerfOn()) perf_gpu_note(i, ms);
            {
                int k;
                uint64_t prev = 0;
                for (k = 0; k < gpuq_ts_n[i]; k++) {
                    uint64_t t = 0;
                    glGetQueryObjectui64v(gpuq_ts[i][k], GL_QUERY_RESULT, &t);
                    if (k > 0) {
                        gpu_cat_ms[gpuq_ts_cat[i][k]] += (double)(t - prev) / 1.0e6;
                        gpu_cat_ivl[gpuq_ts_cat[i][k]] += 1.0;
                    }
                    prev = t;
                }
                gpu_cpu_span_sum += gpuq_cpu_span[i];
            }
            gpu_sum_ms += ms; if (ms > gpu_max_ms) gpu_max_ms = ms;
            gpu_sum_verts += gpuq_verts[i]; gpu_sum_draws += gpuq_draws[i]; gpu_sum_batches += gpuq_batches[i];
            gpu_frames++;
        }
        gpuq_state[i] = 0;
    }
    if (gpu_frames >= 120) {
        if (!gpu_perf_only) {
        pcLog("PROFILE gpu scene: %.3f ms avg / %.3f ms max over %u frames | per frame: %.0f vertices, %.0f draws, %.0f GL batches | %.1f ns/vertex",
              gpu_sum_ms / gpu_frames, gpu_max_ms, gpu_frames, gpu_sum_verts / gpu_frames, gpu_sum_draws / gpu_frames,
              gpu_sum_batches / gpu_frames, gpu_sum_verts > 0.0 ? gpu_sum_ms * 1.0e6 / gpu_sum_verts : 0.0);
        pcLog("PROFILE gpu passes (ms/frame de GPU): directo %.2f (%.1f tramos) | OT %.2f (%.1f) | sombras %.2f (%.1f) | copia a textura: preparar %.2f, limpiar %.2f, blit %.2f, alfa %.2f (%.1f copias) | CPU dentro de glBlitFramebuffer %.2f | CPU en draws GL %.2f ms (%.0f draws/frame) | CPU de la escena (begin..end) %.2f",
              gpu_cat_ms[GPUCAT_DIRECT] / gpu_frames, gpu_cat_ivl[GPUCAT_DIRECT] / gpu_frames,
              gpu_cat_ms[GPUCAT_OT] / gpu_frames, gpu_cat_ivl[GPUCAT_OT] / gpu_frames,
              gpu_cat_ms[GPUCAT_SHADOW] / gpu_frames, gpu_cat_ivl[GPUCAT_SHADOW] / gpu_frames,
              gpu_cat_ms[GPUCAT_RTT] / gpu_frames, gpu_cat_ms[GPUCAT_RTT_CLEAR] / gpu_frames, gpu_cat_ms[GPUCAT_RTT_BLIT] / gpu_frames,
              gpu_cat_ms[GPUCAT_RTT_ALPHA] / gpu_frames, gpu_cat_ivl[GPUCAT_RTT_ALPHA] / gpu_frames, gpu_blit_cpu_ms / gpu_frames, emit_cpu_ms / gpu_frames, (double)emit_cpu_calls / gpu_frames, gpu_cpu_span_sum / gpu_frames);
        }
        memset(gpu_cat_ms, 0, sizeof(gpu_cat_ms)); memset(gpu_cat_ivl, 0, sizeof(gpu_cat_ivl)); gpu_cpu_span_sum = 0.0; gpu_blit_cpu_ms = 0.0; emit_cpu_ms = 0.0; emit_cpu_calls = 0;
        gpu_sum_ms = gpu_max_ms = gpu_sum_verts = gpu_sum_draws = gpu_sum_batches = 0.0;
        gpu_frames = 0;
    }
}

void pcRendererBeginFrame(void)
{
    batch_flush();
    gl_shadow_invalidate();
    stream_cursor = 0;
    if (!ready) return;
    frame_number++;
    if (debug_magenta < 0) { const char* e = getenv("RECVX_CLEAR_DEBUG"); debug_magenta = (e && *e && *e != '0'); }
    if (pcLogDebug() && frame_number % 120 == 0) {
        /* A frame with 0 draws means the problem is before the renderer; >0 means it is in the renderer. */
        pcLog("native renderer: last frame draws=%u (GL batches=%u) (2D/screen-space=%u) vertices=%u queued_blend=%u",
              stat_immediate, stat_batches, stat_screen_space, stat_vertices, stat_queued);
    }
    if (pcLogDebug() && frame_number % 120 == 0 && alpha_histogram_used) {
        char line[ALPHA_HISTOGRAM * 28 + 1];
        int k, len = 0;
        line[0] = 0;
        for (k = 0; k < alpha_histogram_used; k++)
            len += snprintf(line + len, sizeof(line) - (size_t)len, "%llx x%u ", (unsigned long long)alpha_histogram[k].reg, alpha_histogram[k].count);
        pcLog("native renderer: ALPHA registers set in the last frame: %s", line);
    }
    alpha_histogram_used = 0;
    stat_immediate = stat_queued = stat_vertices = stat_screen_space = stat_batches = 0;
    flush_pending_deletes();
    active_target = TARGET_SCREEN;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, render_width, render_height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(z_float ? GL_GEQUAL : GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);   /* glClear respeta el scissor: un recorte de un draw anterior dejaria restos del frame previo */
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (debug_magenta) glClearColor(1.0f, 0.0f, 1.0f, 1.0f); /* RECVX_CLEAR_DEBUG=1: magenta = blit works, nothing drawn */
    else glClearColor(clear_color[0], clear_color[1], clear_color[2], clear_color[3]);
    glClearDepth(z_float ? 0.0 : 1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    gl_shadow_invalidate();
    gpu_timer_begin();
}

/* CLAUDE-FIX[N8/N10]: la GS usaba UN solo espacio Z (near 1, far 65535, ver CalcPs2ZbuffAB) para 3D y 2D. Aqui cada draw
 * usaba el near/far de su camara (2/20000, 10/1000...), asi que 3D y 2D no eran comparables. Todo usa ahora near=1, far=65535. */
#define GS_NEAR 1.0f
#define GS_FAR 65535.0f
float pcRendererDepthFromViewZ(float z)
{
    float depth;
    if (z <= GS_NEAR) return 0.0f;
    if (z >= GS_FAR) return 1.0f;
    depth = (GS_FAR / (GS_FAR - GS_NEAR)) -
            ((GS_FAR * GS_NEAR) / (GS_FAR - GS_NEAR)) / z;
    return depth < 0.0f ? 0.0f : depth > 1.0f ? 1.0f : depth;
}

float pcRendererDepthFromGsZ(float gs_z)
{
    float depth = 1.0f - gs_z / GS_FAR;
    return depth < 0.0f ? 0.0f : depth > 1.0f ? 1.0f : depth;
}

float pcRendererDepthFromReciprocalZ(float reciprocal_z)
{
    float depth;
    if (reciprocal_z <= 0.0f) return 1.0f;
    depth = (GS_FAR / (GS_FAR - GS_NEAR)) -
            ((GS_FAR * GS_NEAR) / (GS_FAR - GS_NEAR)) * reciprocal_z;
    return depth < 0.0f ? 0.0f : depth > 1.0f ? 1.0f : depth;
}

void pcRendererSetProjection(float projection, float aw, float ah,
                             float ox, float oy, float near_value, float far_value)
{
    static int projection_log_valid;
    static float logged_projection, logged_aspect_w, logged_aspect_h;
    static float logged_offset_x, logged_offset_y, logged_near, logged_far;
    batch_flush();

    projection_value = projection;
    aspect_w = aw;
    aspect_h = ah;

    /* Ninja/GS projection offsets are in the GS 4096x4096 coordinate space.
       The native renderer works in the game's 640x480 pixel space, just like
       the native 2D path (which subtracts 1728,1808 from its screen vertices). */
    offset_x = ox - 1728.0f;
    offset_y = oy - 1808.0f;
    near_clip = (near_value > 0.0f) ? near_value : 1.0f;
    far_clip = (far_value > near_clip) ? far_value : near_clip + 1.0f;

    if (!projection_log_valid ||
        fabsf(logged_projection - projection_value) > 0.001f ||
        fabsf(logged_aspect_w - aspect_w) > 0.001f ||
        fabsf(logged_aspect_h - aspect_h) > 0.001f ||
        fabsf(logged_offset_x - offset_x) > 0.5f ||
        fabsf(logged_offset_y - offset_y) > 0.5f ||
        fabsf(logged_near - near_clip) > 0.5f ||
        fabsf(logged_far - far_clip) > 0.5f) {
        pcLog("native projection: dist=%.3f aspect=(%.4f,%.4f) GS offset=(%.2f,%.2f) -> pixel offset=(%.2f,%.2f) clip=(%.2f,%.2f)",
              projection_value, aspect_w, aspect_h, ox, oy, offset_x, offset_y,
              near_clip, far_clip);
        logged_projection = projection_value;
        logged_aspect_w = aspect_w;
        logged_aspect_h = aspect_h;
        logged_offset_x = offset_x;
        logged_offset_y = offset_y;
        logged_near = near_clip;
        logged_far = far_clip;
        projection_log_valid = 1;
    }
}

void pcRendererSetRenderScale(float sx, float sy)
{
    int w = (int)(output_width * sx + 0.5f);
    int h = (int)(output_height * sy + 0.5f);
    batch_flush();
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (ready && (w != render_width || h != render_height)) {
        if (!create_targets(w, h)) pcPlatformFatal("The native renderer could not create its %dx%d render targets.", w, h);
    }
}

void pcRendererSetClearColor(float r, float g, float b, float a)
{
    clear_color[0] = r; clear_color[1] = g; clear_color[2] = b; clear_color[3] = a;
}

/* CLAUDE-NOTE[N2]: esta funcion limpia el FBO AL INSTANTE. Ps2ScreenClear()/Ps2DispScreenClear() la llaman, y en PS2 esos
 * clears se ejecutaban antes de que el OT diferido dibujara. Aqui el dibujo ya es inmediato, asi que un clear a mitad de
 * frame (p.ej. al final de StoreRenderTex / PS2_Render_Tex_Sub) borra todo lo dibujado antes: pantalla negra. */
void pcRendererClear(float r, float g, float b, float a, int clear_depth)
{
    GLbitfield mask = GL_COLOR_BUFFER_BIT;
    batch_flush();
    if (!ready) return;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, render_width, render_height);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(r, g, b, a);
    if (clear_depth) {
        glDepthMask(GL_TRUE);   /* glClear respeta la mascara de escritura de profundidad */
        glClearDepth(z_float ? 0.0 : 1.0);
        mask |= GL_DEPTH_BUFFER_BIT;
    }
    glClear(mask);
    gl_shadow_invalidate();
}

/* CLAUDE-NOTE[N10][PARCIAL]: override GLOBAL y persistente (Ps2ZbuffOff/Off2/On). Se queda "pegado" si nadie lo restaura. Debe ser
 * parte del estado de cada draw/pasada, no un global que pisa al estado del draw. */
void pcRendererSetDepthMode(int depth_test, int depth_write)
{
    batch_flush();
    depth_override_test = depth_test < 0 ? -1 : (depth_test != 0);
    depth_override_write = depth_write < 0 ? -1 : (depth_write != 0);
}


void pcRendererSetScissor(int enabled, int x, int y, int width, int height)
{
    batch_flush();
    scissor_enabled = enabled != 0;
    scissor_rect[0] = x; scissor_rect[1] = y; scissor_rect[2] = width; scissor_rect[3] = height;
}

void pcRendererSetGlobalFog(int enabled, float r, float g, float b)
{
    batch_flush();
    global_fog_enabled = enabled != 0;
    global_fog_color[0] = r; global_fog_color[1] = g; global_fog_color[2] = b;
}

/* Coeficiente de un termino de la ecuacion de la GS sobre Cs o Cd: coef = ka*C + kb. */
typedef struct { int ka, kb; } GsCoef;

/* Traduce un coeficiente a un factor de glBlendFunc. c: 0=As, 1=Ad, 2=FIX. Devuelve 1 si el coeficiente es negativo
 * (se resuelve con SUBTRACT/REVERSE_SUBTRACT). */
static int gs_coef_to_factor(GsCoef k, int c, GLenum* factor)
{
    GLenum plain = (c == 1) ? GL_DST_ALPHA : (c == 2) ? GL_CONSTANT_ALPHA : GL_SRC_ALPHA;
    GLenum inverse = (c == 1) ? GL_ONE_MINUS_DST_ALPHA : (c == 2) ? GL_ONE_MINUS_CONSTANT_ALPHA : GL_ONE_MINUS_SRC_ALPHA;
    if (k.ka == 0) { *factor = k.kb ? GL_ONE : GL_ZERO; return 0; }
    if (k.ka > 0) { *factor = k.kb ? GL_ONE : plain; return 0; }          /* C  (1+C se satura a 1) */
    if (k.kb) { *factor = inverse; return 0; }                           /* 1-C */
    *factor = plain; return 1;                                           /* -C  */
}

/* ALPHA = (A - B) * C / 128 + D con A,B,D en {Cs,Cd,0} y C en {As,Ad,FIX}. La suma de a lo mas dos terminos (uno por Cs y
 * otro por Cd) cabe en la mezcla fija de OpenGL: cada coeficiente es ka*C + kb con ka en {-1,0,1} y kb en {0,1}. El canal
 * alfa se escribe tal cual (la GS guarda As en el framebuffer; Ad lo lee de ahi). */
static void blend_decode(const PcBlendEquation* eq, GsBlend* out)
{
    int a = eq->a, b = eq->b, c = eq->c, d = eq->d;
    GsCoef cs, cd;
    int neg_s, neg_d;
    if (c > 2) c = 0;
    cs.ka = (a == 0) - (b == 0); cs.kb = (d == 0);
    cd.ka = (a == 1) - (b == 1); cd.kb = (d == 1);
    neg_s = gs_coef_to_factor(cs, c, &out->src);
    neg_d = gs_coef_to_factor(cd, c, &out->dst);
    out->equation = GL_FUNC_ADD;
    if (neg_d && !neg_s) out->equation = GL_FUNC_SUBTRACT;          /* Cs*f - Cd*g */
    else if (neg_s && !neg_d) out->equation = GL_FUNC_REVERSE_SUBTRACT; /* Cd*g - Cs*f */
    out->fix = (float)eq->fix / 128.0f;
}

void pcRendererSetBlend(const PcBlendEquation* eq)
{
    int i;
    const uint64_t reg = (uint64_t)eq->a | ((uint64_t)eq->b << 2) | ((uint64_t)eq->c << 4) | ((uint64_t)eq->d << 6) | ((uint64_t)eq->fix << 32);   /* clave del histograma de diagnostico */
    batch_flush();
    for (i = 0; i < alpha_histogram_used && alpha_histogram[i].reg != reg; i++);
    if (i == alpha_histogram_used && i < ALPHA_HISTOGRAM) { alpha_histogram[i].reg = reg; alpha_histogram[i].count = 0; alpha_histogram_used++; }
    if (i < ALPHA_HISTOGRAM) alpha_histogram[i].count++;
    blend_decode(eq, &gs_blend);
}
void pcRendererSetBlend2(const PcBlendEquation* eq) { batch_flush(); blend_decode(eq, &gs_blend2); }

/* CLAUDE-NOTE[N3][CORREGIDO]: apply_state() lee GLOBALES (projection_value, aspect, offset, near/far, global_fog_*,
 * blend_*_rgb/alpha, scissor_*, depth_override_*), no el estado del draw. Para los draws opacos da igual (se dibujan al
 * momento), pero las transparencias se encolan y se dibujan en pcRendererFlushTransparent() con el estado de ESE instante.
 * Cualquier cambio de camara/fog/blend/scissor entre el envio y el flush las estropea. Hay que guardar todo esto dentro
 * de NativeQueuedDraw.
 * CLAUDE-NOTE[N10][PARCIAL]: depth_override_* gana siempre sobre st->depth_*; Ps2ZbuffOn() lo deja en (1,1) y fuerza escritura de
 * profundidad tambien en transparentes y test de profundidad en 2D. */
/* Ultimos valores subidos al programa (ver apply_state). */
typedef struct {
    float target[2], projection, aspect[2], offset[2], fog_color[3], alpha_ref, texture_size[2], zbuf[2], uv_clamp[4];
    int ui_premul;
    int textured, fog_enabled, alpha_test, screen_space, texture_function, texture_alpha, texture_perspective, alpha_pass, uv_clamp_on, z_int;
} UniformCache;
static UniformCache uniform_cache;
static int uniform_cache_valid;

static void apply_state(const PcNativeDrawState* st)
{
    int sv;   /* la sombra es fiable en esta llamada */
    PcNativeDrawState d;
    sv = gls.valid;
    if (!st) {
        memset(&d, 0, sizeof(d));
        d.depth_test = 1;
        d.depth_write = 1;
        st = &d;
    }

    {
        const GLuint want_fbo = (active_target == TARGET_MASK) ? mask_framebuffer : framebuffer;
        if (!sv || gls.fbo != want_fbo) { glBindFramebuffer(GL_FRAMEBUFFER, want_fbo); gls.fbo = want_fbo; }
        if (!sv || gls.vw != render_width || gls.vh != render_height) {
            glViewport(0, 0, render_width, render_height);
            gls.vw = render_width; gls.vh = render_height;
        }
    }
    {
        /* La GS siempre hacia test de Z (ZTE=1, GEQUAL); Ps2ZbuffOn/Off solo cambian la MASCARA de escritura (ZMSK).
         * Los draws de pantalla sin depth (overlays propios) quedan sin test ni escritura. */
        int test, write;
        if (active_target == TARGET_MASK) { test = 1; write = 0; }          /* TEST_2: ZTE=1 GEQUAL, ZBUF_2.ZMSK=1 */
        else if (st->screen_space && !st->depth_test) { test = 0; write = 0; }
        /* Mapa (z_int): capas con Z casi igual, el orden lo da el dibujado. Aun con Z entero, el Z interpolado de dos primitivos
         * con el mismo valor difiere +-1 en el buffer de 24 bits segun su geometria: sin test ni escritura de Z no hay empates ruidosos. */
        else if (st->z_int) { test = 0; write = 0; }
        else {
            test = st->depth_test;
            write = st->depth_write;
            if (!st->screen_space && depth_override_test >= 0) test = depth_override_test;
            if (depth_override_write >= 0) write = depth_override_write;
            if (st->blend && !st->immediate && !ot_writes_depth) write = 0;
            if (alpha_pass == ALPHA_PASS_TRANSLUCENT) write = 0;   /* Ps2ZbuffOff2: ZBUF_1.ZMSK = 1 */
        }
        test = test != 0; write = write != 0;
        if (!sv || gls.depth_test != test) { if (test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); gls.depth_test = test; }
        if (!sv || gls.depth_mask != write) { glDepthMask(write ? GL_TRUE : GL_FALSE); gls.depth_mask = write; }
    }
    if (st->blend) {
        const GsBlend* b = (active_target == TARGET_MASK) ? &gs_blend2 : &gs_blend;
        const int pm = st->premultiplied_alpha != 0;
        const GLenum eq = pm ? GL_FUNC_ADD : b->equation;
        const GLenum src = pm ? GL_ONE : b->src;
        const GLenum dst = pm ? GL_ONE_MINUS_SRC_ALPHA : b->dst;
        if (!sv || !gls.blend) glEnable(GL_BLEND);
        if (!sv || !gls.blend || gls.fix != b->fix) glBlendColor(0.0f, 0.0f, 0.0f, b->fix);
        if (!sv || !gls.blend || gls.premult != pm || gls.eq != eq || gls.src != src || gls.dst != dst) {
            if (pm) {
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            } else {
                glBlendEquationSeparate(b->equation, GL_FUNC_ADD);
                glBlendFuncSeparate(b->src, b->dst, GL_ONE, GL_ZERO);   /* alfa: lo escribe la fuente, como la GS */
            }
        }
        gls.blend = 1; gls.fix = b->fix; gls.premult = pm; gls.eq = eq; gls.src = src; gls.dst = dst;
    } else {
        if (!sv || gls.blend) glDisable(GL_BLEND);
        gls.blend = 0;
    }
    {
        /* 0 = sin culling, 1 = descartar caras traseras (GL_BACK), 2 = descartar caras delanteras (GL_FRONT; el eje Y del juego esta invertido
         * respecto a GL, asi que segun el giro que use el modelo hace falta uno u otro). */
        const int cull = st->cull_backfaces;
        if (!sv || gls.cull != cull) {
            if (cull) { glEnable(GL_CULL_FACE); glCullFace(cull == 2 ? GL_FRONT : GL_BACK); } else glDisable(GL_CULL_FACE);
            gls.cull = cull;
        }
    }

    if (scissor_enabled) {
        int sx = (int)((float)scissor_rect[0] * (float)render_width / (float)output_width + 0.5f);
        int sy = (int)((float)scissor_rect[1] * (float)render_height / (float)output_height + 0.5f);
        int sw = (int)((float)scissor_rect[2] * (float)render_width / (float)output_width + 0.5f);
        int sh = (int)((float)scissor_rect[3] * (float)render_height / (float)output_height + 0.5f);
        const int sc[4] = { sx, render_height - sy - sh, sw, sh };
        if (!sv || !gls.scissor) glEnable(GL_SCISSOR_TEST);
        if (!sv || !gls.scissor || memcmp(gls.sc, sc, sizeof(sc)) != 0) {
            glScissor(sc[0], sc[1], sc[2], sc[3]);
            memcpy(gls.sc, sc, sizeof(sc));
        }
        gls.scissor = 1;
    } else {
        if (!sv || gls.scissor) glDisable(GL_SCISSOR_TEST);
        gls.scissor = 0;
    }

    if (!sv || gls.program != program) { glUseProgram(program); gls.program = program; }
    {
        /* cnk_back_exact: depth_push < 0 = este dibujo escribe la profundidad SIN cuantizar a Z16 (los demas, segun z_quant) */
        const int zq = z_quant && st->depth_push >= 0;
        if (loc_zquant >= 0 && (!sv || gls.zq != zq)) { glUniform1i(loc_zquant, zq); gls.zq = zq; }
    }
    gls.valid = 1;
    {
        /* Los uniformes pertenecen al programa: solo se suben los que cambian respecto al draw anterior
         * (en escenas de ~1000 draws por frame esto es lo que mas CPU consumia). */
        UniformCache n;
        memset(&n, 0, sizeof(n));
        n.target[0] = (float)output_width; n.target[1] = (float)output_height;
        n.projection = projection_value;
        n.aspect[0] = aspect_w; n.aspect[1] = aspect_h;
        n.offset[0] = offset_x; n.offset[1] = offset_y;
        n.textured = st->textured != 0;
        n.fog_enabled = global_fog_enabled && st->fog;   /* la GS solo aplica niebla con PRIM.FGE */
        memcpy(n.fog_color, global_fog_color, sizeof(n.fog_color));
        n.alpha_test = st->alpha_test != 0;
        n.alpha_ref = st->alpha_ref;
        n.screen_space = st->screen_space;   /* 0 espacio de vista, 1 pantalla, 2 pantalla homogenea (w = 1/q), 3 homogenea con vertices crudos */
        n.texture_size[0] = st->texture_width > 0.0f ? st->texture_width : 1.0f;
        n.texture_size[1] = st->texture_height > 0.0f ? st->texture_height : 1.0f;
        n.texture_function = st->texture_function;
        n.texture_alpha = st->texture_alpha != 0;
        n.texture_perspective = st->texture_perspective != 0;
        n.alpha_pass = alpha_pass;
        n.zbuf[0] = st->zbuff_a; n.zbuf[1] = st->zbuff_b;
        n.z_int = st->z_int != 0;
        n.uv_clamp_on = st->uv_clamp != 0;
        n.ui_premul = st->linear_filter != 0 ? st->ui_premul_filter : 0;
        if (n.uv_clamp_on) memcpy(n.uv_clamp, st->uv_clamp_rect, sizeof(n.uv_clamp));
#define UNIFORM_CHANGED(f) (!uniform_cache_valid || memcmp(&uniform_cache.f, &n.f, sizeof(n.f)) != 0)
        if (UNIFORM_CHANGED(target)) glUniform2f(u_target, n.target[0], n.target[1]);
        if (UNIFORM_CHANGED(projection)) glUniform1f(u_projection, n.projection);
        if (UNIFORM_CHANGED(aspect)) glUniform2f(u_aspect, n.aspect[0], n.aspect[1]);
        if (UNIFORM_CHANGED(offset)) glUniform2f(u_offset, n.offset[0], n.offset[1]);
        if (!uniform_cache_valid) {
            glUniform1f(u_near, GS_NEAR);
            glUniform1f(u_far, GS_FAR);
            glUniform1i(u_texture, 0);
        }
        if (UNIFORM_CHANGED(textured)) glUniform1i(u_textured, n.textured);
        if (UNIFORM_CHANGED(fog_enabled)) glUniform1i(u_fog_enabled, n.fog_enabled);
        if (UNIFORM_CHANGED(fog_color)) glUniform3f(u_fog_color, n.fog_color[0], n.fog_color[1], n.fog_color[2]);
        if (UNIFORM_CHANGED(alpha_test)) glUniform1i(u_alpha_test, n.alpha_test);
        if (UNIFORM_CHANGED(alpha_ref)) glUniform1f(u_alpha_ref, n.alpha_ref);
        if (UNIFORM_CHANGED(screen_space)) glUniform1i(u_screen_space, n.screen_space);
        if (UNIFORM_CHANGED(texture_size)) glUniform2f(u_texture_size, n.texture_size[0], n.texture_size[1]);
        if (UNIFORM_CHANGED(zbuf)) glUniform2f(u_zbuf, n.zbuf[0], n.zbuf[1]);
        if (UNIFORM_CHANGED(z_int)) glUniform1i(u_z_int, n.z_int);
        if (UNIFORM_CHANGED(texture_function)) glUniform1i(u_texture_function, n.texture_function);
        if (UNIFORM_CHANGED(texture_alpha)) glUniform1i(u_texture_alpha, n.texture_alpha);
        if (UNIFORM_CHANGED(texture_perspective)) glUniform1i(u_texture_perspective, n.texture_perspective);
        if (UNIFORM_CHANGED(alpha_pass)) glUniform1i(u_alpha_pass, n.alpha_pass);
        if (UNIFORM_CHANGED(uv_clamp_on)) glUniform1i(u_uv_clamp_on, n.uv_clamp_on);
        if (UNIFORM_CHANGED(ui_premul)) glUniform1i(u_ui_premul, n.ui_premul);
        if (UNIFORM_CHANGED(uv_clamp)) glUniform4f(u_uv_clamp, n.uv_clamp[0], n.uv_clamp[1], n.uv_clamp[2], n.uv_clamp[3]);
#undef UNIFORM_CHANGED
        uniform_cache = n;
        uniform_cache_valid = 1;
    }

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, st->texture);
}

/* Los vertices se escriben en un buffer circular grande (un glBufferSubData por draw, sin malloc ni reasignar el almacen);
 * se reinicia al empezar cada frame. */
/* ---- Agrupacion de draws inmediatos --------------------------------------------------------------------------------------
 * Las tiras de los modelos son de ~6 vertices: un glBufferSubData + glDrawArrays por tira costaba ~10us de CPU cada una (~530 por
 * frame). Los draws inmediatos consecutivos con el MISMO estado (misma textura, mezcla, profundidad, scissor, niebla, destino...) se
 * acumulan y salen en un solo draw, en el mismo orden de envio: el resultado de pixeles es identico (las tiras se unen con
 * triangulos degenerados que no generan fragmentos, y se conserva la paridad de cada tira, asi que el sentido de los triangulos no
 * cambia). Todo lo que cambie estado GL o global del renderer vacia el lote antes (batch_flush). */
#define BATCH_MAX_VERTICES 65536
static NativeGpuVertex* batch_vertices;
static int batch_count, batch_target;
static GLenum batch_topology;
static PcNativeDrawState batch_state;

static void emit_draw_impl(const NativeGpuVertex* upload, int count, const PcNativeDrawState* state, GLenum topology)
{
    apply_state(state);
    glBindVertexArray(vertex_array);
    glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer);
    if (stream_cursor + (unsigned)count > STREAM_VERTICES) {   /* buffer lleno: se suelta el almacen anterior (orphaning) */
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(STREAM_VERTICES * sizeof(NativeGpuVertex)), NULL, GL_STREAM_DRAW);
        stream_cursor = 0;
    }
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)((size_t)stream_cursor * sizeof(NativeGpuVertex)),
                    (GLsizeiptr)((size_t)count * sizeof(NativeGpuVertex)), upload);
    glDrawArrays(topology, (GLint)stream_cursor, count);
    stream_cursor += (unsigned)count;
    glBindVertexArray(0);
}

/* Tiempo de CPU dentro de los draws GL (apply_state + subida + glDrawArrays), solo con profile_game=1. Sirve para repartir el coste
 * de CPU entre "preparar la geometria" y "enviarla al driver", que de otro modo se mezclan con quien provoca el vaciado del lote
 * (p. ej. el cambio de textura del chunk CtTid). */
/* La sonda solo actua en el frame de rafaga con detalle (el mismo que vuelca "native draw #N") y sobre la escena principal. */
static int probe_on(void)
{
    return probe_x >= 0 && burst_remaining > 0 && burst_index < burst_log_frames && burst_wait == 0;
}

/* Lee el pixel de la sonda tras un draw y escribe una linea si cambio el color o la profundidad. FBO de lectura = escena principal;
 * glReadPixels numera las filas desde abajo, y el BMP de la rafaga tambien, asi que la fila es (alto - 1 - y escalada). */
static void probe_after_draw(const NativeGpuVertex* upload, int count, const PcNativeDrawState* state, GLenum topology)
{
    float rgba[4] = { 0, 0, 0, 0 }, depth = 0.0f;
    float blk_rgba[13 * 13 * 4], blk_depth[13 * 13];
    GLint prev_read = 0;
    int px, py, changed, k, side = 2 * probe_win + 1, bx, by, i, j;
    const PcNativeVertex* v = (const PcNativeVertex*)upload;
    if (!probe_on() || active_target != TARGET_SCREEN) return;
    if (probe_frame != burst_index) { probe_frame = burst_index; probe_draw_seq = 0; probe_have_last = 0; probe_have_blk = 0; }
    px = probe_x * render_width / 640;
    py = render_height - 1 - probe_y * render_height / 480;
    bx = px - probe_win;
    by = py - probe_win;
    if (bx + side > render_width) bx = render_width - side;
    if (by + side > render_height) by = render_height - side;
    if (bx < 0) bx = 0;
    if (by < 0) by = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if (probe_win == 0) {
        glReadPixels(px, py, 1, 1, GL_RGBA, GL_FLOAT, rgba);
        glReadPixels(px, py, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    } else {
        glReadPixels(bx, by, side, side, GL_RGBA, GL_FLOAT, blk_rgba);
        glReadPixels(bx, by, side, side, GL_DEPTH_COMPONENT, GL_FLOAT, blk_depth);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prev_read);
    probe_draw_seq++;
    /* Dibujos de modelo (modo 3) cuyo cuadro de pantalla cubre el pixel (GS = juego + (1728,1808)), cambien o no el pixel: se vuelcan
     * todos sus vertices (x, y, w, q) para recalcular en doble precision la profundidad exacta de cada plano en ese pixel y compararla
     * con la que escribio la GPU. Solo piezas de hasta 16 vertices (barras, travesanos, cristales); el resto no aporta. */
    if (state && state->screen_space == 3 && count <= 16) {
        float gx = (float)probe_x + 1728.0f, gy = (float)probe_y + 1808.0f, x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
        for (k = 0; k < count; k++) {
            if (v[k].x < x0) x0 = v[k].x;
            if (v[k].x > x1) x1 = v[k].x;
            if (v[k].y < y0) y0 = v[k].y;
            if (v[k].y > y1) y1 = v[k].y;
        }
        if (gx >= x0 - 1.0f && gx <= x1 + 1.0f && gy >= y0 - 1.0f && gy <= y1 + 1.0f) {
            pcLog("probe cover f=%d #%u %s inm=%u tex=%u topo=0x%x n=%d dep=%d/%d rgba0=(%.3f,%.3f,%.3f,%.3f)", burst_index, probe_draw_seq,
                  probe_in_ot ? "OT" : "imm", stat_immediate, state->texture, (unsigned)topology, count, state->depth_test, state->depth_write,
                  v[0].r, v[0].g, v[0].b, v[0].a);
            for (k = 0; k < count; k++)
                pcLog("      c%d: x=%.4f y=%.4f w=%.5f q=%.7f u=%.4f v=%.4f", k, v[k].x, v[k].y, v[k].z, v[k].q, v[k].u, v[k].v);
        }
    }
    if (probe_win > 0) {
        /* Bloque: una linea por pixel que cambio (color o profundidad) con este dibujo; dy>0 = hacia abajo en pantalla. */
        for (j = 0; j < side; j++) {
            for (i = 0; i < side; i++) {
                const float* c = &blk_rgba[(j * side + i) * 4];
                float d = blk_depth[j * side + i];
                int idx = j * side + i, ch = !probe_have_blk || d != probe_last_blk_depth[idx];
                for (k = 0; k < 4 && !ch; k++) if (c[k] != probe_last_blk[idx][k]) ch = 1;
                if (!ch) continue;
                pcLog("probe f=%d #%u %s inm=%u tex=%u topo=0x%x n=%d v0=(%.1f,%.1f,%.3f) vN=(%.1f,%.1f,%.3f) dep=%d/%d dx=%d dy=%d | rgba %.4f %.4f %.4f -> %.4f %.4f %.4f | z %.9f -> %.9f",
                      burst_index, probe_draw_seq, probe_in_ot ? "OT" : "imm", stat_immediate, state ? state->texture : 0u, (unsigned)topology, count,
                      v[0].x, v[0].y, v[0].z, v[count - 1].x, v[count - 1].y, v[count - 1].z,
                      state ? state->depth_test : 0, state ? state->depth_write : 0, bx + i - px, py - (by + j),
                      probe_have_blk ? probe_last_blk[idx][0] : 0.0f, probe_have_blk ? probe_last_blk[idx][1] : 0.0f, probe_have_blk ? probe_last_blk[idx][2] : 0.0f,
                      c[0], c[1], c[2], probe_have_blk ? probe_last_blk_depth[idx] : 0.0f, d);
                memcpy(probe_last_blk[idx], c, sizeof(probe_last_blk[idx]));
                probe_last_blk_depth[idx] = d;
            }
        }
        probe_have_blk = 1;
        return;
    }
    changed = !probe_have_last || depth != probe_last_depth;
    for (k = 0; k < 4 && !changed; k++) if (rgba[k] != probe_last_rgba[k]) changed = 1;
    if (changed) {
        pcLog("probe f=%d #%u %s inm=%u tex=%u topo=0x%x n=%d v0=(%.1f,%.1f,%.3f) vN=(%.1f,%.1f,%.3f) dep=%d/%d | rgba %.4f %.4f %.4f -> %.4f %.4f %.4f | z %.9f -> %.9f",
              burst_index, probe_draw_seq, probe_in_ot ? "OT" : "imm", stat_immediate, state ? state->texture : 0u, (unsigned)topology, count,
              v[0].x, v[0].y, v[0].z, v[count - 1].x, v[count - 1].y, v[count - 1].z,
              state ? state->depth_test : 0, state ? state->depth_write : 0,
              probe_have_last ? probe_last_rgba[0] : 0.0f, probe_have_last ? probe_last_rgba[1] : 0.0f, probe_have_last ? probe_last_rgba[2] : 0.0f,
              rgba[0], rgba[1], rgba[2], probe_have_last ? probe_last_depth : 0.0f, depth);
        memcpy(probe_last_rgba, rgba, sizeof(probe_last_rgba));
        probe_last_depth = depth;
        probe_have_last = 1;
    }
}

static void emit_draw(const NativeGpuVertex* upload, int count, const PcNativeDrawState* state, GLenum topology)
{
    if (gpu_profile_on()) {
        double t0 = pcGameProfileNowMs();
        emit_draw_impl(upload, count, state, topology);
        emit_cpu_ms += pcGameProfileNowMs() - t0;
        emit_cpu_calls++;
    } else {
        emit_draw_impl(upload, count, state, topology);
    }
    if (probe_x >= 0 && count > 0) probe_after_draw(upload, count, state, topology);
}

static void batch_flush(void)
{
    int saved_target;
    if (batch_count <= 0) return;
    saved_target = active_target;
    active_target = batch_target;
    emit_draw(batch_vertices, batch_count, &batch_state, batch_topology);
    active_target = saved_target;
    batch_count = 0;
    stat_batches++;
}

static void batch_add(const NativeGpuVertex* v, int count, const PcNativeDrawState* state, GLenum topology)
{
    int extra, parity_fix = 0;
    if (topology == GL_TRIANGLES) count -= count % 3;
    if (count < 3) return;   /* GL no dibuja nada con menos de un triangulo */
    if (probe_on()) { batch_flush(); emit_draw(v, count, state, topology); return; }   /* sonda de pixel: un draw GL por primitiva */
    if (batch_count > 0 && (topology != batch_topology || active_target != batch_target ||
                            memcmp(state, &batch_state, sizeof(batch_state)) != 0))
        batch_flush();
    if (!batch_vertices) {
        batch_vertices = (NativeGpuVertex*)malloc((size_t)BATCH_MAX_VERTICES * sizeof(*batch_vertices));
        if (!batch_vertices) { emit_draw(v, count, state, topology); return; }
    }
    if (batch_count > 0 && topology == GL_TRIANGLE_STRIP) {
        parity_fix = ((batch_count + 2) & 1) != 0;
        extra = 2 + parity_fix;
    } else extra = 0;
    if (batch_count + extra + count > BATCH_MAX_VERTICES) batch_flush();
    if (batch_count == 0) {
        batch_state = *state; batch_topology = topology; batch_target = active_target;
        extra = 0; parity_fix = 0;
    }
    if (extra) {
        batch_vertices[batch_count] = batch_vertices[batch_count - 1]; batch_count++;   /* repite el ultimo de la tira anterior */
        batch_vertices[batch_count++] = v[0];                                           /* y el primero de la nueva */
        if (parity_fix) batch_vertices[batch_count++] = v[0];                           /* el primero real queda en indice par */
    }
    memcpy(&batch_vertices[batch_count], v, (size_t)count * sizeof(*v));
    batch_count += count;
}

static void draw_immediate(const PcNativeVertex* vertices, int count, const PcNativeDrawState* state, GLenum topology)
{
    NativeGpuVertex* upload;
    int i;
    PcNativeVertex pulled[4];   /* copia con la barra acercada (tall_quad_bias); solo se usa en los cuadros que cumplen la regla */
    if (!ready || vertices == NULL || count <= 0 || (unsigned)count > STREAM_VERTICES) return;
    if (tall_quad_bias > 0 && state && state->screen_space == 3 && count == 4 && topology == GL_TRIANGLE_STRIP && state->zbuff_b != 0.0f) {
        float x0 = vertices[0].x, x1 = x0, y0 = vertices[0].y, y1 = y0, dq;
        for (i = 1; i < 4; i++) {
            if (vertices[i].x < x0) x0 = vertices[i].x;
            if (vertices[i].x > x1) x1 = vertices[i].x;
            if (vertices[i].y < y0) y0 = vertices[i].y;
            if (vertices[i].y > y1) y1 = vertices[i].y;
        }
        if (y1 - y0 > 1000.0f && x1 - x0 < 150.0f) {
            dq = ((float)tall_quad_bias / 100.0f) / fabsf(state->zbuff_b);   /* sz = -a + q*-b: sumar dq a Q acerca el cuadro tall_quad_bias/100 Z16 */
            memcpy(pulled, vertices, sizeof(pulled));
            for (i = 0; i < 4; i++) pulled[i].q += dq;
            vertices = pulled;
            if (tall_quad_logged < 4) {
                tall_quad_logged++;
                pcLog("tall_quad_bias: cuadro alto tex=%u hash=%016llx x=[%.1f..%.1f] y=[%.1f..%.1f] q0=%.6f +%.3e", state->texture, ot_texture_hash(state->texture), x0, x1, y0, y1, pulled[0].q, dq);
            }
        }
    }
    if (dup_quad_bias > 0 && state && state->screen_space == 3 && count == 4 && topology == GL_TRIANGLE_STRIP && state->zbuff_b != 0.0f) {
        int r, a, b, same, near_n, dup = 0, used[4], usedn[4];
        for (r = 0; r < dup_ring_n && !dup; r++) {
            if (dup_ring[r].tex != state->texture) continue;
            same = 0; near_n = 0; used[0] = used[1] = used[2] = used[3] = 0; usedn[0] = usedn[1] = usedn[2] = usedn[3] = 0;
            for (a = 0; a < 4; a++)   /* vertices identicos en x, y y q */
                for (b = 0; b < 4; b++)
                    if (!used[b] && fabsf(vertices[a].x - dup_ring[r].x[b]) < 0.01f && fabsf(vertices[a].y - dup_ring[r].y[b]) < 0.01f &&
                        fabsf(vertices[a].q - dup_ring[r].q[b]) < 1e-6f) { used[b] = 1; same++; break; }
            if (same != 2) continue;
            for (a = 0; a < 4; a++) {   /* los otros dos: a menos de 3 px de alguno de los otros dos del anterior */
                int is_same = 0;
                for (b = 0; b < 4; b++) if (fabsf(vertices[a].x - dup_ring[r].x[b]) < 0.01f && fabsf(vertices[a].y - dup_ring[r].y[b]) < 0.01f && used[b]) is_same = 1;
                if (is_same) continue;
                for (b = 0; b < 4; b++)
                    if (!used[b] && !usedn[b] && fabsf(vertices[a].x - dup_ring[r].x[b]) < 3.0f && fabsf(vertices[a].y - dup_ring[r].y[b]) < 3.0f) { usedn[b] = 1; near_n++; break; }
            }
            if (near_n == 2) dup = 1;
        }
        if (dup) {
            float dq = ((float)dup_quad_bias / 100.0f) / fabsf(state->zbuff_b);   /* restar a Q aleja el cuadro dup_quad_bias/100 Z16 */
            if (vertices != pulled) memcpy(pulled, vertices, sizeof(pulled));
            for (i = 0; i < 4; i++) pulled[i].q -= dq;
            if (dup_logged < 6) {
                dup_logged++;
                pcLog("dup_quad_bias: cuadro duplicado tex=%u hash=%016llx v0=(%.1f,%.1f) q0=%.6f -%.3e", state->texture, ot_texture_hash(state->texture), vertices[0].x, vertices[0].y, vertices[0].q, dq);
            }
        }
        {   /* se recuerda el cuadro original (sin sesgo; "vertices" aun apunta al original) para compararlo con los siguientes */
            for (i = 0; i < 4; i++) {
                dup_ring[dup_ring_head].x[i] = vertices[i].x; dup_ring[dup_ring_head].y[i] = vertices[i].y; dup_ring[dup_ring_head].q[i] = vertices[i].q;
            }
            dup_ring[dup_ring_head].tex = state->texture;
            dup_ring_head = (dup_ring_head + 1) % DUP_RING;
            if (dup_ring_n < DUP_RING) dup_ring_n++;
        }
        if (dup) vertices = pulled;
    }
    if (state && state->depth_push > 0 && state->screen_space == 3 && state->zbuff_b != 0.0f && count > 0 && count <= 8192) {
        /* cnk_back_push: los triangulos de espaldas de una tira se alejan depth_push/100 pasos de Z16 (restando a Q, igual que dup_quad_bias) para que
         * pierdan los empates de Z16 contra su cara delantera. La geometria no cambia; solo la profundidad que se compara. */
        static PcNativeVertex* push_buf;
        float dq = ((float)state->depth_push / 100.0f) / fabsf(state->zbuff_b);
        int k;
        if (!push_buf) push_buf = (PcNativeVertex*)malloc(8192 * sizeof(*push_buf));
        if (push_buf) {
            memcpy(push_buf, vertices, (size_t)count * sizeof(*push_buf));
            for (k = 0; k < count; k++) push_buf[k].q -= dq;
            vertices = push_buf;
        }
    }
    /* PcNativeVertex y NativeGpuVertex tienen el mismo diseno (11 floats): se sube directo, sin copiar vertice a vertice */
    typedef char pc_vertex_layout_check[(sizeof(PcNativeVertex) == sizeof(NativeGpuVertex)) ? 1 : -1];
    upload = (NativeGpuVertex*)vertices;
    stat_immediate++; stat_vertices += (unsigned)count; if (state && state->screen_space) stat_screen_space++;
    if (((pcLogDebug() && frame_number % 120 == 119 && stat_immediate <= 150) || (burst_remaining > 0 && !burst_ot_only && burst_index < burst_log_frames && burst_wait == 0 && stat_immediate <= 2500)) && state) {
        const PcNativeVertex* last = &vertices[count - 1];
        pcLog("native draw #%u: topo=0x%x n=%d tex=%u(%gx%g) fn=%d ta=%d textured=%d blend=%d screen=%d depth=%d/%d scissor=%d v0=(%.1f,%.1f,%.3f) vN=(%.1f,%.1f) uv0=(%.1f,%.1f) uvN=(%.1f,%.1f) rgba=(%.2f,%.2f,%.2f,%.2f) eq=0x%x src=0x%x dst=0x%x fix=%.2f",
              stat_immediate, (unsigned)topology, count, state->texture, state->texture_width, state->texture_height,
              state->texture_function, state->texture_alpha, state->textured, state->blend, state->screen_space,
              state->depth_test, state->depth_write, scissor_enabled, vertices[0].x, vertices[0].y, vertices[0].z,
              last->x, last->y, vertices[0].u, vertices[0].v, last->u, last->v,
              vertices[0].r, vertices[0].g, vertices[0].b, vertices[0].a,
              (unsigned)gs_blend.equation, (unsigned)gs_blend.src, (unsigned)gs_blend.dst, gs_blend.fix);
        {   /* diagnostico de niebla: FGE del draw, niebla global y rango de F de sus vertices (255 = sin niebla, 0 = FOGCOL) */
            float fmin = 1.0f, fmax = 0.0f;
            int k;
            for (k = 0; k < count; k++) { if (vertices[k].fog < fmin) fmin = vertices[k].fog; if (vertices[k].fog > fmax) fmax = vertices[k].fog; }
            pcLog("      fog: fge=%d global=%d color=(%.2f,%.2f,%.2f) F=[%.0f..%.0f]", state->fog, global_fog_enabled, global_fog_color[0],
                  global_fog_color[1], global_fog_color[2], fmin * 255.0f, fmax * 255.0f);
        }
        if (burst_remaining > 0 && !state->textured && count == 15 && !burst_ot_only && burst_index < burst_log_frames && burst_wait == 0) {   /* diagnostico: tiras sin textura de 5 triangulos */
            static int dumped_strips;
            int k;
            if (dumped_strips < 30) {
                dumped_strips++;
                for (k = 0; k < count; k++)
                    pcLog("      s%d: xy=(%.1f,%.1f) z=%.4f rgba=(%.2f,%.2f,%.2f,%.2f)", k, vertices[k].x, vertices[k].y, vertices[k].z,
                          vertices[k].r, vertices[k].g, vertices[k].b, vertices[k].a);
            }
        }
    }
    if (state && (topology == GL_TRIANGLE_STRIP || topology == GL_TRIANGLES) && count < 8192) {
        batch_add(upload, count, state, topology);
        return;
    }
    batch_flush();
    emit_draw(upload, count, state, topology);
}

/* CLAUDE-NOTE[N8]: toda primitiva con blend se difiere hasta el flush, incluido el 2D (fades, paneles, UI translucida), por
 * lo que se pinta DESPUES de todo el 2D opaco aunque el juego la enviara antes. En PS2 el orden lo daba el OT. */
static void capture_frame_state(NativeFrameState* f)
{
    f->projection = projection_value; f->aspect_w = aspect_w; f->aspect_h = aspect_h;
    f->offset_x = offset_x; f->offset_y = offset_y; f->near_clip = near_clip; f->far_clip = far_clip;
    f->fog_enabled = global_fog_enabled;
    memcpy(f->fog_color, global_fog_color, sizeof(f->fog_color));
    f->blend = gs_blend;
    f->scissor_enabled = scissor_enabled; memcpy(f->scissor_rect, scissor_rect, sizeof(f->scissor_rect));
    f->depth_test = depth_override_test; f->depth_write = depth_override_write;
}

static void restore_frame_state(const NativeFrameState* f)
{
    projection_value = f->projection; aspect_w = f->aspect_w; aspect_h = f->aspect_h;
    offset_x = f->offset_x; offset_y = f->offset_y; near_clip = f->near_clip; far_clip = f->far_clip;
    global_fog_enabled = f->fog_enabled;
    memcpy(global_fog_color, f->fog_color, sizeof(global_fog_color));
    gs_blend = f->blend;
    scissor_enabled = f->scissor_enabled; memcpy(scissor_rect, f->scissor_rect, sizeof(scissor_rect));
    depth_override_test = f->depth_test; depth_override_write = f->depth_write;
}

/* ---- Orden de capas translucidas por contenido de textura (INI ot_back, defecto 1) -------------------------------------------
 * El OT ordena por cubos de 16 y, dentro del cubo, por orden de envio; capas translucidas casi a la misma profundidad cambian de orden de un frame
 * al siguiente (en PS2 tambien). Aqui solo se corrige el orden de unas texturas conocidas, reconocidas por su contenido (huella FNV-1a de su RGBA
 * al subirla). Todo cambia unicamente la clave de orden del OT, nunca la posicion en pantalla ni el Z del dibujo, y solo actua si las texturas
 * implicadas estan a la vez en el mismo OT:
 *  - Sala 3130 (sangre sobre la ventana): kind 1 = cristal, kind 2 = sangre (atlas e127a6df55f376db). El cristal se trae por delante de la
 *    sangre mas cercana (orden entre sus trozos conservado); la sangre no se toca. INI ot_glass_tags / ot_blood_tags = hex,hex anaden mas.
 *  - kind 3 = materiales translucidos del zombi: se mandan detras de la pieza mas lejana de cristal o sangre (orden entre ellos conservado).
 *    INI ot_behind_tags.
 *  - Farola del jardin: kind 4 = cristal de la linterna (no se mueve), kind 5 = halos de luz: suben por encima del cristal y comparten cubo. */
#define OT_BACK_MAX_TAGS 24
#define OT_BACK_IDS 48
#define OT_HASH_TABLE 512
static int ot_back_ready, ot_back_on;
static unsigned long long ot_back_tags[OT_BACK_MAX_TAGS];
static int ot_back_tag_kind[OT_BACK_MAX_TAGS];
static int ot_back_tag_count;
static GLuint ot_kind_ids[OT_BACK_IDS];
static int ot_kind_of[OT_BACK_IDS];
static int ot_kind_count;
static struct { GLuint id; unsigned long long hash; } ot_hash_tab[OT_HASH_TABLE];
static int ot_hash_count;

static void ot_back_init(void)
{
    char buf[256];
    int kind;
    ot_back_ready = 1;
    ot_back_on = pcIniGetInt("ot_back", 1) != 0;
    ot_back_tags[0] = 0xaee2ac7530626de5ULL; ot_back_tag_kind[0] = 1;   /* cristal: cuadrado de la escena */
    ot_back_tags[1] = 0xb5cac401d9b9be7bULL; ot_back_tag_kind[1] = 1;   /* cristal: trozos del efecto */
    ot_back_tags[2] = 0xe127a6df55f376dbULL; ot_back_tag_kind[2] = 2;   /* sangre: atlas de salpicaduras */
    /* kind 3 = materiales translucidos del zombi (todos con el mismo gris oscuro de iluminacion), que estan DETRAS del cristal y de la sangre */
    ot_back_tags[3] = 0xc7dfbd61746da709ULL; ot_back_tag_kind[3] = 3;
    ot_back_tags[4] = 0x7c0b3979b80bd147ULL; ot_back_tag_kind[4] = 3;
    ot_back_tags[5] = 0x55a7ca1b5a734a09ULL; ot_back_tag_kind[5] = 3;
    ot_back_tags[6] = 0xbcf5a46f5b8027e3ULL; ot_back_tag_kind[6] = 3;
    ot_back_tags[7] = 0xfd250e034dac3d1fULL; ot_back_tag_kind[7] = 3;
    /* farola del jardin: cristal de la linterna (kind 4) y halos de luz (kind 5). Los halos deben dibujarse SIEMPRE despues del cristal */
    ot_back_tags[8] = 0x1992b0e84bf81053ULL; ot_back_tag_kind[8] = 4;
    ot_back_tags[9] = 0xc1544817bce3cc1bULL; ot_back_tag_kind[9] = 5;
    ot_back_tags[10] = 0xec2ad6daa8089129ULL; ot_back_tag_kind[10] = 5;
    ot_back_tag_count = 11;
    for (kind = 1; kind <= 3; kind++) {   /* (los kinds 4 y 5, farola, no tienen lista en el INI) */
        if (pcIniGet(kind == 1 ? "ot_glass_tags" : kind == 2 ? "ot_blood_tags" : "ot_behind_tags", buf, (int)sizeof(buf)) > 0) {
            char* c = buf;
            while (*c && ot_back_tag_count < OT_BACK_MAX_TAGS) {
                char* e;
                const unsigned long long v = strtoull(c, &e, 16);
                if (e == c) break;
                if (v) { ot_back_tags[ot_back_tag_count] = v; ot_back_tag_kind[ot_back_tag_count++] = kind; }
                c = e;
                while (*c == ',' || *c == ' ' || *c == ';') c++;
            }
        }
    }
}

/* Al subir una textura (<= 256x256): huella del contenido; si es de cristal o sangre se recuerda su id. */
static void ot_back_register_texture(GLuint id, const unsigned char* rgba, int width, int height)
{
    unsigned long long hsh = 1469598103934665603ULL;
    size_t k, n;
    int t;
    if (!ot_back_ready) ot_back_init();
    if (!ot_back_on || !rgba || (long)width * (long)height > 65536L) return;
    n = (size_t)width * (size_t)height * 4u;
    for (k = 0; k < n; k++) { hsh ^= rgba[k]; hsh *= 1099511628211ULL; }
    if (ot_hash_count < OT_HASH_TABLE) { ot_hash_tab[ot_hash_count].id = id; ot_hash_tab[ot_hash_count++].hash = hsh; }
    for (t = 0; t < ot_back_tag_count; t++)
        if (ot_back_tags[t] == hsh && ot_kind_count < OT_BACK_IDS) { ot_kind_ids[ot_kind_count] = id; ot_kind_of[ot_kind_count++] = ot_back_tag_kind[t]; break; }
}

static void ot_back_forget_texture(GLuint id)
{
    int i;
    for (i = 0; i < ot_kind_count; i++)
        if (ot_kind_ids[i] == id) { ot_kind_ids[i] = ot_kind_ids[ot_kind_count - 1]; ot_kind_of[i] = ot_kind_of[ot_kind_count - 1]; ot_kind_count--; break; }
    for (i = 0; i < ot_hash_count; i++)
        if (ot_hash_tab[i].id == id) { ot_hash_tab[i] = ot_hash_tab[ot_hash_count - 1]; ot_hash_count--; break; }
}

static unsigned long long ot_texture_hash(GLuint id)   /* solo para el volcado de la rafaga F8 */
{
    int i;
    for (i = 0; i < ot_hash_count; i++) if (ot_hash_tab[i].id == id) return ot_hash_tab[i].hash;
    return 0;
}

static void queue_transparent(const PcNativeVertex* vertices, int count, const PcNativeDrawState* state, GLenum topology)
{
    NativeQueuedDraw* item;
    float depth = 0.0f;
    int i;
    if (!ready || !vertices || count <= 0 || !state) return;
    if (transparent_count == transparent_capacity) {
        int cap = transparent_capacity ? transparent_capacity * 2 : 128;
        NativeQueuedDraw* grown = (NativeQueuedDraw*)realloc(transparent_queue, (size_t)cap * sizeof(*grown));
        if (!grown) { pcLog("native renderer: transparent queue allocation failed"); return; }
        transparent_queue = grown;
        transparent_capacity = cap;
    }
    stat_queued++;
    item = &transparent_queue[transparent_count];
    memset(item, 0, sizeof(*item));
    item->vertices = (PcNativeVertex*)malloc((size_t)count * sizeof(*vertices));
    if (!item->vertices) return;
    memcpy(item->vertices, vertices, (size_t)count * sizeof(*vertices));
    item->count = count;
    item->state = *state;
    capture_frame_state(&item->frame);
    item->topology = topology;
    item->sequence = transparent_sequence++;
    /* Clave del OT original (Ps2AddOT): bucket = (int)sz >> 4 (0..4095), sz = Z de la GS del ULTIMO vertice, mayor = mas cerca.
     * Se pinta de bucket menor (lejos) a mayor (cerca); dentro de un bucket, por orden de envio. */
    {
        float sz = 0.0f;
        if (state->ot_z_valid) sz = state->ot_z;
        else if (!state->screen_space) sz = (vertices[count - 1].z > 1.0f) ? (65537.0f / vertices[count - 1].z + 1.0f) : 65534.0f;
        if (sz < 0.0f) sz = 0.0f;
        if (sz > 65534.0f) sz = 65534.0f;
        depth = (float)((int)sz >> (state->ot_coarse ? 12 : 4));
        if (depth > 4095.0f) depth = 4095.0f;
    }
    (void)i;
    item->sort_depth = depth;
    if (ot_kind_count > 0 && !state->ot_coarse && depth < 4095.0f) {
        int g;
        for (g = 0; g < ot_kind_count; g++)
            if (ot_kind_ids[g] == state->texture) { item->ot_kind = ot_kind_of[g]; break; }
    }
    transparent_count++;
}

/* CLAUDE-NOTE[N8]: sort_depth mezcla espacios distintos: z de vista (unidades de mundo, 3D por VU1) contra profundidad
 * 0..1 (screen-space: 2D z=0.5 y 3D preparado). Los 2D translucidos siempre caen "delante" de los 3D y entre ambos grupos
 * el orden relativo no significa nada. Convertir todo a un unico espacio antes de ordenar. */
static int compare_transparent(const void* a, const void* b)
{
    const NativeQueuedDraw* x = (const NativeQueuedDraw*)a;
    const NativeQueuedDraw* y = (const NativeQueuedDraw*)b;
    if (x->sort_depth < y->sort_depth) return -1;
    if (x->sort_depth > y->sort_depth) return 1;
    if (x->sequence < y->sequence) return -1;
    if (x->sequence > y->sequence) return 1;
    return 0;
}

/* Ver PcNativeDrawState.z_int. Se copia el estado solo mientras la marca esta activa (el mapa), no en el resto de draws. */
static int z_int_hint;
void pcRendererSetIntegerZ(int on)
{
    static int enabled = -1;
    if (enabled < 0) { enabled = pcIniGetInt("map_z_int", 1) != 0; pcLog("native renderer: map_z_int=%d", enabled); }
    z_int_hint = enabled && on != 0;
}

static void draw(const PcNativeVertex* v, int n, const PcNativeDrawState* state, GLenum topology)
{
    PcNativeDrawState zi;
    if (z_int_hint && state && !state->z_int) { zi = *state; zi.z_int = 1; state = &zi; }
    if (state && ((state->blend && !state->immediate) || state->ot_queue) && active_target == TARGET_SCREEN) queue_transparent(v, n, state, topology);
    else draw_immediate(v, n, state, topology);
}

void pcRendererDrawTriangleStrip(const PcNativeVertex* v, int n, const PcNativeDrawState* s)
{
    draw(v, n, s, GL_TRIANGLE_STRIP);
}

void pcRendererDrawTriangles(const PcNativeVertex* v, int n, const PcNativeDrawState* s)
{
    draw(v, n, s, GL_TRIANGLES);
}

void pcRendererDrawPoints(const PcNativeVertex* v, int n, const PcNativeDrawState* s)
{
    draw(v, n, s, GL_POINTS);
}

/* line_quads: cada segmento (2 vertices, en unidades de juego 640x480) pasa a 2 triangulos de 1 unidad de ancho, con los extremos EXACTOS
 * en los vertices (sin alargar: las lineas del octagono, el marco y la cruz del zoom terminan justo en otra linea y alargarlas
 * sobresalia ~0.5 y dejaba puntos). Las lineas del juego van a +0.5 (centro de pixel), asi que las horizontales/verticales
 * cubren exactamente su fila/columna de pixeles. Cada esquina conserva el color/Z del vertice de su extremo. */
#define LINE_QUAD_SEGMENTS 256
void pcRendererDrawLines(const PcNativeVertex* v, int n, const PcNativeDrawState* s)
{
    static PcNativeVertex quad[LINE_QUAD_SEGMENTS * 6];
    int segments = n / 2, k, o = 0;
    if (!line_quads || s == NULL || s->screen_space != 1 || segments < 1 || segments > LINE_QUAD_SEGMENTS) {
        draw(v, n, s, GL_LINES);
        return;
    }
    for (k = 0; k < segments; k++) {
        const PcNativeVertex* a = &v[2 * k];
        const PcNativeVertex* b = &v[2 * k + 1];
        float dx = b->x - a->x, dy = b->y - a->y, len = sqrtf(dx * dx + dy * dy), ux, uy, px, py;
        PcNativeVertex c0, c1, c2, c3;   /* a-, a+, b-, b+ (- / + = lados de la normal) */
        if (len < 1e-4f) { ux = 1.0f; uy = 0.0f; } else { ux = dx / len; uy = dy / len; }
        px = -uy * 0.5f; py = ux * 0.5f;
        c0 = *a; c1 = *a; c2 = *b; c3 = *b;
        c0.x = a->x - px; c0.y = a->y - py;
        c1.x = a->x + px; c1.y = a->y + py;
        c2.x = b->x - px; c2.y = b->y - py;
        c3.x = b->x + px; c3.y = b->y + py;
        quad[o++] = c0; quad[o++] = c1; quad[o++] = c2;
        quad[o++] = c2; quad[o++] = c1; quad[o++] = c3;
    }
    draw(quad, o, s, GL_TRIANGLES);
}

void pcRendererDrawLineStrip(const PcNativeVertex* v, int n, const PcNativeDrawState* s)
{
    draw(v, n, s, GL_LINE_STRIP);
}

void pcRendererDrawScreenTriangles(const PcNativeVertex* v, int n, const PcNativeDrawState* state)
{
    PcNativeDrawState ss;
    if (state) ss = *state; else memset(&ss, 0, sizeof(ss));
    ss.screen_space = 1;
    draw(v, n, &ss, GL_TRIANGLES);
}

/* Vacia la cola de primitivos con ABE en el orden del OT (bucket de Z de mayor a menor distancia, despues orden de envio).
 *
 * una pasada  (Ps2DrawOTag):  Ps2ZbuffOff = TEST_1 con ZTE=1 GEQUAL, escritura de Z enmascarada.
 * dos pasadas (Ps2DrawOTagI): la GS recorria el OT dos veces, con otro TEST_1 cada vez:
 *     Ps2ZbuffOffI  ATST=GEQUAL AREF=128 AFAIL=KEEP -> solo fragmentos con alfa >= 128, escriben color y Z
 *     Ps2ZbuffOff2  ATST=LESS   AREF=128 AFAIL=KEEP, ZMSK=1 -> solo fragmentos con alfa < 128, color sin Z
 *   Es lo que deja lo translucido (paneles, cristales, bordes de glifos) siempre detras de la geometria opaca del visor de
 *   objetos y de archivos, sin depender del orden de envio. */
static int ot_flush_logs;

static int texture_is_translucent(GLuint id);

/* Con ABE hay fragmentos con alfa < 1 si algun vertice tiene alfa < 1 o la textura tiene texels con alfa < 1 (los bordes filtrados
 * de una mascara salen con alfa intermedio aunque los texels sean solo 0 o 255). */
static int item_may_be_translucent(const NativeQueuedDraw* q)
{
    int i;
    for (i = 0; i < q->count; i++) {
        float a = q->vertices[i].a;
        /* Vertices crudos (screen_space 3): A es el registro de la GS (0..255, 128 = opaco). El vertex shader lo convierte con
         * min(floor(clamp(A,0,255))/128, 1); aqui se aplica la misma conversion para decidir con el mismo valor que ve la GPU. */
        if (q->state.screen_space == 3 || q->state.screen_space == 4) {
            a = floorf(a < 0.0f ? 0.0f : a > 255.0f ? 255.0f : a) / 128.0f;
            if (a > 1.0f) a = 1.0f;
        }
        if (a < 0.9961f) return 1;
    }
    return q->state.textured && q->state.texture_alpha && texture_is_translucent(q->state.texture);
}

/* Dibuja un item de la cola con una prueba de alfa de la GS: ALPHA_PASS_OPAQUE (alfa >= 128, escribe Z) o ALPHA_PASS_TRANSLUCENT. */
/* Agrupacion en el vaciado del OT: dos items CONSECUTIVOS (en el orden ya ordenado) con el mismo contexto -mismo estado de dibujo,
 * mismo estado global capturado (proyeccion, niebla, mezcla, scissor, Z), misma topologia y misma mitad de prueba de alfa- salen en un
 * solo draw, igual que los draws inmediatos. El orden de los items no cambia nunca; en cuanto el contexto cambia el lote se vacia
 * ANTES de tocar los globales (restore_frame_state), porque el lote se emite con los globales vigentes en ese momento. */
static const NativeQueuedDraw* queue_prev_item;
static int queue_prev_pass;

static int queue_effective_pass(const NativeQueuedDraw* item, int pass)
{
    return item->state.blend ? pass : ALPHA_PASS_ALL;   /* sin ABE no hay prueba de alfa partida: se dibuja entero */
}

static int queue_same_context(const NativeQueuedDraw* a, int pass_a, const NativeQueuedDraw* b, int pass_b)
{
    const NativeFrameState* x = &a->frame;
    const NativeFrameState* y = &b->frame;
    return pass_a == pass_b && a->topology == b->topology && memcmp(&a->state, &b->state, sizeof(a->state)) == 0 &&
           x->projection == y->projection && x->aspect_w == y->aspect_w && x->aspect_h == y->aspect_h &&
           x->offset_x == y->offset_x && x->offset_y == y->offset_y && x->near_clip == y->near_clip && x->far_clip == y->far_clip &&
           x->fog_enabled == y->fog_enabled && memcmp(x->fog_color, y->fog_color, sizeof(x->fog_color)) == 0 &&
           x->blend.equation == y->blend.equation && x->blend.src == y->blend.src && x->blend.dst == y->blend.dst &&
           x->blend.fix == y->blend.fix && x->scissor_enabled == y->scissor_enabled &&
           memcmp(x->scissor_rect, y->scissor_rect, sizeof(x->scissor_rect)) == 0 &&
           x->depth_test == y->depth_test && x->depth_write == y->depth_write;
}

static void draw_queued_item(NativeQueuedDraw* item, int pass)
{
    pass = queue_effective_pass(item, pass);
    if (queue_prev_item && !queue_same_context(queue_prev_item, queue_prev_pass, item, pass))
        batch_flush();   /* el lote anterior se emite con los globales del item anterior: antes de cambiarlos */
    queue_prev_item = item;
    queue_prev_pass = pass;
    alpha_pass = pass;
    ot_writes_depth = (pass != ALPHA_PASS_TRANSLUCENT);
    restore_frame_state(&item->frame);
    depth_override_test = 1;   /* ZTE=1 GEQUAL */
    depth_override_write = ot_writes_depth ? 1 : 0;   /* ZMSK = 0 / 1 */
    draw_immediate(item->vertices, item->count, &item->state, item->topology);
}

static void flush_transparent(int two_pass)
{
    int i;
    static int skipped_logs;
    int saved_target = active_target;
    if (!ready || transparent_count <= 0) return;
    NativeFrameState live;
    batch_flush();
    gpu_mark(GPUCAT_OT);
    queue_prev_item = NULL;   /* el OT se agrupa por contexto (draw_queued_item); el lote se vacia al final */
    active_target = TARGET_SCREEN;   /* el OT siempre dibuja en la pantalla, nunca en la mascara de sombras */
    capture_frame_state(&live);
    if (ot_kind_count > 0) {
        /* cristal de la ventana por delante de la sangre (ver ot_back): la sangre no se toca y los trozos de cristal que quedan detras de la sangre
         * mas cercana suben justo por encima de ella (cubo blood_max+1), con parte fraccionaria que conserva el orden entre ellos */
        float glass_min = 1e9f, blood_max = -1.0f;
        for (i = 0; i < transparent_count; i++) {
            const NativeQueuedDraw* q = &transparent_queue[i];
            if (q->ot_kind == 1 && q->sort_depth < glass_min) glass_min = q->sort_depth;
            else if (q->ot_kind == 2 && q->sort_depth > blood_max) blood_max = q->sort_depth;
        }
        if (glass_min < 1e8f && blood_max >= glass_min) {
            float lo = 1e9f, hi = -1.0f;
            for (i = 0; i < transparent_count; i++) {
                const NativeQueuedDraw* q = &transparent_queue[i];
                if (q->ot_kind == 1 && q->sort_depth <= blood_max) { if (q->sort_depth < lo) lo = q->sort_depth; if (q->sort_depth > hi) hi = q->sort_depth; }
            }
            for (i = 0; i < transparent_count; i++) {
                NativeQueuedDraw* q = &transparent_queue[i];
                if (q->ot_kind == 1 && q->sort_depth <= blood_max)
                    q->sort_depth = (blood_max + 1.0f) + 0.9f * (q->sort_depth - lo) / (hi - lo + 1.0f);
            }
        }
    }
    if (ot_kind_count > 0) {
        /* Materiales del zombi (kind 3): estan detras del cristal y de la sangre, pero el OT los mezcla con ellos (cubos 90-560 contra sangre 32-152),
         * asi que unos trozos del zombi tapan la sangre y otros no. Se mandan TODOS justo detras de la pieza mas lejana de cristal o sangre,
         * con parte fraccionaria que conserva el orden entre ellos. Solo si hay cristal o sangre en este OT. */
        float front_min = 1e9f, lo = 1e9f, hi = -1.0f;
        for (i = 0; i < transparent_count; i++) {
            const NativeQueuedDraw* q = &transparent_queue[i];
            if ((q->ot_kind == 1 || q->ot_kind == 2) && q->sort_depth < front_min) front_min = q->sort_depth;
            else if (q->ot_kind == 3) { if (q->sort_depth < lo) lo = q->sort_depth; if (q->sort_depth > hi) hi = q->sort_depth; }
        }
        if (front_min < 1e8f && front_min >= 1.0f && hi >= front_min) {
            for (i = 0; i < transparent_count; i++) {
                NativeQueuedDraw* q = &transparent_queue[i];
                if (q->ot_kind == 3 && q->sort_depth >= front_min)
                    q->sort_depth = (front_min - 1.0f) + 0.9f * (q->sort_depth - front_min) / (hi - front_min + 1.0f);
            }
        }
    }
    if (ot_kind_count > 0) {
        /* Farola: el cristal de la linterna (kind 4) NO se mueve. Los halos (kind 5) se traen hacia delante, por encima de la pieza mas cercana
         * del cristal, y comparten cubo: asi siempre se dibujan despues del cristal y entre ellos en el orden en que el juego los envio (sus dos
         * texturas, c1544817 y ec2ad6da, se intercalaban distinto cada frame por los cubos de 16). Solo si hay cristal de linterna y halos. */
        float halo_min = 1e9f, shell_max = -1.0f;
        for (i = 0; i < transparent_count; i++) {
            const NativeQueuedDraw* q = &transparent_queue[i];
            if (q->ot_kind == 5 && q->sort_depth < halo_min) halo_min = q->sort_depth;
            else if (q->ot_kind == 4 && q->sort_depth > shell_max) shell_max = q->sort_depth;
        }
        if (halo_min < 1e8f && shell_max >= 0.0f) {
            const float key = halo_min > shell_max ? halo_min : shell_max + 1.0f;
            for (i = 0; i < transparent_count; i++) {
                NativeQueuedDraw* q = &transparent_queue[i];
                if (q->ot_kind == 5) q->sort_depth = key;
            }
        }
    }
    qsort(transparent_queue, (size_t)transparent_count, sizeof(*transparent_queue), compare_transparent);

    if (two_pass && ot_flush_logs < 8) {
        ot_flush_logs++;
        pcLog("native OT (two-pass, Ps2DrawOTagI): %d queued draws, frame %llu", transparent_count, frame_number);
        for (i = 0; i < transparent_count && i < 48; i++) {
            const NativeQueuedDraw* q = &transparent_queue[i];
            pcLog("  OT[%d]: bucket=%.0f tex=%u(%gx%g) n=%d textured=%d z0=%.3f rgba=(%.2f,%.2f,%.2f,%.2f) scissor=%d(%d,%d,%d,%d)",
                  i, q->sort_depth, q->state.texture, q->state.texture_width, q->state.texture_height, q->count, q->state.textured,
                  q->vertices[0].z, q->vertices[0].r, q->vertices[0].g, q->vertices[0].b, q->vertices[0].a,
                  q->frame.scissor_enabled, q->frame.scissor_rect[0], q->frame.scissor_rect[1], q->frame.scissor_rect[2], q->frame.scissor_rect[3]);
        }
    }

    /* Durante una rafaga (F8) se vuelca el OT completo de los 2 primeros frames: sirve para ver que particulas/paneles hay */
    if (burst_remaining > 0 && burst_index < burst_log_frames && burst_wait == 0) {
        pcLog("native OT burst frame %d (%s): %d queued draws", burst_index, two_pass ? "two-pass" : "one-pass", transparent_count);
        for (i = 0; i < transparent_count && i < 220; i++) {
            const NativeQueuedDraw* q = &transparent_queue[i];
            pcLog("  OT[%d]: bucket=%.0f topo=0x%x n=%d tex=%u(%gx%g) tx=%d ta=%d fn=%d xy0=(%.1f,%.1f) z0=%.4f rgba0=(%.2f,%.2f,%.2f,%.2f) eq=0x%x src=0x%x dst=0x%x fix=%.2f dep=%d/%d tag=%016llx k=%d seq=%u",
                  i, q->sort_depth, (unsigned)q->topology, q->count, q->state.texture, q->state.texture_width, q->state.texture_height,
                  q->state.textured, q->state.texture_alpha, q->state.texture_function, q->vertices[0].x, q->vertices[0].y, q->vertices[0].z,
                  q->vertices[0].r, q->vertices[0].g, q->vertices[0].b, q->vertices[0].a,
                  (unsigned)q->frame.blend.equation, (unsigned)q->frame.blend.src, (unsigned)q->frame.blend.dst, q->frame.blend.fix,
                  q->state.depth_test, q->state.depth_write, ot_texture_hash(q->state.texture), q->ot_kind, (unsigned)q->sequence);
            if (q->count <= 8 && i < 60) {
                int k;
                for (k = 0; k < q->count; k++)
                    pcLog("      v%d: xy=(%.1f,%.1f) z=%.4f uv=(%.1f,%.1f) q=%.4f fog=%.2f rgba=(%.2f,%.2f,%.2f,%.2f)", k, q->vertices[k].x, q->vertices[k].y,
                          q->vertices[k].z, q->vertices[k].u, q->vertices[k].v, q->vertices[k].q, q->vertices[k].fog,
                          q->vertices[k].r, q->vertices[k].g, q->vertices[k].b, q->vertices[k].a);
            }
        }
    }

    probe_in_ot = 1;
    if (two_pass) {
        /* Ps2DrawOTagI: el OT entero con alfa >= 128 (escribe Z) y despues el OT entero con alfa < 128 (sin Z) */
        for (i = 0; i < transparent_count; i++) draw_queued_item(&transparent_queue[i], ALPHA_PASS_OPAQUE);
        for (i = 0; i < transparent_count; i++)
            if (transparent_queue[i].state.blend) draw_queued_item(&transparent_queue[i], ALPHA_PASS_TRANSLUCENT);
    } else {
        /* Ps2DrawOTag (Ps2ZbuffOff: ATST=GEQUAL AREF=128 AFAIL=FB_ONLY): en cada primitivo los fragmentos con alfa >= 128 escriben
         * color y Z, los de alfa < 128 solo color. Son pixeles distintos, asi que el orden entre las dos mitades da igual; la
         * mitad translucida solo se dibuja si el primitivo puede tener alfa < 1. */
        for (i = 0; i < transparent_count; i++) {
            NativeQueuedDraw* item = &transparent_queue[i];
            draw_queued_item(item, ALPHA_PASS_OPAQUE);
            if (item->state.blend && item_may_be_translucent(item)) draw_queued_item(item, ALPHA_PASS_TRANSLUCENT);
            else if (pcLogDebug() && item->state.blend && item->state.textured && skipped_logs < 24) {
                skipped_logs++;
                pcLog("OT: mitad translucida OMITIDA tex=%u(%gx%g) ta=%d", item->state.texture, item->state.texture_width, item->state.texture_height, item->state.texture_alpha);
            }
        }
    }
    batch_flush();   /* ultimo lote del OT, con los globales del ultimo item */
    probe_in_ot = 0;
    queue_prev_item = NULL;
    alpha_pass = ALPHA_PASS_ALL;
    ot_writes_depth = 0;
    for (i = 0; i < transparent_count; i++) {
        free(transparent_queue[i].vertices);
        transparent_queue[i].vertices = NULL;
    }
    restore_frame_state(&live);
    transparent_count = 0;
    active_target = saved_target;
    gpu_mark(GPUCAT_DIRECT);
}

void pcRendererFlushTransparent(void) { batch_flush(); flush_transparent(0); }
void pcRendererFlushTransparentI(void) { batch_flush(); flush_transparent(1); }

/* ---- Sombras: volumen (prisma) dibujado en la mascara, luego oscurecimiento de la pantalla ---------------------------- */

void pcRendererShadowBegin(void)
{
    batch_flush();
    gpu_mark(GPUCAT_SHADOW);
    gl_shadow_invalidate();
    if (!ready) return;
    active_target = TARGET_MASK;
    glBindFramebuffer(GL_FRAMEBUFFER, mask_framebuffer);
    glViewport(0, 0, render_width, render_height);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);   /* sprite RGBAQ=0 sobre toda la pantalla en FRAME_2 */
    gl_shadow_invalidate();
}

void pcRendererShadowEnd(void)
{
    batch_flush();
    gl_shadow_invalidate();
    if (!ready) return;
    active_target = TARGET_SCREEN;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    gl_shadow_invalidate();
    gpu_mark(GPUCAT_DIRECT);
}

/* Ps2ShadowDraw: sprite con la mascara como textura (MODULATE con RGB = shade, TCC=1, alfa de 1 bit expandido por TEXA), prueba
 * de alfa GREATER 0, sin Z, mezcla ALPHA_2 = (Cd - Cs); despues el rectangulo de la mascara se limpia a 0. */
static void shadow_compose_impl(float x0, float y0, float x1, float y1, int shade)
{
    batch_flush();
    PcNativeVertex v[6];
    PcNativeDrawState st;
    GsBlend saved_blend = gs_blend;
    int saved_target = active_target;
    int cx0, cy0, cx1, cy1, i;
    static const unsigned char corner[6] = { 0, 1, 2, 0, 2, 3 };
    if (!ready || !(x1 > x0) || !(y1 > y0)) return;
    if (shade > 255) shade = 255;

    if (shade > 0) {
        memset(v, 0, sizeof(v));
        for (i = 0; i < 6; i++) {
            float x = (corner[i] == 0 || corner[i] == 3) ? x0 : x1;
            float y = (corner[i] < 2) ? y0 : y1;
            v[i].x = x; v[i].y = y; v[i].z = 0.0f;
            v[i].r = v[i].g = v[i].b = (float)shade / 255.0f;
            v[i].a = 1.0f;
            v[i].u = x;                                  /* texels de una mascara de 640x480 ... */
            v[i].v = (float)output_height - y;           /* ... con el origen de GL abajo */
            v[i].q = 1.0f;
        }
        memset(&st, 0, sizeof(st));
        st.texture = mask_target;
        st.texture_width = (float)output_width;
        st.texture_height = (float)output_height;
        st.texture_function = 0;
        st.texture_alpha = 1;
        st.textured = 1;
        st.blend = 1;
        st.immediate = 1;
        st.alpha_test = 1;
        st.alpha_ref = 0.004f;
        st.screen_space = 1;                             /* depth_test = 0: ZTST ALWAYS, ZMSK = 1 */
        {
            static const PcBlendEquation shadow_fill = { PC_BLEND_CD, PC_BLEND_CS, PC_BLEND_FIX, PC_BLEND_ZERO, 128 };   /* (Cd - Cs) * FIX/128 */
            blend_decode(&shadow_fill, &gs_blend);
        }
        active_target = TARGET_SCREEN;
        draw_immediate(v, 6, &st, GL_TRIANGLES);
        batch_flush();
        gs_blend = saved_blend;
        active_target = saved_target;
    }

    /* limpiar el rectangulo usado (sprite RGBAQ=0 sobre FRAME_2) */
    cx0 = (int)floorf(x0 * (float)render_width / (float)output_width);
    cx1 = (int)ceilf(x1 * (float)render_width / (float)output_width);
    cy0 = (int)floorf(y0 * (float)render_height / (float)output_height);
    cy1 = (int)ceilf(y1 * (float)render_height / (float)output_height);
    if (cx0 < 0) cx0 = 0;
    if (cy0 < 0) cy0 = 0;
    if (cx1 > render_width) cx1 = render_width;
    if (cy1 > render_height) cy1 = render_height;
    if (cx1 > cx0 && cy1 > cy0) {
        glBindFramebuffer(GL_FRAMEBUFFER, mask_framebuffer);
        glViewport(0, 0, render_width, render_height);
        glEnable(GL_SCISSOR_TEST);
        glScissor(cx0, render_height - cy1, cx1 - cx0, cy1 - cy0);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_FRAMEBUFFER, saved_target == TARGET_MASK ? mask_framebuffer : framebuffer);
    }
    gl_shadow_invalidate();
}

/* perf_log: texturas subidas (cantidad y KB de RGBA) desde la ultima llamada, y resolucion interna de render actual */
void pcRendererPerfInfo(char* out, int size)
{
    snprintf(out, (size_t)size, "GL vendor: %s\nGL renderer: %s\nGL version: %s\nrender %dx%d  output %dx%d",
             (const char*)glGetString(GL_VENDOR), (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION),
             render_width, render_height, output_width, output_height);
}

void pcRendererPerfTake(unsigned* uploads, unsigned* kb, int* rw, int* rh)
{
    *uploads = perf_tex_uploads; *kb = perf_tex_kb; *rw = render_width; *rh = render_height;
    perf_tex_uploads = perf_tex_kb = 0; (void)perf_draw_calls;
}

void pcRendererShadowCompose(float x0, float y0, float x1, float y1, int shade)
{
    batch_flush();
    gpu_mark(GPUCAT_SHADOW);
    shadow_compose_impl(x0, y0, x1, y1, shade);
    gpu_mark(GPUCAT_DIRECT);
}

static void remember_texture(GLuint id, int width, int height, int translucent)
{
    int i;
    for (i = 0; i < native_texture_count; i++) {
        if (native_textures[i].id == id) {
            native_textures[i].width = width;
            native_textures[i].height = height;
            native_textures[i].translucent = translucent;
            return;
        }
    }
    if (native_texture_count == native_texture_capacity) {
        int cap = native_texture_capacity ? native_texture_capacity * 2 : 64;
        NativeTextureInfo* grown = (NativeTextureInfo*)realloc(native_textures, (size_t)cap * sizeof(*grown));
        if (!grown) return;
        native_textures = grown;
        native_texture_capacity = cap;
    }
    native_textures[native_texture_count].id = id;
    native_textures[native_texture_count].width = width;
    native_textures[native_texture_count].height = height;
    native_textures[native_texture_count].translucent = translucent;
    native_texture_count++;
}

/* Alfa de textura en bytes (0x80 de la GS = 255): no opaco es cualquier valor por debajo de 254. */
static int rgba_has_partial_alpha(const unsigned char* rgba, int width, int height)
{
    size_t i, n = (size_t)width * (size_t)height;
    for (i = 0; i < n; i++) {
        unsigned char a = rgba[i * 4 + 3];
        if (a < 254) return 1;
    }
    return 0;
}

/* Diagnostico: histograma del alfa de las primeras texturas subidas (para ver con que alfa llegan las mascaras de texto) */
static void log_texture_alpha(const char* what, GLuint id, const unsigned char* rgba, int width, int height)
{
    static int logged;
    size_t i, n = (size_t)width * (size_t)height, zero = 0, partial = 0;
    if (!pcLogDebug() || logged >= 900) return;   /* ademas evita recorrer todos los pixeles de cada textura subida */
    logged++;
    for (i = 0; i < n; i++) {
        unsigned char a = rgba[i * 4 + 3];
        if (a == 0) zero++; else if (a < 254) partial++;
    }
    pcLog("texture alpha (%s): id=%u %dx%d zero=%zu partial=%zu opaque=%zu", what, (unsigned)id, width, height, zero, partial, n - zero - partial);
}

static int texture_is_translucent(GLuint id)
{
    int i;
    for (i = 0; i < native_texture_count; i++)
        if (native_textures[i].id == id) return native_textures[i].translucent;
    return 1;   /* desconocida: se asume translucida (un dibujado de mas, nunca de menos) */
}

void pcRendererSetTextureLogicalSize(unsigned int texture, int width, int height)
{
    int i;
    for (i = 0; i < native_texture_count; i++) {
        if (native_textures[i].id == texture) {
            native_textures[i].width = width;
            native_textures[i].height = height;
            return;
        }
    }
}

unsigned int pcRendererLoadTextureRGBA(const unsigned char* rgba, int width, int height, int linear)
{
    GLuint texture = 0;
    batch_flush();
    if (!ready || !rgba || width <= 0 || height <= 0) return 0;
    while (glGetError() != 0) {}   /* errores anteriores de otro codigo: no se atribuyen a esta subida */
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    perf_tex_uploads++; perf_tex_kb += (unsigned)(width * height / 256);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    {
        /* Verificacion de la subida: si el driver falla (p. ej. memoria de video llena por otro programa) la textura queda sin datos y,
         * cacheada, se veria vacia hasta cambiar de sala. Con error se descarta y se devuelve 0: el cargador no la guarda y el juego
         * la vuelve a pedir en el siguiente frame. tex_verify=1 ademas lee la textura de vuelta y la compara (bloquea la GPU: opcional). */
        static int verify = -1;
        GLenum err = glGetError();
        int bad = err != 0;
        if (verify < 0) verify = pcIniGetInt("tex_verify", 0) != 0;
        if (!bad && verify) {
            unsigned char* back = (unsigned char*)malloc((size_t)width * (size_t)height * 4u);
            if (back) {
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, back);
                if (glGetError() != 0 || memcmp(back, rgba, (size_t)width * (size_t)height * 4u) != 0) { bad = 1; err = 0xFFFF; }
                free(back);
            }
        }
        if (bad) {
            char detail[96];
            snprintf(detail, sizeof(detail), "glerr=0x%x %dx%d", (unsigned)err, width, height);
            pcPerfEvent("texture_upload_failed", 0.0, detail);
            glBindTexture(GL_TEXTURE_2D, 0);
            glDeleteTextures(1, &texture);
            return 0;
        }
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    remember_texture(texture, width, height, rgba_has_partial_alpha(rgba, width, height));
    ot_back_register_texture(texture, rgba, width, height);
    log_texture_alpha("load", texture, rgba, width, height);
    return texture;
}

/* ---- Superficie de render-to-texture -------------------------------------------------------------------------------
 * En la PS2 el juego copiaba la pantalla (reducida) a otra zona de VRAM (FRAME_2 / FBP 476) y despues la usaba como textura
 * de 256x256. Aqui esa zona es una textura propia con su FBO: capturar = blit con escala desde el FBO de la escena. */
#define RENDER_TEXTURE_SIZE 256
static unsigned render_texture_copies, render_texture_binds;

static int pcRendererRenderTextureScale(void)
{
    if (render_texture_scale < 0) {
        render_texture_scale = pcIniGetInt("render_texture_scale", 2);
        if (render_texture_scale < 1) render_texture_scale = 1;
        if (render_texture_scale > 4) render_texture_scale = 4;
        pcLog("native renderer: render_texture_scale=%dx (logical UV dimensions unchanged)", render_texture_scale);
    }
    return render_texture_scale;
}

static int ensure_render_texture(void)
{
    GLenum status;
    int scale, size;
    if (render_texture) return 1;
    if (!ready) return 0;
    scale = pcRendererRenderTextureScale();
    size = RENDER_TEXTURE_SIZE * scale;
    glGenTextures(1, &render_texture);
    glBindTexture(GL_TEXTURE_2D, render_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glGenFramebuffers(1, &render_texture_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, render_texture_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, render_texture, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        pcLog("native renderer: render-texture FBO incomplete (0x%04x)", (unsigned int)status);
        glDeleteFramebuffers(1, &render_texture_fbo);
        glDeleteTextures(1, &render_texture);
        render_texture = render_texture_fbo = 0;
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glViewport(0, 0, render_width, render_height);
        return 0;
    }
    /* El tamaño registrado es lógico; el almacenamiento GL es size x size. */
    remember_texture(render_texture, RENDER_TEXTURE_SIZE, RENDER_TEXTURE_SIZE, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, render_width, render_height);
    gl_shadow_invalidate();
    return 1;
}

/* Copia el FBO de escena a una textura GPU. El factor escala solo el almacenamiento físico. */
static void copy_to_render_texture_impl(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1)
{
    float kx, ky;
    int scale;
    batch_flush();
    if (!ensure_render_texture()) return;
    scale = pcRendererRenderTextureScale();
    kx = (float)render_width / 640.0f;
    ky = (float)render_height / 480.0f;
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, render_texture_fbo);
    glBlitFramebuffer((GLint)(sx0 * kx), render_height - (GLint)(sy0 * ky),
                      (GLint)(sx1 * kx), render_height - (GLint)(sy1 * ky),
                      dx0 * scale, dy0 * scale, dx1 * scale, dy1 * scale,
                      GL_COLOR_BUFFER_BIT, GL_LINEAR);
    render_texture_copies++;
    if (render_texture_copies <= 8 || render_texture_copies % 120 == 0)
        pcLog("native renderer: render-texture GPU blit #%u src=(%d,%d)-(%d,%d) dst=(%d,%d)-(%d,%d) scale=%dx (binds %u)",
              render_texture_copies, sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, scale, render_texture_binds);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    if (scissor_enabled) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(scissor_rect[0], scissor_rect[1], scissor_rect[2], scissor_rect[3]);
    }
    glViewport(0, 0, render_width, render_height);
    gl_shadow_invalidate();
}

void pcRendererCopyScreenToRenderTexture(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1)
{
    batch_flush();
    gpu_mark(GPUCAT_RTT);
    copy_to_render_texture_impl(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1);
    gpu_mark(GPUCAT_DIRECT);
}

/* Copia una franja de un TIM2 renderizado a una unica textura GL persistente.
 * width/height son dimensiones lógicas; el almacenamiento físico usa render_texture_scale. */
/* ---- Copia a textura por draw ----------------------------------------------------------------------------
 * Ruta paralela a glBlitFramebuffer, activable por INI. La copia por blit costaba 3-6 ms de GPU por banda aunque la textura destino
 * fuera de 1024^2 o de 2048^2 y sin esperas de CPU (log 5eb925c7), asi que no era trabajo por pixel. Aqui se dibuja un triangulo
 * que cubre el rectangulo destino y el fragmento muestrea la pantalla con el MISMO mapeo que el blit: centro de cada pixel destino
 * -> coordenada de origen = origen + (px+0.5)*(ancho_origen/ancho_destino), con el eje Y invertido, filtro LINEAR y borde fijado. */
static GLuint rtt_program, rtt_vao;
static GLint rtt_u_map, rtt_u_org, rtt_u_size;

static int rtt_draw_prepare(void)
{
    static const char* vs_src =
        "#version 330 core\n"
        "void main(){ vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2)); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
    static const char* fs_src =
        "#version 330 core\nuniform sampler2D uSrc; uniform vec4 uMap; uniform vec2 uOrg; uniform vec2 uSize; out vec4 o;\n"
        "void main(){ vec2 l=gl_FragCoord.xy-uOrg; vec2 s=vec2(uMap.x+l.x*uMap.z, uMap.y-l.y*uMap.w); o=texture(uSrc,s/uSize); }\n";
    if (!rtt_program) {
        GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src), fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
        GLint ok = 0;
        if (!vs || !fs) return 0;
        rtt_program = glCreateProgram();
        glAttachShader(rtt_program, vs);
        glAttachShader(rtt_program, fs);
        glLinkProgram(rtt_program);
        glGetProgramiv(rtt_program, GL_LINK_STATUS, &ok);
        glDeleteShader(vs);
        glDeleteShader(fs);
        if (!ok) { glDeleteProgram(rtt_program); rtt_program = 0; pcLog("native renderer: rtt: link failed, se usa glBlitFramebuffer"); return 0; }
        glUseProgram(rtt_program);
        glUniform1i(glGetUniformLocation(rtt_program, "uSrc"), 0);
        rtt_u_map = glGetUniformLocation(rtt_program, "uMap");
        rtt_u_org = glGetUniformLocation(rtt_program, "uOrg");
        rtt_u_size = glGetUniformLocation(rtt_program, "uSize");
        glGenVertexArrays(1, &rtt_vao);
    }
    return rtt_program != 0;
}

/* Rectangulo destino (dx,dy,dw,dh) de la textura que esta en el FBO de dibujo; origen: esquina (sx0,sy0) con sy0 > sy1 (mismo
 * convenio invertido que el blit), tamano sw x sh en pixeles de la pantalla. Devuelve 0 si no pudo (se usa el blit). */
static int rtt_draw_copy(int dx, int dy, int dw, int dh, int sx0, int sy0, int sx1, int sy1)
{
    if (!rtt_draw_prepare() || dw <= 0 || dh <= 0) return 0;
    glViewport(dx, dy, dw, dh);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(rtt_program);
    glUniform4f(rtt_u_map, (float)sx0, (float)sy0, (float)(sx1 - sx0) / (float)dw, (float)(sy0 - sy1) / (float)dh);
    glUniform2f(rtt_u_org, (float)dx, (float)dy);
    glUniform2f(rtt_u_size, (float)render_width, (float)render_height);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, color_target);
    glBindVertexArray(rtt_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    gl_shadow_invalidate();
    return 1;
}

static int copy_rect_to_texture_impl(unsigned int* texture, int x, int y, int w, int h,
                                      int image_width, int image_height)
{
    float kx, ky;
    int vw, vh, scale, known = 0, oldw = 0, oldh = 0, i;
    GLuint id;
    batch_flush();             /* lo agrupado debe estar ya en el framebuffer antes de copiarlo */
    gl_shadow_invalidate();    /* esta copia cambia FBO, viewport, scissor y mascara de color fuera de apply_state */
    if (!ready || texture == NULL || x < 0 || y < 0 || w <= 0 || h <= 0 ||
        image_width <= 0 || image_height <= 0 || image_width > 512 || image_height > 512)
        return 0;

    scale = pcRendererRenderTextureScale();
    if (image_width * scale > 2048 || image_height * scale > 2048) return 0;
    vw = (x + w > 640) ? 640 - x : w;
    vh = (y + h > 480) ? 480 - y : h;
    if (vw < 0) vw = 0;
    if (vh < 0) vh = 0;

    id = (GLuint)*texture;
    if (id == 0) {
        glGenTextures(1, &id);
        if (id == 0) return 0;
        *texture = (unsigned int)id;
    }

    for (i = 0; i < native_texture_count; i++) {
        if (native_textures[i].id == id) {
            known = 1;
            oldw = native_textures[i].width;
            oldh = native_textures[i].height;
            break;
        }
    }

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, id);
    if (!known || oldw != image_width || oldh != image_height) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, image_width * scale, image_height * scale,
                     0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    } else if (y == 0) {
        /* Inicio de una captura nueva: el contenido anterior ya no sirve (la limpieza de y==0 rellena TODA la textura). Se vuelve a
         * especificar con datos NULL ("orphaning"), de modo que el driver pueda dar almacenamiento nuevo si el viejo sigue en uso por
         * los draws del frame anterior, en vez de esperar a que la GPU termine de leerlo. El resultado es identico. */
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, image_width * scale, image_height * scale,
                     0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }

    if (!render_copy_fbo) glGenFramebuffers(1, &render_copy_fbo);
    if (!render_copy_fbo) return 0;

    kx = (float)render_width / 640.0f;
    ky = (float)render_height / 480.0f;
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, render_copy_fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, id, 0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        if (scissor_enabled) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(scissor_rect[0], scissor_rect[1], scissor_rect[2], scissor_rect[3]);
        }
        glViewport(0, 0, render_width, render_height);
        return 0;
    }

    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gpu_mark(GPUCAT_RTT_CLEAR);
    if (y == 0) {
        /* Cada captura comienza con negro; las filas 480..511 permanecen negras. */
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    gpu_mark(GPUCAT_RTT_BLIT);
    if (vw > 0 && vh > 0) {
        double cpu_t0 = gpu_profile_on() ? pcGameProfileNowMs() : 0.0;
        if (!rtt_draw_copy(x * scale, y * scale, vw * scale, vh * scale,
                           (GLint)(x * kx), render_height - (GLint)(y * ky),
                           (GLint)((x + vw) * kx), render_height - (GLint)((y + vh) * ky)))   /* sin programa (fallo de enlace): glBlitFramebuffer */
        glBlitFramebuffer((GLint)(x * kx), render_height - (GLint)(y * ky),
                          (GLint)((x + vw) * kx), render_height - (GLint)((y + vh) * ky),
                          x * scale, y * scale, (x + vw) * scale, (y + vh) * scale,
                          GL_COLOR_BUFFER_BIT, GL_LINEAR);
        if (gpu_profile_on()) gpu_blit_cpu_ms += pcGameProfileNowMs() - cpu_t0;
    }

    /* En el buffer PS2 cada texel RGB32 se entrega con A=0x80, equivalente a GL alpha=1. Solo hace falta en el rectangulo recien
     * copiado: el resto de la textura ya tiene alfa=1 (la limpieza de y==0 pone RGBA=(0,0,0,1) y las bandas anteriores ya
     * repusieron su alfa), asi que el resultado es identico a limpiar toda la textura en cada banda, con menos relleno. */
    gpu_mark(GPUCAT_RTT_ALPHA);
    if (vw > 0 && vh > 0) {
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glEnable(GL_SCISSOR_TEST);
        glScissor(x * scale, y * scale, vw * scale, vh * scale);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    if (scissor_enabled) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(scissor_rect[0], scissor_rect[1], scissor_rect[2], scissor_rect[3]);
    }
    glViewport(0, 0, render_width, render_height);
    remember_texture(id, image_width, image_height, 0);
    return 1;
}

int pcRendererCopyScreenRectToTexture(unsigned int* texture, int x, int y, int w, int h, int image_width, int image_height)
{
    int result;
    batch_flush();
    gpu_mark(GPUCAT_RTT);
    result = copy_rect_to_texture_impl(texture, x, y, w, h, image_width, image_height);
    gpu_mark(GPUCAT_DIRECT);
    return result;
}

/* Lee el rectangulo (x,y,w,h) de la pantalla de juego (pixeles de 640x480 de la GS, y hacia abajo) a RGBA8, fila 0 arriba.
 * Lo que cae fuera de la pantalla queda negro. */
static unsigned store_texture, store_fbo;

int pcRendererReadScreenRect(int x, int y, int w, int h, unsigned char* rgba)
{
    float kx, ky;
    int vw, vh;
    batch_flush();
    if (!ready || rgba == NULL || w <= 0 || h <= 0 || w > 512 || h > 512 || x < 0 || y < 0) return 0;
    if (!store_texture) {
        glGenTextures(1, &store_texture);
        glBindTexture(GL_TEXTURE_2D, store_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, 512, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenFramebuffers(1, &store_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, store_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, store_texture, 0);
    }
    kx = (float)render_width / 640.0f;
    ky = (float)render_height / 480.0f;
    vw = (x + w > 640) ? 640 - x : w;
    vh = (y + h > 480) ? 480 - y : h;
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, store_fbo);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (vw > 0 && vh > 0) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        glBlitFramebuffer((GLint)(x * kx), render_height - (GLint)(y * ky), (GLint)((x + vw) * kx), render_height - (GLint)((y + vh) * ky),
                          0, 0, vw, vh, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, store_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    {   /* glReadPixels devuelve la fila 0 abajo: la fila 0 de la region (arriba en la pantalla) se copio a la fila 0 del FBO,
         * que es justo la que sale primero, asi que no hace falta voltear. */
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    gl_shadow_invalidate();
    return 1;
}

/* Copia una captura de pantalla directamente a una textura GL persistente.
 * Conserva el recorte/orientacion de pcRendererReadScreenRect, pero elimina glReadPixels.
 * La ruta GS StoreRenderTex fuerza alfa 0x80 (opaco), equivalente a alfa GL = 1. */

void pcRendererBindRenderTexture(void)
{
    batch_flush();
    if (!ensure_render_texture()) return;
    render_texture_binds++;
    if (render_texture_binds <= 8 && render_texture_copies == 0)
        pcLog("native renderer: render texture bound before any copy (bind #%u): it is still empty", render_texture_binds);
    pcRendererBindTexture(render_texture);
    pcRendererSetTextureCombine(0 /* MODULATE */, 0);   /* rama final del antiguo bind de textura PS2: TCC=0 */
}

int pcRendererUpdateTextureRGBA(unsigned int texture, const unsigned char* rgba, int width, int height)
{
    int i;
    batch_flush();
    if (!ready || texture == 0 || rgba == NULL || width <= 0 || height <= 0)
        return 0;

    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (i = 0; i < native_texture_count; i++) {
        if (native_textures[i].id == (GLuint)texture) {
            if (native_textures[i].width != width || native_textures[i].height != height) {
                perf_tex_uploads++; perf_tex_kb += (unsigned)(width * height / 256);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
                native_textures[i].width = width;
                native_textures[i].height = height;
            } else {
                perf_tex_uploads++; perf_tex_kb += (unsigned)(width * height / 256);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            }
            native_textures[i].translucent = rgba_has_partial_alpha(rgba, width, height);
            log_texture_alpha("update", (GLuint)texture, rgba, width, height);
            if (current_texture == (GLuint)texture) {
                current_texture_width = (float)width;
                current_texture_height = (float)height;
            }
            return 1;
        }
    }
    return 0;
}

/* CLAUDE-FIX: las transparencias se encolan y se pintan en el flush; si una textura se reemplazaba (misma Gindex con otro
 * contenido, p.ej. 2222000) antes del flush, glDeleteTextures dejaba al draw encolado con un id muerto o reutilizado
 * (sin textura / textura equivocada). Ahora el borrado real se difiere al inicio del siguiente frame. */
static GLuint* pending_delete;
static int pending_delete_count, pending_delete_capacity;

static void flush_pending_deletes(void)
{
    if (pending_delete_count > 0) glDeleteTextures(pending_delete_count, pending_delete);
    pending_delete_count = 0;
}

void pcRendererDeleteTexture(unsigned int texture)
{
    GLuint t = (GLuint)texture;
    int i;
    batch_flush();
    ot_back_forget_texture(t);
    if (t) {
        if (pending_delete_count == pending_delete_capacity) {
            int cap = pending_delete_capacity ? pending_delete_capacity * 2 : 64;
            GLuint* grown = (GLuint*)realloc(pending_delete, (size_t)cap * sizeof(*grown));
            if (grown) { pending_delete = grown; pending_delete_capacity = cap; }
        }
        if (pending_delete_count < pending_delete_capacity) pending_delete[pending_delete_count++] = t;
        else glDeleteTextures(1, &t);
    }
    for (i = 0; i < native_texture_count; i++) {
        if (native_textures[i].id == t) {
            native_textures[i] = native_textures[--native_texture_count];
            break;
        }
    }
    if (current_texture == t) pcRendererBindTexture(0);
}

void pcRendererBindTexture(unsigned int texture)
{
    int i;
    current_texture = (GLuint)texture;
    current_texture_width = current_texture_height = 1.0f;
    for (i = 0; i < native_texture_count; i++) {
        if (native_textures[i].id == current_texture) {
            current_texture_width = (float)native_textures[i].width;
            current_texture_height = (float)native_textures[i].height;
            break;
        }
    }
}

unsigned int pcRendererCurrentTexture(void)
{
    return (unsigned int)current_texture;
}

void pcRendererCurrentTextureSize(float* width, float* height)
{
    if (width) *width = current_texture_width;
    if (height) *height = current_texture_height;
}

int pcRendererGetOutputSize(int* w, int* h)
{
    if (w) *w = output_width;
    if (h) *h = output_height;
    return ready;
}

/* CLAUDE-NOTE[N1]: el blit de abajo copia el FBO tal cual; no hay ninguna comprobacion (glGetError, glReadPixels) que diga
 * si el FBO tiene contenido. Es el mejor sitio para volcar un pixel/frame cuando se depure la pantalla negra. */
/* BMP de 24 bits desde filas RGBA de GL (de abajo arriba, como BMP). shrink = 1 (tal cual) o 2 (promedio 2x2). */
static int write_bmp(const char* name, const unsigned char* px, int width, int height, int shrink)
{
    int w = width / shrink, h = height / shrink, x, y;
    int row_bytes = w * 3, pad = (4 - (row_bytes & 3)) & 3;
    unsigned int fsize = (unsigned int)(54 + (row_bytes + pad) * h);
    unsigned char hdr[54], zero[4] = { 0, 0, 0, 0 };
    FILE* f = fopen(name, "wb");
    if (!f) return 0;
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    memcpy(hdr + 2, &fsize, 4);
    hdr[10] = 54; hdr[14] = 40;
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    hdr[26] = 1; hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            unsigned int sum[3] = { 0, 0, 0 };
            int dx, dy;
            unsigned char bgr[3];
            for (dy = 0; dy < shrink; dy++)
                for (dx = 0; dx < shrink; dx++) {
                    const unsigned char* q = px + ((size_t)(y * shrink + dy) * (size_t)width + (size_t)(x * shrink + dx)) * 4;
                    sum[0] += q[0]; sum[1] += q[1]; sum[2] += q[2];
                }
            bgr[0] = (unsigned char)(sum[2] / (unsigned)(shrink * shrink));
            bgr[1] = (unsigned char)(sum[1] / (unsigned)(shrink * shrink));
            bgr[2] = (unsigned char)(sum[0] / (unsigned)(shrink * shrink));
            fwrite(bgr, 1, 3, f);
        }
        if (pad) fwrite(zero, 1, (size_t)pad, f);
    }
    fclose(f);
    return 1;
}

/* Captura en rafaga (tecla F8): los N frames consecutivos siguientes se guardan como recvx_burst_K.bmp a media resolucion, para
 * ver artefactos que duran un solo frame (una captura de pantalla normal no los pilla). */
void pcRendererCaptureBurst(int frames)
{
    burst_remaining = frames > 0 ? frames : 0;
    burst_index = 0;
    pcLog("native renderer: burst capture of %d frames requested", burst_remaining);
}

/* Diagnostico (desactivado por defecto): RECVX_FRAME_DUMP=N mide el color medio del FBO cada 120 frames y guarda hasta N
 * volcados como recvx_frame_N.bmp. La rafaga F8 va siempre aparte. */
static void debug_dump_frame(void)
{
    static int dumps;
    static int max_dumps = -1;
    static int frame_dump_enabled;
    unsigned char* px;
    size_t n, i;
    double sum[3] = {0, 0, 0};
    unsigned nonblack = 0;
    if (max_dumps < 0) {
        const char* env = getenv("RECVX_FRAME_DUMP");
        max_dumps = env ? atoi(env) : 0;
        if (max_dumps < 0) max_dumps = 0;
        frame_dump_enabled = env != NULL;
    }
    if (burst_remaining <= 0 && (!frame_dump_enabled || frame_number % 120u != 119u)) return;
    if (burst_remaining > 0 && burst_wait > 0) { burst_wait--; return; }   /* burst_every: este frame de la rafaga se salta */
    n = (size_t)render_width * (size_t)render_height;
    px = (unsigned char*)malloc(n * 4);
    if (!px) return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, render_width, render_height, GL_RGBA, GL_UNSIGNED_BYTE, px);
    if (burst_remaining > 0) {
        char name[64];
        snprintf(name, sizeof(name), "recvx_burst_%d.bmp", burst_index);
        if (write_bmp(name, px, render_width, render_height, 2))
            pcLog("native renderer: burst frame %d (renderer frame %llu, draws=%u, queued=%u) -> %s",
                  burst_index, (unsigned long long)frame_number, stat_immediate, stat_queued, name);
        burst_index++;
        burst_remaining--;
        burst_wait = burst_every - 1;
        free(px);
        return;
    }
    for (i = 0; i < n; i++) {
        sum[0] += px[i*4]; sum[1] += px[i*4+1]; sum[2] += px[i*4+2];
        if (px[i*4] | px[i*4+1] | px[i*4+2]) nonblack++;
    }
    pcLog("native frame dump: frame %llu avg rgb=(%.1f,%.1f,%.1f) nonblack=%.1f%% size=%dx%d",
          (unsigned long long)frame_number, sum[0]/(double)n, sum[1]/(double)n, sum[2]/(double)n,
          100.0 * (double)nonblack / (double)n, render_width, render_height);
    if (dumps < max_dumps) {
        char name[64];
        snprintf(name, sizeof(name), "recvx_frame_%d.bmp", dumps);
        if (write_bmp(name, px, render_width, render_height, 1)) pcLog("native frame dump: wrote %s", name);
        dumps++;
    }
    free(px);
    gl_shadow_invalidate();
}

/* Motion blur (recvx.ini: motion_blur=1, motion_blur_strength=0..90, por defecto 50): mezcla cada imagen con la anterior YA mezclada
 * (acumulacion temporal, estela exponencial) en la etapa de presentado, despues de la escena y los overlays. No toca el Z, la niebla ni
 * la aritmetica de la GS: solo lo que se ve en la ventana (las capturas F8 salen sin desenfoque). Para que los cortes de camara no
 * dejen fantasma, el peso de la imagen anterior cae a 0 donde la diferencia con la actual es enorme (> ~0.5-0.9). */
extern int pcIniGetInt(const char* key, int def);
static GLuint blur_program, blur_vao, blur_tex[2], blur_fbo[2];
static int blur_w, blur_h, blur_history, blur_valid, blur_enabled = -1, blur_strength = 50;

static int blur_prepare(void)
{
    static const char* vs_src =
        "#version 330 core\nout vec2 vUv;\n"
        "void main(){ vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2)); vUv=p; gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
    static const char* fs_src =
        "#version 330 core\nin vec2 vUv; uniform sampler2D uCur; uniform sampler2D uHist; uniform float uK; out vec4 o;\n"
        "void main(){ vec3 c=texture(uCur,vUv).rgb; vec3 h=texture(uHist,vUv).rgb; vec3 d=abs(c-h);\n"
        "  float k=uK*(1.0-smoothstep(0.5,0.9,max(d.r,max(d.g,d.b)))); o=vec4(mix(c,h,k),1.0); }\n";
    int i;
    if (!blur_program) {
        GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src), fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
        GLint ok = 0;
        if (!vs || !fs) return 0;
        blur_program = glCreateProgram();
        glAttachShader(blur_program, vs);
        glAttachShader(blur_program, fs);
        glLinkProgram(blur_program);
        glGetProgramiv(blur_program, GL_LINK_STATUS, &ok);
        glDeleteShader(vs);
        glDeleteShader(fs);
        if (!ok) { glDeleteProgram(blur_program); blur_program = 0; pcLog("native renderer: motion blur: link failed"); return 0; }
        glUseProgram(blur_program);
        glUniform1i(glGetUniformLocation(blur_program, "uCur"), 0);
        glUniform1i(glGetUniformLocation(blur_program, "uHist"), 1);
        glGenVertexArrays(1, &blur_vao);
    }
    if (blur_w != render_width || blur_h != render_height) {
        if (blur_fbo[0]) glDeleteFramebuffers(2, blur_fbo);
        if (blur_tex[0]) glDeleteTextures(2, blur_tex);
        glGenTextures(2, blur_tex);
        glGenFramebuffers(2, blur_fbo);
        for (i = 0; i < 2; i++) {
            glBindTexture(GL_TEXTURE_2D, blur_tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, render_width, render_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, blur_fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blur_tex[i], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                gl_shadow_invalidate();
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                pcLog("native renderer: motion blur: framebuffer incomplete");
                return 0;
            }
        }
        blur_w = render_width;
        blur_h = render_height;
        blur_valid = 0;
        blur_history = 0;
    }
    gl_shadow_invalidate();
    return 1;
}

/* Devuelve el framebuffer a leer en el presentado: el mezclado (y deja la mezcla como historia) o el de la escena. */
static GLuint blur_apply(void)
{
    int out;
    if (blur_enabled < 0) {
        blur_enabled = pcIniGetInt("motion_blur", 0) != 0;
        blur_strength = pcIniGetInt("motion_blur_strength", 50);
        if (blur_strength < 0) blur_strength = 0;
        if (blur_strength > 90) blur_strength = 90;
        pcLog("native renderer: motion blur %s (intensidad %d%%)", blur_enabled ? "activo" : "desactivado", blur_strength);
    }
    if (!blur_enabled || !blur_prepare()) return framebuffer;

    out = 1 - blur_history;
    glBindFramebuffer(GL_FRAMEBUFFER, blur_fbo[out]);
    glViewport(0, 0, render_width, render_height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(blur_program);
    glUniform1f(glGetUniformLocation(blur_program, "uK"), blur_valid ? (float)blur_strength / 100.0f : 0.0f);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, blur_tex[blur_history]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, color_target);
    glBindVertexArray(blur_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    blur_history = out;
    blur_valid = 1;
    gl_shadow_invalidate();
    return blur_fbo[out];
}

/* INI present_dither=1 (opt-in, defecto 0): la imagen final se presenta con un pase de shader en vez de glBlitFramebuffer y se le suma un
 * dither ordenado Bayer 8x8 en pixeles de la ventana, de +-(amplitud/2) niveles de 8 bits (present_dither_amp, en %, defecto 100). El mapeo es el
 * mismo del blit (LINEAR, sin voltear). Solo sirve de algo con color_buffer_bits=16: sobre un buffer de 8 bits los escalones ya estan en la fuente.
 * Con blur de movimiento activo se usa el blit.
 * INI present_ntsc=1 (opt-in): antes del dither, convierte los colores de NTSC (primarios y blanco D65, gamma 2.2) a sRGB (gamma 2.4), mezclado al
 * present_ntsc_pct % (defecto 100). Es el shader "ntsc-colors" de libretro (colorspace-tools.h, de Asmodean/PsxFX y SimoneT, GPL v2+): las matrices y
 * la secuencia NTSC() -> XYZtoSRGB() -> DecodeGamma(2.4) son las del original. */
static GLuint post_program, post_vao;
static GLint post_u_org, post_u_vp, post_u_amp, post_u_ntsc, post_u_mode, post_u_bri, post_u_con, post_u_gam;

static int post_prepare(void)
{
    static const char* vs_src =
        "#version 330 core\n"
        "void main(){ vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2)); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
    static const char* fs_src =
        "#version 330 core\nuniform sampler2D uSrc; uniform vec2 uOrg; uniform vec2 uVp; uniform float uAmp; uniform float uNtsc; uniform int uMode; uniform float uBri, uCon, uGam; out vec4 o;\n"
        "vec3 decodeGamma(vec3 c, float g){ c=clamp(c,0.0,1.0); vec3 lo=c*12.92; vec3 hi=1.055*pow(c,vec3(1.0/g))-0.055;\n"
        "  return vec3(c.r<=0.00313066844250063?lo.r:hi.r, c.g<=0.00313066844250063?lo.g:hi.g, c.b<=0.00313066844250063?lo.b:hi.b); }\n"
        "vec3 ntscToSrgb(vec3 c){\n"
        "  const mat3x3 toXyz=mat3x3(0.6068909,0.1735011,0.2003480, 0.2989164,0.5865990,0.1144845, 0.0000000,0.0660957,1.1162243);\n"
        "  const mat3x3 toSrgb=mat3x3(3.2404542,-1.5371385,-0.4985314, -0.9692660,1.8760108,0.0415560, 0.0556434,-0.2040259,1.0572252);\n"
        "  vec3 v=pow(max(c,vec3(0.0)),vec3(2.2)); vec3 xyz=v*toXyz; return decodeGamma(xyz*toSrgb,2.4); }\n"
        "float bayer8(ivec2 p){ int x=p.x&7, y=p.y&7, a=x^y;\n"
        "  int v=((a&1)<<5)|((y&1)<<4)|((a&2)<<2)|((y&2)<<1)|((a&4)>>1)|((y&4)>>2); return (float(v)+0.5)/64.0; }\n"
        "void main(){ vec2 uv=(gl_FragCoord.xy-uOrg)/uVp; vec3 c=texture(uSrc,uv).rgb;\n"
        "  if(uNtsc>0.0) c=mix(c,ntscToSrgb(c),uNtsc);\n"
        "  if(uMode==1) c=clamp((c*255.0-16.0)/219.0,0.0,1.0); else if(uMode==2) c=c*(219.0/255.0)+(16.0/255.0);\n"
        "  c=clamp((c-vec3(0.5))*uCon+vec3(0.5+uBri),0.0,1.0); c=pow(c,vec3(1.0/max(uGam,0.01)));\n"
        "  c+=(bayer8(ivec2(gl_FragCoord.xy))-0.5)*uAmp/255.0; o=vec4(c,1.0); }\n";
    if (!post_program) {
        GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src), fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
        GLint ok = 0;
        if (!vs || !fs) return 0;
        post_program = glCreateProgram();
        glAttachShader(post_program, vs);
        glAttachShader(post_program, fs);
        glLinkProgram(post_program);
        glGetProgramiv(post_program, GL_LINK_STATUS, &ok);
        glDeleteShader(vs);
        glDeleteShader(fs);
        if (!ok) { glDeleteProgram(post_program); post_program = 0; pcLog("native renderer: present post: link failed, se usa glBlitFramebuffer"); return 0; }
        glUseProgram(post_program);
        glUniform1i(glGetUniformLocation(post_program, "uSrc"), 0);
        post_u_org = glGetUniformLocation(post_program, "uOrg");
        post_u_vp = glGetUniformLocation(post_program, "uVp");
        post_u_amp = glGetUniformLocation(post_program, "uAmp");
        post_u_ntsc = glGetUniformLocation(post_program, "uNtsc");
        post_u_mode = glGetUniformLocation(post_program, "uMode");
        post_u_bri = glGetUniformLocation(post_program, "uBri");
        post_u_con = glGetUniformLocation(post_program, "uCon");
        post_u_gam = glGetUniformLocation(post_program, "uGam");
        glGenVertexArrays(1, &post_vao);
    }
    return post_program != 0;
}

static int present_post(int x, int y, int vw, int vh)
{
    if (!post_prepare() || vw <= 0 || vh <= 0) return 0;
    glViewport(x, y, vw, vh);
    glUseProgram(post_program);
    glUniform2f(post_u_org, (float)x, (float)y);
    glUniform2f(post_u_vp, (float)vw, (float)vh);
    glUniform1f(post_u_amp, present_dither ? present_dither_amp : 0.0f);
    glUniform1f(post_u_ntsc, present_ntsc ? present_ntsc_mix : 0.0f);
    glUniform1i(post_u_mode, RGBRange);
    glUniform1f(post_u_bri, image_brightness);
    glUniform1f(post_u_con, image_contrast);
    glUniform1f(post_u_gam, image_gamma);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, color_target);
    glBindVertexArray(post_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    return 1;
}

void pcRendererPresent(void)
{
    batch_flush();
    gl_shadow_invalidate();
    /* Native GDI overlays are composed into the same framebuffer before the final blit. */
    {
        extern const unsigned char* pcOverlayImage(int height, int* width, int* image_height);
        extern const unsigned char* pcOverlayBuildImage(int height, int* width, int* image_height);
        static unsigned int notice_texture, build_texture;
        const unsigned char* rgba;
        int iw = 0, ih = 0;
        PcNativeVertex v[6];
        PcNativeDrawState state;
        int image_index;
        int saved_scissor = scissor_enabled;
        int saved_scissor_rect[4] = { scissor_rect[0], scissor_rect[1], scissor_rect[2], scissor_rect[3] };
        int saved_depth_test = depth_override_test;
        int saved_depth_write = depth_override_write;

        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glViewport(0, 0, render_width, render_height);
        scissor_enabled = 0;
        depth_override_test = -1;
        depth_override_write = -1;

        for (image_index = 0; image_index < 2; image_index++) {
            int transparent = (image_index == 1);
            unsigned int* texture = transparent ? &build_texture : &notice_texture;
            rgba = transparent ? pcOverlayBuildImage(14, &iw, &ih) : pcOverlayImage(24, &iw, &ih);
            if (rgba == NULL || iw <= 0 || ih <= 0)
                continue;
            if (*texture == 0) {
                *texture = pcRendererLoadTextureRGBA(rgba, iw, ih, 1);
            } else {
                pcRendererUpdateTextureRGBA(*texture, rgba, iw, ih);
            }
            if (*texture == 0)
                continue;

            {
                float x0 = transparent ? (float)(output_width - iw - 8) : (float)((output_width - iw) / 2);
                float y0 = transparent ? (float)(output_height - ih - 8) : (float)((output_height - ih) / 2);
                float x1 = x0 + (float)iw;
                float y1 = y0 + (float)ih;
                static const unsigned char corner[6] = { 0, 1, 2, 0, 2, 3 };
                int k;
                for (k = 0; k < 6; k++) {
                    unsigned int c = corner[k];
                    v[k].x = (c == 0 || c == 3) ? x0 : x1;
                    v[k].y = (c < 2) ? y0 : y1;
                    v[k].z = 0.0f;
                    v[k].r = v[k].g = v[k].b = v[k].a = 1.0f;
                    v[k].u = (c == 0 || c == 3) ? 0.0f : (float)iw;
                    v[k].v = (c == 0 || c == 1) ? 0.0f : (float)ih;
                    v[k].q = 1.0f;
                    v[k].fog = 1.0f;
                }
            }

            memset(&state, 0, sizeof(state));
            state.texture = *texture;
            state.texture_width = (float)iw;
            state.texture_height = (float)ih;
            state.texture_function = transparent ? 4 : 1;
            state.texture_alpha = transparent;
            state.textured = 1;
            state.blend = transparent;
            state.premultiplied_alpha = transparent;
            state.depth_test = 0;
            state.depth_write = 0;
            state.alpha_test = 0;
            state.linear_filter = 1;
            state.screen_space = 1;
            pcRendererDrawScreenTriangles(v, 6, &state);
        }
        pcRendererFlushTransparent();
        batch_flush();
        scissor_enabled = saved_scissor;
        scissor_rect[0] = saved_scissor_rect[0];
        scissor_rect[1] = saved_scissor_rect[1];
        scissor_rect[2] = saved_scissor_rect[2];
        scissor_rect[3] = saved_scissor_rect[3];
        depth_override_test = saved_depth_test;
        depth_override_write = saved_depth_write;
    }

    SDL_Window* window;
    int ww = 0, wh = 0;
    float aspect;
    if (ready) debug_dump_frame();
    int vw, vh, x, y;
    GLuint present_source;
    if (!ready) return;

    window = SDL_GL_GetCurrentWindow();
    if (window) SDL_GetWindowSizeInPixels(window, &ww, &wh);
    if (ww <= 0 || wh <= 0) return;

    batch_flush();
    gpu_timer_end();   /* fin de la medicion de la escena: lo diferido y lo agrupado ya se enviaron */
    present_source = blur_apply();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, present_source);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    { float black = (RGBRange == 2) ? (16.0f / 255.0f) : 0.0f; glClearColor(black, black, black, 1.0f); }
    glClear(GL_COLOR_BUFFER_BIT);

    aspect = pcVideoAspect();
    vw = ww;
    vh = (int)(ww / aspect + 0.5f);
    if (vh > wh) {
        vh = wh;
        vw = (int)(wh * aspect + 0.5f);
    }
    x = (ww - vw) / 2;
    y = (wh - vh) / 2;
    if (!(post_needed() && present_source == framebuffer && present_post(x, y, vw, vh)))
        glBlitFramebuffer(0, 0, render_width, render_height,
                          x, y, x + vw, y + vh, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl_shadow_invalidate();
}

int pcRendererGetRgbRange(void)
{
    return RGBRange;
}

int pcRendererSetRgbRange(int mode)
{
    if (mode < 0 || mode > 2) {
        pcLog("native renderer: RGBRange %d invalido (0..2)", mode);
        return 0;
    }
    if (RGBRange != mode) {
        RGBRange = mode;
        pcLog("native renderer: RGBRange cambiado en vivo a %d (%s)", RGBRange,
              RGBRange == 0 ? "sin cambio" : RGBRange == 1 ? "16-235 -> 0-255" : "0-255 -> 16-235");
    }
    return 1;
}

void pcRendererGetImageAdjustments(float* brightness, float* contrast, float* gamma)
{
    if (brightness) *brightness = image_brightness;
    if (contrast) *contrast = image_contrast;
    if (gamma) *gamma = image_gamma;
}

int pcRendererSetImageAdjustments(float brightness, float contrast, float gamma)
{
    char value[32];
    if (!(brightness == brightness) || !(contrast == contrast) || !(gamma == gamma)) return 0;
    image_brightness = clamp_adjustment(brightness, -0.5f, 0.5f);
    image_contrast = clamp_adjustment(contrast, 0.0f, 2.0f);
    image_gamma = clamp_adjustment(gamma, 0.5f, 2.0f);
    snprintf(value, sizeof value, "%.3f", image_brightness); pcIniSet("image_brightness", value);
    snprintf(value, sizeof value, "%.3f", image_contrast); pcIniSet("image_contrast", value);
    snprintf(value, sizeof value, "%.3f", image_gamma); pcIniSet("image_gamma", value);
    pcLog("native renderer: imagen brillo=%.3f contraste=%.3f gamma=%.3f", image_brightness, image_contrast, image_gamma);
    return 1;
}

void pcRendererSetTextureCombine(int function, int texture_alpha)
{
    current_texture_function = (function >= 0 && function <= 3) ? function : 0;
    current_texture_alpha = texture_alpha != 0;
}

void pcRendererCurrentTextureCombine(int* function, int* texture_alpha)
{
    if (function) *function = current_texture_function;
    if (texture_alpha) *texture_alpha = current_texture_alpha;
}

void pcRendererConfigureTexture(unsigned int texture, int linear, int wrap_u, int wrap_v)
{
    GLenum wu = (wrap_u == 1 || wrap_u == 2) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    GLenum wv = (wrap_v == 1 || wrap_v == 2) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    batch_flush();
    if (!ready || texture == 0) return;
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wu);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wv);
}
