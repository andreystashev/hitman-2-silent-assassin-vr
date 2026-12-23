#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "MinHook.h"
#include "game/interaction/native_weapon.hpp"
#include "game/player/native_camera.hpp"
#include "game/player/native_hands.hpp"
#include "game/player/native_rig.hpp"
#include "game/interaction/native_optic.hpp"
#include "game/interaction/native_pair_equip.hpp"
#include "game/interaction/native_grip.hpp"
#include "game/interaction/native_weapon_scale.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace NativeCameraMath;
namespace {
std::uintptr_t image = 0, player = 0, items[2]{}, aligns[2]{};
NativeHands::VisualTargets tracking;
NativeRig::VisualFrame rig;
Hands::TrackingFrame input;
CameraPose roots[2];
bool ready = true, tracked = true, rigged = true, firearms[2] = {true, true}, swapDuringRoot = false,
     sharedPistol = false;
bool rawInput = false, nativeBusy = true;
unsigned starts[2]{}, stops[2]{}, nativeTargets[2]{};
unsigned trackingReads = 0, rigReads = 0;
long context = VRIPC::kInputGame;
unsigned checks = 0;
void Check(bool ok, const char* message) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
std::uintptr_t __fastcall Resolve(void*, void*, std::uint32_t ref) {
    return ref == 100   ? items[0]
           : ref == 101 ? items[1]
           : ref == 200 ? aligns[0]
           : ref == 201 ? aligns[1]
                        : 0;
}
void __fastcall Root(void* self, void*, Basis* basis, Vec3* position) {
    const auto side = reinterpret_cast<std::uintptr_t>(self) == items[0] ? 0u : 1u;
    *basis = roots[side].basis;
    *position = roots[side].position;
    if (swapDuringRoot && side == 0)
        Put(player + 0x30C + 0x51, std::uint32_t(101));
}
unsigned ItemSide(void* item) {
    return reinterpret_cast<std::uintptr_t>(item) == items[0] ? 0u : 1u;
}
void __fastcall Start(void* item, void*) {
    ++starts[ItemSide(item)];
    const auto at = reinterpret_cast<std::uintptr_t>(item);
    Put(at + 0xF1, std::uint8_t(1));
    Put(at + 0xF2, std::uint8_t(1));
}
void __fastcall Stop(void* item, void*) {
    ++stops[ItemSide(item)];
    const auto at = reinterpret_cast<std::uintptr_t>(item);
    Put(at + 0xF1, std::uint8_t(0));
    Put(at + 0xF2, std::uint8_t(0));
}
void __fastcall Target(void* item, void*, const Vec3*) {
    ++nativeTargets[ItemSide(item)];
}
bool __fastcall Busy(void*, void*, int) {
    return nativeBusy;
}
void Jump(std::uintptr_t at, void* function) {
    *reinterpret_cast<unsigned char*>(at) = 0xE9;
    Put(at + 1, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(function) - at - 5));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 5);
}
void Hand(unsigned side, std::uint32_t ref, bool active = true) {
    const auto at = player + (side ? 0x374 : 0x30C);
    Put(at, std::uint32_t(image + 0x24ADEC));
    Put(at + 0x56, std::uint32_t(side ? 21 : 17));
    Put(at + 0x55, std::uint8_t(active));
    Put(at + 0x51, ref);
}
bool Near(float a, float b) {
    return std::fabs(a - b) < .001f;
}
} // namespace
namespace NativeCamera {
long InputContext() {
    return context;
}
Stats Snapshot() {
    Stats s;
    s.player = player;
    return s;
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return ready;
}
} // namespace VRBridge
namespace NativeHands {
bool ReadTracking(Hands::TrackingFrame& out) {
    out = input;
    return rawInput;
}
bool GetVisualTargets(VisualTargets& out) {
    ++trackingReads;
    out = tracking;
    return tracked;
}
} // namespace NativeHands
namespace NativeRig {
bool VisualSnapshot(VisualFrame& out) {
    ++rigReads;
    out = rig;
    return rigged;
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
bool ForegripInReach(std::uintptr_t, const NativeHands::VisualTargets&, unsigned) {
    return false;
}
bool IsPistolOwned(std::uintptr_t owner, unsigned side) {
    return owner == player && side == 0 && sharedPistol;
}
bool IsFirearmOwned(std::uintptr_t owner, unsigned side) {
    return owner == player && side < 2 && firearms[side];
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
extern "C" void H2AimFixtureSet(std::uintptr_t);
extern "C" void H2AimFixtureCachedLeft(const NativeWeapon::AimTarget*);
extern "C" bool H2ReloadFireFixtureAllowed(std::uintptr_t, std::uintptr_t, unsigned);
extern "C" void H2ReloadFireFixtureUpdate(std::uintptr_t, const Hands::TrackingFrame*, bool);
extern "C" void H2ReloadFireFixtureStop(std::uintptr_t);
int main() {
    const auto memory = VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    Check(memory != nullptr, "isolated engine fixture allocation");
    image = reinterpret_cast<std::uintptr_t>(memory);
    std::array<unsigned char, 0x1400> playerBytes{};
    std::array<std::array<unsigned char, 0x800>, 2> itemBytes{}, alignBytes{}, geometryBytes{},
        metadataBytes{};
    player = reinterpret_cast<std::uintptr_t>(playerBytes.data());
    Put(player, std::uint32_t(image + 0x258B60));
    Put(player + 0x11F0, std::uint32_t(1));
    const auto system = image + 0x280000, db = image + 0x281000;
    Put(image + 0x2A8C64, system);
    Put(system + 0x98, db);
    Put(db + 4, db);
    Jump(image + 0x24330, reinterpret_cast<void*>(&Resolve));
    Jump(image + 0x738E0, reinterpret_cast<void*>(&Root));
    const auto table = image + 0x21000;
    Put(table + 0x304, image + 0x76FA0);
    tracking.player = rig.player = player;
    for (unsigned side = 0; side < 2; ++side) {
        items[side] = reinterpret_cast<std::uintptr_t>(itemBytes[side].data());
        aligns[side] = reinterpret_cast<std::uintptr_t>(alignBytes[side].data());
        const auto geometry = reinterpret_cast<std::uintptr_t>(geometryBytes[side].data());
        const auto metadata = reinterpret_cast<std::uintptr_t>(metadataBytes[side].data());
        Put(items[side], table);
        Put(items[side] + 0xC, metadata);
        Put(metadata + 0x23, std::uint32_t(0x1007D2));
        Put(items[side] + 0xAB, std::uint32_t(200 + side));
        Put(items[side] + 0x96, 5);
        Put(aligns[side] + 8, geometry);
        Put(geometry + 0x24, Vec3{0, 0, 10});
        Hand(side, 100 + side);
        roots[side].basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
        roots[side].position = {side ? 20.f : -20.f, 130, 0};
        rig.arm[side].wrist.basis = {{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        rig.arm[side].wrist.position = roots[side].position;
        tracking.active[side] = rig.arm[side].active = rig.arm[side].holding = true;
    }
    H2AimFixtureSet(image);
    const auto originalItems = itemBytes;
    NativeWeapon::AimFrame first, current;
    Check(NativeWeapon::SnapshotTargets(first) && first.hand[0].active && first.hand[1].active &&
              first.hand[0].weapon == items[0] && first.hand[1].weapon == items[1] &&
              Near(first.hand[0].muzzle.x, -20) && Near(first.hand[1].muzzle.x, 20) &&
              Near(first.hand[0].direction.z, 1) && Near(first.hand[1].direction.z, 1),
          "two idle firearms publish independent current rays before any target or fire callback");
    Check(trackingReads == 1 && rigReads == 1,
          "both hands use one published tracking and solved-rig snapshot");
    rig.arm[0].wrist.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    roots[0].position.x = -30;
    Check(NativeWeapon::SnapshotTargets(current) && Near(current.hand[0].muzzle.x, -30) &&
              Near(current.hand[0].direction.x, 1) && Near(current.hand[1].direction.z, 1) &&
              Near(current.hand[1].muzzle.x, first.hand[1].muzzle.x),
          "moving the idle left gun updates only its own ray");
    Hand(0, 100, false);
    Check(NativeWeapon::SnapshotTargets(current) && !current.hand[0].active && current.hand[1].active,
          "holstering a gun removes its marker immediately");
    Hand(0, 101);
    Hand(1, 101, false);
    Check(NativeWeapon::SnapshotTargets(current) && current.hand[0].active && !current.hand[1].active &&
              current.hand[0].weapon == items[1],
          "transferred gun belongs to its current hand with no old marker");
    Hand(0, 100);
    Hand(1, 101);
    firearms[0] = false;
    Check(NativeWeapon::SnapshotTargets(current) && !current.hand[0].active && current.hand[1].active,
          "a tracked support hand cannot create a firearm marker");
    Hand(0, 101);
    sharedPistol = true;
    Check(NativeWeapon::SnapshotTargets(current) && !current.hand[0].active && current.hand[1].active,
          "shared paired item cannot invent a left muzzle from the right ray");
    auto cachedLeft = first.hand[0];
    cachedLeft.weapon = items[1];
    cachedLeft.tick = GetTickCount();
    H2AimFixtureCachedLeft(&cachedLeft);
    Check(NativeWeapon::SnapshotTargets(current) && current.hand[0].active && current.hand[1].active &&
              current.hand[0].muzzle.x == cachedLeft.muzzle.x &&
              current.hand[0].muzzle.x != current.hand[1].muzzle.x,
          "verified shared pair preserves its own fresh published left muzzle");
    cachedLeft.tick = GetTickCount() - 101;
    H2AimFixtureCachedLeft(&cachedLeft);
    Check(NativeWeapon::SnapshotTargets(current) && !current.hand[0].active && current.hand[1].active,
          "stale shared left ray expires while the right marker remains current");
    cachedLeft.tick = GetTickCount();
    cachedLeft.weapon = items[0];
    H2AimFixtureCachedLeft(&cachedLeft);
    Check(NativeWeapon::SnapshotTargets(current) && !current.hand[0].active,
          "a previously held different left weapon cannot supply a paired-pistol marker");
    cachedLeft.weapon = items[1];
    cachedLeft.player = player + 1;
    H2AimFixtureCachedLeft(&cachedLeft);
    Check(NativeWeapon::SnapshotTargets(current) && !current.hand[0].active,
          "foreign shared left cached ray is rejected");
    sharedPistol = false;
    Hand(0, 100);
    firearms[0] = true;
    swapDuringRoot = true;
    Check(NativeWeapon::SnapshotTargets(current) && !current.hand[0].active && current.hand[1].active,
          "an item swap during the native muzzle getter invalidates that ray");
    swapDuringRoot = false;
    Hand(0, 100);
    tracking.active[0] = false;
    Check(NativeWeapon::SnapshotTargets(current) && !current.hand[0].active && current.hand[1].active,
          "tracking loss immediately removes only the affected marker");
    tracking.active[0] = true;
    tracked = false;
    Check(!NativeWeapon::SnapshotTargets(current), "missing live tracking cannot reuse cached rays");
    tracked = true;
    rigged = false;
    Check(!NativeWeapon::SnapshotTargets(current), "missing solved rig cannot reuse cached rays");
    rigged = true;
    tracking.player = player + 1;
    Check(!NativeWeapon::SnapshotTargets(current), "foreign tracking owner is rejected");
    tracking.player = player;
    ready = false;
    Check(!NativeWeapon::SnapshotTargets(current), "stopped VR cannot publish an old marker");
    ready = true;
    context = VRIPC::kInputMenu;
    Check(!NativeWeapon::SnapshotTargets(current), "menu context rejects current weapon rays");
    context = VRIPC::kInputGame;
    Put(player + 0x11E0, std::uint8_t(1));
    Check(!NativeWeapon::SnapshotTargets(current), "native melee/action transition suppresses firearm rays");
    Check(itemBytes == originalItems,
          "visual snapshots never modify native item target, firing state, or ammunition");
    const auto controller = image + 0x282000, action = image + 0x283000;
    Put(player + 0x1F5, controller);
    Put(controller, action);
    Put(action, image + 0x24B430);
    Put(action + 8, player);
    Put(table + 0x338, image + 0x76F10);
    Put(image + 0x258B60 + 0x3BC, image + 0x709E0);
    Jump(image + 0x709E0, reinterpret_cast<void*>(&Busy));
    Jump(image + 0x771B0, reinterpret_cast<void*>(&Start));
    Jump(image + 0x77280, reinterpret_cast<void*>(&Stop));
    Jump(image + 0x76FA0, reinterpret_cast<void*>(&Target));
    rawInput = true;
    auto refresh = [&] {
        const auto now = GetTickCount();
        tracking.tick = rig.tick = now;
        input.head.tick = now;
        input.head.orientationValid = input.head.positionValid = true;
        for (auto& hand : input.hands) {
            hand.inputValid = true;
            hand.pose = input.head;
        }
    };
    auto reload = [&](unsigned side) {
        Put(action + 4, std::uint32_t(side ? 0xD : 0xC));
        Put(action + 0xC, player + (side ? 0x374 : 0x30C));
        refresh();
    };
    reload(1);
    Check(H2ReloadFireFixtureAllowed(player, items[0], 0) && !H2ReloadFireFixtureAllowed(player, items[1], 1),
          "actual right reload permits only the independently owned left firearm despite the actor action "
          "flag");
    reload(0);
    Check(H2ReloadFireFixtureAllowed(player, items[1], 1) && !H2ReloadFireFixtureAllowed(player, items[0], 0),
          "actual left reload permits only the independently owned right firearm");
    Put(items[1] + 0xF1, std::uint8_t(1));
    Check(H2ReloadFireFixtureAllowed(player, items[1], 1),
          "native firing flag does not revoke the free hand's action ownership");
    Put(items[1] + 0xF1, std::uint8_t(0));
    Put(items[1] + 0x96, 0);
    Check(H2ReloadFireFixtureAllowed(player, items[1], 1),
          "last-round consumption does not change which hand the reload owns");
    Put(items[1] + 0x96, 5);
    rig.tick = GetTickCount() - 101;
    Check(!H2ReloadFireFixtureAllowed(player, items[1], 1),
          "stale solved wrist cannot authorize free-hand firing");
    refresh();
    Put(action, image + 0x25932C);
    Check(!H2ReloadFireFixtureAllowed(player, items[1], 1), "native dual reload retains both weapons");
    Put(action, image + 0x24B430);
    Hand(0, 101);
    Check(!H2ReloadFireFixtureAllowed(player, items[1], 1),
          "one shared native paired item cannot pretend to have independent magazines");
    Hand(0, 100);
    Put(action + 4, std::uint32_t(0x10000017));
    Check(!H2ReloadFireFixtureAllowed(player, items[1], 1),
          "melee busy action never grants firearm permission");
    // Exercise the actual native Start/Stop routing in both directions. The
    // fixture callbacks record dispatch; magazines stay owned by native code.
    for (unsigned side = 0; side < 2; ++side) {
        H2AimFixtureSet(image);
        reload(1 - side);
        input.hands[0].trigger = input.hands[1].trigger = 0;
        H2ReloadFireFixtureUpdate(player, &input, true);
        input.hands[side].trigger = 1;
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(starts[side] == 1 && starts[1 - side] == 0 && nativeTargets[side] == 1,
              "a neutral-armed trigger starts only its free firearm during the opposite reload");
        H2ReloadFireFixtureStop(items[side]);
        Check(stops[side] == 0, "native actor-wide Stop cannot interrupt a held free-hand trigger");
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(starts[side] == 1, "holding the trigger does not dispatch duplicate native starts");
        input.hands[side].trigger = 0;
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(stops[side] == 1, "releasing the free-hand trigger calls its original native Stop");
        input.hands[side].trigger = 1;
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(starts[side] == 2, "a fresh free-hand press can fire again during the same opposite reload");
        H2ReloadFireFixtureUpdate(player, &input, false);
        Check(stops[side] == 2, "tracking loss stops the independently firing firearm");
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(starts[side] == 2,
              "held trigger after tracking loss requires neutral before another native start");
        starts[side] = 0;
        stops[side] = 0;
        nativeTargets[side] = 0;
    }
    for (unsigned side = 0; side < 2; ++side) {
        H2AimFixtureSet(image);
        reload(1 - side);
        input.hands[0].trigger = input.hands[1].trigger = 0;
        H2ReloadFireFixtureUpdate(player, &input, true);
        Put(items[side] + 0x96, 0);
        input.hands[side].trigger = 1;
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(starts[side] == 0, "an empty free magazine cannot dispatch a new native Start");
        Put(items[side] + 0x96, 1);
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(starts[side] == 1 && H2ReloadFireFixtureAllowed(player, items[side], side),
              "native firing and pending flags set by Start preserve free-hand ownership");
        Put(items[side] + 0x96, 0);
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(starts[side] == 1 && stops[side] == 0,
              "last native round cannot force a restart or a premature tick Stop");
        H2ReloadFireFixtureStop(items[side]);
        H2ReloadFireFixtureUpdate(player, &input, true);
        Check(stops[side] == 1 && starts[side] == 1 &&
                  !*reinterpret_cast<unsigned char*>(items[side] + 0xF1) &&
                  !*reinterpret_cast<unsigned char*>(items[side] + 0xF2),
              "native empty-magazine Stop clears firing flags while a held trigger cannot restart");
        Put(items[side] + 0x96, 5);
        starts[side] = stops[side] = nativeTargets[side] = 0;
    }
    Check(itemBytes == originalItems,
          "independent trigger routing never changes native magazines, reserve, or weapon state");
    VirtualFree(memory, 0, MEM_RELEASE);
    std::printf("H2 current weapon aim snapshot implementation: %u checks passed.\n", checks);
}
