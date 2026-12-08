; Isolated check of romplace.iss: the installer's own game-file placement code,
; compiled by the same Inno Setup compiler, run against synthetic folders.
; tools/windows/test-installer-romplace.ps1 compiles and runs it. Everything
; happens in InitializeSetup, which then returns False: no wizard is shown,
; nothing is installed and no uninstall entry is written.
;
; Parameters: /WORK=<scratch folder>  /ROMFILE=<a valid game file copy there>
;             /TOOL=<the launcher, whose --verify-rom the installer uses>
; Report: <WORK>\result.txt, one "ok" / "FAIL" line per check, then
; "failures=<n>".

[Setup]
AppName=Sightline game-file placement test
AppVersion=0
CreateAppDir=no
Uninstallable=no
PrivilegesRequired=lowest
OutputBaseFilename=test-romplace
DisableWelcomePage=yes

[Code]
#include "romplace.iss"

function SetFileAttributes(FileName: String; Attributes: Cardinal): Boolean;
  external 'SetFileAttributesW@kernel32.dll stdcall';
function CreateHardLink(FileName, ExistingFileName: String; Security: Cardinal): Boolean;
  external 'CreateHardLinkW@kernel32.dll stdcall';

var
  Work, ValidRom, Tool, Report: String;
  Failures: Integer;

procedure Check(const Ok: Boolean; const What: String);
begin
  if Ok then
    Report := Report + 'ok    ' + What + #13#10
  else begin
    Report := Report + 'FAIL  ' + What + #13#10;
    Failures := Failures + 1;
  end;
end;

function AsideLeft(const TempRom: String): Boolean;
var
  Found: TFindRec;
begin
  Result := FindFirst(TempRom + '.*.old', Found);
  if Result then FindClose(Found);
end;

function FileBytes(const Path: String): Integer;
var
  Size: Integer;
begin
  if FileSize(Path, Size) then Result := Size else Result := -1;
end;

{ A case folder: <WORK>\<name>\user\GoldenEye.z64 (a valid copy) and an empty
  <WORK>\<name>\app. }
procedure Prepare(const Name: String; var Src, App, Dest, Temp: String);
begin
  App := Work + '\' + Name + '\app';
  Src := Work + '\' + Name + '\user\GoldenEye.z64';
  ForceDirectories(App);
  ForceDirectories(ExtractFileDir(Src));
  CopyFile(ValidRom, Src, False);
  Dest := App + '\baserom.u.z64';
  Temp := Dest + '.installer.tmp';
end;

procedure Run;
var
  Src, App, Dest, Temp, Final, Problem: String;
  Copied: Boolean;
begin
  Check(RunRomCheck(Tool, ValidRom), 'the verifier accepts the valid game file');

  { A: an ordinary copy, nothing in the way }
  Prepare('a-fresh', Src, App, Dest, Temp);
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Problem = '') and Copied and (Final = Dest) and RunRomCheck(Tool, Dest) and
    FileExists(Src) and (not FileExists(Temp)), 'A fresh copy: verified copy placed, original kept, no temp left');

  { B: a partial temp left by an interrupted setup }
  Prepare('b-stale-partial', Src, App, Dest, Temp);
  SaveStringToFile(Temp, 'unfinished', False);
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Problem = '') and Copied and (Final = Dest) and RunRomCheck(Tool, Dest) and
    FileExists(Src) and (not FileExists(Temp)) and (not AsideLeft(Temp)),
    'B stale partial temp: recovered, copy completed, original kept, nothing left behind');

  { C: a complete but unrenamed temp from an interrupted setup }
  Prepare('c-stale-complete', Src, App, Dest, Temp);
  CopyFile(ValidRom, Temp, False);
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Problem = '') and Copied and RunRomCheck(Tool, Dest) and FileExists(Src) and
    (not FileExists(Temp)) and (not AsideLeft(Temp)),
    'C stale complete temp: recovered and the copy redone, original kept');

  { D: a stale temp that cannot be removed (read-only) }
  Prepare('d-stale-readonly', Src, App, Dest, Temp);
  SaveStringToFile(Temp, 'unfinished', False);
  SetFileAttributes(Temp, 1);
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Pos('unfinished copy', Problem) > 0) and (not Copied) and (Final = Src) and
    FileExists(Src) and FileExists(Temp) and (not FileExists(Dest)) and (not AsideLeft(Temp)),
    'D unremovable stale temp: clear message, original kept, temp back under its own name, nothing placed');
  SetFileAttributes(Temp, $80);

  { E: the chosen game file IS the reserved temp (typed in the file box) }
  Prepare('e-source-is-temp', Src, App, Dest, Temp);
  CopyFile(ValidRom, Temp, False);
  Problem := PlaceGameFile(Temp, Dest, Tool, Final, Copied);
  Check((Problem <> '') and (not Copied) and (Final = Temp) and RunRomCheck(Tool, Temp) and
    (not FileExists(Dest)), 'E chosen file is the temp: kept as it is, nothing placed');

  { F: the chosen game file is the reserved temp under another spelling of its
    path, which the name comparison does not see (setup does not follow a
    junction a user created, so a spelling is the alias left to test) }
  Prepare('f-spelling', Src, App, Dest, Temp);
  CopyFile(ValidRom, Temp, False);
  Src := App + '\.\baserom.u.z64.installer.tmp';
  Check(FileExists(Src) and (CompareText(Src, Temp) <> 0), 'F the second spelling reaches the temp and differs as text');
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Problem <> '') and (not Copied) and FileExists(Src) and FileExists(Temp) and
    RunRomCheck(Tool, Temp) and (not FileExists(Dest)) and (not AsideLeft(Temp)),
    'F chosen file is the temp under another spelling: detected, rename undone, file kept, nothing placed');
  { G: a valid baserom.u.z64 is already in place (and a stale temp beside it) }
  Prepare('g-existing-valid', Src, App, Dest, Temp);
  CopyFile(ValidRom, Dest, False);
  SaveStringToFile(Temp, 'unfinished', False);
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Problem = '') and (not Copied) and (Final = Dest) and FileExists(Src) and
    RunRomCheck(Tool, Dest), 'G existing valid copy reused, original kept, nothing copied');

  { H: a different, invalid baserom.u.z64 is already there }
  Prepare('h-existing-invalid', Src, App, Dest, Temp);
  SaveStringToFile(Dest, 'not a game file', False);
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Problem <> '') and (not Copied) and (Final = Src) and FileExists(Src) and
    (FileBytes(Dest) = 15), 'H existing invalid file neither replaced nor used, original kept');

  { I: the chosen file no longer verifies (changed after the wizard's check) }
  Prepare('i-source-changed', Src, App, Dest, Temp);
  SaveStringToFile(Src, 'changed', False);
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Problem <> '') and (not Copied) and (Final = Src) and FileExists(Src) and
    (not FileExists(Temp)) and (not FileExists(Dest)),
    'I unverifiable copy removed (own temp only), original kept, nothing placed');

  { J: the chosen file already is the destination (other letter case) }
  Prepare('j-same-file', Src, App, Dest, Temp);
  RenameFile(Src, Dest);
  Problem := PlaceGameFile(Uppercase(Dest), Dest, Tool, Final, Copied);
  Check((Problem = '') and (not Copied) and (Final = Dest) and RunRomCheck(Tool, Dest),
    'J same file: nothing copied or removed');

  { K: the chosen game file is a hard link to the stale temp (two names, one
    file): clearing the temp removes one name, the chosen name keeps the data }
  Prepare('k-hardlink', Src, App, Dest, Temp);
  DeleteFile(Src);
  CopyFile(ValidRom, Temp, False);
  Src := ExtractFileDir(Src) + '\linked.z64';
  Check(CreateHardLink(Src, Temp, 0) and RunRomCheck(Tool, Src), 'K hard link made');
  Problem := PlaceGameFile(Src, Dest, Tool, Final, Copied);
  Check((Problem = '') and Copied and RunRomCheck(Tool, Dest) and RunRomCheck(Tool, Src) and
    (not FileExists(Temp)) and (not AsideLeft(Temp)),
    'K chosen file hard-linked to the temp: copy completed, chosen file intact');

  { L: the game-file page's message for each verifier result. A reinstall
    pre-fills the page with the stored RomPath; when that file or its folder
    has since been removed, the message says so instead of "does not match". }
  Check(GameFileProblem(Tool, ValidRom) = '', 'L valid game file: no message');
  Prepare('l-messages', Src, App, Dest, Temp);
  DeleteFile(Src);
  Check(Pos('moved or is missing', GameFileProblem(Tool, Src)) > 0,
    'L removed file: moved-or-missing message');
  Check(Pos('moved or is missing', GameFileProblem(Tool, Work + '\l-messages\gone\GoldenEye.z64')) > 0,
    'L file whose folder was removed: moved-or-missing message');
  SaveStringToFile(Src, 'not a game file', False);
  Check(Pos('does not match', GameFileProblem(Tool, Src)) > 0,
    'L wrong file: does-not-match message');
  Check(Pos('could not read', GameFileProblem(Tool, App)) > 0,
    'L a folder chosen as the file (unreadable): could-not-read message');
  Check(Pos('could not check', GameFileProblem(Work + '\l-messages\no-such-tool.exe', ValidRom)) > 0,
    'L verifier missing: could-not-check message');
end;

function InitializeSetup: Boolean;
begin
  Work := ExpandConstant('{param:WORK}');
  ValidRom := ExpandConstant('{param:ROMFILE}');
  Tool := ExpandConstant('{param:TOOL}');
  Report := '';
  Failures := 0;
  if (Work <> '') and DirExists(Work) and FileExists(ValidRom) and FileExists(Tool) then
    Run
  else
    Check(False, 'parameters: /WORK, /ROMFILE and /TOOL must name existing paths');
  SaveStringToFile(Work + '\result.txt', Report + 'failures=' + IntToStr(Failures) + #13#10, False);
  Result := False;
end;
