/* PC port: SDL_GPU backend of pc_gfx.h (Vulkan, Direct3D 12 and, later, Metal through one code path).
 *
 * STATUS: phase 1 (device, swapchain, presenting) and slice 1 of phase 2 (textures, scene targets, clears and the final copy of the
 * scene to the window) are real. NOTHING IS DRAWN YET: gfxDraw and the other functions marked "stub" succeed without drawing and log
 * once that they were called. They are replaced slice by slice (see coord/PLAN_BACKENDS.md), each one checked by comparing an F8
 * capture against the OpenGL build.
 *
 * INI: gpu_driver=vulkan|direct3d12|metal forces a driver (default: SDL decides); gpu_debug=1 turns on the API validation layers;
 * gpu_selftest=1 clears the scene to a pulsing colour instead of the game's colour, which proves that the scene target reaches the window. */
#include <math.h>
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
    int linear, wrap_u, wrap_v;     /* sampler parameters, applied when the texture is bound by a draw (next slice) */
    unsigned int color, depth;      /* OBJ_TARGET: texture handles */
} Obj;
static Obj* objs;
static unsigned int obj_count, obj_cap, obj_hint;
static unsigned int tex_alive;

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
#define TODO_ONCE(name) do { static int once_; if (!once_) { once_ = 1; pcLog("sdlgpu: %s is not implemented yet (phase 1)", name); } } while (0)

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
    pcLog("sdlgpu: textures, scene targets, clears and the final copy work; nothing is drawn yet%s", selftest ? " (gpu_selftest=1: the scene is cleared to a pulsing colour)" : "");
    return 1;
}

/* Submits the frame. If the core presented nothing this frame (a redraw while paused, say), the window shows the pulsing test colour. */
void gfxSwap(void)
{
    if (device == NULL) return;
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
    if ((frames % 600u) == 0) pcLog("sdlgpu: %u frames presented, %u textures alive", frames, tex_alive);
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
    o->w = w; o->h = h; o->linear = 1; o->wrap_u = o->wrap_v = 0;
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
    obj_free(t->scene_fbo);
    obj_free(t->mask_fbo);
    obj_free(t->color);
    obj_free(t->mask);
    obj_free(t->depth);
    memset(t, 0, sizeof(*t));
}

int gfxDrawInit(const GfxDrawInit* init) { (void)init; TODO_ONCE("gfxDrawInit"); return 1; }
void gfxDrawShutdown(void) { }
void gfxDrawFrameStart(void) { }
void gfxInvalidateState(void) { }
void gfxDraw(const GfxDrawPacket* packet, const GfxVertex* vertices, int count, GfxTopology topology)
{ (void)packet; (void)vertices; (void)count; (void)topology; TODO_ONCE("gfxDraw"); }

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

void gfxClearRect(unsigned int target, int width, int height, int x, int y, int rect_w, int rect_h, const float clear_rgba[4],
                  unsigned int bind_after)
{
    (void)target; (void)width; (void)height; (void)x; (void)y; (void)rect_w; (void)rect_h; (void)clear_rgba; (void)bind_after;
    TODO_ONCE("gfxClearRect");   /* a rectangle needs a scissor: comes with the draw slice */
}
void gfxTargetBind(unsigned int target) { (void)target; }
void gfxTargetBindViewport(unsigned int target, int w, int h) { (void)target; (void)w; (void)h; }

int gfxRenderTextureCreate(unsigned int* texture, unsigned int* target, int size)
{ (void)size; TODO_ONCE("gfxRenderTextureCreate"); *texture = obj_new(OBJ_TEX); *target = obj_new(OBJ_TARGET); return 1; }   /* stub: empty objects, nothing behind them */
void gfxRenderTextureDestroy(unsigned int texture, unsigned int target) { obj_free(texture); obj_free(target); }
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
