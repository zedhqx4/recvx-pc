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

### 0.9.327: `z_quant_local=1` (cuantizacion Z16 solo donde hace falta)

Problema: `z_quant=1` (desempate por orden de dibujo, como la GS) estabiliza las laminas coplanares (barrotes, puerta de las pantallas de
carga) pero deja puntos blancos en los bordes de piezas de doble cara (cubierta del submarino, lampara, pilar). `z_quant=0` quita los puntos
y hace parpadear esas laminas. Las pruebas con culling por giro (`cnk_backcull`), alejar caras traseras y profundidad exacta no resolvieron
ambos casos a la vez (ver rama `fix/jail-bars`): en las escenas registradas el 100 % de las tiras se dibuja en modo EasyMulti a doble cara,
sin bandera que distinga una lamina (lona del camion) de un volumen cerrado.

Opt-in `z_quant_local=1`: la base es profundidad exacta (`z_quant` se ignora) y solo se cuantiza a Z16 en los dibujos marcados con
`PcNativeDrawState.zq_force`:
- el modelo de la puerta de las pantallas de carga (`bhControlDoor`, `door.c`: contexto 1 alrededor de `njCnkEasyMultiDrawObject`);
- la sala `rm_0000` (celda con barrotes; `system.c`, contexto 2 al terminar de cargar la sala: stg 0, rom 0, rcase 0).

`pcRendererSetZQuantForce(context, on)` usa el mismo patron que `pcRendererSetIntegerZ` (marca global que `draw()` copia al estado). El uniform
`uZQuant` pasa de fijo a por dibujo. Con `z_quant_local=0` (defecto) nada cambia. Sin prueba en juego. Para otro sitio con laminas que parpadean
basta una llamada mas a `pcRendererSetZQuantForce`.


### 0.9.329: dos tarjetas de memoria (por defecto; `memory_cards=1` para una sola)

Cada tarjeta es una carpeta dentro de `saves/`: el puerto 0 es `saves/port0` (MEMORY CARD de la ranura 1) y el puerto 1 es
`saves/port1` (ranura 2). No se leen archivos MCR; son carpetas como hasta ahora. El juego usa siempre la ranura 0 de cada puerto
(`sceMcGetInfo(port, 0, ...)`), asi que el puerto elige la tarjeta.

- `memory_cards=2` (defecto desde 0.9.329): existe tambien el puerto 1 (`sceMcGetInfo` contesta "sin tarjeta" para cualquier otro puerto) y vuelve la pantalla
  original de eleccion de tarjeta en `ps2_LoadScreen.c` y `ps2_SaveScreen.c` (`SetStateLoadScreenSelectCard`, `SetDispLoadSelectMessage`,
  `CheckDispLoadMemoryCard` y sus equivalentes de guardado). El codigo original seguia ahi, solo estaba saltado por `pcAutoCard` y por
  `return;` sin condicion; ahora dependen de `pcMcCards()` (nuevo, en `pc_mc.c`).
- Migracion al primer arranque: las carpetas de partida antiguas (`saves/BASLUS-20184`, `BESLES-50000`, ... : empiezan por `B`, llevan `-`
  y miden de 8 a 63 caracteres) pasan a `saves/port0`. No se tocan otras carpetas (por ejemplo `backup`) y no hace nada si el destino
  ya existe, asi que se puede repetir sin riesgo. Se escribe en el log (`saves: ... moved to port0 (one-card layout)`).

Probado: `pc_mc.c` con un arnes en Linux (migracion, listado por puerto, crear/escribir en el puerto 1 sin tocar el 0, `..` rechazado,
segunda ejecucion sin mover nada). NO probado: las pantallas del juego con dos tarjetas (el codigo de `ps2_LoadScreen.c` y
`ps2_SaveScreen.c` no se puede compilar fuera de Windows), cuantas partidas admite cada tarjeta, ni los mensajes de `pc_text.c`
(reescribe los textos de tarjeta/ranura y puede necesitar revision con dos tarjetas).
- `memory_cards=1`: solo hay puerto 0 y las pantallas de cargar/guardar saltan la eleccion de tarjeta, como en 0.9.327 y antes.
- Cada tarjeta tiene 15 ranuras (`SAVEDATA-00`..`14`), como en la consola; 30 en total con las dos. Ampliar las ranuras por tarjeta se descarto.

### 0.9.330 - refactor: interfaz de backend grafico (rebanada 1: texturas)
- Sin cambios visibles ni claves nuevas. Se crea `pc/include/pc_gfx.h` y `pc/src/pc_gfx_gl.c` (backend OpenGL 3.3).
- `pcRendererLoadTextureRGBA`, `pcRendererUpdateTextureRGBA`, `pcRendererDeleteTexture`/borrados diferidos y
  `pcRendererConfigureTexture` llaman a `gfxTextureCreate/Update/Delete/Configure`; el codigo GL de esas operaciones se movio
  tal cual al backend. Plan completo y orden de rebanadas en `coord/PLAN_BACKENDS.md`.
- Verificado: sintaxis de `pc_renderer.c` y `pc_gfx_gl.c` (mismos 5 warnings previos, ninguno nuevo). NO probado: compilacion
  en Windows ni ejecucion; comparar capturas F8 antes/despues. Una diferencia menor: al actualizar una textura desconocida ya
  no se hace bind ni pixelstore antes de buscarla (no tiene efecto visible).

### 0.9.331 - refactor: backend grafico, rebanada 2 (targets de la escena)
- Sin cambios visibles ni claves nuevas. `create_targets()` y el borrado en `pcRendererShutdown()` ahora llaman a
  `gfxTargetsCreate/Destroy` (`pc_gfx.h`); el codigo GL (color RGBA16F/RGBA8, profundidad 24/float32, mascara de sombras que
  comparte la profundidad, comprobacion de framebuffer completo) se movio tal cual a `pc_gfx_gl.c`.
- El reintento con RGBA8 cuando la GPU no admite RGBA16F ahora vive en el backend y devuelve `color_buffer_bits` real al nucleo.
- Verificado: sintaxis de `pc_renderer.c` y `pc_gfx_gl.c`, mismos 5 avisos previos y ninguno nuevo. NO probado: compilacion
  en Windows ni ejecucion; comparar capturas F8 antes/despues, y probar un cambio de resolucion interna (`render=`) que
  recrea los targets.

### 0.9.332 - refactor: backend grafico, rebanada 3 (paquete de dibujo)
- Sin cambios visibles ni claves nuevas. `apply_state()` se divide en `build_packet()` (nucleo: decide destino, profundidad, mezcla,
  culling, scissor y uniformes) y `gfxDraw()` (backend: cache de estado GL, subida de uniformes, flujo circular de vertices, dibujo).
- Pasan al backend (`pc_gfx_gl.c`): los shaders GLSL del programa principal, su compilacion y enlace, los `u_*`, el VAO/VBO, la cache
  de estado (`GlShadow`) y la de uniformes. El nucleo ya no tiene `program`, `vertex_array`, `vertex_buffer` ni `stream_cursor`.
- `GsBlend`, la topologia y el vertice usan tipos del backend (`GfxBlendOp`, `GfxBlendFactor`, `GfxTopology`, `GfxVertex`). Sus valores
  numericos son los historicos de OpenGL a proposito, para que el log de la rafaga F8 imprima los mismos numeros que antes.
- El scissor llega al backend con origen arriba-izquierda y es el backend quien lo voltea (GL cuenta desde abajo).
- Duplicado temporal: `compile_shader` existe en el nucleo (lo usan la copia RTT, el desenfoque y la presentacion) y en el backend;
  desaparece del nucleo en las rebanadas 4 a 6.
- Verificado con `pc/tools/gfx_trace/run.sh`: trazas de llamadas GL identicas a `optimizacion` en 25 combinaciones (5 INI x 5 escenarios
  de fallo). Unico cambio observable: el orden de dos lineas de log de arranque (`z_float=...` y `gs_int_mod=...`) respecto a las
  llamadas GL de compilar shaders. NO probado: compilacion en Windows ni ejecucion real; comparar capturas F8 antes/despues.

### 0.9.333 - refactor: backend grafico, rebanada 4 (inicio de frame y limpiezas)
- Sin cambios visibles ni claves nuevas. `pcRendererBeginFrame`, `pcRendererClear`, `pcRendererShadowBegin/End` y la limpieza del
  rectangulo de la mascara en `shadow_compose_impl` llaman a `gfxFrameBegin`, `gfxClear`, `gfxClearRect` y `gfxTargetBind`.
  El codigo GL se movio tal cual a `pc_gfx_gl.c`. El color magenta de `RECVX_CLEAR_DEBUG` lo sigue eligiendo el nucleo.
- El rectangulo de `gfxClearRect` llega con origen arriba-izquierda y el backend lo voltea para GL.
- Verificado con `pc/tools/gfx_trace/run.sh`: trazas GL identicas a `optimizacion` en las 25 combinaciones. NO probado: Windows ni
  ejecucion real; comparar capturas F8 y activar sombras (hay sombras en varias salas) antes/despues.

### 0.9.334 - refactor: backend grafico, rebanada 5 (textura de render, copias y lectura)
- Sin cambios visibles ni claves nuevas. Pasan al backend (`pc_gfx_gl.c`): creacion y borrado de la textura de render, el blit
  escena->textura de render, la copia de rectangulos de pantalla a textura (fases `gfxCopyBegin/Clear/Blit/Alpha`), el programa
  y VAO de copia (`rtt_*`), el FBO de copia y la lectura de pixeles (`gfxReadPixels`, `gfxReadRect`, usadas por
  `pcRendererReadScreenRect` y el volcado de depuracion). Las marcas de timer GPU (`gpu_mark`) siguen en el nucleo.
- Diferencia minima: en la copia de rectangulos la busqueda de la textura ya conocida ocurre antes de generar un handle nuevo;
  un handle recien generado no puede coincidir con uno viejo, asi que no cambia el resultado.
- Se conserva a proposito una rareza previa: `gfxSceneRestore` pasa el scissor guardado sin voltearlo, igual que el codigo anterior.
  Es inocua porque el siguiente dibujo reescribe el estado.
- Verificado con `pc/tools/gfx_trace/run.sh` (ahora con mas INI y escenarios de fallo de framebuffer/enlace): trazas GL identicas a
  `optimizacion` en todas las combinaciones. Cobertura de `pc_gfx_gl.c` con el arnes: 98.4 % de las lineas; las que faltan son solo
  los logs de error de compilacion/enlace de shaders y el fallo de la mascara de sombra. NO probado: compilacion en Windows ni
  ejecucion real; comparar capturas F8 antes/despues en salas con textura de render, mapa e inventario.

### 0.9.335 - refactor: backend grafico, rebanada 6 (desenfoque y presentacion)
- Sin cambios visibles ni claves nuevas. Pasan al backend: el desenfoque de movimiento (programa, texturas de historia y FBOs;
  `gfxBlurApply`) y el pase final de presentacion (NTSC, dither Bayer, rango RGB, brillo/contraste/gamma; `gfxPresentBegin`,
  `gfxPresentPost`, `gfxPresentBlit`, `gfxPresentEnd`). El nucleo conserva la lectura del INI y decide cuando usar el pase de shader
  o el blit. Los shaders se movieron sin cambios y `compile_shader` ya solo existe en el backend.
- Correccion del arnes: `SDL_GL_GetCurrentWindow` devolvia NULL en `stubs.c`, asi que `pcRendererPresent` salia antes de dibujar y NINGUNA
  rebanada anterior habia ejercitado el desenfoque ni la presentacion. Ahora devuelve una ventana falsa. Se agregaron INI con
  `motion_blur`, NTSC, dither, rango RGB y brillo/contraste/gamma, y escenarios de fallo de enlace y de framebuffer del desenfoque.
  Con eso las rebanadas 1 a 6 se volvieron a comparar contra `optimizacion`: trazas GL identicas en las 170 combinaciones.
- Cobertura con el arnes: el codigo nuevo del backend se ejecuta salvo el fallo del framebuffer de desenfoque, que se cubre con
  `FAKE_FBO_AT=14`. NO probado: Windows ni ejecucion real; comparar capturas F8 y la ventana con `present_ntsc`, `present_dither`,
  `RGBRange`, brillo/contraste/gamma y, si lo usas, `motion_blur=1`.

### 0.9.336 - refactor: backend grafico, rebanada 7 (timers, driver y cierre): el nucleo ya no usa OpenGL
- Sin cambios visibles ni claves nuevas. Pasan al backend: las consultas de tiempo de GPU de `perf_log`/`profile_game`
  (`gfxTimerEnsureSlots/EnsureStamps/Begin/Stamp/End/Available/ElapsedMs/StampNs`; el anillo de frames, las categorias y las estadisticas
  siguen en el nucleo), las cadenas del driver de `pcRendererPerfInfo` (`gfxDriverStrings`), el enlace del target de escena para los
  overlays de `pcRendererPresent` (`gfxTargetBindViewport`) y la carga de las funciones del API (`gfxLoad`, con su mensaje fatal).
- `pc_renderer.c` ya no incluye `pc_gl.h`, no usa `GLuint` (ahora `unsigned int`) y no tiene ninguna llamada `gl*`. Compila con solo
  `pc_gfx.h`: asi un backend nuevo no necesita ningun encabezado de OpenGL.
- El arnes ahora tambien ejercita los timers (`FAKE_PERF=1`, `FAKE_PROFILE=1`) y `pcRendererPerfInfo`. Ignora el orden de `glGetString`,
  porque el codigo anterior las pedia como argumentos de un `snprintf` (orden sin definir en C) y el nuevo las pide en orden fijo.
  Resultado: trazas GL identicas a `optimizacion` en las 190 combinaciones. NO probado: Windows ni ejecucion real; comparar capturas y,
  con `perf_log=1`, que el log siga mostrando fabricante/renderer/version y los tiempos de GPU.

### 0.9.337 - build: el backend grafico vive en su carpeta y se elige al compilar
- Sin cambios en el juego. `pc_gl.c`, `pc_gfx_gl.c` y `pc_gl.h` pasaron a `pc/src/gfx/gl/`. `common.pc_sources(backend)` compila solo la carpeta del
  backend elegido y todos los archivos de `pc/src/gfx/` usan el `long` del host. `build.py --backend <nombre>` (por defecto `gl`, que conserva
  `recvx.exe` y `obj/`); otro backend generara `recvx_<nombre>.exe` con su propio directorio de objetos. Hoy solo existe `gl`; un nombre
  desconocido se rechaza con un mensaje.
- Verificado aqui: la lista de fuentes (31, igual que antes), los flags, que un backend desconocido falla, la sintaxis de los tres archivos movidos y
  el arnes `gfx_trace` (190 combinaciones iguales a `optimizacion`). NO probado: la compilacion con MSVC ni el CI de Windows.

### 0.9.338 - Linux: `build_linux.py` y correcciones para que gcc compile el juego en 32 bits
- Nuevo `pc/tools/build_linux.py` (contraparte de `build.py`): gcc/clang con `-m32`, `--check` (solo analizar), `--backend`, `--game-only`/`--pc-only`, `--link`.
  Resuelve dos cosas que MSVC hacia solo: (1) los `#include` con otra combinacion de mayusculas (carpeta de enlaces `build_pc/linux/ci_inc`, sin
  tapar nunca cabeceras del sistema como `<sys/types.h>`); (2) `pc_prefix.h` redefine `long` y `__attribute__` despues de las cabeceras de C, y las de
  intrinsecos SSE de gcc usan ambos, asi que se incluyen antes (`-include emmintrin.h ...`). Opciones que equivalen a las de MSVC: `-fwrapv`,
  `-fno-strict-aliasing`, `-fcommon`, `-msse2 -mfpmath=sse`, `-D_FORTIFY_SOURCE=0`.
- Cuatro fuentes que gcc rechazaba: `effect.c` (`bhDrawThunder`) y `dvci.c` (`dvci_wait`) pierden un `static` que contradecia su declaracion en el
  `.h`; `ps2_NaTextureFunction.c` declara `index()` solo fuera de gcc (no se usa); `ps2_texture.c` lee `palnum` con el cast como lvalue de MSVC
  (`*((int*)ap)++`) y con otra forma equivalente en gcc. SUPUESTO sin verificar: que MSVC avance `ap` `sizeof(int)` bytes con esa expresion; en MSVC el
  codigo no cambia (queda bajo `#ifdef _MSC_VER`).
- Dos cabeceras de PC: `sce_pc.h` renombra `u_long` en Linux (glibc ya la define con el `long` del host) y `pc_gl.h` no vuelve a definir
  `GLsizeiptr`/`GLintptr` si SDL ya lo hizo (en Windows SDL las define con `long`, que tiene el mismo tamano que `ptrdiff_t`).
- Resultado con gcc 13 `-m32 -O2`: 220 de 225 archivos compilan; los otros 5 son los que usan la API de Windows (ver `coord/PLAN_LINUX_Y_BACKENDS.md`). No se
  enlazo ni se ejecuto nada. NO probado: que MSVC siga compilando igual (`sce_pc.h`, `pc_gl.h` y las 4 fuentes); hace falta correr el CI de Windows.


### 0.9.339 - Linux B3: capa de compatibilidad con la CRT de Windows
- Nuevo `pc/include/pc_compat.h` (solo fuera de Windows): `_stricmp`, `_strnicmp`, `_stat64`, `_access`, `_mkdir`, `_S_IFDIR` y `_findfirst/_findnext/_findclose` sobre POSIX (opendir/readdir, comodines `*` y `?` sin distinguir mayusculas).
- `pc_prefix.h` lo incluye solo si no es `_WIN32`; `pc_mc.c` y `pc_platform.c` protegen `<direct.h>`/`<io.h>` con `#ifdef _WIN32`.
- `build_linux.py`: `-D_FILE_OFFSET_BITS=64`.
- Resultado con gcc -m32: 223 de 225 archivos compilan (antes 220). Faltan `pc_os_win32.c` y `pc_overlay.c` (B2 y B4). No se ha enlazado ni ejecutado nada en Linux.
- Sin verificar: la compilacion con MSVC de estos cambios (las rutas de Windows no cambian, pero no se ha compilado).

### 0.9.340 - Linux B2: capa de sistema POSIX (`pc_os_posix.c`)
- Nuevo `pc/src/pc_os_posix.c`: implementa `pc_os.h` fuera de Windows. Fibras con `ucontext` (pila por `mmap`, el puntero viaja en dos mitades de 32 bits para que sirva tambien en 64 bits), tiempo monotonico con `clock_gettime`, `pcOsSleep` con espera gruesa mas giro final igual que en Windows, `pcOsStartupLog` a `recvx_startup.log`, `pcOsProcMem` con `getrusage`.
- Sin implementar todavia (no hacen nada o devuelven "desconocido"): manejador de fallos con trazas, watchdog de cuelgues, muestreador de esperas, fuente real de vblank (el juego usa el temporizador de 59.94 Hz), icono de ventana.
- `pc_os_win32.c` queda envuelto en `#ifdef _WIN32`; cada archivo esta vacio en el otro sistema. El codigo de Windows no cambio.
- Comprobado aqui: 225 de 226 archivos compilan con gcc -m32 (falta `pc_overlay.c`, B4). Un programa de prueba -m32 que usa solo este archivo cambia entre dos fibras en el orden esperado, duerme 10 ms en 10.00 ms y lee memoria. No se ha enlazado el juego ni corrido en Linux.
- Sin verificar: la compilacion con MSVC de `pc_os_win32.c` envuelto.

### 0.9.341 - Linux: `sce_pc.h` autocontenido y errores del compilador agrupados
- Primera compilacion en Arch (gcc, `python3 pc/tools/build_linux.py --backend gl --cc gcc -j 4`): fallaron los 226 archivos con los mismos tres errores en `pc/include/sce_pc.h`
  (`uint64_t` / `int64_t` desconocidos, lineas 11, 17 y 53). En la maquina de desarrollo (gcc 13, Ubuntu) la misma rama compila 225 de 226 (solo `pc_overlay.c`, pendiente B4), asi que no pude reproducirlo.
- `sce_pc.h` ahora incluye `<stdint.h>`: un encabezado no debe depender de que otro se haya incluido antes. Si el fallo era ese, queda arreglado.
- `build_linux.py` ahora ejecuta gcc con `LC_ALL=C` (mensajes en ingles aunque el sistema este en espanol), imprime la version del compilador, muestra la cadena de `#include` que llevo al primer error y agrupa los
  archivos que fallan con el mismo primer error (226 bloques iguales pasan a ser uno), para que el siguiente log diga quien incluye `sce_pc.h` antes de `stdint.h` si el problema sigue.


### 0.9.341 - SDL_GPU fase 1: ventana, dispositivo y swapchain (Vulkan / Direct3D 12)
- `pc_gfx.h` gana la parte de ventana y presentacion: `gfxWindowFlags`, `gfxWindowPrepare`, `gfxContextCreate`, `gfxSwap`, `gfxWindow`, `gfxApiName`. El codigo de contexto OpenGL, vsync y `SDL_GL_SwapWindow` que estaba en `pc_platform.c` y `SDL_GL_GetCurrentWindow` del nucleo pasaron al backend GL, con el mismo comportamiento y los mismos mensajes.
- Nuevo backend `pc/src/gfx/sdlgpu/pc_gfx_sdlgpu.c`: crea el dispositivo SDL_GPU (SPIR-V, DXIL, DXBC), reclama la ventana, elige vsync o inmediato y presenta con un color de prueba que pulsa lentamente. Todo lo demas son funciones que devuelven exito sin dibujar y dejan en el log una linea la primera vez que se llaman. El juego arranca y corre, pero la ventana solo muestra ese color.
- INI propios del backend: `gpu_driver=vulkan|direct3d12|metal` fuerza el driver, `gpu_debug=1` activa las capas de validacion.
- Compilar: `python pc/tools/build.py --backend sdlgpu` genera `recvx_sdlgpu.exe`; `build.ps1 -Backend sdlgpu` hace lo mismo con el SDL3 propio. El workflow "Build recvx-pc for Windows" (build-windows.yml) gana la opcion manual `backend` (gl por defecto, sdlgpu). El boton "Run workflow" solo existe para los workflows que estan en la rama por defecto (pc-port), que hoy son este y el informe de progreso; el "compile only" no esta ahi, por eso no sirve. Con sdlgpu se omiten el smoke test y la verificacion de recvx.exe (el runner no tiene GPU). El smoke test de OpenGL busca ahora "graphics context created".
- Comprobado aqui: el arnes de llamadas GL da lo mismo que `origin/optimizacion` en todas las combinaciones tras mover el codigo; el backend nuevo pasa la comprobacion de sintaxis con gcc -m32. No se ha compilado con MSVC ni ejecutado: queda por ver si SDL_GPU funciona en un proceso de 32 bits y si el driver trae Vulkan de 32 bits.

### 0.9.342 - SDL_GPU fase 1: resultado de la primera prueba y ajustes
- Primera prueba (GTX 1050 Ti, Windows, exe de 32 bits): SDL eligio `direct3d12`, reconocio la tarjeta (driver 32.0.15.8266), creo el swapchain (1280x960) y el juego arranco y corrio con las funciones vacias. Queda comprobado que SDL_GPU funciona en un proceso x86 de 32 bits con D3D12. Vulkan no se probo (SDL eligio D3D12 por defecto): falta `gpu_driver=vulkan`.
- Crear el dispositivo D3D12 tardo unos 3 s al arrancar.
- El color de prueba pulsaba con una amplitud demasiado pequena (verde 0.10 a 0.20): no se notaba. Ahora varia por reloj de pared entre 0.05 y 0.60 cada 4 s, y el log dice cada 600 cuadros cuantos se han presentado.
- El mensaje del nucleo "OpenGL 3.3 initialized" usa ahora `gfxApiName()`; con OpenGL el texto es identico (el arnes lo confirma).

### 0.9.343 - SDL_GPU rebanada 1: texturas, objetivos de la escena, limpiezas y copia final
- Tabla de objetos (texturas y "objetivos", que son un par color+profundidad) con identificadores de 1 en adelante.
- `gfxTextureCreate/Update/Delete/Configure`: texturas RGBA8 subidas con un buffer de transferencia por la lista de comandos del cuadro (sin reserva de memoria compartida todavia: una por subida).
- `gfxTargetsCreate/Destroy`: color RGBA16F con reintento a RGBA8 (avisa al nucleo con `*color_bits`), mascara RGBA8 y profundidad D24 o D32F segun `z_float` y lo que ofrezca la GPU (la mascara comparte la profundidad). Se anota en el log el formato elegido.
- `gfxFrameBegin`, `gfxClear`: pasadas que solo limpian. `gfxClearRect` sigue como stub (necesita scissor, llega con el dibujo).
- Copia final: `gfxPresentBegin` limpia la ventana al gris del nucleo y `gfxPresentBlit` copia el color de la escena con filtro lineal, pasando del origen abajo-izquierda de OpenGL al arriba-izquierda del swapchain. `gfxPresentPost` sigue diciendo "no disponible" (el post-proceso es otra rebanada), asi que el nucleo usa esa copia.
- `gfxSwap` ahora solo cierra y envia el cuadro; el color de prueba pulsante aparece solo si el nucleo no presento nada. Nuevo INI `gpu_selftest=1`: limpia la escena con ese color pulsante en lugar del color del juego, para comprobar que la escena llega a la ventana.
- Comprobado aqui: sintaxis con gcc -m32 sin avisos. Sin compilar con MSVC ni ejecutar. Sin verificar: la orientacion vertical de la escena (hasta que haya dibujo no se puede ver) y que `SDL_BlitGPUTexture` acepte RGBA16F hacia el swapchain en D3D12 y Vulkan.

### 0.9.344 - SDL_GPU rebanada 2: el camino de dibujo (solo Vulkan)
- Shaders portados a GLSL 450 en `pc/src/gfx/sdlgpu/shaders/main.vert` y `main.frag`. Mismas cuentas que el shader de OpenGL; solo cambia lo que las dos APIs
  hacen distinto: la profundidad de clip va de [0,w] (no de [-w,w]), asi que cada `gl_Position.z` es el valor de OpenGL reescrito como `(z+w)/2` (modo 3:
  `depth*w`, modo 4 y 1: `depth`, modo 2: `z*w`, modo 0: `k*(z-near)`); `gl_PointSize = 1` para listas de puntos. La profundidad que llega al buffer es el
  mismo numero que guardaba OpenGL, de modo que `gl_FragDepth` y `z_quant` hacen lo mismo. Las uniformes van en dos bloques std140 hechos solo de
  `vec4`/`ivec4` (80 y 112 bytes, comprobados en compilacion), en los grupos 1 (vertices) y 3 (fragmentos) que SDL_GPU exige para SPIR-V; la textura es el grupo 2.
- `pc/tools/shaders/build_shaders.py` compila con `glslangValidator`, valida con `spirv-val` y escribe `pc/src/gfx/sdlgpu/shaders_spirv.c` (arreglos de bytes,
  SE SUBE al repositorio: el CI de Windows no necesita compilador de shaders). `--check` solo valida. Tras tocar un `.vert`/`.frag`: correr el script y subir los dos.
- `gfxDraw` no toca la GPU: copia los vertices a un arreglo de CPU y el paquete a una cola. `flush_draws()` sube TODOS los vertices en una sola pasada de copia
  (se agregan tras lo ya escrito en el cuadro; el buffer crece si hace falta; el primer envio del cuadro usa `cycle`) y repite la cola en pasadas de render, una por
  cada tramo con el mismo objetivo. Motivo: una pasada de copia no puede ir dentro de una de render, y subir por dibujo habria obligado a cerrarla en cada uno.
  Se vacia antes de todo lo que debe ir despues de lo encolado (limpiezas, copia final, `gfxSwap`, inicio de cuadro) y antes de lo que cambia un objeto que la cola
  pueda usar (`gfxTextureUpdate/Delete`, `gfxTargetsDestroy`, `gfxRenderTextureDestroy`). El muestreador (filtro y clamp) se copia en el comando al encolarlo, asi un
  `gfxTextureConfigure` posterior no cambia un dibujo anterior (en OpenGL tampoco lo hacia).
- Pipelines: se crean al primer uso y se guardan (hasta 512) con la clave formato de color, formato de profundidad, topologia, culling, prueba y escritura de
  profundidad, mezcla (premultiplicada u operacion + factores). Detalles que en OpenGL eran implicitos: la profundidad solo se escribe con la prueba activa
  (OpenGL nunca escribe sin prueba; Vulkan si); el factor `CONSTANT_ALPHA` del GS pasa a `CONSTANT_COLOR` con las cuatro constantes iguales a `blend_fix` (SDL_GPU solo
  tiene constante de color), lo que da el mismo factor (fix,fix,fix) en RGB; el alfa se escribe de la fuente (ONE, ZERO) como antes. Prueba de profundidad:
  mayor-o-igual con `z_float`, menor-o-igual si no.
- Viewport y scissor se mandan solo si cambian; SDL_GPU cuenta desde ARRIBA a la izquierda como el paquete, asi que no hay la inversion que hacia OpenGL.
  Textura, muestreador, uniformes y pipeline tambien se repiten solo al cambiar. Un dibujo sin textura deja enlazada la anterior (o una blanca de 1x1 si no hay ninguna).
- `gfxClearRect` (mascara de sombras): un cuadrilatero sin mezcla ni profundidad con el color de limpieza como color de vertice, por el mismo camino (espacio de pantalla 1).
- Con un driver sin SPIR-V (Direct3D 12) `gfxDrawInit` avisa y los dibujos se descartan, como en la fase 1; sus shaders tienen su propia rebanada.
- La linea periodica ahora dice dibujos, vertices y pasadas del ultimo cuadro, variantes de pipeline y capacidad del buffer. Los INI nuevos no existen: se usa `gpu_driver=vulkan`.
- Comprobado aqui: ambos shaders compilan y validan (`glslangValidator`, `spirv-val`); sintaxis del backend con gcc -m32 sin avisos con `-Wall -Wextra`. NO compilado con MSVC, NO ejecutado: nunca se ha visto un cuadro dibujado por este backend. Sin verificar y a mirar con F8 contra OpenGL:
  orientacion vertical, sentido de las caras (`cull_back`: se asumio antihorario como OpenGL), mezcla de factor constante, y que Vulkan acepte un filtro de 16 bits en el color.
- Sigue sin hacer: texturas de render, copias de la pantalla, lectura de pixeles (F8), pase de presentacion (NTSC, brillo, dither), desenfoque, y los shaders de Direct3D 12.

### 0.9.345 - SDL_GPU: la sombra salia reflejada en vertical
- Primera prueba real del camino de dibujo (0.9.344, Vulkan, GTX 1050 Ti): dibuja la escena completa, sin errores en el log, 16-24 variantes de pipeline, buffer de
  vertices de 65536 (suficiente), 5-9 pasadas por cuadro y 58-420 dibujos. Fallos vistos: la sombra, la pantalla de agua en blanco (copias de pantalla, rebanada 3) y las rafagas F8
  en negro (lectura de pixeles, rebanada 3): estos dos ultimos son stubs conocidos.
- Causa de la sombra: `shadow_compose_impl` vuelve a dibujar la mascara como textura y calculaba `v = alto - y` porque OpenGL guarda las filas de la textura de un FBO de
  abajo arriba. En SDL_GPU esa textura es como cualquier otra (fila 0 arriba), asi que la mascara se leia reflejada respecto al centro de la pantalla: la sombra se movia en sentido
  contrario a la geometria.
- Arreglo: `gfxTargetTexturesFlipped()` en `pc_gfx.h` (GL devuelve 1, SDL_GPU 0) y el nucleo pregunta en vez de suponer: `v = flipped ? alto - y : y`. Con OpenGL el resultado es
  identico (el arnes `gfx_trace` sigue dando "TODO IGUAL contra origin/optimizacion"). Es el unico sitio del nucleo que muestrea un objetivo como textura; las texturas de render y
  las copias (rebanada 3) vuelven a plantear lo mismo y se resolveran dentro del backend.
- Sin verificar: el sentido de las caras (`cull_back`): en esta escena ningun pipeline lo uso (todos `cull 0`), asi que el log no lo prueba.

### 0.9.346 - SDL_GPU rebanada 3: textura de render, copias de pantalla y lectura de pixeles
- Convenio de filas. El nucleo sigue hablando como OpenGL: la ESCENA cuenta y desde ABAJO; las texturas (de render y copias persistentes) se direccionan por fila de
  memoria, fila 0 primero. En SDL_GPU todo, objetivos incluidos, tiene la fila 0 arriba: una y de la escena pasa a `alto - y`; una fila de textura no cambia. Un rectangulo
  dado como dos esquinas puede ir "invertido" (asi pide el nucleo un espejo); el espejo se recalcula con los dos rectangulos (`blit_rects`: si el producto de los sentidos de
  origen y destino es negativo, `flip_mode` de SDL), y las esquinas se recortan como hace `glBlitFramebuffer` (el otro rango se recorta en proporcion). Asi el contenido en memoria de la
  textura destino es el mismo que dejaba OpenGL y las UV del juego siguen valiendo.
- `gfxRenderTextureCreate/Destroy/Blit`: textura RGBA8 con uso muestreo + color, objetivo sin profundidad, limpia a negro transparente. `gfxSceneRestore` queda vacia (no hay "objetivo actual").
- `gfxCopyBegin/Clear/Blit/Alpha`: asigna o reasigna el destino (si venia de una subida normal, sin uso de color, se rehace), limpia a negro opaco, copia cada franja con `SDL_BlitGPUTexture`
  (equivale al blit de GL y a su shader de copia, que usaba el mismo mapeo) y pone alfa = 1 con un cuadrilatero que escribe solo el canal alfa. Para eso los objetivos pueden no tener profundidad
  (clave de pipeline con formato de profundidad 0) y la clave gana `alpha_only` (mascara de color solo A).
- Lectura de pixeles (`gfxReadPixels` para la rafaga F8, `gfxReadRect` para las capturas de 512x512 que usa el juego): se convierte a RGBA8 con un blit, se descarga con un buffer de transferencia
  y el cuadro se envia antes de tiempo y se espera con una valla (glReadPixels tambien detenia la GPU). Solo es posible mientras no se haya pedido la imagen de la ventana en ese cuadro; el nucleo
  lee antes de presentar. Si no, devuelve negro y lo avisa una vez.
- Con esto deberian dejar de verse en blanco la pantalla del agua y las copias, y las rafagas F8 deberian guardar imagen.
- Comprobado aqui: sintaxis con gcc -m32 y -Wall -Wextra sin avisos. NO compilado con MSVC, NO ejecutado. A mirar: espejos verticales/horizontales (la logica del `flip` esta razonada, no probada), que
  las franjas copiadas no tengan una fila de diferencia (redondeo en los bordes), y el coste de la lectura (detiene la GPU, como en OpenGL).


### 0.9.347 - SDL_GPU, rebanada 4: pase final (NTSC, brillo/contraste/gamma, dither) y desenfoque de movimiento
- Tres shaders GLSL 450 nuevos en `pc/src/gfx/sdlgpu/shaders/`, compilados a SPIR-V por `pc/tools/shaders/build_shaders.py` (que tambien se ocupa del `shaders_spirv.c` generado):
  `fullscreen.vert` (triangulo de pantalla completa desde `gl_VertexIndex`, sin buffer de vertices), `post.frag` y `blur.frag`. La cuenta es la misma, linea por linea, que la de los
  shaders de OpenGL; solo cambia lo que impone la API.
- `post.frag`: la textura de la escena tiene la fila 0 arriba y `gl_FragCoord.y` cuenta desde arriba, asi que la coordenada de origen se da desde la parte alta de la ventana. La matriz de
  Bayer se indexa con `y` contada desde ABAJO (`alto de ventana - 1 - y`) para que el patron del dither sea el que dibujaba OpenGL.
- `gfxPresentPost`: una pasada de render sobre la imagen de la ventana (carga lo que dejo `gfxPresentBegin`), viewport en el rectangulo de la imagen, un solo uniforme de 64 bytes
  (origen y tamano, dither/NTSC/brillo/contraste, gamma y alto de ventana, modo de rango RGB). Si falta el SPIR-V (Direct3D 12) o algo no se puede crear, devuelve 0 y el nucleo usa la copia
  lineal, como antes.
- `gfxBlurApply`: dos imagenes RGBA8 de historia (se rehacen si cambia el tamano de la escena, y entonces el historial deja de ser valido), una se lee mientras la otra se escribe y luego
  se intercambian. Devuelve un objetivo sobre la imagen escrita, que es lo que presenta el nucleo. Si no se puede, devuelve la escena sin desenfoque.
- `make_shader` ahora recibe el numero de buffers de uniformes (el vertex shader de pantalla completa no tiene).
- Comprobado aqui: los cinco shaders validan con glslangValidator y spirv-val; sintaxis con gcc -m32 y -Wall -Wextra sin avisos; el arnes de regresion de OpenGL da "TODO IGUAL contra origin/optimizacion".
  NO compilado con MSVC, NO ejecutado. A mirar con `backend=sdlgpu` y `gpu_driver=vulkan`: NTSC, rango RGB, brillo/contraste/gamma y dither contra OpenGL (sobre todo el patron del dither y que
  la imagen no salga volteada), y el desenfoque de movimiento (`motion_blur=1`): sin fantasmas al cambiar de camara.

### 0.9.348 - SDL_GPU, rebanada 5: shaders de Direct3D 12 (HLSL compilado al arrancar)
- El driver D3D12 de SDL_GPU no acepta SPIR-V (solo DXBC o DXIL), asi que hasta ahora ahi no se dibujaba nada. Ahora `build_shaders.py` traduce los mismos SPIR-V a HLSL (shader model 5.1) con SPIRV-Cross y
  escribe `pc/src/gfx/sdlgpu/shaders_hlsl.c` (texto en arrays de bytes, se COMMITEA igual que `shaders_spirv.c`). Los espacios de registro que SDL_GPU pide para D3D12 (UBO de vertices en `space1`,
  muestreadores de fragmentos en `space2`, UBO de fragmentos en `space3`) salen solos de los descriptor sets de los shaders. Sin `spirv-cross` el script solo reescribe el SPIR-V y avisa.
- En ejecucion, con D3D12, `gfxDrawInit` elige DXBC y `make_shader_src` compila el HLSL con `D3DCompile` de `d3dcompiler_47.dll` (se carga con `SDL_LoadObject`; Windows 10 la trae). Asi ni la compilacion ni el CI
  necesitan `fxc`. Perfiles `vs_5_1`/`ps_5_1`, punto de entrada `main`, optimizacion nivel 3. Los errores de compilacion se escriben en el log. Si el HLSL no compila, el backend sigue vivo con los dibujos
  desactivados, como antes de esta rebanada.
- Solo Windows (la rutina esta bajo `_WIN32`; en otros sistemas D3D12 no existe).
- Comprobado aqui: los cinco shaders se traducen sin errores, `shaders_hlsl.c` compila, sintaxis con gcc -m32 y -Wall -Wextra sin avisos (tambien el bloque de Windows, en una copia de prueba), y el arnes de
  regresion de OpenGL da "TODO IGUAL". NO compilado con MSVC, NO ejecutado y no pude pasar el HLSL por `fxc` ni por D3D12. Puede fallar la compilacion del HLSL o el enlace entre etapas; el log lo dira.
  A mirar con `gpu_driver=direct3d12`: la linea `draw path ready (HLSL compiled to DXBC ...)`, algun `D3DCompile failed`, y luego la escena, la sombra, el pase final y el desenfoque contra Vulkan.

### 0.9.349 - SDL_GPU / Direct3D 12: diagnostico del pase final (el pipeline de post fue rechazado)
- Primera prueba real en D3D12 (GTX 1050 Ti, `gpu_driver=direct3d12`): el HLSL compila a DXBC, la ruta de dibujo funciona (16 pipelines, hasta 355 dibujos y 5 pasadas por cuadro, texturas, sombra, copias),
  pero el pipeline del pase final fue rechazado: `Could not create graphics pipeline state ... 0x80070057` (E_INVALIDARG). Por eso no se aplicaban NTSC, rango RGB, brillo/contraste/gamma ni dither (todos
  son el mismo pase): el nucleo cae a la copia lineal. En Vulkan funciona; no hace falta otra rebanada, es un solo fallo.
- No encontre la causa leyendo el codigo de SDL (las conversiones de estado con ceros son validas, el formato del swapchain es B8G8R8A8_UNORM). Lo que distingue a este pipeline de los que si se crean: sin vertex
  buffer (el triangulo sale de SV_VertexID), `enable_depth_clip` apagado, campos de profundidad/stencil en cero, y shaders propios (`fullscreen.vert`, `post.frag`).
- Este cambio no arregla nada por si mismo, hace que el log lo diga: `fs_pipeline()` prueba la descripcion normal y tres variantes (bit 1 depth clip, bit 2 profundidad/stencil rellenos, bit 4 vertex buffer
  que el shader no lee) y registra cada rechazo con el mensaje del driver; si alguna funciona se usa y se anota cual. Si ninguna funciona, crea tambien el pipeline del desenfoque (mismo vertex shader) y
  anota si funciona, que separa "culpa de post.frag" de "culpa del vertex shader o de la descripcion". Nota: si hiciera falta la variante 7, habria que enlazar un vertex buffer al dibujar.
- Comprobado aqui: sintaxis gcc -m32 sin avisos y arnes de OpenGL "TODO IGUAL". No ejecutado en D3D12.

### 0.9.350 - SDL_GPU / Direct3D 12: el pase final ya no lee SV_Position
- El log de 0.9.349 en D3D12 lo aclaro: las cuatro variantes del pipeline de post fueron rechazadas con E_INVALIDARG, pero el pipeline del desenfoque (mismo vertex shader, mismo tipo de pipeline) SE CREA.
  Entonces la culpa es de `post.frag`, no de la descripcion del pipeline ni del vertex shader.
- Lo que distingue a `post.frag` de `blur.frag`: su unica entrada era `SV_Position` (de `gl_FragCoord`), mientras el vertex shader escribe `TEXCOORD0` y `SV_Position`; `blur.frag` lee solo `TEXCOORD0`.
  Mi hipotesis es que D3D12 no acepta esa union (un pixel shader que lee solo SV_Position junto a un vertex shader con una salida mas). No esta comprobado.
- Cambio: `post.frag` ahora lee solo `vUv` (la misma `TEXCOORD0` que escribe `fullscreen.vert`). La coordenada de la textura es `vUv` (0..1 por el viewport) y el pixel de ventana para el dither se reconstruye
  como `floor(origen + vUv * tamano)`, con la fila contada desde arriba y luego invertida como antes, asi que el patron Bayer es el mismo. En Vulkan el resultado debe ser identico; hay que mirarlo igualmente.
- Comprobado aqui: el HLSL generado ya solo tiene `float2 vUv : TEXCOORD0` como entrada. Sintaxis sin avisos. No ejecutado ni en Vulkan ni en D3D12.

### 0.9.351 - SDL_GPU: temporizadores de GPU y `cull_back` (cierre de pendientes)
- Temporizadores de GPU: NO son posibles con SDL_GPU 3.4.18. Su API tiene vallas (`SDL_QueryGPUFence`) pero ninguna consulta de marcas de tiempo, asi que no hay de donde leer tiempo de GPU. Una aproximacion con vallas
  dependeria de cuando la CPU las lee (una vez por cuadro, ~33 ms de resolucion) y no valdria nada, asi que no se hizo. `gfxTimerAvailable` sigue devolviendo 0 y el nucleo no registra tiempos de GPU. Cambio:
  con el perfilado activado (`profile_game` / `perf_log`) el backend lo dice una vez en el log para que las columnas de GPU vacias no confundan. Para tiempos de GPU, usar el backend OpenGL. Los otros backends no cambian.
- `cull_back`: en esta rama el juego nunca lo activa (`ps2_dummy.c` pone `cull_backfaces = 0`; solo el arnes de OpenGL lo prueba con `s.cull_backfaces = i == 4`). Los experimentos de backface culling estan en otras ramas
  (`fix/jail-bars`, `experiment/backface-culling`) y no se han fusionado. Sentido de las caras: el backend GL nunca llama a `glFrontFace` (antihorario por defecto) y el de SDL_GPU usa `COUNTER_CLOCKWISE`; en el codigo de
  SDL la vista de Vulkan se voltea "for consistency with other backends", asi que la NDC es y-arriba y antihorario significa lo mismo que en GL; D3D12 mapea a `FrontCounterClockwise = TRUE`. Es una comprobacion
  por lectura del codigo, no con una imagen: si algun dia se activa el culling, mirar una captura.

### 0.9.352 - `linux/build-32` se empareja con `optimizacion`
- La rama de Linux llevaba solo 4 commits propios (629 lineas: `build_linux.py`, `pc_compat.h`, `pc_os_posix.c`,
  unas lineas en 12 fuentes) y 18 commits de retraso. No aporta nada que justifique una rama aparte, asi que se
  fusiona `optimizacion` en ella. Solo chocaron `version.h` y este registro.
- Los numeros 0.9.338 a 0.9.341 de las entradas de Linux se usaron en paralelo con los de SDL_GPU, por eso
  "0.9.341" aparece dos veces arriba. Se dejan tal cual porque ya estan citados en commits y mensajes.
- Sin cambios de codigo en esta version: solo la fusion. Verificado aqui: `build_linux.py --check`
  (ver el resultado en el mensaje del commit). NO probado: ni MSVC, ni el enlazado ni la ejecucion en Linux.

### 0.9.353 - Revision de `linux/build-32`: arreglos para Windows y limpieza
- Contexto: despues de la fusion de la 0.9.352 la rama recibio 53 commits sin entrada en este registro. Resumen de lo que hacen:
  Makefile nativo en lugar de `build_linux.py` (`make BACKEND=gl|sdlgpu`, `make check`; usa pkg-config y las rutas multilib de
  Arch/Debian/Ubuntu), `pc_overlay_posix.c` (el aviso y el numero de build con una fuente de mapa de bits, paso B4), CI de Linux
  i386 que empaqueta SDL3, y arreglos de arranque en Linux: nombres de archivos AFS y del disco en buffers escribibles
  (`sdfunc.c`, `gdFsInit`), comprobaciones de limites en `gdFsInit`/`InitGdSystem`/`MountSoundAfs`/`njUserInit`, audio como
  subsistema opcional de SDL (`pc_audio.c`), `StartThread` devuelve -1 si no se crea la fibra, y `fseeki64`/`strdup` de MSVC.
- Errores encontrados y corregidos:
  - **Windows no enlazaba**: al quitar las trazas temporales se borraron de `pc_os_win32.c` tambien `pcOsOpenConsole`,
    `pcOsLaunch` y `pcOsSetWindowIcon`, que `pc_platform.c` sigue llamando (consola de log, relanzar recvx y icono de la
    ventana). Restauradas tal cual estaban; el archivo ahora solo difiere del de la 0.9.352 en la funcion `pcOsStartupLog`.
  - **Windows**: `strcasecmp` (la usa `libadxe/dvci_sub.c`) se borro de `pc_sce_misc.c` para todos los sistemas; en MSVC no
    existe. Vuelve a definirse solo con `_WIN32` (en Linux la da glibc y definirla de nuevo se llamaria a si misma).
  - Makefile: `CC ?= gcc` nunca tenia efecto porque make ya define `CC=cc`; ahora solo se sustituye el valor por defecto.
  - `pc_os_posix.c` redefinia `_GNU_SOURCE`, que el Makefile ya pasa con `-D`.
  - Formato: sangria perdida en `pc_kernel.c`, lineas en blanco con espacios en `pc_cdvd.c` y tres comentarios que apuntaban
    a trazas ya borradas (`ps2_sg_gd.c`, `sbinit.c`, `ps2_NaSystem.c`). `common.py` (lista de archivos con `long` nativo, usada
    por MSVC) vuelve a ser el mismo conjunto que `PC_NATIVE_LONG_SOURCES` del Makefile.
- Revisado y sin cambios: `pc_overlay_posix.c` (limites correctos), `pc_audio.c` (todas las funciones comprueban
  `audio_stream == NULL`), los cambios del juego en `gdlib.c`, `sdfunc.c`, `ps2_sg_gd.c`, `main.c`, `njloop.c`, y la prueba de
  arranque de Windows (solo corre con OpenGL, que es el unico backend que escribe `OpenGL 3.3 initialized`).
- DECISION PENDIENTE: se elimino por completo `pcOsStartupLog` y con el `recvx-startup.log` de Windows, que existia desde
  la 3eee5d1 (no era solo temporal) y servia para fallos antes de que arranque el registro normal. La prueba de CI ahora usa
  `recvx.log` con `log=1`. Si se quiere volver, esta en el historial.
- Tambien hay cambios solo de espacios en fuentes decompiladas (`adx_tlk.c`, `adx_mps2.c`, `sdfunc.c`) que ensucian la
  comparacion con el original; no son errores y no se tocaron.
- Verificado aqui: `make check` con GL (227 objetos) y SDL_GPU (228), 0 errores; cada funcion de `pc_os.h` esta definida en
  `pc_os_win32.c` y en `pc_os_posix.c`. NO probado: la compilacion con MSVC, el enlazado, ni la ejecucion en Linux o Windows.

### 0.9.354 - Tres comportamientos indefinidos en la geometria y las animaciones (gcc los resuelve distinto que MSVC)
- Sintoma en Linux (GL y SDL_GPU): triangulos que se van a negro, animaciones rotas y caida fuerte de velocidad. Como pasa con los
  dos backends y el trabajo de Linux no toco ningun archivo de render, geometria ni animacion, se busco en el codigo del juego
  compilado con gcc -O2 (`-Wsequence-point`, `-Warray-bounds`, `-Wmaybe-uninitialized`...; 523 avisos en total, estos son los de
  geometria). Tres defectos reales de C. Los tres estan tambien en el codigo de Windows, donde el resultado depende de como
  evalue MSVC (no se pudo comprobar aqui):
  - `Motion.c` (3 sitios: `SetMtnNormalHokan`, `SetMtnFastHokan`, `SetMtnSlowHokan`): `*srcP = 32768 + *srcP++;` cambia y lee
    `srcP` sin punto de secuencia. Compilado con gcc (-O0 y -O2, comprobado con un ejecutable) deja `{10, -10, 32798}` en vez de
    `{32778, 32748, 32798}`: no convierte x, deja basura en y. Es el cambio (x, y, z) a (x+180, 180-y, z+180), la misma rotacion
    con otra terna de Euler, que se usa al interpolar angulos. Reescrito con indices explicitos (`srcP[0..2]`).
  - `ps2_NaGraphics3D.c` `Ps2SetPlane`: `*(long128*)p->pos = *(long128*)&v0;` copia 16 bytes de la PILA (la direccion del parametro,
    no el vector). `pos` es la posicion del ojo `(0, 0, -dist, 1)` y se usa al recortar contra los planos de la camara
    (`Calc_Intersection2`, `Across_Plane`). En MSVC la pila tenia bits de punteros (casi 0); en gcc depende de como reparta la
    pila. Ahora copia `v0`.
  - `njplus.c`: `np.mxp[128][1]` y `[2]` estan una fila despues del final de `mxp[128][10]`, justo sobre los campos `buff2` y `bp2`
    (comprobado con `_Static_assert`: desplazamientos 0x2218 y 0x221C). Acceso indefinido: gcc puede tratarlos como objetos
    distintos. Ahora usa `np.buff2` y `np.bp2`, que ademas siguen valiendo cuando cambie el tamano de los punteros (64 bits).
- Quedan sin tocar 3 avisos inofensivos de `x[0] = x[0] = x[0] = 0` en `Motion.c` (mismo valor en las tres asignaciones).
- NO verificado visualmente: no se puede ejecutar el juego aqui. Los tres arreglos son correctos como C y coinciden con lo que el
  codigo pretende, pero que expliquen TODO el sintoma en Linux hay que confirmarlo con una prueba. Tambien cambian archivos
  compartidos con Windows: probar ahi antes de fusionar a `optimizacion` (en Windows solo deberia cambiar el borde de recorte de
  pantalla y los giros de 180 grados en animaciones).
- Registro: al iniciar el renderer se escribe `GPU vendor / renderer / version`; `llvmpipe` o `lavapipe` significa que el 32 bits no
  esta usando la tarjeta (faltaria `lib32-nvidia-utils` y el ICD de Vulkan de 32 bits) y explicaria por si solo la caida de velocidad.
- `gfx_trace/run.sh`: la referencia por defecto pasa de `origin/optimizacion` (que ya es la version separada y no enlazaba) a
  `origin/milestone/0.9.327`. Verificado: 190 de 190 combinaciones con las mismas llamadas a GL; los registros solo difieren en la
  linea nueva del renderer.


### 0.9.355 - Linux de 32 bits: el backend OpenGL usa X11 por defecto

- Causa confirmada con la prueba del usuario (Arch, NVIDIA 1050 Ti, Wayland): con el driver de video Wayland, el proceso de 32 bits no
  encuentra un EGL de NVIDIA de 32 bits utilizable y SDL cae en Mesa llvmpipe (OpenGL en la CPU): ~10 fps y geometria rota. Con
  `SDL_VIDEO_DRIVER=x11` (XWayland, GLX) usa la GPU real, corre bien y la geometria sale correcta, asi que no era un fallo del
  codigo del juego. Forzar el EGL de NVIDIA con `__EGL_VENDOR_LIBRARY_FILENAMES` da `Could not get EGL display`.
- Nuevo gancho `gfxPlatformHints()` (pc_gfx.h), que se llama antes de `SDL_Init`. En el backend GL, solo en Linux i386, pone el driver
  de video por defecto `x11,wayland` (la lista cae a Wayland si no hay servidor X). Orden de prioridad: variable de entorno
  `SDL_VIDEO_DRIVER` o `SDL_VIDEODRIVER` > `video_driver=` en `recvx.ini` > este valor. SDL_GPU y las compilaciones de 64 bits no cambian.
- Registro: `video: SDL video driver '...'` tras iniciar SDL, y `native renderer: WARNING ...` si el renderer es llvmpipe, softpipe,
  lavapipe, SwiftShader o "Software".
- Windows no se toca (el codigo nuevo esta bajo `__linux__` y `__i386__`). Compilan los dos backends sin errores; no se ha ejecutado.
- Fusion con `optimizacion`: `linux/build-32` esta 60 commits por delante y 0 por detras, asi que seria un avance rapido sin conflictos.
  Toca 17 archivos de `src/` (compartidos con Windows); el build de Windows de esta rama ya fue probado por el usuario.

### 0.9.356 - Parpadeo del menu de titulo en Linux (conversion float a unsigned)

- Sintoma (Linux, GL y SDL_GPU): en el menu LOAD GAME / NEW GAME / OPTION la entrada seleccionada pulsa suavemente y, de pronto,
  un solo frame sale en blanco total. Medido en una rafaga de 8 frames: 202, 201, 199, 197, 196, 194, **252**, 194 (brillo de LOAD
  GAME); las otras dos entradas no cambian. El log con `burst_log_frames=8` lo confirma: el color del vertice de LOAD GAME va de
  0.41 a 0.38 y en un frame salta a 0.50 (blanco). Siempre ocurre en el punto mas bajo del pulso (`FlushCount2 == -64`).
- Causa: `FlushPlate` (adv.c) limita el contador con `FlushCount2 = -64.0f;` y enseguida calcula `(unsigned int)ap->FlushCount2 + 255`.
  Convertir un float negativo a `unsigned int` es comportamiento indefinido en C. En gcc `-O2` el compilador propaga la constante
  -64.0f hasta la conversion y la resuelve en tiempo de compilacion con saturacion a 0, asi que en ese frame el color sale
  `0 + 255 = 255` (blanco) en vez de `-64 + 255 = 191`. En tiempo de ejecucion (y en MSVC) la conversion da el patron de bits de
  -64 y el resultado es 191. Reproducido aparte con gcc `-m32`: `-O0` da `bfbfbf` y `-O2` da `ffffff` en ese tick.
- Arreglo: `(unsigned int)(int)ap->FlushCount2` en los 10 sitios de adv.c que usan ese contador (el color base de la fuente y el
  alfa de las entradas de los menus: `FlushPlate`, `DisplayGameModePlate`, `DisplayNewGamePlate` y otras pantallas). La conversion
  intermedia a `int` esta definida para -64..0 y da exactamente el mismo valor que MSVC. Verificado con la replica: `bfbfbf` en el
  punto bajo a `-O2`.
- Busqueda del mismo patron en el resto del juego: variables float a las que se les asigna una constante negativa y que luego se
  convierten a un tipo sin signo. El barrido encontro solo estos 10 sitios (la misma busqueda sobre el adv.c anterior da 10). No
  cubre conversiones de negativos que no pasen por una constante, asi que no garantiza que no haya mas.
- Windows no cambia: MSVC ya daba 191. Compilan los dos backends sin errores. No se ejecuto el juego aqui.

### 0.9.357 - Windows: el vigilante de congelamientos ya no actua durante el arranque (hipotesis, sin confirmar)

- Sintoma (Windows, SDL_GPU con Vulkan, rama `linux/build-32`): a veces el exe no termina de arrancar; con `gpu_driver=direct3d12`
  siempre arranca, y un build de `optimizacion` arranca. En el `recvx.log` de un arranque fallido solo hay 3 lineas, sin la
  linea `sdlgpu: driver=...` que crea el dispositivo; el `perf_env.txt` de ese directorio era de una corrida anterior (version 0.9.354).
- Hipotesis (NO confirmada): `pcOsInstallDiagnostics` arranca un vigilante que, si pasan 2 segundos sin presentar un frame, suspende el
  hilo principal y recorre su pila con dbghelp. Antes del primer frame un arranque lento es normal (crear el dispositivo Vulkan carga
  varias DLL de driver), y si el hilo principal esta dentro de una carga de DLL cuando se suspende, el recorrido de pila puede quedar
  esperando el bloqueo del cargador de Windows y el proceso se cuelga sin escribir nada. Vulkan tarda mas que Direct3D12 en iniciar,
  y el vigilante no cambio entre ramas, asi que esto solo explica la diferencia si el arranque de esta rama cae mas cerca de los 2 s.
- Cambios (`pc_os_win32.c`): antes del primer frame el limite es 15 s (2 s despues, como antes); se escribe
  `watchdog: no frame presented for N seconds, reading the main thread's stack` ANTES de suspender el hilo, de modo que si el
  proceso se cuelga tras esa linea queda probado que la causa es el recorrido de pila; y el INI `watchdog=0` apaga el vigilante por completo
  para comprobarlo. Windows no se pudo compilar aqui: revisado solo a mano.
- Como interpretar la prueba: si deja de colgarse, era el vigilante. Si se cuelga y NO aparece la linea `watchdog:` en el log, la causa
  es otra (y el log seguira sin decir donde); en ese caso arrancar con `watchdog=0` descarta del todo esta hipotesis.

### 0.9.358 - perf_log=1 ya no cuelga el arranque con Vulkan en Windows
- Sintoma: con `perf_log=1` y `gpu_driver=vulkan` el exe se quedaba tras la linea `perf_log=1: ...` sin llegar a `sdlgpu: driver=...`; con `perf_log=0` arranca (dato del usuario).
- Causa probable: `perf_watchdog` (el muestreador de congelamientos de perf_log) empieza a los 90 ms sin frame presentado, y antes del primer frame siempre se cumple. Suspendia el hilo principal en plena carga de DLL del driver Vulkan y recorria su pila con dbghelp, que toma el bloqueo del cargador desde otro hilo: bloqueo mutuo. Vulkan carga mas DLL que Direct3D 12, de ahi que solo falle ahi y de forma intermitente. El vigilante de 2 s (0.9.357) no era el responsable: `pcOsPerfWatch` ya lo desactiva.
- Cambio (`pc_os_win32.c`): `perf_watchdog` no muestrea mientras `heartbeat == 0` (antes del primer frame). Cuelgues posteriores se siguen registrando igual.
- Sin probar: no se compilo para Windows aqui (revision a mano). Si sigue colgado con `perf_log=1`, la causa es otra.

### Herramienta (sin cambio de version): `make SANITIZE=1` para UBSan en Linux
- `make BACKEND=gl|sdlgpu SANITIZE=1` compila un ejecutable aparte (`recvx-ubsan`, `recvx_sdlgpu-ubsan`, objetos en `obj/<backend>-ubsan`) con `-fsanitize=float-cast-overflow -g -fno-omit-frame-pointer` y el mismo `-O2` de siempre. `SANITIZE=all` suma el resto de comprobaciones de comportamiento indefinido de GCC (mucho mas ruido). El ejecutable normal no cambia.
- Cada conversion de float a entero cuyo valor no cabe (el caso de `(unsigned)(-64.0f)` del menu de titulo) se escribe con archivo, linea y pila.
- `pc/tools/run_ubsan.sh <exe>` lo ejecuta guardando los avisos en `ubsan_report.<pid>`; `pc/tools/ubsan_summary.py ubsan_report.*` agrupa por lugar, con valores vistos y funcion.
- Comprobado aqui: ambos backends compilan con `SANITIZE=1` (90 de 227 objetos llevan comprobaciones) y el resumen funciona con un ejemplo. No se pudo enlazar ni ejecutar el juego: falta SDL3 de 32 bits en este entorno.

### 0.9.359 - cierre al abrir el inventario con gcc 16: limites de bucle sin inicializar en `KazuSet`
- Sintoma (Arch, gcc 16, compilacion local): SEGV en `KazuSet`, llamado desde `SpriteOnOff` y `StatusMain`, al abrir el inventario. El exe de GitHub Actions (Debian, gcc 13) no fallaba.
- Causa: `StatusMain` llama `KazuSet(st, 1)` en cada frame, tambien con el cofre cerrado (`subscreenmode & 0x4` apagado). En ese caso ninguna rama asignaba `num1` ni `num2`, y el bucle `for (; num1 < num2; ...)` los leia sin inicializar. Con gcc 13 el valor basura resultaba inofensivo por casualidad; con gcc 16 no. Clang ya lo avisaba (`-Wsometimes-uninitialized`, sub1.c:2604 y 2610).
- Cambio: `num1 = 0; num2 = 0;` al empezar (sin iteraciones fuera del cofre). `src/ps2/veronica/prog/sub1.c`.
- Pendiente de la misma familia (18 avisos de clang, cada uno por revisar con el contexto del juego antes de tocarlo): en01.c 3068 y 5490, en04.c 2848, en05.c 1632, en12.c 973, en26.c 1725, event.c 619, ps2_NinjaCnk.c 1686, ps2_dummy.c 1639 y 1679, ps2_sg_sd.c 1192, ranking.c 1026, sub1.c 6424 y 6426, adx_tsvr.c 174.
- Sin comprobar aqui: no se ejecuto el juego; solo compila.

### 0.9.360 - brazo al apuntar (mezcla de angulos) y volumen MIDI fuera de rango; UBSan por stderr
- **`playpch.c`** (mezcla de rotaciones de la animacion del jugador, `hokan`): `*srcP = 32768 + *srcP++; ...` es el mismo patron sin secuencia que ya arreglamos en tres sitios de `Motion.c` en 0.9.354. Con gcc 16 el brazo se movia mal durante la mezcla al apuntar. Ahora usa `srcP[0..2]` explicitos. Era el unico sitio que quedaba en `src/` y `pc/src/` (busqueda por patron).
- **`sdc.c:333`** (primer aviso real de UBSan): `SetVolumeMidiEx` pasa un `float` que el desvanecimiento deja en -129 a un `signed char`. Ahora se convierte via `int` (`(signed char)(int)`), que da lo mismo que x86 y MSVC (-129 pasa a +127) y deja de depender del compilador. No se cambia el comportamiento en x86; en ARM se evita la saturacion. Posible bug heredado: un frame de volumen +127 al final de un fundido, sin tocar por ahora.
- **`pc/tools/run_ubsan.sh`**: `log_path` de UBSan no escribia nada con gcc 16.2; ahora redirige stderr a `ubsan_stderr.txt` (el resumen lee ese archivo igual).
- Sin comprobar aqui: solo compila; el brazo no se vio en ejecucion.

### 0.9.361 - `atan2_pos_zero=1`: cero sin signo en atan2f (prueba A/B, apagado por defecto)
- **Sintoma:** en Linux (gcc 16) el brazo derecho con la M-100P se mueve mal durante el trayecto al apuntar (ráfaga F8: el brazo sale estirado a un lado y luego se pliega). El arreglo de 0.9.360 (`srcP[0..2]` en `playpch.c`) no lo corrigio.
- **Hipotesis (con prueba numerica, sin ver el brazo en ejecucion):** es la misma familia que las escaleras (0.9.3xx, `MapPurgeZero`): `njSinCos` devuelve -0.0 en los giros de 180 grados (`s = -s` con s = 0) y `AngZyxToYzx`/`AngYzxToZyx` meten esos ceros en `atan2f`. glibc y MSVC dan -pi para `atan2f(-0.0, x < 0)` y +pi para +0.0; en la EE (libm por comparaciones) los dos ceros son iguales. El valor entero cambia en 65536 y la mezcla de `SetOneObjectMotion` (`sum1`, `dlt`) puede escoger otro camino de rotacion.
- **Prueba:** `pc/tools/angle_blend_check.c` copia esas funciones y recorre todas las combinaciones de angulos "especiales" (multiplos de 90 grados y algunos mas) con njSinCos con y sin cero con signo: de 5 971 968 casos, 429 407 (7.2 %) terminan en otra rotacion, 428 689 de ellos por mas de 11 grados (gcc 13 -O2 -m32). Demuestra que la mezcla es sensible al signo del cero; no demuestra que sea lo que se ve en el brazo.
- **Cambio:** `pc_prefix.h` renombra `atan2f` a `pc_atan2f` (macro de objeto, porque los headers katana tambien declaran `atan2f`); `pc_system.c` la implementa. Con `atan2_pos_zero=1` en `recvx.ini`, un argumento cero pierde el signo antes de llamar a la libm. **Por defecto 0: el comportamiento no cambia** salvo la llamada extra.
- **Prueba para el usuario:** poner `atan2_pos_zero=1` y volver a apuntar con la M-100P en la misma sala. Si el brazo queda bien, pasa a ser el valor por defecto (sustituye parches locales como `MapPurgeZero`); si no, no era esto y se quita.

### 0.9.362 - la primera linea de `recvx.log` dice version, API y compilador
- `recvx 0.9.362, <API>, compiled with gcc ...` (o clang / MSVC). Motivo: con 0.9.361 el brazo de la M-100P se corrigio en Linux sin `atan2_pos_zero=1`, y el log no permitia saber si esa prueba usaba 0.9.360 (arreglo de `srcP` en `playpch.c`) o 0.9.361 (envoltura `pc_atan2f`, que con el INI apagado solo cambia la llamada). Sin la version en el log no se podia separar.

### 0.9.363 - `joint_log=1`: diagnostico del glitch de un frame del brazo al apuntar
- **Estado:** el usuario ve (Linux, gcc 16.2, 0.9.362) un glitch de UN frame y no constante al apuntar con la M-100P, brazo derecho: algo que no debe rotar rota por un frame. `atan2_pos_zero=1` NO lo corrige, asi que la hipotesis del cero con signo (0.9.361) queda descartada para este caso. `srcP` (0.9.360) tampoco. No se sabe si el exe de Actions (gcc 13) o el de Windows lo muestran.
- **Sospecha nueva:** `MixSetToJointRot` (`playpch.c`), la rutina de los brazos al apuntar, reconstruye los angulos Euler de una matriz con `atan2f(m[6],m[10])`, `asinf(-m[2])`, `atan2f(m[1],m[0])`, igual que `map.c` (escaleras). Cerca de +-90 grados en Y (`|m[2]|` cerca de 1) esa lectura esta mal condicionada: x y z salen de los ultimos bits de la matriz, que dependen del compilador y de la libm. Un brazo levantado al apuntar pasa por ahi.
- **Cambio:** con `joint_log=1` en `recvx.ini`, `JointRotDiag` escribe en `recvx.log` una linea `joint_log: ...` cuando la matriz esta a menos de 1.8 grados del polo (`NEAR_POLE`) o cuando un angulo salta mas de 0x1000 respecto a la llamada anterior del mismo brazo (`JUMP`), con m[0], m[1], m[2], m[6], m[10], los angulos nuevos y los anteriores. Maximo 400 lineas. Apagado por defecto; no cambia el resultado.
- **Que hacer con el log:** si los `JUMP` coinciden con `NEAR_POLE`, la causa es esa lectura; el arreglo seria resolver el polo de forma estable (fijar z y recalcular x), sin tocar el resto. Si hay `JUMP` lejos del polo, es otra cosa. Si no sale nada y el glitch se ve, el problema esta en otro hueso.
- Sin ejecutar aqui: solo compila.

### 0.9.364 - `blend_log`: estado completo de la mezcla del brazo cuando salta mas de 67 grados
- **Lo que mostro `joint_log` (log 0.9.363, gcc 16.2, M-100P):** el glitch es una sola vez en el log, llamada 802, brazo 1 (izquierdo): `m[0]=-0.4695 m[1]=0.8803 m[2]=-0.0662 m[6]=0.449 m[10]=-0.8909 ang=(27898,690,21494)` frente a los frames normales (`m[0]=0.4693 m[1]=0.8805 m[2]=0.0655 m[6]=-0.4483 m[10]=0.8914`): la matriz tiene los signos de m[0], m[2], m[6] y m[10] invertidos y m[1] igual, o sea el brazo girado unos 180 grados sobre su propio eje Y. No esta cerca del polo (`|m[2]|` = 0.066), asi que no es la lectura mal condicionada de `asinf` (hipotesis de 0.9.363, descartada). Luego decae en llamadas 802, 804, 806 y 810 (solo el brazo izquierdo; (27898, 690, 21494) -> (15900, 2210, 18505) -> (9295, 1379, 15548) -> (2098, -4503, 14594)): son 4 frames, no uno, y la forma de la caida (x0.57 por frame) es la de una mezcla `hokan` que arranca desde una pose de origen equivocada y converge al destino.
- **Conclusion:** la matriz ya llega mal a `MixSetToJointRot`: el error esta en los angulos de `obj_l` que deja `SetOneObjectMotion` (origen, destino o paso por la rama `sum1 > 0`), no en como se leen despues.
- Las demas lineas `JUMP` del log (llamadas 47-54, 99-106, 149-156, ... cada ~50 llamadas con exactamente los mismos valores) son el ciclo normal de la animacion: la misma pose se repite cada 25 frames; no son glitch.
- **Cambio:** `BlendDiag` en `playpch.c`. Con `joint_log=1`, cada paso de `SetOneObjectMotion` que mueve algun angulo mas de 0x3000 (67 grados) escribe `blend_log: ...` con: objeto, movimiento, frame, `hokan_count`, `hokan_rate`, `rate`, `sum1`, si se tomo la rama de giro (`flipped`), origen, destino, ambas conversiones a YZX y el resultado. Maximo 200 lineas. Apagado por defecto; no cambia el resultado.
- Sin ejecutar aqui: solo compila.

### 0.9.365 - `blend_tie`: el brazo apuntando, empate de medio giro en la mezcla de rotaciones (opt-in)
- **Sintoma (Linux, gcc 16.2, M-100P, brazo izquierdo):** al empezar a apuntar, la pose del brazo sale girada ~180 grados de 1 a 4 frames. Con `joint_log=1` (0.9.363) en dos partidas: 9 de 38 inicios de apuntado, siempre el brazo 1, siempre partiendo de la misma pose previa `(2418,-2696,9450)` y siempre con el mismo resultado malo `ang ~ (27895..27899, 690..693, 21495..21496)`.
- **Causa localizada (0.9.364, `blend_log`):** en `SetOneObjectMotion`, la diferencia de un eje YZX entre origen y destino es exactamente 32768 (`tmpS[1] = -17846`, `tmpD[1] = 14922`). `(short)32768` vale -32768, y la mezcla toma el camino largo. Con 32767 hubiera tomado el corto y el resultado queda a ~56 grados del destino (comprobado con una repeticion numerica del paso). Los enteros salen de `atan2f`/`asinf` en `AngZyxToYzx`, asi que un +-1 de la libm decide el lado.
- **Lo que NO era:** el signo del cero (`atan2_pos_zero=1` no cambio nada), la lectura de angulos desde la matriz en `MixSetToJointRot` (la matriz ya llega girada, y elegir la otra tripleta de Euler equivalente no cambia la pose), ni el orden de evaluacion de `srcP`.
- **Cambio:** con INI `blend_tie=1` (por defecto 0), si algun eje cae en el empate (`|d| >= 32767`), se calculan los dos lados y se usa el que deja la rotacion resultante mas cerca del origen y del destino (`RotCloseness`: suma de productos de las matrices 3x3). Solo se tocan las mezclas con empate; el resto no cambia. `blend_log` marca con el bit 1 de `flipped` cuando se uso el otro lado.
- **Pendiente:** confirmar en juego que desaparece, y si es asi dejarlo en 1 por defecto y retirar `pc_atan2f`/`atan2_pos_zero`. No se ha comparado con una ejecucion de Windows.

### 0.9.366 - `blend_tie`: ventana del empate ensanchada de +-1 a +-1024 unidades
- **Correccion de la 0.9.365:** esa version solo detectaba el empate con diferencia 32767..32769, y no actuo nunca. El log de Linux con `blend_tie=1` mostro glitches con diferencia de eje 1 de 32777 y 32780 (`(short)` da -32759 y -32756), asi que no era un empate exacto ni un +-1 de la libm: la diferencia ronda medio giro con un margen de decenas de unidades.
- **Windows tambien lo tiene:** `recvx.log` de Windows (0.9.365, MSVC 1944) con `joint_log=1`: 5 glitches en 48 inicios de apuntado (~10 %), mismo brazo, misma pose de origen `(2418,-2696,9450)` y mismo resultado malo `(27897..27899, 690..692, 21494..21495)`; diferencias de eje 1: 32768, 32777, 32768, 32771, 32768. En Linux/gcc 16 fueron 9 de 38 (~24 %). Es un defecto de la mezcla, no del compilador.
- **Cambio:** `BLEND_TIE_MIN = 32768 - 1024`; con `blend_tie=1` cualquier eje cuya diferencia `(short)` caiga a esa distancia de medio giro prueba los dos lados y se queda con el de rotacion mas cercana al origen y al destino. Repeticion numerica de los casos 32777 y 32780: el lado alterno da `(-4873,-694,11272)`, la pose normal, con puntaje 3.9 contra -0.4 del lado malo (dos convenciones de Euler).
- Sigue siendo opt-in. Por confirmar en juego antes de dejarlo por defecto y retirar `pc_atan2f`.

### 0.9.367 - `blend_tie` activo por defecto; se retira `pc_atan2f`/`atan2_pos_zero`
- **Resultado en juego (0.9.366):** con `blend_tie=1`, 0 glitches del brazo en 50 inicios de apuntado en Linux (gcc 16.2) y 0 en 60 en Windows (MSVC 1944). Sin el arreglo eran 9 de 38 (~24 %) y 5 de 48 (~10 %).
- **Por defecto activo:** `blend_tie=0` lo apaga. Solo afecta a `SetOneObjectMotion` (la mezcla del brazo del jugador al apuntar). El mismo patron en `Motion.c:566-571` (mezcla general de animaciones con `owP->flg & 0x8`) NO se ha tocado: no hay evidencia de que alli se llegue a medio giro.
- **Criterio conocido como limitado:** elige el lado cuyo resultado queda mas cerca del origen y del destino a la vez; solo esta verificado con `rate 0.5`. Antes de usarlo en `Motion.c` hay que hacerlo sensible a la proporcion de la mezcla.
- **`joint_log=1`:** ahora escribe una linea `blend_tie:` por cada empate resuelto (maximo 100), con el lado elegido. `blend_log` no ve esos casos, porque con el arreglo ya no hay saltos grandes.
- **Retirado:** `pc_atan2f`, el `#define atan2f` de `pc_prefix.h` y la clave `atan2_pos_zero`. La hipotesis del cero con signo quedo descartada; el arreglo de las escaleras es `MapPurgeZero`, que no dependia de eso. `pc/tools/angle_blend_check.c` se queda como evidencia numerica.
- **Defecto original:** segun el usuario, las versiones HD oficiales tienen el mismo glitch del brazo.

### 0.9.368 - UBSan: `sys->ef.ay` (short) recibia un float fuera de rango (3 sitios)
- UBSan (`ubsan_stderr.txt`) en `bhEff023`, `effsub1.c:5159`: `34195.4 is outside the range of representable values of type 'short int'`. La asignacion `sys->ef.ay = 182.04445f * (360.0f * r)` da hasta 65520, y `ef.ay` es `short`. En x86 el compilador pasa por `int` y el resultado se envuelve, asi que en PC no cambia nada; en ARM la conversion satura a 32767 y los angulos de 180 a 360 grados se amontonarian en un solo valor.
- **Arreglo:** `(int)(...)` antes de asignar, como ya hacia `weapon.c:1799`. Sitios: `effsub1.c:5159`, `effsub1.c:9887`, `weapon.c:1861`. Sin cambio en x86.
- El resto de angulos aleatorios de 360 grados del codigo ya pasan por `(int)(...) & 0xFFFF` o por un `float` local.

### 0.9.369 - variables locales sin inicializar (clang `-Wsometimes-uninitialized`), 15 sitios
Con gcc 16 estas lecturas ya dieron un cierre real (`KazuSet`, 0.9.359), asi que se les da un valor definido. En todos el original leia basura de la pila; el valor elegido es el neutro o el que el codigo ya implica. **Ninguno se ha probado en juego.**
- `adx_tsvr.c:146` `dlen2 = 0`: solo se copia a `temp2`; no se usa si el segundo escaneo no se ejecuto.
- `effsub2.c:1850` `px/py/pz = 0.0f`: centro de las particulas (se suman los puntos y se divide entre `num`); el original sumaba sobre basura. El centro alimenta la prueba de colision con el agua del jugador.
- `en01.c:3040`, `en26.c:1682` `mtn_no = 0`: ninguna animacion coincidio, se usa la primera fila de la tabla. `en01.c:5420-5421` `mtn_no1/2 = 15/215`: el primer caso de la cadena.
- `en02.c:2268` `ang = 0` (el comentario ya decia que los autores no lo inicializaron en el caso 8). `en04.c:2828` `d_tmp = 0`. `en05.c:1530` `rate = 1.0f` (con distancia 0, `10 / dist` es infinito y despues se limita a 1). `en12.c` caso `default`: `angx/angz` = posicion del propio enemigo, para que `ofx` sea 0 como `dist = 0`.
- `door.c:1982` `ret = 0`, `ps2_dummy.c:1595` `flag = 0`, `ranking.c:1009` `ply_id = 0`, `sub1.c:6296` `herbuse = 0`.
- `event.c`: `a0` apunta a una variable local estatica (`sink`) cuando el tipo es 0 o desconocido, para que las escrituras que siguen no caigan en basura.
- `ps2_NinjaCnk.c`: `pV2 = NULL` y `Ps2_shadow_fog = pV2->fFog` solo si `pV2 != NULL` (un chunk sin poligonos leia un puntero sin asignar).
- **No tocado, necesita decision:** `ps2_sg_sd.c:1192` `Volume_Control`. Cuando el volumen sube (`vol_old <= vol`) la rama no asigna `dvol` pero la funcion lo devuelve. Ademas esa rama escribe en `set_snd_work->vol` (el destino) en vez de calcular `dvol`. Parece un error de la decompilacion (97.52 % matching), pero el valor correcto no esta verificado.

### 0.9.370 - cache de texturas nativas: se expulsa la menos usada cuando se llena
- **Sintoma (Linux, sesion larga, ~mitad del juego):** `native texture: cache full (Gindex=...)` 41 896 veces seguidas y una camara lentisima. En ese momento `sdlgpu: ... 4082 textures alive`.
- **Causa:** `texture_cache` tiene `PC_TEX_CACHE_MAX = 4096` entradas por (Gindex, bank) y nada las libera al salir de un cuarto, asi que tras unas horas todas son de cuartos que ya no existen. Con la tabla llena, cada bind decodificaba y subia la textura, la borraba al no encontrar hueco y devolvia 0: se dibujaba sin textura y se repetia en cada frame.
- **Arreglo:** cada entrada guarda `last_frame`; si no hay hueco se expulsa la que lleva mas tiempo sin enlazarse (solo si hace mas de 8 frames, para no tocar nada que el frame actual dibuje). Un `pcLog` avisa la primera vez. Sin efecto mientras la tabla no se llene.
- **No cambia** que nada libere por cuarto; es un cache de verdad ahora.

### 0.9.371 - UBSan: cinco sitios de conversion float -> entero
Del `ubsan_stderr.txt` de la partida larga en Linux. En x86 se comportan como antes; en ARM saturan o dan 0, asi que se les da un resultado definido.
- `event.c:7578` (`eft->ay`) y `objitm.c:2278` (`ay`, `short`): un angulo de exactamente 180 grados (32768) no cabe en `short`; en x86 se envuelve a -32768 (el mismo angulo). `(int)(...)` antes de asignar, como en 0.9.368.
- `playpch.c:1489` y `1505` (`bhArmIkMdk`): `acosf` de un argumento apenas fuera de -1..1 da NaN y `(int)NaN` es indefinido. x86 da 0x80000000 (bajos 16 bits = 0), ARM da 0. `IkAngle()` devuelve 0 para NaN. Sin cambio en x86.
- `pc_ps2gfx.c:71-73` (`pcPs2Prim3DCore`): vertices muy fuera de pantalla (particulas junto al plano de camara) daban un float fuera del rango de `int`. `Fx16()` satura; antes x86 devolvia INT_MIN con cualquier signo. Un vertice lejano a la derecha ahora queda a la derecha y no del lado contrario; ambos casos quedan fuera de pantalla.
- `pc_kernel.c:944` (`pcHwRcnt0`): un `double` mayor que UINT_MAX no se puede convertir directo a `unsigned int`; pasa por 64 bits y el contador se envuelve igual que el de la EE.
- **Sin probar en juego.**

### 0.9.372 - `Volume_Control` (`ps2_sg_sd.c`): la rama de fade-up devuelve el volumen calculado
- Al pedir un cambio de volumen con fundido, los llamadores hacen `vol_old = vol` (el volumen actual) y `vol = destino`, con `vol_timer = vol_set_time = fade_time` (lineas ~685-700 y ~1160). Cada frame `Volume_Control` interpola de `vol_old` a `vol`.
- **Defecto:** la rama de bajada devuelve el paso en `dvol`, pero la de subida (`vol_old <= vol`) lo escribia en `vol` (el destino) y la funcion devolvia `dvol` sin asignar. Un fundido hacia arriba devolvia basura y perdia su destino. Parece un error de la decompilacion (97.52 % matching) por copiar la rama de bajada.
- **Arreglo:** la rama de subida asigna `dvol = vol_old + fade_vol * (vol_set_time - vol_timer)` y no toca `vol`. Es el comportamiento que describio el usuario (partir del volumen actual y subir hasta el deseado).
- Sin probar en juego. Si algun fundido de musica o efecto suena distinto, es el primer sitio a mirar.

### 0.9.373 - `adx_diag=1`: estado de cada etapa de una voz ADX (diagnostico, apagado por defecto)
- **Lo que se sabe del audio entrecortado (Linux, salas 2030 y 5001):** la voz ADX 2 (mono) pasa varios segundos entregando solo una parte del audio (`entrego 2099 ms en 5 s`, `sin muestras en 174 de 289 llamadas`), el juego la relanza (`adx: play 1 ch`) y vuelve a vaciarse. Los avisos de `ran dry` son la consecuencia. Las llamadas del servidor llegan casi siempre cada ~17 ms (`hueco maximo` de 100-117 ms solo a veces), asi que el problema no es un servidor parado sino que, cuando llega, el decodificador no tiene muestras que entregar.
- **Como corre el servidor:** `ADXPS2_VsyncCallback` despierta el hilo ADX en cada vblank y solo si el pase anterior ya termino; el hilo ejecuta `ADXT_ExecServer` (decodificador, `ADXRNA_ExecServer`, `ADXT_ExecHndl`) y `ADXT_ExecFsSvr` (lecturas). `sceCdRead` en PC completa al instante, sin latencia simulada.
- **Diagnostico:** con `adx_diag=1`, cada 120 pases (~2 s) una linea `adx_diag:` por stream en reproduccion con estado, bytes en el joint de archivo (entrada del decodificador), muestras decodificadas y muestras en la cola de salida (max 80 lineas). Si los bytes de entrada son 0 falta lectura; si hay bytes pero no avanzan las muestras decodificadas, falla el decodificador.

### 0.9.374 - `adx_diag`: solo se registran las voces que se quedan sin datos
- **Fallo de la 0.9.373:** el tope de 80 lineas se agoto en el primer minuto con el stream 0 (la musica estereo, siempre sana: ~250 KB en el joint de archivo y ~12 000 muestras en cola, es decir ~250 ms) y el log nunca llego a rm_5001, que estaba despues. No se obtuvo ningun dato de las voces.
- **Cambio:** cada ~0.5 s (30 pases) se registra solo un stream con la cola de salida por debajo de 50 ms o con menos de 4 KB en el joint de archivo (marcado `STARVING`), hasta 300 lineas; los streams sanos tienen 10 lineas en total.
- **Dato util de ese log:** la musica llega sin problemas (decodificacion de ~96 000 muestras por muestreo de 2 s, cola estable), asi que el decodificador y la lectura funcionan para un stream grande y estereo.

### 0.9.375 - sin mensajes de depuracion del juego en la consola

El codigo decompilado imprimia con `printf` un texto por cada textura convertida (`ARGB1555`, `RGB565`, `ARGB4444`, `ARGB8888`), uno por cada archivo ADX leido (`read file = ...`), uno por modelo en un camino de recorte de `ps2_NinjaCnk.c` (`POS = ...`), otro al ver `Texture Flip` y otro en `njChangeSystem`. En Windows no se ven (no hay consola), pero en Linux salen a la terminal y escribir ahi cuesta tiempo justo durante las cargas de cuarto, donde ya se suben decenas de texturas en un frame. Se quitan esas lineas. Los `printf` de error (`ERROR ...`, `sndque overflow`, etc.) se dejan.

### 0.9.376 - los printf de depuracion vuelven, apagados por defecto

La 0.9.375 los habia borrado. Ahora el codigo original queda intacto: los nueve `printf` (formatos de textura, `read file`, `POS`, `Texture Flip`, `ChangeSystem`) pasan por `PC_DEBUG_PRINTF` (`pc_prefix.h`), que solo imprime si `recvx.ini` tiene `game_debug_prints=1` (`pcGameDebugPrints()` en `pc_platform.c`, valor leido una vez). Por defecto no sale nada. Los `printf` de error no cambian.

### 0.9.377 - `burst_dump_verts=1`: todos los vertices de cada draw de la rafaga

Diagnostico, desactivado por defecto; no cambia el dibujo. El volcado de la rafaga (F8, `log=1`, `burst_log_frames=N`) solo traia el
primer y el ultimo vertice de cada draw (`v0`, `vN`) y el `rgba` del primero. Con la cinematica de la caja y la bocina eso no alcanzo: del
frame 4 (sin la cuña clara en la pared izquierda) al 5 (con ella) los 758 draws son los mismos (misma firma, posiciones a menos de 0.3 px,
mismo `rgba0` y UV) y solo cambia la niebla, de forma continua (fade-in). Lo que cambie tiene que estar en los vertices intermedios de una
tira, que el log no veia.
- Con `burst_dump_verts=1` cada draw de la rafaga lista hasta 64 vertices como `d<k>: xy z uv q rgba fog`, a continuacion de su linea
  `native draw #N`. Se pide junto a `log=1` y `burst_log_frames`; con 8 frames el log pasa de las 12 000 lineas a unas 50 000.

### 0.9.378 - `adc_filter=0|1|2`: interruptor de diagnostico del filtro ADC de `pcSubmitStrip3D`

Diagnostico, por defecto 1 (comportamiento de siempre). Para la cuña clara de la pared izquierda en la cinematica de la caja y la bocina.
El filtro de `pcSubmitStrip3D` (0.9.123) descarta el triangulo entero si alguno de los 3 ultimos vertices sale de la ventana de la GS
(x o y fuera de [1, 4095)) o del rango Z (z < 1.0, o z > ~3854); lo hace sin comprobar que el juego vaya a dibujar el poligono recortado.
El juego solo lo dibuja si algun vertice esta fuera del area de pantalla (`_Check_DisplayAreaPoint`: z en [1, 65535)) Y fuera del volumen de
vista (`clipflag & 0x3FFFF`), y ademas `_Get_ClipVolumePlane() != 0` y `_Check_ScissorPlane() != 0`. Los dos criterios no coinciden en Z
(1..3854 contra 1..65535) ni en unidades, asi que un triangulo con un vertice a z < 1 que quede dentro del volumen de vista se descarta
y nadie lo sustituye. El recorte en si (`pcScissorClipPlane`, `pcTriScissorPlane`) se valido bit a bit contra el transpilado (0.9.171, 0.9.175).
- `adc_filter=1`: el filtro completo (defecto). `2`: solo la ventana x/y, sin el rango Z. `0`: sin filtro del port; solo valen los
  descartes del juego (`ulKick`). Con 0 puede volver el triangulo original ademas del recortado (escaleras de la pantalla de carga).

### 0.9.379 - `nz_cull=0|1|2`: interruptor de diagnostico del descarte de caras traseras por normal de vertice

Diagnostico, por defecto 1 (regla original, sin cambio). `adc_filter=0` y `=2` (0.9.378) no cambiaron la cuña clara de la pared izquierda
de la cinematica de la caja y la bocina, asi que el filtro del port no la causa. Queda el descarte propio del juego: en
`vu1DrawTriangleStripOpaqueSingle` y su variante translucida, un triangulo se descarta si `0 < fNz` en sus tres vertices, donde `fNz` es la Z de
la normal del vertice rotada al espacio de vista (`ps2_NinjaCnk.c`, `f28 = R02*nx + R12*ny + R22*nz`). Es una prueba ortografica: compara con el
eje de la camara, no con la direccion real hacia el vertice. En una pared casi paralela al eje de vision, que con una lente ancha se ve por
la perspectiva en el borde de la pantalla, `fNz` queda cerca de 0 y cambia de signo con un giro minimo de la camara; entonces el triangulo
entero desaparece aunque se vea, con borde recto y solo para algunas posiciones de camara.
- `nz_cull=1`: la regla original (defecto). `0`: sin descarte; las caras traseras tambien se dibujan. `2`: solo se descarta si `fNz` supera
  `nz_cull_eps_pct/100` (defecto 25, es decir 0.25) en los tres vertices, para los rozantes.

### 0.9.380 - `draw_step_debug=1`: paso a paso de draws para localizar a ojo un artefacto

Diagnostico, desactivado por defecto; con la clave en 0 las teclas llegan al juego como siempre. Para la cuña clara de la pared izquierda de la
cinematica de la caja y la bocina. Con `aspect=16:9` la cuña no cambia: solo se ve antes y mas grande, asi que esta en la propia pared (espacio del
mundo) y no es un artefacto del borde de pantalla; `adc_filter` (0.9.378) y `nz_cull` (0.9.379) tampoco la tocan. En vez de seguir con hipotesis,
esto deja localizar el draw que la produce.
- Con `draw_step_debug=1`, `RePag` / `AvPag` muestran un draw mas / menos de cada frame (Shift x10, Ctrl x100) e `Inicio` los muestra todos. El
  orden es el de llegada a `draw_immediate`: primero lo opaco y el 2D, luego el flush de las capas con mezcla. La barra de titulo dice el ultimo draw
  dibujado (`DRAW n/total tex= n= topo= blend= screen=`) y tambien queda en el log. `draw_limit=N` arranca con ese limite.
- El draw en el que la cuña aparece o desaparece al subir o bajar el limite es el culpable. Los indices pueden correrse unos pocos puestos entre
  frames si el juego cambia el numero de draws (en esta escena pasa de 762 a 758 entre el frame 3 y el 4).


### 0.9.381 - cull_persp: descarte de caras traseras con perspectiva (opt-in)
- Origen: revision de `work/cnk-geometry-b13` (ChatGPT). Su pipeline nativo de CNK (`geometry_opt=1`) corrige la geometria pero regresa tres cosas: la sombra (`njCnkCoP3` deja de usar `Ps2AddPrim3DMod` y su mezcla de contexto 2), el orden de las transparencias (el estado va a cero, sin `ot_z`, y el OT se ordena por el ultimo vertice de una tira entera) y la niebla/profundidad (la geometria usa la proyeccion generica de `screen_space=0` y el resto del juego la Z de la GS). Por eso no se integra esa rama.
- Se trae solo su idea util: la prueba de cara trasera de las tiras "Single" por orientacion con perspectiva, `-((b-a) x (c-a)) . a` en espacio de vista, en lugar de la prueba ortografica `fNz`. Se aplica dentro de `pcNzCulled` (`ps2_Vu1Strip.c`), asi que sombras, OT, profundidad y niebla no cambian.
- INI `cull_persp` (defecto 0, comportamiento anterior): 1 = orientacion con perspectiva; 2 = signo invertido, solo para comprobar la convencion. Si un vertice esta en o detras del plano cercano (`fVz <= 1`) se usa la regla original. Los triangulos impares de la tira se evaluan como (v1, v0, v2).
- Sin probar: compila en GL y SDL_GPU; no se ha ejecutado. No se sabe si arregla la cuna clara de rm_3230. La convencion de signo viene de B13 y no esta verificada.

### 0.9.382 - cnk_mode8_ambient: modo de color 8 con ambiente en las tiras "Double" (opt-in)
- Hallazgo al comparar con `work/cnk-geometry-b13`, que arregla los triangulos con color distinto. El modo de color 8 esta implementado dos veces y no coincide: la ruta "Single" (`pcvc_8`, `pc_vu1_color.h`) y B13 (`pcCnkOptShade`) calculan `clamp(c-1)*spe + clamp(c+ambiente)*dif`; la ruta "Double" (`color_mode`, `pc_clip.c`, usada por `vu1DrawTriangleStripTransDouble*`) suma el historial de clip `h18` (coordenadas de clip del vertice anterior) en lugar del ambiente.
- Lo que cuadra con los dos casos marcados por el usuario: ambos triangulos tocan el borde de la pantalla (esquina superior izquierda del pasillo, borde inferior de la consola), donde las coordenadas de clip son mayores y saturan el color. En el centro valen casi cero y no se nota.
- INI `cnk_mode8_ambient` (defecto 0, comportamiento anterior): 1 = el modo 8 de la ruta Double suma el ambiente.
- Sin probar: compila en GL y SDL_GPU; no se ha ejecutado. Si funciona, el interruptor pasa a ser el comportamiento por defecto. Lo que no se sabe es si el microcodigo original hacia esto a proposito.

### 0.9.383 - scissor_tint: diagnostico para saber si los triangulos con color distinto son poligonos recortados
- `cnk_mode8_ambient` (0.9.382) no cambio nada, asi que el modo 8 no era la causa de esos triangulos.
- Los casos marcados por el usuario (esquina superior izquierda del pasillo, borde inferior de la consola, triangulo claro a la izquierda del cuarto de la bocina) tocan el borde de la pantalla, que es donde el juego recorta con el scissor y dibuja el poligono resultante como abanico con `IIP` forzado (`ulType = (ulType & ~bit49) | 0x6800000000000`). Hipotesis sin comprobar: el abanico recortado se sombrea distinto que la tira original.
- INI `scissor_tint` (defecto 0): 1 = los poligonos recortados (`DrawScissorPolygonOpaque2`, `DrawScissorPolygonOpaque`, `DrawScissorPolygonTrans1P`) salen en magenta. No cambia nada mas. Si los triangulos raros salen magenta son poligonos recortados; si no, esa hipotesis queda descartada.
- El `recvx_cnk_trace.log` de B13 recibido no sirve para esto: tiene 4000 entradas de `CoP3` (poligonos de sombra, todas con `sign_diff=0`) y ninguna de `Cs`.

### 0.9.384 - scissor_color: color y niebla del vertice recortado con el parametro de pantalla (opt-in)
- Causa hallada con `scissor_tint` (0.9.383) y `burst_dump_verts` en el cuarto de la bocina (rm con pared tex=50): los triangulos de color distinto son poligonos recortados por el scissor. En el borde que comparte el poligono recortado (#3) con el triangulo vecino sin recortar (#4), los extremos del borde son P=(1548.5,1449.7) color 128 z=6.69 y A=(2042.8,2556.9) color 63.57 z=22.76.
- El poligono da 120.05 y 97.18 en sus dos vertices recortados: son exactamente la interpolacion lineal en espacio de vista (t=0.1233 y 0.4783 sobre z). El vecino, que la GS interpola linealmente en pantalla (parametro 0.3236 y 0.7573), da 107.15 y 79.2 en esos mismos puntos. Esa diferencia es el borde duro y la zona mas clara. En un triangulo con mucha profundidad (z de 6.7 a 22.8) llega a 13-18 unidades sobre 128.
- `pcScissorClipPlane` (`pc_scissor.c`) interpolaba posicion, UV, color y niebla con el mismo `t` de espacio de vista. Con INI `scissor_color=1` (defecto 0) el color y la niebla usan el parametro de pantalla `s = t*zc/zv` (de 1/z lineal en pantalla); posicion, profundidad y UV conservan `t` (la UV lleva Q). Solo en los planos laterales y con los dos extremos delante de la camara.
- Equivale a lo que hace work/cnk-geometry-b13, que dibuja el triangulo entero y deja que la GPU recorte. No toca la ruta de triangulos (`pcTriScissorPlane`). Sin probar: compila en GL y SDL_GPU; no se ha ejecutado.

### 0.9.385
- Limpieza de diagnosticos que no llevaron a la causa del color de los triangulos recortados. Se quitan los interruptores `adc_filter`, `nz_cull`, `cull_persp`, `cnk_mode8_ambient` y `draw_step_debug` (0.9.378, 0.9.379, 0.9.380, 0.9.381 y 0.9.382); el codigo vuelve al comportamiento original y las versiones anteriores siguen en el historial de git. Las entradas anteriores de este registro se dejan tal cual.
- Se conservan, desactivados por defecto: `scissor_tint` (0.9.383, pinta de magenta los poligonos recortados por el scissor) y `burst_dump_verts` (0.9.377, vuelca todos los vertices de cada draw de la rafaga).
- `scissor_color` pasa a ser el comportamiento por defecto (`scissor_color=0` en el INI devuelve el anterior). Probado por el usuario en el cuarto de la bocina y en el pasillo: corrige los triangulos con color distinto. No corrige el cuadro del borde inferior de la consola, que sigue abierto.
- Compila en GL y SDL_GPU sin errores; no se ha ejecutado aqui.

### 0.9.386 - `tex_prewarm=1`: crear las texturas de la sala al final de la carga
- Motivo (`coord/AUDITORIA_RENDERER.md`): el resumen por sala del log 0.9.384 marcaba 869 texturas nuevas en 19 salas, todas "ya en juego" y ninguna durante la carga. `pcNativeTextureLoad` crea la textura nativa en el primer dibujo que la usa, con la sala en pantalla; los peores frames de las corridas GL (94-131 ms) eran rafagas de 31-74 subidas de textura.
- `pcTexturePrewarmRoom` (`pc_texture.c`) se llama en `system.c` justo antes de `pcTextureRoomPhase(0)` (fin de `bhFinishRoom`). Recorre `Ps2_tex_info` y, para cada entrada en uso con superficie TIM2 valida que aun no este en la cache, ejecuta el mismo camino que un enlace (hash, decodificacion, subida) sin tocar el estado de enlace del renderer (`prewarm_mode`). Las ya cacheadas se saltan sin hashear; el enlace normal sigue validandolas.
- Defecto 0 (`tex_prewarm=1` para activarlo): hasta comprobar en juego que no rompe nada. No cambia el resultado visual, solo cuando se crean las texturas.
- Limite conocido: las texturas de paleta en la VRAM (PictFormat 5..8) se precalientan con el banco y la CLUT que haya en ese momento (`njSetPaletteBankNum` lo fija el juego al dibujar). Si cambian despues, el enlace normal recrea la textura. Los nuevos contadores del resumen por sala lo miden: precalentadas, usadas despues en juego y recreadas por cambio de paleta o banco.
- El log muestra al final de la carga `texturas precalentadas al final de la carga: N de M entradas (X ms)` y, en la carga siguiente, `texturas precalentadas: ... usadas despues en juego ... recreadas ... sin usar ...`. El resumen existente `texturas nuevas desde la carga anterior` pasa a repartir las creadas durante la carga.
- Compila en GL y SDL_GPU sin errores; no se ha ejecutado aqui.

### 0.9.387 - `near_scissor=1`: recortar en el plano cercano los triangulos que lo cruzan sin salir del rango de la GS (diagnostico, defecto 0)
- Cuarto 3230, cinematica de la consola: la zona que el usuario marca como mal es la parte visible del draw #37 (`tex=189`, una sola tri, lista de 3 vertices, sin recorte). Sus vertices: (322,331,z 7.1), (99,252,z 6.2) y (712,1011,z 1.3). Los dos primeros estan en pantalla; el tercero esta muy por debajo de ella y casi pegado a la camara. Color y niebla son iguales en los tres (35.74 y 59 000-64 000), asi que no es un problema de interpolacion de color.
- El plano cercano de esa escena es 2.0: los vertices recortados de los draws vecinos #25 y #36 (mismas caras de la consola) quedan con z = 2.000 y 2.012 exactos. El tercer vertice de #37 esta en 1.3, por delante del plano, y el triangulo no se recorto.
- Causa de que no se recorte: `_Check_DisplayAreaPoint` (regla original del juego) solo exige `z >= 1.0` y x, y en 1..4095, y el recorte solo ocurre si un vertice queda fuera de esa area y ademas fuera del volumen de vista (`(flg & 7) && (clipflag & 0x3FFFF)`). Con z = 1.3 el vertice se considera dentro y el triangulo se dibuja crudo.
- La profundidad del triangulo es correcta (la Z de la GS es afin en q = 1/z; se comprobo que `z*q = 1.000` en todos los vertices).
- `near_scissor=1` sube el limite inferior de z a `_fNaViwClipNear`, de modo que un vertice por delante del plano cercano cuenta como fuera del area y el triangulo pasa por el recorte, como sus vecinos. Defecto 0 (regla original, sin cambios).
- Es una prueba, no un arreglo confirmado: no se sabe aun si el original recortaba este triangulo ni si esto cambia lo que el usuario ve. Compila en GL y SDL_GPU sin errores; no se ha ejecutado.

### 0.9.388 - near_scissor limitado al cuarto 3230
- `near_scissor` pasa a tener tres modos: 0 = regla original, 1 = recorte en el plano cercano en todos los cuartos (diagnostico), 2 = solo en los cuartos de la tabla `s_near_scissor_rooms` (defecto). La tabla lleva solo rm_3230 (`stg_no=3, rom_no=23, rcase=0`).
- Motivo: con el modo 1 aparecio un fallo cerca del inicio del juego, y la GS original nunca recortaba el plano cercano, asi que el juego dibuja geometria por delante de el a proposito. El arreglo de 0.9.387 se comprobo en 3230 y se queda ahi.
- Pendiente de fondo: calcular la perspectiva con la posicion de camara (fVx/fVy/fVz) en lugar de la de pantalla, que es lo que hace `work/cnk-geometry-b13`.
- Compila en GL y SDL_GPU (i386). No se ejecuto: pendiente de prueba en 3230 y en el cuarto del fallo del inicio.

### 0.9.389 - `tex_prewarm` entra a optimizacion (defecto 0)
- Se fusiona `feat/tex-prewarm` (0.9.386) sobre 0.9.388 sin tocar su codigo: `tex_prewarm` sigue en 0, asi que por defecto no cambia nada. Queda disponible para activarlo con `tex_prewarm=1` y probarlo.
- No se activa por defecto porque falta comprobar en juego que no rompe la asignacion de texturas a Gindex (el cache viejo `experiment/ps2-tex-cache` si lo hacia).
- Conflictos resueltos solo en `version.h` y en este log. Compila en GL y SDL_GPU (i386); no se ejecuto.

### 0.9.390 - telemetria del limitador de audio
- Motivo: en un run de GL (0.9.389, Linux) el sonido se satura y distorsiona cerca de los frames 8962 (rm_5000) y 9692 (rm_5001). El log de esas zonas solo prueba cortes: la cola de la voz ADX llega a 0 ms y hay llamadas sin muestras (10 de 295 y 26 de 296), con frames normales de 33.4 ms. No prueba saturacion, porque el limitador del mezclador (0.95 de pico, ataque instantaneo) no dejaba rastro.
- El mezclador y el alimentador ADX son el mismo codigo en GL y SDL_GPU, asi que nada en el audio depende del render; que solo pase en GL puede ser la escena, la sesion o x11 frente a wayland, sin comprobar.
- Nueva linea en el resumen de cada 150 frames, solo si el limitador actuo: `audio: limitador activo en N muestras (X ms) ..., pico maximo de la mezcla P`. Si aparece cerca del problema, es saturacion; si no aparece y si hay `ran dry` o cola 0, son cortes.
- Sin cambios de comportamiento. Compila en GL y SDL_GPU; no se ejecuto.

### 0.9.391 - `adx_queue_ms` y contador de despertares perdidos del servidor ADX
- Motivo: cortes de audio ADX en GL (Linux) al entrar a rm_5000 (frame ~8962) y rm_5001 (~9692): cola de la voz a 0 ms, llamadas sin muestras (10 de 295 y 26 de 296), `hueco maximo entre llamadas` de exactamente 100 ms (6 vblanks) en siete ventanas, con frames normales de 33.4 ms. No es el anillo del mezclador (65536 frames, 1.36 s, descarta lo nuevo si se llena, nunca pisa audio sin reproducir).
- Hipotesis (sin confirmar): el servidor ADX se despierta en cada vblank (`ADXPS2_VsyncCallback`) pero solo si no sigue ocupado con el pase anterior; si un pase se alarga (lectura de archivo del stream, ~256 KB por lectura) se pierden despertares, la cola de 100 ms se vacia y al recuperarse entra de golpe lo atrasado.
- `adx_queue_ms` (defecto 100, rango 50..1000): colchon por delante del dispositivo de cada voz ADX. Con el defecto el comportamiento es el mismo. Para probar la hipotesis: `adx_queue_ms=250`.
- Nueva linea cada 5 s si hubo despertares perdidos: `adx: el servidor no fue despertado en N vblank(s) ...`. Si aparece junto a los cortes, la causa es el servidor ocupado; el colchon los tapa pero no los quita.
- Compila en GL y SDL_GPU; no se ejecuto.

### 0.9.392 - adx_diag cubre cualquier flujo corto y el log dice el colchon de audio
- Los logs 0.9.391 descartan dos causas: 0 despertares perdidos del servidor ADX y el limitador actua solo 2..16 muestras por resumen. `adx_queue_ms` no arreglo los cortes: hay ventanas de 5 s con el servidor llamando cada 17 ms y 300 de 300 llamadas sin muestras, asi que el decodificador no entrega datos.
- Contradiccion: `plysw` solo lo enciende `ADXRNA_SetPlaySw` (al pasar a PLAYING), y `adx_diag` marcaria STARVING cualquier flujo en PLAYING con poca cola; no marco ninguno. El diagnostico no estaba viendo el flujo de la voz 2 (mono), que reporta `entrego 0 ms` durante segundos.
- `adx_diag=1` ahora cubre flujos en PREP, PLAYING y DECEND, e imprime la voz del mezclador, `playsw` y el estado del decodificador (`decoder`). Con esa linea se sabe en que etapa se queda la voz 2: sin datos de archivo, sin decodificar, o en un estado donde no deberia sonar.
- El log imprime el colchon efectivo: `adx: colchon de audio por voz N ms (adx_queue_ms)`.
- Compila en GL y SDL_GPU; no se ejecuto.
