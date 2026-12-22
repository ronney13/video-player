; Instalador EXE do Video Player (Inno Setup 6).
;
; Gere com:
;   "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" installer\VideoPlayerSetup.iss
;
; Resultado: dist\VideoPlayerSetup.exe

#define MyAppName "Video Player"
#define MyAppVersion "0.3.7"
#define MyAppExeName "video_player.exe"

[Setup]
; AppId fixo: NUNCA mude, senão o Windows trata como outro programa.
AppId={{2b5f893a-080a-4166-ac65-10a34a9fad28}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher=Projeto Padrão
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExeName}
SetupIconFile=..\assets\app.ico
LicenseFile=..\LICENSE
WizardImageFile=..\assets\wizard.bmp
WizardSmallImageFile=..\assets\wizard-small.bmp
OutputDir=..\dist
OutputBaseFilename=VideoPlayerSetup
Compression=lzma2/ultra64
LZMAUseSeparateProcess=yes
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
VersionInfoVersion={#MyAppVersion}
VersionInfoCompany=Projeto Padrão
VersionInfoDescription=Video Player - player de video em C++
VersionInfoProductName={#MyAppName}

[Languages]
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "associate"; Description: "Registrar o Video Player para abrir arquivos de vídeo"; GroupDescription: "Associação de arquivos:"; Flags: unchecked

[Files]
Source: "..\dist\stage\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#MyAppExeName}"; Flags: nowait; Check: ShouldRelaunch
Filename: "{app}\{#MyAppExeName}"; Parameters: "--register-associations"; Flags: runhidden; Tasks: associate; StatusMsg: "Registrando associações de vídeo..."

[Code]
function ShouldRelaunch(): Boolean;
begin
  Result := ExpandConstant('{param:RELAUNCH|0}') = '1';
end;
