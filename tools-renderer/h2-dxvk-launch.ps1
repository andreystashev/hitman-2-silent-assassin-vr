param([ValidateSet('Launch','Original','OriginalWgc','Preflight','Recover')][string]$Action='Launch',[string]$PackageDirectory,
      [Alias('GameExecutable')][string]$GameExe)
$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'h2-game-install.psm1')
if(-not $PackageDirectory){
    $parent=Split-Path $PSScriptRoot
    $PackageDirectory=if(Test-Path -LiteralPath (Join-Path $parent 'LaunchVR.exe') -PathType Leaf){$parent}else{Join-Path $parent 'dist-vr-hitman2-main'}
}
$package=(Resolve-Path -LiteralPath $PackageDirectory -ErrorAction Stop).Path
$ini=Join-Path $package 'vr.ini'
function Read-Setting([string]$section,[string]$name){
    $selected=$false;$values=@()
    foreach($line in Get-Content -LiteralPath $ini){
        $trim=$line.Trim()
        if($trim -match '^\[([^\]]+)\]\s*$'){$selected=$Matches[1] -ieq $section;continue}
        if($selected -and $trim -match ('^'+[regex]::Escape($name)+'\s*=\s*(.*?)\s*$')){$values+=@($Matches[1].Trim().Trim('"'))}
    }
    if($values.Count -ne 1){throw "Expected exactly one [$section] $name setting in package vr.ini."}
    return $values[0]
}
if($Action -ne 'Recover' -and (Read-Setting 'Renderer' 'Mode') -ine 'D3D8'){throw 'This renderer needs [Renderer] Mode=D3D8.'}
if($Action -eq 'OriginalWgc' -and (Read-Setting 'Launcher' 'Renderer') -inotmatch '^Original \((DirectX 8 \+ Windows Graphics Capture|WGC)\)$'){
    throw 'Select Original (DirectX 8 + Windows Graphics Capture) in Hitman2VR.exe and save the profile before using this shortcut.'
}
$selected=if($PSBoundParameters.ContainsKey('GameExe')){$GameExe}else{Read-Setting 'Launcher' 'GameExe'}
$exe=Resolve-H2GameExecutable -GameExecutable $selected
$game=[IO.Path]::GetDirectoryName($exe);$launcher=Join-Path $package 'LaunchVR.exe'
if(-not(Test-Path -LiteralPath $launcher -PathType Leaf)){throw 'LaunchVR.exe is missing from this package.'}
$bundle=Join-Path $package 'renderer\dxvk-x86'
Import-Module (Join-Path $PSScriptRoot 'h2-dxvk-switch.psm1') -Force
$options=@{GameDirectory=$game;BundleDirectory=$bundle}
$status=Invoke-H2RendererTrial @options -Action Preflight
$pendingGl=Test-H2OpenGLSession -GameDirectory $game
$gameIni=Join-Path $game 'Hitman2.ini'
function Uses-D3D {
    $drawLines=@(Get-Content -LiteralPath $gameIni | Where-Object {$_ -match '^\s*DrawDll(?:\s|=)'})
    return ($drawLines.Count -eq 1 -and $drawLines[0] -match '^\s*DrawDll(?:\s*=\s*|\s+)\s*"?RenderD3D\.dll"?\s*(?:[;#].*)?$')
}
$usesD3D=Uses-D3D
if($Action -eq 'Preflight'){
    [pscustomobject]@{renderer=$status;pendingOpenGLRecovery=$pendingGl;gameUsesD3D=$usesD3D;canLaunch=($status.canSwitch -and -not $pendingGl -and $usesD3D)};return
}
$session=Enter-H2RendererSession -GameDirectory $game
try{
    Assert-H2RendererStopped
    $wgcRecovered=Switch-H2D3D8Override -GameDirectory $game -Restore
    & (Join-Path $PSScriptRoot 'h2-on12-renderer.ps1') -Action Restore -GameDirectory $game
    $recovered=Restore-H2OpenGLSession -GameDirectory $game -HelperPath (Join-Path $package 'H2GLConfig.exe')
    if($recovered){Write-Host 'Recovered an unfinished OpenGL session before selecting this renderer.'}
    # Re-read under the per-game lock: a previous launcher may have finished
    # restoring its files after our read-only preflight snapshot.
    $status=Invoke-H2RendererTrial @options -Action Preflight
    if(-not $status.canSwitch){throw 'Close Hitman 2 and its VR host before switching the renderer.'}
    $dxvkCount=@($status.files | Where-Object {$_.state -eq 'dxvk-trial'}).Count
    if($Action -eq 'Recover'){
        if($status.backupExists -and ($dxvkCount -or -not $wgcRecovered)){
            Invoke-H2RendererTrial @options -Action Restore | Out-Null
        }
        return
    }
    if(-not(Uses-D3D)){throw 'Hitman2.ini must contain exactly one DrawDll RenderD3D.dll setting for this renderer; no game was started.'}
    if($Action -in @('Original','OriginalWgc')){
        if($Action -eq 'Original' -or $dxvkCount){
            Invoke-H2RendererTrial @options -Action Original | Out-Null
        }
        $parked=$false
        try{
            if($Action -eq 'OriginalWgc'){$parked=Switch-H2D3D8Override -GameDirectory $game}
            & $launcher $exe
            if($LASTEXITCODE -ne 0){throw "VR launcher returned code $LASTEXITCODE."}
            while(@(Get-H2RendererRunningProcesses).Count){Start-Sleep -Seconds 2}
        }finally{
            if($parked -and -not @(Get-H2RendererRunningProcesses).Count){
                $null=Switch-H2D3D8Override -GameDirectory $game -Restore
            }
        }
        return
    }
    if($dxvkCount -and $dxvkCount -ne $status.files.Count){throw 'An incomplete DXVK set is present; recover the existing renderer before launch.'}
    $changed=$false;$errorText=$null
    try{
        if(-not $dxvkCount){Invoke-H2RendererTrial @options -Action Enable | Out-Null;$changed=$true}
        & $launcher $exe
        if($LASTEXITCODE -ne 0){$errorText="VR launcher returned code $LASTEXITCODE."}
        $running=@(Get-H2RendererRunningProcesses)
        if($running.Count){Write-Output 'DXVK trial active. This session will restore its original renderer after the game and VR host exit.'}
        while(@(Get-H2RendererRunningProcesses).Count){Start-Sleep -Seconds 2}
    }catch{$errorText=$_.Exception.Message}
    finally{
        if($changed){
            if(@(Get-H2RendererRunningProcesses).Count){
                Write-Warning 'The game or VR host remains open. DXVK and its backup were retained; use -Action Recover after exit.'
            }else{
                try{Invoke-H2RendererTrial @options -Action Restore | Out-Null}
                catch{$errorText='DXVK restore failed; the managed backup was retained: '+$_.Exception.Message}
            }
        }
    }
    if($errorText){throw $errorText}
}finally{
    Exit-H2RendererSession $session
}
