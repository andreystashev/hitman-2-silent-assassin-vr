param([Parameter(Mandatory=$true)][string]$GameExe,[string]$BundleDirectory)
$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
if(-not $BundleDirectory){$BundleDirectory=Join-Path $root '.cache-build\h2-dxvk-3.1.1-x86'}
$testRoot=Join-Path $root ('.cache-build\h2-dxvk-test\'+[Guid]::NewGuid().ToString('N'))
$game=Join-Path $testRoot 'Fixture Game With Spaces';New-Item -ItemType Directory -Path $game -Force | Out-Null
Copy-Item -LiteralPath $GameExe -Destination (Join-Path $game 'hitman2.exe')
[IO.File]::WriteAllText((Join-Path $game 'd3d8.dll'),'fixture original WineD3D')
[IO.File]::WriteAllText((Join-Path $game 'dxvk.conf'),'user settings stay untouched')
$original=(Get-FileHash -LiteralPath (Join-Path $game 'd3d8.dll')).Hash
$config=(Get-FileHash -LiteralPath (Join-Path $game 'dxvk.conf')).Hash
Import-Module (Join-Path $PSScriptRoot '../../tools-renderer/h2-dxvk-switch.psm1') -Force
$module=Get-Module h2-dxvk-switch
function Check([bool]$condition,[string]$message){if(-not $condition){throw "FAIL: $message"}}
function ExpectError([scriptblock]$operation){$caught=$false;try{& $operation|Out-Null}catch{$caught=$true};Check $caught 'expected error'}
$args2=@{GameDirectory=$game;BundleDirectory=$BundleDirectory}
& $module {function script:Get-RendererRunningProcesses {@([pscustomobject]@{Id=999;ProcessName='fixture';Path=''})}}
Check (-not (Invoke-H2RendererTrial @args2).canSwitch) 'running game blocks switching'
ExpectError {Invoke-H2RendererTrial @args2 -Action Enable}
Check ((Get-FileHash -LiteralPath (Join-Path $game 'd3d8.dll')).Hash -eq $original) 'running rejection preserves renderer'
& $module {function script:Get-RendererRunningProcesses {@()}}
Copy-Item -LiteralPath (Join-Path $BundleDirectory 'd3d8.dll'),(Join-Path $BundleDirectory 'd3d9.dll') -Destination $game -Force
ExpectError {Invoke-H2RendererTrial @args2 -Action Original}
Check ((Get-FileHash -LiteralPath (Join-Path $game 'd3d8.dll')).Hash -eq (Get-FileHash -LiteralPath (Join-Path $BundleDirectory 'd3d8.dll')).Hash) 'unmanaged DXVK is not silently removed'
[IO.File]::WriteAllText((Join-Path $game 'd3d8.dll'),'fixture original WineD3D')
Remove-Item -LiteralPath (Join-Path $game 'd3d9.dll')
Invoke-H2RendererTrial @args2 -Action Enable -WhatIf | Out-Null
Check (-not(Test-Path -LiteralPath (Join-Path $game '.hitman2-vr-renderer-backup'))) 'WhatIf does not create a backup'
Invoke-H2RendererTrial @args2 -Action Enable | Out-Null
Check ((Get-FileHash -LiteralPath (Join-Path $game 'd3d8.dll')).Hash -eq (Get-FileHash -LiteralPath (Join-Path $BundleDirectory 'd3d8.dll')).Hash) 'verified DXVK installed'
Check ((Get-FileHash -LiteralPath (Join-Path $game 'dxvk.conf')).Hash -eq $config) 'user dxvk.conf untouched'
$locked=[IO.File]::Open((Join-Path $game 'd3d9.dll'),[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
try{ExpectError {Invoke-H2RendererTrial @args2 -Action Restore}}finally{$locked.Dispose()}
Check ((Get-FileHash -LiteralPath (Join-Path $game 'd3d8.dll')).Hash -eq (Get-FileHash -LiteralPath (Join-Path $BundleDirectory 'd3d8.dll')).Hash) 'partial restore rolled back'
[IO.File]::WriteAllText((Join-Path $game 'd3d9.dll'),'external change')
ExpectError {Invoke-H2RendererTrial @args2 -Action Restore}
Check ((Get-Content -LiteralPath (Join-Path $game 'd3d9.dll') -Raw) -eq 'external change') 'external changes preserved'
Copy-Item -LiteralPath (Join-Path $BundleDirectory 'd3d9.dll') -Destination (Join-Path $game 'd3d9.dll') -Force
Remove-Item -LiteralPath (Join-Path $game 'd3d8.dll')
ExpectError {Invoke-H2RendererTrial @args2 -Action Restore}
Check (-not(Test-Path -LiteralPath (Join-Path $game 'd3d8.dll'))) 'external deletion preserved'
Copy-Item -LiteralPath (Join-Path $BundleDirectory 'd3d8.dll') -Destination (Join-Path $game 'd3d8.dll')
Invoke-H2RendererTrial @args2 -Action Original | Out-Null
Check ((Get-FileHash -LiteralPath (Join-Path $game 'd3d8.dll')).Hash -eq $original) 'original d3d8 restored byte for byte'
Check (-not(Test-Path -LiteralPath (Join-Path $game 'd3d9.dll'))) 'trial-only d3d9 removed'
Check ((Get-FileHash -LiteralPath (Join-Path $game 'dxvk.conf')).Hash -eq $config) 'user configuration retained'
Write-Output 'H2 DXVK switch fixture PASS'
