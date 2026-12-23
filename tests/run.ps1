param(
    [Parameter(Mandatory=$true)][string]$PackageDirectory,
    [string]$ToolchainDirectory,
    [string]$MetaSdkDirectory,
    [string]$CacheDirectory = '.cache-build/tests',
    [string]$GameExecutable,
    [switch]$SkipGameFixtures,
    [switch]$CheckOn12,
    [switch]$CheckDxvkGpu
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Import-Module (Join-Path $root 'build/prerequisites.psm1') -Force
$toolchain = Resolve-VRToolchain $ToolchainDirectory $root
$metaInclude = Resolve-H2MetaSdkInclude $MetaSdkDirectory
$dist = (Resolve-Path -LiteralPath $PackageDirectory).Path
$cache = if ([IO.Path]::IsPathRooted($CacheDirectory)) { $CacheDirectory } else { Join-Path $root $CacheDirectory }
$tests = Join-Path $root 'tests'
$on12Bundle = Join-Path $dist 'renderer-on12'
$packagedDxvk = Join-Path $dist 'renderer/dxvk-x86'
New-Item -ItemType Directory -Force $cache, "$cache/x86" | Out-Null

Import-Module (Join-Path $root 'tools-renderer\h2-game-install.psm1') -Force
$gameInstallations=if($SkipGameFixtures){@()}else{@(Get-H2GameInstallations)}
if($SkipGameFixtures -and $GameExecutable){throw 'Use either -SkipGameFixtures or -GameExecutable.'}
if($GameExecutable){
    $primaryGame=Resolve-H2GameExecutable -GameExecutable $GameExecutable
    $gameInstallations=@([pscustomobject]@{GameExecutable=$primaryGame;Build=(Get-H2GameBuild -GameExecutable $primaryGame)})+@($gameInstallations | Where-Object {$_.GameExecutable -ine $primaryGame})
}
if($gameInstallations.Count){Write-Host ("Primary game for verification: {0} ({1})" -f $gameInstallations[0].GameExecutable,$gameInstallations[0].Build)}
else{Write-Host 'Original-game fixtures skipped. Standalone tests are enabled.'}
function Test-GameRenderers([string]$Fixture,[switch]$OpenGLOnly){
    foreach($installation in $gameInstallations){
        $directory=Split-Path $installation.GameExecutable
        Write-Host ("  {0}: {1}" -f $installation.Build,$directory)
        if(-not $OpenGLOnly){
            & $Fixture (Join-Path $directory 'RenderD3D.dll')
            if($LASTEXITCODE -ne 0){throw "D3D renderer fixture failed for $($installation.Build): $Fixture"}
        }
        if($OpenGLOnly){& $Fixture (Join-Path $directory 'RenderOpenGL.dll')}
        else {& $Fixture (Join-Path $directory 'RenderOpenGL.dll') --opengl}
        if($LASTEXITCODE -ne 0){throw "OpenGL renderer fixture failed for $($installation.Build): $Fixture"}
    }
}
function Test-GameRendererPairs([string]$Fixture){
    foreach($installation in $gameInstallations){
        $directory=Split-Path $installation.GameExecutable
        Write-Host ("  {0}: {1}" -f $installation.Build,$directory)
        & $Fixture (Join-Path $directory 'RenderD3D.dll') (Join-Path $directory 'RenderOpenGL.dll')
        if($LASTEXITCODE -ne 0){throw "Renderer pair fixture failed for $($installation.Build): $Fixture"}
    }
}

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

$mh32 = CompileEach $cc32 @("$mh\src\buffer.c","$mh\src\hook.c","$mh\src\trampoline.c","$mh\src\hde\hde32.c") "$cache\x86" @('-O2')

if($CheckOn12){
    & "$tests/tools/test-on12-transport.ps1" -ToolchainDirectory $toolchain -MetaSdkDirectory $metaInclude -RendererDirectory $on12Bundle
    if(-not $?){throw 'On12 transport check failed'}
    foreach($installation in $gameInstallations){
        & "$root/tests/tools/test-on12-renderer-switch.ps1" -BundleDirectory $on12Bundle -GameExe $installation.GameExecutable
        if(-not $?){throw 'On12 renderer switch test failed'}
    }
}
if($CheckDxvkGpu){
    & "$tests/tools/test-on12-transport.ps1" -ToolchainDirectory $toolchain -MetaSdkDirectory $metaInclude -RendererDirectory $packagedDxvk -Backend DXVK
    if(-not $?){throw 'DXVK GPU transport check failed'}
}
if($gameInstallations.Count){
    & "$root\tests\tools\test-h2-renderer-recovery.ps1" -GameExecutable $gameInstallations[0].GameExecutable -HelperPath (Join-Path $dist 'H2GLConfig.exe') -BundleDirectory $packagedDxvk -ToolchainDirectory $toolchain
    if(-not $?){throw 'Renderer recovery and launch serialization test failed'}
}
Write-Host "== Canonical VR settings persistence (isolated INI files) =="
$profileSettingsTest=Join-Path $cache 'h2_profile_settings_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$tests\unit\h2_profile_settings_test.cpp" -o $profileSettingsTest
if($LASTEXITCODE -ne 0){throw 'VR settings persistence test compile failed'}
& $profileSettingsTest
if($LASTEXITCODE -ne 0){throw 'VR settings persistence test failed'}
Write-Host "== Windows Graphics Capture stereo IPC (x86 producer and x64 host) =="
foreach($arch in @('x86','x64')){
    $compiler=if($arch -eq 'x86'){$clang32}else{$clang64}
    $wgcTest=Join-Path $cache "wgc_frame_ipc_test-$arch.exe"
    & $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$tests\unit\wgc_frame_ipc_test.cpp" -o $wgcTest
    if($LASTEXITCODE -ne 0){throw "WGC stereo IPC test compile failed for $arch"}
    & $wgcTest
    if($LASTEXITCODE -ne 0){throw "WGC stereo IPC test failed for $arch"}
}
Write-Host "== Native VSync launch session and actual renderer parameters =="
$vsyncSessionTest=Join-Path $cache 'h2_launch_vsync_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$tests\unit\h2_launch_vsync_test.cpp" -o $vsyncSessionTest
if($LASTEXITCODE -ne 0){throw 'Native VSync launch session test compile failed'}
& $vsyncSessionTest
if($LASTEXITCODE -ne 0){throw 'Native VSync launch session test failed'}
$nativeVsyncFixture=Join-Path $cache 'h2_native_vsync_params_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I $src "$root\tests\integration\h2_native_vsync_params_fixture.cpp" -o $nativeVsyncFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Native VSync parameter fixture compile failed'}
foreach($installation in $gameInstallations){
    & $nativeVsyncFixture (Join-Path (Split-Path $installation.GameExecutable) 'RenderD3D.dll')
    if($LASTEXITCODE -ne 0){throw "Native VSync parameter fixture failed for $($installation.Build)"}
}
Write-Host "== H2 settings/runtime foundation =="
& python -m unittest discover -s "$tests/tools" -p test_foundation_runner.py
if($LASTEXITCODE -ne 0){throw 'H2 foundation runner checks failed'}
& python -X utf8 "$root/tests/tools/test_foundation.py" --toolchain $toolchain
if($LASTEXITCODE -ne 0){throw 'H2 foundation checks failed'}
Write-Host "== Self tests =="
Write-Host "== Reserved high-resolution IPC: actual x86 producer to x64 consumer =="
$ipcTransport32=Join-Path $cache 'h2_vr_ipc_transport_x86.exe'
$ipcTransport64=Join-Path $cache 'h2_vr_ipc_transport_x64.exe'
foreach($target in @(@{Compiler=$clang32;Output=$ipcTransport32},@{Compiler=$clang64;Output=$ipcTransport64})){
    & $target.Compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I $src "$root\tests\integration\h2_vr_ipc_transport_test.cpp" -o $target.Output -ladvapi32
    if($LASTEXITCODE -ne 0){throw 'High-resolution IPC cross-process test compile failed'}
}
& $ipcTransport32 $ipcTransport64
if($LASTEXITCODE -ne 0){throw 'High-resolution IPC cross-process test failed'}
$bodyRenderTest=Join-Path $cache 'h2_body_render_policy_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$tests\unit\h2_body_render_policy_test.cpp" -o $bodyRenderTest
if($LASTEXITCODE -ne 0){throw 'Full body/head-only policy test compile failed'}
& $bodyRenderTest
if($LASTEXITCODE -ne 0){throw 'Full body/head-only policy test failed'}
Write-Host "== CPU pixel transform and presentation policy =="
& "$root\tests\tools\test-gl-pixel-transform.ps1" -ToolchainDirectory $toolchain
if(-not $?){throw 'OpenGL fused pixel transform test failed'}
& "$root\tests\tools\test-gl-replay-state.ps1" -ToolchainDirectory $toolchain
if(-not $?){throw 'OpenGL replay state preservation test failed'}
$swapPolicyTest=Join-Path $cache 'gl_swap_control_test.exe'
& $clang32 -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static "$tests\unit\gl_swap_control_test.cpp" -o $swapPolicyTest
if($LASTEXITCODE -ne 0){throw 'OpenGL swap policy compile failed'}
& $swapPolicyTest
if($LASTEXITCODE -ne 0){throw 'OpenGL swap policy test failed'}
$presentationTest=Join-Path $cache 'd3d8_presentation_policy_test.exe'
& $clang32 -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static "$tests\unit\d3d8_presentation_policy_test.cpp" -o $presentationTest
if($LASTEXITCODE -ne 0){throw 'D3D presentation policy compile failed'}
& $presentationTest
if($LASTEXITCODE -ne 0){throw 'D3D presentation policy test failed'}
$presentationFixture=Join-Path $cache 'd3d8_presentation_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I $src -I $mhInclude "$tests\integration\d3d8_presentation_fixture.cpp" @mh32 -o $presentationFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'D3D presentation fixture compile failed'}
& $presentationFixture
if($LASTEXITCODE -ne 0){throw 'D3D presentation fixture failed'}
Write-Host "== Existing D3D8 game-device discovery (Steam/GOG) =="
$gameDeviceTest=Join-Path $cache 'h2_d3d8_game_device_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$tests\integration\h2_d3d8_game_device_test.cpp" -o $gameDeviceTest -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Existing D3D8 game-device test compile failed'}
& $gameDeviceTest
if($LASTEXITCODE -ne 0){throw 'Existing D3D8 game-device provenance test failed'}
Write-Host "== Existing-device capture with DEVICELOST probes (Original/DXVK private devices) =="
$existingDeviceFixture=Join-Path $cache 'd3d8-existing-device-fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I $src -I $mhInclude "$root\tests\integration\d3d8-existing-device-fixture.cpp" @mh32 -o $existingDeviceFixture -lgdi32 -luser32 -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Existing D3D8 device fixture compile failed'}
foreach($backend in @((Join-Path $env:windir 'SysWOW64/d3d8.dll'),(Join-Path $packagedDxvk 'd3d8.dll'),(Join-Path $on12Bundle 'd3d8.dll'))){
    & $existingDeviceFixture $backend
    if($LASTEXITCODE -ne 0){throw "Existing-device capture fixture failed: $backend"}
}
$gameProfileTest=Join-Path $cache 'h2_game_profile_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$tests\unit\h2_game_profile_test.cpp" -o $gameProfileTest
if($LASTEXITCODE -ne 0){throw 'Executable profile test compile failed'}
$analysisImage=Join-Path $root '.cache-build\steam-profile-audit\steam-mapped.bin'
if($gameInstallations.Count -and (Test-Path -LiteralPath $analysisImage)){& $gameProfileTest $analysisImage}else{& $gameProfileTest}
if($LASTEXITCODE -ne 0){throw 'Executable profile test failed'}
$discoveryTest=Join-Path $cache 'h2_game_discovery_test.exe'
& $clang32 -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static "$tests\unit\h2_game_discovery_test.cpp" -o $discoveryTest -lbcrypt -ladvapi32
if($LASTEXITCODE -ne 0){throw 'Game discovery test compile failed'}
& $discoveryTest
if($LASTEXITCODE -ne 0){throw 'Game discovery test failed'}
Write-Host "== Portable Meta runtime discovery (private x86/x64 libraries) =="
& "$root\tests\tools\test-meta-runtime.ps1" -ToolchainDirectory $toolchain -CacheDirectory (Join-Path $cache 'meta-runtime-tests')
if(-not $?){throw 'Portable Meta runtime discovery test failed'}
$rendererProfileTest=Join-Path $cache 'h2_renderer_profile_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I $src "$tests\unit\h2_renderer_profile_test.cpp" "$src\render\h2_renderer_backend.cpp" -o $rendererProfileTest -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Renderer profile test compile failed'}
$gogInstall=$gameInstallations | Where-Object Build -eq 'GOG' | Select-Object -First 1
$steamInstall=$gameInstallations | Where-Object Build -eq 'Steam' | Select-Object -First 1
$rendererProfileArguments=@()
if($gogInstall -and $steamInstall){
    $gogDirectory=Split-Path $gogInstall.GameExecutable;$steamDirectory=Split-Path $steamInstall.GameExecutable
    $rendererProfileArguments=@((Join-Path $gogDirectory 'RenderD3D.dll'),(Join-Path $steamDirectory 'RenderD3D.dll'),(Join-Path $gogDirectory 'RenderOpenGL.dll'),(Join-Path $steamDirectory 'RenderOpenGL.dll'))
}
& $rendererProfileTest @rendererProfileArguments
if($LASTEXITCODE -ne 0){throw 'Renderer profile test failed'}
if($gogInstall -and $steamInstall){
    & "$tests/tools/test-h2-game-install.ps1" -SteamGameExe $steamInstall.GameExecutable -LegacyGameExe $gogInstall.GameExecutable -ModulePath (Join-Path $dist 'tools-renderer/h2-game-install.psm1') -BundleDirectory $packagedDxvk
    if(-not $?){throw 'Renderer game discovery test failed'}
}else{Write-Host 'Paired installation fixture skipped: it requires both licensed Steam and legacy executables.'}
foreach($testSource in @('native_camera_math_test','native_camera_body_follow_test','native_body_test','native_rig_math_test','h2_weapon_test','h2_grip_support_test','h2_trigger_finger_test','h2_animation_state_test','h2_drag_state_test','h2_head_skin_policy_test','h2_ui_data_test','h2_action_view_test','native_two_hand_test','native_scope_test','native_head_skin_math_test','native_head_skin_torso_test','native_head_skin_pair_test','native_skin_upload_test','d3d8_timing_test','stereo_pair_test','theater_panel_test','h2_item_motion_test','stereo_projection_test','h2_camera_math_test','h2_camera_return_test','native_hands_math_test','native_hand_geometry_test','native_hands_ipc_test','native_hands_mesh_test','controller_input_tests','h2_wrist_hud_test','h2_connection_test','h2_launch_connection_test','h2_steam_launch_wait_test','h2_game_options_test','h2_audio_ipc_test','h2_renderer_selection_test','h2_gl_skin_palette_test','h2_gl_skin_view_test','h2_coat_rebind_math_test','h2_coat_stream_test','h2_gl_startup_test','native_hands_configure_test','h2_skin_registry_test','h2_weapon_grip_fingers_test','h2_melee_grip_fingers_test','h2_performance_log_test','h2_weapon_geometry_diagnostics_test','h2_body_turn_math_test','h2_body_turn_settings_test','h2_aim_pose_channels_test','h2_pair_equip_guard_test','h2_nightvision_pass_test','h2_weapon_scale_math_test','h2_weapon_scale_ownership_test','h2_torso_diagnostics_test','h2_native_crosshair_test','h2_body_pose_diagnostics_test')) {
    $testExe=Join-Path $cache ($testSource+'.exe')
    & $clang32 -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static "$tests/unit/$testSource.cpp" -o $testExe
    if($LASTEXITCODE -ne 0){ throw "Test compile failed: $testSource" }
    & $testExe
    if($LASTEXITCODE -ne 0){ throw "Test failed: $testSource" }
}
Write-Host "== Native Load menu controller focus (private GOG/Steam code) =="
$loadMenuFocusFixture=Join-Path $cache 'h2_load_menu_focus_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$tests\integration\h2_load_menu_focus_fixture.cpp" -o $loadMenuFocusFixture
if($LASTEXITCODE -ne 0){throw 'Native Load menu focus fixture compile failed'}
$loadMenuFocusArguments=@()
if($gogInstall){
    $legacyResearchImage=Join-Path (Split-Path $gogInstall.GameExecutable) 'hitman2-unpacked.exe'
    if((Test-Path -LiteralPath $legacyResearchImage) -and (Test-Path -LiteralPath $analysisImage)){$loadMenuFocusArguments=@($legacyResearchImage,$analysisImage)}
}
& $loadMenuFocusFixture @loadMenuFocusArguments
if($LASTEXITCODE -ne 0){throw 'Native Load menu controller focus fixture failed'}
Write-Host "== Weapon scaling native callsite fixtures (isolated) =="
$gripCaptureFixture=Join-Path $cache 'h2_native_grip_capture_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -I $src "$tests\integration\h2_native_grip_capture_fixture.cpp" -o $gripCaptureFixture
if($LASTEXITCODE -ne 0){throw 'Native foregrip capture fixture compile failed'}
& $gripCaptureFixture
if($LASTEXITCODE -ne 0){throw 'Native foregrip capture fixture failed'}
$foregripRigFixture=Join-Path $cache 'h2_foregrip_rig_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -DH2_FOREGRIP_RIG_FIXTURE -I $src -I $mhInclude "$tests\integration\h2_foregrip_rig_fixture.cpp" "$src\game\interaction\native_grip.cpp" -o $foregripRigFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Foregrip final rig contact fixture compile failed'}
& $foregripRigFixture
if($LASTEXITCODE -ne 0){throw 'Foregrip final rig contact fixture failed'}
$nativeSupportTest=Join-Path $cache 'h2_native_support_math_test.exe'
& $clang32 -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static "$tests\unit\h2_native_support_math_test.cpp" -o $nativeSupportTest
if($LASTEXITCODE -ne 0){throw 'Native support recovery test compile failed'}
& $nativeSupportTest
if($LASTEXITCODE -ne 0){throw 'Native support recovery test failed'}
$nativeClavicleFixture=Join-Path $cache 'h2_native_clavicle_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src -I $mhInclude "$root\tests\integration\h2_native_clavicle_fixture.cpp" @mh32 -o $nativeClavicleFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Native clavicle source fixture compile failed'}
Test-GameRenderers $nativeClavicleFixture
$glRigOrderFixture=Join-Path $cache 'h2_gl_rig_hook_order_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I $src -I $mhInclude "$root\tests\integration\h2_gl_rig_hook_order_fixture.cpp" "$src\render\gl_capture.cpp" "$src\render\h2_renderer_backend.cpp" @mh32 -o $glRigOrderFixture -lopengl32 -lgdi32 -luser32 -lbcrypt
if($LASTEXITCODE -ne 0){throw 'OpenGL body correction installation fixture compile failed'}
Test-GameRenderers $glRigOrderFixture -OpenGLOnly
$scalePolicyTest=Join-Path $cache 'h2_weapon_scale_policy_test.exe'
& $clang32 -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static "$tests\unit\h2_weapon_scale_policy_test.cpp" -o $scalePolicyTest
if($LASTEXITCODE -ne 0){throw 'Weapon scale policy test compile failed'}
& $scalePolicyTest
if($LASTEXITCODE -ne 0){throw 'Weapon scale policy test failed'}
$familyFixture=Join-Path $cache 'h2_weapon_scale_family_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -I $src -I $mhInclude "$tests\integration\h2_weapon_scale_family_fixture.cpp" -o $familyFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Weapon family scale fixture compile failed'}
& $familyFixture
if($LASTEXITCODE -ne 0){throw 'Weapon family scale fixture failed'}
foreach($fixture in @('scale','muzzle')){
    $source=if($fixture -eq 'scale'){'native_weapon_scale'}else{'native_weapon'}
    $define=if($fixture -eq 'scale'){'-DH2_WEAPON_SCALE_FIXTURE'}else{'-DH2_WEAPON_MUZZLE_FIXTURE'}
    $fixtureSource=if($fixture -eq 'scale'){'h2_weapon_scale_callsite_test'}else{'h2_weapon_muzzle_callsite_test'}
    $fixtureExe=Join-Path $cache ($fixtureSource+'.exe')
    & $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 $define -I $src -I $mhInclude "$src/game/interaction/$source.cpp" "$tests/unit/$fixtureSource.cpp" -o $fixtureExe -lbcrypt
    if($LASTEXITCODE -ne 0){throw "Weapon $fixture callsite test compile failed"}
    & $fixtureExe
    if($LASTEXITCODE -ne 0){throw "Weapon $fixture callsite test failed"}
}
Write-Host "== Local body pose ownership and native call ABI (isolated) =="
$localTest=Join-Path $cache 'h2_local_body_pose_test.exe'
& $clang32 -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static "$tests\unit\h2_local_body_pose_test.cpp" -o $localTest
if($LASTEXITCODE -ne 0){throw 'Local body pose test compile failed'}
& $localTest
if($LASTEXITCODE -ne 0){throw 'Local body pose test failed'}
$localFixture=Join-Path $cache 'h2_local_body_abi_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src -I $mhInclude "$root\tests\integration\h2_local_body_abi_fixture.cpp" @mh32 -o $localFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Local body native ABI fixture compile failed'}
Test-GameRendererPairs $localFixture
Write-Host "== First-person shoulders and backward walking camera (isolated) =="
foreach($bodyTest in @('h2_first_person_shoulders_test','h2_backwalk_camera_test')){
    $bodyTestExe=Join-Path $cache ($bodyTest+'.exe')
    & $clang32 -I "$root/src" -std=c++17 -O2 -Wall -Wextra -Werror -static "$tests/unit/$bodyTest.cpp" -o $bodyTestExe
    if($LASTEXITCODE -ne 0){throw "Body/camera test compile failed: $bodyTest"}
    & $bodyTestExe
    if($LASTEXITCODE -ne 0){throw "Body/camera test failed: $bodyTest"}
}
$shoulderFixture=Join-Path $cache 'h2_first_person_shoulders_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src -I $mhInclude "$root\tests\integration\h2_first_person_shoulders_fixture.cpp" @mh32 -o $shoulderFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'First-person shoulder fixture compile failed'}
Test-GameRendererPairs $shoulderFixture
Write-Host "== Current equipped weapon aim snapshots (isolated) =="
$aimFixture=Join-Path $cache 'h2_weapon_aim_snapshot_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -DH2_WEAPON_AIM_FIXTURE -I $src -I $mhInclude "$src\game\interaction\native_weapon.cpp" "$tests\unit\h2_weapon_aim_snapshot_test.cpp" -o $aimFixture
if($LASTEXITCODE -ne 0){throw 'Weapon aim snapshot fixture compile failed'}
& $aimFixture
if($LASTEXITCODE -ne 0){throw 'Weapon aim snapshot fixture failed'}
$reloadFireFixture=Join-Path $cache 'h2_weapon_independent_reload_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -I $src -I $mhInclude "$tests\integration\h2_weapon_independent_reload_fixture.cpp" -o $reloadFireFixture
if($LASTEXITCODE -ne 0){throw 'Independent reload/fire fixture compile failed'}
& $reloadFireFixture
if($LASTEXITCODE -ne 0){throw 'Independent reload/fire fixture failed'}
$cameraReloadFixture=Join-Path $cache 'h2_camera_independent_reload_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -I $src -I $mhInclude "$tests\integration\h2_camera_independent_reload_fixture.cpp" -o $cameraReloadFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Independent reload camera fixture compile failed'}
& $cameraReloadFixture
if($LASTEXITCODE -ne 0){throw 'Independent reload camera fixture failed'}
$cameraReturnFixture=Join-Path $cache 'h2_camera_return_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -I $src -I $mhInclude "$tests\integration\h2_camera_return_fixture.cpp" -o $cameraReturnFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Nested action camera fixture compile failed'}
& $cameraReturnFixture
if($LASTEXITCODE -ne 0){throw 'Nested action camera fixture failed'}
$opticFireFixture=Join-Path $cache 'h2_optic_fire_message_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -I $src -I $mhInclude "$tests\integration\h2_optic_fire_message_fixture.cpp" -o $opticFireFixture
if($LASTEXITCODE -ne 0){throw 'Optic fire message fixture compile failed'}
& $opticFireFixture
if($LASTEXITCODE -ne 0){throw 'Optic fire message fixture failed'}
$bodyVisibilityFixture=Join-Path $cache 'h2_body_visibility_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -I $src -I $mhInclude "$tests\integration\h2_body_visibility_fixture.cpp" -o $bodyVisibilityFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'World-body visibility fixture compile failed'}
Test-GameRendererPairs $bodyVisibilityFixture
$glViewFixture=Join-Path $cache 'h2_gl_skin_view_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$root\tests\integration\h2_gl_skin_view_fixture.cpp" "$src\render\h2_renderer_backend.cpp" -o $glViewFixture -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Actual GL head view fixture compile failed'}
Test-GameRenderers $glViewFixture -OpenGLOnly
$glHeadFixture=Join-Path $cache 'h2_gl_head_filter_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -msse2 -I $src -I $mhInclude "$root\tests\integration\h2_gl_head_filter_fixture.cpp" -o $glHeadFixture -lopengl32 -lgdi32 -lbcrypt
if($LASTEXITCODE -ne 0){throw 'GL head palette fixture compile failed'}
& $glHeadFixture
if($LASTEXITCODE -ne 0){throw 'GL head palette fixture failed'}
Write-Host "== OpenGL stereo overlays (hidden private context) =="
& "$root\tests\tools\test-gl-fixture.ps1" -ToolchainDirectory $toolchain
if(-not $?){throw 'OpenGL stereo overlay fixture failed'}
foreach($installation in $gameInstallations){
    & "$root\tests\tools\test-gl-projection.ps1" -Renderer (Join-Path (Split-Path $installation.GameExecutable) 'RenderOpenGL.dll') -ToolchainDirectory $toolchain
    if(-not $?){throw "OpenGL native view/projection fixture failed for $($installation.Build)"}
}
foreach($installation in $gameInstallations){
    & "$root\tests\tools\test-gl-native-crosshair.ps1" -Renderer (Join-Path (Split-Path $installation.GameExecutable) 'RenderOpenGL.dll') -ToolchainDirectory $toolchain
    if(-not $?){throw "Native OpenGL crosshair stereo fixture failed for $($installation.Build)"}
}
$dialogTest=Join-Path $cache 'h2_dialog_camera_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src -I $mhInclude "$tests\unit\h2_dialog_camera_test.cpp" -o $dialogTest
if($LASTEXITCODE -ne 0){throw 'Dialog camera ownership test compile failed'}
if(Test-Path -LiteralPath (Join-Path $cache 'h2-code-extended.bin')){& $dialogTest (Join-Path $cache 'h2-code-extended.bin')}else{& $dialogTest}
if($LASTEXITCODE -ne 0){throw 'Dialog camera ownership test failed'}
& "$root\tests\tools\test-performance-summary.ps1"
if(-not $?){throw 'Performance report test failed'}
Write-Host "== Native D3D night vision (Steam/GOG, Original/DXVK/On12 private devices) =="
$nvgProjectionTest=Join-Path $cache 'h2_d3d_nightvision_projection_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -I $src "$root\tests\integration\h2_d3d_nightvision_projection_fixture.cpp" -o $nvgProjectionTest -lgdi32 -luser32 -lbcrypt
if($LASTEXITCODE -ne 0){throw 'D3D night-vision projection fixture compile failed'}
foreach($installation in $gameInstallations){
    foreach($backend in @((Join-Path $env:windir 'SysWOW64/d3d8.dll'),(Join-Path $packagedDxvk 'd3d8.dll'),(Join-Path $on12Bundle 'd3d8.dll'))){
        Write-Host ("  NVG {0}: {1}" -f $installation.Build,$backend)
        & $nvgProjectionTest (Join-Path (Split-Path $installation.GameExecutable) 'RenderD3D.dll') $backend
        if($LASTEXITCODE -ne 0){throw "D3D night-vision projection fixture failed: $($installation.Build), $backend"}
    }
}
& "$root\tests\tools\test-h2-performance-builds.ps1"
if(-not $?){throw 'Performance build separation test failed'}
Write-Host "== Clothing candidate lifecycle fixture (isolated) =="
$skinFixture=Join-Path $cache 'h2_skin_coat_candidate_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -DH2_SKIN_COAT_FIXTURE -I $src -I $mhInclude "$src\game\player\native_skin.cpp" "$root\tests\integration\h2_skin_coat_candidate_fixture.cpp" @mh32 -o $skinFixture -lopengl32 -lgdi32 -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Clothing candidate fixture compile failed'}
& $skinFixture
if($LASTEXITCODE -ne 0){throw 'Clothing candidate fixture failed'}
Write-Host "== Clothing primary-color predicate (hidden private D3D8/DXVK devices) =="
$colorFixture=Join-Path $cache 'h2_skin_color_device_fixture.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -municode -DH2_SKIN_COAT_FIXTURE -I $src -I $mhInclude "$src\game\player\native_skin.cpp" "$root\tests\integration\h2_skin_color_device_fixture.cpp" @mh32 -o $colorFixture -lopengl32 -lgdi32 -lbcrypt
if($LASTEXITCODE -ne 0){throw 'Clothing color device fixture compile failed'}
foreach($backend in @((Join-Path $env:windir 'SysWOW64\d3d8.dll'),(Join-Path $packagedDxvk 'd3d8.dll'),(Join-Path $on12Bundle 'd3d8.dll'))){
    & $colorFixture $backend
    if($LASTEXITCODE -ne 0){throw "Clothing color device fixture failed: $backend"}
}
Write-Host "== Host controls integration test (isolated input) =="
$hostTestExe=Join-Path $cache 'host_controls_test.exe'
& $clang64 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src -I "$root/vendor" -I $metaInclude "$tests\integration\host_controls_test.cpp" "$src\shared\audio\audio_guard_start.cpp" -o $hostTestExe -ld3d11 -ldxgi -luser32 -lgdi32
if($LASTEXITCODE -ne 0){ throw 'Host controls test compile failed' }
& $hostTestExe
if($LASTEXITCODE -ne 0){ throw 'Host controls integration test failed' }
$xrTestExe=Join-Path $cache 'h2_openxr_adapter_test.exe'
& $clang64 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src -I "$root/vendor" -I $metaInclude "$tests\integration\h2_openxr_adapter_test.cpp" "$src\shared\audio\audio_guard_start.cpp" -o $xrTestExe -ld3d11 -ldxgi -luser32 -lgdi32 -luuid
if($LASTEXITCODE -ne 0){throw 'OpenXR adapter test compile failed'}
& $xrTestExe
if($LASTEXITCODE -ne 0){throw 'OpenXR adapter test failed'}
Write-Host "== Optional video recorder (private synthetic frames/audio only) =="
$recordingTest=Join-Path $cache 'h2_recording_mirror_test.exe'
& $clang64 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src -I "$root/vendor" -I $metaInclude "$root\tests\integration\h2_recording_mirror_test.cpp" -o $recordingTest -ld3d11
if($LASTEXITCODE -ne 0){throw 'Recorder mirror IPC test compile failed'}
& $recordingTest
if($LASTEXITCODE -ne 0){throw 'Recorder mirror IPC test failed'}
& python -X utf8 "$root\tests\integration\test_record_audio.py"
if($LASTEXITCODE -ne 0){throw 'Recorder audio route test failed'}
$previousToolchain = $env:VR_TOOLCHAIN
try {
    $env:VR_TOOLCHAIN = $toolchain
    & python -X utf8 "$tests/integration/test_record_vr.py"
    if($LASTEXITCODE -ne 0){throw 'Recorder video and native IPC test failed'}
} finally {
    $env:VR_TOOLCHAIN = $previousToolchain
}
foreach($architecture in @('x86','x64')){
    $compiler=if($architecture -eq 'x86'){$clang32}else{$clang64};$audioTest=Join-Path $cache ('audio_route_test-'+$architecture+'.exe')
    & $compiler -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src "$tests\unit\audio_route_test.cpp" "$src\shared\audio\audio_route.cpp" -o $audioTest -lole32 -luuid -ldsound
    if($LASTEXITCODE -ne 0){throw "Audio route $architecture test compile failed"}; & $audioTest
    if($LASTEXITCODE -ne 0){throw "Audio route $architecture test failed"}
}
$glAdapterTest=Join-Path $cache 'h2_gl_adapter_test.exe'
& $clang32 -std=c++17 -O2 -Wall -Wextra -Werror -static -I $src -I $mhInclude "$root\tests\integration\h2_gl_adapter_test.cpp" @mh32 -o $glAdapterTest -lbcrypt
if($LASTEXITCODE -ne 0){throw 'H2 OpenGL adapter test compile failed'}
& $glAdapterTest
if($LASTEXITCODE -ne 0){throw 'H2 OpenGL adapter test failed'}
& "$dist\LaunchVR.exe" --self-test
if($LASTEXITCODE -ne 0){ throw 'Launcher self-test failed' }
