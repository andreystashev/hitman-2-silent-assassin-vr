#include "shared/gpu_buffer_profile.hpp"
// H2 native stereo camera, engine visibility and D3D8 frame transport.
// Legacy device-matrix steering is retained only as a diagnostic fallback.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include "MinHook.h"
#include "render/d3d8_capture.hpp"
#include "render/h2_on12_capture.hpp"
#include "shared/h2_profile_settings.hpp"
#include "shared/h2_renderer_selection.hpp"
#include "render/h2_wgc_capture.hpp"
#include "game/player/h2_body_render_policy.hpp"
#include "game/ui/h2_main_menu_layout.hpp"
#include "game/player/native_camera.hpp"
#include "game/interaction/native_optic.hpp"
#include "game/player/native_skin.hpp"
#include "game/player/native_visibility.hpp"
#include "game/player/native_coat_fix.hpp"
#include "game/interaction/native_grip.hpp"
#include "game/player/native_camera_math.hpp"
#include "game/player/native_hands.hpp"
#include "game/player/native_rig.hpp"
#include "game/interaction/native_weapon.hpp"
#include "game/interaction/native_reload_audio.hpp"
#include "game/interaction/native_pair_equip.hpp"
#include "game/interaction/native_weapon_scale.hpp"
#include "game/interaction/h2_weapon_scale_policy.hpp"
#include "game/player/h2_native_aim_pose.hpp"
#include "render/h2_nightvision_pass.hpp"
#include "game/ui/native_ui.hpp"
#include "game/ui/native_vr_settings.hpp"
#include "game/interaction/native_world_items.hpp"
#include "game/interaction/native_melee.hpp"
#include "game/interaction/native_inventory.hpp"
#include "game/player/native_hands_mesh.hpp"
#include "shared/stereo_projection.hpp"
#include "shared/stereo_pair.hpp"
#include "shared/frame_copy.hpp"
#include "vr_bridge.hpp"
#include "shared/vr_ipc.hpp"
#include "render/h2_gl_capture.hpp"
#include "render/gl_gpu_capture.hpp"
#include "render/h2_gl_startup.hpp"
#include "shared/h2_performance_log.hpp"
#include "shared/profile.hpp"
#include "shared/h2_version.hpp"
#include "shared/h2_exe_profile.hpp"
#include "render/h2_d3d8_game_device.hpp"
#include "render/h2_d3d8_stereo.hpp"
#include "shared/h2_runtime_settings.hpp"
#include "shared/h2_ini_reader.hpp"
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

namespace {
wchar_t folder[MAX_PATH]{};
FILE* logFile = nullptr;
std::atomic<bool> workerRunning{false};
std::atomic<bool> nativeInstalled{false};
struct Settings {
    unsigned autoStart : 1;
    unsigned stereoMode : 1;
    unsigned captureWithoutHost : 1;
    unsigned fallbackHands : 1;
    unsigned cameraForwardMm, nearPlaneMm, headPositionMm;
    unsigned panelWidthMm, panelDistanceMm;
    float worldUnitsPerMetre;
} settings{1, 1, 0, 0, 1500, 50, 0, 2900, 2200, 100.f};
NativeCamera::Settings cameraSettings;
float weaponModelScale = 1.f;
NativeHands::Settings handsSettings;
NativeWeapon::Settings weaponSettings;
bool experimentalBodySkin = false;
bool experimentalGLHeadSkin = false;
bool showCrosshair = false;
bool openGlRequested = false;
bool disableDesktopVSync = true;
bool on12GPURequested = true;
bool dxvkGPURequested = true;
bool dxvkStereo = false;
bool dxvkRetryCpu = false;
bool dxvkLoading = false;
VRIPC::EyeMetadata dxvkLeft{};
std::vector<std::uint8_t> dxvkLeftPixels;
bool wgcRequested = false;
bool wgcSystem = false;
bool originalSystem = false;
const char* performanceRenderer = "Original";
char gameDigest[65]{};
const char* gameBuild = "Unknown";

void Log(const char* text) {
    if (logFile) {
        std::fprintf(logFile, "[%lu] %s\n", GetTickCount(), text);
        std::fflush(logFile);
    }
}

void LoadSettings() {
    GPUBufferProfile::Configure(folder, "Hitman 2 Silent Assassin",
                                GetPrivateProfileIntW(L"Diagnostics", L"BufferProfiling", 0,
                                                      (std::wstring(folder) + L"vr.ini").c_str()) != 0);
    const std::wstring path = std::wstring(folder) + L"vr.ini";
    const auto loaded = H2RuntimeSettings::Decode(H2IniReader::Profile(path.c_str()));

    // Translate the read-only configuration into existing subsystem settings.
    // Native settings not exposed in vr.ini retain their subsystem defaults.
    const auto& output = loaded.output;
    settings.autoStart = output.autoStart;
    settings.stereoMode = output.stereoMode;
    settings.captureWithoutHost = output.captureWithoutHost;
    settings.fallbackHands = output.fallbackHands;
    settings.cameraForwardMm = output.cameraForwardMm;
    settings.nearPlaneMm = output.nearPlaneMm;
    settings.headPositionMm = output.headPositionMm;
    settings.panelWidthMm = output.panelWidthMm;
    settings.panelDistanceMm = output.panelDistanceMm;
    settings.worldUnitsPerMetre = output.worldUnitsPerMetre;

    const auto& camera = loaded.camera;
    cameraSettings.enabled = camera.enabled;
    cameraSettings.autoFirstPerson = camera.autoFirstPerson;
    cameraSettings.levelHorizon = camera.levelHorizon;
    cameraSettings.headBoneAnchor = camera.headBoneAnchor;
    cameraSettings.stabilizeEyeXZ = camera.stabilizeEyeXZ;
    cameraSettings.stabilizeGait = camera.stabilizeGait;
    cameraSettings.bodyYawFollow = camera.bodyYawFollow;
    cameraSettings.nativeCrosshair = camera.nativeCrosshair;
    cameraSettings.nativeWristHud = camera.nativeWristHud;
    cameraSettings.openGlReplay = camera.openGlReplay;
    cameraSettings.manualTurnDeadzone = camera.manualTurnDeadzone;
    cameraSettings.unitsPerMetre = camera.unitsPerMetre;
    cameraSettings.nearMetres = camera.nearMetres;
    cameraSettings.maxLeanMetres = camera.maxLeanMetres;
    cameraSettings.eyeForwardMetres = camera.eyeForwardMetres;
    cameraSettings.eyeHeightMetres = camera.eyeHeightMetres;
    cameraSettings.renderFovScale = camera.renderFovScale;
    cameraSettings.cullingFovScale = camera.cullingFovScale;

    handsSettings.enabled = loaded.hands.enabled;
    handsSettings.nativeGrip = loaded.hands.nativeGrip;
    handsSettings.unitsPerMetre = loaded.hands.unitsPerMetre;
    handsSettings.maximumReachMetres = loaded.hands.maximumReachMetres;

    weaponSettings.enabled = loaded.weapons.enabled;
    weaponSettings.physicalReload = loaded.weapons.physicalReload;
    weaponSettings.directFire = loaded.weapons.directFire;
    weaponSettings.unitsPerMetre = loaded.weapons.unitsPerMetre;
    weaponModelScale = loaded.weapons.modelScale;

    experimentalBodySkin = loaded.experimentalBodySkin;
    experimentalGLHeadSkin = loaded.experimentalGLHeadSkin;
    showCrosshair = loaded.showCrosshair;
    openGlRequested = loaded.openGlRequested;
    disableDesktopVSync = GetPrivateProfileIntW(L"Renderer", L"DisableVSync", 1, path.c_str()) != 0;
    OpenGLCapture::SetDisableVSync(disableDesktopVSync);
    OpenGLCapture::SetCartridgeStripFilter(NativeVisibility::CartridgeStripIndices);
    OpenGLCapture::SetOpaqueAmmoDraw(NativeVisibility::TakeOpaqueAmmoDraw);
    D3D8Capture::SetDisableVSync(disableDesktopVSync);
    const auto rendererChoice = H2ProfileSettings::ReadValue(path, L"Launcher", L"Renderer", L"Original");
    const auto launchRenderer = H2RendererSelection::Parse(rendererChoice.c_str());
    wgcRequested = launchRenderer == H2RendererSelection::Mode::OriginalWgc;
    on12GPURequested = GetPrivateProfileIntW(L"VR", L"On12GPUTransport", 1, path.c_str()) != 0;
    dxvkGPURequested = GetPrivateProfileIntW(L"VR", L"DXVKGPUTransport", 1, path.c_str()) != 0;
    performanceRenderer = openGlRequested                                     ? "OpenGL"
                          : launchRenderer == H2RendererSelection::Mode::Dxvk ? "DXVK"
                          : launchRenderer == H2RendererSelection::Mode::On12 ? "On12"
                          : wgcRequested                                      ? "OriginalWGC"
                                                                              : "Original";
    VRBridge::SetCPUPublished(D3D8GPU::CpuPublished);
}

// ---- Row-major D3D matrix helpers (v' = v * M, translation in row 4) ----
using Mat4 = float[4][4];

void MatIdentity(Mat4 m) {
    std::memset(m, 0, 16 * sizeof(float));
    m[0][0] = m[1][1] = m[2][2] = m[3][3] = 1.f;
}
void MatMultiply(const Mat4 a, const Mat4 b, Mat4 out) {
    Mat4 result{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            result[r][c] = a[r][0] * b[0][c] + a[r][1] * b[1][c] + a[r][2] * b[2][c] + a[r][3] * b[3][c];
    std::memcpy(out, result, sizeof(Mat4));
}
// ---- D3D fallback steering state (game render thread) ----
struct EyeSnapshot {
    bool tracked = false;
    float orientation[4]{}, position[3]{}, fov[4]{};
    std::uint32_t tick = 0;
    std::uint64_t pair = 0;
};
VRBridge::Tracking activeSample{};                 // latched once for a complete pair
EyeSnapshot frameSnapshot{};                       // filled while transforms are modified
float eyeOffsetCache[2][3]{}, eyeFovCache[2][4]{}; // host-published, per frame
bool lastProjectionPerspective = false;
bool fallbackPairValid = false, fallbackPublished = false;
std::uint64_t fallbackPair = 0;
LONG fallbackReferenceAck = 0;
bool fallbackReferenceValid = false;
NativeCameraMath::Quat fallbackReference;
NativeCameraMath::Vec3 fallbackOrigin;
std::atomic<unsigned> currentEye{0};
std::atomic<std::uint64_t> viewModified{0}, projectionModified{0}, worldModified{0}, sceneFrames{0};
std::atomic<std::uint64_t> panelFrames{0}, incompleteFrames{0};
std::atomic<std::uint64_t> scenePairs{0};
H2Performance::PairCounter scenePairCounter;
std::atomic<LONG> inputContext{VRIPC::kInputMenu};
// True once this frame's engine fed a real (non-identity) VIEW: the camera
// lives there and per-object WORLD deltas must not double-apply it.
bool frameViewReal = false;
std::atomic<unsigned> viewRealFrames{0}, viewRealLogged{0};

bool IsIdentityView(const float* m) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            const float expect = (r == c) ? 1.f : 0.f;
            if (std::fabs(m[r * 4 + c] - expect) > 1e-4f)
                return false;
        }
    return true;
}

bool UsableTangents(const float* fov) {
    for (int i = 0; i < 4; ++i)
        if (!std::isfinite(fov[i]) || fov[i] <= 0.05f || fov[i] > 10.0f)
            return false;
    return true;
}

// Post-multiplies a camera-space delta (eye offset + head pose + dolly) onto
// a world or view matrix the engine feeds the device. Returns false when the
// result would be unsafe or the matrix must pass through untouched.
bool ApplyCameraDelta(float matrix[16], unsigned eye) {
    if (!activeSample.valid || !UsableTangents(eyeFovCache[eye]))
        return false;
    using namespace NativeCameraMath;
    const NativeCameraMath::Quat head{activeSample.orientation[0], activeSample.orientation[1],
                                      activeSample.orientation[2], activeSample.orientation[3]};
    const Vec3 position{activeSample.position[0], activeSample.position[1], activeSample.position[2]};
    const LONG ack = VRBridge::RecenterAck();
    if (!fallbackReferenceValid || fallbackReferenceAck != ack) {
        if (!MakeYawReference(head, fallbackReference))
            return false;
        fallbackOrigin = position;
        fallbackReferenceAck = ack;
        fallbackReferenceValid = true;
    }
    NativeCameraMath::Quat relative;
    Vec3 lean;
    if (!RelativeTrackingPose(head, position, fallbackReference, fallbackOrigin, relative, lean))
        return false;
    const float limit = std::min(settings.headPositionMm, 500u) / 1000.f;
    lean = {std::clamp(lean.x, -limit, limit), 0.f, 0.f};
    CameraPose base;
    base.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    base.position.z = settings.cameraForwardMm * settings.worldUnitsPerMetre / 1000.f;
    CameraPose posed;
    if (!Compose(base, relative, lean,
                 {eyeOffsetCache[eye][0], eyeOffsetCache[eye][1], eyeOffsetCache[eye][2]},
                 settings.worldUnitsPerMetre, posed))
        return false;
    Mat4 rotation;
    MatIdentity(rotation);
    rotation[0][0] = posed.basis.right.x;
    rotation[0][1] = posed.basis.up.x;
    rotation[0][2] = posed.basis.forward.x;
    rotation[1][0] = posed.basis.right.y;
    rotation[1][1] = posed.basis.up.y;
    rotation[1][2] = posed.basis.forward.y;
    rotation[2][0] = posed.basis.right.z;
    rotation[2][1] = posed.basis.up.z;
    rotation[2][2] = posed.basis.forward.z;
    Mat4 view;
    std::memcpy(view, matrix, sizeof(Mat4));
    Mat4 back;
    MatIdentity(back);
    back[3][0] = -posed.position.x;
    back[3][1] = -posed.position.y;
    back[3][2] = -posed.position.z;
    // New camera axes are the old axes rotated by the head; points are
    // re-expressed against the rotated axes: v' = (v - p) * R (row vectors).
    Mat4 step1, stepped;
    MatMultiply(view, back, step1);
    MatMultiply(step1, rotation, stepped);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(stepped[r][c]))
                return false;
    std::memcpy(matrix, stepped, sizeof(Mat4));
    // One snapshot per rendered eye frame: what the host must pair.
    if (!frameSnapshot.tracked) {
        frameSnapshot.tracked = true;
        std::memcpy(frameSnapshot.orientation, activeSample.orientation, sizeof(frameSnapshot.orientation));
        std::memcpy(frameSnapshot.position, activeSample.position, sizeof(frameSnapshot.position));
        std::memcpy(frameSnapshot.fov, eyeFovCache[eye], sizeof(frameSnapshot.fov));
        frameSnapshot.tick = GetTickCount();
        frameSnapshot.pair = fallbackPair;
    }
    return true;
}

bool PrepareFallbackPair() {
    if (fallbackPairValid && activeSample.valid && GetTickCount() - activeSample.tick <= 100)
        return true;
    fallbackPairValid = false;
    currentEye = 0;
    activeSample = VRBridge::HeadPose();
    if (!activeSample.valid)
        return false;
    for (unsigned eye = 0; eye < 2; ++eye) {
        if (!VRBridge::EyeConfig(eye, eyeOffsetCache[eye], eyeFovCache[eye]))
            return false;
        for (float& side : eyeFovCache[eye])
            side *= cameraSettings.renderFovScale;
    }
    fallbackPairValid = true;
    ++fallbackPair;
    return true;
}

bool OnTransform(int kind, float matrix[16], void*) {
    // One-shot diagnostic of what Hitman 2's Glacier feeds the fixed pipeline;
    // in native mode these dumps guide deriving the H2 camera addresses.
    static std::atomic<unsigned> loggedViews{0}, loggedProjections{0}, loggedWorlds{0};
    static std::atomic<unsigned> totalViews{0}, identityViews{0}, totalWorlds{0};
    if (kind == 0) {
        ++totalViews;
        const bool identity = IsIdentityView(matrix);
        if (identity)
            ++identityViews;
        if (!identity)
            frameViewReal = true;
        if (loggedViews.load() < 4) {
            char message[420];
            std::snprintf(message, sizeof(message),
                          "VIEW#%u %s: %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / "
                          "%.3f %.3f %.3f %.3f",
                          totalViews.load(), identity ? "(identity)" : "", matrix[0], matrix[1], matrix[2],
                          matrix[3], matrix[4], matrix[5], matrix[6], matrix[7], matrix[8], matrix[9],
                          matrix[10], matrix[11], matrix[12], matrix[13], matrix[14], matrix[15]);
            Log(message);
            ++loggedViews;
        }
    } else if (kind == 2) {
        ++totalWorlds;
        // Log only rotated matrices: menu/UI quads are axis-aligned and would
        // consume the whole budget before gameplay reveals the real camera.
        bool rotated = false;
        for (int r = 0; r < 3 && !rotated; ++r)
            for (int c = 0; c < 3; ++c)
                if (r != c && std::fabs(matrix[r * 4 + c]) >= 0.01f) {
                    rotated = true;
                    break;
                }
        if (rotated && loggedWorlds.load() < 16) {
            char message[420];
            std::snprintf(message, sizeof(message),
                          "WORLD#%u: %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f "
                          "%.3f %.3f %.3f",
                          totalWorlds.load(), matrix[0], matrix[1], matrix[2], matrix[3], matrix[4],
                          matrix[5], matrix[6], matrix[7], matrix[8], matrix[9], matrix[10], matrix[11],
                          matrix[12], matrix[13], matrix[14], matrix[15]);
            Log(message);
            ++loggedWorlds;
        }
    } else if (loggedProjections.load() < 4) {
        char message[420];
        std::snprintf(
            message, sizeof(message),
            "PROJ: %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f",
            matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5], matrix[6], matrix[7], matrix[8],
            matrix[9], matrix[10], matrix[11], matrix[12], matrix[13], matrix[14], matrix[15]);
        Log(message);
        ++loggedProjections;
    }
    // Native camera owns pose/projection/culling; device matrices pass through.
    if (nativeInstalled || !settings.stereoMode || !VRBridge::Ready() || !PrepareFallbackPair())
        return false;
    const unsigned eye = currentEye.load();
    if (kind == 1) { // projection
        const float* m = matrix;
        lastProjectionPerspective = std::fabs(m[11] - 1.f) < 1e-3f; // _34 == 1
        if (!lastProjectionPerspective || !UsableTangents(eyeFovCache[eye]))
            return false;
        if (!StereoProjection::Replace(matrix, eyeFovCache[eye],
                                       settings.nearPlaneMm * settings.worldUnitsPerMetre / 1000.f))
            return false;
        ++projectionModified;
        return true;
    }
    // view/world: H2 Glacier leaves D3DTS_VIEW identity and bakes the camera
    // into per-object WORLD matrices (verified 2026-10-23). If a real VIEW
    // ever appears, apply the delta there and leave WORLD unchanged.
    // Steering both would double the camera displacement.
    if (kind != 0 && kind != 2)
        return false;
    if (!lastProjectionPerspective || (kind == 0 && IsIdentityView(matrix)))
        return false;
    if (kind == 2 && frameViewReal) {
        if (viewRealLogged.exchange(1) == 0)
            Log("Real VIEW matrices detected: stereo delta applies to VIEW only; WORLD passes through.");
        ++viewRealFrames;
        return false;
    }
    if (!ApplyCameraDelta(matrix, eye))
        return false;
    if (kind == 0)
        ++viewModified;
    else
        ++worldModified;
    return true;
}

bool PublishDxvkCpuEye(unsigned eye, const VRIPC::EyeMetadata& metadata, const std::uint8_t* pixels,
                       std::uint32_t stride, bool opaque) {
    if (eye == 0) {
        dxvkLeft = {};
        std::size_t bytes = 0;
        if (!VRIPC::ImageBytes(metadata.width, metadata.height, metadata.stride, bytes) ||
            !FrameCopy::ValidLayout(metadata.width, metadata.height, stride))
            return false;
        try {
            dxvkLeftPixels.resize(bytes);
        } catch (const std::bad_alloc&) {
            return false;
        }
        if (!FrameCopy::BGRA(dxvkLeftPixels.data(), pixels, metadata.width, metadata.height, stride, opaque))
            return false;
        dxvkLeft = metadata;
        return true;
    }
    const auto left = dxvkLeft;
    dxvkLeft = {};
    // A successful GPU left copy followed by a CPU fallback must restart the
    // pair on the CPU. The compositor keeps its previous complete GPU pair.
    dxvkRetryCpu = true;
    if (!VRBridge::PublishPair(left, dxvkLeftPixels.data(), metadata, pixels, stride, opaque))
        return false;
    dxvkRetryCpu = false;
    return true;
}

// Gameplay frames need both the native view and its asymmetric projection.
bool PublishNativeFrame(const std::uint8_t* bgra, bool opaque, std::uint32_t width, std::uint32_t height,
                        std::uint32_t stride) {
    const auto nativeFrame = NativeCamera::CurrentFrame();
    const auto nativeContext = NativeCamera::InputContext();
    const bool carousel = nativeContext == VRIPC::kInputInventory && NativeInventory::Active();
    const bool firstPersonCut = nativeContext == VRIPC::kInputCinematic && nativeFrame.firstPersonSequence;
    const bool menu = nativeContext != VRIPC::kInputGame && nativeContext != VRIPC::kInputUnknown &&
                      !carousel && !firstPersonCut;
    const auto cameraTick = NativeCamera::GameplayCameraTick();
    const bool gameplay = !menu && cameraTick && GetTickCount() - cameraTick < 250;
    inputContext = carousel         ? VRIPC::kInputInventory
                   : firstPersonCut ? VRIPC::kInputCinematic
                   : gameplay       ? VRIPC::kInputGame
                   : menu           ? nativeContext
                                    : VRIPC::kInputMenu;
    VRBridge::SetInputContext(inputContext.load());
    if (!VRBridge::Ready()) {
        scenePairCounter.Reset();
        dxvkLeft = {};
        dxvkRetryCpu = false;
        return false;
    }
    VRIPC::EyeMetadata metadata{};
    metadata.width = width;
    metadata.height = height;
    metadata.stride = width * 4;
    metadata.tick = GetTickCount();
    if (VRIPC::OpticalContext(nativeContext)) {
        scenePairCounter.Reset();
        dxvkLeft = {};
        dxvkRetryCpu = false;
        metadata.frameId = static_cast<std::uint64_t>(GetTickCount());
        metadata.poseValid = VRIPC::kScopeFrame;
        return VRBridge::Publish(0, metadata, bgra, stride, true);
    }
    if (!menu && nativeFrame.cameraApplied && nativeFrame.projectionApplied && nativeFrame.tracking.valid) {
        metadata.frameId = nativeFrame.pair * 2 + nativeFrame.eye;
        std::memcpy(metadata.headOrientation, nativeFrame.tracking.orientation,
                    sizeof(metadata.headOrientation));
        std::memcpy(metadata.headPosition, nativeFrame.tracking.position, sizeof(metadata.headPosition));
        std::memcpy(metadata.fov, nativeFrame.fov, sizeof(metadata.fov));
        metadata.poseValid = VRIPC::kSceneFrame;
        const bool published = dxvkStereo
                                   ? PublishDxvkCpuEye(nativeFrame.eye, metadata, bgra, stride, opaque)
                                   : VRBridge::Publish(nativeFrame.eye, metadata, bgra, stride, opaque);
        if (!published)
            return false;
        NativeCamera::Published();
        ++sceneFrames;
        if (scenePairCounter.Published(nativeFrame.eye, nativeFrame.pair))
            ++scenePairs;
        return true;
    }
    // A missing scene half during an authored action must never replace a
    // valid stereo scene with the flat fallback. Native menus still use it.
    if (settings.stereoMode && gameplay) {
        ++incompleteFrames;
        return false;
    }
    metadata.frameId = static_cast<std::uint64_t>(GetTickCount());
    metadata.poseValid = VRIPC::kUiFrame;
    scenePairCounter.Reset();
    dxvkLeft = {};
    dxvkRetryCpu = false;
    if (NativeCamera::StockMenuPanel())
        H2MainMenuLayout::Frame(metadata, bgra, stride);
    if (!VRBridge::Publish(0, metadata, bgra, stride, opaque) ||
        !VRBridge::Publish(1, metadata, bgra, stride, opaque))
        return false;
    ++panelFrames;
    return true;
}

bool OnFrame(const std::uint8_t* bgra, bool forceOpaque, std::uint32_t width, std::uint32_t height,
             std::uint32_t stride, std::uint64_t frameId, std::uint32_t tick, void*) {
    static std::atomic<bool> sizeWarned{false};
    if (width > VRIPC::kMaxWidth || height > VRIPC::kMaxHeight) {
        if (!sizeWarned.exchange(true)) {
            char message[160];
            std::snprintf(message, sizeof(message),
                          "Frame %ux%u exceeds the VR transport safety limit %ux%u; frame rejected.", width,
                          height, VRIPC::kMaxWidth, VRIPC::kMaxHeight);
            Log(message);
        }
        return false;
    }
    if (nativeInstalled)
        return PublishNativeFrame(bgra, forceOpaque, width, height, stride);
    if (!VRBridge::Ready())
        return false;
    VRIPC::EyeMetadata metadata{};
    metadata.width = width;
    metadata.height = height;
    metadata.stride = width * 4;
    metadata.tick = tick;
    metadata.frameId = frameId;
    const unsigned eye = currentEye.load();
    if (settings.stereoMode && frameSnapshot.tracked) {
        metadata.frameId = frameSnapshot.pair * 2 + eye;
        metadata.headOrientation[0] = frameSnapshot.orientation[0];
        metadata.headOrientation[1] = frameSnapshot.orientation[1];
        metadata.headOrientation[2] = frameSnapshot.orientation[2];
        metadata.headOrientation[3] = frameSnapshot.orientation[3];
        metadata.headPosition[0] = frameSnapshot.position[0];
        metadata.headPosition[1] = frameSnapshot.position[1];
        metadata.headPosition[2] = frameSnapshot.position[2];
        metadata.fov[0] = frameSnapshot.fov[0];
        metadata.fov[1] = frameSnapshot.fov[1];
        metadata.fov[2] = frameSnapshot.fov[2];
        metadata.fov[3] = frameSnapshot.fov[3];
        metadata.poseValid = VRIPC::kSceneFrame;
        fallbackPublished = VRBridge::Publish(eye, metadata, bgra, stride, forceOpaque);
        if (fallbackPublished) {
            ++sceneFrames;
            if (scenePairCounter.Published(eye, frameSnapshot.pair))
                ++scenePairs;
        }
        return fallbackPublished;
    }
    metadata.poseValid = VRIPC::kUiFrame; // flat headset panel fallback
    return VRBridge::Publish(0, metadata, bgra, stride, forceOpaque);
}

bool PublishOriginalPair(const VRIPC::EyeMetadata& left, const VRIPC::EyeMetadata& right,
                         const std::uint8_t* leftPixels, const std::uint8_t* rightPixels,
                         std::uint32_t stride) {
    return VRBridge::PublishPair(left, leftPixels, right, rightPixels, stride, true, true, stride);
}

// Called after native hand overlays and before ordinary D3D8 readback.
bool OnTransportFrame(IDirect3DDevice8* device, D3D8Timing::Sample& timing, void*) {
    const LONG context = NativeCamera::InputContext();
    if (dxvkStereo && context == VRIPC::kInputSuspended) {
        // DXVK readback synchronizes its render queue. During scene loading,
        // leave Present and resource uploads to the game and retain the last panel.
        inputContext = context;
        VRBridge::SetInputContext(context);
        dxvkLeft = {};
        dxvkRetryCpu = false;
        scenePairCounter.Reset();
        if (!dxvkLoading) {
            dxvkLoading = true;
            Log("DXVK: capture paused for native scene loading.");
        }
        return true;
    }
    if (dxvkLoading) {
        dxvkLoading = false;
        Log("DXVK: capture resumed after native scene loading.");
    }
    if (!VRBridge::Ready())
        return true; // No consumer can accept a CPU readback yet.
    const auto frame = NativeCamera::CurrentFrame();
    const bool firstPersonCut = context == VRIPC::kInputCinematic && frame.firstPersonSequence;
    const bool carousel = context == VRIPC::kInputInventory && NativeInventory::Active();
    const bool menu =
        context != VRIPC::kInputGame && context != VRIPC::kInputUnknown && !carousel && !firstPersonCut;
    const auto cameraTick = NativeCamera::GameplayCameraTick();
    const bool recentCamera = cameraTick && GetTickCount() - cameraTick < 250;
    const bool scene = nativeInstalled && settings.stereoMode && !menu && recentCamera &&
                       frame.cameraApplied && frame.projectionApplied && frame.tracking.valid;
    if (!scene) {
        if (wgcSystem)
            H2Wgc::Idle();
        if (!nativeInstalled)
            return false;
        const bool pendingScene =
            settings.stereoMode && !menu && (context != VRIPC::kInputUnknown || recentCamera);
        if (pendingScene) {
            // During an incomplete native camera transition, the previous
            // complete headset image is still preferable to a CPU readback
            // of a partially rendered scene or a transient flat frame.
            inputContext = carousel         ? VRIPC::kInputInventory
                           : firstPersonCut ? VRIPC::kInputCinematic
                                            : VRIPC::kInputGame;
            VRBridge::SetInputContext(inputContext.load());
            scenePairCounter.Reset();
            dxvkLeft = {};
            dxvkRetryCpu = false;
            ++incompleteFrames;
            return true;
        }
        VRIPC::EyeMetadata panel{};
        panel.tick = GetTickCount();
        panel.frameId = GetTickCount64();
        panel.poseValid = VRIPC::OpticalContext(context)   ? VRIPC::kScopeFrame
                          : NativeCamera::StockMenuPanel() ? VRIPC::kGpuStockMenuFrame
                                                           : VRIPC::kUiFrame;
        const auto result = D3D8GPU::Try(reinterpret_cast<IUnknown*>(device), 0, panel);
        if (result == D3D8GPU::Result::Fallback)
            return false;
        inputContext = carousel                ? VRIPC::kInputInventory
                       : firstPersonCut        ? VRIPC::kInputCinematic
                       : !menu && recentCamera ? VRIPC::kInputGame
                       : menu                  ? context
                                               : VRIPC::kInputMenu;
        VRBridge::SetInputContext(inputContext.load());
        scenePairCounter.Reset();
        dxvkLeft = {};
        dxvkRetryCpu = false;
        if (result == D3D8GPU::Result::Published && panel.poseValid != VRIPC::kScopeFrame)
            ++panelFrames;
        return true;
    }
    if (dxvkStereo) {
        if (frame.eye == 0)
            dxvkLeft = {};
        if (dxvkRetryCpu || (frame.eye == 1 && dxvkLeft.frameId == frame.pair * 2))
            return false;
    }
    inputContext = carousel         ? VRIPC::kInputInventory
                   : firstPersonCut ? VRIPC::kInputCinematic
                                    : VRIPC::kInputGame;
    VRBridge::SetInputContext(inputContext.load());
    VRIPC::EyeMetadata metadata{};
    metadata.tick = GetTickCount();
    metadata.frameId = frame.pair * 2 + frame.eye;
    metadata.poseValid = VRIPC::kSceneFrame;
    std::memcpy(metadata.headOrientation, frame.tracking.orientation, sizeof(metadata.headOrientation));
    std::memcpy(metadata.headPosition, frame.tracking.position, sizeof(metadata.headPosition));
    std::memcpy(metadata.fov, frame.fov, sizeof(metadata.fov));
    bool published = false, readback = originalSystem;
    if (wgcSystem) {
        const auto result = H2Wgc::Capture(device, frame.eye, metadata);
        readback = result == H2Wgc::CaptureResult::Cpu;
        published = result == H2Wgc::CaptureResult::Gpu;
    } else if (!readback) {
        const auto result = D3D8GPU::Try(reinterpret_cast<IUnknown*>(device), frame.eye, metadata);
        if (result == D3D8GPU::Result::Fallback)
            return false;
        published = result == D3D8GPU::Result::Published;
    }
    if (readback) {
        const auto& cycle = H2D3D8Stereo::cycle;
        const auto pass = frame.eye == 0 ? H2D3D8Stereo::Pass::Left : H2D3D8Stereo::Pass::Right;
        if (cycle.device != device || cycle.pass != pass || cycle.presents != frame.eye)
            return false;
        const auto result =
            D3D8Capture::ReadStereoEye(device, frame.eye, metadata, timing, PublishOriginalPair);
        if (result == D3D8Capture::PairReadback::Unavailable)
            return false;
        if (result == D3D8Capture::PairReadback::Published) {
            NativeCamera::Published();
            scenePairCounter.Reset();
            sceneFrames += 2;
            ++scenePairs;
        }
        return true;
    }
    if (published) {
        NativeCamera::Published();
        ++sceneFrames;
        if (scenePairCounter.Published(frame.eye, frame.pair))
            ++scenePairs;
    }
    return true;
}

void ResetGpuCapture() {
    NativeVRSettings::ResetRenderResources();
    NativeCoatFix::ResetDevice();
    NativeCamera::DropWeaponOverlayDevice();
    D3D8GPU::Reset();
    if (wgcSystem)
        H2Wgc::Reset();
}

// Optional procedural debugging only; native arm geometry is rendered by H2.
void OnPresentDevice(IDirect3DDevice8* device, void*) {
    NativeVisibility::InstallCartridgeDraw(device);
    NativeCoatFix::RestoreGripDepth(device);
    NativeCoatFix::FinishGripDepth();
    if (!VRBridge::Ready() || !settings.stereoMode)
        return;
    const auto frame = NativeCamera::CurrentFrame();
    NativeCamera::DrawWeaponOverlay(device, frame);
    if (!handsSettings.enabled || !settings.fallbackHands || NativeCamera::MenuActive())
        return;
    if (!frame.cameraApplied || !frame.projectionApplied || !frame.tracking.valid)
        return;
    NativeHandsMesh::Draw(device, frame.eyePose, frame.projection, settings.worldUnitsPerMetre, false, 5.f,
                          settings.fallbackHands != 0, showCrosshair, 5.f);
}

void OnFrameBoundary(void*) {
    if (nativeInstalled) {
        NativeCamera::Boundary();
        return;
    }
    // The finished frame belonged to `currentEye`; alternate for the next one
    // and pick up the freshest host tracking sample for it.
    frameSnapshot = EyeSnapshot{};
    frameViewReal = false;
    lastProjectionPerspective = false;
    if (fallbackPublished && currentEye.load() == 0)
        currentEye = 1;
    else {
        currentEye = 0;
        fallbackPairValid = false;
    }
    fallbackPublished = false;
    if (!VRBridge::Ready()) {
        fallbackReferenceValid = false;
        fallbackPairValid = false;
    }
}

const char* PhaseName(bool installed, bool ready, bool running) {
    if (!installed)
        return "capture_failed";
    if (ready)
        return "submitting";
    if (running)
        return "host_starting";
    return "waiting_for_f9";
}

H2Performance::Snapshot PerformanceSnapshot(const D3D8Capture::Stats& capture, const OpenGLCapture::Stats& gl,
                                            const VRBridge::Stats& vr, bool focused, unsigned optic,
                                            bool nightvision) {
    using namespace H2Performance;
    Snapshot result;
    result.tickMs = GetTickCount64();
    result.context = inputContext.load();
    result.openGl = openGlRequested;
    result.focused = focused;
    result.ready = vr.ready;
    result.width = capture.width;
    result.height = capture.height;
    const auto gpu = D3D8GPU::Snapshot();
    if (!openGlRequested && gpu.width) {
        result.width = gpu.width;
        result.height = gpu.height;
    }
    result.optic = optic;
    result.nightvision = nightvision;
    result.counts[Presents] = capture.presents;
    // The sequence increments twice for each committed published eye, including
    // the two copies of mono panels. Host submissions are a separate counter.
    result.counts[CapturedEyes] = std::uint64_t(vr.leftSequence) / 2 + std::uint64_t(vr.rightSequence) / 2 +
                                  D3D8GPU::Snapshot().copies + 2 * GLGPUCapture::Snapshot().pairs;
    result.counts[SceneEyes] = openGlRequested ? gl.pairs * 2 : sceneFrames.load();
    result.counts[StereoPairs] = openGlRequested ? gl.pairs : scenePairs.load();
    result.counts[Panels] = openGlRequested ? gl.panels : panelFrames.load();
    result.counts[HostSubmits] = static_cast<std::uint32_t>(vr.submitted);
    result.counts[Draws] = gl.originalDraws;
    result.counts[Replayed] = gl.replayed;
    result.counts[Failures] = capture.failures;
    result.counts[Rejected] = openGlRequested ? gl.rejected : capture.callbackDrops;
    const NativePerf::Sample glTimings[] = {gl.originalDrawTime,   gl.replayTime,   gl.readbackTime,
                                            gl.pixelTransformTime, gl.callbackTime, gl.captureTime,
                                            gl.presentTime,        gl.gameTime,     gl.frameInterval};
    for (unsigned i = 0; i < 9; ++i) {
        const auto& value = glTimings[i];
        result.timings[i] = {value.count, value.totalUs, value.maximumUs, value.lastUs, value.slow};
    }
    const D3D8Timing::Counter d3dTimings[] = {capture.timings.copyRects, capture.timings.lockRect,
                                              capture.timings.publish, capture.timings.present,
                                              capture.timings.presentInterval};
    for (unsigned i = 0; i < 5; ++i) {
        const auto& value = d3dTimings[i];
        result.timings[D3dCopy + i] = {value.calls, value.microseconds, 0, 0, 0};
    }
    return result;
}
void PrintDesktopVSync(FILE* file, const D3D8Capture::Stats& capture, const OpenGLCapture::Stats& gl) {
    std::fprintf(
        file,
        "{\"disableRequested\":%s,\"openGl\":{\"available\":%s,\"intervalBefore\":%d,\"intervalAfter\":%d,"
        "\"changes\":%llu,\"failures\":%llu},\"wineD3D\":{\"hookInstalled\":%s,\"requestedInterval\":%u,"
        "\"effectiveInterval\":%u,"
        "\"presents\":%llu,\"overrides\":%llu}}",
        disableDesktopVSync ? "true" : "false", gl.swapControlAvailable ? "true" : "false",
        gl.swapIntervalBefore, gl.swapIntervalAfter, static_cast<unsigned long long>(gl.swapIntervalChanges),
        static_cast<unsigned long long>(gl.swapIntervalFailures),
        capture.vsyncHookInstalled ? "true" : "false", capture.lastRequestedInterval,
        capture.lastEffectiveInterval, static_cast<unsigned long long>(capture.winePresents),
        static_cast<unsigned long long>(capture.vsyncOverrides));
}
void PrintPerformance(FILE* file, const H2Performance::Snapshot& now, const H2Performance::Window& window,
                      bool nightvisionObserved, const NativeCamera::Stats& camera,
                      const OpenGLCapture::Stats& gl, const D3D8Capture::Stats& capture) {
    using namespace H2Performance;
    static const auto sessionTick = GetTickCount64();
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    std::fprintf(file, "{\"gameBuild\":\"%s\",\"gameExeSha256\":\"%s\",\"performanceRevision\":1,", gameBuild,
                 gameDigest);
    std::fprintf(
        file,
        "\"schema\":1,\"version\":\"" HITMAN2_VR_VERSION "-hitman2-vr\",\"session\":\"%lu-%llu\",\"pid\":%lu,"
        "\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\",\"tickMs\":%llu,\"renderer\":\"%s\",\"context\":%ld,"
        "\"focused\":%s,\"ready\":%s,\"baseline\":%s,\"transition\":%s,\"counterReset\":%s,\"dtMs\":%llu,"
        "\"width\":%u,\"height\":%u,\"optic\":%u,\"nightvision\":%s,\"nightvisionObserved\":%s,\"totals\":{",
        GetCurrentProcessId(), static_cast<unsigned long long>(sessionTick), GetCurrentProcessId(), utc.wYear,
        utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds,
        static_cast<unsigned long long>(now.tickMs), performanceRenderer, now.context,
        now.focused ? "true" : "false", now.ready ? "true" : "false", window.baseline ? "true" : "false",
        window.transition ? "true" : "false", window.counterReset ? "true" : "false",
        static_cast<unsigned long long>(window.dtMs), now.width, now.height, now.optic,
        now.nightvision ? "true" : "false", nightvisionObserved ? "true" : "false");
    for (unsigned i = 0; i < CountSize; ++i)
        std::fprintf(file, "%s\"%s\":%llu", i ? "," : "", CountName(i),
                     static_cast<unsigned long long>(now.counts[i]));
    std::fputs("},\"delta\":{", file);
    for (unsigned i = 0; i < CountSize; ++i)
        std::fprintf(file, "%s\"%s\":%llu", i ? "," : "", CountName(i),
                     static_cast<unsigned long long>(window.counts[i]));
    std::fprintf(
        file,
        "},\"rates\":{\"gamePresentHz\":%.3f,\"stereoPairHz\":%.3f,\"hostSubmitHz\":%.3f},\"timings\":{",
        Rate(window.counts[Presents], window.dtMs), Rate(window.counts[StereoPairs], window.dtMs),
        Rate(window.counts[HostSubmits], window.dtMs));
    for (unsigned i = 0; i < TimingSize; ++i) {
        const auto& value = window.timings[i];
        const auto& lifetime = now.timings[i];
        std::fprintf(file,
                     "%s\"%s\":{\"calls\":%llu,\"totalUs\":%llu,\"meanMs\":%.5f,\"msPerPresent\":%.5f,"
                     "\"maxLifetimeMs\":%.3f,\"maxAvailable\":%s,\"slowCalls\":%llu,\"lifetimeCalls\":%llu,"
                     "\"lifetimeTotalUs\":%llu}",
                     i ? "," : "", TimingName(i), static_cast<unsigned long long>(value.calls),
                     static_cast<unsigned long long>(value.totalUs), MeanMs(value),
                     MsPerPresent(value, window.counts[Presents]), double(lifetime.maxLifetimeUs) / 1000.,
                     i < D3dCopy ? "true" : "false", static_cast<unsigned long long>(value.slow),
                     static_cast<unsigned long long>(lifetime.calls),
                     static_cast<unsigned long long>(lifetime.totalUs));
    }
    std::fprintf(
        file,
        "},\"timingKind\":\"cpu-wall-inclusive\",\"config\":{\"headPositionMm\":%u,\"nearPlaneMm\":%u,"
        "\"renderFovPercent\":%.2f,\"worldUnitsPerMetre\":%.3f,\"panelWidthMm\":%u}",
        settings.headPositionMm, settings.nearPlaneMm, cameraSettings.renderFovScale * 100.,
        settings.worldUnitsPerMetre, settings.panelWidthMm);
    std::fputs(",\"desktopVSync\":", file);
    PrintDesktopVSync(file, capture, gl);
    std::fprintf(file,
                 ",\"panel\":{\"pixelHash\":\"%016llx\",\"pixelChanges\":%llu,\"readBuffer\":%u},"
                 "\"dialog\":{\"installed\":%s,\"active\":%s,\"lifecycleOwned\":%s,\"updates\":%llu,"
                 "\"activeUpdates\":%llu,"
                 "\"routine\":\"0x%08lx\",\"owner\":\"0x%08lx\",\"scene\":\"0x%08lx\",\"tick\":%u,"
                 "\"enabled\":%u,\"speaking\":%u}}",
                 static_cast<unsigned long long>(gl.panelPixelHash),
                 static_cast<unsigned long long>(gl.panelPixelChanges), gl.panelReadBuffer,
                 camera.dialogCameraInstalled ? "true" : "false",
                 camera.dialogCameraActive ? "true" : "false",
                 camera.dialogCameraLifecycleOwned ? "true" : "false",
                 static_cast<unsigned long long>(camera.dialogCameraUpdates),
                 static_cast<unsigned long long>(camera.dialogCameraActiveUpdates),
                 static_cast<unsigned long>(camera.dialogCameraRoutine),
                 static_cast<unsigned long>(camera.dialogCameraOwner),
                 static_cast<unsigned long>(camera.dialogCameraScene), camera.dialogCameraTick,
                 camera.dialogCameraEnabled, camera.dialogCameraSpeaking);
}

void WriteStatus(bool installed) {
    GPUBufferProfile::Tick();
    wchar_t path[MAX_PATH], temporary[MAX_PATH];
    swprintf(path, MAX_PATH, L"%lsHitman2VR-status.json", folder);
    swprintf(temporary, MAX_PATH, L"%lsHitman2VR-status.tmp", folder);
    FILE* f = _wfopen(temporary, L"w");
    if (!f)
        return;
    const auto vr = VRBridge::Snapshot();
    const auto on12 = D3D8GPU::Snapshot();
    const auto glGpu = GLGPUCapture::Snapshot();
    const auto wgc = H2Wgc::ProducerSnapshot();
    auto capture = D3D8Capture::Snapshot();
    const auto gl = H2GLCapture::Snapshot();
    if (on12.width) {
        capture.width = on12.width;
        capture.height = on12.height;
    }
    if (openGlRequested) {
        capture.installed = gl.installed;
        capture.enabled = gl.enabled;
        capture.presents = gl.presents;
        capture.captured = gl.pairs * 2 + gl.panels;
        capture.failures = gl.failures;
        capture.width = gl.width;
        capture.height = gl.height;
    }
    // Sample deltas make the status useful when the user moves from a menu to
    // a demanding scene. Snapshot already publishes a coherent whole frame.
    static D3D8Timing::Sample previousTimings;
    const auto recentTimings = D3D8Timing::Since(capture.timings, previousTimings);
    previousTimings = capture.timings;
    const auto native = NativeCamera::Snapshot();
    const auto hands = NativeHands::Snapshot();
    const auto handMesh = NativeHandsMesh::Snapshot();
    const auto rig = NativeRig::Snapshot();
    const auto weapon = NativeWeapon::Snapshot();
    const auto grip = NativeGrip::Snapshot();
    const auto ui = NativeUI::Snapshot();
    const auto optic = NativeOptic::Snapshot();
    const auto skin = NativeSkin::Snapshot();
    const auto bodyVisibility = NativeVisibility::Snapshot();
    const auto coat = NativeCoatFix::Snapshot();
    const auto aimBody = H2NativeAimPose::Snapshot();
    const auto pairEquip = NativePairEquip::Snapshot();
    const auto nightvision = H2NightvisionPass::Snapshot();
    const auto weaponScale = NativeWeaponScale::Snapshot();
    const auto melee = NativeMelee::Snapshot();
    DWORD activePid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &activePid);
    static H2Performance::Sampler performanceSampler;
    static std::uint64_t previousNightvisionCalls = 0;
    const bool nightvisionActive = nightvision.activeCalls > previousNightvisionCalls;
    previousNightvisionCalls = nightvision.activeCalls;
    const auto performance = PerformanceSnapshot(capture, gl, vr, activePid == GetCurrentProcessId(),
                                                 static_cast<unsigned>(optic.mode), nightvisionActive);
    const auto performanceWindow = performanceSampler.Take(performance);
    // A single small append per existing status tick, on the worker thread.
    // Rendering never opens files or waits for this diagnostic log.
    const std::wstring performancePath = std::wstring(folder) + L"Hitman2VR-performance.jsonl";
    if (FILE* sample = _wfopen(performancePath.c_str(), L"ab")) {
        PrintPerformance(sample, performance, performanceWindow, nightvision.installed, native, gl, capture);
        std::fputc('\n', sample);
        std::fclose(sample);
    }
    std::fprintf(f, "{\"gameBuild\":\"%s\",\"gameExeSha256\":\"%s\",\"performanceRevision\":1,", gameBuild,
                 gameDigest);
    std::fprintf(f,
                 "\"d3d8Stereo\":{\"installed\":%s,\"attempted\":%llu,\"completed\":%llu,\"suppressed\":%llu,"
                 "\"dropped\":%llu},",
                 H2D3D8Stereo::original ? "true" : "false",
                 static_cast<unsigned long long>(H2D3D8Stereo::attempted.load()),
                 static_cast<unsigned long long>(H2D3D8Stereo::completed.load()),
                 static_cast<unsigned long long>(H2D3D8Stereo::suppressed.load()),
                 static_cast<unsigned long long>(H2D3D8Stereo::dropped.load()));
    std::fprintf(f, "\"openGLGpu\":{\"pairs\":%llu,\"busy\":%llu,\"failures\":%llu,\"reason\":\"%s\"},",
                 static_cast<unsigned long long>(glGpu.pairs), static_cast<unsigned long long>(glGpu.busy),
                 static_cast<unsigned long long>(glGpu.failures), glGpu.reason);
    std::fprintf(f,
                 "\"on12\":{\"enabled\":%s,\"deviceVerified\":%s,\"dxvkDeviceVerified\":%s,\"gpuCopies\":%"
                 "llu,\"gpuNormalizationCopies\":%llu,\"busy\":%llu,\"failures\":%llu,"
                 "\"presentationInterval\":%u,\"reason\":\"%s\"},",
                 on12.enabled ? "true" : "false", on12.deviceOn12 ? "true" : "false",
                 on12.deviceDxvk ? "true" : "false", static_cast<unsigned long long>(on12.copies),
                 static_cast<unsigned long long>(on12.normalizedCopies),
                 static_cast<unsigned long long>(on12.busy), static_cast<unsigned long long>(on12.failures),
                 on12.presentationInterval, on12.reason);
    std::fprintf(f,
                 "\"wgc\":{\"requested\":%s,\"systemD3D8\":%s,\"active\":%s,\"packed\":%s,\"submittedPairs\":"
                 "%llu,\"fallbacks\":%llu,\"failures\":%llu,\"lastFault\":%u,\"lastResult\":%ld},",
                 wgcRequested ? "true" : "false", wgcSystem ? "true" : "false", wgc.active ? "true" : "false",
                 wgc.packed ? "true" : "false", static_cast<unsigned long long>(wgc.submitted),
                 static_cast<unsigned long long>(wgc.fallbacks), static_cast<unsigned long long>(wgc.failed),
                 static_cast<unsigned>(wgc.fault), static_cast<long>(wgc.result));
    std::fprintf(
        f,
        "\"version\":\"" HITMAN2_VR_VERSION
        "-hitman2-vr\",\"phase\":\"%s\",\"pid\":%lu,\"updatedTick\":%lu,\"gameFocused\":%s,"
        "\"hookInstalled\":%s,\"nativeCameraInstalled\":%s,\"captureEnabled\":%s,\"vrRequested\":%s,"
        "\"hostRunning\":%s,\"vrReady\":%s,\"vrError\":%ld,"
        "\"framesSubmitted\":%ld,\"hmdVisible\":%ld,\"hmdPresent\":%ld,"
        "\"stereoMode\":%s,\"currentEye\":%u,\"trackingValid\":%s,\"inputContext\":%ld,"
        "\"sceneFrames\":%llu,\"panelFrames\":%llu,\"viewModified\":%llu,\"worldModified\":%llu,"
        "\"projectionModified\":%llu,\"viewRealFrames\":%llu,"
        "\"presents\":%llu,\"captured\":%llu,\"callbackDrops\":%llu,\"captureFailures\":%llu,"
        "\"sourceWidth\":%u,\"sourceHeight\":%u,\"sourceFormat\":%d,"
        "\"lastCaptureResult\":%d,\"lastPresentResult\":%d,\"installResult\":%d,"
        "\"cameraForwardMm\":%u,\"panelWidthMm\":%u,\"panelDistanceMm\":%u,\"autoStart\":%u,"
        "\"captureWithoutHost\":%u,",
        PhaseName(installed, vr.ready, vr.running), GetCurrentProcessId(), GetTickCount(),
        activePid == GetCurrentProcessId() ? "true" : "false", installed ? "true" : "false",
        native.installed ? "true" : "false", capture.enabled ? "true" : "false",
        vr.requested ? "true" : "false", vr.running ? "true" : "false", vr.ready ? "true" : "false", vr.error,
        vr.submitted, vr.visible, vr.hmdPresent, settings.stereoMode ? "true" : "false", currentEye.load(),
        VRBridge::HeadPose().valid ? "true" : "false", inputContext.load(),
        static_cast<unsigned long long>(openGlRequested ? gl.pairs * 2 : sceneFrames.load()),
        static_cast<unsigned long long>(openGlRequested ? gl.panels : panelFrames.load()),
        static_cast<unsigned long long>(viewModified.load()),
        static_cast<unsigned long long>(worldModified.load()),
        static_cast<unsigned long long>(projectionModified.load()),
        static_cast<unsigned long long>(viewRealFrames.load()),
        static_cast<unsigned long long>(capture.presents), static_cast<unsigned long long>(capture.captured),
        static_cast<unsigned long long>(capture.callbackDrops),
        static_cast<unsigned long long>(capture.failures), capture.width, capture.height, capture.formatCode,
        capture.lastCaptureResult, capture.lastPresentResult, capture.installResult, settings.cameraForwardMm,
        settings.panelWidthMm, settings.panelDistanceMm, settings.autoStart, settings.captureWithoutHost);
    std::fputs("\"desktopVSync\":", f);
    PrintDesktopVSync(f, capture, gl);
    std::fputc(',', f);
    std::fprintf(f,
                 "\"captureTiming\":{\"copyRectsMeanMs\":%.3f,\"lockRectMeanMs\":%.3f,\"publishMeanMs\":%.3f,"
                 "\"nativePresentMeanMs\":%.3f,\"presentIntervalMeanMs\":%.3f,\"presentHz\":%.2f,"
                 "\"copyRectsSamples\":%llu,\"lockRectSamples\":%llu,\"publishSamples\":%llu,"
                 "\"nativePresentSamples\":%llu,\"presentIntervalSamples\":%llu,"
                 "\"copyRectsFailures\":%llu,\"lockRectFailures\":%llu,\"publishRejected\":%llu,"
                 "\"nativePresentFailures\":%llu},",
                 D3D8Timing::MeanMs(recentTimings.copyRects), D3D8Timing::MeanMs(recentTimings.lockRect),
                 D3D8Timing::MeanMs(recentTimings.publish), D3D8Timing::MeanMs(recentTimings.present),
                 D3D8Timing::MeanMs(recentTimings.presentInterval),
                 D3D8Timing::RateHz(recentTimings.presentInterval),
                 static_cast<unsigned long long>(recentTimings.copyRects.calls),
                 static_cast<unsigned long long>(recentTimings.lockRect.calls),
                 static_cast<unsigned long long>(recentTimings.publish.calls),
                 static_cast<unsigned long long>(recentTimings.present.calls),
                 static_cast<unsigned long long>(recentTimings.presentInterval.calls),
                 static_cast<unsigned long long>(capture.timings.copyRects.failures),
                 static_cast<unsigned long long>(capture.timings.lockRect.failures),
                 static_cast<unsigned long long>(capture.timings.publish.failures),
                 static_cast<unsigned long long>(capture.timings.present.failures));
    std::fprintf(
        f,
        "\"renderPath\":\"%s\",\"nativeCameraCalls\":%llu,\"nativeCameraApplied\":%llu,"
        "\"nativeProjectionApplied\":%llu,\"clipUpdates\":%llu,\"firstPersonRequests\":%llu,"
        "\"nativeRejected\":%llu,"
        "\"playerMode\":%u,\"cameraSource\":\"0x%08lx\",\"sourceVtable\":\"0x%08lx\",\"renderCamera\":\"0x%"
        "08lx\","
        "\"player\":\"0x%08lx\",\"constantUploads\":%llu,\"cpuProjects\":%llu,\"cpuUnprojects\":%llu,"
        "\"hudLayouts\":%llu,\"hudWidgets\":%llu,"
        "\"handsEnabled\":%s,\"handsInstalled\":%s,\"handsConnected\":%s,\"handsHostAlive\":%s,"
        "\"handsFresh\":[%s,%s],\"handsApplied\":[%llu,%llu],"
        "\"handMeshFrames\":%llu,\"handMeshHands\":%llu,\"handMeshFallbackHands\":%llu,"
        "\"handMeshFailures\":%llu,\"handMeshNoDepth\":%llu",
        native.installed ? (openGlRequested ? "native_h2_opengl" : "native_h2") : "d3d_fallback",
        static_cast<unsigned long long>(native.calls), static_cast<unsigned long long>(native.applied),
        static_cast<unsigned long long>(native.projections),
        static_cast<unsigned long long>(native.clipUpdates),
        static_cast<unsigned long long>(native.firstPersonRequests),
        static_cast<unsigned long long>(native.rejected), native.playerMode,
        static_cast<unsigned long>(native.source), static_cast<unsigned long>(native.sourceVtable),
        static_cast<unsigned long>(native.renderCamera), static_cast<unsigned long>(native.player),
        static_cast<unsigned long long>(capture.constantUploads),
        static_cast<unsigned long long>(native.cpuProjects),
        static_cast<unsigned long long>(native.cpuUnprojects),
        static_cast<unsigned long long>(native.hudLayouts),
        static_cast<unsigned long long>(native.hudWidgets), handsSettings.enabled ? "true" : "false",
        hands.installed ? "true" : "false", hands.connected ? "true" : "false",
        hands.hostAlive ? "true" : "false", hands.fresh[0] ? "true" : "false",
        hands.fresh[1] ? "true" : "false", static_cast<unsigned long long>(hands.applied[0]),
        static_cast<unsigned long long>(hands.applied[1]), static_cast<unsigned long long>(handMesh.frames),
        static_cast<unsigned long long>(handMesh.hands),
        static_cast<unsigned long long>(handMesh.fallbackHands),
        static_cast<unsigned long long>(handMesh.failures),
        static_cast<unsigned long long>(handMesh.noDepth));
    std::fprintf(
        f,
        ",\"openGlReplay\":{\"requested\":%s,\"centeredCamera\":%s,\"installed\":%s,\"context\":%s,"
        "\"framebuffers\":%s,\"pairs\":%llu,\"panels\":%llu,\"rejected\":%llu,\"failures\":%llu,"
        "\"replayTotalUs\":%llu,\"readbackTotalUs\":%llu,\"nativePairs\":%llu,\"nativeFallbacks\":%llu}",
        openGlRequested ? "true" : "false", native.centeredReplay ? "true" : "false",
        gl.installed ? "true" : "false", gl.context ? "true" : "false", gl.framebuffers ? "true" : "false",
        static_cast<unsigned long long>(gl.pairs), static_cast<unsigned long long>(gl.panels),
        static_cast<unsigned long long>(gl.rejected), static_cast<unsigned long long>(gl.failures),
        static_cast<unsigned long long>(gl.replayTime.totalUs),
        static_cast<unsigned long long>(gl.readbackTime.totalUs),
        static_cast<unsigned long long>(gl.nativePairs), static_cast<unsigned long long>(gl.nativeFallbacks));
    std::fprintf(f, ",\"nativeCrosshairReady\":%s,\"nativeCrosshairDraws\":%llu,\"opticFireBlocked\":%llu",
                 native.nativeCrosshairReady ? "true" : "false",
                 static_cast<unsigned long long>(native.nativeCrosshairDraws),
                 static_cast<unsigned long long>(optic.nativeFireBlocked));
    std::fprintf(
        f,
        ",\"bodyVisibility\":{\"installed\":%s,\"candidates\":%llu,\"worldBody\":%llu,\"rejected\":%llu,"
        "\"player\":\"0x%08lx\",\"nativeLod\":%u,\"selectedLod\":%u,\"tieDraws\":%llu,\"shellDraws\":%llu,"
        "\"invalidDrawQueues\":%u,\"drawListExtended\":%s,\"extraDrawEntries\":%u,\"skippedDrawEntries\":%u}",
        bodyVisibility.installed ? "true" : "false",
        static_cast<unsigned long long>(bodyVisibility.candidates),
        static_cast<unsigned long long>(bodyVisibility.worldBody),
        static_cast<unsigned long long>(bodyVisibility.rejected),
        static_cast<unsigned long>(bodyVisibility.player), bodyVisibility.nativeLod,
        bodyVisibility.selectedLod, static_cast<unsigned long long>(bodyVisibility.tieDraws),
        static_cast<unsigned long long>(bodyVisibility.shellDraws), bodyVisibility.invalidDrawQueues,
        bodyVisibility.drawListExtended ? "true" : "false", bodyVisibility.extraDrawEntries,
        bodyVisibility.skippedDrawEntries);
    std::fprintf(f,
                 ",\"foregripSource\":{\"native\":%s,\"recovered\":%llu,\"unavailable\":%llu,"
                 "\"differenceCm\":%.4f,\"nativePoint\":[%.4f,%.4f,%.4f],\"posedPoint\":[%.4f,%.4f,%.4f]}",
                 grip.nativeSource ? "true" : "false",
                 static_cast<unsigned long long>(grip.nativeSourceFrames),
                 static_cast<unsigned long long>(grip.nativeSourceUnavailable), grip.sourceDifferenceCm,
                 grip.nativeSocket.x, grip.nativeSocket.y, grip.nativeSocket.z, grip.posedSocket.x,
                 grip.posedSocket.y, grip.posedSocket.z);
    const auto& scopedStart = weapon.leftScopedStart;
    std::fprintf(
        f,
        ",\"leftScopedStart\":{\"tick\":%u,\"validFields\":%u,\"player\":\"0x%08lx\",\"item\":\"0x%08lx\","
        "\"table\":\"0x%08lx\","
        "\"type\":\"0x%08lx\",\"reference\":%u,\"target\":\"0x%08lx\",\"start\":\"0x%08lx\",\"stop\":\"0x%"
        "08lx\",\"fire\":\"0x%08lx\","
        "\"rightItem\":\"0x%08lx\",\"rightTable\":\"0x%08lx\",\"rightTarget\":\"0x%08lx\",\"ikCallback\":[%u,"
        "%u,%u,%u],\"ikDurationBits\":%u,\"ikTargetReference\":%u,\"ikSignedClock\":%ld,\"ikActive\":%u}",
        scopedStart.tick, scopedStart.validFields, static_cast<unsigned long>(scopedStart.player),
        static_cast<unsigned long>(scopedStart.item), static_cast<unsigned long>(scopedStart.table),
        static_cast<unsigned long>(scopedStart.type), scopedStart.reference,
        static_cast<unsigned long>(scopedStart.target), static_cast<unsigned long>(scopedStart.start),
        static_cast<unsigned long>(scopedStart.stop), static_cast<unsigned long>(scopedStart.fire),
        static_cast<unsigned long>(scopedStart.rightItem), static_cast<unsigned long>(scopedStart.rightTable),
        static_cast<unsigned long>(scopedStart.rightTarget), scopedStart.ikCallback[0],
        scopedStart.ikCallback[1], scopedStart.ikCallback[2], scopedStart.ikCallback[3],
        scopedStart.ikDurationBits, scopedStart.ikTargetReference,
        static_cast<long>(scopedStart.ikSignedClock), static_cast<unsigned>(scopedStart.ikActive));
    std::fprintf(
        f, ",\"nativeCrosshairQueue\":{\"queued\":%llu,\"geometryRejected\":%llu,\"queueRejected\":%llu}",
        static_cast<unsigned long long>(native.nativeCrosshairQueued),
        static_cast<unsigned long long>(native.nativeCrosshairGeometryRejected),
        static_cast<unsigned long long>(native.nativeCrosshairQueueRejected));
    std::fprintf(f,
                 ",\"nightvisionComposite\":{\"installed\":%s,\"renderCalls\":%llu,\"activeRenderCalls\":%"
                 "llu,\"screenDraws\":%llu,"
                 "\"d3dProjections\":%llu,\"d3dRejected\":%llu,\"eyeProjections\":[%llu,%llu]}",
                 nightvision.installed ? "true" : "false", static_cast<unsigned long long>(nightvision.calls),
                 static_cast<unsigned long long>(nightvision.activeCalls),
                 static_cast<unsigned long long>(gl.nativeScreenDraws),
                 static_cast<unsigned long long>(native.nightvisionProjections),
                 static_cast<unsigned long long>(native.nightvisionProjectionRejected),
                 static_cast<unsigned long long>(native.nightvisionEyeProjections[0]),
                 static_cast<unsigned long long>(native.nightvisionEyeProjections[1]));
    std::fprintf(
        f,
        ",\"weaponScale\":{\"installed\":%s,\"requestedPercent\":%.0f,\"activePercent\":%.0f,\"policy\":\"%"
        "s\",\"stockPercent\":100,\"candidates\":%llu,\"applied\":%llu,\"rejected\":%llu,"
        "\"muzzleInstalled\":%s,\"muzzleApplied\":%llu,\"muzzleRejected\":%llu,\"physicalPlacement\":%u,"
        "\"physicalHidden\":%u}",
        weaponScale.installed ? "true" : "false", weaponModelScale * 100., NativeWeaponScale::Factor() * 100.,
        H2WeaponScalePolicy::CustomAdjustments ? "pistol-only" : "stock",
        static_cast<unsigned long long>(weaponScale.candidates),
        static_cast<unsigned long long>(weaponScale.applied),
        static_cast<unsigned long long>(weaponScale.rejected), weapon.scaleMuzzleInstalled ? "true" : "false",
        static_cast<unsigned long long>(weapon.scaleMuzzleApplied),
        static_cast<unsigned long long>(weapon.scaleMuzzleRejected), weaponScale.physicalPlacement,
        weaponScale.physicalHidden);
    std::fprintf(f,
                 ",\"weaponScalePaths\":{\"hookCalls\":%u,\"rigidCalls\":%u,\"skinnedCalls\":%u,"
                 "\"badArguments\":%u,\"frameRefreshes\":%u,"
                 "\"frameContextRejected\":%u,\"frameSceneRejected\":%u,\"activeHands\":%u,"
                 "\"markerRejected\":%u,\"markerReason\":%u,\"graphRejected\":%u,"
                 "\"candidateBases\":%u,\"indexedFrames\":%u,\"cacheFrames\":%u,\"matchedFrames\":%u,"
                 "\"setterCalls\":%u,"
                 "\"sourceIndexedBases\":%u,\"sourceCachedBases\":%u,\"primitiveOnlyMatches\":%u}",
                 weaponScale.hookCalls, weaponScale.rigidCalls, weaponScale.skinnedCalls,
                 weaponScale.badArguments, weaponScale.frameRefreshes, weaponScale.frameContextRejected,
                 weaponScale.frameSceneRejected, weaponScale.activeHands, weaponScale.markerRejected,
                 weaponScale.markerReason, weaponScale.graphRejected, weaponScale.candidateBases,
                 weaponScale.indexedFrames, weaponScale.cacheFrames, weaponScale.matchedFrames,
                 weaponScale.setterCalls, weaponScale.sourceIndexedBases, weaponScale.sourceCachedBases,
                 weaponScale.primitiveOnlyMatches);
    const auto& drawWitness = weaponScale.unmatched;
    std::fprintf(
        f,
        ",\"weaponScaleUnmatched\":{\"tick\":%u,\"drawId\":%u,\"sourceId\":%u,\"primitive\":%u,"
        "\"draw\":\"0x%08lx\",\"cacheBase\":\"0x%08lx\",\"cacheEntity\":\"0x%08lx\",\"item\":\"0x%08lx\","
        "\"sourceBase\":\"0x%08lx\",\"sourceCacheBase\":\"0x%08lx\"}",
        drawWitness.tick, drawWitness.drawId, drawWitness.sourceId, drawWitness.primitive,
        static_cast<unsigned long>(drawWitness.draw), static_cast<unsigned long>(drawWitness.cacheBase),
        static_cast<unsigned long>(drawWitness.cacheEntity), static_cast<unsigned long>(drawWitness.item),
        static_cast<unsigned long>(drawWitness.sourceBase),
        static_cast<unsigned long>(drawWitness.sourceCacheBase));
    const auto& paletteReasons = skin.coatPalette;
    std::fprintf(f,
                 ",\"coatPalette\":{\"noRecord\":%llu,\"notReady\":%llu,\"frame\":%llu,\"identity\":%llu,"
                 "\"owner\":%llu,\"source\":%llu,\"exact\":%llu,\"reused\":%llu}",
                 static_cast<unsigned long long>(paletteReasons.noRecord),
                 static_cast<unsigned long long>(paletteReasons.notReady),
                 static_cast<unsigned long long>(paletteReasons.frame),
                 static_cast<unsigned long long>(paletteReasons.identity),
                 static_cast<unsigned long long>(paletteReasons.owner),
                 static_cast<unsigned long long>(paletteReasons.source),
                 static_cast<unsigned long long>(paletteReasons.exact),
                 static_cast<unsigned long long>(paletteReasons.reused));
    const auto& readiness = skin.coatReadiness;
    std::fprintf(f,
                 ",\"coatReadiness\":{\"unavailable\":%llu,\"stale\":%llu,\"vr\":%llu,\"context\":%llu,"
                 "\"colorPass\":%llu,"
                 "\"uploadMissing\":%llu,\"uploadRejected\":%llu,\"reconstructed\":%llu,\"buildRejected\":%"
                 "llu,\"lastMask\":%u,\"lastAgeMs\":%u,\"lastContext\":%ld}",
                 static_cast<unsigned long long>(readiness.unavailable),
                 static_cast<unsigned long long>(readiness.stale),
                 static_cast<unsigned long long>(readiness.vr),
                 static_cast<unsigned long long>(readiness.context),
                 static_cast<unsigned long long>(readiness.colorPass),
                 static_cast<unsigned long long>(readiness.uploadMissing),
                 static_cast<unsigned long long>(readiness.uploadRejected),
                 static_cast<unsigned long long>(readiness.reconstructed),
                 static_cast<unsigned long long>(readiness.buildRejected), readiness.lastMask,
                 readiness.lastAgeMs, readiness.lastContext);
    const auto colorPass = [&](const char* name, const NativeSkin::ColorPassReasons& value) {
        std::fprintf(
            f,
            ",\"%s\":{\"direct\":%llu,\"canonical\":%llu,\"stateFailed\":%llu,\"colorDisabled\":%llu,"
            "\"targetFailed\":%llu,\"backFailed\":%llu,\"identityFailed\":%llu,\"differentTarget\":%llu,"
            "\"lastReason\":%u,\"lastColorWrite\":%u,\"lastStateResult\":%d,\"lastTargetResult\":%d,"
            "\"lastBackResult\":%d,\"lastTargetIdentityResult\":%d,\"lastBackIdentityResult\":%d,"
            "\"lastDevice\":\"0x%08lx\",\"lastTarget\":\"0x%08lx\",\"lastBack\":\"0x%08lx\","
            "\"lastTargetIdentity\":\"0x%08lx\",\"lastBackIdentity\":\"0x%08lx\"}",
            name, static_cast<unsigned long long>(value.direct),
            static_cast<unsigned long long>(value.canonical),
            static_cast<unsigned long long>(value.stateFailed),
            static_cast<unsigned long long>(value.colorDisabled),
            static_cast<unsigned long long>(value.targetFailed),
            static_cast<unsigned long long>(value.backFailed),
            static_cast<unsigned long long>(value.identityFailed),
            static_cast<unsigned long long>(value.differentTarget), value.lastReason, value.lastColorWrite,
            value.lastStateResult, value.lastTargetResult, value.lastBackResult,
            value.lastTargetIdentityResult, value.lastBackIdentityResult,
            static_cast<unsigned long>(value.lastDevice), static_cast<unsigned long>(value.lastTarget),
            static_cast<unsigned long>(value.lastBack), static_cast<unsigned long>(value.lastTargetIdentity),
            static_cast<unsigned long>(value.lastBackIdentity));
    };
    colorPass("coatColor", skin.coatColor);
    colorPass("filterColor", skin.filterColor);
    std::fprintf(f,
                 ",\"bodyOrientation\":{\"valid\":%s,\"bodyFacingDegrees\":%.3f,\"nativeCameraDegrees\":%.3f,"
                 "\"trackedCameraDegrees\":%.3f,\"gapDegrees\":%.3f}",
                 native.bodyFacingValid ? "true" : "false", native.bodyFacingYaw * 57.2957795,
                 native.nativeViewYaw * 57.2957795, native.trackedViewYaw * 57.2957795,
                 std::remainder(native.trackedViewYaw - native.bodyFacingYaw, 6.28318530718) * 57.2957795);
    std::fprintf(f, ",\"firstPersonShoulders\":{\"verified\":%s,\"corrected\":%llu,\"rejected\":%llu}",
                 rig.firstPersonShoulderVerified ? "true" : "false",
                 static_cast<unsigned long long>(rig.firstPersonShoulderFixes),
                 static_cast<unsigned long long>(rig.firstPersonShoulderRejected));
    const auto& posture = aimBody.posture;
    const auto& measured = posture.measured;
    std::fprintf(f,
                 ",\"bodyPosture\":{\"tick\":%u,\"valid\":%s,\"rootDegrees\":%.3f,\"spineDegrees\":%.3f,"
                 "\"neckDegrees\":%.3f,\"headDegrees\":%.3f,"
                 "\"eyeToShoulderUnits\":[%.3f,%.3f],\"neckToClavicleUnits\":[%.3f,%.3f],"
                 "\"maximumSpineGapDegrees\":%.3f,\"maximumNeckGapDegrees\":%.3f}",
                 posture.tick, measured.valid ? "true" : "false", measured.rootYaw * 57.2957795,
                 measured.spineYaw * 57.2957795, measured.neckYaw * 57.2957795, measured.headYaw * 57.2957795,
                 measured.eyeToShoulder[0], measured.eyeToShoulder[1], measured.neckToClavicle[0],
                 measured.neckToClavicle[1], posture.maximumSpineGap * 57.2957795,
                 posture.maximumNeckGap * 57.2957795);
    const auto& witness = skin.torsoWitness;
    std::fprintf(
        f, ",\"torsoWitness\":{\"tick\":%u,\"valid\":%s,\"profileMatched\":%s,\"vertices\":%u,\"samples\":[",
        witness.tick, witness.valid ? "true" : "false", witness.profileMatched ? "true" : "false",
        witness.vertices);
    for (unsigned i = 0; i < 5; ++i) {
        if (i)
            std::fputc(',', f);
        std::fprintf(f,
                     "{\"index\":%u,\"displacementUnits\":%.4f,\"native\":[%.4f,%.4f,%.4f],\"filtered\":[%."
                     "4f,%.4f,%.4f]}",
                     witness.indices[i], witness.displacementUnits[i], witness.native[i][0],
                     witness.native[i][1], witness.native[i][2], witness.filtered[i][0],
                     witness.filtered[i][1], witness.filtered[i][2]);
    }
    std::fputs("]}", f);
    std::fprintf(
        f,
        ",\"cameraState\":{\"playerValid\":%s,\"action\":%u,\"forced\":%u,\"stack\":[%u,%u,%u,%u,%u],"
        "\"uiValid\":%s,\"uiD69\":%u,\"uiD6A\":%u,\"uiD7F\":%u,\"healthValid\":%s,\"health\":%d,\"cutValid\":"
        "%s,\"cutCount\":%u,"
        "\"returnPops\":%llu,\"returnReacquisitions\":%llu,\"staleRecovered\":%llu,\"actionBlockedFrames\":%"
        "llu,\"operationBlockedFrames\":%llu,\"ownershipBlockedFrames\":%llu}",
        native.diagnosticPlayerValid ? "true" : "false", native.diagnosticAction, native.diagnosticForced,
        native.diagnosticStack[0], native.diagnosticStack[1], native.diagnosticStack[2],
        native.diagnosticStack[3], native.diagnosticStack[4], native.diagnosticUiValid ? "true" : "false",
        native.diagnosticUiD69, native.diagnosticUiD6A, native.diagnosticUiD7F,
        native.diagnosticHealthValid ? "true" : "false", native.diagnosticHealth,
        native.diagnosticCutValid ? "true" : "false", native.diagnosticCutCount,
        static_cast<unsigned long long>(native.cameraReturnPops),
        static_cast<unsigned long long>(native.cameraReturnReacquisitions),
        static_cast<unsigned long long>(native.staleLeaseRecovered),
        static_cast<unsigned long long>(native.staleLeaseActionBlocked),
        static_cast<unsigned long long>(native.staleLeaseOperationBlocked),
        static_cast<unsigned long long>(native.staleLeaseOwnershipBlocked));
    std::fprintf(f,
                 ",\"nativeAnimation\":{\"reloadFrames\":%llu,\"meleeFrames\":%llu,\"chamberFrames\":[%llu,%"
                 "llu],\"triggerFingerFrames\":[%llu,%llu],"
                 "\"hitHookInstalled\":%s,\"hitSuppressions\":%llu},\"autoReload\":false",
                 static_cast<unsigned long long>(rig.reloadAnimationPasses),
                 static_cast<unsigned long long>(rig.meleeAnimationPasses),
                 static_cast<unsigned long long>(rig.chamberAnimationPasses[0]),
                 static_cast<unsigned long long>(rig.chamberAnimationPasses[1]),
                 static_cast<unsigned long long>(rig.fingerFrames[0]),
                 static_cast<unsigned long long>(rig.fingerFrames[1]),
                 native.hitAnimationHookInstalled ? "true" : "false",
                 static_cast<unsigned long long>(native.hitAnimationSuppressions));
    std::fprintf(
        f,
        ",\"trackedReload\":{\"enabled\":%s,\"pouchGrasps\":%llu,\"attempts\":%llu,\"accepted\":[%llu,%llu],"
        "\"ejected\":[%llu,%llu],\"racked\":[%llu,%llu],\"gunSide\":%u,\"phase\":%u,\"pouch\":[%.2f,%.2f,%."
        "2f],\"seat\":[%.2f,%.2f,%.2f],"
        "\"action\":[%.2f,%.2f,%.2f],\"barrel\":[%.3f,%.3f,%.3f],\"palm\":[%.2f,%.2f,%.2f]}",
        weaponSettings.physicalReload ? "true" : "false",
        static_cast<unsigned long long>(weapon.reloadPouchGrasps),
        static_cast<unsigned long long>(weapon.reloadGestureAttempts),
        static_cast<unsigned long long>(weapon.gestureReloads[0]),
        static_cast<unsigned long long>(weapon.gestureReloads[1]),
        static_cast<unsigned long long>(weapon.reloadEjects[0]),
        static_cast<unsigned long long>(weapon.reloadEjects[1]),
        static_cast<unsigned long long>(weapon.reloadRacks[0]),
        static_cast<unsigned long long>(weapon.reloadRacks[1]), weapon.reloadGunSide, weapon.reloadPhase,
        weapon.reloadPouch.x, weapon.reloadPouch.y, weapon.reloadPouch.z, weapon.reloadSeat.x,
        weapon.reloadSeat.y, weapon.reloadSeat.z, weapon.reloadAction.x, weapon.reloadAction.y,
        weapon.reloadAction.z, weapon.reloadBarrel.x, weapon.reloadBarrel.y, weapon.reloadBarrel.z,
        weapon.reloadPalm.x, weapon.reloadPalm.y, weapon.reloadPalm.z);
    const auto reloadAudio = NativeReloadAudio::Snapshot();
    std::fprintf(f, ",\"nativeHandlingAudio\":[");
    for (unsigned side = 0; side < 2; ++side) {
        std::fputs(side ? ",[" : "[", f);
        for (unsigned cue = 0; cue < reloadAudio[side].size(); ++cue)
            std::fprintf(f, "%s%llu", cue ? "," : "",
                         static_cast<unsigned long long>(reloadAudio[side][cue]));
        std::fputc(']', f);
    }
    std::fputc(']', f);
    const auto items = NativeWorldItems::Snapshot();
    std::fprintf(f,
                 ",\"trackedMelee\":{\"installed\":%s,\"swings\":[%lu,%lu],\"contacts\":[%lu,%lu],\"hits\":[%"
                 "lu,%lu],\"weapon\":%u,\"target\":%u,\"suppressedAttacks\":%lu,\"fistHits\":[%lu,%lu],"
                 "\"fistKnockouts\":%lu,\"throwKnockouts\":%lu,\"knockoutAnimations\":%lu,"
                 "\"throwAnimations\":%lu,\"pointBlankInstalled\":%s,\"pointBlankRedirects\":%lu}",
                 melee.installed ? "true" : "false", melee.swings[0], melee.swings[1], melee.contacts[0],
                 melee.contacts[1], melee.hits[0], melee.hits[1], melee.lastWeapon, melee.lastTarget,
                 melee.suppressedAttacks, melee.fistHits[0], melee.fistHits[1], melee.fistKnockouts,
                 melee.throwKnockouts, melee.knockoutAnimations, melee.throwAnimations,
                 melee.pointBlankInstalled ? "true" : "false", melee.pointBlankRedirects);
    std::fprintf(
        f,
        ",\"worldItems\":{\"holsters\":[%u,%u],\"stored\":[%u,%u],\"drawn\":[%u,%u],"
        "\"released\":[%u,%u],\"releaseMetresPerSecond\":[%.3f,%.3f],\"draggedBodies\":[%u,%u],"
        "\"draggedLimbs\":[%u,%u],\"bodyGrabs\":[%u,%u],\"bodyReleases\":[%u,%u],\"boundaryExclusions\":%u,"
        "\"indexedPickups\":%s,\"indexedItems\":%u,\"indexRebuilds\":%u,\"pickupQueries\":%u,"
        "\"pickupQueryMicros\":%llu,"
        "\"inventoryListVerified\":%s,\"directInventoryReads\":%u,\"messageInventoryReads\":%u}",
        items.holsters[0], items.holsters[1], items.stored[0], items.stored[1], items.drawn[0],
        items.drawn[1], items.released[0], items.released[1], items.releaseMetresPerSecond[0],
        items.releaseMetresPerSecond[1], items.draggedBodies[0], items.draggedBodies[1],
        items.draggedLimbs[0], items.draggedLimbs[1], items.bodyGrabs[0], items.bodyGrabs[1],
        items.bodyReleases[0], items.bodyReleases[1], items.boundaryExclusions,
        items.indexedPickups ? "true" : "false", items.indexedItems, items.indexRebuilds, items.pickupQueries,
        items.pickupQueryMicros, items.inventoryListVerified ? "true" : "false", items.directInventoryReads,
        items.messageInventoryReads);
    std::fprintf(
        f,
        ",\"headAnchors\":%llu,\"headAnchorStandingFallbacks\":%llu,\"headAnchorMissing\":%llu,"
        "\"bodyRootFollowFrames\":%llu,\"bodyRootPairResets\":%llu,\"nativeRigInstalled\":%s,"
        "\"nativeRigCalls\":%llu,"
        "\"nativeRigPlayerCalls\":%llu,\"nativeRigRejected\":%llu,\"nativeRigTargetError\":[%.3f,%.3f],"
        "\"weaponAimInstalled\":%s,\"weaponTargets\":%llu,\"weaponShots\":%llu,\"weaponRejected\":%llu,"
        "\"tracedProjectiles\":%llu,\"shotMuzzleError\":%.4f,\"shotDirectionErrorDegrees\":%.4f,"
        "\"shotTargetError\":%.4f,"
        "\"foregripActive\":%s,\"foregripCaptures\":%u,\"foregripReleases\":%u,\"foregripRejected\":%u,"
        "\"handTransfers\":%u,"
        "\"mapUpdates\":%llu,\"nativeControlReads\":%llu,\"nativeAxisOverrides\":%llu,"
        "\"nativeButtonOverrides\":%llu,"
        "\"opticMode\":%u,\"opticUpdates\":%llu,\"opticViews\":%llu,\"opticEntries\":%llu,\"opticExits\":%"
        "llu,\"opticGeometry\":\"0x%08lx\","
        "\"skinInstalled\":%s,\"skinObserved\":%llu,\"skinMatched\":%llu,\"skinApplied\":%llu,"
        "\"skinRejected\":%llu,\"skinAuxiliary\":%llu,\"skinTorso\":%llu,",
        static_cast<unsigned long long>(native.headAnchors),
        static_cast<unsigned long long>(native.headAnchorStandingFallbacks),
        static_cast<unsigned long long>(native.headAnchorMissing),
        static_cast<unsigned long long>(native.bodyRootFollowFrames),
        static_cast<unsigned long long>(native.bodyRootPairResets), rig.installed ? "true" : "false",
        static_cast<unsigned long long>(rig.calls), static_cast<unsigned long long>(rig.playerCalls),
        static_cast<unsigned long long>(rig.rejected), rig.targetError[0], rig.targetError[1],
        weapon.installed ? "true" : "false", static_cast<unsigned long long>(weapon.targets),
        static_cast<unsigned long long>(weapon.shots), static_cast<unsigned long long>(weapon.rejected),
        static_cast<unsigned long long>(weapon.tracedProjectiles), weapon.latestShot.muzzleErrorUnits,
        weapon.latestShot.directionErrorDegrees, weapon.latestShot.targetErrorUnits,
        grip.support ? "true" : "false", grip.captures, grip.releases, grip.rejected, grip.transfers,
        static_cast<unsigned long long>(ui.mapUpdates), static_cast<unsigned long long>(ui.controls),
        static_cast<unsigned long long>(ui.axes), static_cast<unsigned long long>(ui.buttons),
        static_cast<unsigned>(optic.mode), static_cast<unsigned long long>(optic.updates),
        static_cast<unsigned long long>(optic.views), static_cast<unsigned long long>(optic.entries),
        static_cast<unsigned long long>(optic.exits), static_cast<unsigned long>(optic.geometry),
        skin.installed ? "true" : "false", static_cast<unsigned long long>(skin.observed),
        static_cast<unsigned long long>(skin.matched), static_cast<unsigned long long>(skin.applied),
        static_cast<unsigned long long>(skin.rejected), static_cast<unsigned long long>(skin.auxiliary),
        static_cast<unsigned long long>(skin.torso));
    std::fprintf(
        f,
        "\"coatFix\":{\"installed\":%s,\"candidates\":%llu,\"applied\":%llu,\"rejected\":%llu,"
        "\"restoreFailures\":%llu,"
        "\"drawCalls\":%llu,\"indexCountMatches\":%llu,\"layoutMatches\":%llu,\"paletteUnavailable\":%llu,"
        "\"profileRejected\":%llu,\"gpuMismatch\":%llu,\"gripDepthDraws\":%llu,\"gripDepthReplays\":%llu,"
        "\"gripDepthRecords\":%llu,\"limbDraws\":%llu,\"gripLimbReplays\":%llu},"
        "\"bodyAnchor\":{\"standingAxisLocked\":%s,\"positionalTrackingMm\":%u,\"stableFrames\":%llu,"
        "\"nativeEyeOffsetUnits\":[%.3f,%.3f]},"
        "\"handAnimation\":{\"leftGripFrames\":%llu,\"reloadWeaponFrames\":[%llu,%llu],\"reachClamps\":[%llu,"
        "%llu]},"
        "\"bodyFollow\":{\"consumedDegrees\":%.3f,\"errorDegrees\":%.3f,\"requestDegrees\":%.3f,"
        "\"eyePivotFrames\":%llu},",
        coat.installed ? "true" : "false", static_cast<unsigned long long>(coat.candidates),
        static_cast<unsigned long long>(coat.applied), static_cast<unsigned long long>(coat.rejected),
        static_cast<unsigned long long>(coat.restoreFailures),
        static_cast<unsigned long long>(coat.drawCalls),
        static_cast<unsigned long long>(coat.indexCountMatches),
        static_cast<unsigned long long>(coat.layoutMatches),
        static_cast<unsigned long long>(coat.paletteUnavailable),
        static_cast<unsigned long long>(coat.profileRejected),
        static_cast<unsigned long long>(coat.gpuMismatch),
        static_cast<unsigned long long>(coat.gripDepthDraws),
        static_cast<unsigned long long>(coat.gripDepthReplays),
        static_cast<unsigned long long>(coat.gripDepthRecords),
        static_cast<unsigned long long>(coat.limbDraws),
        static_cast<unsigned long long>(coat.gripLimbReplays),
        cameraSettings.stabilizeEyeXZ ? "true" : "false",
        static_cast<unsigned>(cameraSettings.maxLeanMetres * 1000.f + .5f),
        static_cast<unsigned long long>(native.stableBodyAnchorFrames), native.nativeEyeHorizontalOffset[0],
        native.nativeEyeHorizontalOffset[1], static_cast<unsigned long long>(rig.gripFingerFrames),
        static_cast<unsigned long long>(rig.reloadWeaponFrames[0]),
        static_cast<unsigned long long>(rig.reloadWeaponFrames[1]),
        static_cast<unsigned long long>(rig.clamped[0]), static_cast<unsigned long long>(rig.clamped[1]),
        native.bodyYawConsumed * 57.2957795, native.bodyYawError * 57.2957795,
        native.bodyYawRequest * 57.2957795, static_cast<unsigned long long>(native.bodyEyeCompensations));
    const auto& local = aimBody.local;
    const auto& viewAnchor = native.anchor;
    std::fprintf(
        f,
        "\"cameraAnchor\":{\"valid\":%s,\"tick\":%u,\"pair\":%llu,\"player\":\"0x%08lx\",\"stabilized\":%s,"
        "\"nativeEye\":[%.4f,%.4f,%.4f],\"anchor\":[%.4f,%.4f,%.4f],\"head\":[%.4f,%.4f,%.4f],"
        "\"trackingOffset\":[%.4f,%.4f,%.4f]},",
        viewAnchor.valid ? "true" : "false", viewAnchor.tick,
        static_cast<unsigned long long>(viewAnchor.pair), static_cast<unsigned long>(viewAnchor.player),
        viewAnchor.stabilized ? "true" : "false", viewAnchor.nativeEye.x, viewAnchor.nativeEye.y,
        viewAnchor.nativeEye.z, viewAnchor.anchor.x, viewAnchor.anchor.y, viewAnchor.anchor.z,
        viewAnchor.head.x, viewAnchor.head.y, viewAnchor.head.z, viewAnchor.trackingOffset.x,
        viewAnchor.trackingOffset.y, viewAnchor.trackingOffset.z);
    std::fprintf(
        f,
        "\"aimLocal\":{\"calls\":%llu,\"restored\":%llu,\"rejected\":%llu,\"clavicleChanged\":[%llu,%llu],"
        "\"tick\":%u,\"player\":\"0x%08lx\","
        "\"rotationRemovedDegrees\":[%.3f,%.3f,%.3f],\"clavicleBefore\":[[%.4f,%.4f,%.4f],[%.4f,%.4f,%.4f]],"
        "\"clavicleAfter\":[[%.4f,%.4f,%.4f],[%.4f,%.4f,%.4f]]},",
        static_cast<unsigned long long>(aimBody.localCalls),
        static_cast<unsigned long long>(aimBody.localRestored),
        static_cast<unsigned long long>(aimBody.localRejected),
        static_cast<unsigned long long>(aimBody.localClavicleChanged[0]),
        static_cast<unsigned long long>(aimBody.localClavicleChanged[1]), local.tick,
        static_cast<unsigned long>(local.player), local.rotationChange[0] * 57.2957795,
        local.rotationChange[1] * 57.2957795, local.rotationChange[2] * 57.2957795, local.clavicleBefore[0].x,
        local.clavicleBefore[0].y, local.clavicleBefore[0].z, local.clavicleBefore[1].x,
        local.clavicleBefore[1].y, local.clavicleBefore[1].z, local.clavicleAfter[0].x,
        local.clavicleAfter[0].y, local.clavicleAfter[0].z, local.clavicleAfter[1].x,
        local.clavicleAfter[1].y, local.clavicleAfter[1].z);
    std::fprintf(f,
                 "\"aimBody\":{\"installed\":%s,\"probed\":%llu,\"observed\":%llu,\"restored\":%llu,"
                 "\"rejected\":%llu,\"lastReason\":%u,\"clavicleRestored\":[%llu,%llu]},"
                 "\"pairEquip\":{\"installed\":%s,\"checked\":%llu,\"blockedInsufficient\":%llu,"
                 "\"blockedUnknown\":%llu},",
                 aimBody.installed ? "true" : "false", static_cast<unsigned long long>(aimBody.probed),
                 static_cast<unsigned long long>(aimBody.observed),
                 static_cast<unsigned long long>(aimBody.restored),
                 static_cast<unsigned long long>(aimBody.rejected), aimBody.lastReason,
                 static_cast<unsigned long long>(aimBody.clavicleRestored[0]),
                 static_cast<unsigned long long>(aimBody.clavicleRestored[1]),
                 pairEquip.installed ? "true" : "false", static_cast<unsigned long long>(pairEquip.checked),
                 static_cast<unsigned long long>(pairEquip.blockedInsufficient),
                 static_cast<unsigned long long>(pairEquip.blockedUnknown));
    const auto anchor = [&](const H2WeaponGeometry::Anchor& value) {
        std::fprintf(f,
                     "{\"state\":%u,\"reference\":%u,\"object\":\"0x%08lx\",\"base\":\"0x%08lx\","
                     "\"primitiveOffset\":%u,"
                     "\"axisLengths\":[%.5f,%.5f,%.5f],\"position\":[%.3f,%.3f,%.3f],\"determinant\":%.5f,"
                     "\"chainLength\":%u,\"meshes\":[",
                     static_cast<unsigned>(value.state), value.reference,
                     static_cast<unsigned long>(value.object), static_cast<unsigned long>(value.base),
                     value.primitiveOffset, value.axisLengths[0], value.axisLengths[1], value.axisLengths[2],
                     value.position[0], value.position[1], value.position[2], value.determinant,
                     value.chainLength);
        for (unsigned i = 0; i < value.meshCount && i < value.meshes.size(); ++i) {
            const auto& mesh = value.meshes[i];
            if (i)
                std::fputc(',', f);
            std::fprintf(f,
                         "{\"address\":\"0x%08lx\",\"vertices\":%u,\"vertexOffset\":%u,\"prefixVerified\":%s,"
                         "\"prefixHex\":\"",
                         static_cast<unsigned long>(mesh.address), mesh.vertices, mesh.vertexOffset,
                         mesh.boundsVerified ? "true" : "false");
            if (mesh.boundsVerified)
                for (auto byte : mesh.bounds)
                    std::fprintf(f, "%02x", byte);
            std::fputs("\"}", f);
        }
        std::fputs("]}", f);
    };
    std::fprintf(f, "\"weaponGeometry\":{\"tick\":%lu,\"hands\":[",
                 static_cast<unsigned long>(weapon.geometryTick));
    for (unsigned side = 0; side < 2; ++side) {
        const auto& value = weapon.geometry[side];
        if (side)
            std::fputc(',', f);
        std::fprintf(f, "{\"item\":\"0x%08lx\",\"template\":\"", static_cast<unsigned long>(value.item));
        for (unsigned n = 0; n < sizeof(value.templateName) && value.templateName[n]; ++n) {
            const auto c = static_cast<unsigned char>(value.templateName[n]);
            if (c == '"' || c == '\\')
                std::fputc('\\', f);
            if (c < 32 || c > 126)
                std::fprintf(f, "\\u%04x", c);
            else
                std::fputc(c, f);
        }
        std::fputs("\",\"main\":", f);
        anchor(value.main);
        std::fputs(",\"visual\":", f);
        anchor(value.visual);
        std::fprintf(f, ",\"childrenState\":%u,\"children\":[", static_cast<unsigned>(value.childrenState));
        for (unsigned i = 0; i < value.childCount && i < value.children.size(); ++i) {
            const auto& child = value.children[i];
            if (i)
                std::fputc(',', f);
            std::fputs("{\"name\":\"", f);
            for (unsigned n = 0; n < sizeof(child.name) && child.name[n]; ++n) {
                const auto c = static_cast<unsigned char>(child.name[n]);
                if (c == '"' || c == '\\')
                    std::fputc('\\', f);
                if (c < 32 || c > 126)
                    std::fprintf(f, "\\u%04x", c);
                else
                    std::fputc(c, f);
            }
            std::fprintf(f,
                         "\",\"object\":\"0x%08lx\",\"base\":\"0x%08lx\",\"primitiveOffset\":%u,"
                         "\"axisLengths\":[%.5f,%.5f,%.5f],\"position\":[%.3f,%.3f,%.3f],\"chainLength\":%u,"
                         "\"vertices\":%u,\"vertexOffset\":%u,\"prefixVerified\":%s,\"prefixHex\":\"",
                         static_cast<unsigned long>(child.object), static_cast<unsigned long>(child.base),
                         child.primitiveOffset, child.axisLengths[0], child.axisLengths[1],
                         child.axisLengths[2], child.position[0], child.position[1], child.position[2],
                         child.chainLength, child.vertices, child.vertexOffset,
                         child.prefixVerified ? "true" : "false");
            if (child.prefixVerified)
                for (auto byte : child.prefix)
                    std::fprintf(f, "%02x", byte);
            std::fputs("\"}", f);
        }
        std::fputs("]}", f);
    }
    std::fputs("]},\"performance\":", f);
    PrintPerformance(f, performance, performanceWindow, nightvision.installed, native, gl, capture);
    std::fputs("}\n", f);
    std::fclose(f);
    MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING);
}

void Worker() {
    const std::wstring logPath = std::wstring(folder) + L"Hitman2VR.log";
    logFile = _wfopen(logPath.c_str(), L"ab");
    if (!logFile)
        logFile = stdout;
    Log("Hitman2VR " HITMAN2_VR_DISPLAY_VERSION
        ": release defaults, checked connection routing and automatic VR startup.");
    wchar_t gamePath[32768]{};
    if (!GetModuleFileNameW(nullptr, gamePath, 32768) || !HashFile(gamePath, gameDigest) ||
        !H2ExeProfile::InitializeFromHash(gameDigest)) {
        Log("Unknown game executable; VR hooks were not installed.");
        if (logFile && logFile != stdout) {
            std::fclose(logFile);
            logFile = nullptr;
        }
        return;
    }
    gameBuild = SupportedExeBuildName(gameDigest);
    char buildMessage[160];
    std::snprintf(buildMessage, sizeof buildMessage, "Game build: %s; SHA256: %s", gameBuild, gameDigest);
    Log(buildMessage);
    LoadSettings();
    VRBridge::Initialize(folder, Log);
    // Injection can finish before the game dynamically loads its renderer.
    // Do not load a competing graphics DLL to satisfy this wait.
    HMODULE selectedRenderer = nullptr;
    const auto rendererWait = GetTickCount();
    do {
        selectedRenderer = GetModuleHandleW(openGlRequested ? L"RenderOpenGL.dll" : L"RenderD3D.dll");
        if (selectedRenderer)
            break;
        Sleep(10);
    } while (workerRunning.load() && GetTickCount() - rendererWait < 15000);
    if (!selectedRenderer || (openGlRequested && !H2GLCapture::SupportedRenderer(selectedRenderer))) {
        Log("Selected renderer is absent or unverified; VR hooks were not installed. Check the renderer "
            "launch profile.");
        WriteStatus(false);
        if (logFile && logFile != stdout) {
            std::fclose(logFile);
            logFile = nullptr;
        }
        return;
    }
    if (MH_Initialize() != MH_OK) {
        Log("MinHook initialization failed; capture disabled.");
        WriteStatus(false);
        if (logFile)
            std::fclose(logFile);
        return;
    }
    if (settings.stereoMode && handsSettings.enabled &&
        (weaponSettings.physicalReload || handsSettings.nativeGrip)) {
        if (NativeReloadAudio::Initialize(Log))
            NativeWeapon::SetReloadSound(NativeReloadAudio::Play);
        else
            Log("H2 stock reload and holster sounds could not open the local game bank or audio output.");
    }
    if (!openGlRequested && settings.stereoMode && handsSettings.enabled) {
        NativeHands::Configure(handsSettings, Log);
        NativeWeapon::Install(weaponSettings, Log);
        if (!NativeWeaponScale::Install(weaponModelScale, openGlRequested, Log))
            Log("H2 weapon model scaling unavailable: native size retained.");
    }
    if (settings.stereoMode) {
        // The same native lease labels NVG intervals for renderer comparisons.
        // D3D does not consume its GL screen-pass classification.
        if (!openGlRequested)
            H2NightvisionPass::Install(Log);
        NativeOptic::Install(Log);
        const auto bodyPlan =
            H2BodyRenderPolicy::Select(openGlRequested, experimentalBodySkin, experimentalGLHeadSkin);
        const bool skinInstalled = bodyPlan.headFilter && NativeSkin::Install(Log, openGlRequested);
        if (skinInstalled && !openGlRequested) {
            NativeSkin::SetHeldBodyQuery(NativeWorldItems::HeldBodyActor);
            NativeCoatFix::Install(Log, false);
        }
        NativeUI::Initialize(Log);
        if (!openGlRequested)
            NativeInventory::Install(Log);
        // Melee verifies the stock COLI ray entry before item diagnostics can hook it.
        if (handsSettings.enabled && handsSettings.nativeArmIK &&
            !NativeMelee::Install(handsSettings.unitsPerMetre, Log))
            Log("H2 tracked melee unavailable for this game profile.");
        const auto releaseIni = std::wstring(folder) + L"vr.ini";
        const auto releaseLog = std::wstring(folder) + L"Hitman2VR-item-release.log";
        NativeWorldItems::Initialize(
            handsSettings.enabled && handsSettings.nativeGrip, handsSettings.unitsPerMetre, Log,
            GetPrivateProfileIntW(L"Diagnostics", L"ItemReleaseTrace", 0, releaseIni.c_str())
                ? releaseLog.c_str()
                : nullptr);
        NativeRig::SetBodyGripAlignment(NativeWorldItems::AlignBodyGripWrist);
        nativeInstalled = NativeCamera::Install(cameraSettings, Log);
        if (nativeInstalled &&
            !NativeVRSettings::Install(std::wstring(folder) + L"vr.ini", weaponSettings.physicalReload,
                                       cameraSettings.nativeCrosshair, Log))
            Log("H2 native VR Settings unavailable for this game profile.");
        if (bodyPlan.FullBody(nativeInstalled, skinInstalled) &&
            !NativeVisibility::Install(openGlRequested, Log))
            Log("H2 full player body primitives unavailable for this renderer profile.");
        if (nativeInstalled)
            Log("Native camera active: engine pose/culling/projection hooks installed.");
        else
            Log(openGlRequested
                    ? "Verified OpenGL central camera unavailable; capture will be refused."
                    : "Native camera not available; D3D WORLD-matrix steering fallback is active.");
    }
    bool installed = false;
    if (openGlRequested) {
        const bool glGpuEnabled = GLGPUCapture::Configure();
        if (glGpuEnabled)
            VRBridge::SetCPUPublished(GLGPUCapture::CpuPublished);
        OpenGLCapture::SetSceneCapture(
            [](const VRIPC::EyeMetadata(&eyes)[2], const std::uint8_t* left, const std::uint8_t* right) {
                return VRBridge::PublishPair(eyes[0], left, eyes[1], right, eyes[1].stride, true, true);
            },
            glGpuEnabled ? GLGPUCapture::Publish : nullptr);
        H2GLCapture::Settings glSettings;
        glSettings.unitsPerMetre = settings.worldUnitsPerMetre;
        glSettings.nearMetres = cameraSettings.nearMetres;
        glSettings.renderFovScale = cameraSettings.renderFovScale;
        glSettings.stereo = settings.stereoMode;
        glSettings.verifiedCenteredCamera = NativeCamera::Snapshot().centeredReplay;
        glSettings.contextChanged = [](LONG context) { inputContext = context; };
        installed =
            H2GLStartup::Finish([&] { return H2GLCapture::Install(selectedRenderer, glSettings, Log); },
                                [&] {
                                    if (settings.stereoMode && handsSettings.enabled) {
                                        NativeHands::Configure(handsSettings, Log, true);
                                        NativeWeapon::Install(weaponSettings, Log);
                                        NativeWeaponScale::Install(weaponModelScale, openGlRequested, Log);
                                    }
                                    if (settings.stereoMode)
                                        NativeInventory::Install(Log);
                                });
        if (installed)
            Log("H2 OpenGL stereo capture installed.");
        else
            Log("Experimental H2 OpenGL capture refused; original desktop renderer retained.");
    } else {
        const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto rendererBase = reinterpret_cast<std::uintptr_t>(selectedRenderer);
        const auto rendererBuild = H2RendererProfile::Identify(selectedRenderer);
        const auto read = [](std::uintptr_t at, auto& value) {
            SIZE_T got = 0;
            return at &&
                   ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), &value,
                                     sizeof value, &got) &&
                   got == sizeof value;
        };
        const auto executable = [](std::uintptr_t at) {
            MEMORY_BASIC_INFORMATION info{};
            if (!at || !VirtualQuery(reinterpret_cast<void*>(at), &info, sizeof info) ||
                info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
                return false;
            const DWORD access = info.Protect & 0xff;
            return access == PAGE_EXECUTE || access == PAGE_EXECUTE_READ ||
                   access == PAGE_EXECUTE_READWRITE || access == PAGE_EXECUTE_WRITECOPY;
        };
        std::uintptr_t device = 0;
        H2D3D8GameDevice::Witness witness;
        const auto deviceWait = GetTickCount();
        do {
            if (H2D3D8GameDevice::Resolve(image, rendererBase, rendererBuild, read, executable, device,
                                          &witness))
                break;
            if (witness.reason == H2D3D8GameDevice::Reason::UnknownProfile)
                break;
            Sleep(10);
        } while (workerRunning.load() && GetTickCount() - deviceWait < 2000);
        char deviceMessage[360];
        if (device)
            std::snprintf(deviceMessage, sizeof deviceMessage,
                          "D3D8 capture uses verified existing game device %p from %s renderer %p (scene %p, "
                          "parent depth %u); no probe device created.",
                          reinterpret_cast<void*>(device), H2RendererProfile::Name(rendererBuild),
                          reinterpret_cast<void*>(witness.renderer), reinterpret_cast<void*>(witness.scene),
                          witness.depth);
        else
            std::snprintf(deviceMessage, sizeof deviceMessage,
                          "D3D8 existing-device discovery unavailable: reason=%u system=%p scene=%p "
                          "renderer=%p table=%p draw=%p present=%p depth=%u; using hidden probe fallback.",
                          static_cast<unsigned>(witness.reason), reinterpret_cast<void*>(witness.system),
                          reinterpret_cast<void*>(witness.scene), reinterpret_cast<void*>(witness.renderer),
                          reinterpret_cast<void*>(witness.rendererTable),
                          reinterpret_cast<void*>(witness.draw), reinterpret_cast<void*>(witness.present),
                          witness.depth);
        Log(deviceMessage);
        if (device) {
            NativeVisibility::InstallCartridgeDraw(reinterpret_cast<IDirect3DDevice8*>(device));
            D3DPRESENT_PARAMETERS parameters{};
            if (read(witness.renderer + 0x136a, parameters)) {
                char message[240];
                std::snprintf(message, sizeof message,
                              "Native D3D8 swapchain: windowed=%u fullscreenInterval=0x%08lx flags=0x%08lx "
                              "size=%ux%u format=%u; DisableVSync requested=%u.",
                              parameters.Windowed ? 1u : 0u,
                              static_cast<unsigned long>(parameters.FullScreen_PresentationInterval),
                              static_cast<unsigned long>(parameters.Flags), parameters.BackBufferWidth,
                              parameters.BackBufferHeight, static_cast<unsigned>(parameters.BackBufferFormat),
                              disableDesktopVSync ? 1u : 0u);
                Log(message);
            }
        }
        const bool on12Renderer =
            GetProcAddress(GetModuleHandleW(L"d3d8.dll"), "H2On12RendererVersion") != nullptr;
        dxvkStereo = !on12Renderer && !std::strcmp(performanceRenderer, "DXVK");
        const bool dxvkGPU = dxvkGPURequested && dxvkStereo;
        const bool gpu = dxvkGPU || (on12GPURequested && on12Renderer);
        wgcSystem = wgcRequested && H2Wgc::IsSystemD3D8();
        D3D8GPU::Configure(gpu, dxvkGPU);
        if (on12Renderer)
            performanceRenderer = "On12";
        originalSystem = !std::strcmp(performanceRenderer, "Original") && H2Wgc::IsSystemD3D8();
        D3D8Capture::SetTransportCallbacks(gpu || dxvkStereo || wgcSystem || originalSystem ? OnTransportFrame
                                                                                            : nullptr,
                                           ResetGpuCapture, wgcSystem ? H2Wgc::Reset : nullptr);
        installed = D3D8Capture::Install(
            OnFrame, nullptr, OnFrameBoundary, nativeInstalled ? nullptr : OnTransform, nullptr, nullptr,
            experimentalBodySkin ? NativeSkin::Filter : nullptr, nullptr, OnPresentDevice, nullptr,
            reinterpret_cast<IDirect3DDevice8*>(device));
        if (installed && nativeInstalled) {
            if (H2D3D8Stereo::Install(image, rendererBase, rendererBuild))
                Log("D3D8 native same-update stereo installed.");
            else
                Log("D3D8 native same-update stereo seam unavailable.");
        }
    }
    if (installed && !openGlRequested)
        Log(nativeInstalled ? "D3D8 Present/Reset hooks installed (native camera owns matrices)."
                            : "D3D8 Present/Reset/SetTransform hooks installed (fallback steering).");
    else if (!openGlRequested) {
        char message[160];
        std::snprintf(message, sizeof(message), "D3D8 hook installation failed (HRESULT 0x%08lx).",
                      static_cast<unsigned long>(D3D8Capture::Snapshot().installResult));
        Log(message);
    }
    if (installed && settings.autoStart) {
        VRBridge::Request(true);
        Log("VR startup requested automatically.");
    }
    bool f9Down = false, f7Down = false;
    DWORD lastStatus = 0;
    long recenterAckSeen = VRBridge::RecenterAck();
    while (workerRunning.load()) {
        const bool capturing = VRBridge::Requested() || VRBridge::Ready() || settings.captureWithoutHost;
        if (openGlRequested)
            H2GLCapture::SetEnabled(capturing);
        else
            D3D8Capture::SetEnabled(capturing);
        for (int i = 0; i < 5 && workerRunning.load(); ++i) {
            DWORD foregroundPid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
            const bool focused = foregroundPid == GetCurrentProcessId();
            const bool f9 = focused && (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
            if (f9 && !f9Down) {
                const bool start = !VRBridge::Requested();
                VRBridge::Request(start);
                Log(start ? "F9: starting headset output." : "F9: stopping headset output.");
            }
            f9Down = f9;
            const bool f7 = focused && (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
            if (f7 && !f7Down && VRBridge::Ready()) {
                recenterAckSeen = VRBridge::RecenterAck();
                VRBridge::RequestRecenter();
                Log("F7: recenter requested.");
            }
            f7Down = f7;
            if (workerRunning.load())
                Sleep(10);
        }
        VRBridge::Tick();
        VRBridge::SetPanelSize(settings.panelWidthMm, settings.panelDistanceMm);
        if (VRBridge::RecenterAck() != recenterAckSeen) {
            recenterAckSeen = VRBridge::RecenterAck();
            Log("Recenter completed by the host.");
        }
        NativeCamera::ResearchTick();
        if (GetTickCount() - lastStatus > 1000) {
            WriteStatus(installed);
            lastStatus = GetTickCount();
        }
    }
    VRBridge::Request(false);
    VRBridge::Tick();
    NativeReloadAudio::Shutdown();
    WriteStatus(installed);
    if (logFile && logFile != stdout) {
        std::fclose(logFile);
        logFile = nullptr;
    }
}
DWORD WINAPI WorkerThread(LPVOID) {
    Worker();
    return 0;
}
} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(module, path, MAX_PATH);
        wchar_t* tail = wcsrchr(path, L'\\');
        if (tail) {
            *tail = 0;
            wcscpy(folder, path);
            wcscat(folder, L"\\");
        }
        workerRunning = true;
        HANDLE thread = CreateThread(nullptr, 0, WorkerThread, nullptr, 0, nullptr);
        if (thread)
            CloseHandle(thread);
    } else if (reason == DLL_PROCESS_DETACH)
        workerRunning = false;
    return TRUE;
}
