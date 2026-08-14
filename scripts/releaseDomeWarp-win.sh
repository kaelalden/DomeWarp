#!/usr/bin/env bash
#
# releaseDomeWarp-win.sh
#
# Produces a Windows release of DomeWarp and installs it locally. Run from
# Git Bash at the repository root, in a shell started as Administrator:
#
#   ./scripts/releaseDomeWarp-win.sh
#
# 64-bit only. Requires CMake, Visual Studio with the C++ workload, and the
# CUDA toolkit on PATH.
#
# Options:
#   --no-install    do not copy into the system OFX plug-ins folder
#   --keep-build    reuse the existing build directory
#
# Windows plug-in bundles are not code-signed: a plug-in folder is not subject
# to SmartScreen the way a downloaded installer is. If DomeWarp is ever
# shipped as an .exe installer, that is when an Authenticode certificate
# becomes necessary.
#
# The release is refused if nvcc is absent, if the geometry suite fails, or if
# the CUDA branch is missing from the built binary. That last check exists
# because the plug-in was once release-ready with the CUDA path preprocessed
# out: it loaded, rendered correctly, and ran entirely on the CPU.
#
set -euo pipefail
# ----------------------------------------------------------------- settings --
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

BUILD_DIR="build-release"
DIST_DIR="dist"
BUNDLE_NAME="DomeWarp.ofx.bundle"
INSTALL_DIR="/c/Program Files/Common Files/OFX/Plugins"
RESOLVE_CACHE_DIR="$APPDATA/Blackmagic Design/DaVinci Resolve/Support"
DO_INSTALL=1
KEEP_BUILD=0

for arg in "$@"; do
    case "$arg" in
        --no-install)  DO_INSTALL=0 ;;
        --keep-build)  KEEP_BUILD=1 ;;
        -h|--help)     sed -n '3,26p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) echo "unknown option: $arg" >&2; exit 1 ;;
    esac
done

VERSION="$(sed -n 's/^project(DomeWarp VERSION \([0-9][0-9.]*\).*/\1/p' CMakeLists.txt)"
[ -n "$VERSION" ] || { echo "!! could not read version from CMakeLists.txt" >&2; exit 1; }

echo "== DomeWarp $VERSION -- Windows release =="

command -v nvcc >/dev/null || {
    echo "!! nvcc is not on PATH; a release build must include the CUDA path." >&2
    exit 1; }

if [ "$DO_INSTALL" = "1" ] && ! net session >/dev/null 2>&1; then
    echo "!! installing needs an Administrator shell." >&2
    echo "   Start Git Bash with 'Run as administrator', or pass --no-install." >&2
    exit 1
fi

# -------------------------------------------------------------------- build --
[ "$KEEP_BUILD" = "1" ] || rm -rf "$BUILD_DIR"
cmake -B "$BUILD_DIR"
cmake --build "$BUILD_DIR" --config Release

echo "-- geometry suite"
ctest --test-dir "$BUILD_DIR" -C Release --output-on-failure

# ------------------------------------------------------------------- verify --
BUNDLE="$BUILD_DIR/$BUNDLE_NAME"
BIN="$BUNDLE/Contents/Win64/DomeWarp.ofx"
[ -f "$BIN" ] || { echo "!! no binary at $BIN" >&2; exit 1; }

grep -q "DomeWarpBuild:$VERSION" "$BIN" \
    || { echo "!! binary does not carry build tag $VERSION" >&2; exit 1; }
grep -q "DomeWarpCuda:enabled" "$BIN" \
    || { echo "!! binary has no CUDA branch -- DW_ENABLE_CUDA is not reaching the plug-in" >&2; exit 1; }
echo "-- verified: build tag $VERSION, CUDA branch present"

# ------------------------------------------------------------------ package --
STAGE="$BUILD_DIR/stage/DomeWarp-$VERSION-Windows"
rm -rf "$BUILD_DIR/stage"
mkdir -p "$STAGE"
cp -R "$BUNDLE" "$STAGE/"

# CRLF so the files open correctly in Notepad.
sed -e "s/__VERSION__/$VERSION/g" -e 's/$/\r/' \
    packaging/INSTALL-Windows.txt > "$STAGE/How To Install.txt"
sed 's/$/\r/' \
    packaging/THIRD-PARTY-LICENCES.txt > "$STAGE/Third-Party Licences.txt"

grep -q "__VERSION__" "$STAGE/How To Install.txt" \
    && { echo "!! __VERSION__ placeholder survived substitution" >&2; exit 1; }

mkdir -p "$DIST_DIR"
ZIP="$REPO_ROOT/$DIST_DIR/DomeWarp-$VERSION-Windows.zip"
rm -f "$ZIP"
( cd "$BUILD_DIR/stage" && cmake -E tar cf "$ZIP" --format=zip "DomeWarp-$VERSION-Windows" )

# ------------------------------------------------------------------ install --
if [ "$DO_INSTALL" = "1" ]; then
    echo "-- installing to $INSTALL_DIR"
    echo "   Quit DaVinci Resolve first, or it will keep the old binary loaded."
    mkdir -p "$INSTALL_DIR"
    rm -rf "$INSTALL_DIR/$BUNDLE_NAME"
    cp -R "$BUNDLE" "$INSTALL_DIR/"
    grep -q "DomeWarpBuild:$VERSION" \
        "$INSTALL_DIR/$BUNDLE_NAME/Contents/Win64/DomeWarp.ofx" \
        || { echo "!! installed binary does not carry the expected tag" >&2; exit 1; }
    rm -f "$RESOLVE_CACHE_DIR/OFXPluginCache.xml" \
          "$RESOLVE_CACHE_DIR/OFXPluginCacheV2.xml" 2>/dev/null || true
    echo "-- installed and verified; Resolve OFX descriptor cache cleared"
fi

echo
echo "== done =="
echo "   $ZIP"
