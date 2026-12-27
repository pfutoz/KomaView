; KomaView Inno Setup Installer Script
; Generates KomaView-Setup-x64.exe for easy deployment to main PC, sub-PCs, and laptops.

#define MyAppName "KomaView"
#define MyAppVersion "1.3.0"
#define MyAppPublisher "KomaView"
#define MyAppExeName "KomaView.exe"

[Setup]
AppId={{8D6E4A2B-5F91-4B3C-9E2D-7A1C4E8F3B01}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
AllowNoIcons=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir=..\dist
OutputBaseFilename=KomaView-Setup-x64
SetupIconFile=..\assets\komaview.ico
Compression=lzma2/normal
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\{#MyAppExeName}
CloseApplications=yes
RestartApplications=yes

[Languages]
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "contextmenu"; Description: "エクスプローラーの右クリックメニューに「KomaView で開く」を追加（フォルダ・PDF・ZIP/RAR/7z/CBZ/CBR）"; GroupDescription: "シェル統合"

[Files]
Source: "..\dist\KomaView-portable\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\アンインストール {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
; Folder right-click -> "KomaView で開く"
Root: HKA; Subkey: "Software\Classes\Directory\shell\OpenWithKomaView"; ValueType: string; ValueName: ""; ValueData: "KomaView で開く"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Directory\shell\OpenWithKomaView"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\{#MyAppExeName}"",0"; Tasks: contextmenu
Root: HKA; Subkey: "Software\Classes\Directory\shell\OpenWithKomaView\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: contextmenu

; Archive & image right-click -> "KomaView で開く" (SystemFileAssociations works regardless of default zip/rar handler)
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.zip\shell\OpenWithKomaView"; ValueType: string; ValueName: ""; ValueData: "KomaView で開く"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.zip\shell\OpenWithKomaView\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: contextmenu

Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.rar\shell\OpenWithKomaView"; ValueType: string; ValueName: ""; ValueData: "KomaView で開く"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.rar\shell\OpenWithKomaView\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: contextmenu

Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.7z\shell\OpenWithKomaView"; ValueType: string; ValueName: ""; ValueData: "KomaView で開く"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.7z\shell\OpenWithKomaView\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: contextmenu

Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.cbz\shell\OpenWithKomaView"; ValueType: string; ValueName: ""; ValueData: "KomaView で開く"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.cbz\shell\OpenWithKomaView\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: contextmenu

Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.cbr\shell\OpenWithKomaView"; ValueType: string; ValueName: ""; ValueData: "KomaView で開く"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.cbr\shell\OpenWithKomaView\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: contextmenu

Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.cb7\shell\OpenWithKomaView"; ValueType: string; ValueName: ""; ValueData: "KomaView で開く"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.cb7\shell\OpenWithKomaView\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: contextmenu

Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\OpenWithKomaView"; ValueType: string; ValueName: ""; ValueData: "KomaView で開く"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\OpenWithKomaView\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: contextmenu

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
; Auto-relaunch after silent self-update (/SILENT or /VERYSILENT)
Filename: "{app}\{#MyAppExeName}"; Flags: nowait postinstall skipifnotsilent
