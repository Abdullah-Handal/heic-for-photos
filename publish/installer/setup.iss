; Makes heic-for-photos-setup.exe. Writes the same registry values as native\install.cmd: check.py compares them.
#define Version "1.0"
#define Url "https://github.com/Abdullah-Handal/heic-for-photos"
#define Bin "..\..\native\bin\"
; On GitHub the notices lie in the main folder, here in publish
#define Docs FileExists(SourcePath + "..\NOTICE.md") ? "..\" : "..\..\"
#define Id "5B1E7A60-6A0C-4B0E-9B55-2D0C6E4B7F11"
#define Id2 "5B1E7A61-6A0C-4B0E-9B55-2D0C6E4B7F11"
#define Hevc "43564548-0000-0010-8000-00AA00389B71"
#define Preview "e357fccd-a995-4576-b01f-234630154e96"
#define Tail " 00 00 10 00 80 00 00 AA 00 38 9B 71"
#define C "Software\Classes"
#define T C + "\MediaFoundation\Transforms"
#define Category T + "\Categories\d6c02d4b-6833-45b4-971a-05a4b04bab91"

[Setup]
AppId=heic-for-photos
AppName=HEIC for Photos
AppVersion={#Version}
AppPublisher=Abdullah-Handal
AppPublisherURL={#Url}
VersionInfoVersion={#Version}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.19041
DefaultDirName={localappdata}\Programs\HevcDecoder
DisableDirPage=yes
DisableProgramGroupPage=yes
LicenseFile=license.txt
; SetAside renames a DLL in use, so no program has to be closed
CloseApplications=no
ChangesAssociations=yes
SolidCompression=yes
WizardStyle=modern
OutputDir=out
OutputBaseFilename=heic-for-photos-setup

[Messages]
WindowsVersionNotSupported=HEIC for Photos needs 64-bit Windows 10, version 2004 or newer, on a PC with an Intel or AMD processor.
FinishedLabelNoIcons=Photos can now open iPhone photos (.heic) and videos (.mov). If Photos is open, close it once.%n%nTo open them with a double-click, right-click a .heic file and choose Open with > Choose another app > Photos. Tick "Always use this app" and click OK. Then do the same with a .mov file.%n%nThe Movies & TV app cannot show these videos.

[Dirs]
; The folder may be older than this setup (made by native\install.cmd): remove it all the same
Name: "{app}"; Flags: uninsalwaysuninstall

[Files]
; Setup skips a DLL with the same version number, and always replaces hevcdec.dll, which has none
Source: "{#Bin}hevcdec.dll"; DestDir: "{app}"; BeforeInstall: SetAside('')
Source: "{#Bin}avcodec-63.dll"; DestDir: "{app}"; BeforeInstall: SetAside('{#GetSHA256OfFile(Bin + "avcodec-63.dll")}')
Source: "{#Bin}avutil-61.dll"; DestDir: "{app}"; BeforeInstall: SetAside('{#GetSHA256OfFile(Bin + "avutil-61.dll")}')
Source: "{#Bin}swresample-7.dll"; DestDir: "{app}"; BeforeInstall: SetAside('{#GetSHA256OfFile(Bin + "swresample-7.dll")}')
Source: "license.txt"; DestDir: "{app}"
Source: "{#Docs}NOTICE.md"; DestDir: "{app}"; DestName: "NOTICE.txt"
Source: "{#Docs}FFmpeg-LICENSE.txt"; DestDir: "{app}"

[Registry]
; No uninstall flags: RemoveKeys takes these away, because it can look first whether a value is still ours
Root: HKCU; Subkey: "{#C}\CLSID\{{{#Id}}"; ValueType: string; ValueData: "HEVC decoder (FFmpeg)"
Root: HKCU; Subkey: "{#C}\CLSID\{{{#Id}}\InprocServer32"; ValueType: string; ValueData: "{app}\hevcdec.dll"
Root: HKCU; Subkey: "{#C}\CLSID\{{{#Id}}\InprocServer32"; ValueType: string; ValueName: "ThreadingModel"; ValueData: "Both"
Root: HKCU; Subkey: "{#T}\{#Id}"; ValueType: string; ValueData: "HEVC decoder (FFmpeg)"
Root: HKCU; Subkey: "{#T}\{#Id}"; ValueType: dword; ValueName: "MFTFlags"; ValueData: "1"
Root: HKCU; Subkey: "{#T}\{#Id}"; ValueType: binary; ValueName: "InputTypes"; ValueData: "76 69 64 73{#Tail} 48 45 56 43{#Tail}"
Root: HKCU; Subkey: "{#T}\{#Id}"; ValueType: binary; ValueName: "OutputTypes"; ValueData: "76 69 64 73{#Tail} 4E 56 31 32{#Tail} 76 69 64 73{#Tail} 50 30 31 30{#Tail}"
Root: HKCU; Subkey: "{#Category}\{#Id}"
Root: HKCU; Subkey: "{#T}\Preferred"; ValueType: string; ValueName: "{{{#Hevc}}"; ValueData: "{{{#Id}}"
Root: HKCU; Subkey: "{#C}\CLSID\{{{#Id2}}"; ValueType: string; ValueData: ".mov previews (HEVC decoder)"
Root: HKCU; Subkey: "{#C}\CLSID\{{{#Id2}}\InprocServer32"; ValueType: string; ValueData: "{app}\hevcdec.dll"
Root: HKCU; Subkey: "{#C}\CLSID\{{{#Id2}}\InprocServer32"; ValueType: string; ValueName: "ThreadingModel"; ValueData: "Both"
Root: HKCU; Subkey: "{#C}\.mov\ShellEx\{{{#Preview}}"; ValueType: string; ValueData: "{{{#Id2}}"; Check: MovIsFree

[Code]
const
  Preferred = '{#T}\Preferred';
  Mov = '{#C}\.mov\ShellEx\{{#Preview}}';
  Packages = '{#C}\Local Settings\Software\Microsoft\Windows\CurrentVersion\AppModel\Repository\Packages';

var
  WasThere, Busy: Boolean;
  Names, OldNames: TArrayOfString;

function IsOurs(Root: HKEY; Key, Name, Id: String): Boolean;
var
  Value: String;
begin
  Result := RegQueryStringValue(Root, Key, Name, Value) and SameText(Value, Id);
end;

function IsTaken(Root: HKEY; Key, Name, Id: String): Boolean;
begin
  Result := RegValueExists(Root, Key, Name) and not IsOurs(Root, Key, Name, Id);
end;

function MovIsFree: Boolean;
begin
  Result := not IsTaken(HKCU, Mov, '', '{{#Id2}}');
end;

function InitializeSetup: Boolean;
var
  Found: TArrayOfString;
  I: Integer;
  Why: String;
begin
  WasThere := IsOurs(HKCU, Preferred, '{{#Hevc}}', '{{#Id}}');
  if IsTaken(HKCU, Preferred, '{{#Hevc}}', '{{#Id}}') or IsTaken(HKLM, Preferred, '{{#Hevc}}', '{{#Id}}') then
    Why := 'Another HEVC decoder is already set up on this PC, and this setup does not replace it.';
  if RegGetSubkeyNames(HKCU, Packages, Found) then
    for I := 0 to GetArrayLength(Found) - 1 do
      if Pos('Microsoft.HEVCVideoExtension', Found[I]) = 1 then
        Why := 'Microsoft''s HEVC Video Extensions are already installed, so you do not need HEIC for Photos. If you have an older copy of it, remove that copy in Settings > Apps.';
  Result := Why = '';
  if not Result then
    SuppressibleMsgBox(Why + #13#10#13#10 + 'Nothing was changed.', mbInformation, MB_OK, IDOK);
end;

{ A DLL in use cannot be overwritten, but it can be renamed. Programs already open keep the old one. }
procedure SetAside(NewHash: String);
var
  Name, OldName: String;
  N: Integer;
begin
  Name := ExpandConstant(CurrentFilename);
  if not FileExists(Name) or SameText(GetSHA256OfFile(Name), NewHash) then
    Exit;
  repeat
    N := N + 1;
    OldName := ExpandConstant('{app}\hevcdec-') + IntToStr(N) + '.old';
  until not FileExists(OldName);
  if RenameFile(Name, OldName) then begin
    SetArrayLength(Names, GetArrayLength(Names) + 1);
    SetArrayLength(OldNames, GetArrayLength(Names));
    Names[GetArrayLength(Names) - 1] := Name;
    OldNames[GetArrayLength(Names) - 1] := OldName;
  end;
end;

{ Deletes the key and the keys above it, as long as they are empty }
procedure RemoveEmpty(Key: String);
begin
  while not SameText(Key, '{#C}') and RegDeleteKeyIfEmpty(HKCU, Key) do
    Key := ExtractFileDir(Key);
end;

procedure RemoveKeys;
begin
  if IsOurs(HKCU, Preferred, '{{#Hevc}}', '{{#Id}}') then
    RegDeleteValue(HKCU, Preferred, '{{#Hevc}}');
  RegDeleteKeyIncludingSubkeys(HKCU, '{#Category}\{#Id}');
  RegDeleteKeyIncludingSubkeys(HKCU, '{#T}\{#Id}');
  RegDeleteKeyIncludingSubkeys(HKCU, '{#C}\CLSID\{{#Id}}');
  if IsOurs(HKCU, Mov, '', '{{#Id2}}') then
    RegDeleteValue(HKCU, Mov, '');
  RegDeleteKeyIncludingSubkeys(HKCU, '{#C}\CLSID\{{#Id2}}');
  RemoveEmpty(Preferred);
  RemoveEmpty('{#Category}');
  RemoveEmpty(Mov);
end;

procedure CurStepChanged(Step: TSetupStep);
begin
  Busy := Step = ssInstall;
  if Step = ssPostInstall then begin
    DelTree(ExpandConstant('{app}\hevcdec-*.old'), False, True, False);
    DeleteFile(ExpandConstant('{app}\uninstall.cmd'));
  end;
end;

{ Still busy here = failed or cancelled. Setup has already deleted its new files.
  shortcut: a failed update keeps the values it wrote; restore the old ones once a version changes any of them }
procedure DeinitializeSetup;
var
  I: Integer;
begin
  if not Busy then
    Exit;
  if not WasThere then
    RemoveKeys;
  for I := 0 to GetArrayLength(Names) - 1 do
    RenameFile(OldNames[I], Names[I]);
end;

{ A DLL in use goes to the temporary folder, so that the program folder can be removed }
procedure TakeAway(Pattern: String);
var
  Found: TFindRec;
  Dir: String;
begin
  Dir := ExpandConstant('{app}\');
  if FindFirst(Dir + Pattern, Found) then
    try
      repeat
        if not DeleteFile(Dir + Found.Name) then
          RenameFile(Dir + Found.Name, GenerateUniqueName(GetTempDir, '.old'));
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
begin
  if Step <> usUninstall then
    Exit;
  RemoveKeys;
  TakeAway('hevcdec.dll');
  TakeAway('avcodec-63.dll');
  TakeAway('avutil-61.dll');
  TakeAway('swresample-7.dll');
  TakeAway('hevcdec-*.old');
  TakeAway('uninstall.cmd');
end;

#ifdef Dump
  #expr SaveToFile(Dump)
#endif
