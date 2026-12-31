#include "recompiled_overlay.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>
#include <string_view>

#include <imgui.h>

#include <rex/app/app.h>
#include <rex/gpu/graphics_system.h>
#include <rex/input_keys.h>
#include <rex/logging/log_category.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

#include "input_router.h"
#include "recompiled_overlay.h"

namespace {

struct ResolutionOption {
  int width;
  int height;
  const char* label;
};

constexpr ResolutionOption kRenderResolutions[] = {
    {854, 480, "854 x 480 - Performance (default)"},
    {960, 540, "960 x 540 - Balanced"},
    {1280, 720, "1280 x 720 - HD"},
    {1600, 900, "1600 x 900"},
    {1920, 1080, "1920 x 1080 - Full HD (fast GPU)"},
    {2560, 1440, "2560 x 1440 - QHD"},
    {3200, 1800, "3200 x 1800 - 1800p"},
    {3840, 2160, "3840 x 2160 - 4K UHD (very high GPU load)"},
};

constexpr ResolutionOption kWindowSizes[] = {
    {960, 540, "960 x 540 - Performance"},
    {1280, 720, "1280 x 720"},
    {1600, 900, "1600 x 900"},
    {1920, 1080, "1920 x 1080"},
    {2560, 1440, "2560 x 1440 - QHD"},
    {3200, 1800, "3200 x 1800 - 1800p"},
    {3840, 2160, "3840 x 2160 - 4K UHD"},
};

constexpr const char* kFxaaOptions[] = {"Off", "FXAA", "FXAA Extreme"};
constexpr const char* kFxaaValues[] = {"none", "fxaa", "fxaa_extreme"};
constexpr const char* kAnisoOptions[] = {"1x (fastest, default)", "2x", "4x", "8x", "16x (best)"};
constexpr const char* kAnisoValues[] = {"1", "2", "3", "4", "5"};
constexpr const char* kScaleOptions[] = {"1x (native, default)", "2x (4x pixels, slow)"};
constexpr const char* kScaleValues[] = {"1", "2"};
constexpr const char* kFpsCapOptions[] = {"30", "60", "120", "240", "Unlocked"};
constexpr const char* kFpsCapValues[] = {"30.0", "60.0", "120.0", "240.0", "0.0"};
constexpr double kFpsCapNumbers[] = {30.0, 60.0, 120.0, 240.0, 0.0};
constexpr int kFpsCapCount = static_cast<int>(std::size(kFpsCapOptions));

int FpsCapIndexFromValue(const std::string& value) {
  char* end = nullptr;
  double parsed = std::strtod(value.c_str(), &end);
  if (end == value.c_str()) return 0;
  for (int i = 0; i < kFpsCapCount; ++i) {
    if (parsed == kFpsCapNumbers[i]) return i;
  }
  if (parsed <= 0.0) return kFpsCapCount - 1;
  return parsed >= 240.0 ? 3 : parsed >= 120.0 ? 2 : parsed >= 60.0 ? 1 : 0;
}

std::string GetSetting(std::string_view name) {
  for (rex::SettingBase* setting : REX_SETTINGS().Enumerate()) {
    if (setting->GetName() == name) {
      return setting->GetText();
    }
  }
  return {};
}

bool SetSetting(std::string_view name, std::string_view value) {
  auto result = REX_SETTINGS().SetText(rex::SettingLayer::kRuntime, name, value);
  if (!result) {
    REXLOG_WARN("MAD3 options: could not set {} to {}: {}", name, value, result.error().message);
    return false;
  }
  return true;
}

int FindIndex(const std::string& value, const char* const* values, int count, int fallback) {
  for (int i = 0; i < count; ++i) {
    if (value == values[i]) return i;
  }
  return fallback;
}

int FindResolutionIndex(int width, int height, const ResolutionOption* options, int count,
                        int fallback) {
  for (int i = 0; i < count; ++i) {
    if (options[i].width == width && options[i].height == height) return i;
  }
  return fallback;
}

void SaveAllSettings() {
  auto result = rex::app::SaveSettings();
  if (!result) {
    REXLOG_WARN("MAD3 options: could not save settings: {}", result.error().message);
  }
}

class RecompiledOverlayDialog final : public rex::ui::DialogBase {
 public:
  explicit RecompiledOverlayDialog(rex::ui::IUISystem& ui) : ui_(ui) {}

  bool WantsExclusiveInput() const override { return true; }
  bool NeedsContinuousPaint() const override { return true; }

  void OnShow() override { RefreshFromSettings(); }

  void OnClose() override { PersistSettings(); }

  bool Draw(ImGuiIO& io) override {
    if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f) return true;

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(780.0f, std::min(820.0f, io.DisplaySize.y - 60.0f)),
                             ImGuiCond_FirstUseEver);
    bool open = true;
    if (!ImGui::Begin("Madagascar 3 Recompiled - Options###mad3_recompiled_options", &open,
                      ImGuiWindowFlags_NoCollapse)) {
      ImGui::End();
      return open;
    }

    if (!open) {
      ImGui::End();
      return false;
    }

    ImGui::TextUnformatted("Madagascar 3: The Video Game Recompiled");
    ImGui::TextDisabled("Press F6 (default) to open or close this menu. Game input is blocked while it is open.");
    ImGui::Separator();

    DrawInputSection();
    ImGui::Separator();
    DrawResolutionSection();
    ImGui::Separator();
    DrawGraphicsSection();
    ImGui::Separator();

    if (ImGui::Button("Close", ImVec2(140.0f, 0.0f))) {
      close_requested_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Save settings", ImVec2(160.0f, 0.0f))) {
      PersistSettings();
      status_message_ = "Settings saved to Madagascar3.toml.";
      status_time_ = ImGui::GetTime();
    }
    if (!status_message_.empty() && ImGui::GetTime() - status_time_ < 5.0) {
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(0.55f, 0.95f, 0.55f, 1.0f), "%s", status_message_.c_str());
    }

    ImGui::End();
    return !close_requested_;
  }

 private:
  void PersistSettings() { SaveAllSettings(); }

  void RefreshFromSettings() {
    close_requested_ = false;
    status_message_.clear();
    auto& gfx = REX_GRAPHICS()->GetSettings();
    auto& ui = ui_.GetSettings();

    render_index_ = FindResolutionIndex(ui.video_mode_width.Get(), ui.video_mode_height.Get(),
                                        kRenderResolutions,
                                        static_cast<int>(std::size(kRenderResolutions)), 0);
    window_index_ = FindResolutionIndex(ui.window_width.Get(), ui.window_height.Get(), kWindowSizes,
                                        static_cast<int>(std::size(kWindowSizes)), 0);
    fullscreen_ = ui.fullscreen.Get();

    fxaa_index_ = FindIndex(GetSetting("gpu.xenos.swap_post_effect"), kFxaaValues,
                            static_cast<int>(std::size(kFxaaValues)), 0);
    aniso_index_ = std::clamp(gfx.anisotropic_override.Get() - 1, 0, 4);
    if (gfx.anisotropic_override.Get() < 1) aniso_index_ = 0;
    scale_index_ = std::clamp(gfx.resolution_scale_x.Get() - 1, 0, 1);
    fps_cap_index_ = FpsCapIndexFromValue(GetSetting("gpu.frame_limit"));
    present_dither_ = GetSetting("gpu.xenos.present_dither") == "true";
    scale_internal_for_fps_ = GetSetting("mad3.scale_internal_resolution_for_fps") != "false";
  }

  void DrawInputSection() {
    ImGui::TextUnformatted("Players and controllers");
    ImGui::TextWrapped(
        "Choose what feeds Player 1 and Player 2. Auto uses Controller 1 for Player 1 and "
        "Controller 2 for Player 2 when present, otherwise Keyboard 1 and Keyboard 2. Controller "
        "1-4 and Keyboard 1 or 2 can be assigned to either player.");

    bool any_controller = false;
    std::string connected;
    for (int c = 0; c < 4; ++c) {
      if (IsRawControllerConnected(c)) {
        any_controller = true;
        if (!connected.empty()) connected += ", ";
        connected += "Controller " + std::to_string(c + 1);
      }
    }
    ImGui::TextDisabled("Detected gamepads: %s", any_controller ? connected.c_str() : "none");

    const char* labels[static_cast<int>(PlayerInput::kCount)];
    for (int i = 0; i < static_cast<int>(PlayerInput::kCount); ++i) {
      labels[i] = PlayerInputLabel(static_cast<PlayerInput>(i)).data();
    }
    for (int player = 0; player < 2; ++player) {
      int current = static_cast<int>(GetPlayerInput(player));
      ImGui::PushID(player);
      ImGui::SetNextItemWidth(380.0f);
      ImGui::Text("Player %d", player + 1);
      ImGui::SameLine(90.0f);
      if (ImGui::Combo("##source", &current, labels, static_cast<int>(PlayerInput::kCount))) {
        SetPlayerInput(player, static_cast<PlayerInput>(current));
      }
      ImGui::SameLine();
      ImGui::TextDisabled("Active: %s", ResolvedPlayerInputLabel(player).data());
      ImGui::PopID();
    }

    if (ImGui::CollapsingHeader("Keyboard controls")) {
      ImGui::TextWrapped(
          "Keyboard 1: Move W A S D | A Space | B Backspace or ' | X Q | Y E | LB 1 | RB 3 | "
          "LT R | RT V | Start Enter | Back Tab | L3 Left Shift | R3 Left Ctrl | Right stick T G F H.");
      ImGui::TextWrapped(
          "Keyboard 2: Move Arrow keys | A Right Ctrl or NumPad 0 | B Right Shift or NumPad 1 | "
          "X Delete or NumPad 4 | Y Page Down or NumPad 5 | LB Home or NumPad 7 | RB Page Up or "
          "NumPad 9 | LT Insert or NumPad 8 | RT End or NumPad 6 | Start / or NumPad + | Back . or "
          "NumPad - | L3 , or NumPad * | R3 ; or NumPad / | Right stick I J K L.");
    }
  }

  void DrawResolutionSection() {
    auto& ui = ui_.GetSettings();
    ImGui::TextUnformatted("Resolution and display");
    ImGui::Text("Active render resolution: %d x %d", ui.video_mode_width.Get(),
                ui.video_mode_height.Get());
    if (ui.fullscreen.Get()) {
      ImGui::Text("Window: fullscreen");
    } else {
      ImGui::Text("Window: %d x %d", ui.window_width.Get(), ui.window_height.Get());
    }

    if (ImGui::Checkbox("Fullscreen (borderless)", &fullscreen_)) {
      ApplyWindow(fullscreen_, kWindowSizes[window_index_].width,
                  kWindowSizes[window_index_].height);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("applies immediately");

    ImGui::TextUnformatted("Window size:");
    constexpr int kWindowButtonsPerRow = 4;
    for (int i = 0; i < static_cast<int>(std::size(kWindowSizes)); ++i) {
      if (i > 0 && i % kWindowButtonsPerRow != 0) ImGui::SameLine();
      const bool selected = (window_index_ == i && !fullscreen_);
      if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.47f, 0.75f, 1.0f));
      if (ImGui::Button(kWindowSizes[i].label, ImVec2(150.0f, 0.0f))) {
        window_index_ = i;
        fullscreen_ = false;
        ApplyWindow(false, kWindowSizes[i].width, kWindowSizes[i].height);
      }
      if (selected) ImGui::PopStyleColor();
    }

    ImGui::Spacing();
    ImGui::TextUnformatted("Render resolution (internal 3D resolution):");
    ImGui::SetNextItemWidth(400.0f);
    const char* render_labels[std::size(kRenderResolutions)];
    for (int i = 0; i < static_cast<int>(std::size(kRenderResolutions)); ++i) {
      render_labels[i] = kRenderResolutions[i].label;
    }
    ImGui::Combo("##render_resolution", &render_index_, render_labels,
                 static_cast<int>(std::size(kRenderResolutions)));

    const bool render_changed =
        kRenderResolutions[render_index_].width != ui.video_mode_width.Get() ||
        kRenderResolutions[render_index_].height != ui.video_mode_height.Get();
    ImGui::BeginDisabled(!render_changed);
    if (ImGui::Button("Apply render resolution and restart", ImVec2(330.0f, 0.0f))) {
      SetSetting("ui.video_mode_width", std::to_string(kRenderResolutions[render_index_].width));
      SetSetting("ui.video_mode_height", std::to_string(kRenderResolutions[render_index_].height));
      PersistSettings();
      rex::app::RequestRestart();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("requires a game restart");
    ImGui::TextWrapped(
        "Higher render resolutions look sharper but cost GPU time. On integrated Radeon graphics "
        "854 x 480 or 960 x 540 keeps the game at full speed; 1280 x 720 needs a faster GPU and "
        "QHD/1800p/4K need a high-end GPU. Pick 3840 x 2160 for both render and window size for "
        "4K output; full 4K internal rendering requires keeping the FPS cap at 30 or disabling "
        "high-FPS resolution scaling below, since higher startup caps scale the internal mode "
        "down by default.");
  }

  void DrawGraphicsSection() {
    ImGui::TextUnformatted("Graphics and shaders (optional improvements)");
    auto& gfx = REX_GRAPHICS()->GetSettings();

    ImGui::SetNextItemWidth(260.0f);
    int aniso = aniso_index_;
    if (ImGui::Combo("Anisotropic filtering##aniso", &aniso, kAnisoOptions,
                     static_cast<int>(std::size(kAnisoOptions)))) {
      aniso_index_ = aniso;
      if (auto set = gfx.anisotropic_override.Set(std::atoi(kAnisoValues[aniso])); !set) {
        REXLOG_WARN("Mad3 options: anisotropic filter: {}", set.error().message);
      }
      PersistSettings();
      status_message_ = "Anisotropic filtering applied.";
      status_time_ = ImGui::GetTime();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("applies immediately");

    ImGui::SetNextItemWidth(260.0f);
    int fxaa = fxaa_index_;
    if (ImGui::Combo("FXAA post-processing shader##fxaa", &fxaa, kFxaaOptions,
                     static_cast<int>(std::size(kFxaaOptions)))) {
      fxaa_index_ = fxaa;
      if (SetSetting("gpu.xenos.swap_post_effect", kFxaaValues[fxaa])) {
        PersistSettings();
      }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("smoother edges, restart required");

    ImGui::SetNextItemWidth(260.0f);
    int scale = scale_index_;
    if (ImGui::Combo("Supersampling render scale##scale", &scale, kScaleOptions,
                     static_cast<int>(std::size(kScaleOptions)))) {
      scale_index_ = scale;
      if (SetSetting("gpu.resolution_scale_x", kScaleValues[scale]) &&
          SetSetting("gpu.resolution_scale_y", kScaleValues[scale])) {
        PersistSettings();
      }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("2x supersampling is demanding; restart required");

    if (ImGui::Checkbox("Dither presentation (reduces banding)", &present_dither_)) {
      SetSetting("gpu.xenos.present_dither", present_dither_ ? "true" : "false");
      PersistSettings();
      status_message_ = "Presentation dither changed.";
      status_time_ = ImGui::GetTime();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("applies immediately");

    ImGui::SetNextItemWidth(180.0f);
    int fps_cap = fps_cap_index_;
    if (ImGui::Combo("FPS cap##fps_cap", &fps_cap, kFpsCapOptions, kFpsCapCount)) {
      fps_cap_index_ = fps_cap;
      if (SetSetting("gpu.frame_limit", kFpsCapValues[fps_cap])) {
        PersistSettings();
        status_message_ = fps_cap == kFpsCapCount - 1 ? "FPS cap removed." : "FPS cap applied.";
        status_time_ = ImGui::GetTime();
      }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("display frame cap; game simulation stays 30 Hz");

    if (ImGui::Checkbox("Scale internal resolution for high FPS caps",
                        &scale_internal_for_fps_)) {
      if (SetSetting("mad3.scale_internal_resolution_for_fps",
                     scale_internal_for_fps_ ? "true" : "false")) {
        PersistSettings();
        status_message_ =
            "Resolution scaling for high FPS caps changed; restart required.";
        status_time_ = ImGui::GetTime();
      }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("startup only; off keeps the full render mode at high caps");

    const auto pending = REX_SETTINGS().GetRestartPending();
    if (!pending.empty()) {
      ImGui::Spacing();
      ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.35f, 1.0f),
                         "%d option(s) need a restart to take effect.",
                         static_cast<int>(pending.size()));
      ImGui::SameLine();
      if (ImGui::Button("Save and restart now", ImVec2(190.0f, 0.0f))) {
        PersistSettings();
        rex::app::RequestRestart();
      }
    }
  }

  void ApplyWindow(bool fullscreen, int width, int height) {
    auto& ui = ui_.GetSettings();
    if (auto set = ui.fullscreen.Set(fullscreen); !set) {
      REXLOG_WARN("Mad3 options: fullscreen: {}", set.error().message);
    }
    if (auto set = ui.window_width.Set(width); !set) {
      REXLOG_WARN("Mad3 options: window width: {}", set.error().message);
    }
    if (auto set = ui.window_height.Set(height); !set) {
      REXLOG_WARN("Mad3 options: window height: {}", set.error().message);
    }
    ui_.ApplyWindowSize();
    PersistSettings();
    status_message_ = fullscreen ? "Fullscreen applied." : "Window size applied.";
    status_time_ = ImGui::GetTime();
  }

  rex::ui::IUISystem& ui_;
  int render_index_ = 0;
  int window_index_ = 0;
  int fxaa_index_ = 0;
  int aniso_index_ = 0;
  int scale_index_ = 0;
  int fps_cap_index_ = 0;
  bool fullscreen_ = false;
  bool present_dither_ = false;
  bool scale_internal_for_fps_ = true;
  bool close_requested_ = false;
  std::string status_message_;
  float status_time_ = -100.0f;
};

}  // namespace

std::unique_ptr<rex::ui::IDialog> CreateRecompiledOverlay(rex::ui::IUISystem& ui) {
  return std::make_unique<RecompiledOverlayDialog>(ui);
}
