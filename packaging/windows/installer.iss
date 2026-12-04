; The Windows installer, built by CI from dist/ (see docs/releasing.md). The name, publisher and version come from
; brand.json and CMakeLists.txt through /D defines, so renaming the app doesn't touch this file.
;   iscc /DAppName=... /DAppPublisher=... /DAppVersion=... /DSourceDir=...\dist /DOutputDir=... installer.iss

#ifndef AppName
  #define AppName "Photo Editor"
#endif
#ifndef AppPublisher
  #define AppPublisher ""
#endif
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\..\dist"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\installer"
#endif

[Setup]
; Fixed for good: updates find the copy they replace by it.
AppId={{6B3F7C1E-2A54-4E8B-9D4A-5C1F0E7A9B21}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename={#AppName}-{#AppVersion}-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\PhotoEditor.exe
; The same icon as the program's (resources/brand/icon).
SetupIconFile={#SourcePath}..\..\resources\brand\icon\app.ico
; An update closes the running copy and opens it again afterwards.
CloseApplications=yes
RestartApplications=yes
; .comp1 autosave files open in the app, which offers the backups inside.
ChangesAssociations=yes

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\PhotoEditor.exe"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\PhotoEditor.exe"; Tasks: desktopicon

[Registry]
; Autosaves (.comp1): double-clicking one picks a backup to open. Projects (.comp) are folders, so they have no association.
Root: HKA; Subkey: "Software\Classes\.comp1"; ValueType: string; ValueName: ""; ValueData: "PhotoEditor.Autosave"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.comp1\OpenWithProgids"; ValueType: string; ValueName: "PhotoEditor.Autosave"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\PhotoEditor.Autosave"; ValueType: string; ValueName: ""; ValueData: "{#AppName} Autosave"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\PhotoEditor.Autosave\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\PhotoEditor.exe,0"
Root: HKA; Subkey: "Software\Classes\PhotoEditor.Autosave\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\PhotoEditor.exe"" ""%1"""

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Run]
Filename: "{app}\PhotoEditor.exe"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent
