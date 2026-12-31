#!/usr/bin/env bash
#
# Build a Linux x86-64 SDL3 shared library for the Madagascar 3 AppImage with
# the Linux HIDAPI backends enabled (hidraw via libudev and libusb, both
# loaded dynamically at runtime) while preserving the GLIBC 2.38 ceiling.
#
# The ReXGlue SDK 0.16.1 Linux package ships an SDL3 built without libudev and
# libusb development headers, which compiles out SDL's Linux HIDAPI backend.
# Controllers such as the Steam Controller are then invisible to SDL3.
#
# Requirements (Ubuntu 24.04 package names):
#   build-essential cmake ninja-build pkg-config \
#   libudev-dev libusb-1.0-0-dev \
#   libasound2-dev libpulse-dev libpipewire-0.3-dev \
#   libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \
#   libxfixes-dev libxss-dev libxtst-dev libxkbcommon-dev \
#   libwayland-dev libdecor-0-dev wayland-protocols \
#   libdrm-dev libgbm-dev libvulkan-dev libegl1-mesa-dev libgles2-mesa-dev \
#   libdbus-1-dev libibus-1.0-dev libfribidi-dev
#
# Build this in an Ubuntu 24.04 (glibc 2.39) environment. Newer glibc
# toolchains (for example Ubuntu 26.04 / glibc 2.43) can emit GLIBC_2.43
# references for float math functions such as sqrtf/asinf; the verification
# step below rejects any library whose maximum GLIBC symbol is above 2.38.
#
# Environment overrides:
#   SDL3_VERSION         SDL3 release to build (default: 3.4.14)
#   SDL3_URL             source tarball URL
#   SDL3_SHA256          expected tarball SHA-256
#   SDL3_WORK_DIR        work/build root (default: <repo>/mad3/out/linux-sdl3)
#   SDL3_TARBALL         pre-downloaded source tarball path
#   SDL3_BUILD_DIR       CMake build directory
#   SDL3_INSTALL_PREFIX  install prefix (default: <work>/install)
#   CC                   C compiler (default: cc)
#   JOBS                 parallel build jobs
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

SDL3_VERSION="${SDL3_VERSION:-3.4.14}"
SDL3_SHA256="${SDL3_SHA256:-30d4aa2b3037718142b32dffd4e72f917ebb6cc5227150e7bb9c45efb2153aeb}"
SDL3_URL="${SDL3_URL:-https://github.com/libsdl-org/SDL/releases/download/release-${SDL3_VERSION}/SDL3-${SDL3_VERSION}.tar.gz}"
WORK_DIR="${SDL3_WORK_DIR:-$REPO_ROOT/mad3/out/linux-sdl3}"
BUILD_DIR="${SDL3_BUILD_DIR:-$WORK_DIR/build}"
INSTALL_DIR="${SDL3_INSTALL_PREFIX:-$WORK_DIR/install}"
TARBALL="${SDL3_TARBALL:-$WORK_DIR/SDL3-${SDL3_VERSION}.tar.gz}"
SRC_DIR="$WORK_DIR/SDL3-${SDL3_VERSION}"
CC_BIN="${CC:-cc}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

die() {
  echo "build_sdl3: error: $*" >&2
  exit 1
}

need_tool() {
  command -v "$1" >/dev/null 2>&1 || die "required tool '$1' was not found"
}

for tool in cmake ninja sha256sum tar readelf objdump strings "$CC_BIN"; do
  need_tool "$tool"
done

if ! printf '#include <libudev.h>\n' | "$CC_BIN" -E -x c - >/dev/null 2>&1; then
  die "libudev.h not found; install libudev-dev (required for SDL HIDAPI/hidraw)"
fi
if ! printf '#include <libusb.h>\n' | "$CC_BIN" -I/usr/include/libusb-1.0 -E -x c - >/dev/null 2>&1; then
  die "libusb.h not found; install libusb-1.0-0-dev (required for the SDL libusb HIDAPI backend)"
fi

mkdir -p "$WORK_DIR" "$(dirname "$TARBALL")"

verify_tarball() {
  printf '%s  %s\n' "$SDL3_SHA256" "$TARBALL" | sha256sum -c - >/dev/null 2>&1
}

if ! verify_tarball; then
  rm -f "$TARBALL"
  if command -v curl >/dev/null 2>&1; then
    curl -fL --retry 3 -o "$TARBALL.part" "$SDL3_URL"
  elif command -v wget >/dev/null 2>&1; then
    wget -O "$TARBALL.part" "$SDL3_URL"
  else
    die "neither curl nor wget is available to download SDL3 ${SDL3_VERSION}; place it at $TARBALL"
  fi
  mv "$TARBALL.part" "$TARBALL"
  verify_tarball || die "SDL3 ${SDL3_VERSION} tarball SHA-256 mismatch for $TARBALL"
fi
echo "build_sdl3: source tarball verified ($TARBALL)"

rm -rf "$SRC_DIR"
tar -xzf "$TARBALL" -C "$WORK_DIR"
[ -d "$SRC_DIR" ] || die "expected extracted source directory $SRC_DIR"

rm -rf "$BUILD_DIR"
cmake -S "$SRC_DIR" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="$CC_BIN" \
  -DCMAKE_INSTALL_PREFIX="$INSTALL_DIR" \
  -DSDL_SHARED=ON \
  -DSDL_STATIC=OFF \
  -DSDL_TESTS=OFF \
  -DSDL_EXAMPLES=OFF \
  -DSDL_INSTALL_TESTS=OFF \
  -DSDL_DEPS_SHARED=ON \
  -DSDL_LIBUDEV=ON \
  -DSDL_HIDAPI=ON \
  -DSDL_HIDAPI_JOYSTICK=ON \
  -DSDL_HIDAPI_LIBUSB=ON \
  -DSDL_HIDAPI_LIBUSB_SHARED=ON > "$WORK_DIR/configure.log" 2>&1 || {
    tail -n 80 "$WORK_DIR/configure.log" >&2
    die "SDL3 CMake configure failed"
  }

cmake --build "$BUILD_DIR" --parallel "$JOBS" > "$WORK_DIR/build.log" 2>&1 || {
  tail -n 100 "$WORK_DIR/build.log" >&2
  die "SDL3 build failed"
}
rm -rf "$INSTALL_DIR"
cmake --install "$BUILD_DIR" > "$WORK_DIR/install.log" 2>&1

LIB="$(readlink -f "$INSTALL_DIR/lib/libSDL3.so.0")"
[ -f "$LIB" ] || die "SDL3 shared library was not installed at $INSTALL_DIR/lib/libSDL3.so.0"

echo "build_sdl3: verifying $LIB"
if ! readelf -d "$LIB" | grep -q 'Library soname: \[libSDL3.so.0\]'; then
  die "installed SDL3 library does not have SONAME libSDL3.so.0"
fi

STRINGS_FILE="$WORK_DIR/sdl3-strings.txt"
strings "$LIB" > "$STRINGS_FILE"
# HIDAPI Linux backends plus the dynamic video/audio/Vulkan backends that
# were present in the ReXGlue SDK SDL3 (Wayland, X11, ALSA, PulseAudio,
# PipeWire, Vulkan) must all be compiled in.
for needle in \
  hidraw libudev.so.1 libusb-1.0.so.0 events-udev hidabi-libusb \
  libwayland-client.so.0 libX11.so.6 libasound.so.2 libpulse.so.0 \
  libpipewire-0.3.so.0 libvulkan.so.1; do
  if ! grep -qF -- "$needle" "$STRINGS_FILE"; then
    die "SDL3 was built without required backend/HIDAPI feature ($needle missing)"
  fi
done

MAX_GLIBC="$(objdump -T "$LIB" | grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sed 's/^GLIBC_//' | sort -Vu | tail -n 1)"
[ -n "$MAX_GLIBC" ] || die "could not determine GLIBC symbol version of $LIB"
if [ "$(printf '%s\n%s\n' "$MAX_GLIBC" "2.38" | sort -V | tail -n 1)" != "2.38" ]; then
  die "SDL3 requires GLIBC_${MAX_GLIBC}, above the 2.38 ceiling; build it on Ubuntu 24.04 (glibc 2.39) or older"
fi

echo "SDL3_BUILD_OK version=${SDL3_VERSION} lib=${LIB} max_glibc=${MAX_GLIBC} hidapi=hidraw+libudev+libusb backends=wayland+x11+alsa+pulse+pipewire+vulkan"
