#define MyAppName "WinControlBar"
#define MyAppVersion "11.22631.2612.2809"
#define MyAppPublisher "WinControlBar"
#define MyAppExeName "WinControlBar.exe"
#define PublishSrc "..\src\WinControlBar.App\bin\x64\Release\net10.0-windows10.0.22621.0\win-x64\publish"

[Setup]
AppId={{8D4F62C0-3B2E-4E9B-9A74-574342303230}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\publish
OutputBaseFilename=WinControlBar-Setup-{#MyAppVersion}-x64
Compression=lzma2/normal
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
SetupIconFile=..\WinControlBar.ico
UninstallDisplayIcon={app}\{#MyAppExeName}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional icons:"; Flags: unchecked
Name: "autostart"; Description: "Launch WinControlBar silently at Windows sign-in"; GroupDescription: "Startup:"; Flags: unchecked

[Files]
Source: "{#PublishSrc}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "WinControlBar"; ValueData: """{app}\{#MyAppExeName}"" --background"; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "Launch {#MyAppName}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[Code]
const
  ShellProc = 'ShellExperienceHost.exe';

procedure StopRunningInstance();
var
  rc: Integer;
  hookDll: String;
begin
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /T /IM WinControlBar.exe', '', SW_HIDE, ewWaitUntilTerminated, rc);
  hookDll := ExpandConstant('{app}\WinControlBar.Hook.dll');
  if FileExists(hookDll) then
    Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM ' + ShellProc, '', SW_HIDE, ewWaitUntilTerminated, rc);
  Sleep(1000);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  StopRunningInstance();
  Result := '';
end;

function InitializeUninstall(): Boolean;
begin
  StopRunningInstance();
  Result := True;
end;
