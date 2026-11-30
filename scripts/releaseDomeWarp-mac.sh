#!/usr/bin/env bash
#
# releaseDomeWarp-mac.sh
#
# Produces a signed, notarised, stapled macOS release of DomeWarp and installs
# it locally. Run from the repository root:
#
#   ./scripts/releaseDomeWarp-mac.sh
#
# Apple Silicon only. Intel is not supported.
#
# Options:
#   --no-sign       build and package unsigned (implies --no-notarize)
#   --no-notarize   sign but skip notarisation (fast iteration)
#   --no-install    do not copy into /Library/OFX/Plugins
#   --keep-build    reuse the existing build directory
#   --no-pkg        skip the .pkg installer (zip only)
#
# One-time setup, before the first signed release:
#
#   1. Join the Apple Developer Program and create a
#      "Developer ID Application" certificate. Install it in your login
#      keychain. Confirm it is there with:
#         security find-identity -v -p codesigning
#
#   2. Create an app-specific password at appleid.apple.com, then store
#      notarisation credentials in the keychain:
#         xcrun notarytool store-credentials "DomeWarp" \
#              --apple-id "you@example.com" \
#              --team-id  "YOURTEAMID" \
#              --password "abcd-efgh-ijkl-mnop"
#
#   3. Copy scripts/release.config.example to scripts/release.config and fill
#      in your identity and profile name. That file is gitignored; do not
#      commit it.
#
#   4. For the .pkg installer, also create a "Developer ID Installer"
#      certificate (a different certificate from the Application one) and set
#      DW_INSTALLER_IDENTITY in scripts/release.config. Confirm it is there
#      with:  security find-identity -v | grep "Developer ID Installer"
#
set -euo pipefail

# ----------------------------------------------------------------- settings --
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

BUILD_DIR="build-release"
DIST_DIR="dist"
BUNDLE_NAME="DomeWarp.ofx.bundle"
INSTALL_DIR="/Library/OFX/Plugins"
RESOLVE_CACHE="/Library/Application Support/Blackmagic Design/DaVinci Resolve/.ofxinit"

DO_SIGN=1
DO_NOTARIZE=1
DO_INSTALL=1
DO_PKG=1
KEEP_BUILD=0
ARCHS="arm64"          # Apple Silicon only; Intel is not a target

for arg in "$@"; do
    case "$arg" in
        --no-sign)     DO_SIGN=0; DO_NOTARIZE=0 ;;
        --no-notarize) DO_NOTARIZE=0 ;;
        --no-install)  DO_INSTALL=0 ;;
        --no-pkg)      DO_PKG=0 ;;
        --keep-build)  KEEP_BUILD=1 ;;
        -h|--help)     sed -n '3,40p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) echo "Unknown option: $arg" >&2; exit 2 ;;
    esac
done

# Optional config file holding the signing identity and notary profile.
DW_SIGN_IDENTITY="${DW_SIGN_IDENTITY:-}"
DW_NOTARY_PROFILE="${DW_NOTARY_PROFILE:-}"
DW_INSTALLER_IDENTITY="${DW_INSTALLER_IDENTITY:-}"
if [[ -f scripts/release.config ]]; then
    # shellcheck disable=SC1091
    source scripts/release.config
fi

# --------------------------------------------------------------- formatting --
BOLD=$'\033[1m'; DIM=$'\033[2m'; RED=$'\033[31m'; GRN=$'\033[32m'; YLW=$'\033[33m'; OFF=$'\033[0m'
step() { echo; echo "${BOLD}==> $*${OFF}"; }
ok()   { echo "    ${GRN}ok${OFF}  $*"; }
warn() { echo "    ${YLW}warning${OFF}  $*"; }
die()  { echo; echo "${RED}error${OFF}  $*" >&2; exit 1; }

# ---------------------------------------------------------------- preflight --
step "Preflight"

[[ "$(uname -s)" == "Darwin" ]] || die "This script only runs on macOS."

for tool in cmake xcrun ditto codesign; do
    command -v "$tool" >/dev/null 2>&1 || die "'$tool' not found in PATH."
done
if [[ $DO_PKG -eq 1 ]]; then
    for tool in pkgbuild productbuild pkgutil plutil; do
        command -v "$tool" >/dev/null 2>&1 || die "'$tool' not found in PATH."
    done
fi
ok "required tools present"

VERSION="$(sed -n 's/^project(DomeWarp VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"
[[ -n "$VERSION" ]] || die "Could not read the version from CMakeLists.txt."
ok "version $VERSION"

if [[ $DO_SIGN -eq 1 ]]; then
    [[ -n "$DW_SIGN_IDENTITY" ]] || die \
"No signing identity configured.
    Set DW_SIGN_IDENTITY in scripts/release.config, or re-run with --no-sign.
    List available identities with:  security find-identity -v -p codesigning"

    security find-identity -v -p codesigning | grep -qF "$DW_SIGN_IDENTITY" || die \
"Signing identity not found in the keychain:
      $DW_SIGN_IDENTITY
    Available identities:
$(security find-identity -v -p codesigning | sed 's/^/      /')"
    ok "signing identity found"

    if [[ $DO_PKG -eq 1 ]]; then
        [[ -n "$DW_INSTALLER_IDENTITY" ]] || die \
"No installer signing identity configured.
    Set DW_INSTALLER_IDENTITY in scripts/release.config (a \"Developer ID
    Installer\" certificate), or re-run with --no-pkg.
    Check for it with:  security find-identity -v | grep 'Developer ID Installer'"

        # Installer certificates are not code-signing certificates, so they are
        # not listed by '-p codesigning'; use the default policy.
        security find-identity -v | grep -qF "$DW_INSTALLER_IDENTITY" || die \
"Installer identity not found in the keychain:
      $DW_INSTALLER_IDENTITY"
        ok "installer identity found"
    fi

    if [[ $DO_NOTARIZE -eq 1 ]]; then
        [[ -n "$DW_NOTARY_PROFILE" ]] || die \
"No notary profile configured.
    Set DW_NOTARY_PROFILE in scripts/release.config, or re-run with --no-notarize.
    Create one with:  xcrun notarytool store-credentials \"DomeWarp\" ..."
        ok "notary profile '$DW_NOTARY_PROFILE'"
    fi
else
    warn "building UNSIGNED. Gatekeeper will block this on other machines."
fi

# -------------------------------------------------------------------- build --
step "Configure and build (Apple Silicon)"

[[ $KEEP_BUILD -eq 1 ]] || rm -rf "$BUILD_DIR"
cmake -B "$BUILD_DIR" \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_ARCHITECTURES="$ARCHS" \
      -DDOMEWARP_BUILD_TESTS=ON >/dev/null
cmake --build "$BUILD_DIR" -j"$(sysctl -n hw.ncpu)" >/dev/null
ok "built"

BUNDLE="$BUILD_DIR/$BUNDLE_NAME"
BINARY="$BUNDLE/Contents/MacOS/DomeWarp.ofx"
[[ -f "$BINARY" ]] || die "Expected binary not found at $BINARY"

echo "    ${DIM}$(lipo -archs "$BINARY" 2>/dev/null || echo 'unknown')${OFF}"

# -------------------------------------------------------------------- tests --
step "Tests"
# A release that cannot pass its own geometry suite should not be shipped.
ctest --test-dir "$BUILD_DIR" --output-on-failure >/dev/null || die "Tests failed. Refusing to release."
ok "geometry suite passed"

# --------------------------------------------------------------------- sign --
if [[ $DO_SIGN -eq 1 ]]; then
    step "Code signing"
    # Sign inside out: the binary first, then the bundle around it. --deep is
    # deprecated and unreliable, so do it explicitly.
    codesign --force --options runtime --timestamp \
             --sign "$DW_SIGN_IDENTITY" "$BINARY"
    codesign --force --options runtime --timestamp \
             --sign "$DW_SIGN_IDENTITY" "$BUNDLE"
    codesign --verify --strict --verbose=2 "$BUNDLE" 2>&1 | sed 's/^/    /'
    ok "signed with hardened runtime and secure timestamp"
fi

# ---------------------------------------------------------------- notarise --
if [[ $DO_NOTARIZE -eq 1 ]]; then
    step "Notarisation"
    NOTARY_ZIP="$BUILD_DIR/DomeWarp-notarize.zip"
    rm -f "$NOTARY_ZIP"
    # ditto --keepParent preserves the bundle structure and extended attributes.
    ditto -c -k --keepParent "$BUNDLE" "$NOTARY_ZIP"
    echo "    submitting to Apple, this usually takes a few minutes..."
    xcrun notarytool submit "$NOTARY_ZIP" \
          --keychain-profile "$DW_NOTARY_PROFILE" \
          --wait 2>&1 | sed 's/^/    /'
    ok "notarised"

    step "Stapling"
    # Stapling embeds the ticket so Gatekeeper does not need to be online.
    # Some bundle types are refused; that is not fatal, it just means the first
    # launch on an offline machine will fail its check.
    if xcrun stapler staple "$BUNDLE" 2>&1 | sed 's/^/    /'; then
        xcrun stapler validate "$BUNDLE" 2>&1 | sed 's/^/    /'
        ok "ticket stapled"
    else
        warn "stapling failed. The build is still notarised, but Gatekeeper will
             need network access to verify it on the end user's machine."
    fi
fi

# ------------------------------------------------------------------ package --
step "Packaging"

STAGE="$BUILD_DIR/stage/DomeWarp-$VERSION-macOS"
rm -rf "$BUILD_DIR/stage"
mkdir -p "$STAGE"

cp -R "$BUNDLE" "$STAGE/"

# Version-stamp the end user install guide.
sed "s/__VERSION__/$VERSION/g" packaging/INSTALL-macOS.txt > "$STAGE/How To Install.txt"
cp packaging/THIRD-PARTY-LICENCES.txt "$STAGE/Third-Party Licences.txt"

mkdir -p "$DIST_DIR"
ZIP="$DIST_DIR/DomeWarp-$VERSION-macOS.zip"
rm -f "$ZIP"
ditto -c -k --keepParent "$STAGE" "$ZIP"
ok "$ZIP  ($(du -h "$ZIP" | cut -f1 | tr -d ' '))"

# ---------------------------------------------------------------------- pkg --
PKG=""
if [[ $DO_PKG -eq 1 ]]; then
    step "Installer package (.pkg)"

    PKG_ROOT="$BUILD_DIR/pkgroot"
    PKG_SCRIPTS="$BUILD_DIR/pkgscripts"
    PKG_PLIST="$BUILD_DIR/pkg-components.plist"
    PKG_COMPONENT="$BUILD_DIR/DomeWarp-component.pkg"
    PKG="$DIST_DIR/DomeWarp-$VERSION-macOS.pkg"

    rm -rf "$PKG_ROOT" "$PKG_SCRIPTS" "$PKG_PLIST" "$PKG_COMPONENT" "$PKG"
    mkdir -p "$PKG_ROOT" "$PKG_SCRIPTS" "$DIST_DIR"

    # Use the signed, stapled bundle exactly as it stands.
    ditto "$BUNDLE" "$PKG_ROOT/$BUNDLE_NAME"

    # Resolve caches OFX parameter descriptors; clear that cache on install so
    # new controls show up. Runs as root after the files are in place.
    cat > "$PKG_SCRIPTS/postinstall" <<EOS
#!/bin/sh
rm -f "$RESOLVE_CACHE" 2>/dev/null
exit 0
EOS
    chmod 755 "$PKG_SCRIPTS/postinstall"

    # By default the Installer "relocates" a bundle to wherever it finds an
    # existing copy (for example a build folder on a developer's machine) and
    # refuses to replace a bundle with the same or newer version. Always
    # install to /Library/OFX/Plugins and always overwrite. The component plist
    # is written out rather than generated with 'pkgbuild --analyze', which does
    # not recognise a .ofx.bundle as a bundle.
    cat > "$PKG_PLIST" <<EOP
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<array>
    <dict>
        <key>BundleHasStrictIdentifier</key>
        <false/>
        <key>BundleIsRelocatable</key>
        <false/>
        <key>BundleIsVersionChecked</key>
        <false/>
        <key>BundleOverwriteAction</key>
        <string>upgrade</string>
        <key>RootRelativeBundlePath</key>
        <string>$BUNDLE_NAME</string>
    </dict>
</array>
</plist>
EOP
    plutil -lint "$PKG_PLIST" >/dev/null || die "Generated component plist is invalid."

    pkgbuild --root "$PKG_ROOT" \
             --component-plist "$PKG_PLIST" \
             --identifier "com.kaelalden.domewarp.installer" \
             --version "$VERSION" \
             --install-location "$INSTALL_DIR" \
             --scripts "$PKG_SCRIPTS" \
             "$PKG_COMPONENT" >/dev/null
    ok "component package built"

    if [[ $DO_SIGN -eq 1 ]]; then
        productbuild --package "$PKG_COMPONENT" \
                     --sign "$DW_INSTALLER_IDENTITY" --timestamp \
                     "$PKG" >/dev/null
        pkgutil --check-signature "$PKG" 2>&1 | sed 's/^/    /'
        ok "installer signed"
    else
        productbuild --package "$PKG_COMPONENT" "$PKG" >/dev/null
        warn "installer is UNSIGNED. Not fit for distribution."
    fi

    if [[ $DO_NOTARIZE -eq 1 ]]; then
        echo "    submitting installer to Apple, this usually takes a few minutes..."
        PKG_LOG="$BUILD_DIR/pkg-notarize.log"
        xcrun notarytool submit "$PKG" \
              --keychain-profile "$DW_NOTARY_PROFILE" \
              --wait > "$PKG_LOG" 2>&1 || true
        sed 's/^/    /' "$PKG_LOG"
        grep -q "status: Accepted" "$PKG_LOG" || die \
"Installer notarisation was not accepted. See the log above; fetch details with:
    xcrun notarytool log <submission-id> --keychain-profile $DW_NOTARY_PROFILE"
        ok "installer notarised"

        xcrun stapler staple "$PKG" 2>&1 | sed 's/^/    /'
        xcrun stapler validate "$PKG" 2>&1 | sed 's/^/    /'
        ok "installer ticket stapled"
    fi

    ok "$PKG  ($(du -h "$PKG" | cut -f1 | tr -d ' '))"
fi

# ------------------------------------------------------------------ install --
if [[ $DO_INSTALL -eq 1 ]]; then
    step "Installing locally"

    if pgrep -x "Resolve" >/dev/null 2>&1; then
        warn "DaVinci Resolve is running. It will keep the old binary loaded until
             you quit and relaunch it."
    fi

    echo "    ${DIM}sudo is needed because $INSTALL_DIR is system-wide${OFF}"
    sudo mkdir -p "$INSTALL_DIR"
    sudo rm -rf "${INSTALL_DIR:?}/$BUNDLE_NAME"
    sudo cp -R "$BUNDLE" "$INSTALL_DIR/"
    sudo xattr -dr com.apple.quarantine "$INSTALL_DIR/$BUNDLE_NAME" 2>/dev/null || true
    # Resolve caches OFX parameter descriptors; a stale cache hides new controls.
    sudo rm -f "$RESOLVE_CACHE" 2>/dev/null || true
    ok "installed to $INSTALL_DIR/$BUNDLE_NAME"

    if [[ -f "$INSTALL_DIR/$BUNDLE_NAME/Contents/MacOS/DomeWarp.ofx" ]]; then
        if strings "$INSTALL_DIR/$BUNDLE_NAME/Contents/MacOS/DomeWarp.ofx" \
           | grep -q "DomeWarpBuild:$VERSION"; then
            ok "verified: installed binary is build $VERSION"
        else
            warn "installed binary does not carry build tag DomeWarpBuild:$VERSION"
        fi
    fi
fi

# ------------------------------------------------------------------ summary --
echo
echo "${BOLD}Done.${OFF}"
echo "  version    $VERSION"
echo "  archs      $(lipo -archs "$BINARY" 2>/dev/null || echo unknown)"
echo "  signed     $([[ $DO_SIGN -eq 1 ]] && echo yes || echo 'NO - not fit for distribution')"
echo "  notarised  $([[ $DO_NOTARIZE -eq 1 ]] && echo yes || echo no)"
echo "  release    $ZIP"
if [[ -n "$PKG" ]]; then echo "  installer  $PKG"; fi
if [[ $DO_INSTALL -eq 1 ]]; then echo "  installed  $INSTALL_DIR/$BUNDLE_NAME"; fi
echo
echo "  Relaunch DaVinci Resolve to pick up the new build."
echo
