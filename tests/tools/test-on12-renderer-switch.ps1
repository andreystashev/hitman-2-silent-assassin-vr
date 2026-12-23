param([Parameter(Mandatory=$true)][string]$BundleDirectory,
      [Parameter(Mandatory=$true)][string]$GameExe,
      [string]$PackageDirectory)
$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
$switch=Join-Path $PSScriptRoot '../../tools-renderer/h2-on12-renderer.ps1'
$testRoot=Join-Path $root ('.cache-build/on12-switch-'+[Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $testRoot|Out-Null
$script:checks=0
function Check([bool]$Value,[string]$Why){$script:checks++;if(-not $Value){throw "On12 switch test: $Why"}}
function GetHash([string]$Path){if(Test-Path -LiteralPath $Path){(Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash}}
function Reject([scriptblock]$Code,[string]$Message){$caught=$false;try{& $Code}catch{$caught=$true};Check $caught $Message}
foreach($existed in @($false,$true)){
    $game=Join-Path $testRoot ('Game With Spaces '+$existed)
    New-Item -ItemType Directory -Force $game|Out-Null
    Copy-Item -LiteralPath $GameExe -Destination "$game/hitman2.exe"
    if($existed){[IO.File]::WriteAllText("$game/d3d8.dll",'original fixture renderer')}
    [IO.File]::WriteAllText("$game/d3d9.dll",'unrelated existing D3D9')
    [IO.File]::WriteAllText("$game/dxvk.conf",'unrelated existing configuration')
    $original=GetHash "$game/d3d8.dll";$nine=GetHash "$game/d3d9.dll";$conf=GetHash "$game/dxvk.conf"
    & $switch -GameDirectory $game -Action Restore
    Check (-not(Test-Path "$game/.hitman2-vr-on12-backup")) 'no-op restore creates no backup'
    & $switch -GameDirectory $game -BundleDirectory $BundleDirectory -Action Enable
    Check ((GetHash "$game/d3d8.dll") -eq (GetHash "$BundleDirectory/d3d8.dll")) 'selected On12 DLL installed exactly'
    Check ((GetHash "$game/d3d9.dll") -eq $nine -and (GetHash "$game/dxvk.conf") -eq $conf) 'D3D9 and DXVK configuration preserved'
    $backup="$game/.hitman2-vr-on12-backup";$manifest=GetHash "$backup/original.json"
    & $switch -GameDirectory $game -BundleDirectory $BundleDirectory -Action Enable
    Check ((GetHash "$backup/original.json") -eq $manifest) 'repeated enable preserves original manifest'
    $lock=[IO.File]::Open("$game/d3d8.dll",[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try{Reject {& $switch -GameDirectory $game -BundleDirectory $BundleDirectory -Action Enable} 'locked DLL rejected'}finally{$lock.Dispose()}
    Check ((GetHash "$game/d3d8.dll") -eq (GetHash "$BundleDirectory/d3d8.dll")) 'failed replacement preserves active DLL'
    [IO.File]::WriteAllText("$game/d3d8.dll",'changed by another tool')
    Reject {& $switch -GameDirectory $game -Action Restore} 'unknown renderer never overwritten'
    Check ([IO.File]::ReadAllText("$game/d3d8.dll") -eq 'changed by another tool') 'unknown bytes preserved'
    Copy-Item "$BundleDirectory/d3d8.dll" "$game/d3d8.dll" -Force
    if($existed){
        [IO.File]::WriteAllText("$backup/d3d8.original.dll",'tampered backup')
        Reject {& $switch -GameDirectory $game -Action Restore} 'tampered original rejected'
        [IO.File]::WriteAllText("$backup/d3d8.original.dll",'original fixture renderer')
    }
    & $switch -GameDirectory $game -Action Restore
    Check ((GetHash "$game/d3d8.dll") -eq $original) 'exact original bytes or absence restored'
    Check ((GetHash "$backup/original.json") -eq $manifest) 'restoration keeps original manifest immutable'
    & $switch -GameDirectory $game -Action Restore
    Check ((GetHash "$game/d3d8.dll") -eq $original) 'restore is idempotent'
    [IO.File]::WriteAllText("$game/d3d8.dll",'later legitimate renderer')
    & $switch -GameDirectory $game -Action Restore
    Check ([IO.File]::ReadAllText("$game/d3d8.dll") -eq 'later legitimate renderer') 'inactive preview does not interfere with later renderers'
    Reject {& $switch -GameDirectory $game -BundleDirectory $BundleDirectory -Action Enable} 'unknown new renderer cannot replace the original backup'
    if($existed){[IO.File]::WriteAllText("$game/d3d8.dll",'original fixture renderer')}else{Remove-Item -LiteralPath "$game/d3d8.dll"}
    & $switch -GameDirectory $game -BundleDirectory $BundleDirectory -Action Enable
    & $switch -GameDirectory $game -Action Restore
    Check ((GetHash "$game/d3d8.dll") -eq $original) 'preview can be enabled after restoring the original base'
}
$fixturePackage=Join-Path $testRoot 'Selected Package'
New-Item -ItemType Directory -Force "$fixturePackage/tools-renderer"|Out-Null
foreach($name in @('h2-on12-renderer.ps1','h2-on12-launch.ps1','h2-game-install.psm1','h2-dxvk-switch.psm1')){
    Copy-Item -LiteralPath (Join-Path $root/tools-renderer $name) -Destination "$fixturePackage/tools-renderer/$name"
}
"[Launcher]`r`nGameExe=$game\hitman2.exe"|Set-Content "$fixturePackage/vr.ini" -Encoding UTF8
& $switch -GameDirectory $game -BundleDirectory $BundleDirectory -Action Enable
& "$fixturePackage/tools-renderer/h2-on12-launch.ps1" -Action Recover -PackageDirectory $fixturePackage
Check ((GetHash "$game/d3d8.dll") -eq $original) 'headset-free restore follows the explicitly selected H2 game'
Write-Output "On12 reversible renderer switch: $script:checks checks passed; private game copies only."
