# TDU2 v4 and DLC (2026-10-31)

TDU2 shipped its title updates as four "Mandatory" marketplace packs, each with a newer game DLL
(`TestDrive2_DLL.xex`) and data. The disc DLL (`game\TestDrive2_DLL.xex`) is older than all of
them. With the packs installed, `Default.xex` mounts every marketplace pack (`dlcNNNNN:`), reads
each pack's `versionN` file and loads the newest DLL from it. **v4 (Mandatory 04) is now the
project's base: `tdu2-v4\`.** `tdu2-sg\` (disc DLL) is kept, unchanged, as the reference.

## The user's packages (`DLCS\49470804\`, copied off the console drive)

| Package | Contents |
|---|---|
| Mandatory 01 (`3B3555CF…`) | `TDU2v087.big` (data patch), teaser video, DLL v1 |
| Mandatory 02 (`F2DDED45…`) | `TDU2DLCEXPLOv023.big` (Exploration Pack), DLL v2 |
| Mandatory 03 (`4CD57F59…`) | `TDU2DLC2v026.big` (second DLC), DLL v3 |
| Mandatory 04 (`A8C6AD2C…`) | `TDU2DLC2v032.big` (small fix), DLL v4 |
| TDU2: Casino Online (`91E5B0BF…`) | `Dlc_Casino.big` + activation key |
| 6 car add-ons | `ActivationKey.txt` only (the cars are in the Mandatory data) |
| `00000001\` | saves: PLAYERSAVE (two copies), PHOTOS, STICKERS |

## The v4 project (`tdu2-v4\`)

- Copy of `tdu2-sg` (config, src, CMake); codegen input `game_v4\` (disc `Default.xex` + the v4
  DLL; `game_v4\image.bin` is its image dump). Build: `scripts\build_tdu2_v4.cmd`; codegen:
  `tools\shiftglue-sdk\out\win-amd64\Release\rexglue.exe codegen tdu2_manifest.toml` in
  `tdu2-v4\`. Game data stays in `game\`.
- Addresses: `scripts\map_v4.py` maps disc DLL code addresses to v4 (16 instruction words with
  branch offsets and immediates masked, unique match forward or backward). Every hook and
  function override mapped uniquely; the XDK block moved by about +0xCB00 (draw 883A8580 ->
  883B5150, present 883AE250 -> 883BADC0, ...). `tdu2-v4\apply_v4_addresses.py` rewrote the
  copy's configs and sources once (comments included). Device/object layouts are unchanged (same
  XDK). About 91% of the code matches the disc DLL.
- Data-referenced functions regenerated: `scripts\find_missing_funcs.py <image> <generated> --toml
  --v4` (v4 sections; SEH scope tables at the .rdata tail start 0x8814D8F8): 58, then 0.

## DLC loading

- `--tdu2_dlc_dir=<folder>`: installs (extracts) each STFS package into the content folder at
  startup, once (`ContentManager::InstallContent`, header with license mask);
  `--tdu2_dlc_root=<folder>` points marketplace content at a shared folder (runs use
  `TDU2 Xbox\dlc_installed`, already installed: ~1.6 GB).
- **`--xam_drive_type=1` is required** (new SDK cvar, `xam_app.cpp`, default 0 as before). The game
  asks XamApp message 0x00020021 what drive it runs from; the SDK answered 0, so the game
  (sub_889C80xx) never registered its `<HDD>` file device, and the DLC map search
  (`<HDD>dlcNNNNN:\*.map`, sub_88F64618, from the pack mount sub_88F604B0 after its version
  check) failed inside the game's own path resolver (sub_889C8718) without reaching the kernel.
  The game then quit looking for `GAME:\EURO\SHADERS\td_helmet.sox` (v4-only shaders from the
  DLC data). With 1: all five packs' `.map`/`.big` load (v087, EXPLO v023, DLC2 v026/v032, Casino).
- The DLC diagnostics hooks (pack mount, version check, map search) were removed on
  2026-10-31 once loading worked; their addresses are 0x88F604B0, 0x88F60814 and 0x88F64618.

## Results (2026-10-31)

- v4 boots with all packs (`runs\v4_boot2`): street on the recomp save, 60 fps (default cap).
- v4 with native renderer v2 at 4K (`runs\v4_v2a`, lockstep off): picture matches, 0 flashes in
  500 frames, 0 draws without command words, ~95 fps (as on the disc DLL).
- The user's 360 save (`runs\play360\user`, the larger PLAYERSAVE; the older copy is in
  `runs\play360_older`) loads: title, then the save's Ferrari FXX on the road (`runs\v4_save360`).
- `scripts/stfs_list.py <pkg>...` lists an STFS package; `-x <out> <names> <pkg>...` extracts files (hash-chained blocks of saves included).

## Run line

```
boot_capture.ps1 -Name X -Project tdu2-v4 -Plugin fh1 -Backend vulkan -Save runs\play\user
  -AutoAdvance 24 -Extra @("--tdu2_dlc_root=<root>\dlc_installed", "--xam_drive_type=1", ...)
```
