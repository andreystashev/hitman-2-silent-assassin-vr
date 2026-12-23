param([ValidateSet('Launch','Preflight','Recover')][string]$Action='Launch',[string]$PackageDirectory,
      [Alias('GameExecutable')][string]$GameExe)
$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'h2-game-install.psm1')
if(-not $PackageDirectory){
    $parent=Split-Path $PSScriptRoot
    $PackageDirectory=if(Test-Path -LiteralPath (Join-Path $parent 'H2GLConfig.exe') -PathType Leaf){$parent}else{Join-Path $parent 'dist-vr-hitman2-main'}
}
$package=(Resolve-Path -LiteralPath $PackageDirectory -ErrorAction Stop).Path
$settings=Join-Path $package 'vr.ini'
function Read-Setting([string]$section,[string]$name){
    $selected=$false;$values=@()
    foreach($line in Get-Content -LiteralPath $settings){
        $trim=$line.Trim()
        if($trim -match '^\[([^\]]+)\]\s*$'){$selected=$Matches[1] -ieq $section;continue}
        if($selected -and $trim -match ('^'+[regex]::Escape($name)+'\s*=\s*(.*?)\s*$')){$values+=@($Matches[1].Trim().Trim('"'))}
    }
    if($values.Count -ne 1){throw "Expected exactly one [$section] $name setting in package vr.ini."}
    return $values[0]
}
$exeText=if($PSBoundParameters.ContainsKey('GameExe')){$GameExe}else{Read-Setting 'Launcher' 'GameExe'}
$exe=Resolve-H2GameExecutable -GameExecutable $exeText
$gameBuild=Get-H2GameBuild $exe
if($Action -ne 'Recover' -and (Read-Setting 'Renderer' 'Mode') -ine 'OpenGL'){throw 'This package is not configured for [Renderer] Mode=OpenGL.'}
$game=[IO.Path]::GetDirectoryName($exe)
$ini=Join-Path $game 'Hitman2.ini';$renderer=Join-Path $game 'RenderOpenGL.dll'
if($Action -ne 'Recover' -and (Get-FileHash -LiteralPath $renderer -Algorithm SHA256).Hash.ToLowerInvariant() -ne (Get-H2RendererSha256 -Build $gameBuild -Renderer OpenGL)){
    throw 'The game OpenGL renderer does not match the verified version.'
}
$launcher=Join-Path $package 'LaunchVR.exe';$helper=Join-Path $package 'H2GLConfig.exe'
foreach($path in @($ini,$launcher,$helper)){if(-not(Test-Path -LiteralPath $path -PathType Leaf)){throw "Required file missing: $path"}}
$running=@(Get-H2RendererRunningProcesses)
if($Action -eq 'Preflight'){
    $pending=Test-H2OpenGLSession -GameDirectory $game
    [pscustomobject]@{package=$package;gameExe=$exe;gameBuild=$gameBuild;gameIni=$ini;verifiedRenderer=$true;runningGames=$running.Count;pendingRecovery=$pending;canLaunch=($running.Count -eq 0 -and -not $pending)}
    return
}
$session=Enter-H2RendererSession -GameDirectory $game
try{
    Assert-H2RendererStopped
    $null=Switch-H2D3D8Override -GameDirectory $game -Restore
    & (Join-Path $PSScriptRoot 'h2-on12-renderer.ps1') -Action Restore -GameDirectory $game
    $recovered=Restore-H2OpenGLSession -GameDirectory $game -HelperPath $helper
    if($recovered){Write-Host 'Recovered an unfinished OpenGL session before starting a new one.'}
    if($Action -eq 'Recover'){return}
    & $helper stage $ini
    if($LASTEXITCODE -ne 0){throw 'Could not prepare OpenGL; no game was started. See the session journal if one was created.'}
    $launchError=$null
    try{
        # Another H2 process must never inherit the temporary renderer selection.
        Assert-H2RendererStopped
    & (Join-Path $PSScriptRoot 'h2-on12-renderer.ps1') -Action Restore -GameDirectory $game
        & $launcher $exe
        if($LASTEXITCODE -ne 0){$launchError="VR launcher returned code $LASTEXITCODE."}
        $tracked=@(Get-H2RendererRunningProcesses)
        if($tracked.Count){Write-Output 'OpenGL session active. The original renderer will be restored after Hitman 2 and its VR host exit.'}
        while(@(Get-H2RendererRunningProcesses).Count){Start-Sleep -Seconds 2}
    }catch{$launchError=$_.Exception.Message}
    finally{
        if(@(Get-H2RendererRunningProcesses).Count){
            Write-Warning 'The game or VR host is still running. OpenGL session and backup were retained; use -Action Recover after exit.'
        }else{
            try{Restore-H2OpenGLSession -GameDirectory $game -HelperPath $helper | Out-Null}
            catch{$launchError='OpenGL renderer recovery failed; session backup was retained. '+$_.Exception.Message}
        }
    }
    if($launchError){throw $launchError}
}finally{
    Exit-H2RendererSession $session
}
