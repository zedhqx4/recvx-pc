/* PC port: SDL_GPU backend of pc_gfx.h (Vulkan, Direct3D 12 and, later, Metal through one code path).
 *
 * STATUS: phase 1 (device, swapchain, presenting), slice 1 of phase 2 (textures, scene targets, clears and the final copy of the scene to
 * the window) and slice 2 (the draw path, Vulkan only) are real. The functions marked "stub" succeed without doing anything and log once that
 * they were called. They are replaced slice by slice (see coord/PLAN_BACKENDS.md), each one checked by comparing an F8
 * capture against the OpenGL build.
 *
 * INI: gpu_driver=vulkan|direct3d12|metal forces a driver (default: SDL decides); gpu_debug=1 turns on the API validation layers;
 * gpu_selftest=1 clears the scene to a pulsing colour instead of the game's colour, which proves that the scene target reaches the window. */
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include "pc_gfx.h"
#include "pc_platform.h"

static SDL_GPUDevice* device;
static SDL_Window* win;
static char dev_name[128], drv_name[64], drv_ver[96];
static unsigned int frames;
static int selftest;   /* INI gpu_selftest */

/* ---- Objects ---------------------------------------------------------------------------------------------------------------- */
/* Handles are 1-based indexes into one table. A TEXTURE owns a GPU texture; a TARGET is only a pair of texture handles (colour, depth):
 * the core passes the target handle where OpenGL had a framebuffer object. */
typedef enum { OBJ_FREE = 0, OBJ_TEX, OBJ_TARGET } ObjKind;
typedef struct Obj
{
    int kind;
    SDL_GPUTexture* tex;
    int w, h;
    int linear, wrap_u, wrap_v;     /* sampler parameters, copied into each queued draw (so a later gfxTextureConfigure cannot change an earlier draw) */
    int fmt;                        /* SDL_GPUTextureFormat of tex */
    unsigned int color, depth;      /* OBJ_TARGET: texture handles */
} Obj;
static Obj* objs;
static unsigned int obj_count, obj_cap, obj_hint;
static unsigned int tex_alive;
/* draw-path counters the periodic log line reports (the draw path itself is further down) */
static unsigned int stat_draws, stat_verts, stat_passes, last_draws, last_verts, last_passes;   /* per frame */
static int pipe_count;                       /* pipeline variants built so far */
static unsigned int vbuf_cap, vbuf_cursor;   /* GPU vertex buffer capacity and fill, in vertices */

/* Draws are queued and executed in flush_draws(); everything that touches the command buffer or an object a queued draw may use calls it first */
static void flush_draws(void);

static unsigned int obj_new(int kind)
{
    unsigned int i;

    for (i = 0; i < obj_count; i++)
    {
        unsigned int k = (obj_hint + i) % obj_count;

        if (objs[k].kind == OBJ_FREE)
        {
            memset(&objs[k], 0, sizeof(Obj));
            objs[k].kind = kind;
            obj_hint = k + 1;
            return k + 1;
        }
    }
    if (obj_count == obj_cap)
    {
        unsigned int cap = (obj_cap != 0) ? obj_cap * 2 : 256;
        Obj* grown = (Obj*)realloc(objs, cap * sizeof(Obj));

        if (grown == NULL) return 0;
        objs = grown;
        obj_cap = cap;
    }
    memset(&objs[obj_count], 0, sizeof(Obj));
    objs[obj_count].kind = kind;
    obj_count++;
    return obj_count;
}

static Obj* obj_get(unsigned int h)
{
    if ((h == 0) || (h > obj_count) || (objs[h - 1].kind == OBJ_FREE)) return NULL;
    return &objs[h - 1];
}

static void obj_free(unsigned int h)
{
    Obj* o = obj_get(h);

    if (o == NULL) return;
    if (o->tex != NULL)
    {
        SDL_ReleaseGPUTexture(device, o->tex);
        tex_alive--;
    }
    memset(o, 0, sizeof(Obj));
}

/* ---- Frame ------------------------------------------------------------------------------------------------------------------ */
/* One command buffer per presented frame; it is submitted by gfxSwap. The swapchain image is acquired the first time something needs it
 * (the final copy in gfxPresentBegin, or gfxSwap itself when the core presented nothing). */
static SDL_GPUCommandBuffer* frame_cmd;
static SDL_GPUTexture* swap_image;
static Uint32 swap_w, swap_h;
static int swap_tried, frame_presented;

static SDL_GPUCommandBuffer* cmd(void)
{
    if (frame_cmd == NULL) frame_cmd = SDL_AcquireGPUCommandBuffer(device);
    return frame_cmd;
}

static int acquire_swap(void)
{
    if (!swap_tried)
    {
        swap_tried = 1;
        if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd(), win, &swap_image, &swap_w, &swap_h)) swap_image = NULL;
        else if (frames == 0) pcLog("sdlgpu: first swapchain image %ux%u", (unsigned)swap_w, (unsigned)swap_h);
    }
    return swap_image != NULL;
}

/* A render pass that only clears (and ends at once): colour, plus depth when depth_tex is not NULL */
static void clear_pass(SDL_GPUTexture* color, SDL_GPUTexture* depth_tex, const float rgba[4], float depth)
{
    SDL_GPUColorTargetInfo ci;
    SDL_GPUDepthStencilTargetInfo di;
    SDL_GPURenderPass* pass;

    flush_draws();   /* the clear must come after every draw queued before it */
    SDL_zero(ci);
    ci.texture = color;
    ci.load_op = SDL_GPU_LOADOP_CLEAR;
    ci.store_op = SDL_GPU_STOREOP_STORE;
    ci.clear_color.r = rgba[0]; ci.clear_color.g = rgba[1]; ci.clear_color.b = rgba[2]; ci.clear_color.a = rgba[3];

    SDL_zero(di);
    di.texture = depth_tex;
    di.clear_depth = depth;
    di.load_op = SDL_GPU_LOADOP_CLEAR;
    di.store_op = SDL_GPU_STOREOP_STORE;
    di.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    di.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    pass = SDL_BeginGPURenderPass(cmd(), &ci, 1, (depth_tex != NULL) ? &di : NULL);
    if (pass != NULL) SDL_EndGPURenderPass(pass);
}

/* the self-test colour: pulses by wall-clock time (green sweeps 0.05..0.60 every ~4 s) so it looks the same at any refresh rate */
static void pulse_colour(float out[4])
{
    out[0] = 0.05f;
    out[1] = 0.05f + 0.55f * (0.5f + 0.5f * sinf((float)SDL_GetTicks() * (6.2831853f / 4000.0f)));
    out[2] = 0.30f;
    out[3] = 1.0f;
}

/* Logs the first call of each unimplemented function, so a log shows exactly what this phase still lacks */
#define TODO_ONCE(name) do { static int once_; if (!once_) { once_ = 1; pcLog("sdlgpu: %s is not implemented yet", name); } } while (0)

/* ---- Window and presentation ---------------------------------------------------------------------------------------------- */

uint64_t gfxWindowFlags(void) { return 0; }   /* SDL adds the Vulkan flag itself when it claims the window */
void gfxWindowPrepare(void) { }
void* gfxWindow(void) { return win; }
const char* gfxApiName(void) { return "SDL_GPU"; }

static void copy_prop(SDL_PropertiesID props, const char* key, char* out, size_t size)
{
    const char* v = SDL_GetStringProperty(props, key, "");

    snprintf(out, size, "%s", v);
}

int gfxContextCreate(void* sdl_window, int vsync)
{
    char want[32] = "";
    const char* name = NULL;
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
    SDL_PropertiesID props;

    win = (SDL_Window*)sdl_window;
    selftest = pcIniGetInt("gpu_selftest", 0) != 0;

    if (pcIniGet("gpu_driver", want, (int)sizeof(want)) && (want[0] != '\0')) name = want;

    device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_DXBC,
                                 pcIniGetInt("gpu_debug", 0) != 0, name);
    if (device == NULL)
    {
        pcPlatformFatal("SDL_GPU could not create a device%s%s: %s", (name != NULL) ? " for driver " : "", (name != NULL) ? name : "",
                        SDL_GetError());
        return 0;
    }

    if (!SDL_ClaimWindowForGPUDevice(device, win))
    {
        pcPlatformFatal("SDL_GPU could not use the window: %s", SDL_GetError());
        return 0;
    }

    if (!vsync && SDL_WindowSupportsGPUPresentMode(device, win, SDL_GPU_PRESENTMODE_IMMEDIATE)) mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
    if (!SDL_SetGPUSwapchainParameters(device, win, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
    {
        pcLog("sdlgpu: SDL_SetGPUSwapchainParameters failed: %s", SDL_GetError());
    }

    props = SDL_GetGPUDeviceProperties(device);
    copy_prop(props, SDL_PROP_GPU_DEVICE_NAME_STRING, dev_name, sizeof(dev_name));
    copy_prop(props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, drv_name, sizeof(drv_name));
    copy_prop(props, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, drv_ver, sizeof(drv_ver));

    pcLog("sdlgpu: driver=%s device=\"%s\" driver_name=\"%s\" driver_version=\"%s\" present_mode=%s",
          SDL_GetGPUDeviceDriver(device), dev_name, drv_name, drv_ver,
          (mode == SDL_GPU_PRESENTMODE_IMMEDIATE) ? "immediate" : "vsync");
    pcLog("sdlgpu: textures, scene targets, clears, the final copy and the draw path (Vulkan) work; render textures, copies, read-back and the post pass are still stubs%s", selftest ? " (gpu_selftest=1: the scene is cleared to a pulsing colour each frame, draws go on top of it)" : "");
    return 1;
}

/* Submits the frame. If the core presented nothing this frame (a redraw while paused, say), the window shows the pulsing test colour. */
void gfxSwap(void)
{
    if (device == NULL) return;
    flush_draws();
    if (cmd() == NULL) return;

    if (!frame_presented && acquire_swap())
    {
        float c[4];

        pulse_colour(c);
        clear_pass(swap_image, NULL, c, 0.0f);
    }
    /* a minimised window gives no image, but the command buffer must still be submitted */
    SDL_SubmitGPUCommandBuffer(frame_cmd);
    frame_cmd = NULL;
    swap_image = NULL;
    swap_tried = 0;
    frame_presented = 0;
    frames++;
    last_draws = stat_draws; last_verts = stat_verts; last_passes = stat_passes;
    stat_draws = stat_verts = stat_passes = 0;
    if ((frames % 600u) == 0)
    {
        pcLog("sdlgpu: %u frames presented, %u textures alive; last frame: %u draws, %u vertices, %u render passes; %d pipelines, vertex buffer %u vertices",
              frames, tex_alive, last_draws, last_verts, last_passes, pipe_count, vbuf_cap);
    }
}

int gfxLoad(void) { return 1; }   /* nothing to load: the device already exists */

void gfxDriverStrings(const char** vendor, const char** renderer, const char** version)
{
    *vendor = (device != NULL) ? SDL_GetGPUDeviceDriver(device) : "";
    *renderer = dev_name;
    *version = drv_ver;
}

/* ---- Stubs: succeed without drawing ---------------------------------------------------------------------------------------- */

/* ---- Textures and scene targets (slice 1) ---------------------------------------------------------------------------------- */

static unsigned int make_texture(int w, int h, SDL_GPUTextureFormat fmt, SDL_GPUTextureUsageFlags usage)
{
    SDL_GPUTextureCreateInfo ci;
    unsigned int handle;
    Obj* o;

    SDL_zero(ci);
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = fmt;
    ci.usage = usage;
    ci.width = (Uint32)w;
    ci.height = (Uint32)h;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;

    handle = obj_new(OBJ_TEX);
    if (handle == 0) return 0;
    o = obj_get(handle);
    o->tex = SDL_CreateGPUTexture(device, &ci);
    if (o->tex == NULL)
    {
        pcLog("sdlgpu: cannot create a %dx%d texture (format %d): %s", w, h, (int)fmt, SDL_GetError());
        obj_free(handle);
        return 0;
    }
    o->w = w; o->h = h; o->linear = 1; o->wrap_u = o->wrap_v = 0; o->fmt = (int)fmt;
    tex_alive++;
    return handle;
}

/* Copies w x h RGBA8 texels into the texture through a transfer buffer, on the frame's command buffer */
static int upload_rgba(SDL_GPUTexture* tex, const unsigned char* rgba, int w, int h)
{
    SDL_GPUTransferBufferCreateInfo tci;
    SDL_GPUTransferBuffer* tb;
    SDL_GPUTextureTransferInfo src;
    SDL_GPUTextureRegion dst;
    SDL_GPUCopyPass* copy;
    Uint32 size = (Uint32)w * (Uint32)h * 4u;
    void* map;

    SDL_zero(tci);
    tci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tci.size = size;
    tb = SDL_CreateGPUTransferBuffer(device, &tci);
    if (tb == NULL) return 0;
    map = SDL_MapGPUTransferBuffer(device, tb, false);
    if (map == NULL)
    {
        SDL_ReleaseGPUTransferBuffer(device, tb);
        return 0;
    }
    memcpy(map, rgba, size);
    SDL_UnmapGPUTransferBuffer(device, tb);

    SDL_zero(src);
    src.transfer_buffer = tb;
    src.pixels_per_row = (Uint32)w;
    src.rows_per_layer = (Uint32)h;
    SDL_zero(dst);
    dst.texture = tex;
    dst.w = (Uint32)w; dst.h = (Uint32)h; dst.d = 1;

    copy = SDL_BeginGPUCopyPass(cmd());
    if (copy != NULL)
    {
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
    }
    SDL_ReleaseGPUTransferBuffer(device, tb);   /* freed by SDL once the GPU has finished with it */
    return copy != NULL;
}

unsigned int gfxTextureCreate(const unsigned char* rgba, int width, int height, int linear)
{
    unsigned int h = make_texture(width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    Obj* o;

    if (h == 0) return 0;
    o = obj_get(h);
    o->linear = linear;
    if (!upload_rgba(o->tex, rgba, width, height))
    {
        pcLog("sdlgpu: texture upload failed (%dx%d): %s", width, height, SDL_GetError());
        obj_free(h);
        return 0;
    }
    return h;
}

void gfxTextureUpdate(unsigned int texture, const unsigned char* rgba, int width, int height, int resize)
{
    Obj* o = obj_get(texture);

    flush_draws();   /* queued draws must sample the OLD contents (and the old GPU texture, which a resize releases) */
    if ((o == NULL) || (o->kind != OBJ_TEX)) return;
    if (resize || (o->w != width) || (o->h != height))
    {
        SDL_GPUTextureCreateInfo ci;
        SDL_GPUTexture* fresh;

        SDL_zero(ci);
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = (Uint32)width; ci.height = (Uint32)height;
        ci.layer_count_or_depth = 1; ci.num_levels = 1; ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        fresh = SDL_CreateGPUTexture(device, &ci);
        if (fresh == NULL)
        {
            pcLog("sdlgpu: cannot resize a texture to %dx%d: %s", width, height, SDL_GetError());
            return;
        }
        SDL_ReleaseGPUTexture(device, o->tex);
        o->tex = fresh;
        o->w = width; o->h = height;
    }
    if (!upload_rgba(o->tex, rgba, width, height)) pcLog("sdlgpu: texture update failed (%dx%d): %s", width, height, SDL_GetError());
}

void gfxTextureDelete(const unsigned int* textures, int count)
{
    int i;

    flush_draws();
    for (i = 0; i < count; i++) obj_free(textures[i]);
}

void gfxTextureConfigure(unsigned int texture, int linear, int wrap_u, int wrap_v)
{
    Obj* o = obj_get(texture);

    if (o == NULL) return;
    o->linear = linear; o->wrap_u = wrap_u; o->wrap_v = wrap_v;
}

static unsigned int make_target(unsigned int color, unsigned int depth)
{
    unsigned int h = obj_new(OBJ_TARGET);
    Obj* o;

    if (h == 0) return 0;
    o = obj_get(h);
    o->color = color;
    o->depth = depth;
    return h;
}

int gfxTargetsCreate(GfxTargets* t, int width, int height, int* color_bits, int z_float)
{
    SDL_GPUTextureFormat color_fmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    SDL_GPUTextureFormat depth_fmt = z_float ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT : SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    const SDL_GPUTextureUsageFlags color_use = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

    gfxTargetsDestroy(t);

    /* the colour buffer: RGBA16F when asked for and the GPU renders to it, RGBA8 otherwise (the core is told what it got) */
    if ((*color_bits != 16) || !SDL_GPUTextureSupportsFormat(device, color_fmt, SDL_GPU_TEXTURETYPE_2D, color_use))
    {
        color_fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        *color_bits = 8;
    }
    /* 24-bit integer depth is not available everywhere (several GPUs only offer 32-bit float): fall back and say so */
    if (!SDL_GPUTextureSupportsFormat(device, depth_fmt, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
    {
        pcLog("sdlgpu: depth format %d is not supported, using D32_FLOAT", (int)depth_fmt);
        depth_fmt = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    }

    t->color = make_texture(width, height, color_fmt, color_use);
    t->mask = make_texture(width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, color_use);
    t->depth = make_texture(width, height, depth_fmt, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
    if ((t->color == 0) || (t->mask == 0) || (t->depth == 0)) return 0;

    t->scene_fbo = make_target(t->color, t->depth);
    t->mask_fbo = make_target(t->mask, t->depth);   /* the shadow mask shares the scene's depth */
    if ((t->scene_fbo == 0) || (t->mask_fbo == 0)) return 0;

    pcLog("sdlgpu: scene targets %dx%d, colour %s, depth %s", width, height, (*color_bits == 16) ? "RGBA16F" : "RGBA8",
          (depth_fmt == SDL_GPU_TEXTUREFORMAT_D32_FLOAT) ? "D32F" : "D24");
    return 1;
}

void gfxTargetsDestroy(GfxTargets* t)
{
    flush_draws();
    obj_free(t->scene_fbo);
    obj_free(t->mask_fbo);
    obj_free(t->color);
    obj_free(t->mask);
    obj_free(t->depth);
    memset(t, 0, sizeof(*t));
}

/* ---- Draw path (slice 2) ---------------------------------------------------------------------------------------------------- */
/* gfxDraw does not touch the GPU: it copies the vertices into a CPU array and the packet into a queue. flush_draws() then uploads all the
 * vertices queued so far with ONE copy pass and replays the queue inside render passes. A copy pass cannot be recorded inside a render
 * pass, so uploading per draw would end the pass every draw; this is how SDL's own GPU renderer does it. flush_draws() runs before anything
 * that must come after the queued draws (clears, copies, presenting, reading) or that changes an object they use (texture update/delete).
 *
 * Vulkan only for now: the shaders are SPIR-V (shaders_spirv.c, built from shaders/main.vert and main.frag by pc/tools/shaders/build_shaders.py).
 * On a driver without SPIR-V (Direct3D 12) the queue is simply dropped, as in phase 1; its shaders come in their own slice. */

extern const unsigned char sdlgpu_main_vert_spv[];
extern const unsigned int sdlgpu_main_vert_spv_size;
extern const unsigned char sdlgpu_main_frag_spv[];
extern const unsigned int sdlgpu_main_frag_spv_size;

/* Uniform blocks: only vec4 / ivec4 slots (std140), mirrored by the blocks in main.vert and main.frag. Keep them in step. */
typedef struct VertUniforms { float p0[4], p1[4], p2[4], p3[4]; int i0[4]; } VertUniforms;
typedef struct FragUniforms { float f0[4], f1[4], f2[4]; int i0[4], i1[4], i2[4], i3[4]; } FragUniforms;
typedef char vert_uniforms_size_check[(sizeof(VertUniforms) == 80) ? 1 : -1];
typedef char frag_uniforms_size_check[(sizeof(FragUniforms) == 112) ? 1 : -1];

/* Everything that makes two pipelines different. Only ints, so memcmp works. */
typedef struct PipeKey
{
    int color_fmt, depth_fmt, topology, cull, depth_test, depth_write, blend, premult, op, src, dst;
} PipeKey;

typedef struct Pipe
{
    PipeKey key;
    SDL_GPUGraphicsPipeline* pipeline;
} Pipe;

typedef struct DrawCmd
{
    GfxDrawPacket p;
    unsigned int first, count;   /* range inside the CPU vertex array */
    int topology;
    int sampler;                 /* sampler_index() of the texture, taken when the draw was queued */
} DrawCmd;

enum { MAX_PIPES = 512, SAMPLERS = 8 };

static GfxDrawInit dinit;
static int draws_ok;                 /* shaders and pipelines can be built (SPIR-V available) */
static SDL_GPUShader *vert_shader, *frag_shader;
static Pipe pipes[MAX_PIPES];
static SDL_GPUSampler* samplers[SAMPLERS];
static unsigned int white_tex;       /* 1x1 white texture bound when a draw samples nothing */

static DrawCmd* queue;
static unsigned int queue_count, queue_cap;
static GfxVertex* stage;             /* CPU copy of the queued vertices */
static unsigned int stage_count, stage_cap;
static SDL_GPUBuffer* vbuf;          /* GPU vertex buffer, filled by append during a frame */

static SDL_GPUShader* make_shader(const unsigned char* code, unsigned int size, SDL_GPUShaderStage stage_kind, Uint32 samplers_n)
{
    SDL_GPUShaderCreateInfo si;
    SDL_GPUShader* sh;

    SDL_zero(si);
    si.code = code;
    si.code_size = size;
    si.entrypoint = "main";
    si.format = SDL_GPU_SHADERFORMAT_SPIRV;
    si.stage = stage_kind;
    si.num_samplers = samplers_n;
    si.num_uniform_buffers = 1;
    sh = SDL_CreateGPUShader(device, &si);
    if (sh == NULL) pcLog("sdlgpu: cannot create the %s shader: %s", (stage_kind == SDL_GPU_SHADERSTAGE_VERTEX) ? "vertex" : "fragment", SDL_GetError());
    return sh;
}

static SDL_GPUBlendFactor sdl_factor(int f)
{
    switch (f)
    {
    case GFX_ZERO: return SDL_GPU_BLENDFACTOR_ZERO;
    case GFX_ONE: return SDL_GPU_BLENDFACTOR_ONE;
    case GFX_SRC_ALPHA: return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    case GFX_ONE_MINUS_SRC_ALPHA: return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    case GFX_DST_ALPHA: return SDL_GPU_BLENDFACTOR_DST_ALPHA;
    case GFX_ONE_MINUS_DST_ALPHA: return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
    /* The GS ALPHA.FIX is a constant alpha used as the factor for the colour channels. SDL_GPU only has a constant COLOUR, so the draw sets
     * the blend constants to (fix, fix, fix, fix) and the colour factor is then (fix, fix, fix), the same as OpenGL's CONSTANT_ALPHA. */
    case GFX_CONSTANT_ALPHA: return SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
    case GFX_ONE_MINUS_CONSTANT_ALPHA: return SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR;
    default: return SDL_GPU_BLENDFACTOR_ONE;
    }
}

static SDL_GPUBlendOp sdl_blend_op(int op)
{
    return (op == GFX_BLEND_SUBTRACT) ? SDL_GPU_BLENDOP_SUBTRACT : (op == GFX_BLEND_REVERSE_SUBTRACT) ? SDL_GPU_BLENDOP_REVERSE_SUBTRACT : SDL_GPU_BLENDOP_ADD;
}

static SDL_GPUPrimitiveType sdl_topology(int t)
{
    switch (t)
    {
    case GFX_POINTS: return SDL_GPU_PRIMITIVETYPE_POINTLIST;
    case GFX_LINES: return SDL_GPU_PRIMITIVETYPE_LINELIST;
    case GFX_LINE_STRIP: return SDL_GPU_PRIMITIVETYPE_LINESTRIP;
    case GFX_TRIANGLE_STRIP: return SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
    default: return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    }
}

static SDL_GPUGraphicsPipeline* make_pipeline(const PipeKey* k)
{
    SDL_GPUGraphicsPipelineCreateInfo pi;
    SDL_GPUVertexBufferDescription vb;
    SDL_GPUVertexAttribute attr[5];
    SDL_GPUColorTargetDescription ct;

    SDL_zero(pi);
    SDL_zero(vb);
    vb.slot = 0;
    vb.pitch = (Uint32)sizeof(GfxVertex);
    vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_zero(attr);
    attr[0].location = 0; attr[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attr[0].offset = (Uint32)offsetof(GfxVertex, x);
    attr[1].location = 1; attr[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4; attr[1].offset = (Uint32)offsetof(GfxVertex, r);
    attr[2].location = 2; attr[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2; attr[2].offset = (Uint32)offsetof(GfxVertex, u);
    attr[3].location = 3; attr[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;  attr[3].offset = (Uint32)offsetof(GfxVertex, fog);
    attr[4].location = 4; attr[4].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;  attr[4].offset = (Uint32)offsetof(GfxVertex, q);

    pi.vertex_shader = vert_shader;
    pi.fragment_shader = frag_shader;
    pi.vertex_input_state.vertex_buffer_descriptions = &vb;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = attr;
    pi.vertex_input_state.num_vertex_attributes = 5;
    pi.primitive_type = sdl_topology(k->topology);

    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = k->cull ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_NONE;
    pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;   /* OpenGL's default; to be confirmed against an F8 with cull_back */
    pi.rasterizer_state.enable_depth_clip = true;                          /* OpenGL clips against near and far by default */

    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;

    /* Z test: GEQUAL when z_float (clear 0), LEQUAL otherwise (clear 1). OpenGL never writes depth with the test off, Vulkan would. */
    pi.depth_stencil_state.compare_op = dinit.z_float ? SDL_GPU_COMPAREOP_GREATER_OR_EQUAL : SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pi.depth_stencil_state.enable_depth_test = k->depth_test != 0;
    pi.depth_stencil_state.enable_depth_write = (k->depth_test != 0) && (k->depth_write != 0);

    SDL_zero(ct);
    ct.format = (SDL_GPUTextureFormat)k->color_fmt;
    if (k->blend)
    {
        ct.blend_state.enable_blend = true;
        if (k->premult)
        {
            ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            ct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
            ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        }
        else
        {
            ct.blend_state.src_color_blendfactor = sdl_factor(k->src);
            ct.blend_state.dst_color_blendfactor = sdl_factor(k->dst);
            ct.blend_state.color_blend_op = sdl_blend_op(k->op);
            ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;    /* alpha: the source writes it, like the GS */
            ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
            ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        }
        ct.blend_state.enable_color_write_mask = true;
        ct.blend_state.color_write_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G | SDL_GPU_COLORCOMPONENT_B | SDL_GPU_COLORCOMPONENT_A;
    }
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    pi.target_info.depth_stencil_format = (SDL_GPUTextureFormat)k->depth_fmt;
    pi.target_info.has_depth_stencil_target = true;

    return SDL_CreateGPUGraphicsPipeline(device, &pi);
}

static SDL_GPUGraphicsPipeline* get_pipeline(const PipeKey* k)
{
    int i;

    for (i = 0; i < pipe_count; i++)
    {
        if (memcmp(&pipes[i].key, k, sizeof(PipeKey)) == 0) return pipes[i].pipeline;
    }
    if (pipe_count == MAX_PIPES)
    {
        static int warned;

        if (!warned) { warned = 1; pcLog("sdlgpu: more than %d pipeline variants, draws that need a new one are skipped", MAX_PIPES); }
        return NULL;
    }
    pipes[pipe_count].key = *k;
    pipes[pipe_count].pipeline = make_pipeline(k);
    if (pipes[pipe_count].pipeline == NULL) pcLog("sdlgpu: cannot create a pipeline: %s", SDL_GetError());
    else if (pipe_count < 64)
    {
        pcLog("sdlgpu: pipeline %d: colour fmt %d, depth fmt %d, topology %d, cull %d, depth test/write %d/%d, blend %d (premult %d, op %d, src %d, dst %d)",
              pipe_count, k->color_fmt, k->depth_fmt, k->topology, k->cull, k->depth_test, k->depth_write, k->blend, k->premult, k->op, k->src, k->dst);
    }
    return pipes[pipe_count++].pipeline;
}

/* A sampler per (filter, clamp u, clamp v). Clamp is GS CLAMP register value 1 or 2; anything else repeats. */
static int sampler_index(const Obj* o)
{
    return ((o->linear != 0) ? 1 : 0) | (((o->wrap_u == 1) || (o->wrap_u == 2)) ? 2 : 0) | (((o->wrap_v == 1) || (o->wrap_v == 2)) ? 4 : 0);
}

static SDL_GPUSampler* get_sampler(int idx)
{
    if (samplers[idx] == NULL)
    {
        SDL_GPUSamplerCreateInfo sc;

        SDL_zero(sc);
        sc.min_filter = sc.mag_filter = (idx & 1) ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        sc.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        sc.address_mode_u = (idx & 2) ? SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE : SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        sc.address_mode_v = (idx & 4) ? SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE : SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        sc.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        sc.min_lod = 0.0f;
        sc.max_lod = 0.0f;   /* textures have one level */
        samplers[idx] = SDL_CreateGPUSampler(device, &sc);
        if (samplers[idx] == NULL) pcLog("sdlgpu: cannot create a sampler: %s", SDL_GetError());
    }
    return samplers[idx];
}

int gfxDrawInit(const GfxDrawInit* init)
{
    static const unsigned char white[4] = { 255, 255, 255, 255 };

    dinit = *init;
    draws_ok = 0;
    if ((SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_SPIRV) == 0)
    {
        pcLog("sdlgpu: this driver (%s) has no SPIR-V: draws are disabled until its own shaders exist (Direct3D 12 has its own slice)", SDL_GetGPUDeviceDriver(device));
        return 1;   /* the window, targets and presenting still work, so the selftest runs */
    }
    vert_shader = make_shader(sdlgpu_main_vert_spv, sdlgpu_main_vert_spv_size, SDL_GPU_SHADERSTAGE_VERTEX, 0);
    frag_shader = make_shader(sdlgpu_main_frag_spv, sdlgpu_main_frag_spv_size, SDL_GPU_SHADERSTAGE_FRAGMENT, 1);
    if ((vert_shader == NULL) || (frag_shader == NULL)) return 0;
    white_tex = make_texture(1, 1, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if ((white_tex == 0) || !upload_rgba(obj_get(white_tex)->tex, white, 1, 1)) return 0;
    draws_ok = 1;
    pcLog("sdlgpu: draw path ready (SPIR-V shaders, z_float=%d, z_quant=%d, model_precise=%d)", dinit.z_float, dinit.z_quant, dinit.model_precise);
    return 1;
}

void gfxDrawShutdown(void)
{
    int i;

    flush_draws();
    for (i = 0; i < pipe_count; i++) { if (pipes[i].pipeline != NULL) SDL_ReleaseGPUGraphicsPipeline(device, pipes[i].pipeline); }
    pipe_count = 0;
    for (i = 0; i < SAMPLERS; i++) { if (samplers[i] != NULL) SDL_ReleaseGPUSampler(device, samplers[i]); samplers[i] = NULL; }
    if (vbuf != NULL) SDL_ReleaseGPUBuffer(device, vbuf);
    vbuf = NULL; vbuf_cap = vbuf_cursor = 0;
    if (vert_shader != NULL) SDL_ReleaseGPUShader(device, vert_shader);
    if (frag_shader != NULL) SDL_ReleaseGPUShader(device, frag_shader);
    vert_shader = frag_shader = NULL;
    obj_free(white_tex);
    white_tex = 0;
    free(queue); free(stage);
    queue = NULL; stage = NULL; queue_count = queue_cap = stage_count = stage_cap = 0;
    draws_ok = 0;
}

void gfxDrawFrameStart(void)
{
    flush_draws();
    vbuf_cursor = 0;   /* the vertex buffer is refilled from the start every frame */
}

void gfxInvalidateState(void) { }   /* nothing is cached between draws behind the core's back: each packet carries its whole state */

void gfxDraw(const GfxDrawPacket* packet, const GfxVertex* vertices, int count, GfxTopology topology)
{
    DrawCmd* c;
    const Obj* tex;

    if (!draws_ok || (count <= 0)) return;
    if (queue_count == queue_cap)
    {
        unsigned int cap = (queue_cap != 0) ? queue_cap * 2 : 1024;
        DrawCmd* grown = (DrawCmd*)realloc(queue, cap * sizeof(DrawCmd));

        if (grown == NULL) return;
        queue = grown; queue_cap = cap;
    }
    if (stage_count + (unsigned int)count > stage_cap)
    {
        unsigned int cap = (stage_cap != 0) ? stage_cap : 8192;
        GfxVertex* grown;

        while (cap < stage_count + (unsigned int)count) cap *= 2;
        grown = (GfxVertex*)realloc(stage, (size_t)cap * sizeof(GfxVertex));
        if (grown == NULL) return;
        stage = grown; stage_cap = cap;
    }
    memcpy(&stage[stage_count], vertices, (size_t)count * sizeof(GfxVertex));
    c = &queue[queue_count++];
    c->p = *packet;
    c->first = stage_count;
    c->count = (unsigned int)count;
    c->topology = (int)topology;
    tex = obj_get(packet->texture);
    c->sampler = (tex != NULL) ? sampler_index(tex) : 1;
    stage_count += (unsigned int)count;
}

/* Uploads the queued vertices to the GPU buffer (appending after what earlier flushes of this frame wrote) */
static int upload_vertices(void)
{
    SDL_GPUTransferBufferCreateInfo tci;
    SDL_GPUTransferBuffer* tb;
    SDL_GPUTransferBufferLocation src;
    SDL_GPUBufferRegion dst;
    SDL_GPUCopyPass* copy;
    void* map;
    Uint32 bytes = (Uint32)((size_t)stage_count * sizeof(GfxVertex));

    if (vbuf_cursor + stage_count > vbuf_cap)
    {
        SDL_GPUBufferCreateInfo bi;
        unsigned int cap = (vbuf_cap != 0) ? vbuf_cap : 65536;

        while (cap < stage_count) cap *= 2;
        while (cap < vbuf_cursor + stage_count) cap *= 2;
        /* A bigger buffer: draws already recorded keep the old one alive (SDL releases it when the GPU is done); this flush starts at 0 */
        if (vbuf != NULL) SDL_ReleaseGPUBuffer(device, vbuf);
        SDL_zero(bi);
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = (Uint32)((size_t)cap * sizeof(GfxVertex));
        vbuf = SDL_CreateGPUBuffer(device, &bi);
        if (vbuf == NULL) { pcLog("sdlgpu: cannot create a %u-vertex buffer: %s", cap, SDL_GetError()); vbuf_cap = 0; return 0; }
        vbuf_cap = cap;
        vbuf_cursor = 0;
        pcLog("sdlgpu: vertex buffer grown to %u vertices (%u KB)", cap, (unsigned)(bi.size / 1024u));
    }

    SDL_zero(tci);
    tci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tci.size = bytes;
    tb = SDL_CreateGPUTransferBuffer(device, &tci);
    if (tb == NULL) return 0;
    map = SDL_MapGPUTransferBuffer(device, tb, false);
    if (map == NULL) { SDL_ReleaseGPUTransferBuffer(device, tb); return 0; }
    memcpy(map, stage, bytes);
    SDL_UnmapGPUTransferBuffer(device, tb);

    SDL_zero(src); SDL_zero(dst);
    src.transfer_buffer = tb;
    dst.buffer = vbuf;
    dst.offset = (Uint32)((size_t)vbuf_cursor * sizeof(GfxVertex));
    dst.size = bytes;
    copy = SDL_BeginGPUCopyPass(cmd());
    if (copy != NULL)
    {
        /* cycle on the first write of a frame: if the GPU still reads last frame's copy of the buffer, SDL hands out a fresh one instead of stalling */
        SDL_UploadToGPUBuffer(copy, &src, &dst, vbuf_cursor == 0);
        SDL_EndGPUCopyPass(copy);
    }
    SDL_ReleaseGPUTransferBuffer(device, tb);
    return copy != NULL;
}

static void fill_uniforms(const GfxDrawPacket* p, VertUniforms* vu, FragUniforms* fu)
{
    memset(vu, 0, sizeof(*vu));
    memset(fu, 0, sizeof(*fu));

    vu->p0[0] = p->target_size[0]; vu->p0[1] = p->target_size[1]; vu->p0[2] = p->projection; vu->p0[3] = dinit.near_plane;
    vu->p1[0] = p->aspect[0]; vu->p1[1] = p->aspect[1]; vu->p1[2] = p->offset[0]; vu->p1[3] = p->offset[1];
    vu->p2[0] = dinit.far_plane; vu->p2[1] = p->zbuf[0]; vu->p2[2] = p->zbuf[1]; vu->p2[3] = p->texture_size[0];
    vu->p3[0] = p->texture_size[1];
    vu->i0[0] = p->screen_space; vu->i0[1] = dinit.model_precise; vu->i0[2] = p->z_int;

    fu->f0[0] = p->fog_color[0]; fu->f0[1] = p->fog_color[1]; fu->f0[2] = p->fog_color[2]; fu->f0[3] = p->alpha_ref;
    memcpy(fu->f1, p->uv_clamp, sizeof(fu->f1));
    fu->f2[0] = p->texture_size[0]; fu->f2[1] = p->texture_size[1];
    fu->i0[0] = p->textured; fu->i0[1] = p->fog_enabled; fu->i0[2] = p->alpha_test; fu->i0[3] = p->screen_space;
    fu->i1[0] = p->texture_function; fu->i1[1] = p->texture_alpha; fu->i1[2] = p->texture_perspective; fu->i1[3] = p->alpha_pass;
    fu->i2[0] = p->uv_clamp_on; fu->i2[1] = p->ui_premul; fu->i2[2] = dinit.gs_int_mod; fu->i2[3] = dinit.gs_int_fog;
    fu->i3[0] = dinit.z_float; fu->i3[1] = p->zq;   /* zq is per draw (z_quant_local); the init value only seeds it */
}

/* Executes the queue: one render pass per run of draws that share a target, everything else (pipeline, viewport, scissor, blend constant,
 * texture, uniforms) is only sent when it changes since the previous draw of the pass. */
static void replay_queue(void)
{
    SDL_GPURenderPass* pass = NULL;
    unsigned int pass_target = 0, i;
    SDL_GPUGraphicsPipeline* bound_pipe = NULL;
    SDL_GPUTexture* bound_tex = NULL;
    SDL_GPUSampler* bound_smp = NULL;
    int vw = -1, vh = -1, sc[4] = { -1, -1, -1, -1 };
    float fix = -1.0f;
    VertUniforms last_vu;
    FragUniforms last_fu;
    int uniforms_valid = 0;
    static int warned_target;

    memset(&last_vu, 0, sizeof(last_vu));
    memset(&last_fu, 0, sizeof(last_fu));

    for (i = 0; i < queue_count; i++)
    {
        const DrawCmd* d = &queue[i];
        const GfxDrawPacket* p = &d->p;
        const Obj* t = obj_get(p->target);
        const Obj* co = (t != NULL) ? obj_get(t->color) : NULL;
        const Obj* dobj = (t != NULL) ? obj_get(t->depth) : NULL;
        const Obj* tex;
        SDL_GPUTexture* want_tex;
        SDL_GPUSampler* want_smp;
        SDL_GPUGraphicsPipeline* pipe;
        PipeKey key;
        VertUniforms vu;
        FragUniforms fu;
        int rect[4];

        if ((t == NULL) || (t->kind != OBJ_TARGET) || (co == NULL) || (co->tex == NULL) || (dobj == NULL) || (dobj->tex == NULL))
        {
            if (!warned_target) { warned_target = 1; pcLog("sdlgpu: a draw targets an object without textures (a render texture or copy that is not implemented yet); draws to it are skipped"); }
            continue;
        }

        if ((pass == NULL) || (pass_target != p->target))
        {
            SDL_GPUColorTargetInfo ci;
            SDL_GPUDepthStencilTargetInfo di;
            SDL_GPUBufferBinding vb;

            if (pass != NULL) SDL_EndGPURenderPass(pass);
            SDL_zero(ci);
            ci.texture = co->tex;
            ci.load_op = SDL_GPU_LOADOP_LOAD;
            ci.store_op = SDL_GPU_STOREOP_STORE;
            SDL_zero(di);
            di.texture = dobj->tex;
            di.load_op = SDL_GPU_LOADOP_LOAD;
            di.store_op = SDL_GPU_STOREOP_STORE;
            di.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
            di.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            pass = SDL_BeginGPURenderPass(cmd(), &ci, 1, &di);
            if (pass == NULL) { pcLog("sdlgpu: cannot begin a render pass: %s", SDL_GetError()); return; }
            pass_target = p->target;
            stat_passes++;
            bound_pipe = NULL; bound_tex = NULL; bound_smp = NULL;
            vw = vh = -1; sc[0] = sc[1] = sc[2] = sc[3] = -1; fix = -1.0f; uniforms_valid = 0;
            SDL_zero(vb);
            vb.buffer = vbuf;
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        }

        /* viewport and scissor: SDL_GPU counts from the TOP-LEFT, as the packet does (OpenGL needed the flip) */
        if ((vw != p->viewport_w) || (vh != p->viewport_h))
        {
            SDL_GPUViewport vp;

            vp.x = 0.0f; vp.y = 0.0f; vp.w = (float)p->viewport_w; vp.h = (float)p->viewport_h; vp.min_depth = 0.0f; vp.max_depth = 1.0f;
            SDL_SetGPUViewport(pass, &vp);
            vw = p->viewport_w; vh = p->viewport_h;
            sc[0] = -1;   /* the scissor defaults to the render target size: set it again below */
        }
        if (p->scissor_on)
        {
            int x0 = SDL_clamp(p->scissor_x, 0, p->viewport_w), y0 = SDL_clamp(p->scissor_y, 0, p->viewport_h);
            int x1 = SDL_clamp(p->scissor_x + p->scissor_w, x0, p->viewport_w), y1 = SDL_clamp(p->scissor_y + p->scissor_h, y0, p->viewport_h);

            rect[0] = x0; rect[1] = y0; rect[2] = x1 - x0; rect[3] = y1 - y0;
        }
        else
        {
            rect[0] = 0; rect[1] = 0; rect[2] = p->viewport_w; rect[3] = p->viewport_h;
        }
        if (memcmp(sc, rect, sizeof(rect)) != 0)
        {
            SDL_Rect r;

            r.x = rect[0]; r.y = rect[1]; r.w = rect[2]; r.h = rect[3];
            SDL_SetGPUScissor(pass, &r);
            memcpy(sc, rect, sizeof(rect));
        }

        SDL_zero(key);
        key.color_fmt = co->fmt;
        key.depth_fmt = dobj->fmt;
        key.topology = d->topology;
        key.cull = p->cull_back != 0;
        key.depth_test = p->depth_test != 0;
        key.depth_write = p->depth_write != 0;
        key.blend = p->blend != 0;
        if (key.blend)
        {
            key.premult = p->blend_premult != 0;
            if (!key.premult) { key.op = p->blend_op; key.src = p->blend_src; key.dst = p->blend_dst; }
        }
        pipe = get_pipeline(&key);
        if (pipe == NULL) continue;
        if (pipe != bound_pipe) { SDL_BindGPUGraphicsPipeline(pass, pipe); bound_pipe = pipe; }

        if (key.blend && (fix != p->blend_fix))
        {
            SDL_FColor bc;

            bc.r = bc.g = bc.b = bc.a = p->blend_fix;
            SDL_SetGPUBlendConstants(pass, bc);
            fix = p->blend_fix;
        }

        /* texture: a draw that samples nothing still needs SOMETHING bound to the sampler slot */
        tex = obj_get(p->texture);
        if (p->textured && (tex != NULL) && (tex->tex != NULL))
        {
            want_tex = tex->tex;
            want_smp = get_sampler(d->sampler);
        }
        else if (!p->textured && (bound_tex != NULL))
        {
            want_tex = bound_tex; want_smp = bound_smp;   /* not sampled: keep what is bound */
        }
        else
        {
            want_tex = obj_get(white_tex)->tex;
            want_smp = get_sampler(1);
        }
        if ((want_tex != bound_tex) || (want_smp != bound_smp))
        {
            SDL_GPUTextureSamplerBinding tb;

            tb.texture = want_tex; tb.sampler = want_smp;
            SDL_BindGPUFragmentSamplers(pass, 0, &tb, 1);
            bound_tex = want_tex; bound_smp = want_smp;
        }

        fill_uniforms(p, &vu, &fu);
        if (!uniforms_valid || (memcmp(&vu, &last_vu, sizeof(vu)) != 0)) { SDL_PushGPUVertexUniformData(cmd(), 0, &vu, (Uint32)sizeof(vu)); last_vu = vu; }
        if (!uniforms_valid || (memcmp(&fu, &last_fu, sizeof(fu)) != 0)) { SDL_PushGPUFragmentUniformData(cmd(), 0, &fu, (Uint32)sizeof(fu)); last_fu = fu; }
        uniforms_valid = 1;

        SDL_DrawGPUPrimitives(pass, d->count, 1, vbuf_cursor + d->first, 0);
    }
    if (pass != NULL) SDL_EndGPURenderPass(pass);
}

static void flush_draws(void)
{
    if (queue_count == 0) return;
    if (draws_ok && (device != NULL) && upload_vertices())
    {
        stat_draws += queue_count;
        stat_verts += stage_count;
        replay_queue();
        vbuf_cursor += stage_count;
    }
    queue_count = 0;
    stage_count = 0;
}

/* Clears the colour of a rectangle (origin top-left, pixels). A load op cannot clear a sub-rectangle, so it is a quad drawn without
 * blending or depth, with the clear colour as vertex colour, through the same path as every other draw (screen space 1, untextured). */
void gfxClearRect(unsigned int target, int width, int height, int x, int y, int rect_w, int rect_h, const float clear_rgba[4],
                  unsigned int bind_after)
{
    GfxDrawPacket p;
    GfxVertex v[4];
    int k;
    const float xs[4] = { (float)x, (float)(x + rect_w), (float)x, (float)(x + rect_w) };
    const float ys[4] = { (float)y, (float)y, (float)(y + rect_h), (float)(y + rect_h) };

    (void)bind_after;   /* only meant OpenGL's "current framebuffer" for the code that has not moved to the backend */
    memset(&p, 0, sizeof(p));
    p.target = target;
    p.viewport_w = width; p.viewport_h = height;
    p.target_size[0] = (float)width; p.target_size[1] = (float)height;
    p.screen_space = 1;
    memset(v, 0, sizeof(v));
    for (k = 0; k < 4; k++)
    {
        v[k].x = xs[k]; v[k].y = ys[k]; v[k].z = 0.5f;
        v[k].r = clear_rgba[0]; v[k].g = clear_rgba[1]; v[k].b = clear_rgba[2]; v[k].a = clear_rgba[3];
        v[k].q = 1.0f;
    }
    gfxDraw(&p, v, 4, GFX_TRIANGLE_STRIP);
}

int gfxTargetTexturesFlipped(void) { return 0; }   /* targets are textures like any other here: row 0 on top */

/* ---- Frame start and clears (slice 1) --------------------------------------------------------------------------------------- */

static void clear_target(unsigned int target, const float rgba[4], int clear_depth, int z_float)
{
    Obj* t = obj_get(target);
    Obj* c;
    Obj* d;

    if ((t == NULL) || (t->kind != OBJ_TARGET)) return;
    c = obj_get(t->color);
    d = clear_depth ? obj_get(t->depth) : NULL;
    if (c == NULL) return;
    clear_pass(c->tex, (d != NULL) ? d->tex : NULL, rgba, z_float ? 0.0f : 1.0f);
}

void gfxFrameBegin(unsigned int target, int width, int height, int z_float, const float clear_rgba[4])
{
    float pulse[4];

    (void)width; (void)height;
    if (selftest)
    {
        pulse_colour(pulse);
        clear_rgba = pulse;
    }
    clear_target(target, clear_rgba, 1, z_float);
}

void gfxClear(unsigned int target, int width, int height, const float clear_rgba[4], int clear_depth, int z_float)
{
    (void)width; (void)height;
    clear_target(target, clear_rgba, clear_depth, z_float);
}

void gfxTargetBind(unsigned int target) { (void)target; }
void gfxTargetBindViewport(unsigned int target, int w, int h) { (void)target; (void)w; (void)h; }

int gfxRenderTextureCreate(unsigned int* texture, unsigned int* target, int size)
{ (void)size; TODO_ONCE("gfxRenderTextureCreate"); *texture = obj_new(OBJ_TEX); *target = obj_new(OBJ_TARGET); return 1; }   /* stub: empty objects, nothing behind them */
void gfxRenderTextureDestroy(unsigned int texture, unsigned int target) { flush_draws(); obj_free(texture); obj_free(target); }
void gfxSceneRestore(unsigned int target, int width, int height, int scissor_on, const int scissor[4])
{ (void)target; (void)width; (void)height; (void)scissor_on; (void)scissor; }
void gfxRenderTextureBlit(unsigned int src_target, unsigned int dst_target, int sx0, int sy0, int sx1, int sy1,
                          int dx0, int dy0, int dx1, int dy1)
{ (void)src_target; (void)dst_target; (void)sx0; (void)sy0; (void)sx1; (void)sy1; (void)dx0; (void)dy0; (void)dx1; (void)dy1; }

int gfxCopyBegin(unsigned int* texture, int alloc_mode, int alloc_w, int alloc_h, unsigned int src_target)
{
    (void)alloc_mode; (void)alloc_w; (void)alloc_h; (void)src_target;
    TODO_ONCE("gfxCopyBegin");
    if (*texture == 0) *texture = obj_new(OBJ_TEX);   /* stub: an empty object */
    return 1;
}
void gfxCopyClear(void) { }
void gfxCopyBlit(unsigned int scene_color, unsigned int src_target, int scene_w, int scene_h,
                 int dx, int dy, int dw, int dh, int sx0, int sy0, int sx1, int sy1)
{ (void)scene_color; (void)src_target; (void)scene_w; (void)scene_h; (void)dx; (void)dy; (void)dw; (void)dh; (void)sx0; (void)sy0; (void)sx1; (void)sy1; }
void gfxCopyAlpha(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }

void gfxReadPixels(unsigned int target, int width, int height, unsigned char* rgba)
{ (void)target; TODO_ONCE("gfxReadPixels"); memset(rgba, 0, (size_t)width * (size_t)height * 4u); }
void gfxReadRect(unsigned int src_target, int vw, int vh, int sx0, int sy0, int sx1, int sy1, int w, int h, unsigned char* rgba)
{ (void)src_target; (void)vw; (void)vh; (void)sx0; (void)sy0; (void)sx1; (void)sy1; memset(rgba, 0, (size_t)w * (size_t)h * 4u); }

unsigned int gfxBlurApply(unsigned int scene_target, unsigned int scene_color, int w, int h, int strength)
{ (void)scene_color; (void)w; (void)h; (void)strength; return scene_target; }
/* ---- Final copy of the scene to the window (slice 1) ------------------------------------------------------------------------- */
/* The post shader (NTSC colours, brightness, dither) is a later slice: gfxPresentPost reports "unavailable", so the core falls back to the
 * plain linear copy below. Rectangles come with the origin at the bottom-left, as OpenGL had them. */

static unsigned int present_source;

void gfxPresentBegin(unsigned int source_target, float black)
{
    float c[4];

    present_source = source_target;
    flush_draws();
    if (!acquire_swap()) return;
    c[0] = c[1] = c[2] = black; c[3] = 1.0f;
    clear_pass(swap_image, NULL, c, 0.0f);
}

int gfxPresentPost(unsigned int scene_color, int x, int y, int vw, int vh, const GfxPostParams* p)
{ (void)scene_color; (void)x; (void)y; (void)vw; (void)vh; (void)p; return 0; }

void gfxPresentBlit(int src_w, int src_h, int x, int y, int vw, int vh)
{
    Obj* t = obj_get(present_source);
    Obj* c = (t != NULL) ? obj_get(t->color) : NULL;
    SDL_GPUBlitInfo bi;

    if ((c == NULL) || (swap_image == NULL) || (vw <= 0) || (vh <= 0)) return;
    flush_draws();

    SDL_zero(bi);
    bi.source.texture = c->tex;
    bi.source.w = (Uint32)src_w; bi.source.h = (Uint32)src_h;
    bi.destination.texture = swap_image;
    bi.destination.x = (Uint32)x;
    bi.destination.y = (Uint32)((int)swap_h - (y + vh));   /* bottom-left origin -> top-left */
    bi.destination.w = (Uint32)vw; bi.destination.h = (Uint32)vh;
    bi.load_op = SDL_GPU_LOADOP_LOAD;
    bi.flip_mode = SDL_FLIP_NONE;
    bi.filter = SDL_GPU_FILTER_LINEAR;
    SDL_BlitGPUTexture(cmd(), &bi);
    frame_presented = 1;
}

void gfxPresentEnd(void) { }

/* No GPU timers in this backend: gfxTimerAvailable never reports a ready frame, so the core records no GPU times */
void gfxTimerEnsureSlots(void) { }
void gfxTimerEnsureStamps(void) { }
void gfxTimerBegin(int slot) { (void)slot; }
void gfxTimerStamp(int slot, int index) { (void)slot; (void)index; }
void gfxTimerEnd(void) { }
int gfxTimerAvailable(int slot) { (void)slot; return 0; }
double gfxTimerElapsedMs(int slot) { (void)slot; return 0.0; }
uint64_t gfxTimerStampNs(int slot, int index) { (void)slot; (void)index; return 0; }
