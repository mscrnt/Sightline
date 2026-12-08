{ Removal of one installer identity's player data and settings, for the
  uninstaller's "remove my saves and settings" choice. It lives in its own
  file so tools/windows/installer/test-playerdata.iss compiles and runs this
  exact code against synthetic folders and a scratch registry key
  (tools/windows/test-installer-playerdata.ps1).

  Scope. Only <LocalAppData>\<Folder> (the identity's player-data folder,
  whose name must start with "sightline") and the one HKCU settings key the
  installer is compiled for (PlayerRegPath, exact match) are touched. A
  sibling, parent or deeper key, or another identity's key, is refused, so
  no other identity's key name appears in a compiled installer. Inside the
  folder only the entries
  Sightline creates are removed:
    folders  runs, crashes (launcher and game), cache (Community HD and XBLA
             preparation), assets (packs and models), updates (updater)
    files    config.ini and config.ini.* (temporary and installer copies),
             eeprom.bin and eeprom.bin.* (lock, legacy .style, temporary)
  Anything else at the top of the folder was not created by Sightline and is
  kept and reported, so the folder itself stays.

  Safety. A junction, symbolic link or other reparse point is never followed:
  inside the folder only the link itself is removed (RemoveDirectory and
  DeleteFile act on the link, not its target), and a player-data folder that
  is itself a link is refused as a whole. A file that looks like a game file
  (.z64, .n64, .v64, or exactly the 12 MiB game-file size) is kept wherever
  it is. A path in Guarded (the stored RomPath, the install folder, SL_*
  path variables) is kept, and so is everything under it; a protected path
  that contains the folder refuses the whole folder.

  A protected path can name the same file through another spelling: case,
  "/", "." and short names (PDNormalize), or a drive alias, junction or
  symbolic link somewhere along it. So each protected path is also recorded
  at its real location, resolved by the file system (PDResolve), and each
  entry is compared at its real location too: the data folder's resolved
  location plus the entry's path inside it, which is exact because removal
  never descends into a link. A protected path that exists but whose real
  location cannot be established refuses the whole folder. Setup and the
  uninstaller run with Windows' redirection trust mitigation (measured with
  Inno Setup 6.7.1: opening a path through a junction created without
  elevation fails with ERROR_UNTRUSTED_MOUNT_POINT, 448), so a protected path
  through such a junction is never resolved and always refuses the folder.
  Every kept item is recorded in PDKept for the report. }

#ifndef PlayerRegPath
  #error playerdata.iss needs PlayerRegPath, the one settings key this installer identity owns
#endif
#if (Copy(PlayerRegPath, 1, 18) != "Software\Sightline") || (Pos("\", Copy(PlayerRegPath, 10)) != 0) || (Pos("/", PlayerRegPath) != 0)
  #error PlayerRegPath must be one key directly under HKCU\Software whose name starts with Sightline
#endif

const
  PD_ATTR_READONLY = 1;
  PD_ATTR_DIRECTORY = 16;
  PD_ATTR_REPARSE = 1024;
  PD_ATTR_NORMAL = 128;
  PD_GAME_FILE_BYTES = 12582912;

  { what the uninstaller does with the player data }
  PD_KEEP = 0;
  PD_REMOVE = 1;
  PD_CANCEL = 2;

  { results of RemovePlayerData and RemovePlayerSettings }
  PD_ABSENT = 0;
  PD_COMPLETE = 1;
  PD_INCOMPLETE = 2;
  PD_REFUSED = 3;

function PDGetFileAttributes(lpFileName: String): Integer;
  external 'GetFileAttributesW@kernel32.dll stdcall';
function PDSetFileAttributes(lpFileName: String; dwFileAttributes: Cardinal): Boolean;
  external 'SetFileAttributesW@kernel32.dll stdcall';
function PDGetLongPathName(lpszShortPath: String; lpszLongPath: String; cchBuffer: Cardinal): Cardinal;
  external 'GetLongPathNameW@kernel32.dll stdcall';
{ Setup and the uninstaller are 32-bit processes (Inno Setup 6), so a handle
  fits in an Integer. A handle that did not fit would fail to resolve, which
  refuses removal rather than allowing it. }
function PDCreateFile(lpFileName: String; dwDesiredAccess, dwShareMode, lpSecurityAttributes,
  dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile: Cardinal): Integer;
  external 'CreateFileW@kernel32.dll stdcall';
function PDGetFinalPathName(hFile: Integer; lpszFilePath: String; cchFilePath, dwFlags: Cardinal): Cardinal;
  external 'GetFinalPathNameByHandleW@kernel32.dll stdcall';
function PDCloseHandle(hObject: Integer): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';

const
  PD_FILE_READ_ATTRIBUTES = $80;
  PD_SHARE_ALL = 7;
  PD_OPEN_EXISTING = 3;
  PD_FLAG_BACKUP_SEMANTICS = $02000000;
  PD_ERROR_FILE_NOT_FOUND = 2;
  PD_ERROR_PATH_NOT_FOUND = 3;
  { marks a protected path whose real location could not be established }
  PD_UNRESOLVED = '?';

var
  PDKept: TArrayOfString;
  PDRemovedCount: Integer;
  { the data folder being removed, as spelled and at its real location }
  PDDataDir, PDDataReal: String;

{ The uninstaller's decision. A silent uninstall (/SILENT, /VERYSILENT) always
  keeps the data: no command-line flag selects removal. Interactively the
  dialog's first button (IDYES) keeps, the second (IDNO) removes, and Cancel,
  closing the dialog or any other result stops the uninstall. }
function PlayerDataAction(const Silent: Boolean; const Answer: Integer): Integer;
begin
  if Silent then
    Result := PD_KEEP
  else if Answer = IDYES then
    Result := PD_KEEP
  else if Answer = IDNO then
    Result := PD_REMOVE
  else
    Result := PD_CANCEL;
end;

{ An absolute path with "/" as "\", "." and ".." resolved, the long form of
  each existing component, and no trailing backslash. '' stays ''. }
function PDNormalize(const Path: String): String;
var
  S, Buf: String;
  N: Cardinal;
begin
  S := Trim(Path);
  if (Length(S) >= 2) and (S[1] = '"') and (S[Length(S)] = '"') then
    S := Copy(S, 2, Length(S) - 2);
  Result := '';
  if S = '' then Exit;
  StringChangeEx(S, '/', '\', True);
  S := ExpandFileName(S);
  SetLength(Buf, 32767);
  N := PDGetLongPathName(S, Buf, 32767);
  if (N > 0) and (N < 32767) then S := Copy(Buf, 1, N);
  Result := RemoveBackslashUnlessRoot(S);
end;

{ Path is Root or lies under it (both normalized; case-insensitive). }
function PDWithin(const Path, Root: String): Boolean;
var
  Prefix: String;
begin
  Result := False;
  if (Root = '') or (Path = '') then Exit;
  if CompareText(Path, Root) = 0 then begin
    Result := True;
    Exit;
  end;
  Prefix := AddBackslash(Root);
  Result := CompareText(Copy(Path, 1, Length(Prefix)), Prefix) = 0;
end;

{ The real location of a normalized Path, as the file system reports it for
  an open handle (GetFinalPathNameByHandleW): junctions, symbolic links and
  mount points along the path are resolved. Opening asks only for attributes;
  nothing is read, written or deleted. When Path does not exist, its nearest
  existing parent is resolved and the rest appended; a path none of whose
  parts exist resolves to itself. Ok is False when an existing part cannot
  be opened or resolved, or a part's existence cannot be determined. }
function PDResolve(const Path: String; var Ok: Boolean): String;
var
  Head, Tail, Buf: String;
  H: Integer;
  N: Cardinal;
  Err: Integer;
begin
  Ok := True;
  Result := Path;
  if Path = '' then Exit;
  Head := Path;
  Tail := '';
  while PDGetFileAttributes(Head) = -1 do begin
    Err := DLLGetLastError;
    if (Err <> PD_ERROR_FILE_NOT_FOUND) and (Err <> PD_ERROR_PATH_NOT_FOUND) then begin
      Ok := False;
      Exit;
    end;
    if (ExtractFileDir(Head) = Head) or (ExtractFileDir(Head) = '') then Exit;
    Tail := '\' + ExtractFileName(Head) + Tail;
    Head := ExtractFileDir(Head);
  end;
  H := PDCreateFile(Head, PD_FILE_READ_ATTRIBUTES, PD_SHARE_ALL, 0, PD_OPEN_EXISTING,
    PD_FLAG_BACKUP_SEMANTICS, 0);
  if (H = -1) or (H = 0) then begin
    Ok := False;
    Exit;
  end;
  SetLength(Buf, 32767);
  N := PDGetFinalPathName(H, Buf, 32767, 0);
  PDCloseHandle(H);
  if (N = 0) or (N >= 32767) then begin
    Ok := False;
    Exit;
  end;
  Buf := Copy(Buf, 1, N);
  if CompareText(Copy(Buf, 1, 8), '\\?\UNC\') = 0 then
    Buf := '\\' + Copy(Buf, 9, Length(Buf))
  else if Copy(Buf, 1, 4) = '\\?\' then
    Buf := Copy(Buf, 5, Length(Buf));
  if Tail = '' then
    Result := RemoveBackslashUnlessRoot(Buf)
  else
    Result := RemoveBackslash(Buf) + Tail;
end;

procedure PDAddGuard(var Guarded: TArrayOfString; const P: String);
begin
  SetArrayLength(Guarded, GetArrayLength(Guarded) + 1);
  Guarded[GetArrayLength(Guarded) - 1] := P;
end;

{ Records Path as written (normalized) and at its real location; a path whose
  real location cannot be established is recorded as unresolved. }
procedure PDProtect(var Guarded: TArrayOfString; const Path: String);
var
  P, Real: String;
  Ok: Boolean;
begin
  P := PDNormalize(Path);
  if P = '' then Exit;
  PDAddGuard(Guarded, P);
  Real := PDResolve(P, Ok);
  if not Ok then
    PDAddGuard(Guarded, PD_UNRESOLVED + P)
  else if CompareText(Real, P) <> 0 then
    PDAddGuard(Guarded, Real);
end;

function PDHasUnresolved(const Guarded: TArrayOfString): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 0 to GetArrayLength(Guarded) - 1 do
    if Copy(Guarded[I], 1, 1) = PD_UNRESOLVED then begin
      Result := True;
      Exit;
    end;
end;

{ Path's real location: inside the data folder (never through a link, see
  PDRemoveEntry) it is the folder's real location plus the rest of Path. }
function PDRealOf(const P: String): String;
begin
  Result := P;
  if (PDDataDir <> '') and PDWithin(P, PDDataDir) then
    Result := PDDataReal + Copy(P, Length(PDDataDir) + 1, Length(P));
end;

{ Path, as written or at its real location, is a protected path or lies
  under one. }
function PDIsProtected(const Path: String; const Guarded: TArrayOfString): Boolean;
var
  I: Integer;
  P, Q: String;
begin
  Result := False;
  P := PDNormalize(Path);
  Q := PDRealOf(P);
  for I := 0 to GetArrayLength(Guarded) - 1 do
    if PDWithin(P, Guarded[I]) or PDWithin(Q, Guarded[I]) then begin
      Result := True;
      Exit;
    end;
end;

procedure PDNote(const Path, Reason: String);
begin
  SetArrayLength(PDKept, GetArrayLength(PDKept) + 1);
  PDKept[GetArrayLength(PDKept) - 1] := Path + '|' + Reason;
  Log('Player data kept (' + Reason + '): ' + Path);
end;

function PDGameFileShaped(const Name: String; const Size: Integer): Boolean;
var
  Ext: String;
begin
  Ext := Lowercase(ExtractFileExt(Name));
  Result := (Ext = '.z64') or (Ext = '.n64') or (Ext = '.v64') or
    (Size = PD_GAME_FILE_BYTES);
end;

{ A top-level entry Sightline creates in the player-data folder. }
function PDOwnedName(const Name: String; const IsDir: Boolean): Boolean;
var
  L: String;
begin
  L := Lowercase(Name);
  if IsDir then
    Result := (L = 'runs') or (L = 'crashes') or (L = 'cache') or
      (L = 'assets') or (L = 'updates')
  else
    Result := (L = 'config.ini') or (L = 'eeprom.bin') or
      (Copy(L, 1, 11) = 'config.ini.') or (Copy(L, 1, 11) = 'eeprom.bin.');
end;

function PDListNames(const Dir: String): TArrayOfString;
var
  FindRec: TFindRec;
begin
  SetArrayLength(Result, 0);
  if FindFirst(Dir + '\*', FindRec) then
    try
      repeat
        if (FindRec.Name <> '.') and (FindRec.Name <> '..') then begin
          SetArrayLength(Result, GetArrayLength(Result) + 1);
          Result[GetArrayLength(Result) - 1] := FindRec.Name;
        end;
      until not FindNext(FindRec);
    finally
      FindClose(FindRec);
    end;
end;

{ Removes one entry. An ordinary folder is emptied first and then removed
  when empty; a folder that stays without any kept item inside is itself
  noted. }
procedure PDRemoveEntry(const Path, Name: String; const Guarded: TArrayOfString);
var
  Attr, Size, I, NotesBefore: Integer;
  Names: TArrayOfString;
  Ok: Boolean;
begin
  Attr := PDGetFileAttributes(Path);
  if Attr = -1 then
    PDNote(Path, 'could not be read')
  else if PDIsProtected(Path, Guarded) then
    PDNote(Path, 'in use by a setting')
  else if (Attr and PD_ATTR_REPARSE) <> 0 then begin
    { the link itself, never its target }
    if (Attr and PD_ATTR_DIRECTORY) <> 0 then
      Ok := RemoveDir(Path)
    else
      Ok := DeleteFile(Path);
    if Ok and (PDGetFileAttributes(Path) = -1) then
      PDRemovedCount := PDRemovedCount + 1
    else
      PDNote(Path, 'link could not be removed');
  end else if (Attr and PD_ATTR_DIRECTORY) <> 0 then begin
    NotesBefore := GetArrayLength(PDKept);
    Names := PDListNames(Path);
    for I := 0 to GetArrayLength(Names) - 1 do
      PDRemoveEntry(Path + '\' + Names[I], Names[I], Guarded);
    if RemoveDir(Path) then
      PDRemovedCount := PDRemovedCount + 1
    else if GetArrayLength(PDKept) = NotesBefore then
      PDNote(Path, 'could not be deleted');
  end else if not FileSize(Path, Size) then
    PDNote(Path, 'could not be read')
  else if PDGameFileShaped(Name, Size) then
    PDNote(Path, 'game file')
  else begin
    Ok := DeleteFile(Path);
    if (not Ok) and ((Attr and PD_ATTR_READONLY) <> 0) and
       PDSetFileAttributes(Path, PD_ATTR_NORMAL) then
      Ok := DeleteFile(Path);
    if Ok then
      PDRemovedCount := PDRemovedCount + 1
    else
      PDNote(Path, 'could not be deleted');
  end;
end;

{ Folder is a single path component whose name starts with "sightline", and
  LocalAppData an absolute drive or UNC path. }
function PlayerDataDirOk(const LocalAppData, Folder: String): Boolean;
begin
  Result := (Folder <> '') and (Pos('\', Folder) = 0) and (Pos('/', Folder) = 0) and
    (Pos(':', Folder) = 0) and (Pos('..', Folder) = 0) and
    (CompareText(Copy(Folder, 1, 9), 'sightline') = 0) and
    (((Length(LocalAppData) >= 3) and (LocalAppData[2] = ':') and (LocalAppData[3] = '\')) or
     (Copy(LocalAppData, 1, 2) = '\\'));
end;

function RemovePlayerData(const LocalAppData, Folder: String; const Guarded: TArrayOfString): Integer;
var
  DataDir: String;
  Names: TArrayOfString;
  Attr, I: Integer;
  Ok: Boolean;
begin
  SetArrayLength(PDKept, 0);
  PDRemovedCount := 0;
  PDDataDir := '';
  PDDataReal := '';
  if not PlayerDataDirOk(LocalAppData, Folder) then begin
    PDNote(AddBackslash(LocalAppData) + Folder, 'not the expected data folder');
    Result := PD_REFUSED;
    Exit;
  end;
  DataDir := PDNormalize(AddBackslash(LocalAppData) + Folder);
  Attr := PDGetFileAttributes(DataDir);
  if (Attr = -1) and (not DirExists(DataDir)) and (not FileExists(DataDir)) then begin
    Result := PD_ABSENT;
    Exit;
  end;
  if (Attr = -1) or ((Attr and PD_ATTR_DIRECTORY) = 0) then begin
    PDNote(DataDir, 'not a folder');
    Result := PD_REFUSED;
    Exit;
  end;
  if (Attr and PD_ATTR_REPARSE) <> 0 then begin
    PDNote(DataDir, 'is a link');
    Result := PD_REFUSED;
    Exit;
  end;
  if PDHasUnresolved(Guarded) then begin
    PDNote(DataDir, 'a setting names a path that could not be checked');
    Result := PD_REFUSED;
    Exit;
  end;
  PDDataReal := PDResolve(DataDir, Ok);
  if not Ok then begin
    PDNote(DataDir, 'its real location could not be checked');
    Result := PD_REFUSED;
    Exit;
  end;
  PDDataDir := DataDir;
  if PDIsProtected(DataDir, Guarded) then begin
    PDNote(DataDir, 'in use by a setting');
    Result := PD_REFUSED;
    Exit;
  end;
  Names := PDListNames(DataDir);
  for I := 0 to GetArrayLength(Names) - 1 do begin
    Attr := PDGetFileAttributes(DataDir + '\' + Names[I]);
    if (Attr <> -1) and PDOwnedName(Names[I], (Attr and PD_ATTR_DIRECTORY) <> 0) then
      PDRemoveEntry(DataDir + '\' + Names[I], Names[I], Guarded)
    else
      PDNote(DataDir + '\' + Names[I], 'not created by Sightline');
  end;
  if GetArrayLength(PDKept) = 0 then begin
    if RemoveDir(DataDir) then begin
      PDRemovedCount := PDRemovedCount + 1;
      Result := PD_COMPLETE;
    end else begin
      PDNote(DataDir, 'could not be deleted');
      Result := PD_INCOMPLETE;
    end;
  end else
    Result := PD_INCOMPLETE;
end;

{ Only the settings key this installer identity owns, compared exactly
  (case included) with the name fixed at compile time. }
function PlayerSettingsKeyOk(const Key: String): Boolean;
begin
  Result := (Key <> '') and (Key = '{#PlayerRegPath}');
end;

function RemovePlayerSettings(const Key: String): Integer;
begin
  if not PlayerSettingsKeyOk(Key) then
    Result := PD_REFUSED
  else if not RegKeyExists(HKEY_CURRENT_USER, Key) then
    Result := PD_ABSENT
  else if RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, Key) and
          (not RegKeyExists(HKEY_CURRENT_USER, Key)) then
    Result := PD_COMPLETE
  else
    Result := PD_INCOMPLETE;
end;

{ The message shown after a removal. Kept items are listed relative to the
  data folder, at most eight, with their reason. }
function PlayerDataReport(const DataDir: String; const DataResult, KeyResult: Integer): String;
var
  I, Bar, Shown: Integer;
  Item, Rel: String;
begin
  case DataResult of
    PD_COMPLETE: Result := 'Your saves and settings folder was removed:' + #13#10 + DataDir;
    PD_ABSENT: Result := 'There was no saves and settings folder to remove.';
    PD_REFUSED: begin
      Result := 'Sightline did not remove anything from' + #13#10 + DataDir;
      if GetArrayLength(PDKept) > 0 then
        Result := Result + #13#10 + 'Reason: ' + Copy(PDKept[0], Pos('|', PDKept[0]) + 1, Length(PDKept[0])) + '.';
    end;
  else
    begin
      Result := 'Sightline removed what it could. These items were kept in' + #13#10 +
        DataDir + ':';
      Shown := 0;
      for I := 0 to GetArrayLength(PDKept) - 1 do begin
        if Shown = 8 then begin
          Result := Result + #13#10 + '  and ' + IntToStr(GetArrayLength(PDKept) - 8) + ' more';
          Break;
        end;
        Item := PDKept[I];
        Bar := Pos('|', Item);
        Rel := Copy(Item, 1, Bar - 1);
        if CompareText(Copy(Rel, 1, Length(DataDir) + 1), DataDir + '\') = 0 then
          Rel := Copy(Rel, Length(DataDir) + 2, Length(Rel));
        Result := Result + #13#10 + '  ' + Rel + ' (' + Copy(Item, Bar + 1, Length(Item)) + ')';
        Shown := Shown + 1;
      end;
    end;
  end;
  case KeyResult of
    PD_COMPLETE: Result := Result + #13#10#13#10 + 'The Sightline settings in the Windows registry were removed.';
    PD_INCOMPLETE: Result := Result + #13#10#13#10 + 'The Sightline settings in the Windows registry could not be removed.';
    PD_REFUSED: Result := Result + #13#10#13#10 + 'The Sightline settings in the Windows registry were not removed.';
  end;
  Result := Result + #13#10#13#10 + 'Game files were not removed.';
end;
