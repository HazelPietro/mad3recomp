# Changelog

## 1.0.2 - 2027-01-01

Windows x64 and Linux x86-64 AppImage release: Linux controller detection fix
(GitHub issue #1) plus 16:9 QHD/1800p/4K presets and the high-FPS scaling
opt-out (contributed in PR #2).

### Fixed

- Rebuilt the AppImage's bundled `libSDL3.so.0` from SDL 3.4.14 with Linux HIDAPI enabled. The ReXGlue SDK 0.16.1 Linux SDL3 was compiled without libudev/libusb development headers, so SDL's hidraw and libusb HIDAPI backends were compiled out and controllers such as the Steam Controller were not visible inside the AppImage.
- The fixed SDL3 includes the Linux HIDAPI hidraw backend through dynamically loaded libudev (`libudev.so.1`) and the dynamically loaded libusb backend (`libusb-1.0.so.0`), while preserving the Wayland, X11, ALSA, PulseAudio, PipeWire and Vulkan backends, SONAME `libSDL3.so.0`, all 1272 exported SDL symbols, and a maximum GLIBC dependency of 2.38.

### Added

- 16:9 display presets in both the Windows launcher and the in-game F6 menu: 2560x1440 (QHD), 3200x1800 (1800p) and 3840x2160 (4K UHD) for both window and internal render resolution (render presets stop at 4K UHD; ReXGlue accepts up to 4095 px per axis). F6 lays out the seven window-size buttons in rows of four so the larger list stays usable.
- New `mad3.scale_internal_resolution_for_fps` setting (bool, default `true`, requires restart), with checkboxes in the F6 menu (Graphics and shaders) and Windows launcher (Resolution and display). Turning it off keeps the full selected render mode at 60/120/240/Unlocked FPS caps instead of applying the startup high-FPS video-mode scaling (60 -> 75%, 120/240/Unlocked -> 56.25%); the startup log now reports `MAD3 video: high-FPS internal resolution scaling enabled/disabled`. Turning it on preserves the previous behavior.
- Reproducible Linux AppImage packaging tooling:
  - `tools/linux/build_sdl3.sh` downloads/verifies the pinned SDL 3.4.14 source tarball, builds it with Linux HIDAPI (`SDL_LIBUDEV`, `SDL_HIDAPI_JOYSTICK`, `SDL_HIDAPI_LIBUSB`/`SDL_HIDAPI_LIBUSB_SHARED`) and verifies the required backends, SONAME and GLIBC <= 2.38.
  - `tools/linux/package_appimage.sh` stages the AppDir (executable, ReXGlue `.so`s, fixed SDL3, Tracy, libstdc++/libgcc/`libvulkan.so.1`, configs, docs/licenses), auto-builds the fixed SDL3 if needed, obtains pinned `appimagetool` 1.9.1 (SHA-256 verified), builds `mad3recomp-x86_64.AppImage`, and verifies both the staged AppDir and the final extracted AppImage for required files, absence of game assets, SDL3 HIDAPI/backends and the GLIBC 2.38 ceiling.
  - `tools/linux/appimage/` contains the `AppRun`, desktop entry, icon, default configs and `README_LINUX.txt` template.
- `docs/BUILDING.md` documents the full Linux executable build and AppImage packaging workflow.

### Verified

- Fixed SDL3: SONAME `libSDL3.so.0`, 1272 exported symbols matching the SDK SDL3, max `GLIBC_2.38`, hidraw/libudev and libusb strings present, Wayland/X11/ALSA/PulseAudio/PipeWire/Vulkan backend strings present; probe run confirmed SDL 3.4.14, the Vulkan GPU driver, `SDL_hid_init()` success and dynamic loading of `libudev.so.1`.
- Repackaged AppImage: final extracted tree passes all packaging checks with max `GLIBC_2.38`, no game assets, and the fixed SDL3 matching `libSDL3.so.0`; `libudev.so.1` is loaded dynamically during `SDL_hid_init()`.
- Windows x64 (`Madagascar3.exe`, `Madagascar3Launcher.exe`) and Linux x86-64 (`Madagascar3`, max GLIBC 2.38) builds compile and link with PR #2 included; the 4K presets and high-FPS scaling opt-out were validated in-game by unix-supremacist.

## 1.0.1 - 2026-12-31

Windows x64 and Linux x86-64 AppImage performance fix release.

### Fixed

- Eliminated lag/slowdown during the Pisa and New York trapeze circus acts. The trapeze act's script callback runs through our script VM hooks on every variable read/write, condition, binary operator and switch. Those hooks were performing expensive guest-memory safety checks and name scans on every instruction (the PubStunt `MAP_ReplayActive` probe resolved objects/names on every `1.0` assignment, the `gsPromotionalUnlocks` cache re-read the variable name on every read, and hub-only BEB UI patches ran in every gameplay map), inflating a normal tick to ~90 ms in New York and slowing simulation to ~10 updates/s.
- Script hooks are now O(1) or gated to their relevant maps: cached `MAP_ReplayActive` handle comparison for PubStunt launch detection, hash-id-only validation for the `gsPromotionalUnlocks` cache, and BEB/end-cinematic-map gating for the UI expression and city-option switch patches. All existing behavior is unchanged.
- Added a per-frame wall-clock budget to the fixed 30 Hz simulation catch-up so an expensive tick can no longer lock the loop into the maximum 8 catch-up ticks per frame (the previous failure mode dropped trapeze to 2–5 fps with 300–500 ms frames). Unrun catch-up ticks are dropped instead, and logged as `dropped ticks` in `MAD3 sim[...]`.

### Verified

- New York and Pisa trapeze acts hold ~30 updates/s with normal frame rates (New York ~43–49 fps instead of slowed gameplay); the 30 Hz simulation pacing, FPS caps, HUD/timers and all 1.0 features remain intact.

## 1.0 - 2026-12-31

First official public release for Windows x64 and Linux x86-64 AppImage.

### Windows x64 (`v1.0-windows`)

- Native Windows recompilation with the Win32 launcher, ISO ownership verification (exact `default.xex` SHA-256 `38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0`), direct-launch guard, and in-game F6 options menu.
- Two-player local co-op with two controllers, two keyboard layouts, or mixed assignments.
- Fixed 30 Hz simulation independent of rendered FPS; FPS caps 30/60/120/240/Unlocked; high-FPS guest video-mode scaling; render-once-per-tick presentation.
- Speedrun HUD: FPS counter, RTA timer, IGT timer (`MM:SS.mmm` / `H:MM:SS.mmm`), F7/Back+Start pause, F8/hold LT+RT reset, auto-reset on new story.
- PC text replacements (Xbox 360/console -> PC and Press START -> Recompiled) in all seven languages; original logo.
- 13 story mission skips (missions 5, 7, 9, 15, 20, 22, 29, 31, 35, 41, 43, 47, 48) with end-mission dialogue/subtitle relocation across all cities/languages; original `.map` files remain exact disc bytes and the GAM mission-skip patch retains hash `FF66E41712CD6DFF6711B0B645A1F4441B729EBD5CA9101688AD0F383D6EC2AC`.
- Runtime Story > Replay menu (completed story missions only, real localized descriptions in the host overlay, replay mode, return to hub), Minigames city-map menu (Poster Race, Escape, Supply Sprint(s), mail deliveries, Banana Dash; Banana Dash promotional flags forced active), two-section Publicity Stunt chains for all cities.
- Character run speed 1.5x normally and 1.0x during Publicity Stunt events and the four Escape missions.
- Pause/unpause HUD reliability fix.
- Minigames city-map option label is localized in all seven languages using language-independent `.loc` keys (`0x0513` City Options / `0x5a97` Banana Dash), not English text matching.

### Linux x86-64 AppImage (`v1.0-linux`)

- Native Linux build from the same host sources, packaged as an AppImage with ReXGlue `.so` libraries, SDL3, Tracy, libstdc++/libgcc and `libvulkan.so.1`; maximum GLIBC dependency 2.38.
- No game assets bundled. `AppRun` seeds `~/.config/Madagascar3/{Madagascar3.toml,input.ini,launcher.ini}` (HUD timers enabled), sets `LD_LIBRARY_PATH`, auto-detects a single `.iso` next to the AppImage, or accepts an explicit ISO/extracted-assets path / `--game_data_root`.
- ISO/disc ownership guard verifies `default.xex` SHA-256 from extracted assets or by scanning the GDFX ISO for the XEX2 prefix.
- Runtime parity on an unmodified ISO: all seven languages' PC text replacements (`src/loc_text_data.h` + loaded `gcStringTable` patching), story mission-skip progression with `gsProgression` sync (`CurrentMissionID` and `HighestMission`), retrying 64 MiB movescale scanner, Story > Replay, Minigames menu + localized label, Publicity Stunt chains, pause HUD fix and F6/F7/F8 controls.
- Validated in-game on Linux (Italian run): runtime text replacements applied (`Salvataggio...`, `Premi START`, autosave text), movescale registered 9 Float literals at x1.50 on attempt 1, Minigames label patched with key `5a97000a`, pause HUD suppression worked, and no Xbox achievement unlock/toast/save activity occurred.

### Achievements

- In-game Extras > Achievements list keeps all rows visible (Awards TableQuery row filter removed).
- Xbox/XGI achievements are disabled in both builds: `sub_822C1188` (`XGIUserWriteAchievements` wrapper) returns 0 without sending the XGI request, so there are no Xbox achievement unlocks, unlock toasts, or `user/achievements` writes.
- The ReXGlue achievements overlay is unbound in `main.cpp` (title and runtime layers); the Windows launcher writes an empty `ui.bind.achievements` value; achievement metadata/icons were removed from the build.
