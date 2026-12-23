param(
    [Parameter(Mandatory=$true)][string]$PackageDirectory,
    [string]$Version='',
    [string]$ReleaseLabel='',
    [string]$ReleaseSlug='',
    [string]$OutputDirectory='dist-installer',
    [string]$Compiler='',
    [string]$Toolchain='',
    [switch]$Fixture,
    [switch]$Plan
)
$ErrorActionPreference='Stop'
$taskRoot=$PSScriptRoot
$taskRootEntry=Get-Item -LiteralPath $taskRoot -Force
if($taskRootEntry.LinkType){
    $taskRootTargets=@($taskRootEntry.Target)
    if($taskRootTargets.Count -ne 1 -or -not $taskRootTargets[0]){throw 'Cannot resolve the H2 checkout directory link.'}
    $taskRootTarget=$taskRootTargets[0]
    if(-not [IO.Path]::IsPathRooted($taskRootTarget)){$taskRootTarget=Join-Path (Split-Path -Parent $taskRoot) $taskRootTarget}
    $taskRoot=[IO.Path]::GetFullPath($taskRootTarget)
}
$taskVersionHeader=[IO.File]::ReadAllText((Join-Path $taskRoot 'src/shared/h2_version.hpp'))
$taskCurrentVersion=[regex]::Match($taskVersionHeader,'(?m)^#define\s+HITMAN2_VR_VERSION\s+"([^"]+)"').Groups[1].Value
if(-not $Version){$Version=$taskCurrentVersion}
function Resolve-InstallerPath([string]$Path){
    if([IO.Path]::IsPathRooted($Path)){return [IO.Path]::GetFullPath($Path)}
    return [IO.Path]::GetFullPath((Join-Path $taskRoot $Path))
}
$PackageDirectory=Resolve-InstallerPath $PackageDirectory
$OutputDirectory=Resolve-InstallerPath $OutputDirectory
if($Version -notmatch '^\d+(?:\.\d+){2,3}$'){throw 'Version requires three or four numeric components.'}
if(-not $ReleaseLabel){
    $taskDisplay=[regex]::Match($taskVersionHeader,'(?m)^#define\s+HITMAN2_VR_(?:DISPLAY_VERSION|RELEASE_LABEL)\s+"([^"]+)"').Groups[1].Value
    $ReleaseLabel=if($Version -eq $taskCurrentVersion -and $taskDisplay){$taskDisplay}else{$Version}
}
if(-not $ReleaseSlug){$ReleaseSlug=$ReleaseLabel.Replace(' ','')}
if($ReleaseLabel -notmatch '^[A-Za-z0-9][A-Za-z0-9 ._-]{0,63}$'){throw 'ReleaseLabel must be a short plain-text release name.'}
if($ReleaseSlug -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$'){throw 'ReleaseSlug must be a short filename-safe release name.'}
if(-not $Compiler){
    $taskCommand=Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if($taskCommand){$Compiler=$taskCommand.Source}
    else{
        $taskCandidates=@((Join-Path $taskRoot 'tools/InnoSetup/ISCC.exe'))
        foreach($taskPrograms in @($env:ProgramFiles,${env:ProgramFiles(x86)})){
            if($taskPrograms){$taskCandidates+=Join-Path $taskPrograms 'Inno Setup 6/ISCC.exe';$taskCandidates+=Join-Path $taskPrograms 'Inno Setup 7/ISCC.exe'}
        }
        $Compiler=$taskCandidates|Where-Object {Test-Path -LiteralPath $_ -PathType Leaf}|Select-Object -First 1
    }
}
Import-Module (Join-Path $taskRoot 'build/prerequisites.psm1') -Force
try { $Toolchain = Resolve-VRToolchain $Toolchain $taskRoot }
catch { if (-not $Plan) { throw } }
if($Plan){[ordered]@{version=$Version;releaseLabel=$ReleaseLabel;releaseSlug=$ReleaseSlug;package=$PackageDirectory;compiler=$Compiler;toolchain=$Toolchain;output=$OutputDirectory;fixture=[bool]$Fixture;writesFiles=$false}|ConvertTo-Json;return}
if(-not $Compiler -or -not(Test-Path -LiteralPath $Compiler -PathType Leaf)){throw 'Inno Setup compiler not found. Pass -Compiler <ISCC.exe>.'}
$taskClang=Join-Path $Toolchain 'bin/x86_64-w64-mingw32-clang++.exe'
if(-not(Test-Path -LiteralPath $taskClang -PathType Leaf)){throw 'LLVM-MinGW compiler not found. Pass -Toolchain <folder>.'}
$taskSourceDirectories = 'installer', 'tests/installer', 'build'
$taskSources=@('build-installer.ps1')+@(Get-ChildItem -LiteralPath ($taskSourceDirectories | ForEach-Object {Join-Path $taskRoot $_}) -File -Recurse|Where-Object {$_.Extension -in @('.ps1','.psm1','.py','.cpp','.iss','.md')}|ForEach-Object {$_.FullName.Substring($taskRoot.Length+1).Replace('\','/')})
$taskSourceHashes=[ordered]@{}
foreach($taskSource in $taskSources){$taskSourceHashes[$taskSource]=(Get-FileHash -LiteralPath (Join-Path $taskRoot $taskSource)).Hash.ToLowerInvariant()}
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $taskRoot 'tests/installer/cleanup-previous-install-test.ps1')
if($LASTEXITCODE){throw 'Previous-install cleanup verification failed.'}
& python -X utf8 (Join-Path $taskRoot 'tests/installer/test_stage_installer.py')
if($LASTEXITCODE){throw 'Installer staging verification failed.'}
$taskStamp=[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')+'-'+$PID
$taskStage=Join-Path $taskRoot ('.cache-build/installer-'+$taskStamp)
$taskPayload=Join-Path $taskStage 'payload'
$taskGuard=Join-Path $taskStage 'Hitman2VRSetupGuard.exe'
$taskPublished=Join-Path $OutputDirectory ($ReleaseSlug+'-'+$taskStamp)
New-Item -ItemType Directory -Path $taskStage,$taskPublished|Out-Null
& $taskClang -std=c++17 -O2 -Wall -Wextra -Werror -static -municode (Join-Path $taskRoot 'installer/hitman2_installer_guard.cpp') -o $taskGuard
if($LASTEXITCODE){throw 'Installer process guard compilation failed.'}
& python -X utf8 (Join-Path $taskRoot 'installer/stage-installer.py') --root $taskRoot --package $PackageDirectory --guard $taskGuard --output $taskPayload --version $Version --release-label $ReleaseLabel --release-slug $ReleaseSlug
if($LASTEXITCODE){throw 'Installer payload staging failed.'}
$taskCompileArgs=@('/Qp',('/DPayloadDir='+$taskPayload),('/DModVersion='+$Version),('/DModReleaseLabel='+$ReleaseLabel),('/DModReleaseSlug='+$ReleaseSlug),('/DOutputDir='+$taskPublished))
if($Fixture){$taskCompileArgs+='/DInstallerSmoke=1'}
$taskCompileArgs+=Join-Path $taskRoot 'installer/Hitman2VR.iss'
& $Compiler @taskCompileArgs
if($LASTEXITCODE){throw 'Inno Setup compilation failed.'}
foreach($taskSource in $taskSources){if((Get-FileHash -LiteralPath (Join-Path $taskRoot $taskSource)).Hash.ToLowerInvariant() -ne $taskSourceHashes[$taskSource]){throw ('Installer source changed during build: '+$taskSource)}}
$taskInstaller=Join-Path $taskPublished ('Hitman2VR-'+$ReleaseSlug+'-Setup.exe')
$taskPayloadManifest=Get-Content -LiteralPath (Join-Path $taskPayload 'payload-manifest.json') -Raw | ConvertFrom-Json
$taskReport=[ordered]@{schemaVersion=1;product='Hitman 2 VR';version=$Version;releaseLabel=$ReleaseLabel;releaseSlug=$ReleaseSlug;sourceCommit=$taskPayloadManifest.sourceCommit;fixture=[bool]$Fixture;
    installer=(Split-Path -Leaf $taskInstaller);installerSha256=(Get-FileHash -LiteralPath $taskInstaller -Algorithm SHA256).Hash.ToLowerInvariant();
    payloadManifestSha256=(Get-FileHash -LiteralPath (Join-Path $taskPayload 'payload-manifest.json') -Algorithm SHA256).Hash.ToLowerInvariant();
    payload=$taskPayload;installerPath=$taskInstaller;createdUtc=[DateTime]::UtcNow.ToString('o');sourceSha256=$taskSourceHashes}
[IO.File]::WriteAllText((Join-Path $taskPublished 'installer-build.json'),($taskReport|ConvertTo-Json -Depth 5),[Text.UTF8Encoding]::new($false))
Write-Output ('Installer ready: '+$taskInstaller)
Write-Output ('Build report: '+(Join-Path $taskPublished 'installer-build.json'))
