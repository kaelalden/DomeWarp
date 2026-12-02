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
#   --no-sign       skip code signing (local iteration only)
#   --no-installer  skip the Inno Setup installer (zip only)
#
# Signing uses Azure Trusted Signing through signtool and the Azure dlib. Smart
# App Control, on by default on many new Windows 11 PCs, refuses to load an
# unsigned plug-in DLL, so an unsigned release is not fit for distribution.
#
# One-time setup (nothing below is stored in the repository):
#
#   1. Install Inno Setup 6, the Windows SDK (for signtool.exe), and the Azure
#      Trusted Signing client tools (Azure.CodeSigning.Dlib.dll plus a
#      metadata.json that names your signing account and certificate profile).
#
#   2. Copy scripts/release.config.example to scripts/release.config and set the
#      Windows paths in it. That file is gitignored.
#
#   3. Provide the Azure service principal in the environment:
#         AZURE_TENANT_ID   AZURE_CLIENT_ID   AZURE_CLIENT_SECRET
#      Keep the secret outside this repository. For example, dot-source a
#      private PowerShell script that sets them, then start Git Bash from that
#      same PowerShell window so it inherits them.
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
DO_SIGN=1
DO_INSTALLER=1

for arg in "$@"; do
    case "$arg" in
        --no-install)  DO_INSTALL=0 ;;
        --keep-build)  KEEP_BUILD=1 ;;
        --no-sign)     DO_SIGN=0 ;;
        --no-installer) DO_INSTALLER=0 ;;
        -h|--help)     sed -n '3,41p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) echo "unknown option: $arg" >&2; exit 1 ;;
    esac
done

# Optional config (gitignored) for signing and installer tool locations.
DW_SIGNTOOL="${DW_SIGNTOOL:-}"
DW_AZURE_DLIB="${DW_AZURE_DLIB:-}"
DW_AZURE_METADATA="${DW_AZURE_METADATA:-}"
DW_TIMESTAMP_URL="${DW_TIMESTAMP_URL:-http://timestamp.acs.microsoft.com}"
DW_ISCC="${DW_ISCC:-}"
if [ -f scripts/release.config ]; then
    # shellcheck disable=SC1091
    . scripts/release.config
fi

die() { echo "!! $*" >&2; exit 1; }

# Native Windows tools take /switches. Git Bash and MSYS2 would rewrite those
# as paths, so turn argument conversion off for each native call and pass
# Windows-style paths explicitly.
winpath() { cygpath -w "$1"; }

sign_file() {
    MSYS2_ARG_CONV_EXCL='*' "$DW_SIGNTOOL" sign /v /fd SHA256 \
        /tr "$DW_TIMESTAMP_URL" /td SHA256 \
        /dlib "$(winpath "$DW_AZURE_DLIB")" \
        /dmdf "$(winpath "$DW_AZURE_METADATA")" \
        "$(winpath "$1")" \
        || die "signing failed: $1"
}

verify_file() {
    MSYS2_ARG_CONV_EXCL='*' "$DW_SIGNTOOL" verify /pa /q "$(winpath "$1")" \
        || die "signature verification failed: $1"
}

VERSION="$(sed -n 's/^project(DomeWarp VERSION \([0-9][0-9.]*\).*/\1/p' CMakeLists.txt)"
[ -n "$VERSION" ] || { echo "!! could not read version from CMakeLists.txt" >&2; exit 1; }

echo "== DomeWarp $VERSION -- Windows release =="

command -v nvcc >/dev/null || {
    echo "!! nvcc is not on PATH; a release build must include the CUDA path." >&2
    exit 1; }

if [ "$DO_SIGN" = "1" ]; then
    if [ -z "$DW_SIGNTOOL" ]; then
        DW_SIGNTOOL="$(ls -d "/c/Program Files (x86)/Windows Kits/10/bin/"*/x64/signtool.exe 2>/dev/null | sort -V | tail -1 || true)"
    fi
    [ -n "$DW_SIGNTOOL" ] && [ -f "$DW_SIGNTOOL" ] \
        || die "signtool.exe not found. Install the Windows SDK, or set DW_SIGNTOOL in scripts/release.config. (--no-sign skips signing.)"
    [ -n "$DW_AZURE_DLIB" ] && [ -f "$DW_AZURE_DLIB" ] \
        || die "Azure.CodeSigning.Dlib.dll not found. Set DW_AZURE_DLIB in scripts/release.config."
    [ -n "$DW_AZURE_METADATA" ] && [ -f "$DW_AZURE_METADATA" ] \
        || die "Trusted Signing metadata.json not found. Set DW_AZURE_METADATA in scripts/release.config."
    for v in AZURE_TENANT_ID AZURE_CLIENT_ID AZURE_CLIENT_SECRET; do
        [ -n "${!v:-}" ] || die "$v is not set. Load your Azure signing credentials into the environment, then start Git Bash from that same window."
    done
    echo "-- signing: signtool + Azure Trusted Signing"
else
    echo "!! --no-sign: this build is UNSIGNED and not fit for distribution." >&2
fi

if [ "$DO_INSTALLER" = "1" ]; then
    if [ -z "$DW_ISCC" ]; then
        for c in "$(cygpath -u "${LOCALAPPDATA:-/nonexistent}" 2>/dev/null)/Programs/Inno Setup 6/ISCC.exe" \
                 "/c/Program Files (x86)/Inno Setup 6/ISCC.exe" \
                 "/c/Program Files/Inno Setup 6/ISCC.exe"; do
            [ -f "$c" ] && { DW_ISCC="$c"; break; }
        done
    fi
    [ -n "$DW_ISCC" ] && [ -f "$DW_ISCC" ] \
        || die "Inno Setup 6 (ISCC.exe) not found. Install it, or set DW_ISCC in scripts/release.config. (--no-installer skips the installer.)"
fi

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

if [ "$DO_SIGN" = "1" ]; then
    echo "-- signing DomeWarp.ofx"
    sign_file "$BIN"
    verify_file "$BIN"
    grep -q "DomeWarpBuild:$VERSION" "$BIN" \
        || { echo "!! build tag missing after signing" >&2; exit 1; }
    echo "-- signed and verified"
fi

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

# ---------------------------------------------------------------- installer --
SETUP=""
if [ "$DO_INSTALLER" = "1" ]; then
    echo "-- building installer"
    SETUP_BASE="DomeWarp-$VERSION-Windows-Setup"
    SETUP="$REPO_ROOT/$DIST_DIR/$SETUP_BASE.exe"
    rm -f "$SETUP"
    MSYS2_ARG_CONV_EXCL='*' "$DW_ISCC" \
        "/DAppVersion=$VERSION" \
        "/DSourceBundleDir=$(winpath "$REPO_ROOT/$BUNDLE")" \
        "/DRepoDir=$(winpath "$REPO_ROOT")" \
        "/DOutputDir=$(winpath "$REPO_ROOT/$DIST_DIR")" \
        "/DOutputBaseFilename=$SETUP_BASE" \
        "$(winpath "$REPO_ROOT/packaging/installer.iss")" \
        || die "Inno Setup compile failed"
    [ -f "$SETUP" ] || die "installer not produced at $SETUP"
    if [ "$DO_SIGN" = "1" ]; then
        echo "-- signing installer"
        sign_file "$SETUP"
        verify_file "$SETUP"
        echo "-- installer signed and verified"
    else
        echo "!! installer is UNSIGNED." >&2
    fi
fi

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
if [ -n "$SETUP" ]; then echo "   $SETUP"; fi
