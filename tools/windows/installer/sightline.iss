; The package source and mode are supplied by build-installer-preview.ps1.
; The application runs per user and keeps saves in LocalAppData on uninstall.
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
#ifndef XblaToolkitDir
  #error XblaToolkitDir must point to a verified internal converter
#endif
#ifdef PreviewIsolated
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
Source: "{#XblaToolkitDir}\*"; DestDir: "{app}\tools\xbla"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#XblaToolkitDir}\vendor\7z.exe"; DestDir: "{tmp}"; Flags: dontcopy

[Icons]
Name: "{group}\Sightline"; Filename: "{app}\Sightline.exe"
Name: "{group}\Sightline settings"; Filename: "{app}\Sightline.exe"; Parameters: "--settings"
Name: "{group}\Change game file"; Filename: "{app}\Sightline.exe"; Parameters: "--change-rom"
Name: "{group}\Uninstall Sightline"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Sightline"; Filename: "{app}\Sightline.exe"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

[Run]
#ifdef PreviewIsolated
Filename: "{app}\Sightline.exe"; Description: "Start Sightline Preview"; Flags: nowait postinstall skipifsilent unchecked
#else
Filename: "{app}\Sightline.exe"; Description: "Start Sightline"; Flags: nowait postinstall skipifsilent
#endif

[Code]
var
  GameFilePage: TInputFileWizardPage;
  RomActionPage: TInputOptionWizardPage;
  FirstRunPage: TInputOptionWizardPage;
  CommunityPage: TInputOptionWizardPage;
  XblaPage: TInputFileWizardPage;
  DownloadPage: TDownloadWizardPage;
  ArtworkProgressPage: TOutputProgressWizardPage;
  ArtworkOutputError: Boolean;
  WelcomeLogo: TBitmapImage;

procedure OnArtworkLog(const S: String; const Error, FirstLine: Boolean);
var
  Parts: TArrayOfString;
  Position, Maximum: Integer;
begin
  if Error then begin
    ArtworkOutputError := True;
    ArtworkProgressPage.SetText('Sightline could not read the artwork progress.',
      'Setup will report whether preparation finished.');
    Exit;
  end;
  if Pos('SL_PROGRESS|', S) <> 1 then Exit;
  Parts := StringSplit(S, ['|'], stAll);
  if GetArrayLength(Parts) <> 5 then Exit;
  Position := StrToIntDef(Parts[1], -1);
  Maximum := StrToIntDef(Parts[2], -1);
  if (Maximum < 1) or (Position < 0) or (Position > Maximum) then Exit;
  ArtworkProgressPage.SetText(Parts[3], Parts[4]);
  ArtworkProgressPage.SetProgress(Position, Maximum);
  Log(Format('XBLA progress: %d of %d: %s', [Position, Maximum, Parts[3]]));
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
  FirstRunPage.Add('Check for signed Sightline updates when starting the game');

  CommunityPage := CreateInputOptionPage(FirstRunPage.ID, 'Optional artwork',
    'Community HD is available as an optional download.',
    'If selected, Sightline downloads about 135 MB from the pack''s maintainers, verifies it, and prepares it on this PC. This can take several minutes. The installer contains no game artwork.',
    False, False);
  CommunityPage.Add('Download and prepare Community HD');
  XblaPage := CreateInputFilePage(CommunityPage.ID, 'XBLA artwork',
    'Optional: choose your own remaster source archive.',
    'Leave this blank to use Original or Community HD. Sightline does not include or download XBLA artwork.');
  XblaPage.Add('Remaster source archive:', '7z archive (*.7z)|*.7z', '');
  DownloadPage := CreateDownloadPage('Downloading Community HD',
    'From the texture pack maintainers. Sightline verifies the file before using it.', nil);
  DownloadPage.ShowBaseNameInsteadOfUrl := True;
  ArtworkProgressPage := CreateOutputProgressPage('Preparing XBLA artwork',
    'Sightline is converting your archive on this PC.');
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
  if not Exec(ExpandConstant('{tmp}\rom-check.exe'),
    '--verify-rom "' + SelectedPath + '"', '', SW_HIDE,
    ewWaitUntilTerminated, ResultCode) then begin
    MsgBox('Sightline could not check that game file. Choose it again.', mbError, MB_OK);
    Result := False;
  end else if ResultCode <> 0 then begin
    MsgBox('That file does not match the compatible GoldenEye 007 (USA) game file. Choose another file.', mbError, MB_OK);
    Result := False;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  DataDir, ConfigPath, TempPath, ConfigText: String;
  PowerShellPath, ScriptPath, ArchivePath: String;
  SourceRom, FinalRom, DestinationRom, TempRom: String;
  ResultCode: Integer;
  CommunityReady, XblaReady, CopiedNow, RomStored: Boolean;
  PresentationValue: Integer;
begin
  if CurStep <> ssPostInstall then Exit;
  DataDir := ExpandConstant('{localappdata}\{#PlayerDataFolder}');
  SourceRom := GameFilePage.Values[0];
  FinalRom := SourceRom;
  CopiedNow := False;
  RomStored := False;
  if (not WizardSilent) and (SourceRom <> '') and (RomActionPage.SelectedValueIndex > 0) then begin
    DestinationRom := ExpandConstant('{app}\baserom.u.z64');
    TempRom := DestinationRom + '.installer.tmp';
    if CompareText(SourceRom, DestinationRom) = 0 then
      FinalRom := DestinationRom
    else if FileExists(DestinationRom) then begin
      ExtractTemporaryFile('rom-check.exe');
      if (not Exec(ExpandConstant('{tmp}\rom-check.exe'),
          '--verify-rom "' + DestinationRom + '"', '', SW_HIDE,
          ewWaitUntilTerminated, ResultCode)) or (ResultCode <> 0) then
        MsgBox('The existing game file in Sightline could not be verified. Your original remains untouched.', mbError, MB_OK)
      else
        FinalRom := DestinationRom;
    end else if FileExists(TempRom) or (not CopyFile(SourceRom, TempRom, True)) then
      MsgBox('Sightline could not copy the game file. It is still in its original location.', mbError, MB_OK)
    else begin
      ExtractTemporaryFile('rom-check.exe');
      if (not Exec(ExpandConstant('{tmp}\rom-check.exe'),
          '--verify-rom "' + TempRom + '"', '', SW_HIDE,
          ewWaitUntilTerminated, ResultCode)) or (ResultCode <> 0) then begin
        DeleteFile(TempRom);
        MsgBox('The copied game file did not pass verification. Your original remains untouched.', mbError, MB_OK);
      end else if not RenameFile(TempRom, DestinationRom) then begin
        DeleteFile(TempRom);
        MsgBox('Sightline could not finish placing the game file. Your original remains untouched.', mbError, MB_OK);
      end else begin
        FinalRom := DestinationRom;
        CopiedNow := True;
      end;
    end;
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

  XblaReady := False;
  if (not WizardSilent) and (XblaPage.Values[0] <> '') then begin
    PowerShellPath := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
    ScriptPath := ExpandConstant('{app}\tools\xbla\tools\windows\prepare-xbla.ps1');
    ArtworkOutputError := False;
    ArtworkProgressPage.SetText('Reading XBLA textures',
      'Scenery and mission models will follow. The time left depends on your PC.');
    ArtworkProgressPage.SetProgress(0, 50);
    ArtworkProgressPage.Show;
    try
      try
        if ExecAndLogOutput(PowerShellPath,
          '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' + ScriptPath +
          '" -Rom "' + FinalRom + '" -Archive "' + XblaPage.Values[0] +
          '" -PlayerData "' + DataDir + '"', ExpandConstant('{app}'),
          SW_SHOWNORMAL, ewWaitUntilTerminated, ResultCode, @OnArtworkLog) then
          XblaReady := (ResultCode = 0) and (not ArtworkOutputError);
      except
        ArtworkOutputError := True;
        Log('XBLA conversion output could not be read.');
      end;
    finally
      ArtworkProgressPage.Hide;
    end;
    if not XblaReady then
      MsgBox('XBLA artwork could not be prepared. Sightline is installed and will use Original or Community HD. Run setup again to retry with your archive.', mbError, MB_OK);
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
