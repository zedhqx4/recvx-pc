# Alpha Development Log

**Repository:** `zedhqx4/recvx-pc`  
**Branch audited:** `alpha`  
**Audited HEAD:** `011f54510a022d78963e9e837265fc814d2f2e6e`  
**HEAD date:** 2026-11-01  
**Audit date:** 2026-11-04

This file describes the implementation that is present in the audited `alpha` tree. It is a development map, not a claim that every commit or experiment in the branch history remains active. The milestones below are representative rather than an exhaustive reproduction of the commit list.

The branch is 157 commits ahead of the comparison point `ebf4a017295d582b3f776d8c0dbf49ca30de5f4e` (2026-10-25). That comparison point is useful for tracing this recent development line; it is not the beginning of the entire repository or of the original PC port.

## 1. Project and platform architecture

`recvx-pc` is a native PC port of Resident Evil Code: Veronica X based on the decompiled game source. It is not a console emulator. The game logic remains in the original source tree while the PS2-specific platform services are replaced by PC implementations.

The current port targets **32-bit Windows/x86** and is built with MSVC. The 32-bit target is intentional: parts of the original asset-loading code patch file offsets into pointer fields in place. PC-specific code is generally guarded by `TARGET_PC`, leaving the original PS2 implementation in the non-PC branch wherever that structure is retained.

The main layers are:

| Area | Responsibility |
|---|---|
| `src/`, `include/`, `config/` | Decompiled game and Ninja/CNK logic, with PC-specific sections guarded by `TARGET_PC` |
| `pc/src/gs/` | PS2 Graphics Synthesizer model: GIF/register handling, primitive assembly, GS VRAM, render targets, OpenGL renderer, texture cache and HD replacement |
| `pc/src/vu/` | PC-side C implementation of VU0 operations used by the port |
| `pc/src/pc_*.c` | PC operating-system, input, audio, movie, CD/DVD, kernel and platform services |
| `pc/config/recvx_config.c` | Settings application |
| `pc/tools/` | Build, dependency, asset-conversion and source-porting tools |
| `rando/` | Biorand++ / CV:X randomizer integration |

The central graphics files have distinct jobs:

- `pc/src/gs/gs.c`: consumes GIF packets, updates GS registers, assembles kicked primitives and submits batches to the renderer.
- `pc/src/gs/gs_mem.c`: implements GS local memory addressing, pixel reads/writes, transfer state and VRAM page-generation invalidation.
- `pc/src/gs/gs_gl.c`: OpenGL 3.3 renderer, texture and palette caches, render targets, depth buffers, presentation and PC-side renderer state tracking.
- `pc/src/gs/gs_replace.c`: PCSX2-format HD texture replacement.
- `src/ps2/veronica/prog/ps2_dummy.c`: PC adaptations around PS2 texture loading and TIM2 uploads, including the native asset-cache integration.
- `src/ps2/veronica/prog/ps2_NinjaCnk.c`: CNK model/chunk processing and the PC-side vertex/strip fast paths.

## 2. Platform, startup and display

The Windows platform layer was moved to **SDL3**. The current build configuration uses SDL 3.4.18 and enables HIDAPI/libusb support for the Nintendo Wii U GameCube adapter. At startup, the platform explicitly enables the GameCube HIDAPI and libusb hints before initializing SDL.

The PS2 scratchpad address range is reserved after SDL initialization but **before** the OpenGL window/context is created. This ordering exists because loading a graphics driver can occupy the fixed address range used by the original game.

The renderer requires an OpenGL 3.3 context. The Windows workflow gained a startup smoke test that checks entry into `main()`, SDL/window initialization and creation of the OpenGL context. This documents the automated startup gate; it does not certify any particular local build or gameplay session.

Display configuration is read from `recvx.ini`:

- `scale`: integer render scale, clamped to 1–8; the current default is 3.
- `render=WxH`: optional backing render dimensions at scale 1 (width 320–640, height 240–480). Game coordinates remain 640×480.
- `window=WxH`, `window_pos`, `window_max`: window geometry/state.
- `fullscreen=0|1|desktop`: windowed, exclusive fullscreen or desktop fullscreen.
- `fullscreen_hz=59.94` (con `fullscreen=1`): en pantalla completa exclusiva elige el modo de la pantalla mas cercano a esa frecuencia (a menos de 0.05 Hz; si no existe, se queda con el actual). El log lista siempre las frecuencias disponibles a la resolucion actual. Con un modo elegido, `vsync_lock` se desactiva (DwmFlush sigue el reloj del escritorio) y el juego usa el reloj de software de 59.94 Hz.
- `aspect=W:H`: display aspect; the 2D layout retains its 4:3 design.
- `vsync=0|1`: controls the OpenGL swap interval; default is enabled.
- `pause_unfocused`: controls focus-loss pause behavior.

Custom backing resolution is not the same as changing the game's logical coordinate system. The renderer maps between the 640×480 game space, the selected backing size and the scaled presentation target.

**Representative milestones:** SDL3/GameCube port ([`d9497ce98f`](https://github.com/zedhqx4/recvx-pc/commit/d9497ce98f)); startup smoke test ([`3eee5d17a2`](https://github.com/zedhqx4/recvx-pc/commit/3eee5d17a2)); scratchpad reservation ordering ([`3baca495cd`](https://github.com/zedhqx4/recvx-pc/commit/3baca495cd)); custom render resolution ([`dc2bf1ae1d`](https://github.com/zedhqx4/recvx-pc/commit/dc2bf1ae1d)); VSync setting ([`c3e506bcac`](https://github.com/zedhqx4/recvx-pc/commit/c3e506bcac)).

## 3. UI texture sampling and UV correction

A significant graphics-fix line addresses thin seams and neighbouring-cell sampling in upscaled 2D UI atlases. The earlier hand-tuned per-edge crop (`ui_uv_crop_*`, `pc_snap_uv`, the F10 live tuner) was replaced in 0.9.223-0.9.230 by principled sampling that matches the GS:

- **Half-texel shift** (`ui_uv_gs_sample=1`): the GS evaluates UV at integer pixel coordinates, OpenGL at pixel centres; each primitive's UV is shifted by -0.5*(duv/dx + duv/dy).
- **Per-piece clamp** (`ui_uv_clamp=1`) to the piece's own texels, plus clamping of pieces that exceed the texture edge (GL_REPEAT vs the GS clamp).
- **Premultiplied bilinear + unfiltered alpha mask** (`ui_premul_filter=2`): fixes the dark halos / doubled lines next to alpha-0 texels at high render scale (button bodies and labels of the status menu).
- **Built-in UV table** (`pc_uvtable.c`, rows `P` = corrected UVs for a piece, `E` = open edges); an external `ui_uv_table.txt` overrides/adds rows. The dump (F8 burst, `recvx_uiuv.tsv`) and the Blender workflow are in `pc/tools/UIUV_README.md`.
- Recovery/history of the investigation: `coord/UIUV.md`.

A separate PC font-glyph sampling repair pulls samples toward texel centers in `njDrawPolygon2DM()`; it should not be confused with replacing the game's font.

**Representative milestones:** guarded per-edge crop ([`a484e8b2dd`](https://github.com/zedhqx4/recvx-pc/commit/a484e8b2dd)); rotated/mirrored handling ([`4c8cf4f563`](https://github.com/zedhqx4/recvx-pc/commit/4c8cf4f563)); separate clockwise profile defaults ([`4ab2d5553e`](https://github.com/zedhqx4/recvx-pc/commit/4ab2d5553e)); font glyph UV repair ([`2b4c4f2306`](https://github.com/zedhqx4/recvx-pc/commit/2b4c4f2306)).

## 4. GS emulation and OpenGL renderer

The PC renderer models the PS2 GS pipeline rather than treating the game as a conventional PC scene renderer. GIF writes update GS register state; vertex kicks assemble points, lines, sprites and triangles; pending primitives are grouped into batches that share a draw state; the OpenGL renderer then applies GS texture, clamp, alpha, depth, fog and blending behavior.

### 4.1 Primitive and CLUT ordering

The primitive queue is flushed by `gsFlushPrims()`. CLUT replacement retains the ordering rule that queued primitives must be drawn with the palette that was active when they were submitted. In the current tree, `clut_load()` flushes queued primitives before overwriting `clut_buf` when a CLUT load is required.

This ordering is intentional. A test that skipped the flush when the newly read CLUT compared equal was reverted after the original flush ordering was tested for particle rendering. Do not treat that identical-CLUT flush skip as a current Alpha feature.

### 4.2 OpenGL state cache

The current `gs_gl.c` includes a renderer-local `PcGsGlState` cache. Its wrappers track state such as framebuffer bindings, viewport/scissor, depth and color masks, blend state, enabled capabilities, shader program, VAO/buffer bindings, active texture unit and 2D texture bindings. When a requested value is already known to be active, the wrapper can skip the redundant OpenGL call.

This is a **renderer/OpenGL state cache**. It is separate from the GS texture-content cache and separate from the TIM2 source/image-upload cache described below. Raw OpenGL work performed by the HD replacement loader invalidates tracked bindings before the renderer resumes using its wrappers.

### 4.3 Render targets and depth

Render targets represent GS framebuffer regions. The renderer synchronizes them with GS VRAM as required, tracks dirty state and can reload changed rows instead of always reloading a complete target. A constrained partial-readback path handles aligned PSMCT32 transfers when the framebuffer pitch and address mapping can be proven to match; other layouts keep the conservative fallback.

Depth-buffer allocation follows the GS depth format rather than forcing every depth surface into the same precision. The decal/overlay work adds a bounded draw-order depth priority for coplanar transparent 3D overlays. The priority is deliberately capped; it is not a universal fix for every Z-fighting case.

**Representative milestones:** partial render-target readback ([`6aac76b9fc`](https://github.com/zedhqx4/recvx-pc/commit/6aac76b9fc)); GS depth precision ([`0f07da96c1`](https://github.com/zedhqx4/recvx-pc/commit/0f07da96c1)); bounded decal priority ([`d91cb966bc`](https://github.com/zedhqx4/recvx-pc/commit/d91cb966bc), finalized by [`4553e48995`](https://github.com/zedhqx4/recvx-pc/commit/4553e48995)).

## 5. Texture caching: three distinct layers

“Texture cache” in Alpha refers to multiple mechanisms. They solve different costs and should not be treated as interchangeable.

### 5.1 General GS texture cache

The OpenGL renderer caches decoded GS textures using texture interpretation, palette/content information, decoded extent and GS page-generation state. The cache uses hash buckets for exact-key lookup; the LRU scan is reserved for allocation/eviction paths rather than being required for every exact hit.

The cache also handles indexed PS2 formats with a palette-independent representation:

1. `gsDecodeIndices()` reads the source index plane from GS memory.
2. Indexed atlas data is stored as a compact `GL_R8` texture.
3. A separate small palette texture stores the CLUT colors.
4. The fragment shader uses the index to fetch the corresponding palette entry.
5. Different CLUTs can therefore reuse one index atlas while binding different palette lookup textures.

The indexed formats covered by the current path are PSMT8, PSMT4, PSMT8H, PSMT4HL and PSMT4HH. The palette size is 256 entries for 8-bit formats and 16 entries for 4-bit formats. Atlas and palette caches have separate capacity/LRU management. The palette cache uses the CLUT content hash together with TEXA/CPSM semantics so it can avoid expanding the CLUT on every indexed-texture hit.

This path is different from caching a fully expanded RGBA copy for every palette variant.

**Representative milestones:** palette-independent index decode ([`3646a2029f`](https://github.com/zedhqx4/recvx-pc/commit/3646a2029f)); indexed-atlas/CLUT shader path ([`95ded46cc0`](https://github.com/zedhqx4/recvx-pc/commit/95ded46cc0)); separate atlas and palette caches ([`e43984b729`](https://github.com/zedhqx4/recvx-pc/commit/e43984b729)); reuse across CLUT variants ([`49bcd00f18`](https://github.com/zedhqx4/recvx-pc/commit/49bcd00f18)); avoid expanding CLUT on every hit ([`8fbd5a226c`](https://github.com/zedhqx4/recvx-pc/commit/8fbd5a226c)); indexed shader-state reset on every draw ([`2a1df56085`](https://github.com/zedhqx4/recvx-pc/commit/2a1df56085)); hash-indexed cache lookup ([`15d8e3cf22`](https://github.com/zedhqx4/recvx-pc/commit/15d8e3cf22)).

### 5.2 Static indexed TIM2 asset/image-upload cache

A second cache connects the game's TIM2 asset identity to a native indexed texture already resident in the renderer cache. The identity is based on the TIM2 `Gindex` plus source image content hash; the renderer then verifies the GS texture layout and dimensions before reporting a reusable entry.

The current eligibility test in `Ps2TexLoad()` is intentionally narrow. The asset must be a static indexed TIM2 image with a CLUT, no texture-substitution/render-subtexture case, an eligible picture format, a supported indexed image type (4 or 5), a valid computed source hash and dimensions that fit the cache's supported limits. It is not a cache for all TIM2 images.

When the image is already resident, the code can avoid sending the image plane again. It still handles the palette/CLUT path and re-applies the GS texture state. A second, stricter bind memo checks the asset ID, image and CLUT hashes, TEX0/layout fields, dimensions, picture/image/CLUT types, clamp settings, bank, render-subtexture mode and GS texture-binding generation. That fast path still calls `Ps2BindTextureState()`; it does not simply return while leaving GS state stale.

The cache is enabled by default. Set:

```text
RECVX_PS2_TEX_CACHE=0
```

to disable the static indexed TIM2 asset cache for A/B testing. This switch does not disable the separate general GS texture cache or the OpenGL state cache.

**Representative milestones:** initial source identity path ([`fe6066aeaa`](https://github.com/zedhqx4/recvx-pc/commit/fe6066aeaa)); multiple TIM2 aliases ([`e8b31692ab`](https://github.com/zedhqx4/recvx-pc/commit/e8b31692ab)); exact layout validation ([`a7ad0f359d`](https://github.com/zedhqx4/recvx-pc/commit/a7ad0f359d)); switch to Gindex identity ([`9db4f21655`](https://github.com/zedhqx4/recvx-pc/commit/9db4f21655)); separate image upload and bind state ([`7faf17cb01`](https://github.com/zedhqx4/recvx-pc/commit/7faf17cb01)); enable by default ([`cbc6f4604d`](https://github.com/zedhqx4/recvx-pc/commit/cbc6f4604d)); restore GS texture state on cached loads ([`1192d9f50b`](https://github.com/zedhqx4/recvx-pc/commit/1192d9f50b)); merged into Alpha at [`011f54510a`](https://github.com/zedhqx4/recvx-pc/commit/011f54510a).

### 5.3 OpenGL state cache is not texture-content caching

The `PcGsGlState` wrappers skip redundant API state changes. The GS texture cache reuses decoded GPU texture data. The TIM2 asset cache can avoid retransferring an eligible source image from game memory to GS memory. A hit in one layer does not imply a hit in the others.

## 6. GS VRAM writes and IMAGE transfer optimization

`gs_mem.c` contains several CPU-side optimizations for host-to-GS transfers:

- Pixel writes first compare the existing destination value. If the pixel is unchanged, the code returns without writing it or invalidating its GS page.
- During one IMAGE packet, a page-generation epoch makes each affected 8 KiB GS page's generation increment at most once. The generation is an invalidation token for texture/render-target caches, not a per-pixel write counter.
- PSMCT32 and PSMZ32 host-to-GS transfers use `transfer32Run()`. The common horizontal run computes the GS page/block once for a group of up to eight pixels, then uses the column swizzle table for addresses.
- When the rectangle is suitably aligned and contains complete 8×8 regions, the fast path assembles each 8×8 block in GS-swizzled order, compares/copies the complete 256-byte block, and advances by a full row block. Partial, misaligned or incomplete regions fall through to the per-pixel run path.
- Other pixel formats retain their format-specific transfer logic; the 8×8 block path is specifically a 32-bit transfer optimization.

The swizzled block is not a linear 8×8 image copied as-is. Its entries are placed using the GS column table before the 256-byte comparison/copy.

**Representative milestones:** skip identical writes ([`94264b0035`](https://github.com/zedhqx4/recvx-pc/commit/94264b0035)); coalesce page-generation updates ([`56c16ee455`](https://github.com/zedhqx4/recvx-pc/commit/56c16ee455)); 8-pixel 32-bit transfer runs ([`70189849c5`](https://github.com/zedhqx4/recvx-pc/commit/70189849c5)); aligned 8×8 block experiment and empty-input guard ([`1df798acf9`](https://github.com/zedhqx4/recvx-pc/commit/1df798acf9), [`63ac50aa02`](https://github.com/zedhqx4/recvx-pc/commit/63ac50aa02)).

## 7. CNK, VU0 and model-geometry CPU work

The current Alpha tree has several PC-side geometry fast paths. They target work performed inside CNK/VU processing, but they are not all the same optimization:

- **VU0 CALCPOINT batch:** `pcVu0CalcPointN()` evaluates groups of model vertices with an SSE2/SoA path and leaves boundary/tail work on the reference scalar microprogram path. Its A/B switch is `RECVX_VU0_BATCH=0`; the batch path is enabled by default when the variable is absent.
- **VU0 strip clipping:** `pcVu0StripClip()` implements the strip-clipping operation sequence in C for the PC path, retaining the VU state/clip side effects needed by subsequent processing. It is used by both `njCnkCsUvh()` and `njCnkCsUvn()`; the original PS2 assembly remains in the non-PC branches.
- **Directional CNK vertex batch:** `pcCnkCvVnDirectionalBatch()` processes four vertices at a time with SSE2 when the active lights meet the directional-only condition and the chunk is large enough. Remaining vertices use the scalar implementation. Set `RECVX_CV_VN_BATCH=0` to disable this path for comparison.

These are CPU geometry optimizations. They do not change the on-disk CNK format or turn the CNK parser into a single batched parser call.

The chunk dispatch in `njCnkDrawModelLocal()` still uses `pCnkFuncTbl[pCnk->ucType](pCnk)` to process V-list and P-list chunks. I did **not** find a general cache that suppresses repeated CNK parser-handler invocations in the audited current source. The profiling added around this path measures calls and time by chunk type; measurement should not be mistaken for a call-reduction feature.

**Representative milestones:** VU0 SSE2 batch ([`eca6a766ef`](https://github.com/zedhqx4/recvx-pc/commit/eca6a766ef)); C strip clipping ([`11e4bbbbe3`](https://github.com/zedhqx4/recvx-pc/commit/11e4bbbbe3)); use strip clipping for Vn chunks ([`40a7a67466`](https://github.com/zedhqx4/recvx-pc/commit/40a7a67466)); directional CNK vertex batch ([`c68b8eadee`](https://github.com/zedhqx4/recvx-pc/commit/c68b8eadee)).

## 8. Profiling and diagnostics

Game profiling is opt-in. The current `pcGameProfileEnabled()` requires both:

```ini
debug=1
profile_game=1
```

The profiler aggregates in 60-frame windows and records:

- `bhMainSequence` phases such as pre-work, animation, enemy/player updates, effects/objects, camera/light, model drawing, render-texture drawing, mirror, overlays and the uninstrumented remainder.
- `bhAllDrawModel` time divided into room geometry, enemy objects, effects, object/items, enemies, player, water and setup/other.
- CNK V-list and P-list processing, model calls, P-list chunk counts, and time/call counts by raw CNK chunk type.
- Texture-load time, `Send_Tim2_dataEx` call/time totals, skipped image uploads, CLUT-only time and GS IMAGE transfer time/QWC.

The renderer also has separate texture diagnostics controlled by:

```text
RECVX_GS_TEX_DIAG=1
```

That switch enables cache/miss and renderer timing diagnostics. Keep it distinct from `profile_game`: one is renderer-focused diagnostics, the other is game/CNK/texture-upload profiling.

**Representative milestones:** game-phase profiling ([`f7fad63d3e`](https://github.com/zedhqx4/recvx-pc/commit/f7fad63d3e)); CNK V/P-list timings ([`99fa1d0672`](https://github.com/zedhqx4/recvx-pc/commit/99fa1d0672)); profile by chunk type ([`bd9a4bf262`](https://github.com/zedhqx4/recvx-pc/commit/bd9a4bf262)); texture upload profiling ([`4f2eb2cbf6`](https://github.com/zedhqx4/recvx-pc/commit/4f2eb2cbf6), [`48ec3e6b46`](https://github.com/zedhqx4/recvx-pc/commit/48ec3e6b46)).

## 9. Movie/video path

The current movie path is independent of the static indexed TIM2 asset cache.

Movies are converted from the disc data to MPEG files by the PC tools and decoded by the PC MPEG player. The game still submits the movie sprite through the GS draw path, but decoded frame pixels are uploaded to a dedicated OpenGL movie texture. The renderer recognizes the movie texture's GS base pointer and samples that texture instead of reading a per-frame movie image from GS VRAM.

Original converted movies use scale 1. Optional upscaled movies in `MOVIE_HD` use scale 4 and are selected when present and enabled by `movies_hd` in `recvx.ini`. The HD texture therefore remains separate from the ordinary GS TIM2 texture cache and from the game's GS VRAM image-transfer path.

This is the current Alpha movie implementation; it should be treated as its own solution rather than as a required part of the TIM2 cache design.

**Representative milestone:** render original movies without per-frame GS VRAM frame uploads ([`279f678602`](https://github.com/zedhqx4/recvx-pc/commit/279f678602)).

## 10. Historical experiments and current-state cautions

A commit appearing in the branch's broader history is not sufficient evidence that its implementation is present in the current tree. The following distinctions were checked against the audited source:

1. **Identical-CLUT flush skip was reverted.** The attempt to avoid a primitive flush when a newly read CLUT matched the current buffer was reverted to test/restore the original flush ordering. Current `clut_load()` flushes before overwriting a required CLUT. See [`aedb39aaa8`](https://github.com/zedhqx4/recvx-pc/commit/aedb39aaa8) and its reversal/test [`e9c259501d`](https://github.com/zedhqx4/recvx-pc/commit/e9c259501d).

2. **GS draw-state reconstruction cache is not active in the audited `gs.c`.** The history contains [`3080176a95`](https://github.com/zedhqx4/recvx-pc/commit/3080176a95), which changed `current_state()` to cache a draw state across kicks. The current source has the local `GsDrawState` reconstruction and full-state comparison in `emit()`; do not list that optimization as a current feature.

3. **The renderer OpenGL state cache is active.** This is a different mechanism in `gs_gl.c` (`PcGsGlState` and its wrappers), and it is present in the audited HEAD.

4. **CNK profiling and CNK computation fast paths are not parser-call elimination.** The profiler counts/time-stamps chunk handlers. SSE2 and C paths batch or streamline parts of vertex/strip processing. The current chunk table dispatch remains in place.

5. **The movie texture path is independent.** It uses a dedicated GL texture for decoded movie frames; it is not the indexed TIM2 atlas/CLUT cache and is not a general requirement for the other GS renderer branches.

These notes are included to keep reverted tests and related-but-different caches from being described as one current feature.

## 11. Useful runtime switches

| Setting | Effect |
|---|---|
| `debug=1` | Enables developer diagnostics and UV tuning controls |
| `profile_game=1` | Enables game/CNK/texture-upload profiler when used with `debug=1` |
| `RECVX_GS_TEX_DIAG=1` | Enables GS renderer texture/cache diagnostics |
| `RECVX_PS2_TEX_CACHE=0` | Disables the static indexed TIM2 asset/image-upload cache; enabled by default |
| `RECVX_VU0_BATCH=0` | Disables the PC VU0 CALCPOINT batch path |
| `RECVX_CV_VN_BATCH=0` | Disables the directional CNK SSE2 vertex batch path |
| `ui_uv_gs_sample`, `ui_uv_clamp`, `ui_premul_filter`, `ui_uv_table` | 2D UI sampling (see section 3); defaults 1, 1, 2, 1 |
| `model_precise=0|1` | Opt-in (default 0). In 3D model draws (shader modes 3/4) keeps vertex XY and Z unsnapped instead of the GS 1/16-pixel XY snap and vertex Z truncation; removes z-fighting between near-coplanar layers (room 3130 lamp). Root cause in `coord/PLAN_ZFIGHT.md` |
| `line_quads=0|1` | Opt-in (default 0). 2D lines (map grid, frames, scales) drawn as a 1-game-pixel-wide quad with exact endpoints instead of `GL_LINES`, so their thickness scales with the render resolution like on Dreamcast (GL_LINES is always 1 backbuffer pixel and looks faint at high `render` scale). API-independent: triangles only |
| `gs_int_mod=0|1`, `gs_int_fog=0|1` | Default 0 since 0.9.243 (floating point as before 0.9.131: `Ct*Cv*1.9921875`, `mix(FOGCOL, Cs, F)`). 1 = GS integer arithmetic (MODULATE `(Ct*Cv)>>7`, fog `(F*Cs+(255-F)*FOGCOL)>>8`). Runtime uniforms |
| `z_float=0|1`, `z_quant=1|0` | Experimental, opt-in (branch `optimizacion-zfloat`). `z_float=1`: float32 reversed depth buffer (GEQUAL, clear 0). `z_quant=1` (default) keeps the GS Z16 quantisation, `0` leaves Z unquantised (Dreamcast-like; removes the white edge dots). Runtime uniforms. Intended to be combined with `model_precise=1` |
| `map_z_int=1|0` | (default 1, 0.9.320) Mientras corre el mapa (`bhControlMap`) el vertex shader de `screen_space=3` trunca el Z de la GS a entero aunque `model_precise=1`. Sus capas (muros, relleno, escalones, puertas, marcadores) difieren 0.002-0.01 de Z y la z base se desliza cada frame; con Z decimal y buffer de 24 bits el redondeo cambiaba por frame y parpadeaban. Con enteros empatan y manda el orden de dibujado, como en la GS; ademas (0.9.321) esos draws no hacen test ni escritura de Z, porque el Z interpolado de primitivos empatados difiere +-1 en el buffer de 24 bits. `0` = comportamiento anterior (para comparar). |
| `map_diag=1` | (0.9.322) Diagnostico: durante el mapa escribe en el log una linea `map_diag:` por objeto con paleta 4, 6, 10 u 11 (escaleras, puertas, rojo, magenta): cuarto, posicion, angulos y matriz. Maximo 256 lineas por arranque. |
| `vsync_lock=0|1` | Opt-in, needs `vsync=1`. 1 = the game's virtual VBLANK follows the monitor's real refresh (exact Hz from DWM, every idle wait is a real vblank (Windows: DwmFlush; other OS need their own backend) and the clock is re-anchored to it) instead of a free-running 59.94 Hz timer that drifts against the display (a hitch every ~17 s at 60.00 Hz). Falls back to the timer if the display is not ~k*59.94 Hz or the vblank wait misbehaves. Log lines `vsync_lock:` | 0 |
| `ot_back=0|1` | Order fixes for known translucent layers, matched by texture content (FNV-1a 64 of the RGBA at upload, <=256x256); sort key only, never screen position or draw Z; each rule acts only when its textures are in the same OT. Room 3130 (blood on the window): the glass (`aee2ac7530626de5`, `b5cac401d9b9be7b`) is brought just above the nearest blood piece (`e127a6df55f376db`, untouched); the zombie's translucent materials (kind 3) go behind the farthest glass/blood piece; garden lamp: the halos (`c1544817bce3cc1b`, `ec2ad6daa8089129`) rise above the lantern glass (`1992b0e84bf81053`, untouched) and share one bucket. F8 burst dump shows `tag=`, `k=`, `seq=`. `ot_glass_tags` / `ot_blood_tags` add glass / blood hashes | 1 |
| `color_buffer_bits` | Default 16. The scene colour buffer is RGBA16F instead of RGBA8 (shadow mask and motion blur stay RGBA8); the window output is still 8 bits. If the GPU rejects RGBA16F the renderer logs it and retries with RGBA8. Set 8 to force RGBA8. Removes the dark-corridor banding. |
| `units_si=1` | `0` | Opt-in, independiente de `tex_replace`. Reemplaza la pantalla de estado (version en cm/kg) con `textures/units_si.png` (o jpg, bmp, tga). El juego reutiliza el Gindex 2147683652 (formato 7) para varias imagenes, asi que el codigo solo acepta la que tiene image_hash `949b409d1fc651cd` (fijo en el juego, no hace falta ponerlo en el nombre). Tiene prioridad sobre `tex_replace` para esa textura; si no existe `units_si.*`, cae a `tex_replace` (si esta activo) o a la textura del juego. Ya no se usa el nombre `g2147683652_f7_i<hash>`. |
| `RGBRange` | `0` | Rango RGB de la salida final (pase de presentacion, nunca el framebuffer ni las capturas): `0` sin cambio, `1` expande 16-235 a 0-255, `2` comprime 0-255 a 16-235 (y las barras negras pasan a 16). De la rama `experimental/RGB_Range`. |
| `RGBRangedebug=1` | `0` | Prueba: las teclas 0/1/2 (fila superior y teclado numerico) cambian `RGBRange` en vivo, sin guardarlo. |
| `image_brightness` / `image_contrast` / `image_gamma` | `0` / `1` / `1` | Brillo (-0.5 a 0.5), contraste (0 a 2) y gamma (0.5 a 2) de la imagen final, en el mismo pase que el dither y el NTSC. Con blur de movimiento activo la presentacion usa el blit y no se aplican. |
| `image_adjustment_debug=1` | `0` | Prueba: teclado numerico 2/3 brillo, 5/6 contraste, 8/9 gamma. Guarda los tres valores en recvx.ini en cada cambio. Con `RGBRangedebug=1` el 2 del teclado numerico es brillo. |
| `hd_textures=<carpeta>` | `textures` | Packs de texturas en formato PCSX2 (relativa al exe si no es absoluta; tambien la variable RECVX_HDTEX). Sin esta clave se usa `textures/` junto al exe; los archivos con nombre `g<Gindex>_f<fmt>...` de `tex_replace` no se confunden con ellos. Lee `<hash textura>-<hash paleta>-<bits>.<ext>` (DDS BC1/BC2/BC3/BC7 y sin comprimir, PNG, JPG, BMP, TGA; busca en subcarpetas hasta 4 niveles) y tambien `<hash textura>-<bits>.<ext>`, valido para cualquier paleta. El hash de textura es XXH3-64 de los bloques de 256 bytes de la GS, el de paleta XXH3-64 de la paleta de 32 bits, bits = PSM \| TW<<6 \| TH<<10. Solo texturas de 4 y 8 bits con paleta de la VRAM, cuyo ancho y alto sean potencia de dos y multiplo de un bloque. Los DDS se descomprimen en la CPU (`pc/third_party/bcdec.h`, dominio publico). Tiene prioridad sobre `tex_replace`/`units_si`. El reemplazo es RGBA fijo: no sigue los cambios de paleta del juego. |
| `hd_textures_log=1` | `0` | Escribe en el log la clave PCSX2 de cada textura paletizada (hasta 3000 lineas), para nombrar tus reemplazos o comprobar los hashes de un pack. |
| `hd_textures_any_palette` | `1` | Si el pack no tiene el reemplazo exacto (hash de textura + hash de paleta + bits) pero si esa misma imagen con otra paleta, se usa ese archivo. Las texturas de interfaz cambian de paleta en los fundidos y el reemplazo en RGBA no sigue esos cambios de todos modos. Con 0 se exige el nombre exacto, como PCSX2. |
| `controller_glyphs` | `0` | `1` = sustituye por un atlas completo las dos texturas del juego que dibujan botones de mando: la del mapa (botones de accion y bloque ZOOM L1/R1, 128x128, clave PCSX2 `2898f35ad5f8aa00-1fdbe140dfe539c9-00001dd3`) y la de KEY CONFIG (512x512, `5ba3e22e4f39a94b-b79d8ead8849ec26-00002653`). Busca `<pantalla>_<familia>.<png|dds|jpg|tga|bmp>` en `controller_glyphs_dir`, con `<pantalla>` = `map` o `keyconfig`. La familia sale de SDL: `ps3`, `ps4`, `ps5`, `xbox360`, `xboxone`, `switch`, `gamecube`, `steam`. Si no hay archivo de esa familia prueba el grupo (`ps`, `xbox`, `nintendo`), luego `default`, y si tampoco existe deja la textura del juego. El atlas debe tener la misma distribucion que la textura original (puede tener mas resolucion). La textura se elige al crearse: un cambio de mando se nota la proxima vez que el juego la vuelva a cargar. Gana sobre `hd_textures` y `tex_replace` solo para esas dos texturas. |
| `controller_glyphs_dir` | `textures/controller_presets` | Carpeta de los atlas de `controller_glyphs` (relativa al exe si no es absoluta). |
| `controller_glyphs_family` | vacio | Fuerza la familia (`ps5`, `gamecube`...) en lugar de la del mando conectado. Sirve para probar o para dar a un mando sin tipo (teclado, mandos genericos) el aspecto de otra familia. |
| `movie_vblank_sync` | `0` | Videos al ritmo del vblank del juego (con `vsync_lock=1` y un monitor de ~60.0 Hz): un frame de video cada 2 vblanks, sin frames repetidos 3 veces ni saltados. El video y el sonido van x(Hz/59.94), 0.1% a 60.000 Hz; el sonido se encola a la frecuencia escalada. Con monitor a 59.94 Hz, sin lock o fuera de 1% de 59.94 se queda con el reloj de pared de siempre. El log dice `movie: sincronizada con el vblank` cuando se aplica. |
| `gamepad_led` | `0` | `1` = la barra de luz del DualShock 4 / DualSense sigue la salud del personaje con los colores del HUD: verde `0,255,0` Fine (hp >= 120 de 160), amarillo `255,255,0` Caution (>= 60), naranja `255,64,0` Caution (>= 30), rojo `255,0,0` Danger y rosa `189,0,140` Poison. Solo cuando el juego esta en modo JUGANDO (no en DEMO PLAY); en titulo, menus, cargas y al salir pone `gamepad_led_restore`. Solo mandos con LED RGB; el log dice si el mando lo tiene. |
| `gamepad_led_brightness` | `100` | 0 a 100: intensidad de los cinco colores de salud (no del color de reposo): lineal, `canal * N / 100` redondeado al mas cercano (25 % de 255 = 64). 100 = colores plenos; los tonos mas oscuros de la textura del HUD salen con ~60 a 85. |
| `gamepad_led_restore` | `0,0,255` | Color `R,G,B` (0 a 255) que se deja en la barra al salir o cuando el juego no esta en modo JUGANDO. SDL no puede leer el color anterior del mando, por eso es fijo (azul = jugador 1). |
| `tex_replace=1` | `0` | Opt-in. Reemplaza texturas con archivos de la carpeta `textures/` junto al exe: `g<Gindex>_f<PictFormat>.png|jpg|bmp|tga` (o `..._b<banco>`). Los nombres salen del volcado `recvx_tex_NN_g<Gindex>_f<PictFormat>.bmp` (sin el NN). Si la imagen no trae alfa se toma del original. Una textura paletizada con paleta cambiante (texto de colores) queda de un solo color. Se loguea cada reemplazo. |
| `present_dither=1` / `present_dither_amp` | Default 1 / 100 (set `present_dither=0` to turn off). The final image is drawn with a shader pass instead of the blit and an 8x8 Bayer ordered dither is added in window pixels (amplitude in % of one 8-bit level). Only useful with `color_buffer_bits=16`. Falls back to the blit with motion blur on. |
| `present_ntsc=1` / `present_ntsc_pct` | Test only (default 0 / 100). In the same pass, converts colours from NTSC (D65, gamma 2.2) to sRGB (gamma 2.4), mixed at the given %. Port of libretro `ntsc-colors` (colorspace-tools.h, Asmodean/PsxFX + SimoneT, GPL v2+). |
| `ot_behind_tags=hex,hex` | Extra texture content hashes treated as BEHIND the glass and blood (kind 3). Built-in: the zombie's translucent materials `c7dfbd61746da709`, `7c0b3979b80bd147`, `55a7ca1b5a734a09`, `bcf5a46f5b8027e3`, `fd250e034dac3d1f`. Part of `ot_back` | built-in list |
| `burst_log_frames=N` / `burst_every=N` / `burst_ot_only=0|1` | F8 burst (restored after the 0.9.267 revert). `burst_log_frames` (default 2, max 240) = how many burst frames dump detail to the log (OT with `tag=`/`k=`); `burst_every` (default 1) = only 1 of every N burst frames is saved/logged; `burst_ot_only=1` = dump only the translucent OT, not every immediate draw (log ~10x smaller). Needs `log=1` | 2 / 1 / 0 |
| `probe_x=N` / `probe_y=N` | Diagnostico (0.9.327, rama `diag/pixel-probe`, defecto apagado). Coordenadas de juego (640x480, origen arriba a la izquierda) de un pixel. Durante una rafaga con detalle (`burst_log_frames`) se desactiva la agrupacion de draws y, tras cada draw, se lee color y profundidad de ese pixel; si cambian se escribe una linea `probe f=<frame> #<n> imm/OT ... rgba a -> b ... z a -> b`. Ademas, cada dibujo de modelo (modo 3, hasta 16 vertices) cuyo cuadro cubre el pixel se vuelca con todos sus vertices (`probe cover`: x, y, w, q), cambie o no el pixel, para recalcular la profundidad exacta de cada plano. Pensado para ver que dos dibujos se pelean por un punto (empates de profundidad, orden del OT). |
| `probe_win=N` | Diagnostico (0.9.330, defecto 0). Con `probe_x`/`probe_y`: sonda un bloque de (2N+1)x(2N+1) PIXELES DE RENDER (N de 0 a 6) en vez de un pixel. El buffer de render es mayor que 640x480 (p. ej. 768x672), asi que la conversion juego->render puede dejar la sonda una fila o columna al lado de una linea de 1 px. Cada linea del log lleva `dx`/`dy` (dy positivo = hacia abajo). |
| `tall_quad_bias=N` | Desempate explicito de las barras de la celda (0.9.329, rama `fix/jail-bars`, defecto 0 = apagado, propuesta 8). Los cuadros del modo 3 de mas de 1000 px de GS de alto y menos de 150 de ancho (barras/columnas) se acercan a la camara N/100 de Z16 (un cambio de Q de N/100/131085). Resuelve el empate barra/travesaño de la escena inicial de rm_0000. Escribe `tall_quad_bias: cuadro alto ... hash=` las primeras 4 veces. |
| `dup_quad_bias=N` | Linea clara en la rejilla del submarino con `z_quant=1` (0.9.331, rama `fix/jail-bars`, defecto 0 = apagado). Aleja N/100 Z16 el SEGUNDO de dos cuadros opacos de la misma textura con 2 vertices identicos y los otros 2 a < 3 px. Propuesta 150. Log: `dup_quad_bias: cuadro duplicado ...` (6 primeras). Sin prueba en juego. |
| `depth_exact=0|1` | La profundidad del modo 3 sale por un varying `noperspective` y se escribe tal cual en `gl_FragDepth`, sin pasar por `gl_Position.z` ni `gl_FragCoord.z` (0.9.332, rama `fix/jail-bars`, defecto 0). Sin prueba en juego. |
| `z_quant_bits=N` | Ancho de la cuantizacion de `z_quant=1`, 16..24 (0.9.333, rama `fix/jail-bars`, defecto 16 = Z16 de la GS, sin cambios). Mas bits = escalon mas estrecho (24 ~ `z_quant=0`). Sin prueba en juego. |
| `cnk_backcull=0|1|2|3` | 1: las tiras opacas sin la bandera 0x10 (doble cara) usan la funcion `Single` del juego (descarta caras traseras por normal, fNz > 0 en los tres vertices). 2 (prueba): tambien las que traen 0x10 (deja huecos en laminas de una sola capa vistas por detras). 3: como 1, y las 0x10 solo si TODOS sus triangulos miran de espaldas y entre las 8 tiras anteriores hay una gemela delantera (rectangulo en pantalla con IoU >= 0.6). Defecto 0 (como la PS2). |
| `cnk_backcull=4|5` | Culling por ORIENTACION hecho por OpenGL (como el hardware de la Dreamcast): la tira llega entera (`Double`, sin descartar por normales) y la GPU descarta el giro "trasero". 4: solo tiras opacas sin 0x10; 5: todas las opacas. El sentido del giro se aprende de las normales y se escribe en el log. Opt-in, apagado por defecto. |
| `cnk_back_push=N` | Opt-in (0 = apagado; propuesta 150). Sin culling: los triangulos de ESPALDAS de una tira opaca (por giro en pantalla, convencion aprendida de las normales como en `cnk_backcull=4`) se alejan N/100 pasos de Z16 para perder los empates contra su cara delantera (puntos claros de la lampara y la rejilla con `z_quant=1`). La tira se dibuja en 1 o 2 pasadas (solo delanteros / solo de espaldas con el desplazamiento); si no tiene ninguna de espaldas, como siempre. |
| `cnk_back_push_scope=0|1` | Con `cnk_back_push`: 1 = solo se alejan los triangulos de espaldas de una tira cuyo MODELO (njCnkDrawModelLocal/Mod) ya dibujo antes una tira con triangulos delanteros (cara interior de una pieza de doble capa); las laminas sueltas (puerta vista por detras, sin delanteras en su modelo) no se tocan. Defecto 0. |
| `cnk_back_exact=0|1` | Con la misma deteccion que `cnk_back_push`: en vez de alejar los triangulos de espaldas, escriben la profundidad SIN cuantizar a Z16 (uniforme `uZQuant` por dibujo; `depth_push = -1`). El Z16 cuantizado redondea hacia abajo, asi que la cara delantera queda hasta un paso mas cerca y gana el empate. Defecto 0. |
| `cnk_back_push_scope=2` | Solo si la cara de espaldas COMPARTE vertices (posicion en vista, bits exactos) con una cara delantera ya dibujada del mismo modelo (borde comun: cara interior de una pieza de doble capa). Una lamina suelta no comparte. |
| `perf_log=0|1` | 1 = writes `perf_frames.csv` next to the exe, one row per frame (interval, CPU outside present, present, swap, texture uploads, render size). Summarise with `python3 tools/perf_summary.py perf_frames.csv` | F7 marks the current frame (column `mark`) when you notice a hitch; column `vblanks` = emulated game vblanks per presented frame Also writes `perf_events.txt` (stack samples every ~40 ms while a frame takes >90 ms, slow CD reads and texture loads >2 ms, window/gamepad events, audio dry voices, F7 marks) and `perf_env.txt` (GL vendor/renderer, CPU, RAM, a copy of recvx.ini). More CSV columns: vwaits/vwait_ms/vwait_max_ms (real-vblank waits of the frame), catchup_ticks, late_max_ms, tick_to_present_ms (scheduler), and `gpu_slow`/`gpu_stats` lines in perf_events.txt (GPU time per frame via GL_TIME_ELAPSED), cpu_mcyc, sleep_ms, sleep_over_ms, work_ms, faults, ws_mb, audio_dry, slow
| `log_debug=0|1` | Default 0. 1 re-enables the periodic diagnostic log lines (native draw dumps, fog ranges, texture alpha scan, ALPHA registers, game state, tira/prim samples). F8 burst logs are not affected |
| `log=0|1` | Default 0 = nothing is written to disk (no `recvx.log`, no `recvx-startup.log`, no 5 s frame lines), except FATAL errors. 1 = normal log. `log_debug`/`perf_log` need `log=1` for log_debug |
| `tex_verify=0|1` | Default 0. 1 = after each texture upload read it back (`glGetTexImage`) and compare it with the source; a mismatch discards the upload and the game re-requests the texture next frame. Blocks the GPU (hitch on large loads): for testing. Independent of this option, every upload checks `glGetError` (error -> texture deleted, not cached, retried next frame) and the decode re-checks that the source image/CLUT hash did not change while decoding (up to 3 tries). Failures show as `texture_upload_failed` / `texture_unstable` in `perf_events.txt` (needs `perf_log=1`) |
| `log_debug=0|1` | Needs `log=1`. Default 0. 1 re-enables the periodic diagnostic log lines (native draw dumps, fog ranges, texture alpha scan, ALPHA registers, game state, tira/prim samples). F8 burst logs are not affected |
| `ui_uv_inset=0` | Disables the GS renderer half-texel inset for A/B testing |
| `render=WxH` | Selects the internal backing resolution, preserving 640×480 game coordinates |
| `scale=N` | Selects presentation scale, 1–8 |
| `vsync=0|1` | Disables/enables VSync |

Other operational variables for input replay, screenshots, logging, audio dumps, data paths and room warping are documented in `pc/README.md`.

## OpenGl-3.3: GS PSMT8 / PSMT4 IMAGE block uploads

**Status:** Ported from `experimental/opengl-4.3`; OpenGL context requirement remains 3.3 Core.

- Added `transfer8Blocks()`: complete aligned PSMT8 blocks are assembled in GS swizzled order as 256-byte copies. One block covers 16×16 texels.
- Added `transfer4Blocks()`: complete aligned PSMT4 blocks are assembled in GS swizzled order as 256-byte copies. One block covers 32×16 texels.
- Partial, unaligned, and packet-tail data continues through the existing per-pixel `mem_write()` path.
- Enabled both paths by default. `GS_BLOCK_FASTPATH=0` retains the per-pixel reference implementation for A/B equivalence testing.
- PSMT8H, PSMT4HL/HH, other PSM formats, and Local-to-Local / GS-to-Host paths remain unchanged.
- Added `pc/tests/gs_mem_blockpath_test.c` and `.github/workflows/test-gs-block-transfer.yml`. The test compares complete GS VRAM, page-generation counters, and transfer notifications across 4,000 randomized transfers.

**Validation:** The equivalence workflow must pass on this branch. Windows compilation and in-game performance/visual checks remain separate validation steps.

## OpenGl-3.3: SDL3 gamepad mappings and decal targeting

**Status:** Ported as an experiment; runtime validation pending.

- Added optional `gamecontrollerdb.txt` loading beside `recvx.exe`, using `SDL_AddGamepadMappingsFromFile()` before SDL enumerates gamepads. If the file is absent or cannot be loaded, SDL's built-in mappings remain available.
- Replaced the broad blended-textured-3D decal predicate with the exact GS material-signature matcher, using the captured TEX0/ALPHA signatures and shared GS state fields.
- Reduced draw-order polygon offset from 1–4 full units to 0.5–2 depth units. The existing GL state wrappers and per-frame draw-order reset remain in place.
- These changes do not require OpenGL 4.3; this branch retains the OpenGL 3.3 Core context request from its common starting commit.

## 12. Source map for future work

| Topic | Primary source files / functions |
|---|---|
| GS register and primitive path | `pc/src/gs/gs.c`: `gsWriteReg()`, `gsFlushPrims()`, `emit()`, `clut_load()` |
| GS memory and transfers | `pc/src/gs/gs_mem.c`: `mem_write()`, `touch()`, `transfer32Run()`, `transfer8Blocks()`, `transfer4Blocks()`, `gsMemTransferData()` |
| GPU texture/palette caches | `pc/src/gs/gs_gl.c`: `get_texture()`, `get_indexed_atlas_slot()`, `get_palette_texture()` |
| OpenGL state cache | `pc/src/gs/gs_gl.c`: `PcGsGlState`, `pcGsBindFramebuffer()`, `pcGsActiveTexture()`, `pcGsBindTexture()` |
| TIM2 asset reuse | `src/ps2/veronica/prog/ps2_dummy.c`: `Ps2TexLoad()`, `Ps2EnsureTextureImage()`, `Ps2BindTextureState()` |
| CNK and VU0 geometry | `src/ps2/veronica/prog/ps2_NinjaCnk.c`, `pc/src/vu/vu0_calcpoint.c` |
| Game/CNK profiler | `src/ps2/veronica/prog/game.c`, `pc/include/pc_game_profile.h` |
| Movie frames | `pc/src/pc_movie.c`, `pc/src/gs/gs_gl.c`: `pcGsMovieFrame()` |
| SDL3, input, display and VSync | `pc/src/pc_platform.c`, `pc/tools/build.py`, `.github/workflows/build-windows.yml` |

---

**Maintenance rule:** update this file when a change lands in `alpha`, and describe the behavior verified in the resulting tree. Mark experiments as experiments, and explicitly mark them reverted when that happens. Keep GPU texture-content caching, TIM2 image-upload avoidance, OpenGL state caching, GS VRAM transfer optimizations, CNK profiling and movie playback as separate topics unless the implementation actually couples them.

### 0.9.316: PS2_Render_Tex_Sub limpia el framebuffer tras copiar (corte de camara)
En los cortes de camara de salas con monitor (rm_1050) un frame traia dos escenas: la camara de corte
(`bhDrawSmallScreenRenderTexture`) se dibujaba en el framebuffer principal y `PS2_Render_Tex_Sub` solo copiaba,
sin el `Ps2ScreenClear()` del original (no-op en el port). Color y profundidad de esa escena quedaban y la
escena real fallaba el test de profundidad. Ahora limpia color y profundidad tras la copia, como `StoreRenderTex`.
Sin prueba en juego: CI solo verifica compilacion.

### 0.9.325: MapPurgeTree y los ceros con signo (escaleras del mapa)
Al cargar, `MapPurgeTree` (map.c) recorre los objetos del mapa (`map_mdl`), compone `njTranslate` y `njRotateXYZ`
y vuelve a guardar posicion y angulos sacandolos de la matriz: `ang[0]=atan2f(m[6],m[10])`,
`ang[1]=asinf(-m[2])`, `ang[2]=atan2f(m[1],m[0])`. Con Y = +-90 grados (gimbal lock) los argumentos de `atan2f` son cero.
En el PC `njSinCos` da cos(90)=`-SinTable[0]`=-0.0 y el producto de matrices deja m[0]=m[1]=-0.0, asi que
`atan2f(-0.0,-0.0)`=-PI y el objeto se reconstruia con Z=-32768 (giro de 180 grados sobre Z): las escaleras con Y=90
salian corridas su ancho respecto a la consola. Se reprodujo en float32 con los mismos pasos (entrada
`(0,16384,0)`, salida `(0,16384,-32768)`), y el log `map_diag` lo mostraba. Suposicion, no comprobada en consola:
alli el cero no lleva signo y `atan2f(0,0)` da 0. Los objetos simetricos (puertas) no mostraban el error.
Arreglo: `MapPurgeZero()` toma como +0.0 los argumentos de `atan2f` con valor absoluto menor que 1e-6.
Solo cambia objetos que ya estan en gimbal lock. Confirmado por el usuario con `map_diag` (log 587b0a9f): todos los
objetos con Y=90 quedan en `(0,16384,0)`. Se probo antes cambiar el orden de composicion en `case 3`
(`map_rot_zyx`): no arreglaba el caso y movia otra escalera, se revirtio. Tambien se anadio `map_diag=1` (diagnostico).

### 0.9.326: la textura del mapa tiene su propia clave en la tabla de texturas
Tras abrir el mapa en rm_3120 (log de6d5010) salia otra textura (256x256, Gindex 0) en vez de la del mapa (128x128, Gindex 0):
faltaban la cuadricula, las reglas y las flechas. Causa en el juego, no en el port: `njLoadTexture` busca en `Ps2_tex_info` con
`SearchNumber(global_index, bank)` y con banco -1 coincide con cualquier banco, asi que si el cuarto ya tiene cargada otra textura
con Gindex 0 la del mapa la comparte (`count++`) en vez de cargar la suya. Arreglo: `bhSetMemPvpTexture` admite una clave propia
(`pcTexGindexOverride`) y `map.c` registra la textura del mapa con 0x3FFFFF0. La cabecera TIM2, los hashes de la clave PCSX2 y las tablas UI UV no cambian.
Sin prueba en juego.

### 0.9.327: sonda de pixel (diagnostico)
Texto del inicio de la partida (rm_0000, barrotes): en dos rafagas (frame_interp=1 y 0, capturas identicas pixel a pixel) solo cambia la
union de una barra vertical con el travesaño (x 230-250, y 37-54 en la captura de 768x672). La cola OT es identica en los 7 frames y los
dibujos de barras y travesaño son inmediatos (textura 19), no pasan por ella. Lo unico que sigue el patron del cambio son unos pocos
dibujos con un ultimo vertice que salta 0.1 (y=1807.9 / 1808.0): apunta a un empate de profundidad, pero el log no trae profundidad por
pixel. La sonda (`probe_x`/`probe_y`) lo mide: una rafaga con la sonda en el cruce (en el juego, x≈196 y≈32) dice que dibujos escriben ese
pixel y con que profundidad. No cambia ningun resultado de render; con la sonda apagada el coste es una comparacion por draw.

Resultado de la primera sonda (log 77b60c82, pixel (199,32), `model_precise=1 z_quant=0`): en los frames donde el travesaño queda encima, el dibujo #401
(textura 19, travesaño) escribe el pixel con una profundidad 5 pasos de 24 bits MENOR que la barra #396 (0.593104422 contra 0.593104720); en los frames
donde la barra queda encima, #401 no escribe. Dos superficies casi coplanares que se cruzan en el pixel: el resultado depende del movimiento sub-pixel
de la camara. La barra encima es el orden correcto segun el usuario.

### 0.9.329: tall_quad_bias (barras de la celda)
Con los vertices completos (log 1115cd19) la profundidad exacta de la barra #396 y del travesaño #401 en el pixel (199,32) difiere 0.002-0.006 Z16 con signo
cambiante (travesaño mas cerca en los frames 1, 4 y 5; mas lejos en 2, 3, 6 y 7); la GPU coincide con el signo exacto en 2 de 7 frames porque su Z se desvia hasta
~5 pasos de 24 bits. Ni el calculo exacto da un orden estable, asi que el arreglo es un desempate explicito: `tall_quad_bias` acerca los cuadros altos y estrechos
a la camara 0.08 Z16 (del orden de 1e-5 unidades de mundo a w=5). Es una heuristica de forma, no de sala ni de hash; con el INI en 0 no hace nada.
Sin prueba en juego. Si el hash que escribe el log identifica la textura de la celda, se puede restringir a ella.

### 0.9.330: probe_win (diagnostico)
Las sondas de (398,182) y (398,183) sobre la linea brillante de la rejilla del submarino dieron el mismo dibujo final con `z_quant=1` y `z_quant=0` (#298 y #167), y sin embargo la linea de las capturas SI desaparece con `z_quant=0` (54 pixeles atipicos en la region con z_quant=1, 0 con z_quant=0, en los 4 frames comparados). Conclusion: la sonda no estaba sobre el pixel de la linea (el buffer de render es de 768x672 y el pixel es de render, no del juego). `probe_win=3` sondea un bloque de 7x7 pixeles de render con dx/dy para localizarlo. Sin prueba en juego; solo se comprobo la sintaxis de `pc_renderer.c`.

### 0.9.331: dup_quad_bias (linea clara de la rejilla del submarino)
Sondas `probe_win=3` en (398,183), `z_quant=1` contra `z_quant=0` (logs ce88254d y 60722dac): 8 de 49 pixeles cambian de ultimo escritor, los mismos en 7 frames. Con `z_quant=1` los escribe #176 (textura 49, color de vertice 108 gris, texel claro) y con `z_quant=0` #167 (misma textura, 43/51/59, texel oscuro). #167 y #176 comparten los vertices A (2143.8,1997.5) y B (2109.9,1984.4); sus otros dos vertices estan a 1.4 px. Con profundidad exacta #176 queda ~4e-6 detras (menos de un paso Z16 = 1.5e-5) y no pinta; con Z16 empatan y gana el dibujado despues. Correccion: la afirmacion previa de que `z_quant` no podia cambiar el ganador valia solo para #167 contra el fondo.
`dup_quad_bias=N` aleja el segundo cuadro N/100 Z16 (restando N/100/|b| a Q) para que pierda el empate. Regla: modo 3, 4 vertices, tira, misma textura que uno de los ultimos 16 cuadros, exactamente 2 vertices iguales (x, y, q) y los otros 2 a menos de 3 px. Los cuadros contiguos de una misma textura (baldosas) no cumplen la regla porque sus otros vertices quedan lejos. Pendiente de prueba: con `z_quant=1` y `dup_quad_bias=150` la linea no debe aparecer, y las puertas deben seguir estables.

### 0.9.332: depth_exact (profundidad del modo 3)
La sonda midio hasta ~5 pasos de 24 bits de desviacion de la GPU respecto al plano exacto en las barras de la celda, mas que la diferencia real entre las piezas (0.002 a 0.006 Z16). Con `depth_exact=1` el vertice (modo 3) manda `vDepth` (la profundidad ya calculada, `noperspective`, afin en pantalla como el Z de la GS) y el fragmento la usa en lugar de `gl_FragCoord.z`; `z_quant` se aplica igual. No cambia el modo 2 ni el 4 ni el 2D. Los dos shaders pasan `glslangValidator` en modo OpenGL (enlazados juntos). Como comprobarlo: sonda en (199,32) con las barras, `z_quant=0`; hoy la GPU acierta el signo en 2 de 7 frames, se espera ver mas. Si no mejora, el ruido no viene de ese camino (recorte de cuadros enormes) y se descarta.

### 0.9.333: z_quant_bits
`depth_exact=1` no cambio nada (log 938f70cd: mismo patron de frames, misma diferencia GPU de -6 pasos de 24 bits; exacto -0.05..+1.53). Con `z_quant=1` (log f763f66a) #401 pinta en los 7 frames con el mismo Z16 que #396 (empate, gana el dibujado despues) y el cruce es estable. Experimento: `z_quant_bits=N` cambia la constante 65535 de la cuantizacion por 2^N-1 (uniform `uZQuantScale`). Estimacion, sin medir: la linea de la rejilla (#176 ~67 pasos de 24 bits detras) deberia desaparecer con N >= 19 (escalon 32), y las barras (diferencia real < 2 pasos, mas ~6 de ruido de la GPU) seguir empatando solo en parte. Se busca un N intermedio (17-20); con 24 vuelve el parpadeo. Pendiente de prueba en juego.

### 0.9.334: diagnostico de tiras de 4 vertices (cnk4)
Como el juego decide dibujar las dos caras (`ps2_NinjaCnk.c`, `ps2_Vu1Strip.c`): la tira se dibuja con `pCnkCsVu1FuncTbl[(banderas & 0x18) | modo]`. Las banderas son `ucHeadBits` de la cabecera de la tira; el modo global (`njCnkSetCurrentDrawMode`) es 0 en `njCnkEasyDraw*`, 1 en `njCnkEasyMultiDraw*`, 2 en `njCnkSimpleDrawModel` y 3 en `njCnkSimpleMultiDrawModel`. Las filas de la tabla con la bandera 0x10 apuntan siempre a la variante `Double`; sin ella, los modos 0 y 1 dan `Double` y los 2 y 3 `Single`. `Single` descarta un triangulo (bit ADC, `ulKick=32768`) cuando `fNz > 0` en sus tres vertices; `Double` no descarta por caras. `pcSubmitStrip3D` respeta ese bit (`kick[i] = flags & 0x8000`), asi que el culling de `Single` es igual al de la PS2. Los cuadros duplicados con orientacion opuesta (#167 y #176 de la rejilla del submarino) vendrian de tiras `Double`, pendiente de confirmar.
Diagnostico (F8): `cnk4 <fn>: modo=.. head=0x.. db=.. single_op=.. single_tr=.. trans_double=.. s0=(x,y) nz=(..)` para cada tira de 4 vertices (tope 4000), con las coordenadas GS del primer vertice para cruzarlas con `native draw #N: ... v0=(x,y)`. No cambia lo que se dibuja. No se pudo compilar localmente (`ninja.h` no esta en el entorno); solo revision de lectura.

### 0.9.335: cnk_backcull (culling de caras traseras en tiras opacas)
Datos del diagnostico cnk4 (log d78b5fa7, rejilla del submarino, `z_quant=1`): #167 (`s0=(2143.8,1997.5)`, `nz=-0.556` en los 4 vertices) y #176 (`s0=(2099.4,1987.2)`, `nz=+0.671` en los 4) son `modo=1 head=0x02` y salen por `vu1DrawTriangleStripOpaqueDouble`: el modo 1 es `njCnkEasyMultiDraw*` y fuerza `Double`. Con modo 2 o 3 la variante `Single` habria descartado #176 (`fNz > 0` en los tres vertices). En esa sala las 1694 tiras de 4 vertices son modo 1; 613+28 tienen `nz > 0` en sus cuatro vertices, 248+14+7 son mixtas. El juego no pide culling (`njPolygonCullingMode(0)`, vacia en el port), asi que PS2 y DC dibujan las caras traseras.
`cnk_backcull=1` cambia, en los tres sitios donde se elige `pVu1Func`, `Double` opaca por `Single` opaca cuando la cabecera de la tira no trae 0x10. Es la propia funcion del juego, mismo criterio (`fNz > 0` en los tres vertices del triangulo, bit ADC que `pcSubmitStrip3D` ya respeta). No toca translucidas ni tiras con 0x10. Riesgo conocido: una superficie abierta vista solo por su cara trasera (nz > 0) desaparece. Log: `cnk_backcull=1: ...` y las tres primeras sustituciones; el diagnostico `cnk4` mostrara `single_op=1` en esas tiras. Pendiente de prueba: rejilla del submarino con `z_quant=1`, y revisar paredes, suelos y objetos en varias salas por si falta alguna cara.

### 0.9.336: cnk_backcull=2 y diagnostico cnks (todas las tiras)
Con `cnk_backcull=1` y `z_quant=1` los puntos claros siguen (logs d9e32c17, viga/lampara rm_0070, y 71180e6c, escalera del submarino rm_1020). Capturas de las dos rafagas: 50 puntos aislados por frame, identicos en los 8 frames (escena estatica), en los bordes de silueta de la pantalla de la lampara (curva a lo largo del borde inferior, luminancia 57-84 contra 12-24 alrededor) y en el borde de las rejillas del piso; no se pudo asociar cada punto a un dibujo porque la sonda estaba en (199,32).
Tiras de 4 vertices distintas con cara trasera completa (nz > 0 en los 4 vertices) que siguen dibujandose aun con `cnk_backcull=1`: rm_0070 70 de 130 (66 con head 0x12, 4 con 0x1a), rm_1020 63 de 170 (58 con 0x12, 5 con 0x0a). Es decir, la mitad de las traseras son tiras que el modelo declara de doble cara (bit 0x10) y `cnk_backcull=1` no las toca.
`cnk_backcull=2` las pasa tambien a `Single` (solo opacas). Es una prueba: si los puntos desaparecen, vienen de esas caras traseras; si desaparecen piezas (laminas finas vistas por detras), el modelo las necesita y hace falta otra regla.
Diagnostico: ademas de `cnk4` (ahora con `sN=(x,y)` del ultimo vertice), `cnks <fn>: n=.. tris=.. traseros=.. delanteros=.. modo=.. head=.. db=.. single_op=.. s0=(..) sN=(..)` para las tiras de otra longitud (tope 16000), para cruzar con `native draw #N` y con `probe cover`. Traseros = triangulos con fNz > 0 en los tres vertices; delanteros = fNz <= 0 en los tres; el resto son mixtos.

### 0.9.337: cnk_backcull=3 (gemelas) y rectangulo en el diagnostico
Resultado de `cnk_backcull=2` (logs e38957ee viga, 302bad5d cubierta, 1ddaa7cf rm_4050): quita los puntos claros de la lampara y de la rejilla del submarino, pero deja huecos en otras piezas. En la lampara las 3 tiras de 22 vertices seguidas son: dos delanteras y una (head 0x12) con sus 20 triangulos de espaldas, la cara interior. Las tiras de doble cara que miran de espaldas por completo son 159 en la viga (406 triangulos), 18 en la cubierta (57) y 79 en rm_4050 (210): el nivel 2 las descarta todas, y las que son laminas de una sola capa vistas por detras son los huecos.
`cnk_backcull=3` decide tira a tira (`pcCnkTwinCull`, llamada en los tres sitios donde se dibuja una tira): una tira opaca con 0x10 y 100% de espaldas se dibuja con `Single` solo si entre las 8 tiras anteriores hay una "gemela" mayormente delantera cuyo rectangulo en pantalla (min/max de todos los vertices) la cubre con IoU >= 0.6. Las demas (laminas sueltas, mixtas, translucidas, recortadas por el volumen de vista) se dibujan como siempre. Limite conocido: la gemela debe dibujarse ANTES; si va despues no se detecta y la tira se dibuja como en el nivel 1.
Prueba sintetica de la logica (tira delantera, interior con gemela, lamina sola, sin bit 0x10, fuera de rango): 5/5 como se esperaba. El emparejamiento sobre datos reales NO esta comprobado: el criterio de la gemela es una hipotesis.
Diagnostico: `cnk4` y `cnks` ahora llevan `bb=(x0,y0,x1,y1)` con el rectangulo real de la tira (0,0,0,0 si no es valido); con `cnk_backcull=3` el log (en rafaga, tope 400 lineas por tipo) dice `tira trasera ... con gemela delantera IoU=.. -> Single` o `SIN gemela -> Double`, con su rectangulo.

### 0.9.338: cnk_backcull=4/5 (culling por orientacion, estilo Dreamcast)

Motivo: `Single` (ps2_Vu1Strip.c) es el sustituto por software del culling que la PS2 no tiene en hardware: descarta un triangulo si las tres normales de sus vertices miran de espaldas, y lo hace marcando ADC, es decir, alterando la geometria que llega al renderizador. `cnk_backcull=4` hace lo que haria el hardware: la tira llega ENTERA al renderizador y OpenGL descarta por orientacion en pantalla.
- `pcCnkHwCull` (ps2_NinjaCnk.c): para tiras opacas elige `Double` y fija `pcCnkCullMode` (1 = GL_BACK, 2 = GL_FRONT) y `pcCnkCullCount` (vertices de esa tira) mientras se dibuja; `pcCnkDrawStrip` los pone a 0 despues. `pcSubmitVertices` (ps2_dummy.c) solo aplica el modo a topologia 4, sin blend y con ese mismo numero de vertices (no afecta a poligonos de scissor).
- Convencion de giro APRENDIDA, no supuesta: por cada triangulo con las tres normales claramente de frente (nz < -0.2) o de espaldas (nz > 0.2) se compara con su area en pantalla corregida por la paridad de la tira. A los 3000 triangulos decisivos (300 para tiras con el bit de signo de la longitud, `usClip`, que en Ninja es "giro invertido") y con acuerdo >= 85 % se fija; si no, la tira se dibuja como antes. El log escribe `cnk_backcull: convencion de giro ... acuerdo X %`.
- `pcAssemblePrepared` (tira con ADC, ensamblada como lista): los triangulos impares intercambian sus dos primeros vertices para conservar el giro de la tira (el ultimo vertice no cambia; color plano igual). Sin culling no cambia la imagen.
- `pc_renderer.c`: `cull_backfaces` pasa a 0/1/2 (`glCullFace` GL_BACK/GL_FRONT; el eje Y del juego esta invertido respecto a GL).
- Pendiente de verificar: que el sentido aprendido sea estable en el juego real, que las tiras con ADC por recorte no pierdan triangulos, y que el modo 4 quite los puntos claros sin dejar huecos. Prueba sintetica de la calibracion (ambos giros, DB excluida en nivel 4): como se esperaba. No compilado el archivo completo (falta ninja.h).

### 0.9.339: diagnostico de giro por tira (cnk4/cnks)

Las lineas `cnk4`/`cnks` de una rafaga llevan ahora `rev=` (bit de signo de la longitud de la tira) y `wnd=p,m,fp,fm,bp,bm`: triangulos con area en pantalla > 0 (`p`) o < 0 (`m`) tras corregir la paridad de la tira, y entre los que las normales dan claramente de frente (`f`, nz < -0.2 en los tres vertices) o de espaldas (`b`, nz > 0.2) cuantos tienen area > 0 (`fp`/`bp`) o < 0 (`fm`/`bm`). Un modelo coherente solo llena `fp+bm` o `fm+bp` segun `rev`. Sirve para saber de DONDE sale el ~13 % de desacuerdo giro/normal que midio la calibracion de `cnk_backcull=4` (acuerdo 86-87 %): si cada tira es coherente en si misma y el desacuerdo es de tiras enteras, o si hay tiras con el giro mezclado. No cambia el dibujo.

### 0.9.340: cnk_back_push (desempate por orientacion, sin culling)

Medicion que lo motiva (rafagas con `wnd=`): en la sala de la lampara el giro de los triangulos y sus normales coinciden al 97-98 % en las cuatro clases (con/sin 0x10, con/sin bit de signo; con el bit en 0 el delantero es area<0 y con el bit en 1 area>0). En la sala de la rejilla (rm_1130) las normales de las tiras sin 0x10 no indican la cara visible (acuerdo 58-64 %; ~4 900 triangulos con normales hacia atras y giro delantero), y ~4 400 triangulos con giro Y normales traseros se dibujan: cortar por giro (cnk_backcull=4/5) deja huecos. Los puntos claros son un empate de Z16: el borde de la cara interior comparte vertices con la exterior y con `z_quant=1` gana la que se dibuja despues.
- `cnk_back_push`: no corta nada; los triangulos de espaldas pierden el empate. `pcCnkHwCull` rellena un plan de 1-2 pasadas (`pcCnkPlanN/Mode/Push`) que ejecuta `pcCnkDrawStrip`; `pcSubmitVertices` copia `pcCnkDepthPush` a `state.depth_push` (topologia 4, sin blend, mismo numero de vertices); `draw()` resta `depth_push / 100 / |zbuff_b|` a Q de una copia (igual que dup_quad_bias; `glPolygonOffset` no sirve porque el shader escribe gl_FragDepth).
- Pendiente de verificar: que 150 baste, y que ningun decal pegado a una pared de espaldas quede tapado. Prueba sintetica del plan (delantera: sin cambio; de espaldas: 1 pasada con desplazamiento; mixta: 2 pasadas): como se esperaba. Restar a Q desplaza tambien ligeramente las UV de esas tiras (mismo efecto que en dup_quad_bias).

### 0.9.341: cnk_back_push_scope

Con `cnk_back_push=150` desaparecian los puntos pero tambien las puertas de las pantallas de carga. Hipotesis (sin comprobar): una puerta vista por detras es una lamina de una sola capa casi a ras de la pared; el empate de Z16 lo gana quien se dibuja despues y alejarla 1.5 pasos lo pierde. La cara interior de la lampara, en cambio, es una tira de espaldas de un modelo que YA dibujo sus caras delanteras (en el log: dos tiras delanteras y despues la trasera). `cnk_back_push_scope=1` aplica el desplazamiento solo en ese caso, con un contador de modelo (`pcCnkModelSerial`, sube en cada `njCnkDrawModelLocal/Mod`) y `front_serial` (ultimo modelo con una tira con triangulos delanteros). Una tira de espaldas dibujada ANTES que las delanteras de su modelo no se empuja (si despues gana el empate la delantera, es lo correcto). Prueba sintetica: lamina sola en un modelo sin delanteras: sin cambio; tras una delantera del mismo modelo: se empuja.

### 0.9.342: cnk_back_exact y cnk_back_push_scope=2 (vertices compartidos)

El scope=1 (modelo con tira delantera previa) no separaba la puerta de la pantalla de carga: el modelo de la puerta tambien dibuja delanteras. Se sustituye el criterio por el que propuso el usuario: vertices que comparten posicion. En `pcCnkHwCull`, por modelo (`pcCnkModelSerial`), los vertices de los triangulos delanteros (bits de fVx/fVy/fVz) se guardan en una tabla de 8192 entradas con el numero de modelo como sello; un triangulo de espaldas esta emparejado si alguno de sus vertices esta en ella. No hace falta tabla por frame ni indices de vertice.
`cnk_back_exact=1` usa profundidad sin cuantizar para esos triangulos en vez del desplazamiento (el renderizador pone `uZQuant` por dibujo cuando `state.depth_push < 0`). Prueba sintetica: trasera con vertices comunes con la delantera de su modelo: se trata; sin vertices comunes: sin cambio (con push=150 y con exact=1). Sin verificar en juego: que separe la puerta de carga de la cara interior de la lampara.

### 0.9.343: diagnostico `cnkc` (tiras traseras con vertices fuera de pantalla)

Contexto: la rama `experiment/cnk-winding-flag-test` aplica el bit 15 de la longitud de tira (bandera de
giro de Ninja, que el parser decodifica en `usClip` y las funciones VU1 ignoran) y activa culling GL sobre
las tiras `CS_UVH`. Arregla los puntos blancos, pero a veces desaparecen caras. Hipotesis a descartar: que
el culling por giro quite triangulos por tener un vertice fuera de pantalla o con q <= 0.

`pcCnkCullDiag` (solo en rafaga F8, tope 3000 lineas) escribe `cnkc ...` solo para tiras con triangulos
traseros segun la convencion de la especificacion (bit 15 = 0: delantero con area<0; bit 15 = 1: area>0)
donde algun vertice cae fuera de la ventana de render (768x672) o tiene `fIz <= 0`. Campos: `back`, `front`,
`back_off`, `back_behind`, rango de `fIz` y `fVz`, y `s0` para cruzar con `native draw #N`. Si el log no
trae ninguna linea `cnkc` en una escena donde desaparecen caras, la hipotesis queda descartada.
No cambia el dibujado.

