#pragma once

#include <string>

namespace rex::ui {
class IUISystem;
}

// Adds the optional in-game HUD (FPS counter and speedrun timers) as a non-exclusive dialog.
// The IGT timer polls the Vicious loading-screen global (0x82814EAC) each frame.
void InitHudOverlay(rex::ui::IUISystem& ui, bool show_fps, bool show_rta, bool show_igt);

// Host-side replacement text for the Story > Replay mission description box.
// The game's helper-text widget clips long single-line text, so while the replay
// menu is open the host repaints the box interior with the full description.
// entry_count is the number of visible replay entries (1..6); the dialog is
// vertically centred, so the description box shifts down as the list grows.
void SetReplayDescriptionOverlay(bool visible, const std::u16string& text, int entry_count);

// Requests an automatic speedrun-timer reset (RTA/IGT -> 00:00.000, running).
// Safe to call from any thread; the HUD dialog applies it on its next frame.
void RequestHudTimerReset();
