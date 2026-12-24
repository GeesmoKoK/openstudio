; iscc /DAppVer=0.1.0 /DTree=<installed tree> /DOut=<output dir> openstudio.iss
[Setup]
AppId={{B1E7C0A9-53D4-4B0E-8E57-2A7D4C96F31B}
AppName=OpenStudio
AppVersion={#AppVer}
AppPublisherURL=https://github.com/GeesmoKoK/openstudio
DefaultDirName={autopf}\OpenStudio
DefaultGroupName=OpenStudio
UninstallFilesDir={app}\bin
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile=..\..\LICENSE
SetupIconFile=openstudio.ico
UninstallDisplayIcon={app}\bin\openstudio.exe
Compression=lzma2
SolidCompression=yes
OutputDir={#Out}
OutputBaseFilename=OpenStudio-{#AppVer}-x64-setup

[Files]
Source: "{#Tree}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion; Excludes: "vc_redist*.exe,\plugins\qmltooling,\plugins\generic"
Source: "..\..\LICENSE"; DestDir: "{app}"
Source: "..\..\THIRD-PARTY.md"; DestDir: "{app}"

[Tasks]
Name: desktopicon; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Icons]
Name: "{group}\OpenStudio"; Filename: "{app}\bin\openstudio.exe"
Name: "{autodesktop}\OpenStudio"; Filename: "{app}\bin\openstudio.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\bin\openstudio.exe"; Description: "{cm:LaunchProgram,OpenStudio}"; Flags: nowait postinstall
