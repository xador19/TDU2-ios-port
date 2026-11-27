# Building TDU2 for your iPhone

This guide assumes you have never built an app. Every step is a thing to click or a line to paste into the Mac's
**Terminal** app. The whole thing takes an afternoon, most of it waiting.

There is no app to download: the game's code ends up inside the app, so you build your own from your own copy.

For the Windows PC build see [docs/WINDOWS.md](docs/WINDOWS.md).

## Which game

The port was made for one exact version, and the build script checks it:

| What | Details |
|---|---|
| The disc | Test Drive Unlimited 2 for Xbox 360, title ID `49470804`, extracted to a folder so that `Default.xex`, `bigfile0.big`, `bigfile1.big`, `bigfile2.big` and the `Euro` folder are in it. `Default.xex` SHA-256: `8db9b1ae…312ab8` |
| The title updates | The four "Mandatory" packs the game downloaded on a console (Mandatory 01 to 04), as the files copied off the console's drive, from `Content/0000000000000000/49470804/00000002/`. Their names are 42 letters and digits (Mandatory 04 starts `A8C6AD2C`). **Mandatory 04 is required**: it holds the game code this port translates (SHA-256 `09b02e2d…ce4149`). The others hold game data that the newest code expects, so copy all four. |
| Other DLC (optional) | Casino Online and the car packs from the same folder. Put them with the others. |

How to get them: dump your own disc with a modded console or a compatible PC drive, and copy the packs from your
console's drive with a USB stick or FTP. Tools such as `extract-xiso` turn a disc image into the folder. This project
can't help you get game files you don't own.

If your files have different checksums (another region or disc revision), the script stops and says so.
`--keep-going` tries anyway; nothing but the version above was tested, and another version will most likely not start.

## 1. Get the Mac ready (once)

You need a Mac with Apple silicon (M1 or newer), about 8 GB of free disk space, and:

1. **Xcode**, from the App Store. Open it once and accept installing **iOS** support when it asks.
2. **Homebrew**, from [brew.sh](https://brew.sh): paste the one line on that page into Terminal.
3. The build tools:

```bash
brew install cmake ninja python git
```

## 2. Get this project and your game in place

```bash
git clone https://github.com/xador19/TDU2-ios-port.git
```

```bash
cd TDU2-ios-port
```

Have your game folder and your DLC folder somewhere on the Mac. They are only read; nothing is changed in them.

## 3. Build the app

```bash
./make_ipa.sh /path/to/your/game /path/to/your/dlc
```

(Type `./make_ipa.sh ` and drag each folder from Finder into the Terminal window to fill in its path.)

It prints seven steps:

1. checks the Mac,
2. checks your game and takes the game code out of the Mandatory 04 pack,
3. gets ShiftGlue (the recompiler and runtime), the libraries it builds on, and MoltenVK (under 1 GB), and checks
   them against the checksums in `deps.lock`,
4. builds the recompiler,
5. translates the game's code to C++ (a few minutes),
6. builds the app: **an hour or more** the first time. Lines scroll by; a few files take many minutes each. The Mac
   stays usable but warm,
7. packs `dist/TDU2-unsigned.ipa`.

**Building without downloads.** If this repository's release page has a deps archive (`tdu2-deps-1.tar.gz`),
download it and put it next to `make_ipa.sh` before you start. The script then takes ShiftGlue and MoltenVK from it
and downloads nothing; the checks are the same. Without it, they come from their official addresses.

If it stops, the last lines say why; see [Troubleshooting](#troubleshooting). Running it again continues where it
stopped.

If the Mac runs out of memory during step 6 (it gets very slow), stop it with Ctrl+C and run it again with fewer jobs:
`./make_ipa.sh /path/to/game /path/to/dlc --jobs 2`.

## 4. Install it on your iPhone

The app asks iOS for two memory permissions (entitlements): a large address space, because the Xbox 360's memory is
mapped several times, and a raised memory limit. That decides how you can install it.

### With a paid Apple Developer account (the tested way)

This is how the app was installed during development. You need the $99/year Apple Developer membership, signed in to
Xcode (Xcode > Settings > Accounts), and the phone connected by USB, unlocked, with **Developer Mode** on (Settings >
Privacy & Security > Developer Mode).

Find your team ID (10 letters and digits) at [developer.apple.com/account](https://developer.apple.com/account) under
Membership details, then:

```bash
tdu2-v4/ios/build.sh --team YOURTEAMID --install
```

It reuses what `make_ipa.sh` built, asks Xcode for a provisioning profile with the two permissions, signs the app and
installs it. The first time, Xcode may need you to open the small project it names and press Run once; the script says
so if it does.

### With Sideloadly or AltStore (untested)

`dist/TDU2-unsigned.ipa` is a normal unsigned IPA.

- **Sideloadly:** drag the IPA in, enter your Apple ID, press Start.
- **AltStore / SideStore:** open the IPA from the app's "+" button.

With a **paid** account these tools can sign with the permissions if you enable *Extended Virtual Addressing* and
*Increased Memory Limit* for the app ID at developer.apple.com first. With a **free** Apple ID the permissions are
dropped. Nobody has tested whether the game then starts: on a phone with a lot of memory it might, or it might stop
at a black screen right away. If you try it, please open an issue and say what happened and on which device.

## 5. Put your game on the phone

The app keeps everything in its own folder, which Finder and the Files app can see.

1. Connect the phone by USB, click it in **Finder's sidebar**, open the **Files** tab and find **TDU2**. (Start the
   app once first if it isn't listed; it will show a black screen without the game, close it.)
2. Rename your game folder to `game` and your DLC folder to `dlc` (or make copies with those names), then drag both
   onto **TDU2** in that list. This copies about 8 GB and takes a while over USB.

| In the app's folder | What |
|---|---|
| `game/` | the disc's files |
| `dlc/` | the Mandatory packs and other DLC, as copied off the console. The first start installs them into `dlc_installed/`; after that you can delete `dlc/` from the phone |
| `user/` | your save and the shader cache (made by the app) |
| `env.txt` | optional settings, see below |
| `tdu2.toml` | what the in-game settings menu saved |
| `logs/tdu2.log` | the log, for troubleshooting |

**Settings presets.** For 60 fps copy [`tdu2-v4/ios/env-60.txt`](tdu2-v4/ios/env-60.txt) into the app's folder and
rename it `env.txt`. The other `env-*.txt` files there are alternatives; each line is explained in the file. Delete
`env.txt` to go back to the defaults.

**An Xbox 360 save** (optional). A new game works without one. To continue your console save, see
[docs/V4_AND_DLC.md](docs/V4_AND_DLC.md): the save's files go under `user/` in the layout the game used on the
console's drive. Keep a copy of your save before trying.

## 6. Play

- The **first start** installs the DLC and builds shaders. Expect a black screen for a minute or two, and pauses the
  first time each new place is drawn. They get shorter each run.
- **Touch controls:** GAS and BRAKE on the right, the stick appears under your left thumb, drag anywhere on the right
  half to look around. MENU opens the settings menu; BACK and START are the pad's buttons.
- **Controller:** pair an Xbox, PlayStation or MFi pad in iOS's Bluetooth settings. Back + Start opens the settings
  menu. To hide the touch controls while a pad is connected add `REX_TDU2_TOUCH_CONTROLS=2` to `env.txt` (`0` hides
  them always).
- The game is landscape only.

## Troubleshooting

| What happens | Try |
|---|---|
| `Xcode with the iOS platform is missing` | Open Xcode, Settings > Components, install iOS. Then `sudo xcode-select -s /Applications/Xcode.app` |
| `Default.xex ... is not the version this port was made for` | Your disc is another version. See [Which game](#which-game) |
| `the "Mandatory 04" title update pack ... is not in ...` | The DLC folder doesn't hold that pack. It is the file starting `A8C6AD2C` |
| `ShiftGlue commit ... is no longer at ...` | The SDK's repository moved or was rewritten. Use the deps archive (step 3), or open an issue here |
| `ShiftGlue's files do not match the checksum in deps.lock` | The download or the archive is not what this port was built on. Delete `tools/shiftglue-sdk` and run it again; if it repeats, open an issue |
| The build stops with an error in step 6 | Run the same command again; if it stops at the same place, open an issue with the last 30 lines |
| The Mac crawls during the build | Ctrl+C, then add `--jobs 2` |
| App closes or stays black right after the icon | The memory permissions are missing (see step 4), or `game/` is not in the app's folder. `logs/tdu2.log` says which |
| Black screen for more than a minute at start, after it worked before | Delete `user/cache/shaders` in the app's folder and start again |
| Game says content is missing or quits at the intro | The Mandatory packs are not all installed: check `dlc/` holds all four and start again |
| Too slow | Use `env-60.txt` (step 5). Close other apps. Let the phone cool: iOS slows a hot phone |
| Something else | Open an issue with `logs/tdu2.log`. It is a hobby project: answers may be slow |
