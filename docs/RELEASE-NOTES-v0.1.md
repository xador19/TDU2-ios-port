# TDU2 for iPhone v0.1: first release

Test Drive Unlimited 2 (Xbox 360), **statically recompiled into a native iPhone app**, with the Windows PC build it
grew from: a renderer that replays the game's own draw calls on Vulkan and Metal, touch and controller support, and an
in-game settings menu.

> **A hobby project, released as is.** It was built and tested on a single iPhone and a single PC, with no guaranteed
> support. Claude built it with xador19, and it's out because a lot of work went into it and people should know a port
> like this is possible.

### No game here: you build it from your own copy

There's no app to download. The game's code ends up inside the app, so each player builds their own from their own
disc files and title update packs, on a Mac:

```bash
brew install cmake ninja python git
./make_ipa.sh /path/to/your/game /path/to/your/dlc
```

The full guide is **[BUILDING.md](../BUILDING.md)**; the PC build is in **[WINDOWS.md](WINDOWS.md)**.

### What's in it

- The whole game with its title updates and DLC, running as native code
- A **native renderer**: the game's Direct3D calls recorded and replayed on Vulkan (Metal through MoltenVK)
- **60 fps at 720p** on an A20 Pro iPhone with a shortened draw distance; presets for sharper, slower modes
- **Touch controls** with the right half of the screen as the camera stick; Xbox, PlayStation and MFi **controllers**
- An in-game **settings menu** (Back + Start, or MENU on the touch controls)
- The **casino's slot machines offline**, through a stand-in for the dead server inside the app
- DLC packs installed by the app itself from the files copied off a console

### Known issues

- Installing needs a **paid Apple Developer account** for two memory permissions; a free Apple ID is untested
- 60 fps means 720p and a shorter draw distance; with anti-aliasing it runs 40 to 60 with hitches
- The picture is 16:9, with bars on near-square screens
- First starts pause while shaders build
- Touch controls are new and lightly tested
- The PC scripts were not re-tested on a clean PC for this release

### Thanks

To arcanite24 for ShiftGlue and its native renderer, Tom Clay and the ReXGlue community, the Xenia project, hedge-dev
for XenonRecomp, and Khronos for MoltenVK. And to Eden Games for the game.
