// iOS: the launch options scripts/play_v4.ps1 passes on Windows, as defaults set in code, with
// every folder in the app's Documents. The Files app and Finder's device view show Documents,
// so the game files, the DLC and a save copy in from a Mac as folders:
//
//   Documents/game            the disc's files (--game_data_root)
//   Documents/dlc_installed   the installed DLC (--tdu2_dlc_root)
//   Documents/dlc             optional: the DLC packages as dumped, installed at the first start
//   Documents/user            the save (--user_data_root; a copy of saves/play360/user)
//   Documents/tdu2.toml       the settings menu's settings
//   Documents/logs/tdu2.log   the log
//   Documents/env.txt         optional NAME=value lines, set before the game starts; a
//                             launch option is REX_<OPTION IN CAPITALS>=value
//
// The options go in as REX_* environment variables, the SDK's own way to set an option without
// the command line: they outrank tdu2.toml as launch options do, and an option the game module
// registers later still reads its variable then.

#include "tdu2_ios.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include <rex/cvar.h>

namespace tdu2::ios {

namespace {

std::string Trim(const std::string& text) {
  const size_t begin = text.find_first_not_of(" \t\r");
  if (begin == std::string::npos) return {};
  const size_t end = text.find_last_not_of(" \t\r");
  return text.substr(begin, end - begin + 1);
}

// A launch option, unless env.txt (or Xcode's scheme) already set it.
void SetDefault(const char* option, const std::string& value) {
  std::string name = "REX_";
  for (const char* c = option; *c; ++c) {
    name += char(std::toupper(static_cast<unsigned char>(*c)));
  }
  setenv(name.c_str(), value.c_str(), 0);
}

}  // namespace

std::filesystem::path DocumentsFolder() {
  const char* home = std::getenv("HOME");
  return std::filesystem::path(home && home[0] ? home : ".") / "Documents";
}

void ApplyDefaults() {
  const std::filesystem::path documents = DocumentsFolder();

  // env.txt first, so a line there wins over the defaults below.
  std::ifstream env(documents / "env.txt");
  for (std::string line; std::getline(env, line);) {
    line = Trim(line);
    if (line.empty() || line[0] == '#') continue;
    const size_t equals = line.find('=');
    if (equals == std::string::npos || equals == 0) continue;
    const std::string name = Trim(line.substr(0, equals));
    setenv(name.c_str(), Trim(line.substr(equals + 1)).c_str(), 1);
  }

  std::error_code ec;
  std::filesystem::create_directories(documents / "logs", ec);
  std::filesystem::create_directories(documents / "user", ec);

  SetDefault("game_data_root", (documents / "game").string());
  SetDefault("user_data_root", (documents / "user").string());
  SetDefault("tdu2_dlc_root", (documents / "dlc_installed").string());
  // Documents/dlc: the marketplace packages as copied off the console (STFS files). Each is
  // installed into dlc_installed once, at the first start that finds it (InstallDlc).
  if (std::filesystem::is_directory(documents / "dlc", ec)) {
    SetDefault("tdu2_dlc_dir", (documents / "dlc").string());
  }
  SetDefault("log_file", (documents / "logs" / "tdu2.log").string());
  SetDefault("log_level", "info");
  SetDefault("gpu_plugin", "fh1");
  SetDefault("native_v2", "true");
  SetDefault("tdu2_record", "true");
  SetDefault("xam_drive_type", "1");
  SetDefault("host_present_fps_limit", "0");
  SetDefault("pinyon_shift_fh1_source_presentation", "true");
  SetDefault("clear_memory_page_state", "false");
  // The SDK turns FH1's single-pass tiling on for Apple platforms (iOS builds as macOS); with
  // native v2 replaying TDU2's tiling passes per tile, it left the lower tile black.
  SetDefault("fh1_untile_predicated_tiling", "false");
  // The render thread spin-waits on the GPU fence (sub_8839CB70, db16cyc): yielding lets the
  // phone's two performance cores run MoltenVK's submission thread it waits on (23.5 -> 29 fps
  // in free roam on an A20 Pro).
  SetDefault("ppc_db16cyc_hint", "2");
  // A CPU write fault invalidates 16 KB (one host page) instead of 256 KB around it: with 16 KB
  // host pages the wide windows re-uploaded ~11,000 guest pages a frame on the phone (7,200 ->
  // 714 a frame, 19.5 -> 22.9 fps on an M1 Mac's run of the same street).
  SetDefault("shared_memory_invalidation_window_kb", "16");
  // A CPU write keeps the other valid 4 KB pages of its 16 KB host page (hashed, checked when
  // requested and at the frame's end) instead of dropping them: writes next to textures reloaded
  // ~170-280 textures a frame (27.2 -> 38.2 fps in free roam on an A20 Pro).
  SetDefault("shared_memory_keep_cpu_pages", "true");
  // The kept pages are write-protected again every 120 frames, not every frame (compared with
  // their hashes at each frame's end still): their host pages are written every frame, so each
  // was a protection change and a write fault a frame. Throttled and driving on an A20 Pro:
  // 48-53 -> 55-56 fps, the game's render thread ~15 -> ~10 ms of CPU a frame (8: 52 fps,
  // never: 49.5).
  SetDefault("shared_memory_kept_rewatch_frames", "120");
  // Frame times locked: each frame shown a whole number of refreshes after the previous one
  // (the refresh rate over the frame rate limit: 2 at 60 fps, 3 at 40 on a 120 Hz display),
  // through VK_GOOGLE_display_timing (Metal's presentAtTime), instead of at whichever refresh
  // it is ready for.
  SetDefault("present_pace_frames", "-1");
  // The tiling pass drawn once instead of once per tile, its two tile-local textures kept full
  // height (docs/NEW_BACKEND.md): about half the scene's draws for the CPU and the GPU.
  SetDefault("native_v2_single_pass", "true");
  // A texture resolved from a render target samples the target's image instead of a copy of
  // it, and a target cleared afterwards goes on in another image (docs/IOS_HANDOFF.md, "Copy-free
  // resolves"): 4 full-screen copies a frame instead of 9 on the street. Needs
  // fh1_resolve_skip_memory, which env.txt's 60 fps settings turn on.
  SetDefault("fh1_alias_resolves", "true");
  // A screen nearer 4:3 than 16:9 (an iPhone Duo's inner screen is 1.42:1): the picture is
  // enlarged until a twentieth of it is off each side of the screen (inside the game's safe
  // area), which leaves narrower bars above and below. The game draws 16:9 whatever video mode
  // it is given (the world and the HUD alike: a 4:3 mode only got its 16:9 picture squeezed), so
  // filling the screen altogether would cut a fifth of the picture off.
  if (ScreenAspect() < 1.55) {
    SetDefault("present_allow_overscan_cutoff", "true");
  }
  setenv("TDU2_GPU_BACKEND", "vulkan", 0);

  // The command line was read before the app existed; read the variables again.
  rex::cvar::ApplyEnvironment();

  // The settings menu owns these in tdu2.toml, so they are written there, the first time: the
  // menu's PHONE preset (F1 > GRAPHICS > PRESET, tdu2_settings_menu.cpp; docs/IOS_HANDOFF.md),
  // 720p with FSR 1 to the screen, but at 40 fps: free roam runs ~41 on an A20 Pro, and paced
  // for 60 (two refreshes) most frames missed their refresh and showed for 3 or 4 instead; 40
  // is every third refresh, held steady. A file still holding only an earlier version's first-run
  // lines gets them too.
  const std::filesystem::path config = documents / "tdu2.toml";
  const std::string kPhonePreset =
      "resolution_scale = 1\n"
      "present_effect = \"fsr\"\n"
      "anisotropic_override = 3\n"
      "native_v2_reflection_faces = 2\n"
      "tdu2_quality_object_distance = 1.0\n"
      "tdu2_car_shadow_resolution = 0\n";
  const std::string defaults = kPhonePreset + "pinyon_shift_fh1_render_fps_limit = 40\n";
  std::string current;
  if (std::ifstream existing{config}) {
    current.assign(std::istreambuf_iterator<char>(existing), std::istreambuf_iterator<char>());
  }
  if (!std::filesystem::exists(config, ec) ||
      current == "pinyon_shift_fh1_render_fps_limit = 60\n" ||
      current == "pinyon_shift_fh1_render_fps_limit = 40\nnative_v2_reflection_faces = 1\n" ||
      current == kPhonePreset + "pinyon_shift_fh1_render_fps_limit = 60\n") {
    std::ofstream(config, std::ios::trunc) << defaults;
  }
}

}  // namespace tdu2::ios
