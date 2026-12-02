# DomeWarp

Spherical reprojection and warp for fulldome production and fisheye effects.
An OpenFX plug-in for DaVinci Resolve.

Converts between 2D, fisheye/fulldome, sphere-map and equirectangular
projections; rotates and offsets the image within dome space; and applies
radial lens warp.

Free software under the GPL v3 — use it for any work, paid or otherwise.

---

## Download

**[Latest release →](https://github.com/kaelalden/DomeWarp/releases/latest)**

| platform | requirements | GPU path |
|---|---|---|
| **macOS** | Apple Silicon only (`arm64`, no Intel, no universal) | Metal |
| **Windows** | x64 with an NVIDIA GPU (no Windows ARM64 yet) | CUDA |

DaVinci Resolve Studio 18 or newer. Without a supported GPU the plug-in still
works, but falls back to the CPU path and will not play back in real time.

Each release has one signed installer per platform:

- `DomeWarp-<version>-macOS.pkg`
- `DomeWarp-<version>-Windows-Setup.exe`

## Install

Quit Resolve first, then run the installer for your platform.

**macOS** — open the `.pkg` and follow the prompts. It installs
`DomeWarp.ofx.bundle` into `/Library/OFX/Plugins/` and asks for an
administrator password. The installer is signed and notarised, so Gatekeeper
should stay quiet.

**Windows** — run the Setup program and approve the administrator prompt. It
installs `DomeWarp.ofx.bundle` into
`C:\Program Files\Common Files\OFX\Plugins\`. The installer and the plug-in
DLL are both Authenticode-signed. To remove it, use Settings → Apps.

Then in Resolve: **Preferences → Video Plug-ins**, tick DomeWarp, save, and
**restart Resolve**. New plug-ins are only scanned at launch.

It then appears in three places:

- Edit page — Effects Library → OpenFX → Filters → Fulldome → DomeWarp
- Color page — Right-click a node → OpenFX → Fulldome → DomeWarp
- Fusion Node - Press shift + spacebar in the Fusion node graph and search "DomeWarp"


- Installed files: `DomeWarp.ofx.bundle` in the system OFX folder. The Windows
  installer also puts `LICENSE.txt` and the third-party notices in
  `C:\Program Files\Kael Alden\DomeWarp`. The macOS installer also removes
  Resolve's OFX plug-in cache so new controls appear. You can list the
  package contents on macOS with `pkgutil --payload-files <file>.pkg`.
- To uninstall on macOS, delete `/Library/OFX/Plugins/DomeWarp.ofx.bundle`.

**Windows GPU:** for the fastest rendering set Resolve's **Preferences →
Memory and GPU → GPU Processing Mode** to **CUDA**, not Auto or OpenCL. The
plug-in has no OpenCL path, so with OpenCL selected it renders on the CPU.



### If it does not appear

- Did you restart Resolve? Plug-ins are scanned once, at launch.
- Is it ticked in Preferences → Video Plug-ins?
- macOS: the bundle must be in the system `/Library/OFX/Plugins`, not
  `~/Library/OFX/Plugins`. Intel Macs are not supported and will not show it.
- Resolve caches plug-in parameters. The installers clear that cache, but if a
  new control is missing, quit Resolve and delete `.ofxinit` in
  `/Library/Application Support/Blackmagic Design/DaVinci Resolve/` (macOS) or
  `OFXPluginCache.xml` in `%APPDATA%\Blackmagic Design\DaVinci Resolve\Support`
  (Windows), then relaunch.
- Still stuck? See [Logging](#logging) to capture a diagnostic log.

### Equirectangular and stereo 360 footage

- **Equirect Stereo Layout** (Mono, Over/Under, Side by Side) and **Equirect
  Eye** (Left/Right) pull one eye out of a stacked or side-by-side stereo
  render. Over/Under takes the top half as the left eye; Side by Side takes
  the left half. These controls apply to the equirectangular input
  projections only.
- A single-eye 360 clip that carries 360 metadata can show up letterboxed in a
  square timeline. Set Project Settings → Image Scaling → Input Scaling to
  "Stretch frame to all corners" and leave Equirect Stereo Layout on Mono.


---
## Software is distributed AS-IS with no warranty whatsoever. Use at your own risk,
Kael Alden LLC assumes no risk. Also there is no manual or official documentation.
See license info below for details.
---




# Building from source

## Prerequisites

**macOS**

```sh
xcode-select --install    # Command Line Tools
brew install cmake        # or use the CMake app
```

Xcode also needs its **Metal Toolchain** component for the build-time shader
check (Xcode → Settings → Components, or
`xcodebuild -downloadComponent MetalToolchain`). Configure stops with an error
if the Metal compiler is not usable; `-DDW_ALLOW_NO_METAL=ON` skips the check.

**Windows** — Visual Studio 2022 or newer with the C++ workload, CMake 3.24+,
and the CUDA Toolkit for the GPU path. Windows 11 Smart App Control blocks
executables you build yourself, including the test programs, so developers
usually turn it off (it cannot be turned back on without resetting Windows).

The OpenFX SDK is fetched automatically on first configure, pinned to a
specific commit in `CMakeLists.txt`. No manual download.

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j8
```

That produces `build/DomeWarp.ofx.bundle`. The `POST_BUILD` bundle assembly
runs under any generator, including Xcode:

```sh
cmake -B build-xcode -G Xcode
open build-xcode/DomeWarp.xcodeproj
```

CMake detects nvcc via `check_language(CUDA)`. If it is present the CUDA path
is compiled in; if not, the build succeeds without it and falls back to the
CPU. The configure summary reports which paths are active.

When CUDA is on, a post-build step (`cmake/VerifyCudaPath.cmake`) fails the
build unless the CUDA branch is actually present in the binary — see
[Render paths](#render-paths) for why.

## Install a local build

```sh
sudo cmake --build build --target install-plugin        # macOS
cmake --build build --target install-plugin             # Windows, Admin shell
```

On macOS this also clears the quarantine flag. `sudo` is needed because
`/Library/OFX` is system-wide.

## Tests

```sh
cmake --build build --target test_core -j
ctest --test-dir build --output-on-failure
```

77 geometry assertions. They gate the release scripts — a failure blocks
packaging. `render_test` writes PPM contact sheets to the build directory,
useful for checking dome orientation and warp behaviour by eye.

## Architecture

### Render paths

Three implementations, one geometry. `dwMapPixel` in `DomeWarpCore.h` compiles
four ways — host C++, Metal, CUDA, and the unit tests — so a fix to the maths
cannot land on one path and miss another. What *is* duplicated is the sampling,
guide compositing and premultiply handling, once per path; those are the places
where the paths can drift. Keep new geometry in `DomeWarpCore.h`.

**Each platform has one GPU path.** macOS uses Metal, Windows uses CUDA.
Resolve decides which to ask for; the plug-in advertises whichever was compiled
in, and falls into the CPU loop only if the host asks for it. There is no way
to force one from the UI — to compare, comment out the corresponding
`desc.setSupports...Render(true)` call in `describe()`.

Metal shaders are verified at build time with `xcrun metal`, so a shader error
fails the build, and the plug-in compiles the shader source on the user's GPU
at first load. CUDA is compiled by nvcc, so its errors appear at build time
rather than at first render. The CUDA build targets sm_75, 86 and 89, plus
sm_120 (RTX 50-series) when the toolkit is 12.8 or newer. A GPU without native
code falls back to PTX JIT, which fails if the driver is older than the
toolkit that produced the PTX.

`VerifyCudaPath.cmake` exists because `DW_ENABLE_CUDA` was once absent from the
compile definitions for `DomeWarpPlugin.cpp`. The CUDA branch was silently
preprocessed out; the build and link were clean and only runtime behaviour
revealed it. The guard greps the binary for a marker string and fails the build
if it is missing. **Apply the same pattern to any GPU path added in future.**

### Bundle layout

macOS and Windows ship as separate downloads. The OFX bundle format can hold
several platform folders side by side, but the binaries still have to be
compiled on each platform.

| platform | bundle folder | install path |
|---|---|---|
| macOS (arm64 only) | `Contents/MacOS` | `/Library/OFX/Plugins` |
| Windows | `Contents/Win64` | `C:\Program Files\Common Files\OFX\Plugins` |

There is no Linux distribution target yet. If anyone would like to develop and 
test one, by all means go for it!



### Versioning

Bump `project(DomeWarp VERSION x.y.z)` in `CMakeLists.txt` and nothing else. It
drives the log banner, the OFX plug-in version, and the install check. The OFX
version matters: Resolve caches parameter descriptors, so adding or removing a
control without bumping it means the change will not appear in the Inspector.

### Logging

`dwLog` always writes failures. `dwTrace` is quiet unless `DW_LOG=1` is set in
the environment. Set it before launching Resolve when filing a bug.

---

## Contributing

Issues and pull requests are welcome. A few things that make review quick:

- Geometry changes go in `DomeWarpCore.h` so all four compilation paths get
  them, and come with assertions in the test suite.
- Run `ctest` before opening the PR.
- Always specify which platform and GPU you tested on.

Contributions are accepted under the GPL v3.

## Releasing

Maintainer-only; both scripts run tests, verify the binary, and package.

```sh
./scripts/releaseDomeWarp-mac.sh      # signs, notarises, staples, builds .pkg, zips, installs
./scripts/releaseDomeWarp-win.sh      # builds, verifies CUDA path, signs, builds Setup .exe, zips, installs
```

Output lands in `dist/`. The published release assets are the two installers
(`.pkg` and `-Setup.exe`); the `.zip` files are intermediates and are not
published.

Useful flags on the macOS script while iterating:

| flag | effect |
|---|---|
| `--no-notarize` | sign but skip the round trip to Apple |
| `--no-sign` | unsigned build; fine locally, not for distribution |
| `--no-install` | package only, leave `/Library/OFX/Plugins` alone |
| `--keep-build` | reuse the existing `build-release` directory |
| `--no-pkg` | skip the signed `.pkg` installer (zip only) |

Signing and notarisation need your own Apple Developer credentials. Everything
else — configure, build, tests, packaging — works without them.

The Windows script takes `--no-install`, `--keep-build`, `--no-sign` (skip
Azure signing) and `--no-installer` (skip the Inno Setup installer).
Installing needs an Administrator shell.

<details>
<summary>One-time macOS signing setup</summary>

1. Create a **Developer ID Application** certificate, install it in your login
   keychain, and confirm with `security find-identity -v -p codesigning`.
2. Create an app-specific password at appleid.apple.com, then store notary
   credentials in the keychain:
   ```sh
   xcrun notarytool store-credentials "DomeWarp" \
        --apple-id "you@example.com" --team-id "TEAMID" --password "xxxx-xxxx-xxxx-xxxx"
   ```
3. For the `.pkg` installer, also create a **Developer ID Installer**
   certificate (separate from the Application one) and confirm with
   `security find-identity -v | grep "Developer ID Installer"`.
4. Copy `scripts/release.config.example` to `scripts/release.config` and fill in
   the identity strings and profile name. **That file is gitignored — do not
   commit it.**

Without signing and notarisation, macOS will refuse to load the plug-in on any
machine other than the one that built it.

</details>

<details>
<summary>One-time Windows signing setup</summary>

1. Install Inno Setup 6, the Windows SDK (for `signtool.exe`), and the Azure
   Trusted Signing client tools (`Azure.CodeSigning.Dlib.dll` plus a
   `metadata.json` naming your signing account and certificate profile).
2. Copy `scripts/release.config.example` to `scripts/release.config` and set
   `DW_AZURE_DLIB` and `DW_AZURE_METADATA`. `signtool.exe` and `ISCC.exe` are
   found automatically in their usual locations. **That file is gitignored —
   do not commit it.**
3. Put the Azure service principal in the environment —
   `AZURE_TENANT_ID`, `AZURE_CLIENT_ID`, `AZURE_CLIENT_SECRET` — and start Git
   Bash from that same shell. Keep the secret outside this repository.

Without signing, Windows 11 Smart App Control will refuse to load the plug-in
on machines that have it turned on.

</details>

---

## Licence

Copyright © 2026 Kael Alden LLC.

DomeWarp is free software, licensed under the
[GNU General Public License v3.0](LICENSE). You may use it for any purpose,
including commercial and paid production work, without restriction or fee.

If you distribute DomeWarp or a modified version, you must do so under the GPL
and make the complete corresponding source available to recipients.

"DomeWarp" and the DomeWarp logo are trademarks of Kael Alden LLC and are not
licensed under the GPL. Forks and modified versions must use a different name
and may not imply endorsement.

Third-party licences are listed in
[`packaging/THIRD-PARTY-LICENCES.txt`](packaging/THIRD-PARTY-LICENCES.txt).
