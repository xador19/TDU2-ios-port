#pragma once

// iOS: the launch options of scripts/play_v4.ps1 as defaults, every folder in the app's
// Documents (tdu2_ios.cpp), and the game kept in landscape (tdu2_ios_screen.mm).

#include <filesystem>
#include <functional>

namespace tdu2::ios {

// The app's Documents folder, which the Files app and Finder's device view show.
std::filesystem::path DocumentsFolder();

// Sets the launch options and folders the Windows scripts pass, unless Documents/env.txt sets
// them. Call before the app reads its paths (Tdu2App::Create).
void ApplyDefaults();

// The screen's long side over its short side (an iPhone Duo's inner screen: 1.42; a 16:9
// picture: 1.78).
double ScreenAspect();

// The on-screen touch controls (tdu2_ios_touch.mm) over the game's view; `on_menu` is its MENU
// button. mode: 0 none, 1 always, 2 hidden while a game controller is connected. UI thread
// only, once the window exists.
void InstallTouchControls(int mode, std::function<void()> on_menu,
                          std::function<void(const char*)> log);

// Tells SDL the game is landscape only, before its window exists.
void SetLandscapeHint();

// Asks iOS for landscape, at the start and again whenever it has turned the view portrait.
// UI thread only.
void KeepLandscape();

}  // namespace tdu2::ios
