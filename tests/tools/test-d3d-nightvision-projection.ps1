param([Parameter(Mandatory=$true)][string]$Renderer,
      [Parameter(Mandatory=$true)][string]$Backend,
      [string]$ToolchainDirectory)
$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
$taskRootEntry=Get-Item -LiteralPath $root -Force
if($taskRootEntry.LinkType){
    $taskRootTargets=@($taskRootEntry.Target)
    if($taskRootTargets.Count -ne 1 -or -not $taskRootTargets[0]){throw 'Cannot resolve the H2 checkout directory link.'}
    $taskRootTarget=$taskRootTargets[0]
    if(-not [IO.Path]::IsPathRooted($taskRootTarget)){$taskRootTarget=Join-Path (Split-Path -Parent $root) $taskRootTarget}
    $root=[IO.Path]::GetFullPath($taskRootTarget)
}
if(-not $ToolchainDirectory){$ToolchainDirectory=$env:VR_TOOLCHAIN}
if(-not $ToolchainDirectory){throw 'Set -ToolchainDirectory or VR_TOOLCHAIN to LLVM-MinGW.'}
$compiler=Join-Path $ToolchainDirectory 'bin/i686-w64-mingw32-clang++.exe'
$exe=Join-Path $root '.cache-build/h2_d3d_nightvision_projection_fixture.exe'
& $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I "$root/src" "$root/tests/integration/h2_d3d_nightvision_projection_fixture.cpp" -o $exe -lgdi32 -luser32 -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Native D3D NVG fixture compilation failed'}
& $exe $Renderer $Backend
if($LASTEXITCODE -ne 0){throw 'Native D3D NVG fixture failed'}
