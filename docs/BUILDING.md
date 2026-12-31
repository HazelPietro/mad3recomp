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

- Latest 1.0.2 (AppImage SDL3 Linux HIDAPI/controller detection fix, issue #1; 16:9 QHD/1800p/4K presets and high-FPS scaling opt-out from PR #2):
  - Windows x64: GitHub release `v1.0.2-windows`, assets `mad3recomp-windows-x64.zip` and `SHA256SUMS-windows-1.0.2.txt`.
  - Linux x86-64: GitHub release `v1.0.2-linux`, assets `mad3recomp-x86_64.AppImage`, `README_LINUX.txt` and `SHA256SUMS-linux-1.0.2.txt`.
- 1.0.1 (trapeze performance fix):
  - Windows x64: GitHub release `v1.0.1-windows`, asset `mad3recomp-windows-x64.zip` (superseded by 1.0.2).
  - Linux x86-64: GitHub release `v1.0.1-linux`, assets `mad3recomp-x86_64.AppImage` and `README_LINUX.txt` (superseded by 1.0.2).
- Original 1.0: GitHub releases `v1.0-windows` and `v1.0-linux` (same asset names).
- SHA-256 checksums are included in each release's notes and `SHA256SUMS-*.txt` assets. No release contains game assets or ISO data.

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

## Linux build and AppImage

The same host sources build on Linux with ReXGlue SDK 0.16.1 (Clang 20 and lld). The reference build and packaging environment is **Ubuntu 24.04** (glibc 2.39) or an equivalent chroot/container; the bundled libraries must not require a GLIBC symbol newer than **2.38**.

### Requirements

- x86-64 Linux build host (Ubuntu 24.04 reference; do not use Ubuntu 26.04/glibc 2.43 to build the bundled SDL3)
- ReXGlue SDK 0.16.1 Linux package (`linux-amd64`: `include/`, `lib/librex*.so`, `lib/cmake/rexglue`, `lib/libSDL3.so.0`, `licenses/`)
- Clang 20 (`clang-20`, `clang++-20`), Ninja, CMake >= 3.25, `pkg-config`, `binutils` (`readelf`, `objdump`, `strings`), `curl` or `wget`
- Your own `mad3/assets/default.xex` and extracted game data for codegen/build
- SDL3 build dependencies (Ubuntu 24.04 package names):

```bash
sudo apt-get install build-essential cmake ninja-build pkg-config \
  libudev-dev libusb-1.0-0-dev \
  libasound2-dev libpulse-dev libpipewire-0.3-dev \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \
  libxfixes-dev libxss-dev libxtst-dev libxkbcommon-dev \
  libwayland-dev libdecor-0-dev wayland-protocols \
  libdrm-dev libgbm-dev libvulkan-dev libegl1-mesa-dev libgles2-mesa-dev \
  libdbus-1-dev libibus-1.0-dev libfribidi-dev ca-certificates
```

`libudev-dev` enables SDL3's Linux hidraw HIDAPI backend and `libusb-1.0-0-dev` enables its libusb backend. Both are loaded dynamically at runtime (`libudev.so.1` / `libusb-1.0.so.0`), not linked as hard `NEEDED` dependencies.

### 1. Build the Linux executable

From `mad3/` (the GCC 13 install-dir path matches Ubuntu 24.04; adjust if your GCC version differs):

```bash
cmake --preset linux-amd64 \
  -DCMAKE_PREFIX_PATH=/path/to/rexglue-sdk-linux/linux-amd64 \
  -DCMAKE_CXX_FLAGS="--gcc-install-dir=/usr/lib/gcc/x86_64-linux-gnu/13"
cmake --build --preset linux-amd64-release -- -j 6
```

This produces `Madagascar3`, `librex*.so` and `libTracyClient.so` in `mad3/out/build/linux-amd64/Release/`. The SDK's own `libSDL3.so.0` in that folder was built without libudev/libusb and is **not** packaged; the packaging script replaces it with the fixed SDL3 below.

### 2. Build the fixed SDL3 with Linux HIDAPI

From the repository root:

```bash
bash tools/linux/build_sdl3.sh
```

`tools/linux/build_sdl3.sh`:

- Downloads the pinned SDL3 `3.4.14` source tarball (SHA-256 `30d4aa2b3037718142b32dffd4e72f917ebb6cc5227150e7bb9c45efb2153aeb`) or uses `SDL3_TARBALL` if already present.
- Builds a shared library with `SDL_SHARED=ON`, `SDL_STATIC=OFF`, `SDL_DEPS_SHARED=ON`, `SDL_LIBUDEV=ON`, `SDL_HIDAPI=ON`, `SDL_HIDAPI_JOYSTICK=ON`, `SDL_HIDAPI_LIBUSB=ON` and `SDL_HIDAPI_LIBUSB_SHARED=ON`, preserving the dynamic Wayland, X11, KMSDRM/offscreen, ALSA, PulseAudio, PipeWire and Vulkan backends.
- Installs to `mad3/out/linux-sdl3/install/` (override with `SDL3_WORK_DIR` / `SDL3_INSTALL_PREFIX`).
- Refuses to succeed unless `libSDL3.so.0` has SONAME `libSDL3.so.0`, contains the required HIDAPI (`hidraw`, `libudev.so.1`, `libusb-1.0.so.0`, `events-udev`, `hidabi-libusb`) and backend strings, and has no `GLIBC_*` symbol version above `2.38`.

SDL3 takes about a minute to build. Other environment overrides (`CC`, `JOBS`, `SDL3_URL`, `SDL3_SHA256`) are documented at the top of the script. If you build on a newer distribution, the GLIBC check fails because newer libm exports can add `GLIBC_2.43` references for math functions; run the script inside an Ubuntu 24.04 container/chroot instead.

### 3. Package `mad3recomp-x86_64.AppImage`

From the repository root:

```bash
bash tools/linux/package_appimage.sh
```

The script:

1. Uses the fixed SDL3 from `mad3/out/linux-sdl3/install/` (or `SDL3_LIB`), automatically running `build_sdl3.sh` if it is missing.
2. Stages a fresh AppDir from `tools/linux/appimage/` and the Linux build output:
   - `AppRun`, desktop entry, icon, default `Madagascar3.toml` / `input.ini` / `launcher.ini`
   - `usr/bin/Madagascar3`, `librex*.so`, `libTracyClient.so`, fixed `libSDL3.so.0`
   - `libstdc++.so.6`, `libgcc_s.so.1`, `libvulkan.so.1` from the host (override with `MAD3_SYS_LIB_DIR`)
   - `docs/USER_MANUAL.md`, `README.md`, `README_LINUX.txt` and third-party `licenses/` (auto-detected from the local runtime `Madagascar 3 - PC/licenses` or `$REXSDK_LINUX_ROOT/licenses`; override with `MAD3_LICENSES_DIR`)
3. Verifies the staged AppDir before packaging: required files present and executable, no `.xex`/`.iso`/`.gam`/`.loc`/`.map` game files, fixed SDL3 matches the build output with SONAME `libSDL3.so.0` and all required HIDAPI/backend strings, and **every bundled ELF's maximum GLIBC symbol is <= 2.38**.
4. Downloads `appimagetool` **1.9.1** (SHA-256 `ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0`) if not present, extracts it, and builds the AppImage.
5. Extracts the final AppImage and re-runs all staging checks on the extracted tree.
6. Writes to `mad3/out/release/linux/`:
   - `mad3recomp-x86_64.AppImage`
   - `README_LINUX.txt`
   - `SHA256SUMS-linux-<version>.txt` containing the SHA-256 hashes of both files.

The version defaults to the first version in `CHANGELOG.md` (currently `1.0.2`); override with `MAD3_VERSION`. `MAD3_WINDOWS_TAG` controls the Windows release link in `README_LINUX.txt` (defaults to `v1.0.2-windows`, the latest Windows release). Other overrides are listed in the script header.

The output is `APPIMAGE_OK ... max_glibc=2.38 sdl3_hidapi=hidraw+libudev+libusb`. If any check fails, the script exits non-zero without producing a valid release artifact (for example if host `libstdc++` or `libvulkan` requires GLIBC newer than 2.38, or if SDL3 was built without hidraw/libudev).

### Runtime and AppImage contents

The AppImage contains only the executable, runtime libraries, fixed SDL3, default configs, docs and licenses; it contains no game assets. `AppRun` seeds `~/.config/Madagascar3/{Madagascar3.toml,input.ini,launcher.ini}` (HUD timers enabled) on first run, sets `LD_LIBRARY_PATH`, auto-detects a single `.iso` next to the AppImage or accepts an explicit ISO/extracted-assets path / `--game_data_root`, and launches `usr/bin/Madagascar3`. The Linux executable verifies `default.xex` by SHA-256 from extracted assets or by scanning the ISO; runtime hooks apply the PC text replacements (all seven languages), mission skips with `gsProgression` sync, 1.5x speed on the original disc data, and the localized Minigames label (loc keys `0x0513`/`0x5a97`).

SDL3 dynamically loads `libudev.so.1` for hidraw HIDAPI enumeration and `libusb-1.0.so.0` when available; these are host libraries and are not bundled. Most desktop distributions provide libudev as part of systemd. This path was validated in-game with an Italian run (see `CHANGELOG.md`); controller HIDAPI verification uses the checks above plus a runtime probe (`SDL_hid_init`, `SDL_hid_enumerate`, `SDL_GetJoysticks`).

## Troubleshooting

- **Codegen fails with missing `default.xex`** - place your extracted `default.xex` at `mad3/assets/default.xex`; assets are not in Git.
- **Launcher says disc required / Play disabled** - locate your own Xbox 360 ISO; verify it matches the expected `default.xex` hash. The ISO path is cached in local `launcher.ini` (not tracked).
- **High FPS cap still ~30 fps** - check `gpu.frame_limit` in `Madagascar3.toml`, ensure `gpu.vsync=false` (forced at runtime), and remember high caps require a faster GPU; the default render resolution is 854x480 internal.
- **No assets in repo** - expected. Never commit extracted ISO files; see `.gitignore`.
- **Linux AppImage does not detect a controller** - make sure you are using 1.0.2+ (or rebuilt with `tools/linux/build_sdl3.sh` + `tools/linux/package_appimage.sh`). The fixed `libSDL3.so.0` must contain `hidraw` and `libudev.so.1` strings and load the host `libudev.so.1`/`libusb-1.0.so.0` at runtime; the SDK's original `libSDL3.so.0` must not be packaged.
- **`build_sdl3.sh` fails with "above the 2.38 ceiling"** - the build host's libm is newer than Ubuntu 24.04. Build SDL3 (and preferably run the whole packaging step) in an Ubuntu 24.04 container/chroot so bundled binaries keep the GLIBC 2.38 ceiling.
