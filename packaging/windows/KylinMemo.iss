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
AppId={{21778A2B-5424-42E8-9396-C0E9FAEC8A73}
AppName=麒麟备忘录
AppVersion={#AppVersion}
AppVerName=麒麟备忘录 {#AppVersion}
AppPublisher=KylinMemo
; The renamed product is a separate application: its own AppId, install directory,
; group and uninstall entry keep installations independent so they can coexist
; without overwriting or removing each other. Keep these identities stable for
; future KylinMemo updates.
DefaultDirName={localappdata}\Programs\KylinMemo
DefaultGroupName=KylinMemo
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename=KylinMemo-{#AppVersion}-Windows-x64-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=kylinmemo.ico
UninstallDisplayIcon={app}\kylinmemo.exe
CloseApplications=yes
RestartApplications=no
SetupLogging=yes

[Languages]
Name: "chinesesimplified"; MessagesFile: "{#SourcePath}\ChineseSimplified.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked

[Files]
; SourceDir carries the portable install-info.json and kylinmemo-updater.exe; exclude
; install-info.json so installed copies get the setup identity below (variant "setup").
; Do not bulk-delete {app} on install: users may place custom branding/ overrides there.
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "install-info.json"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SetupInfoDir}\install-info.json"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\KylinMemo"; Filename: "{app}\kylinmemo.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\KylinMemo"; Filename: "{app}\kylinmemo.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
; Silent updates are driven by kylinmemo-updater.exe: it waits for the old process and
; single-instance lock, runs Setup with /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOCANCEL
; /SP- /DIR=<installDir>, waits for the Setup process to exit, verifies install-info.json,
; releases the lock and only then relaunches {app}\kylinmemo.exe. Keep skipifsilent so a
; silent update never starts a second instance ahead of the helper's lock release.
Filename: "{app}\kylinmemo.exe"; Description: "Launch KylinMemo"; Flags: nowait postinstall skipifsilent

; No user data directories appear in [Files] or [UninstallDelete]. In particular
; the SQLite database in LocalAppData is preserved across uninstall/reinstall.
; Setup itself registers no autostart entry: login autostart is app-managed only
; (HKCU Run). As an application default, the first normal run of this installed
; "setup" variant enables it once; a user who turns it off in settings is not
; opted back in. The uninstall code below removes only the app-managed Run value
; that points at this installation.
[Code]
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Command: String;
  InstalledExe: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    InstalledExe := '"' + ExpandConstant('{app}\kylinmemo.exe') + '"';
    if RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run',
      'KylinMemo', Command) then
    begin
      // Do not remove another portable installation's user preference.
      if Pos(Lowercase(InstalledExe), Lowercase(Command)) = 1 then
        RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'KylinMemo');
    end;
  end;
end;
