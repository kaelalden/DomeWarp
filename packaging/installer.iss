; ==========================================================================
; DomeWarp -- Windows installer
; ==========================================================================
; Compiled by Inno Setup 6 (ISCC.exe), normally from
; scripts/releaseDomeWarp-win.sh, which passes every product value in as a
; /D define so CMakeLists.txt stays the single source of truth for the
; version.
;
; Manual test compile:
;   ISCC.exe /DAppVersion=0.11.0 ^
;            /DSourceBundleDir=C:\path\to\build-release\DomeWarp.ofx.bundle ^
;            /DRepoDir=C:\path\to\DomeWarp ^
;            packaging\installer.iss
;
; The installer carries the GPL text and the third-party notices, and shows
; no separate licence agreement page: DomeWarp is GPL-3.0 and nothing here
; restricts that.
; ==========================================================================

#ifndef AppName
  #define AppName "DomeWarp"
#endif
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef AppPublisher
  #define AppPublisher "Kael Alden"
#endif
#ifndef AppPublisherURL
  #define AppPublisherURL "https://github.com/kaelalden/DomeWarp"
#endif

; The built, signed bundle directory (DomeWarp.ofx.bundle).
#ifndef SourceBundleDir
  #define SourceBundleDir "..\build-release\DomeWarp.ofx.bundle"
#endif
; Repository root, for LICENSE and the third-party notices.
#ifndef RepoDir
  #define RepoDir ".."
#endif
#ifndef OutputDir
  #define OutputDir "..\dist"
#endif
#ifndef OutputBaseFilename
  #define OutputBaseFilename AppName + "-" + AppVersion + "-Windows-Setup"
#endif


[Setup]
; AppId is the permanent identity Windows uses to tell an upgrade from a
; fresh install. NEVER change it once a release has shipped.
AppId={{F8276F9D-1F9E-4C33-A783-0B82F9A3EB14}

AppName={#AppName}
AppVersion={#AppVersion}
VersionInfoVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppPublisherURL}
AppSupportURL={#AppPublisherURL}
AppUpdatesURL={#AppPublisherURL}

; The plug-in goes to the system OFX folder; {app} only holds the licence
; files, so there is nothing for the user to choose.
DefaultDirName={autopf}\{#AppPublisher}\{#AppName}
DisableDirPage=yes
DisableProgramGroupPage=yes

OutputDir={#OutputDir}
OutputBaseFilename={#OutputBaseFilename}

Compression=lzma2
SolidCompression=yes
WizardStyle=modern

; 64-bit Windows only. x64os also excludes Windows on ARM, where the plug-in
; has no build.
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os

; Writing to Program Files\Common Files needs administrator rights.
PrivilegesRequired=admin

; Resolve keeps the old plug-in loaded while it is open. Let Windows offer to
; close it rather than failing on a locked file.
CloseApplications=yes

UninstallDisplayIcon={uninstallexe}
UninstallDisplayName={#AppName} {#AppVersion}


[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"


[InstallDelete]
; Remove any previous copy first so no stale files survive an upgrade.
Type: filesandordirs; Name: "{commoncf64}\OFX\Plugins\DomeWarp.ofx.bundle"
; Resolve caches OFX parameter descriptors; a stale cache hides new controls.
Type: files; Name: "{userappdata}\Blackmagic Design\DaVinci Resolve\Support\OFXPluginCache.xml"
Type: files; Name: "{userappdata}\Blackmagic Design\DaVinci Resolve\Support\OFXPluginCacheV2.xml"


[Files]
; Installs to:  C:\Program Files\Common Files\OFX\Plugins\DomeWarp.ofx.bundle\
Source: "{#SourceBundleDir}\*"; \
    DestDir: "{commoncf64}\OFX\Plugins\DomeWarp.ofx.bundle"; \
    Flags: ignoreversion recursesubdirs createallsubdirs

Source: "{#RepoDir}\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "{#RepoDir}\packaging\THIRD-PARTY-LICENCES.txt"; DestDir: "{app}"; \
    DestName: "Third-Party Licences.txt"; Flags: ignoreversion
