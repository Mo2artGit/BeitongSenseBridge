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
Name: "autostart"; Description: "Start {#MyAppName} automatically at Windows logon (elevated, no UAC prompt)"; GroupDescription: "Startup:"; Flags: unchecked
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

function ResolveSystemRootPath(const RawPath: String): String;
var
  Lower: String;
begin
  Result := RawPath;
  Lower := LowerCase(RawPath);
  if Pos('\systemroot\', Lower) = 1 then
    Result := ExpandConstant('{win}\') + Copy(RawPath, Length('\systemroot\') + 1, MaxInt)
  else if Pos('system32\', Lower) = 1 then
    Result := ExpandConstant('{win}\') + RawPath;
end;

function IsKernelServicePresent(const ServiceName: String): Boolean;
var
  ImagePath: String;
  Resolved: String;
begin
  Result := False;
  if not RegQueryStringValue(HKLM, 'SYSTEM\CurrentControlSet\Services\' + ServiceName, 'ImagePath', ImagePath) then
    Exit;
  Resolved := ResolveSystemRootPath(Trim(ImagePath));
  Result := FileExists(Resolved);
end;

function IsHidHideInstalled: Boolean;
begin
  Result := IsKernelServicePresent('HidHide') or
            RegKeyExists(HKLM, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{01E0AB21-D1CC-42B4-9DFF-84FFE4F26DAF}');
end;

function IsUsbIpInstalled: Boolean;
begin
  // usbip2_ude.sys resides in System32\DriverStore\FileRepository\..., NOT System32\drivers\.
  // Also check the USBip Uninstall key so we never trigger USBip's nested upgrade/uninstall hang.
  Result := IsKernelServicePresent('usbip2_ude') or
            RegKeyExists(HKLM64, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{199505b0-b93d-4521-a8c7-897818e0205a}_is1') or
            RegKeyExists(HKLM32, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{199505b0-b93d-4521-a8c7-897818e0205a}_is1');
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
  // Freshly installed kernel drivers (HidHide / usbip-win2) may require a reboot
  // to activate their PnP interfaces cleanly.
  if (DriverName = 'HidHide') or (DriverName = 'usbip-win2') then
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
  I: Integer;
begin
  // Request graceful shutdown first so BeitongSenseBridge cleanly restores HidHide
  // and unplugs the virtual DualSense before we replace the executable.
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/IM {#MyAppExeName}', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  for I := 1 to 10 do
  begin
    Sleep(250);
    if Exec(ExpandConstant('{sys}\cmd.exe'), '/C tasklist /FI "IMAGENAME eq {#MyAppExeName}" | find /I "{#MyAppExeName}" >NUL', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) and (ResultCode <> 0) then
      Break;
  end;
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/IM {#MyAppExeName} /F', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(200);
  Result := '';
end;

function InitializeSetup: Boolean;
begin
  InstallHidHide := not IsHidHideInstalled;
  InstallUsbIp := not IsUsbIpInstalled;
  DriverRebootRequired := False;
  Result := True;
end;
