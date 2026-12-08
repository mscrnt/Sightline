; Isolated check of xblaprep.iss: the installer's own XBLA preparation page,
; compiled by the same Inno Setup compiler, run against a synthetic toolkit.
; tools/windows/test-installer-xbla-run.ps1 compiles it and runs it on a
; separate, invisible desktop, where it clicks the page's controls. Every
; page is disabled, so setup goes straight to its (empty) installation and
; runs the page from ssPostInstall, as Sightline's setup does. Nothing is
; installed and no uninstall entry is written.
;
; Parameters: /SHELL= /SCRIPT= /ROM= /ARCHIVE= /PLAYERDATA= /RESULT=<file>
; Report: <RESULT>: "result=<0 ready|1 failed|3 skipped>", "message=..." and
; one "cancel=<handled>" line per Cancel click. The preparation runs in the
; setup's own folder, as Sightline's runs in {app}: a preparation that outlives
; setup must not hold setup's temporary folder open.
;
; Compiled with /DOutcomeTest (test-xblaoutcome.exe) it also does what
; sightline.iss does after the page: a failure is reported through
; XblaPrepReportFailureFor with <PLAYERDATA>\config.ini (present: an upgrade),
; and the Finish page offers a start entry with sightline.iss's flags and
; Check, which runs <SHELL> -File <GAME> in place of Sightline.exe (extra
; parameter /GAME=). The report adds "start=<XblaPrepStartAllowed>" and, on
; the Finish page, "runlist=<entries offered>".

[Setup]
AppName=Sightline XBLA preparation page test
AppVersion=0
CreateAppDir=no
Uninstallable=no
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#ifdef OutcomeTest
OutputBaseFilename=test-xblaoutcome
DisableFinishedPage=no
#else
OutputBaseFilename=test-xblaprep
DisableFinishedPage=yes
#endif
DisableWelcomePage=yes
DisableReadyPage=yes
DisableProgramGroupPage=yes
WizardStyle=modern dark includetitlebar
SetupLogging=yes

#ifdef OutcomeTest
[Run]
Filename: "{param:SHELL}"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{param:GAME}"""; Description: "Start Sightline"; Flags: nowait postinstall skipifsilent; Check: XblaPrepStartAllowed
#endif

[Code]
#include "xblaprep.iss"

var
  Report: String;

procedure InitializeWizard;
begin
  XblaPrepCreatePage('Preparing XBLA artwork', 'Sightline is converting your archive on this PC.');
end;

procedure CancelButtonClick(CurPageID: Integer; var Cancel, Confirm: Boolean);
begin
  Report := Report + 'cancel=' + IntToStr(Ord(XblaPrepCancelClick(Cancel, Confirm))) + #13#10;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Outcome: Integer;
  Message: String;
begin
  if CurStep <> ssPostInstall then Exit;
  Outcome := XblaPrepRun(ExpandConstant('{param:SHELL}'), ExpandConstant('{param:SCRIPT}'),
    ExpandConstant('{param:ROM}'), ExpandConstant('{param:ARCHIVE}'),
    ExpandConstant('{param:PLAYERDATA}'), ExpandConstant('{src}'), Message);
#ifdef OutcomeTest
  if Outcome = XblaPrepFailed then
    XblaPrepReportFailureFor(Message, ExpandConstant('{param:PLAYERDATA}') + '\config.ini', False);
  Report := Report + 'start=' + IntToStr(Ord(XblaPrepStartAllowed)) + #13#10;
#endif
  SaveStringToFile(ExpandConstant('{param:RESULT}'), Report + 'result=' + IntToStr(Outcome) + #13#10 +
    'message=' + Message + #13#10, False);
end;
#ifdef OutcomeTest

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpFinished then
    SaveStringToFile(ExpandConstant('{param:RESULT}'), 'runlist=' + IntToStr(WizardForm.RunList.Items.Count) + #13#10, True);
end;
#endif
