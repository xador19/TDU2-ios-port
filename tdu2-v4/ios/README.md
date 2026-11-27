# iOS

The developer notes for the iOS app. To just build and install it, start at
[BUILDING.md](../../BUILDING.md): `make_ipa.sh` fetches the SDK, translates your game and builds
the app; `build.sh` here signs and installs it with a paid developer account.

TDU2 on an iPhone or iPad: the same recompiled game, SDK and FH1 native Vulkan renderer
(`--gpu_plugin=fh1 --native_v2`) as on Windows, on MoltenVK and SDL3's UIKit driver,
cross-compiled on a Mac. It is built the way Pinyon Shift's iOS port is, and the SDK carries that
port's iOS changes (branch `tdu2-ios` of `tools/shiftglue-sdk`, from `tdu2-native-v2`). The app
contains your recompiled game: it is for your own device only, don't share it.

Everything runs on the phone: no helper process, no server. The casino's ORB server is in the
game (`src/tdu2_orb.cpp`, an in-process virtual host).

## What you need

- an Apple silicon Mac with Xcode (with the iOS platform), CMake and Ninja
- a **paid** Apple Developer account, signed in to Xcode. The app needs two entitlements a free
  account cannot get (`ios/tdu2.entitlements`): *extended virtual addressing*, for the guest
  arena (about 8 GB of address space), and the *increased memory limit*. Install through
  `devicectl` or Xcode, not SideStore or AltStore, which can drop them.
- the device connected by USB (or paired), unlocked, with Developer Mode on

## Build and install

```bash
tdu2-v4/ios/build.sh --team YOURTEAMID --install --copy-game --copy-save saves/play/user
```

1. builds the SDK's generator for this Mac (`tools/shiftglue-sdk/out/mac-arm64/Release/rexglue`).
   An iOS build cannot run the generator it compiles, so the build runs this one
   (`REXGLUE_HOST_CODEGEN`) when `config/*hooks*.toml` changes,
2. downloads Khronos' MoltenVK 1.4.1 for iOS into `ios/deps`,
3. makes the home-screen icon from the game's title image (`ios/make_icon.py`, into
   `ios/local-res`, which stays on this Mac like the game),
4. builds `out/build/ios-arm64-release/TDU2.app` with the `ios-arm64-release` preset,
5. finds the provisioning profile for `com.<team>.tdu2` (`--bundle-id` picks another), and the
   first time asks Xcode to create it through a one-file project (`ios/signing`),
6. signs the libraries and the app and installs it; `--copy-game` copies `game/` and
   `dlc_installed/` into the app's Documents (the first time only), `--copy-save` a save folder.
   It copies: the save on this Mac is not touched. Copy `saves/play360/user` to play on your
   real save.

## Folders on the device

Everything is in the app's Documents folder, which the Files app and Finder's device view show
(`src/tdu2_ios.cpp`):

| Path | Contents |
| --- | --- |
| `game/` | the disc's files (`--game_data_root`) |
| `dlc_installed/` | the installed DLC (`--tdu2_dlc_root`) |
| `user/` | the save (`--user_data_root`), and the caches |
| `tdu2.toml` | the settings menu's settings; the first start writes a 40 fps limit and one reflection face a frame |
| `logs/tdu2.log` | the log |
| `env.txt` | optional `NAME=value` lines set before the game starts. A launch option is `REX_` and its name in capitals: `REX_TDU2_CASINO=false` plays offline |

## How it differs from the Windows build

- **Launch options** are defaults set in code (`tdu2::ios::ApplyDefaults`): those of
  `scripts/play_v4.ps1`, as `REX_*` environment variables, so they outrank `tdu2.toml` as launch
  options do, and `env.txt` can change any of them.
- **Libraries.** `librexruntime`, `librexgpu-fh1`, the game module `libtdu2_TestDrive2_DLL` and
  `MoltenVK.framework` are in the app's `Frameworks/` folder, the only place iOS loads an app's
  libraries from.
- **SDK (from Pinyon Shift's port):** the guest arena is a Mach memory entry instead of
  `shm_open`; fibers switch with their own AArch64 code instead of `ucontext`; the swapchain
  follows the Metal layer's size; graphics pipelines are created one at a time; long pixel shader
  loops are capped; shared memory uploads run before a submission's renderings. See Pinyon
  Shift's `ios/README.md` for why.
- **Tiling:** `fh1_untile_predicated_tiling` is off (the SDK turns it on for Apple platforms,
  and iOS builds as macOS); on, it left the lower of TDU2's two tiles black under native v2.
- **Fixes in the SDK found on iOS** (they hold on any POSIX host): `select()` gets the highest
  native socket + 1 rather than the title's Winsock `nfds` (the casino's sockets never became
  readable and the game stopped at the intro), and the entry XEX is found whatever its case
  (`Default.xex`). The recorder (`src/tdu2_recorder.cpp`) has a NEON compare and uses the SDK's
  `SEH_TRY` off Windows. The module's `tdu2_register.cpp` (one 190,000-call function) is built at
  `-O0` without GlobalISel, which otherwise took clang over half an hour.
- **First runs** stop on black screens while MoltenVK builds each new scene's pipelines; they are
  kept in `user/cache/shaders`, so later starts are quicker.
- **Frame rate** (free roam, 1x, A20 Pro): 23.5 fps at first, CPU-bound on the phone's two
  performance cores (MoltenVK's submission thread ~88%, the game's RenderThread ~78%, the
  replay ~63%). iOS defaults since (`tdu2_ios.cpp`):
  - `ppc_db16cyc_hint=2`: the RenderThread's fence spin-wait (`sub_8839CB70`) yields instead of
    holding a core: 29 fps.
  - `shared_memory_invalidation_window_kb=16`: a CPU write fault invalidates its 16 KB host page
    instead of a 256 KB window; the wide windows re-uploaded ~11,000 guest pages a frame (25 ms
    replay a frame against ~6 on Windows). On an M1 Mac's run: 7,200 -> 714 pages, +17% fps.
    Not measured on the phone yet.
  - `runs/phone_check.sh` runs MoltenVK and renderer options A/B on the phone.
  - `shared_memory_keep_cpu_pages=true`: a CPU write keeps the other valid 4 KB pages of its
    16 KB host page (hashed; checked when requested, rechecked and watched again at the frame's
    end) instead of reloading the textures next to it: 27.2 -> 38.2 fps in free roam (alternated
    runs). Re-watching them at once instead made the game fault on them again (slower).
  - With those, the Metal HUD shows ~24 ms of GPU time a frame at 38 fps: the GPU is next.
  - The Metal HUD: `MTL_HUD_ENABLED=1` in `Documents/env.txt` (or Settings > Developer >
    Graphics HUD).
- **App switching:** the GPU pause waits at most 1.5 s on the UI thread (it waited for a pipeline
  being compiled, and iOS's watchdog killed the app).
- **macOS test build:** `cmake --preset mac-arm64-release -DREXSDK_DIR=$PWD/../tools/shiftglue-sdk
  -DREXGLUE_USE_VULKAN=ON` in `tdu2-v4`, then `runs/mac_check.sh NAME [SECONDS] [--options]`
  (auto-advance into free roam on a copy of the test save). The kit came from Windows: git
  symlinks in the SDK's submodules (MoltenVK's headers) had to be restored first.
- **Controls:** on-screen touch controls (`src/tdu2_ios_touch.mm`; `tdu2_touch_controls` 0 none,
  1 always, 2 hidden while a controller is connected) and controllers (MFi, Xbox, PlayStation
  pads, through SDL). The settings menu opens with Back+Start or the touch MENU button.
- **Landscape** is requested again whenever iOS turns the view portrait (`src/tdu2_ios_screen.mm`).
