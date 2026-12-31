// Madagascar3 - ReXGlue Recompiled Project

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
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
#include <rex/kernel/title_paths.h>
#include <rex/logging/log_category.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

#if !REX_PLATFORM_WIN32
#include <cmath>
// Avoid a GLIBC_2.43 versioned sqrtf dependency introduced by newer glibc headers;
// x86-64 SSE has a hardware sqrtss instruction via __builtin_sqrtf.
extern "C" float sqrtf(float value) noexcept { return __builtin_sqrtf(value); }
#endif
void Mad3SetRuntimeMissionSkipEnabled(bool enabled);
void Mad3SetRuntimeLocPatchEnabled(bool enabled);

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

constexpr uint64_t kOwnedXexSize = 5545984;
constexpr const char* kOwnedXexSha256 =
    "38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0";

// First 64 bytes of the game's default.xex (XEX2 header, Title ID 44500801 build).
constexpr uint8_t kXexPrefix[64] = {
    0x58, 0x45, 0x58, 0x32, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x90, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x02, 0xff, 0x00, 0x00, 0x0f, 0x7c,
    0x00, 0x00, 0x03, 0xff, 0x00, 0x00, 0x0f, 0x90, 0x00, 0x01, 0x01, 0x00, 0x82, 0x2c, 0x1f, 0x50,
    0x00, 0x01, 0x02, 0x01, 0x82, 0x00, 0x00, 0x00, 0x00, 0x01, 0x03, 0xff, 0x00, 0x00, 0x1a, 0x1c,
};

std::string TrimAscii(std::string value) {
  const char* whitespace = " \t\r\n";
  size_t first = value.find_first_not_of(whitespace);
  if (first == std::string::npos) return {};
  size_t last = value.find_last_not_of(whitespace);
  return value.substr(first, last - first + 1);
}

bool ReadLauncherHudOptions(bool& fps_counter, bool& rta_timer, bool& igt_timer) {
  const std::filesystem::path config_file = REX_PATHS().config_file.Get();
  if (config_file.empty()) return false;
  std::ifstream ini(config_file.parent_path() / "launcher.ini", std::ios::binary);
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

#if REX_PLATFORM_WIN32
constexpr wchar_t kOwnedXexSha256W[] =
    L"38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0";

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
  return Sha256Hex(buffer.data(), buffer.size(), digest) && digest == kOwnedXexSha256W;
}

#else

class Sha256 {
 public:
  void Update(const void* data, size_t length) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    total_length_ += length;
    while (length > 0) {
      const size_t take = std::min<size_t>(64 - buffer_length_, length);
      std::memcpy(buffer_ + buffer_length_, bytes, take);
      buffer_length_ += take;
      bytes += take;
      length -= take;
      if (buffer_length_ == 64) {
        Transform(buffer_);
        buffer_length_ = 0;
      }
    }
  }

  std::string HexDigest() {
    const uint64_t bit_length = total_length_ * 8;
    const uint8_t one = 0x80;
    Update(&one, 1);
    const uint8_t zero = 0;
    while (buffer_length_ != 56) Update(&zero, 1);
    uint8_t length_bytes[8] = {};
    for (int i = 0; i < 8; ++i) {
      length_bytes[7 - i] = static_cast<uint8_t>(bit_length >> (8 * i));
    }
    Update(length_bytes, 8);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (int i = 0; i < 8; ++i) {
      for (int shift = 24; shift >= 0; shift -= 8) {
        const uint8_t byte = static_cast<uint8_t>((state_[i] >> shift) & 0xFFu);
        out.push_back(kHex[byte >> 4]);
        out.push_back(kHex[byte & 0x0F]);
      }
    }
    return out;
  }

 private:
  static uint32_t RotateRight(uint32_t value, uint32_t count) {
    return (value >> count) | (value << (32 - count));
  }

  void Transform(const uint8_t block[64]) {
    static constexpr uint32_t kRoundConstants[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
        0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
        0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
        0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
        0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
        0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
    uint32_t words[64] = {};
    for (int i = 0; i < 16; ++i) {
      words[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                 (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                 (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                 static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 =
          RotateRight(words[i - 15], 7) ^ RotateRight(words[i - 15], 18) ^ (words[i - 15] >> 3);
      const uint32_t s1 =
          RotateRight(words[i - 2], 17) ^ RotateRight(words[i - 2], 19) ^ (words[i - 2] >> 10);
      words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    uint32_t f = state_[5];
    uint32_t g = state_[6];
    uint32_t h = state_[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t s1 = RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
      const uint32_t ch = (e & f) ^ (~e & g);
      const uint32_t temp1 = h + s1 + ch + kRoundConstants[i] + words[i];
      const uint32_t s0 = RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t temp2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
  }

  uint32_t state_[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  uint8_t buffer_[64] = {};
  size_t buffer_length_ = 0;
  uint64_t total_length_ = 0;
};

bool ReadFileSlice(const std::filesystem::path& path, uint64_t offset, size_t length,
                   std::vector<uint8_t>* out) {
  std::ifstream file(path, std::ios::binary);
  if (!file) return false;
  file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!file) return false;
  out->resize(length);
  file.read(reinterpret_cast<char*>(out->data()), static_cast<std::streamsize>(length));
  return file.gcount() == static_cast<std::streamsize>(length);
}

bool HashSliceMatches(const std::filesystem::path& path, uint64_t offset, size_t length) {
  std::vector<uint8_t> buffer;
  if (!ReadFileSlice(path, offset, length, &buffer)) return false;
  Sha256 sha;
  sha.Update(buffer.data(), buffer.size());
  return sha.HexDigest() == kOwnedXexSha256;
}

bool FileSha256Hex(const std::filesystem::path& path, std::string* out_hex) {
  std::ifstream file(path, std::ios::binary);
  if (!file) return false;
  Sha256 sha;
  std::array<char, 64 * 1024> buffer{};
  while (file) {
    file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const std::streamsize got = file.gcount();
    if (got > 0) sha.Update(buffer.data(), static_cast<size_t>(got));
  }
  if (!file.eof()) return false;
  *out_hex = sha.HexDigest();
  return true;
}

bool VerifyLinuxGameRoot(const std::filesystem::path& game_root) {
  std::error_code ec;
  if (std::filesystem::is_directory(game_root, ec)) {
    const std::filesystem::path xex = game_root / "default.xex";
    std::error_code size_ec;
    const uint64_t size = std::filesystem::file_size(xex, size_ec);
    if (size_ec || size < kOwnedXexSize) return false;
    return HashSliceMatches(xex, 0, static_cast<size_t>(kOwnedXexSize));
  }
  if (std::filesystem::is_regular_file(game_root, ec)) {
    std::error_code size_ec;
    const uint64_t file_size = std::filesystem::file_size(game_root, size_ec);
    if (size_ec || file_size < kOwnedXexSize) return false;
    constexpr size_t kBlockSize = 4u * 1024u * 1024u;
    constexpr size_t kPrefixLength = sizeof(kXexPrefix);
    std::ifstream file(game_root, std::ios::binary);
    if (!file) return false;
    std::vector<uint8_t> buffer(kBlockSize);
    uint64_t position = 0;
    while (position + kPrefixLength <= file_size) {
      const size_t to_read =
          static_cast<size_t>(std::min<uint64_t>(kBlockSize, file_size - position));
      if (to_read < kPrefixLength) break;
      file.seekg(static_cast<std::streamoff>(position), std::ios::beg);
      if (!file) return false;
      file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(to_read));
      const size_t got = static_cast<size_t>(file.gcount());
      if (got < kPrefixLength) break;
      size_t index = 0;
      while (index + kPrefixLength <= got) {
        const void* found = std::memchr(buffer.data() + index, kXexPrefix[0],
                                        got - index - kPrefixLength + 1);
        if (!found) break;
        index = static_cast<size_t>(static_cast<const uint8_t*>(found) - buffer.data());
        if (std::memcmp(found, kXexPrefix, kPrefixLength) == 0) {
          const uint64_t candidate = position + index;
          if (candidate <= file_size && file_size - candidate >= kOwnedXexSize &&
              HashSliceMatches(game_root, candidate, static_cast<size_t>(kOwnedXexSize))) {
            return true;
          }
        }
        ++index;
      }
      if (position + to_read >= file_size) break;
      const uint64_t next = position + to_read - (kPrefixLength - 1);
      if (next <= position) break;
      position = next;
    }
  }
  return false;
}
#endif

}  // namespace

class Mad3Settings final : public rex::SettingOwner {
 public:
  Mad3Settings() : SettingOwner("mad3") {}

  REX_SETTING(bool, scale_internal_resolution_for_fps, true,
              "Scale the internal video mode down at startup for FPS caps above 30",
              rex::kRequiresRestart);
};

class Madagascar3App : public rex::app::TitleApp {
 public:
  Madagascar3App() : TitleApp("Madagascar3", GetRecompiledModule()) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    REX_TRY_VOID(settings.Register(mad3_settings_));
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

    // Portable layout: game data lives in an "assets" folder under the app root.
    // On Linux/AppImage also allow MAD3_GAME_ROOT or an assets folder next to the AppImage.
    std::string game_root = "{app.root}/assets";
#if !REX_PLATFORM_WIN32
    if (const char* env_root = std::getenv("MAD3_GAME_ROOT"); env_root && *env_root) {
      game_root = env_root;
    } else if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage) {
      std::error_code ec;
      const std::filesystem::path candidate =
          std::filesystem::path(appimage).parent_path() / "assets";
      if (std::filesystem::is_directory(candidate, ec)) game_root = candidate.string();
    }
#endif
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "title.game_root", game_root));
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
    // Xbox achievements (XGI writes, unlock toasts and the runtime achievements
    // overlay) are disabled; keep its hotkey unbound so F7/F8 stay free for the
    // MAD3 timer HUD and no overlay can be opened.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "ui.bind.achievements", ""));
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

    // Keep the runtime achievements overlay unbound even if an older
    // Madagascar3.toml still sets ui.bind.achievements.
    if (auto ach_bound =
            REX_SETTINGS().SetText(rex::SettingLayer::kRuntime, "ui.bind.achievements", "");
        !ach_bound) {
      REXLOG_WARN("Mad3 options: could not unbind achievements overlay: {}",
                  ach_bound.error().message);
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

  rex::Result<std::shared_ptr<rex::filesystem::IFileSystemProvider>> CreateGameSource() override {
#if !REX_PLATFORM_WIN32
    const std::filesystem::path game_root = GetTitleRuntime().GetTitlePaths().game_root.Get();
    if (!VerifyLinuxGameRoot(game_root)) {
      return rex::Err<std::shared_ptr<rex::filesystem::IFileSystemProvider>>(
          rex::ErrorCategory::kRuntime,
          "Madagascar 3 requires a verified Xbox 360 disc image or extracted assets. "
          "Place your own disc image next to the AppImage or extract it into the assets "
          "folder under ~/.config/Madagascar3/ (default.xex ownership verification failed).");
    }
    bool gam_skip_patched = false;
    std::error_code ec;
    if (std::filesystem::is_directory(game_root, ec)) {
      std::string gam_hash;
      if (FileSha256Hex(game_root / "Games" / "0000000100000001.gam", &gam_hash) &&
          gam_hash == "ff66e41712cd6dff6711b0b645a1f4441b729ebd5ca9101688ad0f383d6ec2ac") {
        gam_skip_patched = true;
      }
    }
    Mad3SetRuntimeMissionSkipEnabled(!gam_skip_patched);
    REXLOG_INFO("MAD3 skip: runtime mission-skip progression {}",
                gam_skip_patched ? "disabled (pre-patched GAM detected)"
                                 : "enabled (original GAM/ISO)");
    Mad3SetRuntimeLocPatchEnabled(true);
#endif
    return std::shared_ptr<rex::filesystem::IFileSystemProvider>();
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    // Keep the guest vblank limiter disabled across title reloads as well.
    REX_TRY_VOID(REX_SETTINGS().SetText(rex::SettingLayer::kRuntime, "gpu.vsync", "false"));
    REX_TRY_VOID(rex::app::TitleApp::OnTitleLaunch(title));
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
  Mad3Settings mad3_settings_;
  std::jthread perf_thread_;
};

REX_TITLE_APP(Madagascar3App)
