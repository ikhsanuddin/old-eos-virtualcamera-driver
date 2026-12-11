; Installer for Canon Old EOS Camera Driver (Inno Setup 6). Build it with: .\build.ps1 -Installer
#define AppName "Canon Old EOS Camera Driver"
#define AppVersion "0.2.0"
#ifndef BuildDir
  #define BuildDir "..\out\build-Release"
#endif

[Setup]
AppId={{6C3B0E54-8F2A-4D7E-9B1C-2F5A7D9E4B10}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=old-eos-virtualcamera-driver
AppPublisherURL=https://github.com/ikhsanuddin/old-eos-virtualcamera-driver
; Frame Server loads the DLL as LocalService, which can read Program Files but not every custom folder.
DefaultDirName={autopf}\{#AppName}
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; MFCreateVirtualCamera needs Windows 11 22H2
MinVersion=10.0.22621
OutputDir=..\out\installer
OutputBaseFilename=old-eos-virtualcamera-driver-{#AppVersion}-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\assets\icon\app.ico
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\CanonOldEosCamera.exe
CloseApplications=yes
RestartApplications=no
; The autostart entry goes to the installing user's HKCU, same place the tray app's own toggle uses.
UsedUserAreasWarning=no
SetupLogging=yes

[InstallDelete]
; left behind by older script-based installs
Type: files; Name: "{app}\*.pdb"
; the control panel is replaced as a whole, so files an older version had don't linger
Type: filesandordirs; Name: "{app}\panel"

[Files]
Source: "{#BuildDir}\CanonOldEosCamera.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\CanonOldEosCameraSource.dll"; DestDir: "{app}"; Flags: ignoreversion regserver restartreplace uninsrestartdelete
; Control panel (WinUI 3) with its own copy of the Windows App SDK, so nothing else needs installing.
Source: "{#BuildDir}\panel\*"; DestDir: "{app}\panel"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#BuildDir}\vcamtest.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\ptptest.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[Dirs]
; Logs stay after uninstall.
Name: "{commonappdata}\{#AppName}\logs"; Flags: uninsneveruninstall

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "{#AppName}"; ValueData: """{app}\CanonOldEosCamera.exe"" --background"; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\{#AppName}"; Flags: uninsdeletekey dontcreatekey

[Run]
; LocalService (the media source) and users (the tray app) both write logs.
Filename: "{sys}\icacls.exe"; Parameters: """{commonappdata}\{#AppName}"" /grant *S-1-5-19:(OI)(CI)M *S-1-5-32-545:(OI)(CI)M"; Flags: runhidden
Filename: "{app}\CanonOldEosCamera.exe"; Parameters: "--background"; Description: "Start {#AppName} now (it sits in the system tray)"; Flags: nowait postinstall runasoriginaluser skipifsilent

[Code]
// The tray app holds the camera, the control panel holds its own files, and Frame Server keeps the DLL loaded.
// Stop all three so the files can be replaced or removed. Frame Server starts again by itself the next time an app
// opens a camera.
procedure StopAppAndFrameServer();
var
  rc: Integer;
begin
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM CanonOldEosCameraPanel.exe', '', SW_HIDE, ewWaitUntilTerminated, rc);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM CanonOldEosCamera.exe', '', SW_HIDE, ewWaitUntilTerminated, rc);
  Exec(ExpandConstant('{sys}\net.exe'), 'stop FrameServerMonitor /y', '', SW_HIDE, ewWaitUntilTerminated, rc);
  Exec(ExpandConstant('{sys}\net.exe'), 'stop FrameServer /y', '', SW_HIDE, ewWaitUntilTerminated, rc);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  StopAppAndFrameServer();
  Result := '';
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
    StopAppAndFrameServer();
end;
