# Developer-only fixed-pose benchmark. Never replace the compositor in a player package.
param([Parameter(Mandatory=$true)][string]$GameExe,
      [Parameter(Mandatory=$true)][string]$ToolchainDirectory,
      [string]$MetaSdkDirectory,
      [ValidateSet('Original','On12','DXVK')][string]$Renderer='On12',
      [ValidateRange(5,120)][uint32]$Seconds=20,[string]$PackageDirectory,[string]$OutputDirectory,
      [ValidatePattern('^\d{2,4}x\d{2,4}$')][string]$Resolution='1600x1200')
$ErrorActionPreference='Stop'
$gpuRenderer=$Renderer -ne 'Original'
$project=Split-Path $PSScriptRoot
Import-Module (Join-Path $project 'build/prerequisites.psm1') -Force
$metaInclude = Resolve-H2MetaSdkInclude $MetaSdkDirectory
Import-Module (Join-Path $PSScriptRoot 'h2-game-install.psm1')
$gameExe=Resolve-H2GameExecutable -GameExecutable $GameExe
$sourcePackage=if($PackageDirectory){(Resolve-Path -LiteralPath $PackageDirectory).Path}else{Join-Path $project 'dist-vr-hitman2-main'}
$measureDirectory=if($OutputDirectory){[IO.Path]::GetFullPath($OutputDirectory)}else{Join-Path $project ('.cache-build/on12-mission-'+(Get-Date -Format yyyyMMdd-HHmmss))}
if($sourcePackage.TrimEnd('\') -eq $measureDirectory.TrimEnd('\')){throw 'Use a separate benchmark output directory.'}
New-Item -ItemType Directory -Force $measureDirectory|Out-Null
$compiler=Join-Path $ToolchainDirectory 'bin/x86_64-w64-mingw32-clang++.exe'
& $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I "$project/src" -I "$project/vendor" -I $metaInclude "$PSScriptRoot/mission-performance-host.cpp" "$project/src/shared/audio/audio_guard_start.cpp" -o "$measureDirectory/measurement-host.exe" -ld3d11 -ldxgi -luser32 -lgdi32 -luuid
if($LASTEXITCODE){throw 'Private measurement host compilation failed.'}
& $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I "$project/src" "$PSScriptRoot/mission-performance-control.cpp" -o "$measureDirectory/measurement-control.exe"
if($LASTEXITCODE){throw 'Private transport selector compilation failed.'}
$game=Split-Path $gameExe
$gameIni=Join-Path $game 'hitman2.ini'
$package=Join-Path $measureDirectory 'player'
if(@(Get-Process hitman2,Hitman2VRHost,Hitman2OpenXRHost,HitmanContracts,ContractsPerf -ErrorAction SilentlyContinue).Count){throw 'A game or measurement host is already running.'}
New-Item -ItemType Directory -Force $package | Out-Null
foreach($entry in Get-ChildItem -LiteralPath $sourcePackage){
    if($entry.Name -notmatch 'status|performance|\.log$') {Copy-Item -LiteralPath $entry.FullName -Destination $package -Force -Recurse}
}
# Dedicated benchmark directory only. This never changes a player package's compositor.
Copy-Item -LiteralPath (Join-Path $measureDirectory 'measurement-host.exe') -Destination (Join-Path $package 'Hitman2VRHost.exe') -Force
$settings=Join-Path $package 'vr.ini';$text=[IO.File]::ReadAllText($settings)
$text=[regex]::Replace($text,'(?m)^GameExe=[^\r\n]*',('GameExe='+$gameExe))
$text=[regex]::Replace($text,'(?m)^Renderer=[^\r\n]*',('Renderer='+$Renderer))
$text=[regex]::Replace($text,'(?m)^Mode=(D3D8|OpenGL)(?=\r?$)','Mode=D3D8')
[IO.File]::WriteAllText($settings,$text,[Text.Encoding]::Unicode)
$original=[IO.File]::ReadAllBytes($gameIni)
[IO.File]::WriteAllBytes((Join-Path $measureDirectory ('game-ini-before-Steam-'+$Renderer+'.bin')),$original)
$ini=[IO.File]::ReadAllText($gameIni)
$ini=[regex]::Replace($ini,'(?m)^DefaultScene[^\r\n]*','DefaultScene=C1-1\C1-1__MAIN.gms')
$ini=[regex]::Replace($ini,'(?m)^Resolution[^\r\n]*',('Resolution '+$Resolution))
$ini=[regex]::Replace($ini,'(?m)^Window[^\r\n]*\r?\n?','')+"`r`nWindow 1`r`n"
[IO.File]::WriteAllText($gameIni,$ini,[Text.Encoding]::ASCII)
$label=$Renderer+'-'+(Get-Date -Format yyyyMMdd-HHmmss)
$started=Get-Date;$process=$null;$wrapper=$null
try {
    $script=Join-Path $package ('tools-renderer\'+$(if($Renderer -eq 'On12'){'h2-on12-launch.ps1'}else{'h2-dxvk-launch.ps1'}))
    $arguments=@('-NoProfile','-ExecutionPolicy','Bypass','-File',('"'+$script+'"'),'-PackageDirectory',('"'+$package+'"'))
    if($Renderer -eq 'Original'){$arguments+=@('-Action','Original')}
    $wrapper=Start-Process powershell.exe -ArgumentList $arguments -WindowStyle Hidden -WorkingDirectory $package -PassThru -RedirectStandardOutput (Join-Path $measureDirectory ($label+'.stdout.log')) -RedirectStandardError (Join-Path $measureDirectory ($label+'.stderr.log'))
    $deadline=(Get-Date).AddSeconds(45);$status=$null
    do {
        if(-not $process){$found=@(Get-Process hitman2 -ErrorAction SilentlyContinue | Where-Object {$_.StartTime -ge $started -and $_.Path -ieq $gameExe});if($found.Count -eq 1){$process=$found[0]}}
        $path=Join-Path $package 'Hitman2VR-status.json'
        if($process -and (Test-Path -LiteralPath $path)){
            try{$status=[IO.File]::ReadAllText($path)|ConvertFrom-Json}catch{$status=$null}
            if($status -and $status.pid -eq $process.Id -and $status.vrReady -and $status.inputContext -eq 2 -and $status.sceneFrames -gt 30 -and (!$gpuRenderer -or $status.on12.gpuCopies -gt 20)){break}
        }
        if($wrapper.HasExited -or ($process -and $process.HasExited)){throw 'Game or wrapper exited before confirmed scene frames.'}
        Start-Sleep -Milliseconds 200
    } while((Get-Date) -lt $deadline)
    if(-not $status -or -not $status.vrReady -or $status.inputContext -ne 2 -or $status.sceneFrames -lt 30 -or ($gpuRenderer -and $status.on12.gpuCopies -lt 20)){throw 'No confirmed native gameplay scene.'}
    $actualResolution="$($status.sourceWidth)x$($status.sourceHeight)"
    if($actualResolution -ne $Resolution){throw "Source resolution is $actualResolution, expected $Resolution."}
    Write-Output "$Renderer confirmed native gameplay PID $($process.Id) at $actualResolution. Collecting $Seconds seconds per phase."
    $phases=if($gpuRenderer){@('on12-auto','on12-cpu','on12-cpu','on12-auto')}else{@('original')}
    $results=@()
    foreach($phase in $phases){
        if($gpuRenderer){
            & (Join-Path $measureDirectory 'measurement-control.exe') $process.Id $phase
            if($LASTEXITCODE){throw 'Live transport selector failed.'}
        }
        Start-Sleep -Seconds 2
        $begin=[IO.File]::ReadAllText($path)|ConvertFrom-Json;$beginTime=Get-Date
        Start-Sleep -Seconds $Seconds
        $end=[IO.File]::ReadAllText($path)|ConvertFrom-Json
        $dt=($end.updatedTick-$begin.updatedTick)/1000.0
        if($dt -le 0){throw 'No fresh status samples.'}
        $normalizationCopies=if($end.on12.PSObject.Properties['gpuNormalizationCopies']){$end.on12.gpuNormalizationCopies-$begin.on12.gpuNormalizationCopies}else{$null}
        $record=[ordered]@{renderer=$Renderer;resolution=$actualResolution;phase=$phase;pid=$process.Id;seconds=$dt;presentsPerSecond=($end.presents-$begin.presents)/$dt;sceneEyesPerSecond=($end.sceneFrames-$begin.sceneFrames)/$dt;cpuReadbacks=$end.captured-$begin.captured;gpuCopies=$end.on12.gpuCopies-$begin.on12.gpuCopies;gpuNormalizationCopies=$normalizationCopies;gpuBusy=$end.on12.busy-$begin.on12.busy;gpuFailures=$end.on12.failures-$begin.on12.failures;captureFailures=$end.captureFailures-$begin.captureFailures;begin=$begin;end=$end;wallBegin=$beginTime.ToString('o')}
        $results+=@($record);Write-Output (([pscustomobject]$record)|Select-Object renderer,resolution,phase,seconds,presentsPerSecond,sceneEyesPerSecond,cpuReadbacks,gpuCopies,gpuNormalizationCopies,gpuBusy,gpuFailures,captureFailures|ConvertTo-Json -Compress)
        [IO.File]::WriteAllText((Join-Path $measureDirectory ($label+'.json')),($results|ConvertTo-Json -Depth 20),[Text.UTF8Encoding]::new($false))
    }
    [IO.File]::WriteAllText((Join-Path $package 'headless-command.txt'),'0 0 1',[Text.Encoding]::ASCII)
    Start-Sleep -Seconds 2
    foreach($name in @('Hitman2VR-performance.jsonl','host-frame-times.jsonl','sample-eye-0.bmp','sample-eye-1.bmp')){if(Test-Path (Join-Path $package $name)){Copy-Item (Join-Path $package $name) (Join-Path $measureDirectory ($label+'-'+$name)) -Force}}
} finally {
    if($process -and -not $process.HasExited){Get-CimInstance Win32_Process -Filter ('ProcessId='+$process.Id) | Invoke-CimMethod -MethodName Terminate | Out-Null;$process.WaitForExit()}
    if($wrapper -and -not $wrapper.HasExited){if(-not $wrapper.WaitForExit(15000)){Write-Warning 'Renderer wrapper still completing recovery.'}}
    if(@(Get-Process hitman2,Hitman2VRHost,Hitman2OpenXRHost -ErrorAction SilentlyContinue).Count){throw 'Owned game/measurement host still running; keep the original INI backup.'}
    [IO.File]::WriteAllBytes($gameIni,$original)
    if($process){$process.Dispose()};if($wrapper){$wrapper.Dispose()}
}
