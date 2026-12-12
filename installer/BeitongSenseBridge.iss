#define MyAppName "BeitongSenseBridge"
#define MyAppVersion "1.0.0"
#define MyAppPublisher "BeitongSenseBridge"
#define MyAppURL "https://github.com/Mo2artGit/BeitongSenseBridge"
#define MyAppExeName "BeitongSenseBridge.exe"

#ifndef SourceRoot
  #define SourceRoot ".."
#endif
#ifndef BuildDir
  #define BuildDir "..\build"
#endif
#ifndef PrereqDir
  #define PrereqDir "..\build\prerequisites"
#endif

[Setup]
AppId={{8D4F6A21-7C39-4E58-9B12-4F8C2A9E7130}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
LicenseFile={#SourceRoot}\LICENSE
OutputDir={#BuildDir}
OutputBaseFilename=BeitongSenseBridge-Setup-{#MyAppVersion}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
CloseApplications=force
RestartApplications=no
UninstallDisplayIcon={app}\{#MyAppExeName}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "autostart"; Description: "Start {#MyAppName} automatically at Windows logon (elevated, no UAC prompt)"; GroupDescription: "Startup:"
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "Additional shortcuts:"; Flags: unchecked

[Files]
Source: "{#BuildDir}\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceRoot}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceRoot}\installer\THIRD_PARTY_LICENSES.txt"; DestDir: "{app}"; Flags: ignoreversion
; Bundled signed driver installers are extracted to {tmp} only when missing and deleted after setup
Source: "{#PrereqDir}\HidHide_1.5.230_x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall; Check: NeedsHidHide
Source: "{#PrereqDir}\USBip-0.9.8.0-x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall; Check: NeedsUsbIp

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\Uninstall {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
; Install HidHide driver silently if missing
Filename: "{tmp}\HidHide_1.5.230_x64.exe"; Parameters: "/quiet /norestart"; StatusMsg: "Installing HidHide driver (required to prevent double controller input)..."; Check: NeedsHidHide; Flags: waituntilterminated; AfterInstall: CheckDriverRestartNeeded('HidHide')
; Install usbip-win2 client/UDE driver silently if missing
Filename: "{tmp}\USBip-0.9.8.0-x64.exe"; Parameters: "/VERYSILENT /COMPONENTS=main,client /SUPPRESSMSGBOXES /NORESTART /SP-"; StatusMsg: "Installing usbip-win2 virtual USB driver (required for DualSense emulation)..."; Check: NeedsUsbIp; Flags: waituntilterminated; AfterInstall: CheckDriverRestartNeeded('usbip-win2')
; Register elevated logon task if selected (eliminates UAC prompts on startup/reconnect)
Filename: "{sys}\schtasks.exe"; Parameters: "/Create /TN ""BeitongSenseBridge"" /TR ""\""{app}\{#MyAppExeName}\"""" /SC ONLOGON /RL HIGHEST /F"; StatusMsg: "Configuring elevated logon startup..."; Tasks: autostart; Flags: runhidden waituntilterminated
; Launch immediately after setup if no reboot is needed
Filename: "{app}\{#MyAppExeName}"; Description: "Launch {#MyAppName} now"; Flags: nowait postinstall skipifsilent; Check: not NeedsRebootAfterInstall

[UninstallRun]
Filename: "{sys}\taskkill.exe"; Parameters: "/IM {#MyAppExeName} /F"; Flags: runhidden; RunOnceId: "KillBSB"
Filename: "{sys}\schtasks.exe"; Parameters: "/Delete /TN ""BeitongSenseBridge"" /F"; Flags: runhidden; RunOnceId: "DelBSBTask"

[Code]
var
  InstallHidHide: Boolean;
  InstallUsbIp: Boolean;
  DriverRebootRequired: Boolean;

function IsHidHideInstalled: Boolean;
begin
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\HidHide') and
            FileExists(ExpandConstant('{sys}\drivers\HidHide.sys'));
end;

function IsUsbIpInstalled: Boolean;
begin
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\usbip2_ude') and
            FileExists(ExpandConstant('{sys}\drivers\usbip2_ude.sys'));
end;

function NeedsHidHide: Boolean;
begin
  Result := InstallHidHide;
end;

function NeedsUsbIp: Boolean;
begin
  Result := InstallUsbIp;
end;

procedure CheckDriverRestartNeeded(DriverName: String);
begin
  // Freshly installed kernel drivers (especially HidHide) generally require a reboot
  // to attach cleanly to existing HID/XInput device stacks.
  if DriverName = 'HidHide' then
    DriverRebootRequired := True;
end;

function NeedsRebootAfterInstall: Boolean;
begin
  Result := DriverRebootRequired;
end;

function NeedRestart: Boolean;
begin
  Result := DriverRebootRequired;
end;

function PrepareToInstall(var NeedsRestartFlag: Boolean): String;
var
  ResultCode: Integer;
begin
  // Gracefully stop any running BeitongSenseBridge instance before replacing the binary
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/IM {#MyAppExeName}', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(400);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/IM {#MyAppExeName} /F', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Result := '';
end;

function InitializeSetup: Boolean;
begin
  InstallHidHide := not IsHidHideInstalled;
  InstallUsbIp := not IsUsbIpInstalled;
  DriverRebootRequired := False;
  Result := True;
end;
