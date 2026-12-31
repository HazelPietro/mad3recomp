#pragma once

#include <memory>

namespace rex::ui {
class IDialog;
class IUISystem;
}  // namespace rex::ui

// Creates the "Madagascar 3 Recompiled" in-game options overlay (F6).
std::unique_ptr<rex::ui::IDialog> CreateRecompiledOverlay(rex::ui::IUISystem& ui);
