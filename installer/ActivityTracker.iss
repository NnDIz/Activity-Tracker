#define AppName "Activity Tracker"
#define AppVersion "0.1.0"
#define AppPublisher "NnDIz"
#define AppExeName "Activity Tracker.exe"

[Setup]
AppId={{A8F5A1D4-9C36-4B4C-8E1B-1C7F8A2D6E91}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={localappdata}\Programs\Activity Tracker
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesInstallIn64BitMode=x64
OutputDir=..\artifacts
OutputBaseFilename=ActivityTracker-Setup-{#AppVersion}-win-x64
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\{#AppExeName}
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional shortcuts:"; Flags: unchecked
Name: "startup"; Description: "Start Activity Tracker when I sign in to Windows"; GroupDescription: "Additional shortcuts:"; Flags: unchecked

[Files]
Source: "..\publish\win-x64\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Activity Tracker"; Filename: "{app}\{#AppExeName}"
Name: "{autodesktop}\Activity Tracker"; Filename: "{app}\{#AppExeName}"; Tasks: desktopicon
Name: "{userstartup}\Activity Tracker"; Filename: "{app}\{#AppExeName}"; Parameters: "--background"; Tasks: startup

[Run]
Filename: "{app}\{#AppExeName}"; Description: "Launch Activity Tracker"; Flags: nowait postinstall skipifsilent
