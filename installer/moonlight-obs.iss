; Moonlight OBS - Inno Setup 6 Installer Script
; Copyright (c) 2026 Tulantro LLC (Paragon Tweaks) - @TheTulantro @ParagonTweaks
; Licensed under GPL-3.0-or-later

#define MyAppName "Moonlight OBS"
#define MyAppPublisher "Paragon Tweaks"
#define MyAppURL "https://paragontweaks.net"
#define MyAppRepoURL "https://github.com/Paragon-Tweaks/moonlight-obs"
#define MyAppSupportURL "https://github.com/Paragon-Tweaks/moonlight-obs/issues"
#define MyAppUpdatesURL "https://github.com/Paragon-Tweaks/moonlight-obs/releases"

#ifndef MyAppVersion
  #define MyAppVersion "0.1.0"
#endif

#ifndef StageDir
  #define StageDir "..\dist\stage"
#endif

#ifndef OutputDirectory
  #define OutputDirectory "..\dist"
#endif

[Setup]
AppId={{B4E2D9A1-7C3F-4E8B-A192-6D4F8E3C9A10}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppSupportURL}
AppUpdatesURL={#MyAppUpdatesURL}
AppCopyright=Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
DefaultDirName={commonappdata}\obs-studio\plugins\moonlight-obs
DisableDirPage=yes
DisableProgramGroupPage=yes
UsePreviousAppDir=no
LicenseFile=..\LICENSE
OutputDir={#OutputDirectory}
OutputBaseFilename=MoonlightOBS-Setup-{#MyAppVersion}
SetupIconFile=..\assets\app.ico
UninstallDisplayIcon={app}\moonlight-obs.ico
UninstallDisplayName={#MyAppName} (OBS Studio Plugin)
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
MinVersion=10.0.17763
VersionInfoVersion={#MyAppVersion}.0
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription={#MyAppName} - Native Moonlight/Sunshine OBS Studio Plugin Setup
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}
CloseApplications=no
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "firewall"; Description: "Configure Windows Firewall rules for LAN discovery and low-latency UDP streaming"; GroupDescription: "Networking (Recommended):"

[Files]
Source: "{#StageDir}\bin\64bit\moonlight-obs.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "{#StageDir}\data\locale\en-US.ini"; DestDir: "{app}\data\locale"; Flags: ignoreversion
Source: "..\assets\app.ico"; DestDir: "{app}"; DestName: "moonlight-obs.ico"; Flags: ignoreversion

[Run]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (LAN & Stream)"""; Flags: runhidden; Tasks: firewall
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""Moonlight OBS (LAN & Stream)"" dir=in action=allow protocol=UDP localport=5353,47998-48010 profile=private,domain"; Flags: runhidden; Tasks: firewall

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Moonlight OBS (LAN & Stream)"""; Flags: runhidden; RunOnceId: "RemoveMoonlightObsFirewall"

[UninstallDelete]
Type: dirifempty; Name: "{app}\bin\64bit"
Type: dirifempty; Name: "{app}\bin"
Type: dirifempty; Name: "{app}\data\locale"
Type: dirifempty; Name: "{app}\data"
Type: dirifempty; Name: "{app}"

[Code]
function IsObsRunning(): Boolean;
var
  ResultCode: Integer;
begin
  Result := False;
  if Exec(ExpandConstant('{sys}\cmd.exe'),
          '/C tasklist /FI "IMAGENAME eq obs64.exe" 2>NUL | find /I "obs64.exe" >NUL',
          '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
  begin
    Result := (ResultCode = 0);
  end;
end;

function EnsureObsClosed(ActionLabel: String; IsSilent: Boolean): Boolean;
var
  Choice: Integer;
begin
  Result := True;
  while IsObsRunning() do
  begin
    if IsSilent then
    begin
      Result := False;
      Exit;
    end;
    Choice := MsgBox(
      'OBS Studio (obs64.exe) is currently running.' + #13#10 + #13#10 +
      'Please close OBS Studio before ' + ActionLabel + ' Moonlight OBS so the plugin DLL can be updated cleanly.' + #13#10 + #13#10 +
      'Click Retry once OBS Studio is closed, or Cancel to exit.',
      mbError, MB_RETRYCANCEL);
    if Choice = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
  end;
end;

function InitializeSetup(): Boolean;
begin
  Result := EnsureObsClosed('installing', WizardSilent());
end;

function InitializeUninstall(): Boolean;
begin
  Result := EnsureObsClosed('uninstalling', UninstallSilent());
end;
