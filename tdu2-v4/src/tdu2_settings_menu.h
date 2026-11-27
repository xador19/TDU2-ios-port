// The in-game settings menu (F1, or Back+Start on a controller): Display, Graphics and System
// pages over the SDK's settings (cvars). Changes that apply live are set at once; the rest are
// saved for the next start and carry a RESTART badge. Every change is saved to tdu2.toml at
// once, and only the menu's own keys are written (launch options never end up in the file).

#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <rex/ui/imgui_dialog.h>

struct ImFont;
struct ImFontAtlas;

namespace tdu2 {

// What the menu reaches outside the settings.
struct SettingsHost {
  std::filesystem::path config_path;  // tdu2.toml next to the exe
  std::filesystem::path save_folder;  // the user data root
  std::function<bool()> is_fullscreen;
  std::function<void(bool)> set_fullscreen;
  std::function<void()> close;  // removes the menu (after this frame)
  std::function<void()> quit;
  ImFont* font = nullptr;  // null: ImGui's default font
  ImFont* bold = nullptr;
};

class SettingsMenu : public rex::ui::ImGuiDialog {
 public:
  SettingsMenu(rex::ui::ImGuiDrawer* drawer, SettingsHost host);
  ~SettingsMenu() override;
  // Shows page `page` (0 Display, 1 Graphics, 2 System), for tests.
  void ShowPage(size_t page);
  // Queues inputs for tests, one a frame: up, down, left, right, enter, next, prev.
  void Simulate(const std::string& keys);

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  struct Choice {
    std::string label;
    std::string value;
  };
  enum class Kind { kSetting, kPreset, kFullscreen, kAction };
  struct Row {
    Kind kind = Kind::kSetting;
    std::string label;
    std::string flag;
    std::vector<Choice> choices;
    std::string help;
    bool restart = false;     // takes effect at the next start
    std::string recommended;  // what Reset puts back
    std::function<bool()> visible;
    std::function<void()> action;
  };
  struct Page {
    std::string name;
    std::vector<Row> rows;
  };
  struct Preset {
    std::string label;
    std::vector<std::pair<std::string, std::string>> values;
  };

  void BuildPages();
  std::vector<Row*> VisibleRows();
  std::string Current(const std::string& flag) const;
  int ChoiceIndex(const Row& row) const;
  std::string ValueLabel(const Row& row) const;
  bool Pending(const Row& row) const;
  void Step(Row& row, int direction);
  void Set(const std::string& flag, const std::string& value, bool restart);
  void ResetAll();
  void Save();
  void Input(ImGuiIO& io, int& move, int& change, int& page, bool& activate, bool& close);

  SettingsHost host_;
  std::vector<Page> pages_;
  std::vector<Preset> presets_;
  size_t page_ = 0;
  size_t row_ = 0;
  // Values chosen for restart settings, applied at the next start.
  std::map<std::string, std::string> pending_;
  // Live settings that rebuild the renderer (the render resolution): applied once the value
  // has stayed for a moment, so stepping through choices rebuilds once.
  std::map<std::string, std::string> settling_;
  float settle_timer_ = 0.0f;
  void ApplySettled();
  // Keys the menu has written this session (plus those already in the file get rewritten).
  std::map<std::string, bool> touched_;
  // Controller: buttons seen last frame (held buttons at opening never count as presses) and
  // the repeat timer of a held direction.
  uint16_t pad_buttons_ = 0xFFFF;
  int pad_direction_ = 0;
  float pad_repeat_ = 0.0f;
  bool scroll_to_row_ = true;
  std::vector<std::string> simulated_;
};

// The menu's fonts (Segoe UI on Windows), added to the overlay's atlas; null where missing.
void AddSettingsMenuFonts(ImFontAtlas* atlas, ImFont** font, ImFont** bold);

}  // namespace tdu2
