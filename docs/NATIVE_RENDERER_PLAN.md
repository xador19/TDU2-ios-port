# TDU2 native renderer: plan and findings

Goal: 120 fps everywhere at high resolution with low CPU/GPU load, on PC and later iOS, by
drawing the game through Vulkan at the Xbox graphics-library (XDK D3D) level instead of
emulating the Xenos GPU (PM4 decode, EDRAM, resolves, the guest memory mirror).

## Why (measured 2026-10-27)

- 720p party: GPU ~10-12 ms/frame even at the original resolution (profiled) - overhead,
  not pixels. 4K party ~80 fps, GPU bound; 720p holds the 120 cap.
- `GPU Commands` (our PM4 decoder) is the CPU limit at high fps: ~73% per-draw work
  (`IssueDrawImpl`), ~2,850 drawn draws per frame at the party (~5,600 decoded).
- The game's `RenderThread` shows 100% but is mostly XDK spin-waits on the GPU
  (`sub_883AB0C0` polling via `sub_88390008`, under the present `sub_883AE250`).
- Note: `--fh1_native_gpu_profile` itself slows the game a lot; judge fps only with
  `scripts\party_bench.ps1` (hands-free, auto-advance pad, fixed party view).

## The decisive census (decoder side, `--tdu2_d3d_census=true`)

Per frame at the party: ~2,850 draws; 19 top-level command segments, 57 nested buffers.
**~2,560 draws (90%) are in the frame's own segments, ~288 (10%) in nested buffers.**
TDU2 is mostly immediate mode - the case where taking the game at its D3D draw calls works.
Forza (Pinyon Shift) was the opposite (most of the scene in prebuilt display lists), which is
why its D3D-level renderer research stopped (see tools\reference\pinyon-shift\docs\
D3D_RENDERER_RESEARCH.md).

## XDK D3D map so far (TestDrive2_DLL.xex, base 0x88000000)

Library block about 0x8838_0000-0x883C_8000 (from PM4 packet-header immediates in code).

| Function | What it writes | Notes |
|---|---|---|
| sub_883AE250 | calls VdSwap | present / D3DDevice_Swap |
| sub_883AB0C0 | wait loop | waits on a GPU progress word (device+10896) |
| sub_88390008, sub_8838FCDC | spin/wait helpers | |
| sub_883B9028 | DRAW_INDX | draw writer; device in r3, write pointer at device+0x10 |
| sub_883BB590 | DRAW_INDX | second draw writer (indexed / predicated?) |
| sub_88394D48, sub_88394EA8 | DRAW_INDX_2 (+IM_LOAD_IMMEDIATE) | built-in shader draws (clear/blit?) |
| sub_8839AD70, sub_8839ADA8, sub_883C3728 | DRAW_INDX_2 | inline-index draws (UP draws / resolve?) |
| sub_883A4488, sub_883A4544 | VIZ_QUERY | occlusion queries |
| sub_88390B70, sub_883AA470 | INDIRECT_BUFFER | command buffer calls / kickoff |
| 0x887CD000-0x887CF000 | SET_CONSTANT, SET_STATE, IM_LOAD, LOAD_CONSTANT_CONTEXT | a second packet writer outside the library (engine-side or D3D command-buffer recorder) |
| sub_882F8298/82E8, sub_88329C38/9E70 | DRAW_INDX_2 | game code writing draw packets itself |

Those PM4-immediate draw writers turned out to be cold (0 calls at the party). The hot path was
found with `--gpu_trace_ib_writers` (who writes the command segments) and entry probes
(mid-asm hooks, `config/testdrive2_dll_hooks.toml` + `src/tdu2_guest_hooks.cpp`):

| Function | Calls/frame (party) | Called from | Role |
|---|---|---|---|
| sub_883AE250 | 1 | game 889BE7F4 | present (D3DDevice_Swap) |
| **sub_883A8580** | **~2,424** | game 889BDE4C (~1,788), 889BDEC8 (~636) | **the draw (indexed)** |
| sub_883BD318 | ~3,221 | inside 883A8580 and 883AC948 | per-draw state flush |
| sub_883BD6B0 | ~1,733 | 883A8580 (+0x48, +0x68) | shader constant flush (VS from device+1920 to reg 0x4000, PS from device+6016 to 0x4400) |
| sub_883BD558 | ~1,579 | 883A8580 | per-draw state flush |
| sub_883BE810 | ~1,367 | 883A8580 | fetch-constant (texture/vertex) flush |
| sub_883AC948 | ~148 | game 889BE78C (92), 889BE0DC (54) | second draw type (non-indexed / UP?) |
| sub_883BE428 | ~108 | 883BECAC | ? |
| sub_883AFC60 | ~37 | 883B0124/0B8 | ? |
| sub_883A9770 | ~12 | 883A88F4, 883BA5xx | ? (render target / resolve?) |
| sub_883AA928 | ~8 | 883AAD78 | ? |

Draw entry 883A8580: r3 = device, r4 = primitive type, r5..r7 = count / start / index data
(the caller computes the index address from a table at 0x880F8FA0). Before drawing it flushes
dirty state by 64-bit dirty masks at device+0x00..+0x28 - the standard XDK device layout, so the
device holds a complete state shadow (constants, fetch constants, render state) to describe a
draw from.

**TDU2's renderer core is game code at about 0x889BD000-0x889BE800**, run by the game's
`RenderThread`: it replays the engine's render-command list and calls the draw (two sites), the
second draw type (two sites) and present. This is the natural place to plug a native renderer in.

## Device layout (from the draw 883A8580 and its flush helpers)

The XDK device state is a shadow of the Xenos register file; the draw writes its own PM4
(`0xC0032201` DRAW_INDX, or a predicated tiling copy) straight into the command buffer.

| Device offset | Holds | Flushed as |
|---|---|---|
| +0x00..+0x28 | six 64-bit dirty masks (VS consts, PS consts, three context-register groups, fetch) | |
| +0x30 / +0x38 | command buffer write pointer / limit (`sub_883AACE0` grows it) | |
| +1920 | VS float constants (256 x vec4) | reg 0x4000 via 883BD6B0 |
| +6016 | PS float constants (256 x vec4) | reg 0x4400 via 883BD6B0 |
| +10112 | bool/loop constants | reg 0x4900 via 883BD318 |
| +10368, +10444, +10528, +10548, +10596, +10680, +10832 | context-register runs 0x2000, 0x2100, 0x2180, 0x2200, 0x2280, 0x2300, 0x2380 | 883BD318 (writes a register run per set dirty bit) |
| +10560 | fetch-constant state | 883BCF80 |
| +10940 bit 0 | predicated tiling active (draws also logged at +13424..+13440 for per-tile patching) | |
| +12612 | current index buffer object (+0 flags, bit 31 = 32-bit indices; +24 address) | |
| +12868 / +12872 | current vertex / pixel shader objects (microcode loaded by 883BE810 with IM_LOAD_IMMEDIATE) | |

## What the Pinyon data says about the hook layer (read 2026-10-27)

Pinyon built the hook layer this plan's step 3 describes (DL-2.1: replace immediate draw calls
with descriptions applied by the decoder) and measured it **net negative** (+0.10 ms CPU), and a
whole-frame version saved under 1 ms. What remained was the backend's per-draw work, not packet
parsing. TDU2's device is a Xenos register mirror, so a hook layer would feed the same backend
and save the same nothing. Two kinds of gain remain:

- **GPU (the 4K limit):** in the 4K profile (`sg18`-`sg24`), Xbox-only work is ~5.8 of ~16.4
  profiled ms: EDRAM transfers 3.3 (mostly depth at EDRAM base 1024 switching between 4x, 2x
  and 1x guest MSAA layouts, ~0.15-0.5 ms each), resolves 1.5, texture loads/reloads 0.9.
  `fh1_reuse_clean_tiles` did not change transfers. Native render targets (one host image per
  D3D surface, as Unleashed does) remove these.
- **CPU (the 720p/high-fps limit):** a leaner per-draw backend driven by the device's dirty masks
  instead of re-deriving all state per draw (`IssueDrawImpl` ~73% of the decoder thread).

## Step 1 landed: XDK clears as host clears (2026-10-27)

The 4K transfers came mostly from the XDK clear, `sub_883B0170` (r3 device, r4 D3DCLEAR flags
0x10 depth / 0x20 stencil / 0xF targets, r5 target index, r6-r9 rect, r10 color vec4, f1 depth,
stencil at entry r1+92; single exit 883B06D8). Its helper 883AFF18 clears the aligned middle as a
quad in 4x MSAA mode and the edges at 1x; color-only clears go through a depth surface over the
color tiles. Each mode switch transferred the whole surface there and back (~34 clears and ~196
transfers a frame at the party).

- Game side (`tdu2-sg/config/testdrive2_dll_hooks.toml`, `src/tdu2_guest_hooks.cpp`): hooks at
  the clear's entry and exit write "D3DK" NOP markers into the device's command buffer
  (`rex/system/d3d_draw.h` kClear*), ~40 a frame.
- ShiftGlue: the decoder records the markers; the executor (`fh1_xdk_clears`, default on) marks
  the tiles each bracketed draw would claim as cleared (owner = a clear key, msaa field 3),
  skips the draw, and clears whichever surface claims those tiles next (or the resolve's
  surface first, for resolves of cleared tiles). Diagnostics: `fh1_trace_sequence_frame=N` logs
  one frame's renderings, transfers, clears and resolves in order.
- Result, `party_bench`: **4K party 77 -> ~106 fps** (sg45 vs sg52/sg53), picture unchanged;
  720p holds the 120 cap. Transfers ~196 -> ~50 a frame (the rest are small color mip chains).
- Left: ~1 declined depth-only clear a frame; color-as-depth tiles later claimed as depth are
  skipped (`xdk_clear_other_kind`, not seen yet). Probe slots 2 and 4-12 are leftovers from the
  search (they lock a mutex per call on hot functions: drop them before CPU-bound measuring).

## 4K shadow stripes fixed (2026-10-27)

Driving at 4K showed vertical stripes over everything in shadow. Not the clear change (same with
`fh1_xdk_clears=false`): TDU2 writes single samples of its half-width 4x MSAA surfaces and reads
them as full-width 1x pixels, and `fh1_scaled_msaa_single_sample` kept one host sample per pixel.
`fh1_single_sample_keep_4x` (default on) keeps 4x surfaces at 4 host samples while 2x and 1x stay
single-sampled. Street (`scripts/road_bench.ps1`, boots a copy of `runs/play/user`, taps for 24 s
then the street from 40-100 s): 76.7 fps with the fix, 80.9 striped. 4K street at a standstill is
GPU-bound (~95% GPU) and the next target.

## Depth-only / stencil-only XDK clears (2026-10-27)

TDU2 clears stencil alone (flags 0x20) on the scene depth before its shadow passes; those were
declined and cost a 768-tile 2x->4x->2x round trip per screen tile. Now cleared in place in the
surfaces owning the tiles (`ClearXdkAspectInPlace`, aspect-only VkClearAttachment), ownership
unchanged. Transfers on the street ~2,800 tiles a frame. 4K street 76.7 -> 79.8 fps, party
~106 -> 110.9. Street GPU profile (sg60, profiled ms): main scene 2.9, shadow map 1.3 (rendered at
3x scale), resolves 1.5, vertex/index uploads ~1.9 (~400 small uploads), car reflection faces 0.8
(96 renderings), luminance chain 0.7 (85 tiny renderings), transfers ~0.7.

## Uploads in the submission prologue (2026-10-27)

Each vertex/index upload mid-rendering ended the rendering (~558 a frame on the street, of ~830
renderings). `vulkan_shared_memory_prologue_upload` (default on, hot): pages the open submission
has not used yet (page GPU-use tracking, now also marked by GPU writes in `RangeWrittenByGpu`) are
copied in a prologue stream of the deferred command buffer, executed first between two global
barriers; only pages already used in the submission copy in order. Renderings ~830 -> ~284 a
frame. **4K street 79.8 -> 108.4 fps; 4K party now at the 120 cap**; 720p party 120 cap; pictures
unchanged. Remaining rendering breaks: resolves (~142 a frame).

## Native mip generation for the reflection maps (2026-10-28)

TDU2 rebuilds the mips of two reflection cubes (256 and 128, 6 faces) and two 256 2D textures
every frame: a draw sampling level n (mip_min == mip_max == n) into a small surface, then a
resolve into level n+1 (~78 passes a frame, each a rendering, a resolve with up to 4 targets and
their barriers). `fh1_native_mips` (default on, hot): such a draw followed by a resolve into level
n+1 of the same texture (base and mip pages) is learned; later ones skip both and the levels are
built with linear vkCmdBlitImage (all pending faces per level) before the next other draw,
resolve or swap (`VulkanTextureCache::GenerateTextureMips`; texture images now have
TRANSFER_SRC). A learned pass not followed by its resolve is unlearned for good. ~66 passes a frame
replaced, 0 mismatches. 4K street: 114.8 fps / 94% GPU busy off -> 119.4 / 89% on. Bound test
(`fh1_debug_skip_small_targets=2`, skips all small targets): 119.6 / 84%.
Benchmarks now log GPU busy %, power and clock (nvidia-smi). Reflection look (blit 2x2 box vs the
game's own downsample shader) not yet checked on the car paint in third person.

## Direct resolve targets at other rows (2026-10-28)

The shadow cascades resolve into 768x768 textures at 07A80000 and 07CC0000, also sampled through
a 768x3072 texture at 07A80000. The second resolve's candidates had the 768x3072 at row 768,
dropped by the rule that further targets share the first's rows, so it was invalidated and
reloaded (9.4 MB, at 3x scale) every frame. Color resolves now keep targets at other rows; the
resolve's own dispatch writes the first texture (and the second if at the same rows), further
ones go in dispatches of their own, a pair only when its rows match. Texture reloads on the
street ~0.39 -> ~0.15 ms a frame (the extra dispatch costs ~0.07). The 1280x720 f31 loads at
08716000/088CE000 (resolve pack not directly writable) remain (~0.14 ms).

## Untiling the two-strip scene (in progress, 2026-10-28)

TDU2 draws its main scene with predicated tiling in two strips (first pass bin select 0x80000003,
window offset 0; second pass select 0x0C, window offset -352; second-pass draws carry mask
0x8000000F, per-strip state masks 0x3 / 0xC). ShiftGlue's `fh1_untile_predicated_tiling` (off on
Windows) draws the first pass at full height and skips the second pass's draws: on the 4K street
GPU busy 82% -> 73% (203 W vs 231 W), 120 fps. But the screen's lower part stays black (sometimes
flashing red). The second strip's resolves do run (TILETRACE: woff 7EA00000 sel C; sequence
trace: `R 0/16/2x/c0 0,16 1280x352`, direct targets at row 352) and it is not the XDK clear
handling (black with `fh1_xdk_clears=false` too). Next: check what the untiled surface holds at
rows 352-720 when the second strip resolves (untile_band source offset, EndUntiledTiling copy
down, and whether first-pass draws actually cover rows below 384 - scissor/viewport extension
`untile_first_tile` vs TDU2's window scissor). Test runs now go to the left monitor
(`boot_capture.ps1 -Monitor left|right|main`, window-only PrintWindow captures).

### Untiling, continued (2026-10-28)

- With every later-pass draw also drawn (`fh1_debug_untile=2`), the lower band shows red (a later
  per-tile clear to 1,0,0,1) over a car silhouette: TDU2 post-processes inside each tile, so with
  everything untiled the first pass's full-height post-processing overwrote the scene's lower band
  before the second pass resolved it.
- Added `fh1_untile_first_segment` (default on, only with untiling): the first pass untiles its
  segments (split at resolves) up to the scene (the segment with the most draws in the last
  first pass); later passes drop draws until the resolve to the scene's destination, then run
  tile by tile. Now ~2,900 draws a frame are skipped (the scene is drawn once), but the lower band
  is still black, with or without `fh1_xdk_clears`.
- Cause: the executor's EDRAM bookkeeping assumes later tiles only resolve (FH1). TDU2's second
  pass draws its post-processing at window offset -352: the command processor moves those draws
  to the untiled surfaces' screen rows 352-720 (viewport/scissor), but PrepareTargets claims and
  transfers EDRAM tile rows 0-368, so their inputs (and XDK clear keys) land at the wrong rows.
  Next: in untiled later passes, offset claims/transfers/clears by the band (untile_band, as
  resolves already do), or keep the post segments' surfaces tiled while only the scene's are tall.
- Untiling stays off by default; nothing changes without `--fh1_untile_predicated_tiling=true`.

## Plan

1. **Map the API** (in progress): name the D3D entry points (Draw*, SetTexture, SetRenderTarget,
   SetVertexShader/PixelShader, SetStreamSource/Indices, Clear, Resolve, Swap, Begin/EndTiling,
   command buffers) and the device layout (command pointer device+0x10, register shadow,
   dirty masks). Prior art: Simpsons `simpsons/re/` notes, Unleashed's ~45 hooks
   (`UnleashedRecomp/gpu/video.cpp`), Pinyon's D3D draw path (`shiftglue-sdk`
   `include/rex/system/d3d_draw.h`, `pinyon-shift/src/native_renderer/d3d_draw.cpp`).
2. **Full census with game-side marks**: hook the draw entry points to mark their packets
   (`rex::system::d3d_census::MarkPacket`), so every drawn draw is attributed to its API call;
   size the 10% nested share and the engine-side writer at 0x887CD000.
3. **First native slice**: replace the immediate draw calls with descriptions built from the
   device state (ShiftGlue's DL-2.1 path: `d3d_draw::PublishArena` + replacement markers),
   verify mode first (decoder compares), then draw mode. Keep the PM4 path as fallback for
   lists and anything unrecognized.
4. **Grow it**: textures and buffers created/locked through hooks (no memory mirror/watches),
   render targets and resolves natively (no EDRAM emulation), shaders AOT through ReXGlue's
   SPIR-V translator.
5. **Then**: remove the spin-waits (sleep instead), depth/shadow quality, upscaling option,
   iOS (MoltenVK) bring-up.

Measure every step with `scripts\party_bench.ps1 -Scale 1` and `-Scale 3` (baselines: 720p
120 cap, 4K ~80).
