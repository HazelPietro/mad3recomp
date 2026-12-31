#include "hud_overlay.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <rex/platform.h>

#if REX_PLATFORM_WIN32
#include <windows.h>
#else
#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#endif

#include <imgui.h>

#include <rex/kernel/memory_view.h>
#include <rex/logging/log_category.h>
#include <rex/ui/ui_system.h>

#include "input_router.h"

namespace {

std::atomic<bool> g_loading_screen_active{false};
std::atomic<unsigned> g_timer_reset_epoch{0};

std::mutex g_replay_desc_mutex;
bool g_replay_desc_visible = false;
std::u16string g_replay_desc_text;
int g_replay_desc_entries = 3;

// Vertical position (in the game's 1280x720 canvas) of the interior top edge of
// the replay description box for 0..6 visible list entries. The whole dialog is
// vertically centred and each list row is 45 px tall, so the box shifts by
// floor(22.5 px) per entry; values measured from the running game.
constexpr float kReplayDescriptionTop[7] = {
    404.0f,  // 0 entries (not drawn)
    426.0f,  // 1
    448.0f,  // 2
    471.0f,  // 3 (measured)
    493.0f,  // 4
    516.0f,  // 5
    538.0f,  // 6 (measured)
};
constexpr float kReplayDescriptionHeight = 56.0f;

std::string Utf16ToUtf8ForOverlay(const std::u16string& text) {
  std::string out;
  for (char16_t c : text) {
    const unsigned int cp = static_cast<unsigned int>(c);
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  return out;
}

std::vector<std::string> WrapOverlayText(const std::string& text, ImFont* font, float size_px,
                                         float max_width) {
  std::vector<std::string> lines;
  std::string current;
  std::string word;
  auto flush_word = [&]() {
    if (word.empty()) return;
    const std::string candidate = current.empty() ? word : current + " " + word;
    const float w = font->CalcTextSizeA(size_px, FLT_MAX, 0.0f, candidate.c_str()).x;
    if (!current.empty() && w > max_width) {
      lines.push_back(current);
      current = word;
    } else {
      current = candidate;
    }
    word.clear();
  };
  for (char ch : text) {
    if (ch == ' ') {
      flush_word();
    } else {
      word.push_back(ch);
    }
  }
  flush_word();
  if (!current.empty()) lines.push_back(current);
  if (lines.empty()) lines.push_back(text);
  return lines;
}

using Clock = std::chrono::steady_clock;

std::string FormatTime(double seconds) {
  if (seconds < 0.0) seconds = 0.0;
  const int total_hours = static_cast<int>(seconds / 3600.0);
  char buffer[64];
  if (total_hours > 0) {
    const double after_hours = seconds - total_hours * 3600.0;
    const int minutes = static_cast<int>(after_hours / 60.0);
    const double remaining = after_hours - minutes * 60.0;
    std::snprintf(buffer, sizeof(buffer), "%d:%02d:%06.3f", total_hours, minutes, remaining);
  } else {
    const int total_minutes = static_cast<int>(seconds / 60.0);
    const double remaining = seconds - total_minutes * 60.0;
    std::snprintf(buffer, sizeof(buffer), "%02d:%06.3f", total_minutes, remaining);
  }
  return std::string(buffer);
}

class HudOverlayDialog final : public rex::ui::DialogBase {
 public:
  HudOverlayDialog(rex::ui::IUISystem& ui, bool show_fps, bool show_rta, bool show_igt)
      : ui_(&ui), show_fps_(show_fps), show_rta_(show_rta), show_igt_(show_igt) {}

  bool Draw(ImGuiIO& io) override {
    const Clock::time_point now = Clock::now();
    if (!initialized_) {
      initialized_ = true;
      last_frame_ = now;
      fps_window_start_ = now;
    }
    double raw_delta = std::chrono::duration<double>(now - last_frame_).count();
    last_frame_ = now;
    if (raw_delta < 0.0) raw_delta = 0.0;
    const double clamped_delta = raw_delta > 0.5 ? 0.5 : raw_delta;

    // gcLoadingScreen (class id 399, "LoadingScreens" .ls asset) pointer in this title image:
    // non-zero from loading-screen creation until the map transition finishes. Reading it via the
    // SDK guest memory view is safe from the UI thread and returns 0 when no title is loaded.
    const bool loading_screen = REX_GUEST_LOAD(u32, 0x82814EAC, 0) != 0;
    const bool was_loading =
        g_loading_screen_active.exchange(loading_screen, std::memory_order_relaxed);
    if (loading_screen != was_loading) {
      REXLOG_INFO("MAD3 igt: loading screen {}", loading_screen ? "started" : "ended");
    }

    HandleHotkeys(now);
    {
      // Automatic reset requested by the game hooks (start of a new story on a
      // new save file): zero both timers and make sure they are running.
      const unsigned reset_epoch = g_timer_reset_epoch.load(std::memory_order_relaxed);
      if (reset_epoch != seen_reset_epoch_) {
        seen_reset_epoch_ = reset_epoch;
        ResetTimers();
        REXLOG_INFO("MAD3 igt: speedrun timers reset automatically (new story started)");
      }
    }
    if (timer_running_) {
      // RTA must use the real elapsed time even across long stalls; IGT clamps long hitches so a
      // single frozen frame does not suddenly add seconds of gameplay time.
      rta_seconds_ += raw_delta;
      if (!loading_screen) {
        igt_seconds_ += clamped_delta;
      }
    }

    ++fps_frames_;
    const double fps_window =
        std::chrono::duration<double>(now - fps_window_start_).count();
    if (fps_window >= 0.25) {
      fps_value_ = static_cast<double>(fps_frames_) / fps_window;
      fps_frames_ = 0;
      fps_window_start_ = now;
    }
    if (fps_value_ <= 0.0 && raw_delta > 0.0) {
      fps_value_ = 1.0 / raw_delta;
    }

    if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f) {
      return true;
    }
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    if (draw == nullptr) {
      return true;
    }

    if (show_fps_) {
      char text[64];
      std::snprintf(text, sizeof(text), "FPS %.1f", fps_value_);
      const ImU32 color = fps_value_ >= 29.0   ? IM_COL32(110, 255, 130, 255)
                          : fps_value_ >= 25.0 ? IM_COL32(255, 225, 90, 255)
                                               : IM_COL32(255, 95, 95, 255);
      const ImVec2 pos(10.0f, 8.0f);
      draw->AddText(ImVec2(pos.x + 1.0f, pos.y + 1.0f), IM_COL32(0, 0, 0, 220), text);
      draw->AddText(pos, color, text);
    }

    if (show_rta_ || show_igt_) {
      std::vector<std::pair<std::string, ImU32>> lines;
      if (show_rta_) {
        std::string line = "RTA  " + FormatTime(rta_seconds_);
        if (!timer_running_) line += "  [STOPPED]";
        lines.emplace_back(std::move(line),
                           timer_running_ ? IM_COL32(245, 245, 245, 255)
                                          : IM_COL32(255, 200, 80, 255));
      }
      if (show_igt_) {
        std::string line = "IGT  " + FormatTime(igt_seconds_);
        if (loading_screen) line += "  [LOADING]";
        lines.emplace_back(std::move(line), IM_COL32(150, 225, 255, 255));
      }
      if (!timer_running_) {
        lines.emplace_back("PAUSED - F7 / Back+Start to resume", IM_COL32(255, 200, 80, 255));
      }

      float max_width = 0.0f;
      const float line_height = ImGui::GetTextLineHeight() + 3.0f;
      const float hint_height = ImGui::GetTextLineHeight() + 2.0f;
      for (const auto& line : lines) {
        const float width = ImGui::CalcTextSize(line.first.c_str()).x;
        if (width > max_width) max_width = width;
      }
      const char* hint = "F7 Back+Start: pause/resume   F8 hold LT+RT: reset";
      const float hint_width = ImGui::CalcTextSize(hint).x;
      if (hint_width > max_width) max_width = hint_width;
      const float padding = 8.0f;
      const float box_width = max_width + padding * 2.0f;
      const float box_height =
          padding * 2.0f + line_height * static_cast<float>(lines.size()) + hint_height;
      const float x = io.DisplaySize.x - box_width - 10.0f;
      const float y = 8.0f;
      draw->AddRectFilled(ImVec2(x, y), ImVec2(x + box_width, y + box_height),
                          IM_COL32(0, 0, 0, 150), 5.0f);
      draw->AddRect(ImVec2(x, y), ImVec2(x + box_width, y + box_height),
                    IM_COL32(255, 255, 255, 45), 5.0f);
      float line_y = y + padding;
      for (const auto& line : lines) {
        draw->AddText(ImVec2(x + padding + 1.0f, line_y + 1.0f), IM_COL32(0, 0, 0, 220),
                      line.first.c_str());
        draw->AddText(ImVec2(x + padding, line_y), line.second, line.first.c_str());
        line_y += line_height;
      }
      draw->AddText(ImVec2(x + padding, line_y), IM_COL32(190, 200, 215, 220), hint);
    }

    // Story > Replay mission description: the game's helper-text box clips text
    // wider than one line, so repaint the box interior with the full description.
    {
      std::u16string desc;
      bool desc_visible = false;
      int desc_entries = 3;
      {
        std::lock_guard<std::mutex> lock(g_replay_desc_mutex);
        desc_visible = g_replay_desc_visible;
        desc_entries = g_replay_desc_entries;
        if (desc_visible) desc = g_replay_desc_text;
      }
      ImFont* font = ImGui::GetFont();
      if (desc_visible && desc_entries >= 1 && !desc.empty() && font != nullptr) {
        const std::string utf8 = Utf16ToUtf8ForOverlay(desc);
        const float sx = io.DisplaySize.x / 1280.0f;
        const float sy = io.DisplaySize.y / 720.0f;
        const int idx = desc_entries > 6 ? 6 : (desc_entries < 1 ? 1 : desc_entries);
        const float top = kReplayDescriptionTop[idx];
        const ImVec2 p0(329.0f * sx, top * sy);
        const ImVec2 p1(953.0f * sx, (top + kReplayDescriptionHeight) * sy);
        draw->AddRectFilled(p0, p1, IM_COL32(56, 76, 161, 255));
        draw->AddRectFilled(ImVec2(p0.x, p1.y - 4.0f * sy), p1, IM_COL32(50, 68, 150, 255));
        const float max_w = (p1.x - p0.x) - 20.0f * sx;
        const float max_h = (p1.y - p0.y) - 4.0f * sy;
        static constexpr float kLogicalSizes[] = {24.0f, 22.0f, 20.0f, 18.0f, 16.0f, 14.0f, 12.0f};
        float size_px = 12.0f * sy;
        std::vector<std::string> lines;
        for (float logical : kLogicalSizes) {
          const float candidate_size = logical * sy;
          auto candidate_lines = WrapOverlayText(utf8, font, candidate_size, max_w);
          if (static_cast<float>(candidate_lines.size()) * candidate_size * 1.15f <=
              max_h + 0.5f) {
            size_px = candidate_size;
            lines = std::move(candidate_lines);
            break;
          }
        }
        if (lines.empty()) lines = WrapOverlayText(utf8, font, size_px, max_w);
        const float line_h = size_px * 1.15f;
        const float total_h = static_cast<float>(lines.size()) * line_h;
        float y = p0.y + (p1.y - p0.y - total_h) * 0.5f;
        for (const auto& line : lines) {
          const float w = font->CalcTextSizeA(size_px, FLT_MAX, 0.0f, line.c_str()).x;
          const float x = p0.x + (p1.x - p0.x - w) * 0.5f;
          draw->AddText(font, size_px, ImVec2(x + 2.0f * sx, y + 2.0f * sy),
                        IM_COL32(20, 25, 60, 200), line.c_str());
          draw->AddText(font, size_px, ImVec2(x, y), IM_COL32(250, 250, 250, 255), line.c_str());
          y += line_h;
        }
      }
    }
    return true;
  }

 private:
  void ToggleRunning() { timer_running_ = !timer_running_; }

  void ResetTimers() {
    rta_seconds_ = 0.0;
    igt_seconds_ = 0.0;
    timer_running_ = true;
  }

  void HandleHotkeys(Clock::time_point now) {
#if REX_PLATFORM_WIN32
    const bool focused = ui_ == nullptr || ui_->IsFocused();
    const bool f7 = focused && (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
    const bool f8 = focused && (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (f7 && !f7_down_) ToggleRunning();
    if (f8 && !f8_down_) ResetTimers();
    f7_down_ = f7;
    f8_down_ = f8;
#else
    const bool focused = ui_ == nullptr || ui_->IsFocused();
    bool f7 = false;
    bool f8 = false;
    if (focused) {
      if (rex::hid::IInputSystem* input = REX_INPUT()) {
        using rex::VirtualKey;
        f7 = input->IsKeyDown(VirtualKey::kF7);
        f8 = input->IsKeyDown(VirtualKey::kF8);
      }
    }
    if (f7 && !f7_down_) ToggleRunning();
    if (f8 && !f8_down_) ResetTimers();
    f7_down_ = f7;
    f8_down_ = f8;
#endif
    const bool combo = IsRawBackStartComboHeld();
    if (combo && !combo_down_) ToggleRunning();
    combo_down_ = combo;

    const bool reset_combo = IsRawResetComboHeld();
    if (reset_combo && !reset_down_) {
      reset_combo_start_ = now;
      reset_long_fired_ = false;
    }
    if (reset_combo && !reset_long_fired_ &&
        std::chrono::duration<double>(now - reset_combo_start_).count() >= 1.0) {
      ResetTimers();
      reset_long_fired_ = true;
    }
    reset_down_ = reset_combo;
  }

  rex::ui::IUISystem* ui_ = nullptr;
  bool show_fps_ = false;
  bool show_rta_ = false;
  bool show_igt_ = false;

  bool initialized_ = false;
  Clock::time_point last_frame_{};
  Clock::time_point fps_window_start_{};
  int fps_frames_ = 0;
  double fps_value_ = 0.0;

  bool timer_running_ = true;
  double rta_seconds_ = 0.0;
  double igt_seconds_ = 0.0;
  unsigned seen_reset_epoch_ = 0;

  bool f7_down_ = false;
  bool f8_down_ = false;
  bool combo_down_ = false;
  bool reset_down_ = false;
  bool reset_long_fired_ = false;
  Clock::time_point reset_combo_start_{};
};

}  // namespace

void InitHudOverlay(rex::ui::IUISystem& ui, bool show_fps, bool show_rta, bool show_igt) {
  // Always registered: besides the optional HUD timers it also repaints the
  // Story > Replay mission description box when needed.
  ui.AddDialog(std::make_unique<HudOverlayDialog>(ui, show_fps, show_rta, show_igt));
}

void SetReplayDescriptionOverlay(bool visible, const std::u16string& text, int entry_count) {
  std::lock_guard<std::mutex> lock(g_replay_desc_mutex);
  g_replay_desc_visible = visible;
  g_replay_desc_text = visible ? text : std::u16string();
  g_replay_desc_entries = entry_count;
}

void RequestHudTimerReset() {
  g_timer_reset_epoch.fetch_add(1, std::memory_order_relaxed);
}
