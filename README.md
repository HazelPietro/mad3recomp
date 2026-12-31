# Madagascar 3: The Video Game - PC Recompilation

A native Windows PC recompilation of **DreamWorks Madagascar 3: The Video Game** (Xbox 360, Title ID `44500801`), built with **ReXGlue 0.16.1** and **Clang**.

This repository contains the host-side recompilation project: source code, launcher, build configuration, generated recompiled C++ code, tools, metadata, and documentation. It does **not** contain the game itself, extracted Xbox 360 ISO assets, retail binaries, or runtime DLLs.

> This project is not affiliated with or endorsed by DreamWorks, Activision, Bandai Namco, D3 Publisher, or the original developers. All game content belongs to its respective owners.

## Features

- Native Windows PC recompilation with a Win32 launcher and an in-game F6 options menu.
- Two-player local co-op with two controllers, two keyboard layouts, or mixed keyboard/controller assignments.
- ISO ownership check: the launcher and direct-start guard verify the exact `default.xex` from the user's own Xbox 360 disc image.
- Fixed **30 Hz** game simulation independent of rendered frame rate, with FPS cap choices **30 / 60 / 120 / 240 / Unlocked**.
- Guest video-mode scaling for high FPS caps, render-once-per-tick presentation, optional graphics settings (anisotropic filtering, FXAA, supersampling, dither).
- Speedrun HUD: FPS counter, RTA timer, and IGT timer (pauses on loading screens). Timers display `MM:SS.mmm` and switch to `H:MM:SS.mmm` past one hour.
- PC text replacements (`Xbox 360`/`console` -> `PC`, main-menu `Press START` -> `Recompiled`) and restored original logo.
- Story-mode mission skips for the 13 side-event missions (Poster Races, Supply Sprints, London mail deliveries); original mission rows and replay flags remain intact.
- Skipped-mission end-of-mission dialogue/subtitle relocation across all cities and all seven languages.
- In-game **Story > Replay** menu generated at runtime: completed main story missions only, real objective descriptions, no story progression changes, and return to hub after completion.
- In-game **Minigames** menu on the Story city map: Poster Race, Escape, Supply Sprint(s), mail delivery/deliveries, and Banana Dash for every city. Banana Dash promotional unlock flags are forced active at runtime so the tile is always visible.
- Two-section Publicity Stunt chains (ShowOff/decorate map -> Publicity Stunt map) in replay mode for all four cities.
- Character run speed 1.5x normally, reset to 1.0x only during Publicity Stunt events and all four Escape-from-Dubois missions.
- All in-game achievements restored (original XGI write path and full Achievements menu rows).
- Pause/unpause HUD reliability fix and fixed-30-Hz pacing for pause/transition loops.
- Original maps remain exact disc bytes; the only asset-side gameplay patch is the mission-skip GAM patch.

The full user-facing feature and controls manual is in [`docs/USER_MANUAL.md`](docs/USER_MANUAL.md).

## Repository layout

| Path | Purpose |
|---|---|
| `mad3/src/` | Host-side C++: runtime hooks, HUD overlay, F6 options, input routing, main/disc guard |
| `mad3/launcher/` | Win32 launcher: ISO verification, settings UI, HUD toggles, Play button |
| `mad3/generated/default/` | ReXGlue-generated recompiled PowerPC C++ (16,336 functions, 72 translation units) |
| `mad3/tools/` | Offline helper scripts (LOC text patching, logo/badge tools, Vicious archive reader) |
| `mad3/metadata/` | Achievement metadata and icons |
| `mad3/CMakeLists.txt`, `mad3/CMakePresets.json` | Build configuration |
| `mad3/Madagascar3_manifest.toml` | ReXGlue project manifest |
| `docs/USER_MANUAL.md` | Detailed user manual (features, controls, settings, requirements) |
| `docs/` | Technical development, build, and handoff documentation |
| `AGENTS.md` | Operational rules and pitfalls for future contributors/AI agents |
| `.opencode/` | OpenCode subagent definition (QA reviewer) used during development |

### Not tracked in Git

The following are intentionally excluded (see `.gitignore`):

- `mad3/assets/` and `Madagascar 3 - PC/assets/` - extracted Xbox 360 ISO/game assets (GBs of `.map`, `.gam`, `.loc`, `.xex`, audio/video data)
- `mad3/out/` - CMake build output and tool caches
- `Madagascar 3 - PC/` - built executables, runtime DLLs, per-user configs (`launcher.ini`, `input.ini`), logs, save data (untracked runtime folder)
- Logs, diagnostic logs, debug screenshots, Python caches, build artifacts, `*.iso`, `*.xex`, `*.map`

## Getting the game running

You must supply your own legally owned Xbox 360 disc image and extract the game assets locally.

1. **Prerequisites**
   - 64-bit Windows 10/11.
   - Vulkan-capable driver (default renderer) or Direct3D 12.
   - Your own Xbox 360 ISO of Madagascar 3. The launcher verifies the exact `default.xex` (Title ID `44500801`, SHA-256 `38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0`).
   - Runtime DLLs from ReXGlue SDK 0.16.1 (`rex*.dll`, `SDL3.dll`, `TracyClient.dll`) and the built `Madagascar3.exe` / `Madagascar3Launcher.exe`.

2. **Prepare assets**
   - Extract the game files from your ISO into `mad3/assets/` for building/codegen, and into the runtime `Madagascar 3 - PC/assets/` folder (or assemble a runtime folder containing the launcher, exe, DLLs, `Madagascar3.toml`, `input.ini`, and `assets/`).
   - Apply/keep the mission-skip GAM patch only if you intend to match this project's behavior; the expected local `assets/Games/0000000100000001.gam` hash is:
     `FF66E41712CD6DFF6711B0B645A1F4441B729EBD5CA9101688AD0F383D6EC2AC`
   - All `assets/Maps/*.map` files should remain original disc bytes. See `AGENTS.md`.

3. **Run**
   - Double-click `Madagascar3Launcher.exe`.
   - Click **Locate ISO...** and select your own disc image.
   - Choose controls, resolution, graphics, FPS cap, and optional HUD/timers.
   - Click **Play**.

See [`docs/BUILDING.md`](docs/BUILDING.md) for build prerequisites and commands.

## Build from source (summary)

Tools used by this project:

- ReXGlue SDK **0.16.1**
- Clang **23.1.7** (LLVM MSVC toolchain)
- CMake **4.1.2** (minimum 3.25)
- Ninja
- Windows SDK **10.0.26100**

Typical configure/build from `mad3/`:

```powershell
cmake --preset win-amd64
cmake --build --preset win-amd64-release -- -j 6
```

The built `Madagascar3.exe` and `Madagascar3Launcher.exe` appear under `mad3/out/build/win-amd64/Release/`. Copy them next to the runtime DLLs, config, and `assets/` folder. Full details, including environment setup and asset/codegen notes, are in [`docs/BUILDING.md`](docs/BUILDING.md).

## Runtime logs and diagnostics

The game writes logs to `logs/Madagascar3.log` in the runtime folder. Useful existing log prefixes include:

- `MAD3 sim[...]` - measured simulation update cadence and catch-up/skip counts
- `MAD3 render:` - scene renders vs duplicate presents per second
- `MAD3 pause:` - pause/unpause detection, HUD hide suppression, `UI_ShowHideHUDs`
- `MAD3 replay:` - replay/minigame list population, launch, objective reset, return-to-hub
- `MAD3 pubstunt:` - two-section Publicity Stunt chain state
- `MAD3 minigames:` - city-map Minigames option hook and unlock flag forcing
- `MAD3 dialogue:` - skip dialogue/voice-over/subtitle relocation and timeline patching
- `MAD3 awards:` - (legacy diagnostic prefix; achievement filtering has been removed)
- `MAD3 igt:` - loading-screen transitions and timer resets on new story
- `MAD3 fpscap:` / `MAD3 video:` - cap configuration, VSync, and guest video-mode scaling

The user tests builds in-game; automated agents/developers should not launch the game themselves. See `AGENTS.md`.

## Documentation index

- [`AGENTS.md`](AGENTS.md) - hard constraints, invariants, testing workflow, and handoff notes for future AI/developers
- [`docs/BUILDING.md`](docs/BUILDING.md) - build environment, assets, deployment, and troubleshooting
- [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) - architecture, runtime hook map, mission/map data, state machines, and implementation details
- [`docs/USER_MANUAL.md`](docs/USER_MANUAL.md) - complete user-facing manual (controls, settings, feature behavior)

## License / third-party notices

No license file is included at this time. ReXGlue and third-party components remain subject to their respective licenses; runtime `licenses/` files were part of the local distribution folder and may be obtained from the ReXGlue SDK/distribution. Game assets and trademarks remain the property of their respective owners.
