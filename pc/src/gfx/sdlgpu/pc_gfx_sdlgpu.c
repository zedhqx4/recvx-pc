/* PC port: SDL_GPU backend of pc_gfx.h (Vulkan, Direct3D 12 and, later, Metal through one code path).
 *
 * STATUS: phase 1 (device, swapchain, presenting), slice 1 of phase 2 (textures, scene targets, clears and the final copy of the scene to
 * the window), slice 2 (the draw path), slice 3 (render texture, strip copies, read-back) and slice 4 (post pass and motion blur) are real
 * on Vulkan (SPIR-V). Direct3D 12 runs the same code with HLSL compiled to DXBC at start-up (slice 5, never run yet). The functions marked "stub" succeed without doing anything and log once that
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
    int rt;                         /* created with colour-target usage (a blit or a draw can write to it) */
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
void gfxPlatformHints(void) { }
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
    pcLog("sdlgpu: textures, scene targets, clears, the final copy and the draw path (Vulkan), render textures, copies, read-back, the post pass and the blur work (Vulkan: SPIR-V; Direct3D 12: HLSL compiled at start-up, untested)%s", selftest ? " (gpu_selftest=1: the scene is cleared to a pulsing colour each frame, draws go on top of it)" : "");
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
    o->rt = (usage & SDL_GPU_TEXTUREUSAGE_COLOR_TARGET) != 0;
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
extern const unsigned char sdlgpu_fullscreen_vert_spv[];
extern const unsigned int sdlgpu_fullscreen_vert_spv_size;
extern const unsigned char sdlgpu_post_frag_spv[];
extern const unsigned int sdlgpu_post_frag_spv_size;
extern const unsigned char sdlgpu_blur_frag_spv[];
extern const unsigned int sdlgpu_blur_frag_spv_size;
/* The same shaders as HLSL 5.1 text (shaders_hlsl.c), for Direct3D 12: compiled to DXBC at start-up, see dxbc_compile() */
extern const char sdlgpu_main_vert_hlsl[];
extern const unsigned int sdlgpu_main_vert_hlsl_size;
extern const char sdlgpu_main_frag_hlsl[];
extern const unsigned int sdlgpu_main_frag_hlsl_size;
extern const char sdlgpu_fullscreen_vert_hlsl[];
extern const unsigned int sdlgpu_fullscreen_vert_hlsl_size;
extern const char sdlgpu_post_frag_hlsl[];
extern const unsigned int sdlgpu_post_frag_hlsl_size;
extern const char sdlgpu_blur_frag_hlsl[];
extern const unsigned int sdlgpu_blur_frag_hlsl_size;

/* Uniform blocks: only vec4 / ivec4 slots (std140), mirrored by the blocks in main.vert and main.frag. Keep them in step. */
typedef struct VertUniforms { float p0[4], p1[4], p2[4], p3[4]; int i0[4]; } VertUniforms;
typedef struct FragUniforms { float f0[4], f1[4], f2[4]; int i0[4], i1[4], i2[4], i3[4]; } FragUniforms;
typedef char vert_uniforms_size_check[(sizeof(VertUniforms) == 80) ? 1 : -1];
typedef char frag_uniforms_size_check[(sizeof(FragUniforms) == 112) ? 1 : -1];

/* Everything that makes two pipelines different. Only ints, so memcmp works. */
typedef struct PipeKey
{
    int color_fmt, depth_fmt, topology, cull, depth_test, depth_write, blend, premult, op, src, dst;
    int alpha_only;   /* colour mask = alpha only (gfxCopyAlpha); depth_fmt 0 = the target has no depth buffer */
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
    int alpha_only;
} DrawCmd;

enum { MAX_PIPES = 512, SAMPLERS = 8 };

static GfxDrawInit dinit;
static int draws_ok;                 /* shaders and pipelines can be built (SPIR-V or DXBC available) */
static SDL_GPUShader *vert_shader, *frag_shader;
static Pipe pipes[MAX_PIPES];
static SDL_GPUSampler* samplers[SAMPLERS];
static unsigned int white_tex;       /* 1x1 white texture bound when a draw samples nothing */
static int next_alpha_only;          /* set around the gfxDraw of gfxCopyAlpha: the packet has no colour-mask field */

static DrawCmd* queue;
static unsigned int queue_count, queue_cap;
static GfxVertex* stage;             /* CPU copy of the queued vertices */
static unsigned int stage_count, stage_cap;
static SDL_GPUBuffer* vbuf;          /* GPU vertex buffer, filled by append during a frame */

/* ---- Shader source: SPIR-V (Vulkan) or HLSL compiled at start-up (Direct3D 12) -------------------------------------------------- */
/* SDL_GPU's Direct3D 12 driver takes DXBC or DXIL, not SPIR-V. The HLSL is translated from the same SPIR-V by SPIRV-Cross when the shaders are built
 * (pc/tools/shaders/build_shaders.py), and compiled here with the system's d3dcompiler_47.dll (Windows 10 has it), so neither the build nor the CI needs
 * fxc. shader_format is chosen once, in gfxDrawInit. Windows only: on other systems Direct3D 12 does not exist. */

static SDL_GPUShaderFormat shader_format;   /* SDL_GPU_SHADERFORMAT_SPIRV or SDL_GPU_SHADERFORMAT_DXBC; 0 = no shaders (draws disabled) */

#ifdef _WIN32
#define DX_CALL __stdcall
typedef struct DxBlob DxBlob;
typedef struct DxBlobVtbl   /* ID3DBlob: IUnknown (3 methods) then GetBufferPointer, GetBufferSize */
{
    void* query_interface;
    void* add_ref;
    unsigned long (DX_CALL *release)(DxBlob*);
    void* (DX_CALL *get_buffer_pointer)(DxBlob*);
    size_t (DX_CALL *get_buffer_size)(DxBlob*);
} DxBlobVtbl;
struct DxBlob { const DxBlobVtbl* v; };
typedef long (DX_CALL *PFN_D3DCompile)(const void* src, size_t src_size, const char* name, const void* defines, void* include,
                                       const char* entry, const char* target, unsigned flags1, unsigned flags2, DxBlob** code, DxBlob** errors);

static SDL_SharedObject* d3dc_lib;
static PFN_D3DCompile d3dc_compile;

static int d3dc_load(void)
{
    static int tried;

    if (!tried)
    {
        tried = 1;
        d3dc_lib = SDL_LoadObject("d3dcompiler_47.dll");
        if (d3dc_lib != NULL) d3dc_compile = (PFN_D3DCompile)SDL_LoadFunction(d3dc_lib, "D3DCompile");
        if (d3dc_compile == NULL) pcLog("sdlgpu: d3dcompiler_47.dll or D3DCompile not found: %s", SDL_GetError());
    }
    return d3dc_compile != NULL;
}

/* HLSL text -> DXBC. On success *blob owns the code (release it with dxbc_release after SDL_CreateGPUShader, which copies it). */
static int dxbc_compile(const char* hlsl, unsigned int size, SDL_GPUShaderStage stage_kind, const void** code, unsigned int* code_size, void** blob)
{
    DxBlob* out = NULL;
    DxBlob* err = NULL;
    long hr;

    if (!d3dc_load()) return 0;
    /* flags1: 1 << 15 = D3DCOMPILE_OPTIMIZATION_LEVEL3 */
    hr = d3dc_compile(hlsl, size, "recvx.hlsl", NULL, NULL, "main", (stage_kind == SDL_GPU_SHADERSTAGE_VERTEX) ? "vs_5_1" : "ps_5_1", 1u << 15, 0, &out, &err);
    if ((hr < 0) || (out == NULL))
    {
        const char* msg = (err != NULL) ? (const char*)err->v->get_buffer_pointer(err) : "";
        pcLog("sdlgpu: D3DCompile failed (0x%08x) for the %s shader: %.900s", (unsigned)hr, (stage_kind == SDL_GPU_SHADERSTAGE_VERTEX) ? "vertex" : "fragment", msg);
        if (err != NULL) err->v->release(err);
        if (out != NULL) out->v->release(out);
        return 0;
    }
    if (err != NULL) err->v->release(err);   /* warnings only */
    *code = out->v->get_buffer_pointer(out);
    *code_size = (unsigned int)out->v->get_buffer_size(out);
    *blob = out;
    return 1;
}

static void dxbc_release(void* blob)
{
    if (blob != NULL) ((DxBlob*)blob)->v->release((DxBlob*)blob);
}
#else
static int dxbc_compile(const char* hlsl, unsigned int size, SDL_GPUShaderStage stage_kind, const void** code, unsigned int* code_size, void** blob)
{
    (void)hlsl; (void)size; (void)stage_kind; (void)code; (void)code_size; (void)blob;
    return 0;   /* no Direct3D outside Windows */
}
static void dxbc_release(void* blob) { (void)blob; }
#endif

static SDL_GPUShader* make_shader_src(const unsigned char* spv, unsigned int spv_size, const char* hlsl, unsigned int hlsl_size,
                                      SDL_GPUShaderStage stage_kind, Uint32 samplers_n, Uint32 ubos_n)
{
    SDL_GPUShaderCreateInfo si;
    SDL_GPUShader* sh;
    const void* code = spv;
    unsigned int code_size = spv_size;
    void* blob = NULL;

    if (shader_format == SDL_GPU_SHADERFORMAT_DXBC)
    {
        if (!dxbc_compile(hlsl, hlsl_size, stage_kind, &code, &code_size, &blob)) return NULL;
    }
    SDL_zero(si);
    si.code = (const Uint8*)code;
    si.code_size = code_size;
    si.entrypoint = "main";
    si.format = shader_format;
    si.stage = stage_kind;
    si.num_samplers = samplers_n;
    si.num_uniform_buffers = ubos_n;
    sh = SDL_CreateGPUShader(device, &si);
    dxbc_release(blob);
    if (sh == NULL) pcLog("sdlgpu: cannot create the %s shader: %s", (stage_kind == SDL_GPU_SHADERSTAGE_VERTEX) ? "vertex" : "fragment", SDL_GetError());
    return sh;
}

/* make_shader(symbol prefix, stage, samplers, uniform buffers): picks the SPIR-V and the HLSL arrays of that shader */
#define make_shader(sym, stage, samplers, ubos) make_shader_src(sym##_spv, sym##_spv_size, sym##_hlsl, sym##_hlsl_size, (stage), (samplers), (ubos))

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
    SDL_GPUVertexAttribute attr[6];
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
    attr[5].location = 5; attr[5].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attr[5].offset = (Uint32)offsetof(GfxVertex, nx);

    pi.vertex_shader = vert_shader;
    pi.fragment_shader = frag_shader;
    pi.vertex_input_state.vertex_buffer_descriptions = &vb;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = attr;
    pi.vertex_input_state.num_vertex_attributes = 6;
    pi.primitive_type = sdl_topology(k->topology);

    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = k->cull ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_NONE;
    pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;   /* OpenGL's default (the GL backend never calls glFrontFace). SDL flips the Vulkan viewport "for consistency with other
                                                           backends", so NDC is y-up and CCW means the same thing as in GL. Checked in SDL's source; the game never turns culling on in this branch */
    pi.rasterizer_state.enable_depth_clip = true;                          /* OpenGL clips against near and far by default */

    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;

    /* Z test: GEQUAL when z_float (clear 0), LEQUAL otherwise (clear 1). OpenGL never writes depth with the test off, Vulkan would. */
    pi.depth_stencil_state.compare_op = dinit.z_float ? SDL_GPU_COMPAREOP_GREATER_OR_EQUAL : SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pi.depth_stencil_state.enable_depth_test = (k->depth_fmt != 0) && (k->depth_test != 0);
    pi.depth_stencil_state.enable_depth_write = (k->depth_fmt != 0) && (k->depth_test != 0) && (k->depth_write != 0);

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
    if (k->alpha_only)
    {
        ct.blend_state.enable_color_write_mask = true;
        ct.blend_state.color_write_mask = SDL_GPU_COLORCOMPONENT_A;
    }
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    pi.target_info.depth_stencil_format = (k->depth_fmt != 0) ? (SDL_GPUTextureFormat)k->depth_fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
    pi.target_info.has_depth_stencil_target = k->depth_fmt != 0;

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
    {
        SDL_GPUShaderFormat have = SDL_GetGPUShaderFormats(device);

        shader_format = (have & SDL_GPU_SHADERFORMAT_SPIRV) ? SDL_GPU_SHADERFORMAT_SPIRV : ((have & SDL_GPU_SHADERFORMAT_DXBC) ? SDL_GPU_SHADERFORMAT_DXBC : 0);
    }
    if (shader_format == 0)
    {
        pcLog("sdlgpu: this driver (%s) takes neither SPIR-V nor DXBC: draws are disabled", SDL_GetGPUDeviceDriver(device));
        return 1;   /* the window, targets and presenting still work, so the selftest runs */
    }
    vert_shader = make_shader(sdlgpu_main_vert, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    frag_shader = make_shader(sdlgpu_main_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    if ((vert_shader == NULL) || (frag_shader == NULL))
    {
        if (vert_shader != NULL) { SDL_ReleaseGPUShader(device, vert_shader); vert_shader = NULL; }
        if (frag_shader != NULL) { SDL_ReleaseGPUShader(device, frag_shader); frag_shader = NULL; }
        if (shader_format != SDL_GPU_SHADERFORMAT_DXBC) return 0;
        /* Direct3D 12: the HLSL could not be compiled (the log says why). Keep the window and the presenting alive with draws off, as before this slice. */
        pcLog("sdlgpu: the Direct3D 12 shaders could not be built: draws are disabled");
        return 1;
    }
    white_tex = make_texture(1, 1, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if ((white_tex == 0) || !upload_rgba(obj_get(white_tex)->tex, white, 1, 1)) return 0;
    draws_ok = 1;
    pcLog("sdlgpu: draw path ready (%s shaders, z_float=%d, z_quant=%d, model_precise=%d)", (shader_format == SDL_GPU_SHADERFORMAT_SPIRV) ? "SPIR-V" : "HLSL compiled to DXBC", dinit.z_float, dinit.z_quant, dinit.model_precise);
    return 1;
}

static void post_shutdown(void);   /* slice 4, below */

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
    post_shutdown();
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
    c->alpha_only = next_alpha_only;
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
        const Obj* dobj = ((t != NULL) && (t->depth != 0)) ? obj_get(t->depth) : NULL;
        const int has_depth = (t != NULL) && (t->depth != 0);   /* copy and render-texture targets have colour only */
        const Obj* tex;
        SDL_GPUTexture* want_tex;
        SDL_GPUSampler* want_smp;
        SDL_GPUGraphicsPipeline* pipe;
        PipeKey key;
        VertUniforms vu;
        FragUniforms fu;
        int rect[4];

        if ((t == NULL) || (t->kind != OBJ_TARGET) || (co == NULL) || (co->tex == NULL) || (has_depth && ((dobj == NULL) || (dobj->tex == NULL))))
        {
            if (!warned_target) { warned_target = 1; pcLog("sdlgpu: a draw targets an object without textures; draws to it are skipped"); }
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
            if (has_depth)
            {
                di.texture = dobj->tex;
                di.load_op = SDL_GPU_LOADOP_LOAD;
                di.store_op = SDL_GPU_STOREOP_STORE;
                di.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
                di.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            }
            pass = SDL_BeginGPURenderPass(cmd(), &ci, 1, has_depth ? &di : NULL);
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
        key.depth_fmt = has_depth ? dobj->fmt : 0;
        key.alpha_only = d->alpha_only;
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

/* ---- Render texture, copies and read-back (slice 3) -------------------------------------------------------------------------- */
/* Row convention. The core still talks in OpenGL terms: the SCENE target counts y from the BOTTOM, while textures (the render texture and the
 * persistent copies) are addressed by memory row, row 0 first. In SDL_GPU every texture, targets included, has row 0 on top. So a scene y becomes
 * (height - y) and a texture row stays as it is; a rectangle given as two corners may be "inverted" (that is how the core asks for a mirror), and
 * the mirror survives the conversion because it is recomputed from the two rectangles (see blit_rects). */

/* Clips one axis of a scaled blit the way glBlitFramebuffer does: both ranges are cut to their texture and the other one is cut in proportion.
 * Returns 0 when nothing is left. s0,s1 / d0,d1 are the two corners of the source / destination range. */
static int clip_axis(double* s0, double* s1, int smax, double* d0, double* d1, int dmax)
{
    double lo = 0.0, hi = 1.0, ds = *s1 - *s0, dd = *d1 - *d0, a[4], b[4], t0, t1;
    int i;

    if ((ds == 0.0) || (dd == 0.0)) return 0;
    a[0] = *s0; b[0] = ds; a[1] = *d0; b[1] = dd;   /* position(t) = a + t*b, must stay inside [0, max] */
    for (i = 0; i < 2; i++)
    {
        double max = (i == 0) ? (double)smax : (double)dmax;

        t0 = (0.0 - a[i]) / b[i];
        t1 = (max - a[i]) / b[i];
        if (t0 > t1) { double s = t0; t0 = t1; t1 = s; }
        if (t0 > lo) lo = t0;
        if (t1 < hi) hi = t1;
    }
    if (lo >= hi) return 0;
    {
        double ns0 = *s0 + lo * ds, ns1 = *s0 + hi * ds, nd0 = *d0 + lo * dd, nd1 = *d0 + hi * dd;

        *s0 = ns0; *s1 = ns1; *d0 = nd0; *d1 = nd1;
    }
    return 1;
}

/* Scaled blit with GL semantics: source and destination are given by two corners each (x0,y0)-(x1,y1) in the texture's own row order (top row 0).
 * A corner order that differs between the two rectangles mirrors the image on that axis. Linear or nearest filter. */
static void blit_rects(SDL_GPUTexture* src, int sw, int sh, double sx0, double sy0, double sx1, double sy1,
                       SDL_GPUTexture* dst, int dw, int dh, double dx0, double dy0, double dx1, double dy1, int linear)
{
    SDL_GPUBlitInfo bi;
    int flip_x = ((sx1 - sx0) * (dx1 - dx0)) < 0.0, flip_y = ((sy1 - sy0) * (dy1 - dy0)) < 0.0;
    double sxa, sxb, sya, syb, dxa, dxb, dya, dyb;
    int srx, sry, srw, srh, drx, dry, drw, drh;

    if ((src == NULL) || (dst == NULL)) return;
    if (!clip_axis(&sx0, &sx1, sw, &dx0, &dx1, dw)) return;
    if (!clip_axis(&sy0, &sy1, sh, &dy0, &dy1, dh)) return;
    sxa = (sx0 < sx1) ? sx0 : sx1; sxb = (sx0 < sx1) ? sx1 : sx0;
    sya = (sy0 < sy1) ? sy0 : sy1; syb = (sy0 < sy1) ? sy1 : sy0;
    dxa = (dx0 < dx1) ? dx0 : dx1; dxb = (dx0 < dx1) ? dx1 : dx0;
    dya = (dy0 < dy1) ? dy0 : dy1; dyb = (dy0 < dy1) ? dy1 : dy0;
    srx = (int)floor(sxa + 0.5); srw = (int)floor(sxb + 0.5) - srx;
    sry = (int)floor(sya + 0.5); srh = (int)floor(syb + 0.5) - sry;
    drx = (int)floor(dxa + 0.5); drw = (int)floor(dxb + 0.5) - drx;
    dry = (int)floor(dya + 0.5); drh = (int)floor(dyb + 0.5) - dry;
    if ((srw <= 0) || (srh <= 0) || (drw <= 0) || (drh <= 0)) return;

    SDL_zero(bi);
    bi.source.texture = src;
    bi.source.x = (Uint32)srx; bi.source.y = (Uint32)sry; bi.source.w = (Uint32)srw; bi.source.h = (Uint32)srh;
    bi.destination.texture = dst;
    bi.destination.x = (Uint32)drx; bi.destination.y = (Uint32)dry; bi.destination.w = (Uint32)drw; bi.destination.h = (Uint32)drh;
    bi.load_op = SDL_GPU_LOADOP_LOAD;
    bi.flip_mode = (SDL_FlipMode)((flip_x ? SDL_FLIP_HORIZONTAL : 0) | (flip_y ? SDL_FLIP_VERTICAL : 0));
    bi.filter = linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd(), &bi);
}

/* Blit between two objects with the core's coordinates: the SOURCE is a scene target (y from the bottom), the destination a texture (memory rows) */
static void blit_scene_to_texture(const Obj* scene_color, double sx0, double sy0, double sx1, double sy1,
                                  const Obj* dst, double dx0, double dy0, double dx1, double dy1)
{
    if ((scene_color == NULL) || (scene_color->tex == NULL) || (dst == NULL) || (dst->tex == NULL)) return;
    blit_rects(scene_color->tex, scene_color->w, scene_color->h, sx0, (double)scene_color->h - sy0, sx1, (double)scene_color->h - sy1,
               dst->tex, dst->w, dst->h, dx0, dy0, dx1, dy1, 1);
}

static const Obj* target_color(unsigned int target)
{
    const Obj* t = obj_get(target);

    return (t != NULL) ? obj_get(t->color) : NULL;
}

static unsigned int copy_dst;      /* the texture the strip copies write to (set by gfxCopyBegin) */
static unsigned int copy_target;   /* a depth-less target over copy_dst, for the alpha pass */

int gfxRenderTextureCreate(unsigned int* texture, unsigned int* target, int size)
{
    static const float clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    unsigned int h, tg;

    flush_draws();
    h = make_texture(size, size, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
    tg = (h != 0) ? make_target(h, 0) : 0;
    if ((h == 0) || (tg == 0))
    {
        obj_free(h);
        *texture = *target = 0;
        return 0;
    }
    clear_pass(obj_get(h)->tex, NULL, clear, 0.0f);   /* transparent black, like the GL version */
    *texture = h;
    *target = tg;
    return 1;
}

void gfxRenderTextureDestroy(unsigned int texture, unsigned int target)
{
    flush_draws();
    obj_free(target);
    obj_free(texture);
    obj_free(copy_target);
    copy_target = 0;
    copy_dst = 0;
}

/* Every pass here is explicit, so there is no "current target" to put back */
void gfxSceneRestore(unsigned int target, int width, int height, int scissor_on, const int scissor[4])
{ (void)target; (void)width; (void)height; (void)scissor_on; (void)scissor; }

void gfxRenderTextureBlit(unsigned int src_target, unsigned int dst_target, int sx0, int sy0, int sx1, int sy1,
                          int dx0, int dy0, int dx1, int dy1)
{
    flush_draws();   /* what is queued has to be in the scene before it is copied */
    blit_scene_to_texture(target_color(src_target), sx0, sy0, sx1, sy1, target_color(dst_target), dx0, dy0, dx1, dy1);
}

int gfxCopyBegin(unsigned int* texture, int alloc_mode, int alloc_w, int alloc_h, unsigned int src_target)
{
    const SDL_GPUTextureUsageFlags use = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    Obj* o;

    (void)src_target;   /* the source is named again in gfxCopyBlit */
    flush_draws();      /* queued draws may still sample the old storage, and a new allocation replaces it */
    o = obj_get(*texture);
    if ((o == NULL) || (o->kind != OBJ_TEX))
    {
        unsigned int h = make_texture(alloc_w, alloc_h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, use);

        if (h == 0) return 0;
        *texture = h;
        o = obj_get(h);
    }
    else if ((alloc_mode == 1) || (o->tex == NULL) || !o->rt)
    {
        /* (re)allocate; a texture first made by an upload has no colour-target usage, so it also has to be remade */
        if ((o->tex == NULL) || !o->rt || (o->w != alloc_w) || (o->h != alloc_h))
        {
            SDL_GPUTextureCreateInfo ci;
            SDL_GPUTexture* fresh;

            SDL_zero(ci);
            ci.type = SDL_GPU_TEXTURETYPE_2D;
            ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            ci.usage = use;
            ci.width = (Uint32)alloc_w; ci.height = (Uint32)alloc_h;
            ci.layer_count_or_depth = 1; ci.num_levels = 1; ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
            fresh = SDL_CreateGPUTexture(device, &ci);
            if (fresh == NULL) { pcLog("sdlgpu: cannot allocate a %dx%d copy texture: %s", alloc_w, alloc_h, SDL_GetError()); return 0; }
            if (o->tex != NULL) SDL_ReleaseGPUTexture(device, o->tex); else tex_alive++;
            o->tex = fresh;
            o->w = alloc_w; o->h = alloc_h; o->fmt = (int)SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; o->rt = 1;
        }
        o->linear = 1; o->wrap_u = o->wrap_v = 0;   /* "linear filtering and repeat" */
    }
    /* alloc_mode 2 (orphan) and 0 (keep): the same storage is reused; the clear that follows overwrites it */

    copy_dst = *texture;
    if (copy_target == 0) copy_target = make_target(0, 0);
    if (copy_target == 0) return 0;
    obj_get(copy_target)->color = copy_dst;
    obj_get(copy_target)->depth = 0;
    return 1;
}

void gfxCopyClear(void)
{
    static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    Obj* d = obj_get(copy_dst);

    if ((d != NULL) && (d->tex != NULL)) clear_pass(d->tex, NULL, black, 0.0f);   /* each capture starts opaque black */
}

void gfxCopyBlit(unsigned int scene_color, unsigned int src_target, int scene_w, int scene_h,
                 int dx, int dy, int dw, int dh, int sx0, int sy0, int sx1, int sy1)
{
    (void)src_target; (void)scene_w; (void)scene_h;
    flush_draws();
    blit_scene_to_texture(obj_get(scene_color), sx0, sy0, sx1, sy1, obj_get(copy_dst), dx, dy, dx + dw, dy + dh);
}

/* Alpha = 1 inside the rectangle, colour untouched (the PS2 hands over RGB32 texels with A = 0x80): a quad that writes only the alpha channel */
void gfxCopyAlpha(int x, int y, int w, int h)
{
    const Obj* d = obj_get(copy_dst);
    GfxDrawPacket p;
    GfxVertex v[4];
    int k;
    const float xs[4] = { (float)x, (float)(x + w), (float)x, (float)(x + w) };
    const float ys[4] = { (float)y, (float)y, (float)(y + h), (float)(y + h) };

    if ((d == NULL) || (d->tex == NULL) || (copy_target == 0)) return;
    memset(&p, 0, sizeof(p));
    p.target = copy_target;
    p.viewport_w = d->w; p.viewport_h = d->h;
    p.target_size[0] = (float)d->w; p.target_size[1] = (float)d->h;
    p.screen_space = 1;
    memset(v, 0, sizeof(v));
    for (k = 0; k < 4; k++) { v[k].x = xs[k]; v[k].y = ys[k]; v[k].z = 0.5f; v[k].a = 1.0f; v[k].q = 1.0f; }
    next_alpha_only = 1;
    gfxDraw(&p, v, 4, GFX_TRIANGLE_STRIP);
    next_alpha_only = 0;
}

/* ---- Read-back ---------------------------------------------------------------------------------------------------------------
 * The GPU has to finish before the CPU can read, so the frame's command buffer is submitted early and waited for (glReadPixels stalled the same
 * way). That is only possible while the swapchain image has not been acquired in this command buffer; the core reads before presenting. */

static int download_rgba(SDL_GPUTexture* tex, int x, int y, int w, int h, unsigned char* out)
{
    SDL_GPUTransferBufferCreateInfo tci;
    SDL_GPUTransferBuffer* tb;
    SDL_GPUTextureRegion reg;
    SDL_GPUTextureTransferInfo dst;
    SDL_GPUCopyPass* copy;
    SDL_GPUFence* fence;
    void* map;
    Uint32 bytes = (Uint32)w * (Uint32)h * 4u;

    if (swap_tried)
    {
        static int warned;

        if (!warned) { warned = 1; pcLog("sdlgpu: a read-back came after the swapchain image was acquired; it returns black"); }
        return 0;
    }
    SDL_zero(tci);
    tci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tci.size = bytes;
    tb = SDL_CreateGPUTransferBuffer(device, &tci);
    if (tb == NULL) return 0;
    SDL_zero(reg);
    reg.texture = tex; reg.x = (Uint32)x; reg.y = (Uint32)y; reg.w = (Uint32)w; reg.h = (Uint32)h; reg.d = 1;
    SDL_zero(dst);
    dst.transfer_buffer = tb; dst.pixels_per_row = (Uint32)w; dst.rows_per_layer = (Uint32)h;
    copy = SDL_BeginGPUCopyPass(cmd());
    if (copy == NULL) { SDL_ReleaseGPUTransferBuffer(device, tb); return 0; }
    SDL_DownloadFromGPUTexture(copy, &reg, &dst);
    SDL_EndGPUCopyPass(copy);
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(frame_cmd);
    frame_cmd = NULL;
    if (fence == NULL) { SDL_ReleaseGPUTransferBuffer(device, tb); return 0; }
    SDL_WaitForGPUFences(device, true, &fence, 1);
    SDL_ReleaseGPUFence(device, fence);
    map = SDL_MapGPUTransferBuffer(device, tb, false);
    if (map != NULL)
    {
        memcpy(out, map, bytes);
        SDL_UnmapGPUTransferBuffer(device, tb);
    }
    SDL_ReleaseGPUTransferBuffer(device, tb);
    return map != NULL;
}

void gfxReadPixels(unsigned int target, int width, int height, unsigned char* rgba)
{
    const Obj* c = target_color(target);
    unsigned int tmp;
    size_t row = (size_t)width * 4u, i;
    unsigned char* top_first;
    int ok = 0;

    memset(rgba, 0, row * (size_t)height);
    flush_draws();
    if ((c == NULL) || (c->tex == NULL)) return;
    /* the scene may be RGBA16F: a blit into an RGBA8 texture converts it */
    tmp = make_texture(width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
    top_first = (unsigned char*)malloc(row * (size_t)height);
    if ((tmp != 0) && (top_first != NULL))
    {
        blit_rects(c->tex, c->w, c->h, 0, 0, c->w, c->h, obj_get(tmp)->tex, width, height, 0, 0, width, height, 0);
        ok = download_rgba(obj_get(tmp)->tex, 0, 0, width, height, top_first);
    }
    if (ok)
    {
        for (i = 0; i < (size_t)height; i++) memcpy(rgba + i * row, top_first + ((size_t)height - 1u - i) * row, row);   /* the API returns the bottom row first */
    }
    free(top_first);
    obj_free(tmp);
}

void gfxReadRect(unsigned int src_target, int vw, int vh, int sx0, int sy0, int sx1, int sy1, int w, int h, unsigned char* rgba)
{
    static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    static unsigned int store;   /* 512x512 scratch the strip is scaled into */
    const Obj* c = target_color(src_target);
    Obj* s;

    memset(rgba, 0, (size_t)w * (size_t)h * 4u);
    flush_draws();
    if ((c == NULL) || (c->tex == NULL) || (w <= 0) || (h <= 0) || (w > 512) || (h > 512)) return;
    if (obj_get(store) == NULL)
    {
        store = make_texture(512, 512, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
        if (store == 0) return;
    }
    s = obj_get(store);
    clear_pass(s->tex, NULL, black, 0.0f);
    if ((vw > 0) && (vh > 0)) blit_scene_to_texture(c, sx0, sy0, sx1, sy1, s, 0, 0, vw, vh);
    download_rgba(s->tex, 0, 0, w, h, rgba);   /* row 0 of the strip is row 0 of the scratch: already top first */
}

/* ---- Post pass and motion blur (slice 4) ------------------------------------------------------------------------------------ */
/* Both are one full-screen triangle drawn with a fragment shader that samples the scene colour (fullscreen.vert + post.frag / blur.frag, the
 * same maths as the OpenGL shaders). Shaders and pipelines are made on first use; if one cannot be made the failure is logged once and the
 * function reports "unavailable", so the core falls back to the plain copy (post) or to the unblurred scene (blur), as it does for OpenGL.
 * Vulkan only: Direct3D 12 has no SPIR-V (draws_ok == 0), so both stay unavailable there until its shaders exist. */

typedef struct PostUniforms { float a[4], b[4], c[4]; int i[4]; } PostUniforms;
typedef struct BlurUniforms { float k[4]; } BlurUniforms;
typedef char post_uniforms_size_check[(sizeof(PostUniforms) == 64) ? 1 : -1];

static SDL_GPUShader *fs_vert, *post_frag, *blur_frag;
static SDL_GPUGraphicsPipeline *post_pipe, *blur_pipe;
static int fs_failed;                               /* a shader or pipeline of this slice could not be made: stop trying */
static unsigned int blur_tex[2], blur_tgt[2];       /* the two history images and a target object over each (the core presents a target) */
static int blur_w, blur_h, blur_history, blur_valid;

/* No vertex buffer, no depth, no blend, no culling: the triangle's corners come from gl_VertexIndex in fullscreen.vert.
 * `variant` is a set of bits that make the description look more like the draw pipelines (which Direct3D 12 accepts):
 *   1 = depth clip on, 2 = depth/stencil fields filled in instead of zero, 4 = a vertex buffer and attribute the shader does not read.
 * Variant 0 works on Vulkan. Direct3D 12 refused it once (E_INVALIDARG, never understood), so fs_pipeline() below tries the others in turn. */
static SDL_GPUGraphicsPipeline* make_fs_pipeline(SDL_GPUShader* frag, SDL_GPUTextureFormat color_fmt, int variant)
{
    SDL_GPUGraphicsPipelineCreateInfo pi;
    SDL_GPUColorTargetDescription ct;
    SDL_GPUVertexBufferDescription vb;
    SDL_GPUVertexAttribute attr;

    SDL_zero(pi);
    SDL_zero(ct);
    pi.vertex_shader = fs_vert;
    pi.fragment_shader = frag;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pi.rasterizer_state.enable_depth_clip = (variant & 1) != 0;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    if (variant & 2)
    {
        pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
        pi.depth_stencil_state.front_stencil_state.fail_op = pi.depth_stencil_state.back_stencil_state.fail_op = SDL_GPU_STENCILOP_KEEP;
        pi.depth_stencil_state.front_stencil_state.pass_op = pi.depth_stencil_state.back_stencil_state.pass_op = SDL_GPU_STENCILOP_KEEP;
        pi.depth_stencil_state.front_stencil_state.depth_fail_op = pi.depth_stencil_state.back_stencil_state.depth_fail_op = SDL_GPU_STENCILOP_KEEP;
        pi.depth_stencil_state.front_stencil_state.compare_op = pi.depth_stencil_state.back_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
    }
    if (variant & 4)
    {
        SDL_zero(vb);
        SDL_zero(attr);
        vb.slot = 0; vb.pitch = 8; vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        attr.location = 0; attr.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2; attr.offset = 0;
        pi.vertex_input_state.vertex_buffer_descriptions = &vb;
        pi.vertex_input_state.num_vertex_buffers = 1;
        pi.vertex_input_state.vertex_attributes = &attr;
        pi.vertex_input_state.num_vertex_attributes = 1;
    }
    ct.format = color_fmt;
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    pi.target_info.has_depth_stencil_target = false;
    return SDL_CreateGPUGraphicsPipeline(device, &pi);
}

/* Tries the plain description first and, if the driver refuses it, the variants above, logging each refusal with the driver's own message so the
 * log says what Direct3D 12 does and does not accept. Returns the first pipeline that was made (NULL if none). */
static SDL_GPUGraphicsPipeline* fs_pipeline(SDL_GPUShader* frag, SDL_GPUTextureFormat color_fmt, const char* what)
{
    static const int variants[] = { 0, 1, 3, 7 };
    int i;

    for (i = 0; i < (int)(sizeof(variants) / sizeof(variants[0])); i++)
    {
        SDL_GPUGraphicsPipeline* pipe = make_fs_pipeline(frag, color_fmt, variants[i]);

        if (pipe != NULL)
        {
            if (i > 0) pcLog("sdlgpu: the %s pipeline needed variant %d (bits: 1 depth clip, 2 depth/stencil filled, 4 dummy vertex input)", what, variants[i]);
            return pipe;
        }
        pcLog("sdlgpu: the %s pipeline (colour format %d, variant %d) was refused: %s", what, (int)color_fmt, variants[i], SDL_GetError());
    }
    return NULL;
}

/* The vertex shader every pass of this slice shares. */
static int fs_ready(void)
{
    if (!draws_ok || fs_failed) return 0;
    if (fs_vert == NULL)
    {
        fs_vert = make_shader(sdlgpu_fullscreen_vert, SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
        if (fs_vert == NULL) { fs_failed = 1; return 0; }
    }
    return 1;
}

static void blur_release(void)
{
    obj_free(blur_tgt[0]); obj_free(blur_tgt[1]);
    obj_free(blur_tex[0]); obj_free(blur_tex[1]);
    blur_tgt[0] = blur_tgt[1] = blur_tex[0] = blur_tex[1] = 0;
}

/* (Re)creates the history images when the scene size changes; a fresh history is "not valid yet" so the first frame is not mixed. */
static int blur_prepare(int w, int h)
{
    int i;

    if ((blur_tex[0] != 0) && (blur_w == w) && (blur_h == h)) return 1;
    blur_release();
    for (i = 0; i < 2; i++)
    {
        blur_tex[i] = make_texture(w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
        if (blur_tex[i] != 0) blur_tgt[i] = make_target(blur_tex[i], 0);
        if ((blur_tex[i] == 0) || (blur_tgt[i] == 0)) { blur_release(); fs_failed = 1; pcLog("sdlgpu: cannot create the motion blur history images"); return 0; }
    }
    blur_w = w; blur_h = h;
    blur_history = 0;
    blur_valid = 0;
    return 1;
}

static void post_shutdown(void)
{
    blur_release();
    if (post_pipe != NULL) SDL_ReleaseGPUGraphicsPipeline(device, post_pipe);
    if (blur_pipe != NULL) SDL_ReleaseGPUGraphicsPipeline(device, blur_pipe);
    if (fs_vert != NULL) SDL_ReleaseGPUShader(device, fs_vert);
    if (post_frag != NULL) SDL_ReleaseGPUShader(device, post_frag);
    if (blur_frag != NULL) SDL_ReleaseGPUShader(device, blur_frag);
    post_pipe = blur_pipe = NULL;
    fs_vert = post_frag = blur_frag = NULL;
    fs_failed = 0;
    blur_w = blur_h = 0;
}

/* The blur shader and pipeline, made on first use. */
static int blur_pipeline_ready(void)
{
    if (blur_pipe != NULL) return 1;
    if (blur_frag == NULL) blur_frag = make_shader(sdlgpu_blur_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
    if (blur_frag != NULL) blur_pipe = fs_pipeline(blur_frag, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, "blur");
    return blur_pipe != NULL;
}

/* Mixes the scene with the previous mixed image and returns the target to present. Same idea as the OpenGL version: two images, one is
 * read as history while the other is written, then they swap. */
unsigned int gfxBlurApply(unsigned int scene_target, unsigned int scene_color, int w, int h, int strength)
{
    SDL_GPUColorTargetInfo ci;
    SDL_GPUTextureSamplerBinding tb[2];
    SDL_GPURenderPass* pass;
    BlurUniforms u;
    const Obj* cur;
    const Obj* hist;
    const Obj* dst;
    int out;

    if (!fs_ready() || (w <= 0) || (h <= 0)) return scene_target;
    cur = obj_get(scene_color);
    if ((cur == NULL) || (cur->tex == NULL)) return scene_target;
    flush_draws();   /* the scene must be complete before it is read */
    if (!blur_prepare(w, h)) return scene_target;
    if (!blur_pipeline_ready()) { fs_failed = 1; return scene_target; }
    cur = obj_get(scene_color);   /* the object table may have grown while the images were made */
    out = 1 - blur_history;
    hist = obj_get(blur_tex[blur_history]);
    dst = obj_get(blur_tex[out]);

    SDL_zero(ci);
    ci.texture = dst->tex;
    ci.load_op = SDL_GPU_LOADOP_DONT_CARE;   /* the triangle covers every pixel */
    ci.store_op = SDL_GPU_STOREOP_STORE;
    pass = SDL_BeginGPURenderPass(cmd(), &ci, 1, NULL);
    if (pass == NULL) return scene_target;
    SDL_BindGPUGraphicsPipeline(pass, blur_pipe);
    SDL_zero(tb);
    tb[0].texture = cur->tex;  tb[0].sampler = get_sampler(7);   /* 7 = linear, clamp u and v */
    tb[1].texture = hist->tex; tb[1].sampler = get_sampler(7);
    SDL_BindGPUFragmentSamplers(pass, 0, tb, 2);
    SDL_zero(u);
    u.k[0] = blur_valid ? (float)strength / 100.0f : 0.0f;
    SDL_PushGPUFragmentUniformData(cmd(), 0, &u, (Uint32)sizeof(u));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);

    blur_history = out;
    blur_valid = 1;
    return blur_tgt[out];
}

/* ---- Final copy of the scene to the window (slice 1) and the post pass (slice 4) ---------------------------------------------- */
/* Rectangles come with the origin at the bottom-left, as OpenGL had them. gfxPresentPost draws the scene colour into the window rectangle
 * through post.frag (NTSC colours, RGB range, brightness / contrast / gamma, Bayer dither); when it reports "unavailable" the core uses the
 * plain linear copy of gfxPresentBlit instead. */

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
{
    SDL_GPUColorTargetInfo ci;
    SDL_GPUTextureSamplerBinding tb;
    SDL_GPURenderPass* pass;
    SDL_GPUViewport vp;
    PostUniforms u;
    const Obj* c = obj_get(scene_color);
    int top;

    if (!fs_ready() || (p == NULL) || (c == NULL) || (c->tex == NULL) || (vw <= 0) || (vh <= 0)) return 0;
    flush_draws();
    if (!acquire_swap()) return 0;
    if (post_frag == NULL)
    {
        post_frag = make_shader(sdlgpu_post_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
        if (post_frag != NULL) post_pipe = fs_pipeline(post_frag, SDL_GetGPUSwapchainTextureFormat(device, win), "post");
        if (post_pipe == NULL)
        {
            /* Diagnosis for the log: the blur pipeline shares the full-screen vertex shader with this one. If it can be made, the problem is in post.frag;
             * if not, it is in the vertex shader or in how the pipeline is described. */
            pcLog("sdlgpu: the post pipeline could not be made; trying the blur pipeline (same vertex shader) to see which shader the driver dislikes: %s",
                  blur_pipeline_ready() ? "the blur pipeline WORKS, so post.frag is the problem" : "the blur pipeline fails too, so the full-screen vertex shader or the pipeline description is the problem");
            fs_failed = 1;
            return 0;
        }
        pcLog("sdlgpu: post pass ready (swapchain format %d)", (int)SDL_GetGPUSwapchainTextureFormat(device, win));
    }

    top = (int)swap_h - (y + vh);   /* bottom-left origin -> top-left */
    SDL_zero(ci);
    ci.texture = swap_image;
    ci.load_op = SDL_GPU_LOADOP_LOAD;   /* gfxPresentBegin already cleared the window to grey */
    ci.store_op = SDL_GPU_STOREOP_STORE;
    pass = SDL_BeginGPURenderPass(cmd(), &ci, 1, NULL);
    if (pass == NULL) return 0;
    SDL_BindGPUGraphicsPipeline(pass, post_pipe);
    SDL_zero(vp);
    vp.x = (float)x; vp.y = (float)top; vp.w = (float)vw; vp.h = (float)vh; vp.min_depth = 0.0f; vp.max_depth = 1.0f;
    SDL_SetGPUViewport(pass, &vp);
    SDL_zero(tb);
    tb.texture = c->tex; tb.sampler = get_sampler(7);
    SDL_BindGPUFragmentSamplers(pass, 0, &tb, 1);

    SDL_zero(u);
    u.a[0] = (float)x; u.a[1] = (float)top; u.a[2] = (float)vw; u.a[3] = (float)vh;
    u.b[0] = p->dither_amp; u.b[1] = p->ntsc_mix; u.b[2] = p->brightness; u.b[3] = p->contrast;
    u.c[0] = p->gamma; u.c[1] = (float)swap_h;
    u.i[0] = p->rgb_mode;
    SDL_PushGPUFragmentUniformData(cmd(), 0, &u, (Uint32)sizeof(u));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    frame_presented = 1;
    return 1;
}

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

/* No GPU timers in this backend: SDL_GPU (3.4.18) has fences but no timestamp queries, so there is nothing to read GPU time from. gfxTimerAvailable never
 * reports a ready frame and the core records no GPU times. The core only calls gfxTimerEnsureSlots when GPU profiling is on (profile_game / perf_log),
 * so that is the moment to say so once in the log instead of leaving the user with empty GPU columns. */
void gfxTimerEnsureSlots(void)
{
    static int said;

    if (!said)
    {
        said = 1;
        pcLog("sdlgpu: GPU profiling was asked for, but SDL_GPU has no timestamp queries: GPU times are not recorded in this backend (use the OpenGL build for them)");
    }
}
void gfxTimerEnsureStamps(void) { }
void gfxTimerBegin(int slot) { (void)slot; }
void gfxTimerStamp(int slot, int index) { (void)slot; (void)index; }
void gfxTimerEnd(void) { }
int gfxTimerAvailable(int slot) { (void)slot; return 0; }
double gfxTimerElapsedMs(int slot) { (void)slot; return 0.0; }
uint64_t gfxTimerStampNs(int slot, int index) { (void)slot; (void)index; return 0; }
