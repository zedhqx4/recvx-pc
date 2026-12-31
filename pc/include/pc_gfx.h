/* Graphics backend interface of the native renderer.
 *
 * pc_renderer.c is the API-independent core: it decides WHAT is drawn (draw ordering, the transparent queue, depth maths, state
 * that the GS had, burst capture, logging). A backend decides HOW it reaches the GPU. Exactly one backend is linked into each
 * executable (one exe per backend), so these are plain functions, not a function table:
 *
 *   gfx/gl/pc_gfx_gl.c   OpenGL 3.3 core (the original renderer); one folder per backend under pc/src/gfx/
 *   (later)          SDL_GPU: Vulkan / Direct3D 12 / Metal
 *
 * Handles are opaque unsigned ints; 0 is never a valid handle. The core never includes a graphics API header.
 *
 * STATUS (see coord/PLAN_BACKENDS.md). The split is done in slices; each slice moves one group of GL objects out of pc_renderer.c:
 *   [done]        textures           gfxTexture*
 *   [done]        scene targets      gfxTargets*
 *   [done]        draw packet        gfxDraw (main 3D/2D program, state, vertex stream)
 *   [done]        frame and clears   gfxFrameBegin, gfxClear, gfxClearRect, gfxTargetBind
 *   [done]        render texture     gfxRenderTexture*, gfxCopy*, gfxReadPixels, gfxReadRect, gfxSceneRestore
 *   [done]        blur and present   gfxBlurApply, gfxPresentBegin, gfxPresentPost, gfxPresentBlit, gfxPresentEnd
 *   [done]        timers, driver     gfxTimer*, gfxDriverStrings, gfxTargetBindViewport (core has no GL calls left)
 *   [provisional] everything below the marker. Signatures are a first draft taken from the GL calls that each function makes today
 *                 and will change when the corresponding slice is moved; nothing calls them yet.
 */
#pragma once
#include <stdint.h>

/* ---- Window and presentation (used by the platform layer, pc_platform.c) -------------------------------------------------- */
/* The platform owns the SDL window and the event loop; the backend owns everything API-specific about it. Order of calls:
 *   gfxWindowFlags   extra SDL_WindowFlags the window must be created with (OpenGL: SDL_WINDOW_OPENGL; SDL_GPU: none)
 *   gfxPlatformHints before SDL_Init: SDL hints that only work before SDL starts (OpenGL on 32-bit Linux: pick the X11 video driver)
 *   gfxWindowPrepare before the window exists: API attributes (OpenGL: context version, double buffering)
 *   gfxContextCreate after the window exists (sdl_window is an SDL_Window*): creates the GL context / GPU device, claims the window and
 *                    sets vertical sync (vsync 1 = on). Returns 0 on failure after telling the user (fatal message).
 *   gfxSwap          shows the finished frame (OpenGL: swap buffers; SDL_GPU: acquire the swapchain image and submit)
 *   gfxWindow        the SDL_Window* being presented (NULL before gfxContextCreate)
 *   gfxApiName       "OpenGL 3.3", "SDL_GPU", ... for messages */
uint64_t gfxWindowFlags(void);
void gfxPlatformHints(void);
void gfxWindowPrepare(void);
int gfxContextCreate(void* sdl_window, int vsync);
void gfxSwap(void);
void* gfxWindow(void);
const char* gfxApiName(void);

/* ---- Textures (slice 1) ---------------------------------------------------------------------------------------------- */

/* Creates an RGBA8 2D texture from width*height*4 bytes. linear: 1 = bilinear, 0 = nearest. Wrap is REPEAT on both axes.
 * Returns 0 when the driver rejected the upload (out of video memory, ...); the failure is logged by the backend. */
unsigned int gfxTextureCreate(const unsigned char* rgba, int width, int height, int linear);
/* Replaces the pixels of an existing texture. resize = 1 reallocates storage for a new width/height, 0 rewrites the same size. */
void gfxTextureUpdate(unsigned int texture, const unsigned char* rgba, int width, int height, int resize);
/* Destroys textures now. The core decides WHEN (it defers deletes to the next frame so queued draws never see a dead handle). */
void gfxTextureDelete(const unsigned int* textures, int count);
/* wrap_u / wrap_v: 1 or 2 = clamp to edge, anything else = repeat (the GS CLAMP register values). */
void gfxTextureConfigure(unsigned int texture, int linear, int wrap_u, int wrap_v);

/* ---- Scene targets (slice 2) ----------------------------------------------------------------------------------------- */

/* The off-screen buffers the whole frame is drawn into. The core keeps the handles and passes them back to the backend; it
 * never looks inside them. scene = colour + depth, mask = shadow mask (the GS context 2) that SHARES the depth texture. */
typedef struct GfxTargets {
    unsigned int scene_fbo, mask_fbo;       /* render targets (framebuffer objects in GL) */
    unsigned int color, mask, depth;        /* their textures */
} GfxTargets;

/* (Re)creates all targets at width x height; anything held in t is destroyed first. *color_bits is 16 (RGBA16F) or 8 (RGBA8):
 * when the GPU cannot render to RGBA16F the backend retries with RGBA8 and writes 8 back, so the core knows what it got.
 * z_float: 1 = 32-bit float depth, 0 = 24-bit integer depth. Returns 0 on failure (the reason is logged); t then still holds
 * whatever was created, so gfxTargetsDestroy cleans up. */
int gfxTargetsCreate(GfxTargets* t, int width, int height, int* color_bits, int z_float);
/* Destroys everything in t and zeroes it. Safe on a zeroed struct. */
void gfxTargetsDestroy(GfxTargets* t);

/* ---- Draw packet (slice 3) -------------------------------------------------------------------------------------------- */

/* One vertex of the stream every draw uses. Layout is part of the interface: backends describe it to their pipeline. */
typedef struct GfxVertex {
    float x, y, z;
    float r, g, b, a;
    float u, v;
    float q;
    float fog;
    float nx, ny, nz;
} GfxVertex;
/* Capacity of the circular vertex stream, in vertices; one draw can never carry more. */
#define GFX_STREAM_VERTICES (1u << 18)

/* The numeric values below are the historic OpenGL ones ON PURPOSE: the F8 burst log prints them, and keeping the numbers keeps
 * old and new logs comparable. They carry no meaning for other backends, which translate them with a switch. */
typedef enum GfxTopology {
    GFX_POINTS = 0x0, GFX_LINES = 0x1, GFX_LINE_STRIP = 0x3, GFX_TRIANGLES = 0x4, GFX_TRIANGLE_STRIP = 0x5
} GfxTopology;
typedef enum GfxBlendOp { GFX_BLEND_ADD = 0x8006, GFX_BLEND_SUBTRACT = 0x800A, GFX_BLEND_REVERSE_SUBTRACT = 0x800B } GfxBlendOp;
typedef enum GfxBlendFactor {
    GFX_ZERO = 0, GFX_ONE = 1, GFX_SRC_ALPHA = 0x302, GFX_ONE_MINUS_SRC_ALPHA = 0x303, GFX_DST_ALPHA = 0x304,
    GFX_ONE_MINUS_DST_ALPHA = 0x305, GFX_CONSTANT_ALPHA = 0x8003, GFX_ONE_MINUS_CONSTANT_ALPHA = 0x8004
} GfxBlendFactor;

/* Values fixed once at start-up (INI switches that the shader reads as run-time uniforms, and the depth range of the GS). */
typedef struct GfxDrawInit {
    int model_precise, gs_int_mod, gs_int_fog, z_float, z_quant;
    float near_plane, far_plane;
} GfxDrawInit;

/* Everything one draw needs, as plain data. The core fills it from its own state (apply order, depth overrides, scissor scaling...);
 * the backend only applies it, skipping what did not change since the previous packet. */
typedef struct GfxDrawPacket {
    unsigned int target;                   /* GfxTargets.scene_fbo or .mask_fbo */
    int viewport_w, viewport_h;            /* pixels of the target; the scissor origin below is relative to viewport_h */
    int depth_test, depth_write;
    int blend, blend_premult;              /* premult: backend uses ONE / ONE_MINUS_SRC_ALPHA for colour and alpha */
    int blend_op, blend_src, blend_dst;    /* GfxBlendOp / GfxBlendFactor, already resolved (also for premultiplied alpha) */
    float blend_fix;                       /* constant alpha of the GS ALPHA.FIX */
    int cull_back;
    int scissor_on, scissor_x, scissor_y, scissor_w, scissor_h;   /* origin top-left, pixels of the target */
    unsigned int texture;
    /* shader uniforms */
    float target_size[2], projection, aspect[2], offset[2], fog_color[3], alpha_ref, texture_size[2], zbuf[2], uv_clamp[4];
    int ui_premul, textured, fog_enabled, alpha_test, screen_space, texture_function, texture_alpha, texture_perspective;
    int alpha_pass, uv_clamp_on, z_int, zq;
} GfxDrawPacket;

/* Builds the main shader program, the vertex stream and the fixed uniforms. Returns 0 on failure (logged). */
int gfxDrawInit(const GfxDrawInit* init);
void gfxDrawShutdown(void);
/* Restarts the circular vertex stream; call once at the start of every frame. */
void gfxDrawFrameStart(void);
/* Forgets the cached state. Call after anything that changed target, viewport, depth, blend, cull, scissor or program behind
 * the backend's back (the parts of the renderer not moved yet). */
void gfxInvalidateState(void);
/* Applies the packet and draws count vertices (count <= GFX_STREAM_VERTICES). */
void gfxDraw(const GfxDrawPacket* packet, const GfxVertex* vertices, int count, GfxTopology topology);

/* ---- Frame start and clears (slice 4) --------------------------------------------------------------------------------- */

/* Starts a frame on `target` (width x height pixels): resets the fixed state the draws assume (depth test on, depth function GEQUAL when
 * z_float else LEQUAL, depth writes on, blending off, scissor off, all colour channels writable) and clears colour and depth
 * (depth to 0 when z_float, else 1). clear_rgba is the colour to clear to. */
void gfxFrameBegin(unsigned int target, int width, int height, int z_float, const float clear_rgba[4]);
/* Clears the whole `target`: colour always, depth only when clear_depth. Scissor is off and all channels are writable afterwards. */
void gfxClear(unsigned int target, int width, int height, const float clear_rgba[4], int clear_depth, int z_float);
/* Clears the colour of one rectangle (origin top-left, pixels) of `target`, then makes `bind_after` the current target. */
void gfxClearRect(unsigned int target, int width, int height, int x, int y, int rect_w, int rect_h, const float clear_rgba[4],
                  unsigned int bind_after);
/* Makes `target` the current one for the parts of the renderer that have not been moved to the backend yet. */
void gfxTargetBind(unsigned int target);

/* Row order of a render target when it is SAMPLED as a texture. OpenGL keeps the rows of a framebuffer's texture bottom-first, so a core that
 * draws a target back as a texture counts v from the bottom (v = height - y). SDL_GPU, Direct3D and Metal keep them top-first, like every other
 * texture, so v = y. Returns 1 for the first case, 0 for the second. The core asks instead of assuming (the shadow mask was mirrored in SDL_GPU). */
int gfxTargetTexturesFlipped(void);

/* ---- Render texture, copies and read-back (slice 5) ------------------------------------------------------------------- */

/* The game uses a reduced copy of the screen as a texture (the "render texture") and, separately, copies screen strips into
 * persistent textures. Coordinates passed to these functions are the ones the GL code always used: source rectangles already
 * scaled to the scene size with y counted from the BOTTOM, destination rectangles in texels of the destination texture. */

/* Creates a size x size RGBA8 texture plus the target that draws into it, and clears it to transparent black (the target is left
 * current). On failure the
 * partial objects are destroyed, both handles are zeroed, the reason is logged and 0 is returned. Call gfxSceneRestore afterwards. */
int gfxRenderTextureCreate(unsigned int* texture, unsigned int* target, int size);
/* Destroys the render texture, its target and the scratch target the strip copies use. Safe on zeroes. */
void gfxRenderTextureDestroy(unsigned int texture, unsigned int target);
/* Makes `target` current again, re-applies the caller's scissor if scissor_on (rectangle passed through exactly as the renderer
 * stores it) and sets the viewport. Used after every operation here, which borrows the target state. */
void gfxSceneRestore(unsigned int target, int width, int height, int scissor_on, const int scissor[4]);
/* Scaled blit of the scene into the render texture's target. */
void gfxRenderTextureBlit(unsigned int src_target, unsigned int dst_target, int sx0, int sy0, int sx1, int sy1,
                          int dx0, int dy0, int dx1, int dy1);

/* Copy of a screen strip into a persistent texture, in phases so the core can time each one (gpu_mark):
 *   gfxCopyBegin   gives *texture storage (creates the handle when it is 0; alloc_mode 1 = (re)allocate alloc_w x alloc_h with linear
 *                  filtering and repeat, 2 = orphan the old storage keeping its parameters, 0 = keep) and selects it as the destination.
 *                  Returns 1 ok, 0 failed before touching any target (nothing to restore), -1 destination incomplete (call
 *                  gfxSceneRestore and give up).
 *   gfxCopyClear   starts a new capture: opaque black over the whole destination.
 *   gfxCopyBlit    scene colour -> destination rectangle (dx,dy,dw,dh), source rectangle (sx0,sy0)-(sx1,sy1). Uses a small shader that
 *                  samples the scene like the blit would; falls back to a framebuffer blit when that program cannot be linked.
 *   gfxCopyAlpha   writes alpha = 1 inside the rectangle (the PS2 delivers RGB32 texels with A = 0x80).                           */
int gfxCopyBegin(unsigned int* texture, int alloc_mode, int alloc_w, int alloc_h, unsigned int src_target);
void gfxCopyClear(void);
void gfxCopyBlit(unsigned int scene_color, unsigned int src_target, int scene_w, int scene_h,
                 int dx, int dy, int dw, int dh, int sx0, int sy0, int sx1, int sy1);
void gfxCopyAlpha(int x, int y, int w, int h);

/* Reads the whole target into rgba (width*height*4 bytes, bottom row first, as the API returns it). */
void gfxReadPixels(unsigned int target, int width, int height, unsigned char* rgba);
/* Reads a w x h strip of the scene (w, h <= 512) into rgba, top row first, black where the strip falls outside the screen. The
 * source rectangle (sx0,sy0)-(sx1,sy1) of the visible part (vw x vh) is already in scene pixels, y from the bottom. */
void gfxReadRect(unsigned int src_target, int vw, int vh, int sx0, int sy0, int sx1, int sy1, int w, int h, unsigned char* rgba);

/* ---- Motion blur and final present (slice 6) -------------------------------------------------------------------------- */
/* gfxBlurApply  mixes the scene colour with the previous mixed image (strength 0..90 %) into the backend's own history targets
 *               and returns the target to present. Returns scene_target unchanged if the targets or the program cannot be made.
 * gfxPresentBegin  makes source_target the read source, the window the destination and clears the window to grey `black`.
 * gfxPresentPost   draws the scene colour into the window rectangle (x,y,vw,vh; origin bottom-left) through the post shader: NTSC
 *                  colours, RGB range, brightness/contrast/gamma and an 8x8 Bayer dither. Returns 0 if the shader is unavailable,
 *                  in which case the caller uses gfxPresentBlit.
 * gfxPresentBlit   plain linear copy of the source target (src_w x src_h) into the same rectangle.
 * gfxPresentEnd    leaves the window as the bound target. */
typedef struct GfxPostParams {
    float dither_amp;      /* 0 disables the dither; 1 = +-0.5 of an 8-bit level */
    float ntsc_mix;        /* 0 disables the NTSC colour conversion, 1 = full */
    int rgb_mode;          /* 0 none, 1 16-235 -> 0-255, 2 0-255 -> 16-235 */
    float brightness, contrast, gamma;
} GfxPostParams;
unsigned int gfxBlurApply(unsigned int scene_target, unsigned int scene_color, int w, int h, int strength);
void gfxPresentBegin(unsigned int source_target, float black);
int gfxPresentPost(unsigned int scene_color, int x, int y, int vw, int vh, const GfxPostParams* p);
void gfxPresentBlit(int src_w, int src_h, int x, int y, int vw, int vh);
void gfxPresentEnd(void);

/* Loads the API entry points once the window and context exist. On failure the backend tells the user (fatal message) and returns 0. */
int gfxLoad(void);

/* ---- GPU timers, driver strings, overlay target (slice 7) --------------------------------------------------------------- */
/* Timers: a ring of GFX_TIMER_RING frame slots, each with one elapsed-time query and GFX_TIMER_STAMPS timestamps. The core owns the
 * bookkeeping (which slot is free, categories, statistics); the backend only creates, starts, stamps and reads the queries.
 * gfxTimerEnsureSlots / gfxTimerEnsureStamps create the query objects the first time (cheap to call again).
 * gfxTimerElapsedMs / gfxTimerStampNs may only be read after gfxTimerAvailable(slot) said the frame's results are ready.
 * A backend without timer queries can leave these empty and make gfxTimerAvailable return 0. */
#define GFX_TIMER_RING 6
#define GFX_TIMER_STAMPS 96
void gfxTimerEnsureSlots(void);
void gfxTimerEnsureStamps(void);
void gfxTimerBegin(int slot);
void gfxTimerStamp(int slot, int index);
void gfxTimerEnd(void);
int gfxTimerAvailable(int slot);
double gfxTimerElapsedMs(int slot);
uint64_t gfxTimerStampNs(int slot, int index);

/* Driver identification for perf_log. Any pointer may come back as an empty string. */
void gfxDriverStrings(const char** vendor, const char** renderer, const char** version);

/* Binds a target for drawing and sets the viewport to (0,0,w,h). */
void gfxTargetBindViewport(unsigned int target, int w, int h);

/* ---- Provisional: not implemented by any backend yet ------------------------------------------------------------------ */
/* Draw: one call per batch with everything apply_state() computes today (target, viewport, depth, blend, cull, scissor, the
 * uniform block, bound texture) as plain data, plus the vertices. Modern APIs bake most of this into a pipeline state, so
 * the packet carries values and the backend builds or caches whatever object it needs. */
/* Targets: scene colour (RGBA8 or RGBA16F) + depth (24-bit or float32), shadow mask sharing that depth, render texture
 * (reduced copy of the screen), read-back of a rectangle, GPU copy of a rectangle into a texture. */
