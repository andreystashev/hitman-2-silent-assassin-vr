#pragma once
#include "h2_weapon_grip_fingers.hpp"

// Idle melee animations can leave the native fingers fully open even though
// ZIKHAND already attaches the knife/club to the wrist. Close only the fingers;
// the original wrist, knuckles and item attachment remain the game's pose.
namespace H2MeleeGripFingers {
using namespace H2WeaponGripFingers;
struct Cache {
    std::uint32_t reference = 0;
    unsigned side = 2;
    H2WeaponGripFingers::Cache pose;
};
inline bool Apply(Cache& cache, std::uintptr_t player, std::uint32_t reference, unsigned side,
                  bool meleeOwned, bool animationOwned, const Bone* authored, Bone* output,
                  const H2Skeleton::Metadata& metadata, float units) {
    if (!meleeOwned || animationOwned || !player || !reference || side > 1 || !authored || !output) {
        cache = {};
        return false;
    }
    if (cache.reference != reference || cache.side != side || !Same(cache.pose, player, metadata))
        cache = {};
    cache.reference = reference;
    cache.side = side;
    // A same-item native closed grasp is the preferred donor. An open palm
    // or an extended index cannot replace a previously verified closed one.
    ObserveSide(cache.pose, player, authored, metadata, units, side, true);
    auto pose = cache.pose;
    if (!pose.valid) {
        pose.player = player;
        pose.base = metadata.base;
        pose.resources = metadata.resources;
        pose.primitive = metadata.primitive;
        pose.definitions = metadata.definitions;
        pose.count = metadata.count;
        pose.valid = true;
        for (unsigned f = 0; f < 5; ++f)
            pose.finger[f] = Fallback[f];
        // A blade/handle needs a full index grasp, without a firearm's
        // trigger posture. Reuse the measured curled middle-finger axes.
        pose.finger[1] = Fallback[2];
    }
    return ApplySide(pose, player, output, metadata, units, side);
}
} // namespace H2MeleeGripFingers
