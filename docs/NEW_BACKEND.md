# TDU2 lean draw backend (design, 2026-11-06)

Goal: the frame-list replay (native v2) draws without the Xenos emulation path per draw, so the
GPU Commands thread stops limiting 720p (target: first-tile draws ~600 ns -> ~150-200 ns, 720p
default distance ~160 -> 220+ fps once the game thread is also lightened). Background and
measurements: `NATIVE_RENDERER_V2.md` ("More cores", "Lean draw path, before building").

## Why the existing shortcuts are not enough

- A first-tile draw costs ~600 ns over 20 steps; the profile is flat (hottest line 0.9%).
- Pinyon's draw programs (skip analysis, primitives, translation, pipeline and viewport memos)
  saved ~110 of ~950 ns: what's left (targets, textures, bindings, constants, vertex residency,
  the draw) is most of the cost, and it is memory-stall bound.
- So every step has to get cheap, not just the derivation.

## What stays (one-time or rare work, already correct)

- Shader translation and pipelines (SpirvShaderTranslator, VulkanPipelineCache).
- Texture cache: loading, untiling, resolves into textures; image views.
- Shared memory: guest physical memory on the GPU, page watches.
- The FH1 executor: render targets, clears, resolves, EDRAM layout, tiling passes.
- The frame-list recorder and replay walk (registers, shaders, tiles, tile reuse).

## What is new: a direct draw for replayed draws

Per replayed draw, with `native_v2_direct_draw`:

1. **Draw template** (cache keyed by the state hash, both shaders, primitive type, index format
   and the settings the derivation reads): everything the derivation produces from state alone,
   recorded by running the normal path once: translated shaders and modifications, pipeline and
   layout, render pass key, viewport/scissor/depth bias/blend/stencil values, the state part of
   the system constants, the shaders' constant maps, texture binding list, vertex fetch slots,
   whether the index buffer can be used as is.
2. **Targets**: the executor's PrepareTargets/BindTargets only when the render target state
   changed or something else (resolve, clear, external pipeline) ran since the last draw.
3. **Textures**: bindless (`vulkan_bindless_textures` exists, Android's default; measured -5% a
   draw on desktop by itself); RequestTextures only for slots whose fetch words changed since
   their last request this submission.
4. **Constants**: the used float/bool/loop constants and the system constants written into one
   per-submission ring; offsets passed per draw (dynamic offsets or push constants), no
   descriptor set writes per draw.
5. **Vertex/index data**: residency checked once per (address, size) per submission, with a
   shared-memory invalidation epoch to recheck after guest writes.
6. **Commands**: pipeline, dynamic state and bindings emitted only when different from the last
   draw's; then the draw.

Anything the template or the fast path can't handle (memexport, occlusion queries, primitive
conversion, HUD scaling, untemplated state) falls back to the normal path for that draw.

## Stages (each measured with `scripts/perf_drive.ps1`, checked with 500-frame bursts +
`runs/flicker_check.py`, `runs/seam_check.py`, and screenshots against the normal path)

1. Templates + fast path calling the existing pieces (UpdateBindings etc.) for the rest.
   Expect ~10-15% (Pinyon's number). Builds the scaffolding and the verify mode (derive both
   ways, compare template outputs with a fresh derivation).
2. Targets skip.
3. Bindless textures + request skipping.
4. Constant ring.
5. Residency caches; command dedup.
6. Then the game thread: the recorder's delta encoding moved to a worker.

## Correctness tools

- `native_v2_direct_draw=2`: verify mode, derives every draw normally and compares with the
  template; counts and logs mismatches by field.
- Bursts and seam checks as for tile reuse; `--native_v2_direct_draw=0` as the fallback.

## Results

- Bindless textures alone (`--vulkan_bindless_textures=true`): replay 526 ns/draw against
  ~555-575, fps unchanged (172 average, 720p street, default distance).
- Stage 1 as hashed draw programs (`native_v2_draw_programs` with `--gpu_d3d_program=1|2`; one
  program for the replay, draws found by a hash of state hash, shaders and draw words; tile reuse
  kept): shadow mode 0-2 mismatches in ~2.2 M compared draws (index-version bookkeeping only).
  Performance mode **slower**: 151 against 172 fps, 598-624 ns/draw. Only ~45% of draws hit;
  ~47% are new every frame (keys that change per frame, not found yet) and pay the recording
  (map insert, index arena copy and its barrier) on top of the derivation; a hit saves only the
  derivation (~110 ns, as Pinyon measured). Left in, off (`gpu_d3d_program` 0).
- Conclusion: reusing ShiftGlue's per-draw pieces can't give the jump. Estimated floor for a
  separate direct-draw executor that still uses the texture cache, shared memory and the executor
  (targets skipped when unchanged, bindless, constant ring, per-submission residency caches,
  state templates): ~240 ns a first-tile draw against ~600; with the recorder moved off the game
  thread, 720p default distance ~200-230 fps. Weeks of work.

## Map of today's draw path (IssueDrawImpl, 2026-11-06; line numbers drift)

What the template (key: state hash, VS, PS, draw words) can hold, and what stays per draw.

- State hash (`StateMemoKey`) leaves out all shader constants (0x4000-0x4927: float, fetch, bool,
  loop) and the per-draw registers (VGT_DMA_BASE/SIZE, VGT_DRAW_INITIATOR): the key adds the draw
  words; anything reading fetch or float constants is per draw.
- Template-able (pure in state + shaders + draw words): analysis (pixel shader kept or not,
  polygonal, rasterization done, normalized depth control and color mask, interpolator mask),
  primitive processing result for kGuestDMA lists (types, counts, index base/format; lists never
  use the reset index), translations and modifications (guard: executor object slot), used
  texture mask, pipeline + layout (guards: render pass key from BindTargets, texture signs if
  specialized, async placeholder not recordable), viewport before jitter (guards: resolution
  scale, HUD squeeze/scale, window shift), most system constants (all but texture signs, object
  slot, index address).
- Must stay per draw:
  1. BeginSubmission.
  2. Index RequestRange (pages may be invalidated).
  3. Samplers from fetch constants (stage-inputs fast path) + UseSampler.
  4. RequestTextures.
  5. Executor: MaybeSnapshotBeforeHud (reads VS c0-c3 every draw: camera / object slot),
     PrepareTargets (memo keyed on state epoch, VS, depth/color, tiles generation), XDK clear
     skip, BindTargets (validates pending targets; NativeDrawIssued invalidates them every draw),
     BoundNothing.
  6. Pipeline bind if changed; a layout change invalidates descriptor sets.
  7. Viewport + scene jitter (per frame); UpdateDynamicState emits only changes.
  8. System constants' per-draw part.
  9. UpdateBindings: each changed constant buffer is a new uniform pool allocation + memcpy;
     constants set has 5 dynamic offsets, any change rebinds it; textures by push descriptors or
     the bindless indices (inside the fetch constant buffer).
  10. Vertex buffer residency for unsynced fetch slots (vertex_buffers_in_sync_).
  11. shared_memory_->Use(kRead) (may end the rendering via a barrier).
  12. executor BeginDrawRendering (usually continues the open rendering).
  13. CmdVkBindIndexBuffer **unconditionally every draw** (shared memory buffer + guest offset),
      CmdVkDrawIndexed(count, 1, 0, 0, 0); base vertex via system constant.
  14. NativeDrawIssued.
- Cheap obvious wins: index buffer bound once per format at offset 0 with firstIndex = guest
  index base / index size; PrepareTargets/BindTargets skipped while the rendering, state epoch,
  VS and tiles generation are unchanged since the last draw.

## Progress (720p street, default distance, auto drive, cap 240)

| Step | Replay ns/draw | Driving fps (steady / average) |
|---|---|---|
| Start of the rewrite | ~555-575 | ~155 / 172 |
| Index buffer bound once, draws start at their index base (`gpu_index_first_index`) | 525-530 | ~155 / 173 |
| Bindless textures on by default (`vulkan_bindless_textures`) | (measured alone: 526) | |
| Draw templates (`native_v2_draw_programs`, default on) | 501-503 | ~162 / 179 |

- Templates: the draw-program machinery keyed by state hash, shaders and draw kind (primitive,
  index size and source, major mode; not the index count or address). Primitive processing runs
  for every draw and its shape is checked against the template's (a different shape derives as
  usual); no index versions. Later-tile draws skip the lookup (tile reuse copies them).
  `--gpu_d3d_program=1`: shadow mode, 0 mismatches over ~5.5 M compared draws. Hits 99.8% of
  first-tile draws. Bursts: 0 flashes in 500 frames, seam scores unchanged (`tpl_fl1`).

## Steps 1-5 (2026-11-06, afternoon)

Benches drift during the day (the same build read 501 ns at noon and ~530 later): compare A/B
pairs run back to back, not against older tables.

1. **Recorder split** (`tdu2_record_worker`, default on): the game thread only copies what the
   frame list needs (changed constants and shadow registers, the XDK's command words with the
   microcode and constant blocks they load) into capture records; the encoder thread ("TDU2
   Encoder") compares with the mirror, builds the register ranges, inserts the draws' loads and
   publishes. The backend waits up to 50 ms at a swap for an announced list
   (`native_frames::Announce` / `WaitFind`). Recorder share of the render thread 33% -> 25%; the
   encoder uses ~10% of another core. Debug checks that read the mirror turn the encoder off.
   0 flashes, all swaps paired.
2. **Targets**: `fh1_bind_targets_memo` (BindTargets of the same surfaces while their rendering is
   open reuses the last binding) and `native_v2_template_predict` (the template used at the same
   place in the last replay is tried before the map, whose lookup alone was ~4% of the replay
   thread; the next one is prefetched). Back to back: ~158 vs ~154 fps steady, 516-531 vs 526-539
   ns/draw. Also fixed: hashed templates were not dropped when settings (resolution scale, HUD)
   changed.
3. **Constant ring**: already there - constants go to a per-frame uniform pool with dynamic
   offsets, uploaded only when a buffer's registers changed.
4. **Vertex residency**: already there - a per-fetch-slot (address, size) cache, invalidated by
   fetch constant writes and memory watches; what remains in RequestRange is real uploads.
5. **Command dedup**: already there for dynamic state and pipelines; index buffer binds deduped
   earlier (`gpu_index_first_index`).
- The decoder's float/bool/loop constants and shader loads are already skipped in v2
  (`DecodedDrawsDrawn`). `gpu_record_thread` with v2: 134 fps (replay thread waits for decoder
  batches 16%); with `tdu2_frames_in_flight=2`: 132. Not a way forward as is.
- Where the replay thread goes now (720p drive): IssueDrawImpl ~60% (its own lines ~14%, bindings
  ~9%, uploads/protection ~6-10%, executor targets ~8%), frame list walk and register writes ~15%,
  resolves ~8%, the decoder's own packet work ~17%.
- Checks: `scripts/burst_check.ps1` (500-frame drive burst + flicker/seam), `runs/local_flicker.py`
  (small-area blinks), `runs/rail_flicker.py`, `runs/rail_dim.py` (guard rail). Old path
  (`--native_v2=false --tdu2_record=false`) and v2 give the same counts.

## Object distance is the biggest 720p cost (2026-11-06, evening)

- `perf_drive.ps1` didn't set the object distance, so benches took `tdu2.toml`'s saved value (the
  user's X100) when it applied: same build, ~100 instead of ~156 fps steady. The script now passes
  `-Distance` (default 1). Compare only runs with the same distance.
- 720p street, auto drive, cap 240 (steady / average, draws a frame): X1 ~156 / 172, 7,800;
  X2 ~136 / 158, 9,200; X4 ~107 / 119, 14,100; X10 ~103 / 107, 16,600; X100 ~100 / 103, ~17,000.
- Where the draws go (`--native_v2_debug_signatures`, new `V2PASSES` line every 600 frames: each
  resolve with the draws before it): the main tiling pass's depth-only start (resolved to
  `E8E45000`, read by the screen-space shadow passes) grows from ~900 to ~3,400-4,300 draws, and the
  scene (`E9025000`) by as much; both run in two tiles.
- Object distance now defaults to X2 (cvar, F1 menu default, the user's `tdu2.toml`, bench scripts).

## State key fix (2026-11-06, evening)

- **Cause:** the state hash (`StateMemoKey`, the key of draw templates, memos and tile reuse)
  covered `RB_SAMPLE_COUNT_ADDR` (0x2325, where occlusion query results go: a new slot every
  frame, in a ring) and `SQ_GPR_MANAGEMENT` (0x0D00). Every draw after a query had a key that
  changed from frame to frame and came back with the ring: templates existed in many copies, the
  map churned at its 65,536 cap, and the per-place prediction never hit. Both are now in
  `IsPerDrawRegister` (read where used; nothing is derived from them).
- **Template prediction** now follows the last two replays' template sequences with cursors
  (a draw added or dropped only shifts the rest; a map hit moves the cursors to the template's
  place, `ProgramDraw::sequence_run/place`): found by sequence 99.7% (was 0%), new templates
  halved. The frame list walk prefetches the words 64 ahead.
- 720p X2, back to back: ~136 -> ~140-141 fps steady.
- **Flicker:** 500-frame bursts (X1) 0 flashes; small-area blinking cells 191 -> 25, guard-rail
  blinks 19 -> 2 (the old path also had ~18), tile seam median 1.79 -> 1.21 (`hk_fl_d1` vs
  `s2_fl1`). The guard-rail flashing the user saw was most likely this.
- Debug: `V2PASSES` (with `native_v2_debug_signatures`); the sampler takes several functions in
  `SAMPLER_LINES` (`a|b|c`) and `SAMPLER_LINES_TOP`.

## Fence wait and decoder split (2026-11-06, night)

- `tdu2_fence_block` (XDK fence poll at 883B7DB0 sleeps instead of spinning) cost ~5% uncapped:
  not wake latency (a yield-spin first, `tdu2_fence_spin_us`, changed nothing; default 0) but
  `SignalGpuWrite` on the GPU commands thread, ~4% of it: a lock and a wake at every CPU-visible
  write. New `rex::system::WaitForGpuWord(word, seen, timeout)`: the waiter registers the word it
  polls and its contents, and the signal wakes only once that word changed. Back to back 720p X2:
  ~141-142 fps steady with or without the sleep; render thread uncapped ~100% -> ~63%.
- At the 120 cap the GPU commands thread is not spinning: 99% of its samples are real replay
  work (120 is ~86% of what it can do). GPU use ~55%: the frame rate is that one thread.
- `gpu_record_thread` with v2 is still slower (~123-128 vs ~140): the decoder spends 80% in
  WAIT_REG_MEM for fences the replay releases; game -> replay -> fence -> game is serial.
- **Tried, broken, removed:** the decoder skipping the guest's writes to the registers frame lists
  carry (with or without EndReplay restoring them): blue/green blocks or a black screen at ~48 fps
  (`runs/dr_on1`, `runs/dk_a`). The same as the fetch-constant attempt in NATIVE_RENDERER_V2.md
  ("Tile reuse"): the decoder side needs those registers. Don't retry without finding the reader.
- Uploads by kind (new `Native v2 uploads per frame` line): ~2 MB vertex data in ~110 requests,
  ~250 KB texture, ~30 KB index a frame. "Protection changes (14,000 pages)" counts pages handed to
  `EnablePhysicalMemoryAccessCallbacks`, not system calls: the heap already skips pages that are
  still watched. A shared-memory-level skip by valid bits is unsafe (the primitive processor's and
  shader cache's invalidation callbacks can unwatch pages shared memory still holds valid).
- Line profiles of IssueDrawImpl, UpdateBindings, PrimitiveProcessor, Step and the decoder are flat
  (no line over ~2%, mostly memory stalls). Small tweaks are exhausted; what is left is the lean
  draw executor above (first-tile draws ~485 ns -> ~200) or overlapping the decoder with the replay
  (needs fences that don't wait for the replay, `native_v2_hold_fences`).

## Lean executor, stage 1: per-draw values out of the system constants (2026-11-07)

- Where a replayed draw goes (`--gpu_draw_cost_model`, ns a sampled draw, ~8 ns timer cost each):
  primitives 49, constant uploads 50, vertex 46-50, draw 49, targets 38, system constants 35,
  binds 32, textures 30, analysis 27, constants set 25, dynamic 24, samplers 23, begin rendering
  20, the rest ~10 each. Flat: every step has to shrink.
- Constant census (`--gpu_constant_census`, now with a per-word change count for the system
  constants): system constants (520 bytes) were uploaded on ~60 % of draws, float vertex ~0.6
  (~290 bytes), fetch ~0.3 (768 bytes). The system constant uploads came from two words only:
  word 1, the index address (78 % of uploads), and word 4, the base vertex index (35 %).
- **Index address:** written for every guest-index draw, but plain vertex shaders with full 32-bit
  indices never read it (only `kSysFlag_VertexIndexLoad`, point/rectangle expansion, domain
  shaders and the memexport compute path do). Now written only for those.
- **Base vertex index:** vertex shaders read it from `gl_InstanceIndex`; every guest draw passes
  VGT_INDX_OFFSET as firstInstance (`SpirvShaderTranslator::LoadVertexBaseIndex`; translator
  version 12 -> 13, so stored shaders translate again once). Domain and compute shaders still read
  the system constant, which is written for them.
- `gpu_lean_system_constants` (default on; off writes both words again, same shaders). System
  constant uploads 0.6 -> 0.03 a draw. Back to back, 720p X2: ~144 vs ~137 fps steady, average
  170 vs 161 (`runs/lean_sc_on`, `lean_sc_off`). 500-frame bursts: 0 flashes both ways, seam
  median 1.67 vs 1.70 (`lean_sc_fl`, `lean_sc_fl_off`; the drive's scene differs from the 1.21
  run earlier).
- Next by the census: fetch constants (768 bytes, ~0.3 a draw, plus the bindless indices) and the
  float vertex constants; then primitives/vertex residency, targets and the draw itself.

## Lean executor, stage 2: the replay's pass walk and small per-draw lookups (2026-11-07)

**Fetch constants are not the next win.** The census shows 0.34 fetch uploads a draw, but only 0.3 % of them repeat the last upload. The 768 bytes really change, so skipping repeats would save nothing. The constants set already uses dynamic offsets, so an upload costs no descriptor write either.

**Finer timers.** The cost model now splits three more steps out of the old "draw" step:
- `submission`: about 8 ns.
- `draw_hooks`: about 8 ns.
- `draw_command`: about 10 ns.
- The tail after the draw command is still about 37 ns.

Most of each figure is the ~8 ns cost of the timer itself, so no step stands out.

**Sampled profile of the GPU Commands thread** (`perf_drive.ps1 -Sample "GPU Commands"`, which now saves `stacks.txt`), self time:
- IssueDrawImpl: 10.4 %
- NativeV2 Step: 10.1 %
- ExecutePacket (the decoder): 6.5 %
- ReplayChunk: 5.5 %
- UpdateBindings: 3.9 %

The hottest single line in the line-level run (`SAMPLER_LINES`) was the `BeginPass` call in ReplayChunk, at 2.4 % of the thread. At the start of every tiling pass it walked the whole pass to find its EndTiling, pulling the frame list through the caches once more.

**Changes:**
- **Pass index.** `native_frames::IndexPasses` finds each pass's end on the recorder's encoder thread, just before Publish, and stores it in `Frame::pass_ends`. BeginPass looks the end up there. The cvar `native_v2_pass_index` (default on) switches this. The walk still runs for the sampled pass-layout log, one pass in 600, so the pass draw and clear counters now count only sampled passes.
- **Executor.** `NativeDrawIssued` counted occlusion-query draws through the stats map on every draw, about 0.8 % self. It now uses a plain counter that is folded into the stats when they are logged. Prefix write tracking now inserts into the target set only when a target changes.

**Results** (720p X2, back to back, both orders):

| Run | Driving average | Steady |
|---|---|---|
| Index on, 1st pair | 165.2 | ~142 |
| Index off, 1st pair | 161.4 | ~137 |
| Index off, 2nd pair | 162.7 | ~141 |
| Index on, 2nd pair | 167.9 | ~141 |

That is about +3 % on the driving average. The steady stretch is within noise.

**Checks:**
- Screenshots are normal.
- 500 frames, 0 flashes.
- Seam median 1.65 (stage 1: 1.67).

**What's left:** the profile is flat. The decoder's own PM4 parsing (ExecutePacket and register writes, about 15 %) and the replay's register runs are now as big as any single draw step. Next candidates:
- Decoder/replay overlap.
- Trimming Step's per-command work: resolve-saved checks, flush calls before every draw.

## Lean executor, stage 3: later tiles copy whole runs of draws (2026-11-07)

**Where the replay's time goes.** New log line `Native v2 tiled passes`, 720p X2 drive:

| Part | Time a frame | Per draw |
|---|---|---|
| First tile of the tiled passes | ~2.2 ms | ~530 ns |
| Later tiles | ~0.84 ms | ~205 ns |
| Outside the passes (~1,100 draws, ~150 resolves) | ~1.1 ms | |
| Whole replay | ~4.2 ms | |

The cost model now also times tile-reuse draws apart from the rest: ~116 ns each, against ~473 ns for a full draw. The decoder itself (packets and its register writes) line-profiles flat, about 12 % spread over many lines, and the shared-memory protection is already per page (see stage 2's notes). That made the later tile the best target.

**Run copies** (cvar `native_v2_tile_run_copy`, default on). Almost every first-tile draw is recorded "chained" (4,104 of ~4,120 a frame). A later tile's draw that hits tile reuse now also copies, in the same go, the first tile's draws that follow it, as long as each of them:
- was recorded and chained, in the same submission;
- starts exactly where the previous one ended in the command stream, with nothing between its state and draw commands (no rendering begun inside it);
- has the same render pass and the same inputs to its scissor (window, screen scissor and surface registers, hashed when it was recorded);
- has the same count of resolves and clears stepped by the replay before it. NativeV2 counts them in `v2_step_barriers_`, including resolves the tile itself skips.

The copy shifts viewports and overrides scissors exactly as a single reused draw does. The run's other draws then return at the top of IssueDraw, after the replay has written their registers as usual. If anything was recorded or bound since the copy, or the draw isn't the next one expected, the run is dropped and counted as broken (expected 0).

**Results.** 18 runs a frame cover 4,173 draws; 0 runs broken. Later tiles fell from 0.84 to 0.51 ms a frame. Back to back at 720p X2:

| Pair | Driving average, on / off | Steady, on / off |
|---|---|---|
| On first, off second | 176.2 / 166.9 | ~157 / ~133-141 |
| Off first, on second | 187.3 / 172.4 | ~156 / ~146.5 |

That is about +7-9 %.

**Checks.**
- Screenshots are normal.
- 500 frames, 0 flashes, both on and off.
- Seam median 1.70 on and 1.64 off; p90 2.42 vs 2.44.

**Next.** The first tile (~530 ns a draw) and the draws outside the passes are now most of the replay.

## After stage 3: where the GPU commands thread goes (2026-11-07)

720p X2 drive, ~155 fps steady. GPU Commands is at 99 % and the GPU at ~62 %, so that one thread still sets the frame rate.

**The replay** (~3.9 ms a frame):

| Part | Time a frame | Per draw |
|---|---|---|
| First tile of the tiled passes | ~2.2 ms | ~530 ns |
| Later tiles (run copies) | ~0.5 ms | |
| Outside the passes (~1,100 draws, ~150 resolves) | ~1.1 ms | |

A full draw is ~470 ns, spread over ~20 steps of 10-40 ns each. Draw templates already hit 99.9 % of draws; the per-run miss counts in the `Draw programs` line are totals over the log window, not per frame.

**Resolves** are ~7 % of the thread, all in `NativeResolve`. The sampler's new `SAMPLER_CALLEES=<function>` mode shows what it calls:
- `RangeWrittenByGpu`: 2.2 %, mostly `MakeRangeValid`, which re-arms page protection (`NtProtectVirtualMemory` is 1.7 % of the thread, uploads included). The pages lost their protection since the last frame, so this is real re-arming, not repeats. It is needed: resolved data has to stay watched.
- `ResolveToMemory`: 1.3 %.
- `FindDirectResolveTargets`: 1.1 %.
- `Fh1PlanResolve`: 0.5 %.

**Elsewhere:**
- The decoder's own packet and register work is ~12-17 %, flat over many lines.
- `write_watch_fault_trace` reports only while the perf counters run (`ResetFrameCounters`), so it printed nothing in a plain drive.

**What would still move fps by more than a few %:**
- (a) A decoder that doesn't write registers. The frame lists would need to carry everything the replay reads from the decoder's registers. The earlier attempt broke (see stage 1-5 notes), so the reader has to be found first.
- (b) Template-level command reuse for first-tile and outside-pass draws: keep a template's recorded Vulkan commands and redo only the constant uploads and changed bindings.

Both are multi-day changes.

## Lean executor, stage 4: the decoder's register writes wait (2026-11-07)

The decoder decodes the game's own commands, then drops its draws (the replay draws the frame lists instead). It still wrote every register it decoded, about 106,000 a frame. These were mostly fetch constants and render state, each with its backend side effects: texture and vertex-buffer invalidations, state hash and epochs.

**Who reads them.** In the decoder packet handlers, only these read the register file:
- `EVENT_WRITE_ZPD`, `REG_RMW` and `VIZ_QUERY`;
- `WAIT_REG_MEM` and its kin, through `ReadRegisterValue`;
- the viz-query check in `ExecuteDrawRecord`;
- the replay, which starts from the decoder's state (`BeginReplay` / `ResumeReplay`).

**Change** (cvar `native_v2_decoder_lazy_registers`, default on). This is the "decoder without registers" option, done safely: the registers aren't dropped, they wait.
- `PacketWriteRegister` and `PacketWriteRegistersFromMem` store into `decode_lazy_values_` and mark the register dirty, only when its value changes.
- `SyncDecodeRegisters` writes the pending values through `WriteRegister`, so the backend side effects still happen, once per register.
- Writes that act at once (scratch registers, `COHER_STATUS_HOST`, the gamma ramp) sync first and are then written directly.
- Syncs happen before every type-3 packet except draws, register and shader loads, buffer jumps, the bin mask/select packets, `EVENT_WRITE`, `EVENT_WRITE_EXT` (fixed extents to memory) and `INVALIDATE_STATE`.
- The replay syncs at `BeginReplay` and `ResumeReplay`.
- `ReadRegisterValue` and the viz-query check read the pending value if there is one.
- Lazy mode is switched at each swap (`OnSwap`), and never while `gpu_record_thread` splits.

**Syncs by packet.** The `syncs by packet` log line showed which packets were syncing for no reason: bin masks ~11,800 a frame, `EVENT_WRITE` ~4,300, `EVENT_WRITE_EXT` ~7,700. With those excluded, about 2,500 of the ~106,000 writes reach the register file, in ~270 syncs a frame (`WAIT_REG_MEM`, fences, swaps).

**Results.** 720p X2, back to back, both orders:

| Pair | Steady, on / off | Driving average, on / off |
|---|---|---|
| On first, off second | ~159.5 / ~155.5 | 186.3 / 176.7 |
| Off first, on second | ~160 / ~155 | 190.1 / 182.3 |

That is about +3-5 %. Checks: screenshots normal; 500 frames, 0 flashes; seam median 1.73, p90 2.44 (unchanged).

Not yet covered by a bench: menus, loading screens and cutscenes, which use other packets. Any packet that reads registers is synced, so they should be fine, but a play-test is the check.

## Lean executor, stage 5: register writes wait inside copied runs (2026-11-07)

**Handover between decoder and replay is not a target.** The replay's begin and end (putting the decoder's registers back) were measured at 0.015 ms a frame, with ~370 registers restored.

**Change** (cvar `native_v2_tile_run_lazy_registers`, default on). Inside a later tile's copied run (stage 3), nothing reads registers until the run ends, so:
- The replay's register commands go to the pending values from stage 4 (`DecodeLazyStore`).
- The run's draws are passed over at the top of `Draw()` (`TileRunCovers`), before their per-draw register writes, window setup and vertex copies.
- Pending values are flushed before any other command, before a draw outside the run, and at the end of a tile, pass, chunk or replay.

**Results.**
- Later tiles: 0.49 -> 0.44 ms a frame.
- 720p X2, back to back, both orders:

  | Pair | Steady, on / off | Driving average, on / off |
  |---|---|---|
  | On first, off second | ~156 / ~155.7 | 186.2 / 183.7 |
  | Off first, on second | ~155.7 / ~153 | 185.3 / 178.6 |

  That is about +1-3 %.
- Checks: 0 flashes; seam median 1.70, p90 2.45; picture normal.

What the later tile still costs is the walk over its register words: ~20 per draw, ~80,000 a frame.

**Where the thread is now** (self time): NativeV2 `Step` 10.9 %, `IssueDrawImpl` 10.2 %, decoder `ExecutePacket` 7.3 %, `ReplayChunk` 4.7 %, `UpdateBindings` 4.1 %, replay register runs 3.5 %. Contended global-lock time is ~1.5 %: guest write faults against the page protection.


## Lean executor, stage 6: copied runs walked in one tight loop (2026-11-07)

**Two changes**, both default on:
- `native_v2_tile_run_net_registers`: inside a later tile's copied run, a register command on render state or constants (0x2000 and up) is copied whole into `list_registers`, and its range is marked in a bitset. At the run's end, only the registers whose final value differs from the register file are written: constants go in runs, others one by one.
  - About 35,000 commands a frame are handled this way; ~13,000 registers are written at run ends.
  - On its own this saved only ~0.03-0.05 ms a frame. Per-word bookkeeping was not the cost.
- `native_v2_tile_run_fast_walk`: the run is walked in one tight loop in `ReplayChunk` (`RunFastWalk`). The loop handles only the run's register commands, the draws it covers (counters only) and their vertex data. Anything else, or the lockstep draw target, goes back to `Step`.
  - About 25,000 commands a frame. The cost was the per-command dispatch through `Step` and `Draw`.

**Results.** 720p X2. The machine ran slower overall this session (first tile ~3.0 ms vs 2.15 before), so compare pairs only.

| Run | Later tiles, ms/frame | Steady fps | Driving average |
|---|---|---|---|
| Stage 5 (both off), first | ~0.70 | 146-152 | 174.6 |
| Stage 6, second | ~0.52 | 152-157 | 183.4 |
| Stage 6, first | ~0.51 | 152-158 | 179.3 |
| Fast walk off, second | ~0.63 | 153-155 | 177.2 |

Later tiles: about -0.18 ms a frame against stage 5, about +3-5 % fps.

Checks: 500 frames, 0 flashes; seam median 1.69, p90 2.43 (unchanged); picture normal.

The later tile is now ~10 % of the replay. The first tile's full draws (~60 %) and the passes outside tiling (~20 %) are what remain.

## After stage 6: run-end flush fix and profile (2026-11-07)

**Fix.** `FlushRunNet` (stage 6) looked at all 64 bits of each word in its span, about 11,000 checks per flush, and that was 2.3 % of the thread on its own. It now visits only the set bits (`countr_zero`). Results:
- Later tiles 0.49 -> 0.42 ms a frame (matched runs `lean8_qpc` vs `lean8_nlg`).
- 500 frames, 0 flashes; seam median 1.57, p90 2.37.

**Profile** (no cost model), GPU Commands self time:

| Function | Self time |
|---|---|
| IssueDrawImpl | ~11 % |
| NativeV2 Step | ~9 % |
| Decoder ExecutePacket | ~7.5 % |
| UpdateBindings | ~5 % |
| Decoder register stores (lazy) | ~2.5 % |
| UpdateSystemConstantValues, WriteRegistersHost, ReplayChunk | ~2.5 % each |

Ruled out:
- Timers (`RtlQueryPerformanceCounter`) are 0 % without `--gpu_draw_cost_model`; with it they are ~3 %.
- The vcruntime copy time (`_NLG_Return2` in the sampler) is mostly real page uploads (`CopyPagesForUpload`, ~1.9 %, ~650 pages a frame), then Step's `list_registers` copies (~1 %) and constant gathering.
- `SharedMemory::RequestRange` / `RequestRanges` are ~9 % inclusive, but that is real work: uploads and resolve re-protection. Their fast paths already answer valid pages from the bitmaps.

The cost model puts a full draw at ~500 ns over ~20 steps of 8-46 ns. No single step is left to cut. Moving fps further needs one of the structural options from "After stage 3".

## Billboard flicker from run copies, fixed (2026-11-07)

**Report.** A streamed ad billboard in the city appeared and disappeared from frame to frame at 4K. Play-test bisect on the user's save:
- Stages 4-6 off: still flickers.
- All of today's stages off: gone.
- Only `native_v2_tile_run_copy` off: gone.

**Cause.** `native_v2_tile_run_verify` (debug, new) puts each copied draw through the reuse checks against tile 1's real state. About 3 million draws matched in state, shaders, draw words and texture views. The only difference: in the city, a few copied draws a log interval found their texture outdated, with an upload due in tile 1. A copied draw skips `RequestTextures`, so that upload never happened. With verify on (copies kept, textures requested), the user saw no flicker.

**Fix** (cvar `native_v2_tile_run_texture_check`, default on):
- Tile 0 records the `Texture*` list of each draw (`TextureCache::CollectBoundTextures`).
- A run ends before a draw any of whose textures is outdated now (`AnyTextureOutdated`). That draw goes through the reuse or draw path, which uploads.
- A global "any texture outdated" count was tried first. It cut every run (~4,000 cuts a frame, later tiles 0.42 -> 0.92 ms): each tile's resolves outdate textures every frame.
- Per texture: 0 cuts on the bench drive; later tiles 0.35 ms; driving average 181.
- Not yet confirmed by eye at the billboard.

## ReGPU (zer0ducksgiven/ReGPU) studied (2026-11-10)

A Direct3D 12 Xenos renderer for XenonRecomp ports (FM2 origin; FM4, FH1 and PGR4 in its commits). MIT licensed. Cloned to `tools/reference/ReGPU`. It can't replace our backend: D3D12 only, XenonRecomp ABI, assumes a 720p game.

What it does, set against ours:

| ReGPU | TDU2 |
|---|---|
| `RecordedList`: D3D12 calls into a compact buffer, replayed into the driver on a worker ("~15% of the command processor per draw") | Already have: the deferred command buffer plus `vulkan_async_submission` |
| Fence writes after the host GPU on their own thread (PGR4 25 -> 41 fps) | Fence work done earlier ("Fence wait and decoder split"); 0 held fences |
| Textures hashed ahead on workers, spot-checked at the draw | Our `RequestTextures` is ~2.5 %; small |
| Tile merge (a later tile drops the draws the first tile drew) | Our tile reuse and run copies |
| **Draw workers** (`src/gpu/gpu.cpp` "Parallel draw segments", `renderer.cpp` `Workers` / `TranslatePiece`) | **Not done: the one idea aimed at our limit** |

**Draw workers, how they work:**
- Between resolves, fences, swaps, waits and interrupts, the command processor logs draws with the register writes and shader loads between them. Every 128 draws it takes a snapshot: the whole register file, the shaders and the tile state.
- At the segment's end, the log is cut at snapshots into about equal pieces. Workers translate the pieces into their own command lists, executed in order.
- Uploads a worker makes go to a per-segment prep list, run before the segment's draws.
- Each thread has a `DrawContext` (list, bound surfaces, shaders) and its own caches, backed by a shared read-locked per-frame map.
- Segments too small to share (under ~192 draws by the last frame's sizes) are drawn directly.
- Occlusion queries are logged so a query's begin and end land in one piece.

**Results and caveats:**
- Off by default in ReGPU: "measured slower than the serial path so far (per-draw cost roughly doubles across threads and the command processor waits for each segment)".
- PGR4 turns them on with 3 workers on 6+ threads (5800X): 116 -> ~155, driving 111 -> 137, New York 125 -> 151 (+25-33 %).
- Getting there took many fixes: shared texture prehash, thread-safe dynamic buffers, shared per-frame caches, no per-draw shared atomics, and tile widening decided when a draw is logged ("the lower tile went blank").

**For TDU2:**
- Our frame lists already are such a log, and `Walk::State` / `SaveState` such a snapshot.
- A tiled pass's first tile (~4,000-5,000 draws, ~2.3 ms) and the passes outside tiling (~1.1 ms) are the parallel candidates. With 3 workers at twice the per-draw cost, ~3.4 ms could become ~1.7 ms, from a ~6.3 ms thread frame: perhaps +25-35 %, in line with PGR4.
- The cost is making `IssueDrawImpl` run on several threads. Per-worker contexts are needed for:
  - the register file view and current bindings and state caches;
  - a deferred command buffer per piece (word streams, concatenated in order, each piece starting with a full rebind);
  - the Fh1 executor's target state;
  - descriptor and constant ring allocation.
- Locks or a prep stream are needed for texture cache requests and uploads, shared-memory `RequestRange`, and pipeline lookups.
- Tile 1's run copies need tile 0's pieces recorded first.
- Lockstep timing: a segment is translated when the decoder reaches its end, not draw by draw. That reopens the in-place dynamic-mesh race that lockstep fixed (torn vertices). ReGPU hit similar "exploded geometry" and fixed it with fence ordering.
- Multi-week. Worth it only as staged, measured steps with the serial path kept as the default until it wins.

## Phone-like CPU test for the iPhone Duo (2026-11-10)

**Target.** iPhone Duo (A20 Pro: 2 fast cores and 4 efficiency cores, 7-core GPU; inner screen 1878x2670, 120 Hz).

**Setup.** `perf_drive.ps1` now takes `-FpsLimit` and `-Affinity`. Settings:
- Object distance 1, `native_v2_reflection_faces=2`, `tdu2_car_shadow_resolution=768`, 720p.
- `-Affinity` doesn't work for this: the SDK's `EnableAffinityConfiguration` resets the process mask at boot. Use `--host_cpu_simulation=0,2` (separate physical cores) instead.

**Results** (9800X3D, red car drive):

| Cores | Steady fps | Driving average | GPU Commands thread |
|---|---|---|---|
| All 16 | ~190 | | 99.7 % (all threads together ~3.2 cores of CPU) |
| 4 (`0,2,4,6`) | ~176-179 | 184.9 | |
| 2 (`0,2`) | ~88-90 | 95.2 | 49 % of the 2-core total |
| 2, capped at 60 | 60.0 throughout | | 28 % |

The capped run's busiest threads together use about half of the 2 cores.

**Reading.** Two desktop cores hold 60 with about 1.5x headroom. On the phone that margin has to cover:
- the fast cores' speed under sustained heat;
- MoltenVK's cost;
- iOS's 16 KB pages (coarser write watches).

More CPU savings in the renderer and the game threads widen the margin. The GPU side (phone GPU, 720p plus MetalFX) is not measured here.

## Single-pass tiling with tall tile-local textures: design (2026-11-11, from the iPhone work)

**Why.** Warm, the iPhone Duo is GPU-bound: ~19 ms of GPU a frame at the PHONE settings, ~14 needed for 60. Measured there by leaving parts out (`REX_...` in `Documents/env.txt`, Metal System Trace):

| Part | GPU ms a frame |
|---|---|
| FSR 1 upscale and present | ~2.4 (bilinear: 0.3) |
| Tiling pass geometry drawn per tile (`native_v2_debug_tiles=1` against 0) | ~2.7 vertex, ~0.7 fragment |
| Resolve compute dispatches (~70 a frame) | ~4 |
| 2x MSAA | ~0.8 |

On an M1 Mac (GPU-bound too) `native_v2_debug_tiles=1` runs 49.7 fps against 32.9.

**What one tile over the whole surface gets wrong.** With `--tdu2_test_shots=60` (the guest output written to `shot_060.bmp`) the frame is right except in the lower half: a streak under tall objects and a different haze. No seam band: every draw rasterizes at screen rows, so the shared start and the scene agree (unlike `native_v2_tile_prefix_once`).

**The cause, exactly** (`--gpu_log_tile_textures`, `--fh1_texture_reload_probe`; daytime street):
- Only two textures are tile-local, both 1280x384 and both sampled with **unnormalized coordinates** (pixel positions): `05380000` (format 6, 118 shaders) and `08E46000` (format 23, 6 shaders).
- Per tile, both tiles' resolves land on the same rows: tile 1 `rect 0,0-1280,384 -> 05380000`, tile 2 `rect 0,0-1280,368 -> 05380000`.
- The frame list holds tile 2's resolve as `rect 0,352-1280,720` with its origin 352 rows before the texture (`051C8000`, `08C8E000`). As one tile that resolve finds no texture to write directly (`direct 00000000`), so the texture keeps tile 1's rows and the lower half of the screen samples past row 383 (clamped).
- The full-height destinations (`08AAE000`, `09026000`, `08716000`) already come out right as one tile: both list resolves share one origin.

**Design.** In a tiling pass replayed as one tile:
1. *Find the tile-local textures:* a pair of resolves on the tiled surface, the second with `rect.top >= tiles[1].y1 & ~31`, whose origins differ by exactly those rows (so both land on the same memory). The first's origin is the texture's base B.
2. *Make the texture tall for the host:* fetch constants the replay writes with base B and 1280x384 get height 720 (the registers the draw path reads, not the list mirror). The shaders' unnormalized coordinates are then divided by 720, and screen rows 384-719 are real texels. The texture cache makes a 1280x720 texture at B.
3. *Fill it from both resolves:* the first writes rows 0-383 directly (a partial direct write, as `fh1_direct_resolve_outdated_partial`); the second writes image rows 352-719 through `ResolveToMemory`'s `image_row`, while its memory write stays where the console's is (rows 0-367 at B).
4. *Never reload it from memory:* guest memory only has 384 rows at B; the rows after belong to other textures, whose writes must not mark the tall texture outdated.

Steps 2-4 are in the texture cache and the executor's direct-resolve path; step 1 is in `NativeV2::BeginPass`. To check: the lower half against the per-tile frame (`runs/mac_check.sh` with `--tdu2_test_shots`), night and rain (other tile-local bases appear at night: `08380000`, `06F80000`), then the Windows seam and flash checks.
