# Settings menu

`tdu2-v4/src/tdu2_settings_menu.{h,cpp}`, wired in `tdu2_app.h`. Opens with **F1**, or **Back+Start**
on a controller (the SDK's `pad_chord_game_menu` triggers `bind_game_menu`). The game gets no input
while it is open (`AcquireGuestInputCapture`); the menu reads the pad itself through
`InputSystem::GetHostPadState` (buttons held at opening don't count).

- Pages: DISPLAY (display mode, frame rate limit, HDR + brightness/peak, output scaling +
  sharpness), GRAPHICS (preset, render resolution, texture filtering, car reflections), GAME
  (casino, controllers), SYSTEM (open save folder, reset, quit).
- GAME: CASINO (`tdu2_casino`, on; restart) signs in to the ORB server built into the game
  (docs/CASINO.md). CONTROLLERS (`tdu2_controllers`, live): ANY CONTROLLER feeds every pad to
  player 1, the signed-in profile (the SDK's SharedAssignment); ONE PER PLAYER keeps the
  connection order (SlotAssignment), where a second pad that connected first is player 1 and the
  other one gets "You are not signed in".
- Every setting applies live. The render resolution goes through the SDK's
  `SwitchDrawResolutionScaleIfRequested` (rebuilds the renderer between frames, 0.6-1.0 s pause;
  works with native v2, which re-sets its executor state every frame); the menu applies it once
  the value has stayed 0.6 s, so stepping through choices rebuilds once. Rows can still be marked
  `restart` (RESTART badge, value saved only).
- Saving: each change rewrites only the menu's keys in `tdu2.toml` next to the exe (the SDK's
  `SaveConfig` would also write launch options such as log paths). Launch options win over the
  file, so `scripts/play_v4.ps1` no longer passes the resolution or the frame rate limit; it seeds
  `resolution_scale = 3` and `pinyon_shift_fh1_render_fps_limit = 120` when the file lacks them.
  Benchmark scripts still pass both explicitly.
- Presets: PERFORMANCE (1440p, FSR 1, 4x filtering, reflections 1 face), QUALITY (4K, bilinear, 4x,
  2 faces: the play defaults), ULTRA (4K, 16x, every face every frame). Other combinations read
  CUSTOM.
- Frame rates above 120 are offered as experimental: the game's speed there is not yet checked.
- Tests (2026-11-02, `runs/p33_*`): `--tdu2_settings_menu_test_at=<s>` opens the menu,
  `--tdu2_settings_menu_test_page=<n>` picks the page and `--tdu2_settings_menu_test_keys=` feeds
  inputs one a frame (up, down, left, right, enter, next, prev, waitN). Checked: values, presets,
  saving, frame limit live (120 -> 60 within 5 s), resolution 4K -> 1440p -> 720p -> 4K live with
  0 failed draws. Posted window messages don't reach the menu while the window is unfocused, so
  real keyboard and controller input is for play-testing.
- Not yet: HUD size/safe zone (the SDK's `fh1_hud_scale` relies on FH1 HUD detection, unchecked
  with v2), MSAA, render distance, FOV/camera, language, volume.
