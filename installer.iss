#define MyAppName "Tipply to StreamElements Bridge"
#define MyAppVersion "1.0.1"
#define MyAppPublisher "mvjlo"
#define MyAppURL "https://github.com/mvjlo/tipply-streamelements-bridge"

[Setup]
AppId={{8F4E3C2B-7B41-4F9A-9D1E-3B6A2C1E0A11}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={commonappdata}\obs-studio\plugins\tipply-streamelements-bridge
UsePreviousAppDir=no
DisableDirPage=yes
DisableProgramGroupPage=yes
DirExistsWarning=no
LicenseFile=LICENSE
SetupIconFile=assets\icon.ico
OutputDir=release
OutputBaseFilename=tipply-streamelements-bridge-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible

[Languages]
Name: "polish"; MessagesFile: "compiler:Languages\Polish.isl"

[InstallDelete]
Type: files; Name: "{code:GetLegacyObsPath}\obs-plugins\64bit\tipply-streamelements-bridge.dll"
Type: files; Name: "{code:GetLegacyObsPath}\tipply-streamelements-bridge.dll"

[Files]
Source: "build_x64\Release\tipply-streamelements-bridge.dll"; DestDir: "{app}"; Flags: ignoreversion

[Code]
function GetLegacyObsPath(Param: String): String;
var
  ObsDir: String;
begin
  if RegQueryStringValue(HKLM, 'SOFTWARE\OBS Studio', '', ObsDir) and (ObsDir <> '') then
    Result := ObsDir
  else
    Result := ExpandConstant('{autopf}\obs-studio');
end;
