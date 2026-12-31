// Madagascar3 - ReXGlue Recompiled Project

#include <rex/platform.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/memory_view.h>
#include <rex/kernel/title_runtime.h>
#include <rex/gpu/graphics_system.h>
#include <rex/settings_registry.h>
#if !REX_PLATFORM_WIN32
#include <rex/kernel/xboxkrnl.h>
#include <rex/ui/ui_system.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <string_view>
#include <vector>
#include <unordered_set>

#if REX_PLATFORM_WIN32
#include <windows.h>
#endif

#include "generated/default/Madagascar3_funcs.h"
#include "dialogue_data.h"
#include "hud_overlay.h"
#include "loc_text_data.h"
#include "mission_desc_data.h"
#include "mission_replay.h"

// Set by the host before title launch: true when the loaded game data is the
// original (unpatched) GAM and mission-skip progression must be applied at
// runtime instead of via a pre-patched GAM file.
std::atomic<bool> g_runtime_mission_skip_enabled{false};
void Mad3SetRuntimeMissionSkipEnabled(bool enabled) {
  g_runtime_mission_skip_enabled.store(enabled, std::memory_order_release);
}

// Runtime .loc text substitutions are only needed when booting unmodified disc
// data (Linux ISO/assets path). The Windows release assets already contain the
// patched .loc archives, so keep the scanner off there.
std::atomic<bool> g_runtime_loc_patch_enabled{false};
void Mad3SetRuntimeLocPatchEnabled(bool enabled) {
  g_runtime_loc_patch_enabled.store(enabled, std::memory_order_release);
}

// Xbox/XGI achievements are intentionally disabled. sub_822C1188 is the
// title's XGIUserWriteAchievements wrapper (XMsgStartIORequest app 0xFB, msg
// 0x000B0008). Its callers only check for 997 (X_ERROR_IO_PENDING), so
// returning 0 succeeds immediately without sending the XGI request: no Xbox
// achievement unlocks, notifications, or user/achievements writes. The game's
// own gsAwards / AwardsMgr state still drives the in-game Extras > Achievements
// menu and progression.
REX_HOOK_RAW(sub_822C1188) {
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
    REXLOG_INFO("MAD3 awards: Xbox/XGI achievement writes disabled (in-game awards only)");
  }
  ctx.r3.u64 = 0;
}

// ---------------------------------------------------------------------------
// Guest-side FPS cap.
//
// ReX's gpu.frame_limit setting caps the host present/overlay loop, but the
// guest can keep submitting rendered frames through VdSwap faster than that,
// so the actual game loop (and GPU load) is not throttled. sub_82109898 is the
// title's frame-present/swap routine; pacing it at the configured cap throttles
// the rendered frame rate itself. Guest VSync/vblank limiting is also disabled
// (see main.cpp) so Unlocked and high caps are not pinned to 30 fps; the fixed
// 30 Hz simulation pacer below is independent of the present cadence.
// ---------------------------------------------------------------------------
namespace {

u64 Mad3TickCount64() {
#if REX_PLATFORM_WIN32
  return GetTickCount64();
#else
  return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count());
#endif
}

struct Mad3PresentPacer {
  bool initialized = false;
  double last_cap = -1.0;
  std::chrono::steady_clock::time_point next_present{};
  std::chrono::steady_clock::time_point log_time{};
  u64 interval_presents = 0;
  double interval_inside_ms = 0.0;
};

Mad3PresentPacer g_mad3_present_pacer;

struct Mad3PresentParts {
  double ms[24] = {};
  u64 count[24] = {};
};

Mad3PresentParts g_mad3_present_parts;
constexpr u32 kMad3SwapIndexAddr = 0x824CF27Cu;  // [0x824D0000 - 3460]
bool g_mad3_present_duplicate = false;

std::string Mad3SettingText(std::string_view name) {
  for (rex::SettingBase* setting : REX_SETTINGS().Enumerate()) {
    if (setting->GetName() == name) return setting->GetText();
  }
  return {};
}

}  // namespace

REX_EXTERN(__imp__sub_82109898);
REX_HOOK_RAW(sub_82109898) {
  using Clock = std::chrono::steady_clock;
  double cap = 0.0;
  if (auto* graphics = REX_GRAPHICS()) {
    cap = graphics->GetSettings().frame_limit.Get();
  }
  if (!std::isfinite(cap) || cap < 0.0) cap = 0.0;
  if (cap > 1000.0) cap = 1000.0;

  auto now = Clock::now();
  Mad3PresentPacer& pacer = g_mad3_present_pacer;
  if (!pacer.initialized) {
    pacer.initialized = true;
    pacer.last_cap = cap;
    pacer.next_present = now;
    pacer.log_time = now;
    REXLOG_INFO(
        "MAD3 fpscap: configured gpu.frame_limit={:.1f} (0=unlocked), vsync={}, "
        "video_mode={}x{}@{}",
        cap, Mad3SettingText("gpu.vsync"), Mad3SettingText("ui.video_mode_width"),
        Mad3SettingText("ui.video_mode_height"),
        Mad3SettingText("ui.video_mode_refresh_rate"));
  }
  if (cap != pacer.last_cap) {
    pacer.last_cap = cap;
    pacer.next_present = now;
  }

  if (cap > 0.0) {
    if (now < pacer.next_present) {
      const auto deadline = pacer.next_present;
      while (true) {
        const auto cur = Clock::now();
        if (cur >= deadline) break;
        const auto remaining = deadline - cur;
        if (remaining > std::chrono::milliseconds(2)) {
          const auto max_sleep =
              std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(20));
          std::this_thread::sleep_for(
              std::min(remaining - std::chrono::milliseconds(1), max_sleep));
        } else {
          std::this_thread::yield();
        }
      }
      now = Clock::now();
    }
    const auto period = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.0 / cap));
    if (period <= Clock::duration::zero()) {
      pacer.next_present = now;
    } else {
      // Keep the schedule anchored and let cheap duplicate presents catch up
      // missed slots after a slow 3D render instead of resetting the cadence.
      if (now - pacer.next_present > period * 20) {
        pacer.next_present = now;
      }
      pacer.next_present += period;
    }
  }

  u32 saved_swap_index = 0;
  bool have_swap_index = false;
  if (g_mad3_present_duplicate) {
    g_mad3_present_duplicate = false;
    if (auto* memory = REX_GUEST_MEMORY()) {
      auto mv = memory->GetView();
      auto index = mv.TryLoad<u32>(kMad3SwapIndexAddr);
      if (index) {
        saved_swap_index = *index;
        if (mv.TryStore<u32>(kMad3SwapIndexAddr, saved_swap_index ^ 1u)) {
          have_swap_index = true;
        }
      }
    }
  }

  const auto call_start = Clock::now();
  __imp__sub_82109898(ctx, base);
  if (have_swap_index) {
    if (auto* memory = REX_GUEST_MEMORY()) {
      memory->GetView().TryStore<u32>(kMad3SwapIndexAddr, saved_swap_index);
    }
  }
  const auto call_end = Clock::now();

  ++pacer.interval_presents;
  pacer.interval_inside_ms +=
      std::chrono::duration<double, std::milli>(call_end - call_start).count();
  const double log_elapsed =
      std::chrono::duration<double>(call_end - pacer.log_time).count();
  if (log_elapsed >= 5.0) {
    Mad3PresentParts& parts = g_mad3_present_parts;
    auto avg_ms = [&](int i) {
      return parts.count[i] ? parts.ms[i] / static_cast<double>(parts.count[i]) : 0.0;
    };
    REXLOG_INFO(
        "MAD3 fpscap: guest presents {:.2f}/s, inside present {:.2f} ms "
        "[begin {:.2f}, dbg {:.2f}, perf {:.2f}, swap {:.2f}], "
        "configured cap={:.1f} (0=unlocked)",
        pacer.interval_presents / log_elapsed,
        pacer.interval_inside_ms / pacer.interval_presents, avg_ms(0), avg_ms(1),
        avg_ms(2), avg_ms(3), cap);
    static constexpr const char* kPartNames[24] = {
        "begin", "dbg", "perf", "swap", "ring_alloc", "ring_grow", "ring_grow2",
        "swap_pkt", "submit_pkt", "swap_check", "d7f88", "e08d0", "e0b78",
        "e2cf0", "e2d38", "e2d20", "e0ce0", "c9378", "cf3f0", "cf338",
        "d3930", "d7f88b", "d4b58", "d7ea8"};
    char detail[768];
    size_t pos = 0;
    detail[0] = '\0';
    for (int i = 0; i < 24; ++i) {
      if (parts.count[i] == 0) continue;
      const double a = avg_ms(i);
      if (a < 0.02) continue;
      const int n = std::snprintf(detail + pos, sizeof(detail) - pos, "%s%s=%.2f",
                                  pos ? " " : "", kPartNames[i], a);
      if (n < 0 || static_cast<size_t>(n) >= sizeof(detail) - pos) break;
      pos += static_cast<size_t>(n);
    }
    if (pos > 0) REXLOG_INFO("MAD3 presentparts: {}", detail);
    pacer.interval_presents = 0;
    pacer.interval_inside_ms = 0.0;
    pacer.log_time = call_end;
    for (int i = 0; i < 24; ++i) {
      parts.ms[i] = 0.0;
      parts.count[i] = 0;
    }
  }
}

REX_EXTERN(__imp__sub_822CF158);
REX_EXTERN(__imp__sub_820DF980);
REX_EXTERN(__imp__sub_82109708);
REX_EXTERN(__imp__sub_822CF618);

REX_HOOK_RAW(sub_822CF158) {
  using Clock = std::chrono::steady_clock;
  const auto t0 = Clock::now();
  __imp__sub_822CF158(ctx, base);
  const auto t1 = Clock::now();
  g_mad3_present_parts.ms[0] +=
      std::chrono::duration<double, std::milli>(t1 - t0).count();
  ++g_mad3_present_parts.count[0];
}

REX_HOOK_RAW(sub_820DF980) {
  using Clock = std::chrono::steady_clock;
  const auto t0 = Clock::now();
  __imp__sub_820DF980(ctx, base);
  const auto t1 = Clock::now();
  g_mad3_present_parts.ms[1] +=
      std::chrono::duration<double, std::milli>(t1 - t0).count();
  ++g_mad3_present_parts.count[1];
}

REX_HOOK_RAW(sub_82109708) {
  using Clock = std::chrono::steady_clock;
  const auto t0 = Clock::now();
  __imp__sub_82109708(ctx, base);
  const auto t1 = Clock::now();
  g_mad3_present_parts.ms[2] +=
      std::chrono::duration<double, std::milli>(t1 - t0).count();
  ++g_mad3_present_parts.count[2];
}

REX_HOOK_RAW(sub_822CF618) {
  using Clock = std::chrono::steady_clock;
  const auto t0 = Clock::now();
  __imp__sub_822CF618(ctx, base);
  const auto t1 = Clock::now();
  g_mad3_present_parts.ms[3] +=
      std::chrono::duration<double, std::milli>(t1 - t0).count();
  ++g_mad3_present_parts.count[3];
}

#define MAD3_TIME_HOOK(name, idx)                                             \
  REX_EXTERN(__imp__##name);                                                  \
  REX_HOOK_RAW(name) {                                                        \
    using Clock = std::chrono::steady_clock;                                  \
    const auto t0 = Clock::now();                                             \
    __imp__##name(ctx, base);                                                 \
    const auto t1 = Clock::now();                                             \
    g_mad3_present_parts.ms[idx] +=                                           \
        std::chrono::duration<double, std::milli>(t1 - t0).count();           \
    ++g_mad3_present_parts.count[idx];                                        \
  }

MAD3_TIME_HOOK(sub_822D4F48, 4)
MAD3_TIME_HOOK(sub_822D4D10, 5)
MAD3_TIME_HOOK(sub_822D3C30, 6)
MAD3_TIME_HOOK(sub_822E30A8, 7)
MAD3_TIME_HOOK(sub_822D4B58, 8)
MAD3_TIME_HOOK(sub_822C5F60, 9)
MAD3_TIME_HOOK(sub_822D7F88, 10)
MAD3_TIME_HOOK(sub_822E08D0, 11)
MAD3_TIME_HOOK(sub_822E0B78, 12)
MAD3_TIME_HOOK(sub_822E2CF0, 13)
MAD3_TIME_HOOK(sub_822E2D38, 14)
MAD3_TIME_HOOK(sub_822E2D20, 15)
MAD3_TIME_HOOK(sub_822E0CE0, 16)
MAD3_TIME_HOOK(sub_822C9378, 17)
MAD3_TIME_HOOK(sub_822CF3F0, 18)
MAD3_TIME_HOOK(sub_822CF338, 19)
MAD3_TIME_HOOK(sub_822D3930, 20)
#undef MAD3_TIME_HOOK

// ---------------------------------------------------------------------------
// Skipped-mission END dialogue relocation.
//
// The GAM mission-skip patch advances from the mission before a skipped mission
// (P) directly to the following main mission (Y). P's END handler still plays
// P's original dialogue (which introduces the skipped mission). The hooks below
// substitute the skipped mission's (X) original END dialogue instead:
//
//  * Same-map transitions (P and X are cases of one map's END switch):
//    temporarily swap the selected P case's body with the X case's body around
//    gcDoSwitch execution. The engine then runs X's original PlayCinematic
//    command with X's audio, subtitles, UI callback and timing.
//
//  * Cross-map transitions (X's map is not loaded): P's cinematic is kept, but
//    when it opens each VoiceOver stream the P voice-over id is replaced with
//    X's voice-over id for that slot (extra P slots use a very short dummy
//    voice-over). The localized subtitle text is substituted from P's text to
//    X's text for the active language.
//
// No map/gam/loc files are modified; all data comes from the original assets
// (the localized strings are compiled into dialogue_data.h by an offline tool).
// ---------------------------------------------------------------------------

REX_EXTERN(__imp__sub_8225D740);
REX_EXTERN(__imp__sub_82172E90);
REX_EXTERN(__imp__sub_82279458);
REX_EXTERN(__imp__sub_82277580);


namespace {

using rex::kernel::GuestHeap;
using rex::kernel::GuestProtect;
using rex::kernel::MemoryView;

void HandleReplayStringTableDestroyed(u32 table, const MemoryView& mv);
void HandleMinigameStringTableDestroyed(u32 table, const MemoryView& mv);
void PatchMinigameMenuText(const MemoryView& mv);
void CloseReplayMenuOnLaunch(const MemoryView& mv);
bool ResetMissionObjectiveSlots(const MemoryView& mv, int mission_id);
bool ExternalVarNameIs(const MemoryView& mv, u32 var, const char* name);
u32 FindExternalVarObject(const MemoryView& mv, const char* name);
bool ReadExternalFloat(const MemoryView& mv, const char* name, float* out);
bool WriteExternalFloat(const MemoryView& mv, const char* name, float value);
bool GuestNameEqualsSimple(const MemoryView& mv, u32 var, const char* name);

constexpr u32 kValidPtrMin = 0x10000u;
constexpr u32 kValidPtrMax = 0xFFFFFFF0u;

bool IsValidGuestPtr(u32 p) {
  return p >= kValidPtrMin && p < kValidPtrMax;
}

bool IsAlignedGuestPtr(u32 p) {
  return IsValidGuestPtr(p) && (p & 3u) == 0u;
}

// The SDK MemoryView probe is not sufficient for untrusted candidate values:
// some unmapped guest ranges pass TryTranslateVirtual but fault on access.
// Check the actual host pages with VirtualQuery before touching guest memory.
bool IsSafeGuestReadable(const MemoryView& mv, u32 addr, u32 size) {
  if (!IsValidGuestPtr(addr) || size == 0) return false;
  if (static_cast<u64>(addr) + size > 0x100000000ull) return false;
#if REX_PLATFORM_WIN32
  const u8* host = mv.TranslateVirtual<const u8*>(addr);
  if (!host) return false;
  u64 cur = reinterpret_cast<u64>(host);
  u32 remain = size;
  while (remain > 0) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) != sizeof(mbi))
      return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD)) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    const bool readable = prot == PAGE_READONLY || prot == PAGE_READWRITE ||
                          prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READ ||
                          prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
    if (!readable) return false;
    const u64 region_end =
        reinterpret_cast<u64>(mbi.BaseAddress) + static_cast<u64>(mbi.RegionSize);
    if (region_end <= cur) return false;
    const u64 avail = region_end - cur;
    if (avail >= remain) return true;
    remain -= static_cast<u32>(avail);
    cur = region_end;
  }
  return true;
#else
  // POSIX: the guest address space tracks per-page read/write permissions; validate
  // every page in the range through the SDK before any unchecked host access.
  u32 cur = addr;
  u32 remain = size;
  while (remain > 0) {
    const u32 page_offset = cur & 0xFFFu;
    u32 chunk = 0x1000u - page_offset;
    if (chunk > remain) chunk = remain;
    if (!mv.TryTranslateVirtual<const u8*>(cur)) return false;
    if (!mv.TryTranslateVirtual<const u8*>(cur + chunk - 1u)) return false;
    cur += chunk;
    remain -= chunk;
  }
  return true;
#endif
}

bool ReadGuestU32(const MemoryView& mv, u32 addr, u32* out) {
  if (!IsSafeGuestReadable(mv, addr, 4)) return false;
  auto value = mv.TryLoad<u32>(addr);
  if (!value) return false;
  *out = *value;
  return true;
}

// Mission replay launch state. The host overlay arms a GAM Missions row id;
// the script VM external-variable setter hook then redirects the replay
// dialog's MAP_ReplayActive=1 / CurrentMission=DisplayedMissionID pair so the
// chosen mission launches in replay mode without any map edits.
std::atomic<int> g_pending_replay_mission{-1};
std::atomic<u64> g_pending_replay_deadline_ms{0};
std::atomic<bool> g_replay_expect_current{false};
std::atomic<u64> g_replay_expect_deadline_ms{0};
std::atomic<u32> g_map_replay_active_var{0};
std::atomic<u32> g_map_replay_active_handle{0};
std::atomic<u32> g_current_mission_var{0};
std::atomic<int> g_switch_diag_logged{0};

// Story > Replay return-to-hub state:
// 0 = idle, 1 = replay launch pending, 2 = replay mission map loaded.
// Once MAP_Mission_AdvanceID runs for the replayed mission, the next
// GAME_LoadMap (instead of reloading/restarting the mission) is redirected
// to the main hub map (BEB, map index 0).
std::atomic<int> g_replay_return_state{0};
std::atomic<bool> g_replay_mission_completed{false};

// Shared script-function object addresses (resolved once during script calls).
std::atomic<u32> g_reset_externals_fn_r3{0};
std::atomic<u32> g_load_map_fn_r3{0};
std::atomic<u32> g_input_move_speed_fn_r3{0};
std::atomic<bool> g_in_beb_map{true};
std::atomic<int> g_current_map_index{-1};

// Publicity Stunt from the Story city map normally launches only the second
// half (the stunt map) in replay mode. Chain the two original maps instead:
//   section 1 = city ShowOff/decorate map (previous mission row)
//   section 2 = Publicity Stunt stunt map (the requested mission row)
// 0 = idle, 1 = section 1 map active, 2 = section 1 finished,
// 3 = section 2 map active.
std::atomic<int> g_pubstunt_stage{0};
std::atomic<int> g_pubstunt_target_mission{11};
std::atomic<int> g_pubstunt_target_map{25};
std::atomic<int> g_pubstunt_prev_map{63};
std::atomic<int> g_pubstunt_city{1};
constexpr int kMaxAdvanceIdCandidates = 16;
std::atomic<u32> g_advance_id_candidates[kMaxAdvanceIdCandidates];
std::atomic<int> g_advance_id_candidate_count{0};

// MAP_Mission_AdvanceID is a GAM script function object. Find the runtime
// object(s) by their inline function name once when a PubStunt chain starts,
// so the hot script-call hook only needs a few pointer comparisons.
void RegisterAdvanceIdCandidates(const MemoryView& mv, u32 near_addr) {
  static constexpr char kName[] = "MAP_Mission_AdvanceID";
  constexpr u32 kNeedleLen = sizeof(kName);  // includes NUL
  const u32 base = near_addr & ~0xFFFu;
  const u32 lo = (base > 0x02000000u) ? (base - 0x02000000u) : 0x10000u;
  const u32 hi = (base < 0xFE000000u) ? (base + 0x02000000u) : 0xFFF00000u;
  int count = 0;
  for (u32 page = lo; page < hi && count < kMaxAdvanceIdCandidates; page += 0x1000u) {
    if (!IsSafeGuestReadable(mv, page, 0x1000u)) continue;
    const u8* host = mv.TranslateVirtual<const u8*>(page);
    if (!host) continue;
    for (u32 off = 0; off + kNeedleLen <= 0x1000u; ++off) {
      if (host[off] != static_cast<u8>('M')) continue;
      if (std::memcmp(host + off, kName, kNeedleLen) != 0) continue;
      // Name lives at function_object + 8; r3 is function_object + 88.
      const u32 cand_r3 = page + off + 80u;
      bool dup = false;
      for (int i = 0; i < count; ++i) {
        if (g_advance_id_candidates[i].load(std::memory_order_relaxed) == cand_r3) {
          dup = true;
          break;
        }
      }
      if (!dup) {
        g_advance_id_candidates[count].store(cand_r3, std::memory_order_relaxed);
        ++count;
        if (count >= kMaxAdvanceIdCandidates) break;
      }
    }
  }
  g_advance_id_candidate_count.store(count, std::memory_order_release);
  REXLOG_INFO("MAD3 script: MAP_Mission_AdvanceID runtime function candidates={} near={:#x}", count, near_addr);
}

bool PubStuntMissionInfo(int mission_id, int* prev_mission, int* prev_map,
                         int* target_map, int* city) {
  switch (mission_id) {
    case 11: *prev_mission = 10; *prev_map = 63; *target_map = 25; *city = 1; return true;
    case 24: *prev_mission = 23; *prev_map = 64; *target_map = 26; *city = 2; return true;
    case 37: *prev_mission = 36; *prev_map = 65; *target_map = 27; *city = 3; return true;
    case 50: *prev_mission = 49; *prev_map = 66; *target_map = 28; *city = 4; return true;
    default: return false;
  }
}

u32 ResolveExternalVariableObject(const MemoryView& mv, u32 expr_obj) {
  if (!IsSafeGuestReadable(mv, expr_obj, 12)) return 0;
  const u32 handle = mv.Load<u32>(expr_obj + 8);
  if (handle == 0) return 0;
  const u32 index = (handle << 2) & 0x3FFFCu;
  constexpr u32 kRegistryAddr = 0x8249B800u;
  if (!IsSafeGuestReadable(mv, kRegistryAddr + index, 4)) return 0;
  const u32 var = mv.Load<u32>(kRegistryAddr + index);
  if (var == 0 || !IsSafeGuestReadable(mv, var, 92)) return 0;
  const u32 id = mv.Load<u32>(var + 68);
  return id == handle ? var : 0;
}

bool IsReplayActive(const MemoryView& mv) {
  const u32 var = g_map_replay_active_var.load(std::memory_order_relaxed);
  if (var == 0) return false;
  if (!IsSafeGuestReadable(mv, var + 88, 4)) return false;
  const u32 bits = mv.Load<u32>(var + 88);
  return (bits & 0x7FFFFFFFu) != 0;
}

bool ReadGuestCString(const MemoryView& mv, u32 addr, u32 max_chars, std::string* out) {
  if (!IsValidGuestPtr(addr) || max_chars == 0) return false;
  out->clear();
  for (u32 i = 0; i < max_chars; ++i) {
    if (!IsSafeGuestReadable(mv, addr + i, 1)) return false;
    auto ch = mv.TryLoad<u8>(addr + i);
    if (!ch) return false;
    if (*ch == 0) return true;
    out->push_back(static_cast<char>(*ch));
  }
  return false;
}

bool WriteGuestU32(const MemoryView& mv, u32 addr, u32 value) {
  return mv.TryStore<u32>(addr, value);
}

u32 AllocGuest(u32 size, u32 alignment) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return 0;
  auto result = memory->Allocate(size, alignment, GuestProtect::kReadWrite, GuestHeap::kSystem);
  if (!result) return 0;
  return *result;
}

// ---------------------------------------------------------------------------
// Cross-map localized subtitle substitution.
// ---------------------------------------------------------------------------
struct PatchedStringEntry {
  u32 table;
  u32 entry;
  u32 original_text;
};

struct SubtitleRuntime {
  bool initialized = false;
  std::vector<std::u16string> p_text;
  std::vector<std::u16string> x_text;
  std::vector<u32> guest_text;
  std::vector<u32> guest_text_utf8;
  std::vector<u32> guest_wrapper;
  std::vector<bool> logged;
  std::vector<PatchedStringEntry> patched_entries;
};

SubtitleRuntime g_subtitles;
std::mutex g_subtitle_mutex;
bool g_end_dialogue_active = false;
int g_subtitle_diag_logged = 0;

void LogUnmatchedSubtitleTextLocked(const char* source, const std::u16string& text) {
  if (!g_end_dialogue_active || g_subtitle_diag_logged >= 200) return;
  ++g_subtitle_diag_logged;
  std::string ascii;
  ascii.reserve(text.size());
  for (char16_t c : text) {
    ascii.push_back(c >= 32 && c < 127 ? static_cast<char>(c) : '?');
  }
  REXLOG_INFO("MAD3 diag subtitle {} unmatched len={} text=\"{}\"", source, text.size(), ascii);
}
constexpr u32 kFakeWrapperSize = 0x60;

std::u16string Utf8ToUtf16(const char* s) {
  std::u16string out;
  const auto* p = reinterpret_cast<const unsigned char*>(s);
  while (*p) {
    u32 cp = *p++;
    if (cp < 0x80) {
      out.push_back(static_cast<char16_t>(cp));
    } else if ((cp & 0xE0) == 0xC0 && p[0]) {
      cp = ((cp & 0x1F) << 6) | (p[0] & 0x3F);
      p += 1;
      out.push_back(static_cast<char16_t>(cp));
    } else if ((cp & 0xF0) == 0xE0 && p[0] && p[1]) {
      cp = ((cp & 0x0F) << 12) | ((p[0] & 0x3F) << 6) | (p[1] & 0x3F);
      p += 2;
      out.push_back(static_cast<char16_t>(cp));
    } else if ((cp & 0xF8) == 0xF0 && p[0] && p[1] && p[2]) {
      cp = ((cp & 0x07) << 18) | ((p[0] & 0x3F) << 12) | ((p[1] & 0x3F) << 6) |
           (p[2] & 0x3F);
      p += 3;
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out.push_back(static_cast<char16_t>('?'));
    }
  }
  return out;
}

void InitSubtitleRuntimeLocked() {
  if (g_subtitles.initialized) return;
  g_subtitles.p_text.reserve(kDialogueTextMapCount);
  g_subtitles.x_text.reserve(kDialogueTextMapCount);
  g_subtitles.guest_text.assign(kDialogueTextMapCount, 0);
  g_subtitles.guest_text_utf8.assign(kDialogueTextMapCount, 0);
  g_subtitles.guest_wrapper.assign(kDialogueTextMapCount, 0);
  g_subtitles.logged.assign(kDialogueTextMapCount, false);
  for (size_t i = 0; i < kDialogueTextMapCount; ++i) {
    g_subtitles.p_text.push_back(Utf8ToUtf16(kDialogueTextMap[i].p_utf8));
    g_subtitles.x_text.push_back(Utf8ToUtf16(kDialogueTextMap[i].x_utf8));
  }
  g_subtitles.initialized = true;
}

bool FindSubtitleReplacementLocked(const std::u16string& text, size_t* index) {
  for (size_t i = 0; i < g_subtitles.p_text.size(); ++i) {
    if (g_subtitles.p_text[i] == text) {
      *index = i;
      return true;
    }
  }
  return false;
}

bool ReadGuestUtf16(const MemoryView& mv, u32 addr, u32 max_chars, std::u16string* out) {
  if (!IsValidGuestPtr(addr) || max_chars == 0) return false;
  out->clear();
  out->reserve(96);
  const u32 limit = max_chars < 2048 ? max_chars : 2048;
  u32 i = 0;
  while (i < limit) {
    const u32 at = addr + i * 2;
    if (at < addr) return false;
    const u32 bytes_to_page = 0x1000u - (at & 0xFFFu);
    const u32 remaining = limit - i;
    if (bytes_to_page < 2) return false;
    u32 chunk_chars = bytes_to_page / 2;
    if (chunk_chars > remaining) chunk_chars = remaining;
    if (!IsSafeGuestReadable(mv, at, chunk_chars * 2)) return false;
    for (u32 k = 0; k < chunk_chars; ++k) {
      auto unit = mv.TryLoad<char16_t>(at + k * 2);
      if (!unit) return false;
      if (*unit == 0) return true;
      out->push_back(*unit);
    }
    i += chunk_chars;
  }
  return false;
}

bool ReadGuestUtf8Text(const MemoryView& mv, u32 addr, u32 max_bytes, std::u16string* out) {
  if (!IsValidGuestPtr(addr) || max_bytes == 0) return false;
  std::string bytes;
  bytes.reserve(128);
  bool terminated = false;
  for (u32 i = 0; i < max_bytes; ++i) {
    if (!IsSafeGuestReadable(mv, addr + i, 1)) return false;
    auto ch = mv.TryLoad<u8>(addr + i);
    if (!ch) return false;
    if (*ch == 0) {
      terminated = true;
      break;
    }
    bytes.push_back(static_cast<char>(*ch));
  }
  if (!terminated) return false;
  *out = Utf8ToUtf16(bytes.c_str());
  return true;
}

u32 EnsureGuestUtf8Locked(size_t index, const MemoryView& mv) {
  if (index >= g_subtitles.guest_text_utf8.size()) return 0;
  if (g_subtitles.guest_text_utf8[index] != 0) return g_subtitles.guest_text_utf8[index];
  const char* text = kDialogueTextMap[index].x_utf8;
  const size_t len = std::strlen(text) + 1;
  const u32 addr = AllocGuest(static_cast<u32>(len), 16);
  if (addr == 0) return 0;
  for (size_t i = 0; i < len; ++i) {
    if (!mv.TryStore<u8>(addr + static_cast<u32>(i), static_cast<u8>(text[i]))) return 0;
  }
  g_subtitles.guest_text_utf8[index] = addr;
  return addr;
}

u32 EnsureGuestTextLocked(size_t index, const MemoryView& mv) {
  if (index >= g_subtitles.guest_text.size()) return 0;
  if (g_subtitles.guest_text[index] != 0) return g_subtitles.guest_text[index];
  const std::u16string& text = g_subtitles.x_text[index];
  const u32 bytes = static_cast<u32>((text.size() + 1) * sizeof(char16_t));
  const u32 addr = AllocGuest(bytes, 16);
  if (addr == 0) return 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if (!mv.TryStore<char16_t>(addr + static_cast<u32>(i * 2), text[i])) return 0;
  }
  if (!mv.TryStore<char16_t>(addr + static_cast<u32>(text.size() * 2), 0)) return 0;
  g_subtitles.guest_text[index] = addr;
  return addr;
}

// Replaces the string of a string-table entry returned by sub_82277580.
// The original entry belongs to the loaded map's shared table, so a private
// wrapper is returned for the substituted entry instead of mutating the table.
bool SubstituteEntry(u32* entry_io, const MemoryView& mv) {
  std::lock_guard lock(g_subtitle_mutex);
  InitSubtitleRuntimeLocked();
  const u32 src = *entry_io;
  u32 text_ptr = 0;
  if (!ReadGuestU32(mv, src + 24, &text_ptr) || text_ptr == 0) return false;
  std::u16string text;
  if (!ReadGuestUtf16(mv, text_ptr, 1024, &text)) return false;
  size_t index = 0;
  if (!FindSubtitleReplacementLocked(text, &index)) {
    LogUnmatchedSubtitleTextLocked("entry", text);
    return false;
  }

  const u32 new_text = EnsureGuestTextLocked(index, mv);
  if (new_text == 0) return false;

  std::array<u32, kFakeWrapperSize / 4> words{};
  size_t copied = 0;
  for (; copied < words.size(); ++copied) {
    u32 value = 0;
    if (!ReadGuestU32(mv, src + static_cast<u32>(copied * 4), &value)) break;
    words[copied] = value;
  }
  // Known fields used by callers: +24 text pointer, +32 table value.
  if (copied < 9) return false;
  words[6] = new_text;

  u32 dst = g_subtitles.guest_wrapper[index];
  if (dst == 0) {
    dst = AllocGuest(kFakeWrapperSize, 16);
    if (dst == 0) return false;
    g_subtitles.guest_wrapper[index] = dst;
  }
  for (size_t i = 0; i < words.size(); ++i) {
    if (!mv.TryStore<u32>(dst + static_cast<u32>(i * 4), words[i])) return false;
  }
  *entry_io = dst;
  if (!g_subtitles.logged[index]) {
    g_subtitles.logged[index] = true;
    REXLOG_INFO("MAD3 dialogue: subtitle entry substituted ({} chars -> {} chars, index {})",
                text.size(), g_subtitles.x_text[index].size(), index);
  }
  return true;
}

// Replaces the UTF-16 text copied into the caller's buffer by sub_82279458.
void SubstituteOutput(u32 dst, u32 max_chars, const MemoryView& mv) {
  std::u16string text;
  if (!ReadGuestUtf16(mv, dst, max_chars, &text)) return;
  std::lock_guard lock(g_subtitle_mutex);
  InitSubtitleRuntimeLocked();
  size_t index = 0;
  if (!FindSubtitleReplacementLocked(text, &index)) {
    LogUnmatchedSubtitleTextLocked("output", text);
    return;
  }
  const std::u16string& repl = g_subtitles.x_text[index];
  size_t count = repl.size();
  if (count + 1 > max_chars) count = max_chars > 0 ? max_chars - 1 : 0;
  for (size_t i = 0; i < count; ++i) {
    if (!mv.TryStore<char16_t>(dst + static_cast<u32>(i * 2), repl[i])) return;
  }
  if (max_chars > 0) {
    mv.TryStore<char16_t>(dst + static_cast<u32>(count * 2), 0);
  }
  if (!g_subtitles.logged[index]) {
    g_subtitles.logged[index] = true;
    REXLOG_INFO("MAD3 dialogue: subtitle output substituted ({} chars -> {} chars, index {})",
                text.size(), repl.size(), index);
  }
}

bool MatchSubtitleTextAtLocked(const MemoryView& mv, u32 addr, size_t* index,
                               bool* is_utf16) {
  std::u16string text;
  if (ReadGuestUtf16(mv, addr, 1024, &text) && FindSubtitleReplacementLocked(text, index)) {
    *is_utf16 = true;
    return true;
  }
  if (ReadGuestUtf8Text(mv, addr, 512, &text) &&
      FindSubtitleReplacementLocked(text, index)) {
    *is_utf16 = false;
    return true;
  }
  return false;
}

int g_payload_diag_logged = 0;
int g_vo_display_logged = 0;

// The VoiceOver display path evaluates its subtitle string into a small
// payload buffer and passes it to sub_82250320 along with the global subtitle
// manager. Replace any P localized string referenced by that payload (either
// directly or inside the 64-byte value block at payload+16) with the matching
// X subtitle, allocated in guest memory in the same encoding.
bool SubstituteSubtitlePayload(u32 payload, const MemoryView& mv, bool* matched) {
  *matched = false;
  std::lock_guard lock(g_subtitle_mutex);
  InitSubtitleRuntimeLocked();
  u32 words[6] = {};
  for (int i = 0; i < 6; ++i) {
    if (!ReadGuestU32(mv, payload + static_cast<u32>(i * 4), &words[i])) return false;
  }
  for (int i = 0; i < 6; ++i) {
    const u32 ptr = words[i];
    if (!IsValidGuestPtr(ptr)) continue;
    size_t index = 0;
    bool is_utf16 = false;
    if (!MatchSubtitleTextAtLocked(mv, ptr, &index, &is_utf16)) continue;
    const u32 repl =
        is_utf16 ? EnsureGuestTextLocked(index, mv) : EnsureGuestUtf8Locked(index, mv);
    if (repl == 0) continue;
    if (!WriteGuestU32(mv, payload + static_cast<u32>(i * 4), repl)) continue;
    REXLOG_INFO("MAD3 dialogue: subtitle payload slot {} substituted (index {}, {})", i,
                index, is_utf16 ? "utf16" : "utf8");
    *matched = true;
    return true;
  }

  const u32 block = words[4];
  if (!IsSafeGuestReadable(mv, block, 64)) return false;
  std::array<u8, 64> bytes{};
  for (u32 i = 0; i < bytes.size(); ++i) {
    auto ch = mv.TryLoad<u8>(block + i);
    if (!ch) break;
    bytes[i] = *ch;
  }
  for (u32 off = 0; off + 4 <= bytes.size(); off += 4) {
    u32 ptr = 0;
    if (!ReadGuestU32(mv, block + off, &ptr) || !IsValidGuestPtr(ptr)) continue;
    size_t index = 0;
    bool is_utf16 = false;
    if (!MatchSubtitleTextAtLocked(mv, ptr, &index, &is_utf16)) continue;
    const u32 repl =
        is_utf16 ? EnsureGuestTextLocked(index, mv) : EnsureGuestUtf8Locked(index, mv);
    if (repl == 0) continue;
    const u32 copy = AllocGuest(static_cast<u32>(bytes.size()), 16);
    if (copy == 0) continue;
    for (u32 i = 0; i < bytes.size(); ++i) {
      if (!mv.TryStore<u8>(copy + i, bytes[i])) return false;
    }
    if (!WriteGuestU32(mv, copy + off, repl)) continue;
    if (!WriteGuestU32(mv, payload + 16, copy)) continue;
    REXLOG_INFO("MAD3 dialogue: subtitle payload block+{} substituted (index {}, {})", off,
                index, is_utf16 ? "utf16" : "utf8");
    *matched = true;
    return true;
  }
  return false;
}

void LogSubtitlePayloadDiag(u32 payload, const MemoryView& mv) {
  if (!g_end_dialogue_active || g_payload_diag_logged >= 24) return;
  ++g_payload_diag_logged;
  u32 words[6] = {};
  for (int i = 0; i < 6; ++i) {
    if (!ReadGuestU32(mv, payload + static_cast<u32>(i * 4), &words[i])) return;
  }
  const u32 block = words[4];
  std::string hex;
  std::string ascii;
  hex.reserve(140);
  ascii.reserve(72);
  if (IsSafeGuestReadable(mv, block, 64)) {
    static constexpr char kHex[] = "0123456789abcdef";
    for (u32 i = 0; i < 64; ++i) {
      auto ch = mv.TryLoad<u8>(block + i);
      if (!ch) break;
      hex.push_back(kHex[*ch >> 4]);
      hex.push_back(kHex[*ch & 15]);
      if ((i & 3) == 3) hex.push_back(' ');
      ascii.push_back(*ch >= 32 && *ch < 127 ? static_cast<char>(*ch) : '.');
    }
  }
  REXLOG_INFO("MAD3 diag subtitle payload={:08x} words=[{:08x},{:08x},{:08x},{:08x},{:08x},{:08x}] block={:08x} bytes={} ascii=\"{}\"",
              payload, words[0], words[1], words[2], words[3], words[4], words[5], block,
              hex, ascii);
}

// Patch the localized string-table entries of the P map in place so every
// subtitle lookup (including direct entry-pointer readers that bypass the
// gcStringTableValue getters) shows the skipped mission's X text.
int PatchLoadedSubtitleEntries(const MemoryView& mv) {
  constexpr u32 kRegistryAddr = 0x8249B800u;  // handle -> object table
  constexpr u32 kRegistryCount = 65536u;
  if (!IsSafeGuestReadable(mv, kRegistryAddr, kRegistryCount * 4)) {
    REXLOG_INFO("MAD3 dialogue: subtitle entry scan skipped (registry unreadable)");
    return 0;
  }
  std::lock_guard lock(g_subtitle_mutex);
  InitSubtitleRuntimeLocked();
  int tables = 0;
  int patched = 0;
  std::vector<u32> seen_tables;
  for (u32 i = 0; i < kRegistryCount; ++i) {
    auto value = mv.TryLoad<u32>(kRegistryAddr + i * 4);
    if (!value || *value == 0) continue;
    const u32 obj = *value;
    if (!IsSafeGuestReadable(mv, obj, 0x60)) continue;
    const u32 vtable = mv.Load<u32>(obj);
    if (vtable != 0x8200C3F0u) continue;  // gcStringTable
    bool already_seen = false;
    for (u32 seen : seen_tables) {
      if (seen == obj) {
        already_seen = true;
        break;
      }
    }
    if (already_seen) continue;
    seen_tables.push_back(obj);
    ++tables;
    const u32 entries = mv.Load<u32>(obj + 88);
    if (entries == 0) continue;
    if (!IsSafeGuestReadable(mv, entries - 4, 4)) continue;
    const u32 count = mv.Load<u32>(entries - 4);
    if (count == 0 || count > 20000) continue;
    if (!IsSafeGuestReadable(mv, entries, count * 4)) continue;
    for (u32 j = 0; j < count; ++j) {
      const u32 entry = mv.Load<u32>(entries + j * 4);
      if (entry == 0) continue;
      if (!IsSafeGuestReadable(mv, entry, 36)) continue;
      const u32 text_ptr = mv.Load<u32>(entry + 24);
      if (text_ptr == 0) continue;
      std::u16string text;
      if (!ReadGuestUtf16(mv, text_ptr, 1024, &text)) continue;
      size_t index = 0;
      if (g_subtitles.p_text.empty()) continue;
      bool matched = false;
      for (size_t p = 0; p < g_subtitles.p_text.size(); ++p) {
        if (g_subtitles.p_text[p] == text) {
          index = p;
          matched = true;
          break;
        }
      }
      if (!matched) continue;
      const u32 repl = EnsureGuestTextLocked(index, mv);
      if (repl == 0) continue;
      if (!mv.TryStore<u32>(entry + 24, repl)) continue;
      g_subtitles.patched_entries.push_back({obj, entry, text_ptr});
      const u32 key = mv.Load<u32>(entry + 32);
      ++patched;
      REXLOG_INFO("MAD3 dialogue: string table entry patched table={:08x} vt={:08x} key={:08x} index={}",
                  obj, vtable, key, index);
    }
  }
  REXLOG_INFO("MAD3 dialogue: subtitle entry scan tables={} patched={}", tables, patched);
  return patched;
}

// gcStringTable owns its entry text strings and frees them in its destructor.
// Restore the original pointers before destruction so the game's allocator
// frees valid buffers instead of our replacement allocations.
int RestorePatchedSubtitleEntries(const MemoryView& mv, u32 table) {
  std::lock_guard lock(g_subtitle_mutex);
  int restored = 0;
  for (size_t i = 0; i < g_subtitles.patched_entries.size();) {
    const PatchedStringEntry rec = g_subtitles.patched_entries[i];
    if (rec.table != table) {
      ++i;
      continue;
    }
    if (mv.TryStore<u32>(rec.entry + 24, rec.original_text)) ++restored;
    g_subtitles.patched_entries[i] = g_subtitles.patched_entries.back();
    g_subtitles.patched_entries.pop_back();
  }
  if (restored > 0) {
    REXLOG_INFO("MAD3 dialogue: restored {} patched string entries before unload", restored);
  }
  return restored;
}

// ---------------------------------------------------------------------------
// Cross-map VoiceOver audio substitution.
// ---------------------------------------------------------------------------
std::mutex g_audio_log_mutex;
std::vector<u64> g_audio_logged;

struct AudioNameEntry {
  std::string p_name;
  std::string x_name;
  u64 p_vo = 0;
  u64 x_vo = 0;
};

std::vector<AudioNameEntry> g_audio_names;
bool g_audio_names_initialized = false;

std::string FormatVoiceOverName(u64 id, bool with_extension) {
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%016llX%s", static_cast<unsigned long long>(id),
                with_extension ? ".str" : "");
  return std::string(buf);
}

void InitAudioNamesLocked() {
  if (g_audio_names_initialized) return;
  g_audio_names.reserve(kDialogueAudioMapCount * 2);
  for (size_t i = 0; i < kDialogueAudioMapCount; ++i) {
    AudioNameEntry entry;
    entry.p_vo = kDialogueAudioMap[i].p_vo;
    entry.x_vo = kDialogueAudioMap[i].x_vo;
    entry.p_name = FormatVoiceOverName(entry.p_vo, true);
    entry.x_name = FormatVoiceOverName(entry.x_vo, true);
    g_audio_names.push_back(entry);
    // Also accept the bare 16-character id if an object stores no extension.
    entry.p_name = FormatVoiceOverName(entry.p_vo, false);
    entry.x_name = FormatVoiceOverName(entry.x_vo, false);
    g_audio_names.push_back(entry);
  }
  g_audio_names_initialized = true;
}

bool EqualsIgnoreCaseAscii(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    unsigned char ca = static_cast<unsigned char>(a[i]);
    unsigned char cb = static_cast<unsigned char>(b[i]);
    if (ca >= 'a' && ca <= 'z') ca = static_cast<unsigned char>(ca - 'a' + 'A');
    if (cb >= 'a' && cb <= 'z') cb = static_cast<unsigned char>(cb - 'a' + 'A');
    if (ca != cb) return false;
  }
  return true;
}

// Returns true and sets *out_replacement when the filename at obj+264 is one of
// the cross-map P VoiceOver filenames. The field is an ASCII "<ID>.str" string
// (the audio stream loader formats it as <folder>/<language>/<filename>).
bool FindAudioReplacement(const std::string& name, std::string* out_replacement, u64* out_p,
                          u64* out_x) {
  std::lock_guard lock(g_audio_log_mutex);
  InitAudioNamesLocked();
  for (const AudioNameEntry& entry : g_audio_names) {
    if (EqualsIgnoreCaseAscii(name, entry.p_name)) {
      *out_replacement = entry.x_name;
      *out_p = entry.p_vo;
      *out_x = entry.x_vo;
      return true;
    }
  }
  return false;
}

void LogAudioRemapOnce(u64 p_vo, u64 x_vo, const std::string& name, const std::string& repl,
                       u32 caller_lr) {
  std::lock_guard lock(g_audio_log_mutex);
  for (u64 seen : g_audio_logged) {
    if (seen == p_vo) return;
  }
  if (g_audio_logged.size() >= 64) return;
  g_audio_logged.push_back(p_vo);
  REXLOG_INFO("MAD3 dialogue: voiceover remapped {} -> {} (0x{:016x} -> 0x{:016x}) lr=0x{:08x}",
              name, repl, p_vo, x_vo, caller_lr);
}

// ---------------------------------------------------------------------------
// Same-map gcDoSwitch case-body redirection.
// ---------------------------------------------------------------------------
struct CineEventRef {
  u32 obj = 0;
  u32 time = 0;
};

struct CaseEventList {
  CineEventRef items[24];
  int count = 0;
  u32 list_addr = 0;
  u32 list_count = 0;
};

struct CaseGraphInfo {
  u32 case_obj = 0;
  u32 body = 0;
  CaseEventList events;
};

void SortEventList(CaseEventList* list) {
  for (int i = 1; i < list->count; ++i) {
    const CineEventRef key = list->items[i];
    int j = i - 1;
    while (j >= 0 && list->items[j].time > key.time) {
      list->items[j + 1] = list->items[j];
      --j;
    }
    list->items[j + 1] = key;
  }
}

bool ContainsEventTime(const CaseEventList& list, u32 time) {
  for (int i = 0; i < list.count; ++i) {
    if (list.items[i].time == time) return true;
  }
  return false;
}

// Walks a script case body through its command objects (gcDoPlayCinematic,
// gcDoEvaluation) to the gcCinematic event list and collects every
// gcCinematicEvent object's timestamp. Only known object layouts are read, so
// adjacent heap memory is never mistaken for part of an object.
bool CollectCaseEvents(const MemoryView& mv, u32 body, CaseEventList* out) {
  out->count = 0;
  if (!IsAlignedGuestPtr(body)) return false;
  u32 body_count = 0;
  if (!ReadGuestU32(mv, body - 4, &body_count) || body_count == 0 || body_count > 64)
    return false;

  constexpr int kMaxNodes = 256;
  struct Node {
    u32 addr;
    u32 scan_bytes;
    uint8_t depth;
    bool is_array;
  };
  Node queue[kMaxNodes];
  u32 visited[kMaxNodes];
  int head = 0;
  int tail = 0;
  int visited_count = 0;

  auto add = [&](u32 addr, int depth, u32 scan_bytes, bool is_array) {
    if (tail >= kMaxNodes || depth > 8) return;
    if (!IsAlignedGuestPtr(addr) || addr < 0x90000000u) return;
    if (!mv.TryTranslateVirtual<const u8*>(addr)) return;
    for (int i = 0; i < visited_count; ++i) {
      if (visited[i] == addr) return;
    }
    visited[visited_count++] = addr;
    queue[tail++] = {addr, scan_bytes, static_cast<uint8_t>(depth), is_array};
  };

  add(body, 0, body_count * 4, true);
  while (head < tail) {
    const Node node = queue[head++];
    u32 vtable = 0;
    if (!node.is_array && ReadGuestU32(mv, node.addr, &vtable)) {
      if (vtable == 0x8201606Cu) {  // gcCinematicEvent
        u32 time = 0;
        if (ReadGuestU32(mv, node.addr + 12, &time) && out->count < 24) {
          out->items[out->count++] = {node.addr, time};
        }
        continue;
      }
      if (vtable == 0x820160F0u && node.depth < 8) {  // gcExternalCinematic
        // The embedded gcCinematic starts at +88.
        add(node.addr + 88u, node.depth + 1, 0, false);
        continue;
      }
      if (vtable == 0x820160A8u && node.depth < 8) {  // gcCinematic
        u32 list = 0;
        if (ReadGuestU32(mv, node.addr + 88, &list) && IsAlignedGuestPtr(list)) {
          u32 count = 0;
          if (ReadGuestU32(mv, list - 4, &count) && count >= 1 && count <= 32) {
            if (out->list_addr == 0) {
              out->list_addr = list;
              out->list_count = count;
            }
            add(list, node.depth + 1, count * 4, true);
          }
        }
        continue;
      }
      if (vtable == 0x8200D4DCu && node.depth < 8) {  // gcDoEvaluation
        constexpr u32 kBranchOffsets[2] = {16u, 24u};
        for (u32 off : kBranchOffsets) {
          u32 branch = 0;
          if (!ReadGuestU32(mv, node.addr + off, &branch) || !IsAlignedGuestPtr(branch))
            continue;
          u32 count = 0;
          if (ReadGuestU32(mv, branch - 4, &count) && count >= 1 && count <= 64) {
            add(branch, node.depth + 1, count * 4, true);
          }
        }
        continue;
      }
      u32 scan_bytes = 0x60u;
      switch (vtable) {
        case 0x8201285Cu:  // gcDoPlayCinematic
          scan_bytes = 0x54u;
          break;
        case 0x82016D04u:  // gcCinematicInstance
          scan_bytes = 0x5Cu;
          break;
        default:
          scan_bytes = 0x40u;
          break;
      }
      for (u32 off = 0; off + 4 <= scan_bytes; ++off) {
        if ((off & 3u) != 0u) continue;
        u32 word = 0;
        if (!ReadGuestU32(mv, node.addr + off, &word)) break;
        if (vtable == 0x8201285Cu && off == 68u && IsAlignedGuestPtr(word)) {
          u32 count = 0;
          if (ReadGuestU32(mv, word - 4, &count) && count >= 1 && count <= 32) {
            add(word, node.depth + 1, count * 4, true);
            continue;
          }
        }
        if (!IsValidGuestPtr(word)) continue;
        const u32 candidate = (word & 3u) == 0u ? word : (word & ~3u);
        add(candidate, node.depth + 1, 0, false);
      }
    } else if (node.is_array) {
      const u32 scan_bytes = node.scan_bytes > 0x200u ? 0x200u : node.scan_bytes;
      for (u32 off = 0; off + 4 <= scan_bytes; off += 4) {
        u32 word = 0;
        if (!ReadGuestU32(mv, node.addr + off, &word)) break;
        if (!IsValidGuestPtr(word)) continue;
        const u32 candidate = (word & 3u) == 0u ? word : (word & ~3u);
        add(candidate, node.depth + 1, 0, false);
      }
    }
  }
  SortEventList(out);
  return out->count > 0;
}

bool PatchTimelineEvents(const MemoryView& mv, const CaseEventList& events,
                         const EndCineTimelineDef& def) {
  if (IsReplayActive(mv)) return false;
  if (events.count != def.p_count + 1) return false;
  for (int i = 0; i < def.p_count; ++i) {
    if (events.items[i].time != def.p_vo_times[i]) return false;
  }
  if (events.items[def.p_count].time != def.p_callback_time) return false;

  for (int i = 0; i < def.p_count; ++i) {
    u32 new_time = 0;
    if (i < def.x_count) {
      new_time = def.x_vo_times[i];
    } else {
      new_time = def.x_callback_time + 300u * static_cast<u32>(i - def.x_count + 1);
    }
    if (!WriteGuestU32(mv, events.items[i].obj + 12, new_time)) return false;
  }
  if (!WriteGuestU32(mv, events.items[def.p_count].obj + 12, def.x_callback_time)) return false;
  g_end_dialogue_active = true;
  REXLOG_INFO("MAD3 dialogue: cross-map timeline {} patched ({} VO events, {} extra, callback {} -> {})",
              def.name, def.p_count, def.p_count - def.x_count, def.p_callback_time,
              def.x_callback_time);
  if (def.cross_map != 0) {
    if (def.p_count > def.x_count) {
      if (events.list_addr != 0 && events.list_count >= static_cast<u32>(events.count) &&
          IsSafeGuestReadable(mv, events.list_addr, events.list_count * 4)) {
        u32 drop[8];
        int ndrop = 0;
        for (int i = def.x_count; i < def.p_count; ++i) drop[ndrop++] = events.items[i].obj;
        u32 kept[24];
        u32 nkept = 0;
        for (u32 i = 0; i < events.list_count; ++i) {
          auto value = mv.TryLoad<u32>(events.list_addr + i * 4);
          if (!value) return true;
          bool removed = false;
          for (int d = 0; d < ndrop; ++d) {
            if (*value == drop[d]) {
              removed = true;
              break;
            }
          }
          if (!removed && nkept < 24) kept[nkept++] = *value;
        }
        for (u32 i = 0; i < nkept; ++i) {
          if (!mv.TryStore<u32>(events.list_addr + i * 4, kept[i])) return true;
        }
        if (mv.TryStore<u32>(events.list_addr - 4, nkept)) {
          REXLOG_INFO("MAD3 dialogue: removed {} extra P events from cinematic list ({} remain)",
                      ndrop, nkept);
        }
      } else {
        for (int i = def.x_count; i < def.p_count; ++i) {
          const u32 obj = events.items[i].obj;
          WriteGuestU32(mv, obj + 12, def.x_callback_time);
          WriteGuestU32(mv, obj + 48, 0);
          WriteGuestU32(mv, obj + 52, 0);
          WriteGuestU32(mv, obj + 60, 0);
        }
      }
    }
    PatchLoadedSubtitleEntries(mv);
  }
  return true;
}

bool TryPatchResolvedCinematic(const MemoryView& mv, u32 obj) {
  if (IsReplayActive(mv)) return false;
  if (!IsAlignedGuestPtr(obj)) return false;
  u32 vtable = 0;
  if (!ReadGuestU32(mv, obj, &vtable)) return false;
  if (vtable == 0x820160F0u) {  // gcExternalCinematic embeds gcCinematic at +88.
    obj += 88;
    if (!IsAlignedGuestPtr(obj) || !ReadGuestU32(mv, obj, &vtable)) return false;
  }
  if (vtable != 0x820160A8u) return false;
  u32 list = 0;
  if (!ReadGuestU32(mv, obj + 88, &list) || !IsAlignedGuestPtr(list)) return false;
  u32 count = 0;
  if (!ReadGuestU32(mv, list - 4, &count) || count < 2 || count > 24) return false;

  CaseEventList events;
  for (u32 i = 0; i < count; ++i) {
    u32 event_obj = 0;
    if (!ReadGuestU32(mv, list + i * 4, &event_obj) || !IsAlignedGuestPtr(event_obj))
      continue;
    u32 event_vtable = 0;
    // The London Escape END cinematic contains an extra non-event
    // placeholder ("Missing VO File") in the same list. Ignore anything
    // that is not a real gcCinematicEvent instead of rejecting the whole
    // cinematic.
    if (!ReadGuestU32(mv, event_obj, &event_vtable) || event_vtable != 0x8201606Cu)
      continue;
    u32 time = 0;
    if (!ReadGuestU32(mv, event_obj + 12, &time) || events.count >= 24) continue;
    events.items[events.count++] = {event_obj, time};
  }
  events.list_addr = list;
  events.list_count = count;
  SortEventList(&events);

  auto match_timeline = [&](const EndCineTimelineDef& def, CaseEventList* out) -> bool {
    if (events.count == def.p_count + 1) {
      bool exact = true;
      for (int i = 0; i < def.p_count; ++i) {
        if (events.items[i].time != def.p_vo_times[i]) {
          exact = false;
          break;
        }
      }
      if (exact && events.items[def.p_count].time == def.p_callback_time) {
        *out = events;
        return true;
      }
    }
    // Map61 (London Escape) has an additional malformed entry in the list;
    // select the expected VO/callback events by exact timestamp.
    if (events.count < def.p_count + 1) return false;
    CaseEventList sub{};
    sub.list_addr = events.list_addr;
    sub.list_count = events.list_count;
    bool used[24] = {};
    for (int i = 0; i < def.p_count; ++i) {
      int found = -1;
      for (int j = 0; j < events.count; ++j) {
        if (!used[j] && events.items[j].time == def.p_vo_times[i]) {
          found = j;
          break;
        }
      }
      if (found < 0) return false;
      used[found] = true;
      sub.items[sub.count++] = events.items[found];
    }
    int cb = -1;
    for (int j = 0; j < events.count; ++j) {
      if (!used[j] && events.items[j].time == def.p_callback_time) {
        cb = j;
        break;
      }
    }
    if (cb < 0) return false;
    sub.items[sub.count++] = events.items[cb];
    *out = sub;
    return true;
  };

  for (size_t t = 0; t < kEndCineTimelineCount; ++t) {
    const EndCineTimelineDef& def = kEndCineTimelines[t];
    if (def.cross_map == 0) continue;
    CaseEventList matched;
    if (!match_timeline(def, &matched)) continue;
    if (PatchTimelineEvents(mv, matched, def)) return true;
  }
  return false;
}

int EndCineMapIndexForDef(const EndCineTimelineDef& def) {
  // GAME_LoadMap map indices (GAM map table index minus one; verified from
  // mission log mapIndex values) of each transition's P map.
  if (std::strcmp(def.name, "skip5") == 0 || std::strcmp(def.name, "skip7") == 0) return 4;
  if (std::strcmp(def.name, "skip9") == 0) return 5;
  if (std::strcmp(def.name, "skip15") == 0) return 6;
  if (std::strcmp(def.name, "skip20") == 0) return 7;
  if (std::strcmp(def.name, "skip22") == 0) return 8;
  if (std::strcmp(def.name, "skip29") == 0) return 10;
  if (std::strcmp(def.name, "skip31") == 0) return 11;
  if (std::strcmp(def.name, "skip35") == 0) return 60;
  if (std::strcmp(def.name, "skip41") == 0) return 13;
  if (std::strcmp(def.name, "skip43") == 0) return 14;
  if (std::strcmp(def.name, "skip47/48") == 0) return 61;
  return -1;
}

struct SwitchSwap {
  bool active = false;
  u32 p_case = 0;
  u32 x_case = 0;
  u32 p_body = 0;
  u32 x_body = 0;
};

SwitchSwap PrepareEndSwitch(const MemoryView& mv, u32 switch_obj) {
  SwitchSwap swap{};
  u32 expr = 0;
  u32 cases_array = 0;
  if (!ReadGuestU32(mv, switch_obj + 12, &expr) || !IsAlignedGuestPtr(expr)) return swap;
  u32 expr_vtable = 0;
  // gcValMapLoading expression (type 400) used by the map END switches.
  if (!ReadGuestU32(mv, expr, &expr_vtable) || expr_vtable != 0x8200C7FCu) return swap;
  if (IsReplayActive(mv)) return swap;
  if (!ReadGuestU32(mv, switch_obj + 16, &cases_array) || !IsAlignedGuestPtr(cases_array))
    return swap;
  u32 case_count = 0;
  if (!ReadGuestU32(mv, cases_array - 4, &case_count) || case_count < 2 || case_count > 16)
    return swap;

  CaseGraphInfo cases[16];
  int ncases = 0;
  for (u32 i = 0; i < case_count; ++i) {
    u32 case_obj = 0;
    if (!ReadGuestU32(mv, cases_array + i * 4, &case_obj) || !IsAlignedGuestPtr(case_obj))
      continue;
    u32 body = 0;
    ReadGuestU32(mv, case_obj + 20, &body);
    CaseGraphInfo info;
    info.case_obj = case_obj;
    info.body = body;
    if (IsAlignedGuestPtr(body)) CollectCaseEvents(mv, body, &info.events);
    cases[ncases++] = info;
  }
  if (ncases < 2) return swap;
  if (g_switch_diag_logged.fetch_add(1) < 12) {
    std::string counts;
    for (int i = 0; i < ncases; ++i) {
      if (i) counts += ",";
      counts += std::to_string(cases[i].events.count);
    }
    REXLOG_INFO("MAD3 diag ends switch cases={} event_counts=[{}] replay={} map={}", ncases,
                counts, IsReplayActive(mv) ? 1 : 0,
                g_current_map_index.load(std::memory_order_relaxed));
  }

  // Same-map switches can be identified directly by the currently loaded map
  // index. (The gameplay cinematic objects are resolved lazily, so the old
  // event-timestamp probe cannot see their events before playback.)
  const int current_map = g_current_map_index.load(std::memory_order_relaxed);
  int best_def = -1;
  for (size_t t = 0; t < kEndCineTimelineCount; ++t) {
    const EndCineTimelineDef& def = kEndCineTimelines[t];
    if (def.cross_map != 0) continue;
    if (EndCineMapIndexForDef(def) != current_map) continue;
    if (def.p_slot < 0 || def.p_slot >= ncases || def.x_slot < 0 || def.x_slot >= ncases) {
      continue;
    }
    if (cases[def.p_slot].body == 0 || cases[def.x_slot].body == 0) continue;
    best_def = static_cast<int>(t);
    break;
  }
  // Fallback for any remaining case: find the transition whose P timeline is
  // present in its P case slot (used when map tracking is unavailable).
  if (best_def < 0) {
    int best_score = 0;
    for (size_t t = 0; t < kEndCineTimelineCount; ++t) {
      const EndCineTimelineDef& def = kEndCineTimelines[t];
      if (def.p_slot < 0 || def.p_slot >= ncases) continue;
      const CaseEventList& events = cases[def.p_slot].events;
      if (events.count == 0) continue;
      bool all_present = ContainsEventTime(events, def.p_callback_time);
      if (all_present) {
        for (int i = 0; i < def.p_count; ++i) {
          if (!ContainsEventTime(events, def.p_vo_times[i])) {
            all_present = false;
            break;
          }
        }
      }
      if (!all_present) continue;
      const int score = def.p_count * 4 + (events.count == def.p_count + 1 ? 2 : 0);
      if (score > best_score) {
        best_score = score;
        best_def = static_cast<int>(t);
      }
    }
  }
  if (best_def < 0) return swap;

  const EndCineTimelineDef& def = kEndCineTimelines[best_def];
  if (def.cross_map != 0) {
    if (cases[def.p_slot].events.count == def.p_count + 1) {
      PatchTimelineEvents(mv, cases[def.p_slot].events, def);
    }
    return swap;
  }

  const CaseGraphInfo& pcase = cases[def.p_slot];
  const CaseGraphInfo& xcase = cases[def.x_slot];
  if (pcase.body == 0 || xcase.body == 0 || pcase.case_obj == xcase.case_obj) return swap;
  if (!WriteGuestU32(mv, pcase.case_obj + 20, xcase.body)) return swap;
  if (!WriteGuestU32(mv, xcase.case_obj + 20, pcase.body)) {
    WriteGuestU32(mv, pcase.case_obj + 20, pcase.body);
    return swap;
  }
  swap.active = true;
  swap.p_case = pcase.case_obj;
  swap.x_case = xcase.case_obj;
  swap.p_body = pcase.body;
  swap.x_body = xcase.body;
  REXLOG_INFO("MAD3 dialogue: same-map switch {} swapped case {} -> {}", def.name, def.p_slot,
              def.x_slot);
  return swap;
}

void RestoreSameMapSwitch(const MemoryView& mv, const SwitchSwap& swap) {
  if (!swap.active) return;
  WriteGuestU32(mv, swap.p_case + 20, swap.p_body);
  WriteGuestU32(mv, swap.x_case + 20, swap.x_body);
}

// ---------------------------------------------------------------------------
// Runtime localization text replacements.
//
// When the game is booted directly from an unmodified ISO/disc extraction, its
// .loc archives still contain the original "Xbox 360"/"console" and
// "Press START" strings. Patch loaded gcStringTable entries at runtime so the
// same visible PC/Recompiled text replacements work without modifying assets.
// ---------------------------------------------------------------------------
u32 LocReadU32(const MemoryView& mv, u32 addr) {
  u32 value = 0;
  return ReadGuestU32(mv, addr, &value) ? value : 0;
}

struct LocTextPatch {
  u32 table;
  u32 entry;
  u32 original_text;
};

std::mutex g_loc_text_mutex;
std::vector<LocTextPatch> g_loc_text_patches;
std::vector<u32> g_loc_known_tables;
std::array<u32, kMad3LocTextReplacementCount> g_loc_replacement_buffers{};
std::atomic<u64> g_loc_text_last_scan_ms{0};

std::u16string NormalizeNbspTags(const std::u16string& text) {
  std::u16string out;
  out.reserve(text.size());
  static constexpr char16_t kTag[] = u"{nbsp}";
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == u'{' && i + 6 <= text.size()) {
      bool match = true;
      for (size_t k = 0; k < 6; ++k) {
        if (text[i + k] != kTag[k]) {
          match = false;
          break;
        }
      }
      if (match) {
        out.push_back(static_cast<char16_t>(0x00A0));
        i += 5;
        continue;
      }
    }
    out.push_back(text[i]);
  }
  return out;
}

u32 EnsureLocReplacementBuffer(int index, const std::u16string& text, const MemoryView& mv) {
  if (index < 0 || index >= kMad3LocTextReplacementCount) return 0;
  u32 buf = g_loc_replacement_buffers[index];
  if (buf != 0) return buf;
  const u32 bytes = static_cast<u32>((text.size() + 1) * sizeof(char16_t));
  buf = AllocGuest(bytes, 16);
  if (buf == 0) return 0;
  for (size_t i = 0; i < text.size(); ++i) {
    mv.TryStore<char16_t>(buf + static_cast<u32>(i * 2), text[i]);
  }
  mv.TryStore<char16_t>(buf + static_cast<u32>(text.size() * 2), 0);
  g_loc_replacement_buffers[index] = buf;
  return buf;
}

void PatchLocalizedStringTables(const MemoryView& mv) {
  if (!g_runtime_loc_patch_enabled.load(std::memory_order_relaxed)) return;
  const u64 now = Mad3TickCount64();
  const u64 last = g_loc_text_last_scan_ms.load(std::memory_order_relaxed);
  if (last != 0 && now - last < 100) return;
  g_loc_text_last_scan_ms.store(now, std::memory_order_relaxed);

  constexpr u32 kRegistryAddr = 0x8249B800u;
  constexpr u32 kRegistryCount = 65536u;
  if (!IsSafeGuestReadable(mv, kRegistryAddr, kRegistryCount * 4u)) return;
  const u8* reg = mv.TranslateVirtual<const u8*>(kRegistryAddr);
  if (!reg) return;

  std::array<std::u16string, kMad3LocTextReplacementCount> from_norm;
  std::array<std::u16string, kMad3LocTextReplacementCount> to_norm;
  for (int i = 0; i < kMad3LocTextReplacementCount; ++i) {
    from_norm[i] = NormalizeNbspTags(kMad3LocTextReplacements[i].from);
    to_norm[i] = NormalizeNbspTags(kMad3LocTextReplacements[i].to);
  }

  std::lock_guard lock(g_loc_text_mutex);
  for (u32 i = 0; i < kRegistryCount; ++i) {
    const u32 off = i * 4u;
    const u32 obj = (static_cast<u32>(reg[off]) << 24) |
                    (static_cast<u32>(reg[off + 1]) << 16) |
                    (static_cast<u32>(reg[off + 2]) << 8) |
                    static_cast<u32>(reg[off + 3]);
    if (obj == 0) continue;
    bool known = false;
    for (u32 t : g_loc_known_tables) {
      if (t == obj) {
        known = true;
        break;
      }
    }
    if (known) continue;
    auto vtable = mv.TryLoad<u32>(obj);
    if (!vtable || *vtable != 0x8200C3F0u) continue;
    const u32 entries = LocReadU32(mv, obj + 88);
    if (entries == 0 || !IsSafeGuestReadable(mv, entries - 4u, 4u)) continue;
    const u32 count = LocReadU32(mv, entries - 4u) & 0x3FFFFFFFu;
    if (count == 0 || count > 2000 || !IsSafeGuestReadable(mv, entries, count * 4u)) continue;
    for (u32 j = 0; j < count; ++j) {
      const u32 entry = LocReadU32(mv, entries + j * 4u);
      if (entry == 0 || !IsSafeGuestReadable(mv, entry, 36)) continue;
      const u32 text_ptr = LocReadU32(mv, entry + 24u);
      if (text_ptr == 0) continue;
      std::u16string text;
      if (!ReadGuestUtf16(mv, text_ptr, 1024, &text)) continue;
      const std::u16string text_norm = NormalizeNbspTags(text);
      for (int k = 0; k < kMad3LocTextReplacementCount; ++k) {
        if (text_norm != from_norm[k]) continue;
        const bool wide_nbsp = text_norm != text;
        const std::u16string target =
            wide_nbsp ? to_norm[k] : std::u16string(kMad3LocTextReplacements[k].to);
        const u32 repl = EnsureLocReplacementBuffer(k, target, mv);
        if (repl == 0) continue;
        if (!mv.TryStore<u32>(entry + 24u, repl)) continue;
        g_loc_text_patches.push_back({obj, entry, text_ptr});
        std::string matched_ascii;
        matched_ascii.reserve(from_norm[k].size());
        for (char16_t c : from_norm[k]) {
          matched_ascii.push_back(c < 128 ? static_cast<char>(c) : '?');
        }
        REXLOG_INFO("MAD3 text: runtime replacement applied in table={:08x} ({})", obj,
                    matched_ascii);
        break;
      }
    }
    g_loc_known_tables.push_back(obj);
  }
}

void HandleLocTextTableDestroyed(u32 table, const MemoryView& mv) {
  std::lock_guard lock(g_loc_text_mutex);
  for (size_t i = 0; i < g_loc_text_patches.size();) {
    const LocTextPatch rec = g_loc_text_patches[i];
    if (rec.table != table) {
      ++i;
      continue;
    }
    mv.TryStore<u32>(rec.entry + 24u, rec.original_text);
    g_loc_text_patches[i] = g_loc_text_patches.back();
    g_loc_text_patches.pop_back();
  }
  for (size_t i = 0; i < g_loc_known_tables.size(); ++i) {
    if (g_loc_known_tables[i] == table) {
      g_loc_known_tables[i] = g_loc_known_tables.back();
      g_loc_known_tables.pop_back();
      break;
    }
  }
}

// ---------------------------------------------------------------------------
// In-game "Minigames" city-map option (runtime hooks; no BEB/map edits).
//
// The Story city map has four CityOptions entries handled by DG_MM_Story
// OnSelect: 0 Replay (opens DG_Story_Replay), 1 Free Roam, 2 Publicity Stunt,
// 3 Banana Dash (calls Mission_LaunchBananaHavoc).  Repurpose option 3 into a
// Minigames menu: patch the runtime switch's case-3 body pointer to the
// case-0 dialog-opening body, while a host flag selects the minigame list in
// the existing replay dialog instead of the story-mission replay list.
// ---------------------------------------------------------------------------
u32 ReadU32Guest(const MemoryView& mv, u32 addr) {
  u32 v = 0;
  return ReadGuestU32(mv, addr, &v) ? v : 0;
}

std::atomic<bool> g_minigame_strings_patched{false};
std::atomic<u64> g_minigame_strings_last_try{0};
std::atomic<u32> g_minigame_text_buf{0};
std::mutex g_minigame_text_mutex;
struct MinigameTextPatch {
  u32 table;
  u32 entry;
  u32 original_text;
};
std::vector<MinigameTextPatch> g_minigame_text_patches;

u32 EnsureMinigamesGuestText(const MemoryView& mv) {
  u32 buf = g_minigame_text_buf.load(std::memory_order_relaxed);
  if (buf != 0) return buf;
  static constexpr char16_t kText[] = u"Minigames";
  const u32 bytes = static_cast<u32>(sizeof(kText));
  buf = AllocGuest(bytes, 16);
  if (buf == 0) return 0;
  for (u32 i = 0; i < bytes / 2; ++i) {
    if (!mv.TryStore<char16_t>(buf + i * 2, kText[i])) return 0;
  }
  g_minigame_text_buf.store(buf, std::memory_order_relaxed);
  return buf;
}

// Scan loaded gcStringTables for the DG_MM_Story UI table (identified by the
// language-independent loc keys 0x0513 "City Options" and 0x5a97 "Banana Dash")
// and replace the Banana Dash option text with "Minigames".  The runtime entry
// key at +32 is the big-endian {key_hash16, index16} word serialized in the
// .loc archive, so matching the hash works for every language (e.g. Italian
// "Opzioni della citta" / "Banane").  The English text fallback keeps the
// existing behavior if a table was rebuilt without loc keys.  The runtime
// string table entry pointers are restored before the table is destroyed so
// the game never frees our allocated buffer.
void PatchMinigameMenuText(const MemoryView& mv) {
  if (g_minigame_strings_patched.load(std::memory_order_acquire)) return;
  const u64 now = Mad3TickCount64();
  const u64 last = g_minigame_strings_last_try.load(std::memory_order_relaxed);
  if (last != 0 && now - last < 400) return;
  g_minigame_strings_last_try.store(now, std::memory_order_relaxed);

  constexpr u32 kRegistryAddr = 0x8249B800u;
  constexpr u32 kRegistryCount = 65536u;
  if (!IsSafeGuestReadable(mv, kRegistryAddr, kRegistryCount * 4)) return;
  std::vector<u32> seen_tables;
  for (u32 i = 0; i < kRegistryCount; ++i) {
    const u32 obj = ReadU32Guest(mv, kRegistryAddr + i * 4);
    if (obj == 0 || !IsSafeGuestReadable(mv, obj, 0x60)) continue;
    if (ReadU32Guest(mv, obj) != 0x8200C3F0u) continue;  // gcStringTable
    bool dup = false;
    for (u32 t : seen_tables) {
      if (t == obj) { dup = true; break; }
    }
    if (dup) continue;
    seen_tables.push_back(obj);
    const u32 entries = ReadU32Guest(mv, obj + 88);
    if (entries == 0 || !IsSafeGuestReadable(mv, entries - 4, 4)) continue;
    const u32 count = ReadU32Guest(mv, entries - 4) & 0x3FFFFFFFu;
    if (count == 0 || count > 2000 || !IsSafeGuestReadable(mv, entries, count * 4)) continue;
    constexpr u32 kCityOptionsKeyHash = 0x0513u;
    constexpr u32 kBananaDashKeyHash = 0x5A97u;
    bool has_city_options = false;
    std::vector<u32> banana_entries;
    for (u32 j = 0; j < count; ++j) {
      const u32 entry = ReadU32Guest(mv, entries + j * 4);
      if (entry == 0 || !IsSafeGuestReadable(mv, entry, 36)) continue;
      const u32 entry_key = ReadU32Guest(mv, entry + 32);
      const u32 key_hash = entry_key >> 16;
      const u32 text_ptr = ReadU32Guest(mv, entry + 24);
      std::u16string text;
      if (text_ptr != 0) (void)ReadGuestUtf16(mv, text_ptr, 128, &text);
      if (key_hash == kCityOptionsKeyHash || text == u"City Options") {
        has_city_options = true;
      }
      if (key_hash == kBananaDashKeyHash || text == u"Banana Dash") {
        banana_entries.push_back(entry);
      }
    }
    if (!has_city_options || banana_entries.empty()) continue;
    const u32 repl = EnsureMinigamesGuestText(mv);
    if (repl == 0) return;
    std::lock_guard lock(g_minigame_text_mutex);
    for (u32 entry : banana_entries) {
      const u32 orig = ReadU32Guest(mv, entry + 24);
      if (orig == 0) continue;
      if (!mv.TryStore<u32>(entry + 24, repl)) continue;
      g_minigame_text_patches.push_back({obj, entry, orig});
      const u32 entry_key = ReadU32Guest(mv, entry + 32);
      REXLOG_INFO(
          "MAD3 minigames: city-map option label patched to Minigames "
          "(table={:08x} entry={:08x} key={:08x})",
          obj, entry, entry_key);
    }
    g_minigame_strings_patched.store(true, std::memory_order_release);
    return;
  }
}

void HandleMinigameStringTableDestroyed(u32 table, const MemoryView& mv) {
  std::lock_guard lock(g_minigame_text_mutex);
  bool restored = false;
  for (size_t i = 0; i < g_minigame_text_patches.size();) {
    const MinigameTextPatch rec = g_minigame_text_patches[i];
    if (rec.table != table) { ++i; continue; }
    mv.TryStore<u32>(rec.entry + 24, rec.original_text);
    g_minigame_text_patches[i] = g_minigame_text_patches.back();
    g_minigame_text_patches.pop_back();
    restored = true;
  }
  if (restored) {
    g_minigame_strings_patched.store(false, std::memory_order_release);
    REXLOG_INFO("MAD3 minigames: city-map option label restored before string table unload");
  }
}

std::atomic<u32> g_cityopts_case0_obj{0};
std::atomic<u32> g_cityopts_case3_obj{0};
std::atomic<bool> g_minigames_mode_requested{false};
std::atomic<bool> g_cityopts_switch_ready{false};

bool BodyCallsFunctionNamed(const MemoryView& mv, u32 body, const char* fn_name) {
  if (body == 0 || !IsSafeGuestReadable(mv, body - 4, 4)) return false;
  u32 count = ReadU32Guest(mv, body - 4) & 0x3FFFFFFFu;
  if (count == 0 || count > 16) return false;
  if (!IsSafeGuestReadable(mv, body, count * 4)) return false;
  for (u32 i = 0; i < count; ++i) {
    const u32 stmt = ReadU32Guest(mv, body + i * 4);
    if (stmt == 0 || !IsSafeGuestReadable(mv, stmt, 16)) continue;
    const u32 handle = ReadU32Guest(mv, stmt + 12);
    if (handle == 0) continue;
    const u32 index = (handle << 2) & 0x3FFFCu;
    const u32 obj = ReadU32Guest(mv, 0x8249B800u + index);
    if (obj == 0 || ReadU32Guest(mv, obj + 68) != handle) continue;
    if (GuestNameEqualsSimple(mv, obj, fn_name)) return true;
  }
  return false;
}

// Detect the DG_MM_Story OnSelect CityOptions switch and redirect its option 3
// case body to the option 0 (Replay dialog) body.  Identification is exact:
// 4 cases with constant match values 0..3 and a case-3 body calling
// Mission_LaunchBananaHavoc.
void PrepareCityOptionsSwitch(const MemoryView& mv, u32 switch_obj) {
  if (g_cityopts_switch_ready.load(std::memory_order_acquire)) return;
  if (!IsSafeGuestReadable(mv, switch_obj, 28)) return;
  const u32 cases = ReadU32Guest(mv, switch_obj + 16);
  if (cases == 0 || !IsSafeGuestReadable(mv, cases - 4, 4)) return;
  const u32 count = ReadU32Guest(mv, cases - 4) & 0x3FFFFFFFu;
  if (count != 4 || !IsSafeGuestReadable(mv, cases, 16)) return;
  u32 case_objs[4] = {};
  u32 case_bodies[4] = {};
  for (u32 i = 0; i < 4; ++i) {
    const u32 case_obj = ReadU32Guest(mv, cases + i * 4);
    if (case_obj == 0 || !IsSafeGuestReadable(mv, case_obj, 24)) return;
    const u32 values = ReadU32Guest(mv, case_obj + 12);
    if (values == 0 || !IsSafeGuestReadable(mv, values - 4, 4)) return;
    const u32 vcount = ReadU32Guest(mv, values - 4) & 0x3FFFFFFFu;
    if (vcount != 1) return;
    const u32 vexpr = ReadU32Guest(mv, values);
    if (vexpr == 0 || !IsSafeGuestReadable(mv, vexpr, 12)) return;
    if (ReadU32Guest(mv, vexpr) != 0x8200C830u) return;  // gcValNumber
    const u32 bits = ReadU32Guest(mv, vexpr + 8);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    if (f != static_cast<float>(i)) return;
    case_objs[i] = case_obj;
    case_bodies[i] = ReadU32Guest(mv, case_obj + 20);
  }
  if (case_bodies[0] == 0 || case_bodies[3] == 0) return;
  if (!BodyCallsFunctionNamed(mv, case_bodies[3], "Mission_LaunchBananaHavoc")) return;
  g_cityopts_case0_obj.store(case_objs[0], std::memory_order_release);
  g_cityopts_case3_obj.store(case_objs[3], std::memory_order_release);
  g_cityopts_switch_ready.store(true, std::memory_order_release);
  if (!mv.TryStore<u32>(case_objs[3] + 20, case_bodies[0])) {
    g_cityopts_switch_ready.store(false, std::memory_order_release);
    return;
  }
  REXLOG_INFO("MAD3 minigames: city-map option 3 (Minigames) hooked to the in-game selection dialog");
}

}  // namespace

// gcDoSwitch execute: for a map END switch whose cases contain same-map P/X END
// cinematics, run the X case body when the P case is selected.
REX_HOOK_RAW(sub_8225D740) {
  const u32 switch_obj = ctx.r3.u32;
  SwitchSwap swap{};
  const int map_index = g_current_map_index.load(std::memory_order_relaxed);
  const bool end_cine_map =
      map_index == 4 || map_index == 5 || map_index == 6 || map_index == 7 ||
      map_index == 8 || map_index == 10 || map_index == 11 || map_index == 13 ||
      map_index == 14 || map_index == 60 || map_index == 61;
  if ((map_index == 0 || end_cine_map) && IsAlignedGuestPtr(switch_obj)) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      if (map_index == 0) PrepareCityOptionsSwitch(mv, switch_obj);
      if (end_cine_map) swap = PrepareEndSwitch(mv, switch_obj);
    }
  }
  __imp__sub_8225D740(ctx, base);
  if (swap.active) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) RestoreSameMapSwitch(memory->GetView(), swap);
  }
}

REX_EXTERN(__imp__sub_82233E38);
REX_HOOK_RAW(sub_82233E38) {
  const u32 case_obj = ctx.r3.u32;
  if (case_obj != 0u) {
    if (case_obj == g_cityopts_case0_obj.load(std::memory_order_relaxed)) {
      g_minigames_mode_requested.store(false, std::memory_order_relaxed);
    } else if (case_obj == g_cityopts_case3_obj.load(std::memory_order_relaxed)) {
      g_minigames_mode_requested.store(true, std::memory_order_relaxed);
    }
  }
  __imp__sub_82233E38(ctx, base);
}

// gcDoPlayCinematic resolves its inline gcCinematic object lazily via
// sub_82288130 at execution time; patch the event timeline as soon as the
// gcCinematic object exists so the skipped mission's audio lines do not overlap.
REX_EXTERN(__imp__sub_82288130);
REX_HOOK_RAW(sub_82288130) {
  __imp__sub_82288130(ctx, base);
  const u32 cinematic = ctx.r3.u32;
  if (IsAlignedGuestPtr(cinematic)) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) TryPatchResolvedCinematic(memory->GetView(), cinematic);
  }
}

REX_EXTERN(__imp__sub_822881A0);
REX_HOOK_RAW(sub_822881A0) {
  __imp__sub_822881A0(ctx, base);
  const u32 cinematic = ctx.r3.u32;
  if (IsAlignedGuestPtr(cinematic)) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) TryPatchResolvedCinematic(memory->GetView(), cinematic);
  }
}

// VoiceOver stream open: replace P's VoiceOver filename with X's VoiceOver filename
// (or the short dummy id for P slots beyond X's dialogue).
REX_HOOK_RAW(sub_82172E90) {
  const u32 caller_lr = static_cast<u32>(ctx.lr);
  const u32 obj = ctx.r3.u32;
  if (IsAlignedGuestPtr(obj)) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      std::string name;
      if (!IsReplayActive(mv) && ReadGuestCString(mv, obj + 264, 64, &name)) {
        std::string replacement;
        u64 p_vo = 0;
        u64 x_vo = 0;
        if (FindAudioReplacement(name, &replacement, &p_vo, &x_vo)) {
          // Both the original and replacement are 16 hex digits plus the same
          // optional ".str" suffix, so writing the replacement including its
          // terminator stays within the original field.
          bool ok = true;
          for (size_t i = 0; i <= replacement.size(); ++i) {
            const u8 ch = i < replacement.size() ? static_cast<u8>(replacement[i]) : 0;
            if (!mv.TryStore<u8>(obj + 264 + static_cast<u32>(i), ch)) {
              ok = false;
              break;
            }
          }
          if (ok) {
            g_end_dialogue_active = true;
            LogAudioRemapOnce(p_vo, x_vo, name, replacement, caller_lr);
          }
        }
      }
    }
  }
  __imp__sub_82172E90(ctx, base);
}

// gcStringTable destructor: restore original entry text pointers before the
// table frees its strings.
REX_EXTERN(__imp__sub_821BDE40);
REX_HOOK_RAW(sub_821BDE40) {
  const u32 table = ctx.r3.u32;
  if (IsAlignedGuestPtr(table)) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      RestorePatchedSubtitleEntries(memory->GetView(), table);
      HandleReplayStringTableDestroyed(table, memory->GetView());
      HandleMinigameStringTableDestroyed(table, memory->GetView());
      HandleLocTextTableDestroyed(table, memory->GetView());
    }
  }
  __imp__sub_821BDE40(ctx, base);
}

// Script VM external-variable setter (gcValExternalVariable vtable + 0x34).
// During a host-armed mission replay launch, the replay dialog script performs
// MAP_ReplayActive = 1 followed immediately by CurrentMission = DisplayedMissionID;
// override that CurrentMission write with the mission chosen in the host overlay.
REX_EXTERN(__imp__sub_821E2308);
REX_HOOK_RAW(sub_821E2308) {
  const int pending = g_pending_replay_mission.load(std::memory_order_relaxed);
  const bool replay_menu = IsReplayMenuActive();
  bool check_pubstunt =
      pending < 0 && !replay_menu && g_pubstunt_stage.load(std::memory_order_relaxed) == 0 &&
      static_cast<float>(ctx.f1.f64) == 1.0f;
  // This setter runs for every script external-variable assignment. The
  // PubStunt probe must stay O(1): compare the expression's variable id with
  // the cached MAP_ReplayActive handle before resolving objects/names.
  if (check_pubstunt) {
    const u32 cached_handle = g_map_replay_active_handle.load(std::memory_order_relaxed);
    if (cached_handle != 0u) {
      auto* probe_memory = REX_GUEST_MEMORY();
      u32 expr_handle = 0u;
      if (probe_memory && IsAlignedGuestPtr(ctx.r3.u32)) {
        auto h = probe_memory->GetView().TryLoad<u32>(ctx.r3.u32 + 8u);
        if (h) expr_handle = *h;
      }
      if (expr_handle != cached_handle) check_pubstunt = false;
    }
  }
  auto* memory = (pending >= 0 || replay_menu || check_pubstunt) ? REX_GUEST_MEMORY() : nullptr;
  if (memory) {
    const MemoryView mv = memory->GetView();
    const u64 now = Mad3TickCount64();
    if (pending >= 0) {
      const u64 arm_deadline = g_pending_replay_deadline_ms.load(std::memory_order_relaxed);
      if (arm_deadline != 0 && now > arm_deadline) {
        g_pending_replay_mission.store(-1, std::memory_order_relaxed);
        g_pending_replay_deadline_ms.store(0, std::memory_order_relaxed);
        g_replay_expect_current.store(false, std::memory_order_relaxed);
        g_replay_expect_deadline_ms.store(0, std::memory_order_relaxed);
      } else if (!g_replay_expect_current.load(std::memory_order_relaxed)) {
        if (static_cast<float>(ctx.f1.f64) == 1.0f) {
          const u32 var = ResolveExternalVariableObject(mv, ctx.r3.u32);
          if (var != 0) {
            g_map_replay_active_var.store(var, std::memory_order_relaxed);
            const u32 handle = mv.TryLoad<u32>(var + 68u).value_or(0);
            if (handle != 0) g_map_replay_active_handle.store(handle, std::memory_order_relaxed);
          }
          g_replay_expect_current.store(true, std::memory_order_relaxed);
          g_replay_expect_deadline_ms.store(now + 250, std::memory_order_relaxed);
          REXLOG_INFO("MAD3 replay: MAP_ReplayActive=1 seen, ready to redirect CurrentMission");
        }
      } else {
        if (now <= g_replay_expect_deadline_ms.load(std::memory_order_relaxed)) {
          const u32 var = ResolveExternalVariableObject(mv, ctx.r3.u32);
          if (var != 0) g_current_mission_var.store(var, std::memory_order_relaxed);
          ctx.f1.f64 = static_cast<double>(pending);
          REXLOG_INFO("MAD3 replay: redirecting CurrentMission assignment to mission {}", pending);
          ResetMissionObjectiveSlots(mv, pending);
          g_replay_return_state.store(1, std::memory_order_release);
          g_replay_mission_completed.store(false, std::memory_order_release);
        } else {
          REXLOG_INFO("MAD3 replay: launch sequence timed out, mission {} not redirected", pending);
        }
        g_replay_expect_current.store(false, std::memory_order_relaxed);
        g_replay_expect_deadline_ms.store(0, std::memory_order_relaxed);
        g_pending_replay_mission.store(-1, std::memory_order_relaxed);
        g_pending_replay_deadline_ms.store(0, std::memory_order_relaxed);
      }
    } else if (replay_menu) {
      // Real Story > Replay dialog launch: it sets MAP_ReplayActive = 1 and then
      // CurrentMission = DisplayedMissionID. Capture MAP_ReplayActive's
      // variable object first (IsReplayActive and the dialogue hooks rely on
      // it), then reset the mission objective counters before
      // MAP_Mission_Launch loads its map.
      const u32 var = ResolveExternalVariableObject(mv, ctx.r3.u32);
      if (var != 0 && ExternalVarNameIs(mv, var, "MAP_ReplayActive")) {
        g_map_replay_active_var.store(var, std::memory_order_release);
        const u32 handle = mv.TryLoad<u32>(var + 68u).value_or(0);
        if (handle != 0) g_map_replay_active_handle.store(handle, std::memory_order_relaxed);
      } else if (var != 0 && ExternalVarNameIs(mv, var, "CurrentMission")) {
        const int mission_id =
            static_cast<int>(static_cast<float>(ctx.f1.f64) + (ctx.f1.f64 >= 0.0 ? 0.5 : -0.5));
        if (mission_id >= 0 && mission_id < 58) {
          REXLOG_INFO("MAD3 replay: launching mission {}", mission_id);
          ResetMissionObjectiveSlots(mv, mission_id);
          g_replay_return_state.store(1, std::memory_order_release);
          g_replay_mission_completed.store(false, std::memory_order_release);
          // The dialog closes as the mission map loads; stop the replay-menu
          // hooks (description repaint / stats-panel hiding) from staying armed
          // during gameplay, which cost FPS in missions.
          CloseReplayMenuOnLaunch(mv);
        }
      }
    } else if (check_pubstunt) {
      // Story city-map "PubStunt" quick launch: BEB sets CurrentMission to the
      // PublicityStunt row, then MAP_ReplayActive = 1, then Setup_CityIndex and
      // calls MAP_Mission_Launch. Redirect CurrentMission to the preceding
      // ShowOff/decorate row so the first map plays first. The game then reads
      // CurrentMission again for Setup_CityIndex and MAP_Mission_Launch.
      const u32 var = ResolveExternalVariableObject(mv, ctx.r3.u32);
      if (var != 0 && (g_map_replay_active_handle.load(std::memory_order_relaxed) != 0u ||
                       ExternalVarNameIs(mv, var, "MAP_ReplayActive"))) {
        g_map_replay_active_var.store(var, std::memory_order_relaxed);
        const u32 handle = mv.TryLoad<u32>(var + 68u).value_or(0);
        if (handle != 0) g_map_replay_active_handle.store(handle, std::memory_order_relaxed);
        float cur_f = 0.0f;
        if (ReadExternalFloat(mv, "CurrentMission", &cur_f)) {
          const int cur = static_cast<int>(cur_f + (cur_f >= 0.0f ? 0.5f : -0.5f));
          int prev_mission = 0, prev_map = 0, target_map = 0, city = 0;
          if (PubStuntMissionInfo(cur, &prev_mission, &prev_map, &target_map, &city) &&
              WriteExternalFloat(mv, "CurrentMission", static_cast<float>(prev_mission))) {
            g_pubstunt_target_mission.store(cur, std::memory_order_relaxed);
            g_pubstunt_target_map.store(target_map, std::memory_order_relaxed);
            g_pubstunt_prev_map.store(prev_map, std::memory_order_relaxed);
            g_pubstunt_city.store(city, std::memory_order_relaxed);
            g_pubstunt_stage.store(1, std::memory_order_release);
            g_replay_return_state.store(0, std::memory_order_release);
            g_replay_mission_completed.store(false, std::memory_order_release);
            const u32 load_r3 = g_load_map_fn_r3.load(std::memory_order_relaxed);
            const u32 near_addr = load_r3 ? (load_r3 - 88u) : var;
            RegisterAdvanceIdCandidates(mv, near_addr);
            REXLOG_INFO("MAD3 pubstunt: launch redirected to section 1 mission {} (ShowOff map {}); section 2 mission {} map {}",
                        prev_mission, prev_map, cur, target_map);
          }
        }
      }
    }
  }
  __imp__sub_821E2308(ctx, base);
}

// ---------------------------------------------------------------------------
// Runtime Story-menu gating.
//
// The unmodified BEB script blocks the Story menu while
// gsCity_Finished[Rome] == 0 and disables every city pip while
// CurrentCityIndex is low. Instead of editing BEB, patch the two runtime script
// literal objects the first time those expressions are evaluated:
//  - the Rome guard's Float(0) becomes Float(-1), so the equality is false;
//  - the city-pip threshold's Float(1) becomes Float(-100), so every pip's
//    "ExecCtx <= CurrentCityIndex - threshold" test succeeds.
// ---------------------------------------------------------------------------
namespace {

constexpr u32 kVtGameSetting = 0x82010544u;
constexpr u32 kVtNumber = 0x8200C830u;
constexpr u32 kVtBinaryOp = 0x8200DE5Cu;
constexpr u32 kVtTableInfo = 0x82010838u;
constexpr u32 kVtUIWidgetForEach = 0x8200FDF0u;

u32 ReadU32Safe(const MemoryView& mv, u32 addr, u32 fallback = 0) {
  u32 v = 0;
  return ReadGuestU32(mv, addr, &v) ? v : fallback;
}

u32 UntagExprPtr(u32 p) {
  return (p & 1u) != 0u ? 0u : p;
}

// The If/BinaryOp hooks run for every script condition/operator, so their
// expression-object reads must avoid the VirtualQuery-based safety checks
// (the expression pointers come from the script VM's own valid object graph).
u32 FastExprLoadU32(const MemoryView& mv, u32 addr) {
  if (!IsAlignedGuestPtr(addr)) return 0;
  auto v = mv.TryLoad<u32>(addr);
  return v ? *v : 0;
}

u32 ReadExprVtable(const MemoryView& mv, u32 addr) {
  return FastExprLoadU32(mv, addr);
}

float ReadGuestFloat(const MemoryView& mv, u32 addr) {
  const u32 bits = FastExprLoadU32(mv, addr);
  float f = 0.0f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}

void WriteGuestFloatBits(const MemoryView& mv, u32 addr, u32 bits) {
  mv.TryStore<u32>(addr, bits);
}

std::atomic<u32> g_gsprogression_setting_obj{0};
std::atomic<int> g_rome_guard_logged{0};
std::atomic<int> g_city_pip_gate_logged{0};

// The Story>CitySelect gate is the only <= comparison in the UI scripts whose
// right side is a subtraction of a game setting and the literal 1.0.
// Re-patches whenever a freshly reloaded BEB map recreates the original literal.
bool PatchCityPipGate(const MemoryView& mv, u32 self) {
  if (ReadExprVtable(mv, self) != kVtBinaryOp) return false;
  if (FastExprLoadU32(mv, self + 8) != 3u) return false;  // <=
  const u32 right = UntagExprPtr(FastExprLoadU32(mv, self + 16));
  if (ReadExprVtable(mv, right) != kVtBinaryOp) return false;
  if (FastExprLoadU32(mv, right + 8) != 9u) return false;  // subtraction
  const u32 left_setting = UntagExprPtr(FastExprLoadU32(mv, right + 12));
  const u32 right_number = UntagExprPtr(FastExprLoadU32(mv, right + 16));
  if (ReadExprVtable(mv, left_setting) != kVtGameSetting) return false;
  if (ReadExprVtable(mv, right_number) != kVtNumber) return false;
  const float value = ReadGuestFloat(mv, right_number + 8);
  if (value != 1.0f && value != 0.0f) return false;
  g_gsprogression_setting_obj.store(left_setting, std::memory_order_relaxed);
  // Original condition is ExecCtx <= CurrentCityIndex - 1.0, which hides the
  // city currently being played in.  Use 0.0 instead so every city up to and
  // including CurrentCityIndex is selectable (for Replay, Free Roam and
  // Publicity Stunt alike), while later cities stay locked.
  if (value != 0.0f) {
    WriteGuestFloatBits(mv, right_number + 8, 0x00000000u);  // 0.0f
    if (g_city_pip_gate_logged.fetch_add(1, std::memory_order_relaxed) < 4) {
      REXLOG_INFO("MAD3 replay: Story city-pip gate literal adjusted (1.0 -> 0.0; current/earlier cities unlocked, later cities locked)");
    }
  }
  return true;
}

// The blocking Story-menu guard is the only == comparison between the
// gsCity_Finished[Rome] game setting (field ref 3f6b:1) and Float(0).
// Re-patches whenever a freshly reloaded BEB map recreates the original literal.
bool PatchRomeFinishedGuard(const MemoryView& mv, u32 self) {
  if (ReadExprVtable(mv, self) != kVtBinaryOp) return false;
  if (FastExprLoadU32(mv, self + 8) != 4u) return false;  // ==
  const u32 left = UntagExprPtr(FastExprLoadU32(mv, self + 12));
  const u32 right = UntagExprPtr(FastExprLoadU32(mv, self + 16));
  if (ReadExprVtable(mv, left) != kVtGameSetting) return false;
  if (ReadExprVtable(mv, right) != kVtNumber) return false;
  if (FastExprLoadU32(mv, left + 32) != 0x3F6B0001u) return false;
  const float value = ReadGuestFloat(mv, right + 8);
  if (value != 0.0f && value != -1.0f) return false;
  if (value == 0.0f) {
    WriteGuestFloatBits(mv, right + 8, 0xBF800000u);  // -1.0f
    if (g_rome_guard_logged.fetch_add(1, std::memory_order_relaxed) < 4) {
      REXLOG_INFO("MAD3 replay: Story Rome-finished guard literal patched (0.0 -> -1.0)");
    }
  }
  return true;
}

bool ExternalVarNameIs(const MemoryView& mv, u32 var, const char* name) {
  if (var < 0x10000u || !IsSafeGuestReadable(mv, var, 8 + 48)) return false;
  for (u32 i = 0; name[i] != 0; ++i) {
    auto ch = mv.TryLoad<u8>(var + 8 + i);
    if (!ch || *ch != static_cast<u8>(name[i])) return false;
  }
  auto nul = mv.TryLoad<u8>(var + 8 + std::strlen(name));
  return nul && *nul == 0;
}

// Replaying a previously completed mission would otherwise start with the
// mission-objective counters still at their completed values (e.g. "1/1"), so
// the mission can be finished immediately. The pause-menu Restart fixes this by
// running GAM MAP_Restart_ClearGS_Items, which zeroes the two objective slots in
// the gsMissionItems game-state bank selected by the Missions table columns 10
// and 14 of the current mission. Mirror that reset when a replay launches.
bool ResetMissionObjectiveSlots(const MemoryView& mv, int mission_id) {
  // Missions table columns 10 and 14 (indexes into the gsMissionItems bank).
  static constexpr u8 kObjectiveSlotA[58] = {
      45, 46, 22, 47, 8,  25, 9,  38, 10, 38, 23, 0,  0,  0,  11, 38, 12, 24, 47, 13,
      25, 14, 38, 32, 0,  0,  0,  15, 16, 25, 17, 38, 18, 35, 47, 38, 33, 0,  0,  0,
      19, 44, 20, 38, 21, 31, 47, 44, 38, 34, 0,  0,  0,  0,  7,  7,  7,  7};
  static constexpr u8 kObjectiveSlotB[58] = {
      0,  0,  0,  0,  3,  0,  0,  0,  27, 0,  0,  0,  0,  0,  4,  0,  1,  0,  0,  28,
      0,  0,  0,  0,  0,  0,  0,  0,  5,  0,  0,  0,  29, 0,  0,  0,  0,  0,  0,  0,
      6,  0,  0,  0,  30, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0};
  if (mission_id < 0 || mission_id >= 58) return false;
  const u32 mgr = ReadU32Safe(mv, 0x82814E9Cu);
  if (mgr == 0) return false;
  const u32 containers = ReadU32Safe(mv, mgr + 8052u);  // mgr + 8044 + 8
  const u32 root_arr = ReadU32Safe(mv, mgr + 8160u);    // mgr + 8044 + 116
  if (containers == 0 || root_arr == 0) return false;
  const u32 gs = ReadU32Safe(mv, root_arr);
  if (gs == 0) return false;
  const u32 banks = ReadU32Safe(mv, gs + 48u);
  if (banks == 0) return false;
  // Find the runtime external-variable object for gsMissionItems (its name is
  // stored inline at var+8; var+68 holds its runtime id).
  u32 var_id = 0;
  static constexpr char kName[] = "gsMissionItems";
  for (u32 h = 0; h < 65536u; ++h) {
    const u32 var = ReadU32Safe(mv, 0x8249B800u + h * 4u);
    if (var < 0x10000u || !IsSafeGuestReadable(mv, var, 80)) continue;
    bool match = true;
    for (u32 i = 0; i < sizeof(kName); ++i) {
      auto ch = mv.TryLoad<u8>(var + 8 + i);
      if (!ch || *ch != static_cast<u8>(kName[i])) {
        match = false;
        break;
      }
    }
    if (match) {
      var_id = ReadU32Safe(mv, var + 68u);
      break;
    }
  }
  if (var_id == 0) {
    REXLOG_INFO("MAD3 replay: gsMissionItems variable not found; objective reset skipped");
    return false;
  }
  const int count = static_cast<int>(ReadU32Safe(mv, banks - 4u) & 0x3FFFFFFFu);
  for (int i = 0; i < count && i < 256; ++i) {
    const u32 cont = ReadU32Safe(mv, containers + static_cast<u32>(i) * 4u);
    if (cont == 0 || ReadU32Safe(mv, cont + 8u) != var_id) continue;
    const u32 bank = ReadU32Safe(mv, banks + static_cast<u32>(i) * 4u);
    if (bank == 0) return false;
    const u32 slot_a = kObjectiveSlotA[mission_id];
    const u32 slot_b = kObjectiveSlotB[mission_id];
    if (!IsSafeGuestReadable(mv, bank + slot_a * 4u, 4) ||
        !IsSafeGuestReadable(mv, bank + slot_b * 4u, 4)) {
      return false;
    }
    mv.TryStore<u32>(bank + slot_a * 4u, 0u);
    mv.TryStore<u32>(bank + slot_b * 4u, 0u);
    REXLOG_INFO("MAD3 replay: objective progress slots {}/{} reset for mission {}", slot_a,
                slot_b, mission_id);
    return true;
  }
  REXLOG_INFO("MAD3 replay: gsMissionItems bank not found; objective reset skipped");
  return false;
}

bool PatchCircusUnlockOverride(const MemoryView& mv, u32 self);
}  // namespace

REX_EXTERN(__imp__sub_821D6ED8);
REX_HOOK_RAW(sub_821D6ED8) {
  // Only the hub (BEB) UI scripts contain the Rome-finished guard. Avoid
  // touching guest memory for every script condition in gameplay maps.
  if (g_in_beb_map.load(std::memory_order_relaxed)) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      const u32 self = ctx.r3.u32;
      if (IsAlignedGuestPtr(self)) {
        const u32 cond = UntagExprPtr(FastExprLoadU32(mv, self + 12));
        if (cond != 0) PatchRomeFinishedGuard(mv, cond);
      }
    }
  }
  __imp__sub_821D6ED8(ctx, base);
}

REX_EXTERN(__imp__sub_821E1228);
REX_HOOK_RAW(sub_821E1228) {
  // The city-pip gate and circus unlock override are hub UI expressions.
  // Skipping them in gameplay maps removes per-operator overhead from the
  // script VM during missions/minigames.
  if (g_in_beb_map.load(std::memory_order_relaxed)) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      PatchCityPipGate(mv, ctx.r3.u32);
      PatchCircusUnlockOverride(mv, ctx.r3.u32);
    }
  }
  __imp__sub_821E1228(ctx, base);
}

// ---------------------------------------------------------------------------
// Real Story > Replay dialog mission list.
//
// The original DG_Story_Replay dialog filters Missions rows by
// MissionReplayable != 0 and has six live text cells (Mission_0..Mission_5).
// Instead of editing BEB, capture those cells while the dialog's own UI ForEach
// loop runs, then drive the same UI property/visibility setters with the
// curated replayable story-mission list for the selected city:
//   - skip poster races, supply sprints, mail deliveries, Escape missions,
//     Publicity Stunt, Circus and Free Roam (the latter three live in the city
//     options or another menu);
//   - every city therefore has 5 or 6 entries, fitting the six original cells.
// ---------------------------------------------------------------------------
namespace {

constexpr u32 kVtUIVisible = 0x82010C00u;
constexpr u32 kVtUIProperty = 0x82010A08u;
constexpr u32 kReplayForEachGridTag = 0x7A9F0006u;

struct ReplayMenuRuntime {
  std::atomic<bool> active{false};
  std::atomic<int> city{0};
  std::atomic<int> mission_count{0};
  u32 parent_widget = 0;
  u32 parent_vtable = 0;
  u32 nodes[6] = {};
  u32 node_vtables[6] = {};
  int node_count = 0;
  u32 prop_obj = 0;
  u32 show_obj = 0;
  u32 hide_obj = 0;
  u32 stats_nodes[24] = {};
  int stats_node_count = 0;
  u32 helper_node = 0;
  u32 helper_elem = 0;
  u32 helper_data = 0;
  // Runtime DG_Story_Replay_HelperText string table override.
  u32 helper_table_obj = 0;
  u32 helper_entries[8] = {};
  u32 helper_entry_orig_text[8] = {};
  int helper_entry_count = 0;
  int desc_lang = -1;
  u32 desc_buffers[58] = {};
  int desc_mission = -1;
  u32 group_node = 0;
  int visible_count = 0;
  u32 empty_buffer = 0;
  bool minigames = false;
};

ReplayMenuRuntime g_replay_menu;

// Candidate capture for one gcDoUIWidgetForEach execution.
bool g_capture_active = false;
u32 g_cand_parent = 0;
u32 g_cand_parent_vtable = 0;
u32 g_cand_nodes[6] = {};
u32 g_cand_vtables[6] = {};
int g_cand_node_count = 0;
u32 g_cand_prop = 0;
u32 g_cand_show = 0;
u32 g_cand_hide = 0;
int g_cand_first_mission = -1;

int CityFromMissionId(int mission_id) {
  if (mission_id >= 2 && mission_id <= 13) return 1;
  if (mission_id >= 14 && mission_id <= 26) return 2;
  if (mission_id >= 27 && mission_id <= 39) return 3;
  if (mission_id >= 40 && mission_id <= 52) return 4;
  return 0;
}

const int* CityReplayMissions(int city, int* count) {
  static constexpr int kRome[] = {0, 1, 2, 4, 6, 8};
  static constexpr int kPisa[] = {14, 16, 17, 19, 21};
  static constexpr int kParis[] = {27, 28, 30, 32, 33};
  static constexpr int kLondon[] = {40, 42, 44, 45};
  switch (city) {
    case 1:
      *count = static_cast<int>(sizeof(kRome) / sizeof(kRome[0]));
      return kRome;
    case 2:
      *count = static_cast<int>(sizeof(kPisa) / sizeof(kPisa[0]));
      return kPisa;
    case 3:
      *count = static_cast<int>(sizeof(kParis) / sizeof(kParis[0]));
      return kParis;
    case 4:
      *count = static_cast<int>(sizeof(kLondon) / sizeof(kLondon[0]));
      return kLondon;
    default:
      *count = 0;
      return nullptr;
  }
}

const int* CityMinigameMissions(int city, int* count) {
  // Poster Races (4), Escape (8), Supply Sprints (9), Special Deliveries (10)
  // and each city's Banana Dash row (54..57).  Ascending mission-row order.
  static constexpr int kRome[] = {3, 5, 7, 9, 54};
  static constexpr int kPisa[] = {15, 18, 20, 22, 55};
  static constexpr int kParis[] = {29, 31, 34, 35, 56};
  static constexpr int kLondon[] = {41, 43, 46, 47, 48, 57};
  switch (city) {
    case 1:
      *count = static_cast<int>(sizeof(kRome) / sizeof(kRome[0]));
      return kRome;
    case 2:
      *count = static_cast<int>(sizeof(kPisa) / sizeof(kPisa[0]));
      return kPisa;
    case 3:
      *count = static_cast<int>(sizeof(kParis) / sizeof(kParis[0]));
      return kParis;
    case 4:
      *count = static_cast<int>(sizeof(kLondon) / sizeof(kLondon[0]));
      return kLondon;
    default:
      *count = 0;
      return nullptr;
  }
}

bool ReplayPointersValid(const MemoryView& mv) {
  if (!g_replay_menu.active.load(std::memory_order_relaxed)) return false;
  const u32 parent = g_replay_menu.parent_widget;
  if (!IsAlignedGuestPtr(parent) || !IsSafeGuestReadable(mv, parent, 72)) return false;
  if (mv.Load<u32>(parent) != g_replay_menu.parent_vtable) return false;
  for (int i = 0; i < 6; ++i) {
    const u32 node = g_replay_menu.nodes[i];
    if (!IsAlignedGuestPtr(node) || !IsSafeGuestReadable(mv, node, 8)) return false;
    if (mv.Load<u32>(node) != g_replay_menu.node_vtables[i]) return false;
  }
  return true;
}

}  // namespace

REX_EXTERN(__imp__sub_822A4588);
REX_EXTERN(__imp__sub_822A4FA8);
REX_EXTERN(__imp__sub_82262B70);
REX_EXTERN(__imp__sub_821E87C0);
REX_EXTERN(__imp__sub_822A0918);
REX_EXTERN(__imp__sub_821B9FF0);
REX_EXTERN(__imp__sub_8229AAB8);
REX_EXTERN(__imp__sub_8221F750);

namespace {

int ReadCurrentMissionId(const PPCContext& source_ctx, u8* base, const MemoryView& mv,
                         u32* field_ref_out) {
  if (field_ref_out) *field_ref_out = 0;
  const u32 setting = g_gsprogression_setting_obj.load(std::memory_order_relaxed);
  if (!IsAlignedGuestPtr(setting) || !IsSafeGuestReadable(mv, setting, 40)) return -1;
  if (mv.Load<u32>(setting) != kVtGameSetting) return -1;
  const u32 saved_field_ref = ReadU32Safe(mv, setting + 32);
  if (field_ref_out) *field_ref_out = saved_field_ref;
  if (!mv.TryStore<u32>(setting + 32, 0x51130000u)) return -1;
  PPCContext call_ctx = source_ctx;
  call_ctx.r3.u64 = setting;
  __imp__sub_82262B70(call_ctx, base);
  mv.TryStore<u32>(setting + 32, saved_field_ref);
  const float value = static_cast<float>(call_ctx.f1.f64);
  if (!(value >= 0.0f && value <= 200.0f)) return -1;
  return static_cast<int>(value + 0.5f);
}

std::string ReadGuestAscii(const MemoryView& mv, u32 addr, u32 max_len) {
  std::string s;
  if (!IsAlignedGuestPtr(addr) || !IsSafeGuestReadable(mv, addr, 4)) return s;
  for (u32 i = 0; i < max_len; ++i) {
    auto ch = mv.TryLoad<u8>(addr + i);
    if (!ch || *ch == 0) break;
    s.push_back(static_cast<char>(*ch));
  }
  return s;
}

std::string WidgetElemName(const MemoryView& mv, u32 node) {
  if (!IsSafeGuestReadable(mv, node, 48)) return {};
  const u32 elem = ReadU32Safe(mv, node + 12);
  if (!IsSafeGuestReadable(mv, elem, 48)) return {};
  return ReadGuestAscii(mv, elem + 8, 36);
}

u32 FindWidgetByName(const MemoryView& mv, u32 root, const char* name, int depth) {
  if (!IsSafeGuestReadable(mv, root, 48)) return 0;
  if (WidgetElemName(mv, root) == name) return root;
  if (depth <= 0) return 0;
  const u32 head = ReadU32Safe(mv, root + 28);
  if (head == 0) return 0;
  u32 child = head;
  for (int i = 0; i < 64; ++i) {
    if (!IsSafeGuestReadable(mv, child, 48)) break;
    const u32 found = FindWidgetByName(mv, child, name, depth - 1);
    if (found != 0) return found;
    const u32 nxt = ReadU32Safe(mv, child + 36);
    if (nxt == 0 || nxt == head || nxt == child) break;
    child = nxt;
  }
  return 0;
}

void CollectWidgetSubtree(const MemoryView& mv, u32 node, int depth, u32* out, int* count, int max_count) {
  if (!IsSafeGuestReadable(mv, node, 48) || *count >= max_count) return;
  out[(*count)++] = node;
  if (depth <= 0) return;
  const u32 head = ReadU32Safe(mv, node + 28);
  if (head == 0) return;
  u32 child = head;
  for (int i = 0; i < 32; ++i) {
    if (!IsSafeGuestReadable(mv, child, 48)) break;
    CollectWidgetSubtree(mv, child, depth - 1, out, count, max_count);
    const u32 nxt = ReadU32Safe(mv, child + 36);
    if (nxt == 0 || nxt == head || nxt == child) break;
    child = nxt;
  }
}

bool IsTrackedStatsNode(u32 node) {
  const int n = g_replay_menu.stats_node_count;
  for (int i = 0; i < n; ++i) {
    if (g_replay_menu.stats_nodes[i] == node) return true;
  }
  return false;
}

void HideWidgetSubtree(const PPCContext& source_ctx, u8* base, const MemoryView& mv, u32 node, int depth) {
  if (!IsSafeGuestReadable(mv, node, 48)) return;
  PPCContext c = source_ctx;
  c.r3.u64 = node;
  c.r4.u64 = 0;  // 0 = hidden, 1 = visible in this UI system
  c.r5.u64 = 1;  // force/apply
  __imp__sub_8221F750(c, base);
  if (depth <= 0) return;
  const u32 head = ReadU32Safe(mv, node + 28);
  if (head == 0) return;
  u32 child = head;
  for (int i = 0; i < 32; ++i) {
    if (!IsSafeGuestReadable(mv, child, 48)) break;
    HideWidgetSubtree(source_ctx, base, mv, child, depth - 1);
    const u32 nxt = ReadU32Safe(mv, child + 36);
    if (nxt == 0 || nxt == head || nxt == child) break;
    child = nxt;
  }
}

std::u16string Utf8LiteralToUtf16(const char* s) {
  std::u16string out;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
  while (*p) {
    u32 cp = 0;
    if (*p < 0x80) {
      cp = *p++;
    } else if ((*p & 0xE0) == 0xC0 && p[1]) {
      cp = ((*p & 0x1F) << 6) | (p[1] & 0x3F);
      p += 2;
    } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
      cp = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
      p += 3;
    } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
      cp = ((*p & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
      p += 4;
    } else {
      ++p;
      continue;
    }
    if (cp <= 0xFFFF) {
      out.push_back(static_cast<char16_t>(cp));
    } else {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    }
  }
  return out;
}

std::u16string TrimReplayText(std::u16string s) {
  while (!s.empty() && (s.back() == u' ' || s.back() == 0)) s.pop_back();
  return s;
}

int MatchReplayHelperText(const std::u16string& text) {
  const std::u16string t = TrimReplayText(text);
  for (int l = 0; l < kReplayDescriptionPackCount; ++l) {
    for (int e = 0; e < 4; ++e) {
      if (t == TrimReplayText(Utf8LiteralToUtf16(kReplayDescriptionPacks[l].helper[e]))) return l;
    }
  }
  return -1;
}

u32 EnsureReplayEmptyBuffer(const MemoryView& mv) {
  if (g_replay_menu.empty_buffer != 0) return g_replay_menu.empty_buffer;
  const u32 b = AllocGuest(16, 16);
  if (b == 0) return 0;
  for (u32 i = 0; i < 16; i += 4) mv.TryStore<u32>(b + i, 0);
  g_replay_menu.empty_buffer = b;
  return b;
}

bool FindReplayHelperTable(const MemoryView& mv) {
  // Reuse a previously tracked table: its helper entries still point at our
  // empty text buffer, so the original-text scan below would no longer match.
  if (g_replay_menu.helper_table_obj != 0 && g_replay_menu.helper_entry_count >= 4 &&
      g_replay_menu.desc_lang >= 0 && g_replay_menu.empty_buffer != 0) {
    const u32 obj = g_replay_menu.helper_table_obj;
    if (IsSafeGuestReadable(mv, obj, 0x60) && ReadU32Safe(mv, obj) == 0x8200C3F0u) {
      bool ok = true;
      for (int j = 0; j < g_replay_menu.helper_entry_count; ++j) {
        const u32 entry = g_replay_menu.helper_entries[j];
        if (entry == 0 || !IsSafeGuestReadable(mv, entry, 32) ||
            ReadU32Safe(mv, entry + 24) != g_replay_menu.empty_buffer) {
          ok = false;
          break;
        }
      }
      if (ok) return true;
    }
  }
  g_replay_menu.helper_table_obj = 0;
  g_replay_menu.helper_entry_count = 0;
  g_replay_menu.desc_lang = -1;
  g_replay_menu.desc_mission = -1;
  constexpr u32 kReg = 0x8249B800u;
  constexpr u32 kCount = 65536u;
  if (!IsSafeGuestReadable(mv, kReg, kCount * 4)) return false;
  for (u32 i = 0; i < kCount; ++i) {
    const u32 obj = ReadU32Safe(mv, kReg + i * 4);
    if (obj == 0 || !IsSafeGuestReadable(mv, obj, 0x60)) continue;
    if (ReadU32Safe(mv, obj) != 0x8200C3F0u) continue;
    const u32 entries = ReadU32Safe(mv, obj + 88);
    if (entries == 0 || !IsSafeGuestReadable(mv, entries - 4, 4)) continue;
    const u32 count = ReadU32Safe(mv, entries - 4);
    if (count < 4 || count > 8) continue;
    if (!IsSafeGuestReadable(mv, entries, count * 4)) continue;
    int lang = -2;
    bool ok = true;
    u32 matched = 0;
    for (u32 j = 0; j < count; ++j) {
      const u32 entry = ReadU32Safe(mv, entries + j * 4);
      if (entry == 0 || !IsSafeGuestReadable(mv, entry, 32)) { ok = false; break; }
      const u32 tp = ReadU32Safe(mv, entry + 24);
      std::u16string text;
      if (tp == 0 || !ReadGuestUtf16(mv, tp, 200, &text)) { ok = false; break; }
      const int l = MatchReplayHelperText(text);
      if (l < 0) { ok = false; break; }
      if (lang == -2) lang = l;
      else if (lang != l) { ok = false; break; }
      ++matched;
    }
    if (ok && lang >= 0 && matched >= 4) {
      g_replay_menu.helper_table_obj = obj;
      g_replay_menu.helper_entry_count = static_cast<int>(count);
      g_replay_menu.desc_lang = lang;
      for (u32 j = 0; j < count; ++j) {
        const u32 entry = ReadU32Safe(mv, entries + j * 4);
        g_replay_menu.helper_entries[j] = entry;
        g_replay_menu.helper_entry_orig_text[j] = ReadU32Safe(mv, entry + 24);
      }
      REXLOG_INFO("MAD3 replay: helper description table found obj={:08x} entries={} lang={}", obj, count, lang);
      return true;
    }
  }
  return false;
}

void RestoreReplayHelperTable(const MemoryView& mv) {
  // Keep the game's helper description text empty instead of restoring the
  // original broken strings; otherwise they flash briefly when our overlay
  // disappears during the transition to the loading screen.
  bool table_ok = false;
  if (g_replay_menu.helper_table_obj != 0 &&
      IsSafeGuestReadable(mv, g_replay_menu.helper_table_obj, 0x60) &&
      ReadU32Safe(mv, g_replay_menu.helper_table_obj) == 0x8200C3F0u) {
    table_ok = true;
  }
  if (table_ok && g_replay_menu.helper_entry_count > 0) {
    const u32 empty = EnsureReplayEmptyBuffer(mv);
    if (empty != 0) {
      for (int i = 0; i < g_replay_menu.helper_entry_count; ++i) {
        const u32 entry = g_replay_menu.helper_entries[i];
        if (entry != 0 && IsSafeGuestReadable(mv, entry, 32)) {
          mv.TryStore<u32>(entry + 24, empty);
        }
      }
    }
  }
  if (!table_ok) {
    g_replay_menu.helper_table_obj = 0;
    g_replay_menu.helper_entry_count = 0;
    g_replay_menu.desc_lang = -1;
    for (int i = 0; i < 8; ++i) g_replay_menu.helper_entries[i] = 0;
  }
  g_replay_menu.desc_mission = -1;
  SetReplayDescriptionOverlay(false, std::u16string(), 0);
}

void ClearReplayHelperText(const MemoryView& mv) {
  if (g_replay_menu.helper_entry_count <= 0) return;
  const u32 empty = EnsureReplayEmptyBuffer(mv);
  if (empty == 0) return;
  for (int i = 0; i < g_replay_menu.helper_entry_count; ++i) {
    const u32 entry = g_replay_menu.helper_entries[i];
    if (entry != 0 && IsSafeGuestReadable(mv, entry + 24, 4)) {
      mv.TryStore<u32>(entry + 24, empty);
    }
  }
  g_replay_menu.desc_mission = -1;
  SetReplayDescriptionOverlay(false, std::u16string(), 0);
}

void HandleReplayStringTableDestroyed(u32 table, const MemoryView& mv) {
  if (g_replay_menu.helper_table_obj != 0 && g_replay_menu.helper_table_obj == table) {
    // The string table owns its original text strings and frees them in its
    // destructor. Restore those pointers first so the destructor never tries
    // to free our shared empty-text buffer (which would corrupt the guest
    // heap and crash during mission loading).
    for (int i = 0; i < g_replay_menu.helper_entry_count; ++i) {
      const u32 entry = g_replay_menu.helper_entries[i];
      if (entry != 0 && IsSafeGuestReadable(mv, entry + 24, 4)) {
        mv.TryStore<u32>(entry + 24, g_replay_menu.helper_entry_orig_text[i]);
      }
    }
    g_replay_menu.helper_table_obj = 0;
    g_replay_menu.helper_entry_count = 0;
    g_replay_menu.desc_lang = -1;
    g_replay_menu.desc_mission = -1;
    for (int i = 0; i < 8; ++i) g_replay_menu.helper_entries[i] = 0;
    SetReplayDescriptionOverlay(false, std::u16string(), 0);
  }
}

void CloseReplayMenuOnLaunch(const MemoryView& mv) {
  if (g_replay_menu.active.exchange(false, std::memory_order_relaxed)) {
    g_replay_menu.stats_node_count = 0;
    RestoreReplayHelperTable(mv);
    REXLOG_INFO("MAD3 replay: replay dialog closed before mission launch");
  }
}

void UpdateReplayDescription(const MemoryView& mv, int mission_id) {
  if (g_replay_menu.helper_entry_count <= 0 || g_replay_menu.desc_lang < 0) return;
  if (mission_id < 0 || mission_id >= 58) return;
  const u32 empty = EnsureReplayEmptyBuffer(mv);
  if (empty != 0) {
    for (int i = 0; i < g_replay_menu.helper_entry_count; ++i) {
      const u32 entry = g_replay_menu.helper_entries[i];
      if (entry != 0 && IsSafeGuestReadable(mv, entry + 24, 4)) {
        mv.TryStore<u32>(entry + 24, empty);
      }
    }
  }
  if (g_replay_menu.desc_mission == mission_id) return;
  const std::u16string text =
      Utf8LiteralToUtf16(kReplayDescriptionPacks[g_replay_menu.desc_lang].mission[mission_id]);
  g_replay_menu.desc_mission = mission_id;
  SetReplayDescriptionOverlay(true, text, g_replay_menu.visible_count);
  REXLOG_INFO("MAD3 replay: overlay description updated for mission {} (lang {}); in-game text cleared",
              mission_id, g_replay_menu.desc_lang);
}

void ApplyReplayList(const PPCContext& source_ctx, u8* base, bool log_result) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return;
  const MemoryView mv = memory->GetView();
  if (!ReplayPointersValid(mv)) {
    if (g_replay_menu.active.exchange(false, std::memory_order_relaxed)) {
      g_replay_menu.stats_node_count = 0;
      g_replay_menu.helper_node = 0;
      g_replay_menu.helper_elem = 0;
      g_replay_menu.helper_data = 0;
      RestoreReplayHelperTable(mv);
      REXLOG_INFO("MAD3 replay: replay dialog closed");
    }
    return;
  }
  const int city = g_replay_menu.city.load(std::memory_order_relaxed);
  const bool minigames = g_replay_menu.minigames;
  int all_count = 0;
  const int* all_missions =
      minigames ? CityMinigameMissions(city, &all_count)
                : CityReplayMissions(city, &all_count);
  if (all_missions == nullptr || all_count <= 0 || all_count > 6) return;
  u32 field_ref = 0;
  const int current_mission_id = ReadCurrentMissionId(source_ctx, base, mv, &field_ref);
  int missions[6] = {};
  int count = 0;
  if (minigames) {
    for (int i = 0; i < all_count; ++i) {
      missions[count++] = all_missions[i];
    }
  } else {
    for (int i = 0; i < all_count; ++i) {
      if (current_mission_id > 0 && all_missions[i] < current_mission_id) {
        missions[count++] = all_missions[i];
      }
    }
  }
  g_replay_menu.mission_count.store(count, std::memory_order_relaxed);

  const u32 parent = g_replay_menu.parent_widget;
  const u32 saved_child = ReadU32Safe(mv, parent + 68);
  for (int i = 0; i < 6; ++i) {
    WriteGuestU32(mv, parent + 68, g_replay_menu.nodes[i]);
    if (i < count) {
      const int mission_id = missions[i];
      if (g_replay_menu.prop_obj != 0) {
        PPCContext call_ctx = source_ctx;
        call_ctx.r3.u64 = g_replay_menu.prop_obj;
        call_ctx.f1.f64 = static_cast<double>(mission_id);
        __imp__sub_822A4588(call_ctx, base);
      }
      if (g_replay_menu.show_obj != 0) {
        PPCContext call_ctx = source_ctx;
        call_ctx.r3.u64 = g_replay_menu.show_obj;
        call_ctx.f1.f64 = 1.0;
        __imp__sub_822A4FA8(call_ctx, base);
      }
    } else if (g_replay_menu.hide_obj != 0) {
      PPCContext call_ctx = source_ctx;
      call_ctx.r3.u64 = g_replay_menu.hide_obj;
      call_ctx.f1.f64 = 0.0;
      __imp__sub_822A4FA8(call_ctx, base);
    }
  }
  WriteGuestU32(mv, parent + 68, saved_child);

  // Locate and hide the top-left "Stats" (score rating) widget of this replay dialog.
  // Widget instances form a tree: +4 parent, +28 first child, +36 next sibling,
  // +12 element instance whose +8 holds the element name.
  const u32 cell0 = g_replay_menu.nodes[0];
  const u32 grid_node = ReadU32Safe(mv, cell0 + 4);
  const u32 group_node = ReadU32Safe(mv, grid_node + 4);
  g_replay_menu.group_node = group_node;
  g_replay_menu.visible_count = count;
  if (log_result) {
    std::string ids;
    for (int i = 0; i < count; ++i) {
      if (i) ids += ",";
      ids += std::to_string(missions[i]);
    }
    REXLOG_INFO("MAD3 replay: real {} list city={} currentMissionID={} missions=[{}] ({})",
                minigames ? "minigames" : "replay", city, current_mission_id, ids, count);
  }
  // Description override: patch the runtime DG_Story_Replay_HelperText table so
  // the helper text box shows the selected mission's real objective text.
  if (log_result || g_replay_menu.helper_entry_count == 0) {
    if (FindReplayHelperTable(mv)) {
      const int sel = static_cast<int>(ReadGuestFloat(mv, grid_node - 0x50) + 0.5f);
      if (count <= 0) {
        ClearReplayHelperText(mv);
      } else if (sel >= 0 && sel < 58) {
        UpdateReplayDescription(mv, sel);
      }
    }
  }
  const u32 group_head = ReadU32Safe(mv, group_node + 28);
  if (group_head != 0) {
    u32 child = group_head;
    u32 stats = 0;
    for (int i = 0; i < 48; ++i) {
      if (!IsSafeGuestReadable(mv, child, 48)) break;
      if (WidgetElemName(mv, child) == "Stats") { stats = child; break; }
      const u32 nxt = ReadU32Safe(mv, child + 36);
      if (nxt == 0 || nxt == group_head || nxt == child) break;
      child = nxt;
    }
    if (stats == 0) stats = FindWidgetByName(mv, group_node, "Stats", 3);
    g_replay_menu.stats_node_count = 0;
    if (stats != 0) {
      CollectWidgetSubtree(mv, stats, 3, g_replay_menu.stats_nodes,
                           &g_replay_menu.stats_node_count, 24);
      HideWidgetSubtree(source_ctx, base, mv, stats, 3);
      if (log_result) {
        REXLOG_INFO("MAD3 replay: Stats score panel hidden");
      }
    }
  }
}

}  // namespace

REX_HOOK_RAW(sub_822A4588) {
  if (g_capture_active) {
    const u32 self = ctx.r3.u32;
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      if (IsAlignedGuestPtr(self) && IsSafeGuestReadable(mv, self, 8) &&
          mv.Load<u32>(self) == kVtUIProperty) {
        if (g_cand_prop == 0) g_cand_prop = self;
        if (g_cand_first_mission < 0) {
          g_cand_first_mission = static_cast<int>(ctx.f1.f64 + (ctx.f1.f64 >= 0.0 ? 0.5 : -0.5));
        }
      }
    }
  }
  __imp__sub_822A4588(ctx, base);
}

REX_HOOK_RAW(sub_822A4FA8) {
  if (g_capture_active) {
    const u32 self = ctx.r3.u32;
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      if (IsAlignedGuestPtr(self) && IsSafeGuestReadable(mv, self, 8) &&
          mv.Load<u32>(self) == kVtUIVisible) {
        if (ctx.f1.f64 != 0.0) {
          if (g_cand_show == 0) g_cand_show = self;
        } else if (g_cand_hide == 0) {
          g_cand_hide = self;
        }
      }
    }
  }
  __imp__sub_822A4FA8(ctx, base);
}

REX_HOOK_RAW(sub_8221F750) {
  if (g_replay_menu.active.load(std::memory_order_relaxed)) {
    if (g_replay_menu.group_node != 0 && ctx.r3.u32 == g_replay_menu.group_node &&
        ctx.r4.u32 == 0) {
      // The dialog root is being hidden: the replay menu closed.
      g_replay_menu.active.store(false, std::memory_order_relaxed);
      g_replay_menu.stats_node_count = 0;
      auto* memory = REX_GUEST_MEMORY();
      if (memory) RestoreReplayHelperTable(memory->GetView());
      REXLOG_INFO("MAD3 replay: replay dialog hidden, overrides restored");
    } else if (IsTrackedStatsNode(ctx.r3.u32)) {
      // Keep the replay dialog's score-rating panel hidden even when the
      // dialog's show-all pass (r4 = 1 = visible here) tries to show it.
      ctx.r4.u64 = 0;
    }
  }
  __imp__sub_8221F750(ctx, base);
}

REX_EXTERN(__imp__sub_822794C0);
REX_HOOK_RAW(sub_821E87C0) {
  if (g_capture_active && g_cand_node_count < 6) {
    const u32 context = ctx.r3.u32;
    const u32 node = ctx.r4.u32;
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      if (IsAlignedGuestPtr(node) && IsSafeGuestReadable(mv, node, 8) &&
          IsSafeGuestReadable(mv, context, 4)) {
        if (g_cand_parent == 0) {
          g_cand_parent = ReadU32Safe(mv, context);
          if (IsAlignedGuestPtr(g_cand_parent) && IsSafeGuestReadable(mv, g_cand_parent, 4)) {
            g_cand_parent_vtable = ReadU32Safe(mv, g_cand_parent);
          }
        }
        g_cand_nodes[g_cand_node_count] = node;
        g_cand_vtables[g_cand_node_count] = ReadU32Safe(mv, node);
        ++g_cand_node_count;
      }
    }
  }
  __imp__sub_821E87C0(ctx, base);
}

REX_HOOK_RAW(sub_822A0918) {
  const u32 self = ctx.r3.u32;
  bool scores_foreach = false;
  if (IsAlignedGuestPtr(self)) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      if (FastExprLoadU32(mv, self + 36) == kReplayForEachGridTag) {
        scores_foreach = true;
      }
    }
  }
  if (scores_foreach) {
    g_capture_active = true;
    g_cand_parent = 0;
    g_cand_parent_vtable = 0;
    g_cand_node_count = 0;
    g_cand_prop = 0;
    g_cand_show = 0;
    g_cand_hide = 0;
    g_cand_first_mission = -1;
    for (int i = 0; i < 6; ++i) {
      g_cand_nodes[i] = 0;
      g_cand_vtables[i] = 0;
    }
  }
  __imp__sub_822A0918(ctx, base);
  if (scores_foreach) {
    g_capture_active = false;
    const int city = CityFromMissionId(g_cand_first_mission);
    const bool all_nodes = g_cand_node_count == 6 && g_cand_parent != 0 && g_cand_prop != 0;
    if (all_nodes && city != 0) {
      g_replay_menu.parent_widget = g_cand_parent;
      g_replay_menu.parent_vtable = g_cand_parent_vtable;
      g_replay_menu.prop_obj = g_cand_prop;
      g_replay_menu.show_obj = g_cand_show;
      g_replay_menu.hide_obj = g_cand_hide;
      g_replay_menu.node_count = 6;
      for (int i = 0; i < 6; ++i) {
        g_replay_menu.nodes[i] = g_cand_nodes[i];
        g_replay_menu.node_vtables[i] = g_cand_vtables[i];
      }
      g_replay_menu.city.store(city, std::memory_order_relaxed);
      g_replay_menu.minigames =
          g_minigames_mode_requested.load(std::memory_order_relaxed);
      g_replay_menu.active.store(true, std::memory_order_relaxed);
      ApplyReplayList(ctx, base, true);
    }
  }
}

REX_HOOK_RAW(sub_822794C0) {
  __imp__sub_822794C0(ctx, base);
  if (!g_replay_menu.active.load(std::memory_order_relaxed)) {
    // Do not touch the guest helper table while the replay menu is closed:
    // the dialog/table may already be freed or replaced during mission load.
    if (g_replay_menu.desc_mission != -1) {
      g_replay_menu.desc_mission = -1;
      SetReplayDescriptionOverlay(false, std::u16string(), 0);
    }
    return;
  }
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return;
  const MemoryView mv = memory->GetView();
  static int tick = 0;
  if ((++tick % 2) != 0) return;
  const u32 cell0 = g_replay_menu.nodes[0];
  if (!IsSafeGuestReadable(mv, cell0, 8)) {
    // The dialog's nodes are gone (e.g. the map changed): disarm the menu
    // hooks so they do no work during gameplay.
    if (g_replay_menu.active.exchange(false, std::memory_order_relaxed)) {
      g_replay_menu.stats_node_count = 0;
      RestoreReplayHelperTable(mv);
      REXLOG_INFO("MAD3 replay: replay dialog closed (stale menu nodes)");
    }
    return;
  }
  const u32 grid = ReadU32Safe(mv, cell0 + 4);
  if (grid <= 0x50) return;
  const float f = ReadGuestFloat(mv, grid - 0x50);
  const int sel = static_cast<int>(f + (f >= 0.0f ? 0.5f : -0.5f));
  if (sel >= 0 && sel < 58 && g_replay_menu.visible_count > 0) {
    UpdateReplayDescription(mv, sel);
  }
  // Keep the Stats (score rating) panel hidden even if a dialog pass re-shows it.
  for (int i = 0; i < g_replay_menu.stats_node_count; ++i) {
    const u32 node = g_replay_menu.stats_nodes[i];
    if (!IsSafeGuestReadable(mv, node, 28)) continue;
    const u32 flags = ReadU32Safe(mv, node + 24);
    if ((flags & 2u) != 0u) {
      PPCContext hide = ctx;
      hide.r3.u64 = node;
      hide.r4.u64 = 0;
      hide.r5.u64 = 1;
      __imp__sub_8221F750(hide, base);
    }
  }
}

REX_HOOK_RAW(sub_822B0FA0) {
  __imp__sub_822B0FA0(ctx, base);
}

REX_EXTERN(__imp__sub_821E3B70);
REX_HOOK_RAW(sub_821E3B70) {
  __imp__sub_821E3B70(ctx, base);
}

bool IsReplayMenuActive() {
  return g_replay_menu.active.load(std::memory_order_relaxed);
}

void RequestReplayMenuPage(int delta) { (void)delta; }
void RequestReplayMenuClose() {}
void ReplayMenuInputTick(PPCContext& ctx, u8* base) {
  (void)ctx;
  (void)base;
}
void ReplayMenuPageInfo(int* page, int* page_count, int* city, int* mission_count) {
  if (page) *page = 0;
  if (page_count) *page_count = 1;
  if (city) *city = g_replay_menu.city.load(std::memory_order_relaxed);
  if (mission_count) *mission_count = g_replay_menu.mission_count.load(std::memory_order_relaxed);
}

void ArmMissionReplay(int mission_id) {
  if (mission_id < 2 || mission_id > 52) return;
  g_pending_replay_mission.store(mission_id, std::memory_order_relaxed);
  g_pending_replay_deadline_ms.store(Mad3TickCount64() + 30000, std::memory_order_relaxed);
  g_replay_expect_current.store(false, std::memory_order_relaxed);
  g_replay_expect_deadline_ms.store(0, std::memory_order_relaxed);
  REXLOG_INFO("MAD3 replay: armed mission {} (close F6 and press A on any Replay tile)", mission_id);
}

void CancelMissionReplay() {
  g_pending_replay_mission.store(-1, std::memory_order_relaxed);
  g_pending_replay_deadline_ms.store(0, std::memory_order_relaxed);
  g_replay_expect_current.store(false, std::memory_order_relaxed);
  g_replay_expect_deadline_ms.store(0, std::memory_order_relaxed);
}

bool IsMissionReplayArmed(int* mission_id) {
  const int pending = g_pending_replay_mission.load(std::memory_order_relaxed);
  const u64 deadline = g_pending_replay_deadline_ms.load(std::memory_order_relaxed);
  if (pending < 0 || (deadline != 0 && Mad3TickCount64() > deadline)) {
    if (pending >= 0) {
      g_pending_replay_mission.store(-1, std::memory_order_relaxed);
      g_pending_replay_deadline_ms.store(0, std::memory_order_relaxed);
    }
    return false;
  }
  if (mission_id) *mission_id = pending;
  return true;
}
// ---------------------------------------------------------------------------
// Circus menu city gating.
//
// The BEB DG_MM_Circus dialog enables its city panels with
//   (gsCity_Finished[city] == 1) || (vUI_DG_MM_Circus_UnlockOverride[city] == 1)
// and the override variable defaults to [0,1,1,1,1,0], which makes Rome..London
// always selectable and only NYC locked, independent of story progress. Gate it
// on story progress like the Story/Replay city pips instead:
//  - the override comparison's 1.0 literal is patched to -1.0 so that term is
//    always false (PatchCircusUnlockOverride, from the binary-op eval hook);
//  - dynamic gsCity_Finished[city] reads (the dialog's enable loop) report city
//    1 as unlocked and city N as unlocked once city N-1 has been finished
//    (sub_821F2410 hook reading the finished flags from the game-state bank).
// ---------------------------------------------------------------------------
namespace {

bool PatchCircusUnlockOverride(const MemoryView& mv, u32 self) {
  if (ReadExprVtable(mv, self) != kVtBinaryOp) return false;
  if (FastExprLoadU32(mv, self + 8) != 4u) return false;  // ==
  const u32 left = UntagExprPtr(FastExprLoadU32(mv, self + 12));
  const u32 right = UntagExprPtr(FastExprLoadU32(mv, self + 16));
  if (ReadExprVtable(mv, left) != 0x82010BC8u) return false;  // view-model field expr
  if (ReadExprVtable(mv, right) != kVtNumber) return false;
  if (ReadGuestFloat(mv, right + 8) != 1.0f) return false;
  WriteGuestFloatBits(mv, right + 8, 0xBF800000u);  // -1.0f: override == 1 always false
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 3) {
    REXLOG_INFO("MAD3 circus: built-in unlock override comparison neutralized");
  }
  return true;
}

std::atomic<u32> g_city_finished_var_id{0};
std::atomic<u32> g_promotional_unlocks_var_id{0};
std::atomic<u32> g_circus_bank_cache{0};

bool GuestNameEqualsSimple(const MemoryView& mv, u32 var, const char* name) {
  if (var < 0x10000u || !IsSafeGuestReadable(mv, var, 8 + 48)) return false;
  for (u32 i = 0; name[i] != 0; ++i) {
    auto ch = mv.TryLoad<u8>(var + 8 + i);
    if (!ch || *ch != static_cast<u8>(name[i])) return false;
  }
  auto nul = mv.TryLoad<u8>(var + 8 + std::strlen(name));
  return nul && *nul == 0;
}

u32 FindCityFinishedVarId(const MemoryView& mv) {
  u32 id = g_city_finished_var_id.load(std::memory_order_relaxed);
  if (id != 0) {
    const u32 var = FastExprLoadU32(mv, 0x8249B800u + (id & 0xFFFFu) * 4u);
    if (var >= 0x10000u && FastExprLoadU32(mv, var + 68u) == id) {
      return id;
    }
  }
  for (u32 h = 0; h < 65536u; ++h) {
    const u32 var = ReadU32Safe(mv, 0x8249B800u + h * 4u);
    if (GuestNameEqualsSimple(mv, var, "gsCity_Finished")) {
      id = ReadU32Safe(mv, var + 68u);
      g_city_finished_var_id.store(id, std::memory_order_relaxed);
      return id;
    }
  }
  return 0;
}

u32 FindPromotionalUnlocksVarId(const MemoryView& mv) {
  u32 id = g_promotional_unlocks_var_id.load(std::memory_order_relaxed);
  if (id != 0) {
    const u32 var = FastExprLoadU32(mv, 0x8249B800u + (id & 0xFFFFu) * 4u);
    if (var >= 0x10000u && FastExprLoadU32(mv, var + 68u) == id) {
      return id;
    }
  }
  for (u32 h = 0; h < 65536u; ++h) {
    const u32 var = ReadU32Safe(mv, 0x8249B800u + h * 4u);
    if (GuestNameEqualsSimple(mv, var, "gsPromotionalUnlocks")) {
      id = ReadU32Safe(mv, var + 68u);
      g_promotional_unlocks_var_id.store(id, std::memory_order_relaxed);
      return id;
    }
  }
  return 0;
}

u32 FindVarBank(const MemoryView& mv, u32 var_id) {
  const u32 mgr = ReadU32Safe(mv, 0x82814E9Cu);
  if (mgr == 0) return 0;
  const u32 containers = ReadU32Safe(mv, mgr + 8052u);  // mgr + 8044 + 8
  const u32 root_arr = ReadU32Safe(mv, mgr + 8160u);    // mgr + 8044 + 116
  if (containers == 0 || root_arr == 0) return 0;
  const u32 gs = ReadU32Safe(mv, root_arr);
  if (gs == 0) return 0;
  const u32 banks = ReadU32Safe(mv, gs + 48u);
  if (banks == 0) return 0;
  const int count = static_cast<int>(ReadU32Safe(mv, banks - 4u) & 0x3FFFFFFFu);
  for (int i = 0; i < count && i < 256; ++i) {
    const u32 cont = ReadU32Safe(mv, containers + static_cast<u32>(i) * 4u);
    if (cont == 0 || ReadU32Safe(mv, cont + 8u) != var_id) continue;
    return ReadU32Safe(mv, banks + static_cast<u32>(i) * 4u);
  }
  return 0;
}

}  // namespace

// Game-state bank getter (sub_821F2410). Dynamic gsCity_Finished[city] reads
// come from the BEB DG_MM_Circus enable loop (the only dynamic reader in normal
// play); report city 1 as unlocked and city N as unlocked once city N-1 is
// finished, matching the Story/Replay city selection rule.
REX_EXTERN(__imp__sub_821F2410);
REX_HOOK_RAW(sub_821F2410) {
  auto* memory = REX_GUEST_MEMORY();
  if (memory) {
    const MemoryView mv = memory->GetView();
    const u32 idx_ptr = ctx.r4.u32;
    if (IsAlignedGuestPtr(idx_ptr)) {
      const u32 var_id = FastExprLoadU32(mv, idx_ptr);
      const u32 slotword = FastExprLoadU32(mv, idx_ptr + 4);
      const u32 promo_id = FindPromotionalUnlocksVarId(mv);
      if (promo_id != 0 && var_id == promo_id) {
        const u32 slot = slotword & 0xFFFFu;
        // gsPromotionalUnlocks[6..9] are BananaHavoc_Rome/Pisa/Paris/London.
        // Force them permanently active so the Banana Dash city-map tile is
        // visible without entering the promotional cheat code.
        if (slot >= 6u && slot <= 9u) {
          const u32 bank = FindVarBank(mv, var_id);
          if (bank != 0 && IsSafeGuestReadable(mv, bank + slot * 4u, 4)) {
            mv.TryStore<u32>(bank + slot * 4u, 0x3F800000u);  // 1.0f
          }
          static std::atomic<int> logged{0};
          if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
            REXLOG_INFO("MAD3 minigames: BananaHavoc unlock flag slot {} forced active", slot);
          }
          ctx.f1.f64 = 1.0;
          return;
        }
      }
      const u32 finished_id = FindCityFinishedVarId(mv);
      if (finished_id != 0 && var_id == finished_id) {
        const u32 slot = slotword & 0xFFFFu;
        if (slot == 0u) {
          ctx.f1.f64 = 0.0;
          return;
        }
        if (slot == 1u) {
          ctx.f1.f64 = 1.0;
          return;
        }
        if (slot <= 5u) {
          const u32 bank = FindVarBank(mv, var_id);
          if (bank != 0 && IsSafeGuestReadable(mv, bank + (slot - 1u) * 4u, 4)) {
            const u32 bits = ReadU32Safe(mv, bank + (slot - 1u) * 4u);
            float f = 0.0f;
            std::memcpy(&f, &bits, sizeof(float));
            ctx.f1.f64 = (f >= 0.5f) ? 1.0 : 0.0;
            return;
          }
        }
      }
    }
  }
  __imp__sub_821F2410(ctx, base);
}

// ---------------------------------------------------------------------------
// Runtime external-variable helpers shared by script hooks.
// ---------------------------------------------------------------------------
namespace {

u32 FindExternalVarObject(const MemoryView& mv, const char* name) {
  for (u32 h = 0; h < 65536u; ++h) {
    const u32 var = ReadU32Safe(mv, 0x8249B800u + h * 4u);
    if (GuestNameEqualsSimple(mv, var, name)) return var;
  }
  return 0;
}

bool ReadExternalFloat(const MemoryView& mv, const char* name, float* out) {
  const u32 var = FindExternalVarObject(mv, name);
  if (var == 0 || !IsSafeGuestReadable(mv, var + 88u, 4)) return false;
  const u32 bits = ReadU32Safe(mv, var + 88u);
  std::memcpy(out, &bits, sizeof(float));
  return true;
}

bool WriteExternalFloat(const MemoryView& mv, const char* name, float value) {
  const u32 var = FindExternalVarObject(mv, name);
  if (var == 0 || !IsSafeGuestReadable(mv, var + 88u, 4)) return false;
  u32 bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return mv.TryStore<u32>(var + 88u, bits);
}

// Direct access to a game-state bank slot (same layout the script VM uses via
// sub_821F2410). Field refs are compressed to {field hash << 16 | slot}; e.g.
// gsProgression.CurrentMissionID is slot 0 and the story high-water field is
// slot 4.
u32 FindGameStateBank(const MemoryView& mv, const char* name) {
  const u32 var = FindExternalVarObject(mv, name);
  if (var == 0 || !IsSafeGuestReadable(mv, var + 68u, 4)) return 0;
  const u32 var_id = ReadU32Safe(mv, var + 68u);
  if (var_id == 0) return 0;
  return FindVarBank(mv, var_id);
}

bool ReadBankSlotFloat(const MemoryView& mv, u32 bank, u32 slot, float* out) {
  if (bank == 0 || !IsSafeGuestReadable(mv, bank + slot * 4u, 4)) return false;
  const u32 bits = ReadU32Safe(mv, bank + slot * 4u);
  std::memcpy(out, &bits, sizeof(float));
  return true;
}

bool WriteBankSlotFloat(const MemoryView& mv, u32 bank, u32 slot, float value) {
  if (bank == 0 || !IsSafeGuestReadable(mv, bank + slot * 4u, 4)) return false;
  u32 bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return mv.TryStore<u32>(bank + slot * 4u, bits);
}

}  // namespace

// GAME_LoadMap script function invocation (sub_821E8858 is called by the
// script call-function executor sub_8225BE78 with r3 = function object + 88,
// r4 = context, r5 = argument block whose float arguments start at +8).

constexpr float kPlayerRunSpeedMultiplier = 1.5f;
constexpr float kOriginalPlayerSpeedMultiplier = 1.0f;
constexpr int kMaxMovescaleNodes = 64;

// The character controller's horizontal movement uses the script variable
// "movescale" (BipedController variable index 10). The movement-enabling
// character states assign the Float literal 1.0 to it. At runtime those
// literals live in the deserialized GAM script objects as Float expression
// objects with vtable 0x8200c830 and the value at +8. Find that node shape
// in guest memory once, remember the value addresses, and update them
// whenever the active mission's speed scale changes.
constexpr u32 kMovescaleFloatVtable = 0x8200C830u;
std::atomic<bool> g_movescale_runtime_patched{false};
std::atomic<u32> g_player_speed_scale_bits{0x3FC00000u};  // 1.5f
std::atomic<u32> g_movescale_value_addrs[kMaxMovescaleNodes];
std::atomic<int> g_movescale_value_count{0};
std::atomic<u64> g_movescale_last_scan_ms{0};
std::atomic<int> g_movescale_scan_attempts{0};

void WriteMovescaleRuntimeNodes(const MemoryView& mv, u32 scale_bits) {
  const int count = g_movescale_value_count.load(std::memory_order_acquire);
  for (int i = 0; i < count && i < kMaxMovescaleNodes; ++i) {
    const u32 addr = g_movescale_value_addrs[i].load(std::memory_order_relaxed);
    if (addr != 0u) mv.TryStore<u32>(addr, scale_bits);
  }
}

bool IsSlowSpeedMissionId(int mission_id) {
  // Publicity Stunt two-part events (ShowOff/decorate + stunt map), all cities.
  // Rome 10/11, Pisa 23/24, Paris 36/37, London 49/50.
  // Escape-from-Dubois missions: Rome 3, Pisa 18, Paris 34, London 46.
  switch (mission_id) {
    case 3:
    case 18:
    case 34:
    case 46:
    case 10:
    case 11:
    case 23:
    case 24:
    case 36:
    case 37:
    case 49:
    case 50:
      return true;
    default:
      return false;
  }
}

void SetPlayerSpeedMultiplier(const MemoryView& mv, float scale) {
  u32 bits = 0;
  std::memcpy(&bits, &scale, 4);
  g_player_speed_scale_bits.store(bits, std::memory_order_release);
  WriteMovescaleRuntimeNodes(mv, bits);
}

void ApplyPlayerSpeedForMapLoad(const MemoryView& mv, int map_index) {
  g_current_map_index.store(map_index, std::memory_order_relaxed);
  float scale = kPlayerRunSpeedMultiplier;
  int mission_id = -1;
  if (map_index != 0) {
    float current_f = 0.0f;
    if (ReadExternalFloat(mv, "CurrentMission", &current_f)) {
      mission_id = static_cast<int>(current_f + (current_f >= 0.0f ? 0.5f : -0.5f));
      if (IsSlowSpeedMissionId(mission_id)) {
        scale = kOriginalPlayerSpeedMultiplier;
      }
    }
  }
  u32 bits = 0;
  std::memcpy(&bits, &scale, 4);
  const u32 old = g_player_speed_scale_bits.exchange(bits, std::memory_order_acq_rel);
  WriteMovescaleRuntimeNodes(mv, bits);
  if (!g_movescale_runtime_patched.load(std::memory_order_acquire)) {
    g_movescale_last_scan_ms.store(0, std::memory_order_relaxed);
    g_movescale_scan_attempts.store(0, std::memory_order_relaxed);
  }
  if (old != bits) {
    REXLOG_INFO("MAD3 speed: mapIndex={} mission={} -> movement scale x{:.2f}",
                map_index, mission_id, scale);
  }
}

void PatchMovescaleRuntimeLiterals(const MemoryView& mv, u32 near_addr) {
  if (g_movescale_runtime_patched.load(std::memory_order_acquire)) return;
  const u64 now = Mad3TickCount64();
  const u64 last = g_movescale_last_scan_ms.load(std::memory_order_relaxed);
  if (last != 0 && now - last < 750) return;
  const int attempts = g_movescale_scan_attempts.fetch_add(1, std::memory_order_relaxed);
  if (attempts >= 16) return;
  g_movescale_last_scan_ms.store(now, std::memory_order_relaxed);

  const u32 scale_bits = g_player_speed_scale_bits.load(std::memory_order_acquire);
  float scale = 1.0f;
  std::memcpy(&scale, &scale_bits, 4);
  constexpr u32 kScanRadius = 0x04000000u;  // 64 MiB: the GAM script heap is large
  const u32 lo = (near_addr > kScanRadius) ? (near_addr & ~0xFFFu) - kScanRadius : 0x10000u;
  const u32 hi = (near_addr < 0xFC000000u) ? (near_addr & ~0xFFFu) + kScanRadius : 0xFFFF0000u;
  float orig = 1.0f;
  u32 orig_bits = 0;
  std::memcpy(&orig_bits, &orig, 4);
  int patched = 0;
  u32 first_addr = 0;
  u32 last_addr = 0;
  for (u32 page = lo; page < hi; page += 0x1000u) {
    if (!IsSafeGuestReadable(mv, page, 0x1000u)) continue;
    const u8* host = mv.TranslateVirtual<const u8*>(page);
    if (!host) continue;
    // Pattern: 4-byte property marker 0x0000000a, Float node vtable
    // 0x8200c830 (big-endian), 4 bytes parent/type, then float 1.0f at +12.
    // Search for the marker byte 0x0a with memchr instead of byte-wise memcmp.
    u32 q = 3;
    while (q + 8u <= 0x1000u) {
      const u8* hit = static_cast<const u8*>(
          std::memchr(host + q, 0x0a, (0x1000u - 16u - (q - 3u)) + 1u));
      if (!hit) break;
      q = static_cast<u32>(hit - host);
      const u32 off = q - 3u;
      if (off + 16u > 0x1000u) break;
      if (host[off] == 0x00 && host[off + 1] == 0x00 && host[off + 2] == 0x00 &&
          host[off + 4] == 0x82 && host[off + 5] == 0x00 && host[off + 6] == 0xc8 &&
          host[off + 7] == 0x30) {
        const u32 word = (static_cast<u32>(host[off + 12]) << 24) |
                         (static_cast<u32>(host[off + 13]) << 16) |
                         (static_cast<u32>(host[off + 14]) << 8) |
                         static_cast<u32>(host[off + 15]);
        if (word == orig_bits) {
          const u32 value_addr = page + off + 12u;
          if (mv.TryStore<u32>(value_addr, scale_bits)) {
            const int idx = g_movescale_value_count.load(std::memory_order_relaxed);
            if (idx < kMaxMovescaleNodes) {
              g_movescale_value_addrs[idx].store(value_addr, std::memory_order_relaxed);
              g_movescale_value_count.store(idx + 1, std::memory_order_release);
            }
            if (patched == 0) first_addr = value_addr;
            last_addr = value_addr;
            ++patched;
          }
        }
      }
      ++q;
    }
  }
  if (patched > 0) g_movescale_runtime_patched.store(true, std::memory_order_release);
  REXLOG_INFO(
      "MAD3 speed: runtime movescale Float literals registered={} set to x{:.2f} "
      "(near={:08x} range={:08x}..{:08x} first={:08x} last={:08x} attempt={})",
      patched, scale, near_addr, lo, hi, first_addr, last_addr, attempts + 1);
}

// Frame-rate-independent simulation pacing.
//
// ReX's guest vblank is kept fast (gpu.vsync disabled, 1 ms period) so the
// title's own vblank/present limiter does not pin the frame loop to 30 Hz.
// Rendering is paced at the configured FPS cap by the guest present hook above.
// Every game-state loop instead executes its simulation update section on a
// fixed real-time 30 Hz schedule:
//   - frames that do not fall on a 30 Hz tick skip the update calls;
//   - when rendering is below 30 fps several full update passes run in that
//     frame (catch-up);
//   - pass dt is the engine's 1/600 s delta unit: 20 units per 30 Hz tick
//     (matching the title's own fixed delta value for 30 fps mode).
//
// Main gameplay/menu loop (sub_822B9278):
//   sub_82165DA8(dt,1,1)        engine update (timers/animations/audio)
//   sub_8228B4F0(main, dt)      input event dispatch
//   sub_822B6BA8(screen, dt)    timed callback/timeline scheduler
//   sub_822B5B28(screen, dt)    world/gameplay update
//
// Loading-screen loops (sub_822B73D8 etc., 8 variants):
//   sub_822B71B8(state, dt)     engine update + loading-state update
//   sub_8221D500(state)         active loading-screen update
//
// Title/movie screen loops (sub_822BAB30, sub_822BA978, sub_822BA590):
//   sub_822BA4D8(state, dt)     engine/input update
//   sub_822B8408(state, dt)     screen update
//   sub_822BA908(state)         world/screen tick
namespace {

constexpr double kMad3SimHz = 30.0;
constexpr double kMad3SimPeriod = 1.0 / kMad3SimHz;
// The engine's frame delta is in 1/600 s units (sub_820B6690 scales elapsed
// seconds by 600), so one fixed 30 Hz simulation step is exactly 20 units.
constexpr u32 kMad3SimDeltaUnits = 20u;  // 600 / 30
constexpr double kMad3SimEarlyTolerance = 0.002;  // 2 ms
constexpr double kMad3StallSeconds = 0.5;
constexpr int kMad3MaxCatchUpTicks = 8;
constexpr u32 kMad3MainUpdateCallerLr = 0x822B9520u;
constexpr u32 kMad3MainInputCallerLr = 0x822B952Cu;
constexpr u32 kMad3MainTimelineCallerLr = 0x822B9548u;
constexpr u32 kMad3MainWorldCallerLr = 0x822B955Cu;

constexpr u32 kMad3Ba4d8CallerLrs[] = {
    0x822BAA08u,  // sub_822BA978 loop
    0x822BA9D0u,  // sub_822BA978 pre-loop
    0x822BAB88u,  // sub_822BAB30 loop
    0x822BA7B8u,  // sub_822BA590 pause/transition sub-loop
};
constexpr u32 kMad3B8408CallerLrs[] = {
    0x822BAA38u,  // sub_822BA978 loop
    0x822BA9DCu,  // sub_822BA978 pre-loop
    0x822BAB94u,  // sub_822BAB30 loop
    0x822BA7C4u,  // sub_822BA590 pause/transition sub-loop
};
constexpr u32 kMad3Ba908CallerLrs[] = {
    0x822BAA64u,  // sub_822BA978 loop
    0x822BA9E4u,  // sub_822BA978 pre-loop
    0x822BAB9Cu,  // sub_822BAB30 loop
    0x822BA7CCu,  // sub_822BA590 pause/transition sub-loop
};

template <size_t N>
bool Mad3LrIn(const u32 (&list)[N], u32 lr) {
  for (u32 v : list) {
    if (v == lr) return true;
  }
  return false;
}

struct Mad3SimClock {
  bool initialized = false;
  std::chrono::steady_clock::time_point last_call{};
  std::chrono::steady_clock::time_point log_time{};
  double accumulator = 0.0;
  u64 interval_frames = 0;
  u64 interval_ticks = 0;
  u64 interval_skips = 0;
  u64 interval_catchup = 0;
  u64 interval_dropped = 0;
  u64 total_stalls = 0;
};

Mad3SimClock g_mad3_sim_clocks[2];  // [0] main loop, [1] loading/movie loops
u32 g_mad3_ba4d8_last_result = 1u;
u32 g_mad3_bc028_last_result = 0u;
u32 g_mad3_b9818_last_result = 0u;
bool g_mad3_main_render_needed = true;
bool g_mad3_alt_render_needed = true;
bool g_mad3_alt_has_frame = false;

// Pause/unpause tracking. IsGamePaused is the GAM external variable set when
// the pause dialog/results screen is active. Around pause transitions, limit
// catch-up updates to one per rendered frame (so pause/UI HUD hide-show
// requests are not processed multiple times in one frame) and force a short
// burst of real rendered frames so the HUD cannot be left on a stale swap
// entry.
std::atomic<u32> g_is_game_paused_var{0};
std::atomic<bool> g_mad3_pause_state{false};
std::atomic<int> g_mad3_force_real_frames{0};

bool ReadIsGamePausedState(const MemoryView& mv) {
  u32 var = g_is_game_paused_var.load(std::memory_order_relaxed);
  if (var != 0 && (!IsSafeGuestReadable(mv, var + 88u, 4u) ||
                   !GuestNameEqualsSimple(mv, var, "IsGamePaused"))) {
    g_is_game_paused_var.store(0, std::memory_order_relaxed);
    var = 0;
  }
  if (var == 0) {
    var = FindExternalVarObject(mv, "IsGamePaused");
    if (var != 0) g_is_game_paused_var.store(var, std::memory_order_relaxed);
  }
  if (var == 0 || !IsSafeGuestReadable(mv, var + 88u, 4u)) return false;
  const u32 bits = ReadU32Safe(mv, var + 88u);
  float value = 0.0f;
  std::memcpy(&value, &bits, sizeof(value));
  return value >= 0.5f;
}

void UpdatePauseState(const MemoryView& mv, bool* paused_out) {
  const bool now = ReadIsGamePausedState(mv);
  const bool prev = g_mad3_pause_state.exchange(now, std::memory_order_relaxed);
  if (now != prev) {
    g_mad3_force_real_frames.store(60, std::memory_order_relaxed);
    REXLOG_INFO("MAD3 pause: game {}; real renders forced and catch-up limited",
                now ? "paused" : "unpaused");
  }
  if (paused_out) *paused_out = now;
}

bool Mad3ConsumeForceRealFrame() {
  int n = g_mad3_force_real_frames.load(std::memory_order_relaxed);
  while (n > 0) {
    if (g_mad3_force_real_frames.compare_exchange_weak(
            n, n - 1, std::memory_order_relaxed)) {
      return true;
    }
  }
  return false;
}

int Mad3SimBeginFrame(Mad3SimClock& clk, std::chrono::steady_clock::time_point now) {
  int ticks = 0;
  if (!clk.initialized) {
    clk.initialized = true;
    clk.last_call = now;
    clk.log_time = now;
    clk.accumulator = 0.0;
    ticks = 1;
  } else {
    double dt = std::chrono::duration<double>(now - clk.last_call).count();
    clk.last_call = now;
    if (!std::isfinite(dt) || dt < 0.0) dt = 0.0;
    if (dt > kMad3StallSeconds) {
      ++clk.total_stalls;
      clk.accumulator = 0.0;
      ticks = 1;
    } else {
      clk.accumulator += dt;
      if (clk.accumulator >= kMad3SimPeriod - kMad3SimEarlyTolerance) {
        ticks = static_cast<int>(
            std::floor((clk.accumulator + kMad3SimEarlyTolerance) / kMad3SimPeriod));
        if (ticks < 0) ticks = 0;
        if (ticks > kMad3MaxCatchUpTicks) ticks = kMad3MaxCatchUpTicks;
        clk.accumulator -= static_cast<double>(ticks) * kMad3SimPeriod;
        if (clk.accumulator < -kMad3SimEarlyTolerance) clk.accumulator = 0.0;
      }
    }
  }
  ++clk.interval_frames;
  if (ticks <= 0) {
    ++clk.interval_skips;
  } else {
    clk.interval_ticks += static_cast<u64>(ticks);
    if (ticks > 1) clk.interval_catchup += static_cast<u64>(ticks - 1);
  }
  return ticks;
}

u32 Mad3SimNextDelta() {
  return kMad3SimDeltaUnits;
}

// Catch-up budget. Some loops have expensive simulation ticks (for example the
// trapeze act's update takes most of a 33 ms frame). Without a wall-clock cap
// a single slow frame makes several catch-up ticks run inside one frame, which
// pushes the next frame even further behind and locks the loop into the maximum
// catch-up count (hundreds of ms per frame, only a few presents per second).
// Stop running extra ticks as soon as another one would exceed roughly one
// simulation period; the unrun ticks are simply dropped so the simulation slows
// to the tick rate the CPU can sustain instead of spiraling.
bool Mad3SimTickBudgetExceeded(std::chrono::steady_clock::time_point frame_start,
                               std::chrono::steady_clock::time_point tick_start,
                               std::chrono::steady_clock::time_point tick_end) {
  const double frame_elapsed =
      std::chrono::duration<double>(tick_end - frame_start).count();
  const double tick_cost =
      std::chrono::duration<double>(tick_end - tick_start).count();
  return frame_elapsed + tick_cost > kMad3SimPeriod * 1.05;
}

void Mad3SimDropTicks(Mad3SimClock& clk, int count) {
  if (count <= 0) return;
  const u64 dropped = static_cast<u64>(count);
  clk.interval_dropped += dropped;
  clk.interval_ticks = clk.interval_ticks > dropped ? clk.interval_ticks - dropped : 0;
  const u64 catchup = clk.interval_catchup < dropped ? clk.interval_catchup : dropped;
  clk.interval_catchup -= catchup;
}

void Mad3SimLog(Mad3SimClock& clk, std::chrono::steady_clock::time_point now, const char* tag) {
  const double log_elapsed =
      std::chrono::duration<double>(now - clk.log_time).count();
  if (log_elapsed >= 5.0) {
    REXLOG_INFO(
        "MAD3 sim[{}]: {:.2f} updates/s (target 30), calls/s {:.1f}, skipped {}, "
        "catch-up ticks {}, dropped ticks {}, stalls {}",
        tag, clk.interval_ticks / log_elapsed, clk.interval_frames / log_elapsed,
        clk.interval_skips, clk.interval_catchup, clk.interval_dropped,
        clk.total_stalls);
    clk.interval_frames = 0;
    clk.interval_ticks = 0;
    clk.interval_skips = 0;
    clk.interval_catchup = 0;
    clk.interval_dropped = 0;
    clk.log_time = now;
  }
}

}  // namespace

REX_EXTERN(__imp__sub_82165DA8);
REX_EXTERN(__imp__sub_8228B4F0);
REX_EXTERN(__imp__sub_822B6BA8);
REX_EXTERN(__imp__sub_822B5B28);
REX_EXTERN(__imp__sub_822B71B8);
REX_EXTERN(__imp__sub_8221D500);
REX_EXTERN(__imp__sub_822BA4D8);
REX_EXTERN(__imp__sub_822B8408);
REX_EXTERN(__imp__sub_822BA908);
REX_EXTERN(__imp__sub_821BC028);
REX_EXTERN(__imp__sub_822B9818);

REX_HOOK_RAW(sub_82165DA8) {
  if (static_cast<u32>(ctx.lr) != kMad3MainUpdateCallerLr) {
    __imp__sub_82165DA8(ctx, base);
    return;
  }

  using Clock = std::chrono::steady_clock;
  const auto now = Clock::now();
  Mad3SimClock& clk = g_mad3_sim_clocks[0];
  int ticks = Mad3SimBeginFrame(clk, now);
  auto* pause_memory = REX_GUEST_MEMORY();
  std::optional<MemoryView> pause_mv;
  if (pause_memory) pause_mv.emplace(pause_memory->GetView());
  bool paused = false;
  if (pause_mv) {
    UpdatePauseState(*pause_mv, &paused);
    PatchLocalizedStringTables(*pause_mv);
    if (paused && ticks > 1) ticks = 1;
  }
  if (ticks > 0) {
    // The caller (sub_822B9278) keeps its main object and current screen in
    // r17 and r31 at this call site.
    const u32 main_obj = ctx.r17.u32;
    const u32 screen = ctx.r31.u32;
    for (int i = 0; i < ticks; ++i) {
      const auto tick_start = Clock::now();
      const u32 dt_units = Mad3SimNextDelta();

      PPCContext call = ctx;
      call.r3.u32 = dt_units;
      call.r4.u32 = 1u;
      call.r5.u32 = 1u;
      call.lr = kMad3MainUpdateCallerLr;
      __imp__sub_82165DA8(call, base);

      call = ctx;
      call.r3.u32 = main_obj;
      call.r4.u32 = dt_units;
      call.lr = kMad3MainInputCallerLr;
      __imp__sub_8228B4F0(call, base);

      if (screen != 0u) {
        call = ctx;
        call.r3.u32 = screen;
        call.r4.u32 = dt_units;
        call.lr = kMad3MainTimelineCallerLr;
        __imp__sub_822B6BA8(call, base);

        call = ctx;
        call.r3.u32 = screen;
        call.r4.u32 = dt_units;
        call.lr = kMad3MainWorldCallerLr;
        __imp__sub_822B5B28(call, base);
      }
      const auto tick_end = Clock::now();
      if (pause_mv) {
        const bool before = paused;
        UpdatePauseState(*pause_mv, &paused);
        if (paused || paused != before) break;
      }
      if (i + 1 < ticks && Mad3SimTickBudgetExceeded(now, tick_start, tick_end)) {
        Mad3SimDropTicks(clk, ticks - i - 1);
        break;
      }
    }
    // Next main-loop iteration must redraw the newly simulated state.
    g_mad3_main_render_needed = true;
  }
  Mad3SimLog(clk, now, "main");
}

// These three calls are made by the main frame loop right after sub_82165DA8;
// the update passes are executed together in the hook above, so skip the
// original per-frame invocations at those call sites (other callers pass
// through unchanged).
REX_HOOK_RAW(sub_8228B4F0) {
  if (static_cast<u32>(ctx.lr) == kMad3MainInputCallerLr) return;
  __imp__sub_8228B4F0(ctx, base);
}

REX_HOOK_RAW(sub_822B6BA8) {
  if (static_cast<u32>(ctx.lr) == kMad3MainTimelineCallerLr) {
    ctx.r3.u32 = 1u;
    return;
  }
  __imp__sub_822B6BA8(ctx, base);
}

REX_HOOK_RAW(sub_822B5B28) {
  if (static_cast<u32>(ctx.lr) == kMad3MainWorldCallerLr) return;
  __imp__sub_822B5B28(ctx, base);
}

// Loading-screen loops (sub_822B73D8 and its 7 variants). The loading screen
// state object is passed to sub_822B71B8 and then sub_8221D500 each iteration;
// run both per 30 Hz tick and suppress the natural per-render-frame calls.
REX_HOOK_RAW(sub_822B71B8) {
  using Clock = std::chrono::steady_clock;
  const auto now = Clock::now();
  Mad3SimClock& clk = g_mad3_sim_clocks[1];
  const u32 caller_lr = static_cast<u32>(ctx.lr);
  const int ticks = Mad3SimBeginFrame(clk, now);
  if (ticks > 0) {
    const u32 state = ctx.r3.u32;
    u32 child_obj = 0u;
    if (caller_lr == 0x822B7430u || caller_lr == 0x822B7A58u) {
      auto* memory = REX_GUEST_MEMORY();
      if (memory) {
        const MemoryView mv = memory->GetView();
        if (IsSafeGuestReadable(mv, state + 4u, 4u)) {
          ReadGuestU32(mv, state + 4u, &child_obj);
        }
      }
    }
    if (auto* memory = REX_GUEST_MEMORY()) {
      const MemoryView mv = memory->GetView();
      PatchLocalizedStringTables(mv);
    }
    for (int i = 0; i < ticks; ++i) {
      const auto tick_start = Clock::now();
      const u32 dt_units = Mad3SimNextDelta();

      PPCContext call = ctx;
      call.r4.u32 = dt_units;
      __imp__sub_822B71B8(call, base);

      call = ctx;
      call.r3.u32 = state;
      __imp__sub_8221D500(call, base);

      if (caller_lr == 0x822B7430u) {
        u32 result = 0u;
        if (child_obj != 0u) {
          call = ctx;
          call.r3.u32 = child_obj;
          __imp__sub_821BC028(call, base);
          result = call.r3.u32;
        }
        g_mad3_bc028_last_result = result;
      } else if (caller_lr == 0x822B7A58u) {
        u32 result = 0u;
        if (child_obj != 0u) {
          call = ctx;
          call.r3.u32 = child_obj;
          __imp__sub_822B9818(call, base);
          result = call.r3.u32;
        }
        g_mad3_b9818_last_result = result;
      }
      const auto tick_end = Clock::now();
      if (i + 1 < ticks && Mad3SimTickBudgetExceeded(now, tick_start, tick_end)) {
        Mad3SimDropTicks(clk, ticks - i - 1);
        break;
      }
    }
    g_mad3_alt_render_needed = true;
  }
  Mad3SimLog(clk, now, "loop71");
}

REX_HOOK_RAW(sub_821BC028) {
  if (static_cast<u32>(ctx.lr) == 0x822B7448u) {
    ctx.r3.u32 = g_mad3_bc028_last_result;
    return;
  }
  __imp__sub_821BC028(ctx, base);
}

REX_HOOK_RAW(sub_822B9818) {
  if (static_cast<u32>(ctx.lr) == 0x822B7A70u) {
    ctx.r3.u32 = g_mad3_b9818_last_result;
    return;
  }
  __imp__sub_822B9818(ctx, base);
}

REX_HOOK_RAW(sub_8221D500) {
  // Executed from the loading-screen tick passes in sub_822B71B8's hook.
}

// Title/movie screen loops (sub_822BAB30, sub_822BA978). Run the three update
// steps per 30 Hz tick and suppress the natural calls made by those loops.
REX_HOOK_RAW(sub_822BA4D8) {
  const u32 caller_lr = static_cast<u32>(ctx.lr);
  if (!Mad3LrIn(kMad3Ba4d8CallerLrs, caller_lr)) {
    __imp__sub_822BA4D8(ctx, base);
    return;
  }
  using Clock = std::chrono::steady_clock;
  const auto now = Clock::now();
  Mad3SimClock& clk = g_mad3_sim_clocks[1];
  int ticks = Mad3SimBeginFrame(clk, now);
  auto* pause_memory = REX_GUEST_MEMORY();
  std::optional<MemoryView> pause_mv;
  if (pause_memory) pause_mv.emplace(pause_memory->GetView());
  bool paused = false;
  if (pause_mv) {
    UpdatePauseState(*pause_mv, &paused);
    PatchLocalizedStringTables(*pause_mv);
    if (paused && ticks > 1) ticks = 1;
  }
  if (ticks > 0) {
    const u32 state = ctx.r3.u32;
    for (int i = 0; i < ticks; ++i) {
      const auto tick_start = Clock::now();
      const u32 dt_units = Mad3SimNextDelta();

      PPCContext call = ctx;
      call.r4.u32 = dt_units;
      __imp__sub_822BA4D8(call, base);
      g_mad3_ba4d8_last_result = call.r3.u32;

      call = ctx;
      call.r3.u32 = state;
      call.r4.u32 = dt_units;
      __imp__sub_822B8408(call, base);

      call = ctx;
      call.r3.u32 = state;
      __imp__sub_822BA908(call, base);
      const auto tick_end = Clock::now();
      if (pause_mv) {
        const bool before = paused;
        UpdatePauseState(*pause_mv, &paused);
        if (paused || paused != before) break;
      }
      if (i + 1 < ticks && Mad3SimTickBudgetExceeded(now, tick_start, tick_end)) {
        Mad3SimDropTicks(clk, ticks - i - 1);
        break;
      }
    }
    g_mad3_alt_render_needed = true;
  }
  // sub_822BA978 tests the bool returned by sub_822BA4D8.
  ctx.r3.u32 = g_mad3_ba4d8_last_result;
  Mad3SimLog(clk, now, "loopba");
}

REX_HOOK_RAW(sub_822B8408) {
  if (Mad3LrIn(kMad3B8408CallerLrs, static_cast<u32>(ctx.lr))) return;
  __imp__sub_822B8408(ctx, base);
}

REX_HOOK_RAW(sub_822BA908) {
  if (Mad3LrIn(kMad3Ba908CallerLrs, static_cast<u32>(ctx.lr))) return;
  __imp__sub_822BA908(ctx, base);
}

// Main-loop render/present control. The 3D scene only changes when the fixed
// 30 Hz simulation ticks, so render it once per tick and let the other frames
// re-present the same finished front buffer at the configured display cap.
// This removes the redundant 3D re-renders that made GPU-bound missions sit at
// the raw render rate.
REX_EXTERN(__imp__sub_8213A168);
REX_HOOK_RAW(sub_8213A168) {
  using Clock = std::chrono::steady_clock;
  static auto last_log = Clock::now();
  static u64 renders = 0;
  static u64 duplicates = 0;
  const auto now = Clock::now();

  const bool force_real = !g_mad3_main_render_needed && Mad3ConsumeForceRealFrame();
  if (g_mad3_main_render_needed || force_real) {
    g_mad3_main_render_needed = false;
    ++renders;
    __imp__sub_8213A168(ctx, base);
  } else {
    ++duplicates;
    // Present the swap entry used by the last rendered frame.
    g_mad3_present_duplicate = true;
    PPCContext call = ctx;
    call.r3.u32 = 0;
    call.r4.u32 = 0;
    sub_82109898(call, base);
    ctx.r3.u32 = 1u;
  }

  const double elapsed = std::chrono::duration<double>(now - last_log).count();
  if (elapsed >= 5.0) {
    REXLOG_INFO("MAD3 render: {:.2f} scene renders/s, {:.2f} duplicate presents/s",
                renders / elapsed, duplicates / elapsed);
    renders = 0;
    duplicates = 0;
    last_log = now;
  }
}

// Gameplay/loading screen loops (sub_822B73D8 etc) render through
// sub_8226E3B0. When it would render the 3D world object (state[0] != 0),
// skip the redundant re-render between 30 Hz simulation ticks and let the
// loop present the previous finished frame at the display cap instead.
REX_EXTERN(__imp__sub_8226E3B0);
REX_HOOK_RAW(sub_8226E3B0) {
  u32 state_obj = 0;
  bool have_state = false;
  if (auto* memory = REX_GUEST_MEMORY()) {
    const MemoryView mv = memory->GetView();
    if (ReadGuestU32(mv, ctx.r3.u32, &state_obj)) have_state = true;
  }
  const bool has_world = have_state && state_obj != 0u;
  const bool force_real =
      !g_mad3_alt_render_needed && has_world && Mad3ConsumeForceRealFrame();
  if (!g_mad3_alt_render_needed && !force_real && has_world && g_mad3_alt_has_frame) {
    g_mad3_present_duplicate = true;
    ctx.r3.u32 = 1u;
    return;
  }
  g_mad3_alt_render_needed = false;
  __imp__sub_8226E3B0(ctx, base);
  if ((ctx.r3.u32 & 0xFFu) != 0u) g_mad3_alt_has_frame = true;
}

// Mission/title screen loops (sub_822BAB30 and sub_822BA978) render through
// sub_8226BFC0 / sub_8226C1F8 instead of sub_8226E3B0. Apply the same
// render-once-per-tick + duplicate-present scheme at their call sites.
REX_EXTERN(__imp__sub_8226BFC0);
REX_HOOK_RAW(sub_8226BFC0) {
  if (static_cast<u32>(ctx.lr) == 0x822BAC0Cu) {
    const bool force_real =
        !g_mad3_alt_render_needed && Mad3ConsumeForceRealFrame();
    if (!g_mad3_alt_render_needed && !force_real && g_mad3_alt_has_frame) {
      g_mad3_present_duplicate = true;
      ctx.r3.u32 = 1u;
      return;
    }
    g_mad3_alt_render_needed = false;
    __imp__sub_8226BFC0(ctx, base);
    if ((ctx.r3.u32 & 0xFFu) != 0u) g_mad3_alt_has_frame = true;
    return;
  }
  __imp__sub_8226BFC0(ctx, base);
}

REX_EXTERN(__imp__sub_8226C1F8);
REX_HOOK_RAW(sub_8226C1F8) {
  const u32 caller_lr = static_cast<u32>(ctx.lr);
  if (caller_lr == 0x822BAC7Cu || caller_lr == 0x822BAAE4u) {
    const bool force_real =
        !g_mad3_alt_render_needed && Mad3ConsumeForceRealFrame();
    if (!g_mad3_alt_render_needed && !force_real && g_mad3_alt_has_frame) {
      g_mad3_present_duplicate = true;
      ctx.r3.u32 = 1u;
      return;
    }
    g_mad3_alt_render_needed = false;
    __imp__sub_8226C1F8(ctx, base);
    if ((ctx.r3.u32 & 0xFFu) != 0u) g_mad3_alt_has_frame = true;
    return;
  }
  __imp__sub_8226C1F8(ctx, base);
}

REX_EXTERN(__imp__sub_821E8858);
REX_HOOK_RAW(sub_821E8858) {
  const u32 r3 = ctx.r3.u32;

  bool is_load_map =
      (r3 != 0u && r3 == g_load_map_fn_r3.load(std::memory_order_relaxed));
  bool is_reset =
      (r3 != 0u && g_in_beb_map.load(std::memory_order_relaxed) &&
       r3 == g_reset_externals_fn_r3.load(std::memory_order_relaxed));
  bool is_move_speed =
      (r3 != 0u && r3 == g_input_move_speed_fn_r3.load(std::memory_order_relaxed));
  bool is_advance_id = false;
  if (g_pubstunt_stage.load(std::memory_order_relaxed) == 1 && r3 != 0u) {
    const int cand_count = g_advance_id_candidate_count.load(std::memory_order_acquire);
    for (int i = 0; i < cand_count; ++i) {
      if (r3 == g_advance_id_candidates[i].load(std::memory_order_relaxed)) {
        is_advance_id = true;
        break;
      }
    }
  }
  const bool replay_wait =
      (g_replay_return_state.load(std::memory_order_acquire) == 2 && r3 != 0u);
  bool is_replay_advance_id = false;
  bool suppress_pause_hud_hide = false;
  bool runtime_advance = false;
  bool runtime_advance_replay = false;
  int runtime_skip_extra = 0;
  int runtime_skip_before = 0;

  const bool lookup_reset =
      g_in_beb_map.load(std::memory_order_relaxed) &&
      g_reset_externals_fn_r3.load(std::memory_order_relaxed) == 0u;
  const bool need_memory =
      is_load_map || is_reset || is_move_speed ||
      g_load_map_fn_r3.load(std::memory_order_relaxed) == 0u ||
      g_input_move_speed_fn_r3.load(std::memory_order_relaxed) == 0u ||
      lookup_reset || replay_wait || r3 != 0u;

  if (need_memory) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      const u32 func_obj = r3 - 88u;
      u8 name_first = 0;
      if (IsValidGuestPtr(func_obj)) {
        auto ch = mv.TryLoad<u8>(func_obj + 8u);
        if (ch) name_first = *ch;
      }
      if (replay_wait && name_first == static_cast<u8>('M') &&
          GuestNameEqualsSimple(mv, func_obj, "MAP_Mission_AdvanceID")) {
        is_replay_advance_id = true;
      }
      if (name_first == static_cast<u8>('M') &&
          g_runtime_mission_skip_enabled.load(std::memory_order_acquire) &&
          GuestNameEqualsSimple(mv, func_obj, "MAP_Mission_AdvanceID")) {
        // On unpatched GAM the original MAP_Mission_AdvanceID only runs
        // "if (!MAP_ReplayActive) CurrentMission += 1; return" (the
        // CurrentMissionID clamp / percent / save code after that return is
        // dead in the disc script). Mimic the patched GAM: pre-add the skip
        // jump before the original increment and sync gsProgression after.
        runtime_advance = true;
        runtime_advance_replay = IsReplayActive(mv);
        if (!runtime_advance_replay) {
          float current_f = 0.0f;
          if (ReadExternalFloat(mv, "CurrentMission", &current_f)) {
            const int current = static_cast<int>(current_f + (current_f >= 0.0f ? 0.5f : -0.5f));
            runtime_skip_before = current;
            int extra = 0;
            switch (current + 1) {
              case 5:
              case 7:
              case 9:
              case 15:
              case 20:
              case 22:
              case 29:
              case 31:
              case 35:
              case 41:
              case 43:
              case 48:
                extra = 1;
                break;
              case 47:
                extra = 2;
                break;
              default:
                break;
            }
            runtime_skip_extra = extra;
            if (extra > 0 &&
                WriteExternalFloat(mv, "CurrentMission", static_cast<float>(current + extra))) {
              static std::atomic<int> skip_logs{0};
              if (skip_logs.fetch_add(1, std::memory_order_relaxed) < 24) {
                REXLOG_INFO("MAD3 skip: runtime story advance {} -> {} (skip +{})", current,
                            current + extra + 1, extra);
              }
            }
          }
        }
      }
      if (name_first == static_cast<u8>('U') &&
          g_in_beb_map.load(std::memory_order_relaxed) &&
          (GuestNameEqualsSimple(mv, func_obj, "UI_DG_MM_Story_SetPipsPos") ||
           GuestNameEqualsSimple(mv, func_obj, "UI_DG_MM_Story_GetSelectedPipId"))) {
        PatchMinigameMenuText(mv);
      }
      if (name_first == static_cast<u8>('U') &&
          GuestNameEqualsSimple(mv, func_obj, "UI_ShowHideHUDs")) {
        const bool paused_now = ReadIsGamePausedState(mv);
        float arg = -1.0f;
        const u32 args = ctx.r5.u32;
        if (args >= 0x10000u && IsSafeGuestReadable(mv, args + 8u, 4u)) {
          const u32 bits = ReadU32Safe(mv, args + 8u);
          std::memcpy(&arg, &bits, sizeof(arg));
        }
        static std::atomic<int> hud_showhide_logs{0};
        if (hud_showhide_logs.fetch_add(1, std::memory_order_relaxed) < 16) {
          REXLOG_INFO("MAD3 pause: UI_ShowHideHUDs arg={:.2f} paused={}", arg, paused_now);
        }
        // Value 0 = hide all HUDs. During pause the hide request can remain
        // outstanding after unpause (the UIHidden reshow path then leaves the
        // HUD hidden), so suppress only the pause-time hide request and let
        // the pause dialog's normal UIHidden handling do its thing.
        if (paused_now && arg < 0.5f) {
          suppress_pause_hud_hide = true;
          REXLOG_INFO("MAD3 pause: suppressed UI_ShowHideHUDs hide request");
        }
      }
      // Validate cached pointers: map script objects can be reloaded at new
      // addresses, so an old cached r3 must not scale an unrelated function.
      if (is_load_map && !GuestNameEqualsSimple(mv, func_obj, "GAME_LoadMap")) {
        g_load_map_fn_r3.store(0u, std::memory_order_relaxed);
        is_load_map = false;
      }
      if (is_reset &&
          !GuestNameEqualsSimple(mv, func_obj, "GAME_ResetExternalsForNewStory")) {
        g_reset_externals_fn_r3.store(0u, std::memory_order_relaxed);
        is_reset = false;
      }
      if (is_move_speed &&
          !GuestNameEqualsSimple(mv, func_obj, "INPUT_MoveSpeed")) {
        g_input_move_speed_fn_r3.store(0u, std::memory_order_relaxed);
        is_move_speed = false;
      }
      if (name_first == static_cast<u8>('G')) {
        if (!is_load_map &&
            g_load_map_fn_r3.load(std::memory_order_relaxed) == 0u &&
            GuestNameEqualsSimple(mv, func_obj, "GAME_LoadMap")) {
          g_load_map_fn_r3.store(r3, std::memory_order_relaxed);
          is_load_map = true;
        }
        if (!is_reset && lookup_reset &&
            g_reset_externals_fn_r3.load(std::memory_order_relaxed) == 0u &&
            GuestNameEqualsSimple(mv, func_obj, "GAME_ResetExternalsForNewStory")) {
          g_reset_externals_fn_r3.store(r3, std::memory_order_relaxed);
          is_reset = true;
        }
      } else if (name_first == static_cast<u8>('I')) {
        if (!is_move_speed &&
            g_input_move_speed_fn_r3.load(std::memory_order_relaxed) == 0u &&
            GuestNameEqualsSimple(mv, func_obj, "INPUT_MoveSpeed")) {
          g_input_move_speed_fn_r3.store(r3, std::memory_order_relaxed);
          is_move_speed = true;
        }
      }

      if (is_move_speed) {
        PatchMovescaleRuntimeLiterals(mv, func_obj);
      }

      if (is_load_map) {
        const u32 args = ctx.r5.u32;
        if (args >= 0x10000u && IsSafeGuestReadable(mv, args + 8, 8)) {
          const u32 b0 = ReadU32Safe(mv, args + 8);
          const u32 b1 = ReadU32Safe(mv, args + 12);
          float f0 = 0.0f, f1 = 0.0f;
          std::memcpy(&f0, &b0, 4);
          std::memcpy(&f1, &b1, 4);
          int map_index = static_cast<int>(f0 + (f0 >= 0.0f ? 0.5f : -0.5f));
          int region = static_cast<int>(f1 + (f1 >= 0.0f ? 0.5f : -0.5f));
          if (map_index == 0) {
            // Loading the hub map (BEB): BEB script objects may be reloaded,
            // so resolve GAME_ResetExternalsForNewStory again in the hub.
            g_in_beb_map.store(true, std::memory_order_relaxed);
            const u32 replay_var = FindExternalVarObject(mv, "MAP_ReplayActive");
            if (replay_var != 0) {
              g_map_replay_active_var.store(replay_var, std::memory_order_relaxed);
              const u32 replay_handle = ReadU32Safe(mv, replay_var + 68u);
              if (replay_handle != 0) {
                g_map_replay_active_handle.store(replay_handle, std::memory_order_relaxed);
              }
            }
            g_reset_externals_fn_r3.store(0u, std::memory_order_relaxed);
            g_cityopts_switch_ready.store(false, std::memory_order_relaxed);
            g_cityopts_case0_obj.store(0u, std::memory_order_relaxed);
            g_cityopts_case3_obj.store(0u, std::memory_order_relaxed);
            g_minigames_mode_requested.store(false, std::memory_order_relaxed);
            g_minigame_strings_patched.store(false, std::memory_order_relaxed);
            g_minigame_strings_last_try.store(0, std::memory_order_relaxed);
          } else {
            g_in_beb_map.store(false, std::memory_order_relaxed);
          }
          // Map script objects may move across loads; re-resolve the movement
          // wrapper on the first gameplay call of the new map.
          g_input_move_speed_fn_r3.store(0u, std::memory_order_relaxed);

          const int ps_stage = g_pubstunt_stage.load(std::memory_order_relaxed);
          int replay_return_state = g_replay_return_state.load(std::memory_order_acquire);
          if (replay_return_state == 1) {
            if (ps_stage == 0 && map_index > 0 && IsReplayActive(mv)) {
              g_replay_return_state.store(2, std::memory_order_release);
              g_replay_mission_completed.store(false, std::memory_order_release);
              REXLOG_INFO("MAD3 replay: replay mission map loaded (mapIndex={} region={}); return-to-hub armed",
                          map_index, region);
            } else {
              g_replay_return_state.store(0, std::memory_order_release);
              g_replay_mission_completed.store(false, std::memory_order_release);
            }
            replay_return_state = g_replay_return_state.load(std::memory_order_acquire);
          }
          if (replay_return_state == 2 && ps_stage == 0 &&
              g_replay_mission_completed.load(std::memory_order_acquire)) {
            const float hub_map = 0.0f;
            const float hub_region = 0.0f;
            u32 hb0 = 0, hb1 = 0;
            std::memcpy(&hb0, &hub_map, 4);
            std::memcpy(&hb1, &hub_region, 4);
            mv.TryStore<u32>(args + 8, hb0);
            mv.TryStore<u32>(args + 12, hb1);
            map_index = 0;
            region = 0;
            g_in_beb_map.store(true, std::memory_order_relaxed);
            g_reset_externals_fn_r3.store(0u, std::memory_order_relaxed);
            g_replay_return_state.store(0, std::memory_order_release);
            g_replay_mission_completed.store(false, std::memory_order_release);
            const bool replay_cleared = WriteExternalFloat(mv, "MAP_ReplayActive", 0.0f);
            REXLOG_INFO("MAD3 replay: mission complete -> returning to main hub (mapIndex=0 region=0, replay cleared={})",
                        replay_cleared);
          } else if (replay_return_state == 2 && ps_stage == 0 &&
                     !g_replay_mission_completed.load(std::memory_order_acquire)) {
            if (map_index == 0) {
              g_replay_return_state.store(0, std::memory_order_release);
              g_replay_mission_completed.store(false, std::memory_order_release);
            } else {
              REXLOG_INFO("MAD3 replay: replay map restart/reload allowed (mapIndex={} region={})",
                          map_index, region);
            }
          }
          if (ps_stage == 1) {
            const int prev_map = g_pubstunt_prev_map.load(std::memory_order_relaxed);
            if (map_index == prev_map) {
              REXLOG_INFO("MAD3 pubstunt: section 1 map loaded (mapIndex={} region={})",
                          map_index, region);
            } else if (map_index < 0) {
              REXLOG_INFO("MAD3 pubstunt: section 1 map reload (mapIndex={} region={})",
                          map_index, region);
            } else {
              g_pubstunt_stage.store(0, std::memory_order_relaxed);
              REXLOG_INFO("MAD3 pubstunt: section 1 left before completion (mapIndex={} region={}); chain cleared",
                          map_index, region);
            }
          } else if (ps_stage == 2) {
            const int target_map = g_pubstunt_target_map.load(std::memory_order_relaxed);
            if (map_index == target_map || map_index < 0) {
              g_pubstunt_stage.store(3, std::memory_order_relaxed);
              REXLOG_INFO("MAD3 pubstunt: section 2 map loaded (mapIndex={} region={})",
                          map_index, region);
            } else if (map_index == 0) {
              // Results/hub-load fallback: force the Publicity Stunt map to load.
              const int target_mission =
                  g_pubstunt_target_mission.load(std::memory_order_relaxed);
              const float city_f =
                  static_cast<float>(g_pubstunt_city.load(std::memory_order_relaxed));
              const bool ext_ok =
                  WriteExternalFloat(mv, "CurrentMission",
                                     static_cast<float>(target_mission)) &&
                  WriteExternalFloat(mv, "GameMode", 2.0f) &&
                  WriteExternalFloat(mv, "Setup_CityIndex", city_f);
              const float new_map = static_cast<float>(target_map);
              const float new_region = 0.0f;
              u32 nb0 = 0, nb1 = 0;
              std::memcpy(&nb0, &new_map, 4);
              std::memcpy(&nb1, &new_region, 4);
              mv.TryStore<u32>(args + 8, nb0);
              mv.TryStore<u32>(args + 12, nb1);
              map_index = target_map;
              region = 0;
              g_in_beb_map.store(false, std::memory_order_relaxed);
              g_pubstunt_stage.store(3, std::memory_order_relaxed);
              REXLOG_INFO("MAD3 pubstunt: section 2 hub request redirected to mapIndex={} (ext={})",
                          target_map, ext_ok);
            } else {
              g_pubstunt_stage.store(0, std::memory_order_relaxed);
              REXLOG_INFO("MAD3 pubstunt: section 2 launch saw unexpected mapIndex={} region={}; chain cleared",
                          map_index, region);
            }
          } else if (ps_stage == 3) {
            const int target_map = g_pubstunt_target_map.load(std::memory_order_relaxed);
            if (map_index == target_map) {
              REXLOG_INFO("MAD3 pubstunt: section 2 map restart (mapIndex={} region={})",
                          map_index, region);
            } else if (map_index < 0) {
              // Section 2 completion in replay calls GAME_LoadMap() with no args
              // (reload current mission). Redirect the reload to the hub (map 0)
              // instead of reloading the Publicity Stunt map forever.
              const float hub_map = 0.0f;
              const float hub_region = 0.0f;
              u32 hb0 = 0, hb1 = 0;
              std::memcpy(&hb0, &hub_map, 4);
              std::memcpy(&hb1, &hub_region, 4);
              mv.TryStore<u32>(args + 8, hb0);
              mv.TryStore<u32>(args + 12, hb1);
              map_index = 0;
              region = 0;
              g_in_beb_map.store(true, std::memory_order_relaxed);
              g_pubstunt_stage.store(0, std::memory_order_relaxed);
              REXLOG_INFO("MAD3 pubstunt: section 2 finished; reload redirected to hub (BEB)");
            } else {
              g_pubstunt_stage.store(0, std::memory_order_relaxed);
              REXLOG_INFO("MAD3 pubstunt: section 2 finished; returning (next mapIndex={} region={})",
                          map_index, region);
            }
          }

          ApplyPlayerSpeedForMapLoad(mv, map_index);
        }
      }
    }
  }

  if (is_reset) {
    // Starting a new story on a fresh save file runs GAME_ResetExternalsForNewStory
    // (Story kiosk -> Yes on "Start New Story"); continuing a story does not.
    RequestHudTimerReset();
    REXLOG_INFO("MAD3 igt: new story started (new save) -> speedrun timer reset requested");
  }

  if (is_replay_advance_id &&
      !g_replay_mission_completed.exchange(true, std::memory_order_acq_rel)) {
    REXLOG_INFO("MAD3 replay: mission completion detected; next map load returns to main hub");
  }

  if (suppress_pause_hud_hide) return;

  __imp__sub_821E8858(ctx, base);

  if (runtime_advance && !runtime_advance_replay) {
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      float final_mission_f = 0.0f;
      if (ReadExternalFloat(mv, "CurrentMission", &final_mission_f)) {
        const int final_mission =
            static_cast<int>(final_mission_f + (final_mission_f >= 0.0f ? 0.5f : -0.5f));
        const u32 progression_bank = FindGameStateBank(mv, "gsProgression");
        float old_id = -1.0f;
        float old_high = -1.0f;
        bool id_written = false;
        bool high_written = false;
        if (progression_bank != 0) {
          ReadBankSlotFloat(mv, progression_bank, 0u, &old_id);
          id_written =
              WriteBankSlotFloat(mv, progression_bank, 0u, static_cast<float>(final_mission));
          if (ReadBankSlotFloat(mv, progression_bank, 4u, &old_high)) {
            if (old_high >= static_cast<float>(final_mission)) {
              high_written = true;
            } else {
              high_written = WriteBankSlotFloat(mv, progression_bank, 4u,
                                                static_cast<float>(final_mission));
            }
          }
        }
        static std::atomic<int> sync_logs{0};
        const int n = sync_logs.fetch_add(1, std::memory_order_relaxed);
        if (runtime_skip_extra > 0 || n < 3) {
          REXLOG_INFO(
              "MAD3 skip: runtime progression sync CurrentMission={} -> {} "
              "gsProgression.id={:.0f}->{} (bank={:08x}, ok={}) highwater={:.0f}->{:.0f} "
              "(ok={}) extra={}",
              runtime_skip_before, final_mission, old_id, final_mission, progression_bank,
              id_written, old_high,
              old_high < static_cast<float>(final_mission)
                  ? static_cast<float>(final_mission)
                  : old_high,
              high_written, runtime_skip_extra);
        }
      } else {
        static std::atomic<int> sync_warns{0};
        if (sync_warns.fetch_add(1, std::memory_order_relaxed) < 4) {
          REXLOG_WARN("MAD3 skip: runtime progression sync could not read CurrentMission");
        }
      }
    }
  }

  if (is_advance_id &&
      g_pubstunt_stage.load(std::memory_order_relaxed) == 1) {
    // Section 1 finished in replay mode: GAM's MAP_Mission_AdvanceID left
    // CurrentMission unchanged because MAP_ReplayActive is set. Point
    // CurrentMission at the Publicity Stunt row so the normal post-mission
    // launch/load path starts section 2 without touching story progress.
    auto* memory = REX_GUEST_MEMORY();
    if (memory) {
      const MemoryView mv = memory->GetView();
      const int target = g_pubstunt_target_mission.load(std::memory_order_relaxed);
      const bool ok = WriteExternalFloat(mv, "CurrentMission", static_cast<float>(target));
      g_pubstunt_stage.store(2, std::memory_order_release);
      REXLOG_INFO("MAD3 pubstunt: section 1 complete -> CurrentMission={} ({}) for section 2",
                  target, ok);
    }
  }
}

// ---------------------------------------------------------------------------
// Internal console video mode scaling for the heavy mission renderer.
//
// The title's 3D mission rendering is GPU-bound at the default 854x480
// console mode on this machine (~27 ms/frame), so even with the 30 Hz
// simulation/render decoupling the present rate cannot exceed the render
// ceiling.  The game and its D3D runtime get the console video mode from
// XGetVideoMode / VdQueryVideoMode.  Return a smaller 16:9/4:3 mode for the
// high FPS cap / unlocked profiles (the presenter still scales the image to
// the window with the title's aspect ratio) while keeping full resolution for
// the 30 fps profile.  The selected profile is read at startup; changing the
// FPS cap live does not change the console video mode until restart.
// Opt out with mad3.scale_internal_resolution_for_fps = false to keep the full
// configured internal mode at every startup FPS cap.
// ---------------------------------------------------------------------------
namespace {

struct Mad3VideoModeOverride {
  bool initialized = false;
  bool active = false;
  double factor = 1.0;
  double cap = 0.0;
};

Mad3VideoModeOverride g_mad3_video_mode_override;

void Mad3InitVideoModeOverride() {
  if (g_mad3_video_mode_override.initialized) return;
  g_mad3_video_mode_override.initialized = true;
  const bool scale_for_fps =
      Mad3SettingText("mad3.scale_internal_resolution_for_fps") != "false";
  const std::string cap_text = Mad3SettingText("gpu.frame_limit");
  double cap = 30.0;
  char* end = nullptr;
  const double parsed = std::strtod(cap_text.c_str(), &end);
  if (end != cap_text.c_str()) cap = parsed;
  g_mad3_video_mode_override.cap = cap;
  REXLOG_INFO("MAD3 video: high-FPS internal resolution scaling {}",
              scale_for_fps ? "enabled" : "disabled");
  if (!scale_for_fps || (cap > 0.0 && cap <= 35.0)) {
    g_mad3_video_mode_override.active = false;
    g_mad3_video_mode_override.factor = 1.0;
  } else if (cap > 0.0 && cap <= 60.0) {
    g_mad3_video_mode_override.active = true;
    g_mad3_video_mode_override.factor = 0.75;  // 854x480 -> 640x360
  } else {
    g_mad3_video_mode_override.active = true;
    g_mad3_video_mode_override.factor = 0.5625;  // 854x480 -> 480x270
  }
}

void Mad3PatchGuestVideoMode(u32 guest_ptr) {
  Mad3InitVideoModeOverride();
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || guest_ptr == 0u) return;
  auto mv = memory->GetView();
  auto width = mv.TryLoad<u32>(guest_ptr + 0u);
  auto height = mv.TryLoad<u32>(guest_ptr + 4u);
  if (!width || !height || *width == 0u || *height == 0u) return;
  static u32 logged_w = 0, logged_h = 0;
  if (!g_mad3_video_mode_override.active) {
    if (logged_w == 0) {
      REXLOG_INFO("MAD3 video: full guest video mode {}x{} (frame_limit={:.1f})",
                  *width, *height, g_mad3_video_mode_override.cap);
      logged_w = *width;
      logged_h = *height;
    }
    return;
  }
  const double factor = g_mad3_video_mode_override.factor;
  u32 scaled_w = static_cast<u32>(static_cast<double>(*width) * factor);
  u32 scaled_h = static_cast<u32>(static_cast<double>(*height) * factor);
  scaled_w &= ~1u;  // keep dimensions even for host surface creation
  scaled_h &= ~1u;
  if (scaled_w < 160u) scaled_w = 160u;
  if (scaled_h < 90u) scaled_h = 90u;
  mv.TryStore<u32>(guest_ptr + 0u, scaled_w);
  mv.TryStore<u32>(guest_ptr + 4u, scaled_h);
  mv.TryStore<u32>(guest_ptr + 12u, (scaled_w * 3u >= scaled_h * 4u) ? 1u : 0u);
  mv.TryStore<u32>(guest_ptr + 16u, (scaled_w >= 1280u || scaled_h >= 720u) ? 1u : 0u);
  if (logged_w != scaled_w || logged_h != scaled_h) {
    REXLOG_INFO(
        "MAD3 video: guest video mode {}x{} -> {}x{} (frame_limit={:.1f}, restart "
        "needed after changing cap)",
        *width, *height, scaled_w, scaled_h, g_mad3_video_mode_override.cap);
    logged_w = scaled_w;
    logged_h = scaled_h;
  }
}

}  // namespace

#if REX_PLATFORM_WIN32
using Mad3HostImportFn = void (*)(PPCContext&, u8*);

static Mad3HostImportFn Mad3ResolveHostImport(const char* name) {
  HMODULE module = GetModuleHandleW(L"rexkernel.dll");
  if (!module) return nullptr;
  return reinterpret_cast<Mad3HostImportFn>(GetProcAddress(module, name));
}

extern "C" void __imp__VdQueryVideoMode(PPCContext& ctx, u8* base) {
  static Mad3HostImportFn original =
      Mad3ResolveHostImport("__imp__VdQueryVideoMode");
  if (original) original(ctx, base);
  Mad3PatchGuestVideoMode(ctx.r3.u32);
}

extern "C" void __imp__XGetVideoMode(PPCContext& ctx, u8* base) {
  static Mad3HostImportFn original = Mad3ResolveHostImport("__imp__XGetVideoMode");
  if (original) original(ctx, base);
  Mad3PatchGuestVideoMode(ctx.r3.u32);
}
#else
extern "C" void __imp__VdQueryVideoMode(PPCContext& ctx, u8* base) {
  auto* memory = REX_GUEST_MEMORY();
  if (memory) {
    const MemoryView mv = memory->GetView();
    if (auto* mode = mv.TryTranslateVirtual<rex::kernel::X_VIDEO_MODE*>(ctx.r3.u32)) {
      rex::kernel::xboxkrnl::VdQueryVideoMode(mode);
    }
  }
  Mad3PatchGuestVideoMode(ctx.r3.u32);
}

extern "C" void __imp__XGetVideoMode(PPCContext& ctx, u8* base) {
  auto* memory = REX_GUEST_MEMORY();
  if (memory) {
    const MemoryView mv = memory->GetView();
    if (auto* mode = mv.TryTranslateVirtual<rex::kernel::X_VIDEO_MODE*>(ctx.r3.u32)) {
      if (rex::ui::IUISystem* ui = REX_UI()) {
        rex::kernel::FillXVideoMode(ui->GetVideoMode(), *mode);
      }
    }
  }
  Mad3PatchGuestVideoMode(ctx.r3.u32);
}
#endif

