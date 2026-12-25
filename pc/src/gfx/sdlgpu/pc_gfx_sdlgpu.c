/* PC port: SDL_GPU backend of pc_gfx.h (Vulkan, Direct3D 12 and, later, Metal through one code path).
 *
 * PHASE 1 (this file): the device, the swapchain and presenting work; NOTHING ELSE is drawn yet. The game starts and runs, the
 * window shows a test colour, and the log says which driver SDL picked. Every other gfx* function is a stub that succeeds without
 * drawing and logs once that it was called. They are replaced slice by slice (see coord/PLAN_BACKENDS.md), each one checked by
 * comparing an F8 capture against the OpenGL build.
 *
 * INI: gpu_driver=vulkan|direct3d12|metal forces a driver (default: SDL decides); gpu_debug=1 turns on the API validation layers. */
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
static unsigned int next_handle = 1;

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
    pcLog("sdlgpu: phase 1 - only the device and the swapchain work; the window shows a test colour");
    return 1;
}

/* Acquires the swapchain image, clears it to a slowly pulsing colour (proof that frames are being presented) and submits. */
void gfxSwap(void)
{
    SDL_GPUCommandBuffer* cmd;
    SDL_GPUTexture* image = NULL;
    Uint32 w = 0, h = 0;

    if (device == NULL) return;
    cmd = SDL_AcquireGPUCommandBuffer(device);
    if (cmd == NULL) return;

    if (SDL_WaitAndAcquireGPUSwapchainTexture(cmd, win, &image, &w, &h) && (image != NULL))
    {
        SDL_GPUColorTargetInfo target;
        SDL_GPURenderPass* pass;

        SDL_zero(target);
        target.texture = image;
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        /* by wall-clock time (not frame count) so the pulse looks the same at any refresh rate: green sweeps 0.05..0.60 every ~4 s */
        target.clear_color.r = 0.05f;
        target.clear_color.g = 0.05f + 0.55f * (0.5f + 0.5f * sinf((float)SDL_GetTicks() * (6.2831853f / 4000.0f)));
        target.clear_color.b = 0.30f;
        target.clear_color.a = 1.0f;

        pass = SDL_BeginGPURenderPass(cmd, &target, 1, NULL);
        if (pass != NULL) SDL_EndGPURenderPass(pass);
        if (frames == 0) pcLog("sdlgpu: first swapchain image %ux%u", (unsigned)w, (unsigned)h);
    }
    /* a minimised window gives no image, but the command buffer must still be submitted */
    SDL_SubmitGPUCommandBuffer(cmd);
    frames++;
    if ((frames % 600u) == 0) pcLog("sdlgpu: %u frames presented", frames);
}

int gfxLoad(void) { return 1; }   /* nothing to load: the device already exists */

void gfxDriverStrings(const char** vendor, const char** renderer, const char** version)
{
    *vendor = (device != NULL) ? SDL_GetGPUDeviceDriver(device) : "";
    *renderer = dev_name;
    *version = drv_ver;
}

/* ---- Stubs: succeed without drawing ---------------------------------------------------------------------------------------- */

unsigned int gfxTextureCreate(const unsigned char* rgba, int width, int height, int linear)
{
    (void)rgba; (void)width; (void)height; (void)linear;
    TODO_ONCE("gfxTextureCreate");
    return next_handle++;
}
void gfxTextureUpdate(unsigned int texture, const unsigned char* rgba, int width, int height, int resize)
{ (void)texture; (void)rgba; (void)width; (void)height; (void)resize; TODO_ONCE("gfxTextureUpdate"); }
void gfxTextureDelete(const unsigned int* textures, int count) { (void)textures; (void)count; }
void gfxTextureConfigure(unsigned int texture, int linear, int wrap_u, int wrap_v)
{ (void)texture; (void)linear; (void)wrap_u; (void)wrap_v; }

int gfxTargetsCreate(GfxTargets* t, int width, int height, int* color_bits, int z_float)
{
    (void)width; (void)height; (void)z_float;
    TODO_ONCE("gfxTargetsCreate");
    (void)color_bits;   /* *color_bits is left as the core asked for it */
    t->scene_fbo = next_handle++; t->mask_fbo = next_handle++;
    t->color = next_handle++; t->mask = next_handle++; t->depth = next_handle++;
    return 1;
}
void gfxTargetsDestroy(GfxTargets* t) { memset(t, 0, sizeof(*t)); }

int gfxDrawInit(const GfxDrawInit* init) { (void)init; TODO_ONCE("gfxDrawInit"); return 1; }
void gfxDrawShutdown(void) { }
void gfxDrawFrameStart(void) { }
void gfxInvalidateState(void) { }
void gfxDraw(const GfxDrawPacket* packet, const GfxVertex* vertices, int count, GfxTopology topology)
{ (void)packet; (void)vertices; (void)count; (void)topology; TODO_ONCE("gfxDraw"); }

void gfxFrameBegin(unsigned int target, int width, int height, int z_float, const float clear_rgba[4])
{ (void)target; (void)width; (void)height; (void)z_float; (void)clear_rgba; }
void gfxClear(unsigned int target, int width, int height, const float clear_rgba[4], int clear_depth, int z_float)
{ (void)target; (void)width; (void)height; (void)clear_rgba; (void)clear_depth; (void)z_float; }
void gfxClearRect(unsigned int target, int width, int height, int x, int y, int rect_w, int rect_h, const float clear_rgba[4],
                  unsigned int bind_after)
{ (void)target; (void)width; (void)height; (void)x; (void)y; (void)rect_w; (void)rect_h; (void)clear_rgba; (void)bind_after; }
void gfxTargetBind(unsigned int target) { (void)target; }
void gfxTargetBindViewport(unsigned int target, int w, int h) { (void)target; (void)w; (void)h; }

int gfxRenderTextureCreate(unsigned int* texture, unsigned int* target, int size)
{ (void)size; TODO_ONCE("gfxRenderTextureCreate"); *texture = next_handle++; *target = next_handle++; return 1; }
void gfxRenderTextureDestroy(unsigned int texture, unsigned int target) { (void)texture; (void)target; }
void gfxSceneRestore(unsigned int target, int width, int height, int scissor_on, const int scissor[4])
{ (void)target; (void)width; (void)height; (void)scissor_on; (void)scissor; }
void gfxRenderTextureBlit(unsigned int src_target, unsigned int dst_target, int sx0, int sy0, int sx1, int sy1,
                          int dx0, int dy0, int dx1, int dy1)
{ (void)src_target; (void)dst_target; (void)sx0; (void)sy0; (void)sx1; (void)sy1; (void)dx0; (void)dy0; (void)dx1; (void)dy1; }

int gfxCopyBegin(unsigned int* texture, int alloc_mode, int alloc_w, int alloc_h, unsigned int src_target)
{
    (void)alloc_mode; (void)alloc_w; (void)alloc_h; (void)src_target;
    TODO_ONCE("gfxCopyBegin");
    if (*texture == 0) *texture = next_handle++;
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
void gfxPresentBegin(unsigned int source_target, float black) { (void)source_target; (void)black; }
int gfxPresentPost(unsigned int scene_color, int x, int y, int vw, int vh, const GfxPostParams* p)
{ (void)scene_color; (void)x; (void)y; (void)vw; (void)vh; (void)p; return 0; }
void gfxPresentBlit(int src_w, int src_h, int x, int y, int vw, int vh)
{ (void)src_w; (void)src_h; (void)x; (void)y; (void)vw; (void)vh; }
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
