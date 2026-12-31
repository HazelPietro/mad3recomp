// Madagascar 3: The Video Game Recompiled - pre-launch launcher.
//
// Mirrors the in-game F6 options, verifies that the selected Xbox 360 disc image really is
// Madagascar 3 (Title ID 44500801), and launches Madagascar3.exe.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <bcrypt.h>
#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr wchar_t kWindowTitle[] = L"Madagascar 3 Recompiled Launcher";
constexpr wchar_t kGameTitle[] = L"Madagascar 3: The Video Game Recompiled";
constexpr wchar_t kXexSha256[] =
    L"38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0";
constexpr uint64_t kXexSize = 5545984;

// First 64 bytes of the game's default.xex (XEX2 header, Title ID 44500801 build).
constexpr BYTE kXexPrefix[64] = {
    0x58, 0x45, 0x58, 0x32, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x90, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x02, 0xff, 0x00, 0x00, 0x0f, 0x7c,
    0x00, 0x00, 0x03, 0xff, 0x00, 0x00, 0x0f, 0x90, 0x00, 0x01, 0x01, 0x00, 0x82, 0x2c, 0x1f, 0x50,
    0x00, 0x01, 0x02, 0x01, 0x82, 0x00, 0x00, 0x00, 0x00, 0x01, 0x03, 0xff, 0x00, 0x00, 0x1a, 0x1c,
};

enum ControlId : int {
  IDC_ISO_PATH = 101,
  IDC_BROWSE_ISO = 102,
  IDC_ISO_STATUS = 103,
  IDC_PLAYER1 = 110,
  IDC_PLAYER2 = 111,
  IDC_WINDOW_SIZE = 120,
  IDC_FULLSCREEN = 121,
  IDC_RENDER_RES = 122,
  IDC_ANISO = 123,
  IDC_FXAA = 124,
  IDC_SCALE = 125,
  IDC_DITHER = 126,
  IDC_FPS_COUNTER = 127,
  IDC_RTA_TIMER = 128,
  IDC_IGT_TIMER = 129,
  IDC_PLAY = 130,
  IDC_EXIT = 131,
  IDC_BOTTOM_STATUS = 132,
  IDC_FPS_LIMIT = 133,
  IDC_SCALE_FPS = 134,
};

constexpr UINT WM_APP_VERIFY_STORED = WM_APP + 1;

struct ResolutionOption {
  int width;
  int height;
  const wchar_t* label;
};

constexpr ResolutionOption kRenderResolutions[] = {
    {854, 480, L"854 x 480 - Performance (default)"},
    {960, 540, L"960 x 540 - Balanced"},
    {1280, 720, L"1280 x 720 - HD"},
    {1600, 900, L"1600 x 900"},
    {1920, 1080, L"1920 x 1080 - Full HD (fast GPU)"},
    {2560, 1440, L"2560 x 1440 - QHD"},
    {3200, 1800, L"3200 x 1800 - 1800p"},
    {3840, 2160, L"3840 x 2160 - 4K UHD (very high GPU load)"},
};

constexpr ResolutionOption kWindowSizes[] = {
    {960, 540, L"960 x 540 - Performance"},
    {1280, 720, L"1280 x 720"},
    {1600, 900, L"1600 x 900"},
    {1920, 1080, L"1920 x 1080"},
    {2560, 1440, L"2560 x 1440 - QHD"},
    {3200, 1800, L"3200 x 1800 - 1800p"},
    {3840, 2160, L"3840 x 2160 - 4K UHD"},
};

constexpr const wchar_t* kInputLabels[] = {
    L"Auto", L"Keyboard 1", L"Keyboard 2", L"Controller 1", L"Controller 2",
    L"Controller 3", L"Controller 4", L"None",
};
constexpr const char* kInputValues[] = {
    "auto", "keyboard1", "keyboard2", "controller1", "controller2",
    "controller3", "controller4", "none",
};
constexpr int kInputCount = static_cast<int>(std::size(kInputLabels));

constexpr const wchar_t* kAnisoLabels[] = {
    L"1x (fastest, default)", L"2x", L"4x", L"8x", L"16x (best)"};
constexpr int kAnisoValues[] = {1, 2, 3, 4, 5};

constexpr const wchar_t* kFxaaLabels[] = {L"Off", L"FXAA", L"FXAA Extreme"};
constexpr const char* kFxaaValues[] = {"none", "fxaa", "fxaa_extreme"};

constexpr const wchar_t* kScaleLabels[] = {L"1x (native, default)", L"2x (4x pixels, slow)"};
constexpr int kScaleValues[] = {1, 2};

constexpr const wchar_t* kFpsLimitLabels[] = {L"30", L"60", L"120", L"240", L"Unlocked"};
constexpr const char* kFpsLimitValues[] = {"30.0", "60.0", "120.0", "240.0", "0.0"};
constexpr double kFpsLimitNumbers[] = {30.0, 60.0, 120.0, 240.0, 0.0};
constexpr int kFpsLimitCount = static_cast<int>(std::size(kFpsLimitLabels));

struct AppState {
  HWND hwnd = nullptr;
  HWND editIso = nullptr;
  HWND btnBrowse = nullptr;
  HWND lblIsoStatus = nullptr;
  HWND comboPlayers[4] = {};
  HWND comboWindow = nullptr;
  HWND chkFullscreen = nullptr;
  HWND comboRender = nullptr;
  HWND comboFpsLimit = nullptr;
  HWND comboAniso = nullptr;
  HWND comboFxaa = nullptr;
  HWND comboScale = nullptr;
  HWND chkDither = nullptr;
  HWND chkScaleFps = nullptr;
  HWND chkFps = nullptr;
  HWND chkRta = nullptr;
  HWND chkIgt = nullptr;
  HWND btnPlay = nullptr;
  HWND btnExit = nullptr;
  HWND lblBottom = nullptr;

  HFONT font = nullptr;
  HFONT fontBanner = nullptr;
  HFONT fontBannerSub = nullptr;
  int dpi = 96;

  fs::path exeDir;
  fs::path configPath;
  fs::path inputPath;
  fs::path launcherIniPath;

  // Verified disc state.
  bool isoVerified = false;
  std::wstring isoPath;
  uint64_t isoSize = 0;
  uint64_t isoMtime = 0;
  uint64_t xexOffset = 0;
  int isoStatusKind = 0;  // 0 neutral, 1 ok, 2 error
  std::wstring isoStatusText;

  // Settings preserved from Madagascar3.toml.
  std::string driver = "vulkan";
  // Kept off: the FPS cap option paces presents and the game simulation runs at 30 Hz.
  bool vsync = false;
  std::string hidDrivers = "sdl3,xinput";
  bool mnkMode = false;

  // Selections loaded from config / input.ini (all players Auto by default).
  int playerInput[4] = {0, 0, 0, 0};
  int windowIdx = 0;
  int renderIdx = 0;
  int anisoIdx = 0;
  int fxaaIdx = 1;
  int scaleIdx = 0;
  int fpsLimitIdx = 0;
  bool fullscreen = false;
  bool dither = false;
  bool scaleInternalForFps = true;

  // On-screen tools written to launcher.ini and read by the game.
  bool fpsCounter = false;
  bool rtaTimer = false;
  bool igtTimer = false;
};

AppState g;

int S(int value) { return MulDiv(value, g.dpi, 96); }

std::wstring Utf8ToWide(const std::string& value) {
  if (value.empty()) return {};
  int len = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), out.data(), len);
  return out;
}

std::string WideToUtf8(const std::wstring& value) {
  if (value.empty()) return {};
  int len = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0,
                                nullptr, nullptr);
  std::string out(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), out.data(), len,
                      nullptr, nullptr);
  return out;
}

std::string Trim(std::string value) {
  const char* whitespace = " \t\r\n";
  size_t first = value.find_first_not_of(whitespace);
  if (first == std::string::npos) return {};
  size_t last = value.find_last_not_of(whitespace);
  return value.substr(first, last - first + 1);
}

std::string ReadTextFile(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string text = ss.str();
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
    text.erase(0, 3);
  }
  return text;
}

bool WriteTextFile(const fs::path& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  return static_cast<bool>(out);
}

bool ParseBool(const std::string& value, bool fallback) {
  if (value == "true" || value == "1") return true;
  if (value == "false" || value == "0") return false;
  return fallback;
}

int ParseInt(const std::string& value, int fallback) {
  char* end = nullptr;
  long parsed = std::strtol(value.c_str(), &end, 10);
  if (end == value.c_str()) return fallback;
  return static_cast<int>(parsed);
}

uint64_t ParseU64(const std::string& value, uint64_t fallback = 0) {
  char* end = nullptr;
  unsigned long long parsed = std::strtoull(value.c_str(), &end, 10);
  if (end == value.c_str()) return fallback;
  return static_cast<uint64_t>(parsed);
}

int FindResolutionIndex(int width, int height, const ResolutionOption* options, int count) {
  for (int i = 0; i < count; ++i) {
    if (options[i].width == width && options[i].height == height) return i;
  }
  return 0;
}

int FindFpsLimitIndex(const std::string& value) {
  char* end = nullptr;
  double parsed = std::strtod(value.c_str(), &end);
  if (end == value.c_str()) return 0;
  for (int i = 0; i < kFpsLimitCount; ++i) {
    if (parsed == kFpsLimitNumbers[i]) return i;
  }
  // Treat any unknown positive value as locked to the nearest supported cap;
  // missing/non-positive values use the 30 fps default.
  if (parsed <= 0.0) return kFpsLimitCount - 1;
  int best = 0;
  double best_diff = parsed > kFpsLimitNumbers[0] ? parsed - kFpsLimitNumbers[0]
                                                  : kFpsLimitNumbers[0] - parsed;
  for (int i = 1; i < kFpsLimitCount - 1; ++i) {
    double diff = parsed > kFpsLimitNumbers[i] ? parsed - kFpsLimitNumbers[i]
                                               : kFpsLimitNumbers[i] - parsed;
    if (diff < best_diff) {
      best = i;
      best_diff = diff;
    }
  }
  return best;
}

std::wstring Win32ErrorText(DWORD error) {
  wchar_t* buffer = nullptr;
  DWORD length = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<LPWSTR>(&buffer), 0,
      nullptr);
  std::wstring text;
  if (length != 0 && buffer != nullptr) {
    text.assign(buffer, length);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) {
      text.pop_back();
    }
  } else {
    text = L"error " + std::to_wstring(error);
  }
  if (buffer != nullptr) LocalFree(buffer);
  return text;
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

bool ReadAt(HANDLE file, uint64_t offset, void* destination, size_t length) {
  LARGE_INTEGER position{};
  position.QuadPart = static_cast<LONGLONG>(offset);
  if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN)) return false;
  BYTE* out = static_cast<BYTE*>(destination);
  size_t remaining = length;
  while (remaining > 0) {
    DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 8u * 1024u * 1024u));
    DWORD got = 0;
    if (!ReadFile(file, out, chunk, &got, nullptr) || got == 0) return false;
    out += got;
    remaining -= got;
  }
  return true;
}

bool HashXexAt(HANDLE file, uint64_t fileSize, uint64_t offset, std::wstring& digestOut) {
  if (offset > fileSize || fileSize - offset < kXexSize) return false;
  std::vector<BYTE> buffer(static_cast<size_t>(kXexSize));
  if (!ReadAt(file, offset, buffer.data(), buffer.size())) return false;
  return Sha256Hex(buffer.data(), buffer.size(), digestOut) && digestOut == kXexSha256;
}

bool ScanIsoForGameExecutable(HANDLE file, uint64_t fileSize, uint64_t& offsetOut,
                              std::wstring& errorOut) {
  constexpr size_t kBlockSize = 4u * 1024u * 1024u;
  constexpr size_t kPrefixLength = sizeof(kXexPrefix);
  std::vector<BYTE> buffer(kBlockSize);
  uint64_t position = 0;
  while (position + kPrefixLength <= fileSize) {
    size_t toRead = static_cast<size_t>(std::min<uint64_t>(kBlockSize, fileSize - position));
    if (toRead < kPrefixLength) break;
    if (!ReadAt(file, position, buffer.data(), toRead)) {
      errorOut = L"Could not read the selected disc image: " + Win32ErrorText(GetLastError());
      return false;
    }
    size_t index = 0;
    while (index + kPrefixLength <= toRead) {
      void* found = std::memchr(buffer.data() + index, kXexPrefix[0], toRead - index - kPrefixLength + 1);
      if (found == nullptr) break;
      index = static_cast<size_t>(static_cast<BYTE*>(found) - buffer.data());
      if (std::memcmp(found, kXexPrefix, kPrefixLength) == 0) {
        uint64_t candidate = position + index;
        std::wstring digest;
        if (HashXexAt(file, fileSize, candidate, digest)) {
          offsetOut = candidate;
          return true;
        }
      }
      ++index;
    }
    if (position + toRead >= fileSize) break;
    uint64_t next = position + toRead - (kPrefixLength - 1);
    if (next <= position) break;
    position = next;
  }
  return false;
}

void LoadLauncherIni() {
  std::string text = ReadTextFile(g.launcherIniPath);
  std::map<std::string, std::string> values;
  std::istringstream stream(text);
  std::string line;
  while (std::getline(stream, line)) {
    line = Trim(line);
    if (line.empty() || line[0] == '#' || line[0] == '[') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    values[Trim(line.substr(0, eq))] = Trim(line.substr(eq + 1));
  }
  auto get = [&](const char* key) -> std::string {
    auto it = values.find(key);
    return it == values.end() ? std::string() : it->second;
  };
  std::string path = get("iso_path");
  g.isoPath = Utf8ToWide(path);
  g.isoSize = ParseU64(get("iso_size"));
  g.isoMtime = ParseU64(get("iso_mtime"));
  g.xexOffset = ParseU64(get("xex_offset"));
  g.fpsCounter = ParseBool(get("fps_counter"), false);
  g.rtaTimer = ParseBool(get("rta_timer"), false);
  g.igtTimer = ParseBool(get("igt_timer"), false);
}

void SaveLauncherIni() {
  if (g.chkFps != nullptr) {
    g.fpsCounter = SendMessageW(g.chkFps, BM_GETCHECK, 0, 0) == BST_CHECKED;
  }
  if (g.chkRta != nullptr) {
    g.rtaTimer = SendMessageW(g.chkRta, BM_GETCHECK, 0, 0) == BST_CHECKED;
  }
  if (g.chkIgt != nullptr) {
    g.igtTimer = SendMessageW(g.chkIgt, BM_GETCHECK, 0, 0) == BST_CHECKED;
  }
  std::ostringstream out;
  out << "# Madagascar 3 Recompiled launcher state\n";
  out << "[launcher]\n";
  out << "iso_path=" << WideToUtf8(g.isoPath) << "\n";
  out << "iso_size=" << g.isoSize << "\n";
  out << "iso_mtime=" << g.isoMtime << "\n";
  out << "xex_offset=" << g.xexOffset << "\n";
  out << "fps_counter=" << (g.fpsCounter ? 1 : 0) << "\n";
  out << "rta_timer=" << (g.rtaTimer ? 1 : 0) << "\n";
  out << "igt_timer=" << (g.igtTimer ? 1 : 0) << "\n";
  WriteTextFile(g.launcherIniPath, out.str());
}

void LoadConfig() {
  std::string text = ReadTextFile(g.configPath);
  std::map<std::string, std::string> cfg;
  std::istringstream stream(text);
  std::string line;
  std::string section;
  while (std::getline(stream, line)) {
    line = Trim(line);
    if (line.empty() || line[0] == '#') continue;
    if (line.front() == '[' && line.back() == ']') {
      section = Trim(line.substr(1, line.size() - 2));
      continue;
    }
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = Trim(line.substr(0, eq));
    std::string value = Trim(line.substr(eq + 1));
    if (value.size() >= 2 &&
        ((value.front() == '\'' && value.back() == '\'') ||
         (value.front() == '"' && value.back() == '"'))) {
      value = value.substr(1, value.size() - 2);
    }
    cfg[section + "." + key] = value;
  }
  auto get = [&](const char* key, const char* fallback) -> std::string {
    auto it = cfg.find(key);
    return it == cfg.end() ? std::string(fallback) : it->second;
  };

  g.driver = get("gpu.driver", "vulkan");
  if (g.driver != "vulkan" && g.driver != "d3d12") g.driver = "vulkan";
  g.vsync = false;  // always disabled by the game; ignore old true in existing configs
  g.fpsLimitIdx = FindFpsLimitIndex(get("gpu.frame_limit", "30"));
  g.scaleInternalForFps =
      ParseBool(get("mad3.scale_internal_resolution_for_fps", "true"), true);
  g.hidDrivers = get("hid.drivers", "sdl3,xinput");
  g.mnkMode = ParseBool(get("hid.mnk_mode", "false"), false);

  int aniso = ParseInt(get("gpu.anisotropic_override", "1"), 1);
  g.anisoIdx = std::clamp(aniso - 1, 0, 4);
  if (aniso < 1) g.anisoIdx = 0;

  int scale = ParseInt(get("gpu.resolution_scale_x", "1"), 1);
  g.scaleIdx = scale >= 2 ? 1 : 0;

  std::string fxaa = get("gpu.xenos.swap_post_effect", "fxaa");
  g.fxaaIdx = 1;
  for (int i = 0; i < 3; ++i) {
    if (fxaa == kFxaaValues[i]) g.fxaaIdx = i;
  }
  g.dither = ParseBool(get("gpu.xenos.present_dither", "false"), false);

  g.fullscreen = ParseBool(get("ui.fullscreen", "false"), false);
  int windowWidth = ParseInt(get("ui.window_width", "1280"), 1280);
  int windowHeight = ParseInt(get("ui.window_height", "720"), 720);
  int renderWidth = ParseInt(get("ui.video_mode_width", "854"), 854);
  int renderHeight = ParseInt(get("ui.video_mode_height", "480"), 480);
  g.windowIdx = FindResolutionIndex(windowWidth, windowHeight, kWindowSizes,
                                    static_cast<int>(std::size(kWindowSizes)));
  g.renderIdx = FindResolutionIndex(renderWidth, renderHeight, kRenderResolutions,
                                    static_cast<int>(std::size(kRenderResolutions)));
}

void LoadInput() {
  std::string text = ReadTextFile(g.inputPath);
  std::istringstream stream(text);
  std::string line;
  while (std::getline(stream, line)) {
    line = Trim(line);
    if (line.empty() || line[0] == '#') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = Trim(line.substr(0, eq));
    std::string value = Trim(line.substr(eq + 1));
    int player = -1;
    if (key.size() == 2 && key[0] == 'p' && key[1] >= '1' && key[1] <= '4') {
      player = key[1] - '1';
    }
    if (player < 0) continue;
    for (int i = 0; i < kInputCount; ++i) {
      if (value == kInputValues[i]) {
        g.playerInput[player] = i;
        break;
      }
    }
  }
  // Player 3 and 4 slots are not used by this game (two-player co-op); keep them on Auto.
  g.playerInput[2] = 0;
  g.playerInput[3] = 0;
}

struct TomlSection {
  std::string name;
  std::vector<std::string> lines;
};

struct TomlUpdate {
  const char* section;
  const char* key;
  std::string value;
  bool applied = false;
};

// Merge known settings into the existing TOML so keys written by F6 or hand edits (for example
// ui.bind.recompiled) are never dropped.
std::string MergeToml(const std::string& existing, std::vector<TomlUpdate>& updates) {
  std::vector<TomlSection> sections;
  sections.push_back({"", {}});
  std::string currentSection;
  size_t start = 0;
  while (start <= existing.size()) {
    size_t end = existing.find('\n', start);
    bool last = end == std::string::npos;
    std::string line = last ? existing.substr(start) : existing.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::string trimmed = Trim(line);
    if (trimmed.size() >= 2 && trimmed.front() == '[' && trimmed.back() == ']' &&
        (trimmed.size() < 2 || trimmed[1] != '[')) {
      currentSection = Trim(trimmed.substr(1, trimmed.size() - 2));
      sections.push_back({currentSection, {}});
    } else {
      if (!trimmed.empty() && trimmed[0] != '#' && trimmed[0] != '[') {
        size_t eq = trimmed.find('=');
        if (eq != std::string::npos) {
          std::string key = Trim(trimmed.substr(0, eq));
          for (TomlUpdate& update : updates) {
            if (!update.applied && currentSection == update.section && key == update.key) {
              line = key + " = " + update.value;
              update.applied = true;
              break;
            }
          }
        }
      }
      sections.back().lines.push_back(line);
    }
    if (last) break;
    start = end + 1;
  }

  for (TomlUpdate& update : updates) {
    if (update.applied) continue;
    auto it = std::find_if(sections.begin(), sections.end(),
                           [&](const TomlSection& section) { return section.name == update.section; });
    if (it == sections.end()) {
      sections.push_back({update.section, {}});
      it = std::prev(sections.end());
    }
    it->lines.push_back(std::string(update.key) + " = " + update.value);
    update.applied = true;
  }

  std::string out;
  for (const TomlSection& section : sections) {
    if (!section.name.empty()) {
      if (!out.empty() && out.back() != '\n') out.push_back('\n');
      // Separate sections with exactly one blank line.
      if (out.size() >= 2 && out[out.size() - 2] != '\n') out.push_back('\n');
      out += "[" + section.name + "]\n";
    }
    for (const std::string& line : section.lines) {
      out += line;
      out.push_back('\n');
    }
  }
  return out;
}

bool WriteSettings() {
  // Persist the player's choices, merging into the existing TOML so keys written by F6 or hand
  // edits survive.
  int scale = kScaleValues[g.scaleIdx];
  std::vector<TomlUpdate> updates = {
      {"gpu", "anisotropic_override", std::to_string(kAnisoValues[g.anisoIdx])},
      {"gpu", "driver", "'" + g.driver + "'"},
      {"gpu", "frame_limit", kFpsLimitValues[g.fpsLimitIdx]},
      {"gpu", "resolution_scale_x", std::to_string(scale)},
      {"gpu", "resolution_scale_y", std::to_string(scale)},
      {"gpu", "vsync", g.vsync ? "true" : "false"},
      {"gpu.xenos", "present_dither", g.dither ? "true" : "false"},
      {"gpu.xenos", "swap_post_effect", std::string("'") + kFxaaValues[g.fxaaIdx] + "'"},
      {"hid", "drivers", "'" + g.hidDrivers + "'"},
      {"hid", "mnk_mode", g.mnkMode ? "true" : "false"},
      {"mad3", "scale_internal_resolution_for_fps", g.scaleInternalForFps ? "true" : "false"},
      {"ui", "fullscreen", g.fullscreen ? "true" : "false"},
      {"ui", "title", "'Madagascar 3: The Video Game Recompiled'"},
      {"ui", "video_mode_height", std::to_string(kRenderResolutions[g.renderIdx].height)},
      {"ui", "video_mode_width", std::to_string(kRenderResolutions[g.renderIdx].width)},
      {"ui", "window_height", std::to_string(kWindowSizes[g.windowIdx].height)},
      {"ui", "window_width", std::to_string(kWindowSizes[g.windowIdx].width)},
      // Xbox achievements are disabled; keep the runtime achievements overlay unbound.
      {"ui.bind", "achievements", "''"},
  };
  std::string existing = ReadTextFile(g.configPath);
  return WriteTextFile(g.configPath, MergeToml(existing, updates));
}

bool WriteInputIni() {
  std::ostringstream out;
  out << "# Madagascar 3 Recompiled input assignment\n";
  out << "# Values: auto, keyboard1, keyboard2, controller1..controller4, none\n";
  out << "p1 = " << kInputValues[g.playerInput[0]] << "\n";
  out << "p2 = " << kInputValues[g.playerInput[1]] << "\n";
  out << "p3 = auto\n";
  out << "p4 = auto\n";
  return WriteTextFile(g.inputPath, out.str());
}

void SetIsoStatus(HWND hwnd, int kind, const std::wstring& text) {
  g.isoStatusKind = kind;
  g.isoStatusText = text;
  if (g.lblIsoStatus != nullptr) {
    SetWindowTextW(g.lblIsoStatus, text.c_str());
    InvalidateRect(g.lblIsoStatus, nullptr, TRUE);
  }
  (void)hwnd;
}

void SyncFromControls(HWND hwnd) {
  for (int i = 0; i < 2; ++i) {
    int sel = static_cast<int>(SendMessageW(g.comboPlayers[i], CB_GETCURSEL, 0, 0));
    if (sel >= 0 && sel < kInputCount) g.playerInput[i] = sel;
  }
  g.playerInput[2] = 0;
  g.playerInput[3] = 0;
  int sel = static_cast<int>(SendMessageW(g.comboWindow, CB_GETCURSEL, 0, 0));
  if (sel >= 0 && sel < static_cast<int>(std::size(kWindowSizes))) g.windowIdx = sel;
  sel = static_cast<int>(SendMessageW(g.comboRender, CB_GETCURSEL, 0, 0));
  if (sel >= 0 && sel < static_cast<int>(std::size(kRenderResolutions))) g.renderIdx = sel;
  sel = static_cast<int>(SendMessageW(g.comboFpsLimit, CB_GETCURSEL, 0, 0));
  if (sel >= 0 && sel < kFpsLimitCount) g.fpsLimitIdx = sel;
  sel = static_cast<int>(SendMessageW(g.comboAniso, CB_GETCURSEL, 0, 0));
  if (sel >= 0 && sel < 5) g.anisoIdx = sel;
  sel = static_cast<int>(SendMessageW(g.comboFxaa, CB_GETCURSEL, 0, 0));
  if (sel >= 0 && sel < 3) g.fxaaIdx = sel;
  sel = static_cast<int>(SendMessageW(g.comboScale, CB_GETCURSEL, 0, 0));
  if (sel >= 0 && sel < 2) g.scaleIdx = sel;
  g.fullscreen = SendDlgItemMessageW(hwnd, IDC_FULLSCREEN, BM_GETCHECK, 0, 0) == BST_CHECKED;
  g.dither = SendDlgItemMessageW(hwnd, IDC_DITHER, BM_GETCHECK, 0, 0) == BST_CHECKED;
  g.scaleInternalForFps =
      SendDlgItemMessageW(hwnd, IDC_SCALE_FPS, BM_GETCHECK, 0, 0) == BST_CHECKED;
  g.fpsCounter = SendDlgItemMessageW(hwnd, IDC_FPS_COUNTER, BM_GETCHECK, 0, 0) == BST_CHECKED;
  g.rtaTimer = SendDlgItemMessageW(hwnd, IDC_RTA_TIMER, BM_GETCHECK, 0, 0) == BST_CHECKED;
  g.igtTimer = SendDlgItemMessageW(hwnd, IDC_IGT_TIMER, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

bool VerifyIso(HWND hwnd, const std::wstring& path) {
  if (path.empty()) {
    g.isoVerified = false;
    SetIsoStatus(hwnd, 2, L"Not verified: locate your Madagascar 3 Xbox 360 disc image (.iso).");
    if (g.btnPlay != nullptr) EnableWindow(g.btnPlay, FALSE);
    return false;
  }

  SetIsoStatus(hwnd, 0, L"Checking disc image ownership (Madagascar 3, Title ID 44500801) ...");
  HCURSOR oldCursor = SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32514)));
  UpdateWindow(hwnd);

  bool ok = false;
  std::wstring message;
  uint64_t size = 0;
  uint64_t mtime = 0;
  uint64_t foundOffset = 0;

  WIN32_FILE_ATTRIBUTE_DATA attributes{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes)) {
    message = L"Not verified: cannot open the selected file: " + Win32ErrorText(GetLastError());
  } else if ((attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    message = L"Not verified: the selected path is a folder, not an Xbox 360 ISO file.";
  } else {
    size = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
    mtime = (static_cast<uint64_t>(attributes.ftLastWriteTime.dwHighDateTime) << 32) |
            attributes.ftLastWriteTime.dwLowDateTime;
    if (size < kXexSize) {
      message = L"Not verified: this file is too small to be a Madagascar 3 Xbox 360 disc image.";
    } else {
      HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (file == INVALID_HANDLE_VALUE) {
        message = L"Not verified: cannot read the selected file: " + Win32ErrorText(GetLastError());
      } else {
        // Fast path: same path, size and timestamp as the previously verified disc. Re-hash the
        // game executable at the recorded offset every launch so the check stays meaningful.
        bool cached = false;
        if (!g.isoPath.empty() && _wcsicmp(g.isoPath.c_str(), path.c_str()) == 0 &&
            g.isoSize == size && g.isoMtime == mtime && g.xexOffset != 0) {
          std::wstring digest;
          cached = HashXexAt(file, size, g.xexOffset, digest);
          if (cached) foundOffset = g.xexOffset;
        }
        if (cached) {
          ok = true;
        } else {
          SetIsoStatus(hwnd, 0, L"Scanning disc image for the Madagascar 3 game executable ...");
          UpdateWindow(hwnd);
          std::wstring scanError;
          if (ScanIsoForGameExecutable(file, size, foundOffset, scanError)) {
            ok = true;
          } else if (!scanError.empty()) {
            message = L"Not verified: " + scanError;
          } else {
            message = L"Not verified: this disc image does not contain Madagascar 3 (Title ID 44500801).";
          }
        }
        CloseHandle(file);
      }
    }
  }

  SetCursor(oldCursor);
  if (ok) {
    g.isoVerified = true;
    g.isoPath = path;
    g.isoSize = size;
    g.isoMtime = mtime;
    g.xexOffset = foundOffset;
    SetWindowTextW(g.editIso, path.c_str());
    SetIsoStatus(hwnd, 1, L"Verified: Madagascar 3: The Video Game (Xbox 360, Title ID 44500801).");
    if (g.btnPlay != nullptr) EnableWindow(g.btnPlay, TRUE);
    SaveLauncherIni();
  } else {
    g.isoVerified = false;
    SetIsoStatus(hwnd, 2, message);
    if (g.btnPlay != nullptr) EnableWindow(g.btnPlay, FALSE);
  }
  return ok;
}

void PopulateCombo(HWND combo, const wchar_t* const* labels, int count, int selection) {
  for (int i = 0; i < count; ++i) {
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(labels[i]));
  }
  SendMessageW(combo, CB_SETCURSEL, selection, 0);
}

void CreateControls(HWND hwnd) {
  HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE));

  auto create = [&](const wchar_t* cls, const wchar_t* text, DWORD style, DWORD exStyle, int id,
                    int x, int y, int w, int h) -> HWND {
    return CreateWindowExW(exStyle, cls, text, style | WS_CHILD | WS_VISIBLE, S(x), S(y), S(w), S(h),
                           hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
  };

  const DWORD groupStyle = BS_GROUPBOX;
  const DWORD staticStyle = SS_LEFT;
  const DWORD comboStyle = CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP;

  // Group boxes first so they stay behind the controls.
  create(L"BUTTON", L"Game disc ownership check", groupStyle, 0, 0, 16, 76, 748, 88);
  create(L"BUTTON", L"Players and controls (same as the F6 menu)", groupStyle, 0, 0, 16, 172, 748, 102);
  create(L"BUTTON", L"Resolution and display", groupStyle, 0, 0, 16, 282, 748, 176);
  create(L"BUTTON", L"Graphics and shaders", groupStyle, 0, 0, 16, 466, 748, 142);
  create(L"BUTTON", L"On-screen tools and speedrun timers", groupStyle, 0, 0, 16, 616, 748, 104);

  // Ownership section.
  create(L"STATIC", L"Xbox 360 disc image:", staticStyle, 0, 0, 28, 104, 150, 20);
  g.editIso = create(L"EDIT", L"", ES_AUTOHSCROLL | ES_READONLY | WS_TABSTOP, WS_EX_CLIENTEDGE,
                     IDC_ISO_PATH, 178, 101, 438, 24);
  g.btnBrowse = create(L"BUTTON", L"Locate ISO...", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_BROWSE_ISO,
                       628, 99, 122, 28);
  g.lblIsoStatus = create(L"STATIC", L"", staticStyle, 0, IDC_ISO_STATUS, 28, 132, 720, 24);
  SetWindowTextW(g.editIso, g.isoPath.c_str());

  // Players section (Player 1 and Player 2 only; the game is two-player co-op).
  const wchar_t* playerLabels[2] = {L"Player 1:", L"Player 2:"};
  const int comboIds[2] = {IDC_PLAYER1, IDC_PLAYER2};
  for (int i = 0; i < 2; ++i) {
    int x = i == 0 ? 28 : 396;
    int y = 200;
    create(L"STATIC", playerLabels[i], staticStyle, 0, 0, x, y + 3, 64, 20);
    g.comboPlayers[i] = create(L"COMBOBOX", L"", comboStyle, 0, comboIds[i], x + 68, y, 292, 220);
    PopulateCombo(g.comboPlayers[i], kInputLabels, kInputCount, g.playerInput[i]);
  }
  create(L"STATIC",
         L"Auto: Player 1/2 use Controller 1/2 when connected, otherwise Keyboard 1/2. "
         L"Mix controllers and keyboards freely for two-player co-op.",
         staticStyle, 0, 0, 28, 242, 720, 20);

  // Resolution section.
  create(L"STATIC", L"Window size:", staticStyle, 0, 0, 28, 304, 180, 20);
  g.comboWindow = create(L"COMBOBOX", L"", comboStyle, 0, IDC_WINDOW_SIZE, 28, 324, 200, 180);
  {
    const wchar_t* labels[std::size(kWindowSizes)];
    for (size_t i = 0; i < std::size(kWindowSizes); ++i) labels[i] = kWindowSizes[i].label;
    PopulateCombo(g.comboWindow, labels, static_cast<int>(std::size(kWindowSizes)), g.windowIdx);
  }
  g.chkFullscreen = create(L"BUTTON", L"Fullscreen (borderless)", BS_AUTOCHECKBOX | WS_TABSTOP, 0,
                           IDC_FULLSCREEN, 258, 325, 170, 22);
  SendMessageW(g.chkFullscreen, BM_SETCHECK, g.fullscreen ? BST_CHECKED : BST_UNCHECKED, 0);

  create(L"STATIC", L"Render resolution (internal 3D):", staticStyle, 0, 0, 448, 304, 280, 20);
  g.comboRender = create(L"COMBOBOX", L"", comboStyle, 0, IDC_RENDER_RES, 448, 324, 290, 200);
  {
    const wchar_t* labels[std::size(kRenderResolutions)];
    for (size_t i = 0; i < std::size(kRenderResolutions); ++i) labels[i] = kRenderResolutions[i].label;
    PopulateCombo(g.comboRender, labels, static_cast<int>(std::size(kRenderResolutions)),
                  g.renderIdx);
  }
  create(L"STATIC",
         L"854 x 480 render / 1280 x 720 window is the performance default. Higher render modes "
         L"need a faster GPU; changes apply when the game starts.",
         staticStyle, 0, 0, 28, 364, 720, 36);

  create(L"STATIC", L"FPS cap (rendered frames):", staticStyle, 0, 0, 28, 404, 210, 20);
  g.comboFpsLimit = create(L"COMBOBOX", L"", comboStyle, 0, IDC_FPS_LIMIT, 244, 400, 140, 160);
  PopulateCombo(g.comboFpsLimit, kFpsLimitLabels, kFpsLimitCount, g.fpsLimitIdx);
  create(L"STATIC", L"Game simulation stays 30 Hz regardless of this cap.", staticStyle, 0, 0,
         400, 404, 350, 20);
  g.chkScaleFps = create(L"BUTTON", L"Scale internal resolution for high FPS caps",
                         BS_AUTOCHECKBOX | WS_TABSTOP, 0, IDC_SCALE_FPS, 28, 433, 320, 22);
  SendMessageW(g.chkScaleFps, BM_SETCHECK,
               g.scaleInternalForFps ? BST_CHECKED : BST_UNCHECKED, 0);
  create(L"STATIC", L"Off keeps the full render mode at high caps; restart required.",
         staticStyle, 0, 0, 356, 435, 390, 20);

  // Graphics section.
  create(L"STATIC", L"Anisotropic filtering:", staticStyle, 0, 0, 28, 490, 160, 20);
  g.comboAniso = create(L"COMBOBOX", L"", comboStyle, 0, IDC_ANISO, 28, 510, 170, 180);
  PopulateCombo(g.comboAniso, kAnisoLabels, 5, g.anisoIdx);

  create(L"STATIC", L"FXAA post-processing:", staticStyle, 0, 0, 216, 490, 170, 20);
  g.comboFxaa = create(L"COMBOBOX", L"", comboStyle, 0, IDC_FXAA, 216, 510, 170, 150);
  PopulateCombo(g.comboFxaa, kFxaaLabels, 3, g.fxaaIdx);

  create(L"STATIC", L"Supersampling render scale:", staticStyle, 0, 0, 404, 490, 200, 20);
  g.comboScale = create(L"COMBOBOX", L"", comboStyle, 0, IDC_SCALE, 404, 510, 200, 120);
  PopulateCombo(g.comboScale, kScaleLabels, 2, g.scaleIdx);

  g.chkDither = create(L"BUTTON", L"Dither presentation", BS_AUTOCHECKBOX | WS_TABSTOP, 0,
                       IDC_DITHER, 620, 511, 136, 22);
  SendMessageW(g.chkDither, BM_SETCHECK, g.dither ? BST_CHECKED : BST_UNCHECKED, 0);

  create(L"STATIC",
         L"Optional extras: 2x supersampling and high anisotropic filtering cost GPU time. "
         L"On integrated graphics keep them at the defaults for a stable 30 fps frame rate.",
         staticStyle, 0, 0, 28, 558, 720, 36);

  // On-screen tools / speedrun timers section.
  g.chkFps = create(L"BUTTON", L"FPS counter", BS_AUTOCHECKBOX | WS_TABSTOP, 0, IDC_FPS_COUNTER,
                    28, 636, 150, 22);
  SendMessageW(g.chkFps, BM_SETCHECK, g.fpsCounter ? BST_CHECKED : BST_UNCHECKED, 0);
  g.chkRta = create(L"BUTTON", L"RTA timer", BS_AUTOCHECKBOX | WS_TABSTOP, 0, IDC_RTA_TIMER, 194,
                    636, 140, 22);
  SendMessageW(g.chkRta, BM_SETCHECK, g.rtaTimer ? BST_CHECKED : BST_UNCHECKED, 0);
  g.chkIgt = create(L"BUTTON", L"IGT timer (pauses during loading screens)",
                    BS_AUTOCHECKBOX | WS_TABSTOP, 0, IDC_IGT_TIMER, 354, 636, 360, 22);
  SendMessageW(g.chkIgt, BM_SETCHECK, g.igtTimer ? BST_CHECKED : BST_UNCHECKED, 0);
  create(L"STATIC",
         L"F7 or tap controller Back+Start: pause/resume timers. F8 or hold controller LT+RT "
         L"(1 sec): reset both timers to zero and run. RTA counts all real time; IGT stops while a "
         L"loading screen is active.",
         staticStyle, 0, 0, 28, 666, 720, 46);

  // Bottom row.
  g.lblBottom = create(L"STATIC", L"Locate and verify your game disc to enable Play.", staticStyle,
                       0, IDC_BOTTOM_STATUS, 20, 748, 412, 24);
  g.btnPlay = create(L"BUTTON", L"Play", BS_DEFPUSHBUTTON | WS_TABSTOP, 0, IDC_PLAY, 560, 738, 204,
                     40);
  g.btnExit = create(L"BUTTON", L"Exit", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_EXIT, 448, 738, 100, 40);
  EnableWindow(g.btnPlay, FALSE);

  // Apply the UI font to every control.
  struct FontEnum {
    HFONT font;
  } fontEnum{g.font};
  EnumChildWindows(
      hwnd,
      [](HWND child, LPARAM param) -> BOOL {
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(reinterpret_cast<FontEnum*>(param)->font),
                     TRUE);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&fontEnum));

  SetIsoStatus(hwnd, g.isoPath.empty() ? 0 : 0,
               g.isoPath.empty()
                   ? L"Not verified: locate your Madagascar 3 Xbox 360 disc image (.iso)."
                   : L"Checking the previously selected disc image ...");
  (void)instance;
}

void OnBrowse(HWND hwnd) {
  wchar_t fileBuffer[32768] = L"";
  if (!g.isoPath.empty()) {
    lstrcpynW(fileBuffer, g.isoPath.c_str(), static_cast<int>(std::size(fileBuffer)));
  }
  OPENFILENAMEW dialog{};
  dialog.lStructSize = sizeof(dialog);
  dialog.hwndOwner = hwnd;
  dialog.lpstrFilter = L"Xbox 360 disc images (*.iso)\0*.iso\0All files (*.*)\0*.*\0";
  dialog.lpstrFile = fileBuffer;
  dialog.nMaxFile = static_cast<DWORD>(std::size(fileBuffer));
  dialog.lpstrTitle = L"Locate your Madagascar 3 Xbox 360 disc image (ISO)";
  dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  if (GetOpenFileNameW(&dialog)) {
    VerifyIso(hwnd, fileBuffer);
  }
}

void OnPlay(HWND hwnd) {
  if (g.isoPath.empty()) {
    MessageBoxW(hwnd,
                L"Please locate and verify your Xbox 360 disc image before playing.\n\n"
                L"Click Locate ISO... and select the Madagascar 3 disc image (.iso).",
                L"Game disc required", MB_OK | MB_ICONINFORMATION);
    SetFocus(g.btnBrowse);
    return;
  }

  // Re-check ownership before every launch. For an unchanged disc this only re-hashes the
  // recorded game executable (instant); a changed or new file is scanned and verified again.
  if (!VerifyIso(hwnd, g.isoPath)) {
    MessageBoxW(hwnd,
                L"The selected file could not be verified as the Madagascar 3 Xbox 360 disc "
                L"(Title ID 44500801).\n\nLocate a valid disc image to play.",
                L"Ownership check failed", MB_OK | MB_ICONERROR);
    return;
  }

  SyncFromControls(hwnd);

  fs::path gameExe = g.exeDir / L"Madagascar3.exe";
  if (!fs::exists(gameExe)) {
    MessageBoxW(hwnd, L"Madagascar3.exe was not found next to the launcher.", L"Cannot start game",
                MB_OK | MB_ICONERROR);
    return;
  }
  if (!fs::exists(g.exeDir / L"assets")) {
    MessageBoxW(hwnd,
                L"The game's 'assets' folder was not found next to the launcher.\n\n"
                L"Keep the launcher, Madagascar3.exe, its DLLs and the assets folder together.",
                L"Cannot start game", MB_OK | MB_ICONERROR);
    return;
  }

  if (!WriteSettings() || !WriteInputIni()) {
    MessageBoxW(hwnd, L"Could not save Madagascar3.toml or input.ini. Check folder permissions.",
                L"Cannot save settings", MB_OK | MB_ICONERROR);
    return;
  }
  SaveLauncherIni();

  SetWindowTextW(g.lblBottom, L"Starting Madagascar 3: The Video Game Recompiled ...");
  UpdateWindow(hwnd);

  std::wstring commandLine = L"\"" + gameExe.wstring() + L"\"";
  std::wstring workingDirectory = g.exeDir.wstring();
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(gameExe.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                      workingDirectory.c_str(), &startup, &process)) {
    DWORD error = GetLastError();
    SetWindowTextW(g.lblBottom, L"Could not start Madagascar3.exe.");
    MessageBoxW(hwnd, (L"Could not start Madagascar3.exe:\n" + Win32ErrorText(error)).c_str(),
                L"Cannot start game", MB_OK | MB_ICONERROR);
    return;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  DestroyWindow(hwnd);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_CREATE: {
      g.hwnd = hwnd;
      CreateControls(hwnd);
      return 0;
    }
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      RECT client{};
      GetClientRect(hwnd, &client);
      int bannerHeight = S(66);
      HBRUSH bannerBrush = CreateSolidBrush(RGB(19, 31, 58));
      RECT banner{0, 0, client.right, bannerHeight};
      FillRect(dc, &banner, bannerBrush);
      DeleteObject(bannerBrush);

      SetBkMode(dc, TRANSPARENT);
      HGDIOBJ oldFont = SelectObject(dc, g.fontBanner);
      SetTextColor(dc, RGB(255, 255, 255));
      RECT titleRect{S(20), S(8), client.right - S(20), S(36)};
      DrawTextW(dc, kGameTitle, -1, &titleRect,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
      SelectObject(dc, g.fontBannerSub);
      SetTextColor(dc, RGB(178, 198, 232));
      RECT subtitleRect{S(21), S(36), client.right - S(20), S(58)};
      DrawTextW(dc,
                L"Launcher - players, resolution, graphics, FPS cap, disc ownership and play",
                -1, &subtitleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
      SelectObject(dc, oldFont);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = reinterpret_cast<HDC>(wParam);
      HWND control = reinterpret_cast<HWND>(lParam);
      SetBkMode(dc, TRANSPARENT);
      COLORREF color = RGB(20, 20, 20);
      if (control == g.lblIsoStatus) {
        if (g.isoStatusKind == 1) color = RGB(0, 120, 45);
        else if (g.isoStatusKind == 2) color = RGB(185, 35, 35);
        else color = RGB(45, 70, 120);
      } else if (control == g.lblBottom) {
        color = RGB(35, 55, 90);
      }
      SetTextColor(dc, color);
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_COMMAND: {
      int id = LOWORD(wParam);
      int notification = HIWORD(wParam);
      if (id == IDC_BROWSE_ISO && notification == BN_CLICKED) {
        OnBrowse(hwnd);
        return 0;
      }
      if (id == IDC_PLAY && notification == BN_CLICKED) {
        OnPlay(hwnd);
        return 0;
      }
      if (id == IDC_EXIT && notification == BN_CLICKED) {
        DestroyWindow(hwnd);
        return 0;
      }
      return 0;
    }
    case WM_APP_VERIFY_STORED: {
      if (!g.isoPath.empty()) VerifyIso(hwnd, g.isoPath);
      return 0;
    }
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wParam, lParam);
  }
}

HFONT MakeFont(int pointSize, int weight) {
  return CreateFontW(-MulDiv(pointSize, g.dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                     DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
  SetProcessDPIAware();
  INITCOMMONCONTROLSEX commonControls{sizeof(commonControls),
                                      ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
  InitCommonControlsEx(&commonControls);

  wchar_t modulePath[32768] = L"";
  DWORD moduleLength = GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
  if (moduleLength == 0 || moduleLength >= std::size(modulePath)) return 1;
  g.exeDir = fs::path(modulePath).parent_path();
  g.configPath = g.exeDir / L"Madagascar3.toml";
  g.inputPath = g.exeDir / L"input.ini";
  g.launcherIniPath = g.exeDir / L"launcher.ini";

  HDC screen = GetDC(nullptr);
  g.dpi = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
  if (screen != nullptr) ReleaseDC(nullptr, screen);
  if (g.dpi <= 0) g.dpi = 96;

  g.font = MakeFont(9, FW_NORMAL);
  g.fontBanner = MakeFont(16, FW_BOLD);
  g.fontBannerSub = MakeFont(9, FW_NORMAL);

  LoadConfig();
  LoadInput();
  LoadLauncherIni();

  WNDCLASSEXW windowClass{};
  windowClass.cbSize = sizeof(windowClass);
  windowClass.style = CS_HREDRAW | CS_VREDRAW;
  windowClass.lpfnWndProc = WindowProc;
  windowClass.hInstance = instance;
  windowClass.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
  windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
  windowClass.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
  windowClass.lpszClassName = L"Madagascar3RecompiledLauncher";
  if (!RegisterClassExW(&windowClass)) return 1;

  DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  DWORD exStyle = WS_EX_CONTROLPARENT | WS_EX_APPWINDOW;
  RECT windowRect{0, 0, S(780), S(800)};
  AdjustWindowRectEx(&windowRect, style, FALSE, exStyle);
  HWND hwnd = CreateWindowExW(exStyle, windowClass.lpszClassName, kWindowTitle, style,
                              CW_USEDEFAULT, CW_USEDEFAULT, windowRect.right - windowRect.left,
                              windowRect.bottom - windowRect.top, nullptr, nullptr, instance, nullptr);
  if (hwnd == nullptr) return 1;

  ShowWindow(hwnd, showCommand == 0 ? SW_SHOWNORMAL : showCommand);
  UpdateWindow(hwnd);

  if (!g.isoPath.empty()) {
    PostMessageW(hwnd, WM_APP_VERIFY_STORED, 0, 0);
  }

  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(hwnd, &message)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }

  if (g.font != nullptr) DeleteObject(g.font);
  if (g.fontBanner != nullptr) DeleteObject(g.fontBanner);
  if (g.fontBannerSub != nullptr) DeleteObject(g.fontBannerSub);
  return static_cast<int>(message.wParam);
}
