# Developing TDU2 for iPhone and PC

For people who want to change the port: how the pieces fit, where things live, how the game-specific hooks work and
how to check a change. The other files in `docs/` are the work log, written as the port was made; they hold the
measurements and the reasons, and sometimes name folders (`tdu2-sg`, `tools/tdu2_server`, `game_v4/image.bin`) from
earlier stages that are not part of this release.

## How the pieces fit

```
your game (Default.xex, TestDrive2_DLL.xex from Mandatory 04)
        |  rexglue codegen tdu2_manifest.toml        (ShiftGlue's recompiler, on your Mac or PC)
        v
tdu2-v4/generated/   about 310 MB of C++: one function per game function
        |  + tdu2-v4/src (this port)  + ShiftGlue runtime and GPU plugin
        v
the app:  tdu2 (host)  +  tdu2_TestDrive2_DLL (game module)  +  rexruntime  +  rexgpu-fh1
```

At run time:

```
game main thread, game RenderThread        translated PowerPC code
   | the game's own Direct3D (XDK) layer, hooked at the entry of each call
   v
recorder (src/tdu2_recorder.cpp)           one list of draw calls, states and resources per frame
   v
GPU Commands thread: native v2 replay      ShiftGlue: src/graphics/vulkan/native_v2.cpp, fh1_native_executor.cpp
   v
Vulkan  ->  MoltenVK  ->  Metal (Apple);   Vulkan directly on Windows
```

The Xbox 360's graphics chip is not emulated on this path: the recorder reads the game's Direct3D calls before they
become chip commands. ShiftGlue's Xenos emulation is still there as the fallback for anything not recorded.

`make_ipa.sh` does the whole build. By hand it is: clone ShiftGlue at the commit in `make_ipa.sh` into
`tools/shiftglue-sdk`, `git apply patches/shiftglue-sdk.patch`, build its `rexglue` tool, put `Default.xex` and the
v4 `TestDrive2_DLL.xex` in `game_v4/`, run `rexglue codegen tdu2_manifest.toml` in `tdu2-v4/`, then
`cmake --preset <preset>` and build targets `tdu2` and `tdu2_TestDrive2_DLL`.

## Where things live

| Path | What |
|---|---|
| `make_ipa.sh` | the one-command iOS build |
| `patches/shiftglue-sdk.patch` | every change this port makes to ShiftGlue, against the commit `make_ipa.sh` names. Renderer work lives here |
| `tdu2-v4/tdu2_manifest.toml` | what the recompiler reads: the two game programs and the config files |
| `tdu2-v4/config/*_functions.toml`, `*_data_refs.toml` | function boundaries the recompiler can't find by itself |
| `tdu2-v4/config/testdrive2_dll_hooks.toml`, `*_hooks_fixed.toml` | the hooks: addresses in the game where translated code calls into `src/` |
| `tdu2-v4/src/main.cpp`, `tdu2_app.h` | the host program: options, start-up, DLC install, controllers |
| `tdu2-v4/src/tdu2_guest_hooks.cpp` | bodies of the general hooks |
| `tdu2-v4/src/tdu2_recorder.cpp`, `tdu2_frame_list.h`, `tdu2_state_regions.h` | the draw-call recorder and its frame format |
| `tdu2-v4/src/tdu2_quality.cpp` | draw distance, shadows, grass, LOD switches, and the memory test tools |
| `tdu2-v4/src/tdu2_settings_menu.cpp` | the in-game settings menu |
| `tdu2-v4/src/tdu2_casino*.cpp`, `tdu2_orb.cpp`, `tdu2_online_world.cpp` | the stand-in for the game's online server, inside the app |
| `tdu2-v4/src/tdu2_ios.cpp`, `tdu2_ios_screen.mm`, `tdu2_ios_touch.mm`, `tdu2_touch.h` | iOS: default options, landscape, touch controls |
| `tdu2-v4/ios/` | `build.sh` (sign and install with a developer account), entitlements, `env-*.txt` presets, `touch_test/` (the touch overlay as a small simulator app) |
| `scripts/` | Windows build and run scripts, and Python tools (`stfs_extract.py`, `stfs_list.py`, `find_missing_funcs.py`, `map_v4.py`) |
| `runs/` | test and measurement scripts: `mac_check.sh`, `mac_gpu_trace.sh`, `gpu_passes.py`, `phone_*.sh`, and Windows `.ps1` ones |
| `tools/sampler`, `tools/xexdump` | a Windows stack sampler and an XEX image dumper |
| `docs/IOS_HANDOFF.md` | the iOS work log: every phone measurement and what each option did |
| `docs/NATIVE_RENDERER_V2.md`, `NEW_BACKEND.md`, `NATIVE_RENDERER_PLAN.md` | how the recorder and replay were built |
| `docs/V4_AND_DLC.md`, `CASINO.md`, `SETTINGS_MENU.md` | the title update and DLC loading, the casino, the menu |

Game files and everything made from them (`game/`, `game_v4/`, `dlc/`, `tdu2-v4/generated/`, build output, `dist/`)
are in `.gitignore`. Keep it that way: never commit them.

## How the hooks work

The game is not patched. The recompiler is told, in `config/testdrive2_dll_hooks*.toml`, to call a C++ function when
translated code reaches an address:

```toml
[[midasm_hook]]
address = 0x883B5150  # DrawIndexedVertices
name = "tdu2_rec_draw_indexed"
context = true
```

The body is in `src/` with the same name and gets the PowerPC registers (`ctx.r3` is the first argument, and so on)
and the game's memory. A hook can read arguments, change them, or return early so the game's function is skipped.
After changing a hooks file, run the build again: codegen reruns and the changed functions recompile.

All addresses are for the **v4 game DLL** (Mandatory 04). Addresses in older notes that start `0x88` and don't match
may be from the disc's DLL; `scripts/map_v4.py` maps between the two.

The main groups:

- **Recorder** (`tdu2_rec_*`): the Direct3D calls the game makes each frame: draws, state, textures, render targets,
  resolves, clears, present. See `docs/NATIVE_RENDERER_V2.md`.
- **Clears** (`tdu2_xdk_clear_begin/end`): mark the game's clear quads so the renderer can turn them into real clears.
- **Quality** (`tdu2_quality_*` in `tdu2_quality.cpp`): scale the game's own distance and LOD values where it reads
  them.
- **Casino and online** (`tdu2_casino*`, `tdu2_orb.cpp`): answer the requests the game sends to its server.
- **Render thread waits** (`ppc_db16cyc_hint`, `tdu2_fence_*`): make the game's spin-waits yield.

## Options and debug switches

Every option is a launch option (`--name=value`) on PC and Mac. On iOS put `REX_NAME_IN_CAPITALS=value` in the app's
`Documents/env.txt`. The settings menu writes the ones it owns to `tdu2.toml`.

| Option | What |
|---|---|
| `tdu2_touch_controls` | 0 none, 1 always, 2 hidden while a controller is connected |
| `tdu2_quality_distance`, `tdu2_quality_object_distance` | draw distance scales (1.0 is the game's) |
| `tdu2_quality_no_shadows`, `tdu2_quality_no_grass` | switch either off (also live in the menu) |
| `draw_resolution_scale_x`, `draw_resolution_scale_y` | render scale per axis (1 and 2 is 1280x1440) |
| `fh1_alias_resolves` | textures sample the render target instead of a copy (default on for iOS) |
| `fh1_msaa_single_sample` | drop the game's 2x MSAA |
| `pinyon_shift_fh1_render_fps_limit` | frame rate limit |
| `present_effect` | `bilinear`, `fsr`, `cas` output scaling |
| `tdu2_casino`, `tdu2_online_ai` | the casino stand-in; traffic bots while "online" |
| `tdu2_auto_advance=N` | press A/Start for N seconds, to reach free roam without hands |
| `tdu2_test_shots` | save screenshots at given seconds |
| `tdu2_d3d_census`, `tdu2_call_probe`, `tdu2_game_log`, `tdu2_stream_log`, `tdu2_pop_log` | logging of draws, calls, the game's own log, streaming, pop-in |
| `tdu2_record_check`, `tdu2_record_dump_frame` | check or dump a recorded frame |
| `tdu2_test_hour`, `tdu2_test_hour_clock` | set the time of day |
| `tdu2_test_find_float`, `tdu2_test_poke_floats` | find or change a float in the game's memory (macOS) |
| `MTL_HUD_ENABLED=1` (environment) | Apple's Metal performance overlay |
| `TDU2_TEST_STACKS=1` (environment) | log every thread's stack once; it also logs them when no frame arrives for 15 s |

`tdu2-v4/src/tdu2_app.h`, `tdu2_quality.cpp` and `tdu2_recorder.cpp` define the rest, each with a description.

## Dependencies

`deps.lock` pins everything the build takes from elsewhere: ShiftGlue's commit and the checksum of its whole tree
(`scripts/tree_hash.py`), and MoltenVK's download and SHA-256. To move to a newer ShiftGlue: change `SDK_COMMIT`,
run `scripts/make_deps_archive.sh --print-hash`, put the result in `SDK_TREE_SHA`, and regenerate
`patches/shiftglue-sdk.patch` against the new commit. `scripts/make_deps_archive.sh` packs the pinned parts into
`dist/tdu2-deps-1.tar.gz` for the release page; bump the number in `DEPS_ARCHIVE` when the pins change. Nothing
the app does while it runs downloads anything.

The check tools in `runs/` and `scripts/map_v4.py` use Pillow and NumPy, pinned in `requirements-dev.txt`
(`python3 -m pip install -r requirements-dev.txt`). The build itself needs no Python packages.

## Checking a change

**On a Mac (fastest).** Build the macOS version next to the iOS one:

```bash
cd tdu2-v4 && cmake --preset mac-arm64-release -DREXSDK_DIR=$PWD/../tools/shiftglue-sdk -DREXGLUE_USE_VULKAN=ON && cmake --build out/build/mac-arm64-release --target tdu2 tdu2_TestDrive2_DLL -j 3
```

It expects `game/` and `dlc_installed/` in the repository folder (start once with `--tdu2_dlc_dir=<your dlc folder>
--tdu2_dlc_root=dlc_installed` to install the packs) and a save in `saves/play/user`. Then:

```bash
runs/mac_check.sh mytest 90 --tdu2_quality_distance=0.6
```

runs 90 seconds into free roam on a **copy** of the save and prints the frame rate and renderer statistics.
`runs/mac_gpu_trace.sh` with `runs/gpu_channels.py` and `runs/gpu_passes.py` gives GPU time per pass from a Metal
trace.

**On the phone.** `tdu2-v4/ios/build.sh --team ID --install`, then read `Documents/logs/tdu2.log`.
`runs/phone_check.sh`, `phone_cpu.sh` and `phone_gpu_trace.sh` need `DEVICE` and `BUNDLE` set to your device and app
ID.

**Rules that saved time:** never test on your real save, always a copy. Build with few jobs (`-j 3` on 16 GB): the
generated code needs a lot of memory per file. Change one thing per run and keep the numbers.

**Changing ShiftGlue.** Work in `tools/shiftglue-sdk` (a normal git checkout with the patch applied), and when done
regenerate the patch from there: `git diff --binary --full-index <commit named in make_ipa.sh> > ../../patches/shiftglue-sdk.patch`
(commit or stage your work first, and leave build output out). The Vulkan shader headers in `vulkan_spirv/` are
generated from the `.hlsl` files by ShiftGlue's `compile-fh1-native.sh` and are part of the patch.

## Known rough edges

- The camera's aspect ratio was not found, so the picture stays 16:9.
- With 2x MSAA the main scene's copies are real resolves again, which costs GPU time; particles and sparks overdraw.
- The depth pre-pass and its copy, and the shadow atlas copies, are still Xbox-shaped.
- A 155 MB pipeline cache once stalled start-up on the phone; clearing it fixed it and the cause is unknown.
- Roulette and poker in the casino are not answered by the stand-in.
- The Windows scripts assume Visual Studio 2022 Build Tools in its default folder.
