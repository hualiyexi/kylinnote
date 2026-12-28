; Compile with Unicode Inno Setup 6. Define AppVersion, SourceDir, OutputDir
; and SetupInfoDir explicitly via ISCC /D arguments (see build-windows.ps1).
#ifndef AppVersion
  #error AppVersion must be defined - pass it via /DAppVersion=<X.Y.Z>
#endif
#ifndef SourceDir
  #error SourceDir must point to the windeployqt output directory
#endif
#ifndef OutputDir
  #error OutputDir must point to the artifact directory
#endif
#ifndef SetupInfoDir
  #error SetupInfoDir must point to the directory holding the setup install-info.json
#endif

[Setup]
AppId={{DEAE89C0-8AFD-48CE-9440-843413ED60FA}
AppName=麒麟备忘录
AppVersion={#AppVersion}
AppVerName=麒麟备忘录 {#AppVersion}
AppPublisher=KylinList
; Display name follows the brand, but {app}, AppId, group and uninstall key must stay
; byte-identical to previous installs so upgrades never migrate to a new folder.
DefaultDirName={localappdata}\Programs\KylinList
DefaultGroupName=KylinList
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename=KylinList-{#AppVersion}-Windows-x64-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=kylinlist.ico
UninstallDisplayIcon={app}\kylinlist.exe
CloseApplications=yes
RestartApplications=no
SetupLogging=yes

[Languages]
Name: "chinesesimplified"; MessagesFile: "{#SourcePath}\ChineseSimplified.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked

[Files]
; SourceDir carries the portable install-info.json and kylinlist-updater.exe; exclude
; install-info.json so installed copies get the setup identity below (variant "setup").
; Do not bulk-delete {app} on install: users may place custom branding/ overrides there.
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "install-info.json"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SetupInfoDir}\install-info.json"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\KylinList"; Filename: "{app}\kylinlist.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\KylinList"; Filename: "{app}\kylinlist.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
; Silent updates are driven by kylinlist-updater.exe: it waits for the old process and
; single-instance lock, runs Setup with /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOCANCEL
; /SP- /DIR=<installDir>, waits for the Setup process to exit, verifies install-info.json,
; releases the lock and only then relaunches {app}\kylinlist.exe. Keep skipifsilent so a
; silent update never starts a second instance ahead of the helper's lock release.
Filename: "{app}\kylinlist.exe"; Description: "Launch KylinList"; Flags: nowait postinstall skipifsilent

; No user data directories appear in [Files] or [UninstallDelete]. In particular
; the SQLite database in LocalAppData is preserved across uninstall/reinstall.
; Autostart remains an explicit in-app preference, not an installer default.
[Code]
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Command: String;
  InstalledExe: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    InstalledExe := '"' + ExpandConstant('{app}\kylinlist.exe') + '"';
    if RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run',
      'KylinList', Command) then
    begin
      // Do not remove another portable installation's user preference.
      if Pos(Lowercase(InstalledExe), Lowercase(Command)) = 1 then
        RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'KylinList');
    end;
  end;
end;
