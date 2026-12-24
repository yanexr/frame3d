; Frame3D Windows Installer (Inno Setup 6)
; Installs CLI + C ABI DLL + Windows File Explorer Thumbnails + Sortable 3D Metadata Columns.

#ifndef MyAppVersion
  #define MyAppVersion "2.0.0"
#endif
#ifndef StageDir
  #define StageDir "stage"
#endif

[Setup]
AppId={{A84C2C7E-9B42-4B6D-8F0A-5D2E3F1C904B}
AppName=Frame3D
AppVersion={#MyAppVersion}
AppPublisher=Frame3D
DefaultDirName={autopf}\Frame3D
DefaultGroupName=Frame3D
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog
OutputBaseFilename=Frame3D-Setup-windows-x64
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesEnvironment=yes
UninstallDisplayName=Frame3D {#MyAppVersion} (3D Thumbnails & CLI)

[Tasks]
Name: "explorer_ext"; Description: "Enable Windows File Explorer 3D thumbnails & sortable 3D metadata columns (.glb, .gltf, .obj, .fbx, .stl, .ply, .3mf, .usdz)"; Flags: checkedonce
Name: "add_path"; Description: "Add frame3d CLI to PATH"; Flags: checkedonce

[Files]
Source: "{#StageDir}\frame3d.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\frame3d.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\frame3d_thumb.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\frame3d.propdesc"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\share\*"; DestDir: "{app}\share"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#StageDir}\install-windows-thumbnails.ps1"; DestDir: "{app}"; Flags: ignoreversion

[Registry]
; Add {app} to system PATH (admin install) or user PATH (non-admin install) if selected
Root: HKLM; Subkey: "SYSTEM\CurrentControlSet\Control\Session Manager\Environment"; ValueType: expandsz; ValueName: "Path"; ValueData: "{olddata};{app}"; Tasks: add_path; Check: IsAdminInstallMode and NeedsAddPath(ExpandConstant('{app}'))
Root: HKCU; Subkey: "Environment"; ValueType: expandsz; ValueName: "Path"; ValueData: "{olddata};{app}"; Tasks: add_path; Check: (not IsAdminInstallMode) and NeedsAddPath(ExpandConstant('{app}'))
; Record whether Frame3D registered Explorer shell extensions and in which scope so CLI-only uninstall never touches handlers
Root: HKLM; Subkey: "Software\Frame3D\Installer"; ValueType: dword; ValueName: "ExplorerExtRegistered"; ValueData: "1"; Tasks: explorer_ext; Check: IsAdminInstallMode; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKCU; Subkey: "Software\Frame3D\Installer"; ValueType: dword; ValueName: "ExplorerExtRegistered"; ValueData: "1"; Tasks: explorer_ext; Check: not IsAdminInstallMode; Flags: uninsdeletevalue uninsdeletekeyifempty

[Run]
Filename: "{sys}\regsvr32.exe"; Parameters: "/s ""{app}\frame3d_thumb.dll"""; Tasks: explorer_ext; StatusMsg: "Registering Windows File Explorer 3D thumbnails and metadata columns..."
Filename: "{sys}\ie4uinit.exe"; Parameters: "-show"; Tasks: explorer_ext; Flags: runhidden

[UninstallRun]
Filename: "{sys}\regsvr32.exe"; Parameters: "/u /s ""{app}\frame3d_thumb.dll"""; Check: WasExplorerExtInstalled; RunOnceId: "UnregFrame3DThumb"
Filename: "{sys}\ie4uinit.exe"; Parameters: "-show"; Check: WasExplorerExtInstalled; Flags: runhidden; RunOnceId: "RefreshFrame3DIcons"

[Code]
function WasExplorerExtInstalled(): boolean;
var
  Val: Cardinal;
begin
  Val := 0;
  if IsAdminInstallMode then
    Result := RegQueryDWordValue(HKEY_LOCAL_MACHINE, 'Software\Frame3D\Installer', 'ExplorerExtRegistered', Val) and (Val = 1)
  else
    Result := RegQueryDWordValue(HKEY_CURRENT_USER, 'Software\Frame3D\Installer', 'ExplorerExtRegistered', Val) and (Val = 1);
end;

function NeedsAddPath(Param: string): boolean;
var
  OrigPath: string;
begin
  if IsAdminInstallMode then
  begin
    if not RegQueryStringValue(HKEY_LOCAL_MACHINE, 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment', 'Path', OrigPath) then
      OrigPath := '';
  end
  else
  begin
    if not RegQueryStringValue(HKEY_CURRENT_USER, 'Environment', 'Path', OrigPath) then
      OrigPath := '';
  end;
  Result := Pos(';' + UpperCase(Param) + ';', ';' + UpperCase(OrigPath) + ';') = 0;
end;
