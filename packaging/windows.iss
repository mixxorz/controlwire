; Inno Setup 7. The selected OBS folder identifies the layout and any ZIP to migrate.
; ProgramData is shared by non-portable installations. Never write into portable OBS.
#define PluginRoot "{commonappdata}\obs-studio\plugins\controlwire"
[Setup]
AppId=com.github.mixxorz.controlwire
AppName=ControlWire
AppVersion={#Version}
VersionInfoVersion={#Version}.0
VersionInfoTextVersion={#Version}
VersionInfoProductVersion={#Version}.0
AppPublisher=ControlWire contributors
AppPublisherURL=https://github.com/mixxorz/controlwire
DefaultDirName={autopf}\ControlWire
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
SetupArchitecture=x64
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
WizardStyle=modern
OutputDir=..
OutputBaseFilename=ControlWire-{#Version}-Windows-x64
Compression=lzma2
SolidCompression=yes
AppMutex=OBSStudioCore
CloseApplications=no
RestartApplications=no
LicenseFile=..\dist\LICENSE

[Files]
Source: "..\dist\obs-plugins\64bit\*"; DestDir: "{code:PluginDir}"; Flags: ignoreversion recursesubdirs
Source: "..\dist\LICENSE"; DestDir: "{app}"
Source: "..\dist\*GPL-3.0.txt"; DestDir: "{app}"
Source: "..\dist\THIRD_PARTY.md"; DestDir: "{app}"
Source: "..\dist\source.zip"; DestDir: "{app}"
Source: "..\dist\qtwebsockets-*.tar.xz"; DestDir: "{app}"

[Dirs]
Name: "{#PluginRoot}\data\locale"

[Code]
var
  OBS: TInputDirWizardPage;
  Legacy: Boolean;

function PluginDir(Param: String): String;
begin
  Result := ExpandConstant('{#PluginRoot}');
  if Legacy then Result := Result + '\bin\64bit';
end;

procedure InitializeWizard;
var
  Path: String;
begin
  OBS := CreateInputDirPage(wpLicense, 'Select your installed OBS Studio folder',
    'Close OBS first. For portable OBS, use the manual ZIP instead.',
    'Setup checks bin\64bit\obs64.exe and migrates ControlWire from this folder. ' +
    'The plugin is installed in ProgramData for all users of installed OBS.',
    False, '');
  OBS.Add('OBS Studio folder:');
  if not RegQueryStringValue(HKLM64, 'SOFTWARE\OBS Studio', '', Path) then
    if not RegQueryStringValue(HKLM32, 'SOFTWARE\OBS Studio', '', Path) then
      Path := ExpandConstant('{autopf}\obs-studio');
  OBS.Values[0] := ExpandConstant('{param:OBSDir|' + Path + '}');
end;

function GetBinaryType(FileName: String; var Kind: Cardinal): Boolean;
  external 'GetBinaryTypeW@kernel32.dll stdcall';

function ValidateOBS: String;
var
  Root, Bin: String;
  MS, LS, Kind: Cardinal;
begin
  Root := AddBackslash(OBS.Values[0]);
  Bin := Root + 'bin\64bit\';
  Result := 'Select the OBS Studio folder containing bin\64bit\obs64.exe.';
  if not FileExists(Bin + 'obs.dll') or not GetVersionNumbers(Bin + 'obs64.exe', MS, LS) then Exit;
  Result := 'Use the ZIP for portable OBS. Setup only supports installed OBS Studio.';
  if FileExists(Root + 'portable_mode') or FileExists(Root + 'portable_mode.txt') or
     FileExists(Root + 'obs_portable_mode') or FileExists(Root + 'obs_portable_mode.txt') then Exit;
  Result := 'Select a supported x64 OBS Studio 31.1 through 33.0 installation.';
  if not GetBinaryType(Bin + 'obs64.exe', Kind) or (Kind <> 6) then Exit;
  if (MS < $001F0001) or (MS > $00210000) then Exit;
  Legacy := MS < $00210000;
  Result := 'ControlWire requires OBS with Qt 6.8.3 or 6.11.1.';
  if not GetVersionNumbers(Bin + 'Qt6Core.dll', MS, LS) then Exit;
  if not (((MS = $00060008) and ((LS shr 16) = 3)) or
          ((MS = $0006000B) and ((LS shr 16) = 1))) then Exit;
  Result := '';
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Problem: String;
begin
  Result := True;
  if CurPageID = OBS.ID then begin
    Problem := ValidateOBS;
    Result := Problem = '';
    if not Result then SuppressibleMsgBox(Problem, mbError, MB_OK, IDOK);
  end;
end;

{ Reject redirected folders before migrating files with elevated rights. }
function CheckPath(Path: String): Boolean;
var
  Info: TFindRec;
  Parent: String;
begin
  Result := False;
  while Path <> '' do begin
    Parent := ExtractFileDir(Path);
    if Parent = Path then Break;
    if FindFirst(Path, Info) then begin
      FindClose(Info);
      if (Info.Attributes and $400) <> 0 then Exit;
    end;
    Path := Parent;
  end;
  Result := True;
end;

function LayoutSafe(Dir: String): Boolean;
begin
  Result := CheckPath(Dir + '\controlwire\6.8.3\tls') and
            CheckPath(Dir + '\controlwire\6.11.1\tls');
end;

function ManualDir: String;
begin
  Result := AddBackslash(OBS.Values[0]) + 'obs-plugins\64bit';
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Root: String;
begin
  Result := ValidateOBS;
  if WizardSilent and (ExpandConstant('{param:OBSDir|}') = '') then
    Result := 'Silent setup requires /OBSDir pointing to an installed OBS Studio folder.';
  if Result <> '' then Exit;
  Root := ExpandConstant('{#PluginRoot}');
  if not (LayoutSafe(ManualDir) and LayoutSafe(Root) and LayoutSafe(Root + '\bin\64bit')) then
    Result := 'A plugin folder is redirected. Use a standard installation or the manual ZIP.';
end;

procedure RemoveFile(Path: String);
begin
  if FileExists(Path) and not DeleteFile(Path) then
    RaiseException('Close OBS and remove the old ControlWire file before retrying: ' + Path);
end;

procedure RemoveOldLayout(Dir: String);
var
  I: Integer;
  Runtime: String;
begin
  if CompareText(Dir, PluginDir('')) = 0 then Exit;
  { Remove only the old ControlWire payload. Never remove a shared Qt6WebSockets.dll. }
  RemoveFile(Dir + '\controlwire.dll');
  for I := 0 to 1 do begin
    if I = 0 then Runtime := Dir + '\controlwire\6.8.3'
    else Runtime := Dir + '\controlwire\6.11.1';
    RemoveFile(Runtime + '\tls\qschannelbackend.dll');
    RemoveFile(Runtime + '\ControlWireSockets.dll');
    RemoveFile(Runtime + '\controlwire-core.dll');
    RemoveDir(Runtime + '\tls');
    RemoveDir(Runtime);
  end;
  RemoveDir(Dir + '\controlwire');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Root: String;
begin
  if CurStep <> ssPostInstall then Exit;
  Root := ExpandConstant('{#PluginRoot}');
  RemoveOldLayout(ManualDir);
  if Legacy then RemoveOldLayout(Root)
  else RemoveOldLayout(Root + '\bin\64bit');
end;
