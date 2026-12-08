{ Cleanup after an upgrade from a 32-bit install mode installation (v0.5.0
  and earlier, x86 payload) to this 64-bit install mode installation (x64
  payload, ArchitecturesInstallIn64BitMode). It lives in its own file so
  tools/windows/installer/test-upgradecleanup.iss compiles and runs this
  exact code against synthetic folders
  (tools/windows/test-installer-upgradecleanup.ps1).

  Why. Inno Setup keeps 32-bit and 64-bit install mode uninstall logs apart:
  two installations are the "same application" for log appending only with
  the same AppId, the same administrative or non administrative install mode
  and the same 32-bit or 64-bit install mode
  (https://jrsoftware.org/inno-setup/documentation/topic_sameappnotes.htm).
  Measured with Inno Setup 6.7.1 on a disposable identity
  (build/diag/r236): installing the x64 setup over a v0.5.0 installation
  writes a new unins001.exe/unins001.dat, points the uninstall entry at it,
  and leaves the old unins000.exe/unins000.dat in the program folder. The
  upgrade creates no folders (all already exist), so the new log records no
  folder removals; uninstalling then leaves every installed folder (682,
  empty), the old uninstaller pair, and the v0.5.0 Start-menu link
  "Sightline settings", which no later version creates.

  What runs, and when.
    RetireOtherModeUninstallLogs  after a successful install (ssPostInstall)
      in 64-bit install mode only. Deletes unins???.exe/.dat pairs in the
      program folder whose log header is the 32-bit install mode ID and
      whose AppId is this installer's, and only after confirming that the
      uninstall entry already names this install's own uninstaller and that
      its log is a 64-bit install mode log of this AppId. The old
      uninstaller is never run. A setup that stops before ssPostInstall
      changes nothing here, so the earlier installation's uninstaller and
      entry stay usable.
    RemoveLegacySettingsLink      after a successful install. Deletes the
      group's "Sightline settings.lnk" only when it is an ordinary file
      whose target is <app>\Sightline.exe with the arguments --settings,
      the group folder and every folder above it are plain folders, and the
      program folder is a plain folder.
    RemoveEmptyInstallDirs        after uninstall (usPostUninstall, which
      runs once the uninstaller has removed its files and its own exe and
      log). Removes empty folders bottom-up inside the installed trees
      (data, LICENSES, tools), then the program folder if it is empty.

  Log header. Measured on uninstall logs written by Inno Setup 6.7.1: the
  first 64 bytes hold the ID, "Inno Setup Uninstall Log (b)" in 32-bit
  install mode and "Inno Setup Uninstall Log (b) 64-bit" in 64-bit install
  mode, zero-padded; the next 128 bytes hold the AppId, zero-terminated.

  Safety. No file other than the matched uninstaller pair (and its .msg)
  and the matched link is ever deleted; folders are removed only with
  RemoveDir, which fails on a folder that is not empty, so a folder holding
  any file stays with all its parents. A junction, symbolic link or other
  reparse point is never descended into or removed, and a program folder
  that is itself one is left alone.

  Boundaries. The Start-menu link is the only deletion made in a folder
  this installer does not own, so its whole folder path is checked for
  links. The uninstaller pair and empty folders are deleted only inside the
  program folder itself, through the same path Setup installed into and the
  uninstaller removes from; folders above the program folder are not
  checked. A subst or mapped drive letter has no reparse point and is not
  detected. Checks and deletions are separate calls, so a folder replaced by
  a link between them by another process of the same user is not detected;
  such a process can already change these folders directly. }

const
  UC_ATTR_DIRECTORY = 16;
  UC_ATTR_REPARSE = 1024;
  UC_LOG_ID_32 = 'Inno Setup Uninstall Log (b)';
  UC_LOG_ID_64 = 'Inno Setup Uninstall Log (b) 64-bit';
  UC_SETTINGS_LINK = 'Sightline settings.lnk';
  UC_MAX_DEPTH = 64;

var
  UCRemovedDirs: Integer;

function UCGetFileAttributes(lpFileName: String): Integer;
  external 'GetFileAttributesW@kernel32.dll stdcall';

{ Path exists and is a file, not a link. }
function UCIsPlainFile(const Path: String): Boolean;
var
  A: Integer;
begin
  A := UCGetFileAttributes(Path);
  Result := (A <> -1) and ((A and (UC_ATTR_DIRECTORY or UC_ATTR_REPARSE)) = 0);
end;

{ Path exists and is a folder, not a junction or link. }
function UCIsPlainDir(const Path: String): Boolean;
var
  A: Integer;
begin
  A := UCGetFileAttributes(Path);
  Result := (A <> -1) and ((A and UC_ATTR_DIRECTORY) <> 0) and ((A and UC_ATTR_REPARSE) = 0);
end;

function UCUnquote(const S: String): String;
begin
  Result := Trim(S);
  if (Length(Result) >= 2) and (Result[1] = '"') and (Result[Length(Result)] = '"') then
    Result := Copy(Result, 2, Length(Result) - 2);
end;

{ DatPath is an ordinary file holding an uninstall log whose 64-byte ID field
  is exactly LogId, zero-padded, and whose AppId field is exactly AppId. }
function UCIsLogFor(const DatPath, AppId, LogId: String): Boolean;
var
  S, Field, Id, Want: AnsiString;
  Z: Integer;
begin
  Result := False;
  if (AppId = '') or (not UCIsPlainFile(DatPath)) then Exit;
  if not LoadStringFromFile(DatPath, S) then Exit;
  if Length(S) < 192 then Exit;
  Id := LogId;
  while Length(Id) < 64 do Id := Id + #0;
  if Copy(S, 1, 64) <> Id then Exit;
  Field := Copy(S, 65, 128);
  Z := Pos(#0, Field);
  if Z = 0 then Exit;
  Want := AppId;
  Result := Copy(Field, 1, Z - 1) = Want;
end;

{ DatPath is an uninstall log written in 32-bit install mode for AppId. }
function UCIs32BitLogFor(const DatPath, AppId: String): Boolean;
begin
  Result := UCIsLogFor(DatPath, AppId, UC_LOG_ID_32);
end;

{ DatPath is an uninstall log written in 64-bit install mode for AppId. }
function UCIs64BitLogFor(const DatPath, AppId: String): Boolean;
begin
  Result := UCIsLogFor(DatPath, AppId, UC_LOG_ID_64);
end;

{ Path or one of its parent folders is a junction, symbolic link, mount
  point or other reparse point, or a part of it cannot be read. Each part
  from Path up to its root is checked by its attributes. }
function UCPathHasLink(const Path: String): Boolean;
var
  P, Up: String;
  A: Integer;
begin
  Result := True;
  P := RemoveBackslashUnlessRoot(Path);
  if P = '' then Exit;
  while True do begin
    A := UCGetFileAttributes(P);
    if (A = -1) or ((A and UC_ATTR_REPARSE) <> 0) then Exit;
    Up := ExtractFileDir(P);
    if (Up = '') or (CompareText(Up, P) = 0) then Break;
    P := Up;
  end;
  Result := False;
end;

function UCListNames(const Dir, Pattern: String; const Dirs: Boolean): TArrayOfString;
var
  FindRec: TFindRec;
begin
  SetArrayLength(Result, 0);
  if FindFirst(Dir + '\' + Pattern, FindRec) then
    try
      repeat
        if (FindRec.Name <> '.') and (FindRec.Name <> '..') and
           (((FindRec.Attributes and UC_ATTR_DIRECTORY) <> 0) = Dirs) then begin
          SetArrayLength(Result, GetArrayLength(Result) + 1);
          Result[GetArrayLength(Result) - 1] := FindRec.Name;
        end;
      until not FindNext(FindRec);
    finally
      FindClose(FindRec);
    end;
end;

{ Deletes the 32-bit install mode uninstall logs of AppId in AppDir, with
  their uninstallers. CurrentExe is this install's uninstaller (the
  uninstallexe constant) and
  RegisteredExe the uninstall entry's UninstallString; both must name the
  same uninstaller in AppDir, and its log must be a 64-bit install mode log
  of AppId, or nothing is deleted: an earlier uninstaller is removed only
  once a working replacement for this application is in place.
  A pair whose uninstaller exists but cannot be deleted keeps its log.
  Returns the number of logs deleted, or -1 when refused. }
function RetireOtherModeUninstallLogs(const AppDir, CurrentExe, RegisteredExe, AppId: String): Integer;
var
  Names: TArrayOfString;
  CurrentDat, Dat, Exe, Msg: String;
  I: Integer;
begin
  Result := 0;
  CurrentDat := ChangeFileExt(CurrentExe, '.dat');
  if (not UCIsPlainDir(AppDir)) or (not UCIsPlainFile(CurrentExe)) or
     (CompareText(ExtractFileDir(CurrentExe), RemoveBackslash(AppDir)) <> 0) or
     (CompareText(UCUnquote(RegisteredExe), CurrentExe) <> 0) then begin
    Log('Upgrade cleanup: earlier uninstall logs not checked; the uninstall entry does not name ' +
      CurrentExe + ' in a plain program folder.');
    Result := -1;
    Exit;
  end;
  if not UCIs64BitLogFor(CurrentDat, AppId) then begin
    Log('Upgrade cleanup: earlier uninstall logs not checked; ' + CurrentDat +
      ' is not a 64-bit install mode log of this application.');
    Result := -1;
    Exit;
  end;
  Names := UCListNames(RemoveBackslash(AppDir), 'unins???.dat', False);
  for I := 0 to GetArrayLength(Names) - 1 do begin
    Dat := RemoveBackslash(AppDir) + '\' + Names[I];
    if CompareText(Dat, CurrentDat) = 0 then Continue;
    if not UCIs32BitLogFor(Dat, AppId) then begin
      Log('Upgrade cleanup: kept ' + Dat + ' (not a 32-bit install mode log of this application).');
      Continue;
    end;
    Exe := ChangeFileExt(Dat, '.exe');
    Msg := ChangeFileExt(Dat, '.msg');
    if UCGetFileAttributes(Exe) <> -1 then
      if not (UCIsPlainFile(Exe) and DeleteFile(Exe)) then begin
        Log('Upgrade cleanup: kept ' + Dat + ' because ' + Exe + ' could not be removed.');
        Continue;
      end;
    if UCIsPlainFile(Msg) then DeleteFile(Msg);
    if DeleteFile(Dat) then begin
      Result := Result + 1;
      Log('Upgrade cleanup: removed the 32-bit install mode uninstaller ' + Exe + ' and its log.');
    end else
      Log('Upgrade cleanup: ' + Dat + ' could not be removed.');
  end;
end;

{ Deletes GroupDir\Sightline settings.lnk when it is an ordinary file that
  opens AppDir\Sightline.exe --settings. GroupDir and every folder above it
  must be plain folders (UCPathHasLink), so the deletion cannot reach a
  folder outside the Start-menu path as spelled; AppDir must be a plain
  folder. Returns True when it was deleted. }
function RemoveLegacySettingsLink(const GroupDir, AppDir: String): Boolean;
var
  Link, Target, Args: String;
  Shell, Shortcut: Variant;
begin
  Result := False;
  if (GroupDir = '') or (AppDir = '') then Exit;
  Link := AddBackslash(GroupDir) + UC_SETTINGS_LINK;
  if UCGetFileAttributes(Link) = -1 then Exit;
  if UCPathHasLink(GroupDir) or (not UCIsPlainDir(RemoveBackslash(AppDir))) then begin
    Log('Upgrade cleanup: kept ' + Link + ' (the group folder, a folder above it or the program folder is a link).');
    Exit;
  end;
  if not UCIsPlainFile(Link) then begin
    Log('Upgrade cleanup: kept ' + Link + ' (not an ordinary file).');
    Exit;
  end;
  try
    Shell := CreateOleObject('WScript.Shell');
    Shortcut := Shell.CreateShortcut(Link);
    Target := Shortcut.TargetPath;
    Args := Shortcut.Arguments;
  except
    Log('Upgrade cleanup: kept ' + Link + ' (could not be read).');
    Exit;
  end;
  if (CompareText(Target, AddBackslash(AppDir) + 'Sightline.exe') <> 0) or (Trim(Args) <> '--settings') then begin
    Log('Upgrade cleanup: kept ' + Link + ' (opens something else).');
    Exit;
  end;
  Result := DeleteFile(Link);
  if Result then
    Log('Upgrade cleanup: removed the earlier Start-menu link ' + Link + '.')
  else
    Log('Upgrade cleanup: ' + Link + ' could not be removed.');
end;

{ Removes Dir's empty subfolders bottom-up and then Dir if it is empty. }
function UCRemoveEmptyTree(const Dir: String; const Depth: Integer): Boolean;
var
  Names: TArrayOfString;
  I: Integer;
begin
  Result := False;
  if (Depth > UC_MAX_DEPTH) or (not UCIsPlainDir(Dir)) then Exit;
  Names := UCListNames(Dir, '*', True);
  for I := 0 to GetArrayLength(Names) - 1 do
    UCRemoveEmptyTree(Dir + '\' + Names[I], Depth + 1);
  Result := RemoveDir(Dir);
  if Result then UCRemovedDirs := UCRemovedDirs + 1;
end;

{ Empty folders left in the installed trees of AppDir, then AppDir itself
  when it is empty. Returns True when AppDir is gone. }
function RemoveEmptyInstallDirs(const AppDir: String): Boolean;
var
  Dir: String;
begin
  UCRemovedDirs := 0;
  Dir := RemoveBackslash(AppDir);
  Result := UCGetFileAttributes(Dir) = -1;
  if Result or (not UCIsPlainDir(Dir)) then Exit;
  UCRemoveEmptyTree(Dir + '\data', 0);
  UCRemoveEmptyTree(Dir + '\LICENSES', 0);
  UCRemoveEmptyTree(Dir + '\tools', 0);
  Result := RemoveDir(Dir);
  if Result then UCRemovedDirs := UCRemovedDirs + 1;
  if Result then
    Log('Upgrade cleanup: removed ' + IntToStr(UCRemovedDirs) + ' empty folders, the program folder included.')
  else
    Log('Upgrade cleanup: removed ' + IntToStr(UCRemovedDirs) + ' empty folders; the program folder is kept.');
end;
