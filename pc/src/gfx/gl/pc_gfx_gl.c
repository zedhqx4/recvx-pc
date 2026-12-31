/* OpenGL 3.3 core backend of the native renderer (interface: pc_gfx.h). Everything here talks to GL; pc_renderer.c does not.
 * Slice 1: texture objects. The code was moved out of pc_renderer.c as it was; the core keeps the bookkeeping (size table,
 * translucency flag, deferred deletes, perf counters) and calls these functions at the same points as before. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pc_gl.h"
#include "pc_gfx.h"
#include "pc_platform.h"

unsigned int gfxTextureCreate(const unsigned char* rgba, int width, int height, int linear)
{
    GLuint texture = 0;
    while (glGetError() != 0) {}   /* errores anteriores de otro codigo: no se atribuyen a esta subida */
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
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
    return (unsigned int)texture;
}

void gfxTextureUpdate(unsigned int texture, const unsigned char* rgba, int width, int height, int resize)
{
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (resize) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

void gfxTextureDelete(const unsigned int* textures, int count)
{
    if (count > 0) glDeleteTextures(count, (const GLuint*)textures);
}

void gfxTextureConfigure(unsigned int texture, int linear, int wrap_u, int wrap_v)
{
    GLenum wu = (wrap_u == 1 || wrap_u == 2) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    GLenum wv = (wrap_v == 1 || wrap_v == 2) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wu);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wv);
}

/* ---- Scene targets (slice 2) ------------------------------------------------------------------------------------------ */

void gfxTargetsDestroy(GfxTargets* t)
{
    if (t->scene_fbo) glDeleteFramebuffers(1, &t->scene_fbo);
    if (t->mask_fbo) glDeleteFramebuffers(1, &t->mask_fbo);
    if (t->color) glDeleteTextures(1, &t->color);
    if (t->mask) glDeleteTextures(1, &t->mask);
    if (t->depth) glDeleteTextures(1, &t->depth);
    t->scene_fbo = t->mask_fbo = t->color = t->mask = t->depth = 0;
}

int gfxTargetsCreate(GfxTargets* t, int width, int height, int* color_bits, int z_float)
{
    GLenum status;
retry:
    gfxTargetsDestroy(t);

    glGenTextures(1, &t->color);
    glBindTexture(GL_TEXTURE_2D, t->color);
    if (*color_bits == 16) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &t->depth);
    glBindTexture(GL_TEXTURE_2D, t->depth);
    if (z_float) glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, width, height, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glGenFramebuffers(1, &t->scene_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->scene_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->color, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t->depth, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pcLog("native renderer: framebuffer incomplete (0x%04x)", (unsigned int)status);
        if (*color_bits == 16) {   /* la GPU no admite RGBA16F como destino: se reintenta con RGBA8 */
            *color_bits = 8;
            pcLog("native renderer: color_buffer_bits=16 no disponible, se usa RGBA8");
            goto retry;
        }
        return 0;
    }

    /* Mascara de sombras: mismo tamano que la escena y la MISMA textura de profundidad (ZBUF_2 = ZBUF_1 en la GS). */
    glGenTextures(1, &t->mask);
    glBindTexture(GL_TEXTURE_2D, t->mask);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &t->mask_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->mask_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->mask, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t->depth, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        pcLog("native renderer: shadow mask framebuffer incomplete (0x%04x)", (unsigned int)status);
        return 0;
    }
    return 1;
}

/* ---- Draw packet (slice 3) -------------------------------------------------------------------------------------------- */

/* Main program: vertex shader (projection of view-space / screen-space / raw GS registers) and fragment shader (texture function,
 * fog, alpha test, Z quantisation). Moved verbatim from pc_renderer.c. */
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
    "layout(location=5) in vec3 aNormal;\n"
    "uniform vec2 uTarget; uniform float uProjection; uniform vec2 uAspect; uniform vec2 uOffset;\n"
    "uniform float uNear; uniform float uFar; uniform int uScreenSpace; uniform vec2 uZbuf; uniform vec2 uTextureSize; uniform int uModelPrecise; uniform int uZInt;\n"
    /* La GS interpola color y niebla linealmente en pantalla (sin correccion de perspectiva); solo ST lleva Q */
    "noperspective out vec4 vColor; out vec2 vTexCoord; noperspective out float vFog; out float vQ;\n"
    "void main(){\n"
    /* uScreenSpace==3: vertices CRUDOS de la VU1. Mismas operaciones, en el mismo orden, que pcSubmitStrip3D en la CPU
     * (ruta CPU de los sprites): XYZ2 es punto fijo 12.4 (FTOI4 trunca a 1/16 de pixel), el Z de la GS es entero de 16 bits afin
     * en Q (FTOI0 trunca), color y niebla se saturan a 0..255 y se truncan (FTOI0), y S/Q se pasa a texels. */
    "  if(uScreenSpace==3){\n"
    "    float q=aQ; if(q>-1e-9&&q<1e-9)q=1e-9;\n"
    "    float sz=-uZbuf.x+q*-uZbuf.y;\n"
    "    float zc=(uModelPrecise!=0&&uZInt==0)?clamp(sz,0.0,65534.0):floor(clamp(sz,0.0,65534.0));\n"
    "    float depth=clamp(1.0-zc/65535.0,0.0,1.0);\n"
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
    "noperspective in vec4 vColor; in vec2 vTexCoord; noperspective in float vFog; in float vQ;\n"
    "uniform sampler2D uTexture; uniform int uTextured; uniform int uFogEnabled;\n"
    "uniform vec4 uUvClamp; uniform int uUvClampOn, uUiPremul;\n"
    "uniform vec3 uFogColor; uniform int uAlphaTest; uniform float uAlphaRef; uniform vec2 uTextureSize; uniform int uTextureFunction, uTextureAlpha, uTexturePerspective, uScreenSpace, uAlphaPass, uGsIntMod, uGsIntFog, uZFloat, uZQuant;\n"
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
    "  float zs=1.0-gl_FragCoord.z; if(uZQuant!=0)zs=floor(zs*65535.0+0.01)/65535.0; gl_FragDepth=(uZFloat!=0)?zs:1.0-zs; }\n";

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
    glBindAttribLocation(p, 5, "aNormal");
    glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        glGetProgramInfoLog(p, (GLsizei)sizeof(log), &length, log);
        pcLog("native renderer: program link failed: %.*s", (int)length, log);
        return 0;
    }
    return p;
}

static GLuint vertex_array, vertex_buffer;
static unsigned stream_cursor;                     /* primer vertice libre del buffer circular */
static GLuint program;
static GLint u_target, u_projection, u_aspect, u_offset, u_near, u_far;
static GLint u_textured, u_texture, u_fog_enabled, u_fog_color, u_alpha_test, u_alpha_ref;
static GLint u_uv_clamp, u_uv_clamp_on, u_ui_premul;
static GLint u_zquant, u_z_int, u_zbuf, u_screen_space, u_texture_size, u_texture_function, u_texture_alpha, u_texture_perspective, u_alpha_pass;
static float plane_near = 1.0f, plane_far = 65535.0f;

/* Sombra del estado GL que apply_packet fija en cada draw. En escenas de ~550 tiras por frame, 15-20 llamadas GL por tira
 * (FBO, viewport, profundidad, mezcla, culling, scissor, programa) eran la mayor parte del coste de envio, y casi todas
 * repetian el valor anterior. Solo se emite lo que cambia. Cualquier funcion que toque ese estado fuera de aqui
 * (limpiar, sombras, copias, lectura, desenfoque, presentar...) debe llamar a gfxInvalidateState() al entrar y al salir. */
typedef struct {
    int valid;
    GLuint fbo, program;
    int vw, vh;
    int depth_test, depth_mask, blend, cull, scissor;
    int premult;
    int eq, src, dst;
    float fix;
    int sc[4];
} GlShadow;
static GlShadow gls;

/* Ultimos valores subidos al programa (ver apply_packet). */
typedef struct {
    float target[2], projection, aspect[2], offset[2], fog_color[3], alpha_ref, texture_size[2], zbuf[2], uv_clamp[4];
    int ui_premul;
    int textured, fog_enabled, alpha_test, screen_space, texture_function, texture_alpha, texture_perspective, alpha_pass, uv_clamp_on, z_int, zq;
} UniformCache;
static UniformCache uniform_cache;
static int uniform_cache_valid;

void gfxInvalidateState(void) { gls.valid = 0; }
void gfxDrawFrameStart(void) { stream_cursor = 0; }

static GLenum gl_blend_op(int op)
{
    return op == GFX_BLEND_SUBTRACT ? GL_FUNC_SUBTRACT : op == GFX_BLEND_REVERSE_SUBTRACT ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD;
}
static GLenum gl_blend_factor(int f)
{
    switch (f) {
    case GFX_ZERO: return GL_ZERO;
    case GFX_SRC_ALPHA: return GL_SRC_ALPHA;
    case GFX_ONE_MINUS_SRC_ALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case GFX_DST_ALPHA: return GL_DST_ALPHA;
    case GFX_ONE_MINUS_DST_ALPHA: return GL_ONE_MINUS_DST_ALPHA;
    case GFX_CONSTANT_ALPHA: return GL_CONSTANT_ALPHA;
    case GFX_ONE_MINUS_CONSTANT_ALPHA: return GL_ONE_MINUS_CONSTANT_ALPHA;
    default: return GL_ONE;
    }
}
static GLenum gl_topology(GfxTopology t)
{
    switch (t) {
    case GFX_POINTS: return GL_POINTS;
    case GFX_LINES: return GL_LINES;
    case GFX_LINE_STRIP: return GL_LINE_STRIP;
    case GFX_TRIANGLE_STRIP: return GL_TRIANGLE_STRIP;
    default: return GL_TRIANGLES;
    }
}

int gfxDrawInit(const GfxDrawInit* init)
{
    plane_near = init->near_plane;
    plane_far = init->far_plane;
    program = create_program();
    if (program) {
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "uModelPrecise"), init->model_precise);
        glUniform1i(glGetUniformLocation(program, "uGsIntMod"), init->gs_int_mod);
        glUniform1i(glGetUniformLocation(program, "uGsIntFog"), init->gs_int_fog);
        glUniform1i(glGetUniformLocation(program, "uZFloat"), init->z_float);
        glUniform1i(glGetUniformLocation(program, "uZQuant"), init->z_quant);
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
    u_zquant = glGetUniformLocation(program, "uZQuant");
    u_texture_size = glGetUniformLocation(program, "uTextureSize");
    u_texture_function = glGetUniformLocation(program, "uTextureFunction");
    u_texture_alpha = glGetUniformLocation(program, "uTextureAlpha");
    u_texture_perspective = glGetUniformLocation(program, "uTexturePerspective");
    u_alpha_pass = glGetUniformLocation(program, "uAlphaPass");

    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    glGenBuffers(1, &vertex_buffer);
    glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(GFX_STREAM_VERTICES * sizeof(GfxVertex)), NULL, GL_STREAM_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GfxVertex), (void*)offsetof(GfxVertex, x));
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(GfxVertex), (void*)offsetof(GfxVertex, r));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GfxVertex), (void*)offsetof(GfxVertex, u));
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(GfxVertex), (void*)offsetof(GfxVertex, fog));
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(GfxVertex), (void*)offsetof(GfxVertex, q));
    glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, sizeof(GfxVertex), (void*)offsetof(GfxVertex, nx));
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glEnableVertexAttribArray(3);
    glEnableVertexAttribArray(5);
    glEnableVertexAttribArray(4);
    glBindVertexArray(0);
    return 1;
}

void gfxDrawShutdown(void)
{
    glDeleteBuffers(1, &vertex_buffer);
    glDeleteVertexArrays(1, &vertex_array);
    vertex_buffer = 0;
}

static void apply_packet(const GfxDrawPacket* p)
{
    const int sv = gls.valid;   /* la sombra es fiable en esta llamada */

    if (!sv || gls.fbo != p->target) { glBindFramebuffer(GL_FRAMEBUFFER, p->target); gls.fbo = p->target; }
    if (!sv || gls.vw != p->viewport_w || gls.vh != p->viewport_h) {
        glViewport(0, 0, p->viewport_w, p->viewport_h);
        gls.vw = p->viewport_w; gls.vh = p->viewport_h;
    }
    {
        const int test = p->depth_test != 0, write = p->depth_write != 0;
        if (!sv || gls.depth_test != test) { if (test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); gls.depth_test = test; }
        if (!sv || gls.depth_mask != write) { glDepthMask(write ? GL_TRUE : GL_FALSE); gls.depth_mask = write; }
    }
    if (p->blend) {
        const int pm = p->blend_premult != 0;
        const int eq = p->blend_op, src = p->blend_src, dst = p->blend_dst;
        if (!sv || !gls.blend) glEnable(GL_BLEND);
        if (!sv || !gls.blend || gls.fix != p->blend_fix) glBlendColor(0.0f, 0.0f, 0.0f, p->blend_fix);
        if (!sv || !gls.blend || gls.premult != pm || gls.eq != eq || gls.src != src || gls.dst != dst) {
            if (pm) {
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            } else {
                glBlendEquationSeparate(gl_blend_op(eq), GL_FUNC_ADD);
                glBlendFuncSeparate(gl_blend_factor(src), gl_blend_factor(dst), GL_ONE, GL_ZERO);   /* alfa: lo escribe la fuente, como la GS */
            }
        }
        gls.blend = 1; gls.fix = p->blend_fix; gls.premult = pm; gls.eq = eq; gls.src = src; gls.dst = dst;
    } else {
        if (!sv || gls.blend) glDisable(GL_BLEND);
        gls.blend = 0;
    }
    {
        const int cull = p->cull_back != 0;
        if (!sv || gls.cull != cull) {
            if (cull) { glEnable(GL_CULL_FACE); glCullFace(GL_BACK); } else glDisable(GL_CULL_FACE);
            gls.cull = cull;
        }
    }

    if (p->scissor_on) {
        const int sc[4] = { p->scissor_x, p->viewport_h - p->scissor_y - p->scissor_h, p->scissor_w, p->scissor_h };   /* GL cuenta desde abajo */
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
    gls.valid = 1;
    {
        /* Los uniformes pertenecen al programa: solo se suben los que cambian respecto al draw anterior
         * (en escenas de ~1000 draws por frame esto es lo que mas CPU consumia). */
        UniformCache n;
        memset(&n, 0, sizeof(n));
        memcpy(n.target, p->target_size, sizeof(n.target));
        n.projection = p->projection;
        memcpy(n.aspect, p->aspect, sizeof(n.aspect));
        memcpy(n.offset, p->offset, sizeof(n.offset));
        n.textured = p->textured;
        n.fog_enabled = p->fog_enabled;
        memcpy(n.fog_color, p->fog_color, sizeof(n.fog_color));
        n.alpha_test = p->alpha_test;
        n.alpha_ref = p->alpha_ref;
        n.screen_space = p->screen_space;
        memcpy(n.texture_size, p->texture_size, sizeof(n.texture_size));
        n.texture_function = p->texture_function;
        n.texture_alpha = p->texture_alpha;
        n.texture_perspective = p->texture_perspective;
        n.alpha_pass = p->alpha_pass;
        memcpy(n.zbuf, p->zbuf, sizeof(n.zbuf));
        n.z_int = p->z_int;
        n.zq = p->zq;
        n.uv_clamp_on = p->uv_clamp_on;
        n.ui_premul = p->ui_premul;
        memcpy(n.uv_clamp, p->uv_clamp, sizeof(n.uv_clamp));
#define UNIFORM_CHANGED(f) (!uniform_cache_valid || memcmp(&uniform_cache.f, &n.f, sizeof(n.f)) != 0)
        if (UNIFORM_CHANGED(target)) glUniform2f(u_target, n.target[0], n.target[1]);
        if (UNIFORM_CHANGED(projection)) glUniform1f(u_projection, n.projection);
        if (UNIFORM_CHANGED(aspect)) glUniform2f(u_aspect, n.aspect[0], n.aspect[1]);
        if (UNIFORM_CHANGED(offset)) glUniform2f(u_offset, n.offset[0], n.offset[1]);
        if (!uniform_cache_valid) {
            glUniform1f(u_near, plane_near);
            glUniform1f(u_far, plane_far);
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
        if (UNIFORM_CHANGED(zq)) glUniform1i(u_zquant, n.zq);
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
    glBindTexture(GL_TEXTURE_2D, p->texture);
}

/* Los vertices se escriben en un buffer circular grande (un glBufferSubData por draw, sin malloc ni reasignar el almacen);
 * se reinicia al empezar cada frame (gfxDrawFrameStart). */
void gfxDraw(const GfxDrawPacket* packet, const GfxVertex* vertices, int count, GfxTopology topology)
{
    apply_packet(packet);
    glBindVertexArray(vertex_array);
    glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer);
    if (stream_cursor + (unsigned)count > GFX_STREAM_VERTICES) {   /* buffer lleno: se suelta el almacen anterior (orphaning) */
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(GFX_STREAM_VERTICES * sizeof(GfxVertex)), NULL, GL_STREAM_DRAW);
        stream_cursor = 0;
    }
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)((size_t)stream_cursor * sizeof(GfxVertex)),
                    (GLsizeiptr)((size_t)count * sizeof(GfxVertex)), vertices);
    glDrawArrays(gl_topology(topology), (GLint)stream_cursor, count);
    stream_cursor += (unsigned)count;
    glBindVertexArray(0);
}

int gfxTargetTexturesFlipped(void) { return 1; }   /* GL framebuffer textures are stored bottom-first */

/* ---- Frame start and clears (slice 4) --------------------------------------------------------------------------------- */

void gfxFrameBegin(unsigned int target, int width, int height, int z_float, const float clear_rgba[4])
{
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(0, 0, width, height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(z_float ? GL_GEQUAL : GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);   /* glClear respeta el scissor: un recorte de un draw anterior dejaria restos del frame previo */
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(clear_rgba[0], clear_rgba[1], clear_rgba[2], clear_rgba[3]);
    glClearDepth(z_float ? 0.0 : 1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void gfxClear(unsigned int target, int width, int height, const float clear_rgba[4], int clear_depth, int z_float)
{
    GLbitfield mask = GL_COLOR_BUFFER_BIT;
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(clear_rgba[0], clear_rgba[1], clear_rgba[2], clear_rgba[3]);
    if (clear_depth) {
        glDepthMask(GL_TRUE);   /* glClear respeta la mascara de escritura de profundidad */
        glClearDepth(z_float ? 0.0 : 1.0);
        mask |= GL_DEPTH_BUFFER_BIT;
    }
    glClear(mask);
}

void gfxClearRect(unsigned int target, int width, int height, int x, int y, int rect_w, int rect_h, const float clear_rgba[4],
                  unsigned int bind_after)
{
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(0, 0, width, height);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, height - y - rect_h, rect_w, rect_h);   /* GL cuenta desde abajo */
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(clear_rgba[0], clear_rgba[1], clear_rgba[2], clear_rgba[3]);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, bind_after);
}

void gfxTargetBind(unsigned int target) { glBindFramebuffer(GL_FRAMEBUFFER, target); }

/* ---- Render texture, copies and read-back (slice 5) ------------------------------------------------------------------- */

static GLuint render_copy_fbo;                 /* destino reutilizable de las copias de franja a texturas persistentes */
static GLuint store_texture, store_fbo;        /* lectura de pantalla (512x512) */

int gfxRenderTextureCreate(unsigned int* texture, unsigned int* target, int size)
{
    GLenum status;
    GLuint tex = 0, fbo = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        pcLog("native renderer: render-texture FBO incomplete (0x%04x)", (unsigned int)status);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &tex);
        *texture = *target = 0;
        return 0;
    }
    *texture = tex;
    *target = fbo;
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    return 1;
}

void gfxRenderTextureDestroy(unsigned int texture, unsigned int target)
{
    if (target) glDeleteFramebuffers(1, &target);
    if (render_copy_fbo) glDeleteFramebuffers(1, &render_copy_fbo);
    render_copy_fbo = 0;
    if (texture) glDeleteTextures(1, &texture);
}

void gfxSceneRestore(unsigned int target, int width, int height, int scissor_on, const int scissor[4])
{
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    if (scissor_on) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
    }
    glViewport(0, 0, width, height);
}

void gfxRenderTextureBlit(unsigned int src_target, unsigned int dst_target, int sx0, int sy0, int sx1, int sy1,
                          int dx0, int dy0, int dx1, int dy1)
{
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src_target);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst_target);
    glBlitFramebuffer(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, GL_COLOR_BUFFER_BIT, GL_LINEAR);
}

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
static int rtt_draw_copy(unsigned int scene_color, int scene_w, int scene_h, int dx, int dy, int dw, int dh,
                         int sx0, int sy0, int sx1, int sy1)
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
    glUniform2f(rtt_u_size, (float)scene_w, (float)scene_h);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, scene_color);
    glBindVertexArray(rtt_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    gfxInvalidateState();
    return 1;
}

int gfxCopyBegin(unsigned int* texture, int alloc_mode, int alloc_w, int alloc_h, unsigned int src_target)
{
    GLuint id = (GLuint)*texture;
    if (id == 0) {
        glGenTextures(1, &id);
        if (id == 0) return 0;
        *texture = (unsigned int)id;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, id);
    if (alloc_mode == 1) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, alloc_w, alloc_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    } else if (alloc_mode == 2) {
        /* Inicio de una captura nueva: el contenido anterior ya no sirve (la limpieza de y==0 rellena TODA la textura). Se vuelve a
         * especificar con datos NULL ("orphaning"), de modo que el driver pueda dar almacenamiento nuevo si el viejo sigue en uso por
         * los draws del frame anterior, en vez de esperar a que la GPU termine de leerlo. El resultado es identico. */
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, alloc_w, alloc_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }

    if (!render_copy_fbo) glGenFramebuffers(1, &render_copy_fbo);
    if (!render_copy_fbo) return 0;

    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src_target);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, render_copy_fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, id, 0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return -1;

    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    return 1;
}

void gfxCopyClear(void)
{
    /* Cada captura comienza con negro; las filas 480..511 permanecen negras. */
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

void gfxCopyBlit(unsigned int scene_color, unsigned int src_target, int scene_w, int scene_h,
                 int dx, int dy, int dw, int dh, int sx0, int sy0, int sx1, int sy1)
{
    (void)src_target;   /* ya esta seleccionado como lectura por gfxCopyBegin */
    if (!rtt_draw_copy(scene_color, scene_w, scene_h, dx, dy, dw, dh, sx0, sy0, sx1, sy1))   /* sin programa (fallo de enlace): glBlitFramebuffer */
        glBlitFramebuffer(sx0, sy0, sx1, sy1, dx, dy, dx + dw, dy + dh, GL_COLOR_BUFFER_BIT, GL_LINEAR);
}

void gfxCopyAlpha(int x, int y, int w, int h)
{
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, w, h);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

void gfxReadPixels(unsigned int target, int width, int height, unsigned char* rgba)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

void gfxReadRect(unsigned int src_target, int vw, int vh, int sx0, int sy0, int sx1, int sy1, int w, int h, unsigned char* rgba)
{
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
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, store_fbo);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (vw > 0 && vh > 0) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, src_target);
        glBlitFramebuffer(sx0, sy0, sx1, sy1, 0, 0, vw, vh, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, store_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    /* glReadPixels devuelve la fila 0 abajo: la fila 0 de la region (arriba en la pantalla) se copio a la fila 0 del FBO,
     * que es justo la que sale primero, asi que no hace falta voltear. */
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

/* ---- Motion blur and final present (slice 6) -------------------------------------------------------------------------- */

static GLuint blur_program, blur_vao, blur_tex[2], blur_fbo[2];
static int blur_w, blur_h, blur_history, blur_valid;

static int blur_prepare(int w, int h)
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
    if (blur_w != w || blur_h != h) {
        if (blur_fbo[0]) glDeleteFramebuffers(2, blur_fbo);
        if (blur_tex[0]) glDeleteTextures(2, blur_tex);
        glGenTextures(2, blur_tex);
        glGenFramebuffers(2, blur_fbo);
        for (i = 0; i < 2; i++) {
            glBindTexture(GL_TEXTURE_2D, blur_tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, blur_fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blur_tex[i], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                gfxInvalidateState();
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                pcLog("native renderer: motion blur: framebuffer incomplete");
                return 0;
            }
        }
        blur_w = w;
        blur_h = h;
        blur_valid = 0;
        blur_history = 0;
    }
    gfxInvalidateState();
    return 1;
}

/* Devuelve el framebuffer a leer en el presentado: el mezclado (y deja la mezcla como historia) o el de la escena. */
unsigned int gfxBlurApply(unsigned int scene_target, unsigned int scene_color, int w, int h, int strength)
{
    int out;
    if (!blur_prepare(w, h)) return scene_target;

    out = 1 - blur_history;
    glBindFramebuffer(GL_FRAMEBUFFER, blur_fbo[out]);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(blur_program);
    glUniform1f(glGetUniformLocation(blur_program, "uK"), blur_valid ? (float)strength / 100.0f : 0.0f);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, blur_tex[blur_history]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, scene_color);
    glBindVertexArray(blur_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    blur_history = out;
    blur_valid = 1;
    gfxInvalidateState();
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

int gfxPresentPost(unsigned int scene_color, int x, int y, int vw, int vh, const GfxPostParams* p)
{
    if (!post_prepare() || vw <= 0 || vh <= 0) return 0;
    glViewport(x, y, vw, vh);
    glUseProgram(post_program);
    glUniform2f(post_u_org, (float)x, (float)y);
    glUniform2f(post_u_vp, (float)vw, (float)vh);
    glUniform1f(post_u_amp, p->dither_amp);
    glUniform1f(post_u_ntsc, p->ntsc_mix);
    glUniform1i(post_u_mode, p->rgb_mode);
    glUniform1f(post_u_bri, p->brightness);
    glUniform1f(post_u_con, p->contrast);
    glUniform1f(post_u_gam, p->gamma);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, scene_color);
    glBindVertexArray(post_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    return 1;
}

void gfxPresentBegin(unsigned int source_target, float black)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source_target);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(black, black, black, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

void gfxPresentBlit(int src_w, int src_h, int x, int y, int vw, int vh)
{
    glBlitFramebuffer(0, 0, src_w, src_h, x, y, x + vw, y + vh, GL_COLOR_BUFFER_BIT, GL_LINEAR);
}

void gfxPresentEnd(void)
{
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gfxInvalidateState();
}

/* ---- GPU timers, driver strings, overlay target (slice 7) ---------------------------------------------------------------- */

static GLuint gpuq_id[GFX_TIMER_RING];
static GLuint gpuq_ts[GFX_TIMER_RING][GFX_TIMER_STAMPS];

void gfxTimerEnsureSlots(void) { if (!gpuq_id[0]) glGenQueries(GFX_TIMER_RING, gpuq_id); }
void gfxTimerEnsureStamps(void) { if (!gpuq_ts[0][0]) glGenQueries(GFX_TIMER_RING * GFX_TIMER_STAMPS, &gpuq_ts[0][0]); }
void gfxTimerBegin(int slot) { glBeginQuery(GL_TIME_ELAPSED, gpuq_id[slot]); }
void gfxTimerStamp(int slot, int index) { glQueryCounter(gpuq_ts[slot][index], GL_TIMESTAMP); }
void gfxTimerEnd(void) { glEndQuery(GL_TIME_ELAPSED); }

int gfxTimerAvailable(int slot)
{
    GLint ready_flag = 0;
    glGetQueryObjectiv(gpuq_id[slot], GL_QUERY_RESULT_AVAILABLE, &ready_flag);
    return ready_flag != 0;
}

double gfxTimerElapsedMs(int slot)
{
    uint64_t ns = 0;
    glGetQueryObjectui64v(gpuq_id[slot], GL_QUERY_RESULT, &ns);
    return (double)ns / 1.0e6;
}

uint64_t gfxTimerStampNs(int slot, int index)
{
    uint64_t t = 0;
    glGetQueryObjectui64v(gpuq_ts[slot][index], GL_QUERY_RESULT, &t);
    return t;
}

void gfxDriverStrings(const char** vendor, const char** renderer, const char** version)
{
    *vendor = (const char*)glGetString(GL_VENDOR);
    *renderer = (const char*)glGetString(GL_RENDERER);
    *version = (const char*)glGetString(GL_VERSION);
}

void gfxTargetBindViewport(unsigned int target, int w, int h)
{
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(0, 0, w, h);
}

/* ---- Window and presentation (code that used to live in pc_platform.c) ---- */

static SDL_GLContext gl_context;
static SDL_Window* gl_window;

uint64_t gfxWindowFlags(void) { return SDL_WINDOW_OPENGL; }

/* 32-bit Linux: the i386 process cannot use the Wayland EGL path of the NVIDIA driver (it needs 32-bit EGL/Wayland libraries that
 * are usually missing), so SDL's Wayland driver ends up on Mesa llvmpipe, i.e. OpenGL on the CPU (~10 fps, broken geometry).
 * The X11 driver (XWayland on Wayland desktops) uses GLX and the real GPU. The list falls back to Wayland if there is no X server.
 * Priority order: SDL_VIDEO_DRIVER / SDL_VIDEODRIVER in the environment > "video_driver=" in recvx.ini > this default.
 * SDL_HINT_DEFAULT and SDL_HINT_NORMAL never override SDL_VIDEO_DRIVER from the environment; the old spelling SDL_VIDEODRIVER is
 * checked by hand because SDL3 may not read it.
 * The SDL_GPU backend does not need this (Vulkan has its own 32-bit loader), and 64-bit builds use the driver normally. */
void gfxPlatformHints(void)
{
#if defined(__linux__) && defined(__i386__)
    char v[64];

    if (getenv("SDL_VIDEODRIVER") != NULL) return;
    if (pcIniGet("video_driver", v, sizeof(v)) && (v[0] != '\0'))
    {
        SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, v, SDL_HINT_NORMAL);
        return;
    }
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "x11,wayland", SDL_HINT_DEFAULT);
#endif
}

void gfxWindowPrepare(void)
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
}

int gfxContextCreate(void* sdl_window, int vsync)
{
    int swap_interval = vsync ? 1 : 0;
    bool swap_result;
    int active_interval = 0;

    gl_window = (SDL_Window*)sdl_window;
    gl_context = SDL_GL_CreateContext(gl_window);
    if (gl_context == NULL)
    {
        pcPlatformFatal("Could not create an OpenGL 3.3 context: %s", SDL_GetError());
        return 0;
    }

    swap_result = SDL_GL_SetSwapInterval(swap_interval);
    SDL_GL_GetSwapInterval(&active_interval);
    if (swap_result)
    {
        pcLog("video: VSync %s (active swap interval=%d)", (active_interval != 0) ? "enabled" : "disabled", active_interval);
    }
    else
    {
        pcLog("video: SDL_GL_SetSwapInterval(%d) failed: %s (active swap interval=%d)", swap_interval, SDL_GetError(), active_interval);
    }
    return 1;
}

void gfxSwap(void) { SDL_GL_SwapWindow(gl_window); }

/* The window whose context is current; the same call the renderer made itself before the move, so behaviour is unchanged */
void* gfxWindow(void) { return SDL_GL_GetCurrentWindow(); }

const char* gfxApiName(void) { return "OpenGL 3.3"; }

int gfxLoad(void)
{
    if (!pcGlLoad()) {
        pcPlatformFatal("The graphics driver does not expose the OpenGL 3.3 functions required by the native renderer.");
        return 0;
    }
    return 1;
}
