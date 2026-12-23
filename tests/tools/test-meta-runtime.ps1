param([string]$ToolchainDirectory,[string]$CacheDirectory)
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
$cache=if($CacheDirectory){$CacheDirectory}else{Join-Path $root '.cache-build\meta-runtime-tests'}
New-Item -ItemType Directory -Force $cache | Out-Null
foreach($architecture in @('i686','x86_64')){
    $compiler=Join-Path $ToolchainDirectory ('bin\'+$architecture+'-w64-mingw32-clang++.exe')
    $fixture=Join-Path $cache ('meta-runtime-fixture-'+$architecture+'.dll')
    $test=Join-Path $cache ('meta-runtime-test-'+$architecture+'.exe')
    & $compiler -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static -shared (Join-Path $root 'tests\integration\meta_runtime_fixture.cpp') -o $fixture
    if($LASTEXITCODE -ne 0){throw "Meta runtime $architecture fixture compilation failed"}
    & $compiler -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static (Join-Path $root 'tests\unit\meta_runtime_test.cpp') -o $test -ladvapi32
    if($LASTEXITCODE -ne 0){throw "Meta runtime $architecture test compilation failed"}
    & $test $fixture
    if($LASTEXITCODE -ne 0){throw "Meta runtime $architecture discovery/load test failed"}
}
