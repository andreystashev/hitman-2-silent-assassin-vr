#pragma once
#include "shared/h2_exe_profile.hpp"
#include <cstdint>
#include "native_rig_math.hpp"

// H2 1.01 actions are owned by the active controller at player+1F5, not by
// Contracts' player+22D. Keep this predicate read-only and type/owner checked.
namespace H2AnimationState {
struct Ownership {
    unsigned hands = 0;
    std::uint32_t kind = 0;
    bool dualReload = false;
};
// Chamber/bolt cycling animates the weapon; the physical weapon hand keeps
// its tracked wrist. Genuine reload/melee continues to own native arms.
inline bool TrackChamberWrist(const Ownership& state, unsigned side, bool firearm) {
    return side < 2 && firearm && !state.dualReload &&
           ((state.kind == 0xEu && side == 1) || (state.kind == 0xFu && side == 0)) &&
           state.hands == (1u << side);
}
// A validated scope-capable right-hand firearm uses the full native reload
// clip so the weapon can move away from the face after scope exit.
inline bool NativeScopedReload(const Ownership& state, bool scopedFirearm) {
    return scopedFirearm && state.hands == 3 && state.kind == 0xDu && !state.dualReload;
}
// H2 base kind C can run the left firearm's original clip while a distinct
// firearm remains independently controlled by the right hand.
inline bool IndependentLeftReload(const Ownership& state, bool leftActive, std::uint32_t leftRef,
                                  bool rightActive, std::uint32_t rightRef, bool leftFirearm) {
    return state.hands == 3 && state.kind == 0xCu && !state.dualReload && leftFirearm && leftActive &&
           rightActive && leftRef && rightRef && leftRef != rightRef;
}
inline bool IndependentRightReload(const Ownership& state, bool leftActive, std::uint32_t leftRef,
                                   bool rightActive, std::uint32_t rightRef, bool rightFirearm) {
    return state.hands == 3 && state.kind == 0xDu && !state.dualReload && rightFirearm && leftActive &&
           rightActive && leftRef && rightRef && leftRef != rightRef;
}
// Transform the authored support wrist from the native weapon wrist into the
// solved VR weapon wrist. Animation time and all local finger poses stay native.
inline bool RebaseSupport(const NativeCameraMath::CameraPose& authoredWeapon,
                          const NativeCameraMath::CameraPose& trackedWeapon,
                          const NativeCameraMath::CameraPose& authoredSupport,
                          NativeCameraMath::CameraPose& result) {
    using namespace NativeCameraMath;
    if (!ValidatePose(authoredWeapon, .05f) || !ValidatePose(trackedWeapon, .05f) ||
        !ValidatePose(authoredSupport, .05f))
        return false;
    const auto local = NativeRigMath::ToModel(authoredWeapon, authoredSupport);
    const auto next = NativeRigMath::ToWorld(trackedWeapon, {local.basis, local.position});
    if (!ValidatePose(next, .05f))
        return false;
    result = next;
    return true;
}
inline bool SingleReloadItem(unsigned side, bool leftActive, std::uint32_t leftReference, bool rightActive,
                             std::uint32_t rightReference) {
    if (side > 1)
        return false;
    const bool own = side ? rightActive : leftActive, other = side ? leftActive : rightActive;
    const auto item = side ? rightReference : leftReference,
               otherItem = side ? leftReference : rightReference;
    return own && item && (!other || otherItem == item);
}
struct Arm {
    unsigned upper = 0, lower = 0, wrist = 0;
};
// One-weapon reload: solve the physical weapon hand first, then solve the
// supporting native animated hand relative to the ACTUAL clamped weapon hand.
// On any failure the caller's output is unchanged and native animation wins.
inline bool SolveReload(const NativeRigMath::Bone* authored, const std::uint32_t* parents, unsigned count,
                        const Arm (&arms)[2], unsigned weaponSide, const NativeCameraMath::CameraPose& target,
                        NativeRigMath::Bone* output) {
    using namespace NativeCameraMath;
    using namespace NativeRigMath;
    if (!authored || !parents || !output || weaponSide > 1 || !count || count > MaximumBones)
        return false;
    const unsigned supportSide = 1 - weaponSide;
    const auto weapon = arms[weaponSide], support = arms[supportSide];
    if (weapon.wrist >= count || support.wrist >= count)
        return false;
    const CameraPose sourceWeapon{authored[weapon.wrist].basis, authored[weapon.wrist].position};
    const CameraPose sourceSupport{authored[support.wrist].basis, authored[support.wrist].position};
    std::array<Bone, MaximumBones> first{}, second{};
    Result weaponResult, supportResult;
    const Vec3 weaponPole{weaponSide ? -.75f : .75f, -.7f, .45f};
    const Vec3 supportPole{supportSide ? -.75f : .75f, -.7f, .45f};
    if (!SolveArm(authored, parents, count, weapon.upper, weapon.lower, weapon.wrist, target, weaponPole,
                  first.data(), weaponResult))
        return false;
    const CameraPose actualWeapon{first[weapon.wrist].basis, first[weapon.wrist].position};
    CameraPose supportTarget;
    if (!RebaseSupport(sourceWeapon, actualWeapon, sourceSupport, supportTarget) ||
        !SolveArm(first.data(), parents, count, support.upper, support.lower, support.wrist, supportTarget,
                  supportPole, second.data(), supportResult))
        return false;
    std::memcpy(output, second.data(), count * sizeof(Bone));
    return true;
}
// Native H2 strike actions enqueue ZHM animation playback in player+18; the
// action can finish while its authored animation is still active. The H2
// list stores its link 120 bytes after the playback object (factory 7EE20,
// allocator 1AF100, iterator 1AF350). Only exact clips used by confirmed
// player strike factories are recognised, never a timer or a generic clip.
template <class Read>
bool CaptureMeleeTail(std::uintptr_t image, std::uintptr_t player, Read read, Ownership& out) {
    std::uintptr_t vt = 0, controller = 0, action = 0, list = 0, listVt = 0, node = 0;
    std::uint32_t stride = 0;
    if (!image || !player || !read(player, vt) || vt != image + H2ExeProfile::Rva(0x258B60) ||
        !read(player + 0x1F5, controller) || !controller || !read(controller, action) || action ||
        !read(player + 0x18, list) || !list || !read(list, listVt) ||
        listVt != image + H2ExeProfile::Rva(0x23B4B0) || !read(list + 0x18, stride) || stride != 33 ||
        !read(list + 0x1C, node))
        return false;
    if (!node)
        return false;
    // 51BDDF/51BE07/51BE17 select Punch_Gun, Punch_Rifle_Close and
    // Punch_Rifle_01 respectively for the same native strike action.
    constexpr unsigned offsets[] = {0xDC0, 0xDC4, 0xDD4, 0xDD8, 0xDDC, 0xDE4, 0xE54, 0xE64, 0xE6C};
    std::uintptr_t knownClips[sizeof(offsets) / sizeof(offsets[0])]{};
    for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i)
        if (!read(player + offsets[i], knownClips[i]))
            return false;
    for (unsigned n = 0; node && n < 32; ++n) {
        if (node < 120)
            return false;
        const auto playback = node - 120;
        std::uintptr_t next = 0, clip = 0;
        if (!read(node + 4, next) || !read(playback + 0x70, clip))
            return false;
        unsigned matched = 0;
        if (clip)
            for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i)
                if (clip == knownClips[i]) {
                    matched = offsets[i];
                    break;
                }
        if (matched) {
            std::uintptr_t owner = 0;
            std::uint32_t state = 0;
            if (!read(playback + 0x74, owner) || !read(playback + 0x44, state))
                return false;
            if (owner == player && state > 0 && state < 0x80000000u) {
                std::uintptr_t againList = 0, againController = 0, againAction = 0, againOwner = 0,
                               againClip = 0, againKnown = 0, againNext = 0;
                std::uint32_t againState = 0;
                if (!read(player + 0x18, againList) || againList != list ||
                    !read(player + 0x1F5, againController) || againController != controller ||
                    !read(controller, againAction) || againAction || !read(node + 4, againNext) ||
                    againNext != next || !read(playback + 0x74, againOwner) || againOwner != player ||
                    !read(playback + 0x70, againClip) || againClip != clip ||
                    !read(player + matched, againKnown) || againKnown != clip ||
                    !read(playback + 0x44, againState) || againState != state)
                    return false;
                out = {3u, 0x10000017u, false};
                return true;
            }
        }
        if (next == node)
            return false;
        node = next;
    }
    return false;
}
template <class Read> bool Capture(std::uintptr_t image, std::uintptr_t player, Read read, Ownership& out) {
    std::uintptr_t playerVtable = 0, controller = 0, action = 0, table = 0, owner = 0, hand = 0;
    std::uint32_t kind = 0;
    if (!image || !player || !read(player, playerVtable) ||
        playerVtable != image + H2ExeProfile::Rva(0x258B60) || !read(player + 0x1F5, controller) ||
        !controller || !read(controller, action) || !action || !read(action, table) ||
        !read(action + 4, kind))
        return false;
    const bool knife = table == image + H2ExeProfile::Rva(0x259274) && kind == 0x10000007u;
    const bool impact =
        (table == image + H2ExeProfile::Rva(0x259580) || table == image + H2ExeProfile::Rva(0x2595C0)) &&
        kind == 0x10000017u;
    // 51BD3F/51BE2B construct two distinct kind-1 strike actions. The
    // weapon variant stores player at +0C and native animation at +10;
    // the unarmed variant stores player at +08 and animation at +0C.
    // Kind alone is shared, so accept only the exact player-owned clips.
    const bool firearmStrike = table == image + H2ExeProfile::Rva(0x2591F0) && kind == 0x10000001u;
    const bool fistStrike = table == image + H2ExeProfile::Rva(0x2591C8) && kind == 0x10000001u;
    const bool melee = knife || impact || firearmStrike || fistStrike;
    const unsigned ownerOffset = knife ? 0x10 : firearmStrike ? 0x0C : 8;
    if (!read(action + ownerOffset, owner) || owner != player || (!melee && !read(action + 0xC, hand)))
        return false;
    std::uintptr_t strikeClip = 0;
    unsigned strikeClipOffset = 0;
    if (firearmStrike || fistStrike) {
        if (!read(action + (firearmStrike ? 0x10 : 0x0C), strikeClip) || !strikeClip)
            return false;
        constexpr unsigned weaponClips[] = {0xDD8, 0xDDC, 0xDE4};
        const unsigned fistClips[] = {0xDD4};
        const unsigned* offsets = firearmStrike ? weaponClips : fistClips;
        const unsigned count = firearmStrike ? 3u : 1u;
        for (unsigned i = 0; i < count; ++i) {
            std::uintptr_t expected = 0;
            if (!read(player + offsets[i], expected))
                return false;
            if (strikeClip == expected) {
                strikeClipOffset = offsets[i];
                break;
            }
        }
        if (!strikeClipOffset)
            return false;
    }
    // H2 player factory 0x517480 selects 0x525440 for dual-pistol reload;
    // that derived class uses vtable 0x65932C with base owner/hand fields.
    const bool dualReload = table == image + H2ExeProfile::Rva(0x25932C) &&
                            (kind == 0xC || kind == 0xD || kind == 0x1000000Au) &&
                            hand == player + (kind == 0xC ? 0x30C : 0x374);
    const bool reload =
        dualReload || (table == image + H2ExeProfile::Rva(0x24B430) && (kind == 0xC || kind == 0xD) &&
                       hand == player + (kind == 0xC ? 0x30C : 0x374));
    const bool chamber = table == image + H2ExeProfile::Rva(0x24B460) && (kind == 0xE || kind == 0xF) &&
                         hand == player + (kind == 0xF ? 0x30C : 0x374);
    if (!reload && !chamber && !melee)
        return false;
    std::uintptr_t againController = 0, againAction = 0, againTable = 0, againOwner = 0, againHand = 0,
                   againClip = 0, againKnown = 0;
    std::uint32_t againKind = 0;
    if (!read(player + 0x1F5, againController) || againController != controller ||
        !read(controller, againAction) || againAction != action || !read(action, againTable) ||
        againTable != table || !read(action + 4, againKind) || againKind != kind ||
        !read(action + ownerOffset, againOwner) || againOwner != owner ||
        (!melee && (!read(action + 0xC, againHand) || againHand != hand)) ||
        (strikeClipOffset &&
         (!read(action + (firearmStrike ? 0x10 : 0x0C), againClip) || againClip != strikeClip ||
          !read(player + strikeClipOffset, againKnown) || againKnown != strikeClip)))
        return false;
    // Native reload clips can animate the supporting hand as well as the
    // weapon hand. Chamber-only actions retain the bound hand individually.
    out = {(reload || melee) ? 3u : (kind == 0xF ? 1u : 2u), kind, dualReload};
    return true;
}
} // namespace H2AnimationState
