// tdu2 - auto-advance pad for unattended test runs.
//
// With --tdu2_auto_advance=<seconds>, a synthetic pad (merged into guest user
// 0 with the real ones) taps A and Start in turn for that many seconds after
// launch: it skips the intro movies and confirms the title screen, the
// new-game prompt and the menus up to the opening party. After that it stays
// idle, so the real pad has the game to itself.

#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>

#include <rex/cvar.h>
#include <rex/input/input_driver.h>
#include <rex/input/input_system.h>

REXCVAR_DEFINE_INT32(tdu2_auto_advance, 0, "TDU2",
                     "Seconds after launch to keep tapping A and Start on a synthetic pad, "
                     "to reach the opening party without input (0: off)");
REXCVAR_DEFINE_INT32(tdu2_auto_advance_a_until, 0, "TDU2",
                     "After tdu2_auto_advance, keep tapping only A until this many seconds after "
                     "launch: dismisses the prompts after loading, without the pause menu Start "
                     "would open (0: off)");
REXCVAR_DEFINE_INT32(tdu2_auto_drive_from, 0, "TDU2",
                     "Tests: hold the throttle on the synthetic pad from this many seconds after "
                     "launch (0: off)");
REXCVAR_DEFINE_INT32(tdu2_auto_drive_steer, 0, "TDU2",
                     "Tests: the left stick's x while auto-driving, in percent (-100 left to "
                     "100 right)");
REXCVAR_DEFINE_INT32(tdu2_auto_drive_throttle, 100, "TDU2",
                     "Tests: the throttle while auto-driving, in percent");
REXCVAR_DEFINE_INT32(tdu2_auto_advance_period_ms, 1500, "TDU2",
                     "Milliseconds between the auto-advance pad's taps");

REXCVAR_DEFINE_STRING(tdu2_auto_taps, "", "TDU2",
                      "Tests: buttons the synthetic pad taps, as MASK@SECONDS pairs (hex XInput "
                      "button mask, seconds after launch; comma-separated), each held 250 ms: "
                      "0x200@60 taps RB at 60 s");

namespace tdu2 {

using rex::X_RESULT;
using rex::X_STATUS;

class AutoAdvanceDriver final : public rex::input::InputDriver {
 public:
  AutoAdvanceDriver() : InputDriver(nullptr, 2), start_(Clock::now()) {}

  X_STATUS Setup() override { return X_STATUS_SUCCESS; }

  void EnumerateDevices(std::vector<rex::input::DeviceInfo>& out) override {
    rex::input::DeviceInfo info;
    info.id = kDevice;
    info.name = "TDU2 auto-advance";
    info.synthetic = true;
    out.push_back(info);
  }

  X_RESULT GetDeviceState(rex::input::DeviceId id, rex::input::X_INPUT_STATE* out_state) override {
    if (id != kDevice) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out_state) {
      std::memset(out_state, 0, sizeof(*out_state));
      const uint16_t buttons = Buttons();
      out_state->packet_number = packet_ + buttons;
      out_state->gamepad.buttons = buttons;
      const int32_t drive_from = REXCVAR_GET(tdu2_auto_drive_from);
      if (drive_from > 0 && Clock::now() - start_ >= std::chrono::seconds(drive_from)) {
        const int32_t throttle = std::clamp(REXCVAR_GET(tdu2_auto_drive_throttle), 0, 100);
        const int32_t steer = std::clamp(REXCVAR_GET(tdu2_auto_drive_steer), -100, 100);
        out_state->gamepad.right_trigger = uint8_t(throttle * 255 / 100);
        out_state->gamepad.thumb_lx = int16_t(steer * 32767 / 100);
      }
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT GetDeviceCapabilities(rex::input::DeviceId id, uint32_t,
                                 rex::input::X_INPUT_CAPABILITIES* out_caps) override {
    if (id != kDevice) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out_caps) {
      std::memset(out_caps, 0, sizeof(*out_caps));
      out_caps->type = 0x01;      // XINPUT_DEVTYPE_GAMEPAD
      out_caps->sub_type = 0x01;  // XINPUT_DEVSUBTYPE_GAMEPAD
      out_caps->gamepad.buttons = 0xFFFF;
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT SetDeviceVibration(rex::input::DeviceId id, rex::input::X_INPUT_VIBRATION*) override {
    return id == kDevice ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // Menus that read keystrokes get the same taps as key down / key up pairs.
  X_RESULT GetDeviceKeystroke(rex::input::DeviceId id, uint32_t,
                              rex::input::X_INPUT_KEYSTROKE* out_keystroke) override {
    if (id != kDevice) return X_ERROR_DEVICE_NOT_CONNECTED;
    const uint16_t buttons = Buttons();
    if (buttons == reported_buttons_) return X_ERROR_EMPTY;
    const uint16_t changed = buttons ? buttons : reported_buttons_;
    if (out_keystroke) {
      std::memset(out_keystroke, 0, sizeof(*out_keystroke));
      out_keystroke->virtual_key =
          changed == rex::input::X_INPUT_GAMEPAD_A ? kVkPadA : kVkPadStart;
      out_keystroke->flags =
          buttons ? rex::input::X_INPUT_KEYSTROKE_KEYDOWN : rex::input::X_INPUT_KEYSTROKE_KEYUP;
    }
    reported_buttons_ = buttons;
    return X_ERROR_SUCCESS;
  }

 private:
  using Clock = std::chrono::steady_clock;
  static constexpr auto kDevice = static_cast<rex::input::DeviceId>(0x54445532);  // "TDU2"
  static constexpr uint16_t kVkPadA = 0x5800;
  static constexpr uint16_t kVkPadStart = 0x5814;
  static constexpr int64_t kHoldMs = 120;

  // Held for kHoldMs at the start of each period, alternating Start and A.
  uint16_t Buttons() { return uint16_t(AdvanceButtons() | TapButtons()); }

  // tdu2_auto_taps: the masks whose 250 ms window the clock is in.
  uint16_t TapButtons() {
    const std::string taps = REXCVAR_GET(tdu2_auto_taps);
    if (taps.empty()) return 0;
    const int64_t elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start_).count();
    uint16_t buttons = 0;
    for (const char* c = taps.c_str(); *c;) {
      char* end = nullptr;
      const unsigned long mask = std::strtoul(c, &end, 16);
      if (end == c || *end != '@') break;
      c = end + 1;
      const long seconds = std::strtol(c, &end, 10);
      if (end == c) break;
      if (elapsed_ms >= seconds * 1000 && elapsed_ms < seconds * 1000 + 250) buttons |= uint16_t(mask);
      c = *end ? end + 1 : end;
    }
    return buttons;
  }

  uint16_t AdvanceButtons() {
    const int32_t seconds = REXCVAR_GET(tdu2_auto_advance);
    if (seconds <= 0) return 0;
    const int64_t elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start_).count();
    const bool only_a = elapsed_ms >= int64_t(seconds) * 1000;
    if (only_a && elapsed_ms >= int64_t(REXCVAR_GET(tdu2_auto_advance_a_until)) * 1000) return 0;
    const int64_t period = std::max<int64_t>(REXCVAR_GET(tdu2_auto_advance_period_ms), 300);
    const int64_t tap = elapsed_ms / period;
    if (elapsed_ms % period >= kHoldMs) return 0;
    if (tap != last_tap_) {
      last_tap_ = tap;
      packet_ += 2;
    }
    return only_a || tap & 1 ? rex::input::X_INPUT_GAMEPAD_A : rex::input::X_INPUT_GAMEPAD_START;
  }

  Clock::time_point start_;
  int64_t last_tap_ = -1;
  uint32_t packet_ = 1;
  uint16_t reported_buttons_ = 0;
};

}  // namespace tdu2
