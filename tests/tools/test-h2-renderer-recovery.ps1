param([string]$GameExecutable,[string]$HelperPath,[string]$BundleDirectory,[string]$ToolchainDirectory)
$ErrorActionPreference='Stop'
$project=Split-Path (Split-Path $PSScriptRoot)
$taskRootEntry=Get-Item -LiteralPath $project -Force
if($taskRootEntry.LinkType){
    $taskRootTargets=@($taskRootEntry.Target)
    if($taskRootTargets.Count -ne 1 -or -not $taskRootTargets[0]){throw 'Cannot resolve the H2 checkout directory link.'}
    $taskRootTarget=$taskRootTargets[0]
    if(-not [IO.Path]::IsPathRooted($taskRootTarget)){$taskRootTarget=Join-Path (Split-Path -Parent $project) $taskRootTarget}
    $project=[IO.Path]::GetFullPath($taskRootTarget)
}
Import-Module (Join-Path $PSScriptRoot '../../tools-renderer/h2-game-install.psm1') -Force
if(-not $GameExecutable){$GameExecutable=Resolve-H2GameExecutable}
Get-H2GameBuild $GameExecutable | Out-Null
if(-not $HelperPath){$HelperPath=Join-Path $project 'dist-vr-hitman2-main\H2GLConfig.exe'}
if(-not $BundleDirectory){$BundleDirectory=Join-Path $project '.cache-build\h2-dxvk-3.1.1-x86'}
Assert-H2RendererStopped
$root=Join-Path $project ('.cache-build\renderer-recovery-'+[Guid]::NewGuid().ToString('N'))
$game=Join-Path $root 'Game Copy';$package=Join-Path $root 'Package Copy';$logs=Join-Path $root 'Logs'
foreach($folder in @($game,$package,$logs,(Join-Path $package 'renderer\dxvk-x86'))){New-Item -ItemType Directory -Path $folder -Force | Out-Null}
$exe=Join-Path $game 'hitman2.exe';$ini=Join-Path $game 'Hitman2.ini';$settings=Join-Path $package 'vr.ini'
Copy-Item -LiteralPath $GameExecutable -Destination $exe
Copy-Item -LiteralPath (Join-Path (Split-Path $GameExecutable) 'RenderOpenGL.dll') -Destination $game
Copy-Item -LiteralPath $HelperPath -Destination (Join-Path $package 'H2GLConfig.exe')
foreach($name in @('d3d8.dll','d3d9.dll')){Copy-Item -LiteralPath (Join-Path $BundleDirectory $name) -Destination (Join-Path $package 'renderer\dxvk-x86')}
$sinkSource=@'
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string>
int wmain(int argc,wchar_t** argv){
    if(argc!=2)return 2;
    std::wstring game=argv[1];game.resize(game.find_last_of(L"\\/"));
    wchar_t self[32768]{};if(!GetModuleFileNameW(nullptr,self,32768))return 3;
    std::wstring package=self;package.resize(package.find_last_of(L"\\/"));
    FILE* log=_wfopen((package+L"\\sink.log").c_str(),L"ab");if(!log)return 4;
    std::fprintf(log,"BEGIN DXVK=%d\n",GetFileAttributesW((game+L"\\d3d8.dll").c_str())!=INVALID_FILE_ATTRIBUTES);
    FILE* input=_wfopen((game+L"\\Hitman2.ini").c_str(),L"rb");if(!input){std::fclose(log);return 5;}
    int byte;while((byte=std::fgetc(input))!=EOF)std::fputc(byte,log);std::fclose(input);std::fputc('\n',log);std::fclose(log);
    const auto end=GetTickCount64()+15000;
    while(GetFileAttributesW((package+L"\\wait.flag").c_str())!=INVALID_FILE_ATTRIBUTES&&GetTickCount64()<end)Sleep(50);
    return 0;
}
'@
$source=Join-Path $root 'launch-sink.cpp';[IO.File]::WriteAllText($source,$sinkSource,[Text.UTF8Encoding]::new($false))
if(-not $ToolchainDirectory){$ToolchainDirectory=$env:VR_TOOLCHAIN}
if(-not $ToolchainDirectory){
    foreach($tools in @((Join-Path $project 'tools'))){
        if(Test-Path -LiteralPath $tools){$found=Get-ChildItem -LiteralPath $tools -Directory -Filter 'llvm-mingw*' | Sort-Object Name -Descending | Select-Object -First 1;if($found){$ToolchainDirectory=$found.FullName;break}}
    }
}
if(-not $ToolchainDirectory){throw 'Set -ToolchainDirectory or VR_TOOLCHAIN to LLVM-MinGW.'}
$compiler=Join-Path $ToolchainDirectory 'bin\i686-w64-mingw32-clang++.exe'
& $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -municode $source -o (Join-Path $package 'LaunchVR.exe')
if($LASTEXITCODE){throw 'Could not compile the isolated launch sink'}
$script:checks=0;$script:serial=0
$powerShell = (Get-Process -Id $PID).Path
function Check([bool]$Condition,[string]$Message){$script:checks++;if(-not $Condition){throw "FAIL: $Message"}}
function Settings([string]$Mode,[string]$Renderer='Original'){[IO.File]::WriteAllText($settings,"[Launcher]`r`nGameExe=$exe`r`nRenderer=$Renderer`r`n[Renderer]`r`nMode=$Mode`r`n",[Text.Encoding]::Unicode)}
function Hash([string]$Path){(Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash}
function Sink-Count {if(Test-Path -LiteralPath (Join-Path $package 'sink.log')){return [regex]::Matches([IO.File]::ReadAllText((Join-Path $package 'sink.log')),'BEGIN DXVK=').Count};return 0}
function Stage {
    $output=& (Join-Path $package 'H2GLConfig.exe') stage $ini
    Check ($LASTEXITCODE -eq 0) 'real helper stages only the isolated native INI'
}
function Start-Helper([string]$Kind,[string]$Action='Launch'){
    $script:serial++;$tag=[string]$script:serial
    $script=Join-Path $project/tools-renderer $(if($Kind -eq 'GL'){'h2-opengl-launch.ps1'}else{'h2-dxvk-launch.ps1'})
    $args=@('-NoProfile','-ExecutionPolicy','Bypass','-File',('"'+$script+'"'),'-PackageDirectory',('"'+$package+'"'),'-GameExe',('"'+$exe+'"'),'-Action',$Action)
    $process=Start-Process -FilePath $powerShell -ArgumentList $args -WorkingDirectory $package -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $logs ($tag+'.out')) -RedirectStandardError (Join-Path $logs ($tag+'.err'))
    $null=$process.Handle # Cache the native handle before a fast sink exits.
    return $process
}
function Run-Helper([string]$Kind,[string]$Action='Launch',[bool]$Success=$true){
    $process=Start-Helper $Kind $Action
    try{if(-not $process.WaitForExit(15000)){throw 'Fixture helper timed out'};Check (($process.ExitCode -eq 0) -eq $Success) ("$Kind $Action has expected result (exit $($process.ExitCode)); logs $logs")}
    finally{if(-not $process.HasExited){Stop-Process -Id $process.Id};$process.Dispose()}
}
$original="DrawDll `"RenderD3D.dll`" ; keep comment`r`nResolution 3840x2160`r`nWindow 1`r`nUnknownKeep 77`r`n"
[IO.File]::WriteAllText($ini,$original,[Text.UTF8Encoding]::new($false));Settings D3D8;Stage
$active=Join-Path $game '.hitman2-vr-gl-session\active.ini';$checksum=Join-Path $game '.hitman2-vr-gl-session\active.sha256'
$beforeIni=Hash $ini;$beforeActive=Hash $active;$beforeChecksum=Hash $checksum
$status=& (Join-Path $PSScriptRoot '../../tools-renderer/h2-dxvk-launch.ps1') -Action Preflight -PackageDirectory $package
Check ($status.pendingOpenGLRecovery -and -not $status.canLaunch) 'D3D preflight reports unfinished GL without recovering it'
Settings OpenGL
$status=& (Join-Path $PSScriptRoot '../../tools-renderer/h2-opengl-launch.ps1') -Action Preflight -PackageDirectory $package
Check ($status.pendingRecovery -and -not $status.canLaunch) 'GL preflight reports unfinished GL without recovering it'
Check ((Hash $ini) -eq $beforeIni -and (Hash $active) -eq $beforeActive -and (Hash $checksum) -eq $beforeChecksum -and (Sink-Count) -eq 0) 'both preflights preserve all INI/journal bytes and never launch the sink'
[IO.File]::WriteAllText($ini,([IO.File]::ReadAllText($ini).Replace('3840x2160','2560x1440')),[Text.UTF8Encoding]::new($false))
Settings D3D8;Run-Helper D3D Original
Check ((Sink-Count) -eq 1 -and -not(Test-H2OpenGLSession $game)) 'Original automatically recovers valid GL journal and then launches the sink'
Check ([IO.File]::ReadAllText($ini) -ceq $original.Replace('3840x2160','2560x1440')) 'automatic recovery preserves unrelated resolution edits and original DrawDll spelling'
Stage;Run-Helper D3D
Check ((Sink-Count) -eq 2 -and -not(Test-H2OpenGLSession $game) -and -not(Test-Path (Join-Path $game 'd3d8.dll')) -and -not(Test-Path (Join-Path $game 'd3d9.dll'))) 'DXVK recovers GL, launches with its verified files, then restores original DLL absence'
Check ([IO.File]::ReadAllText((Join-Path $package 'sink.log')).Contains('BEGIN DXVK=1')) 'DXVK sink observes the managed trial before restoration'
Stage;Settings OpenGL;Run-Helper GL
Check ((Sink-Count) -eq 3 -and -not(Test-H2OpenGLSession $game) -and [IO.File]::ReadAllText($ini).Contains('RenderD3D.dll')) 'OpenGL recovers a stale session, stages a new one and restores it after the sink exits'
Stage;$saved=[IO.File]::ReadAllBytes($active);[IO.File]::WriteAllText($active,'tampered journal',[Text.UTF8Encoding]::new($false))
$invalidIni=Hash $ini;$invalidActive=Hash $active;$invalidChecksum=Hash $checksum
foreach($case in @(@{Kind='D3D';Action='Original';Mode='D3D8'},@{Kind='D3D';Action='Launch';Mode='D3D8'},@{Kind='GL';Action='Launch';Mode='OpenGL'})){
    Settings $case.Mode;Run-Helper $case.Kind $case.Action $false
    Check ((Hash $ini) -eq $invalidIni -and (Hash $active) -eq $invalidActive -and (Hash $checksum) -eq $invalidChecksum -and (Sink-Count) -eq 3) 'tampered journal blocks launch without changing INI, journal or renderer files'
}
[IO.File]::WriteAllBytes($active,$saved);Settings D3D8;Run-Helper D3D Recover
Check (-not(Test-H2OpenGLSession $game)) 'recovery works after the exact fixture backup is repaired'
Settings D3D8;[IO.File]::WriteAllText((Join-Path $package 'wait.flag'),'fixture wait')
$first=Start-Helper D3D Original
try{
    $deadline=(Get-Date).AddSeconds(10);while((Sink-Count) -lt 4 -and (Get-Date) -lt $deadline){Start-Sleep -Milliseconds 50}
    Check ((Sink-Count) -eq 4 -and -not $first.HasExited) 'first helper holds the per-game mutex through its running launcher'
    $same=Hash $ini;Run-Helper D3D Original $false
    Check ((Sink-Count) -eq 4 -and (Hash $ini) -eq $same) 'simultaneous helper for the same installation cannot launch or change the renderer'
}finally{
    [IO.File]::Delete((Join-Path $package 'wait.flag'))
    if(-not $first.WaitForExit(10000)){Stop-Process -Id $first.Id;throw 'First fixture launcher did not finish'}
    $first.Dispose()
}
Run-Helper D3D Original
Check ((Sink-Count) -eq 5) 'renderer mutex is released after the complete session'
$local=Join-Path $game 'd3d8.dll';$parked=Join-Path $game '.hitman2-vr-wgc-d3d8.dll'
[IO.File]::WriteAllText($local,'private renderer override fixture')
$localHash=Hash $local
Settings D3D8 'Original (DirectX 8 + Windows Graphics Capture)'
Run-Helper D3D OriginalWgc
$runs=@(Select-String -LiteralPath (Join-Path $package 'sink.log') -Pattern '^BEGIN DXVK=')
Check ($runs.Count -eq 6 -and $runs[-1].Line -eq 'BEGIN DXVK=0') 'Original WGC starts with no game-local DirectX 8 module'
Check ((Hash $local) -eq $localHash -and -not(Test-Path -LiteralPath $parked)) 'Original WGC restores the exact user renderer after launch'
[IO.File]::Move($local,$parked)
Run-Helper D3D Recover
Check ((Sink-Count) -eq 6 -and (Hash $local) -eq $localHash -and -not(Test-Path -LiteralPath $parked)) 'recovery restores the original renderer after an interrupted WGC session'
[IO.File]::WriteAllText($parked,'conflicting recovery copy')
$parkedHash=Hash $parked
Settings D3D8 'Original (DirectX 8 + Windows Graphics Capture)'
Run-Helper D3D OriginalWgc $false
Check ((Sink-Count) -eq 6 -and (Hash $local) -eq $localHash -and (Hash $parked) -eq $parkedHash) 'a recovery conflict preserves both files'
Check ((Hash $exe) -eq (Hash $GameExecutable)) 'verified game copy was never modified or executed'
Write-Output "H2 renderer automatic recovery and session locking: $script:checks checks PASS; isolated game copy, real INI helper, fake launcher only."
