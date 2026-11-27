# TDU2 to iOS: handoff

For the Claude on the Mac, which ported Pinyon Shift (Forza Horizon 1) to iOS. This kit is Test
Drive Unlimited 2 (Xbox 360), recompiled on the same SDK family: **ShiftGlue**, Pinyon's fork of
ReXGlue 0.10.0, here on branch `tdu2-native-v2` (`tools/shiftglue-sdk`). It runs on Windows with
the FH1 native Vulkan renderer (`--gpu_plugin=fh1 --native_v2`) at 4K and 120+ fps. The goal is an
iOS build. The final build must run on the phone alone: no Python, no helper process, no server
socket (the casino's server is already built into the game, see below).

## What is in the kit

| Path | What |
|---|---|
| `tdu2-v4/` | The game project: `src/` (hand-written host code), `config/` (codegen and hooks), `generated/` (recompiled PPC, about 310 MB of C++), `tdu2_manifest.toml`, `CMakePresets.json` (has mac-arm64 presets, no iOS). No build output. |
| `tools/shiftglue-sdk/` | The SDK, with its git history (branch `tdu2-native-v2`). Not pushed anywhere: its origin belongs to someone else, never push it. |
| `game/` | The disc's files (`--game_data_root`). |
| `dlc_installed/` | All DLC, installed (`--tdu2_dlc_root`). The game code that runs is the DLC's v4 `TestDrive2_DLL.xex`. |
| `DLCS/` | The original DLC packages copied off the console (a backup; the game reads `dlc_installed/`). See `docs/V4_AND_DLC.md`. |
| `game_v4/` | Codegen inputs only: `Default.xex`, `TestDrive2_DLL.xex` (v4), `image.bin`. |
| `saves/play360/user/` | The user's real save. Copy it; never test on it. |
| `saves/play/user/` | A test save: a red car on a street at night, good for render tests. |
| `docs/` | Project notes: `CASINO.md`, `SETTINGS_MENU.md`, `V4_AND_DLC.md`, `NATIVE_RENDERER_V2.md`. |
| `scripts/` | Windows scripts (PowerShell/cmd), for reference: they show the build steps and launch options. |

## How it is built (Windows today)

1. SDK tools: `tools/shiftglue-sdk/out/<preset>/rexglue` (built from the SDK, `CMakePresets.json`).
2. Codegen, only after changing `config/*hooks*.toml` (the generated code in the kit is current):
   `rexglue codegen tdu2_manifest.toml` from `tdu2-v4/`.
3. Configure and build the game with the SDK from source:
   `cmake --preset <preset> -DREXSDK_DIR=<abs path>/tools/shiftglue-sdk -DREXGLUE_USE_VULKAN=ON`,
   then `cmake --build --preset <preset>`. When hooks change on Windows, the build is run twice
   (the first pass regenerates hook glue).

Targets: `tdu2` (the host executable: `src/main.cpp`, `src/tdu2_settings_menu.cpp`),
`tdu2_TestDrive2_DLL` (the recompiled game module plus our hook sources: `tdu2_guest_hooks.cpp`,
`tdu2_recorder.cpp`, `tdu2_game_log.cpp`, `tdu2_casino*.cpp`, `tdu2_orb.cpp`,
`tdu2_online_world.cpp`, `tdu2_quality.cpp`), `rexruntime` and the GPU plugin `rexgpu-fh1`. On
Windows the module and the plugin are DLLs loaded at runtime (`--gpu_plugin=fh1`). **On iOS they
need to be linked in or embedded as signed frameworks**, as Pinyon's port did.

Already made portable here: the Windows-only `/MAP` link option and CodeView debug info are now
`if(WIN32)` in `tdu2-v4/CMakeLists.txt`; `tdu2_settings_menu.cpp` guards its Windows bits (fonts,
opening a folder) and falls back to ImGui's default font.

## How it is launched

Arguments the game needs (from `scripts/play_v4.ps1`):

```
--game_data_root=<game>  --user_data_root=<save folder>  --tdu2_dlc_root=<dlc_installed>
--gpu_plugin=fh1  --native_v2  --tdu2_record
--xam_drive_type=1  --host_present_fps_limit=0  --pinyon_shift_fh1_source_presentation=true
--clear_memory_page_state=false
--log_file=<path>  --log_level=info
```

Environment: `TDU2_GPU_BACKEND=vulkan`. Settings the in-game menu changes live in `tdu2.toml` next
to the executable (render resolution, frame rate limit and so on); launch options override it. On
iOS these paths would point into the app's Documents (with file sharing on, the user copies `game/`,
`dlc_installed/` and a save in with Finder), and the arguments become defaults set in code.

Do not pass `--log_level` twice: a duplicate makes the game exit with "game data not present".

## TDU2-specific things the port must keep working

- **The casino (on by default).** The game signs in to LIVE and talks to its old servers. The SDK
  has in-process virtual hosts (`include/rex/net/virtual_host.h`): datagrams to a registered
  address and port go to a C++ handler, with no socket. `src/tdu2_orb.cpp` is the casino's server
  (registered for 208.95.185.198:9000). Exe cvars set at startup: `xam_report_live_signin`,
  `xam_title_servers` (see `tdu2_app.h`, `OnPreSetup`). Setting `tdu2_casino=false` plays fully
  offline.
- **Controllers.** `tdu2_controllers` (default `any`): any connected pad plays as player 1. iOS
  should use SDL's game controller support (MFi, Xbox, PlayStation pads). There is no touch
  control.
- **Hooks.** 76 mid-asm hooks in `config/testdrive2_dll_hooks.toml` (the file the manifest uses;
  `_fixed.toml` is an older copy codegen does not read), implemented in `src/*.cpp`. They are
  plain C++ on guest memory and are portable.
- **The settings menu** (F1, or Back+Start on a pad) is ImGui; on iOS only the pad opens it.
- **Saves** go to `--user_data_root` (the content folders for the profile and the save).

## iOS risks to check (seen in the SDK sources here)

- **Fibers:** `src/core/fiber_posix.cpp` uses `makecontext`/`swapcontext` (Darwin hides them
  unless `_XOPEN_SOURCE`). iOS may not provide them; Pinyon's port will show what was done.
- **Shared memory:** `src/core/memory_posix.cpp` uses `shm_open` on Apple (names hashed to 30
  characters). iOS sandboxing may refuse it; a file in the app's temporary folder, mapped shared,
  is the usual replacement.
- **Address space:** the guest's 4 GB and the physical views (0xA0000000 and up mirror physical
  memory) need a large reservation. iOS needs the
  `com.apple.developer.kernel.extended-virtual-addressing` entitlement (and
  `com.apple.developer.kernel.increased-memory-limit`).
- **MAP_JIT** is requested for executable mappings on Apple (`memory_posix.cpp`). The recompiled
  code is ahead of time, so no executable mapping should be needed; check nothing asks for one.
- **Platform defines:** the SDK's `CMakeLists.txt` stops on any platform but Windows, Linux,
  Android and macOS. iOS can probably build as `REX_PLATFORM_MAC` with an iOS-specific window,
  surface (MoltenVK `CAMetalLayer` through SDL) and entry point, the way Android is "Linux with its
  own surface and entry".
- **Memory budget:** at 4K and render scale 3 the GPU uses a lot of memory. Start at
  `resolution_scale=1` (720p, the console's) on the phone.

## Work in progress (uncommitted)

- Draw distance: `tdu2_quality_object_distance` (F1 OBJECT DISTANCE) now also scales the objects'
  own reach (hook at 0x88AD7F94), which fixed most pop-in.
- `tdu2_car_shadow_resolution` (F1 CAR SHADOW, default 1024): the player's car shadow map. The
  world's three shadow maps must stay 768 (any other size loses every shadow).
- Test and diagnostic options: `tdu2_test_hour` (forces the lighting's time of day),
  `tdu2_auto_drive_*`, `tdu2_stream_log`, `tdu2_pop_log`, `tdu2_test_dump_memory`, and in the SDK
  `gpu_log_target_setups` (render target, resolve and float texture logging). Diagnostics; off by
  default.

## Target: 60 fps on the iPhone Duo (added 2026-11-10)

**The phone.** iPhone Duo (folding): A20 Pro with 2 fast ("super") cores and 4 efficiency cores, a 7-core GPU, and a 120 Hz screen. Inner screen 7.6", 1878x2670 (unfolded landscape is ~1.42:1, squarer than the game's 16:9); outer 5.4", 1398x2034. RAM not stated by Apple.

**What sets the frame rate.** On the PC the limit is one thread: `GPU Commands`, the native v2 replay that records the Vulkan commands. Next come the game's `RenderThread` and `Main XThread`. Together the game needs ~3.2 desktop cores at ~190 fps, so at 60 about a third of that. Those three threads have to sit on the two fast cores. Audio, streaming, shader builds and the other light threads can go on efficiency cores.

**Phone-like test on the PC.** `--host_cpu_simulation=0,2` limits every thread to two physical cores; process affinity doesn't work, because the SDK resets it at boot. With the PHONE preset values (below), on a 9800X3D:
- 2 cores uncapped: ~88-90 fps steady (~1.5x headroom).
- Capped at 60: 58.6-60.1 throughout the drive.
- 4 cores: ~176-179.
- All cores: ~190.

The ~1.5x margin is what the phone's sustained clocks, MoltenVK and the 16 KB pages have to fit in.

**PHONE preset.** F1 > GRAPHICS > PRESET > PHONE (`tdu2-v4/src/tdu2_settings_menu.cpp`):

| Setting | Value |
|---|---|
| `resolution_scale` | 1 (720p) |
| `present_effect` | fsr |
| `anisotropic_override` | 3 |
| `native_v2_reflection_faces` | 2 |
| `tdu2_quality_object_distance` | 1 |
| `tdu2_car_shadow_resolution` | 0 (the game's 768) |
| `pinyon_shift_fh1_render_fps_limit` | 60 |

Make these the first-run defaults on iOS. The menu's own defaults are PC ones (4K, 120). On the phone, MetalFX would replace FSR 1 as the upscaler, as a later step.

**Measure first on the device**, before changing anything:
1. Whether the CPU threads (GPU Commands, RenderThread, Main XThread) or the GPU are the limit. Use the Metal HUD, Instruments' CPU and GPU tracks, and the game's own log lines:
   - `TDU2 guest fps` (every 5 s)
   - `Native v2 tiled passes` (replay ms a frame)
   - the native v2 stats line (`replay N ms/frame`)
2. Clocks over 10+ minutes of driving: thermal throttling decides whether 60 holds.
3. Where the threads run (fast or efficiency cores). Thread QoS / priorities may need setting so the three busy threads stay on the fast cores.
4. Frame pacing at 60 on the 120 Hz panel: every frame should take exactly two refreshes.

**Changes since the kit (2026-11-05)** that the phone needs. All are uncommitted on Windows, so bring a new kit or the diffs over. The PC CPU numbers above depend on them:
- The lean executor, stages 1-6, and the run-end flush fix: about +15 % CPU headroom.
- The billboard flicker fix (`native_v2_tile_run_texture_check`).
- The PHONE preset.

Details are in `docs/NEW_BACKEND.md`, from "Lean executor, stage 1" on.

## Working rules the user set

- Never push the SDK branch (its origin is someone else's). Commit only when the user asks; commit
  messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`. Leave
  `thirdparty/libmspack` out of SDK commits.
- Never test on the real save; use copies.
- Ask before launching the game for the user to play; automated test runs are fine.
- Keep files' line endings as they are (several are CRLF).

## Why 60 falls to ~45 on the phone (2026-11-15)

Measured with the "CPU" log line (macOS too) (every 5 s: cores busy, share on performance cores, watts, both clusters' clocks, busiest threads; `runs/phone_cpu.sh SECONDS NAME=value...` prints it for a configuration).

- At 60 fps the game's CPU work draws 3.7-4.5 W, the performance cores at ~4.3 GHz. After 10-60 s (sooner on a warm phone) iOS caps them at **1.44 GHz** in one step and holds the whole process to ~1 W; the GPU slows too (~21 ms of work a frame). Thermal state still reads nominal or fair. Same step parked or driving.
- Capped: ~40-45 fps, four cores busy, per frame ~16 ms RenderThread, ~16 ms Main XThread, ~14 ms GPU Commands, ~10 ms GPU Submission. The CPU is the limit there, the GPU second.
- No effect on the capped frame rate: Game Mode off (worse: capped at once), thread QoS (helpers on efficiency cores: worse, 28-38 fps), `native_v2_hold_fences=false`, uncapped, `gpu_idle_spin_count`, MoltenVK's `SYNCHRONOUS_QUEUE_SUBMITS=0` and `PREFILL_METAL_COMMAND_BUFFERS=2` (`USE_METAL_ARGUMENT_BUFFERS=1` hangs at 0 fps), a profile-guided build (`TDU2_PGO_PROFILE` in `ios/build.sh`; not shown to gain, not a clean A/B).
- Helps the GPU: `native_v2_single_pass` (iOS default; NEW_BACKEND.md) and `fh1_resolve_skip_memory=2` (resolve compute ~6 -> ~4 ms a frame; experimental, off by default).
- Capped-state CPU profile, driving: GPU Commands ~8 % in `EnablePhysicalMemoryAccessCallbacks` from `SharedMemory::OnGuestFrameEnd` and ~6.5 % in the idle yield; RenderThread ~8 % in access-violation handling (`QueryProtect` is a system call per fault), ~15 % in the recorder's `TakeCommands` and `Sync`; Main XThread ~4 % in fault handling.
- Automated runs: `tdu2_auto_advance` alone leaves the "you're now connected" prompt up; add `tdu2_auto_advance_a_until=50` to dismiss it and `tdu2_auto_drive_from=55` to hold the throttle. Judge a change only in the capped state, alternating runs: run-to-run noise is about +-1.5 fps and the budget shrinks as the phone warms.

## Leaner frames, measured on the Mac (2026-11-15)

`runs/mac_cpu.sh NAME [--option=value]` runs the street at the phone's preset and a 60 cap (parked, prompts dismissed; `DRIVE=1` holds the throttle) and prints the CPU each busy thread used per frame; repeat runs agree within ~0.1 ms. `runs/mac_sample.sh` adds a sampled profile. An M1, CPU ms a frame (RenderThread + Main XThread + GPU Commands + GPU Submission):

| Change | Sum | Note |
|---|---|---|
| Kept pages rewatched every frame | 30.3 | driving |
| ... every 120 frames (`shared_memory_kept_rewatch_frames`, iOS default) | 23 | driving; 30 and 480 the same |
| Profile-guided build (`runs/mac_pgo_profile.sh`, `TDU2_PGO_PROFILE`) | 26.2 -> 24.4 | parked, object distance 2: render -9 %, GPU commands -12 %, main -3 % |
| `tdu2_quality_distance=0.8` (phone preset otherwise) | 22.75 -> 21.95 | 4767 -> 4480 draws |
| `tdu2_quality_object_distance` 1.0 -> 0.8 | 22.75 -> 21.94 | 4428 draws |
| object distance 2.0 -> 0.8 with distance 0.8 | 26.4 -> 21.4 | 6224 -> 4127 draws |

No effect on CPU there: `gpu_idle_spin_count=0`, a sleeping `ppc_db16cyc_hint` mode (tried, removed), `tdu2_quality_ground_count` / `mass_instances` / `shadow_slices` / `shadow_distance` / `lod_factor`, `z_far=0.7` (-1.4 %).

The profile is flat after these: per draw ~1.3 us on the game's render thread (a fifth of it the recorder's `TakeCommands` and `Sync`), ~1.2 us on GPU Commands, ~0.8 us in MoltenVK; Main XThread is the game's own code, ~6.5 ms a frame whatever is drawn. Fewer draws is what moves all of them.

Settings to try for 60 on the phone when throttled (on top of the defaults: single pass, rewatch 120): `pinyon_shift_fh1_render_fps_limit=60`, `present_effect=bilinear`, `fh1_msaa_single_sample=true`, `native_v2_reflection_faces=1`, `fh1_resolve_skip_memory=2`, `tdu2_quality_distance=0.8`, `tdu2_quality_object_distance=0.8`, with a profile-guided build. Last phone numbers before the distance settings: 55-56 fps throttled and driving (58.6 best).

### The GPU ceiling on an M1 Pro (120 cap, phone preset with distance and object distance 0.8)

| Configuration | fps |
|---|---|
| Tiling passes per tile | 46.8 |
| `native_v2_single_pass` | 59.1 |
| ... with `fh1_resolve_skip_memory=2` | 67.9 (69-70 with the profile-guided build) |
| ... resolves not dispatched at all (wrong picture; the bound) | 77.0 |
| `native_v2_reflection_faces=0` | +2 |

At that ceiling the CPU threads use ~5-6 ms a frame each (enough for well over 120); the GPU is the limit, as it is on the throttled phone after the CPU.

Tried and removed: the 8_8_8_8 resolves as `vkCmdCopyImage` instead of compute. Every one of them has `dest_info` bit 6 (red and blue swapped into the texture), so the texture's bits are not the surface's. A resolve cheaper than the compute dispatch would need the texture sampled through a swapped swizzle instead, or a draw into it.

`pinyon_shift_fh1_render_fps_limit=0` does not uncap on macOS (the game stays at its 60): set 120 to measure above 60.

## Where the GPU's frame goes (2026-11-15, after the phone held 54-57 throttled)

Phone run of the build with every setting of `ios/env-60.txt`: 60 fps for 70 s, then the cap (this time 2.2-3.2 GHz and ~2 W, not 1.44 GHz) and 54-57 fps with no thread over ~50 % busy: the GPU is the limit there. Two dips to 44-49 fell on a save and other game events (low CPU use), not on rendering.

- Phone GPU, capped (Metal System Trace, earlier builds): fragment ~10 ms, vertex ~6 ms, compute (the resolves) ~4 ms a frame, ~18 ms busy; with the resolve dispatches skipped ~13.7 ms. On the Mac the same frame is vertex ~7 ms, fragment ~2.2 ms, compute ~1.2 ms: the vertex stage does not get faster with more GPU cores, the other two do.
- The vertex stage: ~1.03 M vertices a frame (main surface 743 k in the depth pass and the color pass, shadow maps 175 k, 256x256 targets 100 k; the "Native v2 targets" line now prints them). With every draw cut to one triangle (`fh1_debug_tiny_draws`) it is still ~3 ms: ~0.7 us a draw whatever it draws, the rest ~4 ns a vertex.
- The Vulkan command stream is lean (`TDU2_CMD_STATS=1` logs it): per frame ~4,200 draws, ~2,400 descriptor set binds, ~620 pipeline binds, ~450 index buffer binds, ~470 texture set pushes, ~100 renderings, ~110 dispatches.
- No GPU effect on the Mac (within noise): anisotropy 1, shadow distance or slices 0.5, mass instances 0.5, LOD factor 0.7. `native_v2_reflection_faces=0` +2 %, ground count 0.5 +3 %, distance and object distance 0.6 +8 % (3,626 draws). `runs/mac_gpu_knobs.sh` runs these.
- The resolves of a frame (`fh1_trace_sequence_frame`): the scene's color five times and its depth once (each as two half-screen dispatches), three full-screen post copies, the four 768x768 shadow maps twice each (a 768x768 texture and the 768x3072 atlas), and ~45 small ones (mip chains, each level again for every texture over it).
- `fh1_resolve_16_16_float_direct` (default on): the scene's 16_16_FLOAT copy (1280x720 at 08716000) writes its texture directly like the 8_8_8_8 ones; it went to guest memory and was loaded from there every frame. Mac +1.7 % (A/B twice), picture the same.
- Tools: `runs/gpu_channels.py` (GPU ms a frame by stage from an exported `metal-gpu-intervals` table) and `runs/gpu_passes.py` (one frame's encoders in order). MoltenVK does not pass debug labels to encoder names, and its timestamp queries give no per-pass times.
- The Mac's GPU-limited frame rate moves between ~70 and ~83 fps with what else the display is doing (an aerial wallpaper or screen saver): compare only runs taken back to back.

## Shadows and grass off; resolves as image copies tried (2026-11-15, late)

The Mac is not a GPU-limited test even at a 120 cap (the GPU is ~60-70 % busy; the replay's wall time is most of the frame), so GPU changes are compared by GPU work a frame from a Metal System Trace (`runs/gpu_channels.py`), not by its frame rate. Street, parked, phone settings:

| Settings | Draws | GPU ms a frame (vertex / fragment / compute) | fps (120 cap) | CPU ms a frame, four threads |
|---|---|---|---|---|
| distance and object distance 0.8, reflection faces 1 | 4,097 | 11.39 (6.40 / 2.54 / 2.35) | 59.7 | ~21 |
| 0.6, reflection faces 0 | 3,560 | 9.04 (4.51 / 2.11 / 2.27) | 66.8 | |
| ... `tdu2_quality_no_grass` | 3,531 | 8.67 (4.50 / 2.12 / 1.98) | 72.5 | |
| ... `tdu2_quality_no_shadows` | 3,166 | 7.65 (3.61 / 2.02 / 1.87) | 75.7 | 18.3 |

- `tdu2_quality_no_shadows`: the game's SETDISABLESHADOWS switch (bit 0x20 at +67 of the object at the option parser's +140; no file of the game sets it). The four shadow maps are not drawn or copied: -340 draws, -175 k vertices, the 768x768 resolves gone. The car has no shadow under it. All or nothing: the car's own map is not kept apart.
- `tdu2_quality_no_grass`: GRASSENABLED's flag (the byte at 0x890C7F10). The roadside tufts are gone. It saves next to nothing: CPU per frame the same (19.5 vs 19.7 ms), GPU work 9.04 -> 8.67 ms, most of that in the compute channel's run-to-run noise; the higher frame rates beside it are the Mac's drift between runs.
- Both are live, in F1 > GRAPHICS (SHADOWS, GRASS), and off by default: the user wants shadows and grass kept (2026-11-15), so `ios/env-60.txt` leaves both on. Not run on the phone yet.
- POSTFXENABLED, FXB_BLURNBPASS and the like are empty functions in this build: no post-effect switch among the game's options.
- Tried and removed: resolves that copy texels as they are (8_8_8_8 and 32_FLOAT from a single-sampled surface, textures only) as `vkCmdCopyImage` instead of the compute dispatch, ~47 of a frame's 69. Compute 2.02 -> 0.98 ms, copies 0.28 -> 1.08 ms: a Metal blit costs about what the dispatch does (-0.24 ms of 10.5), and the 8_8_8_8 ones would still need red and blue swapped in the texture's views. A resolve costs its pass break and the copy itself, whichever way the copy is made.

## What other Xbox 360 ports do, and what it means here (2026-11-16)

Researched (sources read by subagents; details in the session, the main ones: hedge-dev/UnleashedRecomp `gpu/video.cpp`, sonicnext-dev/MarathonRecomp, renderbag/plume, has207/xenia-edge's Metal and Vulkan render target caches, YesterMester/TheSimpsonsGameRecomp release notes, MoltenVK's `MVKRenderPass.mm` and `MVKCmdTransfer.mm`, Apple's WWDC20 10602):

- The ports that run like native games (Unleashed, Sonic 06, Skate 3 v2) do not replay the Xenos command stream: they hook the game's Direct3D calls and have no EDRAM. A StretchRect there copies nothing: the texture is bound as the render target's own image, and copied only if the target is drawn again while the texture is still in use.
- The ports built like this one (ReXGlue: The Simpsons Game) gained from what this port already has (host render targets, resolves straight into textures, guest memory written only when read) plus: copies never read are skipped, copies a full-screen pass overwrites are skipped, clears as real load clears, copy-free resolves (on, then off again for broken textures on some GPUs).
- Apple GPUs: the trace's "Vertex" channel is the whole tiling phase (vertex shading and binning) of a pass; a pass ended and resumed stores and reloads its tiles (memory bandwidth, the fragment channel); MoltenVK turns a load clear or don't-care into a load unless the rendering covers the whole attachment; `vkCmdCopyImage` is a Metal blit, never a render or compute pass.

Measured here after that (Mac, distance 0.6, reflection faces 0):

- With vertex fetches returning constants (`spirv_debug_skip_vertex_fetch`: nothing reaches the screen) the vertex channel is still 3.45 ms of 4.5-5: ~1 us a draw whatever it draws. Fetching vertices in the shader is not the cost, so native vertex attributes would not help; only fewer draws do. (The run reached 116 fps: at a 120 cap the Mac is GPU-limited after all.)
- `fh1_clear_claimed_rows_load_op` (default on): a clear of every row a surface's uses have claimed (1280x720 of the 1280x768 image) replaces the rendering's load, as a clear of the whole image already did. Clears drawn over a loaded image went from ~22 to ~1.4 a frame, load clears from ~12 to ~18. The Mac's fragment channel does not move (2.2 ms either way); the phone, short of memory bandwidth, is where a skipped load of the main color and depth should show. Picture the same.
- Resolve writes never sampled before the next write of the same rows: exactly one full-screen copy a frame (to the 1280x720 texture at 09026000, both halves), 8 % of a frame's resolved texels. Not skipped yet: it needs the previous frames' pattern to know beforehand, and a check that a skipped one is not sampled after all.

Next, in order of expected gain on the phone: skip that dead copy (and the pass break it causes, if it falls inside the scene); store don't-care for depth nothing reads again (the shadow maps' depth); copy-free resolves for the copies made after the scene is finished. A per-pass trace on the phone itself should come first: it would say which of these the 10 ms of fragment time is.

## Fewer renderings of the main surfaces (2026-11-16)

Each rendering loads and stores its attachments; the street's frame had ~24 of the 1280x768 color and depth (`fh1_trace_sequence_frame` lists them), most with one or two draws. Three causes, each now handled in the SDK (all default on, picture the same parked and driving):

- `fh1_keep_wider_rendering`: the executor attaches only what a draw writes, so the shadow mask's stencil-only draws between its color draws each ended the rendering. A draw using some of the open rendering's attachments is now drawn in it.
- `fh1_resolve_textures_sampled_after`: the first draw sampling a texture a resolve had written ended its rendering for the barrier back to sampled (three times inside the color pass). The textures go back to sampled right after the resolve.
- `fh1_widen_rendering`: stencil only, then stencil and color: the first is opened with the color as well, learned from the frame before (keyed by the surfaces and the rendering before; a guess no draw used is dropped for good).

24 -> 10 renderings of those surfaces a frame (65 -> 47 of all), the color pass's ~2,000 draws in one. Mac trace, first two only: fragment 1.94 -> 1.57 ms, 88 -> 98.6 fps at the 120 cap (the Mac's GPU clock moves between runs: compare only traces whose compute time agrees). The phone, where the fragment stage was ~10 of 18 ms, has not run it.

Left: `d1` then `d1+c3` (the guess for it failed once and is not retried), the three full-screen post draws to `0/16/1x/c0` separated by their resolves, and the scene copy to 09026000 nothing samples.

The Mac has 16 GB: a rebuild after a change to `fh1_native_executor.h` at ninja's default parallelism ran it out of memory (restart needed). Build with `cmake --build ... -- -j3`, and `CMAKE_BUILD_PARALLEL_LEVEL=3` for `ios/build.sh`.

## Higher render resolutions (2026-11-16)

The user's goal is now a 1080p-class picture at 60 on the phone (the Duo's inner screen is 2853x2007; in 4:3 mode 1280x720 is stretched ~2.2x across and ~3x down). Their 2560x1440 run on the phone (build 43): 20-29 fps with the CPU half busy, black lines, broken floors, no shadows.

- Cause of the glitches: above 1x the executor skipped `native_v2_single_pass`'s tall tile-local textures while the replay still drew each tiling pass once, so only the first tile's post-processing input existed. `fh1_scaled_fast_resolves` (default on) applies them, and `fh1_resolve_skip_memory`, at any scale. Mac, 2560x1440: 54 -> 70.8 fps, picture right.
- Separate scales per axis: `draw_resolution_scale_x` / `_y` (the texture cache, viewport code and shader translator already were per axis; the executor and its transfer and resolve shaders were not). `--draw_resolution_scale_x=1 --draw_resolution_scale_y=2` renders 1280x1440: twice the pixels, the starved axis of a 4:3 picture on the Duo. `ios/env-1280x1440.txt`. Mac, 120 cap, street: 89 fps at 1280x720, 80 at 1280x1440, 71 at 2560x1440; parked and driving in 4:3 look right. The D3D12 shader headers were not rebuilt (no fxc on the Mac): the per-axis scale is Vulkan only.
- Mac trace, 720p -> 1440p as it was: fragment 1.9 -> 6.1 ms, compute (resolves) 1.7 -> 5.4 ms, vertex 6.1 -> 6.0 ms.
- A fractional scale (1.5x) is a different design (each guest pixel is N x M host pixels everywhere: scaled resolve buffer addressing, `SetScaledPixel`, tile sizes); not attempted.
- Shaders rebuild on the Mac with Homebrew's glslangValidator: `FXC=true GLSLANG=/opt/homebrew/bin/glslangValidator bash compile-fh1-native.sh` from a copy with `set -euo` changed to `set -eo` (macOS's bash 3.2 rejects the script's empty arrays under `-u`).
- `runs/phone_gpu_trace.sh`: a GPU trace by stage and by pass of the game already running on the phone, for the user to run (launching the app on the phone from here was blocked by the permission check on 2026-11-16; copying the settings file and reading the log were not).

Not known: what the phone does at 1280x1440, and how much of its fragment time the pass merges removed. Build 44 has all of the above and is not installed.

## Copy-free resolves: textures that sample the surface's image (2026-11-16)

What the hand-written ports do for StretchRect, in the executor (`fh1_alias_resolves`, SDK `07a1300d`):

- A resolve of an 8_8_8_8 surface into one whole texture as it is (one host sample a pixel, no bias, the surface's own layout, with `fh1_resolve_skip_memory`) dispatches nothing: the texture's views become views of the surface's image (`VulkanTextureCache::SurfaceAlias`; red and blue exchanged in the view's swizzle when the resolve would have). A tiling pass's two tile resolves into one tall texture are one alias.
- The surface's image has to be the texture's size, so with the option surfaces are sized in 16-row steps (1280x720, not 1280x768).
- The copy is made when the surface is about to be written (`Transition` to anything but a read layout), before the clears queued on it (the game resolves and clears in one call: the copy read a cleared surface until the clears were set aside). The draw whose targets ended an alias has its textures requested again (they are requested before the targets are bound).
- Copies nobody samples are dropped: by texture and surface, after `fh1_alias_drop_after` (30) copies in a row that no draw sampled before the texture's next resolve, and only while the frames repeat (each alias made or ended is the same as at that place in the frame before, or the one before that: two front buffers alternate). Every `fh1_alias_refresh_every`-th (8th) dropped copy is made anyway, so a wrong guess shows an image a few frames old; a copy that is sampled ends the dropping; a copy dropped by the very draw that samples the texture is made after all (`CopyDroppedAliasesSampled`: a popup opening samples the post-processing output it never sampled before).
- Street: ~21 aliases a frame; about four in ten of their copies are not made. Parked, driving, 4:3 and 1280x1440 look right; no wrong guess logged in the last runs ("FH1 alias:" lines in the log report them).
- Not aliased yet: depth (the 24_8 texture the shadow mask samples while the depth is bound), the 16_16_FLOAT copy of `c3`, the shadow maps (their surface is 800 wide, the textures 768, and the atlas takes four renders of one surface).
- `fh1_alias_debug_only=ADDRESS` (or `!ADDRESS`) aliases one texture only (or all but it): how the cleared-surface fault was found.

### Copy-free resolves, continued: renaming (2026-11-16)

- `fh1_alias_rename`: when the surface whose image textures sample is about to be drawn into and (a) a clear of the whole of it is queued, or (b) the draw is one rectangle or triangle that replaces all of its only target (mask F, one/zero blending, no alpha test, depth, stencil or kill, scissor over the surface, vertices reaching its last row: a full-screen pass), the surface goes on in another image (`Surface::other_images`, up to three besides its own, reused once no texture samples them) and the textures keep the old one. No copy. (b) is what the post-processing chain does: it draws into the surface it just resolved while sampling that texture.
- The 16_16_FLOAT resolve of the float surface `c3` is aliased too (the surface's red and green are the texture's).
- A resolve's second texture is written by the same dispatch at its own rows (its row in the upper half of the image2 word): a shadow map's 768x768 texture and its rows of the atlas, 4 dispatches a frame instead of 8.
- A steady street frame: no full-screen color copy (9 before), the depth resolve's two halves, four 768x768 shadow dispatches, ~45 small ones. Parked, driving, night, cockpit, pause menu, 4:3, 1280x1440 and 2560x1440 look right.
- Mac traces, aliasing off -> on (same run conditions, street, distance 0.6):

| | fragment ms | compute ms | passes | fps (120 cap) |
|---|---|---|---|---|
| 1280x720 | 1.69 -> 1.34 | 0.98 -> 0.47 | 51 -> 40 | 90.8 -> 101.0 |
| 1280x1440 | 3.41 -> 2.81 | 1.87 -> 0.88 | 44 -> 40 | 72.3 -> 84.5 |

  (before the shadow change). The fragment gain is the renderings the copies no longer break.
- On by default on iOS (`tdu2_ios.cpp`) and in the env files; the SDK's default is off.
- Left that is Xbox-shaped in a frame: the depth pre-pass and its depth copy for the shadow mask; the shadow atlas copies; the mip-chain passes; ~1 us of GPU per draw whatever it draws (3,300-4,700 draws).

The Mac idle-slept mid-run twice this night (17-minute gaps in a run's log): `mcp__ccd_host__request_keep_awake` holds it awake.

### Phone, build 45 at 1280x1440 (2026-11-16 08:23, the user driving)

`ios/env-1280x1440.txt` (distance 0.6, copy-free resolves): 37-55 fps for the first ~45 s in the world (the performance cores already at 1.44 GHz), then 58-60 and a steady 60 for the remaining 1.5 minutes of the run at 1.44-1.95 GHz and 1.3-1.55 W; Main XThread 59-74 % busy, GPU Commands 53-61 %, RenderThread 42-55 %. No "FH1 alias:" line. The same phone ran 2560x1440 at 20-29 fps with build 43. The user saw "about 50 with major pop-in": the pop-in is distance 0.6; `ios/env-1280x1440-stock.txt` (distance 1.0) is on the phone next.

### Phone, build 45, 720p with 2x MSAA and the game's distances (2026-11-16 15:50); three faults found

`ios/env-720-aa.txt`: 41-60 fps once the cores were at 1.44 GHz, 0.5-1.5 W, no thread over ~70 % busy (the GPU is the limit); the user: hitches, a heavy drop on sparks, "headlights do not light the road", "the image looks squeezed".

- **The game has no 4:3 mode.** With `video_mode_width/height` 1024x768, 960x768 or 640x480 the world and the HUD are drawn exactly as for 1280x720 (the car is 266x146 pixels in each; `/tmp` script `caraspect.py` measured it), and showing that at 4:3 squeezed everything to 75 % of its width. The 2026-11-15 note that TDU2 "honours a 4:3 video mode" was wrong (only eyeballed). `tdu2_ios.cpp` no longer sets a video mode: 16:9, enlarged by `present_allow_overscan_cutoff` until 5 % is off each side, bars above and below. (`xboxkrnl_video.cpp` also calls an exact 4:3 mode widescreen: `>=` where `>` is meant; not changed, the game ignores it.) A real fill needs the game's camera aspect: not a float 16/9 in any global or heap object (all 2,639 copies replaced: no change; nor the {16/9, 9/16} pairs at 891ECD7C, 891ED10C, 890E384C, 890E3B2C, 890E3E0C, 890D3CFC, 890DD07C). Probably computed from the viewport's size each frame.
- **Headlights dark with `fh1_alias_resolves`.** Not the aliasing: its exact surface sizes. A stencil-only clear covering the whole image was folded into the rendering's load op, which the depth shares, so the depth was cleared with it; with 768-row images the 1280x720 clear never covered "the whole image" and was drawn instead. Fixed in `FoldPendingClears` (SDK `d0149a2a`): only a depth-and-stencil clear is the load. Found on the Mac with `--tdu2_test_hour=23 --tdu2_test_hour_clock=true` (the time manager's own clock, hour and minute floats at +1252: real night with headlights; `tdu2_test_hour` alone only relights the world).
- A copy of the phone's save is in `runs/phone_save/user` (git-ignored; it starts in the casino); `TDU2_SAVE=PATH runs/mac_cpu.sh ...` runs a copy of it.
- Memory search tools in `tdu2_quality.cpp`: `tdu2_test_find_float`, `tdu2_test_poke_floats`, `tdu2_test_replace_found`.

## On-screen touch controls (2026-11-17)

`src/tdu2_ios_touch.mm`: a transparent view over SDL's (added in `OnPostSetup`) whose touches become a pad (`src/tdu2_touch.h`: `tdu2::touch::Pad()` and the `TouchDriver` that reports it, merged into the player's like the auto-advance pad). Left half: a stick where the thumb lands. Right half: a drag off the buttons is the right stick (camera), full deflection at a fifth of the screen's height. GAS and BRAKE (the triggers, all or nothing), A B X Y, LB RB, BACK START, the D-pad, and MENU (the settings menu, which the pad then drives). `tdu2_touch_controls`: 0 none, 1 always, 2 (default) hidden while a game controller is connected.

`ios/touch_test/build.sh` builds a stand-in app (the controls over a grey 16:9 picture, the pad as text) for the simulator: `xcrun simctl install/launch` with `DEVELOPER_DIR` set, since `xcode-select` points at the command-line tools on this Mac (the Claude iOS Simulator tool refuses for that reason; `sudo xcode-select -s /Applications/Xcode.app/Contents/Developer` would fix it). iOS 27 kills an app without the scene life cycle at launch. Only the layout was checked there (simctl cannot inject touches); touches are untested until the phone.
