; ESP32-S31 Audio Studio — Inno Setup 6 Per-User Installer Script (No Admin / No UAC)
; Build: iscc installer.iss  (after running .\build.ps1)

#define MyAppName      "ESP32-S31 Audio Studio"
#define MyAppVersion   "2.2.1"
#define MyAppPublisher "ESP32-S31 Audio Project"
#define MyAppExeName   "ESP32S31_Audio_Studio.exe"

[Setup]
AppId={{8F6D34C2-9A4B-4E15-B31F-7C2E5D9031B4}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={localappdata}\Programs\ESP32S31AudioStudio
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir=dist
OutputBaseFilename=ESP32S31_Audio_Studio_v{#MyAppVersion}_Setup_win64
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
CloseApplications=yes
AppMutex=Local\ESP32S31_Audio_Studio_SingleInstance

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional tasks:"
Name: "autostart";   Description: "Launch silently in system tray when Windows starts"; GroupDescription: "Additional tasks:"; Flags: unchecked

[Files]
Source: "ESP32S31_Audio_Studio.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "WebView2Loader.dll";        DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppName}";          Filename: "{app}\{#MyAppExeName}"
Name: "{group}\Uninstall {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}";    Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
; Matches HKCU\...\Run key used by in-app autostart toggle (and cleanly removed on uninstall)
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "ESP32S31AudioStudio"; ValueData: """{app}\{#MyAppExeName}"" --minimized"; Flags: uninsdeletevalue; Tasks: autostart
; Also remove Run value on uninstall even if user toggled autostart inside the app
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueName: "ESP32S31AudioStudio"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "Launch {#MyAppName}"; Flags: nowait postinstall skipifsilent

[Code]
function HasWebView2Runtime(): Boolean;
var
  ver: String;
begin
  Result :=
    RegQueryStringValue(HKLM64, 'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', ver) or
    RegQueryStringValue(HKLM,   'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', ver) or
    RegQueryStringValue(HKCU,   'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', ver);
end;

function InitializeSetup(): Boolean;
begin
  Result := True;
  if not HasWebView2Runtime() then
  begin
    MsgBox('Microsoft Edge WebView2 Runtime was not detected.' + #13#10 +
           'Windows 11 includes it by default; on older Windows 10 systems please install Edge WebView2 Runtime if the UI does not appear.',
           mbInformation, MB_OK);
  end;
end;
