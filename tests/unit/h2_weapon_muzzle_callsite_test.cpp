#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "MinHook.h"
#include "game/player/native_camera_math.hpp"
#include "game/player/native_camera.hpp"
#include "game/player/native_hands.hpp"
#include "game/player/native_rig.hpp"
#include "game/interaction/native_optic.hpp"
#include "game/interaction/native_pair_equip.hpp"
#include "game/interaction/native_grip.hpp"
#include "game/interaction/native_weapon_scale.hpp"
#include <cstdio>
#include <cstdint>
using namespace NativeCameraMath;
namespace NativeCamera {
long InputContext() {
    return 0;
}
Stats Snapshot() {
    return {};
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return false;
}
} // namespace VRBridge
namespace NativeHands {
bool ReadTracking(Hands::TrackingFrame&) {
    return false;
}
bool GetVisualTargets(VisualTargets&) {
    return false;
}
} // namespace NativeHands
namespace NativeRig {
bool VisualSnapshot(VisualFrame&) {
    return false;
}
} // namespace NativeRig
namespace NativeOptic {
unsigned RifleHand(std::uintptr_t) {
    return 2;
}
bool Target(std::uintptr_t, std::uintptr_t, unsigned, Vec3&, float) {
    return false;
}
} // namespace NativeOptic
namespace NativePairEquip {
bool Install(Log) {
    return false;
}
} // namespace NativePairEquip
namespace NativeWorldItems {
bool CreateLooseRoundReserve(std::uintptr_t, std::uintptr_t, int) {
    return false;
}
std::uintptr_t MachineGunAmmoGeometry() {
    return 0;
}
} // namespace NativeWorldItems
namespace NativeGrip {
bool IsPistolOwned(std::uintptr_t, unsigned) {
    return false;
}
bool IsFirearmOwned(std::uintptr_t, unsigned) {
    return false;
}
} // namespace NativeGrip
namespace NativeGrip {
bool ForegripInReach(std::uintptr_t, const NativeHands::VisualTargets&, unsigned) {
    return false;
}
} // namespace NativeGrip
namespace NativeWeaponScale {
float AppliedFactor(std::uintptr_t) {
    return 1.f;
}
bool Marker(std::uintptr_t, Vec3&) {
    return false;
}
bool ReloadMount(std::uintptr_t, unsigned, std::uint64_t, CameraPose&) {
    return false;
}
bool RenderedGrip(std::uintptr_t, CameraPose&, float&) {
    return false;
}
bool GripModel(std::uintptr_t, float, H2FirearmGrip::Model&) {
    return false;
}
} // namespace NativeWeaponScale
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_QueueEnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_ApplyQueued() {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_DisableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" {
void* H2MuzzleFixtureHook();
void H2MuzzleFixtureSet(bool, std::uintptr_t, const Vec3*, const Vec3*, float);
std::uint64_t H2MuzzleFixtureApplied();
extern void* H2ScaledMuzzleTrampoline;
void* gMuzzleHook = nullptr;
float gMuzzle[3]{}, gXmmSeed[4] = {1.25f, -3.5f, 8.f, 4.f}, gXmmAfter[4]{}, gX87 = 0;
std::uint32_t gFlags = 0, gEsi = 0, gEdx = 0, gEbx = 0, gEdi = 0;
}
extern "C" __attribute__((naked)) void FixtureMuzzleDone() {
    __asm__ __volatile__(
        "pushfl\n\tpopl %eax\n\tmovl %eax,_gFlags\n\tmovl %esi,_gEsi\n\tmovl %edx,_gEdx\n\t"
        "movl %ebx,_gEbx\n\tmovl %edi,_gEdi\n\tmovups %xmm0,_gXmmAfter\n\tfstps _gX87\n\t"
        "movl 0x14(%esp),%eax\n\tmovl %eax,_gMuzzle\n\tmovl 0x18(%esp),%eax\n\tmovl %eax,_gMuzzle+4\n\t"
        "movl 0x1c(%esp),%eax\n\tmovl %eax,_gMuzzle+8\n\taddl $0x40,%esp\n\t"
        "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret\n\t");
}
extern "C" __attribute__((naked)) void FixtureMuzzleRun(std::uintptr_t, const Vec3*) {
    __asm__ __volatile__(
        "pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\tsubl $0x40,%esp\n\t"
        "movl 0x54(%esp),%esi\n\tmovl 0x58(%esp),%edx\n\t"
        "movl (%edx),%eax\n\tmovl %eax,0x14(%esp)\n\tmovl 4(%edx),%eax\n\tmovl %eax,0x18(%esp)\n\t"
        "movl 8(%edx),%eax\n\tmovl %eax,0x1c(%esp)\n\tmovl $0x12345678,%ebx\n\tmovl $0x87654321,%edi\n\t"
        "movups _gXmmSeed,%xmm0\n\tfld1\n\tstc\n\tjmp *_gMuzzleHook\n\t");
}
int main() {
    const Vec3 muzzle{10, 20, 30}, pivot{2, 4, 6}, unexpected{12, 20, 30};
    const std::uintptr_t weapon = 0x1234;
    gMuzzleHook = H2MuzzleFixtureHook();
    H2ScaledMuzzleTrampoline = reinterpret_cast<void*>(&FixtureMuzzleDone);
    H2MuzzleFixtureSet(true, weapon, &muzzle, &pivot, 1.5f);
    FixtureMuzzleRun(weapon, &muzzle);
    bool success = gMuzzle[0] == 14 && gMuzzle[1] == 28 && gMuzzle[2] == 42 &&
                   H2MuzzleFixtureApplied() == 1 && gEsi == weapon &&
                   gEdx == reinterpret_cast<std::uintptr_t>(&muzzle) && gEbx == 0x12345678 &&
                   gEdi == 0x87654321 && (gFlags & 1) && gX87 == 1.f;
    for (unsigned i = 0; i < 4; ++i)
        success = success && gXmmAfter[i] == gXmmSeed[i];
    if (!success) {
        std::fprintf(
            stderr,
            "FAIL scaled muzzle or register/FPU preservation: %f %f %f, count=%llu, flags=%x, x87=%f\n",
            gMuzzle[0], gMuzzle[1], gMuzzle[2], (unsigned long long)H2MuzzleFixtureApplied(), gFlags, gX87);
        return 1;
    }
    FixtureMuzzleRun(weapon + 1, &muzzle);
    if (gMuzzle[0] != 10 || H2MuzzleFixtureApplied() != 1) {
        std::fprintf(stderr, "FAIL foreign item\n");
        return 1;
    }
    FixtureMuzzleRun(weapon, &unexpected);
    if (gMuzzle[0] != 12 || H2MuzzleFixtureApplied() != 1) {
        std::fprintf(stderr, "FAIL stale native origin\n");
        return 1;
    }
    H2MuzzleFixtureSet(false, weapon, &muzzle, &pivot, 1.5f);
    FixtureMuzzleRun(weapon, &muzzle);
    if (gMuzzle[0] != 10 || H2MuzzleFixtureApplied() != 1) {
        std::fprintf(stderr, "FAIL inactive context\n");
        return 1;
    }
    std::printf("H2 scaled projectile callsite: 4 cases passed with register/FPU preservation.\n");
}
