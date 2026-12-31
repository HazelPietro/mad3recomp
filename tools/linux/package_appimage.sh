#!/usr/bin/env bash
#
# Stage the Linux AppDir and build mad3recomp-x86_64.AppImage.
#
# Inputs:
#   - Linux release build in mad3/out/build/linux-amd64/Release (Madagascar3,
#     librex*.so, libTracyClient.so)
#   - fixed SDL3 from tools/linux/build_sdl3.sh (with HIDAPI/hidraw+libusb
#     and the Wayland/X11/audio/Vulkan backends); built automatically if the
#     default install prefix does not contain it yet
#   - staging template, icon and README template in tools/linux/appimage/
#   - licenses from MAD3_LICENSES_DIR, the ReXGlue SDK, or the local runtime
#     folder
#
# The script refuses to package if the bundled SDL3 lacks Linux HIDAPI/hidraw
# support or any bundled ELF binary requires a GLIBC symbol newer than 2.38.
#
# Environment overrides:
#   MAD3_VERSION           release version (default: first version in CHANGELOG.md)
#   MAD3_WINDOWS_TAG       Windows release tag linked from README_LINUX.txt
#                          (default: v1.0.2-windows, the latest Windows release)
#   MAD3_LINUX_BUILD_DIR   directory with Madagascar3 and librex*.so
#   SDL3_LIB               path to the fixed libSDL3.so.0 (or symlink); when set,
#                          the automatic SDL3 build is skipped
#   SDL3_INSTALL_PREFIX    install prefix used/produced by build_sdl3.sh
#   MAD3_RELEASE_DIR       output directory (default: mad3/out/release/linux)
#   MAD3_PACKAGE_WORK_DIR  staging/work directory
#   MAD3_LICENSES_DIR      directory containing third-party licenses
#   REXSDK_LINUX_ROOT      extracted ReXGlue SDK linux-amd64 root (for licenses)
#   MAD3_SYS_LIB_DIR       directory providing libstdc++/libgcc/libvulkan
#   APPIMAGETOOL           appimagetool AppImage path (downloaded if missing)
#   APPIMAGETOOL_VERSION   appimagetool release to download (default: 1.9.1)
#   APPIMAGETOOL_URL       override appimagetool download URL
#   APPIMAGETOOL_SHA256    expected SHA-256 of appimagetool (default pinned for 1.9.1)
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

VERSION="${MAD3_VERSION:-}"
if [ -z "$VERSION" ]; then
  VERSION="$(sed -n 's/^## \([0-9][0-9.]*\) .*/\1/p' "$REPO_ROOT/CHANGELOG.md" | head -n 1)"
fi
[ -n "$VERSION" ] || VERSION="1.0.2"
LINUX_TAG="v${VERSION}-linux"
WINDOWS_TAG="${MAD3_WINDOWS_TAG:-v1.0.2-windows}"

BUILD_DIR="${MAD3_LINUX_BUILD_DIR:-$REPO_ROOT/mad3/out/build/linux-amd64/Release}"
WORK_DIR="${MAD3_PACKAGE_WORK_DIR:-$REPO_ROOT/mad3/out/linux-appimage}"
OUT_DIR="${MAD3_RELEASE_DIR:-$REPO_ROOT/mad3/out/release/linux}"
SDL3_INSTALL_PREFIX="${SDL3_INSTALL_PREFIX:-$REPO_ROOT/mad3/out/linux-sdl3/install}"
APPDIR="$WORK_DIR/mad3recomp.AppDir"
TOOLS_DIR="$WORK_DIR/tools"
EXTRACTED_TOOL="$TOOLS_DIR/extract/squashfs-root"
APPIMAGETOOL_VERSION="${APPIMAGETOOL_VERSION:-1.9.1}"
APPIMAGETOOL_URL="${APPIMAGETOOL_URL:-https://github.com/AppImage/appimagetool/releases/download/${APPIMAGETOOL_VERSION}/appimagetool-x86_64.AppImage}"
if [ -z "${APPIMAGETOOL:-}" ]; then
  APPIMAGETOOL="$TOOLS_DIR/appimagetool-${APPIMAGETOOL_VERSION}-x86_64.AppImage"
  if [ "$APPIMAGETOOL_VERSION" = "1.9.1" ] && [ -z "${APPIMAGETOOL_SHA256:-}" ]; then
    APPIMAGETOOL_SHA256="ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"
  fi
fi
OUT="$OUT_DIR/mad3recomp-x86_64.AppImage"
TEMPLATE_DIR="$SCRIPT_DIR/appimage"
ICON="$TEMPLATE_DIR/mad3recomp_256.png"

# Strings that must be present in the bundled SDL3: Linux HIDAPI (hidraw via
# libudev and libusb) plus the dynamic video/audio/Vulkan backends.
SDL_REQUIRED_STRINGS=(
  hidraw libudev.so.1 libusb-1.0.so.0 events-udev hidabi-libusb
  libwayland-client.so.0 libX11.so.6 libasound.so.2 libpulse.so.0
  libpipewire-0.3.so.0 libvulkan.so.1
)

die() {
  echo "package_appimage: error: $*" >&2
  exit 1
}

need_tool() {
  command -v "$1" >/dev/null 2>&1 || die "required tool '$1' was not found"
}

for tool in readelf objdump strings sha256sum sort sed find cmp awk; do
  need_tool "$tool"
done

download_file() {
  local url="$1" dest="$2"
  rm -f "$dest"
  if command -v curl >/dev/null 2>&1; then
    curl -fL --retry 3 -o "$dest" "$url"
  elif command -v wget >/dev/null 2>&1; then
    wget -O "$dest" "$url"
  else
    die "neither curl nor wget is available to download $url"
  fi
}

find_fixed_sdl3() {
  local cand
  for cand in \
    "$SDL3_INSTALL_PREFIX/lib/libSDL3.so.0" \
    "$SDL3_INSTALL_PREFIX/lib/libSDL3.so.0.4.14"; do
    if [ -e "$cand" ]; then
      printf '%s\n' "$cand"
      return 0
    fi
  done
  return 1
}

# Fixed SDL3 (HIDAPI/hidraw+libusb) built by tools/linux/build_sdl3.sh.
# Build it automatically when no explicit SDL3_LIB was supplied and the
# default install prefix has not been populated yet.
if [ -n "${SDL3_LIB:-}" ]; then
  [ -e "$SDL3_LIB" ] || die "SDL3_LIB does not exist: $SDL3_LIB"
else
  if ! SDL3_LIB="$(find_fixed_sdl3)"; then
    echo "package_appimage: fixed SDL3 not found; running tools/linux/build_sdl3.sh"
    bash "$SCRIPT_DIR/build_sdl3.sh"
    SDL3_LIB="$(find_fixed_sdl3)" || die "fixed SDL3 was not installed under $SDL3_INSTALL_PREFIX"
  fi
fi
SDL3_REAL="$(readlink -f "$SDL3_LIB")"
[ -f "$SDL3_REAL" ] || die "cannot resolve SDL3 library path: $SDL3_LIB"

[ -d "$BUILD_DIR" ] || die "Linux build directory not found: $BUILD_DIR"
[ -f "$BUILD_DIR/Madagascar3" ] || die "Madagascar3 executable not found in $BUILD_DIR"
[ -f "$BUILD_DIR/libTracyClient.so" ] || die "libTracyClient.so not found in $BUILD_DIR"
shopt -s nullglob
rex_libs=("$BUILD_DIR"/librex*.so)
shopt -u nullglob
[ "${#rex_libs[@]}" -gt 0 ] || die "no librex*.so libraries found in $BUILD_DIR"

# Locate third-party license notices.
if [ -z "${MAD3_LICENSES_DIR:-}" ]; then
  for cand in \
    "$REPO_ROOT/Madagascar 3 - PC/licenses" \
    "${REXSDK_LINUX_ROOT:+$REXSDK_LINUX_ROOT/licenses}"; do
    if [ -n "$cand" ] && [ -d "$cand" ]; then
      MAD3_LICENSES_DIR="$cand"
      break
    fi
  done
fi
[ -n "${MAD3_LICENSES_DIR:-}" ] && [ -d "$MAD3_LICENSES_DIR" ] || die "licenses directory not found; set MAD3_LICENSES_DIR or REXSDK_LINUX_ROOT"

find_sys_lib() {
  local name="$1" d
  if [ -n "${MAD3_SYS_LIB_DIR:-}" ] && [ -e "$MAD3_SYS_LIB_DIR/$name" ]; then
    printf '%s\n' "$MAD3_SYS_LIB_DIR/$name"
    return 0
  fi
  for d in /usr/lib/x86_64-linux-gnu /lib/x86_64-linux-gnu /usr/lib64 /usr/lib /lib; do
    if [ -e "$d/$name" ]; then
      printf '%s\n' "$d/$name"
      return 0
    fi
  done
  return 1
}

# Stage a fresh AppDir.
rm -rf "$APPDIR"
mkdir -p \
  "$APPDIR/usr/bin" \
  "$APPDIR/usr/lib" \
  "$APPDIR/usr/share/doc/mad3recomp" \
  "$APPDIR/usr/share/applications" \
  "$APPDIR/usr/share/icons/hicolor/256x256/apps" \
  "$APPDIR/defaults"

cp "$BUILD_DIR/Madagascar3" "$APPDIR/usr/bin/Madagascar3"
chmod +x "$APPDIR/usr/bin/Madagascar3"
cp "${rex_libs[@]}" "$BUILD_DIR/libTracyClient.so" "$APPDIR/usr/lib/"
cp -L "$SDL3_REAL" "$APPDIR/usr/lib/libSDL3.so.0"

for lib in libstdc++.so.6 libgcc_s.so.1 libvulkan.so.1; do
  src="$(find_sys_lib "$lib")" || die "system library $lib not found; set MAD3_SYS_LIB_DIR"
  cp -L "$src" "$APPDIR/usr/lib/$lib"
done

cp "$ICON" "$APPDIR/mad3recomp.png"
cp "$ICON" "$APPDIR/usr/share/icons/hicolor/256x256/apps/mad3recomp.png"
ln -s mad3recomp.png "$APPDIR/.DirIcon"
cp "$TEMPLATE_DIR/mad3recomp.desktop" "$APPDIR/mad3recomp.desktop"
cp "$TEMPLATE_DIR/mad3recomp.desktop" "$APPDIR/usr/share/applications/mad3recomp.desktop"
cp "$TEMPLATE_DIR/defaults/"* "$APPDIR/defaults/"
cp "$TEMPLATE_DIR/AppRun" "$APPDIR/AppRun"
chmod +x "$APPDIR/AppRun"

cp "$REPO_ROOT/docs/USER_MANUAL.md" "$APPDIR/usr/share/doc/mad3recomp/README.txt"
cp "$REPO_ROOT/README.md" "$APPDIR/usr/share/doc/mad3recomp/README.md"
cp -r "$MAD3_LICENSES_DIR" "$APPDIR/usr/share/doc/mad3recomp/licenses"
sed -e "s/@VERSION@/$VERSION/g" \
    -e "s/@LINUX_TAG@/$LINUX_TAG/g" \
    -e "s/@WINDOWS_TAG@/$WINDOWS_TAG/g" \
    "$TEMPLATE_DIR/README_LINUX.txt.in" > "$APPDIR/usr/share/doc/mad3recomp/README_LINUX.txt"

# Verify a staged/extracted AppDir tree: required files, no game assets,
# fixed SDL3 with HIDAPI/hidraw+libusb and backends, and GLIBC <= 2.38.
verify_appdir() {
  local dir="$1" label="$2" f max bad_files sdl strings_file files_file needle
  local overall_max=""

  for f in \
    AppRun \
    mad3recomp.desktop \
    mad3recomp.png \
    defaults/Madagascar3.toml \
    defaults/input.ini \
    defaults/launcher.ini \
    usr/bin/Madagascar3 \
    usr/lib/libSDL3.so.0 \
    usr/share/doc/mad3recomp/README.txt \
    usr/share/doc/mad3recomp/README_LINUX.txt; do
    [ -e "$dir/$f" ] || die "$label: missing required file $f"
  done
  [ -x "$dir/AppRun" ] || die "$label: AppRun is not executable"

  bad_files="$(find "$dir" -type f \( -iname '*.xex' -o -iname '*.iso' -o -iname '*.gam' -o -iname '*.loc' -o -iname '*.map' \) -print)"
  if [ -n "$bad_files" ]; then
    die "$label: game asset files must not be included: $bad_files"
  fi

  sdl="$dir/usr/lib/libSDL3.so.0"
  cmp -s "$sdl" "$SDL3_REAL" || die "$label: bundled SDL3 does not match the fixed SDL3"
  readelf -d "$sdl" | grep -q 'Library soname: \[libSDL3.so.0\]' || die "$label: SDL3 SONAME is not libSDL3.so.0"
  strings_file="$WORK_DIR/.verify-sdl3-strings.$$"
  strings "$sdl" > "$strings_file"
  for needle in "${SDL_REQUIRED_STRINGS[@]}"; do
    if ! grep -qF -- "$needle" "$strings_file"; then
      rm -f "$strings_file"
      die "$label: SDL3 lacks required Linux HIDAPI/backend feature ($needle missing)"
    fi
  done
  rm -f "$strings_file"

  files_file="$WORK_DIR/.verify-files.$$"
  find "$dir" -type f -print0 > "$files_file"
  while IFS= read -r -d '' f; do
    if ! readelf -h "$f" >/dev/null 2>&1; then
      continue
    fi
    max="$(objdump -T "$f" 2>/dev/null | grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sed 's/^GLIBC_//' | sort -Vu | tail -n 1 || true)"
    if [ -n "$max" ]; then
      if [ "$(printf '%s\n%s\n' "$max" "2.38" | sort -V | tail -n 1)" != "2.38" ]; then
        rm -f "$files_file"
        die "$label: $(basename "$f") requires GLIBC_${max}, above the 2.38 ceiling"
      fi
      if [ -z "$overall_max" ] || [ "$(printf '%s\n%s\n' "$overall_max" "$max" | sort -V | tail -n 1)" != "$overall_max" ]; then
        overall_max="$max"
      fi
    fi
  done < "$files_file"
  rm -f "$files_file"
  [ -n "$overall_max" ] || die "$label: no GLIBC symbol versions found in bundled ELF files"
  VERIFY_MAX_GLIBC="$overall_max"
}

echo "package_appimage: verifying staged AppDir"
verify_appdir "$APPDIR" "staged AppDir"
staged_max_glibc="$VERIFY_MAX_GLIBC"
echo "package_appimage: staged GLIBC ceiling ok (max GLIBC_${staged_max_glibc}), SDL3 HIDAPI/backends ok"

# Obtain and extract appimagetool.
mkdir -p "$TOOLS_DIR" "$OUT_DIR"
if [ ! -x "$APPIMAGETOOL" ]; then
  echo "package_appimage: downloading appimagetool ${APPIMAGETOOL_VERSION}"
  download_file "$APPIMAGETOOL_URL" "$APPIMAGETOOL"
  chmod +x "$APPIMAGETOOL"
fi
if [ -n "${APPIMAGETOOL_SHA256:-}" ]; then
  printf '%s  %s\n' "$APPIMAGETOOL_SHA256" "$APPIMAGETOOL" | sha256sum -c - >/dev/null 2>&1 || die "appimagetool SHA-256 mismatch for $APPIMAGETOOL"
fi
rm -rf "$TOOLS_DIR/extract"
mkdir -p "$TOOLS_DIR/extract"
( cd "$TOOLS_DIR/extract" && "$APPIMAGETOOL" --appimage-extract >/dev/null 2>&1 ) || die "failed to extract appimagetool"
[ -x "$EXTRACTED_TOOL/AppRun" ] || die "extracted appimagetool AppRun is missing"

rm -f "$OUT"
echo "package_appimage: building $OUT"
( cd "$EXTRACTED_TOOL" && ARCH=x86_64 ./AppRun "$APPDIR" "$OUT" ) > "$WORK_DIR/appimage-build.log" 2>&1 || {
  cat "$WORK_DIR/appimage-build.log" >&2
  die "appimagetool failed"
}
[ -x "$OUT" ] || die "AppImage was not produced at $OUT"

# Verify the final AppImage by extracting it and re-running all checks.
rm -rf "$WORK_DIR/extract-check"
mkdir -p "$WORK_DIR/extract-check"
( cd "$WORK_DIR/extract-check" && "$OUT" --appimage-extract >/dev/null 2>&1 ) || die "could not extract final AppImage for verification"
EXTRACTED_APP="$WORK_DIR/extract-check/squashfs-root"
verify_appdir "$EXTRACTED_APP" "final AppImage"
final_max_glibc="$VERIFY_MAX_GLIBC"
echo "package_appimage: final AppImage GLIBC ceiling ok (max GLIBC_${final_max_glibc}), SDL3 HIDAPI/backends ok"

cp "$APPDIR/usr/share/doc/mad3recomp/README_LINUX.txt" "$OUT_DIR/README_LINUX.txt"
APPIMAGE_SHA="$(sha256sum "$OUT" | awk '{print $1}')"
README_SHA="$(sha256sum "$OUT_DIR/README_LINUX.txt" | awk '{print $1}')"
SUMS_FILE="$OUT_DIR/SHA256SUMS-linux-${VERSION}.txt"
{
  echo "SHA-256 checksums - Madagascar 3 Recompiled ${LINUX_TAG}"
  echo
  echo "${APPIMAGE_SHA}  mad3recomp-x86_64.AppImage"
  echo "${README_SHA}  README_LINUX.txt"
} > "$SUMS_FILE"

echo "APPIMAGE_OK version=${VERSION} appimage=${OUT} sha256=${APPIMAGE_SHA} readme_sha256=${README_SHA} max_glibc=${final_max_glibc} sdl3_hidapi=hidraw+libudev+libusb"
