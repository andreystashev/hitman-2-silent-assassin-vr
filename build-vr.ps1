param(
    [int]$Jobs = 4,
    [string]$OutputDirectory = 'dist-vr-hitman2-main',
    [string]$CacheDirectory = '.cache-build',
    [string]$ToolchainDirectory,
    [string]$MetaSdkDirectory,
    [string]$GameExecutable,
    [switch]$BuildOnly,
    [switch]$SkipGameFixtures,
    [switch]$CheckOn12,
    [switch]$CheckDxvkGpu,
    [switch]$CheckHeadset
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$taskRootEntry=Get-Item -LiteralPath $root -Force
if($taskRootEntry.LinkType){
    $taskRootTargets=@($taskRootEntry.Target)
    if($taskRootTargets.Count -ne 1 -or -not $taskRootTargets[0]){throw 'Cannot resolve the H2 checkout directory link.'}
    $taskRootTarget=$taskRootTargets[0]
    if(-not [IO.Path]::IsPathRooted($taskRootTarget)){$taskRootTarget=Join-Path (Split-Path -Parent $root) $taskRootTarget}
    $root=[IO.Path]::GetFullPath($taskRootTarget)
}
Import-Module (Join-Path $root 'build/prerequisites.psm1') -Force
$toolchain = Resolve-VRToolchain $ToolchainDirectory $root
$metaInclude = Resolve-H2MetaSdkInclude $MetaSdkDirectory
$dist = if ([IO.Path]::IsPathRooted($OutputDirectory)) { $OutputDirectory } else { Join-Path $root $OutputDirectory }
$cache = if ([IO.Path]::IsPathRooted($CacheDirectory)) { $CacheDirectory } else { Join-Path $root $CacheDirectory }
New-Item -ItemType Directory -Force $dist, "$cache/x86", "$cache/x64" | Out-Null

$bin = Join-Path $toolchain 'bin'
$clang32 = Join-Path $bin 'i686-w64-mingw32-clang++.exe'
$clang64 = Join-Path $bin 'x86_64-w64-mingw32-clang++.exe'
$cc32 = Join-Path $bin 'i686-w64-mingw32-clang.exe'
$cc64 = Join-Path $bin 'x86_64-w64-mingw32-clang.exe'
foreach($compiler in @($clang32,$clang64,$cc32,$cc64)){
    if(-not (Test-Path $compiler)){ throw "Missing compiler: $compiler" }
}

$src = Join-Path $root 'src'
$mh = Join-Path $root 'vendor\minhook'
$mhInclude = Join-Path $mh 'include'

function CompileEach($cc, $sources, $objDir, $flags) {
    $objects = @()
    foreach($source in $sources){
        $obj = Join-Path $objDir (([IO.Path]::GetFileNameWithoutExtension($source)) + '.obj')
        & $cc @flags -c $source -o $obj 2>&1 | ForEach-Object { Write-Host "  $_" }
        if($LASTEXITCODE -ne 0){ throw "Compilation failed: $source" }
        $objects += $obj
    }
    return $objects
}

Write-Host "== Hitman2VR.dll (x86 game module) =="
$mh32 = CompileEach $cc32 @("$mh\src\buffer.c","$mh\src\hook.c","$mh\src\trampoline.c","$mh\src\hde\hde32.c") "$cache\x86" @('-O2')
$gameSources = @(
    "$src/game/hitman2_vr.cpp"
    "$src/render/gl_capture.cpp"
    "$src/render/gl_gpu_capture.cpp"
    "$src/render/h2_gl_capture.cpp"
    "$src/render/h2_renderer_backend.cpp"
    "$src/render/d3d8_capture.cpp"
    "$src/render/h2_on12_capture.cpp"
    "$src/render/h2_wgc_capture.cpp"
    "$src/game/vr_bridge.cpp"
    "$src/game/player/native_camera.cpp"
    "$src/game/player/native_hands.cpp"
    "$src/game/player/native_rig.cpp"
    "$src/game/player/h2_native_aim_pose.cpp"
    "$src/render/h2_nightvision_pass.cpp"
    "$src/game/interaction/native_pair_equip.cpp"
    "$src/game/interaction/native_weapon.cpp"
    "$src/game/interaction/native_reload_audio.cpp"
    "$src/game/interaction/native_weapon_scale.cpp"
    "$src/game/ui/native_ui.cpp"
    "$src/game/ui/native_vr_settings.cpp"
    "$src/game/interaction/native_grip.cpp"
    "$src/game/interaction/native_world_items.cpp"
    "$src/game/interaction/native_melee.cpp"
    "$src/game/interaction/native_inventory.cpp"
    "$src/game/interaction/native_optic.cpp"
    "$src/game/player/native_skin.cpp"
    "$src/game/player/native_visibility.cpp"
    "$src/game/player/native_coat_fix.cpp"
    "$src/game/player/native_hands_mesh.cpp"
)
$mod32 = CompileEach $clang32 $gameSources "$cache/x86" @('-std=c++17','-O2','-I',$mhInclude,'-I',$src)
& $clang32 ($mod32 + $mh32) -shared -static -o "$dist\Hitman2VR.dll" -lopengl32 -lgdi32 -lbcrypt -luuid 2>&1 | ForEach-Object { Write-Host "  $_" }
if($LASTEXITCODE -ne 0){ throw "Link failed: Hitman2VR.dll" }

$on12Bundle=Join-Path $dist 'renderer-on12'
& "$root/tools-renderer/build-on12-renderer.ps1" -ToolchainDirectory $toolchain -OutputDirectory $on12Bundle
if(-not $?){throw 'On12 renderer build failed'}
Write-Host "== LaunchVR.exe (x86 launcher) =="
$launch32 = CompileEach $clang32 @("$src\launcher\launcher.cpp","$src\shared\audio\audio_guard_start.cpp","$src\shared\audio\audio_guard.cpp","$src\shared\audio\audio_route.cpp") "$cache\x86" @('-std=c++17','-O2','-municode','-I',$src)
& $clang32 $launch32 -static -municode -o "$dist\LaunchVR.exe" -lbcrypt -lshell32 -ladvapi32 -lole32 -luuid -ldsound 2>&1 | ForEach-Object { Write-Host "  $_" }
if($LASTEXITCODE -ne 0){ throw "Link failed: LaunchVR.exe" }

Write-Host "== Hitman2VRHost.exe (x64 Meta compositor) =="
$host64 = CompileEach $clang64 @("$src\host\hitman2_vr_host.cpp","$src\shared\audio\audio_guard_start.cpp") "$cache\x64" @('-std=c++17','-O2','-municode','-I',$src,'-I',"$root/vendor",'-I',$metaInclude)
& $clang64 $host64 -static -municode -o "$dist\Hitman2VRHost.exe" -ld3d11 -ldxgi -luser32 -lgdi32 2>&1 | ForEach-Object { Write-Host "  $_" }
if($LASTEXITCODE -ne 0){ throw "Link failed: Hitman2VRHost.exe" }

Write-Host "== Hitman2OpenXRHost.exe (x64 OpenXR compositor) =="
& $clang64 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -DHITMAN2_OPENXR_HOST=1 -I $src -I "$root/vendor" -I $metaInclude "$src\host\hitman2_vr_host.cpp" "$src\shared\audio\audio_guard_start.cpp" -o "$dist\Hitman2OpenXRHost.exe" -ld3d11 -ldxgi -luser32 -lgdi32 -luuid
if($LASTEXITCODE -ne 0){throw 'Link failed: Hitman2OpenXRHost.exe'}
Write-Host "== Hitman2VR.exe (settings window) =="
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -mwindows -I $src "$src\launcher\h2_settings.cpp" -o "$dist\Hitman2VR.exe" -lcomdlg32 -luser32 -lgdi32 -lshell32 -lbcrypt -lcomctl32 -ladvapi32 -lole32
if($LASTEXITCODE -ne 0){throw 'Link failed: Hitman2VR.exe'}
Write-Host "== Renderer launch helpers =="
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I $src "$root\tools-renderer\h2_gl_config.cpp" -o "$dist\H2GLConfig.exe" -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Link failed: H2GLConfig.exe'}
$rendererTools=Join-Path $dist 'tools-renderer'
New-Item -ItemType Directory -Force $rendererTools | Out-Null
foreach($file in @('h2-on12-renderer.ps1','h2-on12-launch.ps1','h2-game-install.psm1','h2-dxvk-launch.ps1','h2-dxvk-switch.ps1','h2-dxvk-switch.psm1','h2-opengl-launch.ps1','Summarize-Hitman2VR-Performance.ps1')){
    Copy-Item -LiteralPath (Join-Path "$root\tools-renderer" $file) -Destination $rendererTools -Force
}
foreach($file in @('Play-Hitman2-On12-VR.cmd','Restore-Hitman2-On12.cmd','Play-Hitman2-Original-VR.cmd','Play-Hitman2-Original-WGC-VR.cmd','Play-Hitman2-DXVK-VR.cmd','Play-Hitman2-OpenGL-VR.cmd','Show-Hitman2VR-Performance.cmd')){
    Copy-Item -LiteralPath (Join-Path "$root\tools-renderer" $file) -Destination $dist -Force
}
$dxvkBundle=Join-Path $cache 'h2-dxvk-3.1.1-x86'
& "$root/tools-renderer/prepare-dxvk.ps1" -OutputDirectory $dxvkBundle
if(-not $?){throw 'DXVK bundle verification failed'}
$packagedDxvk=Join-Path $dist 'renderer\dxvk-x86'
New-Item -ItemType Directory -Force $packagedDxvk | Out-Null
foreach($file in @('d3d8.dll','d3d9.dll','LICENSE','provenance.json')){
    Copy-Item -LiteralPath (Join-Path $dxvkBundle $file) -Destination $packagedDxvk -Force
}
Copy-Item -LiteralPath "$root/vendor/vulkan/LICENSE.txt" -Destination "$packagedDxvk/VULKAN-HEADERS-LICENSE.txt" -Force
Copy-Item -LiteralPath "$root/LICENSE", "$root/THIRD-PARTY-NOTICES.md", "$root/THIRD-PARTY-AUDIO.txt" -Destination $dist -Force
Copy-Item -LiteralPath "$root/licenses" -Destination $dist -Recurse -Force
$loader = Get-Content -LiteralPath "$root/vendor/openxr/provenance.json" -Raw | ConvertFrom-Json
foreach ($dependency in $loader.files.PSObject.Properties) {
    $source = Join-Path "$root/vendor" $dependency.Name
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $dependency.Value) {
        throw "OpenXR dependency hash mismatch: $($dependency.Name)"
    }
    Copy-Item -LiteralPath $source -Destination $dist -Force
}

if(-not (Test-Path -LiteralPath (Join-Path $dist 'vr.ini'))) { Copy-Item (Join-Path $root 'vr.ini') $dist }
Copy-Item (Join-Path $root 'Launch-Hitman2-VR.cmd') $dist -Force
Copy-Item (Join-Path $root 'Check-VR.ps1') $dist -Force
foreach($file in @('Record-VR.ps1','Record-Hitman2-VR.cmd')){
    Copy-Item -LiteralPath (Join-Path $root $file) -Destination $dist -Force
}
$recordingScripts=Join-Path $dist 'scripts'
New-Item -ItemType Directory -Force $recordingScripts | Out-Null
Copy-Item -LiteralPath (Join-Path $root 'scripts/record-vr.py') -Destination $recordingScripts -Force

if (-not $BuildOnly) {
    $testOptions = @{
        PackageDirectory = $dist
        ToolchainDirectory = $toolchain
        MetaSdkDirectory = $metaInclude
        CacheDirectory = Join-Path $cache 'tests'
        GameExecutable = $GameExecutable
        SkipGameFixtures = $SkipGameFixtures
        CheckOn12 = $CheckOn12
        CheckDxvkGpu = $CheckDxvkGpu
    }
    & "$root/tests/run.ps1" @testOptions
}

if($CheckHeadset) {
    $mode='Meta'
    foreach($line in Get-Content (Join-Path $dist 'vr.ini')){if($line -match '^Mode=(.+)$'){$mode=$Matches[1].Trim();break}}
    $checkHost=if($mode -eq 'Meta'){'Hitman2VRHost.exe'}else{'Hitman2OpenXRHost.exe'}
    & (Join-Path $dist $checkHost) --check --seconds 2
    if($LASTEXITCODE -ne 0) { throw "Host check failed: $LASTEXITCODE" }
}

Write-Host "== Package: $dist =="
Get-ChildItem $dist | Format-Table Name, Length -AutoSize
