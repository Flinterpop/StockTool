; Inno Setup script for StockTool.
; Build:  ISCC.exe /DAppVersion=0.12.0 installer\StockTool.iss
; Output: installer\Output\StockTool-<version>-setup.exe
;
; Installs to Program Files (per-machine) with Start-menu and optional
; desktop shortcuts. An installed copy keeps its config in
; %ProgramData%\StockTool (machine-wide; created here with Users modify), and
; moves one left in %APPDATA%\StockTool by an older version there on first run.
;
; Help > Check for updates in an installed copy downloads the next release's setup and runs it
; with /SILENT /SUPPRESSMSGBOXES /NORESTART /ALLUSERS /STOCKTOOLRESTART=1 once StockTool has
; closed (update::SetupArgs); the second [Run] entry starts StockTool again only then, never
; after an ordinary silent install (an admin deploying it).

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#define AppName "StockTool"
#define AppExe  "StockTool.exe"
#define RepoRoot ".."

[Setup]
AppId={{9B9E3C0E-3B7A-4F5B-9F0A-5C1E1D4E7A21}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=B. Graham
AppPublisherURL=https://github.com/Flinterpop/StockTool
AppSupportURL=https://github.com/Flinterpop/StockTool/issues
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
UninstallDisplayIcon={app}\{#AppExe}
OutputDir=Output
OutputBaseFilename={#AppName}-{#AppVersion}-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
LicenseFile=
SetupIconFile={#RepoRoot}\src\StockTool.ico
VersionInfoVersion={#AppVersion}
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "startup"; Description: "Start {#AppName} when I sign in"; GroupDescription: "Startup:"; Flags: unchecked

[Dirs]
; Every user of the machine shares one config; without Users modify only the
; first to run the app could save. Left in place on uninstall.
Name: "{commonappdata}\{#AppName}"; Permissions: users-modify; Flags: uninsneveruninstall

[Files]
; Only build output and documentation are packaged. No config file: the app
; writes a default one on first run.
Source: "{#RepoRoot}\build\Release\{#AppExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#RepoRoot}\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExe}"
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon
Name: "{userstartup}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: startup

[Run]
; An interactive install offers to start it; StockTool updating itself starts it again.
; runasoriginaluser: start it as the person who ran Setup, not the elevated account.
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent runasoriginaluser
Filename: "{app}\{#AppExe}"; Flags: nowait runasoriginaluser; Check: SelfUpdate

[Code]
// Setup was run by StockTool's own Check for updates (update::SetupArgs passes this).
function SelfUpdate: Boolean;
begin
  Result := ExpandConstant('{param:STOCKTOOLRESTART|0}') = '1';
end;
