{ The "Preparing XBLA artwork" page: runs prepare-xbla.ps1 without blocking
  the wizard, shows its progress and an approximate time remaining, and
  offers "Skip XBLA artwork".

  Inno Setup's waiting Exec functions keep the wizard disabled until the
  process ends, so the controller is started with ewNoWait and this page
  polls the control folder instead (see prepare-xbla.ps1 for the files).
  Each pass calls SetProgress, which processes pending window messages, so
  the Skip button stays usable; test-installer-xbla-run.ps1 measures this
  with clicks on a separate desktop. Inno Setup 6.7.1 hides the wizard's
  Cancel button once files are installed and ignores the title bar's close
  button then (measured there too); XblaPrepCancelClick still routes a
  Cancel to the skip question should either ever reach CancelButtonClick
  during this step, because a setup-wide cancel would undo the installation.

  Skipping writes skip.request. The controller then stops the conversion
  (a job object holding every process it started) and removes its own run
  folder; nothing it prepared is put in place. If the controller has not
  acknowledged the request in XblaPrepStopSeconds, or has not finished
  stopping in XblaPrepCleanupSeconds, setup ends it; ending the controller
  closes the job, which ends the conversion with it.

  Setup ends only a process it has proved to be this run's controller: the
  process named in controller.txt is opened and its creation time must
  equal the one the controller wrote there itself, so a process that took
  over the id of a controller that has already ended is never touched.
  When the controller cannot be proved (or opened), setup neither waits on
  nor ends any process; it follows status.txt while that keeps changing.

  The right to put artwork in place is promotion.token, which setup writes
  before it starts the controller. The controller renames it to
  promotion.controller before its first artwork rename; setup renames it to
  promotion.setup before it ends the controller and before it reports
  anything but a finished conversion. Only one rename can succeed, and a
  token that is gone (deleted with setup's temporary folder) cannot be
  taken, so after setup holds it no process, proved or not, still running
  or started late, can put artwork in place. When the controller holds it,
  promotion may have begun: setup never ends the controller, waits up to
  XblaPrepFinishSeconds, and reports a failure that does not claim the
  earlier artwork is unchanged; it never reports a skip.

  Result: XblaPrepReady only for the "ready" state with exit code 0 (or,
  for an unproved controller, with the token taken by the controller);
  XblaPrepSkipped only when setup holds the token; otherwise
  XblaPrepFailed.

  A skip or a failure changes no setting: on an upgrade config.ini is left
  as it is and can still select XBLA, and an unproved controller can run on
  after setup (its run folder is recovered by the next preparation). So the
  skip question promises neither an immediate stop nor a switch of
  presentation, and XblaPrepReportFailure states what the game will show,
  warns when the XBLA folders may hold a mix of earlier and new artwork,
  and withdraws the Finish page's offer to start Sightline. }

const
  XblaPrepReady = 0;
  XblaPrepFailed = 1;
  XblaPrepSkipped = 3;
  XblaPrepStartSeconds = 90;
  XblaPrepStopSeconds = 30;
  XblaPrepCleanupSeconds = 120;
  XblaPrepFinishSeconds = 600;
  XblaPrepEstimating = 'Approximate time remaining: estimating (shown after a few steps finish)';

function XblaPrepOpenProcess(Access: Cardinal; Inherit: Boolean; ProcessId: Cardinal): Cardinal;
  external 'OpenProcess@kernel32.dll stdcall';
function XblaPrepWaitHandle(Handle: Cardinal; Milliseconds: Cardinal): Cardinal;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function XblaPrepGetExitCode(Handle: Cardinal; var Code: Cardinal): Boolean;
  external 'GetExitCodeProcess@kernel32.dll stdcall';
function XblaPrepTerminate(Handle: Cardinal; Code: Cardinal): Boolean;
  external 'TerminateProcess@kernel32.dll stdcall';
function XblaPrepCloseHandle(Handle: Cardinal): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';
function XblaPrepImageName(Handle: Cardinal; Flags: Cardinal; Name: String; var Size: Cardinal): Boolean;
  external 'QueryFullProcessImageNameW@kernel32.dll stdcall';
function XblaPrepTicks: Int64;
  external 'GetTickCount64@kernel32.dll stdcall';
function XblaPrepProcessTimes(Handle: Cardinal; var Creation, ExitTime, Kernel, User: TFileTime): Boolean;
  external 'GetProcessTimes@kernel32.dll stdcall';

var
  XblaPrepPage: TOutputProgressWizardPage;
  XblaPrepEtaLabel, XblaPrepElapsedLabel, XblaPrepSkipNote: TNewStaticText;
  XblaPrepSkipButton: TNewButton;
  XblaPrepActive, XblaPrepSkipWanted, XblaPrepFinishing: Boolean;
  { Set by XblaPrepRun: the XBLA artwork folders may have changed (the
    preparation took the promotion token, or neither side holds it). }
  XblaPrepMayHaveChanged: Boolean;
  { Set by XblaPrepReportFailure: Sightline is not offered at Finish. }
  XblaPrepBlockStart: Boolean;
  XblaPrepControl: String;
  XblaPrepSkipTicks: Int64;

procedure XblaPrepRequestSkip;
begin
  if (not XblaPrepActive) or XblaPrepSkipWanted then Exit;
  if XblaPrepFinishing then begin
    MsgBox('The prepared XBLA artwork is already being put in place, so this step can no longer be skipped. Setup continues in a moment.',
      mbInformation, MB_OK);
    Exit;
  end;
  if MsgBox('Skip XBLA artwork?' + #13#10#13#10 +
      'Setup asks the conversion to stop. Unless it has already begun putting the new artwork in place (setup then waits ' +
      'and tells you the outcome), nothing it prepared is put in place and any XBLA artwork prepared earlier is kept. ' +
      'Its unfinished files are removed once it stops, or the next time setup prepares XBLA artwork.' + #13#10#13#10 +
      'Your archive, game file and saves stay as they are, and setup does not change an existing presentation setting: ' +
      'if it selects XBLA, it still does. Run setup again later to prepare XBLA artwork.',
      mbConfirmation, MB_YESNO) <> IDYES then Exit;
  { The conversion kept running while the question was open. }
  if (not XblaPrepActive) or XblaPrepSkipWanted or XblaPrepFinishing then Exit;
  XblaPrepSkipWanted := True;
  XblaPrepSkipTicks := XblaPrepTicks;
  if not SaveStringToFile(XblaPrepControl + '\skip.request', 'skip', False) then
    Log('XBLA: the skip request could not be written; setup will end the preparation');
  Log('XBLA: skip requested');
  XblaPrepSkipButton.Enabled := False;
  XblaPrepEtaLabel.Caption := '';
  XblaPrepPage.SetText('Skipping XBLA artwork', 'Stopping the conversion and removing its unfinished files.');
end;

procedure XblaPrepSkipClick(Sender: TObject);
begin
  XblaPrepRequestSkip;
end;

{ For CancelButtonClick: while the page runs, Cancel and the title bar's
  close button offer the skip instead of leaving setup (which would undo the
  installation). Returns True when it handled the click. }
function XblaPrepCancelClick(var Cancel, Confirm: Boolean): Boolean;
begin
  Result := XblaPrepActive;
  if not Result then Exit;
  Cancel := False;
  Confirm := False;
  XblaPrepRequestSkip;
end;

procedure XblaPrepCreatePage(const Caption, Description: String);
var
  Top: Integer;
begin
  XblaPrepPage := CreateOutputProgressPage(Caption, Description);
  Top := XblaPrepPage.ProgressBar.Top + XblaPrepPage.ProgressBar.Height + ScaleY(16);

  XblaPrepEtaLabel := TNewStaticText.Create(WizardForm);
  XblaPrepEtaLabel.Parent := XblaPrepPage.Surface;
  XblaPrepEtaLabel.AutoSize := False;
  XblaPrepEtaLabel.WordWrap := True;
  XblaPrepEtaLabel.Left := 0;
  XblaPrepEtaLabel.Top := Top;
  XblaPrepEtaLabel.Width := XblaPrepPage.SurfaceWidth;
  XblaPrepEtaLabel.Height := ScaleY(30);
  XblaPrepEtaLabel.Caption := XblaPrepEstimating;

  XblaPrepElapsedLabel := TNewStaticText.Create(WizardForm);
  XblaPrepElapsedLabel.Parent := XblaPrepPage.Surface;
  XblaPrepElapsedLabel.AutoSize := False;
  XblaPrepElapsedLabel.Left := 0;
  XblaPrepElapsedLabel.Top := Top + ScaleY(32);
  XblaPrepElapsedLabel.Width := XblaPrepPage.SurfaceWidth;
  XblaPrepElapsedLabel.Height := ScaleY(16);
  XblaPrepElapsedLabel.Caption := '';

  XblaPrepSkipButton := TNewButton.Create(WizardForm);
  XblaPrepSkipButton.Parent := XblaPrepPage.Surface;
  XblaPrepSkipButton.Caption := 'Skip XBLA artwork';
  XblaPrepSkipButton.Left := 0;
  XblaPrepSkipButton.Top := Top + ScaleY(64);
  XblaPrepSkipButton.Width := ScaleX(150);
  XblaPrepSkipButton.Height := WizardForm.NextButton.Height;
  XblaPrepSkipButton.OnClick := @XblaPrepSkipClick;

  XblaPrepSkipNote := TNewStaticText.Create(WizardForm);
  XblaPrepSkipNote.Parent := XblaPrepPage.Surface;
  XblaPrepSkipNote.AutoSize := False;
  XblaPrepSkipNote.WordWrap := True;
  XblaPrepSkipNote.Left := XblaPrepSkipButton.Width + ScaleX(12);
  XblaPrepSkipNote.Top := XblaPrepSkipButton.Top;
  XblaPrepSkipNote.Width := XblaPrepPage.SurfaceWidth - XblaPrepSkipNote.Left;
  XblaPrepSkipNote.Height := ScaleY(30);
  XblaPrepSkipNote.Caption := 'Optional. Skipping does not change your presentation setting or your archive.';
end;

function XblaPrepValue(const Lines: TArrayOfString; const Key: String): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to GetArrayLength(Lines) - 1 do
    if Pos(Key + '|', Lines[I]) = 1 then begin
      Result := Copy(Lines[I], Length(Key) + 2, Length(Lines[I]));
      Exit;
    end;
end;

function XblaPrepNewToken: String;
var
  Letters: String;
  I: Integer;
begin
  Letters := 'abcdefghijkmnopqrstuvwxyz23456789';
  Result := 'r' + GetDateTimeString('yyyymmddhhnnss', '-', ':');
  for I := 1 to 12 do
    Result := Result + Copy(Letters, Random(Length(Letters)) + 1, 1);
end;

{ Reads controller.txt ("<token> <id> <creation time>"). Returns False
  until the record is there. Then opens the process with SYNCHRONIZE,
  TERMINATE and QUERY_LIMITED_INFORMATION and keeps the handle only if the
  image is powershell.exe and the creation time equals the recorded one; an
  open handle stays bound to that process even if the id is reused later.
  Otherwise Handle stays 0 (unproved: ended, inaccessible or not this
  controller) and setup never waits on or ends any process for this run. }
function XblaPrepOpenController(const Token: String; var Handle: Cardinal): Boolean;
var
  Lines, Words: TArrayOfString;
  ProcessId, Size: Cardinal;
  Name: String;
  Recorded, Created: Int64;
  Creation, ExitTime, Kernel, User: TFileTime;
begin
  Result := False;
  if not LoadStringsFromFile(XblaPrepControl + '\controller.txt', Lines) then Exit;
  if GetArrayLength(Lines) < 1 then Exit;
  Words := StringSplit(Trim(Lines[0]), [' '], stExcludeEmpty);
  if (GetArrayLength(Words) <> 3) or (Words[0] <> Token) then Exit;
  ProcessId := StrToIntDef(Words[1], 0);
  Recorded := StrToInt64Def(Words[2], -1);
  Result := True;
  Handle := XblaPrepOpenProcess($00100000 or $00000001 or $00001000, False, ProcessId);
  if Handle = 0 then begin
    Log(Format('XBLA: process %d could not be opened; setup follows the status file and will not wait on or end any process', [ProcessId]));
    Exit;
  end;
  Name := StringOfChar(' ', 1024);
  Size := 1024;
  Created := -2;
  if XblaPrepProcessTimes(Handle, Creation, ExitTime, Kernel, User) then
    Created := Int64(Creation.dwHighDateTime) * 4294967296 + Int64(Creation.dwLowDateTime);
  if (Recorded <= 0) or (Created <> Recorded) or
     (not XblaPrepImageName(Handle, 0, Name, Size)) or
     (CompareText(ExtractFileName(Copy(Name, 1, Size)), 'powershell.exe') <> 0) then begin
    XblaPrepCloseHandle(Handle);
    Handle := 0;
    Log(Format('XBLA: process %d could not be proved to be this preparation; setup will not wait on or end it', [ProcessId]));
  end;
end;

{ Takes promotion.token (see above). True when setup now holds it, so no
  process can begin putting artwork in place for this run. }
function XblaPrepClaim: Boolean;
begin
  Result := RenameFile(XblaPrepControl + '\promotion.token', XblaPrepControl + '\promotion.setup');
end;

{ Shows the page, runs the preparation and returns XblaPrepReady,
  XblaPrepSkipped or XblaPrepFailed. Message receives the controller's
  failure message, or setup's own explanation of a non-ready outcome. }
function XblaPrepRun(const PowerShellPath, ScriptPath, Rom, Archive, PlayerData, WorkDir: String;
  var Message: String): Integer;
var
  Token, Params, State, Title, Detail, ShownTitle, ShownDetail, Value, StatusText, Reason: String;
  Lines: TArrayOfString;
  Code, I, Position, Total, ShownPosition, ShownTotal: Integer;
  Handle, ProcessExit, Limit: Cardinal;
  Started, FinishTicks, ChangeTicks: Int64;
  Opened, Exited, HaveExit, Forced, Final, SetupClaimed, ControllerClaimed: Boolean;
begin
  Result := XblaPrepFailed;
  Message := '';
  Token := XblaPrepNewToken;
  XblaPrepControl := ExpandConstant('{tmp}\xbla-' + Token);
  XblaPrepSkipWanted := False;
  XblaPrepFinishing := False;
  XblaPrepMayHaveChanged := False;
  Handle := 0;
  ProcessExit := 0;
  Opened := False;
  Exited := False;
  HaveExit := False;
  Forced := False;
  Final := False;
  SetupClaimed := False;
  FinishTicks := 0;
  State := '';
  StatusText := '';
  Reason := '';
  ShownTitle := 'Starting XBLA artwork preparation';
  ShownDetail := 'XBLA textures come first; scenery and mission models follow.';
  ShownPosition := 0;
  ShownTotal := 50;
  if (not ForceDirectories(XblaPrepControl)) or
     (not SaveStringToFile(XblaPrepControl + '\promotion.token', Token, False)) then begin
    Log('XBLA: setup could not prepare its control folder ' + XblaPrepControl);
    Exit;
  end;
  Params := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' + ScriptPath +
    '" -Rom "' + Rom + '" -Archive "' + Archive + '" -PlayerData "' + PlayerData +
    '" -ControlDir "' + XblaPrepControl + '" -Token ' + Token;
  XblaPrepEtaLabel.Caption := XblaPrepEstimating;
  XblaPrepElapsedLabel.Caption := '';
  XblaPrepSkipButton.Enabled := True;
  XblaPrepPage.SetText(ShownTitle, ShownDetail);
  XblaPrepPage.SetProgress(ShownPosition, ShownTotal);
  XblaPrepPage.Show;
  XblaPrepActive := True;
  try
    if not Exec(PowerShellPath, Params, WorkDir, SW_HIDE, ewNoWait, Code) then begin
      Log('XBLA: the preparation could not be started: ' + SysErrorMessage(Code));
      Exit;
    end;
    Log('XBLA: preparation started, control folder ' + XblaPrepControl);
    Started := XblaPrepTicks;
    ChangeTicks := Started;
    while True do begin
      { Also processes pending window messages: clicks reach the page here. }
      XblaPrepPage.SetProgress(ShownPosition, ShownTotal);

      if not Opened then begin
        Opened := XblaPrepOpenController(Token, Handle);
        if (not Opened) and (XblaPrepTicks - Started > XblaPrepStartSeconds * 1000) then begin
          Log(Format('XBLA: the preparation did not start within %d s', [XblaPrepStartSeconds]));
          Reason := Format('The preparation did not start within %d s, and nothing was put in place.', [XblaPrepStartSeconds]);
          Break;
        end;
      end;

      if LoadStringsFromFile(XblaPrepControl + '\status.txt', Lines) then begin
        { The controller rewrites its status at least once a second while it runs. }
        Value := '';
        for I := 0 to GetArrayLength(Lines) - 1 do Value := Value + Lines[I] + #10;
        if Value <> StatusText then begin
          StatusText := Value;
          ChangeTicks := XblaPrepTicks;
        end;
        Value := XblaPrepValue(Lines, 'state');
        if Value <> '' then State := Value;
        Final := (State = 'ready') or (State = 'skipped') or (State = 'failed');
        if State = 'finishing' then begin
          XblaPrepFinishing := True;
          XblaPrepSkipButton.Enabled := False;
        end;
        Title := XblaPrepValue(Lines, 'title');
        Detail := XblaPrepValue(Lines, 'detail');
        { Until the controller acknowledges a skip, keep saying it is skipping. }
        if XblaPrepSkipWanted and ((State = 'starting') or (State = 'running')) then begin
          Title := 'Skipping XBLA artwork';
          Detail := 'Stopping the conversion and removing its unfinished files.';
        end;
        if (Title <> '') and ((Title <> ShownTitle) or (Detail <> ShownDetail)) then begin
          ShownTitle := Title;
          ShownDetail := Detail;
          XblaPrepPage.SetText(ShownTitle, ShownDetail);
        end;
        Position := StrToIntDef(XblaPrepValue(Lines, 'position'), -1);
        Total := StrToIntDef(XblaPrepValue(Lines, 'total'), -1);
        if (Total >= 1) and (Position >= 0) and (Position <= Total) then begin
          ShownPosition := Position;
          ShownTotal := Total;
        end;
        if XblaPrepSkipWanted then
          Value := ''
        else
          Value := XblaPrepValue(Lines, 'eta');
        if XblaPrepEtaLabel.Caption <> Value then XblaPrepEtaLabel.Caption := Value;
        Value := XblaPrepValue(Lines, 'elapsed');
        if (Value <> '') and (XblaPrepElapsedLabel.Caption <> Value) then XblaPrepElapsedLabel.Caption := Value;
        if Final then Message := XblaPrepValue(Lines, 'message');
      end;

      if Handle <> 0 then begin
        if XblaPrepWaitHandle(Handle, 0) = 0 then begin
          Exited := True;
          HaveExit := XblaPrepGetExitCode(Handle, ProcessExit);
          Break;
        end;
      end else if Opened then begin
        { Unproved: only the status file tells whether it is still working. }
        if Final then Break;
        if XblaPrepTicks - ChangeTicks > XblaPrepStartSeconds * 1000 then begin
          Log(Format('XBLA: the preparation''s status has not changed for %d s', [XblaPrepStartSeconds]));
          Reason := Format('The preparation stopped reporting progress for %d s, and nothing it prepared was put in place.', [XblaPrepStartSeconds]);
          Break;
        end;
      end;

      if XblaPrepSkipWanted and (not XblaPrepFinishing) and Opened then begin
        if State = 'stopping' then Limit := XblaPrepCleanupSeconds else Limit := XblaPrepStopSeconds;
        if XblaPrepTicks - XblaPrepSkipTicks > Limit * 1000 then begin
          if XblaPrepClaim then begin
            { No process can begin putting artwork in place for this run now. }
            SetupClaimed := True;
            if Handle <> 0 then begin
              Log(Format('XBLA: the preparation did not stop within %d s of the skip; setup ends it', [Limit]));
              XblaPrepTerminate(Handle, 3);
              XblaPrepWaitHandle(Handle, 10000);
              Forced := True;
            end else
              Log(Format('XBLA: the unproved preparation did not stop within %d s of the skip; setup holds the promotion token and does not end any process', [Limit]));
            Break;
          end;
          XblaPrepFinishing := True;
          XblaPrepSkipButton.Enabled := False;
          Log('XBLA: the preparation is putting artwork in place; setup waits for it and does not end it');
        end;
      end;

      if XblaPrepFinishing and (FinishTicks = 0) then FinishTicks := XblaPrepTicks;
      if (FinishTicks <> 0) and (XblaPrepTicks - FinishTicks > XblaPrepFinishSeconds * 1000) then begin
        Log(Format('XBLA: the preparation was still putting artwork in place after %d s; setup continues without ending it', [XblaPrepFinishSeconds]));
        Break;
      end;
      Sleep(100);
    end;

    { The controller writes its final state before it exits. }
    if LoadStringsFromFile(XblaPrepControl + '\status.txt', Lines) then begin
      Value := XblaPrepValue(Lines, 'state');
      if Value <> '' then State := Value;
      if Message = '' then Message := XblaPrepValue(Lines, 'message');
    end;
    if LoadStringsFromFile(XblaPrepControl + '\log.txt', Lines) then
      for I := 0 to GetArrayLength(Lines) - 1 do
        Log('XBLA: ' + Lines[I]);

    { "ready" is written only after the new artwork is verified in place. }
    ControllerClaimed := FileExists(XblaPrepControl + '\promotion.controller');
    if (State = 'ready') and ((Exited and HaveExit and (ProcessExit = 0)) or ((not Exited) and ControllerClaimed)) then
      Result := XblaPrepReady
    else begin
      { Anything else is reported only once no process can still put artwork
        in place: setup takes the token if the controller has not. A live
        controller is also asked to stop converting. }
      if not SetupClaimed then begin
        if not Exited then SaveStringToFile(XblaPrepControl + '\skip.request', 'skip', False);
        SetupClaimed := XblaPrepClaim;
      end;
      ControllerClaimed := FileExists(XblaPrepControl + '\promotion.controller');
      if ControllerClaimed then begin
        { Putting artwork in place began and did not finish as ready: not a skip. }
        Result := XblaPrepFailed;
        XblaPrepMayHaveChanged := True;
        if Message = '' then
          Message := 'Setup stopped waiting while the preparation was putting XBLA artwork in place.';
        Log('XBLA: putting artwork in place had begun; the result is not reported as skipped');
      end else if not SetupClaimed then begin
        Result := XblaPrepFailed;
        XblaPrepMayHaveChanged := True;
        Message := 'Setup could not confirm whether the preparation put XBLA artwork in place.';
        Log('XBLA: the promotion token could be held by neither side; the result is reported as failed');
      end else if Forced or (State = 'skipped') or (HaveExit and (ProcessExit = 3)) or XblaPrepSkipWanted then
        Result := XblaPrepSkipped
      else begin
        Result := XblaPrepFailed;
        { Setup holds the token, so nothing this run prepared was put in place. }
        if Message = '' then
          if Reason <> '' then
            Message := Reason
          else
            Message := 'The preparation ended without finishing, and nothing it prepared was put in place.';
      end;
    end;
    if XblaPrepSkipWanted and (Result = XblaPrepReady) then
      Log('XBLA: the skip came after the prepared artwork was put in place; it is kept');
    if Forced then
      Log('XBLA: the preparation was ended by setup before anything was put in place; its run folder under ' +
        'cache\xbla-preparation is recovered the next time setup prepares XBLA artwork');
    Log(Format('XBLA: result %d (state "%s", exit %d, exited %d, forced %d, token held by setup %d, by the preparation %d)', [Result,
      State, ProcessExit, Ord(Exited), Ord(Forced), Ord(SetupClaimed), Ord(ControllerClaimed)]));
  finally
    XblaPrepActive := False;
    if Handle <> 0 then XblaPrepCloseHandle(Handle);
    XblaPrepPage.Hide;
  end;
end;

{ The presentation a config.ini selects, read as the game reads it
  (src/platform/sl_settings.c): the last valid "presentation" line (0
  Original, 1 Community HD, 2 XBLA), else the retired "textures" key, else
  0. Keys are case-sensitive; lines starting with # or ; are comments; an
  out-of-range value is ignored. }
function XblaPrepConfiguredPresentation(const ConfigPath: String): Integer;
var
  Lines: TArrayOfString;
  I, P, V, Legacy: Integer;
  Key, Line: String;
  Saw: Boolean;
begin
  Result := 0;
  Legacy := -1;
  Saw := False;
  if not LoadStringsFromFile(ConfigPath, Lines) then Exit;
  for I := 0 to GetArrayLength(Lines) - 1 do begin
    Line := Trim(Lines[I]);
    if (Line = '') or (Line[1] = '#') or (Line[1] = ';') then Continue;
    P := Pos('=', Line);
    if P = 0 then Continue;
    Key := Trim(Copy(Line, 1, P - 1));
    V := StrToIntDef(Trim(Copy(Line, P + 1, Length(Line))), -1);
    if (V < 0) or (V > 2) then Continue;
    if Key = 'presentation' then begin
      Result := V;
      Saw := True;
    end else if Key = 'textures' then
      Legacy := V;
  end;
  if (not Saw) and (Legacy >= 0) then Result := Legacy;
end;

{ After XblaPrepRun returned XblaPrepFailed: says which artwork the game
  will show and what to do before playing, and withdraws the Finish page's
  offer to start Sightline (XblaPrepStartAllowed). Presentation is the value
  config.ini selects once setup is done (an existing file is left as it is,
  so on an upgrade it can still select XBLA); Upgrade tells whether that
  file was there before setup. }
procedure XblaPrepReportFailure(const Message: String; Presentation: Integer; Upgrade: Boolean);
var
  Text, Name: String;
begin
  XblaPrepBlockStart := True;
  if Presentation = 1 then Name := 'Community HD' else Name := 'Original';
  Text := 'XBLA artwork could not be prepared. Sightline is installed.' + #13#10#13#10;
  if Presentation = 2 then begin
    if XblaPrepMayHaveChanged then
      Text := Text + 'Your settings still select XBLA artwork, and the XBLA artwork folders may now hold earlier artwork, ' +
        'new artwork or a mix of both. Before you play, open Sightline Launcher from the Start menu and set Presentation ' +
        'to Original or Community HD. Choose XBLA again after setup prepares it successfully.'
    else
      Text := Text + 'Your settings still select XBLA artwork. Nothing this run prepared was put in place, so any XBLA ' +
        'artwork prepared earlier is unchanged.';
  end else begin
    if Upgrade then
      Text := Text + 'Your settings keep ' + Name + ' artwork.'
    else
      Text := Text + 'Sightline starts with ' + Name + ' artwork.';
    if XblaPrepMayHaveChanged then
      Text := Text + ' The XBLA artwork folders may now hold earlier artwork, new artwork or a mix of both, so do not ' +
        'switch to XBLA (in Sightline Launcher, or with F5 in a level) until setup prepares it successfully.';
  end;
  if Message <> '' then Text := Text + #13#10#13#10 + 'Details: ' + Message;
  Text := Text + #13#10#13#10 + 'Sightline is not started when setup closes. Start it from the Start menu when you are ' +
    'ready, and run setup again with your archive to retry XBLA artwork.';
  Log('XBLA: failure reported; Sightline is not offered at Finish');
  MsgBox(Text, mbError, MB_OK);
end;

{ [Run] Check for starting Sightline from the Finish page: not after a
  failed XBLA preparation, whose artwork or setting may need attention. }
function XblaPrepStartAllowed: Boolean;
begin
  Result := not XblaPrepBlockStart;
end;

{ XblaPrepReportFailure for setup's player data. ConfigPath is config.ini,
  which setup leaves as it is when it exists and otherwise writes selecting
  Community HD when that was prepared, else Original. }
procedure XblaPrepReportFailureFor(const Message, ConfigPath: String; CommunityReady: Boolean);
begin
  if FileExists(ConfigPath) then
    XblaPrepReportFailure(Message, XblaPrepConfiguredPresentation(ConfigPath), True)
  else
    XblaPrepReportFailure(Message, Ord(CommunityReady), False);
end;
