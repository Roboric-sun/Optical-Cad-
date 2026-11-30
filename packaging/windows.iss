#ifndef AppVersion
  #error AppVersion must be supplied by the build
#endif

[Setup]
AppId={{901BD2B5-E011-46E4-A67E-7DBB6059AD57}
AppName=Optical CAD Zemax Test
AppVersion={#AppVersion}
AppPublisher=Roboric-sun
AppPublisherURL=https://github.com/Roboric-sun/Optical-Cad-
DefaultDirName={localappdata}\Programs\Optical CAD Zemax Test
DefaultGroupName=Optical CAD Zemax Test
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\artifacts
OutputBaseFilename=OpticalCAD-Setup-Windows-x64
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\bin\optical_cad.exe
CloseApplications=yes
SetupLogging=yes

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\release\*"; DestDir: "{app}"; Excludes: "*.zip"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Optical CAD Zemax Test"; Filename: "{app}\bin\optical_cad.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\Optical CAD Zemax Test"; Filename: "{app}\bin\optical_cad.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\bin\optical_cad.exe"; Description: "{cm:LaunchProgram,Optical CAD}"; Flags: nowait postinstall skipifsilent
