#include "input_router.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#include <rex/kernel/types/status.h>
#include <rex/ppc/hook.h>
#include <rex/ui/ui_system.h>
#include <rex/xam/input.h>

namespace {

using rex::VirtualKey;
using rex::hid::PadCapabilities;
using rex::hid::PadState;
using rex::xam::X_INPUT_CAPABILITIES;
using rex::xam::X_INPUT_STATE;

struct RawPad {
  bool connected = false;
  PadState state;
};

std::mutex g_mutex;
rex::hid::IInputSystem* g_input = nullptr;
std::filesystem::path g_config_path;
std::array<PlayerInput, kPlayerCount> g_assignment = {
    PlayerInput::kAuto, PlayerInput::kAuto, PlayerInput::kAuto, PlayerInput::kAuto};
std::array<u32, kPlayerCount> g_packet = {};
std::array<PadState, kPlayerCount> g_last_state = {};
std::array<bool, kPlayerCount> g_has_last = {};

struct SourceIds {
  PlayerInput source;
  std::string_view id;
};

constexpr SourceIds kIds[] = {
    {PlayerInput::kAuto, "auto"},
    {PlayerInput::kKeyboard1, "keyboard1"},
    {PlayerInput::kKeyboard2, "keyboard2"},
    {PlayerInput::kController1, "controller1"},
    {PlayerInput::kController2, "controller2"},
    {PlayerInput::kController3, "controller3"},
    {PlayerInput::kController4, "controller4"},
    {PlayerInput::kNone, "none"},
};

std::string_view IdOf(PlayerInput source) {
  for (const SourceIds& entry : kIds) {
    if (entry.source == source) {
      return entry.id;
    }
  }
  return "auto";
}

std::string Trim(std::string text) {
  auto not_space = [](unsigned char c) { return !std::isspace(c); };
  text.erase(text.begin(), std::find_if(text.begin(), text.end(), not_space));
  text.erase(std::find_if(text.rbegin(), text.rend(), not_space).base(), text.end());
  return text;
}

// Controller slot 0..3 from the ReXGlue input system (which contains no keyboard when
// hid.mnk_mode is false).
RawPad ReadRawLocked(int controller_index) {
  RawPad result;
  if (!g_input || controller_index < 0 || controller_index >= 4) {
    return result;
  }
  // GetState first so any device refresh raises the runtime's connection notifications
  // through its normal path. User 0 always has the runtime's synthetic idle pad, so
  // GetState succeeding is not evidence of a real controller; GetPadInfo skips synthetic
  // devices and fails when no physical pad is assigned, which is the connectivity check.
  auto reading = g_input->GetState(static_cast<u32>(controller_index));
  if (!reading) {
    return result;
  }
  if (!g_input->GetPadInfo(static_cast<u32>(controller_index))) {
    return result;
  }
  result.connected = true;
  result.state = reading->state;
  return result;
}

void SetStick(i16* x, i16* y, bool left, bool right, bool up, bool down) {
  int dx = (right ? 1 : 0) - (left ? 1 : 0);
  int dy = (up ? 1 : 0) - (down ? 1 : 0);
  if (dx != 0 && dy != 0) {
    *x = static_cast<i16>(dx * 23170);
    *y = static_cast<i16>(dy * 23170);
  } else {
    *x = static_cast<i16>(dx * 32767);
    *y = static_cast<i16>(dy * 32767);
  }
}

PadState ReadKeyboardLocked(int scheme) {
  PadState state;
  if (!g_input) {
    return state;
  }
  auto down = [](VirtualKey key) { return g_input->IsKeyDown(key); };

  if (scheme == 1) {
    // Keyboard 1: left hand on WASD, right hand around Space/Backspace/Q/E/T/G/F/H.
    SetStick(&state.thumb_lx, &state.thumb_ly, down(VirtualKey::kA), down(VirtualKey::kD),
             down(VirtualKey::kW), down(VirtualKey::kS));
    SetStick(&state.thumb_rx, &state.thumb_ry, down(VirtualKey::kF), down(VirtualKey::kH),
             down(VirtualKey::kT), down(VirtualKey::kG));
    if (down(VirtualKey::kSpace)) state.buttons |= rex::hid::kPadA;
    if (down(VirtualKey::kBack) || down(VirtualKey::kOem7)) state.buttons |= rex::hid::kPadB;
    if (down(VirtualKey::kQ)) state.buttons |= rex::hid::kPadX;
    if (down(VirtualKey::kE)) state.buttons |= rex::hid::kPadY;
    if (down(VirtualKey::k1)) state.buttons |= rex::hid::kPadLeftShoulder;
    if (down(VirtualKey::k3)) state.buttons |= rex::hid::kPadRightShoulder;
    if (down(VirtualKey::kR)) state.left_trigger = 255;
    if (down(VirtualKey::kV)) state.right_trigger = 255;
    if (down(VirtualKey::kReturn)) state.buttons |= rex::hid::kPadStart;
    if (down(VirtualKey::kTab)) state.buttons |= rex::hid::kPadBack;
    if (down(VirtualKey::kLShift)) state.buttons |= rex::hid::kPadLeftThumb;
    if (down(VirtualKey::kLControl)) state.buttons |= rex::hid::kPadRightThumb;
  } else {
    // Keyboard 2: arrows for movement, right-hand cluster for actions, IJKL for the camera.
    SetStick(&state.thumb_lx, &state.thumb_ly, down(VirtualKey::kLeft), down(VirtualKey::kRight),
             down(VirtualKey::kUp), down(VirtualKey::kDown));
    SetStick(&state.thumb_rx, &state.thumb_ry, down(VirtualKey::kJ), down(VirtualKey::kL),
             down(VirtualKey::kI), down(VirtualKey::kK));
    if (down(VirtualKey::kRControl) || down(VirtualKey::kNumpad0)) state.buttons |= rex::hid::kPadA;
    if (down(VirtualKey::kRShift) || down(VirtualKey::kNumpad1)) state.buttons |= rex::hid::kPadB;
    if (down(VirtualKey::kDelete) || down(VirtualKey::kNumpad4)) state.buttons |= rex::hid::kPadX;
    if (down(VirtualKey::kNext) || down(VirtualKey::kNumpad5)) state.buttons |= rex::hid::kPadY;
    if (down(VirtualKey::kHome) || down(VirtualKey::kNumpad7)) {
      state.buttons |= rex::hid::kPadLeftShoulder;
    }
    if (down(VirtualKey::kPrior) || down(VirtualKey::kNumpad9)) {
      state.buttons |= rex::hid::kPadRightShoulder;
    }
    if (down(VirtualKey::kInsert) || down(VirtualKey::kNumpad8)) state.left_trigger = 255;
    if (down(VirtualKey::kEnd) || down(VirtualKey::kNumpad6)) state.right_trigger = 255;
    if (down(VirtualKey::kAdd) || down(VirtualKey::kOem2)) state.buttons |= rex::hid::kPadStart;
    if (down(VirtualKey::kSubtract) || down(VirtualKey::kOemPeriod)) state.buttons |= rex::hid::kPadBack;
    if (down(VirtualKey::kMultiply) || down(VirtualKey::kOemComma)) {
      state.buttons |= rex::hid::kPadLeftThumb;
    }
    if (down(VirtualKey::kDivide) || down(VirtualKey::kOem1)) {
      state.buttons |= rex::hid::kPadRightThumb;
    }
  }
  return state;
}

int ControllerIndex(PlayerInput source) {
  switch (source) {
    case PlayerInput::kController1:
      return 0;
    case PlayerInput::kController2:
      return 1;
    case PlayerInput::kController3:
      return 2;
    case PlayerInput::kController4:
      return 3;
    default:
      return -1;
  }
}

struct ResolvedInput {
  PlayerInput source = PlayerInput::kNone;
  bool connected = false;
  PadState state;
};

ResolvedInput ResolveLocked(int player, bool ui_blocked) {
  ResolvedInput result;
  if (player < 0 || player >= kPlayerCount) {
    return result;
  }
  PlayerInput source = g_assignment[player];
  RawPad raw;
  bool have_raw = false;
  if (source == PlayerInput::kAuto) {
    const PlayerInput controller_choice =
        player == 0   ? PlayerInput::kController1
        : player == 1 ? PlayerInput::kController2
        : player == 2 ? PlayerInput::kController3
                      : PlayerInput::kController4;
    raw = ReadRawLocked(player);
    have_raw = true;
    if (raw.connected) {
      source = controller_choice;
    } else if (player == 0) {
      source = PlayerInput::kKeyboard1;
    } else if (player == 1) {
      source = PlayerInput::kKeyboard2;
    } else {
      source = PlayerInput::kNone;
    }
  }
  result.source = source;
  if (source == PlayerInput::kKeyboard1) {
    result.connected = true;
    if (!ui_blocked) result.state = ReadKeyboardLocked(1);
    return result;
  }
  if (source == PlayerInput::kKeyboard2) {
    result.connected = true;
    if (!ui_blocked) result.state = ReadKeyboardLocked(2);
    return result;
  }
  const int controller = ControllerIndex(source);
  if (controller >= 0) {
    if (!have_raw) raw = ReadRawLocked(controller);
    result.connected = raw.connected;
    if (raw.connected && !ui_blocked) result.state = raw.state;
  }
  return result;
}

bool IsUiBlockingInput() {
  rex::ui::IUISystem* ui = REX_UI();
  return ui && ui->IsExclusiveInputActive();
}

void FillXInputState(const PadState& state, u32 packet, X_INPUT_STATE* out) {
  out->packet_number = packet;
  out->gamepad.buttons = state.buttons;
  out->gamepad.left_trigger = state.left_trigger;
  out->gamepad.right_trigger = state.right_trigger;
  out->gamepad.thumb_lx = state.thumb_lx;
  out->gamepad.thumb_ly = state.thumb_ly;
  out->gamepad.thumb_rx = state.thumb_rx;
  out->gamepad.thumb_ry = state.thumb_ry;
}

void FillKeyboardCapabilities(X_INPUT_CAPABILITIES* out) {
  out->type = rex::xam::kXInputDevTypeGamepad;
  out->sub_type = rex::xam::kXInputDevSubtypeGamepad;
  out->flags = 0;
  out->gamepad.buttons = 0xF3FF;
  out->gamepad.left_trigger = 0xFF;
  out->gamepad.right_trigger = 0xFF;
  out->gamepad.thumb_lx = static_cast<i16>(-1);
  out->gamepad.thumb_ly = static_cast<i16>(-1);
  out->gamepad.thumb_rx = static_cast<i16>(-1);
  out->gamepad.thumb_ry = static_cast<i16>(-1);
  out->vibration.left_motor_speed = 0xFFFF;
  out->vibration.right_motor_speed = 0xFFFF;
}

void FillControllerCapabilities(const PadCapabilities& caps, X_INPUT_CAPABILITIES* out) {
  out->type = rex::xam::kXInputDevTypeGamepad;
  out->sub_type = caps.subtype;
  out->flags = caps.flags;
  out->gamepad.buttons = caps.supported.buttons;
  out->gamepad.left_trigger = caps.supported.left_trigger;
  out->gamepad.right_trigger = caps.supported.right_trigger;
  out->gamepad.thumb_lx = caps.supported.thumb_lx;
  out->gamepad.thumb_ly = caps.supported.thumb_ly;
  out->gamepad.thumb_rx = caps.supported.thumb_rx;
  out->gamepad.thumb_ry = caps.supported.thumb_ry;
  out->vibration.left_motor_speed = caps.motors.left_motor;
  out->vibration.right_motor_speed = caps.motors.right_motor;
}

u32 HandleGetState(u32 player, u32 state_ptr, u8* base) {
  const bool ui_blocked = IsUiBlockingInput();
  std::lock_guard lock(g_mutex);
  ResolvedInput resolved = ResolveLocked(static_cast<int>(player), ui_blocked);
  if (!resolved.connected) {
    return rex::kernel::X_ERROR_DEVICE_NOT_CONNECTED;
  }
  if (player < kPlayerCount) {
    PadState state = resolved.state;
    // Back + Start together is the HUD timer combo; do not pass it through to the game as pause /
    // menu inputs while both are held.
    constexpr u32 kTimerCombo = rex::hid::kPadBack | rex::hid::kPadStart;
    if ((state.buttons & kTimerCombo) == kTimerCombo) {
      state.buttons &= ~kTimerCombo;
    }
    // LT + RT together is the timer reset combo; consume both triggers while held.
    if (state.left_trigger >= 128 && state.right_trigger >= 128) {
      state.left_trigger = 0;
      state.right_trigger = 0;
    }
    if (!g_has_last[player] || g_last_state[player].buttons != state.buttons ||
        g_last_state[player].left_trigger != state.left_trigger ||
        g_last_state[player].right_trigger != state.right_trigger ||
        g_last_state[player].thumb_lx != state.thumb_lx ||
        g_last_state[player].thumb_ly != state.thumb_ly ||
        g_last_state[player].thumb_rx != state.thumb_rx ||
        g_last_state[player].thumb_ry != state.thumb_ry) {
      ++g_packet[player];
      g_last_state[player] = state;
      g_has_last[player] = true;
    }
    if (state_ptr != 0) {
      auto* out = reinterpret_cast<X_INPUT_STATE*>(base + state_ptr);
      FillXInputState(state, g_packet[player], out);
    }
  }
  return rex::kernel::X_ERROR_SUCCESS;
}

u32 HandleGetCapabilities(u32 user, u32 flags, u32 caps_ptr, u8* base) {
  if (caps_ptr == 0) {
    return rex::kernel::X_ERROR_BAD_ARGUMENTS;
  }
  auto* out = reinterpret_cast<X_INPUT_CAPABILITIES*>(base + caps_ptr);
  *out = {};
  std::lock_guard lock(g_mutex);
  if ((flags & rex::xam::kXInputFlagKeyboard) != 0) {
    // The game asks for keyboard capabilities to decide whether to show keyboard
    // prompts. Report a keyboard only while at least one player is actually using one.
    bool any_keyboard = false;
    for (int player = 0; player < kPlayerCount; ++player) {
      PlayerInput source = ResolveLocked(player, false).source;
      if (source == PlayerInput::kKeyboard1 || source == PlayerInput::kKeyboard2) {
        any_keyboard = true;
        break;
      }
    }
    if (!any_keyboard) {
      return rex::kernel::X_ERROR_DEVICE_NOT_CONNECTED;
    }
    out->type = rex::xam::kXInputDevTypeKeyboard;
    out->sub_type = rex::xam::kXInputDevSubtypeUSBKeyboard;
    return rex::kernel::X_ERROR_SUCCESS;
  }

  ResolvedInput resolved = ResolveLocked(static_cast<int>(user), false);
  if (!resolved.connected) {
    return rex::kernel::X_ERROR_DEVICE_NOT_CONNECTED;
  }
  const int controller = ControllerIndex(resolved.source);
  if (controller >= 0 && g_input) {
    auto caps = g_input->GetCapabilities(static_cast<u32>(controller));
    if (caps) {
      FillControllerCapabilities(*caps, out);
      return rex::kernel::X_ERROR_SUCCESS;
    }
  }
  FillKeyboardCapabilities(out);
  return rex::kernel::X_ERROR_SUCCESS;
}

}  // namespace

void InitInputRouter(rex::hid::IInputSystem* input, const std::filesystem::path& config_path) {
  std::lock_guard lock(g_mutex);
  g_input = input;
  g_config_path = config_path;
  g_packet.fill(0);
  g_last_state.fill({});
  g_has_last.fill(false);
  g_assignment = {PlayerInput::kAuto, PlayerInput::kAuto, PlayerInput::kAuto, PlayerInput::kAuto};

  std::ifstream file(config_path);
  if (!file) {
    return;
  }
  std::string line;
  while (std::getline(file, line)) {
    const size_t hash = line.find('#');
    if (hash != std::string::npos) line.erase(hash);
    const size_t equals = line.find('=');
    if (equals == std::string::npos) continue;
    std::string key = Trim(line.substr(0, equals));
    std::string value = Trim(line.substr(equals + 1));
    if (key.size() == 2 && (key[0] == 'p' || key[0] == 'P') && key[1] >= '1' && key[1] <= '4') {
      PlayerInput parsed = ParsePlayerInput(value);
      if (parsed != PlayerInput::kCount) {
        g_assignment[key[1] - '1'] = parsed;
      }
    }
  }
  // The game only uses Player 1 and Player 2; hidden slots always stay Auto.
  g_assignment[2] = PlayerInput::kAuto;
  g_assignment[3] = PlayerInput::kAuto;
}

void ShutdownInputRouter() {
  std::lock_guard lock(g_mutex);
  g_input = nullptr;
}

bool IsRawBackStartComboHeld() {
  std::lock_guard lock(g_mutex);
  constexpr u32 kCombo = rex::hid::kPadBack | rex::hid::kPadStart;
  for (int controller = 0; controller < 4; ++controller) {
    RawPad pad = ReadRawLocked(controller);
    if (pad.connected && (pad.state.buttons & kCombo) == kCombo) {
      return true;
    }
  }
  return false;
}

bool IsRawResetComboHeld() {
  std::lock_guard lock(g_mutex);
  for (int controller = 0; controller < 4; ++controller) {
    RawPad pad = ReadRawLocked(controller);
    if (pad.connected && pad.state.left_trigger >= 128 && pad.state.right_trigger >= 128) {
      return true;
    }
  }
  return false;
}

PlayerInput GetPlayerInput(int player) {
  std::lock_guard lock(g_mutex);
  if (player < 0 || player >= kPlayerCount) return PlayerInput::kAuto;
  return g_assignment[player];
}

void SetPlayerInput(int player, PlayerInput source) {
  {
    std::lock_guard lock(g_mutex);
    if (player < 0 || player >= kPlayerCount) return;
    g_assignment[player] = source;
  }
  SaveInputSettings();
}

void SaveInputSettings() {
  std::array<PlayerInput, kPlayerCount> copy;
  std::filesystem::path path;
  {
    std::lock_guard lock(g_mutex);
    copy = g_assignment;
    path = g_config_path;
  }
  if (path.empty()) return;
  std::ofstream file(path, std::ios::trunc);
  if (!file) return;
  file << "# Madagascar 3 Recompiled input assignment\n";
  file << "# Values: auto, keyboard1, keyboard2, controller1..controller4, none\n";
  for (int i = 0; i < kPlayerCount; ++i) {
    file << "p" << (i + 1) << " = " << IdOf(copy[i]) << "\n";
  }
}

std::string_view PlayerInputLabel(PlayerInput source) {
  switch (source) {
    case PlayerInput::kAuto:
      return "Auto (controller 1/2, otherwise keyboard 1/2)";
    case PlayerInput::kKeyboard1:
      return "Keyboard 1 (WASD)";
    case PlayerInput::kKeyboard2:
      return "Keyboard 2 (Arrows)";
    case PlayerInput::kController1:
      return "Controller 1";
    case PlayerInput::kController2:
      return "Controller 2";
    case PlayerInput::kController3:
      return "Controller 3";
    case PlayerInput::kController4:
      return "Controller 4";
    case PlayerInput::kNone:
      return "None";
    default:
      return "Auto";
  }
}

PlayerInput ParsePlayerInput(std::string_view text) {
  std::string lower(text);
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (const SourceIds& entry : kIds) {
    if (lower == entry.id) return entry.source;
  }
  if (lower == "kb1" || lower == "keyboard_1" || lower == "keyboard 1") return PlayerInput::kKeyboard1;
  if (lower == "kb2" || lower == "keyboard_2" || lower == "keyboard 2") return PlayerInput::kKeyboard2;
  return PlayerInput::kCount;
}

std::string_view ResolvedPlayerInputLabel(int player) {
  std::lock_guard lock(g_mutex);
  ResolvedInput resolved = ResolveLocked(player, false);
  switch (resolved.source) {
    case PlayerInput::kKeyboard1:
      return "Keyboard 1 (active)";
    case PlayerInput::kKeyboard2:
      return "Keyboard 2 (active)";
    case PlayerInput::kController1:
      return resolved.connected ? "Controller 1 (active)" : "Controller 1 (not connected)";
    case PlayerInput::kController2:
      return resolved.connected ? "Controller 2 (active)" : "Controller 2 (not connected)";
    case PlayerInput::kController3:
      return resolved.connected ? "Controller 3 (active)" : "Controller 3 (not connected)";
    case PlayerInput::kController4:
      return resolved.connected ? "Controller 4 (active)" : "Controller 4 (not connected)";
    default:
      return "None";
  }
}

bool IsRawControllerConnected(int controller_index) {
  std::lock_guard lock(g_mutex);
  return ReadRawLocked(controller_index).connected;
}

// The game's input wrappers. Every XamInputGetState call goes through sub_822C0DE8
// (user index, state pointer); capabilities go through sub_822C0DE0 (user, flags, caps pointer).
REX_HOOK_RAW(sub_822C0DE8) {
  ctx.r3.u64 = static_cast<u64>(HandleGetState(ctx.r3.u32, ctx.r4.u32, base));
}

REX_HOOK_RAW(sub_822C0DE0) {
  ctx.r3.u64 = static_cast<u64>(HandleGetCapabilities(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, base));
}
