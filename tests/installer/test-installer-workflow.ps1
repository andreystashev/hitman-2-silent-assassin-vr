param([Parameter(Mandatory=$true)][string]$BuildReport,[string]$GameExecutable='')
$ErrorActionPreference='Stop'
$taskRoot=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$taskReport=[IO.File]::ReadAllText($BuildReport)|ConvertFrom-Json
if(-not $taskReport.fixture){throw 'Only the dedicated fixture AppId installer may be tested.'}
$taskAppId='10AA06B1-E273-4DB7-A190-68E8C8CEAE97'
$taskRegistry='Software\Microsoft\Windows\CurrentVersion\Uninstall\{'+$taskAppId+'}_is1'
$taskRegistryBase=[Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::CurrentUser,[Microsoft.Win32.RegistryView]::Registry32)
$taskExisting=$taskRegistryBase.OpenSubKey($taskRegistry)
if($taskExisting){$taskExisting.Dispose();throw 'A previous fixture installation remains registered.'}
if(-not $GameExecutable){Import-Module (Join-Path $taskRoot 'tools-renderer/h2-game-install.psm1') -Force;$GameExecutable=Resolve-H2GameExecutable}
$taskFixture=Join-Path $taskRoot ('.cache-build/installer-workflow-'+[guid]::NewGuid().ToString('N'))
$taskFolder=Join-Path $taskFixture ('installed '+[char]0x0418+[char]0x0433+[char]0x0440+[char]0x044B+' with spaces')
$taskGame=Join-Path $taskFixture ('game '+[char]0x0418+[char]0x0433+[char]0x0440+[char]0x044B)
$taskUnsupported=Join-Path $taskFixture 'unsupported game'
New-Item -ItemType Directory -Path $taskFixture,$taskGame,$taskUnsupported|Out-Null
Copy-Item -LiteralPath $GameExecutable -Destination (Join-Path $taskGame 'hitman2.exe')
[IO.File]::WriteAllText((Join-Path $taskGame 'hitman2.ini'),"Resolution 3840x2160`r`nWindow 1`r`n")
New-Item -ItemType Directory -Path (Join-Path $taskGame 'Save')|Out-Null
[IO.File]::WriteAllBytes((Join-Path $taskGame 'Save/canary.sav'),[byte[]](1,2,3,4,5))
[IO.File]::WriteAllText((Join-Path $taskUnsupported 'hitman2.exe'),'unsupported fixture')
$taskBefore=@{};Get-ChildItem -LiteralPath $taskGame -Recurse -File|ForEach-Object {$taskBefore[$_.FullName]=(Get-FileHash -LiteralPath $_.FullName).Hash}
$taskChecks=0;$taskHeld=$null;$taskEvent=$null;$taskInstalled=''
function Check([bool]$Condition,[string]$Label){if(-not $Condition){throw ('Installer workflow failed: '+$Label)};$script:taskChecks++}
function Run-Child([string]$Exe,[string[]]$Arguments){
    $taskChild=Start-Process -FilePath $Exe -ArgumentList $Arguments -WindowStyle Hidden -PassThru
    if(-not $taskChild.WaitForExit(45000)){throw ('Owned fixture timed out: '+$taskChild.Id)}
    return $taskChild.ExitCode
}
function Setup-Args([string]$Directory,[string]$Game,[string]$Name){
    $taskArgs=@('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',('/FIXTUREAPPID='+$taskAppId),('/DIR="'+$Directory+'"'),('/GAMEEXE="'+$Game+'"'),'/TASKS=desktopicon',('/LOG="'+(Join-Path $taskFixture ($Name+'.log'))+'"'))
    return $taskArgs
}
function Uninstall-Current([string]$Directory,[string]$Label){
    $taskUnins=Get-ChildItem -LiteralPath $Directory -Filter 'unins*.exe'|Select-Object -First 1
    if($taskUnins){return Run-Child $taskUnins.FullName @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',('/LOG="'+(Join-Path $taskFixture ($Label+'.log'))+'"'))}
    return -1
}
try{
    $taskInstallerSource=[IO.File]::ReadAllText((Join-Path $taskRoot 'installer/Hitman2VR.iss'))
    Check ($taskInstallerSource -notmatch 'PreviousPage|CreateInputQueryPage|\{param:PREVIOUSDIR') 'installer has no previous-folder wizard or manual previous-path override'
    Check ($taskInstallerSource.Contains('DeleteFile(CleanupSnapshot); DeleteFile(DiscoveryFile);')) 'each preflight retry clears prior ownership/discovery state'
    $taskManifest=[IO.File]::ReadAllText((Join-Path $taskReport.payload 'payload-manifest.json'))|ConvertFrom-Json
    Check ((Get-FileHash -LiteralPath $taskReport.installerPath).Hash -ieq $taskReport.installerSha256) 'installer SHA256 matches build report'
    $taskCode=Run-Child $taskReport.installerPath (Setup-Args $taskFolder (Join-Path $taskGame 'hitman2.exe') 'install')
    Check ($taskCode -eq 0) 'fresh Unicode installation succeeds';$taskInstalled=$taskFolder
    foreach($taskFile in $taskManifest.files){
        Check (Test-Path -LiteralPath (Join-Path $taskFolder $taskFile.file) -PathType Leaf) ('installed '+$taskFile.file)
        if($taskFile.file -ne 'vr.ini'){Check ((Get-FileHash -LiteralPath (Join-Path $taskFolder $taskFile.file)).Hash -ieq $taskFile.sha256) ('installed bytes '+$taskFile.file)}
    }
    $taskConfig=[IO.File]::ReadAllText((Join-Path $taskFolder 'vr.ini'))
    Check ($taskConfig.Contains('GameExe='+(Join-Path $taskGame 'hitman2.exe'))) 'selected Unicode game path saved in canonical vr.ini'
    Check ($taskConfig -match '(?m)^AutoStart=1\s*$') 'VR starts automatically'
    Check ($taskConfig -match '(?m)^Renderer=Original\s*$') 'Original renderer is the default'
    foreach($taskShortcut in @('Hitman 2 VR Installer Test','Hitman 2 VR Installer Test Settings')){
        foreach($taskLocation in @([Environment]::GetFolderPath('Programs'),[Environment]::GetFolderPath('Desktop'))){Check (Test-Path -LiteralPath (Join-Path $taskLocation ($taskShortcut+'.lnk'))) ('fixture shortcut '+$taskShortcut)}
    }
    # In-place update must remove only an obsolete manifest-owned file. New,
    # custom and recorded content must remain.
    $taskObsolete=Join-Path $taskFolder 'CHANGES-RU.md';[IO.File]::WriteAllText($taskObsolete,'obsolete unchanged owned file')
    $taskOldManifest=[IO.File]::ReadAllText((Join-Path $taskFolder 'payload-manifest.json'))|ConvertFrom-Json
    $taskOldManifest.files+=@{file='CHANGES-RU.md';sha256=(Get-FileHash -LiteralPath $taskObsolete).Hash.ToLowerInvariant()}
    [IO.File]::WriteAllText((Join-Path $taskFolder 'payload-manifest.json'),($taskOldManifest|ConvertTo-Json -Depth 6),[Text.UTF8Encoding]::new($false))
    $taskConfig+="`r`n[Fixture]`r`nCustomSetting=42`r`n";[IO.File]::WriteAllText((Join-Path $taskFolder 'vr.ini'),$taskConfig,[Text.Encoding]::Unicode)
    $taskConfigHash=(Get-FileHash -LiteralPath (Join-Path $taskFolder 'vr.ini')).Hash
    [IO.File]::WriteAllText((Join-Path $taskFolder 'user-file.txt'),'private user file')
    New-Item -ItemType Directory -Path (Join-Path $taskFolder 'recordings')|Out-Null
    [IO.File]::WriteAllText((Join-Path $taskFolder 'recordings/private.mp4'),'private recording')
    $taskEventName='Local\Hitman2VR-Installer-Test-'+[guid]::NewGuid().ToString('N')
    $taskEvent=[Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,$taskEventName)
    $taskHeld=Start-Process -FilePath (Join-Path $taskFolder 'Hitman2VRSetupGuard.exe') -ArgumentList @('--hold-test-event',$taskEventName) -WindowStyle Hidden -PassThru
    Start-Sleep -Milliseconds 150
    Check ((Run-Child (Join-Path $taskReport.payload 'Hitman2VRSetupGuard.exe') @('--check-install-path',('"'+$taskFolder+'"'))) -eq 4) 'running owned helper blocks replacement'
    $taskCode=Run-Child $taskReport.installerPath (Setup-Args $taskFolder (Join-Path $taskGame 'hitman2.exe') 'busy')
    Check ($taskCode -ne 0) 'busy update refused'
    Check ((Uninstall-Current $taskFolder 'busy-uninstall') -ne 0) 'busy uninstall refused'
    $taskHeld.Refresh();Check (-not $taskHeld.HasExited) 'installer never terminates running mod'
    [void]$taskEvent.Set();Check ($taskHeld.WaitForExit(5000)) 'owned helper exits through event';$taskHeld=$null
    $taskCode=Run-Child $taskReport.installerPath (Setup-Args $taskFolder (Join-Path $taskGame 'hitman2.exe') 'upgrade')
    Check ($taskCode -eq 0) 'same-directory upgrade succeeds'
    Check (-not(Test-Path -LiteralPath $taskObsolete)) 'in-place upgrade removes obsolete verified file'
    Check (Test-Path -LiteralPath (Join-Path $taskFolder 'Hitman2VR.exe')) 'in-place cleanup preserves new launcher'
    Check ((Get-FileHash -LiteralPath (Join-Path $taskFolder 'vr.ini')).Hash -eq $taskConfigHash) 'upgrade preserves exact settings bytes'
    $taskNested=Join-Path $taskFolder 'nested mod'
    Check ((Run-Child $taskReport.installerPath (Setup-Args $taskNested (Join-Path $taskGame 'hitman2.exe') 'nested')) -ne 0) 'nested relocation refused'
    $taskOther=Join-Path $taskFixture 'relocated separate mod'
    $taskCode=Run-Child $taskReport.installerPath (Setup-Args $taskOther (Join-Path $taskGame 'hitman2.exe') 'relocate')
    Check ($taskCode -eq 0) 'relocation succeeds';$taskInstalled=$taskOther
    Check ((Get-FileHash -LiteralPath (Join-Path $taskOther 'vr.ini')).Hash -eq $taskConfigHash) 'relocation preserves settings exactly'
    foreach($taskName in @('Hitman2VR.exe','Hitman2VR.dll','Hitman2VRHost.exe','Hitman2OpenXRHost.exe')){Check (-not(Test-Path -LiteralPath (Join-Path $taskFolder $taskName))) ('old runtime cleaned '+$taskName)}
    Check (Test-Path -LiteralPath (Join-Path $taskFolder 'recordings/private.mp4')) 'relocation retains original recording'
    Check (Test-Path -LiteralPath (Join-Path $taskFolder 'user-file.txt')) 'relocation retains original unknown file'
    Check ((Run-Child $taskReport.installerPath (Setup-Args (Join-Path $taskFixture 'unsupported target') (Join-Path $taskUnsupported 'hitman2.exe') 'unsupported')) -ne 0) 'unsupported game executable refused'
    Check ((Run-Child $taskReport.installerPath (Setup-Args (Join-Path $taskGame 'bad mod') (Join-Path $taskGame 'hitman2.exe') 'game-directory')) -ne 0) 'installation inside game folder refused'
    Check ((Uninstall-Current $taskOther 'uninstall') -eq 0) 'uninstall succeeds';$taskInstalled=''
    Check (-not(Test-Path -LiteralPath (Join-Path $taskOther 'Hitman2VR.dll'))) 'uninstall removes mod runtime'
    Check (Test-Path -LiteralPath (Join-Path $taskOther 'vr.ini')) 'uninstall keeps user settings'
    # A portable copy at the chosen destination needs no registry entry or
    # extra input. Its manifest is captured before replacement for cleanup.
    $taskKey=$taskRegistryBase.OpenSubKey($taskRegistry);Check ($null -eq $taskKey) 'fixture uninstall removed registration';if($taskKey){$taskKey.Dispose()}
    $taskPortable=Join-Path $taskFixture 'unregistered portable destination'
    Copy-Item -LiteralPath $taskReport.payload -Destination $taskPortable -Recurse
    $taskPortableObsolete=Join-Path $taskPortable 'CHANGES-RU.md';[IO.File]::WriteAllText($taskPortableObsolete,'obsolete portable owned bytes')
    $taskPortableManifest=[IO.File]::ReadAllText((Join-Path $taskPortable 'payload-manifest.json'))|ConvertFrom-Json
    $taskPortableManifest.files+=@{file='CHANGES-RU.md';sha256=(Get-FileHash -LiteralPath $taskPortableObsolete).Hash.ToLowerInvariant()}
    [IO.File]::WriteAllText((Join-Path $taskPortable 'payload-manifest.json'),($taskPortableManifest|ConvertTo-Json -Depth 6),[Text.UTF8Encoding]::new($false))
    Add-Content -LiteralPath (Join-Path $taskPortable 'vr.ini') -Value "`r`n[Fixture]`r`nPortableSetting=kept" -Encoding Unicode
    [IO.File]::WriteAllText((Join-Path $taskPortable 'portable-personal.txt'),'portable private user file')
    Check ((Run-Child $taskReport.installerPath (Setup-Args $taskPortable (Join-Path $taskGame 'hitman2.exe') 'portable-in-place')) -eq 0) 'unregistered portable destination discovered automatically';$taskInstalled=$taskPortable
    Check (-not(Test-Path -LiteralPath $taskPortableObsolete)) 'automatic portable in-place cleanup removes obsolete verified file'
    Check ([IO.File]::ReadAllText((Join-Path $taskPortable 'vr.ini')).Contains('PortableSetting=kept')) 'automatic portable update preserves custom setting'
    Check (Test-Path -LiteralPath (Join-Path $taskPortable 'portable-personal.txt')) 'automatic portable cleanup preserves unknown file'
    Check ((Uninstall-Current $taskPortable 'portable-uninstall') -eq 0) 'portable replacement uninstalls';$taskInstalled=''
    # Broken or unsafe registrations cannot make the installer inspect all
    # processes under a broad unrelated folder or demand deletion permissions.
    foreach($taskBadPrevious in @($env:USERPROFILE,(Join-Path $taskFixture 'missing previous folder'))){
        $taskBadKey=$taskRegistryBase.CreateSubKey($taskRegistry)
        try{$taskBadKey.SetValue('InstallLocation',$taskBadPrevious);$taskBadKey.SetValue('UninstallString',('"'+(Join-Path $taskBadPrevious 'unins000.exe')+'"'))}finally{$taskBadKey.Dispose()}
        $taskFresh=Join-Path $taskFixture ('automatic fresh '+[guid]::NewGuid().ToString('N'))
        Check ((Run-Child $taskReport.installerPath (Setup-Args $taskFresh (Join-Path $taskGame 'hitman2.exe') 'stale-registry')) -eq 0) 'unsafe or missing previous registration does not block installation';$taskInstalled=$taskFresh
        Check (Test-Path -LiteralPath (Join-Path $taskFresh 'Hitman2VR.dll')) 'fresh runtime installed after ignored registration'
        Check ((Uninstall-Current $taskFresh 'stale-registry-uninstall') -eq 0) 'fresh replacement uninstalls after ignored registration';$taskInstalled=''
    }
    foreach($taskEntry in $taskBefore.GetEnumerator()){Check ((Get-FileHash -LiteralPath $taskEntry.Key).Hash -eq $taskEntry.Value) 'fixture game and save bytes unchanged'}
    Check ((Get-FileHash -LiteralPath $GameExecutable).Hash -eq (Get-FileHash -LiteralPath (Join-Path $taskGame 'hitman2.exe')).Hash) 'actual source game executable never changed'
    Write-Output ("Installer workflow PASS: $taskChecks checks; private fixture AppId, Unicode paths, install/update/relocate/uninstall, no game launched.")
    Write-Output ('Evidence: '+$taskFixture)
}finally{
    if($taskHeld){if($taskEvent){[void]$taskEvent.Set()};[void]$taskHeld.WaitForExit(5000)}
    if($taskEvent){$taskEvent.Dispose()}
    if($taskInstalled){[void](Uninstall-Current $taskInstalled 'finally-uninstall')}
    $taskRegistryBase.Dispose()
}
