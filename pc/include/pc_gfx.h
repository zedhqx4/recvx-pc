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

/* ---- Provisional: not implemented by any backend yet ------------------------------------------------------------------ */
/* Draw: one call per batch with everything apply_state() computes today (target, viewport, depth, blend, cull, scissor, the
 * uniform block, bound texture) as plain data, plus the vertices. Modern APIs bake most of this into a pipeline state, so
 * the packet carries values and the backend builds or caches whatever object it needs. */
/* Targets: scene colour (RGBA8 or RGBA16F) + depth (24-bit or float32), shadow mask sharing that depth, render texture
 * (reduced copy of the screen), read-back of a rectangle, GPU copy of a rectangle into a texture. */
/* Post: motion blur, final present pass (NTSC, dither, RGB range, brightness/contrast/gamma), swap. */
/* Diagnostics: GPU timer queries (perf_log / profile_game), driver strings. */
