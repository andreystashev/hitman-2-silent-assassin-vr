param([Parameter(Mandatory=$true)][string]$ToolchainDirectory,
      [string]$MetaSdkDirectory,
      [string]$RendererDirectory,
      [ValidateSet('On12','DXVK')][string]$Backend='On12')
$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
Import-Module (Join-Path $root 'build/prerequisites.psm1') -Force
$metaInclude=Resolve-H2MetaSdkInclude $MetaSdkDirectory
$cache=Join-Path $root $(if($Backend -eq 'DXVK'){'.cache-build/dxvk-transport-test'}else{'.cache-build/on12-test'})
New-Item -ItemType Directory -Force $cache|Out-Null
if(-not $RendererDirectory){
    $RendererDirectory=Join-Path $root $(if($Backend -eq 'DXVK'){'.cache-build/h2-dxvk-3.1.1-x86'}else{'.cache-build/on12/renderer'})
}
if(-not(Test-Path "$RendererDirectory/d3d8.dll")){throw "Prepare the $Backend renderer first."}
if($Backend -eq 'On12'){
    & "$RendererDirectory/CheckOn12.exe"
    if($LASTEXITCODE){throw 'On12 prerequisites failed on this test machine'}
}
$bin=Join-Path $ToolchainDirectory 'bin'
$objects=@()
foreach($name in @('buffer','hook','trampoline','hde/hde32')){
    $obj=Join-Path $cache ($name.Replace('/','-')+'.obj')
    & "$bin/i686-w64-mingw32-clang.exe" -O2 -c "$root/vendor/minhook/src/$name.c" -o $obj
    if($LASTEXITCODE){throw 'MinHook fixture compilation failed'}
    $objects+=$obj
}
$flags=@('-std=c++17','-O2','-Wall','-Wextra','-Werror','-static','-municode','-I',"$root/src",'-I',"$root/vendor",'-I',"$root/vendor/minhook/include",'-I',$metaInclude)
$libs=@('-ld3d11','-ldxgi','-lopengl32','-lgdi32','-luser32','-luuid','-lbcrypt')
if($Backend -eq 'On12'){
    & "$bin/i686-w64-mingw32-clang++.exe" @flags "$root/tests/integration/on12-streaming-buffer-test.cpp" -o "$cache/stream-render.exe" -luser32
    if($LASTEXITCODE){throw 'Streaming GPU fixture compilation failed'}
    & "$cache/stream-render.exe" ([IO.Path]::GetFullPath("$RendererDirectory/d3d8.dll"))
    if($LASTEXITCODE){throw 'Streaming actual GPU fixture failed'}
}
& "$bin/i686-w64-mingw32-clang++.exe" @flags "$root/tests/integration/on12-transport-test.cpp" "$root/src/render/h2_on12_capture.cpp" @objects -o "$cache/producer.exe" @libs
if($LASTEXITCODE){throw "$Backend x86 fixture compilation failed"}
& "$bin/x86_64-w64-mingw32-clang++.exe" @flags "$root/tests/integration/on12-transport-test.cpp" "$root/src/shared/audio/audio_guard_start.cpp" -o "$cache/consumer.exe" @libs
if($LASTEXITCODE){throw "$Backend x64 fixture compilation failed"}
& "$cache/producer.exe" "$cache/consumer.exe" ([IO.Path]::GetFullPath("$RendererDirectory/d3d8.dll")) $Backend
if($LASTEXITCODE){throw "$Backend actual-device transport fixture failed"}
