# TDU2 for iPhone (and PC): Test Drive Unlimited 2, recompiled

A native port of **Test Drive Unlimited 2** (Xbox 360) to **iPhone and iPad**, with the **Windows PC** build it grew
from. It is made by *static recompilation*: the game's Xbox 360 program is translated to C++ and compiled into a real
app, instead of being emulated instruction by instruction. The picture is drawn by a renderer that replays the game's
own Direct3D calls on Vulkan (Metal on Apple devices), not by emulating the Xbox's graphics chip.

> **This is a hobby project, released as is.** It was built and tested on one iPhone and one PC. It may not work on
> yours, and there's no guaranteed support. Claude built it with xador19, and it's shared because a lot of work went
> into it and it's cool that it exists. Issues and pull requests are welcome, but answers may be slow.

**Unofficial.** This project is not affiliated with or endorsed by Atari, Eden Games, Microsoft or anyone else who
owns the game.

**No game files are included or downloaded by anything here.** You build the app yourself from **your own copy of the
game**. The app you build contains code translated from that copy, so it's yours alone. Please don't share it.
No game files, XEX files, disc images or built `.ipa` files will be shared, and issues asking for them will be
closed without an answer.

## What you get

- **The whole game, native.** Both islands, all the title updates and DLC packs you own, running as compiled ARM code
  on the phone (x86 code on PC).
- **A native renderer.** The game's drawing calls are recorded and replayed on Vulkan. On the phone a steady frame
  makes no full-screen copies and about 10 render passes, where the Xbox-style path made 9 copies and about 24.
- **60 fps on a recent iPhone at 720p** with a shortened draw distance (see [known issues](#known-issues) for what
  that means). On the PC it was built on: 4K at 120 fps and more.
- **Touch controls** on the phone: gas and brake, the face buttons, bumpers, a D-pad, a floating left stick, and the
  right half of the screen as the camera stick. They hide when you don't want them (`tdu2_touch_controls`).
- **Controllers:** Xbox, PlayStation and MFi pads on the phone; any XInput pad on PC.
- **A settings menu in the game** (Back + Start on a pad, MENU on the touch controls, F1 on a keyboard): resolution,
  frame rate limit, output scaling, object distance, shadows, grass, car reflections, controllers.
- **The casino works offline.** The game's online casino needs a server that no longer exists; a small stand-in for
  it runs inside the app, so the casino DLC opens and its slot machines play (roulette and poker need more of the
  server and were not done). Nothing goes online.
- **Your Xbox 360 save loads**, if you have one.
- **Settings presets for the phone** in [`tdu2-v4/ios/`](tdu2-v4/ios): `env-60.txt` (720p, built for 60),
  `env-720-aa.txt` (720p with the game's anti-aliasing), `env-1280x1440.txt` (sharper, slower).

## What you need

**For the iPhone app**

- **A Mac with Apple silicon** and **Xcode** (free, from the App Store), with about 8 GB of free disk space. The build
  has to happen on a Mac: iOS doesn't allow apps to compile code, so the game is translated and compiled before the
  app is made.
- **Your own copy of the game**: the Xbox 360 disc's files, extracted to a folder, and the game's **title update
  packs** ("Mandatory 01" to "Mandatory 04") as copied off your console's drive. The port is built on the newest game
  code, which is in Mandatory 04, so the disc alone is not enough. [BUILDING.md](BUILDING.md#which-game) says exactly
  which files, and the build script checks them.
- **An iPhone or iPad** with iOS 17 or later and about 8 GB free. It was tested on one phone with an A20 Pro; older
  phones will be slower and may not have enough memory.
- **A way to install the app.** The app needs two memory permissions from Apple (a large address space and a raised
  memory limit) that, as far as Claude knows, only a **paid Apple Developer account** can sign for. That route is
  tested. An unsigned `.ipa` for Sideloadly or AltStore is also built, but installing it with a free Apple ID is
  **untested** and may start to a black screen. See [BUILDING.md](BUILDING.md#4-install-it-on-your-iphone).

**For the PC build:** Windows 10 or 11, Visual Studio 2022 Build Tools (with Clang), CMake, Ninja, Python, Git and a
graphics card with Vulkan. See [docs/WINDOWS.md](docs/WINDOWS.md).

## Quick start

On the Mac, in Terminal:

```bash
brew install cmake ninja python git
```

```bash
git clone https://github.com/xador19/TDU2-ios-port.git
```

```bash
cd TDU2-ios-port && ./make_ipa.sh /path/to/your/game /path/to/your/dlc
```

The script checks your game, gets the open-source parts, translates the game's code and builds
`dist/TDU2-unsigned.ipa`. Every open-source part is pinned to an exact version in [`deps.lock`](deps.lock) and
checked against its checksum before it is built. If a deps archive (`tdu2-deps-1.tar.gz`, when one is on this
repository's release page) is next to the script, it is used and nothing is downloaded. The first build takes an hour or more. Then install it and copy your game onto the phone:
**[BUILDING.md](BUILDING.md)** walks through every step without assuming you code.

## Known issues

- **Tested on one phone.** Everything about speed below is from an iPhone with an A20 Pro.
- **60 fps needs trade-offs on the phone.** 720p with draw distance at 0.6 holds 60. With the game's anti-aliasing
  and draw distance at 0.8 it runs 40 to 60, with hitches, and dips when many sparks or particles are on screen. A
  1280x1440 mode is sharper and slower. 1080p at 60 is not there yet.
- **The picture is 16:9.** On a near-square screen (a folding phone's inner screen) there are bars above and below.
  The game has no wider or taller mode that Claude could find.
- **First starts pause on black screens** while the phone builds each new scene's shaders. They are saved, so later
  starts are quicker. If the game ever stops on a black screen at start for more than a minute, delete
  `user/cache/shaders` in the app's folder (this happened once; the cause was not found).
- **Touch controls are new** and were only lightly tested on a phone.
- **Free Apple ID installs are untested** (see "What you need").
- **No online play.** The game's servers are gone; the casino runs against the stand-in inside the app.
- **Reflections are simplified** in the phone presets: car paint and mirrors show a soft blur.
- **PC:** the build scripts are the ones used on one Windows PC and were not re-tested on a clean one for this
  release.

## How it works, briefly

1. **Recompiler.** [ShiftGlue](https://github.com/arcanite24/shiftglue-sdk) (a fork of
   [ReXGlue](https://github.com/rexglue/rexglue-sdk)) reads the game's Xbox 360 program and writes it out as about
   310 MB of C++. That happens on your Mac or PC, from your copy.
2. **Runtime.** ShiftGlue's runtime stands in for the Xbox 360's system: memory, threads, files, sound, input.
3. **Renderer.** Hooks in the game's own Direct3D layer record each frame's draw calls; a native Vulkan executor
   replays them. MoltenVK turns Vulkan into Metal on Apple devices.
4. **Port code** (`tdu2-v4/src`): the hooks, the recorder, the settings menu, the casino stand-in, the quality
   switches and the iOS app parts.

[docs/DEVELOPING.md](docs/DEVELOPING.md) has the file map and how to change things.

## What Claude added

- The Test Drive Unlimited 2 port itself: function lists, hooks, the draw-call recorder and its replay path ("native
  renderer v2"), DLC loading, the in-game settings menu and the casino stand-in.
- The iOS port: app, signing script, touch controls, phone defaults, and the changes to ShiftGlue it needed (all in
  [`patches/shiftglue-sdk.patch`](patches/shiftglue-sdk.patch)).
- Renderer work for phones: merged render passes, textures that sample a render target directly instead of a copy of
  it, a 1280x1440 mode, memory-page tracking tuned for 16 KB pages.
- `make_ipa.sh` and these guides.

**[docs/WHAT-WAS-MADE.md](docs/WHAT-WAS-MADE.md)** tells the whole story in order: the blown-up cutscene models in Xenia that started it, the renderer, the DLC bug, how
the casino was brought back without its server, and why the phone fell from 60 fps to 45 and what fixed it.

## Credits

This port stands on other people's work:

- **[ShiftGlue](https://github.com/arcanite24/shiftglue-sdk)** by arcanite24 and contributors: the
  SDK this port builds on, with the native renderer made for Pinyon Shift (their Forza Horizon recompilation).
- **[ReXGlue](https://github.com/rexglue/rexglue-sdk)** by Tom Clay and the ReXGlue community: the Xbox 360
  recompiler and runtime ShiftGlue is a fork of.
- **[Xenia](https://xenia.jp)** by Ben Vanik and the Xenia contributors: the Xbox 360 research and code that ReXGlue
  is rooted in.
- **[XenonRecomp](https://github.com/hedge-dev/XenonRecomp)** by hedge-dev: the static recompilation approach for
  Xbox 360 that ReXGlue's translator is based on.
- **[MoltenVK](https://github.com/KhronosGroup/MoltenVK)** (Khronos), **[SDL](https://libsdl.org)**,
  **[Dear ImGui](https://github.com/ocornut/imgui)**, **[FFmpeg](https://ffmpeg.org)** and the other libraries listed
  in [NOTICE.md](NOTICE.md).
- **Eden Games** and **Atari** made Test Drive Unlimited 2. This project is not affiliated with or endorsed by them
  or by Microsoft.

## License

The port's own code is under the [BSD 3-Clause License](LICENSE), the same licence as ShiftGlue. [NOTICE.md](NOTICE.md)
lists the licences of everything a built app contains.
