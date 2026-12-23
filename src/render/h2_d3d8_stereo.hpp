#pragma once
#include <atomic>
#include <cstring>
#include "MinHook.h"
#include "d3d8_capture.hpp"
#include "shared/h2_exe_profile.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "shared/h2_stereo_frame_clock.hpp"
#include "game/player/native_camera.hpp"

namespace H2D3D8Stereo {
enum class Pass { None, Left, Right };
struct Cycle {
    IDirect3DDevice8* device = nullptr;
    Pass pass = Pass::None;
    unsigned presents = 0;
    bool leftSuppressed = false, rightCaptured = false, rightPresented = false;
    NativeCamera::Frame left, right;
};
inline thread_local Cycle cycle;
using Render = void(__thiscall*)(void*);
inline Render original = nullptr;
inline std::uintptr_t renderReturn = 0, systemAddress = 0, rendererPresent = 0, animationAdvance = 0;
inline std::atomic<std::uint64_t> attempted{0}, completed{0}, suppressed{0}, dropped{0};

template <class T> bool Read(std::uintptr_t address, T& value) {
    SIZE_T bytes = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value,
                             sizeof value, &bytes) &&
           bytes == sizeof value;
}
inline bool PresentDesktop(IDirect3DDevice8* device, bool) {
    if (cycle.pass == Pass::None || cycle.device != device)
        return true;
    const auto frame = NativeCamera::CurrentFrame();
    const bool scene = frame.cameraApplied && frame.projectionApplied && frame.tracking.valid;
    ++cycle.presents;
    if (cycle.pass == Pass::Left && cycle.presents == 1 &&
        NativeCamera::PrepareRightEye(frame, cycle.right)) {
        cycle.leftSuppressed = true;
        cycle.left = frame;
        ++suppressed;
        // Advance the camera even when this pair encounters transport
        // backpressure. The desktop still receives the same eye.
        NativeCamera::Published();
        return false;
    }
    if (cycle.pass == Pass::Right && cycle.presents == 2)
        cycle.rightCaptured = scene && frame.eye == 1 && frame.pair == cycle.left.pair;
    return true;
}
inline void PresentFinished(IDirect3DDevice8* device, bool presented, bool succeeded) {
    if (cycle.pass == Pass::Right && cycle.device == device && cycle.presents == 2)
        cycle.rightPresented = presented && succeeded;
}
inline void __fastcall RenderHook(void* self, void*) {
    const auto renderer = reinterpret_cast<std::uintptr_t>(self);
    IDirect3DDevice8* device = nullptr;
    std::uintptr_t system = 0, active = 0, table = 0, method = 0;
    if (cycle.pass != Pass::None ||
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) != renderReturn || !VRBridge::Ready() ||
        !Read(systemAddress, system) || !Read(system + 0x170c, active) || active != renderer ||
        !Read(renderer, table) || !Read(table + 0x24, method) || method != rendererPresent ||
        !Read(renderer + 0x1366, device) || !device) {
        original(self);
        return;
    }
    H2StereoFrameClock::Pair clock(systemAddress, system, renderer, animationAdvance);
    if (!clock.Ready()) {
        original(self);
        return;
    }
    cycle.device = device;
    cycle.pass = Pass::Left;
    original(self);
    if (cycle.leftSuppressed) {
        ++attempted;
        if (cycle.presents == 1 && clock.BeginRightEye()) {
            cycle.pass = Pass::Right;
            NativeCamera::SetRenderEye(cycle.right);
            original(self);
            NativeCamera::RestoreRenderCamera(cycle.left);
        }
        if (cycle.rightCaptured && cycle.rightPresented && cycle.presents == 2)
            ++completed;
        else
            ++dropped;
    }
    cycle = {};
}
inline bool Install(std::uintptr_t image, std::uintptr_t module, H2RendererProfile::Build build) {
    const auto render = H2RendererProfile::Rva(build, 0x12a60);
    const auto present = H2RendererProfile::Rva(build, 0x3970);
    const auto advance = H2RendererProfile::Rva(build, 0x15e20);
    if (!render || !present || !advance || !module || !image || H2ExeProfile::CodeEndRva() == 0 ||
        !H2StereoFrameClock::VerifiedTail(module + render + 0x1b1, module + advance))
        return false;
    const auto call = image + (H2ExeProfile::IsSteam() ? 0x229f0 : 0x24204);
    constexpr unsigned char callPrefix[]{0x8b, 0x17, 0x8b, 0xcf, 0xff, 0x92, 0xa0, 0, 0, 0};
    constexpr unsigned char renderPrefix[]{0x53, 0x56, 0x8b, 0xf1, 0x8b, 0x08, 0x8a, 0x81, 0x97, 0x18, 0, 0};
    unsigned char actualCall[sizeof callPrefix]{}, actualRender[sizeof renderPrefix]{};
    if (!Read(call, actualCall) || std::memcmp(actualCall, callPrefix, sizeof callPrefix) ||
        !Read(module + render + 5, actualRender) ||
        std::memcmp(actualRender, renderPrefix, sizeof renderPrefix))
        return false;
    renderReturn = call + sizeof callPrefix;
    systemAddress = image + H2ExeProfile::Rva(0x2a8c64);
    rendererPresent = module + present;
    animationAdvance = module + advance;
    auto* target = reinterpret_cast<void*>(module + render);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&RenderHook), reinterpret_cast<void**>(&original)) !=
        MH_OK)
        return false;
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        original = nullptr;
        return false;
    }
    D3D8Capture::SetPresentPolicy(PresentDesktop, PresentFinished);
    return true;
}
} // namespace H2D3D8Stereo
