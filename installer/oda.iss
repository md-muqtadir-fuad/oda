; Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
; Open Download Accelerator setup program (Inno Setup 6).  Build it with build-installer.bat,
; which builds Open Download Accelerator, collects the helper programs into bin\ and runs ISCC.
;
; I agree -> components -> options -> Install, for the current user only
; (no administrator rights), with yt-dlp, FFmpeg and Deno as optional parts.

#define AppName      "Open Download Accelerator"
#define AppVersion   "1.5.2"
#define AppPublisher "Big M Lab"
#define AppURL       "https://github.com/md-muqtadir-fuad/oda"

#define HaveYtdlp    FileExists(AddBackslash(SourcePath) + "bin\yt-dlp.exe")
#define HaveFfmpeg   FileExists(AddBackslash(SourcePath) + "bin\ffmpeg.exe")
#define HaveDeno     FileExists(AddBackslash(SourcePath) + "bin\deno.exe")

[Setup]
; never change AppId: it ties updates and the uninstaller to this program
AppId={{653FF13A-3EB4-4A0E-8CED-420BF4B7A2FD}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
DefaultDirName={localappdata}\Programs\{#AppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
LicenseFile=out\license.txt
OutputDir=out
OutputBaseFilename=Open-Download-Accelerator-Setup-{#AppVersion}
SetupIconFile=..\src\gui.ico
; made by build-pictures.py; transparent, so on white like the rest of the page
WizardSmallImageFile=pictures\corner-*.png
WizardImageFile=pictures\side-*.png
UninstallDisplayIcon={app}\oda-gui.exe
UninstallDisplayName={#AppName}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
; the window holds this mutex: setup and uninstall ask to close Open Download Accelerator first
; (the others: its name in version 1.4.0 and up to version 1.3.0)
AppMutex=OpenDownloadAcceleratorSingleInstance,OpenDownloadManagerSingleInstance,ULoaderWindowSingleInstance
CloseApplications=yes
VersionInfoVersion={#AppVersion}.0
VersionInfoCopyright=Copyright (C) 2026-2027 {#AppPublisher}. GNU GPL version 3

[Types]
Name: "full";   Description: "Everything (recommended)"
Name: "custom"; Description: "Choose what to install"; Flags: iscustom

[Components]
Name: "main";   Description: "Open Download Accelerator (window, command line and browser extension)"; Types: full custom; Flags: fixed
#if HaveYtdlp
Name: "ytdlp";  Description: "yt-dlp - videos from YouTube, Facebook, TikTok and 1800+ sites"; Types: full
#endif
#if HaveFfmpeg
Name: "ffmpeg"; Description: "FFmpeg - joins video and audio (1080p and higher), converts streams to MP4"; Types: full
#endif
#if HaveDeno
Name: "deno";   Description: "Deno - lets yt-dlp read YouTube in full quality"; Types: full
#endif

[Tasks]
Name: "browser";     Description: "Connect Open Download Accelerator to Chrome, Edge and Brave"
Name: "desktopicon"; Description: "Create a desktop icon"; Flags: unchecked
Name: "autostart";   Description: "Start Open Download Accelerator with Windows (in the notification area)"; Flags: unchecked

[InstallDelete]
; The program was called Open Download Manager in version 1.4.0 and U-loader before that.
; An update stays in the folder it was installed in (the browser loads the extension from
; there); these get new names.
Type: files; Name: "{app}\odm-gui.exe"
Type: files; Name: "{app}\odm.exe"
Type: files; Name: "{autoprograms}\Open Download Manager.lnk"
Type: files; Name: "{autodesktop}\Open Download Manager.lnk"
Type: files; Name: "{app}\uloader-gui.exe"
Type: files; Name: "{app}\uloader.exe"
Type: files; Name: "{autoprograms}\U-loader.lnk"
Type: files; Name: "{autodesktop}\U-loader.lnk"

[Files]
Source: "..\oda-gui.exe";         DestDir: "{app}"; Components: main; Flags: ignoreversion
Source: "..\oda.exe";             DestDir: "{app}"; Components: main; Flags: ignoreversion
Source: "..\extension\*";             DestDir: "{app}\extension"; Components: main; Flags: ignoreversion recursesubdirs
Source: "..\LICENSE";                 DestDir: "{app}"; DestName: "LICENSE.txt"; Components: main
Source: "..\THIRD_PARTY_NOTICES.md";  DestDir: "{app}"; Components: main
Source: "..\README.md";               DestDir: "{app}"; Components: main
Source: "..\CHANGELOG.md";            DestDir: "{app}"; Components: main
#if HaveYtdlp
Source: "bin\yt-dlp.exe";             DestDir: "{app}"; Components: ytdlp; Flags: ignoreversion
#endif
#if HaveFfmpeg
Source: "bin\ffmpeg.exe";             DestDir: "{app}"; Components: ffmpeg; Flags: ignoreversion
Source: "bin\ffmpeg-build.txt";       DestDir: "{app}"; Components: ffmpeg; Flags: ignoreversion skipifsourcedoesntexist
#endif
#if HaveDeno
Source: "bin\deno.exe";               DestDir: "{app}"; Components: deno; Flags: ignoreversion
#endif

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\oda-gui.exe"
Name: "{autodesktop}\{#AppName}";  Filename: "{app}\oda-gui.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "U-loader"; Flags: deletevalue
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "Open Download Manager"; Flags: deletevalue
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "{#AppName}"; \
    ValueData: """{app}\oda-gui.exe"" --tray"; Tasks: autostart; Flags: uninsdeletevalue

[Run]
; native messaging registration for the browser extension (per user)
Filename: "{app}\oda.exe"; Parameters: "--install"; Tasks: browser; Flags: runhidden; \
    StatusMsg: "Connecting Open Download Accelerator to your browsers..."
; connected from the window's settings or by hand before it had this name: connect again, its program file is new
Filename: "{app}\oda.exe"; Parameters: "--install"; Tasks: not browser; Flags: runhidden; Check: WasConnected
; Open Download Accelerator then shows how to add its browser extension (it cannot be added by a program)
Filename: "{app}\oda-gui.exe"; Description: "Start Open Download Accelerator and add it to your browser"; Flags: postinstall nowait skipifsilent
; a silent update started by Open Download Accelerator itself (/RESTARTAPP) starts it again, in the tray with /TRAY
Filename: "{app}\oda-gui.exe"; Flags: nowait; Check: RestartApp(False)
Filename: "{app}\oda-gui.exe"; Parameters: "--tray"; Flags: nowait; Check: RestartApp(True)

[UninstallRun]
Filename: "{app}\oda.exe"; Parameters: "--uninstall"; Flags: runhidden; RunOnceId: "DisconnectBrowsers"

[UninstallDelete]
; written by "oda --install"; the downloads and %APPDATA%\Open Download Accelerator are kept
Type: files; Name: "{app}\oda-host.json"
Type: files; Name: "{app}\odm-host.json"
Type: files; Name: "{app}\uloader-host.json"

[Code]
function WasConnected: Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\odm-host.json')) or FileExists(ExpandConstant('{app}\uloader-host.json'));
end;

{ Open Download Accelerator runs the setup of an update with /VERYSILENT /RESTARTAPP [/TRAY]
  and closes; the setup then starts it again the way it was. }
function HasParam(const Name: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), Name) = 0 then
      Result := True;
end;

function RestartApp(InTray: Boolean): Boolean;
begin
  Result := HasParam('/RESTARTAPP') and (HasParam('/TRAY') = InTray);
end;
