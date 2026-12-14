#!/usr/bin/env bash
# ============================================================================
#  build.sh - Build Dynamic Wallpapers (Daemon + UI + Setup) via CMake + Ninja.
#  Outputs:
#    dist/DynamicWallpapers-portable/ (DynamicWallpapers.exe, DynamicWallpapersUI.exe, portable.mode, themes/)
#    dist/DynamicWallpapers-portable.zip
#    dist/DynamicWallpapers-portable.exe (single-file self-contained portable)
#    dist/DynamicWallpapersSetup.exe (installable setup)
#
#  Copies sources to D:/DynamicWallpapers_build because MinGW windres.exe
#  cannot reliably handle non-ASCII source paths, then copies outputs to dist/.
#  Usage: bash build/build.sh  (set DW_BUILD_TESTS=ON to also compile test targets)
#  Requirements: D:\mingw64 (g++, windres, objdump, cmake, ninja) and Python + Pillow.
# ============================================================================
set -euo pipefail

MINGW_BIN="/d/mingw64/bin"
CMAKE="$MINGW_BIN/cmake.exe"
NINJA="$MINGW_BIN/ninja.exe"
CXX_WIN="D:/mingw64/bin/g++.exe"
RC_WIN="D:/mingw64/bin/windres.exe"
NINJA_WIN="D:/mingw64/bin/ninja.exe"
OBJDUMP="$MINGW_BIN/objdump.exe"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="/d/DynamicWallpapers_build"
BUILDW="D:/DynamicWallpapers_build"
SRC_STAGE="$BUILD/src_tree"
SRC_STAGEW="$BUILDW/src_tree"
CMAKE_OUT="$BUILD/out"
CMAKE_OUTW="$BUILDW/out"
DIST="$ROOT/dist"
DISTW="$(cd "$ROOT" && pwd -W)/dist"
DW_BUILD_TESTS="${DW_BUILD_TESTS:-OFF}"
PYTHON_WIN="${PYTHON_WIN:-$(python -c 'import sys; print(sys.executable.replace("\\", "/"))')}"

for tool in "$CMAKE" "$NINJA" "$OBJDUMP"; do
    if [ ! -x "$tool" ]; then
        echo "!! Required build tool missing: $tool" >&2
        exit 1
    fi
done

echo "==> Staging pure-ASCII source tree in $BUILD"
rm -rf "$BUILD"
mkdir -p "$SRC_STAGE/build" "$SRC_STAGE/src/ui_kit" "$SRC_STAGE/setup" "$SRC_STAGE/themes" "$DIST"

cp "$ROOT/CMakeLists.txt" "$ROOT/logo.png" "$SRC_STAGE/"
cp "$ROOT"/src/*.cpp "$ROOT"/src/*.h "$ROOT"/src/*.rc "$ROOT"/src/*.manifest "$SRC_STAGE/src/"
cp "$ROOT"/src/ui_kit/*.cpp "$ROOT"/src/ui_kit/*.h "$SRC_STAGE/src/ui_kit/"
cp "$ROOT"/setup/*.cpp "$ROOT"/setup/*.h "$ROOT"/setup/*.rc "$SRC_STAGE/setup/"
cp "$ROOT/build/make_icon.py" "$ROOT/build/pack_setup.py" "$SRC_STAGE/build/"
cp -r "$ROOT/themes/." "$SRC_STAGE/themes/"

if [ "$DW_BUILD_TESTS" = "ON" ] || [ "$DW_BUILD_TESTS" = "1" ]; then
    mkdir -p "$SRC_STAGE/tests"
    cp "$ROOT"/tests/*.cpp "$SRC_STAGE/tests/"
fi

echo "==> Configuring CMake + Ninja (Release, DW_BUILD_TESTS=$DW_BUILD_TESTS)"
"$CMAKE" -S "$SRC_STAGEW" -B "$CMAKE_OUTW" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER="$CXX_WIN" \
    -DCMAKE_RC_COMPILER="$RC_WIN" \
    -DCMAKE_MAKE_PROGRAM="$NINJA_WIN" \
    -DPython3_EXECUTABLE="$PYTHON_WIN" \
    -DDW_BUILD_SETUP=ON \
    -DDW_BUILD_PORTABLE=ON \
    -DDW_BUILD_TESTS="$DW_BUILD_TESTS"

echo "==> Building all targets with Ninja"
"$CMAKE" --build "$CMAKE_OUTW" --parallel

DAEMON_EXE="$CMAKE_OUT/DynamicWallpapers.exe"
UI_EXE="$CMAKE_OUT/DynamicWallpapersUI.exe"
SETUP_EXE="$CMAKE_OUT/DynamicWallpapersSetup.exe"
PORTABLE_EXE="$CMAKE_OUT/DynamicWallpapers-portable.exe"
APP_ICO="$CMAKE_OUT/generated_res/app.ico"

echo "==> Auditing DynamicWallpapers.exe PE import table (pure Win32: zero graphics/COM/Shell static DLLs)"
DLL_IMPORTS="$("$OBJDUMP" -p "$DAEMON_EXE" | grep -i "DLL Name:" || true)"
echo "$DLL_IMPORTS"
if echo "$DLL_IMPORTS" | grep -qiE "gdi32|gdiplus|d2d1|d3d11|dxgi|dcomp|dwrite|dwmapi|windowscodecs|uxtheme|imm32|propsys|winmm|comctl32|shell32|ole32|oleaut32|taskschd|libstdc|libwinpthread"; then
    echo "!! Forbidden graphics/UI/COM/Shell DLL detected in DynamicWallpapers.exe import table!" >&2
    exit 1
fi

echo "==> Packaging portable distribution in $DIST/DynamicWallpapers-portable"
PORTABLE_DIR="$DIST/DynamicWallpapers-portable"
PORTABLE_ZIP="$DIST/DynamicWallpapers-portable.zip"
rm -rf "$PORTABLE_DIR" "$PORTABLE_ZIP"
mkdir -p "$PORTABLE_DIR/themes"
cp "$DAEMON_EXE" "$PORTABLE_DIR/DynamicWallpapers.exe"
cp "$UI_EXE" "$PORTABLE_DIR/DynamicWallpapersUI.exe"
cp "$APP_ICO" "$PORTABLE_DIR/DynamicWallpapers-logo-v5.ico"
: > "$PORTABLE_DIR/portable.mode"
cp -r "$ROOT/themes/." "$PORTABLE_DIR/themes/"

python - "$DISTW/DynamicWallpapers-portable" "$DISTW/DynamicWallpapers-portable.zip" <<'PY'
import os
import sys
import zipfile

src_dir, out_zip = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    for root, _dirs, files in os.walk(src_dir):
        for fn in sorted(files):
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, os.path.dirname(src_dir))
            zf.write(full, rel)
PY

echo "==> Copying installer to $DIST/DynamicWallpapersSetup.exe"
cp "$SETUP_EXE" "$DIST/DynamicWallpapersSetup.exe"

echo "==> Copying single-file portable to $DIST/DynamicWallpapers-portable.exe"
cp "$PORTABLE_EXE" "$DIST/DynamicWallpapers-portable.exe"

echo
echo "==> Build complete"
ls -la \
    "$PORTABLE_DIR/DynamicWallpapers.exe" \
    "$PORTABLE_DIR/DynamicWallpapersUI.exe" \
    "$PORTABLE_ZIP" \
    "$DIST/DynamicWallpapers-portable.exe" \
    "$DIST/DynamicWallpapersSetup.exe"
