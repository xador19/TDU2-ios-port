# The PC build (Windows)

The port started on Windows, and the same source builds there: the game as a native x86-64 program, drawn through
Vulkan. On the PC it was made on it runs at 4K and 120 fps or more.

> These are the scripts and steps used on one Windows PC during development. For this release they were **not**
> re-tested on a clean PC. Expect to fix a path or install a missing tool.

As on the phone, nothing here contains the game. You need the same files: the extracted disc and the "Mandatory" title
update packs ([BUILDING.md, "Which game"](../BUILDING.md#which-game)).

## What you need

- Windows 10 or 11, 64-bit, and a graphics card with Vulkan 1.2
- **Visual Studio 2022 Build Tools** with "Desktop development with C++" and the **C++ Clang tools** component, in the
  default folder (`C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools`; the `.cmd` scripts name it)
- **CMake**, **Ninja**, **Git** and **Python 3** on the PATH
- about 15 GB of free disk space, plus the game

## Steps

Open "x64 Native Tools Command Prompt for VS 2022" (or PowerShell) in the repository folder.

**1. Put the game in place.** Copy or link your extracted disc to `game\` and your packs to `dlc\`.

**2. Get ShiftGlue and apply this port's changes** (the commit is the one named in `make_ipa.sh`):

```bat
git clone https://github.com/arcanite24/shiftglue-sdk.git tools\shiftglue-sdk
cd tools\shiftglue-sdk
git -c core.autocrlf=false checkout --force 9677d2872622019d40ddd5ed5d17033e860c5e7b
git submodule update --init --recursive --depth 1
git apply --whitespace=nowarn ..\..\patches\shiftglue-sdk.patch
cd ..\..
```

The SDK's own build then fetches a few header files for FSR and DLSS from AMD's and NVIDIA's repositories; ShiftGlue
pins each to a commit and a checksum.

Clone with `core.autocrlf` off (`git config --global core.autocrlf false` before cloning) or the patch may not apply.

**3. Build the recompiler:**

```bat
scripts\build_shiftglue.cmd
```

**4. Take the game code out of the Mandatory 04 pack and translate it:**

```bat
mkdir game_v4
copy game\Default.xex game_v4\
python scripts\stfs_extract.py --find version4 --file TestDrive2_DLL.xex --out game_v4\TestDrive2_DLL.xex dlc
cd tdu2-v4
..\tools\shiftglue-sdk\out\win-amd64\Release\rexglue.exe codegen tdu2_manifest.toml
cd ..
```

**5. Build the game** (a long step; run it a second time if the first ends after regenerating hook code):

```bat
scripts\build_tdu2_v4.cmd
```

**6. Play:**

```powershell
scripts\play_v4.ps1 -Extra "--tdu2_dlc_dir=$PWD\dlc"
```

The first start installs the packs into `dlc_installed\`; afterwards plain `scripts\play_v4.ps1` is enough. The save
is kept in `runs\play360\user`, the log in `runs\play360\tdu2.log`, the settings in `tdu2.toml` next to `tdu2.exe`.

## Playing

- **F1** or **Back + Start** opens the settings menu: resolution, frame rate limit, HDR, output scaling, graphics.
- Any XInput controller works. The keyboard only drives the settings menu.
- `scripts\play_v4.ps1 -Extra "--option=value", ...` passes more options ([DEVELOPING.md](DEVELOPING.md#options-and-debug-switches)).
- `-NoV2` falls back to ShiftGlue's Xbox graphics chip emulation instead of the native renderer.

## Linux and Intel Macs

`tdu2-v4/CMakePresets.json` has Linux and macOS presets inherited from ShiftGlue. An Apple silicon Mac build works
and is how the port is tested ([DEVELOPING.md](DEVELOPING.md#checking-a-change)). Linux was never tried.
