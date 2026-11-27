# TDU2 native renderer (v2): architecture and phases

Decision (2026-10-29, user): build a real native renderer instead of further optimizing the Xenos
emulation path. The game does not need to stay playable in between; the current ShiftGlue path
stays in the tree as the reference and fallback (it renders correctly at 4K/120 on the party and
the street, see NATIVE_RENDERER_PLAN.md for everything learned there).

## Goal

Draw TDU2 through Vulkan (MoltenVK on iOS later) from its own graphics calls, without emulating
the Xbox 360 GPU: no PM4 command decoding, no EDRAM imitation (tile ownership, transfers,
resolve shaders), no guest-memory mirror for GPU data, shaders translated ahead of time.
Target: 4K/120 everywhere at a fraction of today's GPU and CPU load (today on the 4K street:
~7-8 ms of GPU per frame of which ~2 ms is the game's own drawing; the GPU Commands thread
~70-95% busy).

## What stays and what goes

| Layer today | v2 |
|---|---|
| Game code (recompiled PPC) | stays |
| XDK D3D library (in TestDrive2_DLL.xex, ~0x8838_0000-0x883C_8000) | its entry points are replaced by hooks; it no longer writes PM4 |
| PM4 ring + CommandProcessor decode | gone for rendering (kept only if something non-D3D still submits) |
| FH1 executor: EDRAM surfaces, tiles, transfers, resolves | gone: render targets are plain host images |
| Texture cache (guest memory -> host images, page watches) | reused for loading/untiling/format conversion of guest textures; resolve targets become GPU-owned images |
| Shared memory mirror (vertex/index/constants) | replaced by per-buffer host buffers; dynamic buffers uploaded once a frame in a batch |
| Xenos shader translator (runtime, SPIR-V) | reused, but translations cached by microcode hash and later precompiled |
| Presenter / swap | reused |

## How it works

1. **Capture at the D3D API.** Mid-asm hooks (as for the XDK clear) on the XDK device functions:
   draws, render target / depth surface binding, resolve, clear, texture / sampler binding,
   shader binding, constant updates, stream and index sources, viewport/scissor/render state,
   predicated tiling begin/end, fences/queries, present. Each hook records a compact command
   into a host-side frame list and returns without running the XDK body.
2. **State from the device shadow.** The XDK device keeps a Xenos register shadow with dirty
   masks (mapped: VS consts +1920, PS consts +6016, bool/loop +10112, context runs at +10368..,
   index buffer +12612, shaders +12868/+12872, tiling flag +10940). A draw snapshots only the
   dirty groups, so per-draw CPU work is proportional to what changed.
3. **Render targets are images.** Each D3D surface (EDRAM base, pitch, format, MSAA) maps to a
   host image at the output scale. Predicated tiling was to be ignored (the scene drawn once at
   full height), but TDU2 post-processes inside its tiles through tile-local textures, so the
   tiling passes are replayed tile by tile after all (see "Tiling passes replayed per tile",
   2026-10-30). Resolve =
   image copy/blit (or a small format-conversion pass) into the destination texture's host image,
   which stays GPU-owned (no guest memory write unless the CPU reads it: auto exposure etc.).
   Clears are vkCmdClearAttachments/load ops. Mip-chain passes can become blits (as now).
4. **Execution.** A backend thread turns frame lists into Vulkan command buffers: dynamic
   rendering, one render pass per target set, pipeline cache keyed by hashed state blocks,
   descriptor sets per texture set, batched uploads at frame start.
5. **Keeping the XDK happy.** The XDK waits on GPU progress (RenderThread spin-waits on a fence
   word at device+10896 under present sub_883AE250) and on swap completion: v2 writes those
   fence values itself when the backend finishes the matching work, and drives VdSwap/vblank
   through the existing kernel code.

## Phases

| Phase | Work | Done when |
|---|---|---|
| 0 | **Map the D3D API**: every XDK entry point TDU2 calls per frame (probes, as for draws/clear), their arguments, the device/surface/texture object layouts, the fence protocol | a table of entry points with arguments and per-frame counts; object layouts documented |
| 1 | **Recorder**: hooks record frame lists alongside the existing path (verify mode: compare draw counts and states with what the decoder sees) | recorded lists match the decoder for party and street frames |
| 2 | **Native targets and draws, first light**: backend draws recorded lists into host images (scene only, no post) and shows it | the party's 3D scene appears correctly through v2 |
| 3 | **Resolves, post-processing, shadows, reflections, UI** | full frames match the ShiftGlue reference (screenshot diff) on party, street, menus |
| 4 | **XDK stops writing PM4**; fences driven by v2; PM4 path off | game runs on v2 alone |
| 5 | **Performance**: dirty-mask draw path, pipeline/descriptor caching, upload batching, shader cache and AOT | 4K/120 with large GPU/CPU headroom; numbers vs today |
| 6 | **Polish**: quality options (MSAA, shadow resolution), pop-in/draw distance, iOS bring-up (MoltenVK) | |

Rough size: 10-15 sessions to phase 5. Each phase is measured with the existing tools
(`party_bench.ps1`, `road_bench.ps1` on the left monitor, GPU busy/power logging, sequence trace,
sampler) and compared against the ShiftGlue path, which stays switchable.

## Risks

- **Undiscovered D3D usage**: command buffers recorded ahead of time (the census saw ~10% of
  draws in nested buffers), the engine-side packet writer near 0x887CD000, memexport, occlusion
  queries. Phase 0 must find all of them; anything v2 does not cover is a visible hole.
- **XDK internals**: fences, the tiling stream, and the device's command buffer bookkeeping must
  stay consistent once the XDK bodies stop running (phase 4).
- **Shader quirks**: the translated Xenos shaders assume EDRAM formats and gamma behavior; v2's
  image formats must match what they expect (the ShiftGlue path is the reference).

## Phase 0 findings

### Per-frame XDK entry points (4K street, `runs/p0_road_probes`)

Found by a static scan (138 library functions called directly from game code,
`runs/d3d_entry_candidates.txt`) and an entry probe on each (`scripts/gen_probes.py` generates the
hooks; probes log calls per frame, callers and the latest r3-r8). r3 is the device (40199080)
unless noted. Roles come from the device fields and packets each function writes.

| Function | Calls/frame | Caller(s) | Role (confidence) | Arguments seen |
|---|---|---|---|---|
| 8839B768 | 5,538 | 882DE9E8 | shader constants, likely VS (high) | r4 start 0x45, r5 data, r6 count 2 |
| 883A8580 | 5,134 | 889BDE4C, 889BDEC8 | DrawIndexedVertices (certain) | r4 prim type, r5 start, r6 ?, r7 count |
| 883989B8 | 2,366 | 882E2034 | SetStreamSource (high: fetch const via 883B3768) | r4 stream, r5 buffer, r6 offset, r7 stride |
| 88398B60 | 1,552 | 889BC784 | SetIndices (certain: device+12612) | r4 index buffer object |
| 883938C8 | 1,282 | 889BCB5C | SetTexture (high: fetch const via 883B3768) | r4 sampler, r5 texture object |
| 8839B840 | 997 | 882DEAA0 | shader constants, likely PS (high) | r4 start 9, r5 data, r6 count 4 |
| 883988B0 | 477 | several | ? (calls 883960E0; vertex declaration?) | r4 object |
| 8839C330 | 454 | 889BC7D0 | SetVertexShader (certain: device+12872, checked against decoder loads) | r4 shader object |
| 8839BEC8 | 454 | 889BC868 | SetPixelShader (certain: device+12868, checked against decoder loads) | r4 shader object |
| 88399258 | 263 | 889BE454/E758/DDC8 | SetRenderTarget + depth surface (high: RB_COLOR/DEPTH_INFO shadows, tiling flags) | r4 surface set on the stack |
| 88397E08, 88397FB0, 88398418, 88398498, 88398370 | 2-218 | renderer core | non-inline render/sampler state setters (to identify) | small integers |
| 883AEC88 | 178 | 889CD4EC | tiling/predication state (writes device+10932..10940, +12884..) | |
| 883AC948 | 150 | 889BE78C, 889BE0DC | **Resolve** (high: dest texture + level args, XG layout helpers) | r6 dest texture, r8 ? |
| 883A76E8 | 92 | 889BE6D4 | **BeginVertices** (returns command buffer space the game writes the vertices into) | r4 prim, r5 count, r6 stride |
| 883B0D98 | 20 | 889BD458 | Clear (public; internal 883B0170 already hooked) | r6 flags 0x30, r7 color |
| 88395548 | 18 | 882DBCB0 | probably RunCommandBuffer (pre-recorded lists: the census's ~10% nested draws) - **must examine** | r3 buffer E85F4000.. |
| 883A8190 | 15.5 | 889BD3D0 | draw variant (indexed, other path) | |
| 8839CB48, 88390708, 883A4D48 | 2-12 | 889CD4EC | GPU sync/cache packets (EVENT_WRITE, WAIT_REG_MEM) | |
| 883AEDF8 / 883AF160 | 1 | 889BDFF0 / 889BE268 | BeginTiling (tile rect list at device+12884..) / EndTiling | |
| 883ADCD8, 883AE250 | 1 | 889BE7E0, 889BE7F4 | pre-present / present (VdSwap) | |
| 88390F70, 88391270, 883918F8, 88391390, 88392100, 88391860, 88394760, 88392A88 | many | inside the library | XG texture layout helpers (no device) | |

Check: the decoder issues ~9,800 draws a frame on the street, about the API's ~5,240 draw calls
times two tiling passes plus the XDK's own clears and resolves, so the draws go through these
entry points; the D3D render state setters are mostly inline (the game writes the device shadow
and dirty bits itself), which the draw-time snapshot covers.

Build note: after the hooks change, codegen rewrites the recompiled sources but the same ninja run
does not rebuild them; build twice.

### Confirmed (2026-10-29)

- **No bypass**: probes on the 51 functions of the engine-side PM4 writer region
  (0x887CC000-0x887D0000) and the game's own DRAW_INDX_2 writers (882F8298/82E8, 88329C38/9E70):
  0 calls on the street. 88395548 is not a command buffer replay: it writes COHER_SIZE/BASE_HOST
  (0x0A2F/0x0A31) for a CPU-written range (the game's dynamic vertex buffer ring, caller
  882DBCB0), so v2 treats that range as changed. The INDIRECT_BUFFER writers are library-internal
  (the tiling replay), never called by the game: all per-frame drawing goes through the entry
  points above (44 active).
- **SetTexture 883938C8** (device, sampler, texture, dirty mask): current textures at
  device+12720+4*sampler; the texture object's fetch constant (6 words at object+28..+48, base
  address at +32, mip address at +48) is merged into the fetch constant shadow at
  **device+1152** (32 slots x 24 bytes, Xenos 0x4800, ending at the VS constants at +1920);
  device+24 |= dirty mask.
- **SetStreamSource 883989B8** (device, stream, buffer, offset, stride, dirty mask): vertex buffer
  object +24 address, +28 size; writes the stream's vertex fetch constant into the same shadow;
  current buffers at device+12636+4*stream.
- **SetIndices 88398B60**: device+12612; index buffer object +0 flags (bit 31: 32-bit indices),
  +24 address.
- **SetSurfaces 88399258** (device, surfaces struct, flags): struct +0 depth surface, +4..+16
  color surfaces 0-3 (device+12616.. colors, +12632 depth; tiling copies at +12900..+12920);
  surface object +24 MSAA type (halfword), +28 its RB_COLOR_INFO / RB_DEPTH_INFO value (EDRAM
  base and format), copied to the register shadow (device+10372 = 0x2001, ...).
- **Resolve 883AC948** (device, flags, source rect, dest texture, dest point, dest level, dest
  slice/face, clear color, f1 clear Z, stack: clear stencil, parameters) - the XDK signature;
  flags & 7 = source (0-3 color target, 4 depth).
- **Resource fences**: SetTexture/SetStreamSource stamp the object's word at +8 with the
  device's current fence (device+10908, or queued through the list at device+13736 when
  device+10912 & the object's flags): the game checks those before reusing or locking a
  resource, so v2 must advance fences as its work completes (phase 4).

### More entry points, shaders and fences (2026-10-29)

- **SetVertexShaderConstantF 8839B768** (device, start, data, count vec4s): copies to
  device+1920+16*start (and the PS twin **8839B840** to device+6016+16*start); dirty bits set.
- **DrawVertices 883A8190** (device, prim type, start, count): non-indexed draw.
- **BeginVertices 883A76E8** (device, prim type, vertex count, stride): returns space in the
  command buffer that the game then fills with the vertices (no data pointer argument; seen: rect
  lists of 3 vertices, stride 8, from the renderer core at 889BE6D4): the mip-chain and post
  passes.
- **SetViewport 883988B0** (device, {x, y, w, h ints, min z, max z floats}) -> 883960E0 (floats).
- **Shaders** are loaded by address (IM_LOAD, not inline). Pixel shader object (device+12868):
  +24 microcode base, +64 offset to an info block (+40 microcode offset, +44 size word). Vertex
  shader object (device+12872): +32 base, a variant table at +896 (8 bytes a variant), each
  variant's offset at +872 from its entry (the XDK picks a variant per draw). v2 reads the microcode from guest memory,
  translates it once and caches it by hash.
- **Fences**: device+10908 is the latest fence the CPU issued; device+10896 points to the word the
  GPU writes with the last fence it completed (the library inserts memory-write events at fence
  points). Waits (883AB0C0, the RenderThread spin at present) compare the two wrap-safely and spin
  through 88390008. Resources keep their last-use fence at object+8. In phase 4 v2 writes the
  completed fence word itself as its GPU work finishes.

**Phase 0 status**: the per-frame API surface, argument layouts, object layouts and the fence
protocol are mapped; nothing outside the library draws. Small items left for phase 1 to confirm
as it records: the five non-inline state setters (88397E08, 88397FB0, 88398418, 88398498,
88398370), the tiling-state function 883AEC88 and BeginTiling/EndTiling arguments, and the
sync/event entries 8839CB48/88390708/883A4D48.

### Next in phase 0

1. Remaining argument layouts: the constant setters, the draw variants 883A76E8/883A8190, the
   non-inline state setters, 883988B0, BeginTiling/EndTiling.
2. Object layouts: texture/surface/vertex+index buffer/shader headers (D3D resource headers with
   their fetch constants), and the device fields not yet mapped.
3. The fence protocol (device+10896 GPU progress, swap/vblank) for phase 4.

## Phase 1: recorder (started 2026-10-29)

`tdu2-sg/src/tdu2_recorder.cpp`: entry hooks on the indexed, auto and UP draws, Resolve,
SetSurfaces, Clear, BeginTiling and EndTiling (`config/testdrive2_dll_hooks_fixed.toml`). For now
it logs guest swaps N..N+2 (`--tdu2_record_dump_frame=N`); the decoder logs the same swaps
(`--fh1_draw_dump_frame=N`, first-pass draws with window offset and bin select), compared
offline (`runs/p1_road_dump`).

First comparison (4K street, 3 frames, ~5,220 API draws a frame): every recorded indexed draw is
in the decoder's stream with the same primitive, count and index address (5,115/5,115, order-free);
render target and depth registers match on all aligned draws; shader addresses match once the
vertex/pixel slots are the right way round (fixed). Differences left: (1) the decoder's frames
start a frame or two behind the guest swap count, so frames must be aligned by content; (2) draws
with no pixel shader (depth only) show the decoder's last loaded one, the recorder's null is right;
(3) some XDK rectangle draws use another vertex shader variant: the recorder must read the
variant the XDK selects (from 883BE810's variant index) instead of variant 0; (4) ~860 one-vertex
point draws and some rectangle draws a frame exist only on the decoder side: XDK-internal draws
(clears, resolves, fences?) to identify.

Next: the variant selection, the decoder-only internal draws, then recording full state (dirty
groups of the device shadow: constants, fetch constants, render state runs) into frame lists for
phase 2.

### Phase 1, verification closed (2026-10-29)

- **Vertex shader variant**: sub_883BE810 loads variant 1 when the vertex shader object's flags at
  +872 have 0x20, else variant 0 (a check against the current pixel shader, 883BE6C8, decides only
  whether a reload is needed). The recorder now reads the variant that way.
- **Decoder-only draws**: ~290 one-point draws a frame, in blocks of 24 right after resolves
  (the depth resolve of the scene and post-processing resolves), still bound to the previous
  pass's shaders and surfaces, clipping disabled, no memexport. They write nothing: the executor
  skips ~306 draws a frame as `draw_skipped_without_effect`. Not emitted by any of the 20 draw
  packet writers' immediates; XDK housekeeping around resolves. **v2 ignores them.**
- The other decoder-only draws are the XDK's own clear quads (sub_883AFC60, ~40 a frame; v2 does
  clears itself) and rectangle draws of the mip/post passes.
- 8839CB48 (12 a frame) is SetShaderGPRAllocation (SQ_PROGRAM_CNTL GPR split), not a draw.
- None of the other draw-packet writers (883900E0, 88394D48, 88394EA8, 8839AA20, 8839ADA8,
  883A7BD8, 883A89D0, 883A8E48, 883B8ED0, 883B9028, 883BB418, 883BB590, 883C28D8, 883C3728,
  883C7490, 883C74F8) run per frame.

**Result**: the recorder sees every draw that affects the image, with matching primitive, count,
index data, shaders and render targets. Next: record each draw's full state (dirty groups of the
device shadow: VS/PS constants, fetch constants, render state runs, bool/loop constants) into
frame lists - the input phase 2 draws from.

### Phase 1: the device shadow is the draw state (2026-10-29)

Per-draw checksums of 11 register ranges (VS/PS constants, fetch constants, bool/loop, the seven
context runs; `tdu2-sg/src/tdu2_state_regions.h`) from the device shadow at the draw call's entry
(`RECSTATE`) against the decoder's register file at the draw (`DRAWSTATE`), then every value of
one draw (count 378; `--tdu2_record_dump_values_count` / `--fh1_draw_dump_values_count`), paired
by frame (`runs/p1_road_values`): **20 of ~2,400 registers differ**, all explained:

1. **Shader literal constants**: the high float constants (e.g. 0x43EC-0x43FD for the VS,
   0x47F1-0x47FF for the PS) are written by the XDK when it loads a shader, from the shader
   object, not the shadow: the recorder must add them from the bound shader objects.
2. **Fetch constant type bits**: dword 0 bits 0-1 of each fetch constant (texture 2, vertex 3) are
   set as the XDK sends them; the recorder adds them from the slot's use.
3. **Draw-derived registers**: 0x2102 (index offset / max index) comes from the draw's arguments.

Corrected run lengths: 0x2000 run 18 registers, 0x2380 run 12 (the next device fields are not
registers). Constants differ between frames (camera matrices), so comparisons must pair the same
frame (the decoder runs a frame or two behind the guest swap count).

**Phase 1 conclusion**: a draw = device shadow (11 ranges above) + bound shaders' microcode and
literal constants + fetch type bits + the draw arguments + render target surfaces. Next: the frame
list format (dirty-range deltas per draw, shader/surface/texture references) and recording it
every frame, then phase 2 draws it.

### Phase 1 done: frame lists (2026-10-29)

`tdu2-sg/src/tdu2_frame_list.h` (format) and `tdu2_recorder.cpp` (`--tdu2_record`): each guest
frame becomes a word stream: kFrameBegin, kRegisters (deltas: VS/PS constants by the device's
dirty masks - MSB first, a bit = 16 registers - the other ranges by comparison with a mirror),
kShader (microcode address and dword count, when the bound object or vertex variant changes),
kDraw (indexed: prim, base vertex (0x2102), start, count, index address and size; auto; vertices:
the data copied from the command buffer space BeginVertices returned, taken by a hook right after
its only caller, 889BE6D4), kResolve (flags, rect, destination fetch constant, point, level,
slice), kClear (flags, color, depth, stencil, rect), kBegin/EndTiling, kFrameEnd. State is synced
at every recorded call's entry (the XDK's own flushes inside clears and resolves consume the dirty
masks). Pointer-following reads are fault-safe (SEH) and logged.

4K street (`runs/p1_road_record5`): ~5,250 draws a frame recorded, `--tdu2_record_check` (mirror
vs device shadow at every draw): **0 missed registers**; ~185,000 words (725 KB) a frame;
recording ~1.7 ms a frame without the check (~4.3 ms with it); 120 fps held. Not yet in the
lists: shader literal constants (from the shader objects) and fetch constant type bits (both
known from the register comparison); size and cost get optimized in phase 5.

**Phase 2 next**: hand frame lists to a Vulkan backend that draws them into host images (scene
first), compared against the ShiftGlue path's output.

## Phase 2: first light (started 2026-10-29)

Approach: a backend that reads frame lists and **reuses ShiftGlue's shader translation, texture
loading/untiling and vertex/index preparation**, but replaces what costs: no PM4 decoding (frame
lists instead), no EDRAM emulation (render targets as plain images per surface: no tile
ownership, transfers or resolve shaders), no tiling passes (the scene drawn once at full height).
During phase 2 it runs beside the regular path, which still draws the visible frame, so the two
images can be compared.

**Step 1 done - the hand-off**: `rex/system/native_frames.h` (in rexruntime, linked by both the
game module and the GPU plugin) holds the frame list format (moved from tdu2-sg; the recorder's
builder in `tdu2_frame_list.h` uses it) and Publish/Latest. The recorder publishes each complete
frame; `rex::graphics::vulkan::NativeV2` (`src/graphics/vulkan/native_v2.cpp`, `--native_v2`,
called at the swap) takes the latest and walks it. 4K street (`runs/p2_road_channel`): every
frame arrives (0 skipped, 0 malformed); per frame ~5,250 draws, 151 resolves, 20 clears, ~915
shader changes, ~88,000 register words.

Next: native render targets (an image per surface - RB_COLOR_INFO / RB_DEPTH_INFO base and format,
at the output scale), then replaying draws through the shader/texture/vertex code into them, the
scene first.

### Phase 2: first light (2026-10-29)

`--native_v2` (with the title's `--tdu2_record`): the decoder's own draws are dropped
(`VulkanCommandProcessor::IssueDraw` returns early unless `native_replaying_`); at the swap,
`NativeV2::Impl::Replay` starts from the decoder's register file (state the XDK sets once),
writes the frame lists' ranges (its own copy across frames, fetch type bit 2 added where missing),
forces PA_SC_WINDOW_OFFSET 0, loads shaders by address (`CommandProcessor::NativeLoadShader`),
and issues each draw through `IssueDraw` (indexed: VGT_DMA_BASE/SIZE, VGT_INDX_OFFSET = base
vertex, 8in16/8in32 indices; auto: VGT_INDX_OFFSET = start); clears go to
`Fh1NativeExecutor::NativeClear`. The executor's **native targets** mode
(`SetNativeTargets`): no tile claims (so no transfers), no XDK clear brackets or mip learning,
720-row images. The swap shows the color surface most native draws went to
(`GetNativePresentSurface`; needs `--pinyon_shift_fh1_source_presentation=false`).

4K street (`runs/p2_first_light3`): every frame replayed, ~5,260 draws a frame, 0 failed, 120 fps
held; draws land on the main scene surface (0/16/2x/c0, ~4,160), the reflection map (0/4/1x,
~550), the shadow map (0/10/1x/c14, ~300) and others. The picture shows real roadside vegetation;
a large full-screen triangle and dark/missing areas remain. Known gaps to close next: shader
literal constants (from the shader objects), BeginVertices draws (92 a frame; need their vertex
data in a buffer), resolves (phase 3: textures built each frame are empty), and checking the
present path's format handling.

### Phase 2: shader literal constants (2026-10-29)

The XDK loads a shader's literal constants with the shader (`sub_883BE588`, called from the
shader set functions): the shader's constant block is at the pixel shader object's +40 (microcode
base at +24) or the vertex shader object's +872 (base at +32). The block's word at +20 is the
offset, from +20, of a table (its size in bytes at the word before it) of 8-byte entries:
halfword first constant (vec4 index, register 0x4000 + 4 * index), halfword dword count, word data
offset from the microcode base. The XDK sends them as LOAD_ALU_CONSTANT (PM4 0x2F). The recorder
(`EmitLiterals`) writes them as a kRegisters command right after each kShader and into its mirror.
Null shader objects are skipped: guarded reads still fault, and the runtime logs every fault.

4K street (`runs/p2_literals2`): the full-screen triangle is gone; still ~5,230 draws a frame, 0
failed. The scene surface is mostly dark, with some vegetation and small lit pieces, as expected
while resolves (lighting/post inputs) are missing. The shown surface also covers only the top-left
two thirds of the window (present sizing to fix). Note: the boot path (`boot_capture.ps1`) did not
replay in this test (no `Native v2:` lines); use `road_bench.ps1 -To 60` for v2 checks.
Next: BeginVertices draws, then resolves (phase 3), then present sizing.

### Phase 2: BeginVertices draws (2026-10-29)

BeginVertices (`sub_883A76E8`) doesn't put vertices in the command buffer: it allocates them with
`sub_883A9E30(device, dwords, 16)` and sends `0x2102 = 0`, the fetch constants 0x48BA-0x48BF (the
first four from the shadow at device+1896, then **vertex fetch 95** = 0x48BE `physical | 3`, 0x48BF
`0x10000002 | dwords << 2`; not stored in the shadow), three zeros to 0x5000, and an auto-index
DRAW_INDX (prim | count << 16 | 0x80). v2 (`NativeV2::Impl::PutVertices`) keeps a 4 MB guest
physical buffer (system heap), refilled from 0 every frame (256-byte steps), copies each draw's
recorded vertices in (byteswapped to guest order), invalidates those pages in shared memory, and
draws with fetch 95 pointed at them and VGT_INDX_OFFSET 0.

4K street (`runs/p2_vertices`): 92 BeginVertices draws a frame, 0 failed, buffer never full;
~5,270 draws a frame. They mostly go to an 80x720 surface (0/1/1x/c0, likely a luminance or
small UI step). The scene surface is still mostly black (a tail light and a dotted spinner visible):
resolves are the main gap. Next: phase 3 (resolves as copies into the textures later passes read).

## Phase 3: resolves (started 2026-10-29)

### Resolves as the XDK sends them

The XDK Resolve (`sub_883AC948`) writes, per call: context registers (RB_SURFACE_INFO/COLOR_INFO,
depth control, a viewport over the rectangle, RB_COPY_CONTROL 0x2318, RB_COPY_DEST_BASE/PITCH/INFO
0x2319-0x231B, ...), its own shaders (IM_LOAD_IMMEDIATE), RB_MODECONTROL 0x2208 = 6 (copy), vertex
fetch 0 at a 3-vertex rectangle (6 dwords), a DRAW_INDX_2 rect list (initiator 0x00030088), then
resets 0x2318/0x231B. The recorder (`TakeResolveCommands`) reads those command words at the next
hooked call (device+48 = the last command word written) and appends to kResolve: the initiator,
the (register, value) writes before the draw, and the rectangle's vertices. NativeV2 `Resolve`
writes them (fetch 0 pointed at a copy of the rectangle in its vertex buffer, window offset 0),
issues the copy draw (`IssueDraw` -> `IssueCopy` -> executor `NativeResolve`) and puts the touched
registers back. The executor's native-targets mode resolves from the surface itself
(`GetResolveSources`: storage-format key, no tiles) and clears without tile claims.

The swap now shows the front buffer as the game resolved it (the surface override is
`--native_v2_present_surface`, debugging only).

### Shader loads come from the command words

Stretched geometry had one cause: the XDK patches a vertex shader's fetch instructions for the
vertex declaration in place (`sub_883BE6C8` -> `sub_883BD908`), or, when the GPU may still use
the shader, into a copy in the command ring (`sub_883BE428`) that it loads instead (~3% of draw
keys on the street). So the recorder no longer derives shaders from the bound objects: after each
draw (`TakeDrawCommands`) it reads the IM_LOAD / IM_LOAD_IMMEDIATE packets (kShader, now with the
microcode inline: the ring is reused once the GPU has read it, before the replay) and
LOAD_ALU_CONSTANT (literal constants -> kRegisters, also into the mirror), and inserts them before
the draw. A load counts only if its size equals the bound shader object's (taken at the draw:
the game sets the next draw's shaders before the next hooked call), which drops loads read past a
command buffer jump (a garbage shader crashed the SPIR-V translator). NativeV2 keeps one guest
copy per distinct microcode (16 MB arena, restarted between frames once 3/4 used).

Also: after a BeginVertices draw, vertex fetch 95 (the XDK's stream 0) goes back to the frame
list's value - the decoder dump (DRAWDUMP/RECDUMP now print fetch 95, index size and offset)
showed the next draw uses the shadow's value.

4K street (`runs/p3_loads5`, vs `runs/p3_reference`): the scene matches the regular path (sky,
buildings, power lines, guardrail, road, car); 5,300 draws, 152 resolves (0.7 failed), 0.6 loads
rejected and 8.6 draws without readable command words a frame; ~108 fps (frame lists grew to
1.25 MB/frame with the microcode; recording ~2 ms/frame). Left: a black band across the screen at
the tiling split, yellow patches on the car, occasional dark blocks, most of the HUD missing,
and the frame list size (dedupe microcode in the recorder).

Tools: `tools/sampler/dumpstack.exe <dmp>` lists a minidump's crashing thread stack and exception
records left on it (dumps land in %LOCALAPPDATA%\CrashDumps; lldb lacks a DLL here). Run v2
checks with `boot_capture.ps1 -Backend vulkan` (without it the run uses D3D12 and v2 never runs)
or `road_bench.ps1`.

### Phase 3: tiled resolves, fetch constants, comparing with the decoder (2026-10-29)

- **Black band (rows 368-383):** inside BeginTiling/EndTiling the game resolves each tile's rows
  (0-384, then 368-720); the last pair also clears. On the Xbox each piece belongs to its tile's
  pass, so the first piece's clear never reaches the second piece's rows; on one full-height
  surface it did. The executor now defers native resolve clears
  (`FlushNativeResolveClears`) until the next draw or clear in the frame list (register and
  shader changes between the pieces don't end the run). Fixed.
- **Per-draw comparison:** with `--native_v2 --fh1_draw_dump_frame=N` the decoder still dumps the
  guest's own draws (`DumpDrawState`, before the native v2 early return) and the replay's draws
  are dumped as `DRAWSTATEV2`/`DRAWDUMPV2`/`DRAWVALV2`; `runs/compare_states.py` (run in a run
  folder) matches draws by prim/count/index address/surface and counts differing register
  regions. First result: fetch constants differed in 75% of draws, SQ program settings (0x2180)
  in 7%.
- **What the XDK sends vs the device shadow:** the shadow's texture fetch slots are not what
  the XDK sends, the program settings come with the (patched) shader loads, and the fetch type
  bits vary (the replay's old "add texture type 2" was wrong: grey lamps came back without it,
  but the road needed the real values). The recorder now tracks the last shadow value it saw
  (`shadow_seen`) apart from the frame list state (`mirror`): shadow changes are emitted as before
  (the constants keep their dirty masks), and the draw's command words add what the XDK really
  sent: type-0 / SET_CONSTANT writes in the frame lists' context ranges and fetch constants, and
  LOAD_ALU_CONSTANT blocks not read from the device itself (those are the shadow's, already
  covered, and read too late at the next call). Window and scissor registers stay out: the XDK
  also sets them where nothing is recorded (capturing them clipped later passes to 256x256).
  After: fetch differences 11,600 -> 4,800 draws, program settings ~0 (remaining fetch and vertex
  constant differences are partly frame-to-frame motion; not yet separated).
- A draw's command walk counts only if it ends exactly at the last word written (else its loads
  are dropped: ~8 draws a frame).

4K street (`runs/p3_ckpt2`): scene matches the reference (lamps, tail lights, road, buildings,
birds, traffic). Left: HUD (the minimap frame shows another car's render instead of the map;
speedometer, banner and odometer missing), a dark band of distant geometry at the horizon, and
**intermittent device loss** (~half the runs, ~30 s in, not with `--vulkan_diagnostic_checkpoints`
so far; next: catch one with checkpoints on). Frame lists 1.4 MB/frame, recording 2.3 ms/frame.

### Device losses fixed (2026-10-29)

Cause: command-word walks that crossed a command segment switch. When the XDK runs out of room it
moves to another segment (device+48 jumps), and a walk from the draw's pointer to the next call's
read the stale words in between as commands - vertex floats became fetch constants (fetch 95 =
BF800000 BF800000), texture fetches pointed at nothing, index buffers were too short, and one run
asked for a 13.5 GB scratch buffer (18.5 GB GPU memory against a 14.3 GB budget) before the
device was lost. `--vulkan_diagnostic_checkpoints` hid it (NV checkpoints serialize the GPU and
change timing; `--vulkan_checkpoint_details=false` drops their per-draw strings).
Fix: the recorder keeps the segment limit (device+56) at the draw/resolve and drops the walk if
the limit differs at the next call (plus the walk must end exactly at the last word written).
Result: 8 of 8 street runs without a loss and with none of the bad-state warnings (they also
showed up in surviving runs before); ~119 fps; ~9 draws a frame without readable command words.
The HUD is now absent entirely (before it was partly drawn from garbage state) - next.

### HUD round (2026-10-29)

- **Texture type bits:** the XDK sends texture fetch constants with type 2; the device shadow
  keeps them without. The recorder already took the sent values from the draws' command words,
  but a later shadow difference overwrote them. Rule (`EmitDeltas`): in the fetch range a shadow
  value that differs from the frame list's only by missing type bits doesn't replace it. With
  `compare_states.py` fetch mismatches went ~10,000 -> ~480 draws (sample), pixel constants
  ~4,100 -> 3. (`runs/compare_values.py <count> [surf]` diffs one draw's full values.)
- **The frame's last resolve (HUD onto the front buffer):** per frame the game clears, draws the
  HUD (~100 draws on the 1280x720 1x surface) and resolves to the front buffer texture right
  before the swap. The swap usually starts a new command segment, so the segment check dropped
  that resolve's words. Resolves now read their own words up to the copy draw in the old segment
  (`resolve_limit + 0x400`). The minimap frame and its line show again.
- Tried and reverted: walking the command words after clears/resolves/tiling calls (captured state
  that broke frames: black first tile, blank or color-corrupt frames); keeping resolve register
  writes across a run of resolves or for good (a later pass drew into the front buffer).
- A draw whose words can't be read (~9 a frame) gets the bound objects' shaders instead of
  keeping the previous draw's.
- The "N vertices ... index buffer only containing 4/12" warnings come from another thread's
  processing of the guest's own commands, not the replay (checked), and also showed before.

State (`runs/p4_fb8`): stable street frames (12 of 12 clean shots in the last runs, one stray
white line), ~120 fps. HUD: the minimap frame and line draw; its map, the speedometer, the
objective banner and the odometer don't. The HUD draws' state now matches the decoder (except
RB_SAMPLE_COUNT_ADDR), so next: where their textures come from (likely small render targets
resolved earlier in the frame, or CPU-written textures) and whether those reach the texture cache.

### HUD round 2: clears, quad helper, flicker (2026-10-29)

- The decoder's extra rectangle-list draws (~40 a frame on HUD and post surfaces) are the **XDK
  clear's quads**: `sub_883AFC60` is a quad helper called only from `sub_883AFF18`, which only
  the XDK clear (`sub_883B0170`) calls. A hook recording them as draws (tried) doubled the clears
  and made frames flicker; removed. The replay's native clears now honor the clear's first
  rectangle (`NativeClear(..., rect)`; the recorder already kept it) instead of clearing the
  whole surface.
- `SET_CONSTANT` type 4 (registers) in a draw's words is captured like type-0 writes (frame list
  context ranges only).
- Tried and reverted: putting the words after a draw packet after the draw, or leaving them out -
  both brought back black first tiles. Everything in a draw's range still goes before it (not
  understood; noted in `TakeCommands`). Shader loads after the draw packet are dropped.
- **Flicker check:** the user sees short flashes the 4-shot captures miss. `runs/frame_check.py`
  (in a run folder, after a capture with many shots) flags frames with black halves or blank
  frames; on `p4_setc` (bad build) it flags 3 of 6.

State (`runs/p4_rect`, shots every 2 s from 40 to 80 s): 0 of 21 flagged, no stripes; ~120 fps.
HUD: the minimap frame and line draw; its map, the speedometer, the banner and the odometer
don't. Next: the HUD sub-image passes (full-screen triangles on 320/640/160-wide surfaces,
resolved to small textures the HUD quads sample) - check their inputs and resolves.

### Flicker (2026-10-30)

- **Measuring it:** `boot_capture.ps1 -BurstAt S -BurstFrames N` grabs N window frames back to
  back (960x540, ~13 a second, so ~1 game frame in 9); `runs/flicker_check.py` flags a frame
  that differs a lot from both neighbours while they match. Street, 200 frames: regular path 0
  flashes; v2 before this round 12 (blue/black frames, broken frames, HUD toggling). Counts vary a
  lot run to run (one build read 2, the next 11 with no relevant change) - compare several runs.
- **Blank/black frames:** the front buffer resolve (and the 09796000 copy) failed when the XDK
  switched command segments at the start of the resolve. Hooks on the segment switch
  (`sub_883AACE0` entry: old segment's last word; 883AADCC: new write pointer) let the recorder
  read a call's words across up to 4 switches (`CommandRanges`). Draws without readable words:
  ~9 -> 0 a frame; resolves failing ~1.6 -> 0.2 a frame. The big flashes are gone in the samples.
  (Hooks added to hooks_fixed.toml need `gen_probes.py runs/p1_empty.txt` and a rebuild before
  they exist - one test ran without them.)
- **Still flickering:** the HUD's minimap box comes and goes between frames (~10 of 200 samples).
  ~0.2 resolves a frame still find no range (a segment change the hook doesn't see, or more
  switches than expected; a fallback walking the old segment didn't change the count).
- Tried and reverted: showing the frame's last resolve destination at the swap (the front buffer
  alternates between two textures) - it shifted the picture (texture object size) and didn't stop
  the HUD toggling.
- Title screen and menus: not checked yet.

### Flicker, continued (2026-10-30)

- **Resolves:** the ones still failing had one segment switch, but the walk bound (64 KB) was
  too small - the swap's words follow the frame's last resolve. Bound raised to 1 MB for
  resolves (the walk stops at the resolve's own draw). Failed resolves: 0.2 -> 0.0 a frame.
- **Shader loads after a draw packet** (for the next draw) now go after the draw, checked
  against the next call's bound shader sizes (a clear or resolve has none, so the XDK's own loads
  are still dropped). No measurable change.
- **Remaining flicker, measured over 3+ runs of 200 samples:** big flashes (one mesh stretched or
  black, sometimes several frames running) ~1-3 per 200; the HUD minimap box toggling ~3-8 per
  200. Single-run counts are noisy: compare several runs. (One run with
  `--vulkan_async_shader_translation=false` had no big flashes, but that switch is inert by
  default - async translation also needs `vulkan_async_pipeline_no_placeholder` - so it was luck.)
- The HUD is drawn every frame (~100 draws to the 1280x720 surface in every replayed frame), so
  the minimap box toggling is draw state (stencil masking is the first suspect: a stencil-only
  clear, flags 0x20, comes right before the HUD), not missing draws.

### Flicker, round 3 (2026-10-30)

User report: the whole screen flickers very fast, "like black frame insertion".
- **Loop constants:** the HUD minimap box draw differed from the decoder only in loop constant
  15 (0x4917: real 4, replay 0 - a zero loop count skips the shader's loop). The recorder now
  also takes bool/loop constants (0x4900-0x4927) and SET_CONSTANT types 2/3 from the draws'
  command words.
- **Ruled out:** front buffer mismatch at the swap (the frame list's last resolve destination
  equals the swap's texture in 600 of 600 frames; a swap override keeps them equal, address only)
  and a CPU data race (stream 0 vertex and index data fingerprinted at record and at replay: 0 of
  ~3.1M draws changed in steady state).
- **Measured (5 runs x 200 samples):** big flashes 0-4 per run (one mesh drawn as giant
  polygons - white/stretched or black, covering most of the screen: the "BFI" flicker), small
  flashes 3-7 (frames that look like the in-between image: brighter sky, other tone, no HUD -
  not just the minimap box).
- Next: (1) the small ones - what makes the swap show the pre-HUD image (both go to the same
  front buffer texture: texture cache staleness or ordering at the swap?); (2) the big mesh -
  identify the draw (it is the same mesh each time; not data, so state for that draw in that
  frame).

### Flicker, round 4 (2026-10-30)

Measured with 500-frame bursts (`flicker_check.py` now prints big/small counts), several runs
each - 200-frame single runs were too noisy to judge changes.
- **Replay inside its frame:** `NativeV2::OnSwap` now runs at the start of `IssueSwapImpl`, before
  `SharedMemory::OnGuestFrameEnd` and the executor's `OnSwap` close the frame (it ran after them).
  Big flashes (one mesh as giant black/white polygons - the whole-screen "BFI" flicker): 10 and 3
  per 500 before -> 0, 0, 0, 2 after.
- **Paired frame lists:** the replay at the decoder's swap s takes frame list s - 1
  (`native_frames::Find`, last 8 kept) instead of the newest; it was the same list in practice
  (s and s + 1 are never published yet). Kept: it is the right pairing.
- **Ruled out for the small flashes:** occlusion queries (`--occlusion_query_enable=false`: same
  counts) and direct resolve writes to outdated textures (`--fh1_direct_resolve_outdated=false
  --fh1_resolve_bounded_image_writes=false`: same).
- **Small flashes (9-18 per 500):** the swap shows the front buffer as it was after the first
  post-processing resolve of the frame (different grading over the whole image, no HUD) instead of
  the final one - the game writes that texture three times late in the frame (two post passes,
  then the HUD frame). Next: why the swap's texture is sometimes that first version.

### Flicker, round 5 (2026-10-30)

- **Draws dropped as empty resolves:** ~2 game draws a frame ran while RB_MODECONTROL was still
  in copy mode (left in the frame list's state), so ShiftGlue took them for resolves, found no
  rectangle (fetch 0 was a texture) and dropped them (`resolve_empty`, never seen on the regular
  path). The replay now forces color/depth mode for game draws (`copy_mode_draws` in the log).
- **Window scissor:** the replay opens PA_SC_WINDOW_SCISSOR at the start of each frame (it was
  whatever the decoder processed last). Didn't change the counts but is right.
- **Ruled out for the small flashes** (swap shows the first post-process version of the front
  buffer): turning off resolve-to-texture writes (`--fh1_resolve_to_textures=false`), and a
  missing barrier between the replay and the swap's texture load (ending the submission after
  the replay). Still 9-22 per 500 samples; big flashes 0-1 per 500.
- Next for the small flashes: trace, in a flagged frame, which texture (key, last load, last
  direct write) the swap reads, versus the three resolves into it that frame.

### Flicker, round 6: frame boundaries (2026-10-30)

- **The pre-HUD frames:** ~3% of frame lists had only 2 of the 3 resolves into the swap's
  texture, and their last resolve went elsewhere: the frame's final (HUD) resolve was in the next
  list. Lists started when the guest swap count changed, which moves at times that cut some
  frames before their last calls. Frames now end at the game's present: a recorder hook at
  `883AE258` (in `sub_883AE250`, after its entry probe) counts presents, and lists are numbered by
  them (`Recorder::presents`; the decoder's swap s still replays list s - 1). Every frame now has
  its 3 front buffer resolves ending with the final one; small flashes 9-22 -> 0 per 500 samples
  (4 runs).
- **Left:** ~0-3 big flashes per 500 samples, single frames: the giant black polygons mesh, and
  once the sky drawn as flat grey/cream/olive blocks. Then the textured HUD.

### Flicker, round 7 (2026-10-30)

- **Data blocks in the command ring:** some draw walks still stopped early: the XDK's ring
  allocator (`sub_883A9E30`) places data (vertex floats, a 3-word block header) between command
  words. Hooks on its entry (dwords) and only return (`883A9F14`, the block) let the walks skip
  those blocks. Draws without readable words ~0.4 -> 0.0-0.2 a frame.
- **What is left** (1-3 big flashes per 500 samples): a group of large background meshes drawn
  untextured over the sky (flat grey/cream/olive panels) or as stretched white walls, one frame.
  Ruled out: draw state (a check comparing every draw's register groups and shaders with the
  frames before and after found no one-frame differences over ~4,800 frames with the car still),
  streamed pages (`--gpu_stream_dynamic_pages=false`: no better). Likely data reused by the game
  after the decoder signals a mid-frame fence but before the replay (at the swap) draws with it -
  phase 4 (v2 writes the fences) addresses that class directly. Parked until then.

### HUD fixed (2026-10-30)

- The HUD draws were all in the frame lists with the same state as the decoder's (constants
  included); the HUD quads use a stencil test (RB_DEPTHCONTROL C0700261: stencil EQUAL, ref 0 -
  RB_STENCILREFMASK 0000FF00) after a stencil-only clear. Presenting the 1280x720 surface directly
  (`--native_v2_present_surface --native_v2_present_key=32768`, new debug option: a packed
  surface key) showed the quads never landed; with stencil testing off they all appeared.
- Cause: the recorder took the clear's stencil value from r8. In `sub_883B0D98` (Clear) the float
  depth in f1 takes r8's argument slot, so the stencil is r9 (`mr r27,r9` ... `mr r8,r27`). Every
  replayed clear wrote a garbage stencil. Fixed: the banner, the minimap (frame, map, icons),
  speedometer, odometer and the in-world distance marker now draw as on the regular path.
- Also: the resolve output dump works with `--fh1_resolve_dump_dir` only on a path without spaces
  (the launch arguments aren't quoted): use the scratchpad.
- Flashes unchanged by this (1-5 big per 500 samples): still parked for phase 4.

### Tiling passes replayed per tile: horizon and shadows fixed (2026-10-30)

- **What the black void was:** a dark, half-transparent rectangle over the far road and fields
  (screen rows ~335-368), and the dynamic shadows missing everywhere. Both came from the main
  scene's predicated tiling pass (2 tiles: 0,0-1280,384 and 0,352-1280,720). The game draws the
  scene, then post-processes inside the pass (depth-based shadows/fog, a composite), resolving each
  tile into **tile-local textures**: the depth scratch `08E46000` and `08380000`/`06F80000` are
  1280x384, and the second tile's resolve lands on the first tile's rows. Replayed once at full
  height, the passes read the second tile's data for the whole frame.
- Not the cause: the 384 single-point draws a frame the decoder sees and v2 doesn't
  (`auto prim 1 count 1`): they are the XDK's GPU cache invalidation (`sub_88394D48`: an inline
  5-instruction vertex shader in memexport-only mode, `SQ_PROGRAM_CNTL` 0x07000000, then a cache
  flush event), called through function pointers. No-ops on the host.
- **Recorder:** `kBeginTiling` now carries the tile count and rects (BeginTiling r5/r6); the
  `kEndTiling` command waits until the first call not made from inside EndTiling (`lr` in
  883AF160-883AF610), so the per-tile resolves EndTiling makes itself are part of the pass.
- **Replay (`ReplayTiled`):** the commands from BeginTiling to EndTiling run once per tile, each
  tile starting from the state the pass started with (frame list registers, register file,
  shaders). On the **tiled surface only** (pitch = tile width) draws, clears and resolves get the
  tile's window offset (-(x1 & ~31), -(y1 & ~31), as the XDK stores it) and scissor (the tile rect);
  the pass's small post-processing targets (160/640-wide) get no offset and the whole surface, as
  the decoder's dumps show the XDK sets them. Each resolve runs in the tile its rectangle is in.
  The executor's untile band is off meanwhile (`SetNativeEdramTiles`): the tile sits at the top of
  the surface as in EDRAM.
- **Later tiles' resolve destinations:** the XDK moves a later tile's `RB_COPY_DEST_BASE` down by
  the tile's rows (a predicated write the frame lists don't have: the decoder showed `091DE000`
  where the list had `09026000`, `08E46000` for `08C8E000`, `06F80000` for `06DC8000`). The replay
  adds rows x pitch x bytes per pixel (the offset is whole 32-row tiles). Without it the second
  tile's resolves overwrote the top half.
- Result (`runs/p14_dest`, 4K street): the frame matches the reference - horizon brightness 108.3
  (reference 108.6, before ~6-10), the far road and fields drawn, pole and tree shadows back, HUD
  complete. Cost: the scene's draws now run twice (~9,400 replayed draws a frame vs ~5,000):
  ~105-108 fps at 4K vs ~120 before. Phase 5 can skip draws outside a tile (the guest's own
  predication does that).
- Flicker: 6 and 1 big flashes per 500 samples (`p14_burst1/2`), the same range as before; the
  flash frames show the god-ray mask image (silhouettes, light shaft, lower third black) in place
  of the frame - the frame-timing class parked for phase 4.
- Debugging: `--native_v2_debug_tiles` (0 tile by tile, 1 one tile over the whole surface, 2 no
  tiling passes, 3 without the tile scissor, 4 without the later tiles' resolves). The decoder's
  resolve dump lines now carry the V2 tag, window offset, mode, surface, scissor, copy control,
  destination pitch and the rectangle's vertices; draw lines carry the window scissor.
  `runs/tile_seq.py <swap> [v2]` prints a frame's draws and resolves compressed;
  `runs/v2_shot.ps1 -Name X` takes a 4K street shot with the horizon number and a compare sheet.

## Phase 4: fences (started 2026-10-30)

- **Fence waits measured** (hook `tdu2_rec_fence_wait` on `sub_883AB0C0`, logged by caller in the
  recorder's 5 s line): on the street the game waits once a frame, in present (`883AE850`), on a
  fence issued before that frame's present, and always spins. No mid-frame waits (the segment
  switch and ring allocator callers never waited there).
- **v2 holds fence writes** (`--native_v2_hold_fences`, default on): `EVENT_WRITE_SHD` writes the
  decoder reaches after a guest draw of the frame are queued (in order) and written right after
  that frame's replay is recorded; writes before the frame's first draw (the present's own) go
  through. An idle valve writes them anyway after the decoder sits idle
  `--native_v2_hold_fences_idle_ms` (20) so a wait inside a frame can't hang. Street: ~8 writes a
  frame held, ~2 direct, 0 valve releases, no hangs, picture and fps unchanged.
- **The flashes are not fences or data reuse.** Big flashes per 500 samples with held fences 4/3/2
  (before 6/1). Also ruled out: index data changing between recording and replay
  (`--tdu2_record_hash_indices`: indexed draws carry an index hash the replay checks; 0 of ~3.6M
  changed), async shader compilation (`--async_shader_compilation=false`: 4/9), direct resolves
  into textures (`--fh1_resolve_to_textures=false`: 5/5), the swap racing the previous present
  step (never pending). The regular path with the recorder on: 0/0. Presenting v2's scene surface
  directly (`--native_v2_present_surface`) still flashes (10/5): the scene surface itself shows
  frames with the world geometry missing (black, only the car) or a dark diagonal overlay. So the
  flashes are in how v2 draws the scene in some frames - next to find (per-draw checks on a
  flashing frame: which draws are missing or failing, depth/stencil state at the scene's start).
- Flash types seen in final frames: washed-out exposure, the god-ray mask image, black scene with
  HUD, stretched grey/white panels.

### Flash hunt (2026-10-30)

Measured with 500-frame bursts (`flicker_check.py`), which vary a lot run to run (0-16 on one
build): only several runs per variant mean anything.

- **Not a GPU race:** `--vulkan_diagnostic_checkpoints` (serialized GPU) still flashes (3/8).
- **Frame list shapes are stable** (`--native_v2_debug_signatures`, `runs/sig_outliers.py`): no
  one-frame structural outliers; the resolve count switches between 149 and 153 for long stretches
  (game modes), and an occasional extra 64x64 resolve is the game's.
- **Found: the game rewrites vertex buffers before the replay.** `--tdu2_record_hash_vertices`
  (draws carry hashes of each vertex buffer's first 4 KB and of each texture's first 4 KB; the
  replay rehashes the ones its shaders use) caught fetch slot 94 buffers (per-object dynamic
  streams, 320 B-111 KB) changing between the draw and the replay at the swap.
  - **Early replay** (`--native_v2_replay_early`, default on): a frame list is replayed as soon as
    it is published (checked every 128 decoder draws and when the decoder is idle), never past the
    frame the decoder is in; the swap then only presents. All frames replay before their swap; the
    held fences become unnecessary (0 held). The front buffer override moved to the swap (per list).
  - Some slot 94 buffers still change inside the frame (after the draw, before the present).
    `--tdu2_record_copy_dynamic_vertices` copies them into the frame list (`kVertexData` after the
    kDraw; replay draws from the copy when the fetch constant still names the buffer). Every
    buffer: ~700 MB/frame; those seen changing: ~2 MB/frame (-10 fps); by 64 KB region: ~68 MB.
    None reduced the flashes measurably, so it is **off** by default.
- **Draws without readable command words** (~0.1/frame) were drawn with the bound shader
  object's current variant, which can be the wrong one. `--tdu2_record_drop_lost_draws` (default
  **on**) leaves them out for that frame (count 0): big flashes 0/1/0 in one set of runs, but
  0/2/7/3 in the next - not conclusive.
- **Per-draw state is the same in flash frames** (`--native_v2_debug_glitches`: per draw, VS
  constants, fetch constants, context registers 0x2000-0x23FF and shaders compared with the frames
  before and after; no one-frame difference while flashes happened). Textures the vertex shaders
  read never changed (the PS ones that did are the frame's own resolves).
- **What is left:** big black (sometimes white) triangles over the world, drawn under the player
  car, for one to a few frames, about as often as before. Inputs checked so far look identical;
  next: catch one in a frame dump (draw dump of the frame + the decoder's) to see which draw it is
  - likely data not covered by the samples (buffers beyond their first 4 KB, slots other than 94,
  BeginVertices data) or the god-ray/shadow passes' textures.

### Flash hunt, part 2 (2026-10-30)

- Data checks widened: `--tdu2_record_hash_vertices` now hashes the first 64 KB of every vertex
  buffer and texture (8-byte words, recorder and replay alike); index hashes come with it (draws
  dropped as unreadable show up as false "index data changed (0 indices)").
- Result: one fetch slot 94 buffer of 24,000 bytes (a per-frame object; `04708DC0`/`06308DC0`)
  differs between the draw and the replay in **every** frame, the rest never. Its contents at
  each frame's draw are the same, so the game fills it **after** the draw call: the later read
  (the replay's) is the right one, and copying at the draw (`--tdu2_record_copy_dynamic_vertices`)
  would capture stale data. With 16-sample change detection the copies also exploded while the
  game streamed (200-370 MB/frame, 10-20 fps); requiring changes in two frames in a row copies
  nothing. Copies stay off.
- Bursts (early replay + dropped unreadable draws, no copies): big flashes 0/1/0, 0/2/7/3, 0/4/1
  across sets - still there, rarer than before phase 4 in most sets but not reliably.
- What the flashes look like is unchanged: black spiky triangles over the world, under the player
  car, for a few frames. Every replay input checked matches the recorded frame. Open leads: data
  the game writes after a draw but *after* v2's replay too (the replay at the game's present can
  run before late writes from another thread), buffers past 64 KB, and the shadow/god-ray passes.

### Flash hunt, part 3: the flashes are wrong shaders for a draw (2026-10-31)

Session with the game run hands-free by boot_capture bursts (`-BurstAt 50 -BurstFrames 500`),
0-4 flashes per run throughout; the user then paused launches.

- **Closed from the code**: 883A4D48 is `D3DQuery::Issue` (r4 bit 2 begin, bit 1 end; object
  kind 8/9/10 = event/occlusion/timestamp) and 88390708 only writes an EVENT_WRITE: nothing in the
  game's stream makes the GPU wait for a CPU write. The XDK's in-place shader patching
  (883BE810) runs inside the draw bodies, after the recorder's entry hook. All constant blocks the
  XDK loads from game memory are shader literals (43E0+32, 43F0+16, 47F0+16): no matrices by
  pointer.
- **What the flash frames show** (burst images): the exploding mesh is a *traffic car* (the one
  with the name tag), a moving object; the "sky as flat panels" flash is another case of the same
  thing. The old per-draw glitch check keyed draws by prim/count/index address and compared a
  frame with its neighbours, so moving objects and draws whose count varies were never compared.
- **New checks in `native_v2.cpp`** (debug cvars, off by default):
  `--native_v2_check_data` hashes the vertex buffers and VS textures each replayed draw reads and
  again when the decoder reaches the same frame's dropped draws (`--native_v2_check_data_copies`
  keeps the replay-time bytes to describe the difference). It caught one buffer being written
  between the two reads (a torn vertex) in ~3,000 frames: real but too rare to be the flashes.
  `--native_v2_check_state` digests each draw's register state (VS/PS constants by 16-register
  groups, context, fetch slots, bool/loop, and the bound shaders' microcode hashes) on both sides,
  matched by prim/count/index address/order within the frame, and logs `state check NEW` when a
  draw differs in groups it didn't differ in the previous frame (the full state differs every
  frame in registers the shaders don't use, so only new differences mean anything). Lost draws
  (`tdu2_record_drop_lost_draws`) now keep their count and carry kind bit 8, so they keep their
  place in the order; the replay skips them.
- **Found**: in the flash frames (3 of 4 within 0.1 s), a car's draws replay with a **different
  vertex shader** than the decoder has bound for the same draws. Two recorder causes:
  1. A shader load was rejected because its size wasn't the bound object's (0.0-0.3 a frame;
     logged now as `TDU2 recorder: rejected ...`): the draw kept the previous draw's shader, a
     wrong vertex layout for one frame. The bound objects' sizes don't always describe the loads
     (the variant the XDK picks inside the draw, and draws whose device+12868/12872 objects aren't
     the shaders loaded). Fix: loads *before* the draw packet are the draw's own and are taken as
     written; loads after it (the next call's, or the XDK's own cache-invalidation and clear
     shaders) keep the size rule.
  2. Draws without readable command words (~0.2 a frame) were left out, so a car blinked for a
     frame (the small flashes). Fix: when the bound shader objects are the same as the previous
     draw's, the draw is drawn with the frame list's current shaders (counted as "drawn anyway").
- **Lockstep replay** (`--native_v2_lockstep_draws`, default 512; 0 = whole lists as before):
  the replay is resumable and advances in chunks as the decoder passes the frame's dropped
  draws, kept `--native_v2_lockstep_ahead` (512) draws ahead of the decoder's position (fences the
  decoder writes after its draws let the game reuse data), finishing at the swap. Each chunk
  switches the register file and shaders between the decoder's and the replay's (~4,600 register
  writes a frame, 19 chunks). It reads each draw's data about when the real GPU would have; it did
  not remove the flashes by itself (2 per 500 with it), the shader fixes above are the cause.
- **Outcome (part 4 below)**: the diagnosis (a stale vertex shader on the draws) was right, the
  two recorder "causes" were not. Taking the odd-sized loads before the packet made the flashes
  worse (13 per 500 against 2-4): those loads were stale words the walk read past a segment
  switch the hooks didn't see, and the draws without readable words were the same switch. Both
  changes were removed; the fix is the room hook below.

### Flash hunt, part 4: the unseen segment switch (2026-10-31)

- **Mechanism**: a draw's shader load is written only when the shader changes, so one draw whose
  command words the recorder can't read ("lost", ~0.1-0.6 a frame) leaves the draws after it
  with the previous shader - a wrong vertex layout until the next load. The state check showed
  it directly: the same mesh (same prim/count/index address) lost at the same ordinal in many
  frames, and the draw right after it replaying with a different vertex shader than the decoder's.
- **Why the words were lost** (window dumps `TDU2 recorder: window of draw ...`, with the raw
  pointers: 126 lost windows in two runs, no exceptions): the draw body started in one command
  segment, the XDK's kick `sub_883AACE0` was called from `883A96C0` (inside the room check
  `sub_883A9690`) and did *not* switch segments (pointer and limit unchanged, or the pointer
  aligned up by 4-20 bytes), yet by the next hooked call the limit had changed and the pointer sat
  a few hundred bytes into a fresh 128 KB segment. The room function `sub_883A9F18` took that
  segment (device+15140 = start, +48 = start - 4, +52/+56 = new limits) with no hook watching.
  The recorder, holding one recorded "switch" from the non-switching kick, skipped its limit
  guard and walked stale memory: that is where the odd-sized shader loads (9/24, 117/99 dwords,
  pairs of a previous frame's shaders) and the "resolve after the draw packet" words came from.
- **Fix** (`hooks_fixed.toml`, `tdu2_recorder.cpp`): hooks at the room function's entry
  (`tdu2_rec_room_begin`: old pointer) and exit (883AA040, `tdu2_rec_room_end`: new pointer
  and limit; r3 = 0 means no segment, dropped). The kick calls the same function for its own
  switch (9 of its ~10 calls a frame are inside `sub_883AACE0`): those are the kick's switch,
  recorded once by the kick hooks (`in_kick`). A kick that moved nothing is dropped as a switch
  (a pointer aligned in place stays: the gap holds no commands). `kMaxSwitches` 4 -> 8. Draws
  without readable words: 0.1-0.6 -> **0.0 a frame**; flashes **0 in 3 x 500 frames** (p19_probe2,
  p19_verify2/3; 2-13 per 500 before); ~95-97 fps at 4K with lockstep on.
- **Diagnostics kept**: every lost window (and the first six good ones with a switch) is dumped
  with its pointers, switch records and opcode sequence; `--tdu2_record_dump_frame` unchanged.
  The entry probes of the other XDK pointer-moving functions and the `tdu2_record_accept_before_loads`
  / `tdu2_record_keep_lost_same_shaders` experiments were removed.
- **Lockstep A/B on the final build** (street, standing, 4K, 500-frame bursts): default
  (`--native_v2_lockstep_draws=512`): 0 flashes, 95.7-96.6 fps, 19 chunks and 4,559 register
  switches a frame; `--native_v2_lockstep_draws=0` (whole lists, as before): 0 flashes, 96.6-105.4
  fps. Lockstep is not needed for the flashes; it only guards the rare torn-vertex case (one in
  ~3,000 frames). Left on by default for now; the cvar turns it off. `check_state`/`check_data`
  stay as debug cvars (off). Final tally: 5 runs x 500 frames on the fix, 0 flashes, 0 draws
  without readable words (p19_probe2, p19_verify2, p19_verify3, p19_final1, p19_final_nolock).

### Phase 4 wrap-up (2026-10-31)

- **Lockstep off by default** (`--native_v2_lockstep_draws` 0; whole lists replayed early, at the
  game's present). The cvar still turns it on.
- **Removed** (flash hunt done): `native_v2_check_data(_copies)`, `native_v2_check_state`,
  `native_v2_debug_glitches`, `native_v2_debug_equal_as_lequal` and their code (~500 lines), and
  the v4 DLC log hooks. Kept: `debug_skip_*`, `debug_tiles`, `debug_signatures`,
  `present_surface`, the recorder's hash options.
- **Profile** (`runs/p21_prof_v4.txt`, v4, 4K, lockstep off, GPU Commands thread): the replay
  is ~85% (IssueDrawImpl 59% inclusive, register writes ~13%, UpdateBindings 11%, shared
  memory uploads ~10%); the PM4 decoder around it ~14%. Writing the fences from v2 and cutting
  the decoder could gain at most that 14%, so it's set aside for phase 5 (a lean draw path for
  the replay, and skipping draws outside the tile being replayed).
- **Check** (`runs/p21_verify1`, street, 500-frame burst): 0 flashes, 0 failed draws or
  resolves, 100-114 fps.

### Phase 5: fewer draws per frame (in progress, 2026-10-31)

- **Cost per draw** (`--gpu_draw_cost_model`, `runs/p22_cost`): IssueDraw ~600 ns a draw, 5.8 ms
  of a ~9.5 ms frame at ~9,600 replayed draws, spread over 20 steps (vertex buffers ~100 ns,
  primitives ~53, targets ~49, the rest 10-40 each): no single hot spot; the number of draws is
  the lever. Pinyon Shift's draw programs (NA-2.4) saved ~10% a draw and were rejected on cost.
- **Same-value register writes skipped** (`native_v2_skip_same_registers`, default on): ~230,000
  frame list register writes a frame (~24 a draw), 28% unchanged; no measurable fps change
  (p22_skip_on/off), kept as it is free.
- **Where the draws are** (`Native v2 pass layout` log, every 600th pass): 87% of replayed draws
  are in the main tiling pass, 2 tiles (rows 0-384 and 352-720), replayed per tile. Per tile:
  2 leading resolves (`E9025000`), a clear and **~2,000 draws** into one 1280-wide RGBA8 surface
  (`00088000`, no depth bound), a resolve to `E8E45000`, short post-processing (1-2 draws between
  resolves to `E8AAD000`, `E86E4000`, `E4291000`, `E8715000`, `E537F000`), then **~2,100 draws**
  (the scene, with depth) resolved to `E9025000` (the frame).
- **Shared start drawn once** (`native_v2_tile_prefix_once`, default **off**): the pass's commands
  before its first resolve after a draw run once over the whole surface; the executor records the
  surfaces they write (`BeginNativeWriteTracking`), each later tile's rows are copied below the
  frame (rows 736+, the image grows) and back to the top when the tile starts
  (`CopyNativeWrittenRows`). Result (`p22_prefix1`): ~2,050 fewer draws a frame (ratio 0.94 ->
  0.74), 112-119 fps against 100-117, no flashes - **but a dark dithered patch on the road just
  below the tile seam** (screen rows ~375-415). Skipping the leading resolves in that mode
  (`--native_v2_debug_prefix=1`, p22_prefix4) shrinks it but doesn't remove it: the 2,000-draw
  start reads something tile-dependent (the leading resolves' output, and probably screen
  position into a tile-sized texture). Next: find what those draws sample.
- **Shared start, round 2 (2026-11-01):**
  - What the start is: ~2,000 draws with **no textures** (vertex and pixel shaders checked) and no
    depth; one whole-surface color clear (flags F, black); every draw uses the vertex window
    offset, almost none blend.
  - Changes (kept):
    - the leading resolves run in every tile again (only the draws run once);
    - write tracking stops when the start ends (it used to keep collecting tile 0's surfaces);
    - pending clears are flushed before a row copy;
    - spare rows moved past the surface's EDRAM rows (`Save/RestoreNativeWrittenRows`). A render
      target at another EDRAM base lands on rows of the same surface (tile row 94 = rows 752+ of
      a 2x surface), so rows 736+ weren't safe.
  - Bisect (`runs/seam_check.py` scores seam-band dithering over a burst: references ~1.39-1.40):
    - later tiles redraw the start themselves, then jump with the saved state: **1.39, clean**
      (the state jump is fine);
    - no copy back: the lower tile is black (the copy carries the start's output);
    - every copy variant: 1.47-1.57, the patch in some frames.
  - Conclusion: the start's rows drawn once at full height **differ from the same rows drawn in
    the tile**, although the draws are untextured and position-independent as far as checked.
    The likely cause is shading that depends on the pixel's coordinates (vPos / param_gen, or
    another fragment-coordinate path in the translator), which are screen rows in one case and
    tile rows in the other.
  - Mode stays **off**. At the 120 cap it held 117-120 fps (vs ~110), and at cap 240 ~116 vs
    ~102.
  - Next, if picked up again: find which of the start's pixel shaders read fragment coordinates,
    then either offset them per tile (a system constant) or keep those draws per tile.
- **Shared start, round 3 (2026-11-01):**
  - Census: ~2.7% of the start's draws (~55 a frame) read the pixel position (`param_gen`). None
    use alpha to mask (its dither is the low bit of the host pixel; the tile offset of 1056 host
    rows keeps it).
  - Tried: a system constant giving rows from 368 on the second tile's positions (vPos - 352)
    while the start is drawn once. The seam got **worse** (a dark dithered band across the road),
    so this was reverted (translator version back to 12).
  - Calibration (draw cut off, second tile's positions moved to screen rows) drew rain: no sun
    shadows, so it couldn't show a shadow-like patch either way. **The game picks weather at
    random per run**, which confounds visual A/B runs.
  - Next, if picked up again: compare the start's output both ways within one frame (draw it per
    tile and once, read both back, diff the rows) rather than by screenshots.
- **Shared start, round 4: in-frame diff (2026-11-01, `runs/p28_diffdump`):**
  - `--native_v2_debug_prefix_diff=<path prefix>` (with `native_v2_tile_prefix_once`): in passes
    3000, 3600 and 4200 the second tile also draws the start itself; its rows (a) and the rows
    drawn once (b) are read back (`DumpNativeWrittenRows`) and written to files.
  - Result, the same in all three frames: only surface `00088000` (3840x1104 host) is written.
    R and G are a constant 127, and B and A hold a **16-bit value** (B high byte, A low byte;
    depth-like). ~9,000 of 4.2 million pixels differ (0.2%), in tile rows 0-207 and 256-335;
    99.8% of those by **exactly 1 unit** of the 16-bit value, plus a few triangle-edge pixels.
  - Cause: the same triangles rasterized at screen rows 352+ instead of tile rows 0+ round
    differently in float (larger coordinates, coarser steps), so interpolated values move by
    one unit. The later draws in the tile evidently compare their own values with these exactly
    (equality-style tests), and the one-unit misses show as the dithered patch.
  - Conclusion: **copying rows drawn once can't be made exact**, at any offset. An exact version
    needs the second tile's own draws at screen rows too (the window offset 0 for the tiled
    surface, resolves' source rows moved, the ~55 pixel-position draws given tile rows), so
    every draw in it rasterizes as the start did. The mode stays off.
- Batched constant writes (`native_v2_bulk_constants`, default on) and unchanged per-draw writes
  skipped: replay ~880 -> ~840 ns a draw (`p25_ab_off` / `p25_ab_on`); the stats line now has
  replay ms/frame and ns/draw.
- **Ceiling measurements (2026-11-01, 4K, cap 240):**
  - Street: ~102 fps (mode off), ~116 (mode on), limited by the replay thread. Lighter scenes
    reach 238 fps.
  - GPU busy 85-88% and ~215 W on the street at ~115 fps. The GPU profile frame is 8.8 ms, but
    the work in it adds up to ~6-7 ms; the rest is waiting on the CPU.
  - Main costs: the main scene's 2x surfaces in ~28 renderings a frame (1.6 ms), resolves
    1.5 ms, 85 tiny renderings 0.5 ms.
- **Two threads at their limit (2026-11-01, `runs/p24_prof240.txt`):**
  - The game's RenderThread is ~99% busy, and 45% of it was the recorder:
    - `Sync`, comparing ~360 device registers at every hooked call, one byte-swapped load each;
    - the walks for command words (`TakeCommands`, `TakeResolveCommands`);
    - temporary vectors grown from empty per call (malloc/free ~13%);
    - a clock read three times per call (~5%).
  - Fixes (exact):
    - SSSE3 compare four registers at a time (`SameFour`);
    - reused scratch vectors;
    - timing one call in 32.
  - Recorder: 3.0 -> 2.0 ms/frame (`p24_rec1`), 0 flashes in 500 frames. Street fps is
    unchanged: the replay thread is still the limit.
  - Multi-core replay, what the profile says:
    - the replay's cost is per-draw state work in one command processor (register writes ~20%,
      bindings ~11%, uploads ~10%, executor targets); recording Vulkan commands is ~2%;
    - so two replay threads would need two copies of the command processor's draw state (a
      rewrite of ShiftGlue's draw path);
    - the decoder (~14% of the thread) could move to its own thread, but it shares the register
      file and the Vulkan side with the replay.
- **GPU side (2026-11-01, `runs/p23_gpuprof`, 4K):** the labelled GPU work is ~5.6 ms a frame
  (renderings 3.8, resolves 1.35, uploads 0.27), but nvidia-smi has the GPU ~7-8 ms busy: the rest
  is waits between ~150 renderings and ~370 barrier batches a frame, most of them ending at a
  resolve. The main scene's renderings (1.6 ms) are cut by the game's own resolves, so they can't
  be merged.
- **Reflection cube maps** (`--tdu2_record_dump_frame`, resolve callers in `runs/p27_stack3`):
  every frame the game renders all 6 faces of a cube map, each face at 256x256 resolved to a 2D
  texture, then two mip chains drawn from it (8 + 7 levels, a quad and a resolve each). That's
  ~90 of the frame's ~150 game resolves and ~580 draws: chains of tiny dependent steps, each a
  pipeline wait on the GPU. Every resolve goes through the same generic render-op interpreter
  (`889E3C94` <- `889E3DAC` <- `886E96DC`), so the game side has no per-feature function to
  throttle.
  - `native_v2_reflection_faces` (default **2**): the replay finds each cube update (6 faces by
    the resolves' cube slices; the first face from the leading resolves the second one repeats)
    and updates that many faces a frame, in turn. The others' commands keep their register and
    shader state but skip draws, clears and resolves, so the cube keeps their last update.
  - Street, cap 240 (weather differed between runs):

    | Faces | Replay ms/frame | GPU busy | fps |
    |---|---|---|---|
    | 6 (`p27_refl6`) | 8.19 | 78% | 93-104 |
    | 2 (`p27_refl2`) | 7.04 | 75% | 112-117 |
    | 1 (`p27_refl1`, rain) | 7.63 | 74% | 100-110 |

    2 faces skip ~380 draws and 64 resolves a frame. No flashes in any run, and the car's
    reflections look right parked. Still to check: reflections while driving fast.
  - The replay thread is the limit again: at ~115 fps the GPU has ~25% to spare.
- **Guest memory uploads (2026-11-01, `runs/p29_*`):**
  - Profile (`p29_prof`): shared memory uploads were ~12% of the replay thread (6% the page
    copy itself, ~4% making pages watched again). The sampler gained `SAMPLER_CALLERS=<name>`
    (callers of a leaf function) to find that VCRUNTIME's time was that copy.
  - Counters (stats line, `SharedMemory::watch_stats`): ~3,300 pages (13 MB) of vertex data
    copied a frame, though CPU writes invalidated only ~65. Cause: `clear_memory_page_state`
    (default on) drops every CPU-uploaded page's valid bit at each frame's end, so all vertex
    data the frame used is copied and protected again every frame.
  - `--clear_memory_page_state=false` (now in `play_v4.ps1`, `v2_check.ps1`, `p20_profile.ps1`):
    ~620 pages copied a frame (the real CPU writes, widened to their 256 KB windows). Replay
    7.4 -> 6.6 ms/frame (`p29_up5` / `p29_nocms`). No flashes; traffic, birds, HUD and minimap
    update. The write watches catch the game's writes; the option's risk is writes they don't
    see, so watch for stale geometry when playing.
  - `PhysicalHeap::EnableAccessCallbacks` skips pages (and whole 64-page blocks) already watched
    for invalidation before looking up each page's access: resolves re-arm ~13,000 pages a
    frame, nearly all still watched. Replay 6.6 -> 6.4 ms/frame, 708 ns/draw (`p29_skipw`).
  - Street at cap 240: **127-136 fps** (was 107-117 after the reflection setting).
- Tried and dropped: tiles at their screen rows (`native_v2_tiles_at_screen_rows`, the executor's
  untile band, as the regular path): the lower tile went black, then most of the frame.

## CPU round, 2026-11-01 evening

Street at 4K, 240 cap (`runs/v2_check.ps1 -More --pinyon_shift_fh1_render_fps_limit=240`).

- **Replay register loop:** a frame list's constant runs are copied into the list mirror in one
  `memcpy` and their changed runs found in one compare pass; the resolve bookkeeping runs only
  while a resolve's registers are saved. Shader copies are hashed with XXH3 (FNV per dword was ~1%).
  The executor counts draws per color surface in runs instead of a map update per draw.
  Replay 726-750 -> 702-712 ns/draw.
- **Decoder under v2** (`DecodedDrawsDrawn() == false`): float/bool/loop constants and `IM_LOAD`s
  are not applied (only the guest's dropped draws read them). Measured gain is within noise: the
  decoder's ~16% of the thread is per-packet overhead, not constants.
- **gpu_record_thread with v2** now works (fence holds and idle work on the recorder thread,
  `NativeLoadShader` loads directly when split) but is slower (~105 vs ~125 fps): the recorder
  still carries ~1.3 ms/frame of swap/submission work and the threads wait on each other. Left off.
- **Recorder (game render thread):** `Sync` is ~30% of the render thread (EmitDeltas ~9%,
  TakeCommands ~14%); the thread also waits ~19% on fences, so the GPU Commands thread is still the
  limit. Dirty masks measured (63 M calls): device+0x18 covers the fetch constants, device+0x10 the
  bool/loop constants and context runs 0x2000/0x2100/0x2300; 0x2180 and 0x2200 change with every
  mask clear. `tdu2_record_dirty_skip` (default on) skips those compares while their mask is clear;
  `tdu2_record_dirty_verify` counted 0 changed registers in 226 M skipped ranges (street) and 36 M
  (intro, party, pause menu). Recorder 1.85 -> 1.73 ms/frame.
- The game DLL now has a PDB with line info for `tdu2_recorder.cpp`/`tdu2_guest_hooks.cpp`.

Tile 2 repeats tile 1's ~4,200 draws with the same state except the window offset. Measured
before building a reuse (2026-11-02, street, 4K, cap 240):

- **Ceiling** (`--native_v2_debug_tiles=1`, one tile over the whole surface, `runs/p32_tile1`):
  replay 6.9 -> 4.1 ms/frame, 170-220 fps, but the GPU goes to **96% busy**, so ~170-180 fps is the
  4K limit whatever the CPU does.
- **Per-draw steps** (`--gpu_draw_cost_model=true`, `runs/p32_cost`): IssueDraw ~500 ns a draw
  (4.5 of 6.9 ms). Reusable in tile 2 (~285 ns): analysis, primitives, translation, samplers,
  pipeline, constant buffers, image infos, descriptor sets, vertex residency. Still per tile
  (~225 ns): textures (the game resolves into tile-local textures mid-tile), targets, dynamic
  state, system constants, binds, begin rendering, the draw.
- **Estimate:** ~1.0-1.2 ms/frame saved (replay ~6.9 -> ~5.8 ms), street ~125 -> ~140-145 fps,
  against the risk of leaving the draw path's cross-draw caches inconsistent. Drawing the pass once
  at full height is not exact (see shared start, round 4). **Not built**; set aside for now.

## Tile reuse (2026-11-06)

Why 720p and 4K ran at the same ~130-134 fps: the GPU Commands thread (the v2 replay, ~9,000 draws
a frame) was at ~99% at both, the GPU at 52% (720p) and 85% (4K). The game's RenderThread waits on
fences the decoder writes (`sub_883B7CF8` near the present), so it is held to that thread.

- **`native_v2_tile_viewport_shift`** (default on): a later tile's draws on the tiled surface use
  the first tile's transform (`GetHostViewportInfo(..., apply_window_offset = false)`) and the host
  viewport moved by the window offset (`UpdateDynamicState`), instead of a viewport clamped to the
  tile with the offset folded into `ndc_offset`. All of a tile's draws use the same transform, so
  they stay consistent with each other. No visible difference.
- **`native_v2_tile_reuse`** (default on). The replay tells the command processor the tile and the
  draw's place in it (`v2_tile_`, `v2_tile_draw_`, set in `NativeV2::Draw`).
  - First tile: after the executor binds the targets, every binding cache is made stale so the
    draw's commands stand alone; the deferred command stream ranges of its state setting (up to
    `BeginDrawRendering`) and its draw (index buffer, draw) are recorded with the state key (the
    state hash with the window offset, window scissor and copy destination terms XORed out), the
    shaders, draw words, depth/color use, texture image views and render pass.
  - Later tile: when everything matches, the textures are requested, the executor prepares and
    binds the targets and begins rendering as usual, and the two ranges are copied
    (`DeferredCommandBuffer::CopyStateAndDrawRange`, viewport moved, scissor the tile's); the
    binding caches are made stale after it. Ranges with anything but state setting and draws
    (barriers, render passes, copies, queries) are never reused.
  - Submissions aren't split inside a tiled pass (`v2_tiled_pass_`): a split between the tiles
    sent the first tile's commands away (every draw missed by "submission").
- Result (street, auto drive, cap 240): ~3,400-4,200 draws a frame reused, 1-3 not; replay
  5.3 -> 4.4 ms/frame (668 -> 551 ns/draw). 720p ~130 -> ~151 fps steady (166 average over the
  drive), 4K ~132 -> ~150 with the GPU now 95% busy (4K is GPU-bound, 720p is not). 0 flashes in
  2 x 500 frames, the seam band clean (runs `fl_on1/2`, `fl_off`, `seam_sheet.png`).
- Miss reasons are in the stats (`Native v2 tile reuse misses per frame`).
- **Chained draws (`native_v2_tile_reuse_chain`, default on, 2026-11-06).** Forcing every first-tile
  draw to rebind everything cost ~77 ns a draw (0.7 ms/frame at 16k draws). Now a first-tile draw
  right after the previous recorded one, with nothing in between that binds (`binding_events_`:
  every draw's start, external pipelines, a new submission, a cache reset), keeps the bindings it
  left and records only what changed; in a later tile it is reused only right after its
  predecessor's reuse (miss reason "chain"). First-tile draws 524 -> 485 ns, reused 148 -> 125 ns;
  ~21 chain misses a frame of ~7,800. No flashes in 500 frames, seam scores unchanged
  (`chain_fl1` vs `chain_fl0`).
- Recorder: the frame list's words move to the backend (recycled buffers) instead of a ~2 MB copy
  a frame.
- Tried and reverted: the decoder skipping the guest's fetch constant writes (v2 sets them itself)
  made the replay ~3x slower per draw (52 fps); something reads them.
- Where it stands (street, auto drive, cap 240), `runs/fin_*`:
  - default object distance: 720p ~156 steady (172 average), 4K ~154 (157) with the GPU 93% busy;
  - object distance x100: 720p ~99 (103).
  - At 720p both the GPU Commands thread and the game's RenderThread are ~99% busy; the RenderThread
    spends ~19% waiting on the replay's fences, ~25-30% in the recorder, the rest in game code.
  - Per-frame split at default distance (rdtsc, since removed): first-tile draws ~566 ns x 4,500,
    later-tile ~137 ns x 3,400, register commands ~0.5 ms, resolves ~2.8 us x 150; outside the
    replay ~16% of the thread (decoding the guest's own commands).
  - Bigger steps left: the replay on its own thread apart from the decoder; a cheaper recorder on
    the game thread; GPU savings for 4K.
- **More cores, first look (2026-11-06, 720p, default distance):**
  - `--gpu_record_thread=true` (ShiftGlue's decode/record split) with v2: GPU Commands 47%, GPU
    Recorder 82%, but 133-147 fps against 156-170 single-threaded. The game's RenderThread still
    spins ~29% of its time in the present's fence wait, and the record thread pays ~2 ms/frame
    applying the decoder's register writes for draws v2 drops.
  - `tdu2_frames_in_flight=2` (hook `tdu2_present_wait_fence` at 883BB3A8: the present waits for
    the fence of two presents ago instead of one; default 1): no change either way (still one
    spun wait a frame), so the GPU side's throughput, not the one-frame window, holds the game.
  - Research: UnleashedRecomp (`tools/reference/UnleashedRecomp/UnleashedRecomp/gpu/video.cpp`)
    has no GPU emulation: guest D3D calls become small commands in a lock-free queue
    (`moodycamel::BlockingConcurrentQueue<RenderCommand>`) for one render thread, with D3D-level
    dirty state and cached pipelines. v2's frame lists are D3D-level too, but each draw still goes
    through the Xenos emulation path (IssueDrawImpl, ~500 ns). RPCS3's multithreaded RSX offloads
    uploads to a helper thread (20-50% in RSX-heavy games).
- **Lean draw path, before building (2026-11-06):**
  - Consecutive draws (720p street, default distance): 54% have the same state hash and shaders as
    the draw before, 30-37% also the same fetch constants.
  - First-tile draw ~600 ns over 20 steps (targets 60, vertex 56-59, primitives 53-57, draw 57,
    system constants 40, dynamic 39, constant uploads 37, analysis 33, ...); the line profile of
    VulkanCommandProcessor is flat (hottest line 0.9%).
  - Pinyon Shift measured the same idea on this SDK (`tools/reference/pinyon-shift/docs/
    D3D_RENDERER_RESEARCH.md`, NA-2.4 draw programs: a hit skips analysis, primitive processing,
    translation, pipeline and viewport memos): ~110 ns saved of ~950 ns a draw, rejected on cost;
    DL-2.1/DL-3 (compiled display lists) also failed their gates; "the decoder is stall-bound, so a
    fifth fewer instructions barely moves its cycles". Skipping derivation inside the Xenos path is
    worth ~10-15% of the replay, not 3-4x; a real cut needs a different backend (own constant
    ring, bindless textures, static pipelines: UnleashedRecomp's model).
- `scripts/perf_drive.ps1 -Name X -Scale 1|3 [-Sample "GPU Commands"] [-Extra ...]` is the bench
  (auto drive, threads, GPU use, guest fps).
