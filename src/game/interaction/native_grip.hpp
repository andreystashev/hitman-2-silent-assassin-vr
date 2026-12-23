#pragma once
#include "game/player/native_hands.hpp"
#include "game/player/native_rig_math.hpp"
#include "game/player/native_two_hand_math.hpp"
#include "h2_weapon_scale_math.hpp"
#include "game/player/h2_skeleton.hpp"
namespace NativeGrip {
struct Stats {
    bool support = false, nativeSource = false;
    unsigned transfers = 0, captures = 0, releases = 0, rejected = 0;
    std::uint64_t nativeSourceFrames = 0, nativeSourceUnavailable = 0;
    NativeCameraMath::Vec3 nativeSocket{}, posedSocket{};
    float sourceDifferenceCm = 0.f;
};
inline bool FirearmTemplateName(const char* name, std::size_t bytes) {
    if (!name || !bytes || bytes > 64 || !std::memchr(name, 0, bytes))
        return false;
    const auto length = std::strlen(name);
    for (const char* prefix : {"Gun", "Smg", "Rifle", "Shotgun"}) {
        const auto count = std::strlen(prefix);
        if (length > count && !std::memcmp(name, prefix, count) && name[count] >= 'A' && name[count] <= 'Z')
            return true;
    }
    return false;
}
// Native idle/equip animation can change the actual support socket while the
// grip stays held. Keep following each verified pose as the pre-scale path did;
// an invalid candidate leaves the last confirmed socket available to optics.
inline bool UpdateAuthoredSupport(NativeCameraMath::CameraPose& current, bool& valid,
                                  const NativeCameraMath::CameraPose& candidate, float units, bool,
                                  float factor = 1.f) {
    if (!NativeTwoHandMath::ValidSupport(candidate, units))
        return false;
    auto scaled = candidate;
    if (!H2WeaponScaleMath::ScaleLocal(candidate.position, factor, scaled.position) ||
        !NativeTwoHandMath::ValidScaledSupport(scaled, units, factor))
        return false;
    current = scaled;
    valid = true;
    return true;
}
// True only for the exact owned firearm, never a held tool or support hand.
bool IsFirearmOwned(std::uintptr_t player, unsigned side);
// Owned, validated Gun* native firearm template (including paired pistols).
bool IsPistolOwned(std::uintptr_t player, unsigned side);
// Exact active CloseCombat* native weapon, including either independently held hand.
bool IsMeleeOwned(std::uintptr_t player, unsigned side);
bool IsLongGunOwned(std::uintptr_t player);
// Same verified H2 scope-capability marker used by NativeOptic.
bool IsScopedFirearmOwned(std::uintptr_t player, unsigned side);
float UnitsPerMetre();
// The caller verifies the NPC's class and ownership before detaching.
bool DetachNpcItem(std::uintptr_t actor, unsigned side, std::uint32_t reference);
bool SetHandReference(std::uintptr_t player, unsigned side, std::uint32_t reference);
bool TransferHeld(std::uintptr_t player, unsigned from, std::uint32_t reference);
void Configure(bool enabled, float unitsPerMetre);
void Constrain(std::uintptr_t player, const NativeCameraMath::CameraPose& root,
               const H2Skeleton::Metadata& metadata, const NativeRigMath::Bone* authored,
               NativeHands::VisualTargets& targets);
// Exact model-space socket for the currently constrained two-hand hold.
bool SupportSocket(std::uintptr_t player, NativeCameraMath::CameraPose& socket, unsigned* primary = nullptr);
bool ForegripInReach(std::uintptr_t player, const NativeHands::VisualTargets& targets, unsigned free = 0);
void Suspend();
void Tick(std::uintptr_t player, bool allowed, unsigned reservedGrip = 0);
// Use the native foregrip in the mono view. A non-committing probe cannot
// consume a grip edge before the optical camera applies it.
bool ControllerRotation(std::uintptr_t player, std::uintptr_t item, const Hands::TrackingFrame& tracking,
                        float* rows, float* previousRows = nullptr, bool* changed = nullptr,
                        bool commit = true, unsigned primary = 1, bool* supported = nullptr);
Stats Snapshot();
} // namespace NativeGrip
