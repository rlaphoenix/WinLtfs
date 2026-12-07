#define MyAppName       "WinLtfs"
#ifndef MyAppVersion
#define MyAppVersion    "0.0.0"
#endif
; Numeric file version of setup.exe; a preview build (1.2.0.post39+g39cf753) passes its own.
#ifndef MyAppFileVersion
#define MyAppFileVersion MyAppVersion
#endif
#define MyAppId         "{61DAB44A-A9EF-4F07-BC82-F0D765A2DB8C}"
#define MyAppPublisher  "rlaphoenix"
#define MyAppURL        "https://github.com/rlaphoenix/WinLtfs"
#define WinFspMsi       "winfsp.msi"
; build.ps1 holds the WinFsp pin and passes its version
#ifndef WinFspMajor
  #error Build with build.ps1, which passes WinFspMajor and WinFspMinor
#endif
#define WinFspUpgradeCode "{5466A3D8-3AA1-4240-B6A0-3A051940A3EC}"
#define EnvKey          "SYSTEM\CurrentControlSet\Control\Session Manager\Environment"
#define EventSourceKey  "SYSTEM\CurrentControlSet\Services\EventLog\Application\WinLtfs"

[Setup]
AppId={{#MyAppId}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
VersionInfoVersion={#MyAppFileVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\{#MyAppName}
DisableProgramGroupPage=yes
DisableDirPage=auto
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\ltfs.exe
LicenseFile=LICENSE
OutputDir=Output
OutputBaseFilename={#MyAppName}-{#MyAppVersion}-setup
SetupIconFile=resources\drive-icons\icon1.ico
Compression=lzma2/ultra64
SolidCompression=yes
LZMAUseSeparateProcess=yes
WizardStyle=modern
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.18362
PrivilegesRequired=admin
ChangesEnvironment=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Files]
Source: "dist\*"; DestDir: "{app}"; Excludes: "*.pdb"; \
    Flags: recursesubdirs createallsubdirs ignoreversion
Source: "redist\{#WinFspMsi}"; DestDir: "{tmp}"; Check: WinFspNeeded

; Files that earlier versions installed and this one no longer ships
[InstallDelete]
Type: files; Name: "{app}\lib*.dll"
Type: files; Name: "{app}\zlib1.dll"
Type: files; Name: "{app}\winfsp-x64.dll"
Type: filesandordirs; Name: "{app}\drive-icons"
Type: files; Name: "{app}\licenses\GCC-Runtime-Library-Exception-3.1.txt"
Type: files; Name: "{app}\licenses\ICU-LICENSE.txt"
Type: files; Name: "{app}\licenses\MinGW-w64-runtime-COPYING.txt"
Type: files; Name: "{app}\licenses\libxml2-Copyright.txt"
Type: files; Name: "{app}\licenses\zlib-LICENSE.txt"

[Registry]
Root: HKLM; Subkey: "SOFTWARE\{#MyAppName}"; Flags: uninsdeletekeyifempty
Root: HKLM; Subkey: "SOFTWARE\{#MyAppName}"; ValueType: string; ValueName: "InstallDir"; \
    ValueData: "{app}"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\{#MyAppName}"; ValueType: string; ValueName: "Version"; \
    ValueData: "{#MyAppVersion}"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "{#EventSourceKey}"; ValueType: expandsz; ValueName: "EventMessageFile"; \
    ValueData: "{app}\winltfs.dll"; Flags: uninsdeletekey
Root: HKLM; Subkey: "{#EventSourceKey}"; ValueType: dword; ValueName: "TypesSupported"; \
    ValueData: "7"
Root: HKLM; Subkey: "{#EnvKey}"; ValueType: expandsz; ValueName: "Path"; \
    ValueData: "{olddata};{app}"; Check: NeedsAddPath

[Code]
var
  WinFspRestart: Boolean;

function WinFspNeeded: Boolean;
begin
  Result := not IsMsiProductInstalled('{#WinFspUpgradeCode}', PackVersionComponents({#WinFspMajor}, {#WinFspMinor}, 0, 0));
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
begin
  if (CurStep <> ssPostInstall) or not WinFspNeeded then
    Exit;
  WizardForm.StatusLabel.Caption := 'Installing WinFsp...';
  if not Exec('msiexec.exe', '/i "' + ExpandConstant('{tmp}\{#WinFspMsi}') + '" /qn /norestart', '',
              SW_HIDE, ewWaitUntilTerminated, Code) then
    Code := -1;
  if Code = 3010 then
    WinFspRestart := True
  else if Code <> 0 then
    SuppressibleMsgBox('WinFsp could not be installed (error ' + IntToStr(Code) + '). ' +
      'Mounting tapes needs it: install it from https://winfsp.dev.', mbError, MB_OK, IDOK);
end;

function NeedRestart: Boolean;
begin
  Result := WinFspRestart;
end;

function PathEntry(const Paths, Dir: String): Integer;
begin
  Result := Pos(';' + Uppercase(Dir) + ';', ';' + Uppercase(Paths) + ';');
end;

function RemovePathEntry(Paths: String; const Dir: String): String;
var
  P: Integer;
begin
  P := PathEntry(Paths, Dir);
  if P = 0 then
  begin
    Result := Paths;
    Exit;
  end;
  Paths := ';' + Paths + ';';
  Delete(Paths, P, Length(Dir) + 1);
  Result := Copy(Paths, 2, Length(Paths) - 2);
end;

function NeedsAddPath: Boolean;
var
  Paths: String;
begin
  Result := not RegQueryStringValue(HKLM, '{#EnvKey}', 'Path', Paths) or
    (PathEntry(Paths, ExpandConstant('{app}')) = 0);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Paths, Remaining: String;
begin
  if (CurUninstallStep <> usPostUninstall) or not RegQueryStringValue(HKLM, '{#EnvKey}', 'Path', Paths) then
    Exit;
  Remaining := RemovePathEntry(Paths, ExpandConstant('{app}'));
  if Remaining <> Paths then
    RegWriteExpandStringValue(HKLM, '{#EnvKey}', 'Path', Remaining);
end;
