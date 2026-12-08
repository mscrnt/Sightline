{ The game-file placement step of setup: a COPY or MOVE of the player's
  chosen file into the install folder as baserom.u.z64. It lives in its own
  file so tools/windows/installer/test-romplace.iss compiles and runs this
  exact code against synthetic folders (tools/windows/test-installer-romplace.ps1).

  PlaceGameFile never deletes, moves or overwrites the chosen file, and never
  replaces an existing baserom.u.z64. It returns '' on success, or the message
  to show. CopiedNow is True only when this call put a verified copy in
  place; that is the one condition under which a MOVE may remove the original
  (CurStepChanged in sightline.iss).

  GameFileProblem is the game-file page's check and message for the chosen
  file, kept here for the same reason. }

function RunRomCheck(const CheckTool, Path: String): Boolean;
var
  ResultCode: Integer;
begin
  Result := Exec(CheckTool, '--verify-rom "' + Path + '"', '', SW_HIDE,
    ewWaitUntilTerminated, ResultCode) and (ResultCode = 0);
end;

{ The game-file page's message for the chosen file, or '' when it is the
  compatible game file. --verify-rom exits 10 + the launcher's rom_result
  (sightline_launcher.c): 11 missing, 12 wrong size, 13 wrong contents,
  14 unreadable. A missing or unreadable file is not a mismatch: a reinstall
  pre-fills the page with the RomPath an earlier setup stored, and that file
  may since have been moved or deleted. }
function GameFileProblem(const CheckTool, Path: String): String;
var
  ResultCode: Integer;
begin
  Result := '';
  if not Exec(CheckTool, '--verify-rom "' + Path + '"', '', SW_HIDE,
      ewWaitUntilTerminated, ResultCode) then
    Result := 'Sightline could not check that game file. Choose it again.'
  else if ResultCode = 11 then
    Result := 'The selected game file has moved or is missing. Choose it again.'
  else if ResultCode = 14 then
    Result := 'Sightline could not read that game file. Check its permissions or choose another file.'
  else if ResultCode <> 0 then
    Result := 'That file does not match the compatible GoldenEye 007 (USA) game file. Choose another file.';
end;

{ The reserved temp name holds a copy that an earlier, interrupted setup did
  not finish. It is removed only after proving it is not the chosen game file
  under another spelling or path (a junction, a typed name): it is first
  renamed aside, and if the chosen file disappeared with it, the two are one
  file and the rename is undone. Returns True when the name is free. }
function ClearStaleTemp(const SourceRom, TempRom: String): Boolean;
var
  Aside: String;
begin
  Result := not FileExists(TempRom);
  if Result then Exit;
  if CompareText(SourceRom, TempRom) = 0 then Exit;
  Aside := TempRom + '.' + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '.old';
  if FileExists(Aside) or (not RenameFile(TempRom, Aside)) then Exit;
  if not FileExists(SourceRom) then begin
    RenameFile(Aside, TempRom);
    Exit;
  end;
  if DeleteFile(Aside) then
    Result := True
  else
    RenameFile(Aside, TempRom);
end;

function PlaceGameFile(const SourceRom, DestinationRom, CheckTool: String;
  var FinalRom: String; var CopiedNow: Boolean): String;
var
  TempRom: String;
begin
  Result := '';
  FinalRom := SourceRom;
  CopiedNow := False;
  TempRom := DestinationRom + '.installer.tmp';
  if CompareText(SourceRom, DestinationRom) = 0 then
    FinalRom := DestinationRom
  else if FileExists(DestinationRom) then begin
    if not RunRomCheck(CheckTool, DestinationRom) then
      Result := 'The existing game file in Sightline could not be verified. Your original remains untouched.'
    else
      FinalRom := DestinationRom;
  end else if not ClearStaleTemp(SourceRom, TempRom) then
    Result := 'Sightline could not clear an unfinished copy left by an earlier setup (' + TempRom +
      '). Your game file is still in its original location. Remove that file and run setup again.'
  else if not CopyFile(SourceRom, TempRom, True) then
    Result := 'Sightline could not copy the game file. It is still in its original location.'
  else if not RunRomCheck(CheckTool, TempRom) then begin
    DeleteFile(TempRom);
    Result := 'The copied game file did not pass verification. Your original remains untouched.';
  end else if not RenameFile(TempRom, DestinationRom) then begin
    DeleteFile(TempRom);
    Result := 'Sightline could not finish placing the game file. Your original remains untouched.';
  end else begin
    FinalRom := DestinationRom;
    CopiedNow := True;
  end;
end;
