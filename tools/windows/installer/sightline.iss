; The package source and mode are supplied by build-installer-preview.ps1.
; The application runs per user and keeps saves in LocalAppData on uninstall,
; unless an interactive uninstall chooses to remove them (playerdata.iss).
#ifndef PayloadDir
  #error PayloadDir must point to a validated Sightline package directory
#endif
#ifndef LauncherPath
  #error LauncherPath must point to the graphical launcher
#endif
#ifndef PreviewVersion
  #error PreviewVersion must be supplied by the build script
#endif
#ifndef CommunityUrl
  #error CommunityUrl must come from the validated package pin
#endif
#ifndef CommunitySha
  #error CommunitySha must come from the validated package pin
#endif
#ifndef CommunityProjectUrl
  #error CommunityProjectUrl must come from the validated package pin
#endif
#ifndef XblaToolkitDir
  #error XblaToolkitDir must point to a verified internal converter
#endif
#if defined(TestIdentity)
  ; A disposable installed-preview test identity (build-installer-preview.ps1
  ; -TestIdentity): every identity below is its own, the desktop shortcut and
  ; its task do not exist, and the launcher is the matching test build.
  #ifdef SignReleaseInstaller
    #error TestIdentity is never signed
  #endif
  #ifndef PreviewIsolated
    #error TestIdentity is only for the isolated preview
  #endif
  #if Len(TestIdentity) != 8
    #error TestIdentity must be 8 hexadecimal characters
  #endif
  #define SightlineAppId "SightlineTestPreview-" + TestIdentity
  #define SightlineAppName "Sightline Test " + TestIdentity
  #define SightlineInstallFolder "Sightline Test " + TestIdentity
  #define PlayerDataFolder "sightline-test-" + TestIdentity
  #define PlayerRegPath "Software\SightlineTest-" + TestIdentity
#elif defined(PreviewIsolated)
  #define SightlineAppId "{{CA7682B8-48E6-447B-87D9-7D79EC6DBB14}"
  #define SightlineAppName "Sightline Preview"
  #define SightlineInstallFolder "Sightline Preview"
  #define PlayerDataFolder "sightline-preview"
  #define PlayerRegPath "Software\SightlinePreview"
#else
  #define SightlineAppId "{{740259D3-20B6-4BB2-AE8C-424065E63AE5}"
  #define SightlineAppName "Sightline"
  #define SightlineInstallFolder "Sightline"
  #define PlayerDataFolder "sightline"
  #define PlayerRegPath "Software\Sightline"
#endif

[Setup]
AppId={#SightlineAppId}
AppName={#SightlineAppName}
AppVersion={#PreviewVersion}
#ifdef Win64Payload
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#endif
AppPublisher=Sightline
DefaultDirName={localappdata}\Programs\{#SightlineInstallFolder}
DefaultGroupName={#SightlineAppName}
PrivilegesRequired=lowest
OutputBaseFilename=Sightline-v{#PreviewVersion}-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern dark includetitlebar
SetupIconFile=..\..\..\docs\brand\sightline.ico
WizardImageFile=..\..\..\docs\brand\installer-panel.png
WizardSmallImageFile=..\..\..\docs\brand\icon-mark-512-transparent.png
WizardImageBackColor=#090a0e
WizardSmallImageBackColor=#090a0e
UninstallDisplayIcon={app}\Sightline.exe
DisableWelcomePage=no
DisableProgramGroupPage=yes
SetupLogging=yes
#ifdef SignReleaseInstaller
SignTool=SightlineLocal
SignedUninstaller=yes
#endif

[Files]
Source: "{#LauncherPath}"; DestDir: "{app}"; DestName: "Sightline.exe"; Flags: ignoreversion
Source: "{#LauncherPath}"; DestDir: "{app}"; DestName: "Sightline Launcher.exe"; Flags: ignoreversion
Source: "{#LauncherPath}"; DestDir: "{tmp}"; DestName: "rom-check.exe"; Flags: dontcopy
Source: "..\..\..\docs\brand\sightline-logo-800.png"; DestDir: "{tmp}"; Flags: dontcopy
Source: "{#PayloadDir}\sightline.exe"; DestDir: "{app}"; DestName: "sightline-game.exe"; Flags: ignoreversion
Source: "{#PayloadDir}\*.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PayloadDir}\data\asset-overrides\*.slmodel"; DestDir: "{app}\data\asset-overrides"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\LICENSES\*"; DestDir: "{app}\LICENSES"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\VERSION.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PayloadDir}\tools\get-textures.ps1"; DestDir: "{app}\tools"; Flags: ignoreversion
Source: "{#PayloadDir}\tools\community-source.json"; DestDir: "{app}\tools"; Flags: ignoreversion
Source: "{#PayloadDir}\tools\mapping\community.json"; DestDir: "{app}\tools\mapping"; Flags: ignoreversion
Source: "..\launcher\update-sightline.ps1"; DestDir: "{app}\tools"; Flags: ignoreversion
Source: "..\export-run.ps1"; DestDir: "{app}\tools"; Flags: ignoreversion
Source: "{#XblaToolkitDir}\*"; DestDir: "{app}\tools\xbla"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#XblaToolkitDir}\vendor\7z.exe"; DestDir: "{tmp}"; Flags: dontcopy

[Icons]
Name: "{group}\Sightline"; Filename: "{app}\Sightline.exe"
Name: "{group}\Sightline Launcher"; Filename: "{app}\Sightline Launcher.exe"
Name: "{group}\Change game file"; Filename: "{app}\Sightline.exe"; Parameters: "--change-rom"
Name: "{group}\Uninstall Sightline"; Filename: "{uninstallexe}"
#ifndef TestIdentity
Name: "{autodesktop}\Sightline"; Filename: "{app}\Sightline.exe"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"
#endif

; Not offered after a failed XBLA preparation (XblaPrepStartAllowed in
; xblaprep.iss): its artwork or setting may need attention before playing.
[Run]
#ifdef PreviewIsolated
Filename: "{app}\Sightline.exe"; Parameters: "--settings"; Description: "Start Sightline Preview"; Flags: nowait postinstall skipifsilent; Check: XblaPrepStartAllowed
#else
Filename: "{app}\Sightline.exe"; Parameters: "--settings"; Description: "Start Sightline"; Flags: nowait postinstall skipifsilent; Check: XblaPrepStartAllowed
#endif

[Messages]
ConfirmUninstall=Uninstall %1 now?%n%nThis removes the program files. Saves and settings are removed only if you chose to remove them. Game files are never removed.

[Code]
#include "romplace.iss"
#include "playerdata.iss"
#include "xblaprep.iss"
#include "upgradecleanup.iss"

var
  GameFilePage: TInputFileWizardPage;
  RomActionPage: TInputOptionWizardPage;
  FirstRunPage: TInputOptionWizardPage;
  CommunityPage: TInputOptionWizardPage;
  XblaPage: TInputFileWizardPage;
  DownloadPage: TDownloadWizardPage;
  WelcomeLogo: TBitmapImage;
  UninstallDataAction: Integer;

{ The artwork page's link opens the pack's project page (its credits) in the
  default browser only when clicked. If that fails, the address stays on the
  page in a read-only box it can be copied from. }
procedure CommunityLinkClick(Sender: TObject; const Link: String; LinkType: TSysLinkType);
var
  ErrorCode: Integer;
begin
  if (LinkType <> sltID) or (Link <> 'project') then Exit;
  if not ShellExecAsOriginalUser('open', '{#CommunityProjectUrl}', '', '',
      SW_SHOWNORMAL, ewNoWait, ErrorCode) then
    MsgBox('Sightline could not open your browser. The project page is:' + #13#10 +
      '{#CommunityProjectUrl}', mbInformation, MB_OK);
end;

procedure CommunityCreateCredit;
var
  Credit: TNewStaticText;
  Link: TNewLinkLabel;
  Address: TNewEdit;
begin
  { One option needs one row; the credit sits below it, never over it. }
  CommunityPage.CheckListBox.Anchors := [akLeft, akTop, akRight];
  CommunityPage.CheckListBox.Height := ScaleY(32);

  Credit := TNewStaticText.Create(CommunityPage);
  Credit.AutoSize := False;
  Credit.WordWrap := True;
  Credit.Left := 0;
  Credit.Top := CommunityPage.CheckListBox.Top + CommunityPage.CheckListBox.Height + ScaleY(8);
  Credit.Width := CommunityPage.SurfaceWidth;
  Credit.Anchors := [akLeft, akTop, akRight];
  Credit.Caption := 'Community HD is the GoldenEye 007 HD pack, created by intermissionfb with contributions from GhostlyDark and dickalan.';
  Credit.Parent := CommunityPage.Surface;
  Credit.AdjustHeight;

  Link := TNewLinkLabel.Create(CommunityPage);
  Link.AutoSize := False;
  Link.Left := 0;
  Link.Top := Credit.Top + Credit.Height + ScaleY(6);
  Link.Width := CommunityPage.SurfaceWidth;
  Link.Anchors := [akLeft, akTop, akRight];
  Link.Caption := '<a id="project">View project and credits</a>';
  Link.UseVisualStyle := HighContrastActive;
  Link.TabStop := True;
  Link.OnLinkClick := @CommunityLinkClick;
  Link.Parent := CommunityPage.Surface;
  Link.AdjustHeight;

  Address := TNewEdit.Create(CommunityPage);
  Address.Left := 0;
  Address.Top := Link.Top + Link.Height + ScaleY(4);
  Address.Width := CommunityPage.SurfaceWidth;
  Address.Anchors := [akLeft, akTop, akRight];
  Address.ReadOnly := True;
  Address.Text := '{#CommunityProjectUrl}';
  Address.Parent := CommunityPage.Surface;
end;

procedure InitializeWizard;
var
  ExistingPath: String;
begin
  ExtractTemporaryFile('sightline-logo-800.png');
  WelcomeLogo := TBitmapImage.Create(WizardForm);
  WelcomeLogo.Parent := WizardForm.WelcomePage;
  WelcomeLogo.Left := WizardForm.WizardBitmapImage.Left +
    WizardForm.WizardBitmapImage.Width + ScaleX(12);
  WelcomeLogo.Width := WizardForm.WelcomePage.ClientWidth -
    WelcomeLogo.Left - ScaleX(12);
  WelcomeLogo.Height := WelcomeLogo.Width * 95 div 800;
  WelcomeLogo.Top := ScaleY(76);
  WelcomeLogo.Stretch := True;
  WelcomeLogo.PngImage.LoadFromFile(ExpandConstant('{tmp}\sightline-logo-800.png'));
  WizardForm.WelcomeLabel1.Top := WelcomeLogo.Top + WelcomeLogo.Height + ScaleY(32);
  WizardForm.WelcomeLabel2.Top := WizardForm.WelcomeLabel1.Top +
    WizardForm.WelcomeLabel1.Height + ScaleY(8);
  WizardForm.WelcomeLabel2.Height := WizardForm.WelcomePage.ClientHeight -
    WizardForm.WelcomeLabel2.Top - ScaleY(8);
  WizardForm.WelcomeLabel1.Caption := 'Welcome to {#SightlineAppName}';
  WizardForm.WelcomeLabel2.Caption :=
    'Set up Sightline on this PC. Next, choose where to install it, point it to your game file, and pick your starting options. You can change those options later.';

  GameFilePage := CreateInputFilePage(wpSelectDir, 'Choose your game file',
    'Sightline needs your own GoldenEye 007 (USA) game file.',
    'Choose your game file. Next you can leave it there, copy it, or move it.');
  GameFilePage.Add('Game file:', 'GoldenEye 007 game file (*.z64)|*.z64', '');
  if RegQueryStringValue(HKCU, '{#PlayerRegPath}', 'RomPath', ExistingPath) then
    GameFilePage.Values[0] := ExistingPath;

  RomActionPage := CreateInputOptionPage(GameFilePage.ID, 'Where to keep your game file',
    'Sightline can use your file where it is or place it in the Sightline install folder.',
    'The installed copy is yours and stays in place if you uninstall Sightline.',
    True, False);
  RomActionPage.Add('Use the game file in its current location');
  RomActionPage.Add('Copy the game file into Sightline');
  RomActionPage.Add('Move the game file into Sightline (remove the original after verification)');
  RomActionPage.SelectedValueIndex := 0;

  FirstRunPage := CreateInputOptionPage(RomActionPage.ID, 'Choose how to start',
    'Start with the original look, or turn on a few extras.',
    'You can change these in the game later. Community HD artwork is offered on the next step.',
    False, False);
  FirstRunPage.Add('Widescreen (16:9)');
  FirstRunPage.Add('Sprint');
  FirstRunPage.Add('Optimized Rendering');
  FirstRunPage.Add('Check for Updates');

  CommunityPage := CreateInputOptionPage(FirstRunPage.ID, 'Optional artwork',
    'Community HD is available as an optional download.',
    'If selected, Sightline downloads about 135 MB from the pack''s maintainers, verifies it, and prepares it on this PC. This can take several minutes. The installer contains no game artwork.',
    False, False);
  CommunityPage.Add('Download and prepare Community HD');
  CommunityCreateCredit;
  XblaPage := CreateInputFilePage(CommunityPage.ID, 'XBLA artwork',
    'Optional: choose your own remaster source archive.',
    'Leave this blank to use Original or Community HD. Sightline does not include or download XBLA artwork.');
  XblaPage.Add('Remaster source archive:', '7z archive (*.7z)|*.7z', '');
  DownloadPage := CreateDownloadPage('Downloading Community HD',
    'From the texture pack maintainers. Sightline verifies the file before using it.', nil);
  DownloadPage.ShowBaseNameInsteadOfUrl := True;
  XblaPrepCreatePage('Preparing XBLA artwork',
    'Sightline is converting your archive on this PC.');
end;

procedure CancelButtonClick(CurPageID: Integer; var Cancel, Confirm: Boolean);
begin
  XblaPrepCancelClick(Cancel, Confirm);
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = FirstRunPage.ID) and
    FileExists(ExpandConstant('{localappdata}\{#PlayerDataFolder}\config.ini'));
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  ResultCode: Integer;
  SelectedPath: String;
  DestinationPath: String;
  DownloadError: String;
  Problem: String;
begin
  Result := True;
  if WizardSilent then Exit;
  if CurPageID = XblaPage.ID then begin
    SelectedPath := XblaPage.Values[0];
    if SelectedPath = '' then Exit;
    if (CompareText(ExtractFileExt(SelectedPath), '.7z') <> 0) or
       (not FileExists(SelectedPath)) then begin
      MsgBox('Choose a readable .7z remaster source archive, or leave this blank.', mbError, MB_OK);
      Result := False;
      Exit;
    end;
    ExtractTemporaryFile('7z.exe');
    if (not Exec(ExpandConstant('{tmp}\7z.exe'), 'l "' + SelectedPath + '" -ba',
        '', SW_HIDE, ewWaitUntilTerminated, ResultCode)) or (ResultCode <> 0) then begin
      MsgBox('Sightline could not read that remaster archive. Choose another .7z file.', mbError, MB_OK);
      Result := False;
    end;
    Exit;
  end;
  if (CurPageID = wpReady) and CommunityPage.Values[0] then begin
    DownloadPage.Clear;
    DownloadPage.Add('{#CommunityUrl}', 'community-hd.zip', '{#CommunitySha}');
    DownloadPage.Show;
    try
      try
        DownloadPage.Download;
      except
        DownloadError := GetExceptionMessage;
        if not DownloadPage.AbortedByUser then
          MsgBox('Community HD could not be downloaded: ' + DownloadError,
            mbError, MB_OK);
        Result := False;
      end;
    finally
      DownloadPage.Hide;
    end;
    Exit;
  end;
  if CurPageID = RomActionPage.ID then begin
    if RomActionPage.SelectedValueIndex > 0 then begin
      DestinationPath := ExpandConstant('{app}\baserom.u.z64');
      if FileExists(DestinationPath) and
         (CompareText(DestinationPath, GameFilePage.Values[0]) <> 0) then begin
        ExtractTemporaryFile('rom-check.exe');
        if (not Exec(ExpandConstant('{tmp}\rom-check.exe'),
            '--verify-rom "' + DestinationPath + '"', '', SW_HIDE,
            ewWaitUntilTerminated, ResultCode)) or (ResultCode <> 0) then begin
          MsgBox('The Sightline install folder already has a different baserom.u.z64 file. Sightline will not replace it. Choose the current location option or a different install folder.', mbError, MB_OK);
          Result := False;
          Exit;
        end;
      end;
    end;
    if RomActionPage.SelectedValueIndex = 2 then
      Result := MsgBox('Move the game file into Sightline after installation? Sightline will first copy and verify it, then remove the original. If Sightline already has a valid copy, it will reuse that copy and leave your original in place.',
        mbConfirmation, MB_YESNO) = IDYES;
    Exit;
  end;
  if CurPageID <> GameFilePage.ID then Exit;
  SelectedPath := GameFilePage.Values[0];
  if SelectedPath = '' then begin
    MsgBox('Choose your GoldenEye 007 (USA) game file to continue.', mbError, MB_OK);
    Result := False;
    Exit;
  end;
  ExtractTemporaryFile('rom-check.exe');
  Problem := GameFileProblem(ExpandConstant('{tmp}\rom-check.exe'), SelectedPath);
  if Problem <> '' then begin
    MsgBox(Problem, mbError, MB_OK);
    Result := False;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  DataDir, ConfigPath, TempPath, ConfigText: String;
  PowerShellPath, ScriptPath, ArchivePath: String;
  SourceRom, FinalRom, DestinationRom, Problem, XblaMessage: String;
  RegisteredUninstaller: String;
  ResultCode, XblaResult: Integer;
  CommunityReady, XblaReady, CopiedNow, RomStored: Boolean;
  PresentationValue: Integer;
begin
  if CurStep <> ssPostInstall then Exit;
  { Upgrade from a 32-bit install mode installation (upgradecleanup.iss). }
  if Is64BitInstallMode then begin
    if not RegQueryStringValue(HKEY_CURRENT_USER,
        'Software\Microsoft\Windows\CurrentVersion\Uninstall\' + ExpandConstant('{#SightlineAppId}') + '_is1',
        'UninstallString', RegisteredUninstaller) then
      RegisteredUninstaller := '';
    RetireOtherModeUninstallLogs(ExpandConstant('{app}'), ExpandConstant('{uninstallexe}'),
      RegisteredUninstaller, ExpandConstant('{#SightlineAppId}'));
  end;
  RemoveLegacySettingsLink(ExpandConstant('{group}'), ExpandConstant('{app}'));
  DataDir := ExpandConstant('{localappdata}\{#PlayerDataFolder}');
  SourceRom := GameFilePage.Values[0];
  FinalRom := SourceRom;
  CopiedNow := False;
  RomStored := False;
  if (not WizardSilent) and (SourceRom <> '') and (RomActionPage.SelectedValueIndex > 0) then begin
    DestinationRom := ExpandConstant('{app}\baserom.u.z64');
    ExtractTemporaryFile('rom-check.exe');
    Problem := PlaceGameFile(SourceRom, DestinationRom,
      ExpandConstant('{tmp}\rom-check.exe'), FinalRom, CopiedNow);
    if Problem <> '' then MsgBox(Problem, mbError, MB_OK);
    if FinalRom = DestinationRom then begin
      RomStored := RegWriteStringValue(HKCU, '{#PlayerRegPath}', 'RomPath', FinalRom);
      if not RomStored then
        MsgBox('Sightline placed the game file but could not remember its location. Your original remains untouched.', mbError, MB_OK)
      else if CopiedNow and (RomActionPage.SelectedValueIndex = 2) and
              (not DeleteFile(SourceRom)) then
        MsgBox('The new game file is ready, but Windows could not remove the original. Both copies remain.', mbInformation, MB_OK);
    end;
  end;
  if (not RomStored) and (SourceRom <> '') then
    if not RegWriteStringValue(HKCU, '{#PlayerRegPath}', 'RomPath', SourceRom) then
      MsgBox('Sightline could not remember the game file location. You can choose it when you start Sightline.', mbError, MB_OK);

  CommunityReady := False;
  if (not WizardSilent) and CommunityPage.Values[0] then begin
    WizardForm.StatusLabel.Caption := 'Preparing Community HD artwork. This can take several minutes.';
    PowerShellPath := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
    ScriptPath := ExpandConstant('{app}\tools\get-textures.ps1');
    ArchivePath := ExpandConstant('{tmp}\community-hd.zip');
    if Exec(PowerShellPath,
      '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' + ScriptPath +
      '" -Archive "' + ArchivePath + '" -Out "' + DataDir +
      '\assets\texpacks" -Cache "' + DataDir + '\cache" -Quiet',
      ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
      CommunityReady := ResultCode = 0;
    if not CommunityReady then
      MsgBox('Community HD could not be prepared. Sightline is installed and will use Original artwork. Run this installer again to retry the optional download.', mbError, MB_OK);
  end;

  { Optional; the page offers "Skip XBLA artwork" and only a finished
    conversion is reported ready (xblaprep.iss). }
  XblaReady := False;
  if (not WizardSilent) and (XblaPage.Values[0] <> '') then begin
    PowerShellPath := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
    ScriptPath := ExpandConstant('{app}\tools\xbla\tools\windows\prepare-xbla.ps1');
    XblaResult := XblaPrepRun(PowerShellPath, ScriptPath, FinalRom, XblaPage.Values[0],
      DataDir, ExpandConstant('{app}'), XblaMessage);
    XblaReady := XblaResult = XblaPrepReady;
    { An existing config.ini is left as it is below, so on an upgrade it may
      still select XBLA. The message names the exact folder when earlier
      artwork had to be kept aside. }
    if XblaResult = XblaPrepFailed then
      XblaPrepReportFailureFor(XblaMessage, DataDir + '\config.ini', CommunityReady);
  end;

  { The game's config parser fills in all omitted rows with its own defaults.
    This file is written only for a new interactive installation. An upgrade
    leaves every existing setting and binding untouched. }
  if WizardSilent then Exit;
  ConfigPath := DataDir + '\config.ini';
  if FileExists(ConfigPath) then Exit;
  if not ForceDirectories(DataDir) then begin
    MsgBox('Sightline could not create your settings folder.', mbError, MB_OK);
    Exit;
  end;
  if not RegWriteDWordValue(HKCU, '{#PlayerRegPath}', 'CheckUpdates',
      Ord(FirstRunPage.Values[3])) then
    MsgBox('Sightline could not save the update-check preference. You can set it in the launcher.', mbError, MB_OK);
  PresentationValue := 0;
  if CommunityReady then PresentationValue := 1;
  if XblaReady then PresentationValue := 2;
  ConfigText := 'version=1' + #13#10 +
    'presentation=' + IntToStr(PresentationValue) + #13#10 +
    'aspect_ratio=' + IntToStr(Ord(FirstRunPage.Values[0])) + #13#10 +
    'sprint_enabled=' + IntToStr(Ord(FirstRunPage.Values[1])) + #13#10 +
    'optimized_rendering=' + IntToStr(Ord(FirstRunPage.Values[2])) + #13#10;
  TempPath := ConfigPath + '.installer.tmp';
  if not SaveStringToFile(TempPath, ConfigText, False) then begin
    MsgBox('Sightline could not save your first-run settings.', mbError, MB_OK);
    Exit;
  end;
  if not RenameFile(TempPath, ConfigPath) then begin
    DeleteFile(TempPath);
    if not FileExists(ConfigPath) then
      MsgBox('Sightline could not save your first-run settings.', mbError, MB_OK);
  end;
end;

{ Uninstall: the player data and settings choice. A silent uninstall keeps
  them (PlayerDataAction). The choice is offered only when the identity has a
  data folder or settings key; Cancel stops the uninstall before anything is
  removed. Removal runs after the program files are gone (usPostUninstall), so
  an uninstall that stops early removes no player data. }
function InitializeUninstall: Boolean;
var
  DataDir: String;
  Answer: Integer;
begin
  Result := True;
  UninstallDataAction := PD_KEEP;
  if UninstallSilent then begin
    Log('Silent uninstall: player data and settings are kept.');
    Exit;
  end;
  DataDir := ExpandConstant('{localappdata}\{#PlayerDataFolder}');
  if (not DirExists(DataDir)) and (not RegKeyExists(HKEY_CURRENT_USER, '{#PlayerRegPath}')) then begin
    Log('No player data folder or settings key: nothing to ask.');
    Exit;
  end;
  Answer := TaskDialogMsgBox('Keep your saves and settings?',
    'Uninstall removes the Sightline program files.' + #13#10#13#10 +
    'Your saves, settings, recordings and artwork are in' + #13#10 + DataDir + #13#10 +
    'with more settings in the Windows registry. You can keep them or remove them.' + #13#10#13#10 +
    'Removing them deletes everything in that folder''s assets subfolder, including texture packs you put there yourself. ' +
    'Artwork folders anywhere else are not touched, and a linked folder is removed only as a link, never what it points to.' + #13#10#13#10 +
    'Game files are never removed, including a copy in the install folder.',
    mbConfirmation, MB_YESNOCANCEL, [
      'Keep my saves and settings'#13#10'Recommended. Reinstalling Sightline uses them again.',
      'Remove my saves and settings'#13#10'Deletes them from that folder and the registry, including every pack in its assets subfolder. This cannot be undone.'],
    0);
  UninstallDataAction := PlayerDataAction(False, Answer);
  Log('Player data choice: ' + IntToStr(UninstallDataAction) + ' (0 keep, 1 remove, 2 cancel; dialog result ' + IntToStr(Answer) + ')');
  Result := UninstallDataAction <> PD_CANCEL;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Guarded: TArrayOfString;
  RomPath, DataDir: String;
  DataResult, KeyResult: Integer;
begin
  if CurUninstallStep <> usPostUninstall then Exit;
  { Folders an upgrade from a 32-bit install mode installation left out of
    this install's log; empty ones only (upgradecleanup.iss). }
  RemoveEmptyInstallDirs(ExpandConstant('{app}'));
  if UninstallDataAction <> PD_REMOVE then Exit;
  SetArrayLength(Guarded, 0);
  PDProtect(Guarded, ExpandConstant('{app}'));
  if RegQueryStringValue(HKEY_CURRENT_USER, '{#PlayerRegPath}', 'RomPath', RomPath) then
    PDProtect(Guarded, RomPath);
  PDProtect(Guarded, GetEnv('SL_ROM'));
  PDProtect(Guarded, GetEnv('SL_CONFIG'));
  PDProtect(Guarded, GetEnv('SL_ASSET_OVERRIDE_DIR'));
  PDProtect(Guarded, GetEnv('SL_TEXPACK_ROOT'));
  PDProtect(Guarded, GetEnv('SL_WORLDASSET_ROOT'));
  PDProtect(Guarded, GetEnv('SL_EEPROM'));
  PDProtect(Guarded, GetEnv('SL_EEPROM_RW'));
  PDProtect(Guarded, GetEnv('SL_CRASH_DIR'));
  PDProtect(Guarded, GetEnv('SL_RUN_DIR'));
  DataDir := ExpandConstant('{localappdata}\{#PlayerDataFolder}');
  DataResult := RemovePlayerData(ExpandConstant('{localappdata}'), '{#PlayerDataFolder}', Guarded);
  KeyResult := RemovePlayerSettings('{#PlayerRegPath}');
  Log('Player data removal: data ' + IntToStr(DataResult) + ', settings ' + IntToStr(KeyResult) +
    ', removed ' + IntToStr(PDRemovedCount) + ', kept ' + IntToStr(GetArrayLength(PDKept)));
  if ((DataResult = PD_COMPLETE) or (DataResult = PD_ABSENT)) and
     ((KeyResult = PD_COMPLETE) or (KeyResult = PD_ABSENT)) then
    MsgBox(PlayerDataReport(DataDir, DataResult, KeyResult), mbInformation, MB_OK)
  else
    MsgBox(PlayerDataReport(DataDir, DataResult, KeyResult), mbError, MB_OK);
end;
