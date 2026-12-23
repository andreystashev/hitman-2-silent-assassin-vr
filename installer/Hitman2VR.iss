#ifndef PayloadDir
  #error PayloadDir is required; use build-installer.ps1
#endif
#ifndef ModVersion
  #error ModVersion is required
#endif
#ifndef OutputDir
  #error OutputDir is required
#endif
#ifndef ModReleaseLabel
  #define ModReleaseLabel ModVersion
#endif
#ifndef ModReleaseSlug
  #define ModReleaseSlug ModVersion
#endif

[Setup]
#ifdef InstallerSmoke
AppId={{10AA06B1-E273-4DB7-A190-68E8C8CEAE97}
AppName=Hitman 2 VR Installer Test
DefaultDirName={localappdata}\Hitman2VR-Installer-Test
DefaultGroupName=Hitman 2 VR Installer Test
#else
AppId={{A29EB0B6-B3B0-49D9-9229-0BD37613498B}
AppName=Hitman 2: Silent Assassin VR
DefaultDirName={localappdata}\Hitman2VR
DefaultGroupName=Hitman 2 VR
#endif
AppVersion={#ModVersion}
AppVerName=Hitman 2: Silent Assassin VR {#ModReleaseLabel}
VersionInfoVersion={#ModVersion}
VersionInfoDescription=Hitman 2: Silent Assassin VR {#ModReleaseLabel} Setup
AppPublisher=Hitman 2 VR project
AppPublisherURL=https://github.com/andreystashev/hitman-2-silent-assassin-vr
AppSupportURL=https://github.com/andreystashev/hitman-2-silent-assassin-vr/issues
AppUpdatesURL=https://github.com/andreystashev/hitman-2-silent-assassin-vr/releases
AppComments=Hitman 2: Silent Assassin VR {#ModReleaseLabel}
UsePreviousAppDir=yes
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
MinVersion=10.0
ArchitecturesAllowed=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename=Hitman2VR-{#ModReleaseSlug}-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName=Hitman 2: Silent Assassin VR {#ModReleaseLabel}
UninstallDisplayIcon={app}\Hitman2VR.exe
CloseApplications=no
RestartApplications=no
SetupLogging=yes
DisableDirPage=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create launch and settings shortcuts on the desktop"

[Files]
Source: "{#PayloadDir}\*"; DestDir: "{app}"; Excludes: "*.ini"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\vr.ini"; DestDir: "{app}"; Flags: onlyifdoesntexist uninsneveruninstall

[Icons]
#ifdef InstallerSmoke
Name: "{userprograms}\Hitman 2 VR Installer Test"; Filename: "{app}\Hitman2VR.exe"; WorkingDir: "{app}"
Name: "{userprograms}\Hitman 2 VR Installer Test Settings"; Filename: "{app}\Hitman2VR.exe"; Parameters: "--settings"; WorkingDir: "{app}"
Name: "{userdesktop}\Hitman 2 VR Installer Test"; Filename: "{app}\Hitman2VR.exe"; WorkingDir: "{app}"; Tasks: desktopicon
Name: "{userdesktop}\Hitman 2 VR Installer Test Settings"; Filename: "{app}\Hitman2VR.exe"; Parameters: "--settings"; WorkingDir: "{app}"; Tasks: desktopicon
#else
Name: "{userprograms}\Hitman 2 VR"; Filename: "{app}\Hitman2VR.exe"; WorkingDir: "{app}"
Name: "{userprograms}\Hitman 2 VR Settings"; Filename: "{app}\Hitman2VR.exe"; Parameters: "--settings"; WorkingDir: "{app}"
Name: "{userdesktop}\Hitman 2 VR"; Filename: "{app}\Hitman2VR.exe"; WorkingDir: "{app}"; Tasks: desktopicon
Name: "{userdesktop}\Hitman 2 VR Settings"; Filename: "{app}\Hitman2VR.exe"; Parameters: "--settings"; WorkingDir: "{app}"; Tasks: desktopicon
#endif

[Run]
Filename: "{app}\Hitman2VR.exe"; Description: "Open Hitman 2 VR settings"; Parameters: "--settings"; Flags: postinstall nowait skipifsilent unchecked
Filename: "{app}\README.md"; Description: "Read the installation and controls guide"; Flags: shellexec postinstall skipifsilent unchecked

[Code]
const
  SteamHash = 'f85765f1b36734165fc22122050ca39ca1b8873f9b2d430b50a8271cde5d5136';
  LegacyHash = 'd885070dca88972a31e0c3eea298ae5c51a6e597350832a7dca2d1b2bbd1a621';
var
  GamePage: TInputFileWizardPage;
  SelectedGame: String;
  PreviousInstall, PreviousUninstaller, SetupHelper, CleanupSnapshot, DiscoveryFile: String;

function ModAppId: String;
begin
#ifdef InstallerSmoke
  Result := '10AA06B1-E273-4DB7-A190-68E8C8CEAE97';
#else
  Result := 'A29EB0B6-B3B0-49D9-9229-0BD37613498B';
#endif
end;

function UninstallKey: String;
begin
#ifdef InstallerSmoke
  Result := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{10AA06B1-E273-4DB7-A190-68E8C8CEAE97}_is1';
#else
  Result := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{A29EB0B6-B3B0-49D9-9229-0BD37613498B}_is1';
#endif
end;

function InitializeSetup: Boolean;
begin
#ifdef InstallerSmoke
  Result := CompareText(ExpandConstant('{param:FIXTUREAPPID|}'), '10AA06B1-E273-4DB7-A190-68E8C8CEAE97') = 0;
#else
  Result := ExpandConstant('{param:FIXTUREAPPID|}') = '';
#endif
end;

function AbsolutePath(const Value: String): Boolean;
begin
  Result := False;
  if (Length(Value) < 3) or (Length(Value) >= 260) or (Pos('"', Value) <> 0) or
     (Pos(#13, Value) <> 0) or (Pos(#10, Value) <> 0) then Exit;
  Result := ((Value[2] = ':') and ((Value[3] = '\') or (Value[3] = '/'))) or (Copy(Value, 1, 2) = '\\');
end;

function CanonicalFolder(const Value: String): String;
begin
  Result := RemoveBackslashUnlessRoot(ExpandFileName(Value));
  StringChangeEx(Result, '/', '\', True);
end;

function CheckIdle(const Helper, Folder: String): String;
var ExitCode: Integer;
begin
  Result := '';
  if not Exec(Helper, '--check-install-path "' + Folder + '"', ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, ExitCode) then
    Result := 'Could not inspect running mod processes. Close Hitman 2 and its VR launcher, then retry.'
  else if ExitCode = 4 then
    Result := 'Hitman 2 VR is running from this folder. Save your progress and close the game and launcher, then retry. The installer does not close them.'
  else if ExitCode <> 0 then
    Result := 'Could not inspect running mod processes. Close Hitman 2 and its VR launcher, then retry.';
end;

function QuotedToken(const Line: String; var At: Integer; var Token: String): Boolean;
var Ch: Char;
begin
  Result := False; Token := '';
  while (At <= Length(Line)) and (Line[At] <= ' ') do At := At + 1;
  if At > Length(Line) then Exit;
  if Line[At] <> '"' then Exit;
  At := At + 1;
  while At <= Length(Line) do begin
    Ch := Line[At]; At := At + 1;
    if Ch = '"' then begin Result := True; Exit; end;
    if (Ch = '\') and (At <= Length(Line)) then
      if (Line[At] = '\') or (Line[At] = '"') then begin Ch := Line[At]; At := At + 1; end;
    Token := Token + Ch;
  end;
end;

function EntryValue(const FileName, Key: String): String;
var Lines: TArrayOfString; I, At: Integer; Name, Value: String;
begin
  Result := '';
  if not LoadStringsFromFile(FileName, Lines) then Exit;
  for I := 0 to GetArrayLength(Lines) - 1 do begin
    At := 1;
    if QuotedToken(Lines[I], At, Name) and QuotedToken(Lines[I], At, Value) then
      if CompareText(Name, Key) = 0 then begin Result := Value; Exit; end;
  end;
end;

function LibraryGame(const LibraryPath: String): String;
var Folder, Candidate: String;
begin
  Result := '';
  Folder := EntryValue(AddBackslash(LibraryPath) + 'steamapps\appmanifest_6850.acf', 'installdir');
  if (Folder = '') or (Pos('\', Folder) <> 0) or (Pos('/', Folder) <> 0) or (Folder = '.') or (Folder = '..') then Folder := 'Hitman 2 Silent Assassin';
  Candidate := AddBackslash(LibraryPath) + 'steamapps\common\' + Folder + '\hitman2.exe';
  if FileExists(Candidate) then Result := Candidate;
end;

function FindSteamGame: String;
var SteamPath, Installed, Name, Value: String; Lines: TArrayOfString; I, At: Integer;
begin
  Result := '';
  if RegQueryStringValue(HKLM32, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 6850', 'InstallLocation', Installed) then begin
    Installed := AddBackslash(Installed) + 'hitman2.exe';
    if FileExists(Installed) then begin Result := Installed; Exit; end;
  end;
  if not RegQueryStringValue(HKCU, 'Software\Valve\Steam', 'SteamPath', SteamPath) then
    if not RegQueryStringValue(HKLM32, 'Software\Valve\Steam', 'InstallPath', SteamPath) then Exit;
  Result := LibraryGame(SteamPath); if Result <> '' then Exit;
  if not LoadStringsFromFile(AddBackslash(SteamPath) + 'steamapps\libraryfolders.vdf', Lines) then Exit;
  for I := 0 to GetArrayLength(Lines) - 1 do begin
    At := 1;
    if QuotedToken(Lines[I], At, Name) and QuotedToken(Lines[I], At, Value) then
      if (CompareText(Name, 'path') = 0) or ((StrToIntDef(Name, -1) >= 0) and AbsolutePath(Value)) then begin
        Result := LibraryGame(Value); if Result <> '' then Exit;
      end;
  end;
end;

function ExistingFolder: String;
begin
  Result := '';
  if not RegQueryStringValue(HKCU32, UninstallKey, 'InstallLocation', Result) then
    RegQueryStringValue(HKCU64, UninstallKey, 'InstallLocation', Result);
end;

function ExistingUninstaller: String;
var Value: String; At: Integer;
begin
  Result := '';
  if not RegQueryStringValue(HKCU32, UninstallKey, 'UninstallString', Value) then
    RegQueryStringValue(HKCU64, UninstallKey, 'UninstallString', Value);
  Value := Trim(Value);
  if Value = '' then Exit;
  if Value[1] = '"' then begin
    At := 2;
    while (At <= Length(Value)) and (Value[At] <> '"') do At := At + 1;
    if At <= Length(Value) then Result := Copy(Value, 2, At - 2);
  end else if AbsolutePath(Value) then Result := Value;
  if not AbsolutePath(Result) then Result := '';
end;

function ManagePrevious(const Phase: String): String;
var PowerShell, Arguments, Report: String; ExitCode: Integer;
begin
  Result := '';
  PowerShell := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
  Report := ExpandConstant('{tmp}\Hitman2VR-migration-' + Phase + '.json');
  Arguments := '-NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' + SetupHelper + '"' +
    ' -Phase ' + Phase + ' -NewDirectory "' + CanonicalFolder(WizardDirValue) + '"' +
    ' -GameExe "' + SelectedGame + '" -AppId ' + ModAppId + ' -ResultFile "' + Report + '"' +
    ' -SnapshotFile "' + CleanupSnapshot + '"';
  if PreviousInstall <> '' then Arguments := Arguments + ' -PreviousDirectory "' + PreviousInstall + '"';
  if PreviousUninstaller <> '' then Arguments := Arguments + ' -UninstallerPath "' + PreviousUninstaller + '"';
  if Phase = 'Preflight' then begin
    Arguments := Arguments + ' -DiscoveryFile "' + DiscoveryFile + '"';
#ifdef InstallerSmoke
    Arguments := Arguments + ' -DefaultDirectory "' + ExpandConstant('{localappdata}\Hitman2VR-Installer-Test') + '"';
#else
    Arguments := Arguments + ' -DefaultDirectory "' + ExpandConstant('{localappdata}\Hitman2VR') + '"';
#endif
  end;
  if not Exec(PowerShell, Arguments, ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, ExitCode) then
    Result := 'Could not prepare the previous installation safely. Check folder permissions and retry.'
  else if ExitCode <> 0 then
    Result := 'Could not safely process the selected mod folders. Use separate, non-nested folders outside the game and Windows folders; avoid folder links. Your previous installation has not been replaced.';
  Log('Previous-installation phase ' + Phase + '; report: ' + Report + '; result: ' + Result);
end;

function ExistingGame: String;
var Folder: String;
begin
  Result := ''; Folder := ExistingFolder;
  if not AbsolutePath(Folder) then Exit;
  Result := GetIniString('Launcher', 'GameExe', '', AddBackslash(Folder) + 'vr.ini');
end;

function ValidateGame: Boolean;
var Hash: String;
begin
  Result := False; SelectedGame := Trim(GamePage.Values[0]);
  if not AbsolutePath(SelectedGame) or not FileExists(SelectedGame) or
     (CompareText(ExtractFileName(SelectedGame), 'hitman2.exe') <> 0) then begin
    SuppressibleMsgBox('Select an existing hitman2.exe. Quotes, relative paths and line breaks are not allowed.', mbError, MB_OK, IDOK); Exit;
  end;
  try Hash := Lowercase(GetSHA256OfFile(SelectedGame));
  except SuppressibleMsgBox('Could not read the game executable.', mbError, MB_OK, IDOK); Exit; end;
  if (Hash <> SteamHash) and (Hash <> LegacyHash) then begin
    SuppressibleMsgBox('This game executable is not supported. Select a supported original Hitman 2 executable.' + #13#10 + 'SHA256: ' + Hash, mbError, MB_OK, IDOK); Exit;
  end;
  Result := True;
end;

procedure InitializeWizard;
var Candidate: String;
begin
  GamePage := CreateInputFilePage(wpWelcome, 'Select Hitman 2: Silent Assassin',
    'Steam libraries are searched automatically. You can select the game executable yourself.',
    'Choose hitman2.exe from your installed game. The mod will be installed separately on the next page.');
  GamePage.Add('Game executable:', 'Hitman 2: Silent Assassin executable|hitman2.exe|Executable files|*.exe', '.exe');
  Candidate := ExpandConstant('{param:GAMEEXE|}');
  if Candidate = '' then Candidate := ExistingGame;
  if Candidate = '' then Candidate := GetPreviousData('GameExe', '');
  if Candidate = '' then Candidate := FindSteamGame;
  GamePage.Values[0] := Candidate;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var Helper, ModPath, GamePath: String;
begin
  Result := '';
  if not ValidateGame then begin Result := 'Select a supported hitman2.exe.'; Exit; end;
  ModPath := CanonicalFolder(WizardDirValue); GamePath := CanonicalFolder(ExtractFileDir(SelectedGame));
  if (CompareText(ModPath, GamePath) = 0) or (Pos(Lowercase(AddBackslash(GamePath)), Lowercase(AddBackslash(ModPath))) = 1) or
     (Pos(Lowercase(AddBackslash(ModPath)), Lowercase(AddBackslash(GamePath))) = 1) then begin
    Result := 'Choose a separate folder for the mod, outside the game folder.'; Exit;
  end;
  if Length(ModPath) >= 220 then begin Result := 'Choose a shorter mod installation path (under 220 characters).'; Exit; end;
  PreviousInstall := ExistingFolder; PreviousUninstaller := ExistingUninstaller;
  if not AbsolutePath(PreviousInstall) then begin PreviousInstall := ''; PreviousUninstaller := ''; end
  else PreviousInstall := CanonicalFolder(PreviousInstall);
  ExtractTemporaryFile('Hitman2VRSetupGuard.exe'); Helper := ExpandConstant('{tmp}\Hitman2VRSetupGuard.exe');
  Result := CheckIdle(Helper, ModPath);
  if Result <> '' then Exit;
  ExtractTemporaryFile('Hitman2VRSetupCleanup.ps1'); SetupHelper := ExpandConstant('{tmp}\Hitman2VRSetupCleanup.ps1');
  CleanupSnapshot := ExpandConstant('{tmp}\Hitman2VR-previous-ownership.json');
  DiscoveryFile := ExpandConstant('{tmp}\Hitman2VR-previous-discovery.ini');
  DeleteFile(CleanupSnapshot); DeleteFile(DiscoveryFile);
  Result := ManagePrevious('Preflight');
  if Result <> '' then Exit;
  PreviousInstall := ''; PreviousUninstaller := '';
  if GetIniString('Previous', 'Recognized', '0', DiscoveryFile) = '1' then begin
    PreviousInstall := GetIniString('Previous', 'Directory', '', DiscoveryFile);
    PreviousUninstaller := GetIniString('Previous', 'Uninstaller', '', DiscoveryFile);
    if not AbsolutePath(PreviousInstall) then begin Result := 'The previous installation could not be verified.'; Exit; end;
    if CompareText(PreviousInstall, ModPath) <> 0 then Result := CheckIdle(Helper, PreviousInstall);
  end;
end;

procedure SaveGameSelection;
var FileName: String;
begin
  FileName := ExpandConstant('{app}\vr.ini');
  if not SetIniString('Launcher', 'GameExe', SelectedGame, FileName) then
    RaiseException('Could not save the selected game in vr.ini.');
  if not SetIniString('VR', 'AutoStart', '1', FileName) then
    RaiseException('Could not enable automatic headset startup in vr.ini.');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var Message: String;
begin
  if CurStep = ssInstall then begin
    Message := ManagePrevious('Migrate'); if Message <> '' then RaiseException(Message);
  end;
  if CurStep = ssPostInstall then begin
    SaveGameSelection;
    if PreviousInstall <> '' then begin
      Message := CheckIdle(ExpandConstant('{app}\Hitman2VRSetupGuard.exe'), PreviousInstall);
      if Message = '' then Message := ManagePrevious('Cleanup');
      if Message <> '' then begin
        Log('The new mod is installed, but some previous files were retained: ' + Message);
        SuppressibleMsgBox('The new mod is installed. Some old files could not be removed safely and were retained. ' + Message, mbInformation, MB_OK, IDOK);
      end;
    end;
  end;
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'GameExe', SelectedGame);
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := 'Game:' + NewLine + Space + SelectedGame + NewLine + NewLine + MemoDirInfo + NewLine + NewLine +
    'Connect the headset through Quest Link / Air Link, Virtual Desktop / VDXR, SteamVR, or your active OpenXR runtime. Choose the matching connection profile in settings. Audio is automatic; game resolution is preserved.' + NewLine +
    'Existing settings are preserved; VR starts when you launch the mod. Choosing a new folder copies settings when possible and removes verified old mod files after installation succeeds. Recordings, edited and unknown files remain in the old folder. Missing old folders do not block installation.' + NewLine +
    'The game and saved games are not changed by this installer.' + NewLine + NewLine + MemoTasksInfo;
end;

function InitializeUninstall: Boolean;
var Message: String;
begin
  Message := CheckIdle(ExpandConstant('{app}\Hitman2VRSetupGuard.exe'), ExpandConstant('{app}'));
  Result := Message = '';
  if not Result then SuppressibleMsgBox(Message, mbError, MB_OK, IDOK);
end;
