#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "h2_gl_capture.hpp"
#include "game/player/native_camera.hpp"
#include "game/interaction/native_inventory.hpp"
#include "game/vr_bridge.hpp"
#include "h2_renderer_backend.hpp"
#include "shared/h2_exe_profile.hpp"
#include "h2_nightvision_pass.hpp"
#include "shared/h2_stereo_frame_clock.hpp"
#include "game/ui/h2_main_menu_layout.hpp"
#include "MinHook.h"
#include <atomic>
#include <cmath>
#include <cstring>

static_assert(sizeof(void*) == 4, "H2 GL adapter requires the x86 game process");
namespace H2GLCapture {
namespace {
Settings settings;
std::atomic<bool> configured{false};
std::uint64_t frameSerial = 1;
using Render = void(__thiscall*)(void*);
Render originalRender = nullptr;
std::uintptr_t renderReturn = 0, systemAddress = 0, animationAdvance = 0;
struct RenderPass {
    std::uintptr_t renderer = 0, camera = 0;
};
thread_local RenderPass nativePass;
thread_local DWORD retryAt = 0;
template <class T> bool Read(std::uintptr_t address, T& value) {
    SIZE_T bytes = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value,
                             sizeof value, &bytes) &&
           bytes == sizeof value;
}
template <std::size_t N> bool Matches(std::uintptr_t address, const unsigned char (&expected)[N]) {
    unsigned char actual[N]{};
    return Read(address, actual) && !std::memcmp(actual, expected, N);
}
bool Prepare(OpenGLCapture::View& view) {
    if (!configured || !VRBridge::Ready())
        return false;
    const auto frame = NativeCamera::CurrentFrame();
    auto context = NativeCamera::InputContext();
    if (context == VRIPC::kInputUnknown)
        context = VRIPC::kInputMenu;
    const bool optic = context == VRIPC::kInputOptic || context == VRIPC::kInputBinocular;
    const auto tick = GetTickCount();
    view.rasterOnly = context == VRIPC::kInputSuspended;
    const bool carousel = context == VRIPC::kInputInventory && NativeInventory::Active();
    view.scene = settings.stereo && (context == VRIPC::kInputGame || carousel ||
                                     (context == VRIPC::kInputCinematic && frame.firstPersonSequence));
    if (view.scene && (!frame.cameraApplied || !frame.tracking.valid)) {
        // A native dialog camera need not increment the CutSequence counter.
        // It renders live 3D after the player camera stops running. Match the
        // D3D path's 250ms gameplay lease rather than freezing forever behind
        // the raster-only loading guard. A player camera still calling while
        // HMD tracking is lost keeps renewing the lease and cannot fall back.
        const auto playerTick = NativeCamera::GameplayCameraTick();
        const bool playerCameraRecent = playerTick && tick - playerTick <= 250;
        const bool nativeView = !playerCameraRecent && VRBridge::HeadPose().valid;
        view.scene = false;
        view.rasterOnly = !nativeView;
        context = nativeView ? VRIPC::kInputCinematic : VRIPC::kInputSuspended;
    }
    VRBridge::SetInputContext(context);
    if (settings.contextChanged)
        settings.contextChanged(context);
    view.unitsPerMetre = settings.unitsPerMetre;
    view.nearUnits = settings.nearMetres * settings.unitsPerMetre;
    for (unsigned eye = 0; eye < 2; ++eye) {
        auto& metadata = view.eyes[eye];
        metadata.tick = tick;
        metadata.poseValid = view.scene ? VRIPC::kSceneFrame : optic ? VRIPC::kScopeFrame : VRIPC::kUiFrame;
        if (!view.scene)
            continue;
        if (!VRBridge::EyeConfig(eye, view.offsets[eye], metadata.fov))
            return false;
        for (float& side : metadata.fov)
            side *= settings.renderFovScale;
        metadata.frameId = frameSerial * 2 + eye;
        std::memcpy(metadata.headOrientation, frame.tracking.orientation, sizeof metadata.headOrientation);
        std::memcpy(metadata.headPosition, frame.tracking.position, sizeof metadata.headPosition);
    }
    return true;
}
bool MainNativeCamera() {
    std::uintptr_t camera = 0;
    return nativePass.renderer && Read(nativePass.renderer + 0x2f, camera) && camera == nativePass.camera;
}
bool NativeInventoryCamera() {
    std::uintptr_t camera = 0;
    return nativePass.renderer && Read(nativePass.renderer + 0x2f, camera) &&
           NativeInventory::IsPreviewCamera(camera);
}
void __fastcall RenderHook(void* self, void*) {
    auto* const caller = __builtin_return_address(0);
    const auto renderer = reinterpret_cast<std::uintptr_t>(self);
    if (nativePass.renderer || reinterpret_cast<std::uintptr_t>(caller) != renderReturn ||
        !VRBridge::Ready() || (retryAt && static_cast<LONG>(GetTickCount() - retryAt) < 0)) {
        originalRender(self);
        return;
    }
    std::uintptr_t system = 0, active = 0;
    OpenGLCapture::View view;
    NativeCamera::Frame eyes[2];
    const auto center = NativeCamera::CurrentFrame();
    if (!Read(systemAddress, system) || !system || !Read(system + 0x170c, active) || active != renderer ||
        !center.cameraApplied || !Prepare(view) || !view.scene ||
        !NativeCamera::PrepareOpenGLEyes(center, view.offsets, view.eyes, eyes)) {
        originalRender(self);
        return;
    }
    H2StereoFrameClock::Pair clock(systemAddress, system, renderer, animationAdvance);
    if (!clock.Ready() || !OpenGLCapture::BeginNativePair(view)) {
        originalRender(self);
        return;
    }
    retryAt = 0;
    nativePass = {renderer, center.renderCamera};
    NativeCamera::SetRenderEye(eyes[0]);
    originalRender(self);
    if (OpenGLCapture::NativeLeftReady() && clock.BeginRightEye()) {
        OpenGLCapture::BeginNativeRightEye();
        NativeCamera::SetRenderEye(eyes[1]);
        originalRender(self);
    }
    nativePass = {};
    NativeCamera::RestoreRenderCamera(center);
    if (!OpenGLCapture::EndNativePair())
        retryAt = GetTickCount() + 1000;
}
bool InstallNativeStereo(HMODULE renderer) {
    const auto module = reinterpret_cast<std::uintptr_t>(renderer);
    const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!H2ExeProfile::CodeEndRva())
        return false;
    const auto call = image + (H2ExeProfile::IsSteam() ? 0x229f0 : 0x24204);
    constexpr unsigned char engineCall[]{0x8b, 0x17, 0x8b, 0xcf, 0xff, 0x92, 0xa0, 0, 0, 0};
    // The render-only virtual resets renderer counters and jumps to the scene dispatcher.
    constexpr unsigned char renderEntry[]{0x33, 0xc0, 0x89, 0x81, 0x40, 0x11, 0,    0,    0x89, 0x81,
                                          0x44, 0x11, 0,    0,    0xe9, 0x6d, 0x58, 0xff, 0xff};
    constexpr unsigned char afterFinish[]{0x8b, 0x8e, 0xde, 0x11, 0, 0, 0x51, 0xff, 0x15};
    constexpr auto renderRva = 0x17ee0, finishReturnRva = 0x3868, animationAdvanceRva = 0x10b20;
    if (!Matches(call, engineCall) || !Matches(module + renderRva, renderEntry) ||
        !Matches(module + finishReturnRva, afterFinish) ||
        !H2StereoFrameClock::VerifiedTail(module + 0xd911, module + animationAdvanceRva))
        return false;
    renderReturn = call + sizeof engineCall;
    systemAddress = image + H2ExeProfile::Rva(0x2a8c64);
    animationAdvance = module + animationAdvanceRva;
    auto* target = reinterpret_cast<void*>(module + renderRva);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&RenderHook),
                      reinterpret_cast<void**>(&originalRender)) != MH_OK)
        return false;
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        originalRender = nullptr;
        return false;
    }
    OpenGLCapture::SetNativeStereo(MainNativeCamera, module + finishReturnRva, NativeInventoryCamera);
    return true;
}
bool Publish(unsigned eye, const VRIPC::EyeMetadata& metadata, const std::uint8_t* pixels) {
    if (metadata.poseValid == VRIPC::kUiFrame && NativeCamera::StockMenuPanel()) {
        auto panel = metadata;
        H2MainMenuLayout::Frame(panel, pixels, metadata.stride);
        return VRBridge::Publish(eye, panel, pixels, metadata.stride, true);
    }
    return VRBridge::Publish(eye, metadata, pixels, metadata.stride, true);
}
void Boundary() {
    ++frameSerial;
    if (!frameSerial)
        ++frameSerial;
    NativeCamera::Boundary();
}
} // namespace
bool SupportedRenderer(HMODULE renderer) {
    return H2RendererBackend::VerifyOpenGL(renderer);
}
bool Install(HMODULE renderer, const Settings& requested, Log log) {
    if (configured || !requested.verifiedCenteredCamera || !std::isfinite(requested.unitsPerMetre) ||
        requested.unitsPerMetre <= 0 || !std::isfinite(requested.nearMetres) || requested.nearMetres <= 0 ||
        !std::isfinite(requested.renderFovScale) || requested.renderFovScale <= 0 ||
        !SupportedRenderer(renderer))
        return false;
    settings = requested;
    frameSerial = 1;
    configured = true;
    H2NightvisionPass::Install(log);
    if (!OpenGLCapture::Install(renderer, Prepare, Publish, Boundary, log, H2NightvisionPass::Active)) {
        configured = false;
        return false;
    }
    if (InstallNativeStereo(renderer) && log)
        log("OpenGL native stereo installed: render both eyes in the same game update.");
    return true;
}
void SetEnabled(bool enabled) {
    OpenGLCapture::SetEnabled(enabled);
}
OpenGLCapture::Stats Snapshot() {
    return OpenGLCapture::Snapshot();
}
} // namespace H2GLCapture
