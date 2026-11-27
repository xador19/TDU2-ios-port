# Notices

## What this repository contains

Source code, build scripts and notes only. **No part of Test Drive Unlimited 2 is included:** no disc files,
executables, game code, textures, audio, logos or other assets. `make_ipa.sh` reads the player's own copy of the game
on their own Mac, and nothing here downloads game files.

The address lists in `tdu2-v4/config/` and the addresses in `tdu2-v4/src/` (function entry points and hook locations
found while porting) are this project's own notes about where things are in the program, not data copied from it.
The app's home-screen icon is made on the player's Mac from the title image in their own `Default.xex` and is not in
this repository.

A built app or IPA contains code translated from the player's copy of the game. It is for that player's own devices
and must not be shared.

## Licenses

| Part | License | Where |
|---|---|---|
| This port: `tdu2-v4/`, `scripts/`, `runs/`, `tools/`, `make_ipa.sh`, the guides | BSD 3-Clause | [LICENSE](LICENSE) |
| This port's changes to ShiftGlue (`patches/shiftglue-sdk.patch`) | BSD 3-Clause, as ShiftGlue | [LICENSE](LICENSE) |
| [ShiftGlue SDK](https://github.com/arcanite24/shiftglue-sdk), a fork of the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) (c) Tom Clay; portions derived from [Xenia](https://xenia.jp) (c) Ben Vanik and Xenia contributors. Downloaded by `make_ipa.sh` at the commit it names | BSD 3-Clause | its `LICENSE` |
| [FFmpeg](https://ffmpeg.org) (the fork ShiftGlue pins, for the game's audio and video) | LGPL 2.1 or later | its `COPYING.LGPLv2.1` |
| [MoltenVK](https://github.com/KhronosGroup/MoltenVK) (Khronos' release build, downloaded by `make_ipa.sh`) | Apache 2.0 | its `LICENSE` |
| [SDL 3](https://libsdl.org) | zlib | its `LICENSE.txt` |
| [Dear ImGui](https://github.com/ocornut/imgui), [fmt](https://github.com/fmtlib/fmt), [spdlog](https://github.com/gabime/spdlog), [toml++](https://github.com/marzer/tomlplusplus), [CLI11](https://github.com/CLIUtils/CLI11), [inja](https://github.com/pantor/inja), [o1heap](https://github.com/pavel-kirienko/o1heap), [SIMDe](https://github.com/simd-everywhere/simde), [utfcpp](https://github.com/nemtrif/utfcpp), [xxHash](https://github.com/Cyan4973/xxHash), [Tracy](https://github.com/wolfpld/tracy), [libmspack](https://github.com/kyz/libmspack), glslang, SPIRV-Tools, SPIRV-Headers, Vulkan-Headers, Vulkan Memory Allocator and the other libraries in ShiftGlue's `thirdparty/` | their own (MIT, BSD, Boost, zlib, Apache 2.0, LGPL 2.1 for libmspack) | each library's folder in `tools/shiftglue-sdk/thirdparty/` after the first build |

There is no GPL-only code in the build as ShiftGlue configures it. The LGPL parts (FFmpeg, libmspack) are built from
the sources `make_ipa.sh` downloads, at the versions ShiftGlue pins, so anyone with this repository can rebuild or
replace them. The complete source of a built app is this repository, ShiftGlue at the commit named in `make_ipa.sh`
with `patches/shiftglue-sdk.patch` applied, and its submodules.

A **deps archive** (`tdu2-deps-1.tar.gz`, made by `scripts/make_deps_archive.sh`) may be attached to a release of
this repository. It holds ShiftGlue at the pinned commit with its submodules and Khronos' MoltenVK build, unchanged,
each with its own licence files (FFmpeg's `COPYING.LGPLv2.1` and its other `COPYING` files included). It is a
convenience copy of other people's open-source code, not part of this port's own source.

If you redistribute this source, keep [LICENSE](LICENSE) and this file with it.

## Trademarks

Test Drive Unlimited is a trademark of its owner; the game was developed by Eden Games and published by Atari. Xbox
and Xbox 360 are trademarks of Microsoft. iPhone and iPad are trademarks of Apple. This project is not affiliated with
or endorsed by any of them. The names are used only to say what the port is for.
