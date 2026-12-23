param([ValidateSet('Launch','Recover')][string]$Action='Launch',
      [Parameter(Mandatory=$true)][string]$PackageDirectory,[string]$GameExe)
$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'h2-game-install.psm1')
Import-Module (Join-Path $PSScriptRoot 'h2-dxvk-switch.psm1')
$package=(Resolve-Path -LiteralPath $PackageDirectory).Path
$ini=Join-Path $package 'vr.ini'
function Setting([string]$section,[string]$name,[string]$fallback){
    $inside=$false;$values=@()
    foreach($line in Get-Content -LiteralPath $ini){
        if($line.Trim() -match '^\[([^\]]+)\]'){$inside=$Matches[1] -ieq $section;continue}
        if($inside -and $line -match ('^\s*'+[regex]::Escape($name)+'\s*=(.*)$')){$values+=@($Matches[1].Trim().Trim('"'))}
    }
    if($values.Count -gt 1){throw "Duplicate [$section] $name setting."}
    if($values.Count){return $values[0]};return $fallback
}
if(-not $GameExe){$GameExe=Setting 'Launcher' 'GameExe' ''}
$exe=Resolve-H2GameExecutable -GameExecutable $GameExe
$game=Split-Path $exe
$manager=Join-Path $PSScriptRoot 'h2-on12-renderer.ps1'
$session=Enter-H2RendererSession -GameDirectory $game
try {
    Assert-H2RendererStopped
    $null=Switch-H2D3D8Override -GameDirectory $game -Restore
    & $manager -Action Restore -GameDirectory $game
    $null=Restore-H2OpenGLSession -GameDirectory $game -HelperPath (Join-Path $package 'H2GLConfig.exe')
    if($Action -eq 'Recover'){return}
    if((Setting 'Renderer' 'Mode' 'D3D8') -ine 'D3D8'){throw 'On12 needs [Renderer] Mode=D3D8.'}
    $draw=@(Get-Content -LiteralPath (Join-Path $game 'hitman2.ini') | Where-Object {$_ -match '^\s*DrawDll(?:\s|=)'})
    if($draw.Count -ne 1 -or $draw[0] -notmatch '^\s*DrawDll(?:\s*=\s*|\s+)\s*"?RenderD3D\.dll"?\s*(?:[;#].*)?$'){throw 'On12 requires exactly one DrawDll RenderD3D.dll setting.'}
    $bundle=Join-Path $package 'renderer-on12'
    & (Join-Path $bundle 'CheckOn12.exe')
    if($LASTEXITCODE){throw 'D3D9On12 prerequisite check failed. See the probe output.'}
    Invoke-H2RendererTrial -Action Original -GameDirectory $game | Out-Null
    & $manager -Action Enable -GameDirectory $game -BundleDirectory $bundle
    try {
    $backup=Join-Path $game '.hitman2-vr-on12-backup'
    [IO.File]::WriteAllText((Join-Path $backup 'presentation.ini'),("[Renderer]`r`nDisableVSync="+(Setting 'Renderer' 'DisableVSync' '1')+"`r`n"),[Text.Encoding]::ASCII)
        & (Join-Path $package 'LaunchVR.exe') $exe
        $launchCode=$LASTEXITCODE
        while(@(Get-H2RendererRunningProcesses).Count){Start-Sleep -Seconds 2}
        if($launchCode){throw "VR launcher returned $launchCode."}
    } finally {
        if(@(Get-H2RendererRunningProcesses).Count){Write-Warning 'On12 recovery retained until Hitman 2 and its VR host exit. Run Restore-Hitman2-On12.cmd afterwards.'}
        else {& $manager -Action Restore -GameDirectory $game}
    }
} finally {Exit-H2RendererSession $session}
