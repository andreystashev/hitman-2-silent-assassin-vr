#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "native_grip.hpp"
#include "game/player/native_two_hand_math.hpp"
#include "native_weapon_math.hpp"
#include "game/player/native_hands_math.hpp"
#include "native_optic.hpp"
#include "native_weapon_scale.hpp"
#include "native_weapon.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "h2_foregrip_reach.hpp"
#include "game/player/h2_native_aim_pose.hpp"
#include "h2_native_support_math.hpp"
#include "h2_melee_motion.hpp"
#include <cstring>
#include <atomic>
#ifdef H2_FOREGRIP_RIG_FIXTURE
extern "C" HWND WINAPI H2ForegripForeground();
extern "C" DWORD WINAPI H2ForegripWindowProcess(HWND, DWORD*);
#define GetForegroundWindow H2ForegripForeground
#define GetWindowThreadProcessId H2ForegripWindowProcess
#endif
namespace {
using namespace NativeCameraMath;
std::uintptr_t image = 0, owner = 0, supportWeapon = 0;
std::uintptr_t supportBase = 0, supportPrimitive = 0, supportDefinitions = 0;
NativeTwoHandMath::Gesture support;
CameraPose supportPose, rightAuthoredSupport;
bool supportValid = false, rightAuthoredValid = false;
unsigned supportPrimary = 1;
unsigned gripReservation = 0;
bool enabled = true;
float units = 100.f, supportScale = 1.f;
DWORD lastOpticTick = 0, lastRigTick = 0;
std::atomic<DWORD> scopeGripTick{0};
SRWLOCK lock = SRWLOCK_INIT;
NativeGrip::Stats stats;
template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T n = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof value, &n) &&
           n == sizeof value;
}
float SupportFactor(std::uintptr_t item) {
    const float factor = NativeWeaponScale::AppliedFactor(item);
    Vec3 marker;
    return factor != 1.f &&
                   (!H2WeaponScaleMath::ValidScale(factor) || !NativeWeaponScale::Marker(item, marker))
               ? 1.f
               : factor;
}
auto reader = [](auto at, auto& v) { return Read(at, v); };
std::uintptr_t Resolve(std::uint32_t ref) {
    std::uintptr_t engine = 0, db = 0;
    if (!ref || !Read(image + H2ExeProfile::Rva(0x2A8C64), engine) || !Read(engine + 0x98, db))
        return 0;
    using F = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
    return reinterpret_cast<F>(image + H2ExeProfile::Rva(0x24330))(reinterpret_cast<void*>(db), ref);
}
bool Template(std::uintptr_t item, unsigned& hands, char (&name)[64]) {
    std::uint32_t reference = 0;
    std::uintptr_t type = 0, table = 0, get = 0, text = 0;
    return NativeWeaponMath::WeaponClass(item, reader) && Read(item + 0x60, reference) &&
           (type = Resolve(reference)) && Read(type, table) && Read(table + 0x2E4, get) &&
           get == image + H2ExeProfile::Rva(0x73470) && Read(type + 0x5C, hands) && hands >= 1 &&
           hands <= 2 && Read(type + 4, text) && Read(text, name) && std::memchr(name, 0, sizeof name);
}
bool Idle(std::uintptr_t item) {
    unsigned char reload = 1, chamber = 1;
    return Read(item + 0xF1, reload) && !reload && Read(item + 0xF2, chamber) && !chamber;
}
bool HandMethods() {
    // Each adapter is a complete RET4 method, not a guessed vtable slot.
    static const unsigned char left[] = {0x56, 0x8B, 0x74, 0x24, 8,    0x8B, 0xC1, 0x8B, 0x90, 0x0C,
                                         3,    0,    0,    0x8D, 0x88, 0x0C, 3,    0,    0,    0x56,
                                         0x50, 0xFF, 0x52, 8,    0x5E, 0xC2, 4,    0};
    static const unsigned char right[] = {0x56, 0x8B, 0x74, 0x24, 8,    0x8B, 0xC1, 0x8B, 0x90, 0x74,
                                          3,    0,    0,    0x8D, 0x88, 0x74, 3,    0,    0,    0x56,
                                          0x50, 0xFF, 0x52, 8,    0x5E, 0xC2, 4,    0};
    unsigned char bytes[sizeof left]{};
    return Read(image + H2ExeProfile::Rva(0x81140), bytes) &&
           H2ExeProfile::Matches(0x81140, bytes, left, sizeof left) &&
           Read(image + H2ExeProfile::Rva(0x81160), bytes) &&
           H2ExeProfile::Matches(0x81160, bytes, right, sizeof right);
}
void Attach(std::uintptr_t player, unsigned side, std::uint32_t reference) {
    using Method = void(__thiscall*)(void*, std::uint32_t);
    reinterpret_cast<Method>(image + H2ExeProfile::Rva(side ? 0x81160 : 0x81140))(
        reinterpret_cast<void*>(player), reference);
}
bool Transfer(std::uintptr_t player, const H2HandLayout::Hand (&hands)[2], unsigned to) {
    if (!HandMethods())
        return false;
    const unsigned from = 1 - to;
    if (hands[to].active || !hands[from].active)
        return false;
    const auto item = Resolve(hands[from].reference);
    unsigned count = 0;
    char name[64]{};
    std::uintptr_t table = 0, state = 0;
    std::uint32_t itemOwner = 0;
    if (!item || !Template(item, count, name) || !Read(item + 0x64, itemOwner) ||
        Resolve(itemOwner) != player || !Read(item, table) || !Read(table + 0x2AC, state))
        return false;
    const bool melee = NativeGrip::IsMeleeOwned(player, from) &&
                       (count == 1 || H2MeleeMotion::HandWeapon(H2MeleeMotion::Weapon(name)));
    const bool weaponState = state == image + H2ExeProfile::Rva(0x77F50);
    if (!weaponState && (!melee || state != image + H2ExeProfile::Rva(0x746C0)))
        return false;
    if (!melee &&
        (!Idle(item) || (count != 1 && !NativeTwoHandMath::LongGun(true, true, count, name, sizeof name) &&
                         !NativeGrip::IsPistolOwned(player, from))))
        return false;
    // These are the exact H2 ZPlayer->ZIKHAND adapters. They detach/attach the
    // SAME inventory item and preserve the item's native magazine/reserve.
    const auto ref = hands[from].reference;
    Attach(player, from, 0);
    H2HandLayout::Hand now;
    if (!H2HandLayout::ReadHand(image, player, from, reader, now) || now.active)
        return false;
    Attach(player, to, ref);
    if (!H2HandLayout::ReadHand(image, player, to, reader, now) || !now.active || now.reference != ref) {
        if (Resolve(ref) == item)
            Attach(player, from, ref);
        return false;
    }
    using State = bool(__thiscall*)(void*, unsigned, void*);
    if (!melee)
        reinterpret_cast<State>(state)(reinterpret_cast<void*>(item), 2, nullptr);
    reinterpret_cast<State>(state)(reinterpret_cast<void*>(item), 0, nullptr);
    AcquireSRWLockExclusive(&lock);
    ++stats.transfers;
    ReleaseSRWLockExclusive(&lock);
    return true;
}
} // namespace
namespace NativeGrip {
bool TransferHeld(std::uintptr_t player, unsigned from, std::uint32_t reference) {
    if (!enabled || from > 1 || !reference)
        return false;
    if (!image)
        image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t table = 0;
    if (!Read(player, table) || table != image + H2ExeProfile::Rva(0x258b60))
        return false;
    H2HandLayout::Hand hands[2];
    if (!H2HandLayout::ReadHand(image, player, 0, reader, hands[0]) ||
        !H2HandLayout::ReadHand(image, player, 1, reader, hands[1]) || !hands[from].active ||
        hands[from].reference != reference || !Transfer(player, hands, 1 - from))
        return false;
    AcquireSRWLockExclusive(&lock);
    stats.releases += support.Reset();
    supportValid = false;
    stats.support = false;
    ReleaseSRWLockExclusive(&lock);
    return true;
}
bool DetachNpcItem(std::uintptr_t actor, unsigned side, std::uint32_t reference) {
    H2HandLayout::Hand hand;
    if (!image || !actor || !reference || !HandMethods() ||
        !H2HandLayout::ReadHand(image, actor, side, reader, hand) || !hand.active ||
        hand.reference != reference)
        return false;
    Attach(actor, side, 0);
    return H2HandLayout::ReadHand(image, actor, side, reader, hand) && !hand.active;
}
bool SetHandReference(std::uintptr_t player, unsigned side, std::uint32_t reference) {
    if (!image)
        image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t table = 0;
    H2HandLayout::Hand hand;
    if (!Read(player, table) || table != image + H2ExeProfile::Rva(0x258B60) || !HandMethods() ||
        !H2HandLayout::ReadHand(image, player, side, reader, hand) ||
        (reference && (hand.active || !Resolve(reference))))
        return false;
    Attach(player, side, reference);
    return H2HandLayout::ReadHand(image, player, side, reader, hand) &&
           (reference ? hand.active && hand.reference == reference : !hand.active);
}
bool IsFirearmOwned(std::uintptr_t player, unsigned side) {
    if (side > 1)
        return false;
    if (!image)
        image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uint32_t playerVtable = 0, alignRef = 0;
    H2HandLayout::Hand hand;
    if (!Read(player, playerVtable) || playerVtable != image + H2ExeProfile::Rva(0x258B60) ||
        !H2HandLayout::ReadHand(image, player, side, reader, hand) || !hand.active)
        return false;
    const auto item = Resolve(hand.reference);
    unsigned count = 0;
    char name[64]{};
    std::uintptr_t table = 0, target = 0, magazine = 0, align = 0, geometry = 0;
    if (!item || !Template(item, count, name) || !Read(item, table) || !Read(table + 0x304, target) ||
        target != image + H2ExeProfile::Rva(0x76FA0) || !Read(table + 0x338, magazine) ||
        magazine != image + H2ExeProfile::Rva(0x76F10) || !Read(item + 0xAB, alignRef) || !alignRef ||
        !(align = Resolve(alignRef)) || !Read(align + 8, geometry) || !geometry)
        return false;
    if (!FirearmTemplateName(name, sizeof name))
        return false;
    return H2HandLayout::OwnedHand(image, player, item, reader, Resolve) == static_cast<int>(side);
}
bool IsScopedFirearmOwned(std::uintptr_t player, unsigned side) {
    if (side != 1 || !IsFirearmOwned(player, side))
        return false;
    H2HandLayout::Hand hand;
    std::uint32_t ref = 0;
    std::uintptr_t item = 0, type = 0, table = 0, get = 0;
    unsigned char scoped = 0;
    return H2HandLayout::ReadHand(image, player, side, reader, hand) && hand.active &&
           (item = Resolve(hand.reference)) && Read(item + 0x60, ref) && (type = Resolve(ref)) &&
           Read(type, table) && Read(table + 0x30C, get) && get == image + H2ExeProfile::Rva(0x75600) &&
           Read(type + 0xE2, scoped) && scoped == 1;
}
bool IsPistolOwned(std::uintptr_t player, unsigned side) {
    H2HandLayout::Hand hand, other;
    unsigned count = 0;
    char name[64]{};
    const bool owned = IsFirearmOwned(player, side);
    // A native paired-pistol item can be referenced by both ZIKHANDs; the
    // generic OwnedHand deliberately resolves that shared item to the right.
    const bool sharedLeft = side == 0 && !owned && H2HandLayout::ReadHand(image, player, 0, reader, hand) &&
                            H2HandLayout::ReadHand(image, player, 1, reader, other) &&
                            H2HandLayout::SharedItem(hand, other) && IsFirearmOwned(player, 1);
    return (owned || sharedLeft) && H2HandLayout::ReadHand(image, player, side, reader, hand) &&
           hand.active && Template(Resolve(hand.reference), count, name) &&
           std::strncmp(name, "Gun", 3) == 0 && name[3] >= 'A' && name[3] <= 'Z';
}
bool IsLongGunOwned(std::uintptr_t player) {
    H2HandLayout::Hand hand;
    unsigned count = 0;
    char name[64]{};
    return IsFirearmOwned(player, 1) && H2HandLayout::ReadHand(image, player, 1, reader, hand) &&
           hand.active && Template(Resolve(hand.reference), count, name) &&
           NativeTwoHandMath::LongGun(true, true, count, name, sizeof name);
}
bool IsMeleeOwned(std::uintptr_t player, unsigned side) {
    if (side > 1)
        return false;
    if (!image)
        image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t table = 0;
    H2HandLayout::Hand hand, again;
    unsigned count = 0;
    char name[64]{};
    if (!Read(player, table) || table != image + H2ExeProfile::Rva(0x258b60) ||
        !H2HandLayout::ReadHand(image, player, side, reader, hand) || !hand.active)
        return false;
    const auto item = Resolve(hand.reference);
    constexpr char prefix[] = "CloseCombat";
    constexpr auto length = sizeof prefix - 1;
    return item && Template(item, count, name) && !std::strncmp(name, prefix, length) &&
           name[length] >= 'A' && name[length] <= 'Z' &&
           H2HandLayout::ReadHand(image, player, side, reader, again) && again.active &&
           again.reference == hand.reference && Resolve(again.reference) == item;
}
float UnitsPerMetre() {
    return units;
}
void Configure(bool value, float scale) {
    scopeGripTick = 0;
    enabled = value;
    units = std::isfinite(scale) && scale > 0 ? scale : 100.f;
    Suspend();
}
void Constrain(std::uintptr_t player, const CameraPose& root, const H2Skeleton::Metadata& metadata,
               const NativeRigMath::Bone* authored, NativeHands::VisualTargets& targets) {
    if (!enabled)
        return;
    if (!image)
        image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    if (foreground != GetCurrentProcessId() || !targets.active[0] || !targets.active[1]) {
        Suspend();
        return;
    }
    AcquireSRWLockExclusive(&lock);
    if (owner != player) {
        support.Reset();
        supportValid = rightAuthoredValid = false;
        owner = player;
        gripReservation = 0;
    }
    H2HandLayout::Hand hands[2];
    if (!H2HandLayout::ReadHand(image, player, 0, reader, hands[0]) ||
        !H2HandLayout::ReadHand(image, player, 1, reader, hands[1])) {
        support.Reset();
        stats.support = false;
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    const unsigned primary = hands[1].active ? 1 : 0, free = 1 - primary;
    const auto item = hands[primary].active ? Resolve(hands[primary].reference) : 0;
    unsigned count = 0;
    char name[64]{};
    const bool longGun = item && Template(item, count, name) &&
                         NativeTwoHandMath::LongGun(true, true, count, name, sizeof name) &&
                         (!hands[free].active || hands[free].reference == hands[primary].reference);
    const float factor = longGun ? SupportFactor(item) : 1.f;
    const bool changedWeapon = supportWeapon != item || supportScale != factor ||
                               supportBase != metadata.base || supportPrimitive != metadata.primitive ||
                               supportDefinitions != metadata.definitions;
    if (changedWeapon)
        rightAuthoredValid = false;
    if (changedWeapon || supportPrimary != primary) {
        stats.releases += support.Reset();
        supportWeapon = item;
        supportPrimary = primary;
        supportScale = factor;
        supportValid = false;
        supportBase = metadata.base;
        supportPrimitive = metadata.primitive;
        supportDefinitions = metadata.definitions;
        stats.nativeSource = false;
        stats.sourceDifferenceCm = 0.f;
    }
    CameraPose stock{};
    const bool haveStock = longGun && NativeTwoHandMath::StockSupport(name, primary, units, stock);
    const auto left = metadata.Find("LEFT_HAND"), right = metadata.Find("RIGHT_HAND");
    if (longGun && primary && !(support.active && !rightAuthoredValid) && Idle(item) &&
        left < metadata.count && right < metadata.count) {
        // Relative native bones already share model space. A world-space
        // roundtrip would lose socket precision far from the mission origin.
        const CameraPose leftPose{authored[left].basis, authored[left].position},
            rightPose{authored[right].basis, authored[right].position};
        const auto posedSupport = NativeRigMath::ToModel(rightPose, leftPose);
        auto authoredSupport = posedSupport;
        CameraPose nativeClavicles[2];
        bool corrected = false;
        const bool nativeAvailable = H2NativeAimPose::GetNativeClavicles(player, metadata, targets.stereoPair,
                                                                         nativeClavicles, &corrected);
        const bool sourceValid =
            !corrected || (nativeAvailable && H2NativeSupportMath::Recover(metadata, authored,
                                                                           nativeClavicles, authoredSupport));
        // D3D's body fix has already replaced each clavicle here. Recover the
        // weapon animation's original relation in a copy; keep the live body.
        // During its native transition, retain only a prior verified socket
        // for this exact weapon/outfit, never sample the corrected arm pose.
        if (sourceValid && (!haveStock || NativeTwoHandMath::MatchesStock(authoredSupport, stock, units)) &&
            NativeGrip::UpdateAuthoredSupport(supportPose, supportValid, authoredSupport, units,
                                              support.active, supportScale)) {
            rightAuthoredSupport = authoredSupport;
            rightAuthoredValid = true;
            stats.nativeSource = corrected;
            stats.nativeSocket = authoredSupport.position;
            stats.posedSocket = posedSupport.position;
            stats.sourceDifferenceCm =
                NativeArmMath::Length(Subtract(authoredSupport.position, posedSupport.position)) * 100.f /
                units;
            if (corrected)
                ++stats.nativeSourceFrames;
        } else if (corrected)
            ++stats.nativeSourceUnavailable;
    }
    if (longGun && !supportValid) {
        if (haveStock)
            NativeGrip::UpdateAuthoredSupport(supportPose, supportValid, stock, units, false, supportScale);
        else if (!primary && rightAuthoredValid)
            NativeGrip::UpdateAuthoredSupport(supportPose, supportValid,
                                              NativeTwoHandMath::MirrorSupport(rightAuthoredSupport), units,
                                              false, supportScale);
    }
    NativeTwoHandMath::Sample sample;
    sample.player = player;
    sample.weapon = longGun ? item : 0;
    sample.allowed = longGun;
    sample.tick = targets.tick;
    sample.primary = primary;
    sample.grip = gripReservation & (1u << free) ? 0.f : targets.grip[free];
    sample.hand[0] = targets.pose[free];
    sample.hand[1] = targets.pose[primary];
    sample.supportValid = supportValid;
    sample.support = supportPose;
    NativeCameraMath::Vec3 action;
    if (longGun && supportValid && !support.active && NativeWeapon::ForegripAction(player, primary, action)) {
        sample.approach =
            NativeTwoHandMath::ClearAction(sample.support, sample.hand[1], action, units).position;
        sample.useApproach = true;
    }
    auto result = support.Tick({units, .30f, NativeTwoHandMath::CaptureRadius, supportScale}, sample);
    if (result.active) {
        NativeArmMath::Joints reach[2];
        bool valid = true;
        for (unsigned side = 0; side < 2; ++side) {
            const auto upper = metadata.Find(side ? "RIGHT_UPPER_ARM" : "LEFT_UPPER_ARM");
            const auto lower = metadata.Find(side ? "RIGHT_FOREARM" : "LEFT_FOREARM");
            const auto wrist = metadata.Find(side ? "RIGHT_HAND" : "LEFT_HAND");
            if (upper >= metadata.count || lower >= metadata.count || wrist >= metadata.count) {
                valid = false;
                break;
            }
            reach[side == primary ? 1 : 0] = {NativeRigMath::ToWorld(root, authored[upper]).position,
                                              NativeRigMath::ToWorld(root, authored[lower]).position,
                                              NativeRigMath::ToWorld(root, authored[wrist]).position};
        }
        if (valid && H2ForegripReach::Constrain(reach, result.hand)) {
            targets.pose[free] = result.hand[0];
            targets.pose[primary] = result.hand[1];
        } else {
            result.released = support.Reset();
            result.active = result.captured = false;
            result.rejected = true;
        }
    }
    stats.support = result.active;
    stats.captures += result.captured;
    stats.releases += result.released;
    stats.rejected += result.rejected;
    ReleaseSRWLockExclusive(&lock);
}
bool SupportSocket(std::uintptr_t player, CameraPose& socket, unsigned* primary) {
    AcquireSRWLockShared(&lock);
    const bool valid = support.active && supportValid && owner == player && support.player == player &&
                       support.weapon == supportWeapon;
    if (valid) {
        socket = support.capturedSupport;
        if (primary)
            *primary = supportPrimary;
    }
    ReleaseSRWLockShared(&lock);
    return valid;
}
bool ForegripInReach(std::uintptr_t player, const NativeHands::VisualTargets& targets, unsigned free) {
    if (free > 1)
        return false;
    const unsigned primary = 1 - free;
    AcquireSRWLockShared(&lock);
    const auto span = Subtract(targets.pose[free].position, targets.pose[primary].position);
    const auto separation = Dot(span, span);
    auto anchor = supportPose;
    Vec3 action;
    if (NativeWeapon::ForegripAction(player, primary, action))
        anchor = NativeTwoHandMath::ClearAction(anchor, targets.pose[primary], action, units);
    const float distance = NativeTwoHandMath::SupportDistance(span, targets.pose[primary],
                                                              supportPose.position, anchor.position, units);
    const bool valid = owner == player && supportWeapon && supportPrimary == primary && supportValid &&
                       targets.active[0] && targets.active[1] && separation >= .0144f * units * units &&
                       separation <= .64f * units * units &&
                       (support.active || distance <= NativeTwoHandMath::CaptureRadius);
    ReleaseSRWLockShared(&lock);
    return valid;
}
void Tick(std::uintptr_t player, bool allowed, unsigned reservedGrip) {
    if (!enabled)
        return;
    if (NativeOptic::Current(player) == NativeOptic::Mode::Rifle) {
        lastOpticTick = GetTickCount();
        return;
    }
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    NativeHands::VisualTargets targets;
    if (foreground != GetCurrentProcessId()) {
        scopeGripTick = 0;
        Suspend();
        return;
    }
    if (!allowed) {
        Suspend();
        return;
    }
    if (!NativeHands::GetVisualTargets(targets) || targets.player != player || !targets.active[0] ||
        !targets.active[1]) {
        // The first player update after ScopeExit precedes the first normal
        // camera/rig draw. Keep an existing hold for that bounded transition,
        // while still revoking it immediately on invalid physical tracking.
        Hands::TrackingFrame tracking;
        const auto last = lastOpticTick ? lastOpticTick : lastRigTick;
        if (last && GetTickCount() - last <= 150 && NativeHands::ReadTracking(tracking)) {
            const auto now = GetTickCount();
            CameraPose socket;
            unsigned primary = 1;
            if (Hands::Fresh(tracking.head, now) && Hands::Fresh(tracking.hands[0].pose, now) &&
                Hands::Fresh(tracking.hands[1].pose, now) && SupportSocket(player, socket, &primary) &&
                tracking.hands[1 - primary].inputValid && tracking.hands[1 - primary].grip > .25f)
                return;
        }
        Suspend();
        return;
    }
    lastRigTick = GetTickCount();
    lastOpticTick = 0;
    if (!image)
        image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    AcquireSRWLockExclusive(&lock);
    if (owner != player) {
        owner = player;
        support.Reset();
        supportValid = rightAuthoredValid = false;
    }
    gripReservation = reservedGrip;
    ReleaseSRWLockExclusive(&lock);
}
bool ControllerRotation(std::uintptr_t player, std::uintptr_t item, const Hands::TrackingFrame& tracking,
                        float* rows, float* previousRows, bool* changed, bool commit, unsigned primary,
                        bool* supported) {
    const auto now = GetTickCount();
    if (changed)
        *changed = false;
    if (supported)
        *supported = false;
    if (!rows || primary > 1 || !Hands::Fresh(tracking.hands[primary].pose, now))
        return false;
    const unsigned free = 1 - primary;
    const auto* raw = tracking.hands[primary].pose.rotation;
    std::memcpy(rows, raw, 9 * sizeof(float));
    const float factor = SupportFactor(item);
    AcquireSRWLockExclusive(&lock);
    if (supportPrimary != primary) {
        ReleaseSRWLockExclusive(&lock);
        return true;
    }
    NativeTwoHandMath::Sample sample;
    sample.player = player;
    sample.weapon = item;
    sample.support = support.active ? support.capturedSupport : supportPose;
    sample.supportValid = supportValid && owner == player && supportWeapon == item && supportScale == factor;
    sample.allowed = sample.supportValid && tracking.hands[0].inputValid && tracking.hands[1].inputValid &&
                     Hands::Fresh(tracking.hands[free].pose, now);
    sample.primary = primary;
    sample.tick = now;
    sample.grip = gripReservation & (1u << free) ? 0.f : tracking.hands[free].grip;
    const Vec3 head{tracking.head.position[0], tracking.head.position[1], tracking.head.position[2]};
    for (unsigned h = 0; h < 2 && sample.allowed; ++h) {
        const auto& pose = tracking.hands[h].pose;
        sample.allowed = NativeHandsMath::ControllerTarget(
            {}, {}, {}, pose.rotation, {pose.position[0], pose.position[1], pose.position[2]}, head, h, units,
            2.f, sample.hand[h == primary ? 1 : 0]);
    }
    NativeTwoHandMath::RotationTransition transition;
    if (NativeTwoHandMath::TrackingRotation(support,
                                            {units, .30f, NativeTwoHandMath::CaptureRadius, supportScale},
                                            sample, raw, commit, transition)) {
        if (supported)
            *supported = transition.result.active;
        std::memcpy(rows, transition.after, sizeof transition.after);
        if (previousRows)
            std::memcpy(previousRows, transition.before, sizeof transition.before);
        if (changed)
            *changed = transition.changed;
        if (commit) {
            scopeGripTick = transition.result.active ? now : 0;
            stats.support = transition.result.active;
            stats.captures += transition.result.captured;
            stats.releases += transition.result.released;
            stats.rejected += transition.result.rejected;
        }
    }
    ReleaseSRWLockExclusive(&lock);
    return true;
}
void Suspend() {
    AcquireSRWLockExclusive(&lock);
    // ScopeCamera can invalidate the normal rig before its first update.
    // The committed optical sample owns the grip across this short gap.
    // Optical updates still consume a release or lost tracking immediately.
    const auto committed = scopeGripTick.load();
    if (committed && support.active && GetTickCount() - committed <= NativeOptic::RifleEntryWindowMs) {
        // Loading a native scope can take much longer than one render
        // frame. Beyond the first transition tick require fresh input.
        Hands::TrackingFrame tracking;
        const bool immediate = GetTickCount() - committed <= 100;
        const auto& hand = tracking.hands[1 - supportPrimary];
        if (immediate || (NativeHands::ReadTracking(tracking) && tracking.present && tracking.mounted &&
                          hand.inputValid && hand.grip > .25f && Hands::Fresh(hand.pose, GetTickCount()))) {
            ReleaseSRWLockExclusive(&lock);
            return;
        }
    }
    scopeGripTick = 0;
    stats.releases += support.Reset();
    stats.support = false;
    gripReservation = 0;
    lastOpticTick = lastRigTick = 0;
    supportValid = rightAuthoredValid = false;
    supportScale = 1.f;
    supportWeapon = owner = 0;
    supportBase = supportPrimitive = supportDefinitions = 0;
    stats.nativeSource = false;
    ReleaseSRWLockExclusive(&lock);
}
Stats Snapshot() {
    AcquireSRWLockShared(&lock);
    const auto copy = stats;
    ReleaseSRWLockShared(&lock);
    return copy;
}
} // namespace NativeGrip
#ifdef H2_FOREGRIP_RIG_FIXTURE
extern "C" void H2ForegripFixtureImage(std::uintptr_t value) {
    image = value;
}
#endif
