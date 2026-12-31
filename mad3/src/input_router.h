#pragma once

#include <array>
#include <filesystem>
#include <string_view>

namespace rex::hid {
class IInputSystem;
}

// Player-facing input source choices, in the order shown in the in-game menu.
enum class PlayerInput : int {
  kAuto = 0,
  kKeyboard1,
  kKeyboard2,
  kController1,
  kController2,
  kController3,
  kController4,
  kNone,
  kCount,
};

inline constexpr int kPlayerCount = 4;

// Sets the input system and loads input.ini from config_path.
void InitInputRouter(rex::hid::IInputSystem* input, const std::filesystem::path& config_path);
void ShutdownInputRouter();

PlayerInput GetPlayerInput(int player);
void SetPlayerInput(int player, PlayerInput source);
void SaveInputSettings();

std::string_view PlayerInputLabel(PlayerInput source);
PlayerInput ParsePlayerInput(std::string_view text);
// Effective source currently used by a player (resolves Auto), for the menu.
std::string_view ResolvedPlayerInputLabel(int player);
bool IsRawControllerConnected(int controller_index);
// True when any connected physical controller holds Back + Start together (timer pause/resume).
bool IsRawBackStartComboHeld();
// True when any connected physical controller holds LT + RT together (timer reset).
bool IsRawResetComboHeld();
