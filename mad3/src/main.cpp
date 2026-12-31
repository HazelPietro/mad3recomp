// Madagascar3 - ReXGlue Recompiled Project

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <rex/platform.h>

#if REX_PLATFORM_WIN32
#include <windows.h>
#include <bcrypt.h>
#include <timeapi.h>
#endif

#include <rex/app/title_app.h>
#include <rex/gpu/graphics_system.h>
#include <rex/input_keys.h>
#include <rex/logging/log_category.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

#include "generated/default/Madagascar3_init.h"
#include "hud_overlay.h"
#include "input_router.h"
#include "recompiled_overlay.h"

namespace {

// F6 opens the Recompiled options menu (input assignment, resolution, graphics).
constexpr std::array<rex::ui::OverlayConfig, 1> kRecompiledOverlays = {{
    {"recompiled",
     rex::KeyChord{rex::VirtualKey::kF6, rex::KeyModifiers::kNone},
     &CreateRecompiledOverlay},
}};

#if REX_PLATFORM_WIN32
constexpr uint64_t kOwnedXexSize = 5545984;
constexpr wchar_t kOwnedXexSha256[] =
    L"38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0";

std::string TrimAscii(std::string value) {
  const char* whitespace = " \t\r\n";
  size_t first = value.find_first_not_of(whitespace);
  if (first == std::string::npos) return {};
  size_t last = value.find_last_not_of(whitespace);
  return value.substr(first, last - first + 1);
}

bool ReadLauncherIsoInfo(std::wstring& isoPath, uint64_t& isoSize, uint64_t& isoMtime,
                         uint64_t& xexOffset) {
  wchar_t modulePath[32768] = L"";
  DWORD moduleLength =
      GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
  if (moduleLength == 0 || moduleLength >= std::size(modulePath)) return false;
  std::ifstream ini(std::filesystem::path(modulePath).parent_path() / L"launcher.ini",
                    std::ios::binary);
  if (!ini) return false;
  std::string pathUtf8;
  std::string sizeText;
  std::string mtimeText;
  std::string offsetText;
  std::string line;
  while (std::getline(ini, line)) {
    line = TrimAscii(line);
    if (line.empty() || line[0] == '#' || line[0] == '[') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = TrimAscii(line.substr(0, eq));
    std::string value = TrimAscii(line.substr(eq + 1));
    if (key == "iso_path") {
      pathUtf8 = value;
    } else if (key == "iso_size") {
      sizeText = value;
    } else if (key == "iso_mtime") {
      mtimeText = value;
    } else if (key == "xex_offset") {
      offsetText = value;
    }
  }
  if (pathUtf8.empty() || sizeText.empty() || mtimeText.empty() || offsetText.empty()) {
    return false;
  }
  int wideLength = MultiByteToWideChar(CP_UTF8, 0, pathUtf8.c_str(),
                                       static_cast<int>(pathUtf8.size()), nullptr, 0);
  if (wideLength <= 0) return false;
  isoPath.assign(static_cast<size_t>(wideLength), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, pathUtf8.c_str(), static_cast<int>(pathUtf8.size()),
                      isoPath.data(), wideLength);
  isoSize = static_cast<uint64_t>(std::strtoull(sizeText.c_str(), nullptr, 10));
  isoMtime = static_cast<uint64_t>(std::strtoull(mtimeText.c_str(), nullptr, 10));
  xexOffset = static_cast<uint64_t>(std::strtoull(offsetText.c_str(), nullptr, 10));
  return xexOffset != 0;
}

bool ReadLauncherHudOptions(bool& fps_counter, bool& rta_timer, bool& igt_timer) {
  wchar_t modulePath[32768] = L"";
  DWORD moduleLength =
      GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
  if (moduleLength == 0 || moduleLength >= std::size(modulePath)) return false;
  std::ifstream ini(std::filesystem::path(modulePath).parent_path() / L"launcher.ini",
                    std::ios::binary);
  if (!ini) return false;
  auto parse_flag = [](const std::string& value) {
    return value == "1" || value == "true" || value == "TRUE" || value == "True";
  };
  std::string line;
  while (std::getline(ini, line)) {
    line = TrimAscii(line);
    if (line.empty() || line[0] == '#' || line[0] == '[') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = TrimAscii(line.substr(0, eq));
    std::string value = TrimAscii(line.substr(eq + 1));
    if (key == "fps_counter") {
      fps_counter = parse_flag(value);
    } else if (key == "rta_timer") {
      rta_timer = parse_flag(value);
    } else if (key == "igt_timer") {
      igt_timer = parse_flag(value);
    }
  }
  return true;
}

bool Sha256Hex(const void* data, size_t length, std::wstring& outHex) {
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  bool ok = false;
  do {
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) break;
    DWORD objectLength = 0;
    DWORD resultLength = 0;
    if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
                          sizeof(objectLength), &resultLength, 0) < 0) {
      break;
    }
    std::vector<UCHAR> object(objectLength);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectLength, nullptr, 0, 0) < 0) break;
    if (BCryptHashData(hash, const_cast<PUCHAR>(static_cast<const UCHAR*>(data)),
                       static_cast<ULONG>(length), 0) < 0) {
      break;
    }
    std::array<UCHAR, 32> digest{};
    if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) break;
    static constexpr wchar_t kHexDigits[] = L"0123456789abcdef";
    outHex.clear();
    outHex.reserve(64);
    for (UCHAR byte : digest) {
      outHex.push_back(kHexDigits[byte >> 4]);
      outHex.push_back(kHexDigits[byte & 0x0F]);
    }
    ok = true;
  } while (false);
  if (hash != nullptr) BCryptDestroyHash(hash);
  if (algorithm != nullptr) BCryptCloseAlgorithmProvider(algorithm, 0);
  return ok;
}

// Direct launches of Madagascar3.exe must prove ownership too: the launcher stores the verified
// ISO path/size/timestamp and executable offset in launcher.ini, and this hashes the game's exact
// default.xex from that ISO again before the title is allowed to boot. Without a verified disc
// there is no way past this check.
bool OwnedDiscVerified() {
  std::wstring isoPath;
  uint64_t cachedSize = 0;
  uint64_t cachedMtime = 0;
  uint64_t xexOffset = 0;
  if (!ReadLauncherIsoInfo(isoPath, cachedSize, cachedMtime, xexOffset)) return false;
  WIN32_FILE_ATTRIBUTE_DATA attributes{};
  if (!GetFileAttributesExW(isoPath.c_str(), GetFileExInfoStandard, &attributes)) return false;
  if ((attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return false;
  uint64_t size =
      (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
  uint64_t mtime = (static_cast<uint64_t>(attributes.ftLastWriteTime.dwHighDateTime) << 32) |
                   attributes.ftLastWriteTime.dwLowDateTime;
  if (size != cachedSize || mtime != cachedMtime) return false;
  if (xexOffset > size || size - xexOffset < kOwnedXexSize) return false;

  HANDLE file = CreateFileW(isoPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER position{};
  position.QuadPart = static_cast<LONGLONG>(xexOffset);
  bool readOk = SetFilePointerEx(file, position, nullptr, FILE_BEGIN) != 0;
  std::vector<BYTE> buffer(static_cast<size_t>(kOwnedXexSize));
  size_t total = 0;
  while (readOk && total < buffer.size()) {
    DWORD chunk = static_cast<DWORD>(
        std::min<size_t>(buffer.size() - total, 8u * 1024u * 1024u));
    DWORD got = 0;
    readOk = ReadFile(file, buffer.data() + total, chunk, &got, nullptr) && got != 0;
    total += got;
  }
  CloseHandle(file);
  if (!readOk || total != buffer.size()) return false;
  std::wstring digest;
  return Sha256Hex(buffer.data(), buffer.size(), digest) && digest == kOwnedXexSha256;
}

#endif

}  // namespace

class Madagascar3App : public rex::app::TitleApp {
 public:
  Madagascar3App() : TitleApp("Madagascar3", GetRecompiledModule()) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
#if REX_PLATFORM_WIN32
    // Ownership guard for direct Madagascar3.exe launches. The launcher verifies the user's
    // Xbox 360 disc image and records it in launcher.ini; the game re-hashes the game's exact
    // default.xex from that ISO on every start. If it is missing or changed, stop before any
    // driver module loads and tell the player to run the launcher.
    if (!OwnedDiscVerified()) {
      MessageBoxW(nullptr,
                  L"Madagascar 3 requires a verified Xbox 360 disc image.\n\n"
                  L"Run Madagascar3Launcher.exe, click \"Locate ISO...\" and select your own "
                  L"Madagascar 3 disc image. Once the launcher verifies it, Play (or a direct "
                  L"launch) will work.\n\n"
                  L"Direct launch is blocked until disc ownership verification succeeds.",
                  L"Madagascar 3 Recompiled - Game disc required", MB_OK | MB_ICONERROR);
      rex::app::RequestShutdown(1);
      return rex::Ok();
    }
#endif

    // Portable layout: the game data lives in an "assets" folder next to the exe.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "title.game_root",
                                  "{app.root}/assets"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "ui.title",
                                  "Madagascar 3: The Video Game Recompiled"));

    // The keyboard is handled by our own input router (both players, assignable), so the
    // runtime's single keyboard gamepad is disabled; real gamepads still come from ReXGlue.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "hid.mnk_mode", "false"));

    // Performance defaults. Simulation advances at a fixed 30 Hz independently of rendered
    // frames; the FPS cap limits presented frames (30/60/120/240 or 0 = unlocked). Vulkan plus
    // an 854x480 internal render mode keeps the integrated GPU under its limit; the frame is
    // presented at the window size (1280x720 by default). Every value here is a title-layer
    // default, so Madagascar3.toml, environment variables, the command line and the in-game F6
    // options menu can override it.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "gpu.driver", "vulkan"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "gpu.frame_limit", "30"));
    // The guest vblank/present limiter must stay out of the way: the launcher/F6 FPS cap
    // (guest present pacing) and the fixed 30 Hz simulation schedule control the rates.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "gpu.vsync", "false"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "gpu.anisotropic_override", "1"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "ui.fullscreen", "false"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "ui.window_width", "1280"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "ui.window_height", "720"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "ui.video_mode_width", "854"));
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "ui.video_mode_height", "480"));
    // Move the runtime's standard achievements overlay off F7 so F7 belongs to the MAD3 timer HUD.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "ui.bind.achievements", "F12"));
    return rex::Ok();
  }

  rex::Result<void> OnInit() override {
    REX_TRY_VOID(rex::app::TitleApp::OnInit());
#if REX_PLATFORM_WIN32
    // 1 ms timer resolution so the guest present pacer can hit 60/120/240 Hz
    // instead of rounding sleeps up to the default 15.6 ms tick.
    timeBeginPeriod(1);
#endif

    // Enforce at runtime as well: an older Madagascar3.toml may still contain
    // gpu.vsync = true, which would leave the title pinned to 30 fps by vblank.
    if (auto vsync_off =
            REX_SETTINGS().SetText(rex::SettingLayer::kRuntime, "gpu.vsync", "false");
        !vsync_off) {
      REXLOG_WARN("Mad3 options: could not disable gpu.vsync: {}",
                  vsync_off.error().message);
    }

    // Register the in-game options menu (toggle: F6, saved as ui.bind.recompiled).
    if (auto added = GetUI().AddOverlays(kRecompiledOverlays); !added) {
      REXLOG_WARN("Mad3 options: could not register overlay: {}", added.error().message);
    }

    // Input routing for Player 1-4: keyboard 1/2 and controller 1-4, assigned in the F6 menu.
    // input.ini lives next to Madagascar3.toml.
    std::filesystem::path config_file = REX_PATHS().config_file.Get();
    InitInputRouter(&GetInput(), config_file.parent_path() / "input.ini");

    // Log the presented frame rate every five seconds for diagnostics.
    perf_thread_ = std::jthread([](std::stop_token stop) {
      int ticks = 0;
      while (!stop.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (++ticks < 50) {
          continue;
        }
        ticks = 0;
        if (rex::gpu::IGraphicsSystem* graphics = REX_GRAPHICS()) {
          const rex::gpu::FrameStats stats = graphics->GetFrameStats();
          if (stats.frame_count != 0 && stats.fps > 0.0 && stats.frame_time_ms > 0.0) {
            REXLOG_INFO("MAD3 perf: {:.1f} fps, {:.2f} ms/frame, {} frames", stats.fps,
                        stats.frame_time_ms, stats.frame_count);
          }
        }
      }
    });
    return rex::Ok();
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    // Keep the guest vblank limiter disabled across title reloads as well.
    REX_TRY_VOID(REX_SETTINGS().SetText(rex::SettingLayer::kRuntime, "gpu.vsync", "false"));
    REX_TRY_VOID(rex::app::TitleApp::OnTitleLaunch(title));
#if REX_PLATFORM_WIN32
    // Re-add on every title launch: unloading/restarting the title cancels owned ImGui dialogs,
    // so adding it only in OnInit would lose the HUD after a restart or title reload.
    bool hud_fps = false;
    bool hud_rta = false;
    bool hud_igt = false;
    ReadLauncherHudOptions(hud_fps, hud_rta, hud_igt);
    if (hud_fps || hud_rta || hud_igt) {
      InitHudOverlay(GetUI(), hud_fps, hud_rta, hud_igt);
      REXLOG_INFO("MAD3 hud: FPS counter={}, RTA timer={}, IGT timer={}", hud_fps, hud_rta,
                  hud_igt);
    }
#endif
    return rex::Ok();
  }

  void OnShutdown() override {
    if (perf_thread_.joinable()) {
      perf_thread_.request_stop();
      perf_thread_.join();
    }
    ShutdownInputRouter();
    rex::app::TitleApp::OnShutdown();
#if REX_PLATFORM_WIN32
    timeEndPeriod(1);
#endif
  }

 private:
  std::jthread perf_thread_;
};

REX_TITLE_APP(Madagascar3App)
