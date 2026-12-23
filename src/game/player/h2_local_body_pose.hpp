#pragma once
#include "h2_aim_pose_channels.hpp"
#include <cmath>

// The renderer has evaluated descriptors here, but has NOT composed parents.
// These are local quaternion records, never cumulative Bone matrices.
namespace H2LocalBodyPose {
using namespace H2AimPoseChannels;
struct Record {
    NativeCameraMath::Quat rotation{};
    unsigned char unused[20]{};
    NativeCameraMath::Vec3 position{};
};
static_assert(sizeof(Record) == 48, "H2 evaluated local bone stride");
struct Ticket {
    bool valid = false;
    Key key{};
    Mask body{};
    std::uint32_t tick = 0;
    std::uint64_t pair = 0;
};
struct Saved {
    bool valid = false;
    Key key{};
    Mask body{};
    std::array<Record, Max> records{};
};
inline bool Matches(const Ticket& ticket, const Key& current, std::uint32_t now, std::uint64_t pair) {
    return ticket.valid && ticket.tick && now - ticket.tick <= 50 && ticket.pair == pair &&
           Same(ticket.key, current);
}
inline bool Capture(const Ticket& ticket, const Key& current, std::uint32_t now, std::uint64_t pair,
                    const Record* records, Saved& output) {
    if (!Matches(ticket, current, now, pair) || !records || !current.count || current.count > Max)
        return false;
    Saved next;
    next.key = current;
    next.body = ticket.body;
    for (unsigned i = 0; i < current.count; ++i)
        if (next.body[i]) {
            NativeCameraMath::Quat normalized;
            if (!NativeCameraMath::NormalizeQuaternion(records[i].rotation, normalized) ||
                !NativeCameraMath::Finite(records[i].position))
                return false;
            next.records[i] = records[i];
        }
    next.valid = true;
    output = next;
    return true;
}
inline unsigned Restore(Saved& saved, const Key& current, bool owned, Record* records, unsigned count) {
    const bool allowed = saved.valid && owned && records && count == saved.key.count && count <= Max &&
                         Same(saved.key, current);
    saved.valid = false;
    if (!allowed)
        return 0;
    unsigned restored = 0;
    for (unsigned i = 0; i < count; ++i)
        if (saved.body[i]) {
            records[i] = saved.records[i];
            ++restored;
        }
    return restored;
}
inline float Distance(NativeCameraMath::Vec3 a, NativeCameraMath::Vec3 b) {
    const auto d = NativeCameraMath::Subtract(a, b);
    return std::sqrt(NativeCameraMath::Dot(d, d));
}
} // namespace H2LocalBodyPose
