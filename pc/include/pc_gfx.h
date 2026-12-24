/* Graphics backend interface of the native renderer.
 *
 * pc_renderer.c is the API-independent core: it decides WHAT is drawn (draw ordering, the transparent queue, depth maths, state
 * that the GS had, burst capture, logging). A backend decides HOW it reaches the GPU. Exactly one backend is linked into each
 * executable (one exe per backend), so these are plain functions, not a function table:
 *
 *   pc_gfx_gl.c      OpenGL 3.3 core (the original renderer)
 *   (later)          SDL_GPU: Vulkan / Direct3D 12 / Metal
 *
 * Handles are opaque unsigned ints; 0 is never a valid handle. The core never includes a graphics API header.
 *
 * STATUS (see coord/PLAN_BACKENDS.md). The split is done in slices; each slice moves one group of GL objects out of pc_renderer.c:
 *   [done]        textures           gfxTexture*
 *   [done]        scene targets      gfxTargets*
 *   [done]        draw packet        gfxDraw (main 3D/2D program, state, vertex stream)
 *   [done]        frame and clears   gfxFrameBegin, gfxClear, gfxClearRect, gfxTargetBind
 *   [provisional] everything below the marker. Signatures are a first draft taken from the GL calls that each function makes today
 *                 and will change when the corresponding slice is moved; nothing calls them yet.
 */
#pragma once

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

/* ---- Provisional: not implemented by any backend yet ------------------------------------------------------------------ */
/* Draw: one call per batch with everything apply_state() computes today (target, viewport, depth, blend, cull, scissor, the
 * uniform block, bound texture) as plain data, plus the vertices. Modern APIs bake most of this into a pipeline state, so
 * the packet carries values and the backend builds or caches whatever object it needs. */
/* Targets: scene colour (RGBA8 or RGBA16F) + depth (24-bit or float32), shadow mask sharing that depth, render texture
 * (reduced copy of the screen), read-back of a rectangle, GPU copy of a rectangle into a texture. */
/* Post: motion blur, final present pass (NTSC, dither, RGB range, brightness/contrast/gamma), swap. */
/* Diagnostics: GPU timer queries (perf_log / profile_game), driver strings. */
