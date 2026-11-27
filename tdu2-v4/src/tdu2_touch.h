// tdu2 - on-screen touch controls: the pad they make.
//
// The iOS overlay (tdu2_ios_touch.mm) writes what the fingers hold into tdu2::touch::Pad(); the
// TouchDriver here reports it to the game as one more controller, merged into the player's like
// the other synthetic pads (Tdu2ControllerAssignment). The pad state has no dependencies, so the
// overlay builds on its own too (ios/touch_test).

#pragma once

#include <atomic>
#include <cstdint>

namespace tdu2::touch {

// XInput button bits.
inline constexpr uint16_t kDpadUp = 0x0001, kDpadDown = 0x0002, kDpadLeft = 0x0004,
                          kDpadRight = 0x0008, kStart = 0x0010, kBack = 0x0020,
                          kLeftThumb = 0x0040, kRightThumb = 0x0080, kLeftShoulder = 0x0100,
                          kRightShoulder = 0x0200, kA = 0x1000, kB = 0x2000, kX = 0x4000,
                          kY = 0x8000;

struct PadState {
  std::atomic<uint16_t> buttons{0};
  // Sticks: -32767..32767, up and right positive.
  std::atomic<int16_t> left_x{0}, left_y{0}, right_x{0}, right_y{0};
  std::atomic<uint8_t> left_trigger{0}, right_trigger{0};
  // Bumped on every change.
  std::atomic<uint32_t> packet{0};
};

inline PadState& Pad() {
  static PadState pad;
  return pad;
}

}  // namespace tdu2::touch

#if __has_include(<rex/input/input_driver.h>) && !defined(TDU2_TOUCH_STATE_ONLY)

#include <cstring>
#include <vector>

#include <rex/input/input_driver.h>
#include <rex/input/input_system.h>

namespace tdu2 {

class TouchDriver final : public rex::input::InputDriver {
 public:
  TouchDriver() : InputDriver(nullptr, 3) {}

  rex::X_STATUS Setup() override { return 0; }

  void EnumerateDevices(std::vector<rex::input::DeviceInfo>& out) override {
    rex::input::DeviceInfo info;
    info.id = kDevice;
    info.name = "TDU2 touch controls";
    info.synthetic = true;
    out.push_back(info);
  }

  rex::X_RESULT GetDeviceState(rex::input::DeviceId id,
                               rex::input::X_INPUT_STATE* out_state) override {
    if (id != kDevice) return kNotConnected;
    if (out_state) {
      std::memset(out_state, 0, sizeof(*out_state));
      const touch::PadState& pad = touch::Pad();
      out_state->packet_number = pad.packet.load(std::memory_order_relaxed);
      out_state->gamepad.buttons = pad.buttons.load(std::memory_order_relaxed);
      out_state->gamepad.left_trigger = pad.left_trigger.load(std::memory_order_relaxed);
      out_state->gamepad.right_trigger = pad.right_trigger.load(std::memory_order_relaxed);
      out_state->gamepad.thumb_lx = pad.left_x.load(std::memory_order_relaxed);
      out_state->gamepad.thumb_ly = pad.left_y.load(std::memory_order_relaxed);
      out_state->gamepad.thumb_rx = pad.right_x.load(std::memory_order_relaxed);
      out_state->gamepad.thumb_ry = pad.right_y.load(std::memory_order_relaxed);
    }
    return 0;
  }

  rex::X_RESULT GetDeviceCapabilities(rex::input::DeviceId id, uint32_t,
                                      rex::input::X_INPUT_CAPABILITIES* out_caps) override {
    if (id != kDevice) return kNotConnected;
    if (out_caps) {
      std::memset(out_caps, 0, sizeof(*out_caps));
      out_caps->type = 0x01;      // XINPUT_DEVTYPE_GAMEPAD
      out_caps->sub_type = 0x01;  // XINPUT_DEVSUBTYPE_GAMEPAD
      out_caps->gamepad.buttons = 0xFFFF;
      out_caps->gamepad.left_trigger = 0xFF;
      out_caps->gamepad.right_trigger = 0xFF;
      out_caps->gamepad.thumb_lx = out_caps->gamepad.thumb_ly = int16_t(0x7FFF);
      out_caps->gamepad.thumb_rx = out_caps->gamepad.thumb_ry = int16_t(0x7FFF);
    }
    return 0;
  }

  rex::X_RESULT SetDeviceVibration(rex::input::DeviceId id,
                                   rex::input::X_INPUT_VIBRATION*) override {
    return id == kDevice ? 0 : kNotConnected;
  }

  // Menus that read keystrokes get each button's press and release, one change a call.
  rex::X_RESULT GetDeviceKeystroke(rex::input::DeviceId id, uint32_t,
                                   rex::input::X_INPUT_KEYSTROKE* out_keystroke) override {
    if (id != kDevice) return kNotConnected;
    const uint16_t buttons = touch::Pad().buttons.load(std::memory_order_relaxed);
    const uint16_t changed = uint16_t(buttons ^ reported_buttons_);
    if (!changed) return kEmpty;
    static constexpr struct {
      uint16_t button, key;
    } kKeys[] = {{touch::kA, 0x5800},           {touch::kB, 0x5801},
                 {touch::kX, 0x5802},           {touch::kY, 0x5803},
                 {touch::kRightShoulder, 0x5804}, {touch::kLeftShoulder, 0x5805},
                 {touch::kDpadUp, 0x5810},      {touch::kDpadDown, 0x5811},
                 {touch::kDpadLeft, 0x5812},    {touch::kDpadRight, 0x5813},
                 {touch::kStart, 0x5814},       {touch::kBack, 0x5815},
                 {touch::kLeftThumb, 0x5816},   {touch::kRightThumb, 0x5817}};
    for (const auto& key : kKeys) {
      if (!(changed & key.button)) continue;
      if (out_keystroke) {
        std::memset(out_keystroke, 0, sizeof(*out_keystroke));
        out_keystroke->virtual_key = key.key;
        out_keystroke->flags = (buttons & key.button) ? rex::input::X_INPUT_KEYSTROKE_KEYDOWN
                                                      : rex::input::X_INPUT_KEYSTROKE_KEYUP;
      }
      reported_buttons_ = uint16_t(reported_buttons_ ^ key.button);
      return 0;
    }
    reported_buttons_ = buttons;
    return kEmpty;
  }

 private:
  static constexpr auto kDevice = static_cast<rex::input::DeviceId>(0x54544348);  // "TTCH"
  static constexpr rex::X_RESULT kNotConnected = 0x0000048F;  // X_ERROR_DEVICE_NOT_CONNECTED
  static constexpr rex::X_RESULT kEmpty = 0x000010D2;         // X_ERROR_EMPTY
  uint16_t reported_buttons_ = 0;
};

}  // namespace tdu2

#endif
