#pragma once
#include "h2_aim_pose_channels.hpp"
#include "native_rig_math.hpp"

// RenderD3D+1E9C0 / GL+1CBF0 applies a first-person-only +10 model-Z
// translation to the cumulative clavicles, after composing their children.
// Tracked arms need the unshifted anatomical shoulders. Undo only this exact
// native edit; any other native bone output revokes the correction atomically.
namespace H2FirstPersonShoulders {
using H2AimPoseChannels::Key;
using NativeRigMath::Bone;
constexpr unsigned Max = H2Skeleton::MaximumBones;
struct Identity {
    Key key{};
    std::uint64_t pair = 0;
    std::uint32_t tick = 0;
    unsigned clavicle[2]{};
};
struct Lease {
    bool valid = false;
    Identity identity{};
    std::array<Bone, Max> before{};
};
inline bool Same(const Identity& a, const Identity& b) {
    return H2AimPoseChannels::Same(a.key, b.key) && a.pair == b.pair && a.clavicle[0] == b.clavicle[0] &&
           a.clavicle[1] == b.clavicle[1] && a.tick && b.tick - a.tick <= 50;
}
inline bool Capture(const Identity& identity, const Bone* bones, Lease& output) {
    const auto count = identity.key.count;
    if (!bones || !identity.tick || !count || count > Max || identity.clavicle[0] >= count ||
        identity.clavicle[1] >= count || identity.clavicle[0] == identity.clavicle[1])
        return false;
    Lease next;
    next.identity = identity;
    for (unsigned i = 0; i < count; ++i) {
        if (!NativeCameraMath::ValidatePose({bones[i].basis, bones[i].position}, .05f))
            return false;
        next.before[i] = bones[i];
    }
    next.valid = true;
    output = next;
    return true;
}
inline unsigned Restore(Lease& lease, const Identity& current, bool owned, Bone* bones) {
    const bool allowed = lease.valid && owned && bones && Same(lease.identity, current);
    lease.valid = false;
    if (!allowed)
        return 0;
    const auto count = current.key.count;
    for (unsigned i = 0; i < count; ++i) {
        auto expected = lease.before[i];
        if (i == current.clavicle[0] || i == current.clavicle[1])
            expected.position.z += 10.f;
        if (std::memcmp(&expected, bones + i, sizeof(Bone)))
            return 0;
    }
    for (auto index : current.clavicle)
        bones[index].position.z = lease.before[index].position.z;
    return 2;
}
} // namespace H2FirstPersonShoulders
