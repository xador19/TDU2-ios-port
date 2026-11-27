// tdu2 - ReXGlue Recompiled Project
//
// Customize your app by overriding virtual hooks from rex::ReXApp.

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <vector>
#include <fstream>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include <fmt/format.h>

#include <rex/filesystem.h>
#include <rex/input/device_assignment.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging/macros.h>
#include <rex/rex_app.h>
#include <rex/system/d3d_census.h>
#include <rex/system/gpu_plugin.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xam/content_manager.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/presenter.h>

#include "tdu2_auto_advance.h"
#include "tdu2_touch.h"
#include "tdu2_call_probe.h"
#include "tdu2_settings_menu.h"

#if REX_PLATFORM_MAC
#include "tdu2_apple_cpu.h"
#endif
#if REX_PLATFORM_IOS
#include "tdu2_ios.h"
#endif

REXCVAR_DEFINE_STRING(tdu2_dlc_dir, "", "TDU2",
                      "Folder of Xbox marketplace packages (TDU2's Mandatory packs, add-ons) to "
                      "install into the content folder at startup (once each)");
REXCVAR_DEFINE_STRING(tdu2_dlc_root, "", "TDU2",
                      "Content folder for marketplace packages (DLC) shared by runs; empty = the "
                      "user data root");

REXCVAR_DEFINE_INT32(tdu2_settings_menu_test_at, 0, "TDU2",
                     "Tests: open the settings menu this many seconds after start (0 = off)");
REXCVAR_DEFINE_INT32(tdu2_settings_menu_test_page, 0, "TDU2",
                     "Tests: the page tdu2_settings_menu_test_at opens on (0 Display, 1 Graphics, "
                     "2 Game, 3 System)");

REXCVAR_DEFINE_STRING(tdu2_test_shots, "", "TDU2",
                      "Tests: seconds after start (comma-separated) at which the game's output "
                      "image is written to <log folder>/shot_<seconds>.bmp, without the host UI "
                      "or the upscale");

REXCVAR_DEFINE_STRING(tdu2_settings_menu_test_keys, "", "TDU2",
                      "Tests: inputs the opened test menu gets, one a frame (up, down, left, "
                      "right, enter, next, prev; comma-separated)");

REXCVAR_DEFINE_BOOL(tdu2_casino, true, "TDU2",
                    "The casino offline (settings menu, GAME page): signs in to the ORB server "
                    "built into the game and turns on the casino options (docs/CASINO.md)");

REXCVAR_DEFINE_STRING(tdu2_controllers, "any", "TDU2",
                      "Which controllers drive the player (settings menu, GAME page): 'any' = "
                      "every connected pad is player 1 (the signed-in profile), 'per_player' = "
                      "the first connected pad is player 1, the next player 2, ...");

// --tdu2_controllers, live: every pad feeds player 1 (SharedAssignment), or one pad per player
// in connection order (SlotAssignment, the SDK's default). With two pads connected, the
// connection order otherwise decides which one is the signed-in player; the other gets "You are
// not signed in".
class Tdu2ControllerAssignment final : public rex::input::DeviceAssignment {
 public:
  void OnDevicesChanged(const std::vector<rex::input::DeviceInfo>& devices) override {
    shared_.OnDevicesChanged(devices);
    slots_.OnDevicesChanged(devices);
  }
  void DevicesForUser(uint32_t user_index,
                      std::vector<rex::input::DeviceId>& out) const override {
    if (REXCVAR_GET(tdu2_controllers) == "per_player") {
      slots_.DevicesForUser(user_index, out);
    } else {
      shared_.DevicesForUser(user_index, out);
    }
  }

 private:
  rex::input::SharedAssignment shared_;
  rex::input::SlotAssignment slots_;
};

REXCVAR_DEFINE_BOOL(tdu2_casino_fake_standalone, false, "TDU2",
                    "Casino experiment: hold the game's CASINOFAKESTANDALONE developer flag "
                    "(byte 0x893A9990) on (docs/CASINO.md)");

#if REX_PLATFORM_IOS
#define TDU2_TOUCH_CONTROLS_DEFAULT 1
#else
#define TDU2_TOUCH_CONTROLS_DEFAULT 0
#endif
REXCVAR_DEFINE_INT32(tdu2_touch_controls, TDU2_TOUCH_CONTROLS_DEFAULT, "TDU2",
                     "iOS: on-screen touch controls (0: none, 1: always, 2: hidden while a game "
                     "controller is connected)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(tdu2_d3d_census, false, "TDU2",
                    "Diagnostics: log every 5 s how the decoded draws reached the GPU (ring "
                    "segments, nested command buffers, D3D's own buffer), per frame");

class Tdu2App : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
#if REX_PLATFORM_IOS
    // No command line on iOS: the launch options are defaults, the folders in Documents.
    tdu2::ios::ApplyDefaults();
    tdu2::ios::SetLandscapeHint();
#endif
    return std::unique_ptr<Tdu2App>(new Tdu2App(ctx, "tdu2",
        PPCImageConfig));
  }

  // TDU2_GPU_BACKEND=d3d12|vulkan picks the Xenos backend (the SDK always asks for "any",
  // which means D3D12 on Windows). Only applies when --gpu_plugin is set.
  void OnPreSetup(rex::RuntimeConfig& config) override {
    // --tdu2_casino: the game reports a LIVE sign-in with the ORB server's address, and that
    // server answers inside the game (tdu2_orb.cpp); set before the kernel starts, as the game
    // reads the sign-in at boot. The game module's casino options read tdu2_casino themselves
    // (CasinoEnabled, tdu2_casino.cpp): they are not registered yet here.
    if (REXCVAR_GET(tdu2_casino)) {
      rex::cvar::SetFlagByName("xam_report_live_signin", "true");
      if (rex::cvar::GetFlagByName("xam_title_servers").empty()) {
        rex::cvar::SetFlagByName("xam_title_servers", "208.95.185.198");
      }
    }
    const char* backend = std::getenv("TDU2_GPU_BACKEND");
    if (backend && *backend && !config.graphics && !config.gpu_plugin.empty()) {
      config.graphics = rex::system::LoadGpuPlugin(config.gpu_plugin, backend);
    }
    // The auto-advance pad (--tdu2_auto_advance) next to the default drivers, and the
    // controllers setting (Tdu2ControllerAssignment).
    if (config.input_factory) {
      config.input_factory = [factory = config.input_factory](bool tool_mode) {
        auto input = factory(tool_mode);
        if (auto* input_system = dynamic_cast<rex::input::InputSystem*>(input.get())) {
          if (!tool_mode) {
            input_system->AddDriver(std::make_unique<tdu2::AutoAdvanceDriver>());
            // The on-screen controls' pad (tdu2_ios_touch.mm; elsewhere nothing writes it).
            if (REXCVAR_GET(tdu2_touch_controls) > 0) {
              input_system->AddDriver(std::make_unique<tdu2::TouchDriver>());
            }
            input_system->SetDeviceAssignment(std::make_unique<Tdu2ControllerAssignment>());
          }
        }
        return input;
      };
    }
  }

  // Real game frame rate (VdSwap calls) for the F3 debug overlay, averaged over half-second
  // windows. Host present counters (Steam, RTSS) don't measure this.
  void OnPostSetup() override {
#if REX_PLATFORM_IOS
    tdu2::ios::KeepLandscape();
    tdu2::ios::InstallTouchControls(
        REXCVAR_GET(tdu2_touch_controls), [this] { ToggleSettingsMenu(); },
        [](const char* text) { REXLOG_INFO("iOS {}", text); });
#endif
    InstallDlc();
    struct FrameRateWindow {
      std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
      uint64_t start_swaps = rex::kernel::xboxkrnl::GetGuestSwapCount();
      rex::ui::FrameStats stats;
    };
    auto window = std::make_shared<FrameRateWindow>();
    SetGuestFrameStats([window]() {
      auto now = std::chrono::steady_clock::now();
      uint64_t swaps = rex::kernel::xboxkrnl::GetGuestSwapCount();
      double elapsed_s = std::chrono::duration<double>(now - window->start).count();
      if (elapsed_s >= 0.5) {
        uint64_t frames = swaps - window->start_swaps;
        window->stats.fps = double(frames) / elapsed_s;
        window->stats.frame_time_ms = frames ? elapsed_s * 1000.0 / double(frames) : 0.0;
        window->start = now;
        window->start_swaps = swaps;
      }
      window->stats.frame_count = swaps;
      return window->stats;
    });
    // The same rate in the log every 5 seconds, so runs compare over a whole
    // stretch of play rather than one screenshot.
    namespace census = rex::system::d3d_census;
    if (REXCVAR_GET(tdu2_d3d_census)) census::SetEnabled(true);
    uint8_t* const membase = runtime() ? runtime()->virtual_membase() : nullptr;
    fps_log_thread_ = std::jthread([this, membase](std::stop_token stop) {
      uint64_t last_swaps = rex::kernel::xboxkrnl::GetGuestSwapCount();
      auto last = std::chrono::steady_clock::now();
      const auto started = last;
      bool menu_test_done = REXCVAR_GET(tdu2_settings_menu_test_at) <= 0;
      std::vector<int> shots;
      const std::string shot_list = REXCVAR_GET(tdu2_test_shots);
      for (const char* c = shot_list.c_str(); *c;) {
        char* end = nullptr;
        const long value = std::strtol(c, &end, 10);
        if (end == c) break;
        shots.push_back(int(value));
        c = *end ? end + 1 : end;
      }
      while (!stop.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        for (int& shot : shots) {
          if (shot >= 0 && std::chrono::steady_clock::now() - started >= std::chrono::seconds(shot)) {
            WriteTestShot(shot);
            shot = -1;
          }
        }
        if (!menu_test_done && std::chrono::steady_clock::now() - started >=
                                   std::chrono::seconds(REXCVAR_GET(tdu2_settings_menu_test_at))) {
          menu_test_done = true;
          app_context().CallInUIThreadDeferred([this] {
            if (!settings_menu_) ToggleSettingsMenu();
            if (settings_menu_) {
              settings_menu_->ShowPage(size_t(std::max(REXCVAR_GET(tdu2_settings_menu_test_page), 0)));
              settings_menu_->Simulate(REXCVAR_GET(tdu2_settings_menu_test_keys));
            }
          });
        }
        // The game module loads after setup; its dispatch table fills then.
        tdu2::call_probe::TryInstall(membase);
        // The login mode's state (GMLoginNew at *0x890C7E90, state at +0x111F0C), logged on
        // change with the game log (docs/CASINO.md).
        if (membase && rex::cvar::GetFlagByName("tdu2_game_log") == "true" &&
            rex::kernel::xboxkrnl::GetGuestSwapCount() > 60) {
          const auto load32 = [membase](uint32_t address) {
            return rex::byte_swap(*reinterpret_cast<uint32_t*>(membase + address));
          };
          const uint32_t login = load32(0x890C7E90);
          const uint32_t state = login >= 0x40000000u && login < 0xA0000000u
                                     ? load32(login + 0x111F0C) : 0xFFFFFFFFu;
          if (state != login_state_seen_) {
            REXLOG_INFO("TDU2 login mode {:08X}: state {} -> {}", login, int32_t(login_state_seen_),
                        int32_t(state));
            login_state_seen_ = state;
          }
        }
        // Once the game DLL runs (it draws the frames; the launcher only loads it).
        if (membase && REXCVAR_GET(tdu2_casino_fake_standalone) &&
            rex::kernel::xboxkrnl::GetGuestSwapCount() > 60) {
          membase[0x893A9990] = 1;
        }
        const auto now = std::chrono::steady_clock::now();
        const double elapsed_s = std::chrono::duration<double>(now - last).count();
        if (elapsed_s < 5.0) continue;
        const uint64_t swaps = rex::kernel::xboxkrnl::GetGuestSwapCount();
        REXLOG_INFO("TDU2 guest fps {:.1f}", double(swaps - last_swaps) / elapsed_s);
#if REX_PLATFORM_MAC
        tdu2::apple::LogCpuUse();
        // No frame for 15 s, then for 45 s: where every thread is (a start that hangs).
        {
          static uint32_t still_reports = 0, stack_reports = 0;
          still_reports = swaps == last_swaps ? still_reports + 1 : 0;
          // TDU2_TEST_STACKS=1: once at the first report, to look at the output.
          static const bool test_stacks = std::getenv("TDU2_TEST_STACKS") != nullptr;
          if ((still_reports == 3 || still_reports == 9 || (test_stacks && !stack_reports)) &&
              stack_reports < 4) {
            ++stack_reports;
            tdu2::apple::LogThreadStacks("no frame for a while");
          }
        }
#endif
        tdu2::call_probe::Log();
        if (census::Enabled()) {
          census::DecoderWindow window;
          census::TakeDecoderWindow(&window);
          const double frames = double(std::max<uint64_t>(window.swaps, 1));
          static const char* const kDraws[] = {"immediate", "tiled", "internal", "list",
                                               "d3d_buffer", "unattributed", "unknown_buffer"};
          static const char* const kContexts[] = {"ring", "seg_ring", "seg_tiling",
                                                  "seg_recording", "seg_unknown", "list",
                                                  "d3d_buffer", "nested_unknown"};
          std::string draws, ibs;
          for (size_t i = 0; i < std::size(kDraws); ++i) {
            draws += fmt::format(" {}={:.1f}", kDraws[i], window.drawn[i] / frames);
          }
          for (size_t i = 0; i < std::size(kContexts); ++i) {
            ibs += fmt::format(" {}={:.1f}", kContexts[i], window.ibs[i] / frames);
          }
          std::string by_buffer;
          for (size_t i = 0; i < std::size(kContexts); ++i) {
            uint64_t drawn = 0;
            for (const auto& source : window.drawn_by_source) drawn += source[i];
            by_buffer += fmt::format(" {}={:.1f}", kContexts[i], drawn / frames);
          }
          REXLOG_INFO("TDU2 census per frame over {} frames: draws{} | buffers{} | draws in{}",
                      window.swaps, draws, ibs, by_buffer);
        }
        last_swaps = swaps;
        last = now;
      }
    });
  }

 private:
  // --tdu2_dlc_dir: the Xbox's marketplace packages (STFS, as copied off the console's drive)
  // are installed into the content folder (--tdu2_dlc_root, else the user data root's), each
  // once: the launcher mounts the Mandatory packs and loads the newest game DLL from them
  // (dlcNNNNN:\TestDrive2_DLL.xex).
  void InstallDlc() {
    auto* kernel_state = runtime() ? runtime()->kernel_state() : nullptr;
    if (!kernel_state) return;
    auto* content = kernel_state->content_manager();
    if (const std::string root = REXCVAR_GET(tdu2_dlc_root); !root.empty()) {
      content->SetMarketplaceRoot(std::filesystem::absolute(root));
    }
    const std::string dir = REXCVAR_GET(tdu2_dlc_dir);
    if (dir.empty()) return;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
      if (!entry.is_regular_file()) continue;
      rex::system::xam::XCONTENT_AGGREGATE_DATA data;
      data.content_type = rex::system::XContentType::kMarketplaceContent;
      data.title_id = kernel_state->title_id();
      data.xuid = 0;
      data.set_file_name(rex::path_to_utf8(entry.path().filename()));
      if (content->ContentExists(0, data)) continue;
      const rex::X_RESULT result = content->InstallContent(entry.path());
      REXLOG_INFO("TDU2 DLC: installed {}: {:08X}", rex::path_to_utf8(entry.path().filename()),
                  result);
    }
  }

  // tdu2_test_shots: the presenter's current guest output as a 24-bit BMP.
  void WriteTestShot(int seconds) {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    rex::ui::Presenter* presenter = graphics ? graphics->presenter() : nullptr;
    rex::ui::RawImage image;
    if (!presenter || !presenter->CaptureGuestOutput(image) || !image.width || !image.height) {
      REXLOG_WARN("TDU2 test shot at {} s: no image", seconds);
      return;
    }
    const std::filesystem::path path =
        std::filesystem::path(rex::cvar::GetFlagByName("log_file")).parent_path() /
        fmt::format("shot_{:03}.bmp", seconds);
    const uint32_t row = (image.width * 3 + 3) & ~3u, size = 54 + row * image.height;
    std::vector<uint8_t> out(size, 0);
    const auto put32 = [&out](size_t at, uint32_t v) { std::memcpy(out.data() + at, &v, 4); };
    out[0] = 'B'; out[1] = 'M';
    put32(2, size); put32(10, 54); put32(14, 40); put32(18, image.width);
    put32(22, uint32_t(-int32_t(image.height)));  // top-down
    out[26] = 1; out[28] = 24; put32(34, row * image.height);
    for (uint32_t y = 0; y < image.height; ++y) {
      const uint8_t* source = image.data.data() + size_t(y) * image.stride;
      uint8_t* target = out.data() + 54 + size_t(y) * row;
      for (uint32_t x = 0; x < image.width; ++x) {
        target[3 * x] = source[4 * x + 2];
        target[3 * x + 1] = source[4 * x + 1];
        target[3 * x + 2] = source[4 * x];
      }
    }
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(out.data()), size);
    REXLOG_INFO("TDU2 test shot: {} ({}x{})", rex::path_to_utf8(path), image.width, image.height);
  }

  std::jthread fps_log_thread_;

  // The settings menu (tdu2_settings_menu.h): F1, or Back+Start on a controller (the SDK's
  // pad_chord_game_menu). The game sees no input while it is open.
  void OnConfigurePaths(rex::PathConfig& paths) override {
#if REX_PLATFORM_IOS
    // The app bundle is read-only: tdu2.toml is in Documents.
    paths.config_path = tdu2::ios::DocumentsFolder() / "tdu2.toml";
#endif
    menu_config_path_ = paths.config_path;
  }
#if REX_PLATFORM_IOS
  void OnWindowResized(uint32_t, uint32_t) override { tdu2::ios::KeepLandscape(); }
#endif
  void OnConfigureFonts(ImFontAtlas* atlas) override {
    tdu2::AddSettingsMenuFonts(atlas, &menu_font_, &menu_bold_);
  }
  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    (void)drawer;
    rex::ui::RegisterBind("bind_game_menu", "F1", "Open or close the settings menu",
                          [this] { ToggleSettingsMenu(); });
    rex::ui::RegisterBind("bind_tdu2_marker", "F2", "Log a marker (diagnostics)", [] {
      static int marker = 0;
      REXLOG_INFO("TDU2 stream: MARKER {}", ++marker);
    });
  }
  void OnShutdown() override {
    rex::ui::UnregisterBind("bind_game_menu");
    rex::ui::UnregisterBind("bind_tdu2_marker");
    if (settings_menu_) CloseSettingsMenu();
  }
  void ToggleSettingsMenu() {
    if (settings_menu_) {
      CloseSettingsMenu();
      return;
    }
    if (!imgui_drawer()) return;
    tdu2::SettingsHost host;
    host.config_path = menu_config_path_;
    host.save_folder = user_data_root();
    host.is_fullscreen = [this] { return window() && window()->IsFullscreen(); };
    host.set_fullscreen = [this](bool fullscreen) {
      if (window()) window()->SetFullscreen(fullscreen);
    };
    host.close = [this] {
      app_context().CallInUIThreadDeferred([this] {
        if (settings_menu_) CloseSettingsMenu();
      });
    };
    host.quit = [this] {
      app_context().CallInUIThreadDeferred([this] {
        if (window()) window()->RequestClose();
      });
    };
    host.font = menu_font_;
    host.bold = menu_bold_;
    settings_menu_ = std::make_unique<tdu2::SettingsMenu>(imgui_drawer(), std::move(host));
    AcquireGuestInputCapture();
  }
  void CloseSettingsMenu() {
    settings_menu_.reset();
    ReleaseGuestInputCapture();
  }

  uint32_t login_state_seen_ = 0xFFFFFFFFu;
  std::filesystem::path menu_config_path_;
  ImFont* menu_font_ = nullptr;
  ImFont* menu_bold_ = nullptr;
  std::unique_ptr<tdu2::SettingsMenu> settings_menu_;

 public:

  // Override virtual hooks for customization:
  // void OnPostInitLogging() override {}
  // void OnLoadXexImage(std::string& xex_image) override {}
  // void OnPostLoadXexImage() override {}
  // std::unique_ptr<rex::ui::ImGuiDialog> CreateAchievementsOverlay() override;
  // std::unique_ptr<rex::ui::AchievementNotificationDialog>
  // CreateAchievementNotificationDialog() override;
  // void OnShutdown() override {}
  // void OnConfigurePaths(rex::PathConfig& paths) override {}
};
