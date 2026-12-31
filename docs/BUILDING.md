# Building and running

## Requirements

- 64-bit Windows 10/11
- Vulkan-capable GPU driver (default) or Direct3D 12
- ReXGlue SDK 0.16.1 (project built with this version; the generated code and manifest match 0.16.1)
- Clang 23.1.7 LLVM MSVC toolchain
- CMake 4.1.2 (project minimum 3.25)
- Ninja
- Windows SDK 10.0.26100 (or adjust include/lib paths for your installed SDK)
- Your own legally owned Xbox 360 disc image of *DreamWorks Madagascar 3: The Video Game* (Title ID `44500801`)

The repository intentionally excludes all game assets and runtime DLLs. You must provide them locally.

## Official releases

- Latest 1.0.1 (trapeze performance fix):
  - Windows x64: GitHub release `v1.0.1-windows`, asset `mad3recomp-windows-x64.zip`.
  - Linux x86-64: GitHub release `v1.0.1-linux`, assets `mad3recomp-x86_64.AppImage` and `README_LINUX.txt`.
- Original 1.0: GitHub releases `v1.0-windows` and `v1.0-linux` (same asset names).
- SHA-256 checksums are included in each release's notes and `SHA256SUMS-*.txt` assets. Neither release contains game assets or ISO data.

## 1. Assets

The ReXGlue manifest (`mad3/Madagascar3_manifest.toml`) expects:

- `mad3/assets/default.xex` - the game executable from your own ISO
- Full extracted game data under `mad3/assets/` for building/running, and in the runtime folder `Madagascar 3 - PC/assets/` (or a runtime folder you assemble yourself)

The launcher verifies the ISO's `default.xex` SHA-256:

```
38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0
```

Do not commit these assets. They are in `.gitignore`.

### Mission-skip GAM patch

The expected `assets/Games/0000000100000001.gam` file has SHA-256:

```
FF66E41712CD6DFF6711B0B645A1F4441B729EBD5CA9101688AD0F383D6EC2AC
```

This is the known-good GAM mission-skip patch (unused Wii-only `MapIndex_Wii` column holds skip-jump counts; `MAP_Mission_AdvanceID` rebuilt in place to skip only when `!MAP_ReplayActive`). All `assets/Maps/*.map` files must remain original disc bytes. See `docs/DEVELOPMENT.md` for details.

## 2. Configure and build

From the `mad3/` directory with CMake, Ninja, Clang, and ReXGlue SDK available:

```powershell
cmake --preset win-amd64
cmake --build --preset win-amd64-release -- -j 6
```

If CMake cannot find ReXGlue automatically, pass `-DREXSDK_DIR=<path-to-rexglue-sdk>` or set `CMAKE_PREFIX_PATH` to the SDK's `lib/cmake/rexglue` installation.

The build creates:

- `mad3/out/build/win-amd64/Release/Madagascar3.exe`
- `mad3/out/build/win-amd64/Release/Madagascar3Launcher.exe` (when the launcher target is configured; present on Windows)

The build also runs the ReXGlue codegen target. `mad3/generated/default/` is checked in, but codegen still expects `mad3/assets/default.xex` via the manifest. If you only want to rebuild the host hooks after a previous configure, the build system will relink quickly and leave generated files unchanged when assets are unchanged.

### Manual toolchain environment example

Set up environment variables for LLVM Clang, Ninja, MSVC headers/libs, and Windows SDK before configuring if they are not on `PATH`:

```powershell
$env:INCLUDE = "<msvc>\include;<WindowsKits>\Include\10.0.26100.0\ucrt;<WindowsKits>\Include\10.0.26100.0\shared;<WindowsKits>\Include\10.0.26100.0\um;<WindowsKits>\Include\10.0.26100.0\winrt;<WindowsKits>\Include\10.0.26100.0\cppwinrt"
$env:LIB = "<msvc>\lib\x64;<WindowsKits>\Lib\10.0.26100.0\ucrt\x64;<WindowsKits>\Lib\10.0.26100.0\um\x64"
$env:PATH = "<llvm>\bin;<ninja>;$env:PATH"
```

## 3. Assemble a runtime folder

The runtime folder (for example `Madagascar 3 - PC/`) needs:

- `Madagascar3.exe` (built)
- `Madagascar3Launcher.exe` (built)
- ReXGlue runtime DLLs: `rexapp.dll`, `rexapu.dll`, `rexapu-sdl3.dll`, `rexbase.dll`, `rexfilesystem.dll`, `rexgpu.dll`, `rexgpu-xenos-d3d12.dll`, `rexgpu-xenos-null.dll`, `rexgpu-xenos-vulkan.dll`, `rexhid.dll`, `rexhid-sdl3.dll`, `rexhid-xinput.dll`, `rexkernel.dll`, `rexppc.dll`, `rexui.dll`, `rexui-sdl3.dll`, `rexxam.dll`, `rexxbdm.dll`, `SDL3.dll`, `TracyClient.dll` (from the ReXGlue SDK / runtime distribution)
- `Madagascar3.toml`, `input.ini`, `launcher.ini` (generated/updated by the launcher and F6 menu)
- `assets/` extracted game data

The launcher writes config and verifies the ISO before launch. Directly launching `Madagascar3.exe` re-checks the cached launcher-verified ISO and exits with a "Game disc required" error if the ISO is missing, moved, or changed.

## 4. Build verification checklist

1. Build completes successfully.
2. Copy `Madagascar3.exe` to the runtime folder.
3. Verify the SHA-256 of the runtime exe matches the build output.
4. Verify the local GAM hash is still `FF66E417...` (if assets are present).
5. Ask the user to test in-game; inspect the latest `logs/Madagascar3.log` if needed.

## Linux build and AppImage (summary)

The same host sources build on Linux with ReXGlue SDK 0.16.1 (Clang 20 and lld; the AppImage build uses clang++-20 with `--gcc-install-dir=/usr/lib/gcc/x86_64-linux-gnu/13`). Configure with `-DCMAKE_PREFIX_PATH=<rexglue-sdk-linux>/lib/cmake/rexglue` and build the `linux-amd64-release` preset (see `mad3/CMakePresets.json`). The AppImage contains only the executable and runtime libraries; `AppRun` seeds `~/.config/Madagascar3/{Madagascar3.toml,input.ini,launcher.ini}` (HUD timers enabled), resolves your own `.iso` next to the AppImage or an explicit path, and passes it as `--game_data_root`. The Linux executable verifies `default.xex` by SHA-256 from extracted assets or by scanning the ISO. Runtime hooks apply the PC text replacements (all seven languages), mission skips with `gsProgression` sync, and 1.5x speed on the original disc data; the app also patches the localized Minigames label (loc keys `0x0513`/`0x5a97`) and the AppImage is built with max GLIBC dependency 2.38. This path was validated in-game (Italian run, see `CHANGELOG.md`).

## Troubleshooting

- **Codegen fails with missing `default.xex`** - place your extracted `default.xex` at `mad3/assets/default.xex`; assets are not in Git.
- **Launcher says disc required / Play disabled** - locate your own Xbox 360 ISO; verify it matches the expected `default.xex` hash. The ISO path is cached in local `launcher.ini` (not tracked).
- **High FPS cap still ~30 fps** - check `gpu.frame_limit` in `Madagascar3.toml`, ensure `gpu.vsync=false` (forced at runtime), and remember high caps require a faster GPU; the default render resolution is 854x480 internal.
- **No assets in repo** - expected. Never commit extracted ISO files; see `.gitignore`.
