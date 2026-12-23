param([Parameter(Mandatory=$true)][string]$SteamGameExe,
      [Parameter(Mandatory=$true)][string]$LegacyGameExe,[string]$ModulePath,[string]$BundleDirectory)
$ErrorActionPreference='Stop'
if(-not $ModulePath){$ModulePath=Join-Path $PSScriptRoot '../../tools-renderer/h2-game-install.psm1'}
if(-not $BundleDirectory){$BundleDirectory=Join-Path $PSScriptRoot '../../.cache-build/h2-dxvk-3.1.1-x86'}
Import-Module (Resolve-Path -LiteralPath $ModulePath).ProviderPath -Force
$root=Join-Path (Split-Path (Split-Path $PSScriptRoot)) ('.cache-build\h2-install-test-'+[Guid]::NewGuid().ToString('N'))
$steam=Join-Path $root 'Steam Root';$library=Join-Path $root 'Second Library'
$game=Join-Path $library 'steamapps\common\Hitman 2 Silent Assassin'
$legacy=Join-Path $root 'Legacy Game';$package=Join-Path $root 'Package'
foreach($folder in @((Join-Path $steam 'steamapps'),$game,$legacy,$package)){New-Item -ItemType Directory -Path $folder -Force | Out-Null}
$steamExe=Join-Path $game 'hitman2.exe';$legacyExe=Join-Path $legacy 'hitman2.exe'
Copy-Item -LiteralPath $SteamGameExe -Destination $steamExe
Copy-Item -LiteralPath $LegacyGameExe -Destination $legacyExe
function Check([bool]$condition,[string]$message){if(-not $condition){throw "FAIL: $message"}}
function ExpectError([scriptblock]$operation,[string]$message){$caught=$false;try{& $operation|Out-Null}catch{$caught=$true};Check $caught $message}
Check (@(Get-H2GameInstallations -SteamRoots @()).Count -eq 0) 'no implicit developer-drive legacy fallback when no Steam roots were provided'
ExpectError {Resolve-H2GameExecutable -SteamRoots @()} 'missing automatic install requires an explicit game selection'
function Write-Manifest([string]$folder='Hitman 2 Silent Assassin',[string]$appId='6850'){
    [IO.File]::WriteAllText((Join-Path $library 'steamapps\appmanifest_6850.acf'),('"AppState" { "appid" "'+$appId+'" "installdir" "'+$folder+'" }'))
}
function Write-Libraries([bool]$oldFormat=$false){
    $path=$library.Replace('\','\\')
    $body=if($oldFormat){'"1" "'+$path+'"'}else{'"1" { "path" "'+$path+'" "apps" { "6850" "1234" } }'}
    [IO.File]::WriteAllText((Join-Path $steam 'steamapps\libraryfolders.vdf'),('"libraryfolders" { '+$body+' }'))
}
Write-Libraries;Write-Manifest
$options=@{SteamRoots=@($steam);LegacyGameExecutable=$legacyExe}
$found=@(Get-H2GameInstallations @options)
Check ($found.Count -eq 2 -and $found[0].Build -eq 'Steam' -and $found[1].Build -eq 'GOG') 'both verified builds discovered in Steam-first order'
Check ((Resolve-H2GameExecutable @options) -eq $steamExe) 'empty selection prefers the Steam library installation'
Check ((Resolve-H2GameExecutable @options -GameExecutable $legacyExe) -eq $legacyExe) 'explicit legacy choice is preserved'
Check ((Get-H2GameBuild $steamExe) -eq 'Steam' -and (Get-H2GameBuild $legacyExe) -eq 'GOG') 'both exact binary hashes recognized'
ExpectError {Resolve-H2GameExecutable @options -GameExecutable 'hitman2.exe'} 'relative explicit path rejected without fallback'
ExpectError {Resolve-H2GameExecutable @options -GameExecutable (Join-Path $root 'missing\hitman2.exe')} 'missing explicit path rejected without fallback'
Write-Libraries $true
Check ((Resolve-H2GameExecutable @options) -eq $steamExe) 'legacy Steam libraryfolders format recognized'
Write-Manifest '..';Check ((Resolve-H2GameExecutable @options) -eq $legacyExe) 'manifest directory traversal rejected'
Write-Manifest 'Hitman 2 Silent Assassin' '6860';Check ((Resolve-H2GameExecutable @options) -eq $legacyExe) 'wrong manifest app ID rejected'
Write-Manifest
[IO.File]::WriteAllText($steamExe,'unknown fixture executable')
ExpectError {Resolve-H2GameExecutable @options -GameExecutable $steamExe} 'unknown explicit build rejected'
Check ((Resolve-H2GameExecutable @options) -eq $legacyExe) 'unknown Steam build never becomes the automatic default'
Copy-Item -LiteralPath $SteamGameExe -Destination $steamExe -Force
[IO.File]::WriteAllText((Join-Path $package 'LaunchVR.exe'),'preflight fixture only')
[IO.File]::WriteAllText((Join-Path $package 'H2GLConfig.exe'),'preflight fixture only')
$bundle=Join-Path $package 'renderer\dxvk-x86'
New-Item -ItemType Directory -Path $bundle -Force | Out-Null
foreach($name in @('d3d8.dll','d3d9.dll')){Copy-Item -LiteralPath (Join-Path $BundleDirectory $name) -Destination $bundle}
foreach($entry in @(@{Exe=$steamExe;Original=$SteamGameExe;Build='Steam'},@{Exe=$legacyExe;Original=$LegacyGameExe;Build='GOG'})){
    $folder=Split-Path $entry.Exe
    Copy-Item -LiteralPath (Join-Path (Split-Path $entry.Original) 'RenderOpenGL.dll') -Destination $folder
    [IO.File]::WriteAllText((Join-Path $folder 'Hitman2.ini'),"DrawDll RenderD3D.dll`r`n")
    [IO.File]::WriteAllText((Join-Path $package 'vr.ini'),("[Launcher]`r`nGameExe="+$entry.Exe+"`r`n[Renderer]`r`nMode=OpenGL`r`n"))
    $status=& (Join-Path $PSScriptRoot '../../tools-renderer/h2-opengl-launch.ps1') -Action Preflight -PackageDirectory $package
    Check ($status.gameBuild -eq $entry.Build -and $status.verifiedRenderer -and $status.gameExe -eq $entry.Exe) ($entry.Build+' OpenGL preflight validates its own renderer')
    [IO.File]::WriteAllText((Join-Path $folder 'RenderOpenGL.dll'),'unknown renderer fixture')
    ExpectError {& (Join-Path $PSScriptRoot '../../tools-renderer/h2-opengl-launch.ps1') -Action Preflight -PackageDirectory $package} ($entry.Build+' changed renderer rejected')
    [IO.File]::WriteAllText((Join-Path $package 'vr.ini'),("[Launcher]`r`nGameExe="+$entry.Exe+"`r`n[Renderer]`r`nMode=D3D8`r`n"))
    $status=& (Join-Path $PSScriptRoot '../../tools-renderer/h2-dxvk-launch.ps1') -Action Preflight -PackageDirectory $package
    Check ($status.renderer.gameProfile -eq ($entry.Build.ToLowerInvariant()+'-h2') -and $status.gameUsesD3D) ($entry.Build+' DXVK preflight recognizes its executable')
}
Write-Output 'H2 installation discovery and Steam/GOG renderer preflights PASS (isolated copies; no game launched).'
