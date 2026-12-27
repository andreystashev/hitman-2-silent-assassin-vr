#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "MinHook.h"
#include "game/player/native_camera.hpp"
#include "game/interaction/native_weapon_scale.hpp"
#include "game/interaction/native_world_items.hpp"
#include "game/player/native_hands.hpp"
#include "game/player/native_rig.hpp"
#include "game/player/native_visibility.hpp"
#include "render/h2_renderer_backend.hpp"
#include <cstdio>
#include <cstring>
#include <cmath>
extern "C" {
void* H2WeaponScaleFixtureHook();
void* H2WeaponScaleRigidFixtureHook(bool);
void* H2WeaponScaleSetterFixtureHook(void*);
extern void* H2WeaponScaleContinue;
extern void* H2WeaponScaleRigidContinue;
void* gHook = nullptr;
}
namespace NativeCamera {
long InputContext() {
    return 0;
}
Stats Snapshot() {
    return {};
}
Frame CurrentFrame() {
    return {};
}
} // namespace NativeCamera
namespace NativeInventory {
bool Active() {
    return false;
}
} // namespace NativeInventory
namespace NativeRig {
bool VisualSnapshot(VisualFrame&) {
    return false;
}
} // namespace NativeRig
namespace NativeGrip {
float UnitsPerMetre() {
    return 100.f;
}
bool SupportSocket(std::uintptr_t, NativeCameraMath::CameraPose&, unsigned*) {
    return false;
}
bool IsMeleeOwned(std::uintptr_t, unsigned) {
    return false;
}
} // namespace NativeGrip
namespace NativeHands {
bool GetVisualTargets(VisualTargets&) {
    return false;
}
} // namespace NativeHands
namespace NativeWorldItems {
unsigned SupplyGripMask() {
    return 0;
}
unsigned HeldVisualPropMask() {
    return 0;
}
bool ReadHeldVisualProp(unsigned, HeldVisualProp&) {
    return false;
}
} // namespace NativeWorldItems
namespace NativeVisibility {
bool SelectCartridgeDraw(std::uintptr_t, std::uintptr_t) {
    return false;
}
void MarkMagazineDraw() {
}
void MarkOpaqueAmmoDraw(std::uintptr_t) {
}
} // namespace NativeVisibility
namespace VRBridge {
bool Ready() {
    return false;
}
LONG RecenterAck() {
    return 0;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_DisableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_QueueEnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_ApplyQueued() {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
using namespace NativeCameraMath;
namespace {
CameraPose observed;
Vec3 observedPosition;
void* observedScene = nullptr;
void* observedPose = nullptr;
float first = 0, second = 0;
unsigned calls = 0;
} // namespace
extern "C" void __attribute__((thiscall)) FixtureSetter(void* scene, const CameraPose* pose, const Vec3* pos,
                                                        float a, float b) {
    observedScene = scene;
    observedPose = const_cast<CameraPose*>(pose);
    observed = *pose;
    observedPosition = *pos;
    first = a;
    second = b;
    ++calls;
}
extern "C" __attribute__((naked)) void FixtureDone() {
    __asm__ __volatile__("popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret\n\t");
}
extern "C" __attribute__((naked)) void FixtureRun(void*, void*) {
    __asm__ __volatile__("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                         "movl 20(%esp),%ecx\n\tmovl %ecx,%ebp\n\tmovl 24(%esp),%esi\n\tmovl (%ecx),%edx\n\t"
                         "pushl $0x40a00000\n\tpushl $0x40400000\n\tleal 0x24(%esi),%eax\n\tpushl "
                         "%eax\n\tpushl %esi\n\tjmp *_gHook\n\t");
}
extern "C" __attribute__((naked)) void FixtureRigidD3D(void*, void*) {
    __asm__ __volatile__("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                         "movl 20(%esp),%ebx\n\tmovl 24(%esp),%edi\n\tmovl (%ebx),%eax\n\tmovl %ebx,%ecx\n\t"
                         "pushl $0x40a00000\n\tpushl $0x40400000\n\tleal 0x24(%edi),%edx\n\tpushl "
                         "%edx\n\tpushl %edi\n\tjmp *_gHook\n\t");
}
extern "C" __attribute__((naked)) void FixtureRigidGL(void*, void*) {
    __asm__ __volatile__("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                         "movl 20(%esp),%ebp\n\tmovl 24(%esp),%edi\n\tmovl (%ebp),%edx\n\tmovl %ebp,%ecx\n\t"
                         "pushl $0x40a00000\n\tpushl $0x40400000\n\tleal 0x24(%edi),%eax\n\tpushl "
                         "%eax\n\tpushl %edi\n\tjmp *_gHook\n\t");
}
int main() {
    void* table[0x120 / 4 + 1]{};
    table[0x120 / 4] = reinterpret_cast<void*>(&FixtureSetter);
    void* scene = table;
    CameraPose draw;
    draw.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    draw.position = {4, 2, 6};
    const auto original = draw;
    gHook = H2WeaponScaleFixtureHook();
    H2WeaponScaleContinue = reinterpret_cast<void*>(&FixtureDone);
    FixtureRun(&scene, &draw);
    const bool success =
        calls == 1 && observedScene == &scene && observedPose != &draw &&
        std::fabs(observed.basis.right.x - 1.5f) < .0001f && std::fabs(observedPosition.x - 4.f) < .0001f &&
        std::fabs(observedPosition.z - 6.f) < .0001f && first == 3.f && second == 5.f &&
        std::memcmp(&draw, &original, sizeof draw) == 0 && NativeWeaponScale::Snapshot().applied == 1;
    if (!success) {
        std::fprintf(
            stderr,
            "FAIL calls=%u scene=%d pose=%d right=%f pos=%f,%f floats=%f,%f original=%d applied=%llu\n",
            calls, observedScene == &scene, observedPose != &draw, observed.basis.right.x, observedPosition.x,
            observedPosition.z, first, second, std::memcmp(&draw, &original, sizeof draw) == 0,
            (unsigned long long)NativeWeaponScale::Snapshot().applied);
        return 1;
    }
    H2WeaponScaleRigidContinue = reinterpret_cast<void*>(&FixtureDone);
    gHook = H2WeaponScaleRigidFixtureHook(false);
    FixtureRigidD3D(&scene, &draw);
    gHook = H2WeaponScaleRigidFixtureHook(true);
    FixtureRigidGL(&scene, &draw);
    if (calls != 3 || observedScene != &scene || observedPose == &draw ||
        std::fabs(observed.basis.right.x - 1.5f) > .0001f || observedPosition.x != 4.f ||
        observedPosition.z != 6.f || first != 3.f || second != 5.f ||
        std::memcmp(&draw, &original, sizeof draw) || NativeWeaponScale::Snapshot().applied != 3 ||
        NativeWeaponScale::Snapshot().rigidCalls != 2) {
        std::fprintf(stderr, "FAIL rigid D3D/GL wrapper arguments or callsite registers\n");
        return 1;
    }
    using Setter = void(__attribute__((thiscall))*)(void*, const CameraPose*, const Vec3*, float, float);
    const auto common =
        reinterpret_cast<Setter>(H2WeaponScaleSetterFixtureHook(reinterpret_cast<void*>(&FixtureSetter)));
    common(&scene, &draw, &draw.position, 7.f, 11.f);
    if (calls != 4 || observedScene != &scene || observedPose == &draw ||
        std::fabs(observed.basis.right.x - 1.5f) > .0001f || observedPosition.x != 4.f ||
        observedPosition.z != 6.f || first != 7.f || second != 11.f ||
        std::memcmp(&draw, &original, sizeof draw) || NativeWeaponScale::Snapshot().applied != 4 ||
        NativeWeaponScale::Snapshot().setterCalls != 1) {
        std::fprintf(stderr, "FAIL common setter four-argument ABI or private transform\n");
        return 1;
    }
    // Some engine callers supply a standalone basis and a separate position;
    // these are valid setter inputs but cannot prove a mesh draw's ownership.
    Vec3 separate{20, 30, 40};
    common(&scene, &draw, &separate, 13.f, 17.f);
    if (calls != 5 || observedScene != &scene || observedPose != &draw || observedPosition.x != 20.f ||
        first != 13.f || second != 17.f || NativeWeaponScale::Snapshot().applied != 4) {
        std::fprintf(stderr, "FAIL unrelated setter arguments were changed\n");
        return 1;
    }
    std::printf("H2 weapon scale: three callsite wrappers and common four-argument x86 setter passed.\n");
}
