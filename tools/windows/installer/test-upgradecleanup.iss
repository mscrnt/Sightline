; Isolated check of upgradecleanup.iss: the installer's and uninstaller's
; upgrade cleanup code, compiled by the same Inno Setup compiler, run against
; synthetic folders that tools/windows/test-installer-upgradecleanup.ps1
; prepares (uninstall-log headers, Start-menu links, junctions). Everything
; happens in InitializeSetup, which then returns False: no wizard is shown,
; nothing is installed and no uninstall entry is written.
;
; Parameters: /WORK=<scratch folder prepared by the runner>
;             /FILELINK=1 when the runner could create a file symbolic link
;             /TRUSTED=1 with /TVIA=<folder through Local Settings> and
;             /TPLAIN=<the same folder by its plain path> when the runner
;             found the system junction usable
; Report: <WORK>\result.txt, one "ok" / "FAIL" line per check, then
; "failures=<n>".

#define TestAppId "SightlineUpgradeCleanupTest"

[Setup]
AppName=Sightline upgrade cleanup test
AppVersion=0
CreateAppDir=no
Uninstallable=no
PrivilegesRequired=lowest
OutputBaseFilename=test-upgradecleanup
DisableWelcomePage=yes

[Code]
#include "upgradecleanup.iss"

var
  Work, Report: String;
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
  Result := UCGetFileAttributes(Path) <> -1;
end;

{ Dir holds the earlier 32-bit pair of this AppId (unins000, with a .msg)
  and this install's unins001.exe with an unacceptable unins001.dat; the
  entry names unins001.exe. Retirement must refuse and keep the pair. }
function KeepsEarlierPair(const Dir: String): Boolean;
begin
  Result := (RetireOtherModeUninstallLogs(Dir, Dir + '\unins001.exe', '"' + Dir + '\unins001.exe"', '{#TestAppId}') = -1) and
    Exists(Dir + '\unins000.exe') and Exists(Dir + '\unins000.dat') and Exists(Dir + '\unins000.msg') and
    Exists(Dir + '\unins001.exe') and Exists(Dir + '\unins001.dat');
end;

procedure Run;
var
  L, A, C, G, S, T: String;
  R: Integer;
begin
  L := Work + '\logs';
  Check(UCIs32BitLogFor(L + '\h32.dat', '{#TestAppId}'), 'header: 32-bit install mode log of this AppId');
  Check(not UCIs32BitLogFor(L + '\h64.dat', '{#TestAppId}'), 'header: 64-bit install mode log refused');
  Check(not UCIs32BitLogFor(L + '\other.dat', '{#TestAppId}'), 'header: another AppId refused');
  Check(not UCIs32BitLogFor(L + '\prefix.dat', '{#TestAppId}'), 'header: AppId that only starts with this one refused');
  Check(not (UCIs32BitLogFor(L + '\short.dat', '{#TestAppId}') or UCIs32BitLogFor(L + '\noterm.dat', '{#TestAppId}') or
    UCIs32BitLogFor(L + '\idtail.dat', '{#TestAppId}') or UCIs32BitLogFor(L + '\absent.dat', '{#TestAppId}') or
    UCIs32BitLogFor(L + '\h32.dat', '')),
    'header: short, unterminated AppId, ID with trailing bytes, missing file and empty AppId refused');
  Check(UCIs64BitLogFor(L + '\h64.dat', '{#TestAppId}'), 'header: 64-bit install mode log of this AppId');
  Check(not (UCIs64BitLogFor(L + '\h32.dat', '{#TestAppId}') or UCIs64BitLogFor(L + '\other64.dat', '{#TestAppId}') or
    UCIs64BitLogFor(L + '\idtail64.dat', '{#TestAppId}') or UCIs64BitLogFor(L + '\garbage.dat', '{#TestAppId}')),
    'header: as a 64-bit log, the 32-bit ID, another AppId, ID with trailing bytes and malformed bytes refused');

  { A: an upgraded program folder. unins000 = earlier 32-bit log of this
    application, unins001 = this install's own, unins002 = another
    application's 32-bit log. }
  A := Work + '\a';
  R := RetireOtherModeUninstallLogs(A, A + '\unins000.exe', '"' + A + '\unins000.exe"', '{#TestAppId}');
  Check((R = -1) and Exists(A + '\unins000.exe') and Exists(A + '\unins000.dat') and Exists(A + '\unins002.dat'),
    'A own log is the 32-bit one: refused, every log kept');
  R := RetireOtherModeUninstallLogs(A, A + '\unins001.exe', '"' + A + '\unins000.exe"', '{#TestAppId}');
  Check((R = -1) and Exists(A + '\unins000.dat'), 'A refused when the entry names another uninstaller');
  R := RetireOtherModeUninstallLogs(A, A + '\unins001.exe', '"' + A + '\unins001.exe"', '{#TestAppId}');
  Check((R = 1) and (not Exists(A + '\unins000.exe')) and (not Exists(A + '\unins000.dat')) and
    (not Exists(A + '\unins000.msg')), 'A earlier 32-bit uninstaller, log and messages removed');
  Check(Exists(A + '\unins001.exe') and Exists(A + '\unins001.dat'), 'A own uninstaller and log kept');
  Check(Exists(A + '\unins002.exe') and Exists(A + '\unins002.dat'), 'A another application''s log kept');
  Check(Exists(A + '\Sightline.exe') and Exists(A + '\tools\keep.txt'), 'A program files untouched');
  R := RetireOtherModeUninstallLogs(A, A + '\unins001.exe', A + '\unins001.exe', '{#TestAppId}');
  Check(R = 0, 'A again (unquoted entry): nothing left to remove');

  { B: this install's log is missing. }
  R := RetireOtherModeUninstallLogs(Work + '\b', Work + '\b\unins001.exe', Work + '\b\unins001.exe', '{#TestAppId}');
  Check((R = -1) and Exists(Work + '\b\unins000.dat') and Exists(Work + '\b\unins000.exe'),
    'B own log missing: refused, nothing deleted');

  { F1-F3: this install's log is present but not a 64-bit install mode log
    of this AppId; the entry names this install's uninstaller. }
  Check(KeepsEarlierPair(Work + '\f1'), 'F1 own log malformed: refused, earlier uninstaller, log and messages kept');
  Check(KeepsEarlierPair(Work + '\f2'), 'F2 own log is a 32-bit log: refused, earlier uninstaller, log and messages kept');
  Check(KeepsEarlierPair(Work + '\f3'), 'F3 own log belongs to another AppId: refused, earlier uninstaller, log and messages kept');

  { C: the earlier uninstaller name is a junction. }
  C := Work + '\c';
  R := RetireOtherModeUninstallLogs(C, C + '\unins001.exe', C + '\unins001.exe', '{#TestAppId}');
  Check((R = 0) and Exists(C + '\unins000.exe') and Exists(C + '\unins000.dat') and
    Exists(Work + '\outside\exe-target\keep.txt'), 'C linked uninstaller name: link, log and target kept');

  { E: the earlier uninstaller name is a file symbolic link. }
  if ExpandConstant('{param:FILELINK|0}') = '1' then begin
    R := RetireOtherModeUninstallLogs(Work + '\e', Work + '\e\unins001.exe', Work + '\e\unins001.exe', '{#TestAppId}');
    Check((R = 0) and Exists(Work + '\e\unins000.exe') and Exists(Work + '\e\unins000.dat') and
      Exists(Work + '\outside\exe-file.bin'), 'E linked uninstaller file: link, log and target kept');
  end else
    Check(True, 'E file symbolic link: not created by the runner (no privilege); junction cases cover links');

  { D: the program folder is a junction. }
  R := RetireOtherModeUninstallLogs(Work + '\d', Work + '\d\unins001.exe', Work + '\d\unins001.exe', '{#TestAppId}');
  Check((R = -1) and Exists(Work + '\outside\d-target\unins000.dat'), 'D linked program folder: refused');

  { G: Start-menu links. }
  G := Work + '\group';
  Check(RemoveLegacySettingsLink(G, A) and (not Exists(G + '\Sightline settings.lnk')),
    'G earlier settings link that opens <app>\Sightline.exe --settings removed');
  Check(Exists(G + '\Sightline.lnk') and Exists(G + '\Sightline Launcher.lnk'), 'G other links kept');
  Check((not RemoveLegacySettingsLink(G, A)), 'G again: nothing to remove');
  Check((not RemoveLegacySettingsLink(Work + '\group-other-target', A)) and
    Exists(Work + '\group-other-target\Sightline settings.lnk'), 'G link to another program kept');
  Check((not RemoveLegacySettingsLink(Work + '\group-other-args', A)) and
    Exists(Work + '\group-other-args\Sightline settings.lnk'), 'G link with other arguments kept');
  Check((not RemoveLegacySettingsLink(Work + '\group-junction', A)) and
    Exists(Work + '\group-junction\Sightline settings.lnk') and Exists(Work + '\outside\lnk-target\keep.txt'),
    'G link name that is a junction kept with its target');
  Check((not RemoveLegacySettingsLink('', A)) and (not RemoveLegacySettingsLink(G, '')), 'G empty paths refused');
  { P: the path check itself. A junction's own attributes are readable
    without following it; a part that cannot be read counts as a link. }
  Check(UCPathHasLink(Work + '\group-linked'), 'P a junction as the last part of the path is a link');
  Check(not UCPathHasLink(Work + '\group'), 'P a path of plain folders has no link');
  Check(UCPathHasLink(Work + '\group-parent\Sightline') and UCPathHasLink(Work + '\absent-group'),
    'P a path that cannot be read through a junction, or does not exist, counts as a link');

  { Junctions this account created: Setup cannot follow them (error 448), so
    these hold whether or not the guard does; case T below needs a junction
    Setup follows. }
  Check((not RemoveLegacySettingsLink(Work + '\group-linked', A)) and
    Exists(Work + '\outside\glink-target\Sightline settings.lnk'),
    'G linked group folder (unfollowed junction): the matching link in its target kept');
  Check((not RemoveLegacySettingsLink(Work + '\group-parent\Sightline', A)) and
    Exists(Work + '\outside\gparent-target\Sightline\Sightline settings.lnk'),
    'G group folder under a linked parent (unfollowed junction): the matching link in the target kept');
  Check((not RemoveLegacySettingsLink(Work + '\group-appdir', Work + '\d')) and
    Exists(Work + '\group-appdir\Sightline settings.lnk'),
    'G linked program folder: the link that opens it kept');

  { T: one group folder, reached through the system junction
    "%USERPROFILE%\Local Settings" (which Setup follows) and by its plain
    path. Only the plain spelling may remove the link. }
  if ExpandConstant('{param:TRUSTED|0}') = '1' then begin
    T := ExpandConstant('{param:TVIA}') + '\group';
    Check(Exists(T + '\Sightline settings.lnk') and UCPathHasLink(T) and
      (not UCPathHasLink(ExpandConstant('{param:TPLAIN}') + '\group')),
      'T the link is visible through the followed junction, and only that spelling has a link in its path');
    Check((not RemoveLegacySettingsLink(T, A)) and Exists(T + '\Sightline settings.lnk'),
      'T group folder under a followed junction: the matching link kept');
    Check(RemoveLegacySettingsLink(ExpandConstant('{param:TPLAIN}') + '\group', A) and
      (not Exists(ExpandConstant('{param:TPLAIN}') + '\group\Sightline settings.lnk')),
      'T the same folder by its plain path: the matching link removed');
  end else begin
    Check(True, 'T followed-junction case: not available (skipped)');
    Check(True, 'T followed-junction case: not available (skipped)');
    Check(True, 'T followed-junction case: not available (skipped)');
  end;

  { S: empty-folder sweep. }
  S := Work + '\s1';
  Check((not RemoveEmptyInstallDirs(S)) and (not Exists(S + '\data')) and (not Exists(S + '\tools')) and
    Exists(S + '\LICENSES\third-party\keep.txt') and (not Exists(S + '\LICENSES\empty')) and Exists(S),
    'S1 empty installed folders removed; a folder with a file kept with its parents and the program folder');
  S := Work + '\s2';
  Check(RemoveEmptyInstallDirs(S) and (not Exists(S)), 'S2 only empty folders: program folder removed too');
  S := Work + '\s3';
  Check((not RemoveEmptyInstallDirs(S)) and Exists(S + '\mine') and Exists(S + '\notes.txt') and
    (not Exists(S + '\data')), 'S3 own top-level folder and file in the program folder kept');
  S := Work + '\s4';
  Check((not RemoveEmptyInstallDirs(S)) and Exists(S + '\tools\linked') and Exists(S + '\tools\linked-empty') and
    Exists(Work + '\outside\tree-target\keep.txt') and Exists(Work + '\outside\empty-target') and
    (not Exists(S + '\data')), 'S4 junctions inside the trees kept, their targets untouched');
  S := Work + '\s5';
  Check((not RemoveEmptyInstallDirs(S)) and Exists(S) and Exists(Work + '\outside\s5-target\data\empty'),
    'S5 linked program folder: nothing removed through it');
  Check(RemoveEmptyInstallDirs(Work + '\absent'), 'S6 absent program folder: nothing to do');
  S := Work + '\s7';
  Check((not RemoveEmptyInstallDirs(S)) and Exists(S + '\baserom.u.z64') and (not Exists(S + '\tools')),
    'S7 a game file in the program folder keeps it');
end;

function InitializeSetup: Boolean;
begin
  Result := False;
  Work := ExpandConstant('{param:WORK}');
  Report := '';
  Failures := 0;
  if (Work = '') or (not DirExists(Work)) then begin
    Log('test-upgradecleanup: /WORK is missing');
    Exit;
  end;
  try
    Run;
  except
    Check(False, 'exception: ' + GetExceptionMessage);
  end;
  SaveStringToFile(Work + '\result.txt', Report + 'failures=' + IntToStr(Failures) + #13#10, False);
end;
