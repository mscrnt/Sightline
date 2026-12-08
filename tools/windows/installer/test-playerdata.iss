; Isolated check of playerdata.iss: the uninstaller's own player-data removal
; code, compiled by the same Inno Setup compiler, run against synthetic folders
; that tools/windows/test-installer-playerdata.ps1 prepares (junctions and
; links included) and a scratch HKCU key. Everything happens in
; InitializeSetup, which then returns False: no wizard is shown, nothing is
; installed and no uninstall entry is written.
;
; Compile with /DPlayerRegPath=Software\SightlinePlayerDataTest-<id> (absent
; at start): the settings key this test build owns, exactly as an installer
; build owns {#PlayerRegPath}.
; Parameters: /WORK=<scratch folder prepared by the runner>
;             /FILELINK=1 when the runner could create a file symbolic link
;             /SUBST=<X:> a drive letter the runner mapped to <WORK>\lad with
;                         subst, or empty when it could not
; Report: <WORK>\result.txt, one "ok" / "FAIL" line per check, then
; "failures=<n>".

[Setup]
AppName=Sightline player-data removal test
AppVersion=0
CreateAppDir=no
Uninstallable=no
PrivilegesRequired=lowest
OutputBaseFilename=test-playerdata
DisableWelcomePage=yes

[Code]
#include "playerdata.iss"

var
  Work, Lad, Outside, RegKey, Report, SubstDrive: String;
  FileLink: Boolean;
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

function Exists(const Path: String): Boolean;
begin
  Result := PDGetFileAttributes(Path) <> -1;
end;

function KeptHas(const Path, Reason: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 0 to GetArrayLength(PDKept) - 1 do
    if CompareText(PDKept[I], PDNormalize(Path) + '|' + Reason) = 0 then begin
      Result := True;
      Exit;
    end;
end;

{ Detail lines (not checks): the last result and what was kept. }
procedure Detail(const R: Integer);
var
  I: Integer;
begin
  Report := Report + '      result=' + IntToStr(R) + ' kept=' + IntToStr(GetArrayLength(PDKept)) + #13#10;
  for I := 0 to GetArrayLength(PDKept) - 1 do
    Report := Report + '        ' + PDKept[I] + #13#10;
end;

procedure Run;
var
  None, Prot: TArrayOfString;
  R, K: Integer;
  D, Msg: String;
begin
  SetArrayLength(None, 0);

  { decision: silent always keeps; interactively Yes keeps, No removes,
    anything else cancels }
  Check((PlayerDataAction(True, IDYES) = PD_KEEP) and (PlayerDataAction(True, IDNO) = PD_KEEP) and
    (PlayerDataAction(True, IDCANCEL) = PD_KEEP) and (PlayerDataAction(True, 0) = PD_KEEP),
    'silent uninstall keeps player data whatever the answer');
  Check(PlayerDataAction(False, IDYES) = PD_KEEP, 'interactive default (first button) keeps');
  Check(PlayerDataAction(False, IDNO) = PD_REMOVE, 'interactive "remove" removes');
  Check((PlayerDataAction(False, IDCANCEL) = PD_CANCEL) and (PlayerDataAction(False, 0) = PD_CANCEL),
    'cancel, a closed dialog or a failed dialog stops the uninstall');

  { folder and key validation }
  Check(PlayerDataDirOk('C:\Users\me\AppData\Local', 'sightline-test-0a1b2c3d') and
    PlayerDataDirOk('\\server\share\Local', 'sightline'), 'data folder: identity names accepted');
  Check(not (PlayerDataDirOk('C:\x', '') or PlayerDataDirOk('C:\x', '..') or
    PlayerDataDirOk('C:\x', 'sightline\..\..') or PlayerDataDirOk('C:\x', 'sightline-a\b') or
    PlayerDataDirOk('C:\x', 'other') or PlayerDataDirOk('C:\x', 'sightline:x') or
    PlayerDataDirOk('relative', 'sightline') or PlayerDataDirOk('', 'sightline')),
    'data folder: empty, nested, dotted, foreign or relative names refused');
  Check(PlayerSettingsKeyOk(RegKey) and PlayerSettingsKeyOk('{#PlayerRegPath}'),
    'settings key: the key compiled for this build accepted');
  Check(not (PlayerSettingsKeyOk('') or PlayerSettingsKeyOk('Software') or PlayerSettingsKeyOk('Software\') or
    PlayerSettingsKeyOk(RegKey + '-other') or PlayerSettingsKeyOk(RegKey + '0') or
    PlayerSettingsKeyOk(Copy(RegKey, 1, Length(RegKey) - 1)) or
    PlayerSettingsKeyOk(RegKey + '\Sub') or PlayerSettingsKeyOk(RegKey + '/x') or PlayerSettingsKeyOk(RegKey + '\') or
    PlayerSettingsKeyOk(' ' + RegKey) or PlayerSettingsKeyOk(RegKey + ' ') or PlayerSettingsKeyOk(Uppercase(RegKey)) or
    PlayerSettingsKeyOk('Software\Sightline') or PlayerSettingsKeyOk('Software\SightlinePreview') or
    PlayerSettingsKeyOk('Software\SightlineTest-0a1b2c3d') or
    PlayerSettingsKeyOk('Software\SightlinePlayerDataTest-000000000000') or PlayerSettingsKeyOk('Software\Other')),
    'settings key: sibling, shorter, longer, deeper, padded, case-changed, production, preview and other identity keys refused');

  { A: an ordinary data folder; same-prefix siblings untouched }
  D := Lad + '\sightline-pd-a';
  R := RemovePlayerData(Lad, 'sightline-pd-a', None);
  Check((R = PD_COMPLETE) and (GetArrayLength(PDKept) = 0) and (not Exists(D)),
    'A explicit removal: saves, config, runs, crashes, cache, assets, updates and the folder removed');
  Check(Exists(Lad + '\sightline-pd-a-other\keep.txt') and Exists(Lad + '\sightline-pd-a.bak') and
    Exists(Lad + '\unrelated\keep.txt'), 'A scoped: sibling folders and files with the same prefix untouched');
  R := RemovePlayerData(Lad, 'sightline-pd-a', None);
  Check(R = PD_ABSENT, 'A again: nothing left, reported absent');

  { B: links inside the folder are removed as links; targets intact;
    unexpected entries kept }
  D := Lad + '\sightline-pd-b';
  R := RemovePlayerData(Lad, 'sightline-pd-b', None);
  Check((R = PD_INCOMPLETE) and (not Exists(D + '\assets')) and (not Exists(D + '\runs')) and
    (not Exists(D + '\eeprom.bin')), 'B owned entries and the links inside them removed');
  Check(Exists(Outside + '\packs\p.sltx') and Exists(Outside + '\runs-target\t.txt') and
    Exists(Outside + '\f.txt'), 'B link targets outside the folder intact');
  Check(KeptHas(D + '\notes.txt', 'not created by Sightline') and KeptHas(D + '\private', 'not created by Sightline') and
    Exists(D + '\private\x.txt') and Exists(D + '\notes.txt') and (GetArrayLength(PDKept) = 2),
    'B unexpected top-level file and folder kept and reported; folder stays');
  if FileLink then
    Check(not Exists(D + '\assets\linked.txt'), 'B file symbolic link removed as a link')
  else
    Check(True, 'B file symbolic link: not created by the runner (no privilege); junctions covered');

  { C: a data folder that is itself a junction is refused whole }
  D := Lad + '\sightline-pd-c';
  R := RemovePlayerData(Lad, 'sightline-pd-c', None);
  Check((R = PD_REFUSED) and KeptHas(D, 'is a link') and Exists(D) and
    Exists(Outside + '\c-target\config.ini') and Exists(Outside + '\c-target\eeprom.bin'),
    'C data folder that is a junction: refused, link and target intact');

  { D: game-shaped files are kept wherever they are }
  D := Lad + '\sightline-pd-d';
  R := RemovePlayerData(Lad, 'sightline-pd-d', None);
  Check((R = PD_INCOMPLETE) and KeptHas(D + '\assets\game\copy.z64', 'game file') and
    KeptHas(D + '\assets\renamed.bin', 'game file') and KeptHas(D + '\cache\x.v64', 'game file') and
    Exists(D + '\assets\renamed.bin') and (not Exists(D + '\eeprom.bin')) and (not Exists(D + '\runs')),
    'D game files (.z64, .v64, 12 MiB) kept; everything else removed');

  { E: protected paths (RomPath / SL_* / install folder) and what is under them are kept }
  D := Lad + '\sightline-pd-e';
  SetArrayLength(Prot, 0);
  PDProtect(Prot, D + '\eeprom.bin');
  PDProtect(Prot, D + '\assets\override');
  R := RemovePlayerData(Lad, 'sightline-pd-e', Prot);
  Check((R = PD_INCOMPLETE) and KeptHas(D + '\eeprom.bin', 'in use by a setting') and
    KeptHas(D + '\assets\override', 'in use by a setting') and Exists(D + '\assets\override\m.slmodel') and
    (not Exists(D + '\assets\other.slmodel')) and (not Exists(D + '\config.ini')),
    'E protected file and folder kept with their contents; the rest removed');

  { F: a protected path that contains the data folder refuses it whole }
  D := Lad + '\sightline-pd-f';
  SetArrayLength(Prot, 0);
  PDProtect(Prot, Lad);
  R := RemovePlayerData(Lad, 'sightline-pd-f', Prot);
  Check((R = PD_REFUSED) and Exists(D + '\config.ini'), 'F protected parent folder: nothing removed');

  { G: a protected path written another way (case, "/", ".") still matches }
  D := Lad + '\sightline-pd-g';
  SetArrayLength(Prot, 0);
  Msg := Lad + '/./SIGHTLINE-PD-G/eeprom.bin';
  StringChangeEx(Msg, '\', '/', True);
  PDProtect(Prot, Msg);
  R := RemovePlayerData(Lad, 'sightline-pd-g', Prot);
  Check((R = PD_INCOMPLETE) and Exists(D + '\eeprom.bin') and (not Exists(D + '\config.ini')),
    'G protected path in another spelling kept');

  { H: read-only file removed }
  D := Lad + '\sightline-pd-h';
  R := RemovePlayerData(Lad, 'sightline-pd-h', None);
  Check((R = PD_COMPLETE) and (not Exists(D)), 'H read-only file in runs removed');

  { K-O: protected paths named through junctions created without elevation.
    Setup runs with Windows' redirection trust mitigation, so such a junction
    is not traversed (ERROR_UNTRUSTED_MOUNT_POINT, 448) and the protected
    path's real location cannot be established: nothing is removed. }
  Check((not Exists(Lad + '\alias-k\config.ini')) and (DLLGetLastError = 448) and Exists(Lad + '\alias-k'),
    'K-O premise: a junction created without elevation is not traversed here (error 448)');

  { K: a protected file through an alias of the data folder
    (lad\alias-k -> lad\sightline-pd-k) }
  D := Lad + '\sightline-pd-k';
  SetArrayLength(Prot, 0);
  PDProtect(Prot, Lad + '\alias-k\config.ini');
  R := RemovePlayerData(Lad, 'sightline-pd-k', Prot);
  Check((R = PD_REFUSED) and KeptHas(D, 'a setting names a path that could not be checked') and
    Exists(D + '\config.ini') and Exists(D + '\eeprom.bin'),
    'K protected file reached through a junction alias: nothing removed');
  Detail(R);

  { L: a protected folder through an alias (lad\alias-l -> lad\sightline-pd-l\assets) }
  D := Lad + '\sightline-pd-l';
  SetArrayLength(Prot, 0);
  PDProtect(Prot, Lad + '\alias-l\texpacks');
  R := RemovePlayerData(Lad, 'sightline-pd-l', Prot);
  Check((R = PD_REFUSED) and Exists(D + '\assets\texpacks\community\0001.sltx') and
    Exists(D + '\assets\other.slmodel') and Exists(D + '\runs\r\log'),
    'L protected folder reached through a junction alias: nothing removed');
  Detail(R);

  { M: a protected folder that contains the data folder through an alias
    (work\lad-alias -> lad) }
  D := Lad + '\sightline-pd-m';
  SetArrayLength(Prot, 0);
  PDProtect(Prot, Work + '\lad-alias');
  R := RemovePlayerData(Lad, 'sightline-pd-m', Prot);
  Check((R = PD_REFUSED) and Exists(D + '\config.ini'),
    'M protected parent reached through a junction alias: nothing removed');
  Detail(R);

  { N: a protected path through a junction whose target is gone }
  D := Lad + '\sightline-pd-n';
  SetArrayLength(Prot, 0);
  PDProtect(Prot, Lad + '\dangling-n\x.ini');
  R := RemovePlayerData(Lad, 'sightline-pd-n', Prot);
  Check((R = PD_REFUSED) and KeptHas(D, 'a setting names a path that could not be checked') and
    Exists(D + '\config.ini'), 'N protected path through a junction whose target is gone: nothing removed');
  Detail(R);

  { O: a protected path through a link inside the data folder; the link and
    its target stay }
  D := Lad + '\sightline-pd-o';
  SetArrayLength(Prot, 0);
  PDProtect(Prot, D + '\assets\texpacks\p.sltx');
  R := RemovePlayerData(Lad, 'sightline-pd-o', Prot);
  Check((R = PD_REFUSED) and Exists(D + '\assets\texpacks') and Exists(D + '\eeprom.bin') and
    Exists(Outside + '\packs\p.sltx'), 'O protected path through a link inside the folder: nothing removed');
  Detail(R);

  { P: aliases that resolve (a drive letter the runner maps to lad with
    subst): compared at their real location. A protected file and folder are
    kept with their contents and the rest removed; a protected path that does
    not exist blocks nothing; a protected drive root that holds the data
    folder refuses it. }
  if SubstDrive <> '' then begin
    D := Lad + '\sightline-pd-p';
    SetArrayLength(Prot, 0);
    PDProtect(Prot, SubstDrive + '\sightline-pd-p\config.ini');
    PDProtect(Prot, SubstDrive + '\sightline-pd-p\assets\texpacks');
    PDProtect(Prot, Outside + '\missing\none.ini');
    R := RemovePlayerData(Lad, 'sightline-pd-p', Prot);
    Check((R = PD_INCOMPLETE) and KeptHas(D + '\config.ini', 'in use by a setting') and
      KeptHas(D + '\assets\texpacks', 'in use by a setting') and (GetArrayLength(PDKept) = 2) and
      Exists(D + '\assets\texpacks\community\0001.sltx') and (not Exists(D + '\eeprom.bin')) and
      (not Exists(D + '\assets\other.slmodel')) and (not Exists(D + '\runs')),
      'P protected file and folder reached through a drive alias kept; the rest removed');
    Detail(R);
    D := Lad + '\sightline-pd-p2';
    SetArrayLength(Prot, 0);
    PDProtect(Prot, SubstDrive + '\');
    R := RemovePlayerData(Lad, 'sightline-pd-p2', Prot);
    Check((R = PD_REFUSED) and KeptHas(D, 'in use by a setting') and Exists(D + '\config.ini'),
      'P protected drive alias that holds the data folder: nothing removed');
    Detail(R);
  end else begin
    Check(True, 'P drive alias: not created by the runner; junction aliases covered');
    Check(True, 'P drive alias parent: not created by the runner');
  end;

  { I: report text }
  RemovePlayerData(Lad, 'sightline-pd-d', None);
  Msg := PlayerDataReport(Lad + '\sightline-pd-d', PD_INCOMPLETE, PD_COMPLETE);
  Check((Pos('assets\renamed.bin (game file)', Msg) > 0) and (Pos('Game files were not removed.', Msg) > 0) and
    (Pos('registry were removed', Msg) > 0), 'I report lists kept items relative to the folder');

  { J: settings key scoped to the identity }
  RegWriteStringValue(HKEY_CURRENT_USER, RegKey, 'RomPath', 'C:\x\game.z64');
  RegWriteDWordValue(HKEY_CURRENT_USER, RegKey, 'CheckUpdates', 1);
  RegWriteStringValue(HKEY_CURRENT_USER, RegKey + '\Sub', 'V', 'x');
  RegWriteStringValue(HKEY_CURRENT_USER, RegKey + '-other', 'V', 'kept');
  { synthetic sibling and deeper keys: refused, and their values unchanged }
  Check((RemovePlayerSettings(RegKey + '-other') = PD_REFUSED) and (RemovePlayerSettings(RegKey + '\Sub') = PD_REFUSED) and
    RegQueryStringValue(HKEY_CURRENT_USER, RegKey + '-other', 'V', Msg) and (Msg = 'kept') and
    RegQueryStringValue(HKEY_CURRENT_USER, RegKey + '\Sub', 'V', D) and (D = 'x') and
    RegQueryStringValue(HKEY_CURRENT_USER, RegKey, 'RomPath', Msg) and (Msg = 'C:\x\game.z64'),
    'J sibling and deeper keys refused; their values and the identity key unchanged');
  K := RemovePlayerSettings(RegKey);
  Check((K = PD_COMPLETE) and (not RegKeyExists(HKEY_CURRENT_USER, RegKey)) and
    RegKeyExists(HKEY_CURRENT_USER, RegKey + '-other') and RegKeyExists(HKEY_CURRENT_USER, 'Software'),
    'J settings key and its subkeys removed; sibling key with the same prefix kept');
  Check(RemovePlayerSettings(RegKey) = PD_ABSENT, 'J again: absent');
  Check((RemovePlayerSettings('Software') = PD_REFUSED) and RegKeyExists(HKEY_CURRENT_USER, 'Software') and
    (RemovePlayerSettings(RegKey + '-other\x') = PD_REFUSED), 'J other keys refused');
  RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, RegKey + '-other');
end;

function InitializeSetup: Boolean;
begin
  Work := ExpandConstant('{param:WORK}');
  RegKey := '{#PlayerRegPath}';
  FileLink := ExpandConstant('{param:FILELINK}') = '1';
  SubstDrive := ExpandConstant('{param:SUBST}');
  Lad := Work + '\lad';
  Outside := Work + '\outside';
  Report := '';
  Failures := 0;
  if (Work <> '') and DirExists(Lad) and DirExists(Outside) and PlayerSettingsKeyOk(RegKey) and
     (Pos('SightlinePlayerDataTest-', RegKey) > 0) and (not RegKeyExists(HKEY_CURRENT_USER, RegKey)) then
    Run
  else
    Check(False, 'parameters: /WORK must hold lad and outside; compile with PlayerRegPath an absent Software\SightlinePlayerDataTest-<id>');
  SaveStringToFile(Work + '\result.txt', Report + 'failures=' + IntToStr(Failures) + #13#10, False);
  Result := False;
end;
