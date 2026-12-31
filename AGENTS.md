# AGENTS.md - Operational rules for future AI/developers

This file records hard constraints and practical workflow rules for working on this repository. Read it before modifying hooks or game data.

## Hard constraints

1. **Do not edit any `.map` file.** All `assets/Maps/*.map` files must remain exact original disc bytes. Previous attempts to patch BEB/other maps caused load hangs, black screens, or crashes.
2. **The GAM mission-skip patch must remain active** with SHA-256:
   `FF66E41712CD6DFF6711B0B645A1F4441B729EBD5CA9101688AD0F383D6EC2AC`
   All runtime feature changes should be made in recompiled-code host hooks (or runtime in-memory script patching), not by editing map files.
3. **Do not launch the game on the user's PC.** The user tests in-game. Assistants may inspect files/logs and processes read-only, build the executable, and rely on user testing/log evidence.
4. **Preserve all prior features** when changing code; see the feature checklist below.
5. **Do not commit or push without explicit user confirmation.** The repository is public; assets, logs, local configs, and credentials are excluded via `.gitignore`.

## Preserve these features

- Two-player co-op, keyboard support for both players, F6 options menu, launcher.
- Window title `"Madagascar 3: The Video Game Recompiled"`, original logo, PC text replacements, Press START -> Recompiled.
- P3/P4 slots removed; no OBS mode.
- ISO ownership guard (launcher + direct-launch guard).
- In-game achievements only: all Extras > Achievements rows visible (Awards TableQuery filter removed); Xbox/XGI achievement writes disabled (`sub_822C1188` returns 0), no achievement toasts, and the ReXGlue achievements overlay is unbound.
- Fixed real-time 30 Hz simulation independent of FPS cap; cap choices exactly 30, 60, 120, 240, unlocked; high-cap guest video mode scaling at startup (default on; opt-out toggle in F6/launcher or `scale_internal_resolution_for_fps = false` under `[mad3]` in `Madagascar3.toml`).
- Story mission skips for missions 5, 7, 9, 15, 20, 22, 29, 31, 35, 41, 43, 47, 48, including dialogue/subtitle relocation across all cities/languages.
- Story > Replay menu at runtime: completed main missions only; real descriptions in host overlay; in-game descriptions empty; launch in replay mode; return to hub after completion; pause-menu Restart still reloads mission.
- Minigames city-map menu: Poster Race, Escape, Supply Sprint(s), mail delivery/deliveries, Banana Dash per city; option label `Minigames`; BananaHavoc promotional flags forced active; launch in replay mode; return to hub.
- Two-section Publicity Stunt chain (ShowOff -> Publicity Stunt) for all cities.
- Character run speed 1.5x normally, 1.0x only during Publicity Stunt events and the four Escape missions.
- Pause/unpause must not make the HUD disappear.
- Circus kiosk city gating follows story progress; London Circus skip must not return.
- RTA/IGT timers: `MM:SS.mmm` under 1 hour, `H:MM:SS.mmm` at/past 1 hour; F7/Back+Start pause, F8/hold LT+RT reset; auto-reset on new story.
- F7/F8 are timer controls; the runtime achievements overlay is disabled and unbound (no default hotkey).
- Linux x86-64 AppImage build (`v1.0-linux` / `v1.0.1-linux` / `v1.0.2-linux`): no bundled game assets; `default.xex` SHA-256 ownership check from extracted assets or GDFX ISO scan; runtime PC text replacements (all 7 languages), runtime mission-skip progression sync in `gsProgression` slots 0/4, 64 MiB retrying movescale scanner, localized Minigames label via loc keys `0x0513`/`0x5a97`, F6/F7/F8 support, AppImage `AppRun` config seeding; max GLIBC 2.38.
- Linux bundle must ship fixed `libSDL3.so.0` (SDL 3.4.14) built with Linux HIDAPI enabled (hidraw via dynamically loaded libudev + dynamically loaded libusb) and Wayland/X11/ALSA/PulseAudio/PipeWire/Vulkan backends preserved, SONAME `libSDL3.so.0`, same exported symbols, max GLIBC 2.38. Do not replace it with ReXGlue SDK 0.16.1's `libSDL3.so.0` (built without libudev/libusb; breaks Steam Controller/hidraw controllers — issue #1). Use `tools/linux/build_sdl3.sh` in an Ubuntu 24.04-compatible environment (not glibc 2.43 toolchains) and package/verify with `tools/linux/package_appimage.sh` (staged + final AppDir checks for HIDAPI/backends, no game assets, GLIBC 2.38 ceiling, pinned appimagetool 1.9.1).
- Release history: `v1.0.2-windows` (`mad3recomp-windows-x64.zip` + checksum file) and `v1.0.2-linux` (`mad3recomp-x86_64.AppImage` + `README_LINUX.txt` + checksum file): Linux SDL3 HIDAPI fix plus QHD/1800p/4K presets and high-FPS scaling opt-out on both platforms; `v1.0.1-windows` (`mad3recomp-windows-x64.zip`) and `v1.0.1-linux` (both superseded); original 1.0 at `v1.0-windows` / `v1.0-linux`. No game assets are ever included in releases.
- Trapeze/minigame performance: fixed 30 Hz catch-up is capped by a wall-clock budget (unrun ticks dropped instead of spiraling); script VM hooks on `sub_821E2308`/`sub_821F2410`/`sub_821D6ED8`/`sub_821E1228`/`sub_8225D740` must stay O(1) or map-gated in gameplay (BEB-only UI patching) so hot script loops are not slowed down.

## Build workflow

Reference build environment: ReXGlue SDK 0.16.1, Clang 23.1.7, CMake 4.1.2, Ninja, Windows SDK 10.0.26100.

From `mad3/`:

```powershell
cmake --preset win-amd64
cmake --build --preset win-amd64-release -- -j 6
```

The executable is produced at `mad3/out/build/win-amd64/Release/Madagascar3.exe`. Copy it to the runtime folder `Madagascar 3 - PC/Madagascar3.exe` after a successful build (verify SHA-256 matches). Copy the launcher too if it changed.

The build requires local extracted assets at `mad3/assets/` (at minimum `assets/default.xex` for the ReXGlue codegen target) even though `mad3/generated/default` is checked in. These assets are intentionally not in Git.

## Where the code lives

- `mad3/src/Madagascar3_hooks.cpp` - all runtime hooks and behavior changes (main file to edit).
- `mad3/src/main.cpp` - runtime startup, disc guard, VSync forcing, timer resolution, unbinding the runtime achievements overlay, Linux ISO/assets guard and config path handling.
- `mad3/src/input_router.cpp` - XAM input routing, P1/P2 controller/keyboard assignments, `input.ini`.
- `mad3/src/recompiled_overlay.cpp` - in-game F6 ImGui options menu.
- `mad3/src/hud_overlay.cpp` - FPS/RTA/IGT overlay rendering, formatting, loading-screen detection.
- `mad3/launcher/launcher.cpp` - Win32 launcher, ISO verification, options UI.
- `mad3/src/dialogue_data.h`, `mission_desc_data.h` - generated localized subtitle/objective tables compiled into the exe.
- `mad3/src/loc_text_data.h` - generated localized PC/Recompiled text replacements applied at runtime on Linux ISO/assets.
- `CHANGELOG.md` - release history (official 1.0 Windows and Linux releases).
- `mad3/tools/` - offline helpers for LOC/logo/badge patching.

See `docs/DEVELOPMENT.md` for hook addresses, state machines, mission/map indices, and implementation notes.

## Debugging and testing

- User-facing runtime logs: `Madagascar 3 - PC/logs/Madagascar3.log` (or the runtime folder's `logs/`).
- Ask the user to reproduce in-game and share the latest log when a runtime fix needs validation.
- Log prefixes are listed in `README.md`; add concise `REXLOG_INFO("MAD3 ...")` messages for new behavior so future logs are diagnosable.
- Build verification: run the build script/command, confirm the executable hash matches after copying to the runtime folder, and confirm the GAM hash is still `FF66E417...`.
- Do not modify user saves or generated runtime configs in the repo; they are untracked.

## Known pitfalls

- `gpu.vsync=false` is forced in `main.cpp`/launcher; otherwise guest vblank limits high FPS caps. `timeBeginPeriod(1)` is enabled for accurate pacing.
- Fixed 30 Hz uses engine delta units `20` per tick (`kMad3SimDeltaUnits`). Duplicate presents use `kMad3SwapIndexAddr = 0x824CF27C`.
- `sub_822BA590` is a pause/transition sub-loop; its update call-site LRs are included in the pacing arrays.
- Runtime script objects are loaded into guest memory and may move on map reload; cached function/object addresses must be validated or re-resolved in the BEB/hub map.
- Replay launch requires capturing `MAP_ReplayActive`'s runtime variable object in `sub_821E2308`; mission completion is detected via `MAP_Mission_AdvanceID` in `sub_821E8858`.
- Skipped-mission dialogue relocation must stay disabled while `MAP_ReplayActive` is true; replaying a skipped mission should play its original dialogue.
- Replay menu grid has only six cells; curated lists are sized <=6 per city.
- The Minigames menu replaces the city-map Banana Dash tile and includes Banana Dash as an entry so it remains playable.
- Do not reintroduce London Circus skipping or old map-file patch experiments.
