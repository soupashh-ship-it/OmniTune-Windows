#ifndef MyAppVersion
  #define MyAppVersion "0.14.5"
#endif

[Setup]
AppId={{8D6B4F7C-4A92-4E21-B1E7-59D2E6F0E4A2}
AppName=OmniTune
AppVersion={#MyAppVersion}
AppVerName=OmniTune {#MyAppVersion}
AppPublisher=OmniTune
AppPublisherURL=https://github.com/soupashh-ship-it/OmniTune-Windows
AppSupportURL=https://github.com/soupashh-ship-it/OmniTune-Windows/issues
AppUpdatesURL=https://github.com/soupashh-ship-it/OmniTune-Windows/releases
DefaultDirName={localappdata}\Programs\OmniTune
DisableProgramGroupPage=yes
LicenseFile=..\LICENSE
OutputDir=..\dist
OutputBaseFilename=OmniTune-{#MyAppVersion}-setup
SetupIconFile=..\assets\app.ico
UninstallDisplayIcon={app}\OmniTune.exe
UninstallDisplayName=OmniTune
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
AppMutex=OmniTune.SingleInstance.Mutex
CloseApplications=yes
VersionInfoVersion={#MyAppVersion}.0
VersionInfoProductName=OmniTune Setup
VersionInfoProductVersion={#MyAppVersion}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "..\dist\OmniTune-{#MyAppVersion}-win64\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\OmniTune"; Filename: "{app}\OmniTune.exe"
Name: "{autodesktop}\OmniTune"; Filename: "{app}\OmniTune.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\OmniTune.exe"; Description: "{cm:LaunchProgram,OmniTune}"; Flags: nowait postinstall skipifsilent
