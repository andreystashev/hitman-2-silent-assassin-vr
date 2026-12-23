#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace H2WeaponSight {
// Use the same storage decision as the wheel and both shoulder slots.
// An opening animation can temporarily place a loadout weapon in a hand
// before the VR player has taken it.
enum class StorageSize { Unknown, Small, Large };
// A bulky prop can occupy a shoulder without being a weapon.
inline bool VisibleCandidate(bool weapon, bool hand, StorageSize size) {
    return weapon && (hand || size != StorageSize::Small);
}
// The actor's aiming state is independent of the weapon-type query.
inline bool EndWeaponAim(bool releasedWeapon, bool firearmStillHeld, unsigned targetActive, unsigned aiming) {
    return releasedWeapon && !firearmStillHeld && targetActive <= 1 && aiming <= 1 &&
           (targetActive || aiming);
}
inline bool HideOnEntry(StorageSize size, unsigned state, bool inHand) {
    return size == StorageSize::Small && !inHand && state <= 2;
}
inline bool PendingStow(StorageSize size, bool starting, bool tracked) {
    return size == StorageSize::Small && starting && !tracked;
}
// Script weapon categories are independent from the template's storage
// size. For example a concealable SMG and a rifle share category 3.
inline unsigned Category(std::string_view model) {
    const auto starts = [&](std::string_view prefix) { return model.substr(0, prefix.size()) == prefix; };
    if (starts("CloseCombat"))
        return 1;
    if (starts("Gun"))
        return 2;
    if (starts("Sub") || starts("Smg") || starts("SMG") || starts("Rifle"))
        return 3;
    return 4;
}

struct Carry {
    unsigned category = 0;
    bool permitted = true;
    bool filteredHand = false;
    bool visibleHand = false;
    bool verifiedHands = false;

    // A cached result for a previously held weapon must not survive a
    // drop or a switch to a prop. Keep stock detail for a real weapon.
    bool UseNativeHands() const { return !filteredHand && (!verifiedHands || visibleHand); }

    // An inventory preview can temporarily occupy a native hand. A
    // confirmed grip, including a sidearm, is in plain sight.
    template <class Check>
    void Include(bool hand, bool stored, bool large, unsigned kind, std::uintptr_t model, Check allowed) {
        if (stored && !large) {
            filteredHand |= hand;
            return;
        }
        if (!hand && !stored)
            return;
        visibleHand |= hand;
        category = std::max(category, kind);
        if (permitted)
            permitted = allowed(model);
    }
    unsigned VisibleType(unsigned original) const {
        return UseNativeHands() ? std::max(original, category) : category;
    }
    bool MatchesDisguise(bool original) const { return permitted && (original || !UseNativeHands()); }
};
} // namespace H2WeaponSight
