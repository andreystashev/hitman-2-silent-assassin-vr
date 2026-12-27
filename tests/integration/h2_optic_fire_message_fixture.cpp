// The production desktop-scope hooks on private native layouts; no game/input.
#include "game/interaction/native_optic.cpp"
#include <array>
#include <cstdio>
#include <cstdlib>

namespace Fixture {
unsigned checks = 0, entryCalls = 0, fireCalls = 0, toolEntries = 0, goggleToggles = 0, stowCalls = 0,
         returnCalls = 0;
std::uintptr_t actor = 0, items[2]{}, types[2]{}, other = 0;
bool ready = true, requested = true;
void* volatile entryHook = nullptr;
void* volatile fireHook = nullptr;
void Check(bool value, const char* why) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
std::uintptr_t __attribute__((thiscall)) Resolver(void*, std::uint32_t ref) {
    return ref == 10   ? items[0]
           : ref == 11 ? items[1]
           : ref == 20 ? types[0]
           : ref == 21 ? types[1]
           : ref == 90 ? actor
                       : 0;
}
std::uintptr_t __attribute__((thiscall)) OwnerOf(void*) {
    return actor;
}
std::uintptr_t __attribute__((thiscall)) RightHeld(void*) {
    return items[1];
}
bool __attribute__((thiscall)) Entry(void*) {
    ++entryCalls;
    return false;
}
void __attribute__((thiscall)) Fire(void*) {
    ++fireCalls;
}
void __attribute__((thiscall)) UseTool(void*) {
    ++toolEntries;
}
void __attribute__((thiscall)) ToggleGoggles(void* player) {
    ++goggleToggles;
    const auto worn = reinterpret_cast<std::uintptr_t>(player) + nightvisionFlag;
    *reinterpret_cast<unsigned char*>(worn) ^= 1u;
}
void Jump(std::uintptr_t at, void* target) {
    *reinterpret_cast<unsigned char*>(at) = 0xe9;
    Put(at + 1, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(target) - at - 5));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 5);
}
void Hand(unsigned side, std::uint32_t reference, bool active = true) {
    const auto at = actor + (side ? 0x374 : 0x30c);
    Put(at, std::uint32_t(image + 0x24adec));
    Put(at + 0x51, reference);
    Put(at + 0x55, std::uint8_t(active));
    Put(at + 0x56, side ? 21u : 17u);
}
} // namespace Fixture
namespace NativeCamera {
Stats Snapshot() {
    Stats value;
    value.player = Fixture::actor;
    return value;
}
bool LastGameplayView(std::uintptr_t, std::uint32_t, NativeCameraMath::CameraPose&, float*) {
    return false;
}
} // namespace NativeCamera
namespace NativeHands {
bool ReadTracking(Hands::TrackingFrame&) {
    return false;
}
} // namespace NativeHands
namespace NativeGrip {
bool ControllerRotation(std::uintptr_t, std::uintptr_t, const Hands::TrackingFrame&, float*, float*, bool*,
                        bool, unsigned, bool*) {
    return false;
}
} // namespace NativeGrip
namespace NativeWeapon {
void Tick(std::uintptr_t) {
}
} // namespace NativeWeapon
namespace NativeRig {
bool VisualSnapshot(VisualFrame&) {
    return false;
}
} // namespace NativeRig
namespace NativeUI {
void RefreshControls() {
}
} // namespace NativeUI
namespace NativeWorldItems {
void BeginOpticalGrips(std::uintptr_t, const Hands::TrackingFrame&) {
}
unsigned ObserveOpticalGrips(std::uintptr_t, const Hands::TrackingFrame&, unsigned) {
    return 0;
}
bool StowInInventory(std::uintptr_t player, std::uint32_t ref, unsigned side) {
    if (player != Fixture::actor || ref != 11 || side != 1)
        return false;
    ++Fixture::stowCalls;
    return true;
}
InventoryEquip EquipFromInventory(std::uintptr_t player, std::uint32_t ref, unsigned side, std::uint32_t*) {
    if (player != Fixture::actor || ref != 11 || side != 0)
        return InventoryEquip::Blocked;
    ++Fixture::returnCalls;
    return InventoryEquip::Equipped;
}
} // namespace NativeWorldItems
namespace VRBridge {
bool Ready() {
    return Fixture::ready;
}
bool Requested() {
    return Fixture::requested;
}
long RecenterAck() {
    return 1;
}
} // namespace VRBridge
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID) {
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
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}

int main() {
    using namespace Fixture;
    auto* memory = VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    Check(memory != nullptr, "private supported-layout allocation");
    image = reinterpret_cast<std::uintptr_t>(memory);
    actor = image + 0x10000;
    items[0] = image + 0x13000;
    items[1] = image + 0x14000;
    types[0] = image + 0x15000;
    types[1] = image + 0x16000;
    const auto weaponTable = image + 0x20000, typeTable = image + 0x21000, metadata = image + 0x22000,
               system = image + 0x23000, db = image + 0x24000;
    Put(actor, std::uint32_t(image + 0x258b60));
    Put(image + 0x2a8c64, system);
    Put(system + 0x98, db);
    Put(weaponTable + 0x2d0, image + 0x74190);
    Put(typeTable + 0x30c, image + 0x75600);
    Put(metadata + 0x23, 0x1007d2u);
    Jump(image + 0x24330, reinterpret_cast<void*>(&Resolver));
    Jump(image + 0x74190, reinterpret_cast<void*>(&OwnerOf));
    for (unsigned side = 0; side < 2; ++side) {
        Put(items[side], weaponTable);
        Put(items[side] + 0xc, metadata);
        Put(items[side] + 0x60, 20u + side);
        Put(items[side] + 0xee, std::uint8_t(1));
        Put(types[side], typeTable);
        Put(types[side] + 0xe2, std::uint8_t(1));
        Hand(side, 10 + side);
    }
    originalEnter = &Entry;
    originalFireMessage = &Fire;
    entryHook = reinterpret_cast<void*>(&EnterHook);
    fireHook = reinterpret_cast<void*>(&FireMessageHook);
    auto nativeEntry = reinterpret_cast<Enter>(entryHook);
    auto nativeFire = reinterpret_cast<FireMessage>(fireHook);
    // Both callbacks use the engine's thiscall ABI, with no stack arguments.
    for (unsigned side = 0; side < 2; ++side) {
        const auto entered = entryCalls, fired = fireCalls;
        Check(nativeEntry(reinterpret_cast<void*>(items[side])) && entryCalls == entered,
              "either owned ready rifle returns readiness without emitting coolioSTART");
        nativeFire(reinterpret_cast<void*>(items[side]));
        Check(fireCalls == fired, "a shot in either hand cannot emit coolioFIRE and open the native optic");
        Put(items[side] + 0xee, std::uint8_t(0));
        Check(!nativeEntry(reinterpret_cast<void*>(items[side])) && entryCalls == entered,
              "empty/chamber-pending firearm retains its native not-ready result without entering zoom");
        Put(items[side] + 0xee, std::uint8_t(1));
    }
    // Exact reported loadout: a left Dragunov and a non-scoped right knife.
    Put(types[1] + 0xe2, std::uint8_t(0));
    const auto before = fireCalls;
    nativeFire(reinterpret_cast<void*>(items[0]));
    Check(fireCalls == before, "right knife cannot hide a scoped rifle owned by the left hand");
    nativeFire(reinterpret_cast<void*>(items[1]));
    Check(fireCalls == before + 1, "ordinary non-scoped item retains its native message callback");
    Hand(0, 10, false);
    nativeFire(reinterpret_cast<void*>(items[0]));
    Check(fireCalls == before + 2, "detached rifle is not authorized by a stale item owner getter");
    Hand(0, 10);
    requested = false;
    nativeFire(reinterpret_cast<void*>(items[0]));
    Check(fireCalls == before + 3, "VR disabled retains native per-shot scope handling");
    requested = true;
    ready = false;
    Check(!nativeEntry(reinterpret_cast<void*>(items[0])) && entryCalls == 1,
          "disconnected VR uses the genuine native entry callback");
    ready = true;
    // A deliberate right near-head scope still owns its existing fire message.
    Put(types[1] + 0xe2, std::uint8_t(1));
    const auto scope = image + 0x25000;
    Put(scope + 0x186, actor);
    Put(scope + 0x6e, image + 0x26000);
    Put(scope + 0x15a, 1u);
    Put(scope + 0x1a9, std::uint8_t(1));
    installed = true;
    controller = scope;
    observed = GetTickCount();
    scopePlayer = actor;
    scopeWeapon = items[1];
    const auto scopedBefore = fireCalls;
    nativeFire(reinterpret_cast<void*>(items[1]));
    Check(fireCalls == scopedBefore + 1, "explicit right scope retains the native optic's per-shot callback");
    nativeFire(reinterpret_cast<void*>(items[0]));
    Check(fireCalls == scopedBefore + 1, "another left rifle cannot claim ownership of the open right optic");
    Check(nativeFireBlocked.load() == 4, "both-hand scope suppression is reported by production diagnostics");

    // Exercise the actual x86 callback and match the return address of the stock setup query.
    const auto scopeQuery = image + 0x26000;
    Put(scopeQuery, std::uint8_t(0xb8)); // mov eax, ScopeRifleHook
    Put(scopeQuery + 1, reinterpret_cast<std::uintptr_t>(&ScopeRifleHook));
    Put(scopeQuery + 5, std::uint16_t(0xd0ff)); // call eax
    Put(scopeQuery + 7, std::uint8_t(0xc3));    // ret
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(scopeQuery), 8);
    rifleSetupReturn = scopeQuery + 7;
    originalRightHeld = &RightHeld;
    const auto setup = reinterpret_cast<HeldRifle>(scopeQuery);
    auto* self = reinterpret_cast<void*>(actor);
    pendingPlayer = actor;
    pendingWeapon = items[0];
    pendingSide = 0;
    pendingTick = GetTickCount();
    Check(setup(self) == items[0],
          "stock scope configuration reads the actual left rifle during its gesture");
    Check(ScopeRifleHook(self, nullptr) == items[1], "all other callers keep the original right-hand getter");
    Hand(0, 0);
    Check(setup(self) == items[1], "scope setup falls back when the pending rifle leaves the left hand");
    Hand(0, 10);
    pendingTick = GetTickCount() - rifleEntryWindowMs - 1;
    Check(setup(self) == items[1], "expired left acquisition leaves native right scope configuration intact");
    pendingSide = 1;
    pendingTick = GetTickCount();
    Check(setup(self) == items[1], "right acquisition does not use the left rifle");
    pendingPlayer = pendingWeapon = 0;

    const auto name0 = image + 0x27000, name1 = image + 0x27100;
    const char binocularName[24] = "Binoculars", goggleName[24] = "NightvisionGoggles";
    Put(name0, binocularName);
    Put(name1, goggleName);
    Put(types[0] + 4, name0);
    Put(types[1] + 4, name1);
    Put(items[0] + 0x64, 90u);
    Put(items[1] + 0x64, 90u);
    const auto scene = image + 0x28000;
    H2HandLayout::Hand hands[2]{{10, true}, {}};
    Hands::TrackingFrame tracking;
    tracking.head.rotation[0] = tracking.head.rotation[4] = tracking.head.rotation[8] = 1.f;
    for (unsigned side = 0; side < 2; ++side) {
        auto& hand = tracking.hands[side];
        hand.inputValid = true;
        hand.pose.positionValid = hand.pose.orientationValid = true;
        hand.pose.tick = 100;
        hand.pose.position[0] = side ? .12f : -.12f;
        hand.pose.position[2] = -.18f;
    }
    useBinocular = &UseTool;
    const auto inactive = NativeOptic::Mode::None;
    TickBinocular(actor, scene, inactive, true, hands, tracking, true, 100);
    tracking.hands[0].pose.tick = 220;
    TickBinocular(actor, scene, inactive, true, hands, tracking, true, 220);
    Check(toolEntries == 0, "raising an ungripped binocular cannot enter its view");
    binocularGesture.Reset();
    tracking.hands[0].grip = 1.f;
    tracking.hands[0].pose.tick = 100;
    TickBinocular(actor, scene, inactive, true, hands, tracking, true, 100);
    tracking.hands[0].pose.tick = 219;
    TickBinocular(actor, scene, inactive, true, hands, tracking, true, 219);
    Check(toolEntries == 0, "held binocular needs a sustained raise");
    tracking.hands[0].pose.tick = 220;
    TickBinocular(actor, scene, inactive, true, hands, tracking, true, 220);
    Check(toolEntries == 1 && binocular.tool.reference == 10 && binocular.tool.side == 0,
          "stock binocular entry uses the held left item after the face dwell");
    tracking.hands[0].pose.tick = 340;
    TickBinocular(actor, scene, inactive, true, hands, tracking, true, 340);
    Check(toolEntries == 1, "waiting for native optical acknowledgement prevents duplicate requests");

    tracking.hands[0].grip = 0.f;
    toggleGoggles = &ToggleGoggles;
    hands[0] = {};
    hands[1] = {11, true};
    tracking.hands[1].pose.tick = 400;
    Check(TickGoggles(actor, scene, inactive, true, hands, tracking, true, 0, 400) == 2 && goggleToggles == 0,
          "held goggles reserve the correct grip while waiting to be worn");
    tracking.hands[1].pose.tick = 540;
    TickGoggles(actor, scene, inactive, true, hands, tracking, true, 0, 540);
    Check(stowCalls == 1 && goggleToggles == 1 && goggles.tool.reference == 11,
          "wearing toggles original rendering and stows the same item");
    hands[1] = {};
    auto& free = tracking.hands[0];
    free.pose.position[0] = -.16f;
    free.pose.position[2] = -.02f;
    free.pose.tick = 580;
    TickGoggles(actor, scene, inactive, true, hands, tracking, true, 0, 580);
    free.grip = 1.f;
    free.pose.tick = 610;
    Check(TickGoggles(actor, scene, inactive, true, hands, tracking, true, 0, 610) == 1 && goggleToggles == 1,
          "a temple Grip reserves the free hand without toggling until the pull");
    free.pose.position[0] = -.30f;
    free.pose.tick = 670;
    TickGoggles(actor, scene, inactive, true, hands, tracking, true, 0, 670);
    Check(goggleToggles == 2 && returnCalls == 1 && !goggles.tool.reference,
          "pulling goggles off returns the worn reference to the opposite hand");
    VirtualFree(memory, 0, MEM_RELEASE);
    std::printf("H2 actual left/right optic fire messages: %u checks PASS\n", checks);
}
