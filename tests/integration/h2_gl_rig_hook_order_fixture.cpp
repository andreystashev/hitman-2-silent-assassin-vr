// Standalone verification of the 0.9 GL initialization conflict. It loads
// the game renderer only into this test process, never the game process.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "MinHook.h"
#include "render/h2_renderer_backend.hpp"
#include "render/gl_capture.hpp"
#include <cstdio>
#include <vector>

namespace Fixture {
HMODULE executable = nullptr, rendererModule = nullptr;
HMODULE Module(LPCWSTR name) {
    return name ? rendererModule : executable;
}
} // namespace Fixture
// Only the production AIM installer sees these private module handles.
// All renderer hashing/verification uses the real mapped original DLL.
#define GetModuleHandleW Fixture::Module
#include "game/player/h2_native_aim_pose.cpp"
#undef GetModuleHandleW

namespace NativeCamera {
Frame CurrentFrame() {
    return {};
}
Stats Snapshot() {
    return {};
}
long InputContext() {
    return VRIPC::kInputGame;
}
} // namespace NativeCamera
namespace NativeHands {
bool GetVisualTargets(VisualTargets&) {
    return false;
}
} // namespace NativeHands
namespace NativeGrip {
bool IsLongGunOwned(std::uintptr_t) {
    return false;
}
bool IsPistolOwned(std::uintptr_t, unsigned) {
    return false;
}
} // namespace NativeGrip
namespace VRBridge {
bool Ready() {
    return true;
}
long RecenterAck() {
    return 0;
}
} // namespace VRBridge

namespace {
void* original = nullptr;
void __cdecl DummyDetour() {
}
bool Prepare(OpenGLCapture::View&) {
    return false;
}
bool Publish(unsigned, const VRIPC::EyeMetadata&, const std::uint8_t*) {
    return false;
}
void Boundary() {
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    if (argc != 2)
        return 1;
    const auto module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!module)
        return 2;
    if (!H2RendererBackend::VerifyOpenGL(module))
        return 3;
    std::vector<unsigned char> executableImage(0x260000);
    Fixture::executable = reinterpret_cast<HMODULE>(executableImage.data());
    Fixture::rendererModule = module;
    const auto executableBase = reinterpret_cast<std::uintptr_t>(Fixture::executable);
    const unsigned char getter[] = {0x8b, 0x41, 0x5c, 0xc3};
    const unsigned char aimGetter[] = {0x8a, 0x81, 0x5e, 0x12, 0, 0, 0x84, 0xc0};
    std::memcpy(executableImage.data() + 0x7c610, getter, sizeof getter);
    std::memcpy(executableImage.data() + 0x11e670, aimGetter, sizeof aimGetter);
    const auto method = executableBase + 0x11e670;
    std::memcpy(executableImage.data() + 0x258b60 + 0x470, &method, sizeof method);
    // Real H2 GL import capture may be installed while the rig signature is
    // still pristine; its IAT edits do not invalidate backend verification.
    if (!OpenGLCapture::Install(module, Prepare, Publish, Boundary, nullptr) ||
        !H2RendererBackend::VerifyOpenGL(module))
        return 8;
    const auto target =
        reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(module) + H2RendererBackend::OpenGL.bones);
    if (MH_Initialize() != MH_OK ||
        MH_CreateHook(target, reinterpret_cast<void*>(&DummyDetour), &original) != MH_OK ||
        MH_EnableHook(target) != MH_OK)
        return 4;
    if (H2RendererBackend::VerifyOpenGL(module))
        return 5;
    if (H2NativeAimPose::Install(true, nullptr))
        return 9;
    if (MH_DisableHook(target) != MH_OK || !H2RendererBackend::VerifyOpenGL(module))
        return 6;
    // The fixed order installs AIM while the rig signature is pristine.
    // This executes the production installer, including all three real GL
    // descriptor/local hook signatures and the original-clavicle evaluator.
    if (!H2NativeAimPose::Install(true, nullptr) ||
        evaluateLocal != reinterpret_cast<EvaluateLocal>(reinterpret_cast<std::uintptr_t>(module) +
                                                         glEvaluation.evaluate) ||
        quaternionBasis != reinterpret_cast<QuaternionBasis>(reinterpret_cast<std::uintptr_t>(module) +
                                                             glEvaluation.quaternion))
        return 10;
    if (MH_RemoveHook(target) != MH_OK || MH_Uninitialize() != MH_OK)
        return 7;
    FreeLibrary(module);
    std::puts("H2 GL production AIM installation: after rig refused; before rig passes with "
              "original-clavicle recovery");
    return 0;
}
