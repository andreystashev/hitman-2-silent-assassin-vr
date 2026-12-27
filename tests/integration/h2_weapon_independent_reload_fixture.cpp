// Private native-memory fixture for the production reload/fire arbitration.
// Synthetic controllers and mocked inventory exercise ammo writes in fixture memory.
#include "game/interaction/native_weapon.cpp"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace Fixture {
unsigned checks = 0, starts[2]{}, stops[2]{}, targetCalls[2]{};
std::uintptr_t base = 0, player = 0, items[2]{}, aligns[2]{}, controller = 0, action = 0;
std::uintptr_t types[2]{}, partRefs[4]{};
unsigned diagnosticLogs = 0, startsBeforeLog = 0;
char diagnosticLine[1200]{};
unsigned reloads[2]{};
int reserve = 10;
bool hasReserve = true, allowCreation = false;
unsigned reserveCreations = 0;
Hands::TrackingFrame raw;
NativeHands::VisualTargets visual;
NativeRig::VisualFrame rig;
CameraPose roots[2];
bool ready = true, tracking = true, rigged = true, busy = true, firearms[2] = {true, true};
long context = VRIPC::kInputGame;
void Check(bool v, const char* text) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
unsigned Side(void* self) {
    return reinterpret_cast<std::uintptr_t>(self) == items[0] ? 0u : 1u;
}
std::uintptr_t __attribute__((thiscall)) Resolve(void*, std::uint32_t ref) {
    return ref == 100                ? items[0]
           : ref == 101              ? items[1]
           : ref == 200              ? aligns[0]
           : ref == 201              ? aligns[1]
           : ref == 300              ? types[0]
           : ref == 301              ? types[1]
           : ref >= 400 && ref < 404 ? partRefs[ref - 400]
                                     : 0;
}
void DiagnosticLog(const char* message) {
    ++diagnosticLogs;
    startsBeforeLog = starts[0];
    std::snprintf(diagnosticLine, sizeof diagnosticLine, "%s", message);
}
void __attribute__((thiscall)) Root(void* self, Basis* basis, Vec3* at) {
    *basis = roots[Side(self)].basis;
    *at = roots[Side(self)].position;
}
bool __attribute__((thiscall)) Busy(void*, int) {
    return busy;
}
int __attribute__((thiscall)) Capacity(void*) {
    return 30;
}
int __attribute__((thiscall)) Reserve(void*, void*) {
    return reserve;
}
void __attribute__((thiscall)) Debit(void*, void*, int count) {
    if (hasReserve)
        reserve = count;
}
std::uintptr_t __attribute__((thiscall)) FindReserve(void*, void*) {
    return hasReserve ? base + 0x23000 : 0;
}
std::uintptr_t __attribute__((thiscall)) RifleTemplate(void*) {
    return types[0];
}
void __attribute__((thiscall)) Reload(void* actor, void* self) {
    const auto side = Side(self);
    const auto flags = reinterpret_cast<std::uintptr_t>(actor) + 0x1178;
    std::uint32_t value = 0;
    std::memcpy(&value, reinterpret_cast<void*>(flags), sizeof(value));
    Check((value & 3u) == NativeWeaponMath::ReloadBit(side),
          "physical reload requests the exact native hand");
    Put(flags, value & ~NativeWeaponMath::ReloadBit(side));
    ++reloads[side];
}
void __attribute__((thiscall)) Start(void* self) {
    ++starts[Side(self)];
    const auto item = reinterpret_cast<std::uintptr_t>(self);
    Put(item + 0xf1, std::uint8_t(1));
    Put(item + 0xf2, std::uint8_t(1));
}
void __attribute__((thiscall)) Stop(void* self) {
    ++stops[Side(self)];
    const auto item = reinterpret_cast<std::uintptr_t>(self);
    Put(item + 0xf1, std::uint8_t(0));
    Put(item + 0xf2, std::uint8_t(0));
}
void __attribute__((thiscall)) Target(void* self, const Vec3* at) {
    Check(at && Finite(*at), "native target is finite");
    ++targetCalls[Side(self)];
}
void Jump(std::uintptr_t at, void* function) {
    *reinterpret_cast<unsigned char*>(at) = 0xe9;
    Put(at + 1, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(function) - at - 5));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 5);
}
void Hand(unsigned side, unsigned reference) {
    const auto at = player + (side ? 0x374 : 0x30c);
    Put(at, base + 0x24adec);
    Put(at + 0x51, reference);
    Put(at + 0x55, std::uint8_t(1));
    Put(at + 0x56, side ? 21u : 17u);
}
void Refresh() {
    const auto now = GetTickCount();
    raw.tick = raw.head.tick = now;
    raw.present = raw.mounted = true;
    raw.head.orientationValid = raw.head.positionValid = true;
    visual.tick = rig.tick = now;
    for (unsigned side = 0; side < 2; ++side) {
        raw.hands[side].inputValid = true;
        raw.hands[side].pose.tick = now;
        raw.hands[side].pose.orientationValid = raw.hands[side].pose.positionValid = true;
        visual.active[side] = true;
        rig.arm[side].active = rig.arm[side].holding = true;
    }
}
void SetReload(unsigned side, bool dual = false) {
    Put(controller, action);
    Put(action, base + (dual ? 0x25932c : 0x24b430));
    Put(action + 4, side ? 0xdu : 0xcu);
    Put(action + 8, player);
    Put(action + 0xc, player + (side ? 0x374 : 0x30c));
    Put(player + 0x11e0, std::uint8_t(1));
    busy = true;
    Refresh();
}
void Idle() {
    Put(controller, std::uintptr_t(0));
    Put(player + 0x11e0, std::uint8_t(0));
    busy = false;
    Refresh();
}
void ResetDrivers() {
    leftRunning = leftArmingPlayer = leftArmingItem = 0;
    leftRunningReference = 0;
    leftArmed = false;
    rightReloadRunning = rightArmingPlayer = rightArmingItem = rightNativeStart = 0;
    rightReloadReference = 0;
    rightReloadArmed = false;
    raw.hands[0].trigger = raw.hands[1].trigger = 0;
    for (auto item : items) {
        Put(item + 0xf1, std::uint8_t(0));
        Put(item + 0xf2, std::uint8_t(0));
    }
    Refresh();
}
} // namespace Fixture
namespace NativeCamera {
long InputContext() {
    return Fixture::context;
}
Stats Snapshot() {
    Stats out;
    out.player = Fixture::player;
    return out;
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return Fixture::ready;
}
} // namespace VRBridge
namespace NativeHands {
bool ReadTracking(Hands::TrackingFrame& out) {
    out = Fixture::raw;
    return Fixture::tracking;
}
bool GetVisualTargets(VisualTargets& out) {
    out = Fixture::visual;
    return Fixture::tracking;
}
} // namespace NativeHands
namespace NativeRig {
bool VisualSnapshot(VisualFrame& out) {
    out = Fixture::rig;
    return Fixture::rigged;
}
} // namespace NativeRig
namespace NativeGrip {
bool IsPistolOwned(std::uintptr_t, unsigned) {
    return false;
}
bool IsFirearmOwned(std::uintptr_t player, unsigned side) {
    return player == Fixture::player && side < 2 && Fixture::firearms[side];
}
} // namespace NativeGrip
namespace NativeGrip {
bool ForegripInReach(std::uintptr_t, const NativeHands::VisualTargets&, unsigned) {
    return false;
}
} // namespace NativeGrip
namespace NativeOptic {
bool Target(std::uintptr_t, std::uintptr_t, unsigned, Vec3&, float) {
    return false;
}
unsigned RifleHand(std::uintptr_t) {
    return 2;
}
} // namespace NativeOptic
namespace NativePairEquip {
bool Install(Log) {
    return false;
}
} // namespace NativePairEquip
namespace NativeWorldItems {
bool CreateLooseRoundReserve(std::uintptr_t actor, std::uintptr_t ammo, int count) {
    using namespace Fixture;
    if (!allowCreation || hasReserve || actor != Fixture::player || ammo != base + 0x23000 || count <= 0)
        return false;
    ++reserveCreations;
    hasReserve = true;
    reserve = count;
    return true;
}
std::uintptr_t MachineGunAmmoGeometry() {
    return 0;
}
} // namespace NativeWorldItems
namespace NativeWeaponScale {
float AppliedFactor(std::uintptr_t) {
    return 1.f;
}
bool Marker(std::uintptr_t, Vec3&) {
    return false;
}
CameraPose liveMount{};
bool ReloadMount(std::uintptr_t item, unsigned side, std::uint64_t pair, CameraPose& root) {
    root = liveMount;
    return item == Fixture::items[0] && side == 0 && pair == 27;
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
int main() {
    using namespace Fixture;
    using NativeWeapon::UpdateIndependentRightFire;
    using NativeWeapon::UpdateLeftFire;
    using NativeWeapon::UpdateReload;
    const auto memory = VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    Check(memory != nullptr, "private native fixture allocation");
    image = base = reinterpret_cast<std::uintptr_t>(memory);
    std::array<unsigned char, 0x1500> actor{};
    std::array<std::array<unsigned char, 0x300>, 2> weapons{}, markers{}, geometries{}, metadata{};
    std::array<unsigned char, 32> control{}, operation{};
    Fixture::player = reinterpret_cast<std::uintptr_t>(actor.data());
    controller = reinterpret_cast<std::uintptr_t>(control.data());
    action = reinterpret_cast<std::uintptr_t>(operation.data());
    const auto table = base + 0x10000, system = base + 0x20000, db = base + 0x21000;
    Put(Fixture::player, base + 0x258b60);
    Put(Fixture::player + 0x11f0, 1u);
    Put(Fixture::player + 0x1f5, controller);
    Put(base + 0x258b60 + 0x3bc, base + 0x709e0);
    Jump(base + 0x709e0, reinterpret_cast<void*>(&Busy));
    Jump(base + 0x24330, reinterpret_cast<void*>(&Fixture::Resolve));
    Jump(base + 0x738e0, reinterpret_cast<void*>(&Fixture::Root));
    Jump(base + 0x76f20, reinterpret_cast<void*>(&Capacity));
    Put(base + 0x2a8c64, system);
    Put(system + 0x98, db);
    Put(db + 4, db);
    Put(table + 0x304, base + 0x76fa0);
    Put(table + 0x338, base + 0x76f10);
    Put(table + 0x340, base + 0x76f20);
    visual.player = rig.player = Fixture::player;
    for (unsigned side = 0; side < 2; ++side) {
        items[side] = reinterpret_cast<std::uintptr_t>(weapons[side].data());
        aligns[side] = reinterpret_cast<std::uintptr_t>(markers[side].data());
        const auto meta = reinterpret_cast<std::uintptr_t>(metadata[side].data()),
                   geom = reinterpret_cast<std::uintptr_t>(geometries[side].data());
        Put(items[side], table);
        Put(items[side] + 0xc, meta);
        Put(meta + 0x23, 0x1007d2u);
        Put(items[side] + 0xab, 200u + side);
        Put(items[side] + 0x96, 20);
        Put(aligns[side] + 8, geom);
        Put(geom + 0x24, Vec3{0, 0, 10});
        Hand(side, 100 + side);
        roots[side].basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
        roots[side].position = {side ? 20.f : -20.f, 130, 0};
        rig.arm[side].wrist = {{{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, roots[side].position};
    }
    installed = enabled = true;
    settings = {};
    originalStart = &Start;
    originalStop = &Stop;
    originalTarget = &Fixture::Target;
    SetReload(1);
    Check(OtherHandReload(Fixture::player, items[0], 0) && !OtherHandReload(Fixture::player, items[1], 1),
          "right reload grants only the distinct left firearm");
    std::uintptr_t owner = 0;
    Check(Managed(items[0], owner) == 0 && owner == Fixture::player,
          "active native reload action does not revoke the other firearm aim");
    SetReload(0);
    Check(OtherHandReload(Fixture::player, items[1], 1) && !OtherHandReload(Fixture::player, items[0], 0),
          "left reload grants only the distinct right firearm");
    Check(Managed(items[1], owner) == 1 && Managed(items[0], owner) == -1,
          "only the non-reloading hand may use tracked aim during an action");
    SetReload(0, true);
    Check(!OtherHandReload(Fixture::player, items[1], 1), "native dual reload owns both hands");
    SetReload(0);
    Hand(0, 101);
    Check(!OtherHandReload(Fixture::player, items[1], 1),
          "shared Silverballer/two-hand item is not two independent magazines");
    Hand(0, 100);
    Put(action + 4, 0xeu);
    Check(!OtherHandReload(Fixture::player, items[1], 1),
          "chamber or unknown busy action cannot authorize independent fire");
    SetReload(0);
    Put(action + 8, Fixture::player + 1);
    Check(!OtherHandReload(Fixture::player, items[1], 1), "foreign action owner rejects");
    SetReload(0);
    Put(items[1] + 0xf1, std::uint8_t(1));
    Check(OtherHandReload(Fixture::player, items[1], 1),
          "native firing flag does not masquerade as own reload");
    Put(items[1] + 0xf1, std::uint8_t(0));
    Put(items[1] + 0xf2, std::uint8_t(1));
    Check(OtherHandReload(Fixture::player, items[1], 1),
          "native pending-fire flag does not masquerade as own reload");
    Put(items[1] + 0xf2, std::uint8_t(0));
    Put(items[1] + 0x96, 0);
    Check(OtherHandReload(Fixture::player, items[1], 1),
          "last native shot emptying a magazine retains correct reload ownership");
    Put(items[1] + 0x96, 20);
    visual.tick = GetTickCount() - 101;
    Check(!OtherHandReload(Fixture::player, items[1], 1), "stale tracked target rejects");
    Refresh();
    rig.tick = GetTickCount() - 101;
    Check(!OtherHandReload(Fixture::player, items[1], 1), "stale solved arm rejects");
    Refresh();
    visual.active[1] = false;
    Check(!OtherHandReload(Fixture::player, items[1], 1), "lost tracking of the firing hand rejects");
    Refresh();
    visual.active[0] = false;
    Check(OtherHandReload(Fixture::player, items[1], 1),
          "native reloading hand does not need positional tracking to permit the fresh other hand");
    Refresh();
    context = VRIPC::kInputMenu;
    Check(!OtherHandReload(Fixture::player, items[1], 1), "menu context rejects");
    context = VRIPC::kInputGame;
    firearms[1] = false;
    Check(!OtherHandReload(Fixture::player, items[1], 1),
          "melee/support item cannot use independent firearm path");
    firearms[1] = true;
    ResetDrivers();
    Idle();
    UpdateLeftFire(Fixture::player, raw, true);
    SetReload(1);
    raw.hands[0].trigger = 1;
    const auto leftBefore = starts[0];
    UpdateLeftFire(Fixture::player, raw, true);
    Check(starts[0] == leftBefore + 1 && leftRunning == items[0],
          "left trigger starts its native weapon while right reload makes actor globally busy");
    UpdateLeftFire(Fixture::player, raw, true);
    Check(starts[0] == leftBefore + 1,
          "held left trigger preserves native burst instead of restarting cadence");
    StartHook(reinterpret_cast<void*>(items[0]), nullptr);
    Check(starts[0] == leftBefore + 1,
          "actor-wide start cannot double-dispatch the independent left controller press");
    const auto leftStops = stops[0];
    StopHook(reinterpret_cast<void*>(items[0]), nullptr);
    Check(stops[0] == leftStops && leftRunning == items[0],
          "reload actor stop-all cannot stop the held other firearm");
    raw.hands[0].trigger = 0;
    StopHook(reinterpret_cast<void*>(items[0]), nullptr);
    Check(stops[0] == leftStops + 1 && !leftRunning,
          "releasing left trigger reaches native stop during right reload");
    ResetDrivers();
    Idle();
    UpdateIndependentRightFire(Fixture::player, raw, true);
    SetReload(0);
    raw.hands[1].trigger = 1;
    const auto rightBefore = starts[1];
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(starts[1] == rightBefore + 1 && rightReloadRunning == items[1],
          "right trigger fallback starts native right firearm while left reload owns actor input");
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(starts[1] == rightBefore + 1, "held right trigger does not reset native burst/cadence");
    StartHook(reinterpret_cast<void*>(items[1]), nullptr);
    Check(starts[1] == rightBefore + 1,
          "normal actor route cannot double-start the active right reload fallback");
    const auto rightStops = stops[1];
    StopHook(reinterpret_cast<void*>(items[1]), nullptr);
    Check(stops[1] == rightStops,
          "native stop-all during left reload cannot suppress the held right trigger");
    Idle();
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(rightReloadRunning == items[1] && starts[1] == rightBefore + 1 && stops[1] == rightStops,
          "ending left reload keeps the same distinct right firearm burst active");
    Hand(0, 0);
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(!rightReloadRunning && stops[1] == rightStops,
          "putting the left gun away returns the ongoing right burst to stock control");
    Hand(0, 100);
    ResetDrivers();
    SetReload(0);
    raw.hands[1].trigger = 1;
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(starts[1] == rightBefore + 1, "held trigger on entry is blocked until released");
    raw.hands[1].trigger = 0;
    UpdateIndependentRightFire(Fixture::player, raw, true);
    raw.hands[1].trigger = 1;
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(rightReloadRunning == items[1], "release and repress arms right fallback");
    context = VRIPC::kInputMenu;
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(!rightReloadRunning && stops[1] == rightStops + 1,
          "leaving gameplay stops the sidecar native fire");
    context = VRIPC::kInputGame;
    ResetDrivers();
    Idle();
    UpdateIndependentRightFire(Fixture::player, raw, true);
    const auto idleRight = starts[1];
    raw.hands[1].trigger = 1;
    UpdateIndependentRightFire(Fixture::player, raw, true);
    StartHook(reinterpret_cast<void*>(items[1]), nullptr);
    Check(starts[1] == idleRight + 1 && rightReloadRunning == items[1],
          "right trigger fires exactly once for an idle distinct pair");
    ResetDrivers();
    Idle();
    UpdateIndependentRightFire(Fixture::player, raw, true);
    busy = true;
    raw.hands[1].trigger = 1;
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(starts[1] == idleRight + 1 && !rightReloadRunning,
          "unrelated actor busy state cannot dispatch the raw right trigger");
    ResetDrivers();
    Idle();
    UpdateIndependentRightFire(Fixture::player, raw, true);
    const auto nativeFirst = starts[1];
    raw.hands[1].trigger = 1;
    rigged = false;
    StartHook(reinterpret_cast<void*>(items[1]), nullptr);
    Check(starts[1] == nativeFirst + 1,
          "right mouse request starts a paired firearm before tracked aim is available");
    rigged = true;
    UpdateIndependentRightFire(Fixture::player, raw, true);
    StartHook(reinterpret_cast<void*>(items[1]), nullptr);
    Check(starts[1] == nativeFirst + 1 && !rightReloadRunning,
          "recovered aim and native repeats do not start the same press twice");
    raw.hands[1].trigger = 0;
    StopHook(reinterpret_cast<void*>(items[1]), nullptr);
    UpdateIndependentRightFire(Fixture::player, raw, true);
    raw.hands[1].trigger = 1;
    UpdateIndependentRightFire(Fixture::player, raw, true);
    Check(starts[1] == nativeFirst + 2 && rightReloadRunning == items[1],
          "a new press can own the right firearm after the native press ends");
    for (unsigned side = 0; side < 2; ++side) {
        ResetDrivers();
        SetReload(1 - side);
        UpdateIndependentRightFire(Fixture::player, raw, true);
        UpdateLeftFire(Fixture::player, raw, true);
        const auto beforeStart = starts[side], beforeStop = stops[side];
        Put(items[side] + 0x96, 0);
        raw.hands[side].trigger = 1;
        UpdateIndependentRightFire(Fixture::player, raw, true);
        UpdateLeftFire(Fixture::player, raw, true);
        Check(starts[side] == beforeStart, "empty free-hand magazine cannot dispatch native Start");
        Put(items[side] + 0x96, 1);
        UpdateIndependentRightFire(Fixture::player, raw, true);
        UpdateLeftFire(Fixture::player, raw, true);
        Check(starts[side] == beforeStart + 1 && OtherHandReload(Fixture::player, items[side], side),
              "Start setting native firing/pending flags keeps the same hand independent");
        Put(items[side] + 0x96, 0);
        UpdateIndependentRightFire(Fixture::player, raw, true);
        UpdateLeftFire(Fixture::player, raw, true);
        Check(starts[side] == beforeStart + 1 && stops[side] == beforeStop,
              "last-round native consumption neither restarts nor preemptively stops cadence");
        StopHook(reinterpret_cast<void*>(items[side]), nullptr);
        UpdateIndependentRightFire(Fixture::player, raw, true);
        UpdateLeftFire(Fixture::player, raw, true);
        Check(stops[side] == beforeStop + 1 && starts[side] == beforeStart + 1 &&
                  !*reinterpret_cast<unsigned char*>(items[side] + 0xf1) &&
                  !*reinterpret_cast<unsigned char*>(items[side] + 0xf2),
              "native Stop after last round clears both flags without a held-trigger restart");
        Put(items[side] + 0x96, 20);
    }
    ResetDrivers();
    Idle();
    UpdateLeftFire(Fixture::player, raw, true);
    raw.hands[0].trigger = 1;
    UpdateLeftFire(Fixture::player, raw, true);
    SetReload(1);
    Put(items[0] + 0x96, 0);
    Idle();
    const auto endStops = stops[0];
    StopHook(reinterpret_cast<void*>(items[0]), nullptr);
    Check(stops[0] == endStops + 1 && !leftRunning,
          "last-round native Stop also completes when the opposite reload just ended");
    Put(items[0] + 0x96, 20);
    ResetDrivers();
    Idle();
    UpdateLeftFire(Fixture::player, raw, true);
    raw.hands[0].trigger = 1;
    UpdateLeftFire(Fixture::player, raw, true);
    Put(items[0] + 0x96, 30);
    Put(items[1] + 0x96, 10);
    reloadButton = {};
    raw.hands[1].buttons = 0;
    UpdateReload(Fixture::player, raw, true);
    raw.hands[1].buttons = 1;
    const auto beforeEdge = stops[0];
    UpdateReload(Fixture::player, raw, true);
    Check(leftRunning == items[0] && stops[0] == beforeEdge,
          "A/R edge for a reloadable right item does not cancel the full left firearm");
    Check(*reinterpret_cast<int*>(items[0] + 0x96) == 30 && *reinterpret_cast<int*>(items[1] + 0x96) == 10,
          "fire arbitration never writes either magazine");
    Check(independentReloadFireStarts[0] >= 1 && independentReloadFireStarts[1] >= 2,
          "both physical hands publish independent reload-fire diagnostics");
    // Capture the reported left-scoped/right-knife loadout before the actual
    // native Start callback. Method pointers are intentionally not executable.
    ResetDrivers();
    Idle();
    raw.hands[1].buttons = 0;
    const auto typeTable = base + 0x22000;
    std::array<std::array<unsigned char, 0x100>, 2> typeBytes{};
    const char leftName[64] = "RifleSniperDragunovFakeAmmo", rightName[64] = "CloseCombatKnifePentagon";
    Put(typeTable + 0x30c, base + 0x75600);
    for (unsigned side = 0; side < 2; ++side) {
        types[side] = reinterpret_cast<std::uintptr_t>(typeBytes[side].data());
        Put(types[side], typeTable);
        Put(types[side] + 4, reinterpret_cast<std::uintptr_t>(side ? rightName : leftName));
        Put(types[side] + 0xe2, std::uint8_t(side ? 0 : 1));
        Put(items[side] + 0x60, 300u + side);
    }
    Put(table + 0x364, std::uintptr_t(0xDEAD0364));
    Put(table + 0x368, std::uintptr_t(0xDEAD0368));
    Put(table + 0x36c, std::uintptr_t(0xDEAD036C));
    const auto ik = Fixture::player + 0x293;
    const std::uint32_t callback[4] = {0x12345678, 4, 0, 0xffffffffu};
    Put(ik, std::uint8_t(1));
    Put(ik + 0x31, 0x3f000000u);
    Put(ik + 0x35, std::int32_t(-200));
    Put(ik + 0x39, 0x4321u);
    Put(ik + 0x3d, callback);
    leftDiagnosticPlayer = leftDiagnosticItem = 0;
    logger = &DiagnosticLog;
    UpdateLeftFire(Fixture::player, raw, true);
    const auto diagnosticStart = starts[0];
    raw.hands[0].trigger = 1;
    UpdateLeftFire(Fixture::player, raw, true);
    Check(diagnosticLogs == 1 && startsBeforeLog == diagnosticStart && starts[0] == diagnosticStart + 1,
          "left scoped snapshot is logged before the production pump invokes native Start");
    const auto firstDiagnostic = NativeWeapon::Snapshot().leftScopedStart;
    Check(firstDiagnostic.validFields == 63 && firstDiagnostic.player == Fixture::player &&
              firstDiagnostic.item == items[0] && firstDiagnostic.start == 0xDEAD0364 &&
              firstDiagnostic.stop == 0xDEAD0368 && firstDiagnostic.fire == 0xDEAD036C,
          "actual method pointers are checked reads and are never called by diagnostics");
    Check(firstDiagnostic.rightItem == items[1] && firstDiagnostic.rightActive &&
              firstDiagnostic.rightType == types[1] && !std::strcmp(firstDiagnostic.typeName, leftName) &&
              !std::strcmp(firstDiagnostic.rightTypeName, rightName),
          "snapshot records the exact left sniper and raw right knife identities");
    Check(!std::memcmp(firstDiagnostic.ikCallback, callback, sizeof callback) &&
              firstDiagnostic.ikActive == 1 && firstDiagnostic.ikDurationBits == 0x3f000000u &&
              firstDiagnostic.ikSignedClock == -200 && firstDiagnostic.ikTargetReference == 0x4321,
          "native IK callback words and scalar state are preserved without interpretation or invocation");
    Check(std::strstr(diagnosticLine, "start364=dead0364") && std::strstr(diagnosticLine, rightName),
          "bounded durable log contains method addresses and the opposite native item type");
    raw.hands[0].trigger = 0;
    UpdateLeftFire(Fixture::player, raw, true);
    raw.hands[0].trigger = 1;
    UpdateLeftFire(Fixture::player, raw, true);
    Check(diagnosticLogs == 1 && starts[0] == diagnosticStart + 2,
          "repeated starts of the same player/item do not spam the log");
    const auto itemBeforeDiagnostic = weapons;
    const auto actorBeforeDiagnostic = actor;
    Hand(0, 101);
    CaptureLeftScopedStart(Fixture::player, items[1]); // Different non-scoped item in the left hand.
    Hand(0, 100);
    CaptureLeftScopedStart(Fixture::player, items[0]);
    Check(diagnosticLogs == 2 && weapons == itemBeforeDiagnostic && actor == actorBeforeDiagnostic,
          "a changed item rearms one snapshot without changing any gameplay state");
    const auto validDiagnostic = NativeWeapon::Snapshot().leftScopedStart;
    CaptureLeftScopedStart(1, items[0]);
    Check(diagnosticLogs == 2 && NativeWeapon::Snapshot().leftScopedStart.item == validDiagnostic.item,
          "invalid native memory cannot crash or replace the last checked snapshot");
    auto replacementActor = actor;
    const auto replacement = reinterpret_cast<std::uintptr_t>(replacementActor.data());
    CaptureLeftScopedStart(replacement, items[0]);
    Check(diagnosticLogs == 3 && NativeWeapon::Snapshot().leftScopedStart.player == replacement,
          "a changed checked player rearms the bounded snapshot even for the same native item");
    logger = nullptr;

    originalReload = &Fixture::Reload;
    Hand(1, 101);
    Put(Fixture::player + 0x1178, 0x83u);
    const auto reloadsBeforeInventory = reloads[1];
    context = VRIPC::kInputInventory;
    ReloadHook(reinterpret_cast<void*>(Fixture::player), nullptr, reinterpret_cast<void*>(items[1]));
    std::uint32_t inventoryFlags = 0;
    Check(reloads[1] == reloadsBeforeInventory && Read(Fixture::player + 0x1178, inventoryFlags) &&
              inventoryFlags == 0x80u,
          "the native inventory cannot run a reload or carry its pending request back into gameplay");
    context = VRIPC::kInputGame;
    NativeWeapon::InventoryInput(Fixture::player, true);
    ReloadHook(reinterpret_cast<void*>(Fixture::player), nullptr, reinterpret_cast<void*>(items[1]));
    Check(reloads[1] == reloadsBeforeInventory,
          "the transition stays blocked when the camera returns to gameplay first");
    NativeWeapon::InventoryInput(Fixture::player, false);
    const auto actorTable = base + 0x258b60;
    const auto getReserve = base + 0x818b0, setReserve = base + 0x81960, setLoaded = base + 0x76f70;
    Put(actorTable + 0x528, getReserve);
    Put(actorTable + 0x52c, setReserve);
    Put(table + 0x33c, setLoaded);
    const unsigned char getCode[] = {0x53, 0x8b, 0xd9, 0x8b, 0x88, 0x98, 0,    0,    0,   0x8a,
                                     0x81, 0x98, 0x0b, 0,    0,    0x84, 0xc0, 0x56, 0x57};
    const unsigned char setCode[] = {0x50, 0x64, 0x89, 0x25, 0, 0, 0, 0, 0x81, 0xec, 0x80, 0, 0, 0, 0x53};
    const unsigned char loadedCode[] = {0x8b, 0x44, 0x24, 4, 0x89, 0x81, 0x96, 0, 0, 0, 0xc2, 4, 0};
    Put(getReserve + 5, getCode);
    Jump(getReserve, reinterpret_cast<void*>(&Reserve));
    Put(setReserve + 13, setCode);
    Jump(setReserve, reinterpret_cast<void*>(&Debit));
    Put(setLoaded, loadedCode);
    // Run the actual native chamber setter body, including its virtual
    // empty-magazine check, using the fixture's owned weapon.
    constexpr unsigned char countCode[] = {0x8b, 0x81, 0x96, 0, 0, 0, 0xc3};
    constexpr unsigned char chamberCode[] = {0x56, 0x8b, 0xf1, 0x8b, 0x06, 0xff, 0x90, 0x38, 0x03, 0,
                                             0,    0x85, 0xc0, 0x74, 0x0a, 0x8a, 0x4c, 0x24, 0x08, 0x88,
                                             0x8e, 0xee, 0,    0,    0,    0x5e, 0xc2, 4,    0};
    Put(base + 0x76f10, countCode);
    Put(base + 0x76f80, chamberCode);
    Put(table + 0x334, base + 0x76f80);
    Put(db + 0xad8, db + 0x3400);
    {
        // A pair of holstered rifles need not have a corresponding ammo box.
        // The ordinary setter can only change a reserve that already exists.
        Put(actorTable + 0x524, base + 0x81810);
        Jump(base + 0x81810, reinterpret_cast<void*>(&FindReserve));
        Put(table + 0x32c, base + 0x75000);
        Jump(base + 0x75000, reinterpret_cast<void*>(&RifleTemplate));
        Put(types[0] + 0xbc, base + 0x23000);
        Put(typeTable + 0x320, base + 0x75100);
        // Verified ammo getter prefix, then return the fixture template in ECX.
        const unsigned char ammoGetter[] = {0x8b, 0x89, 0xbc, 0,    0,    0, 0x8b, 0x54,
                                            0x24, 4,    0x89, 0xc8, 0xc2, 4, 0};
        Put(base + 0x75100, ammoGetter);
        int before = 0, after = 0;
        hasReserve = false;
        reserve = 0;
        Check(!NativeWeapon::SalvageRounds(Fixture::player, items[0], 30, before, after) && reserve == 0,
              "failed reserve creation refuses the donor without crediting rounds");
        allowCreation = true;
        Check(NativeWeapon::SalvageRounds(Fixture::player, items[0], 30, before, after) && before == 0 &&
                  after == 30 && reserve == 30 && reserveCreations == 1,
              "first spare rifle creates its ammo reserve");
        Check(NativeWeapon::SalvageRounds(Fixture::player, items[1], 17, before, after) && before == 30 &&
                  after == 47 && reserve == 47 && reserveCreations == 1,
              "second spare rifle adds only the rounds left");
        NativeWeapon::UndoSalvagedRounds(Fixture::player, items[1], before, after);
        Check(reserve == 30, "failed removal of the second donor preserves the first credit");
        allowCreation = false;
        Put(actorTable + 0x524, 0u);
        Put(table + 0x32c, 0u);
        Put(typeTable + 0x320, 0u);
        Put(types[0] + 0xbc, 0u);
    }
    settings.physicalReload = true;
    Idle();
    Put(Fixture::player + 0x1178, 0x80u);
    for (unsigned gun = 0; gun < 2; ++gun) {
        const unsigned free = 1 - gun, mask = 1u << free;
        Hand(gun, 100 + gun);
        Hand(free, 0);
        reserve = 10;
        Put(items[gun] + 0x96, gun ? 0 : 5);
        Put(items[gun] + 0xee, std::uint8_t(gun ? 0 : 1));
        rig.arm[0].shoulder = {-22.f, 145.f, 0.f};
        rig.arm[1].shoulder = {22.f, 145.f, 0.f};
        visual.pose[gun] = roots[gun];
        visual.pose[free] = roots[free];
        const auto belt = Subtract(rig.arm[free].shoulder, {0.f, 50.f, 0.f});
        const auto freePalmOffset = NativeWeaponMath::Transform(visual.pose[free].basis, {10.8f, 0.f, 2.5f});
        const auto step = [&](float grip, Vec3 palm, int button = -1, unsigned occupied = 0,
                              unsigned pickupFocus = 0) {
            raw.hands[free].grip = grip;
            raw.hands[0].buttons = button == 0 ? 0x100u : 0;
            raw.hands[1].buttons = button == 1 ? 1u : 0;
            visual.pose[free].position = Subtract(palm, freePalmOffset);
            Refresh();
            return NativeWeapon::UpdatePhysicalReload(Fixture::player, raw, raw.tick, occupied, pickupFocus);
        };
        const auto count = [&] {
            int rounds = 0;
            Check(NativeWeapon::LoadedRounds(items[gun], rounds), "reads exact weapon count");
            return rounds;
        };
        const auto chamber = [&] {
            std::uint8_t ready = 0;
            return Read(items[gun] + 0xee, ready) && ready;
        };
        Check(step(0.f, belt) == 0 && step(1.f, belt) == 0, "pouch cannot bypass the eject command");
        Check(step(0.f, belt, free) == 0 && NativeWeapon::Snapshot().reloadEjects[gun] == 0,
              "a button for the opposite hand cannot drop this magazine");
        // Rebuild the child list without changing the item or its reference.
        const auto root = base + 0x30000 + gun * 0x1000, clip = root + 0x100, entity = root + 0x200;
        Put(table + 0x240, base + 0x410e0);
        Put(items[gun] + 8, root);
        Put(root + 0x54, items[gun]);
        Put(items[gun] + 0x50, clip);
        Put(clip, CameraPose{roots[gun].basis, {}});
        Put(clip + 0x50, root);
        Put(clip + 0x54, entity);
        Put(clip + 0x68, 0x20u);
        Put(entity, table);
        Put(entity + 4, root + 0x300);
        Put(entity + 8, clip);
        Put(root + 0x300, "Clip");
        const auto stale = entity + 0x400;
        physical.held[gun]->magazine.entity = stale;
        const int renewed = gun ? 10 : 14;
        tracking = false;
        Check(step(0.f, belt, gun) == 0 && NativeWeapon::Snapshot().reloadEjects[gun] == 0,
              "magazine button survives a frame without a solved wrist");
        tracking = true;
        Check(step(0.f, belt) == 0 && NativeWeapon::Snapshot().reloadEjects[gun] == 1 &&
                  count() == (gun ? 0 : 1) && reserve == renewed,
              "recovered wrist ejects once, returning magazine rounds and retaining only the chamber");
        NativeWeapon::PhysicalPart motion;
        Check(NativeWeapon::PhysicalPartPose(items[gun], entity, motion) &&
                  motion.mode == NativeWeapon::PhysicalPartMode::Placement &&
                  !NativeWeapon::PhysicalPartPose(items[gun], stale, motion),
              "ejection moves only the rebuilt clip on either hand");
        Check(step(1.f, belt, -1, mask) == 0 && step(1.f, belt) == 0,
              "a held body or wheel item keeps its grip until neutral");
        step(0.f, belt);
        Check(step(1.f, belt, -1, 0, mask) == mask && NativeWeapon::Snapshot().reloadPouchGrasps > 0,
              "taking a spare magazine at the pouch takes priority over a floor pickup");
        Check(NativeWeapon::HoldingSpareMagazine(Fixture::player, free),
              "the free-hand rig sees the confirmed spare magazine");
        const auto model = physical.held[gun];
        auto anchor =
            NativeWeapon::ReloadPositions(*model, visual.pose[gun], gun, settings.unitsPerMetre).magazine;
        anchor.position = NativeWeapon::Snapshot().reloadSeat;
        const CameraPose identity{{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {}};
        const auto wrist =
            NativeWeapon::ChildPose(anchor, NativeWeapon::RelativePose(model->carryLocal, identity));
        visual.pose[free].basis = wrist.basis;
        const auto receiver = Add(wrist.position, freePalmOffset);
        CameraPose seated;
        Check(step(1.f, receiver) == mask && count() == (gun ? 0 : 1) && reserve == renewed &&
                  NativeWeapon::Snapshot().reloadPhase == 3 &&
                  NativeWeapon::SeatedMagazineWrist(Fixture::player, free, seated) &&
                  !std::memcmp(&seated.basis, &visual.pose[free].basis, sizeof(Basis)),
              "magazine docking reserves the wrist position while retaining the tracked wrist angle");
        Check(step(1.f, Add(receiver, {0.f, 60.f, 0.f})) == mask &&
                  NativeWeapon::Snapshot().reloadPhase == 2 &&
                  !NativeWeapon::SeatedMagazineWrist(Fixture::player, free, seated),
              "pulling back releases the dock and keeps the magazine in the tracked hand");
        Check(step(1.f, receiver) == mask && step(0.f, receiver) == mask && count() == (gun ? 10 : 15) &&
                  reserve == 0 && chamber() == !gun,
              "release transfers the exact partial reserve once and preserves chamber state");
        Check(step(0.f, receiver) == 0 && reloads[gun] == 0,
              "physical insertion never requests stock reload animation");
        Check(PhysicalBlocksShot(items[gun]) == bool(gun),
              "seating a magazine in an empty gun still waits for the slide");
        visual.pose[free].basis = roots[free].basis;
        const auto state = NativeWeapon::Snapshot();
        const auto rear = Subtract(state.reloadAction, Scale(state.reloadBarrel, 7.f));
        const auto floorFocus = gun ? mask : 0u;
        Check(step(0.f, state.reloadAction, -1, 0, floorFocus) == 0 &&
                  step(1.f, state.reloadAction, -1, 0, floorFocus) == mask &&
                  step(1.f, rear, -1, 0, floorFocus) == mask && step(0.f, rear) == mask &&
                  NativeWeapon::Snapshot().reloadRacks[gun] == 1 && count() == (gun ? 10 : 14) && chamber(),
              "full tracked slide travel chambers both ways and discards only an existing live round");
        Check(!PhysicalBlocksShot(items[gun]), "manual racking re-enables the equipped firearm");
        model->pistol = true;
        step(0.f, state.reloadAction);
        Put(items[gun] + 0x96, 0);
        Put(items[gun] + 0xee, std::uint8_t(0));
        step(0.f, state.reloadAction);
        Check(model->slideLocked, "the last round leaves a pistol slide held to the rear");
        for (unsigned repeat = 0; repeat < 3; ++repeat) {
            const auto old = NativeWeapon::Snapshot().reloadRacks[gun];
            step(0.f, state.reloadAction, -1, 0, mask);
            const auto grabbed = step(1.f, state.reloadAction, -1, 0, mask) == mask;
            const auto released = step(0.f, rear, -1, 0, mask) == mask;
            Check(grabbed && released && !model->slideLocked &&
                      NativeWeapon::Snapshot().reloadRacks[gun] == old + 1 && count() == 0,
                  "an empty gun can cycle repeatedly with either hand even over a floor pickup");
        }
        model->state.Inserted(false);
        Put(items[gun] + 0x96, 1);
        Check(PhysicalBlocksShot(items[gun]),
              "a loaded magazine alone still requires a round in the chamber");
        Put(items[gun] + 0xee, std::uint8_t(1));
        Check(!PhysicalBlocksShot(items[gun]) && !model->state.ActionRequired() && chamber() && count() == 1,
              "a verified native chamber clears stale VR reload state and preserves the round");
    }
    for (unsigned gun = 0; gun < 2; ++gun)
        for (bool colt : {false, true}) {
            const unsigned free = 1 - gun;
            Hand(gun, 100 + gun);
            Hand(free, 0);
            PhysicalGun weapon;
            weapon.item = items[gun];
            weapon.reference = 100 + gun;
            weapon.breakAction = true;
            weapon.revolver = colt;
            weapon.breech.capacity = colt ? 6 : 2;
            weapon.action.entity = 1;
            weapon.hinge.entity = 2;
            weapon.magazine.entity = 3;
            weapon.magazine.geometry = 4;
            weapon.magazine.local = {{{0, 1, 0}, {0, 0, -1}, {1, 0, 0}}, {-2.7f, 9.1f, 16.8f}};
            weapon.action.local = weapon.magazine.local;
            weapon.breech.SetOpen(true, 1);
            NativeWeapon::ReloadAnchors anchors;
            anchors.mounted = true;
            anchors.root = roots[gun];
            Put(weapon.item + 0x96, 0);
            Put(weapon.item + 0xee, std::uint8_t(0));
            reserve = 12;
            PhysicalFrame draw;
            DWORD tick = 500;
            Vec3 mouth{}, barrel{};
            unsigned phase = 0;
            const auto move = [&](float grip, bool pouch, Vec3 palm) {
                draw = {};
                tick += 40;
                auto wrist = roots[free];
                wrist.position = Subtract(palm, {11.f, 0, 0});
                return NativeWeapon::UpdateBreakAction(Fixture::player, weapon, gun, tick, anchors, wrist,
                                                       wrist, palm, grip, true, pouch, true, draw, mouth,
                                                       barrel, phase);
            };
            const auto belt = roots[free].position;
            for (unsigned loaded = 0; loaded < weapon.breech.capacity; loaded += 2) {
                move(0.f, true, belt);
                Check(move(1.f, true, belt) && draw.shellCount == loaded + 2 &&
                          draw.shells[loaded].wrist == free &&
                          draw.shells[loaded].cylinderClip == (colt ? 4u : 0u),
                      "pouch supplies two rounds of the right kind");
                Check(move(1.f, false, mouth) && (draw.seated & (1u << free)),
                      "cartridges catch the open receiver");
                Check(move(0.f, false, Add(mouth, {0, 12.f, 0})) && draw.shellCount == loaded + 2 &&
                          weapon.breech.Loaded() == int(loaded) + 2 && reserve == 10 - int(loaded),
                      "releasing after a small withdrawal shows the inserted pair and debits it once");
            }
            const auto reopen = [&](int rounds) {
                weapon.breech.SetOpen(false, tick);
                tick += 150;
                Put(weapon.item + 0x96, rounds);
                Put(weapon.item + 0xee, std::uint8_t(rounds > 0));
                move(0.f, true, belt);
                weapon.breech.SetOpen(true, tick);
                tick += 150;
                move(0.f, true, belt);
            };
            if (!colt) {
                reopen(2);
                Check(draw.shellCount == 2 && !move(1.f, true, belt) && !weapon.breech.Carrying() &&
                          reserve == 10,
                      "a full shotgun shows both rounds and refuses a pouch grab");
                reopen(1);
                Check(draw.shellCount == 1 && weapon.breech.chambers[0] == H2BreakAction::Load::Empty &&
                          weapon.breech.chambers[1] == H2BreakAction::Load::Live,
                      "one shot leaves only the other barrel occupied");
                const auto survivor = draw.shells[0].pose.position;
                Check(move(1.f, true, belt) && weapon.breech.heldRounds == 1 && draw.shellCount == 2 &&
                          draw.shells[0].wrist == 2 && draw.shells[1].wrist == free && reserve == 10,
                      "one spare appears in the other hand beside one seated shell");
                Check(move(1.f, false, mouth) && weapon.breech.receiver == 0 && move(0.f, false, mouth) &&
                          draw.shellCount == 2 && weapon.breech.Loaded() == 2 && reserve == 9 &&
                          !std::memcmp(&survivor, &draw.shells[1].pose.position, sizeof(Vec3)),
                      "only the vacant barrel receives a shell and the surviving shell stays put");
            }
            const int beforePair = reserve;
            reopen(0);
            Check(draw.shellCount == 0, "an empty action shows no spent cases");
            Check(move(1.f, true, belt) && move(1.f, false, mouth) && move(0.f, false, mouth) &&
                      weapon.breech.Loaded() == 2 && reserve == beforePair - 2 && draw.shellCount == 2,
                  "another pair fills both empty slots in either hand");
        }
    // The displayed prop must use the current solved wrist, independent of a
    // newer render transform for the firearm or an older input pose.
    const auto local = H2BreakAction::InHand(0, settings.unitsPerMetre, true);
    auto& display = physicalFrame;
    display = {};
    display.player = Fixture::player;
    display.tick = GetTickCount();
    display.shellCount = 1;
    display.shells[0] = {local, 20, 0, 0};
    rig.tick = display.tick;
    rig.arm[0].active = true;
    rig.arm[0].holding = false;
    rig.arm[0].wrist = roots[0];
    NativeWeapon::ReloadCartridges shown;
    const auto expected = NativeWeapon::ChildPose(roots[0], local);
    Check(NativeWeapon::BreakShellPoses(Fixture::player, shown) == 1 && shown[0].wrist == 2 &&
              !std::memcmp(&shown[0].pose, &expected, sizeof(expected)),
          "a loose Colt cartridge is rendered from the current solved wrist");
    rig.arm[0].wrist.position = Add(rig.arm[0].wrist.position, {0, 18.f, 0});
    Check(NativeWeapon::BreakShellPoses(Fixture::player, shown) == 1 &&
              std::fabs(shown[0].pose.position.y - expected.position.y - 18.f) < .001f &&
              !std::memcmp(&shown[0].pose.basis, &expected.basis, sizeof(Basis)),
          "a wrist translation carries the held cartridge without rotating its grasp");
    rig.stereoPair = 27;
    Fixture::visual.stereoPair = 26;
    Check(!NativeWeapon::BreakShellPoses(Fixture::player, shown, 28),
          "a previous pair cannot place a magazine in one eye");
    rig.arm[0].holding = true;
    display.shells[0].receiver = true;
    Check(NativeWeapon::BreakShellPoses(Fixture::player, shown, 27) == 1 &&
              std::fabs(shown[0].pose.position.y - expected.position.y - 18.f) < .001f,
          "the cylinder and its cartridges follow the same primary wrist");
    NativeWeaponScale::liveMount = roots[0];
    NativeWeaponScale::liveMount.position.x += 4.f;
    display.shells[0].weapon = items[0];
    display.shells[0].socket = local;
    display.shells[1] = display.shells[0];
    display.shells[1].socket.position.x += 2.58f;
    display.shellCount = 2;
    Check(NativeWeapon::BreakShellPoses(Fixture::player, shown, 27) == 2 &&
              std::fabs(shown[0].pose.position.x - expected.position.x - 4.f) < .001f &&
              std::fabs(shown[0].pose.position.y - expected.position.y) < .001f &&
              std::fabs(shown[1].pose.position.x - shown[0].pose.position.x - 2.58f) < .001f,
          "both shells follow the corrected left receiver instead of inheriting wrist displacement");
    auto* prior = NativeWeapon::Gun(items[0], 100);
    Check(prior != nullptr, "previous mission has a weapon");
    prior->magazine.entity = 0xdeadu;
    prior->state.Ejected();
    physical.held[0] = prior;
    physical.claimed = 2;
    physical.ejectAt[1] = GetTickCount();
    leftRunning = items[0];
    rightReloadRunning = items[1];
    aim.hand[0].active = true;
    aim.hand[0].weapon = items[0];
    geometryPlayer = Fixture::player;
    geometryTick = GetTickCount();
    NativeWeapon::MissionRestarted();
    Check(!physical.held[0] && !physical.claimed && !physical.ejectAt[1] && !leftRunning &&
              !rightReloadRunning && !physicalFrame.shellCount && !NativeWeapon::PhysicalPartsActive(),
          "restart invalidates both hands and published geometry");
    Check(!aim.hand[0].active && !aim.hand[0].weapon && !geometryPlayer && !geometryTick,
          "restart invalidates cached aim and geometry ownership even when native addresses are reused");
    auto* rebuilt = NativeWeapon::Gun(items[0], 100);
    Check(rebuilt && !rebuilt->state.Detached() && rebuilt->magazine.entity == base + 0x30200,
          "identical post-restart item handles resolve the new magazine in the weapon");
    // A break-action reload must refresh the native cylinder/barrel and
    // release lever when the game has rebuilt the geometry tree.
    {
        const auto root = base + 0x30000, clip = root + 0x100;
        const auto action = root + 0x500, hinge = root + 0x680;
        const auto actionEntity = root + 0x580, hingeEntity = root + 0x700;
        Put(clip + 0x60, action);
        Put(action + 0x60, hinge);
        const CameraPose local{roots[0].basis, {}};
        Put(action, local);
        Put(hinge, local);
        Put(action + 0x50, root);
        Put(hinge + 0x50, root);
        Put(action + 0x54, actionEntity);
        Put(hinge + 0x54, hingeEntity);
        Put(actionEntity, table);
        Put(hingeEntity, table);
        Put(actionEntity + 8, action);
        Put(hingeEntity + 8, hinge);
        Put(actionEntity + 4, root + 0x780);
        Put(hingeEntity + 4, root + 0x800);
        Put(root + 0x780, "Bolt");
        Put(root + 0x800, "Release");
        PhysicalGun breakGun;
        breakGun.item = items[0];
        breakGun.breakAction = true;
        breakGun.breech.capacity = 2;
        breakGun.breech.Observe(1);
        breakGun.breech.open = true;
        NativeWeapon::RefreshMagazine(breakGun);
        Check(breakGun.magazine.entity == base + 0x30200 && breakGun.action.entity == actionEntity &&
                  breakGun.hinge.entity == hingeEntity && breakGun.breech.open &&
                  breakGun.breech.Loaded() == 1,
              "break-action rebinding preserves the live shell and opening state");
    }
    // The original engine may retain a template part beside its live clone.
    // Changing the clone reference must rebind a cached gun in either hand.
    {
        const auto root = base + 0x30000, clip = root + 0x100, oldClip = root + 0x200;
        const auto action = root + 0x500, hinge = root + 0x680;
        const auto actionEntity = root + 0x580, hingeEntity = root + 0x700;
        const auto clone = root + 0x880, cloneEntity = root + 0x900;
        Put(hinge + 0x60, clone);
        Put(clone, CameraPose{roots[0].basis, {}});
        Put(clone + 0x50, root);
        Put(clone + 0x54, cloneEntity);
        Put(clone + 0x68, 0x20u);
        Put(cloneEntity, table);
        Put(cloneEntity + 4, root + 0x300);
        Put(cloneEntity + 8, clone);
        Put(action + 0x68, 0x20u);
        Put(hinge + 0x68, 0x20u);
        Put(root + 0x780, "Slide");
        Put(root + 0x800, "Slide");
        partRefs[0] = oldClip;
        partRefs[1] = cloneEntity;
        partRefs[2] = actionEntity;
        partRefs[3] = hingeEntity;
        nativePartRefsVerified = true;
        Put(items[0] + 0xdb, 403u);
        Put(items[0] + 0xdf, 401u);
        rebuilt->barrett = true;
        rebuilt->state.Ejected();
        Check(NativeWeapon::Gun(items[0], 100) == rebuilt && rebuilt->magazine.entity == cloneEntity &&
                  rebuilt->alternateMagazine == oldClip && rebuilt->action.entity == hingeEntity &&
                  rebuilt->alternateAction == actionEntity && rebuilt->state.Detached(),
              "native clip and slide clones win over template duplicates while preserving reload state");
        Put(items[0] + 0xdb, 402u);
        Put(items[0] + 0xdf, 400u);
        Check(NativeWeapon::Gun(items[0], 100) == rebuilt && rebuilt->magazine.entity == oldClip &&
                  rebuilt->alternateMagazine == cloneEntity && rebuilt->action.entity == actionEntity &&
                  rebuilt->state.Detached(),
              "new clone references on the same weapon rebind both moving parts");
        partRefs[1] = base + 0x31200;
        Put(items[0] + 0xdf, 401u);
        Check(NativeWeapon::Gun(items[0], 100) == rebuilt && rebuilt->magazine.entity == oldClip,
              "a native reference to another weapon cannot select its magazine");
        Put(hinge + 0x60, std::uintptr_t(0));
        Check(NativeWeapon::Gun(items[0], 100, true) == rebuilt && !rebuilt->alternateMagazine &&
                  rebuilt->state.Detached(),
              "re-equipping refreshes the tree even when its root and native references stay unchanged");
        rebuilt->pistol = true;
        rebuilt->barrett = false;
        const auto rest = rebuilt->action.local;
        CameraPose locked = rest;
        locked.position.z -= 3.2f;
        Put(action, locked);
        rebuilt->slideLocked = rebuilt->slideControlled = true;
        NativeWeapon::RefreshMagazine(*rebuilt);
        Check(rebuilt->action.entity == actionEntity &&
                  std::fabs(rebuilt->action.local.position.z - rest.position.z) < .001f,
              "refresh while the pistol slide is held open preserves its neutral pose");
        // A fresh live clone may already be locked. Resolve its neutral
        // position against the identical authored slide mesh.
        const auto model = base + 0x34000, modelRoot = model + 0x100, modelSlide = model + 0x200,
                   modelEntity = model + 0x300;
        Put(model, table);
        Put(model + 8, modelRoot);
        Put(model + 0x50, modelSlide);
        Put(modelRoot + 0x54, model);
        Put(modelSlide, rest);
        Put(modelSlide + 0x50, modelRoot);
        Put(modelSlide + 0x54, modelEntity);
        Put(modelSlide + 0x68, 0x20u);
        Put(modelEntity, table);
        Put(modelEntity + 8, modelSlide);
        Put(modelEntity + 4, root + 0x780);
        PhysicalGun freshPistol;
        freshPistol.item = items[0];
        freshPistol.pistol = true;
        NativeWeapon::RefreshMagazine(freshPistol, model);
        Check(freshPistol.actionNeutralVerified && freshPistol.action.entity == actionEntity &&
                  std::fabs(freshPistol.action.local.position.z - rest.position.z) < .001f,
              "a pistol first acquired with an open slide uses its authored neutral transform");
        Put(action, rest);
        nativePartRefsVerified = false;
        Put(clip + 0x60, std::uintptr_t(0));
    }
    // Failed template resolution never reserves a physical-cache slot.
    NativeWeapon::MissionRestarted();
    Put(items[0] + 0x60, 9999u);
    Check(!NativeWeapon::Gun(items[0], 100) && !physical.guns[0].item,
          "missing native template is retried instead of caching an unknown weapon");
    Put(items[0] + 0x60, 300u);
    auto* recovered = NativeWeapon::Gun(items[0], 100);
    Check(recovered && recovered->typeReference == 300, "same item resolves once its template is available");
    recovered->state.Ejected();
    Put(items[0] + 0x60, 301u);
    auto* changed = NativeWeapon::Gun(items[0], 100);
    Check(changed == recovered && changed->typeReference == 301 && !changed->state.Detached(),
          "native template replacement invalidates the old chamber and magazine state");
    Put(items[0] + 0x60, 300u);
    changed = NativeWeapon::Gun(items[0], 100);
    for (unsigned i = 1; i < physical.guns.size(); ++i) {
        physical.guns[i].item = base + 0x280000 + i * 16;
        physical.guns[i].reference = 1000 + i;
    }
    auto* second = NativeWeapon::Gun(items[1], 101);
    Check(second && second != changed && second->reference == 101 && changed->reference == 100,
          "full cache reclaims destroyed items without losing live weapons");
    std::uint32_t remainingFlags = 0;
    Check(Read(Fixture::player + 0x1178, remainingFlags) && remainingFlags == 0x80u,
          "reload keeps unrelated player input bits");
    VirtualFree(memory, 0, MEM_RELEASE);
    std::printf("H2 native independent reload and other-hand fire: %u checks PASS\n", checks);
}
