#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "native_weapon.hpp"
#include "native_weapon_math.hpp"
#include "game/player/native_rig.hpp"
#include "native_grip.hpp"
#include "native_pair_equip.hpp"
#include "h2_pair_equip_guard.hpp"
#include "native_weapon_scale.hpp"
#include "h2_weapon_scale_math.hpp"
#include "h2_weapon_scale_ownership.hpp"
#include "h2_weapon_scale_policy.hpp"
#include "h2_physical_reload.hpp"
#include "h2_break_action.hpp"
#include "native_world_items.hpp"
#include "game/player/native_hands.hpp"
#include "game/player/native_camera.hpp"
#include "game/player/native_body.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "game/player/h2_animation_state.hpp"
#include "game/vr_bridge.hpp"
#include "native_optic.hpp"
#include <atomic>
#include <algorithm>
#include <array>
#include <cstring>
#include <cstdio>

extern "C" {
void* H2ScaledMuzzleTrampoline = nullptr;
void __cdecl H2ApplyScaledMuzzle(const std::uint32_t*);
}

static_assert(sizeof(void*) == 4, "H2 native weapon hooks require x86");
namespace {
using namespace NativeCameraMath;
constexpr std::uintptr_t kTargetRva = 0x76FA0, kFireRva = 0x772A0, kRootRva = 0x738E0, kResolveRva = 0x24330;
using Target = void(__thiscall*)(void*, const Vec3*);
using Fire = void(__thiscall*)(void*);
using Reload = void(__thiscall*)(void*, void*);
using Count = int(__thiscall*)(void*);
using NativeReserve = int(__thiscall*)(void*, void*);
using SetReserve = void(__thiscall*)(void*, void*, int);
using SetLoaded = void(__thiscall*)(void*, int);
using NativeBusy = bool(__thiscall*)(void*, int);
using ReloadFactory = std::uintptr_t(__thiscall*)(void*, unsigned);
using BulletDirection = void(__thiscall*)(void*, const Vec3*, float, unsigned);
BulletDirection originalBullet = nullptr;
using Root = void(__thiscall*)(void*, Basis*, Vec3*);
using Resolve = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
Target originalTarget = nullptr;
Fire originalFire = nullptr;
Fire originalStart = nullptr, originalStop = nullptr;
Reload originalReload = nullptr;
ReloadFactory originalReloadFactory = nullptr;
bool reloadFactoryInstalled = false;
struct ReloadDispatch {
    std::uintptr_t player = 0, item = 0;
};
thread_local ReloadDispatch reloadDispatch;
NativeWeaponMath::PendingLeftReload pendingLeft;
NativeWeaponMath::ReloadButton reloadButton, leftReloadButton;
thread_local std::uintptr_t inventoryInputPlayer = 0;
namespace Physical = H2PhysicalReload;
struct PhysicalMesh {
    std::uintptr_t entity = 0, geometry = 0;
    CameraPose local{};
};
enum class Feed { Magazine, Tube, Belt, Crossbow };
// ClassInit2 stores references to the live Slide and Clip clones. The root
// and first child also identify attachment trees for weapons without clones.
struct PartStamp {
    std::uintptr_t root = 0, firstChild = 0;
    struct {
        std::uint32_t slide = 0, clip = 0;
    } native;
    bool operator==(const PartStamp& other) const {
        return root == other.root && firstChild == other.firstChild && native.slide == other.native.slide &&
               native.clip == other.native.clip;
    }
};
bool nativePartRefsVerified = false;
struct PhysicalGun {
    std::uintptr_t item = 0;
    std::uint32_t reference = 0, typeReference = 0, dropTick = 0;
    Physical::State state;
    H2BreakAction::State breech;
    PhysicalMesh magazine, action, hinge, ejection;
    PartStamp parts;
    bool partsBound = false;
    std::uintptr_t alternateMagazine = 0, alternateAction = 0;
    H2FirearmGrip::Model model;
    CameraPose dropped{}, carryLocal{};
    Vec3 magazineCentre{};
    float floor = 0.f;
    bool measured = false, pistol = false, magazineAligned = false, breakAction = false, revolver = false;
    bool slideLocked = false, slideControlled = false, actionNeutralVerified = false;
    bool r93 = false, barrett = false;
    Feed feed = Feed::Magazine;
    int previousLoaded = -1;
    DWORD dockStarted = 0;
    char typeName[64]{};
};
struct PhysicalRuntime {
    std::uintptr_t player = 0, scene = 0;
    std::array<PhysicalGun, 64> guns{};
    PhysicalGun* held[2]{};
    NativeWeaponMath::ReloadButton button[2];
    DWORD ejectAt[2]{};
    unsigned claimed = 0;
} physical;
struct PhysicalDraw {
    std::uintptr_t item = 0, entity = 0;
    NativeWeapon::PhysicalPart motion;
};
struct PhysicalFrame {
    DWORD tick = 0;
    std::uintptr_t player = 0;
    PhysicalDraw part[8]{};
    NativeWeapon::ReloadCartridges shells{};
    CameraPose seatedWrist[2]{}, primaryWrist[2]{};
    unsigned relativeSeats = 0;
    unsigned shellCount = 0;
    unsigned count = 0, carrying = 0, seated = 0;
    Vec3 actions[2]{};
    unsigned actionMask = 0;
} physicalFrame;
std::atomic<DWORD> physicalPartsTick{0};
std::atomic<std::uint64_t> reloadPouchGrasps{0}, reloadGestureAttempts{0};
std::atomic<std::uint64_t> gestureReloads[2]{};
std::atomic<std::uint64_t> reloadEjects[2]{}, reloadRacks[2]{};
NativeReloadAudio::PlayCue reloadSound = nullptr;
std::uintptr_t reloadPlayer = 0, reloadLeftItem = 0;
std::uintptr_t leftRunning = 0, leftArmingPlayer = 0, leftArmingItem = 0;
std::uint32_t leftRunningReference = 0;
bool leftArmed = false;
std::uintptr_t rightReloadRunning = 0, rightArmingPlayer = 0, rightArmingItem = 0;
std::uintptr_t rightNativeStart = 0;
std::uint32_t rightReloadReference = 0;
bool rightReloadArmed = false;
std::atomic<std::uint64_t> independentReloadFireStarts[2]{};
std::uintptr_t image = 0;
NativeWeapon::Settings settings;
std::atomic<int> physicalReloadOverride{-1};
bool UsesPhysicalReload() {
    const auto current = physicalReloadOverride.load();
    return current < 0 ? settings.physicalReload : current != 0;
}
std::atomic<bool> installed{false}, enabled{false};
std::atomic<std::uint64_t> targets{0}, shots{0}, passthrough{0}, rejected{0};
SRWLOCK lock = SRWLOCK_INIT;
unsigned reloadGunSide = 2;
Vec3 reloadPouch{}, reloadSeat{};
Vec3 reloadAction{}, reloadBarrel{}, reloadPalm{};
unsigned reloadPhase = 0;
NativeWeapon::AimFrame aim;
NativeWeapon::ShotTrace latestShot;
NativeWeapon::LeftScopedStart leftScopedStart;
std::uintptr_t leftDiagnosticPlayer = 0, leftDiagnosticItem = 0;
NativeWeapon::Log logger = nullptr;
H2WeaponGeometry::Snapshot geometrySnapshot[2]{};
std::uintptr_t geometryPlayer = 0;
DWORD geometryTick = 0;
std::atomic<std::uint64_t> tracedProjectiles{0};
struct MuzzleScale {
    Vec3 native{}, pivot{};
    float factor = 1.f;
    Vec3 translated{};
    bool hasTranslation = false;
};
bool scaleMuzzleInstalled = false;
std::atomic<std::uint64_t> scaleMuzzleApplied{0}, scaleMuzzleRejected{0};
struct ShotContext {
    bool active = false;
    NativeWeapon::ShotTrace shot;
    MuzzleScale scale;
};
thread_local ShotContext shotContext;
template <class T> bool Read(std::uintptr_t at, T& out) {
    SIZE_T got = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &out, sizeof out, &got) &&
           got == sizeof out;
}
template <class T> bool Write(std::uintptr_t at, const T& value) {
    SIZE_T written = 0;
    return at &&
           WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof value,
                              &written) &&
           written == sizeof value;
}
template <std::size_t N>
bool CodeBytes(std::uintptr_t method, unsigned skip, const unsigned char (&expected)[N]) {
    std::array<unsigned char, N> seen{};
    return method >= image + H2ExeProfile::CodeBeginRva() &&
           method + skip + N <= image + H2ExeProfile::CodeEndRva() && Read(method + skip, seen) &&
           !std::memcmp(seen.data(), expected, N);
}
bool Matching(std::uintptr_t rva, const unsigned char* expected, std::size_t count) {
    unsigned char bytes[48]{};
    SIZE_T got = 0;
    return count <= sizeof bytes &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(image + H2ExeProfile::Rva(rva)),
                             bytes, count, &got) &&
           got == count && H2ExeProfile::Matches(rva, bytes, expected, count);
}
std::uintptr_t ResolveRef(std::uint32_t ref) {
    std::uintptr_t system = 0, db = 0, locator = 0;
    if (!ref || !Read(image + H2ExeProfile::Rva(0x2A8C64), system) || !Read(system + 0x98, db) ||
        !Read(db + 4, locator) || !locator)
        return 0;
    return reinterpret_cast<Resolve>(image + H2ExeProfile::Rva(kResolveRva))(reinterpret_cast<void*>(db),
                                                                             ref);
}
bool DiagnosticType(std::uintptr_t item, std::uint32_t& reference, std::uintptr_t& type, char (&name)[64]) {
    std::uintptr_t text = 0;
    if (!Read(item + 0x60, reference) || !reference || !(type = ResolveRef(reference)))
        return false;
    if (Read(type + 4, text) && Read(text, name)) {
        if (!std::memchr(name, 0, sizeof name))
            name[sizeof name - 1] = 0;
        for (auto& character : name)
            if (character && static_cast<unsigned char>(character) < 32)
                character = '?';
    }
    return true;
}
void CaptureLeftScopedStart(std::uintptr_t player, std::uintptr_t item) {
    AcquireSRWLockExclusive(&lock);
    if (leftDiagnosticPlayer == player && leftDiagnosticItem == item) {
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    leftDiagnosticPlayer = player;
    leftDiagnosticItem = item;
    ReleaseSRWLockExclusive(&lock);
    const auto read = [](auto at, auto& value) { return Read(at, value); };
    H2HandLayout::Hand left;
    NativeWeapon::LeftScopedStart next;
    next.tick = GetTickCount();
    next.player = player;
    next.item = item;
    std::uintptr_t playerTable = 0, typeTable = 0, scopeGetter = 0;
    std::uint8_t scoped = 0;
    if (!Read(player, playerTable) || playerTable != image + H2ExeProfile::Rva(0x258b60) ||
        !H2HandLayout::ReadHand(image, player, 0, read, left) || !left.active ||
        ResolveRef(left.reference) != item || !NativeWeaponMath::WeaponClass(item, read) ||
        !Read(item, next.table) || !DiagnosticType(item, next.typeReference, next.type, next.typeName) ||
        !Read(next.type, typeTable) || !Read(typeTable + 0x30c, scopeGetter) ||
        scopeGetter != image + H2ExeProfile::Rva(0x75600) || !Read(next.type + 0xe2, scoped) || scoped != 1)
        return;
    next.reference = left.reference;
    next.validFields |= 1;
    // Verified ZItemWeapon table: +304 target, +364 Start771B0,
    // +368 Stop77280 and +36C Fire772A0. These are observations only.
    const bool targetRead = Read(next.table + 0x304, next.target),
               startRead = Read(next.table + 0x364, next.start);
    const bool stopRead = Read(next.table + 0x368, next.stop), fireRead = Read(next.table + 0x36c, next.fire);
    if (targetRead && startRead && stopRead && fireRead)
        next.validFields |= 2;
    H2HandLayout::Hand right;
    if (H2HandLayout::ReadHand(image, player, 1, read, right)) {
        next.validFields |= 4;
        next.rightReference = right.reference;
        next.rightActive = right.active;
        if (right.reference && (next.rightItem = ResolveRef(right.reference)) &&
            Read(next.rightItem, next.rightTable) &&
            DiagnosticType(next.rightItem, next.rightTypeReference, next.rightType, next.rightTypeName))
            next.validFields |= 8;
        if (next.rightTable && Read(next.rightTable + 0x304, next.rightTarget))
            next.validFields |= 16;
    }
    // Native ZIKTARGET at player+293: callback getter46FCC0 copies +3D..4C;
    // scalar getters use +00, +31 (float bits), +35 (signed clock), +39 (ref).
    const auto ik = player + 0x293;
    if (Read(ik, next.ikActive) && Read(ik + 0x31, next.ikDurationBits) &&
        Read(ik + 0x35, next.ikSignedClock) && Read(ik + 0x39, next.ikTargetReference) &&
        Read(ik + 0x3d, next.ikCallback))
        next.validFields |= 32;
    H2HandLayout::Hand current;
    if (!H2HandLayout::ReadHand(image, player, 0, read, current) || !current.active ||
        current.reference != left.reference || ResolveRef(current.reference) != item)
        return;
    AcquireSRWLockExclusive(&lock);
    leftScopedStart = next;
    ReleaseSRWLockExclusive(&lock);
    if (logger) {
        char message[1200]{};
        std::snprintf(
            message, sizeof message,
            "H2 left scoped native Start: player=%08lx item=%08lx ref=%08lx table=%08lx type=%08lx "
            "typeRef=%08lx name=%.63s "
            "target304=%08lx start364=%08lx stop368=%08lx fire36C=%08lx rightItem=%08lx rightRef=%08lx "
            "rightActive=%u rightTable=%08lx "
            "rightType=%08lx rightTypeRef=%08lx rightName=%.63s rightTarget304=%08lx "
            "ikActive=%u ikDurationBits=%08lx ikSignedClock=%ld ikTargetRef=%08lx "
            "ikCallback=[%08lx,%08lx,%08lx,%08lx] valid=%02lx",
            static_cast<unsigned long>(next.player), static_cast<unsigned long>(next.item),
            static_cast<unsigned long>(next.reference), static_cast<unsigned long>(next.table),
            static_cast<unsigned long>(next.type), static_cast<unsigned long>(next.typeReference),
            next.typeName, static_cast<unsigned long>(next.target), static_cast<unsigned long>(next.start),
            static_cast<unsigned long>(next.stop), static_cast<unsigned long>(next.fire),
            static_cast<unsigned long>(next.rightItem), static_cast<unsigned long>(next.rightReference),
            unsigned(next.rightActive), static_cast<unsigned long>(next.rightTable),
            static_cast<unsigned long>(next.rightType), static_cast<unsigned long>(next.rightTypeReference),
            next.rightTypeName, static_cast<unsigned long>(next.rightTarget), unsigned(next.ikActive),
            static_cast<unsigned long>(next.ikDurationBits), static_cast<long>(next.ikSignedClock),
            static_cast<unsigned long>(next.ikTargetReference),
            static_cast<unsigned long>(next.ikCallback[0]), static_cast<unsigned long>(next.ikCallback[1]),
            static_cast<unsigned long>(next.ikCallback[2]), static_cast<unsigned long>(next.ikCallback[3]),
            static_cast<unsigned long>(next.validFields));
        logger(message);
    }
}
bool OtherHandReload(std::uintptr_t player, std::uintptr_t item, unsigned side);
int Managed(std::uintptr_t item, std::uintptr_t& player) {
    const auto context = NativeCamera::InputContext();
    if (!enabled || !installed || !VRBridge::Ready() ||
        (context != VRIPC::kInputGame && context != VRIPC::kInputOptic))
        return -1;
    player = NativeCamera::Snapshot().player;
    std::uint32_t vt = 0, mode = 0;
    unsigned char action = 0;
    if (!Read(player, vt) || vt != image + H2ExeProfile::Rva(0x258B60) || !Read(player + 0x11F0, mode) ||
        !Read(player + 0x11E0, action))
        return -1;
    if (context == VRIPC::kInputGame && mode != 1)
        return -1;
    if (!NativeWeaponMath::WeaponClass(item, [](auto at, auto& value) { return Read(at, value); }))
        return -1;
    std::uintptr_t table = 0, set = 0;
    std::uint32_t muzzleRef = 0;
    if (!Read(item, table) || !Read(table + 0x304, set) || set != image + H2ExeProfile::Rva(kTargetRva) ||
        !Read(item + 0xAB, muzzleRef) || !muzzleRef)
        return -1;
    const auto side = H2HandLayout::OwnedHand(
        image, player, item, [](auto at, auto& value) { return Read(at, value); }, ResolveRef);
    if (context == VRIPC::kInputGame && action &&
        (side < 0 || !OtherHandReload(player, item, static_cast<unsigned>(side))))
        return -1;
    return side;
}
// Validate the exact H2 player and owned weapon without depending on the
// transient action bit: it can change while a native reload is in progress.
int ReloadSide(std::uintptr_t player, std::uintptr_t item) {
    const auto context = NativeCamera::InputContext();
    std::uint32_t vt = 0, muzzleRef = 0;
    std::uintptr_t table = 0, get = 0, target = 0;
    if (!installed || (!enabled && !UsesPhysicalReload()) || !VRBridge::Ready() ||
        (context != VRIPC::kInputGame && context != VRIPC::kInputOptic) ||
        player != NativeCamera::Snapshot().player || !Read(player, vt) ||
        vt != image + H2ExeProfile::Rva(0x258B60) ||
        !NativeWeaponMath::WeaponClass(item, [](auto at, auto& value) { return Read(at, value); }) ||
        !Read(item, table) || !Read(table + 0x338, get) || get != image + H2ExeProfile::Rva(0x76F10) ||
        !Read(table + 0x304, target) || target != image + H2ExeProfile::Rva(kTargetRva) ||
        !Read(item + 0xAB, muzzleRef) || !muzzleRef)
        return -1;
    return H2HandLayout::OwnedHand(
        image, player, item, [](auto at, auto& value) { return Read(at, value); }, ResolveRef);
}
std::uintptr_t ReserveGetter(std::uintptr_t player) {
    std::uintptr_t table = 0, getter = 0;
    // Absolute DB addresses differ by build. Verify the position-independent
    // GetAmmoCount body at the validated ZHitman vtable slot (GOG 4818B0).
    constexpr unsigned char code[] = {0x53, 0x8b, 0xd9, 0x8b, 0x88, 0x98, 0,    0,    0,   0x8a,
                                      0x81, 0x98, 0x0b, 0,    0,    0x84, 0xc0, 0x56, 0x57};
    return image && Read(player, table) && table == image + H2ExeProfile::Rva(0x258B60) &&
                   Read(table + 0x528, getter) && CodeBytes(getter, 5, code)
               ? getter
               : 0;
}
bool ReserveRounds(std::uintptr_t player, std::uintptr_t firearm, int& reserve) {
    const auto getter = ReserveGetter(player);
    if (!getter ||
        !NativeWeaponMath::WeaponClass(firearm, [](auto at, auto& value) { return Read(at, value); }))
        return false;
    const int count = reinterpret_cast<NativeReserve>(getter)(reinterpret_cast<void*>(player),
                                                              reinterpret_cast<void*>(firearm));
    if (count < 0 || count > Physical::MaxReserve)
        return false;
    reserve = count;
    return true;
}
bool NativeRoundReady(std::uintptr_t item) {
    int loaded = 0;
    unsigned char chamber = 0;
    return Read(item + 0x96, loaded) && loaded > 0 && Read(item + 0xee, chamber) && chamber == 1;
}
bool PhysicalBlocksShot(std::uintptr_t item) {
    if (!UsesPhysicalReload())
        return false;
    for (auto* gun : physical.held)
        if (gun && gun->item == item) {
            if (gun->breakAction)
                return gun->breech.BlocksShot(GetTickCount());
            if (!gun->state.ActionRequired())
                return false;
            // Native equip/reload can chamber a gun while the physical grip is
            // suspended. Preserve the native round and clear the stale latch.
            if (!NativeRoundReady(item))
                return true;
            gun->state.Racked();
            gun->slideLocked = false;
            return false;
        }
    return false;
}
// A native single-hand reload owns its clip, not the other independently held
// firearm. Never treat an arbitrary actor-busy state as permission to fire.
bool OtherHandReload(std::uintptr_t player, std::uintptr_t item, unsigned side) {
    if (side > 1 || !installed || !enabled || !VRBridge::Ready() ||
        NativeCamera::InputContext() != VRIPC::kInputGame || player != NativeCamera::Snapshot().player)
        return false;
    const auto reader = [](auto at, auto& value) { return Read(at, value); };
    unsigned mode = 0;
    std::uintptr_t controller = 0, action = 0;
    H2AnimationState::Ownership state;
    if (!Read(player + 0x11f0, mode) || mode != 1 || !Read(player + 0x1f5, controller) || !controller ||
        !Read(controller, action) || !action || !H2AnimationState::Capture(image, player, reader, state))
        return false;
    H2HandLayout::Hand hands[2];
    std::uintptr_t items[2]{};
    for (unsigned hand = 0; hand < 2; ++hand)
        if (!H2HandLayout::ReadHand(image, player, hand, reader, hands[hand]) || !hands[hand].active ||
            !(items[hand] = ResolveRef(hands[hand].reference)) ||
            ReloadSide(player, items[hand]) != static_cast<int>(hand) ||
            !NativeGrip::IsFirearmOwned(player, hand))
            return false;
    const bool reload = side ? H2AnimationState::IndependentLeftReload(state, true, hands[0].reference, true,
                                                                       hands[1].reference, true)
                             : H2AnimationState::IndependentRightReload(state, true, hands[0].reference, true,
                                                                        hands[1].reference, true);
    // +F1/+F2 are native firing/pending-fire flags, not reload ownership
    // (77F50 state 3 sets them; state 0 clears them). A running burst, or its
    // last round emptying +96, must not turn the free hand into a busy hand.
    // Only the exact current C/D action selects the reloading weapon.
    if (!reload || items[0] == items[1] || items[side] != item)
        return false;
    NativeHands::VisualTargets tracking;
    NativeRig::VisualFrame rig;
    const auto now = GetTickCount();
    if (!NativeHands::GetVisualTargets(tracking) || tracking.player != player || !tracking.active[side] ||
        !tracking.tick || now - tracking.tick > 100 || !NativeRig::VisualSnapshot(rig) ||
        rig.player != player || !rig.tick || now - rig.tick > 100 || !rig.arm[side].active ||
        !rig.arm[side].holding)
        return false;
    std::uintptr_t againController = 0, againAction = 0;
    H2AnimationState::Ownership again;
    if (!Read(player + 0x1f5, againController) || againController != controller ||
        !Read(controller, againAction) || againAction != action ||
        !H2AnimationState::Capture(image, player, reader, again) || again.kind != state.kind ||
        again.hands != state.hands || again.dualReload != state.dualReload)
        return false;
    for (unsigned hand = 0; hand < 2; ++hand) {
        H2HandLayout::Hand current;
        if (!H2HandLayout::ReadHand(image, player, hand, reader, current) || !current.active ||
            current.reference != hands[hand].reference || ResolveRef(current.reference) != items[hand])
            return false;
    }
    return true;
}
bool MagazineHasAmmo(std::uintptr_t item) {
    int magazine = 0;
    return Read(item + 0x96, magazine) && magazine > 0;
}
bool ReloadBusy(std::uintptr_t player) {
    std::uintptr_t vt = 0, busy = 0;
    return !Read(player, vt) || vt != image + H2ExeProfile::Rva(0x258B60) || !Read(vt + 0x3BC, busy) ||
           busy != image + H2ExeProfile::Rva(0x709E0) ||
           reinterpret_cast<NativeBusy>(busy)(reinterpret_cast<void*>(player), -1);
}
bool MagazineNeedsReload(std::uintptr_t item) {
    std::uintptr_t table = 0, get = 0;
    int magazine = 0;
    if (!Read(item, table) || !Read(table + 0x340, get) || get != image + H2ExeProfile::Rva(0x76F20) ||
        !Read(item + 0x96, magazine) || magazine < 0)
        return false;
    const int capacity = reinterpret_cast<Count>(get)(reinterpret_cast<void*>(item));
    return capacity > 0 && magazine < capacity;
}
void ClearReloadRequests(std::uintptr_t player, std::uint32_t mask) {
    std::uint32_t requests = 0;
    if (Read(player + 0x1178, requests) && (requests & mask))
        Write(player + 0x1178, requests & ~mask);
}
void __fastcall ReloadHook(void* self, void*, void* weapon) {
    const auto player = reinterpret_cast<std::uintptr_t>(self),
               argument = reinterpret_cast<std::uintptr_t>(weapon);
    if (player && VRBridge::Ready() && player == NativeCamera::Snapshot().player) {
        const auto context = NativeCamera::InputContext();
        if (player == inventoryInputPlayer || context == VRIPC::kInputInventory) {
            ClearReloadRequests(player, NativeWeaponMath::ReloadBit(0) | NativeWeaponMath::ReloadBit(1));
            return;
        }
    }
    // The game's null path calls vtable+4D4 (0x481070), the right ZIKHAND
    // getter. Resolve that exact active hand for the gate; retain the original
    // null argument when calling native code so its behaviour stays intact.
    std::uintptr_t rightItem = 0;
    if (!argument && player == NativeCamera::Snapshot().player) {
        H2HandLayout::Hand right;
        if (H2HandLayout::ReadHand(
                image, player, 1, [](auto at, auto& value) { return Read(at, value); }, right) &&
            right.active)
            rightItem = ResolveRef(right.reference);
    }
    const auto item = NativeWeaponMath::ReloadItem(argument, rightItem);
    const int side = item ? ReloadSide(player, item) : -1;
    int magazine = 0;
    std::uint32_t requests = 0;
    if (side >= 0 && UsesPhysicalReload()) {
        ClearReloadRequests(player, NativeWeaponMath::ReloadBit(static_cast<unsigned>(side)));
        return;
    }
    if (side >= 0 && VRBridge::Ready() && player == NativeCamera::Snapshot().player &&
        Read(item + 0x96, magazine) && Read(player + 0x1178, requests) &&
        !NativeWeaponMath::AllowNativeReload(magazine, requests, static_cast<unsigned>(side)))
        return;
    // Scope only the synchronous native dispatch of this validated owned item.
    // The factory validates both hand references and the selected hand's
    // native clip again before replacing the dual-pistol action.
    const auto prior = reloadDispatch;
    if (side >= 0)
        reloadDispatch = {player, item};
    originalReload(self, weapon);
    reloadDispatch = prior;
}
std::uintptr_t __fastcall ReloadFactoryHook(void* actor, void*, unsigned kind) {
    const auto player = reinterpret_cast<std::uintptr_t>(actor);
    const auto lease = reloadDispatch;
    const unsigned side = kind == 0xCu ? 0u : 1u;
    if (reloadFactoryInstalled && (kind == 0xCu || kind == 0xDu) && lease.player == player && lease.item &&
        ReloadSide(player, lease.item) == static_cast<int>(side)) {
        H2HandLayout::Hand left, right;
        std::uintptr_t clip = 0, clipTable = 0;
        const bool handsValid =
            H2HandLayout::ReadHand(
                image, player, 0, [](auto at, auto& v) { return Read(at, v); }, left) &&
            H2HandLayout::ReadHand(image, player, 1, [](auto at, auto& v) { return Read(at, v); }, right);
        const bool clipValid =
            Read(player + (side ? 0x24d : 0x249), clip) && clip && Read(clip, clipTable) && clipTable;
        const auto current = handsValid && (side ? right.active : left.active)
                                 ? ResolveRef(side ? right.reference : left.reference)
                                 : 0;
        // Native 483DB0 chooses kind D first when both ZIKHAND references
        // resolve to the same item. Only verified shared pistols qualify;
        // shared two-handed rifles retain the engine's original factory.
        const bool sharedPistol = side && handsValid && left.active && right.active &&
                                  left.reference == right.reference && NativeGrip::IsPistolOwned(player, 0) &&
                                  NativeGrip::IsPistolOwned(player, 1);
        const bool matches =
            side
                ? NativeWeaponMath::ScopedRightFactory(reloadFactoryInstalled, kind, player, lease.player,
                                                       lease.item, current, left.active, left.reference,
                                                       right.active, right.reference, clipValid, sharedPistol)
                : NativeWeaponMath::ScopedLeftFactory(reloadFactoryInstalled, kind, player, lease.player,
                                                      lease.item, current, left.active, left.reference,
                                                      right.active, right.reference, clipValid);
        if (matches) {
            // H2 ZActor factory 480A70 cases C/D (480E40/480DDC) create
            // the selected hand's native reload clip; ammo is never written.
            const auto action =
                reinterpret_cast<ReloadFactory>(image + H2ExeProfile::Rva(0x80A70))(actor, kind);
            if (action)
                return action;
        }
    }
    return originalReloadFactory(actor, kind);
}
bool BuildPoint(std::uintptr_t player, std::uintptr_t item, unsigned side, Vec3& target,
                NativeWeapon::AimTarget& result, MuzzleScale* scaleOutput = nullptr,
                const NativeHands::VisualTargets* trackingSnapshot = nullptr,
                const NativeRig::VisualFrame* rigSnapshot = nullptr) {
    if (side > 1)
        return false;
    NativeHands::VisualTargets tracking;
    NativeRig::VisualFrame rig;
    const bool optic =
        NativeOptic::Target(player, item, side, target, settings.aimRangeMetres * settings.unitsPerMetre);
    if (!optic) {
        if (trackingSnapshot)
            tracking = *trackingSnapshot;
        else if (!NativeHands::GetVisualTargets(tracking))
            return false;
        if (rigSnapshot)
            rig = *rigSnapshot;
        else if (!NativeRig::VisualSnapshot(rig))
            return false;
        if (tracking.player != player || !tracking.active[side] || rig.player != player ||
            !rig.arm[side].active || !rig.arm[side].holding)
            return false;
    }
    std::uint32_t ref = 0;
    std::uintptr_t align = 0, geometry = 0;
    Vec3 local, muzzle, direction;
    CameraPose root;
    if (!Read(item + 0xAB, ref) || !(align = ResolveRef(ref)) || !Read(align + 8, geometry) ||
        !Read(geometry + 0x24, local))
        return false;
    reinterpret_cast<Root>(image + H2ExeProfile::Rva(kRootRva))(reinterpret_cast<void*>(item), &root.basis,
                                                                &root.position);
    if (!NativeWeaponMath::MuzzlePoint(root, local, muzzle)) {
        ++rejected;
        return false;
    }
    MuzzleScale scale;
    scale.native = scale.pivot = muzzle;
    const float modelFactor = NativeWeaponScale::AppliedFactor(item);
    CameraPose mounted;
    float gripScale = 1.f;
    if (!optic && scaleMuzzleInstalled && NativeWeaponScale::RenderedGrip(item, mounted, gripScale)) {
        const auto corrected =
            Add(mounted.position, NativeWeaponMath::Transform(mounted.basis, Scale(local, gripScale)));
        if (Finite(corrected)) {
            scale.translated = corrected;
            scale.hasTranslation = true;
            muzzle = corrected;
        }
    }
    if (!scale.hasTranslation && scaleMuzzleInstalled && std::fabs(modelFactor - 1.f) > .0001f) {
        Vec3 marker, pivot, scaled;
        if (NativeWeaponScale::Marker(item, marker) && NativeWeaponMath::MuzzlePoint(root, marker, pivot) &&
            H2WeaponScaleMath::ScalePoint(pivot, muzzle, modelFactor, scaled)) {
            scale.pivot = pivot;
            scale.factor = modelFactor;
            muzzle = scaled;
        }
    }
    if (optic) {
        direction = Subtract(target, muzzle);
        const float length = std::sqrt(Dot(direction, direction));
        if (!std::isfinite(length) || length < 1)
            return false;
        direction = Scale(direction, 1.f / length);
    } else if (!NativeWeaponMath::ControllerAim(
                   rig.arm[side].wrist, muzzle, settings.aimRangeMetres * settings.unitsPerMetre,
                   settings.maximumMuzzleDistanceMetres * settings.unitsPerMetre *
                       std::max({1.f, scale.factor, gripScale}),
                   target, &direction)) {
        ++rejected;
        return false;
    }
    if (scaleOutput)
        *scaleOutput = scale;
    result.muzzle = muzzle;
    result.direction = direction;
    result.tick = GetTickCount();
    result.player = player;
    result.weapon = item;
    result.active = true;
    return true;
}
bool Point(std::uintptr_t player, std::uintptr_t item, unsigned side, Vec3& target,
           MuzzleScale* scaleOutput = nullptr) {
    NativeWeapon::AimTarget result;
    if (!BuildPoint(player, item, side, target, result, scaleOutput))
        return false;
    AcquireSRWLockExclusive(&lock);
    aim.hand[side] = result;
    ReleaseSRWLockExclusive(&lock);
    return true;
}
bool LeftIntent() {
    Hands::TrackingFrame frame;
    const auto now = GetTickCount();
    return NativeHands::ReadTracking(frame) && Hands::Fresh(frame.head, now) && frame.hands[0].inputValid &&
           Hands::Fresh(frame.hands[0].pose, now) && frame.hands[0].trigger > .55f;
}
bool RightIntent() {
    Hands::TrackingFrame frame;
    const auto now = GetTickCount();
    return NativeHands::ReadTracking(frame) && Hands::Fresh(frame.head, now) && frame.hands[1].inputValid &&
           Hands::Fresh(frame.hands[1].pose, now) && frame.hands[1].trigger > .55f;
}
bool DirectRightForPair(std::uintptr_t player, std::uintptr_t item) {
    if (!enabled || NativeCamera::InputContext() != VRIPC::kInputGame)
        return false;
    const auto reader = [](auto at, auto& value) { return Read(at, value); };
    H2HandLayout::Hand left, right;
    return H2HandLayout::ReadHand(image, player, 0, reader, left) && left.active &&
           H2HandLayout::ReadHand(image, player, 1, reader, right) && right.active &&
           left.reference != right.reference && ResolveRef(right.reference) == item &&
           NativeGrip::IsFirearmOwned(player, 0);
}
void __fastcall StartHook(void* self, void*) {
    const auto player = NativeCamera::Snapshot().player;
    const auto item = reinterpret_cast<std::uintptr_t>(self);
    // H2's mouse fire can start both held pistols. The independently tracked
    // left firearm now belongs to LT, including after a physical transfer.
    const auto side = ReloadSide(player, item);
    if (side >= 0 && PhysicalBlocksShot(item))
        return;
    if (!enabled) {
        originalStart(self);
        return;
    }
    const bool independent = side >= 0 && OtherHandReload(player, item, static_cast<unsigned>(side));
    if (side == 0 &&
        !NativeWeaponMath::LeftFireAllowed(leftArmed, LeftIntent(), ReloadBusy(player) && !independent))
        return;
    if (side == 0 &&
        (NativeCamera::InputContext() == VRIPC::kInputGame || NativeOptic::RifleHand(player) == 0))
        return;
    if (side == 1 && RightIntent() && (independent || DirectRightForPair(player, item))) {
        // The native mouse request can arrive before the per-hand update, or
        // when that update cannot aim yet. The first path to start this press
        // owns it, so the native request still works without doubling a burst.
        if (rightReloadRunning == item || rightNativeStart == item)
            return;
        rightNativeStart = item;
    }
    if (side == 0)
        CaptureLeftScopedStart(player, item);
    originalStart(self);
}
void __fastcall StopHook(void* self, void*) {
    const auto item = reinterpret_cast<std::uintptr_t>(self), player = NativeCamera::Snapshot().player;
    const bool left = item == leftRunning;
    const auto side = ReloadSide(player, item);
    const bool independent = side >= 0 && OtherHandReload(player, item, static_cast<unsigned>(side));
    // An empty magazine may complete its native Stop while the trigger stays
    // held. Do not keep native firing/pending flags alive after the last shot.
    if ((independent || (side == 1 && item == rightReloadRunning)) && MagazineHasAmmo(item) &&
        (side ? RightIntent() : LeftIntent()))
        return;
    if (left && MagazineHasAmmo(item) && LeftIntent() && !ReloadBusy(player))
        return;
    if (left) {
        leftRunning = 0;
        leftRunningReference = 0;
        leftArmed = false;
    }
    if (item == rightReloadRunning) {
        rightReloadRunning = 0;
        rightReloadReference = 0;
        rightReloadArmed = false;
    }
    originalStop(self);
}
void __fastcall TargetHook(void* self, void*, const Vec3* nativeTarget) {
    std::uintptr_t player = 0;
    const auto item = reinterpret_cast<std::uintptr_t>(self);
    const int side = Managed(item, player);
    Vec3 target;
    if (side >= 0 && Point(player, item, static_cast<unsigned>(side), target)) {
        originalTarget(self, &target);
        ++targets;
    } else {
        originalTarget(self, nativeTarget);
        ++passthrough;
    }
}
void __fastcall BulletHook(void* self, void*, const Vec3* target, float precision, unsigned type) {
    originalBullet(self, target, precision, type);
    if (!shotContext.active || !std::isfinite(precision))
        return;
    CameraPose root;
    if (!NativeBody::WorldRoot(
            reinterpret_cast<std::uintptr_t>(self), [](auto at, auto& v) { return Read(at, v); }, root))
        return;
    auto shot = shotContext.shot;
    shot.projectile = reinterpret_cast<std::uintptr_t>(self);
    shot.projectiles = 1;
    shot.nativeMuzzle = root.position;
    shot.nativeDirection = Scale(root.basis.right, -1.f);
    shot.nativePrecision = precision;
    if (!Read(reinterpret_cast<std::uintptr_t>(target), shot.nativeTarget) || !Finite(shot.nativeTarget))
        return;
    const Vec3 delta = Subtract(shot.nativeMuzzle, shot.expectedMuzzle);
    shot.muzzleErrorUnits = std::sqrt(Dot(delta, delta));
    const float length = std::sqrt(Dot(shot.nativeDirection, shot.nativeDirection));
    if (!std::isfinite(length) || length < .9f || length > 1.1f)
        return;
    shot.directionErrorDegrees =
        std::acos(
            std::clamp(Dot(Scale(shot.nativeDirection, 1.f / length), shot.expectedDirection), -1.f, 1.f)) *
        57.2957795f;
    const Vec3 expectedTarget = Add(
        shot.expectedMuzzle, Scale(shot.expectedDirection, settings.aimRangeMetres * settings.unitsPerMetre));
    const Vec3 targetDelta = Subtract(shot.nativeTarget, expectedTarget);
    shot.targetErrorUnits = std::sqrt(Dot(targetDelta, targetDelta));
    shot.nativeCaptured = true;
    shot.tick = GetTickCount();
    ++tracedProjectiles;
    AcquireSRWLockExclusive(&lock);
    latestShot = shot;
    ReleaseSRWLockExclusive(&lock);
}
void __fastcall FireHook(void* self, void*) {
    std::uintptr_t player = 0;
    const auto item = reinterpret_cast<std::uintptr_t>(self);
    const int side = Managed(item, player);
    Vec3 target;
    if (PhysicalBlocksShot(item) && ReloadSide(NativeCamera::Snapshot().player, item) >= 0)
        return;
    const auto previous = shotContext;
    shotContext = {};
    MuzzleScale scale;
    if (side >= 0 && Point(player, item, static_cast<unsigned>(side), target, &scale)) {
        originalTarget(self, &target);
        ++shots;
        AcquireSRWLockShared(&lock);
        const auto expected = aim.hand[side];
        ReleaseSRWLockShared(&lock);
        shotContext.active = expected.active;
        auto& shot = shotContext.shot;
        shot.player = player;
        shot.weapon = item;
        shot.hand = side;
        shot.serial = shots.load();
        shot.expectedMuzzle = expected.muzzle;
        shot.expectedDirection = expected.direction;
        shotContext.scale = scale;
    }
    originalFire(self); // Native cadence, recoil, projectile creation and ammo remain authoritative.
    if (logger && side >= 0 && shotContext.active) {
        char line[180]{};
        const auto& muzzle = shotContext.shot.expectedMuzzle;
        std::snprintf(line, sizeof line, "H2 fire serial=%u hand=%s muzzle=(%.1f,%.1f,%.1f)",
                      unsigned(shotContext.shot.serial), side ? "right" : "left", muzzle.x, muzzle.y,
                      muzzle.z);
        logger(line);
    }
    shotContext = previous;
}
__attribute__((naked)) void ScaledMuzzleHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"
        "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tsubl $12,%esp\n\tpushl %eax\n\t"
        "call _H2ApplyScaledMuzzle\n\taddl $16,%esp\n\tfxrstor (%esp)\n\tmovl 512(%esp),%esp\n\t"
        "popal\n\tpopfl\n\tjmp *_H2ScaledMuzzleTrampoline\n\t");
}
} // namespace
#ifdef H2_WEAPON_MUZZLE_FIXTURE
extern "C" void* H2MuzzleFixtureHook() {
    return reinterpret_cast<void*>(&ScaledMuzzleHook);
}
extern "C" void H2MuzzleFixtureSet(bool active, std::uintptr_t item, const Vec3* native, const Vec3* pivot,
                                   float factor) {
    shotContext = {};
    shotContext.active = active;
    shotContext.shot.weapon = item;
    if (native)
        shotContext.scale.native = *native;
    if (pivot)
        shotContext.scale.pivot = *pivot;
    shotContext.scale.factor = factor;
}
extern "C" std::uint64_t H2MuzzleFixtureApplied() {
    return scaleMuzzleApplied.load();
}
#endif
#ifdef H2_WEAPON_AIM_FIXTURE
extern "C" void H2AimFixtureSet(std::uintptr_t base) {
    image = base;
    settings = {};
    enabled = true;
    installed = true;
    aim = {};
    originalTarget = reinterpret_cast<Target>(image + H2ExeProfile::Rva(kTargetRva));
    originalStart = reinterpret_cast<Fire>(image + H2ExeProfile::Rva(0x771B0));
    originalStop = reinterpret_cast<Fire>(image + H2ExeProfile::Rva(0x77280));
    leftRunning = leftArmingPlayer = leftArmingItem = rightReloadRunning = rightArmingPlayer =
        rightArmingItem = rightNativeStart = 0;
    leftRunningReference = rightReloadReference = 0;
    leftArmed = rightReloadArmed = false;
}
extern "C" void H2AimFixtureCachedLeft(const NativeWeapon::AimTarget* value) {
    AcquireSRWLockExclusive(&lock);
    aim.hand[0] = *value;
    ReleaseSRWLockExclusive(&lock);
}
#endif
extern "C" void __cdecl H2ApplyScaledMuzzle(const std::uint32_t* saved) {
#ifdef H2_WEAPON_MUZZLE_FIXTURE
    __asm__ __volatile__("fninit\n\tpxor %%xmm0,%%xmm0" ::: "xmm0");
#endif
    if (!saved || !shotContext.active ||
        (!shotContext.scale.hasTranslation && std::fabs(shotContext.scale.factor - 1.f) < .0001f) ||
        static_cast<std::uintptr_t>(saved[1]) != shotContext.shot.weapon)
        return;
    const auto stack = reinterpret_cast<std::uintptr_t>(saved) + 36;
    Vec3 native, scaled;
    if (!Read(stack + 0x14, native) || !Finite(native) ||
        Dot(Subtract(native, shotContext.scale.native), Subtract(native, shotContext.scale.native)) > 1.f) {
        ++scaleMuzzleRejected;
        return;
    }
    if (shotContext.scale.hasTranslation)
        scaled = shotContext.scale.translated;
    else if (!H2WeaponScaleMath::ScalePoint(shotContext.scale.pivot, native, shotContext.scale.factor,
                                            scaled)) {
        ++scaleMuzzleRejected;
        return;
    }
    std::memcpy(reinterpret_cast<void*>(stack + 0x14), &scaled, sizeof scaled);
    ++scaleMuzzleApplied;
}
namespace NativeWeapon {
bool Install(Settings value, Log log) {
    if (installed)
        return true;
    logger = log;
    if (!NativePairEquip::Install(log) && log)
        log("H2 Silverballer pair safety preflight unavailable for this executable.");
    settings = value;
    enabled = settings.enabled;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!std::isfinite(settings.unitsPerMetre) || settings.unitsPerMetre <= 0 ||
        !std::isfinite(settings.aimRangeMetres) || settings.aimRangeMetres < 1 ||
        settings.aimRangeMetres > 1000 || !std::isfinite(settings.maximumMuzzleDistanceMetres) ||
        settings.maximumMuzzleDistanceMetres <= 0 || settings.maximumMuzzleDistanceMetres > 2)
        return false;
    const unsigned char target[] = {0x8B, 0x44, 0x24, 4, 0x8B, 0x10, 0x89, 0x91, 0x86, 0, 0,
                                    0,    0x8B, 0x50, 4, 0x89, 0x91, 0x8A, 0,    0,    0};
    const unsigned char fire[] = {0x81, 0xEC, 0x10, 1,    0,    0,    0x53, 0x55, 0x56, 0x8B,
                                  0xF1, 0x8B, 6,    0x57, 0xFF, 0x90, 0,    3,    0,    0};
    const unsigned char root[] = {0x8B, 0x44, 0x24, 8, 0x83, 0xEC, 0x38, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x44};
    const unsigned char resolve[] = {0x8B, 0x49, 4, 0xE9, 0x38, 0x41, 0, 0};
    if (!Matching(kTargetRva, target, sizeof target) || !Matching(kFireRva, fire, sizeof fire) ||
        !Matching(kRootRva, root, sizeof root) || !Matching(kResolveRva, resolve, sizeof resolve)) {
        if (log)
            log("H2 weapon signatures differ; controller aiming refused.");
        return false;
    }
    const unsigned char nativeSlide[] = {0x89, 0x86, 0xdb, 0,    0,    0, 0x8b, 0x16,
                                         0x8b, 0xce, 0xff, 0x92, 0x2c, 3, 0,    0};
    const unsigned char nativeClip[] = {0x89, 0x86, 0xdf, 0, 0, 0};
    nativePartRefsVerified = Matching(0x76545, nativeSlide, sizeof nativeSlide) &&
                             Matching(0x7658a, nativeClip, sizeof nativeClip);
    if (log)
        log(nativePartRefsVerified
                ? "H2 native weapon attachment references verified."
                : "H2 native weapon attachment references unavailable; using owned named parts.");
    const unsigned char bullet[] = {0x83, 0xEC, 0x74, 0x53, 0x56, 0x8B, 0xF1, 0x8B,
                                    6,    0x8D, 0x4C, 0x24, 0x1C, 0x51, 0x8B, 0xCE};
    if (!Matching(0x87CB0, bullet, sizeof bullet))
        return false;
    const unsigned char start[] = {0x56, 0x8B, 0xF1, 0x8B, 6, 0x57, 0xFF, 0x90, 0, 3, 0, 0};
    const unsigned char stop[] = {0x56, 0x8B, 0xF1, 0x8B, 6, 0x6A, 0x10, 0xFF, 0x90, 0xFC, 0, 0, 0};
    if (!Matching(0x771B0, start, sizeof start) || !Matching(0x77280, stop, sizeof stop))
        return false;
    const unsigned char reload[] = {0x55, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x10,
                                    0x85, 0xFF, 0x8B, 0xF1, 0x75, 0x21};
    const unsigned char magazine[] = {0x8B, 0x81, 0x96, 0, 0, 0, 0xC3};
    const unsigned char capacity[] = {0x56, 0x8B, 0xF1, 0x8B, 0x06, 0xFF, 0x90, 0x2C, 0x03, 0, 0};
    const unsigned char reserve[] = {0x83, 0xEC, 0x14, 0x8B, 0x01, 0x56, 0x57, 0x8D, 0x54, 0x24, 0x08};
    const unsigned char busy[] = {0x83, 0xEC, 0x0C, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x18, 0x83, 0xFF, 0xFF};
    if (!Matching(0x11D6D0, reload, sizeof reload) || !Matching(0x76F10, magazine, sizeof magazine) ||
        !Matching(0x76F20, capacity, sizeof capacity) || !Matching(0x11DB40, reserve, sizeof reserve) ||
        !Matching(0x709E0, busy, sizeof busy)) {
        if (log)
            log("H2 reload signatures differ; native weapon hooks refused.");
        return false;
    }
    void* addresses[] = {reinterpret_cast<void*>(image + H2ExeProfile::Rva(kTargetRva)),
                         reinterpret_cast<void*>(image + H2ExeProfile::Rva(kFireRva)),
                         reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x87CB0)),
                         reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x771B0)),
                         reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x77280)),
                         reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x11D6D0))};
    void* hooks[] = {reinterpret_cast<void*>(&TargetHook), reinterpret_cast<void*>(&FireHook),
                     reinterpret_cast<void*>(&BulletHook), reinterpret_cast<void*>(&StartHook),
                     reinterpret_cast<void*>(&StopHook),   reinterpret_cast<void*>(&ReloadHook)};
    void** saved[] = {reinterpret_cast<void**>(&originalTarget), reinterpret_cast<void**>(&originalFire),
                      reinterpret_cast<void**>(&originalBullet), reinterpret_cast<void**>(&originalStart),
                      reinterpret_cast<void**>(&originalStop),   reinterpret_cast<void**>(&originalReload)};
    unsigned count = 0;
    bool okay = true;
    for (; count < 6; ++count)
        if (MH_CreateHook(addresses[count], hooks[count], saved[count]) != MH_OK) {
            okay = false;
            break;
        }
    if (okay)
        for (unsigned n = 0; n < 6; ++n)
            if (MH_QueueEnableHook(addresses[n]) != MH_OK) {
                okay = false;
                break;
            }
    if (okay)
        okay = MH_ApplyQueued() == MH_OK;
    if (!okay) {
        for (unsigned n = 0; n < count; ++n) {
            MH_DisableHook(addresses[n]);
            MH_RemoveHook(addresses[n]);
        }
        return false;
    }
    installed = true;
    const unsigned char muzzleSite[] = {0x8b, 0x07, 0x8d, 0x4c, 0x24, 0x14, 0x51, 0x8d, 0x54, 0x24, 0x78};
    if (H2WeaponScalePolicy::CustomAdjustments && Matching(0x773D9, muzzleSite, sizeof muzzleSite)) {
        auto* targetMuzzle = reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x773D9));
        if (MH_CreateHook(targetMuzzle, reinterpret_cast<void*>(&ScaledMuzzleHook),
                          &H2ScaledMuzzleTrampoline) == MH_OK) {
            scaleMuzzleInstalled = MH_EnableHook(targetMuzzle) == MH_OK;
            if (!scaleMuzzleInstalled)
                MH_RemoveHook(targetMuzzle);
        }
    }
    if (log && H2WeaponScalePolicy::CustomAdjustments)
        log(scaleMuzzleInstalled
                ? "H2 scaled-weapon projectile muzzle hook installed."
                : "H2 scaled-weapon projectile hook unavailable; native projectile origin retained.");
    const unsigned char factory[] = {0x6A, 0xFF, 0x68, 0x38, 0x44, 0x63, 0, 0x64, 0xA1, 0, 0, 0, 0, 0x50};
    const unsigned char baseFactory[] = {0x64, 0xA1, 0, 0, 0, 0, 0x6A, 0xFF, 0x68, 0xC5, 0xE4, 0x62, 0, 0x50};
    const unsigned char rightFactoryCase[] = {0x6A, 0x2C, 0xE8, 0x2D, 0xEC, 0x05, 0,
                                              0x83, 0xC4, 4,    0x89, 0x44, 0x24, 0x14};
    const unsigned char selectReloadClip[] = {0x56, 0x8B, 0xF1, 0x8B, 0x4C, 0x24, 8, 0x8B,
                                              0x01, 0xFF, 0x90, 0x10, 3,    0,    0};
    std::uintptr_t slot = 0, leftCase = 0, rightCase = 0;
    if (Matching(0x117480, factory, sizeof factory) && Matching(0x80A70, baseFactory, sizeof baseFactory) &&
        Matching(0x80DDC, rightFactoryCase, sizeof rightFactoryCase) &&
        Matching(0x85950, selectReloadClip, sizeof selectReloadClip) &&
        Read(image + H2ExeProfile::Rva(0x258B60) + 0x3C4, slot) &&
        slot == image + H2ExeProfile::Rva(0x117480) &&
        Read(image + H2ExeProfile::Rva(0x80F8C) + 11 * 4, leftCase) &&
        leftCase == image + H2ExeProfile::Rva(0x80E40) &&
        Read(image + H2ExeProfile::Rva(0x80F8C) + 12 * 4, rightCase) &&
        rightCase == image + H2ExeProfile::Rva(0x80DDC)) {
        auto* targetFactory = reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x117480));
        if (MH_CreateHook(targetFactory, reinterpret_cast<void*>(&ReloadFactoryHook),
                          reinterpret_cast<void**>(&originalReloadFactory)) == MH_OK) {
            if (MH_EnableHook(targetFactory) == MH_OK)
                reloadFactoryInstalled = true;
            else
                MH_RemoveHook(targetFactory);
        }
    }
    if (log)
        log(reloadFactoryInstalled
                ? "H2 native controller aiming and separate left/right reload installed."
                : "H2 native controller aiming installed; separate dual-gun reload unavailable.");
    return true;
}
bool HasNativeReserve(std::uintptr_t player, std::uintptr_t item) {
    const int reserve = reinterpret_cast<NativeReserve>(image + H2ExeProfile::Rva(0x11DB40))(
        reinterpret_cast<void*>(player), reinterpret_cast<void*>(item));
    if (reserve > 0)
        return true;
    std::uintptr_t engine = 0, db = 0;
    unsigned char infinite = 0;
    const bool cheat = Read(image + H2ExeProfile::Rva(0x2A8C64), engine) && Read(engine + 0x98, db) &&
                       Read(db + 0xB98, infinite) && infinite != 0;
    return NativeWeaponMath::CanRequestReload(reserve, cheat);
}
bool DispatchReload(std::uintptr_t player, std::uintptr_t item, unsigned side, bool distinct) {
    if (!originalReload || ReloadBusy(player) || !HasNativeReserve(player, item))
        return false;
    if (distinct) {
        std::uintptr_t clip = 0, table = 0;
        if (!reloadFactoryInstalled || !Read(player + (side ? 0x24D : 0x249), clip) || !clip ||
            !Read(clip, table) || !table)
            return false;
    }
    std::uint32_t flags = 0;
    if (!Read(player + 0x1178, flags))
        return false;
    const auto bit = NativeWeaponMath::ReloadBit(side);
    const bool introduced = (flags & bit) == 0;
    SIZE_T wrote = 0;
    if (introduced) {
        const auto updated = flags | bit;
        if (!WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(player + 0x1178), &updated,
                                sizeof updated, &wrote) ||
            wrote != sizeof updated)
            return false;
    }
    if (!side && leftRunning == item) {
        originalStop(reinterpret_cast<void*>(item));
        leftRunning = 0;
        leftRunningReference = 0;
        leftArmed = false;
    }
    const auto prior = reloadDispatch;
    if (distinct)
        reloadDispatch = {player, item};
    originalReload(reinterpret_cast<void*>(player), reinterpret_cast<void*>(item));
    reloadDispatch = prior;
    std::uint32_t after = 0;
    if (!Read(player + 0x1178, after))
        return false;
    if (introduced && (after & bit)) {
        // Processor refused the action. Withdraw only our own request; do not
        // leave an unbound bit which could reload a later equipped weapon.
        const auto updated = after & ~bit;
        wrote = 0;
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(player + 0x1178), &updated,
                           sizeof updated, &wrote);
    }
    return (after & bit) == 0;
}
bool NativeInfiniteAmmo() {
    std::uintptr_t engine = 0, db = 0;
    unsigned char infinite = 0;
    return Read(image + H2ExeProfile::Rva(0x2A8C64), engine) && Read(engine + 0x98, db) &&
           Read(db + 0xB98, infinite) && infinite != 0;
}
bool ProfileUnlimitedAmmo(std::uintptr_t player, std::uintptr_t item, int reserve) {
    if (reserve != 999)
        return false;
    std::uintptr_t table = 0, find = 0;
    if (!Read(player, table) || table != image + H2ExeProfile::Rva(0x258B60) || !Read(table + 0x524, find) ||
        find != image + H2ExeProfile::Rva(0x81810))
        return false;
    // Non-consuming weapon profiles also report the native 999 sentinel.
    // A real ammo box with 999 rounds should still be debited normally.
    using FindAmmo = std::uintptr_t(__thiscall*)(void*, void*);
    return !reinterpret_cast<FindAmmo>(find)(reinterpret_cast<void*>(player), reinterpret_cast<void*>(item));
}
bool ReadPhysicalAmmo(std::uintptr_t player, std::uintptr_t item, Physical::Ammo& ammo,
                      bool allowNativeOverfill = false) {
    std::uintptr_t table = 0, capacity = 0;
    unsigned char ready = 0;
    if (!Read(item, table) || !Read(table + 0x340, capacity) ||
        capacity != image + H2ExeProfile::Rva(0x76F20) || !Read(item + 0x96, ammo.loaded) ||
        !Read(item + 0xEE, ready) || ready > 1 || !ReserveRounds(player, item, ammo.reserve))
        return false;
    ammo.capacity = reinterpret_cast<Count>(capacity)(reinterpret_cast<void*>(item));
    ammo.chamber = ready && ammo.loaded > 0;
    ammo.infinite = NativeInfiniteAmmo() || ProfileUnlimitedAmmo(player, item, ammo.reserve);
    return ammo.capacity > 0 && ammo.capacity <= 2048 && ammo.loaded >= 0 &&
           ammo.loaded <= (allowNativeOverfill ? 2048 : ammo.capacity + 1);
}
bool ReplaceReserve(std::uintptr_t player, std::uintptr_t item, int before, int after,
                    bool createLooseReserve = false) {
    if (before == after)
        return true;
    std::uintptr_t actorTable = 0, setter = 0;
    int current = 0;
    constexpr unsigned char code[] = {0x50, 0x64, 0x89, 0x25, 0, 0, 0, 0, 0x81, 0xec, 0x80, 0, 0, 0, 0x53};
    if (after < 0 || after > Physical::MaxReserve || !ReserveRounds(player, item, current) ||
        current != before || !Read(player, actorTable) || !Read(actorTable + 0x52C, setter) ||
        !CodeBytes(setter, 13, code))
        return false;
    const auto set = reinterpret_cast<SetReserve>(setter);
    auto* actor = reinterpret_cast<void*>(player);
    auto* firearm = reinterpret_cast<void*>(item);
    if (createLooseReserve && before == 0 && after > 0) {
        std::uintptr_t gunTable = 0, getType = 0, find = 0;
        using GetType = std::uintptr_t(__thiscall*)(void*);
        using GetAmmoType = std::uintptr_t(__thiscall*)(void*, unsigned);
        using FindAmmo = std::uintptr_t(__thiscall*)(void*, void*);
        if (Read(actorTable + 0x524, find) && find == image + H2ExeProfile::Rva(0x81810) &&
            !reinterpret_cast<FindAmmo>(find)(actor, firearm) && Read(item, gunTable) &&
            Read(gunTable + 0x32C, getType) && getType >= image + H2ExeProfile::CodeBeginRva() &&
            getType < image + H2ExeProfile::CodeEndRva()) {
            const auto weaponTemplate = reinterpret_cast<GetType>(getType)(firearm);
            std::uintptr_t templateTable = 0, getAmmo = 0;
            constexpr unsigned char ammoTypeEntry[] = {0x8b, 0x89, 0xbc, 0, 0, 0, 0x8b, 0x54, 0x24, 0x04};
            if (!Read(weaponTemplate, templateTable) || !Read(templateTable + 0x320, getAmmo) ||
                !CodeBytes(getAmmo, 0, ammoTypeEntry))
                return false;
            const auto ammoTemplate =
                reinterpret_cast<GetAmmoType>(getAmmo)(reinterpret_cast<void*>(weaponTemplate), 0);
            return NativeWorldItems::CreateLooseRoundReserve(player, ammoTemplate, after) &&
                   ReserveRounds(player, item, current) && current == after;
        }
    }
    set(actor, firearm, after);
    if (ReserveRounds(player, item, current) && current == after)
        return true;
    set(actor, firearm, before);
    return false;
}
bool CommitPhysical(std::uintptr_t player, std::uintptr_t item, unsigned hand, const Physical::Ammo& before,
                    const Physical::Ammo& after, bool createLooseReserve = false) {
    std::uintptr_t gunTable = 0, loadedSetter = 0, chamberSetter = 0;
    int current = 0;
    constexpr unsigned char loadedCode[] = {0x8b, 0x44, 0x24, 4, 0x89, 0x81, 0x96, 0, 0, 0, 0xc2, 4, 0};
    // Stock SetBulletInChamber calls GetProjectilesInMagazine before
    // updating readiness. Both original profiles use the same body.
    constexpr unsigned char chamberCode[] = {0x56, 0x8b, 0xf1, 0x8b, 0x06, 0xff, 0x90, 0x38, 0x03, 0,
                                             0,    0x85, 0xc0, 0x74, 0x0a, 0x8a, 0x4c, 0x24, 0x08, 0x88,
                                             0x8e, 0xee, 0,    0,    0,    0x5e, 0xc2, 4,    0};
    unsigned char readyBefore = 0;
    if (after.reserve < 0 || after.reserve > Physical::MaxReserve || after.loaded < 0 ||
        after.loaded > 2048 || (after.chamber && !after.loaded) ||
        ReloadSide(player, item) != static_cast<int>(hand) || !Read(item + 0x96, current) ||
        current != before.loaded || !Read(item + 0xEE, readyBefore) || readyBefore > 1 ||
        (readyBefore && current > 0) != before.chamber || !Read(item, gunTable) ||
        !Read(gunTable + 0x33C, loadedSetter) || !CodeBytes(loadedSetter, 0, loadedCode) ||
        !Read(gunTable + 0x334, chamberSetter) || chamberSetter != image + H2ExeProfile::Rva(0x76f80) ||
        !CodeBytes(chamberSetter, 0, chamberCode))
        return false;
    if (!ReplaceReserve(player, item, before.reserve, after.reserve, createLooseReserve))
        return false;
    const auto setLoaded = reinterpret_cast<SetLoaded>(loadedSetter);
    auto* firearm = reinterpret_cast<void*>(item);
    setLoaded(firearm, after.loaded);
    // SetBulletInChamber deliberately does nothing for an empty magazine.
    // Clearing its readiness in that case is required by physical ejection.
    const auto ready = static_cast<unsigned char>(after.chamber);
    using SetChamber = void(__thiscall*)(void*, unsigned);
    const auto setChamber = reinterpret_cast<SetChamber>(chamberSetter);
    if (after.loaded)
        setChamber(firearm, ready);
    else
        Write(item + 0xEE, ready);
    unsigned char confirmedReady = 0;
    int confirmedLoaded = 0;
    if (Read(item + 0x96, confirmedLoaded) && confirmedLoaded == after.loaded &&
        Read(item + 0xEE, confirmedReady) && confirmedReady == ready)
        return true;
    setLoaded(firearm, before.loaded);
    if (before.loaded)
        setChamber(firearm, readyBefore);
    else
        Write(item + 0xEE, readyBefore);
    ReplaceReserve(player, item, after.reserve, before.reserve);
    return false;
}
CameraPose ChildPose(const CameraPose& root, const CameraPose& local, float scale = 1.f) {
    const auto axis = [&](Vec3 v) { return NativeWeaponMath::Transform(root.basis, v); };
    return {{axis(local.basis.forward), axis(local.basis.up), axis(local.basis.right)},
            Add(root.position, axis(Scale(local.position, scale)))};
}
CameraPose RelativePose(const CameraPose& root, const CameraPose& world) {
    const auto axis = [&](Vec3 v) {
        return Vec3{Dot(v, root.basis.right), Dot(v, root.basis.up), Dot(v, root.basis.forward)};
    };
    return {{axis(world.basis.forward), axis(world.basis.up), axis(world.basis.right)},
            axis(Subtract(world.position, root.position))};
}
bool PartName(const char* name, std::initializer_list<const char*> aliases) {
    for (const auto alias : aliases)
        if (lstrcmpiA(name, alias) == 0)
            return true;
    return false;
}
bool ReadPartStamp(std::uintptr_t item, PartStamp& stamp) {
    return Read(item + 8, stamp.root) && Read(item + 0x50, stamp.firstChild) &&
           (!nativePartRefsVerified || Read(item + 0xdb, stamp.native));
}
bool ReadParts(PhysicalGun& gun, std::uintptr_t type) {
    const auto reader = [](auto at, auto& value) { return Read(at, value); };
    std::array<std::uintptr_t, 65> bases{};
    unsigned count = 0;
    if (!H2WeaponScaleOwner::Enumerate(image, gun.item, reader, bases, count))
        return false;
    // A reference can survive a tree replacement. Only trust a resolved
    // entity if its geometry belongs to this weapon's current tree.
    const auto ownedPart = [&](std::uint32_t reference, const char* expected) {
        const auto entity = ResolveRef(reference);
        std::uintptr_t geometry = 0, name = 0, owner = 0;
        std::uint32_t primitive = 0;
        char text[32]{};
        CameraPose local;
        if (!entity || !Read(entity + 8, geometry) || !geometry ||
            std::find(bases.begin() + 1, bases.begin() + count, geometry) == bases.begin() + count ||
            !Read(geometry + 0x54, owner) || owner != entity || !Read(geometry + 0x68, primitive) ||
            !primitive || !H2WeaponScaleOwner::Local(geometry, bases[0], reader, local) ||
            !Read(entity + 4, name) || !Read(name, text) || !std::memchr(text, 0, sizeof text) ||
            !PartName(text, {expected}))
            return std::uintptr_t(0);
        return entity;
    };
    const auto nativeClip = gun.feed == Feed::Magazine ? ownedPart(gun.parts.native.clip, "Clip") : 0;
    const auto nativeSlide = ownedPart(gun.parts.native.slide, "Slide");
    unsigned actionRank = 0;
    for (unsigned i = 1; i < count; ++i) {
        std::uintptr_t entity = 0, nameAddress = 0;
        std::uint32_t primitive = 0;
        char text[32]{};
        if (!Read(bases[i] + 0x54, entity) || !Read(entity + 4, nameAddress) || !Read(nameAddress, text) ||
            !std::memchr(text, 0, sizeof text))
            continue;
        if (gun.breakAction && !gun.revolver && PartName(text, {"Release"}) &&
            H2WeaponScaleOwner::Local(bases[i], bases[0], reader, gun.hinge.local))
            gun.hinge.entity = entity;
        if (PartName(text, {"PosBox_CartridgeEject"}) &&
            H2WeaponScaleOwner::Local(bases[i], bases[0], reader, gun.ejection.local))
            gun.ejection.entity = entity;
        if ((gun.feed == Feed::Crossbow ? PartName(text, {"Bolt"})
                                        : PartName(text, {"Clip", "Magazine", "Mag", "AmmoClip"})) &&
            Read(bases[i] + 0x68, primitive) && primitive) {
            if (nativeClip && entity != nativeClip) {
                if (gun.barrett)
                    gun.alternateMagazine = entity;
                continue;
            }
            if (!gun.magazine.entity &&
                H2WeaponScaleOwner::Local(bases[i], bases[0], reader, gun.magazine.local)) {
                gun.magazine.entity = entity;
                gun.magazine.geometry = bases[i];
                if (gun.feed == Feed::Magazine && !gun.breakAction) {
                    std::uintptr_t engine = 0, render = 0, resources = 0;
                    Vec3 bounds[2]{};
                    if (primitive >= 0x3c && Read(image + H2ExeProfile::Rva(0x2A8C64), engine) &&
                        Read(engine + 0x18a0, render) && Read(render + 0x20, resources) &&
                        H2WeaponScaleOwner::MeshBounds(resources, primitive, reader, bounds)) {
                        const auto span = Subtract(bounds[0], bounds[1]);
                        const auto centre = Scale(Add(bounds[0], bounds[1]), .5f);
                        const float units = settings.unitsPerMetre;
                        if (span.x >= 0.f && span.y >= 0.f && span.z >= 0.f &&
                            Dot(span, span) > .0004f * units * units &&
                            Dot(span, span) < .20f * units * units &&
                            Dot(centre, centre) < .027f * units * units)
                            gun.magazineCentre = centre;
                    }
                }
            } else if (gun.barrett)
                gun.alternateMagazine = entity;
            continue;
        }
        const unsigned rank =
            PartName(text, {"ChargingHandle", "LoadingPin", "LoadingPinb", "BoltHandle", "CockingHandle"})
                ? 4u
            : PartName(text, {"Bolt", "Slide"})   ? 3u
            : PartName(text, {"Pump", "ForeEnd"}) ? 2u
                                                  : 0u;
        if ((rank > actionRank || (rank == actionRank && rank && entity == nativeSlide)) &&
            H2WeaponScaleOwner::Local(bases[i], bases[0], reader, gun.action.local)) {
            if (gun.barrett && rank == actionRank)
                gun.alternateAction = gun.action.entity;
            gun.action.entity = entity;
            gun.action.geometry = bases[i];
            actionRank = rank;
        } else if (gun.barrett && rank == actionRank && rank)
            gun.alternateAction = entity;
    }
    const bool pistolSlide = gun.pistol && !gun.breakAction && gun.action.geometry;
    std::uint32_t slideMesh = 0;
    if (pistolSlide)
        Read(gun.action.geometry + 0x68, slideMesh);
    if (!(gun.r93 || gun.feed != Feed::Magazine || pistolSlide) || !type || type == gun.item ||
        !H2WeaponScaleOwner::Enumerate(image, type, reader, bases, count))
        return true;
    for (unsigned i = 1; i < count; ++i) {
        std::uintptr_t entity = 0, nameAddress = 0;
        std::uint32_t primitive = 0;
        char name[32]{};
        if (!Read(bases[i] + 0x54, entity) || !Read(entity + 4, nameAddress) || !Read(nameAddress, name) ||
            !std::memchr(name, 0, sizeof name))
            continue;
        // The live slide can be held open by the native empty-magazine
        // animation. Obtain its neutral transform from the authored model.
        if (pistolSlide && slideMesh && PartName(name, {"Slide"}) && Read(bases[i] + 0x68, primitive) &&
            primitive == slideMesh) {
            CameraPose neutral;
            if (H2WeaponScaleOwner::Local(bases[i], bases[0], reader, neutral)) {
                gun.action.local = neutral;
                gun.actionNeutralVerified = true;
            }
        }
        if (!gun.ejection.entity && PartName(name, {"PosBox_CartridgeEject"}) &&
            H2WeaponScaleOwner::Local(bases[i], bases[0], reader, gun.ejection.local))
            gun.ejection.entity = entity;
        if (PartName(name, {"Bolt"}) && Read(bases[i] + 0x68, primitive) && primitive) {
            auto* part = gun.r93 ? &gun.action : gun.feed == Feed::Crossbow ? &gun.magazine : nullptr;
            if (part && !part->geometry && H2WeaponScaleOwner::Local(bases[i], bases[0], reader, part->local))
                part->geometry = bases[i];
        }
    }
    return true;
}
// Some pistols (notably the Beretta) have a single rigid grip with no
// detachable Clip. Borrow only a game mesh, never another gun's entity.
void PistolSpare(PhysicalGun& gun) {
    if (!gun.pistol || gun.breakAction || gun.magazine.geometry || gun.feed != Feed::Magazine)
        return;
    std::uintptr_t engine = 0, db = 0;
    std::uint32_t group = 0, model = 0;
    auto reader = [](auto at, auto& value) { return Read(at, value); };
    if (!Read(image + H2ExeProfile::Rva(0x2a8c64), engine) || !Read(engine + 0x98, db) ||
        !H2PairEquipGuard::WeaponsGroupRef(image, db, reader, group) ||
        !H2PairEquipGuard::FindChild(ResolveRef(group), "GunHardballer", reader, model) || !model)
        return;
    PhysicalGun donor;
    donor.item = model;
    ReadParts(donor, 0);
    if (!donor.magazine.geometry)
        return;
    gun.magazine.geometry = donor.magazine.geometry;
    gun.magazine.local = donor.magazine.local;
    gun.magazineCentre = donor.magazineCentre;
    H2FirearmGrip::Model grip;
    if (gun.measured && NativeWeaponScale::GripModel(model, settings.unitsPerMetre, grip)) {
        const CameraPose source{grip.axes, grip.contact}, target{gun.model.axes, gun.model.contact};
        gun.magazine.local = ChildPose(target, RelativePose(source, donor.magazine.local));
    }
}
// Rebind all attachments when the engine replaces a tree or an item is
// re-equipped. Keep physical ammunition, grips and chamber state intact.
void RefreshMagazine(PhysicalGun& gun, std::uintptr_t type = 0) {
    if (!type && gun.typeReference)
        type = ResolveRef(gun.typeReference);
    PhysicalGun current;
    current.item = gun.item;
    current.barrett = gun.barrett;
    current.pistol = gun.pistol;
    current.breakAction = gun.breakAction;
    current.revolver = gun.revolver;
    current.r93 = gun.r93;
    current.feed = gun.feed;
    current.model = gun.model;
    current.measured = gun.measured;
    current.partsBound = ReadPartStamp(gun.item, current.parts) && ReadParts(current, type);
    if (current.partsBound)
        PistolSpare(current);
    // When a pistol is refreshed during its native slide-lock animation,
    // retain the already measured rest pose if the authored part is absent.
    if (gun.pistol && !gun.breakAction && current.action.geometry && !current.actionNeutralVerified &&
        current.action.geometry == gun.action.geometry) {
        current.action.local = gun.action.local;
        current.actionNeutralVerified = gun.actionNeutralVerified;
    }
    gun.actionNeutralVerified = current.actionNeutralVerified;
    gun.parts = current.parts;
    gun.partsBound = current.partsBound;
    gun.magazine = current.magazine;
    gun.action = current.action;
    gun.hinge = current.hinge;
    gun.ejection = current.ejection;
    gun.magazineCentre = current.magazineCentre;
    gun.alternateMagazine = current.alternateMagazine;
    gun.alternateAction = current.alternateAction;
}
PhysicalGun* Gun(std::uintptr_t item, std::uint32_t reference, bool reequipped = false) {
    auto found = std::find_if(physical.guns.begin(), physical.guns.end(), [&](const auto& gun) {
        return gun.item == item && gun.reference == reference;
    });
    std::uint32_t typeReference = 0;
    if (!Read(item + 0x60, typeReference) || !typeReference)
        return nullptr;
    if (found != physical.guns.end() && found->typeReference == typeReference) {
        PartStamp stamp;
        if (reequipped || !found->partsBound || !ReadPartStamp(item, stamp) || !(stamp == found->parts))
            RefreshMagazine(*found);
        return &*found;
    }

    // Resolve a real template before caching the model. During a native scene
    // or inventory transition the reference can be temporarily unavailable.
    PhysicalGun next;
    std::uintptr_t type = 0;
    if (!DiagnosticType(item, next.typeReference, type, next.typeName) || !next.typeName[0])
        return nullptr;
    if (found == physical.guns.end()) {
        found = std::find_if(physical.guns.begin(), physical.guns.end(),
                             [](const auto& gun) { return !gun.item; });
        if (found == physical.guns.end()) {
            // Mission scripts may destroy items without restarting the scene.
            // Reclaim only resolved-dead items, retaining live detached guns.
            found = std::find_if(physical.guns.begin(), physical.guns.end(), [](const auto& gun) {
                return &gun != physical.held[0] && &gun != physical.held[1] &&
                       ResolveRef(gun.reference) != gun.item;
            });
        }
        if (found == physical.guns.end())
            return nullptr;
    }
    for (unsigned side = 0; side < 2; ++side)
        if (physical.held[side] == &*found) {
            physical.held[side] = nullptr;
            physical.ejectAt[side] = 0;
        }
    next.item = item;
    next.reference = reference;
    *found = next;
    found->pistol = !std::strncmp(found->typeName, "Gun", 3);
    found->revolver = H2BreakAction::Revolver(found->typeName);
    found->breakAction = found->revolver || H2BreakAction::Weapon(found->typeName);
    found->breech.capacity = found->revolver ? 6u : 2u;
    found->r93 = PartName(found->typeName, {"RifleSniperR93"});
    found->barrett = PartName(found->typeName, {"RifleSniperBarrettM95"});
    if (PartName(found->typeName, {"RifleFranchiSpas12"}))
        found->feed = Feed::Tube;
    if (PartName(found->typeName, {"RifleM60"}))
        found->feed = Feed::Belt;
    if (PartName(found->typeName, {"RifleSniperCrossbow"}))
        found->feed = Feed::Crossbow;
    found->measured = NativeWeaponScale::GripModel(item, settings.unitsPerMetre, found->model);
    RefreshMagazine(*found, type);
    return &*found;
}
struct ReloadAnchors {
    CameraPose magazine{}, root{};
    Vec3 action{}, barrel{};
    float scale = 1.f;
    bool mounted = false;
};
ReloadAnchors ReloadPositions(const PhysicalGun& gun, const CameraPose& wrist, unsigned side, float units) {
    ReloadAnchors a;
    CameraPose root;
    float scale = 1.f;
    bool mounted = NativeWeaponScale::RenderedGrip(gun.item, root, scale);
    if (!mounted) {
        reinterpret_cast<Root>(image + H2ExeProfile::Rva(kRootRva))(reinterpret_cast<void*>(gun.item),
                                                                    &root.basis, &root.position);
        const auto offset = Subtract(wrist.position, root.position);
        mounted = ValidatePose(root, .05f) && Dot(offset, offset) < units * units;
    }
    a.root = root;
    a.scale = scale;
    a.mounted = mounted;
    const auto top = Scale(wrist.basis.up, side == 0 ? -1.f : 1.f);
    a.barrel = gun.measured && mounted ? NativeWeaponMath::Transform(root.basis, gun.model.axes.forward)
                                       : wrist.basis.right;
    a.magazine = {{a.barrel, top, Cross(top, a.barrel)},
                  Add(wrist.position, Scale(Add(Scale(a.barrel, .095f), Scale(top, -.035f)), units))};
    a.action =
        Add(wrist.position,
            Scale(Add(Scale(a.barrel, gun.pistol ? .095f : .22f), Scale(top, gun.pistol ? .060f : .050f)),
                  units));
    if (mounted && gun.magazine.geometry) {
        const auto part = ChildPose(root, gun.magazine.local, scale);
        const auto offset = Subtract(wrist.position, part.position);
        if (Dot(offset, offset) < .64f * units * units)
            a.magazine = part;
    }
    if (mounted && gun.ejection.entity && (gun.feed == Feed::Tube || gun.feed == Feed::Belt)) {
        auto seat = gun.ejection.local.position;
        // SPAS feeds through the underside of the receiver. The M60's
        // game model has a fixed side cover and no detached belt part.
        if (gun.feed == Feed::Tube)
            seat = {0.f, seat.y - .103f * units, seat.z + .04f * units};
        else
            seat = Add(seat, {.105f * units, -.055f * units, 0.f});
        a.magazine = {{a.barrel, top, Cross(top, a.barrel)},
                      ChildPose(root, {gun.ejection.local.basis, seat}, scale).position};
    }
    if (mounted && gun.action.geometry) {
        auto local = gun.action.local;
        // The R93 bolt's mesh starts about 40 cm from its animation pivot.
        if (gun.r93)
            local.position = Add(local.position,
                                 H2FirearmGrip::Transform(local.basis, Scale({.402f, -.04f, -.027f}, units)));
        const auto part = ChildPose(root, local, scale).position;
        const auto offset = Subtract(wrist.position, part);
        if (Dot(offset, offset) < .81f * units * units)
            a.action = part;
    }
    return a;
}
void PublishPhysical(const PhysicalFrame& frame, unsigned side = 2, Vec3 pouch = {}, Vec3 seat = {},
                     Vec3 action = {}, Vec3 barrel = {}, Vec3 palm = {}, unsigned phase = 0) {
    AcquireSRWLockExclusive(&lock);
    physicalFrame = frame;
    reloadGunSide = side;
    reloadPouch = pouch;
    reloadSeat = seat;
    reloadAction = action;
    reloadBarrel = barrel;
    reloadPalm = palm;
    reloadPhase = phase;
    physicalPartsTick.store(frame.count ? frame.tick : 0, std::memory_order_release);
    ReleaseSRWLockExclusive(&lock);
}
void PausePhysical() {
    physical.button[0] = physical.button[1] = {};
    physical.claimed = 0;
    physical.ejectAt[0] = physical.ejectAt[1] = 0;
    for (auto* gun : physical.held)
        if (gun) {
            gun->state.CancelGrip();
            gun->breech.CancelGrip();
            gun->magazineAligned = false;
        }
    PublishPhysical({});
}
unsigned ResumeGrip(std::uintptr_t player, DWORD now) {
    if (physical.player != player) {
        PausePhysical();
        return 0;
    }
    for (unsigned side = 0; side < 2; ++side)
        if (!physical.held[side] ||
            (physical.held[side]->breakAction ? physical.held[side]->breech.grip == H2BreakAction::Grip::None
                                              : !physical.held[side]->state.TrackingGap(now)))
            physical.claimed &= ~(1u << (1 - side));
    return physical.claimed;
}
bool Near(Vec3 first, Vec3 second, float radius) {
    const auto distance = Subtract(first, second);
    return Dot(distance, distance) < radius * radius;
}
CameraPose SpareMagazinePose(const CameraPose& wrist, const ReloadAnchors& anchors, Vec3 gunTop,
                             unsigned side, float units) {
    Vec3 top;
    if (!NativeArmMath::Unit(Subtract(gunTop, Scale(anchors.barrel, Dot(gunTop, anchors.barrel))), top))
        top = anchors.magazine.basis.up;
    const Basis receiver{anchors.barrel, top, Cross(top, anchors.barrel)};
    const auto fingers = wrist.basis.right;
    const auto thumb = Scale(wrist.basis.up, side ? 1.f : -1.f);
    const auto palm = wrist.basis.forward;
    // The thin side rests against the palm. The feed points toward the thumb.
    const Basis held{fingers, thumb, Cross(thumb, fingers)};
    const auto map = [&](Vec3 axis) {
        const Vec3 local{Dot(axis, receiver.right), Dot(axis, receiver.up), Dot(axis, receiver.forward)};
        return NativeWeaponMath::Transform(held, local);
    };
    return {{map(anchors.magazine.basis.forward), map(anchors.magazine.basis.up),
             map(anchors.magazine.basis.right)},
            Add(wrist.position,
                Scale(Add(Add(Scale(fingers, .105f), Scale(thumb, .022f)), Scale(palm, .049f)), units))};
}
float DockWrist(PhysicalFrame& draw, unsigned side, const CameraPose& tracked, Vec3 correction, DWORD age,
                float units) {
    const float t = std::min(age / 70.f, 1.f);
    const float blend = t * t * (3.f - 2.f * t);
    const float distance = std::sqrt(Dot(correction, correction));
    auto wrist = tracked;
    if (distance > .001f)
        wrist.position =
            Add(wrist.position, Scale(correction, blend * std::min(1.f, .065f * units / distance)));
    draw.seatedWrist[side] = wrist;
    draw.seated |= 1u << side;
    return blend;
}
CameraPose DockPart(CameraPose source, const CameraPose& target, float blend) {
    const auto mix = [blend](Vec3 a, Vec3 b) { return Add(a, Scale(Subtract(b, a), blend)); };
    Vec3 forward, up;
    if (NativeArmMath::Unit(mix(source.basis.forward, target.basis.forward), forward)) {
        const auto lift = mix(source.basis.up, target.basis.up);
        if (NativeArmMath::Unit(Subtract(lift, Scale(forward, Dot(lift, forward))), up)) {
            const auto right = Cross(up, forward);
            const auto winding = Dot(Cross(target.basis.up, target.basis.forward), target.basis.right);
            source.basis = {forward, up, Scale(right, std::copysign(1.f, winding))};
        }
    }
    source.position = mix(source.position, target.position);
    return source;
}
void StopPhysical(std::uintptr_t item) {
    originalStop(reinterpret_cast<void*>(item));
    if (item == leftRunning) {
        leftRunning = 0;
        leftRunningReference = 0;
        leftArmed = false;
    }
    if (item == rightReloadRunning) {
        rightReloadRunning = 0;
        rightReloadReference = 0;
        rightReloadArmed = false;
    }
}
bool UpdateBreakAction(std::uintptr_t player, PhysicalGun& gun, unsigned side, DWORD now,
                       const ReloadAnchors& anchors, const CameraPose& hand, const CameraPose& trackedHand,
                       Vec3 palm, float grip, bool allowed, bool atPouch, bool floorPickup,
                       PhysicalFrame& draw, Vec3& diagnosticSeat, Vec3& diagnosticBarrel, unsigned& phase) {
    namespace Break = H2BreakAction;
    const unsigned free = 1 - side;
    const auto units = settings.unitsPerMetre;
    auto& state = gun.breech;
    Physical::Ammo ammo;
    if (!anchors.mounted || !gun.magazine.entity || !gun.action.entity ||
        (!gun.revolver && !gun.hinge.entity) || !ReadPhysicalAmmo(player, gun.item, ammo, true))
        return false;
    // Stock H2 can prefill the weapon with more rounds than its two barrels.
    // Carry the surplus in the shared reserve when switching to physical reload.
    const auto ready = Break::Ready(ammo);
    const int capacity = static_cast<int>(state.capacity);
    if (ammo.loaded > capacity || ready.chamber != ammo.chamber) {
        auto next = ready;
        if (!next.infinite)
            next.reserve += std::max(0, next.loaded - capacity);
        next.loaded = std::min(capacity, next.loaded);
        if (!CommitPhysical(player, gun.item, side, ammo, next, true))
            return false;
        ammo = next;
    }
    state.Observe(ammo.loaded);
    const auto trace = [&](const char* event, unsigned rounds, const Physical::Ammo& supply) {
        if (!logger)
            return;
        char line[192]{};
        std::snprintf(line, sizeof line,
                      "H2 reload model=%s hand=%s event=%s rounds=%u loaded=%d reserve=%d infinite=%u",
                      gun.typeName, side ? "right" : "left", event, rounds, supply.loaded, supply.reserve,
                      unsigned(supply.infinite));
        logger(line);
    };
    const auto latch = [&](bool open) {
        // The physical hinge gates shots separately. Toggling native readiness
        // here can start the stock chambering animation on the player rig.
        state.SetOpen(open, now);
        trace(open ? "open" : "close", 0, ammo);
        if (reloadSound)
            reloadSound(gun.typeName, open ? NativeReloadAudio::Cue::Eject : NativeReloadAudio::Cue::Seat,
                        side);
    };
    if (physical.ejectAt[side] && now - physical.ejectAt[side] <= 220) {
        physical.ejectAt[side] = 0;
        latch(!state.open);
    }
    const auto& root = anchors.root;
    const auto release = ChildPose(root, gun.hinge.local, anchors.scale).position;
    const bool atRelease = !gun.revolver && Near(palm, release, .08f * units);
    const auto opening = state.Opening(now);
    const auto barrelLocal = gun.revolver ? Break::OpenCylinder(gun.action.local, opening)
                                          : Break::OpenPart(gun.action.local, opening);
    const auto barrels = ChildPose(root, barrelLocal, anchors.scale);
    const auto atBarrel = Near(palm, barrels.position, .14f * units) ||
                          Near(trackedHand.position, barrels.position, .15f * units);
    std::array<CameraPose, 6> seats;
    const float tipLength = Break::TipOffset(gun.revolver, units);
    std::array<Vec3, 6> mouths;
    for (unsigned i = 0; i < state.capacity; ++i) {
        auto socket = gun.magazine.local;
        socket.position.x += 2.58f * i;
        socket.position = Subtract(socket.position, Scale(socket.basis.right, 2.83f));
        const auto local = gun.revolver ? Break::CylinderSeat(gun.magazine.local, i, opening)
                                        : Break::OpenPart(socket, opening);
        seats[i] = ChildPose(root, local, anchors.scale);
        mouths[i] = Subtract(seats[i].position, Scale(seats[i].basis.right, tipLength));
    }
    const auto firstEmpty = state.Find(Break::Load::Empty), firstSpent = state.Find(Break::Load::Spent);
    diagnosticSeat = mouths[firstEmpty >= 0 ? firstEmpty : firstSpent >= 0 ? firstSpent : 0];
    diagnosticBarrel = barrels.position;
    phase = state.open ? 7 : 6;
    const bool accessible = state.open && opening > .66f;
    const auto closest = [&](auto accepts, Vec3 point, float range, int skip = -1) {
        int index = -1;
        float distance = range * range;
        for (unsigned i = 0; i < state.capacity; ++i) {
            const auto delta = Subtract(point, mouths[i]);
            const auto candidate = Dot(delta, delta);
            if (static_cast<int>(i) != skip && accepts(state.chambers[i]) && candidate < distance) {
                index = static_cast<int>(i);
                distance = candidate;
            }
        }
        return index;
    };
    auto round = Break::InHand(free, units, gun.revolver);
    if (!gun.revolver) {
        // Leave the brass rim and the red hull clear of the closing fingers.
        round.position.x += .016f * units;
        round.position.z += .008f * units;
    }
    const auto carried = ChildPose(trackedHand, round);
    const auto tip = Add(carried.position, Scale(carried.basis.right, tipLength));
    const int receiver = allowed && state.grip == Break::Grip::LiveRound && accessible
                             ? state.Receiver(mouths, tip, palm, units, now)
                             : -1;
    bool claimed = false;
    if (!allowed)
        state.CancelGrip();
    else if (grip <= .25f) {
        const auto old = state.grip;
        const auto rounds = state.heldRounds;
        state.CancelGrip();
        state.armed = true;
        claimed = old != Break::Grip::None;
        if (old == Break::Grip::CloseBarrel && atBarrel)
            latch(false);
        if (old == Break::Grip::LiveRound && receiver >= 0) {
            auto next = ammo;
            const auto count = Break::Seat(next, rounds, state.capacity);
            ++reloadGestureAttempts;
            if (count && CommitPhysical(player, gun.item, side, ammo, Break::Ready(next))) {
                state.chambers[receiver] = Break::Load::Live;
                if (count == 2) {
                    const auto second = closest(Break::Reloadable, mouths[receiver], .10f * units);
                    if (second >= 0)
                        state.chambers[second] = Break::Load::Live;
                }
                ++gestureReloads[side];
                trace("seat", count, next);
                if (reloadSound)
                    reloadSound(gun.typeName, NativeReloadAudio::Cue::Seat, side);
            } else
                trace("rejected", rounds, ammo);
        } else if (old == Break::Grip::LiveRound)
            trace("miss", rounds, ammo);
    } else if (state.grip != Break::Grip::None)
        claimed = true;
    else if (state.armed && grip >= .65f) {
        state.armed = false;
        const auto spare = std::min({2, capacity - state.Loaded(), ammo.infinite ? 2 : ammo.reserve});
        const int extracted =
            accessible && !gun.revolver && !atPouch ? closest(Break::Visible, palm, .075f * units) : -1;
        if (extracted >= 0) {
            auto next = ammo;
            if (Break::Extract(next) &&
                CommitPhysical(player, gun.item, side, ammo, Break::Ready(next), true)) {
                state.chambers[extracted] = Break::Load::Empty;
                state.grip = Break::Grip::LiveRound;
                state.heldRounds = 1;
                ++reloadEjects[side];
                if (reloadSound)
                    reloadSound(gun.typeName, NativeReloadAudio::Cue::Eject, side);
            }
        } else if (accessible && atPouch && spare > 0) {
            state.grip = Break::Grip::LiveRound;
            state.heldRounds = static_cast<unsigned>(spare);
            ++reloadPouchGrasps;
            trace("take", state.heldRounds, ammo);
            if (reloadSound)
                reloadSound(gun.typeName, NativeReloadAudio::Cue::Take, free);
        } else if (!gun.revolver && (state.open ? atBarrel : atRelease) && !floorPickup) {
            if (!state.open) {
                latch(true);
                if (state.open)
                    state.grip = Break::Grip::OpenBarrel;
            } else
                state.grip = Break::Grip::CloseBarrel;
        }
        claimed = state.grip != Break::Grip::None;
        if (!claimed && accessible && atPouch)
            trace(state.Loaded() == capacity ? "full" : "empty-pouch", 0, ammo);
    }
    if (!gun.revolver || opening > 0.f)
        draw.part[draw.count++] = {gun.item, gun.magazine.entity, {}};
    if (opening > 0.f) {
        NativeWeapon::PhysicalPart motion;
        motion.mode = NativeWeapon::PhysicalPartMode::LocalPlacement;
        motion.placement = barrelLocal;
        draw.part[draw.count++] = {gun.item, gun.action.entity, motion};
    }
    const auto cartridgeClip = gun.revolver ? gun.magazine.geometry : 0;
    if (opening > 0.f && (!gun.revolver || cartridgeClip)) {
        for (unsigned i = 0; i < state.capacity; ++i)
            if (Break::Visible(state.chambers[i])) {
                auto shown = seats[i];
                // Keep the exposed rim in front of the cylinder/barrel surface.
                const float rim = gun.revolver ? .0045f : .0075f;
                shown.position = Add(shown.position, Scale(shown.basis.right, rim * units));
                draw.shells[draw.shellCount++] = {shown, cartridgeClip};
            }
    }
    if (state.Carrying()) {
        draw.carrying |= 1u << free;
        if (receiver != state.receiver) {
            state.receiver = receiver;
            state.dockStarted = now;
        }
        const auto spread = Scale(round.basis.up, (gun.revolver ? .00605f : .0129f) * units);
        const int neighbour = receiver >= 0 && state.heldRounds == 2
                                  ? closest(Break::Reloadable, mouths[receiver], .10f * units, receiver)
                                  : -1;
        const auto seatedRound = [&](int chamber) {
            auto seat = seats[chamber];
            const float protrusion = gun.revolver ? -.012f * units : tipLength * 1.25f;
            seat.position = Subtract(seat.position, Scale(seat.basis.right, protrusion));
            return seat;
        };
        float blend = 0.f;
        if (receiver >= 0) {
            auto center = seatedRound(receiver).position;
            if (neighbour >= 0)
                center = Scale(Add(center, seatedRound(neighbour).position), .5f);
            blend = DockWrist(draw, free, trackedHand, Subtract(center, carried.position),
                              now - state.dockStarted, units);
        }
        for (unsigned i = 0; i < state.heldRounds && (!gun.revolver || cartridgeClip); ++i) {
            auto held = round;
            if (state.heldRounds == 2)
                held.position = Add(held.position, Scale(spread, i ? 1.f : -1.f));
            if (receiver < 0)
                draw.shells[draw.shellCount++] = {held, cartridgeClip, 0, free};
            else {
                auto nearSeat = seatedRound(i && neighbour >= 0 ? neighbour : receiver);
                if (i && neighbour < 0)
                    nearSeat.position = Add(nearSeat.position, Scale(nearSeat.basis.forward, .018f * units));
                draw.shells[draw.shellCount++] = {DockPart(ChildPose(hand, held), nearSeat, blend),
                                                  cartridgeClip};
            }
        }
    }
    return claimed;
}
unsigned UpdatePhysicalReload(std::uintptr_t player, const Hands::TrackingFrame& frame, DWORD now,
                              unsigned occupiedGrip, unsigned pickupFocus) {
    NativeHands::VisualTargets tracking;
    NativeRig::VisualFrame rig;
    if (frame.hands[0].buttons & 0x200u) {
        PausePhysical();
        return 0;
    } // Touch Y owns the action list.
    std::uintptr_t engine = 0, db = 0, scene = 0;
    if (!Read(image + H2ExeProfile::Rva(0x2A8C64), engine) || !Read(engine + 0x98, db) ||
        !Read(db + 0xAD8, scene) || !scene) {
        PausePhysical();
        return 0;
    }
    if (physical.player != player || physical.scene != scene) {
        physical = {};
        physical.player = player;
        physical.scene = scene;
    }
    const auto reader = [](auto at, auto& value) { return Read(at, value); };
    H2HandLayout::Hand hands[2];
    PhysicalGun* equipped[2]{};
    for (unsigned side = 0; side < 2; ++side) {
        if (!H2HandLayout::ReadHand(image, player, side, reader, hands[side]))
            return ResumeGrip(player, now);
        const auto item = hands[side].active ? ResolveRef(hands[side].reference) : 0;
        if (item && ReloadSide(player, item) == static_cast<int>(side)) {
            const auto* previous = physical.held[side];
            const bool reequipped =
                !previous || previous->item != item || previous->reference != hands[side].reference;
            equipped[side] = Gun(item, hands[side].reference, reequipped);
        }
        if (physical.held[side] != equipped[side]) {
            if (physical.held[side]) {
                physical.held[side]->state.CancelGrip();
                physical.held[side]->breech.CancelGrip();
            }
            physical.ejectAt[side] = 0;
        }
        physical.held[side] = equipped[side];
    }
    const bool separate[2] = {(frame.hands[0].buttons & 0x100u) != 0, (frame.hands[1].buttons & 1u) != 0};
    const bool key = !separate[0] && !separate[1] && (GetAsyncKeyState('R') & 0x8000) != 0;
    for (unsigned side = 0; side < 2; ++side) {
        const bool keyboard = key && side == (equipped[1] ? 1u : 0u);
        const bool valid =
            frame.hands[side].inputValid && frame.tick && static_cast<LONG>(now - frame.tick) <= 125;
        if (physical.button[side].Step(valid || keyboard, separate[side] || keyboard) && equipped[side] &&
            (equipped[side]->breakAction || !equipped[side]->state.Detached())) {
            RefreshMagazine(*equipped[side]);
            physical.ejectAt[side] = now;
        }
    }
    if (!NativeHands::GetVisualTargets(tracking) || tracking.player != player)
        return ResumeGrip(player, now);
    const bool haveRig =
        NativeRig::VisualSnapshot(rig) && rig.player == player && rig.tick && now - rig.tick <= 100;
    bool fresh[2]{};
    for (unsigned side = 0; side < 2; ++side)
        fresh[side] = frame.hands[side].inputValid && Hands::Fresh(frame.hands[side].pose, now) &&
                      tracking.active[side];
    const float units = settings.unitsPerMetre;
    const Vec3 up{0, 1, 0};
    const auto waist = [&](unsigned side) {
        if (haveRig && rig.arm[side].active)
            return Subtract(rig.arm[side].shoulder, Scale(up, .52f * units));
        return Add(
            tracking.bodyEyes,
            Scale(Add(Scale(up, -.69f), Scale(tracking.trackingBase.right, side ? .27f : -.27f)), units));
    };
    constexpr unsigned noHand = 2;
    PhysicalFrame draw;
    draw.tick = now;
    draw.player = player;
    unsigned claimed = 0, diagnosticSide = noHand, phase = 0;
    Vec3 diagnosticPouch{}, diagnosticSeat{}, diagnosticAction{}, diagnosticBarrel{}, diagnosticPalm{};
    for (unsigned side : {1u, 0u}) {
        auto* gun = equipped[side];
        if (!gun)
            continue;
        const unsigned free = 1u - side;
        if (!fresh[side]) {
            if (gun->breakAction)
                gun->breech.CancelGrip();
            else if (gun->state.TrackingGap(now))
                claimed |= 1u << free;
            continue;
        }
        const auto& wrist = tracking.pose[side];
        const auto& otherWrist = tracking.pose[free];
        const bool solved = haveRig && rig.arm[free].active && ValidatePose(rig.arm[free].wrist, .05f);
        const auto& magWrist = solved ? rig.arm[free].wrist : otherWrist;
        // The rendered fingers can still be on the fore-end from the last frame.
        // Start and measure an action against the tracked controller instead.
        const auto palm = H2FirearmGrip::Palm(otherWrist, units, rig.arm[free].fingers, false);
        const auto anchors = ReloadPositions(*gun, wrist, side, units);
        const auto toOwn = Subtract(palm, waist(free)), toAcross = Subtract(palm, waist(side));
        const auto pouch = Dot(toOwn, toOwn) <= Dot(toAcross, toAcross) ? waist(free) : waist(side);
        const bool freeHand = !(occupiedGrip & (1u << free)) &&
                              (!hands[free].active || hands[free].reference == gun->reference);
        const bool atPouch =
            Near(palm, pouch, .30f * units) || Near(otherWrist.position, pouch, .29f * units);
        // Sampling the receiver and rendering it happen on different ticks.
        // Express seated parts in the gun hand's frame. Loose cartridges already
        // use the support hand, and ejected magazines remain in world space.
        const auto firstPart = draw.shellCount;
        const auto attach = [&] {
            const auto& primary = haveRig && rig.arm[side].active && ValidatePose(rig.arm[side].wrist, .05f)
                                      ? rig.arm[side].wrist
                                      : wrist;
            for (unsigned i = firstPart; i < draw.shellCount; ++i) {
                auto& part = draw.shells[i];
                if (part.wrist < 2 || part.ejected)
                    continue;
                if (anchors.mounted) {
                    part.weapon = gun->item;
                    part.socket = RelativePose(anchors.root, part.pose);
                }
                part.pose = RelativePose(primary, part.pose);
                part.wrist = side;
                part.receiver = true;
            }
            if (draw.seated & (1u << free)) {
                draw.primaryWrist[free] = primary;
                draw.relativeSeats |= 1u << free;
            }
        };
        if (gun->breakAction) {
            diagnosticSide = side;
            diagnosticPouch = pouch;
            diagnosticPalm = palm;
            if (UpdateBreakAction(
                    player, *gun, side, now, anchors, magWrist, otherWrist, palm, frame.hands[free].grip,
                    freeHand && fresh[free] && (gun->breech.open || tracking.trigger[side] <= .25f), atPouch,
                    (pickupFocus & (1u << free)) != 0, draw, diagnosticSeat, diagnosticBarrel, phase))
                claimed |= 1u << free;
            attach();
            continue;
        }
        const bool tube = gun->feed == Feed::Tube;
        const bool crossbow = gun->feed == Feed::Crossbow;
        const bool belt = gun->feed == Feed::Belt;
        const bool loose = tube || crossbow;
        if (!crossbow && !belt && anchors.mounted) {
            draw.actions[side] = anchors.action;
            draw.actionMask |= 1u << side;
        }
        if (crossbow) {
            int count = 0;
            unsigned char readyFlag = 0;
            Physical::Ammo ammo;
            if (Read(gun->item + 0x96, count) && count > 0 && Read(gun->item + 0xee, readyFlag) &&
                !readyFlag && ReadPhysicalAmmo(player, gun->item, ammo) && ammo.loaded == count) {
                auto ready = ammo;
                ready.chamber = true;
                if (CommitPhysical(player, gun->item, side, ammo, ready))
                    gun->state.Racked();
            }
        }
        const auto carried = ChildPose(otherWrist, gun->carryLocal);
        const auto gunTop = gun->measured && anchors.mounted
                                ? NativeWeaponMath::Transform(anchors.root.basis, gun->model.axes.up)
                                : Scale(wrist.basis.up, side ? 1.f : -1.f);
        auto guide = anchors.magazine;
        if (!crossbow)
            guide.position = Subtract(guide.position, Scale(gunTop, (tube          ? .022f
                                                                     : gun->pistol ? .04f
                                                                                   : .055f) *
                                                                        units));
        // The bolt's mesh origin is halfway down the rail. The player can
        // seat it by the tail with the support hand closer to the receiver.
        const auto receiverPoint =
            crossbow ? Subtract(guide.position, Scale(anchors.barrel, .22f * units)) : guide.position;
        const Vec3 localFeed{Dot(gunTop, anchors.magazine.basis.right),
                             Dot(gunTop, anchors.magazine.basis.up),
                             Dot(gunTop, anchors.magazine.basis.forward)};
        const auto feed = NativeWeaponMath::Transform(carried.basis, localFeed);
        const bool atReceiver =
            gun->state.Holding() == Physical::Gesture::Magazine &&
            (loose || belt || Dot(feed, gunTop) > (gun->magazineAligned ? .30f : .45f)) &&
            (Near(carried.position, guide.position,
                  (loose ? (gun->magazineAligned ? .13f : .10f) : (gun->magazineAligned ? .145f : .115f)) *
                      units) ||
             ((loose || belt) && Near(palm, receiverPoint, .10f * units)));
        int loaded = 0;
        if (gun->pistol && Read(gun->item + 0x96, loaded)) {
            if (gun->previousLoaded > 0 && loaded == 0 && !gun->state.Detached())
                gun->slideControlled = gun->slideLocked = true;
            gun->previousLoaded = loaded;
        }
        if (gun->pistol && gun->slideLocked && !gun->state.Detached() && NativeRoundReady(gun->item)) {
            gun->slideLocked = false;
            gun->state.Racked();
        }
        unsigned char ready = 1;
        const bool needsAction =
            gun->state.ActionRequired() || gun->slideLocked ||
            (Read(gun->item + 0x96, loaded) && loaded > 0 && Read(gun->item + 0xee, ready) && !ready);
        const bool nearSupport = NativeGrip::ForegripInReach(player, tracking, free);
        const auto reachesAction = [&](Vec3 point) {
            return NativeTwoHandMath::OnChargingHandle(point, anchors.action, anchors.barrel, units,
                                                       needsAction, nearSupport);
        };
        // A loaded long gun should not catch the bolt with the back of
        // the wrist while the fingers are reaching around the fore-end.
        const bool atAction =
            !crossbow && !belt &&
            (reachesAction(palm) || ((needsAction || !nearSupport) && reachesAction(otherWrist.position)));
        if (!loose && physical.ejectAt[side] && now - physical.ejectAt[side] <= 220 &&
            !gun->state.Detached()) {
            Physical::Ammo ammo{};
            if (ReadPhysicalAmmo(player, gun->item, ammo, true) && Physical::Ejectable(ammo, gun->typeName)) {
                auto remaining = Physical::Eject(ammo);
                if (belt && remaining.chamber) {
                    remaining.loaded = 0;
                    remaining.chamber = false;
                    if (!remaining.infinite)
                        ++remaining.reserve;
                }
                // A world pickup may be the first source of this ammunition.
                // Return the old magazine's rounds even without a reserve stack.
                if (CommitPhysical(player, gun->item, side, ammo, remaining, true)) {
                    physical.ejectAt[side] = 0;
                    StopPhysical(gun->item);
                    gun->state.Ejected();
                    gun->dropped = anchors.magazine;
                    gun->dropTick = now;
                    gun->floor = std::min(waist(0).y, waist(1).y) - .88f * units;
                    ++reloadEjects[side];
                    if (logger) {
                        char line[224]{};
                        std::snprintf(line, sizeof line,
                                      "H2 reload model=%s hand=%s event=eject ref=%08x clip=%08x "
                                      "geometry=%08x alternate=%08x",
                                      gun->typeName, side ? "right" : "left", gun->reference,
                                      gun->magazine.entity, gun->magazine.geometry, gun->alternateMagazine);
                        logger(line);
                    }
                    if (reloadSound)
                        reloadSound(gun->typeName, NativeReloadAudio::Cue::Eject, side);
                }
            }
        }
        const bool overridePickup = ((loose || gun->state.Detached()) && atPouch) || atAction ||
                                    gun->state.Holding() != Physical::Gesture::Idle;
        const bool priorityAction = atAction && needsAction && !gun->state.Detached();
        const bool canManipulate = tracking.trigger[side] <= .25f;
        if (freeHand && fresh[free] && canManipulate && (!(pickupFocus & (1u << free)) || overridePickup)) {
            Physical::Ammo supply;
            const bool haveReserve =
                (loose || gun->state.Detached()) && atPouch && ReadPhysicalAmmo(player, gun->item, supply) &&
                (!loose || supply.loaded < supply.capacity) && (supply.infinite || supply.reserve > 0);
            const float projection = Dot(Subtract(otherWrist.position, anchors.action), anchors.barrel);
            const float travel = (gun->pistol    ? .032f
                                  : gun->r93     ? .064f
                                  : gun->barrett ? .076f
                                                 : .052f) *
                                 units;
            const auto beforeGrip = gun->state.Holding();
            const auto gesture =
                gun->state.Step({now, frame.hands[free].grip, projection, travel, atPouch && !priorityAction,
                                 atReceiver, atAction, haveReserve, loose,
                                 !loose && Near(carried.position, guide.position, .32f * units)});
            if (gesture.claimed)
                claimed |= 1u << free;
            if (logger && beforeGrip != Physical::Gesture::Action &&
                gun->state.Holding() == Physical::Gesture::Action) {
                char line[160]{};
                std::snprintf(line, sizeof line, "H2 bolt model=%s primary=%s required=%u nearSupport=%u",
                              gun->typeName, side ? "right" : "left", unsigned(needsAction),
                              unsigned(nearSupport));
                logger(line);
            }
            if (gesture.tookMagazine) {
                if (loose)
                    gun->carryLocal = H2BreakAction::InHand(free, units, false, crossbow);
                else {
                    auto spare = SpareMagazinePose(otherWrist, anchors, gunTop, free, units);
                    spare.position =
                        Subtract(spare.position, H2FirearmGrip::Transform(spare.basis, gun->magazineCentre));
                    gun->carryLocal = RelativePose(otherWrist, spare);
                }
                ++reloadPouchGrasps;
                if (reloadSound)
                    reloadSound(gun->typeName, NativeReloadAudio::Cue::Take, free);
            }
            Physical::Ammo ammo, after;
            if (gesture.command == Physical::Command::Insert && ReadPhysicalAmmo(player, gun->item, ammo)) {
                after = ammo;
                const bool inserted = loose ? Physical::LoadLoose(after, tube ? 2 : 1, crossbow) > 0
                                            : Physical::Insert(ammo, after);
                if (belt && inserted)
                    after.chamber = true;
                ++reloadGestureAttempts;
                if (inserted && CommitPhysical(player, gun->item, side, ammo, after)) {
                    gun->state.Inserted(after.chamber);
                    ++gestureReloads[side];
                    if (reloadSound)
                        reloadSound(gun->typeName, NativeReloadAudio::Cue::Seat, side);
                }
            }
            if (gesture.command == Physical::Command::Rack) {
                if (ReadPhysicalAmmo(player, gun->item, ammo) &&
                    CommitPhysical(player, gun->item, side, ammo, Physical::Rack(ammo)))
                    gun->state.Racked();
                gun->slideLocked = false;
                gun->slideControlled = gun->pistol;
                ++reloadRacks[side];
                if (reloadSound)
                    reloadSound(gun->typeName, NativeReloadAudio::Cue::Rack, side);
            }
        } else if (!freeHand || !canManipulate || ((pickupFocus & (1u << free)) && !overridePickup))
            gun->state.CancelGrip();
        else if (gun->state.TrackingGap(now))
            claimed |= 1u << free;

        const bool docked = fresh[free] && freeHand && gun->state.Docked();
        if (docked && !gun->magazineAligned)
            gun->dockStarted = now;
        gun->magazineAligned = docked;
        auto magazinePose = ChildPose(magWrist, gun->carryLocal);
        if (gun->state.Holding() == Physical::Gesture::Magazine)
            draw.carrying |= 1u << free;
        if (gun->magazineAligned) {
            // The broad pickup guide is below the entrance. Once latched,
            // the hand and magazine converge on the actual model socket.
            auto seated = guide;
            if (!loose && !belt)
                seated = anchors.magazine;
            const auto delta =
                crossbow ? Subtract(receiverPoint, palm) : Subtract(seated.position, carried.position);
            const float blend = DockWrist(draw, free, otherWrist, delta, now - gun->dockStarted, units);
            magazinePose = DockPart(carried, seated, blend);
        }
        const auto magazineModel = gun->magazine.geometry;
        if (crossbow && magazineModel && Read(gun->item + 0x96, loaded)) {
            if (gun->magazine.entity && !loaded)
                draw.part[draw.count++] = {gun->item, gun->magazine.entity, {}};
            if (!gun->magazine.entity && loaded > 0 && anchors.mounted)
                draw.shells[draw.shellCount++] = {anchors.magazine, 0, magazineModel};
        }
        if (gun->state.Holding() == Physical::Gesture::Magazine && loose) {
            if (crossbow && magazineModel)
                draw.shells[draw.shellCount++] = {docked ? magazinePose : gun->carryLocal, 0, magazineModel,
                                                  docked ? 2u : free};
            if (tube) {
                Physical::Ammo supply;
                if (ReadPhysicalAmmo(player, gun->item, supply)) {
                    const auto count = Physical::LoadLoose(supply, 2, false);
                    for (int i = 0; i < count; ++i) {
                        auto shell = docked ? magazinePose : gun->carryLocal;
                        if (docked)
                            shell.basis = {Cross(anchors.barrel, gunTop), gunTop, anchors.barrel};
                        if (count == 2)
                            shell.position = Add(shell.position,
                                                 Scale(shell.basis.forward, (i ? .0129f : -.0129f) * units));
                        draw.shells[draw.shellCount++] = {shell, 0, 0, docked ? 2u : free};
                    }
                }
            }
        }
        if ((gun->magazine.entity || (!loose && magazineModel) || belt) && gun->state.Detached()) {
            NativeWeapon::PhysicalPart motion;
            if (gun->state.Holding() == Physical::Gesture::Magazine) {
                motion.mode = NativeWeapon::PhysicalPartMode::Placement;
                motion.placement = magazinePose;
            } else if (now - gun->dropTick < 900) {
                const float seconds = (now - gun->dropTick) * .001f;
                motion.mode = NativeWeapon::PhysicalPartMode::Placement;
                motion.placement = gun->dropped;
                motion.placement.position.y =
                    std::max(gun->floor, gun->dropped.position.y - 4.9f * units * seconds * seconds);
            }
            const auto model = belt ? NativeWorldItems::MachineGunAmmoGeometry() : magazineModel;
            if (motion.mode == NativeWeapon::PhysicalPartMode::Placement) {
                const bool inHand = gun->state.Holding() == Physical::Gesture::Magazine && !docked;
                if (gun->magazine.entity && gun->feed == Feed::Magazine) {
                    // Move the actual Clip draw, keeping its game material,
                    // UVs and lighting for both the spent and spare magazine.
                    if (inHand) {
                        motion.wrist = free;
                        motion.inHand = gun->carryLocal;
                    } else if (docked && anchors.mounted) {
                        motion.mode = NativeWeapon::PhysicalPartMode::LocalPlacement;
                        motion.placement = RelativePose(anchors.root, magazinePose);
                        motion.placement.position = Scale(motion.placement.position, 1.f / anchors.scale);
                    }
                } else if (model) {
                    draw.shells[draw.shellCount++] = {inHand ? gun->carryLocal : motion.placement,
                                                      0,
                                                      model,
                                                      inHand ? free : 2u,
                                                      false,
                                                      !inHand && !docked};
                    motion = {};
                }
            }
            if (gun->magazine.entity)
                draw.part[draw.count++] = {gun->item, gun->magazine.entity, motion};
            if (gun->alternateMagazine)
                draw.part[draw.count++] = {gun->item, gun->alternateMagazine, {}};
        }
        if (gun->action.geometry &&
            (gun->state.Pull() > 0.f || gun->slideControlled || gun->r93 || gun->barrett)) {
            NativeWeapon::PhysicalPart motion;
            const float travel = std::max(gun->state.Pull(), gun->slideLocked ? .032f * units : 0.f);
            if ((gun->slideControlled || gun->r93 || gun->barrett) && gun->measured) {
                motion.mode = NativeWeapon::PhysicalPartMode::LocalPlacement;
                motion.placement = gun->action.local;
                motion.placement.position =
                    Subtract(motion.placement.position, Scale(gun->model.axes.forward, travel));
            } else {
                motion.mode = NativeWeapon::PhysicalPartMode::Travel;
                motion.offset = Scale(anchors.barrel, -travel);
            }
            if (gun->action.entity)
                draw.part[draw.count++] = {gun->item, gun->action.entity, motion};
            else if (anchors.mounted && motion.mode == NativeWeapon::PhysicalPartMode::LocalPlacement)
                draw.shells[draw.shellCount++] = {ChildPose(anchors.root, motion.placement, anchors.scale), 0,
                                                  gun->action.geometry};
            if (gun->alternateAction)
                draw.part[draw.count++] = {gun->item, gun->alternateAction, {}};
        }
        attach();
        if (diagnosticSide == noHand || freeHand) {
            diagnosticSide = side;
            diagnosticPouch = pouch;
            diagnosticSeat = receiverPoint;
            diagnosticAction = anchors.action;
            diagnosticBarrel = anchors.barrel;
            // Report the controller-driven approach point even when the
            // displayed magazine and hand already rest in the guide.
            diagnosticPalm = gun->state.Holding() == Physical::Gesture::Magazine ? carried.position : palm;
            phase = gun->state.Holding() == Physical::Gesture::Magazine ? (docked ? 3u : 2u)
                    : gun->state.Holding() == Physical::Gesture::Action ? 5u
                    : gun->state.Detached()                             ? 1u
                    : gun->state.ActionRequired()                       ? 4u
                                                                        : 0u;
        }
    }
    physical.claimed = claimed;
    PublishPhysical(draw, diagnosticSide, diagnosticPouch, diagnosticSeat, diagnosticAction, diagnosticBarrel,
                    diagnosticPalm, phase);
    return claimed;
}
void UpdateReload(std::uintptr_t player, const Hands::TrackingFrame& frame, bool valid) {
    if (UsesPhysicalReload()) {
        reloadButton = leftReloadButton = {};
        pendingLeft.Reset();
        return;
    }
    valid = valid && !(frame.hands[0].buttons & 0x200u);
    H2HandLayout::Hand left, right;
    std::uintptr_t leftItem = 0, rightItem = 0;
    if (valid &&
        H2HandLayout::ReadHand(
            image, player, 0, [](auto at, auto& v) { return Read(at, v); }, left) &&
        left.active)
        leftItem = ResolveRef(left.reference);
    if (valid &&
        H2HandLayout::ReadHand(
            image, player, 1, [](auto at, auto& v) { return Read(at, v); }, right) &&
        right.active)
        rightItem = ResolveRef(right.reference);
    if (reloadPlayer != player || reloadLeftItem != leftItem) {
        reloadButton = leftReloadButton = {};
        pendingLeft.Reset();
        reloadPlayer = player;
        reloadLeftItem = leftItem;
    }
    if (pendingLeft.item && (!left.active || !right.active || !rightItem ||
                             !pendingLeft.Matches(valid, player, leftItem, left.reference, right.reference)))
        pendingLeft.Reset();
    const bool keyboard = (GetAsyncKeyState('R') & 0x8000) != 0;
    const bool pressed = valid && (frame.hands[1].buttons & 1u || keyboard);
    const bool edge = reloadButton.Step(valid, pressed);
    const bool leftEdge = leftReloadButton.Step(valid, valid && (frame.hands[0].buttons & 0x100u));
    if (!valid) {
        pendingLeft.Reset();
        return;
    }
    // The A/R edge may reload only the right item, or queue the left after
    // it. DispatchLeftReload stops its own item when that action really
    // starts; the edge must not cancel an independently firing left gun.
    const bool leftNeeds = leftItem && ReloadSide(player, leftItem) == 0 && MagazineNeedsReload(leftItem);
    const bool rightNeeds = rightItem && ReloadSide(player, rightItem) == 1 && MagazineNeedsReload(rightItem);
    const bool distinct = leftNeeds && rightItem && left.reference != right.reference;
    if (leftEdge && leftNeeds) {
        if (!DispatchReload(player, leftItem, 0, distinct && reloadFactoryInstalled) && distinct &&
            reloadFactoryInstalled)
            pendingLeft.Enqueue(player, leftItem, left.reference, right.reference, GetTickCount(), false);
    }
    if (edge && rightNeeds) {
        const bool separateRight = reloadFactoryInstalled && leftItem && left.reference != right.reference &&
                                   NativeGrip::IsFirearmOwned(player, 0);
        DispatchReload(player, rightItem, 1, separateRight);
    }
    if (distinct && reloadFactoryInstalled && edge && keyboard) {
        const bool rightHasReserve = rightNeeds && HasNativeReserve(player, rightItem);
        pendingLeft.Enqueue(player, leftItem, left.reference, right.reference, GetTickCount(),
                            rightHasReserve);
    } else if (!distinct && edge && keyboard &&
               NativeWeaponMath::NeedLeftReloadFallback(leftNeeds, rightNeeds)) {
        DispatchReload(player, leftItem, 0, false);
    }
    if (!pendingLeft.item)
        return;
    if (!leftNeeds || !HasNativeReserve(player, leftItem)) {
        pendingLeft.Reset();
        return;
    }
    std::uint32_t flags = 0;
    if (!Read(player + 0x1178, flags))
        return;
    if (!pendingLeft.Ready(GetTickCount(), ReloadBusy(player), (flags & NativeWeaponMath::ReloadBit(1)) != 0))
        return;
    static DWORD lastAttempt = 0;
    const auto now = GetTickCount();
    if (lastAttempt && now - lastAttempt < 250)
        return;
    lastAttempt = now;
    if (DispatchReload(player, leftItem, 0, true))
        pendingLeft.Reset();
}

void UpdateIndependentRightFire(std::uintptr_t player, const Hands::TrackingFrame& frame, bool tracked) {
    const auto now = GetTickCount();
    const bool valid = tracked && NativeCamera::InputContext() == VRIPC::kInputGame &&
                       frame.hands[1].inputValid && Hands::Fresh(frame.hands[1].pose, now);
    const float trigger = valid ? frame.hands[1].trigger : 0.f;
    H2HandLayout::Hand hand;
    std::uintptr_t item = 0;
    const bool equipped = valid &&
                          H2HandLayout::ReadHand(
                              image, player, 1, [](auto at, auto& v) { return Read(at, v); }, hand) &&
                          hand.active && (item = ResolveRef(hand.reference)) && ReloadSide(player, item) == 1;
    if (rightArmingPlayer != player || rightArmingItem != item) {
        rightReloadArmed = false;
        rightArmingPlayer = player;
        rightArmingItem = item;
    }
    if (!valid || trigger <= .55f || rightNativeStart != item)
        rightNativeStart = 0;
    if (valid && trigger <= .25f)
        rightReloadArmed = true;
    const bool independent = equipped && OtherHandReload(player, item, 1);
    const bool direct = equipped && (independent || DirectRightForPair(player, item));
    std::uintptr_t owner = 0;
    const bool idle = (direct || rightReloadRunning) && equipped && !ReloadBusy(player) &&
                      Managed(item, owner) == 1 && owner == player;
    const bool canFire = direct && (independent || idle);
    if (rightReloadRunning && (!canFire || rightReloadRunning != item || trigger <= .55f)) {
        // If the opposite weapon is put away, preserve the held burst as the
        // right trigger returns to the normal single-weapon input path.
        const bool handoff = !direct && idle && rightReloadRunning == item && trigger > .55f;
        if (!handoff && ResolveRef(rightReloadReference) == rightReloadRunning &&
            NativeWeaponMath::WeaponClass(rightReloadRunning, [](auto at, auto& v) { return Read(at, v); }))
            originalStop(reinterpret_cast<void*>(rightReloadRunning));
        rightReloadRunning = 0;
        rightReloadReference = 0;
        if (!valid || (!handoff && trigger > .55f))
            rightReloadArmed = false;
    }
    if (!valid) {
        rightReloadArmed = false;
        return;
    }
    if (!canFire)
        return;
    Vec3 target;
    if (rightReloadArmed && trigger > .55f && !rightReloadRunning && rightNativeStart != item &&
        MagazineHasAmmo(item) && !PhysicalBlocksShot(item) && Point(player, item, 1, target) &&
        ReloadSide(player, item) == 1 && MagazineHasAmmo(item)) {
        originalTarget(reinterpret_cast<void*>(item), &target);
        originalStart(reinterpret_cast<void*>(item));
        rightReloadRunning = item;
        rightReloadReference = hand.reference;
        if (independent)
            ++independentReloadFireStarts[1];
    }
}
void UpdateLeftFire(std::uintptr_t player, const Hands::TrackingFrame& frame, bool tracked) {
    const auto now = GetTickCount();
    const auto context = NativeCamera::InputContext();
    const bool allowed = context == VRIPC::kInputGame ||
                         (context == VRIPC::kInputOptic && NativeOptic::RifleHand(player) == 0);
    const bool valid =
        tracked && allowed && frame.hands[0].inputValid && Hands::Fresh(frame.hands[0].pose, now);
    const float trigger = valid ? frame.hands[0].trigger : 0;
    H2HandLayout::Hand hand;
    std::uintptr_t item = 0, actual = 0;
    Vec3 point;
    const bool equipped = valid &&
                          H2HandLayout::ReadHand(
                              image, player, 0, [](auto at, auto& v) { return Read(at, v); }, hand) &&
                          hand.active && (item = ResolveRef(hand.reference)) && Managed(item, actual) == 0 &&
                          actual == player;
    const bool independent = equipped && OtherHandReload(player, item, 0);
    const bool weaponBusy = valid && ReloadBusy(player) && !independent;
    if (leftRunning && (!equipped || leftRunning != item || trigger <= .55f || weaponBusy)) {
        if (weaponBusy)
            leftArmed = false;
        if (ResolveRef(leftRunningReference) == leftRunning &&
            NativeWeaponMath::WeaponClass(leftRunning, [](auto at, auto& v) { return Read(at, v); }))
            originalStop(reinterpret_cast<void*>(leftRunning));
        leftRunning = 0;
        leftRunningReference = 0;
    }
    if (!valid) {
        leftArmed = false;
        return;
    }
    if (leftArmingPlayer != player || leftArmingItem != item) {
        leftArmed = false;
        leftArmingPlayer = player;
        leftArmingItem = item;
    }
    if (trigger <= .25f)
        leftArmed = true;
    if (equipped && NativeWeaponMath::LeftFireAllowed(leftArmed, trigger > .55f, weaponBusy) &&
        !leftRunning && MagazineHasAmmo(item) && !PhysicalBlocksShot(item) && Point(player, item, 0, point)) {
        actual = 0;
        if (Managed(item, actual) != 0 || actual != player || !MagazineHasAmmo(item) ||
            (ReloadBusy(player) && !OtherHandReload(player, item, 0)))
            return;
        originalTarget(reinterpret_cast<void*>(item), &point);
        CaptureLeftScopedStart(player, item);
        originalStart(reinterpret_cast<void*>(item));
        leftRunning = item;
        leftRunningReference = hand.reference;
        if (independent)
            ++independentReloadFireStarts[0];
    }
}

void MissionRestarted() {
    // Do not call Stop on an object from the previous mission. Its address
    // may now belong to an unrelated object, even for an identical loadout.
    PublishPhysical({});
    AcquireSRWLockExclusive(&lock);
    aim = {};
    geometrySnapshot[0] = geometrySnapshot[1] = {};
    geometryPlayer = geometryTick = 0;
    ReleaseSRWLockExclusive(&lock);
    physical = {};
    reloadButton = leftReloadButton = {};
    pendingLeft.Reset();
    reloadPlayer = reloadLeftItem = 0;
    leftRunning = leftArmingPlayer = leftArmingItem = 0;
    rightReloadRunning = rightArmingPlayer = rightArmingItem = rightNativeStart = 0;
    leftRunningReference = rightReloadReference = 0;
    leftArmed = rightReloadArmed = false;
}
void SetReloadSound(NativeReloadAudio::PlayCue sound) {
    reloadSound = sound;
}
bool PhysicalReloadEnabled() {
    return installed && UsesPhysicalReload();
}
void SetPhysicalReload(bool enabled) {
    if (!enabled && UsesPhysicalReload()) {
        PausePhysical();
        physical = {};
    }
    physicalReloadOverride = enabled ? 1 : 0;
}
bool HoldingSpareMagazine(std::uintptr_t player, unsigned side) {
    if (side > 1)
        return false;
    AcquireSRWLockShared(&lock);
    const bool holding = physicalFrame.player == player && physicalFrame.tick &&
                         GetTickCount() - physicalFrame.tick <= 150 &&
                         (physicalFrame.carrying & (1u << side));
    ReleaseSRWLockShared(&lock);
    return holding;
}
bool ForegripAction(std::uintptr_t player, unsigned primary, Vec3& point) {
    if (primary > 1 || !UsesPhysicalReload())
        return false;
    AcquireSRWLockShared(&lock);
    const bool valid = physicalFrame.player == player && physicalFrame.tick &&
                       GetTickCount() - physicalFrame.tick <= 150 &&
                       (physicalFrame.actionMask & (1u << primary));
    if (valid)
        point = physicalFrame.actions[primary];
    ReleaseSRWLockShared(&lock);
    return valid;
}
bool SeatedMagazineWrist(std::uintptr_t player, unsigned side, CameraPose& output) {
    if (side > 1 || !UsesPhysicalReload())
        return false;
    AcquireSRWLockShared(&lock);
    const bool seated = physicalFrame.player == player && physicalFrame.tick &&
                        GetTickCount() - physicalFrame.tick <= 100 && (physicalFrame.seated & (1u << side));
    const bool relative = seated && (physicalFrame.relativeSeats & (1u << side));
    const auto primary = physicalFrame.primaryWrist[side];
    if (seated)
        output = physicalFrame.seatedWrist[side];
    ReleaseSRWLockShared(&lock);
    if (relative) {
        NativeHands::VisualTargets hands;
        if (NativeHands::GetVisualTargets(hands) && hands.player == player && hands.active[1 - side] &&
            ValidatePose(hands.pose[1 - side], .05f))
            output.position = ChildPose(hands.pose[1 - side], RelativePose(primary, output)).position;
    }
    return seated;
}
unsigned PhysicalGrip(std::uintptr_t player, bool allowed, unsigned occupiedGrip, unsigned pickupFocus) {
    if (!UsesPhysicalReload() || !installed)
        return 0;
    Hands::TrackingFrame frame;
    const auto now = GetTickCount();
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    if (player == inventoryInputPlayer || foreground != GetCurrentProcessId() ||
        NativeCamera::InputContext() != VRIPC::kInputGame) {
        PausePhysical();
        return 0;
    }
    if (!allowed || !VRBridge::Ready())
        return ResumeGrip(player, now);
    if (!NativeHands::ReadTracking(frame))
        return ResumeGrip(player, now);
    if (!frame.present || !frame.mounted) {
        PausePhysical();
        return 0;
    }
    if (!Hands::Fresh(frame.head, now))
        return ResumeGrip(player, now);
    return UpdatePhysicalReload(player, frame, now, occupiedGrip, pickupFocus);
}
bool LoadedRounds(std::uintptr_t item, int& loaded) {
    int count = 0;
    if (!NativeWeaponMath::WeaponClass(item, [](auto at, auto& value) { return Read(at, value); }) ||
        !Read(item + 0x96, count) || count < 0 || count > 2049)
        return false;
    loaded = count;
    return true;
}
bool AmmoReserve(std::uintptr_t player, std::uintptr_t item, int& reserve) {
    return ReserveRounds(player, item, reserve);
}
bool SalvageRounds(std::uintptr_t player, std::uintptr_t retained, int rounds, int& before, int& after) {
    if (rounds < 0 || !ReserveRounds(player, retained, before))
        return false;
    after = before;
    if (NativeInfiniteAmmo() || ProfileUnlimitedAmmo(player, retained, before))
        return true;
    after = before + std::min(rounds, Physical::MaxReserve - before);
    // Two loaded rifles can be holstered before the player finds an ammo
    // box. Use the same first-reserve creation as a magazine ejection.
    return ReplaceReserve(player, retained, before, after, true);
}
void UndoSalvagedRounds(std::uintptr_t player, std::uintptr_t retained, int before, int after) {
    ReplaceReserve(player, retained, after, before);
}
unsigned ReloadGripMask(std::uintptr_t player) {
    if (physical.player != player)
        return 0;
    unsigned mask = 0;
    for (unsigned side = 0; side < 2; ++side)
        if (physical.held[side] && (physical.held[side]->breakAction
                                        ? physical.held[side]->breech.grip != H2BreakAction::Grip::None
                                        : physical.held[side]->state.Holding() != Physical::Gesture::Idle))
            mask |= 1u << (1 - side);
    return mask;
}
bool PhysicalPartsActive() {
    const auto tick = physicalPartsTick.load(std::memory_order_acquire);
    return tick && GetTickCount() - tick <= 250;
}
unsigned BreakShellPoses(std::uintptr_t player, NativeWeapon::ReloadCartridges& poses, std::uint64_t pair) {
    if (!UsesPhysicalReload())
        return 0;
    AcquireSRWLockShared(&lock);
    const unsigned count =
        physicalFrame.player == player && physicalFrame.tick && GetTickCount() - physicalFrame.tick <= 100
            ? physicalFrame.shellCount
            : 0;
    if (count)
        poses = physicalFrame.shells;
    ReleaseSRWLockShared(&lock);
    if (!count)
        return 0;
    if (std::none_of(poses.begin(), poses.begin() + count, [](const auto& part) { return part.wrist < 2; }))
        return count;
    NativeHands::VisualTargets tracked;
    NativeRig::VisualFrame rig;
    const auto now = GetTickCount();
    const bool posed = NativeRig::VisualSnapshot(rig) && rig.player == player &&
                       (!pair || rig.stereoPair == pair) && rig.tick && now - rig.tick <= 100;
    const bool fallback = NativeHands::GetVisualTargets(tracked) && tracked.player == player &&
                          (!pair || tracked.stereoPair == pair) && tracked.tick && now - tracked.tick <= 100;
    struct Mount {
        std::uintptr_t weapon = 0;
        CameraPose root{};
        bool valid = false;
    };
    Mount mounts[2]{};
    unsigned visible = 0;
    for (unsigned i = 0; i < count; ++i) {
        auto part = poses[i];
        if (part.wrist < 2) {
            const auto side = part.wrist;
            auto& mount = mounts[side];
            if (part.weapon && part.weapon != mount.weapon) {
                mount.weapon = part.weapon;
                mount.valid = NativeWeaponScale::ReloadMount(part.weapon, side, pair, mount.root);
            }
            if (part.weapon && mount.valid)
                part.pose = ChildPose(mount.root, part.socket);
            else if (posed && rig.arm[side].active && (part.receiver || !rig.arm[side].holding) &&
                     ValidatePose(rig.arm[side].wrist, .05f))
                part.pose = ChildPose(rig.arm[side].wrist, part.pose);
            else if (fallback && tracked.active[side])
                part.pose = ChildPose(tracked.pose[side], part.pose);
            else
                continue;
            part.wrist = 2;
        }
        poses[visible++] = part;
    }
    return visible;
}
bool PhysicalPartPose(std::uintptr_t item, std::uintptr_t entity, PhysicalPart& output) {
    if (!item || !entity || !UsesPhysicalReload())
        return false;
    bool found = false;
    AcquireSRWLockShared(&lock);
    if (physicalFrame.tick && GetTickCount() - physicalFrame.tick <= 250) {
        for (unsigned i = 0; i < physicalFrame.count; ++i) {
            const auto& part = physicalFrame.part[i];
            if (part.item == item && part.entity == entity) {
                output = part.motion;
                found = true;
                break;
            }
        }
    }
    ReleaseSRWLockShared(&lock);
    return found;
}
void InventoryInput(std::uintptr_t player, bool blocked) {
    const bool owns = installed && blocked && player && VRBridge::Ready();
    if (owns && inventoryInputPlayer != player) {
        reloadButton = leftReloadButton = {};
        pendingLeft.Reset();
        if (UsesPhysicalReload())
            PausePhysical();
        ClearReloadRequests(player, NativeWeaponMath::ReloadBit(0) | NativeWeaponMath::ReloadBit(1));
    }
    inventoryInputPlayer = owns ? player : 0;
}
void Tick(std::uintptr_t player) {
    if (!installed || !originalStart || !originalStop)
        return;
    Hands::TrackingFrame frame;
    const auto now = GetTickCount();
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    const auto context = NativeCamera::InputContext();
    if (VRBridge::Ready() && (context == VRIPC::kInputGame || context == VRIPC::kInputOptic) &&
        (player != geometryPlayer || !geometryTick || now - geometryTick >= 1000)) {
        H2WeaponGeometry::Snapshot samples[2]{};
        const auto reader = [](auto at, auto& value) { return Read(at, value); };
        for (unsigned side = 0; side < 2; ++side) {
            H2HandLayout::Hand before, after;
            if (!H2HandLayout::ReadHand(image, player, side, reader, before) || !before.active)
                continue;
            const auto item = ResolveRef(before.reference);
            H2WeaponGeometry::Snapshot sample;
            if (!item || !NativeWeaponMath::WeaponClass(item, reader) ||
                !H2WeaponGeometry::Capture(image, item, reader, ResolveRef, sample) ||
                !H2HandLayout::ReadHand(image, player, side, reader, after) || !after.active ||
                after.reference != before.reference || ResolveRef(after.reference) != item)
                continue;
            samples[side] = sample;
        }
        AcquireSRWLockExclusive(&lock);
        geometrySnapshot[0] = samples[0];
        geometrySnapshot[1] = samples[1];
        geometryPlayer = player;
        geometryTick = now;
        ReleaseSRWLockExclusive(&lock);
    }
    const bool tracked = foreground == GetCurrentProcessId() && VRBridge::Ready() &&
                         (context == VRIPC::kInputGame || context == VRIPC::kInputOptic) &&
                         NativeHands::ReadTracking(frame) && frame.present && frame.mounted &&
                         Hands::Fresh(frame.head, now);
    const bool reloadValid = tracked && player != inventoryInputPlayer && frame.tick &&
                             static_cast<LONG>(now - frame.tick) <= 125 &&
                             (frame.hands[0].inputValid || frame.hands[1].inputValid);
    static bool triggerDown[2]{};
    for (unsigned side = 0; side < 2; ++side) {
        const auto& hand = frame.hands[side];
        if (!tracked || !hand.inputValid || !Hands::Fresh(hand.pose, now) || hand.trigger <= .25f) {
            triggerDown[side] = false;
            continue;
        }
        if (triggerDown[side] || hand.trigger < .55f)
            continue;
        triggerDown[side] = true;
        H2HandLayout::Hand firearm;
        if (!H2HandLayout::ReadHand(
                image, player, side, [](auto at, auto& value) { return Read(at, value); }, firearm) ||
            !firearm.active)
            continue;
        const auto item = ResolveRef(firearm.reference);
        if (!item || ReloadSide(player, item) != static_cast<int>(side))
            continue;
        const bool blocked = PhysicalBlocksShot(item);
        if (logger) {
            int loaded = -1, queued = -1;
            unsigned char chamber = 0xff, disabled = 0xff;
            Read(item + 0x96, loaded);
            Read(item + 0x9e, queued);
            Read(item + 0xee, chamber);
            Read(item + 0xf4, disabled);
            char line[192];
            std::snprintf(line, sizeof line,
                          "H2 trigger side %u weapon %08x: loaded=%d chamber=%u queued=%d disabled=%u "
                          "physicalBlock=%u actorBusy=%u",
                          side, firearm.reference, loaded, unsigned(chamber), queued, unsigned(disabled),
                          unsigned(blocked), unsigned(ReloadBusy(player)));
            logger(line);
        }
        // The left driver skips native Start on an empty magazine. An
        // unchambered but loaded gun already gets the game's own dry sound.
        if ((blocked || (side == 0 && !MagazineHasAmmo(item))) && reloadSound)
            reloadSound(nullptr, NativeReloadAudio::Cue::DryFire, side);
    }
    UpdateReload(player, frame, reloadValid);
    UpdateIndependentRightFire(player, frame, tracked);
    UpdateLeftFire(player, frame, tracked);
}
#ifdef H2_WEAPON_AIM_FIXTURE
extern "C" bool H2ReloadFireFixtureAllowed(std::uintptr_t player, std::uintptr_t item, unsigned side) {
    return OtherHandReload(player, item, side);
}
extern "C" void H2ReloadFireFixtureUpdate(std::uintptr_t player, const Hands::TrackingFrame* frame,
                                          bool tracked) {
    UpdateIndependentRightFire(player, *frame, tracked);
    UpdateLeftFire(player, *frame, tracked);
}
extern "C" void H2ReloadFireFixtureStop(std::uintptr_t item) {
    StopHook(reinterpret_cast<void*>(item), nullptr);
}
#endif
Stats Snapshot() {
    Stats s;
    s.scaleMuzzleInstalled = scaleMuzzleInstalled;
    s.scaleMuzzleApplied = scaleMuzzleApplied;
    s.scaleMuzzleRejected = scaleMuzzleRejected;
    s.enabled = enabled;
    s.installed = installed;
    s.targets = targets;
    s.shots = shots;
    s.rejected = rejected;
    s.passthrough = passthrough;
    s.shotTraceInstalled = installed;
    s.tracedProjectiles = tracedProjectiles;
    s.reloadPouchGrasps = reloadPouchGrasps;
    s.reloadGestureAttempts = reloadGestureAttempts;
    for (unsigned side = 0; side < 2; ++side) {
        s.independentReloadFireStarts[side] = independentReloadFireStarts[side];
        s.gestureReloads[side] = gestureReloads[side];
        s.reloadEjects[side] = reloadEjects[side];
        s.reloadRacks[side] = reloadRacks[side];
    }
    AcquireSRWLockShared(&lock);
    s.latestShot = latestShot;
    s.geometry[0] = geometrySnapshot[0];
    s.geometry[1] = geometrySnapshot[1];
    s.geometryTick = geometryTick;
    s.leftScopedStart = leftScopedStart;
    s.reloadGunSide = reloadGunSide;
    s.reloadPouch = reloadPouch;
    s.reloadSeat = reloadSeat;
    s.reloadAction = reloadAction;
    s.reloadBarrel = reloadBarrel;
    s.reloadPalm = reloadPalm;
    s.reloadPhase = reloadPhase;
    ReleaseSRWLockShared(&lock);
    return s;
}
bool SnapshotTargets(AimFrame& out) {
    NativeRig::VisualFrame rig;
    NativeHands::VisualTargets tracking;
    if (!enabled || !installed || !VRBridge::Ready() || !NativeRig::VisualSnapshot(rig) ||
        !NativeHands::GetVisualTargets(tracking) || !rig.player || rig.player != tracking.player)
        return false;
    // Render the current held firearms, even before their native target/fire
    // callbacks run. A cached target can be absent while aiming an idle gun,
    // or can still describe the previous item after a holster/hand transfer.
    // BuildPoint only reads native muzzle/rig data: visual refresh must never
    // call SetTarget, StartFire or any other weapon action.
    AimFrame copy;
    AcquireSRWLockShared(&lock);
    const auto cached = aim;
    ReleaseSRWLockShared(&lock);
    const auto reader = [](auto at, auto& value) { return Read(at, value); };
    bool any = false;
    for (unsigned side = 0; side < 2; ++side) {
        if (!tracking.active[side] || !rig.arm[side].active || !rig.arm[side].holding)
            continue;
        H2HandLayout::Hand before, after;
        std::uintptr_t owner = 0;
        Vec3 target;
        AimTarget ray;
        if (!H2HandLayout::ReadHand(image, rig.player, side, reader, before) || !before.active)
            continue;
        const auto item = ResolveRef(before.reference);
        if (!item)
            continue;
        if (side == 0 && !NativeGrip::IsFirearmOwned(rig.player, side)) {
            H2HandLayout::Hand right;
            const auto& previous = cached.hand[0];
            // One native paired-pistol item can own both hands. Its second
            // physical model root has not been verified: preserve only an
            // already-published, fresh LEFT muzzle for this exact pair.
            // A rifle support hand or a copied right ray is never eligible.
            if (!NativeGrip::IsPistolOwned(rig.player, 0) ||
                !H2HandLayout::ReadHand(image, rig.player, 1, reader, right) ||
                !H2HandLayout::SharedItem(before, right) || ResolveRef(right.reference) != item ||
                Managed(item, owner) != 1 || owner != rig.player || !previous.active ||
                previous.player != owner || previous.weapon != item || GetTickCount() - previous.tick > 100 ||
                !H2HandLayout::ReadHand(image, owner, 0, reader, after) || !after.active ||
                after.reference != before.reference || ResolveRef(after.reference) != item)
                continue;
            copy.hand[0] = previous;
            any = true;
            continue;
        }
        if (!NativeGrip::IsFirearmOwned(rig.player, side) || Managed(item, owner) != static_cast<int>(side) ||
            owner != rig.player || !BuildPoint(owner, item, side, target, ray, nullptr, &tracking, &rig) ||
            !H2HandLayout::ReadHand(image, owner, side, reader, after) || !after.active ||
            before.reference != after.reference || ResolveRef(after.reference) != item)
            continue;
        copy.hand[side] = ray;
        any = true;
    }
    if (!any)
        return false;
    out = copy;
    return true;
}
bool PopTraceEvent(TraceEvent&) {
    return false;
}
} // namespace NativeWeapon
