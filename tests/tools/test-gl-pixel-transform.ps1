param([string]$ToolchainDirectory,[switch]$Benchmark)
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
$cache=Join-Path $root '.cache-build\gl-transform'
New-Item -ItemType Directory -Force $cache | Out-Null
foreach($architecture in @('i686','x86_64')){
    $compiler=Join-Path $ToolchainDirectory "bin\$architecture-w64-mingw32-clang++.exe"
    $exe=Join-Path $cache "gl_pixel_transform_test-$architecture.exe"
    & $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -I "$root/src" "$root/tests/unit/gl_pixel_transform_test.cpp" -o $exe
    if($LASTEXITCODE -ne 0){throw "GL pixel transform compilation failed: $architecture"}
    Write-Host "GL pixel transform: $architecture"
    if($Benchmark){& $exe --benchmark}else{& $exe}
    if($LASTEXITCODE -ne 0){throw "GL pixel transform failed: $architecture"}
}
