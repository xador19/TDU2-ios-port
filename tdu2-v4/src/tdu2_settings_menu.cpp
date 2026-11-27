// The in-game settings menu; see tdu2_settings_menu.h.

#include "tdu2_settings_menu.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/input/input.h>
#include <rex/input/input_system.h>
#include <rex/logging/macros.h>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#endif

namespace tdu2 {

namespace {

void OpenFolder(const std::filesystem::path& folder) {
#if defined(_WIN32)
  ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
  (void)folder;
#endif
}

// Whole-string number, so "2" and "2.000000" compare equal.
std::optional<double> Number(const std::string& text) {
  if (text.empty()) return std::nullopt;
  char* end = nullptr;
  const double value = std::strtod(text.c_str(), &end);
  if (end != text.c_str() + text.size()) return std::nullopt;
  return value;
}

bool SameValue(const std::string& a, const std::string& b) {
  const auto x = Number(a), y = Number(b);
  if (x && y) return std::abs(*x - *y) < 1e-6;
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char p, char q) {
           return std::tolower(static_cast<unsigned char>(p)) ==
                  std::tolower(static_cast<unsigned char>(q));
         });
}

ImU32 Color(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }

const ImU32 kAccent = Color(240, 120, 40);
const ImU32 kText = Color(236, 238, 242);
const ImU32 kDim = Color(150, 156, 168);
const ImU32 kPanel = Color(18, 20, 26, 236);
const ImU32 kRowSelected = Color(240, 120, 40, 60);
const ImU32 kRowHover = Color(255, 255, 255, 14);

}  // namespace

void AddSettingsMenuFonts(ImFontAtlas* atlas, ImFont** font, ImFont** bold) {
  *font = *bold = nullptr;
#if defined(_WIN32)
  const char* regular = "C:\\Windows\\Fonts\\segoeui.ttf";
  const char* semibold = "C:\\Windows\\Fonts\\seguisb.ttf";
  std::error_code ec;
  if (std::filesystem::exists(regular, ec)) *font = atlas->AddFontFromFileTTF(regular, 24.0f);
  if (std::filesystem::exists(semibold, ec)) *bold = atlas->AddFontFromFileTTF(semibold, 24.0f);
#else
  (void)atlas;
#endif
  if (!*bold) *bold = *font;
}

SettingsMenu::SettingsMenu(rex::ui::ImGuiDrawer* drawer, SettingsHost host)
    : ImGuiDialog(drawer), host_(std::move(host)) {
  BuildPages();
}

SettingsMenu::~SettingsMenu() { ApplySettled(); }

void SettingsMenu::ApplySettled() {
  for (const auto& [flag, value] : settling_) {
    if (!rex::cvar::SetFlagByName(flag, value)) {
      REXLOG_WARN("Settings menu: {} = {} was not accepted", flag, value);
    }
  }
  settling_.clear();
}

void SettingsMenu::ShowPage(size_t page) {
  page_ = std::min(page, pages_.size() - 1);
  row_ = 0;
  scroll_to_row_ = true;
}

void SettingsMenu::Simulate(const std::string& keys) {
  size_t begin = 0;
  while (begin <= keys.size()) {
    size_t end = keys.find(',', begin);
    if (end == std::string::npos) end = keys.size();
    if (end > begin) simulated_.push_back(keys.substr(begin, end - begin));
    begin = end + 1;
  }
  std::reverse(simulated_.begin(), simulated_.end());
}

void SettingsMenu::BuildPages() {
  const auto hdr_on = [this] { return SameValue(Current("present_hdr"), "true"); };

  // Whole setups at once; any other combination shows CUSTOM.
  presets_ = {
      {"PERFORMANCE",
       {{"resolution_scale", "2"}, {"present_effect", "fsr"}, {"anisotropic_override", "3"},
        {"native_v2_reflection_faces", "1"}}},
      {"QUALITY",
       {{"resolution_scale", "3"}, {"present_effect", "bilinear"}, {"anisotropic_override", "3"},
        {"native_v2_reflection_faces", "2"}}},
      {"ULTRA",
       {{"resolution_scale", "3"}, {"present_effect", "bilinear"}, {"anisotropic_override", "5"},
        {"native_v2_reflection_faces", "6"}}},
      // The iPhone Duo target (2 fast cores): 720p upscaled, 60 fps, the game's object distance
      // and car shadow. On 2 desktop cores (--host_cpu_simulation=0,2) it holds 60 with ~1.5x to
      // spare (docs/NEW_BACKEND.md "Phone-like CPU test").
      {"PHONE",
       {{"resolution_scale", "1"}, {"present_effect", "fsr"}, {"anisotropic_override", "3"},
        {"native_v2_reflection_faces", "2"}, {"tdu2_quality_object_distance", "1"},
        {"tdu2_car_shadow_resolution", "0"}, {"pinyon_shift_fh1_render_fps_limit", "60"}}},
  };

  Page display{"DISPLAY"};
  display.rows.push_back({Kind::kFullscreen, "DISPLAY MODE", "fullscreen",
                          {{"FULLSCREEN", "true"}, {"WINDOWED", "false"}},
                          "Borderless fullscreen on the game's monitor, or a window.", false,
                          "true"});
  display.rows.push_back(
      {Kind::kSetting, "FRAME RATE LIMIT", "pinyon_shift_fh1_render_fps_limit",
       {{"40", "40"}, {"60", "60"}, {"120", "120"}, {"144", "144"}, {"165", "165"}, {"240", "240"}},
       "The rate the game runs and renders at. Above 120 is experimental: the game's speed "
       "there has not been checked on every activity yet.",
       false, "120"});
  display.rows.push_back(
      {Kind::kSetting, "HDR", "present_hdr", {{"OFF", "false"}, {"ON", "true"}},
       "HDR output, for a display with Windows HDR turned on. The picture keeps the game's "
       "look; set its white with HDR BRIGHTNESS.",
       false, "false"});
  display.rows.push_back(
      {Kind::kSetting, "HDR BRIGHTNESS", "present_hdr_paper_white_nits",
       {{"100 NITS", "100"}, {"150 NITS", "150"}, {"200 NITS", "200"}, {"250 NITS", "250"},
        {"300 NITS", "300"}, {"400 NITS", "400"}},
       "How bright the game's white is on an HDR display.", false, "200", hdr_on});
  display.rows.push_back(
      {Kind::kSetting, "HDR PEAK", "present_hdr_peak_nits",
       {{"400 NITS", "400"}, {"600 NITS", "600"}, {"800 NITS", "800"}, {"1000 NITS", "1000"},
        {"1500 NITS", "1500"}, {"2000 NITS", "2000"}},
       "Your display's peak brightness.", false, "1000", hdr_on});
  display.rows.push_back(
      {Kind::kSetting, "OUTPUT SCALING", "present_effect",
       {{"BILINEAR", "bilinear"}, {"AMD CAS", "cas"}, {"AMD FSR 1", "fsr"}},
       "How the rendered image is scaled to the screen. Matters when the render resolution is "
       "below the display's: FSR 1 upscales sharply, CAS sharpens.",
       false, "bilinear"});
  display.rows.push_back(
      {Kind::kSetting, "SHARPNESS", "present_fsr_sharpness_reduction",
       {{"SOFT", "1.0"}, {"MEDIUM", "0.5"}, {"DEFAULT", "0.2"}, {"SHARP", "0"}},
       "FSR 1's sharpening.", false, "0.2",
       [this] { return SameValue(Current("present_effect"), "fsr"); }});
  display.rows.push_back(
      {Kind::kSetting, "SHARPNESS", "present_cas_additional_sharpness",
       {{"DEFAULT", "0"}, {"MEDIUM", "0.5"}, {"SHARP", "1"}},
       "CAS's sharpening.", false, "0",
       [this] { return SameValue(Current("present_effect"), "cas"); }});
  pages_.push_back(std::move(display));

  Page graphics{"GRAPHICS"};
  {
    Row preset{Kind::kPreset, "PRESET"};
    for (const Preset& p : presets_) preset.choices.push_back({p.label, p.label});
    preset.help =
        "Sets the settings below at once. PERFORMANCE renders at 1440p and upscales with "
        "FSR 1; ULTRA updates the car reflections every frame; PHONE renders at 720p, upscales "
        "with FSR 1 and runs at 60 with the game's draw distance and car shadow.";
    graphics.rows.push_back(std::move(preset));
  }
  graphics.rows.push_back(
      {Kind::kSetting, "RENDER RESOLUTION", "resolution_scale",
       {{"720P (CONSOLE)", "1"}, {"1440P", "2"}, {"4K", "3"}},
       "The resolution the game renders at. Switches after a short pause.", false, "3"});
  graphics.rows.push_back(
      {Kind::kSetting, "TEXTURE FILTERING", "anisotropic_override",
       {{"GAME", "-1"}, {"2X", "2"}, {"4X", "3"}, {"8X", "4"}, {"16X", "5"}},
       "Anisotropic filtering: keeps the road and other surfaces at shallow angles sharp. GAME "
       "keeps the console's filtering.",
       false, "3"});
  graphics.rows.push_back(
      {Kind::kSetting, "CAR REFLECTIONS", "native_v2_reflection_faces",
       {{"LOW", "1"}, {"MEDIUM", "2"}, {"HIGH", "3"}, {"FULL", "6"}},
       "How much of the reflection map updates each frame. FULL redraws it every frame like "
       "the console; lower settings update it in turns and are faster.",
       false, "2"});
  graphics.rows.push_back(
      {Kind::kSetting, "OBJECT DISTANCE", "tdu2_quality_object_distance",
       {{"GAME", "1"}, {"X1.5", "1.5"}, {"X2", "2"}, {"X4", "4"}, {"X10", "10"}, {"X100", "100"}},
       "How far poles, lights, buildings, trees and other map objects are drawn. Applies at "
       "once. Higher settings cost frame rate.",
       false, "2"});
  graphics.rows.push_back(
      {Kind::kSetting, "CAR SHADOW", "tdu2_car_shadow_resolution",
       {{"GAME", "0"}, {"HIGH", "1024"}},
       "Detail of your car's own shadow. HIGH draws it at 1024 instead of the console's 768, "
       "for sharper edges. Applies after a restart.",
       true, "1024"});
  graphics.rows.push_back(
      {Kind::kSetting, "SHADOWS", "tdu2_quality_no_shadows", {{"ON", "false"}, {"OFF", "true"}},
       "The sun's shadows, your car's included. OFF skips drawing the shadow maps and is "
       "faster. Applies at once.",
       false, "false"});
  graphics.rows.push_back(
      {Kind::kSetting, "GRASS", "tdu2_quality_no_grass", {{"ON", "false"}, {"OFF", "true"}},
       "The tufts of grass along the roads. OFF is faster. Applies at once.",
       false, "false"});
  pages_.push_back(std::move(graphics));

  Page game{"GAME"};
  game.rows.push_back(
      {Kind::kSetting, "CASINO", "tdu2_casino", {{"ON", "true"}, {"OFF", "false"}},
       "The Casino island offline: the game signs in to a server built into it, so the casino "
       "opens and its slot machines play and pay. OFF plays fully offline, as the console without "
       "a connection.",
       true, "true"});
  game.rows.push_back(
      {Kind::kSetting, "CONTROLLERS", "tdu2_controllers",
       {{"ANY CONTROLLER", "any"}, {"ONE PER PLAYER", "per_player"}},
       "ANY CONTROLLER: every connected controller plays as you. ONE PER PLAYER: the first "
       "controller connected is you and the next ones are other players, as on the console (a "
       "second controller then asks to sign in).",
       false, "any"});
  pages_.push_back(std::move(game));

  Page system{"SYSTEM"};
  system.rows.push_back({Kind::kAction, "OPEN SAVE FOLDER", "", {},
                         "Opens the folder with your save and profile in Explorer.", false, "",
                         nullptr, [this] { OpenFolder(host_.save_folder); }});
  system.rows.push_back({Kind::kAction, "RESET ALL SETTINGS", "", {},
                         "Puts every setting in this menu back to its recommended value.", false,
                         "", nullptr, [this] { ResetAll(); }});
  system.rows.push_back({Kind::kAction, "QUIT GAME", "", {},
                         "Closes the game. Progress is kept by the game's own saves.", false, "",
                         nullptr, [this] {
                           if (host_.quit) host_.quit();
                         }});
  pages_.push_back(std::move(system));
}

std::vector<SettingsMenu::Row*> SettingsMenu::VisibleRows() {
  std::vector<Row*> rows;
  for (Row& row : pages_[page_].rows) {
    if (!row.visible || row.visible()) rows.push_back(&row);
  }
  return rows;
}

std::string SettingsMenu::Current(const std::string& flag) const {
  if (auto it = pending_.find(flag); it != pending_.end()) return it->second;
  if (auto it = settling_.find(flag); it != settling_.end()) return it->second;
  if (flag == "fullscreen" && host_.is_fullscreen) return host_.is_fullscreen() ? "true" : "false";
  return rex::cvar::GetFlagByName(flag);
}

int SettingsMenu::ChoiceIndex(const Row& row) const {
  if (row.kind == Kind::kPreset) {
    for (size_t i = 0; i < presets_.size(); ++i) {
      bool all = true;
      for (const auto& [flag, value] : presets_[i].values) all &= SameValue(Current(flag), value);
      if (all) return int(i);
    }
    return -1;
  }
  const std::string value = Current(row.flag);
  for (size_t i = 0; i < row.choices.size(); ++i) {
    if (SameValue(value, row.choices[i].value)) return int(i);
  }
  return -1;
}

std::string SettingsMenu::ValueLabel(const Row& row) const {
  const int index = ChoiceIndex(row);
  if (index >= 0) return row.choices[size_t(index)].label;
  if (row.kind == Kind::kPreset) return "CUSTOM";
  return "CUSTOM (" + Current(row.flag) + ")";
}

bool SettingsMenu::Pending(const Row& row) const {
  if (row.kind == Kind::kPreset) {
    for (const Preset& preset : presets_) {
      for (const auto& [flag, value] : preset.values) {
        if (pending_.count(flag)) return true;
      }
    }
    return false;
  }
  return pending_.count(row.flag) != 0;
}

void SettingsMenu::Set(const std::string& flag, const std::string& value, bool restart) {
  touched_[flag] = true;
  if (flag == "fullscreen") {
    if (host_.set_fullscreen) host_.set_fullscreen(value == "true");
    rex::cvar::SetFlagByName(flag, value);
    return;
  }
  if (restart) {
    // The live value stays what the game started with; the file gets the new one.
    if (SameValue(rex::cvar::GetFlagByName(flag), value)) {
      pending_.erase(flag);
    } else {
      pending_[flag] = value;
    }
    return;
  }
  if (flag == "resolution_scale") {
    settling_[flag] = value;
    settle_timer_ = 0.6f;
    return;
  }
  if (!rex::cvar::SetFlagByName(flag, value)) {
    REXLOG_WARN("Settings menu: {} = {} was not accepted", flag, value);
  }
}

void SettingsMenu::Step(Row& row, int direction) {
  if (row.kind == Kind::kAction) {
    if (row.action) row.action();
    return;
  }
  const int count = int(row.choices.size());
  if (!count) return;
  int index = ChoiceIndex(row);
  index = index < 0 ? (direction > 0 ? 0 : count - 1) : (index + direction + count) % count;
  if (row.kind == Kind::kPreset) {
    for (const auto& [flag, value] : presets_[size_t(index)].values) {
      // Each preset value is set as its own row would set it.
      bool restart = false;
      for (const Page& page : pages_) {
        for (const Row& other : page.rows) {
          if (other.flag == flag) restart = other.restart;
        }
      }
      Set(flag, value, restart);
    }
  } else {
    Set(row.flag, row.choices[size_t(index)].value, row.restart);
  }
  Save();
}

void SettingsMenu::ResetAll() {
  for (const Page& page : pages_) {
    for (const Row& row : page.rows) {
      if (row.kind == Kind::kSetting || row.kind == Kind::kFullscreen) {
        Set(row.flag, row.recommended, row.restart);
      }
    }
  }
  Save();
}

// Rewrites the menu's keys in tdu2.toml (top-level `key = value` lines), adds the touched ones
// it lacks before the first table, and keeps every other line as it was.
void SettingsMenu::Save() {
  if (host_.config_path.empty()) return;
  std::string text;
  {
    std::ifstream input(host_.config_path, std::ios::binary);
    if (input) text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }
  const std::string newline = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
  std::map<std::string, std::string> values;
  for (const Page& page : pages_) {
    for (const Row& row : page.rows) {
      if (row.flag.empty()) continue;
      std::string value = Current(row.flag);
      const rex::cvar::FlagEntry* info = rex::cvar::GetFlagInfo(row.flag);
      if (info && info->type == rex::cvar::FlagType::String) value = "\"" + value + "\"";
      values[row.flag] = value;
    }
  }
  std::string result;
  std::map<std::string, bool> written;
  bool top_level = true, appended = false;
  const auto append_touched = [&] {
    for (const auto& [key, value] : values) {
      if (touched_.count(key) && !written[key]) {
        result += key + " = " + value + newline;
        written[key] = true;
      }
    }
    appended = true;
  };
  size_t begin = 0;
  while (begin < text.size()) {
    size_t end = text.find('\n', begin);
    end = end == std::string::npos ? text.size() : end + 1;
    const std::string line = text.substr(begin, end - begin);
    begin = end;
    const size_t at = line.find_first_not_of(" \t");
    if (at != std::string::npos && line[at] == '[' && top_level) {
      top_level = false;
      append_touched();
    }
    if (top_level && at != std::string::npos) {
      size_t key_end = at;
      while (key_end < line.size() &&
             (std::isalnum(static_cast<unsigned char>(line[key_end])) || line[key_end] == '_')) {
        ++key_end;
      }
      const std::string key = line.substr(at, key_end - at);
      const size_t equals = line.find_first_not_of(" \t", key_end);
      if (auto it = values.find(key); it != values.end() && equals != std::string::npos &&
                                      line[equals] == '=') {
        if (!written[key]) result += key + " = " + it->second + newline;
        written[key] = true;
        continue;
      }
    }
    result += line;
  }
  if (!appended) {
    if (!result.empty() && result.back() != '\n') result += newline;
    append_touched();
  }
  if (result == text) return;
  std::filesystem::path temporary = host_.config_path;
  temporary += ".tmp";
  {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output || !output.write(result.data(), std::streamsize(result.size())) || !output.flush()) {
      REXLOG_ERROR("Settings menu: could not write {}", temporary.string());
      return;
    }
  }
  std::error_code ec;
  std::filesystem::rename(temporary, host_.config_path, ec);
  if (ec) REXLOG_ERROR("Settings menu: could not save {}: {}", host_.config_path.string(), ec.message());
}

// Keyboard (arrows, Enter/Space, Q/E or Tab, Escape) and the first controller (D-pad or left
// stick with repeat, A, LB/RB, B/Start/Back).
void SettingsMenu::Input(ImGuiIO& io, int& move, int& change, int& page, bool& activate,
                         bool& close) {
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) move = -1;
  if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) move = 1;
  if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) change = -1;
  if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) change = 1;
  if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false) ||
      ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
    activate = true;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Q, false)) page = -1;
  if (ImGui::IsKeyPressed(ImGuiKey_E, false) || ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
    page = io.KeyShift ? -1 : 1;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) close = true;

  auto* input = rex::input::InputSystem::Live();
  rex::input::X_INPUT_STATE state = {};
  if (!input || input->GetHostPadState(0, &state) != 0) {
    pad_direction_ = 0;
    return;
  }
  const uint16_t buttons = uint16_t(state.gamepad.buttons);
  if (pad_buttons_ == 0xFFFF) pad_buttons_ = buttons;  // held at opening
  const uint16_t pressed = uint16_t(buttons & ~pad_buttons_);
  pad_buttons_ = buttons;
  using namespace rex::input;
  if (pressed & X_INPUT_GAMEPAD_A) activate = true;
  if (pressed & (X_INPUT_GAMEPAD_B | X_INPUT_GAMEPAD_START | X_INPUT_GAMEPAD_BACK)) close = true;
  if (pressed & X_INPUT_GAMEPAD_LEFT_SHOULDER) page = -1;
  if (pressed & X_INPUT_GAMEPAD_RIGHT_SHOULDER) page = 1;

  constexpr int kStick = 16000;
  const int lx = int16_t(state.gamepad.thumb_lx), ly = int16_t(state.gamepad.thumb_ly);
  int direction = 0;  // 1 up, 2 down, 3 left, 4 right
  if ((buttons & X_INPUT_GAMEPAD_DPAD_UP) || ly > kStick) {
    direction = 1;
  } else if ((buttons & X_INPUT_GAMEPAD_DPAD_DOWN) || ly < -kStick) {
    direction = 2;
  } else if ((buttons & X_INPUT_GAMEPAD_DPAD_LEFT) || lx < -kStick) {
    direction = 3;
  } else if ((buttons & X_INPUT_GAMEPAD_DPAD_RIGHT) || lx > kStick) {
    direction = 4;
  }
  bool fire = false;
  if (direction != pad_direction_) {
    fire = direction != 0;
    pad_repeat_ = 0.35f;
  } else if (direction) {
    pad_repeat_ -= io.DeltaTime;
    if (pad_repeat_ <= 0.0f) {
      fire = true;
      pad_repeat_ = 0.09f;
    }
  }
  pad_direction_ = direction;
  if (fire) {
    if (direction == 1) move = -1;
    if (direction == 2) move = 1;
    if (direction == 3) change = -1;
    if (direction == 4) change = 1;
  }
}

void SettingsMenu::OnDraw(ImGuiIO& io) {
  if (!settling_.empty() && (settle_timer_ -= io.DeltaTime) <= 0.0f) ApplySettled();
  int move = 0, change = 0, page = 0;
  bool activate = false, close = false;
  Input(io, move, change, page, activate, close);
  if (!simulated_.empty()) {
    std::string key = simulated_.back();
    simulated_.pop_back();
    // waitN: N frames without input.
    if (key.starts_with("wait") && key.size() > 4) {
      const int frames = std::atoi(key.c_str() + 4);
      if (frames > 1) simulated_.push_back("wait" + std::to_string(frames - 1));
      key.clear();
    } else {
      REXLOG_INFO("Settings menu test: {}", key);
    }
    if (key == "up") move = -1;
    if (key == "down") move = 1;
    if (key == "left") change = -1;
    if (key == "right") change = 1;
    if (key == "enter") activate = true;
    if (key == "next") page = 1;
    if (key == "prev") page = -1;
  }
  if (close) {
    if (host_.close) host_.close();
    return;
  }
  if (page) {
    page_ = (page_ + pages_.size() + size_t(page + int(pages_.size()))) % pages_.size();
    row_ = 0;
    scroll_to_row_ = true;
  }
  std::vector<Row*> rows = VisibleRows();
  if (rows.empty()) return;
  row_ = std::min(row_, rows.size() - 1);
  if (move) {
    row_ = (row_ + rows.size() + size_t(move + int(rows.size()))) % rows.size();
    scroll_to_row_ = true;
  }
  if (change) Step(*rows[row_], change);
  if (activate) Step(*rows[row_], 1);
  rows = VisibleRows();  // a change can show or hide rows
  row_ = std::min(row_, rows.size() - 1);

  // Sizes follow the window's height (1080 logical pixels = 1).
  const ImVec2 display = io.DisplaySize;
  const float s = std::max(display.y / 1080.0f, 0.5f);
  const float text_size = 26.0f * s, title_size = 46.0f * s, tab_size = 28.0f * s,
              help_size = 22.0f * s;
  const float row_h = text_size + 26.0f * s;
  size_t most_rows = 0;
  for (const Page& p : pages_) most_rows = std::max(most_rows, p.rows.size());
  const float panel_w = std::min(display.x - 32.0f * s, 1180.0f * s);
  const float panel_h = std::min(display.y - 32.0f * s,
                                 260.0f * s + float(most_rows) * row_h + help_size * 4.0f + 56.0f * s);
  const ImVec2 panel_min((display.x - panel_w) * 0.5f, (display.y - panel_h) * 0.5f);
  const ImVec2 panel_max(panel_min.x + panel_w, panel_min.y + panel_h);
  const float pad = 40.0f * s;

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(display);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 150));
  ImGui::Begin("##tdu2_settings", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                   ImGuiWindowFlags_NoNav);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  ImFont* font = host_.font ? host_.font : ImGui::GetFont();
  ImFont* bold = host_.bold ? host_.bold : font;
  draw->AddRectFilled(panel_min, panel_max, kPanel, 14.0f * s);
  draw->AddRectFilled(panel_min, ImVec2(panel_max.x, panel_min.y + 6.0f * s), kAccent, 14.0f * s,
                      ImDrawFlags_RoundCornersTop);

  // Title and page tabs.
  float y = panel_min.y + pad * 0.8f;
  draw->AddText(bold, title_size, ImVec2(panel_min.x + pad, y), kText, "SETTINGS");
  y += title_size + 18.0f * s;
  float x = panel_min.x + pad;
  ImGui::PushFont(bold, tab_size);
  for (size_t i = 0; i < pages_.size(); ++i) {
    const ImVec2 size = ImGui::CalcTextSize(pages_[i].name.c_str());
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (ImGui::InvisibleButton(("##tab" + std::to_string(i)).c_str(),
                               ImVec2(size.x, size.y + 10.0f * s)) &&
        page_ != i) {
      page_ = i;
      row_ = 0;
      scroll_to_row_ = true;
    }
    const bool active = i == page_;
    draw->AddText(ImVec2(x, y), active ? kText : kDim, pages_[i].name.c_str());
    if (active) {
      draw->AddRectFilled(ImVec2(x, y + size.y + 4.0f * s), ImVec2(x + size.x, y + size.y + 8.0f * s),
                          kAccent);
    }
    x += size.x + 44.0f * s;
  }
  ImGui::PopFont();
  draw->AddText(font, help_size, ImVec2(x + 8.0f * s, y + 4.0f * s), kDim, "LB / RB");
  y += tab_size + 30.0f * s;

  // Rows, in a scrolling area above the help text and the button hints.
  const float footer_h = help_size * 4.0f + 56.0f * s;
  const ImVec2 list_min(panel_min.x + pad * 0.5f, y);
  const ImVec2 list_size(panel_w - pad, panel_max.y - footer_h - y);
  rows = VisibleRows();
  if (rows.empty()) {
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    return;
  }
  ImGui::SetCursorScreenPos(list_min);
  ImGui::BeginChild("##rows", list_size, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
  ImDrawList* list_draw = ImGui::GetWindowDrawList();
  const float value_w = 360.0f * s;
  for (size_t i = 0; i < rows.size(); ++i) {
    Row& row = *rows[i];
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = list_size.x;
    ImGui::PushID(int(i));
    ImGui::InvisibleButton("##row", ImVec2(w, row_h));
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) {
      row_ = i;
      const float mouse_x = ImGui::GetMousePos().x;
      if (row.kind == Kind::kAction) {
        Step(row, 1);
      } else if (mouse_x > p.x + w - value_w) {
        Step(row, mouse_x < p.x + w - value_w * 0.5f ? -1 : 1);
      }
    }
    ImGui::PopID();
    const bool selected = i == row_;
    if (selected && scroll_to_row_) {
      ImGui::SetScrollHereY(0.5f);
      scroll_to_row_ = false;
    }
    if (selected || hovered) {
      list_draw->AddRectFilled(p, ImVec2(p.x + w, p.y + row_h), selected ? kRowSelected : kRowHover,
                               8.0f * s);
    }
    if (selected) {
      list_draw->AddRectFilled(p, ImVec2(p.x + 5.0f * s, p.y + row_h), kAccent, 8.0f * s,
                               ImDrawFlags_RoundCornersLeft);
    }
    const float text_y = p.y + (row_h - text_size) * 0.5f;
    list_draw->AddText(selected ? bold : font, text_size, ImVec2(p.x + 22.0f * s, text_y),
                       selected ? kText : Color(205, 208, 215), row.label.c_str());
    if (Pending(row)) {
      const ImVec2 label = font->CalcTextSizeA(text_size, FLT_MAX, 0.0f, row.label.c_str());
      const float bx = p.x + 22.0f * s + label.x + 18.0f * s;
      const float badge = help_size * 0.8f;
      const ImVec2 bsize = bold->CalcTextSizeA(badge, FLT_MAX, 0.0f, "RESTART");
      list_draw->AddRectFilled(ImVec2(bx, p.y + (row_h - badge) * 0.5f - 4.0f * s),
                               ImVec2(bx + bsize.x + 16.0f * s, p.y + (row_h + badge) * 0.5f + 4.0f * s),
                               kAccent, 6.0f * s);
      list_draw->AddText(bold, badge, ImVec2(bx + 8.0f * s, p.y + (row_h - badge) * 0.5f),
                         Color(20, 20, 24), "RESTART");
    }
    if (row.kind != Kind::kAction) {
      const std::string value = ValueLabel(row);
      const ImVec2 vsize = bold->CalcTextSizeA(text_size, FLT_MAX, 0.0f, value.c_str());
      const float right = p.x + w - 22.0f * s;
      const float center = right - value_w * 0.5f;
      list_draw->AddText(bold, text_size, ImVec2(center - vsize.x * 0.5f, text_y),
                         selected ? kText : Color(205, 208, 215), value.c_str());
      const ImU32 arrow = selected ? kAccent : Color(110, 114, 124);
      list_draw->AddText(bold, text_size, ImVec2(right - value_w, text_y), arrow, "<");
      const float gt = bold->CalcTextSizeA(text_size, FLT_MAX, 0.0f, ">").x;
      list_draw->AddText(bold, text_size, ImVec2(right - gt, text_y), arrow, ">");
    }
  }
  ImGui::EndChild();

  // The selected row's explanation and the controls.
  const Row& current = *rows[row_];
  std::string help = current.help;
  if (!current.flag.empty() &&
      rex::cvar::GetFlagSource(current.flag) == rex::cvar::Source::kCommandLine) {
    help += " (Set by a launch option, which wins over this menu at the next start.)";
  }
  const float help_y = panel_max.y - footer_h + 14.0f * s;
  draw->AddLine(ImVec2(panel_min.x + pad, help_y - 8.0f * s),
                ImVec2(panel_max.x - pad, help_y - 8.0f * s), Color(255, 255, 255, 30),
                1.0f * s);
  draw->AddText(font, help_size, ImVec2(panel_min.x + pad, help_y + 6.0f * s), Color(190, 194, 204),
                help.c_str(), nullptr, panel_w - 2.0f * pad);
  if (!pending_.empty()) {
    draw->AddText(bold, help_size, ImVec2(panel_min.x + pad, panel_max.y - 44.0f * s), kAccent,
                  "RESTART THE GAME TO APPLY");
  }
  const char* hints =
      current.kind == Kind::kAction ? "A / ENTER  SELECT      B / ESC  CLOSE"
                                    : "< >  CHANGE      LB RB / Q E  PAGE      B / ESC  CLOSE";
  const ImVec2 hsize = font->CalcTextSizeA(help_size, FLT_MAX, 0.0f, hints);
  draw->AddText(font, help_size, ImVec2(panel_max.x - pad - hsize.x, panel_max.y - 44.0f * s), kDim,
                hints);
  ImGui::End();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar(2);
}

}  // namespace tdu2
