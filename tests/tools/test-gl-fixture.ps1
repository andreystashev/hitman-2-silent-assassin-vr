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
$cache=Join-Path $root '.cache-build\h2-gl-fixture'
New-Item -ItemType Directory -Force $cache | Out-Null
& $compiler -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static -shared "$root/tests/integration/gl_fixture_renderer.cpp" -o "$cache\renderer.dll" -lopengl32 -lgdi32 -luser32
if($LASTEXITCODE -ne 0){throw 'renderer fixture compilation failed'}
& $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -shared -I "$root\src" "$root\src\render\gl_capture.cpp" "$root/tests/integration/gl_fixture_exports.cpp" -o "$cache\capture.dll" -lopengl32 -lgdi32 -luser32
if($LASTEXITCODE -ne 0){throw 'capture fixture compilation failed'}
& $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -I "$root\src" "$root/tests/integration/gl_fixture_test.cpp" -o "$cache\fixture.exe" -lopengl32 -lgdi32 -luser32
if($LASTEXITCODE -ne 0){throw 'test fixture compilation failed'}
& "$cache\fixture.exe" "$cache\renderer.dll" "$cache\capture.dll"
if($LASTEXITCODE -ne 0){throw 'OpenGL isolated fixture failed'}
