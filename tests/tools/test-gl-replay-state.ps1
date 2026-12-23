param([string]$ToolchainDirectory)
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
$compiler=Join-Path $ToolchainDirectory 'bin\i686-w64-mingw32-clang++.exe'
$cache=Join-Path $root '.cache-build\h2-gl-replay-state'
New-Item -ItemType Directory -Force $cache | Out-Null
& $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -I "$root\src" "$root/tests/integration/h2_gl_replay_state_fixture.cpp" -o "$cache\fixture.exe" -lopengl32 -lgdi32 -luser32
if($LASTEXITCODE -ne 0){throw 'OpenGL replay state fixture compilation failed'}
& "$cache\fixture.exe"
if($LASTEXITCODE -ne 0){throw 'OpenGL replay state fixture failed'}
