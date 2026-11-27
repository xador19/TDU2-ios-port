# What was made, and how it went

A plain account of the work in this repository, in the order it happened, for anyone who wants to know what Claude
and xador19 actually did. It took about a month (late October to late November 2026). The detailed work logs, with
every address and measurement, are the other files in this folder; each section links to its own.

Numbers are from one Windows PC and one iPhone (A20 Pro). Nothing here was measured anywhere else.

## 0. Where it started: blown-up models in Xenia

The project began with a fault, not a plan for a port. xador19 was playing the game in the Xenia emulator, where
character models blew up into stretched, spiky shapes, mainly in the opening cutscene. Fixing that inside an emulator
meant chasing one game's fault through code built for every game, so the game was instead recompiled with ShiftGlue,
where its code and the graphics path can be changed for this one title. In the recompiled game the opening cutscene's
models draw as they should.

That first stretch of work (getting the game to start under ShiftGlue and its models right) happened before the work
logs in this folder begin on 2026-10-27, so this account can't say which change fixed it. Everything below is from
the logs.

## 1. A renderer that draws the game from its own draw calls (PC)

*Logs: [NATIVE_RENDERER_PLAN.md](NATIVE_RENDERER_PLAN.md), [NATIVE_RENDERER_V2.md](NATIVE_RENDERER_V2.md)*

The recompiled game first ran through ShiftGlue's usual path, which decodes the Xbox 360 graphics chip's command
stream and emulates its memory layout. Measured on 2026-10-27, that path was the limit: about 80 fps at 4K, with
roughly a third of the GPU's frame going to Xbox-only work (moving pictures in and out of the emulated video memory)
and one CPU thread spending most of its time re-deriving state for every draw.

A count of where the game's draws come from settled the approach: about 90% are issued directly each frame, not
replayed from prebuilt lists. So the game can be taken at its own Direct3D calls. Claude mapped the Xbox graphics
library inside the game (draw, clear, resolve, present, shader loads, the device's state layout) and built:

- **A recorder** hooked into those calls, which writes each frame as a compact list: state changes, shaders, draws.
- **A replay** that draws that list on Vulkan through ShiftGlue's native executor, with ordinary render targets
  instead of the emulated video memory.

Getting the picture right took most of the time. The logs have seven rounds on flicker and four on single-frame
flashes. The causes included draws replayed with the wrong shader after the game switched command segments unseen,
the game's two-strip rendering of the scene (the Xbox drew each frame in tiles), HUD draws made through a different
library call, and frame boundaries placed a few commands off.

After that came speed: skipping state the game marks unchanged, updating reflection faces in turn instead of all at
once, reusing tiles, and a leaner per-draw path ([NEW_BACKEND.md](NEW_BACKEND.md)). On the development PC the street
went from about 80 fps at 4K to 127-136, and 720p to about 150.

## 2. The newest game code and the DLC

*Log: [V4_AND_DLC.md](V4_AND_DLC.md)*

The disc's game code is older than every title update. The four "Mandatory" packs each carry a newer version, and
the port was moved to the newest (v4):

- A script matches each hooked function in the disc code to its place in the v4 code by instruction pattern, so
  none of the hooks had to be found again by hand.
- The app installs the packs itself from the files copied off a console.
- **The bug that hid the DLC:** the game asks the system what kind of drive it runs from. The SDK answered "0", so
  the game never registered its hard-drive device, never found the packs' data, and quit looking for a shader file
  that only exists in the DLC. One new SDK option (`xam_drive_type`) fixed it; all five data packs then loaded.
- An Xbox 360 save copied off the console loads and puts you on the road in your own car.

## 3. A settings menu inside the game

*Log: [SETTINGS_MENU.md](SETTINGS_MENU.md)*

A menu drawn over the game (F1, Back + Start, or MENU on the phone): display, graphics, game and system pages.
Every setting applies while the game runs, including render resolution, which rebuilds the renderer between two
frames. Shadows and grass use the game's own switches, found in its code.

## 4. The casino, offline

*Log: [CASINO.md](CASINO.md)*

The Casino DLC talks to Eden Games' server for everything, and that server is gone. Driving up to the door offline
only says you need Xbox LIVE. Getting inside went one locked door at a time, on 2026-11-02:

1. **Sign-in.** The app reports the profile as signed in to LIVE with the privileges the game asks for.
2. **The server.** The game looks up its title server, connects, then sends a request by UDP every five seconds and
   gives up after thirty. Claude decoded that protocol from the game's code and wrote a stand-in that answers:
   first as a Python script, then in C++ inside the app. The SDK gained "virtual hosts" for this: packets the game
   sends to the server's address are handed to code in the app and never leave the device.
3. **Login.** The answer carries a rights mask; one bit of it unlocks the casino.
4. **The DLC check and the session.** The game also wants its network settings file, a "game master" session and a
   valid casino session, refreshed every 15 seconds. One trap cost hours: the game silently drops any casino answer
   whose header doesn't carry the number 1.0.
5. **The slot machines.** The server used to decide every spin, so nothing in the game holds the odds. Claude read
   each machine's pay table from the game and wrote the draw: reels, pay lines, wins, the "second chance" machines
   where you hold reels, and video poker with a real 52-card deck and hand scoring. Six machine types play: Test
   Drive, Classic, Fashion, Beach, High Life and video poker. Jackpots pay and play their cutscene; the game awards
   the prize itself (a car you already own is skipped, as in the original).

Along the way a real SDK bug turned up: outgoing packets had their address and port byte-swapped.

Signing in also made the game remove its computer-driven rivals, as it did when real players were around. Two
checks were changed so they stay while you're alone.

Not done: roulette and poker tables, which need much more of the server.

## 5. The iPhone port

*Log: [IOS_HANDOFF.md](IOS_HANDOFF.md)*

The PC build was packed into a kit and brought to a Mac on 2026-11-05. The first phone build ran free roam at
23.5 fps; a day later it held a steady 40. What that took:

- An iOS app around the game: signing with the two memory entitlements, files in the app's Documents folder,
  settings from an `env.txt`, MoltenVK for Vulkan on Metal.
- SDK fixes for iOS and macOS: running a Mac-built translator when cross-compiling, finding the game's program
  whatever the case of its file name, a socket fix, and memory-page tracking for the phone's 16 KB pages (the Xbox
  and Windows use 4 KB).

**Why 60 fell to 45.** The phone ran 60 fps for up to a minute and then dropped. Claude added a log line with core
speeds and power and found the cause: iOS cuts the performance cores from about 4.3 GHz to 1.44 GHz in one step and
holds the whole app to about 1 watt, while still reporting the phone as cool. Nothing changes that (Game Mode,
thread priorities and MoltenVK switches were all tried), so the game had to fit in the reduced budget:

- **Single-pass tiling:** the game's two-strip frame drawn in one pass.
- **Copy-free resolves:** textures read a render target's image directly instead of a copy of it. A steady frame
  went from 9 full-screen copies and about 24 render passes to none and about 10.
- **Cheaper memory tracking:** watched pages re-armed every 120 frames instead of every frame, which alone took
  throttled driving from about 50 to 55-56 fps.
- A 1280x1440 mode, blurred car reflections as an option, and phone presets.

Two wrong turns are in the log too. The game seemed to have a 4:3 mode that would fill a near-square screen; it
doesn't (it draws 16:9 whatever it is told, and the picture was just squeezed). And an optimisation made headlights
stop lighting the road at night, because a stencil clear was merged in a way that also cleared depth.

- **Touch controls** (2026-11-17): gas, brake, face buttons, bumpers, D-pad, a left stick that appears under the
  thumb, and the right half of the screen as the camera.
- **A hang reporter:** if no frame arrives for 15 and 45 seconds, every thread's call stack goes to the log.

Where it stands: 60 fps at 720p with a shortened draw distance, 40 to 60 with the game's anti-aliasing and longer
distance. 1080p at 60 is the goal and is not reached.

## 6. The tools

Most of the work was measuring. The repository keeps the tools: frame and flicker checkers, a draw-call census, GPU
and CPU profiles for PC, Mac and phone (`runs/`), scripts that drive the game hands-free to the same spot, the
address mapper between game versions, an STFS (Xbox package) reader, and a small sampler for Windows. They are
rough, and [DEVELOPING.md](DEVELOPING.md) says which ones matter.

## 7. This release

`make_ipa.sh` rebuilds all of it from a clean folder: it checks your game files by checksum, fetches ShiftGlue at a
fixed commit, applies the changes above as one patch, translates the game and builds the app. It was run from
scratch once before release. What was and wasn't tested is in the [release notes](RELEASE-NOTES-v0.1.md) and the
README's known issues.
