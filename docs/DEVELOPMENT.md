# Development and architecture notes

This document describes how the recompilation host hooks work, the important game data structures/IDs, and the pitfalls discovered while implementing the features.

## 1. Project architecture

The project is a ReXGlue 0.16.1 recompilation project:

- **Generated guest code**: `mad3/generated/default/` - 16,336 PowerPC functions in 72 generated C++ translation units plus headers, init/register files, and build metadata.
- **Host runtime additions** (linked into `Madagascar3.exe`):
  - `src/main.cpp` - title startup, direct-launch disc ownership guard, `gpu.vsync=false` forcing, `timeBeginPeriod(1)`, and unbinding the runtime achievements overlay.
  - `src/Madagascar3_hooks.cpp` - the vast majority of behavior changes; hooks recompiled guest functions and script VM functions with `REX_HOOK_RAW` / `REX_EXTERN`, and patches runtime script objects in guest memory when maps load.
  - `src/input_router.cpp` - custom XAM input routing for two player slots, two keyboard layouts, controller assignments, `input.ini`, and trigger/stick handling.
  - `src/recompiled_overlay.cpp` - in-game F6 ImGui dialog: player/control assignments, resolution/display, graphics/shaders, FPS cap, HUD toggles.
  - `src/hud_overlay.cpp` - non-blocking top-left/top-right overlay: FPS counter, RTA timer, IGT timer, loading-screen sampling, formatter (`MM:SS.mmm` below 1 hour, `H:MM:SS.mmm` at/past 1 hour).
  - `src/dialogue_data.h` - compiled-in localized subtitle text and audio/timeline lookup tables for skipped-mission dialogue relocation (all seven languages).
  - `src/mission_desc_data.h` - compiled-in localized objective descriptions for the replay/minigames description overlay.
  - `launcher/launcher.cpp` - Win32 launcher: ISO scan/hash verification, cached `launcher.ini`, F6-equivalent settings, HUD toggles, FPS cap, Play.
- **Tools** (`mad3/tools/`): offline scripts used during development:
  - `patch_loc_text.py` - exact-size UTF-16 replacements in `.loc` archives (`Xbox 360`/`console` -> `PC`, `Press START` -> `Recompiled`).
  - `patch_logo.py`, `make_badge.ps1`, `dxt5.py` - logo/badge texture experiments (original logo is used in the shipped build).
  - `vicious.py` - Vicious archive/LZF helper used by the offline tools.

Runtime config formats:

- `Madagascar3.toml` - ReXGlue settings (`[gpu]`, `[hid]`, `[ui]`, `gpu.frame_limit`, etc.); `ui.bind.achievements` is forced empty at runtime.
- `input.ini` - P1/P2 source assignments; P3/P4 remain `auto` for compatibility.
- `launcher.ini` - cached ISO path/size/mtime/xex offset and HUD toggles (`fps_counter`, `rta_timer`, `igt_timer`). Contains a local file path; excluded from Git.

## 2. Hard invariants and why

- **No `.map` edits**: earlier experiments patched BEB/map script metadata (replay grid expansion, cutscene handlers, replay callback) and all caused BEB/map load hangs, black screens, or crashes (e.g., `sub_820A1810`, CE5E load failure). All map files were restored to exact original disc bytes. Feature work must use runtime hooks/in-memory script patching.
- **GAM mission-skip hash**: `assets/Games/0000000100000001.gam` must stay at
  `FF66E41712CD6DFF6711B0B645A1F4441B729EBD5CA9101688AD0F383D6EC2AC`.
  The patch touches only the 58-byte unused Wii column `MapIndex_Wii` (raw offset `0x1172204`) and the `MAP_Mission_AdvanceID` script function in place.
- **No game assets in Git**: `mad3/assets/`, `Madagascar 3 - PC/assets/`, runtime binaries/DLLs, logs, saves, and local config are ignored.
- **The assistant must not launch the game**: user tests interactively; use builds, hashes, static analysis, and user-supplied logs.

## 3. Mission/map data model

### Missions table

The GAM `Missions` table has 58 rows (row index = mission ID). Relevant columns (1-based field numbers from the offline schema dump):

- `CityIndex` (field 1): 0 TrainingCamp, 1 Rome, 2 Pisa, 3 Paris, 4 London, 5 NYC/Circus
- `MapIndex` (field 2): GAM map list index used by `GAME_LoadMap`
- `RegionIndex` (field 3)
- `MissionType` (field 6): observed values relevant here:
  - `4` Poster Race
  - `8` Escape
  - `9` Supply Sprint
  - `10` Special Delivery (mail/invitations)
  - `12` Banana Dash
  - `2` Publicity Stunt, `3` Circus kiosk/act, `5` ShowOff, `11` Free Roam, `6` Countryside, `0` main mission/other
- `MapIndex_Wii` (field 15, raw `0x1172204`, 58 bytes): repurposed by the GAM patch to hold skip-jump counts.
- Objective-slot columns are mirrored in `kObjectiveSlotA/B` arrays in `Madagascar3_hooks.cpp` and are zeroed when launching a replay to reset objective progress.

Important map indices observed in gameplay logs:

- `0` = BEB main hub/menu map
- Rome city maps: map index `4` (e.g., F972? map index mapping follows GAM map table offset `0x3044`); Rome ShowOff `63` / PubStunt `25`
- Pisa ShowOff `64` / PubStunt `26`; Paris ShowOff `65` / PubStunt `27`; London ShowOff `66` / PubStunt `28`
- Paris Cowboy Statue / Supply R2 map `12` (`FB2D`)
- London Green Paint / ShowOff target map `13` (`1534#2`)
- Paris Escape map index `60` (`9DFC4B53EBF3F2E9`)
- London Escape map index `61` (`1D25`)
- Mission row 3/18/34/46 are the four Escape missions (Rome/Pisa/Paris/London), on map indices 58-61.

### Skipped story missions (GAM patch)

The GAM patch skips these 13 side-event rows during normal story progression:

| City | Skipped mission IDs |
|---|---|
| Rome | 5 (Poster Race), 7 (Supply Sprint), 9 (Supply Sprint R2) |
| Pisa | 15 (Supply Sprint), 20 (Poster Race), 22 (Supply Sprint R2) |
| Paris | 29 (Poster Race), 31 (Supply Sprint), 35 (Supply Sprint R2) |
| London | 41 (Special Delivery), 43 (Supply Sprint), 47 (Extra Special Delivery), 48 (Supply Sprint R2) |

The rows are not deleted and retain their original mission types/replayable flags. The patch advances `CurrentMission`/`CurrentMissionID` by the jump count only when `MAP_ReplayActive` is false. That guard is what keeps replay/minigame completions from advancing story progress.

### Replay and Minigames lists

`CityReplayMissions` (Story > Replay, completed-only filter) and `CityMinigameMissions` (Minigames, unconditional per unlocked city) in `Madagascar3_hooks.cpp`:

| City | Replay list | Minigames list |
|---|---|---|
| Rome | `0,1,2,4,6,8` | `3,5,7,9,54` |
| Pisa | `14,16,17,19,21` | `15,18,20,22,55` |
| Paris | `27,28,30,32,33` | `29,31,34,35,56` |
| London | `40,42,44,45` | `41,43,46,47,48,57` |

Both fit the original Replay dialog's six live cell widgets. Row 54-57 are Banana Dash per city.

## 4. Runtime hook map (`Madagascar3_hooks.cpp`)

### 4.1 Fixed 30 Hz simulation and rendering

Constants:

- `kMad3SimHz = 30.0`, `kMad3SimPeriod = 1/30 s`
- `kMad3SimDeltaUnits = 20` (engine delta units; original 30 fps delta)
- `kMad3SimEarlyTolerance = 0.002` s
- `kMad3StallSeconds = 0.5` - stalls reset accumulator and run 1 tick
- `kMad3MaxCatchUpTicks = 8`

Frame loops with accumulated fixed-step update calls:

- Main gameplay/menu loop `sub_82165DA8`: update calls at call-site LRs `0x822B9520`, `0x822B952C`, `0x822B9548`, `0x822B955C` (`sub_82165DA8`, `sub_8228B4F0`, `sub_822B6BA8`, `sub_822B5B28`). The original per-frame calls at those sites are suppressed.
- Loading-screen loop `sub_822B71B8` plus `sub_8221D500`, with child update results cached for `sub_821BC028`/`sub_822B9818`.
- Title/movie/pause loops `sub_822BA4D8` + `sub_822B8408` + `sub_822BA908`; call-site LR arrays include `sub_822BAB30`, `sub_822BA978`, and the pause/transition `sub_822BA590` sub-loop (`0x822BA7B8/7C4/7CC`).
- Render/present decoupling:
  - `sub_8213A168` main render routine renders only when the simulation produced a new tick or force-real frame; otherwise it duplicates the last swap via `sub_82109898` with `kMad3SwapIndexAddr = 0x824CF27C`.
  - Gameplay/loading render `sub_8226E3B0`, title/mission `sub_8226BFC0`/`sub_8226C1F8` apply the same render-once-per-tick + duplicate-present strategy.
- Present pacing `sub_82109898`: respects `gpu.frame_limit`; guest VSync is disabled in `main.cpp` and launcher.
- Pause state: `ReadIsGamePausedState` reads the `IsGamePaused` external variable; pause transitions force real rendered frames and limit catch-up ticks. `sub_821E8858` suppresses `UI_ShowHideHUDs(0)` hide requests while paused so the HUD does not stay hidden after unpause (pause dialog's normal `UIHidden` handling still runs).

### 4.2 Video mode and FPS cap

- `Mad3PatchGuestVideoMode` hooks `VdQueryVideoMode`/`XGetVideoMode` imports and scales the guest console video mode at startup for high caps:
  - cap <=35 -> full mode
  - cap <=60 -> factor 0.75
  - cap >60 / unlocked -> factor 0.5625
- `mad3.scale_internal_resolution_for_fps` (bool, default `true`, requires restart) is registered from `main.cpp` (`Mad3Settings`, scope `mad3`); setting it to `false` skips the cap-based scaling and keeps the full configured video mode at every cap. Both the F6 menu and Windows launcher expose the checkbox.
- 16:9 QHD (2560x1440), 1800p (3200x1800) and 4K UHD (3840x2160) window/render presets are defined in `kWindowSizes`/`kRenderResolutions` in both the launcher and `recompiled_overlay.cpp`; the F6 window-size buttons wrap 4 per row. PR #2's presets and high-FPS scaling opt-out were validated in-game by unix-supremacist (2027-01-01).
- `main.cpp` forces `gpu.vsync=false` and calls `timeBeginPeriod(1)`. Cap choices are 30/60/120/240/Unlocked (`gpu.frame_limit`, 0 = unlocked).

### 4.3 Story gating and city availability

- `sub_821D6ED8` (If/condition eval) patches the BEB Story menu Rome-finished guard literal `0.0 -> -1.0` at runtime (same behavior as bypassing `gsCity_Finished[Rome] == 0`).
- `sub_821E1228` (binary-op eval) patches the Story city-pip gate literal `1.0 -> 0.0` so every city up to and including `CurrentCityIndex` is selectable while later cities remain locked.
- Circus menu: `PatchCircusUnlockOverride` neutralizes the built-in override (`== 1` literal changed to `-1`); the `sub_821F2410` game-state getter hook reports `gsCity_Finished` city 1 unlocked and later cities unlocked based on previous city completion.
- `sub_821F2410` also forces `gsPromotionalUnlocks[6..9]` (`BananaHavoc_Rome/Pisa/Paris/London`) to `1.0` so the Minigames tile is visible without a promotional/cheat code.

### 4.4 Replay/Minigames dialog and launch

The real in-game Story > Replay dialog (`DG_Story_Replay`) is reused at runtime:

- `sub_8220918` hook detects the dialog's grid ForEach by field tag `kReplayForEachGridTag = 0x7A9F0006`, captures the 6 widget nodes, parent widget, property setter (`sub_822A4588`), visibility setter (`sub_822A4FA8`), and first mission ID -> city.
- `ApplyReplayList` repopulates the six cells with either `CityReplayMissions` (filtered to mission ID `< CurrentMissionID`) or `CityMinigameMissions` (all listed rows unconditionally).
- Top-left `Stats` score panel is hidden by traversing the widget tree (`sub_821E87C0` captures nodes during the ForEach; `sub_8221F750` keeps Stats hidden).
- Helper description override: finds `gcStringTable` (vtable `0x8200C3F0`) containing the replay helper texts, clears the in-game text pointer to an empty guest buffer, and shows the localized objective description via the host overlay (`mission_desc_data.h`). Text table pointers are restored before string-table destruction (`sub_821BDE40`) to avoid freeing our guest buffers.
- Launch: script sets `MAP_ReplayActive = 1` then `CurrentMission = DisplayedMissionID`. `sub_821E2308` (external variable setter) captures the `MAP_ReplayActive` variable object, resets objective slots via `ResetMissionObjectiveSlots` (`gsMissionItems` bank), sets `g_replay_return_state = 1`, and closes replay-menu overrides on launch.
- Completion / return to hub: `sub_821E8858` script-call hook watches `MAP_Mission_AdvanceID` while `g_replay_return_state == 2`; marks `g_replay_mission_completed`. The next `GAME_LoadMap` call with a replay-completed mission is redirected to map index `0`/region `0` (BEB hub); `MAP_ReplayActive` is cleared via `WriteExternalFloat`; `g_replay_return_state` returns to 0. Pause-menu Restart while a replay is active is still allowed to reload the mission.
- Real replay-dialog path in `sub_821E2308` must capture `MAP_ReplayActive` from the dialog's variable assignment; otherwise `IsReplayActive` stays false.

#### Minigames city-map option

- The Story city-map `CityOptions` has four entries: Replay, Free Roam, Publicity Stunt, Banana Dash. `DG_MM_Story OnSelect` dispatches them via a `gcDoSwitch` (`sub_8225D740`) with four cases; case 3 calls `Mission_LaunchBananaHavoc`.
- `PrepareCityOptionsSwitch` detects that exact switch at runtime (4 cases with float constants `0..3`, case-3 body calling `Mission_LaunchBananaHavoc`), patches the case-3 body pointer to the case-0 body (which opens `DG_Story_Replay`), and logs once. `sub_82233E38` (case match helper) hook sets `g_minigames_mode_requested` true when case 3 matches and false for case 0.
- `PatchMinigameMenuText` scans loaded `gcStringTable` objects for the `DG_MM_Story` table identified by the language-independent `.loc` key hashes `0x0513` (`City Options`) and `0x5a97` (`Banana Dash`; e.g. Italian `Opzioni della citt?` / `Banane`), with the English text as fallback. It replaces the city-option entry text pointer with an allocated guest-wide `"Minigames"` UTF-16 buffer and restores the original pointer in the `sub_821BDE40` string-table destructor hook. Triggered on `UI_DG_MM_Story_SetPipsPos` / `UI_DG_MM_Story_GetSelectedPipId` script calls while in BEB.
- Minigame rows launch through the same replay dialog path, so they stay in replay mode, do not advance story, and return to hub.

### 4.5 Publicity Stunt two-section chain

`g_pubstunt_stage` state machine: 0 idle, 1 section-1 map active, 2 section-1 finished, 3 section-2 map active.

`PubStuntMissionInfo` maps the Publicity Stunt mission rows:

| PubStunt row (target) | Section-1 ShowOff row | Previous map | Target map | City |
|---|---|---|---|---|
| 11 Rome | 10 | 63 | 25 | 1 |
| 24 Pisa | 23 | 64 | 26 | 2 |
| 37 Paris | 36 | 65 | 27 | 3 |
| 50 London | 49 | 66 | 28 | 4 |

`sub_821E2308` detects the city-map PubStunt launch (`MAP_ReplayActive` write and `CurrentMission` value), rewrites `CurrentMission` to the ShowOff row, and stores target info. When section 1 calls `MAP_Mission_AdvanceID`, the hook sets `CurrentMission` to the PubStunt row so section 2 launches; `GAME_LoadMap` handling tracks map transitions and redirects section-2 completion to the hub.

### 4.6 Skipped-mission end dialogue/subtitle relocation

This is disabled while `MAP_ReplayActive` is true (replaying a skipped mission should play its own original dialogue).

Two mechanisms:

1. **Same-map transitions** (`15/20/22`, `29/31`, `43`): P and X are cases of the same map's END switch. `PrepareEndSwitch` in the `sub_8225D740` hook identifies the END switch (via `gcValMapLoading` expression `0x8200C7FC`, case event timelines, or current map index) and temporarily swaps the P case body with the engine's X case body while executing the switch, then restores it. X's original cinematic/audio/subtitles/UI callback play unchanged.
2. **Cross-map transitions** (`5/7/9`, `35`, `41/47/48`): P's cinematic runs, but:
   - `sub_82172E90` (VoiceOver stream open) replaces P's VO filename at object+264 with the mapped X VO filename (or a short dummy VO for extra P slots).
   - `gcStringTable` entries containing P's localized subtitle text are patched (`PatchLoadedSubtitleEntries`, restored before table destruction in `sub_821BDE40`) to X's text for the active language.
   - `gcDoPlayCinematic` resolved-object hooks (`sub_82288130`, `sub_822881A0`) and `sub_8225D740` patch timeline event timestamps (`PatchTimelineEvents`) so VO/callback timings align with the target briefing.
   - `skip35` is cross-map from Paris Escape map index `60` (`9DFC4B53EBF3F2E9`, Dubois_Paris) to mission 36 ShowOff briefing; it is NOT a map-12 swap. Finishing Paris Cowboy Statue (32) still plays the original Paris Jail Break briefing.
   - `skip47/48` (`1D25#0 -> 1534#2`) timeline matcher ignores non-`gcCinematicEvent` entries because London Escape has a malformed `"Missing VO File"` placeholder, matching expected VO/callback timestamps explicitly.

All localized text/audio mapping data is generated offline into `src/dialogue_data.h` from original `.loc` files (no `.loc` edits are made at runtime for this feature).

### 4.7 Character movement speed

`INPUT_MoveSpeed` script function objects are found by name during `sub_821E8858`. `PatchMovescaleRuntimeLiterals` scans the runtime script object graph for `Float(1.0)` literal nodes (vtable `0x8200C830`) reached through property-10 nodes and updates their values when maps load:

- Normal gameplay/hub/menus: `1.5f`
- Publicity Stunt events (ShowOff + stunt maps, all cities) and the four Escape missions (mission IDs 3, 18, 34, 46): `1.0f`
- The map-load hook `ApplyPlayerSpeedForMapLoad` chooses the multiplier based on the mission/map state; no map/GAM/LOC file is modified.

### 4.8 In-game achievements (Xbox achievements disabled)

- The in-game Extras > Achievements list is driven by the GAM `Awards` table and game-state awards. The runtime Awards TableQuery row filter was removed (previously dropped rows `1-4, 12-16, 36` and hooked `sub_822798F0`), so all Extras > Achievements rows are listed.
- Xbox/XGI achievements are disabled: `sub_822C1188` is hooked to return 0 immediately instead of sending the `XGIUserWriteAchievements` request (app 0xFB, msg 0x000B0008). There are no Xbox achievement unlocks, notifications/toasts, or `user/achievements` unlock-file writes; the game's own `gsAwards`/`AwardsMgr` state and progression remain untouched.
- `main.cpp` sets `ui.bind.achievements` to the empty (unbound) chord in both title and runtime layers, so the ReXGlue achievements overlay cannot be opened (F7/F8 stay free for the HUD timer controls). No achievement metadata/icons are embedded (the `mad3/metadata/` directory was removed).

### 4.9 Other UI/input features

- **Address lookup / unsafe pointers**: `IsSafeGuestReadable` uses `VirtualQuery` because some unmapped guest ranges pass `TranslateVirtual` but fault. Registry-based lookups (`0x8249B800` handle table) resolve external variables/functions by object name with `GuestNameEqualsSimple`.
- **External variable helpers**: `FindExternalVarObject` scans the handle registry for names like `MAP_ReplayActive`, `CurrentMission`, `GameMode`, `Setup_CityIndex`, `IsGamePaused`; scalar values live at var+88 (`f32`).
- **P1/P2 input**: `input_router.cpp` reads `input.ini` (`p1`/`p2` assignments: auto, keyboard1, keyboard2, controller1..4, none), routes XAM input to guest slots 0/1, and provides two fixed keyboard layouts. P3/P4 remain `auto`.
- **HUD timers**: `hud_overlay.cpp` draws via `ImGui` (non-blocking), samples loading state from guest global `0x82814EAC` (class id 399 `LoadingScreens` `.ls` asset), and formats timers as described above. `main.cpp`/hooks call `RequestHudTimerReset` on `GAME_ResetExternalsForNewStory`.
- **PC text replacements**: applied offline to 18 `.loc` archives for the Windows release assets (exact-size UTF-16 replacements with padding), including all seven languages for autosave/platform labels and Press START; original main-menu logo texture restored. For unmodified disc data (Linux ISO/direct boot), `PatchLocalizedStringTables` applies the same replacements at runtime via `src/loc_text_data.h` to loaded `gcStringTable` entries and restores the original pointers before table destruction (`sub_821BDE40`).

### 4.10 Linux/AppImage port and runtime asset fallbacks

- `src/main.cpp` and `src/Madagascar3_hooks.cpp` are cross-platform (`REX_PLATFORM_WIN32` guards Windows-only APIs). Linux uses `Mad3TickCount64` (`steady_clock`), POSIX `IsSafeGuestReadable` via `TryTranslateVirtual`, Linux video-mode wrappers (`VdQueryVideoMode`/`XGetVideoMode` through xboxkrnl), and F7/F8 HUD keys through `REX_INPUT()`.
- Linux disc guard (`VerifyLinuxGameRoot`): accepts extracted assets containing `default.xex` matching SHA-256 `38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0`, or scans a GDFX ISO for the 64-byte XEX2 prefix and verifies the extracted `default.xex` hash; no game assets are bundled in the AppImage.
- `CreateGameSource` logs `MAD3 skip: runtime mission-skip progression ...` and sets `Mad3SetRuntimeMissionSkipEnabled(true)` when the loaded GAM is not the pre-patched `FF66E417...` file. The `MAP_Mission_AdvanceID` call hook then adds the skip jump to `CurrentMission` before the original increment and, after the call returns, writes `gsProgression` bank slot 0 (`CurrentMissionID`) to the new mission and raises slot 4 (`HighestMission`) when needed; this matches the patched GAM script without editing the ISO/GAM.
- `Mad3SetRuntimeLocPatchEnabled(true)` on Linux enables `PatchLocalizedStringTables` scanning loaded string tables and applying `src/loc_text_data.h` exact-size replacements; Windows leaves this off because its `assets` already contain patched `.loc` files.
- `PatchMovescaleRuntimeLiterals` scans a 64 MiB window around the runtime `INPUT_MoveSpeed` function object (memchr-based marker search), retries on later map loads up to 16 attempts (750 ms throttle) if the script nodes are not allocated yet, and logs `MAD3 speed: runtime movescale Float literals ... near/range/first/last/attempt` for diagnosis.
- AppImage packaging (`AppRun`): seeds `Madagascar3.toml` (no achievements binding), `input.ini`, `launcher.ini` (HUD timers enabled) under `~/.config/Madagascar3` (or `$XDG_CONFIG_HOME`), sets `LD_LIBRARY_PATH`, auto-detects a single `.iso` next to the AppImage or accepts an explicit ISO/assets path / `--game_data_root`, and bundles ReXGlue `.so`s, fixed SDL3, Tracy, libstdc++/libgcc, and `libvulkan.so.1`. Max GLIBC dependency is 2.38.
- Of these libraries, SDL3 is not simply copied from the ReXGlue SDK. `tools/linux/build_sdl3.sh` rebuilds SDL 3.4.14 (same exported symbols/version as the SDK) with Linux HIDAPI enabled (`SDL_LIBUDEV`, `SDL_HIDAPI_JOYSTICK`, `SDL_HIDAPI_LIBUSB`, `SDL_HIDAPI_LIBUSB_SHARED`) in an Ubuntu 24.04-compatible environment; the SDK SDL was built without libudev/libusb headers and silently compiled out hidraw/libusb controller enumeration (issue #1). `tools/linux/package_appimage.sh` stages `tools/linux/appimage/`, auto-builds the fixed SDL3, runs pinned `appimagetool` 1.9.1, and verifies both staged and final-extracted trees for no game assets, required files, `libSDL3.so.0` HIDAPI/backend strings and GLIBC <= 2.38 (`SDL_hid_init` dynamically loads host `libudev.so.1`; libusb is optional). Detailed steps are in `docs/BUILDING.md`.
- In-game Linux validation (Italian, 2026-12-31, unmodified ISO): `MAD3 skip: runtime mission-skip progression enabled (original GAM/ISO)`, runtime text replacements for `Saving content...`, `Salvataggio del contenuto...`, Italian autosave message and `Premi START`, movescale `registered=9 set to x1.50 ... attempt=1`, `MAD3 minigames: ... patched to Minigames ... key=5a97000a`, and pause HUD suppression all logged as expected; no Xbox achievement unlock/toast lines. Official release tags: `v1.0-windows`/`v1.0-linux`, `v1.0.1-windows`/`v1.0.1-linux`, and `v1.0.2-windows`/`v1.0.2-linux` (SDL3 HIDAPI controller detection fix; QHD/1800p/4K presets and high-FPS scaling opt-out, validated in-game by unix-supremacist).

## 5. Logging and diagnostics

`REXLOG_INFO` prefixes are intentionally grep-friendly:

- `MAD3 sim[main|loop71|loopba]:` - effective simulation updates/s, skipped frames, catch-up ticks, stalls
- `MAD3 render:` - scene renders/s and duplicate presents/s
- `MAD3 fpscap:` / `MAD3 video:` - configured cap/vsync and guest video-mode scaling
- `MAD3 pause:` - pause/unpause detection, `UI_ShowHideHUDs` arguments, suppressed pause-time hide
- `MAD3 replay:` - city/current mission/list IDs, helper table found, description updates, Stats hidden, objective slot resets, launch, map loaded, restart allowed, completion -> hub redirect
- `MAD3 minigames:` - city-map option hook, label patch, BananaHavoc flag forcing
- `MAD3 pubstunt:` - chain stage transitions and redirects
- `MAD3 dialogue:` - same-map switch swaps, cross-map timeline patches, VO remaps, subtitle table patches, restores
- `MAD3 igt:` - loading screen started/ended, new-story timer reset
- `MAD3 awards:` - in-game Awards row diagnostics and the disabled Xbox/XGI achievement write notice

## 6. Testing checklist for changes

Because the game cannot be launched by automated agents:

1. Build with the release preset; fix compiler warnings/errors.
2. Verify the runtime exe hash matches the build output.
3. Verify local GAM hash is still `FF66E417...` and no `.map` files changed.
4. Ask the user to test the specific scenario in-game:
   - Story progression/skip dialogue for affected city
   - Replay launch/return-to-hub
   - Minigames tile visibility + each mission type launch/completion
   - Pause/unpause HUD, timers, input/co-op, FPS cap behavior
   - In-game Extras > Achievements rows listed; no Xbox achievement toast/overlay/unlock-file writes
5. Inspect the latest `logs/Madagascar3.log` for the relevant `MAD3 ...` lines and confirm expected state transitions.

## 7. Git/repository hygiene

- Commit only source/docs/config if the user asks; never commit assets (`*.map`, `*.gam`, `*.loc`, `*.xex`, `*.iso`), `mad3/out/`, `logs/`, runtime binaries/DLLs, or `launcher.ini`/`input.ini`.
- `.gitignore` already excludes these paths; verify `git status` before committing.
- Public repository: `https://github.com/HazelPietro/mad3recomp` (initial author `HazelPietro <pietrociaooo@gmail.com>`).

