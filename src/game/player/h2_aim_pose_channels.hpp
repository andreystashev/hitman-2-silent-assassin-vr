#pragma once
#include "h2_skeleton.hpp"
#include <array>
#include <cstring>
#include <cstdint>

// H2 RenderD3D 1EDD0 / RenderOpenGL 1D000 use 29-byte local
// animation descriptors. Capture before the native AIM overlay and restore
// body and clavicle channels after it, before higher-priority native layers.
// The first-person AIM overlay also translates the clavicles. Leaving those
// translations while restoring NECK displaces the shoulders and their skin
// away from the retained torso. Arm animation starts at UPPER_ARM: its
// descendants remain native and the tracked IK later solves that subtree.
namespace H2AimPoseChannels {
constexpr unsigned Max = H2Skeleton::MaximumBones, Stride = 29;
struct Descriptor {
    unsigned char bytes[Stride]{};
};
static_assert(sizeof(Descriptor) == Stride, "H2 native descriptor stride");
using Mask = std::array<bool, Max>;
inline bool Below(unsigned index, unsigned ancestor, const H2Skeleton::Metadata& m) {
    while (index > ancestor)
        index = m.definition[index].parent;
    return index == ancestor;
}
inline bool BodyMask(const H2Skeleton::Metadata& m, Mask& out) {
    if (m.count < 8 || m.count > Max)
        return false;
    for (unsigned i = 1; i < m.count; ++i)
        if (m.definition[i].parent >= i)
            return false;
    const auto neck = m.Find("NECK"), head = m.Find("HEAD"), left = m.Find("LEFT_CLAVICLE"),
               right = m.Find("RIGHT_CLAVICLE");
    if (!neck || neck >= m.count || head >= m.count || m.definition[head].parent != neck || left >= m.count ||
        right >= m.count || left == right || m.definition[left].parent != neck ||
        m.definition[right].parent != neck)
        return false;
    unsigned arm[2]{};
    for (unsigned side = 0; side < 2; ++side) {
        const auto upper = m.Find(side ? "RIGHT_UPPER_ARM" : "LEFT_UPPER_ARM");
        const auto lower = m.Find(side ? "RIGHT_FOREARM" : "LEFT_FOREARM");
        const auto wrist = m.Find(side ? "RIGHT_HAND" : "LEFT_HAND");
        if (upper >= m.count || lower >= m.count || wrist >= m.count ||
            m.definition[upper].parent != (side ? right : left) || m.definition[lower].parent != upper ||
            m.definition[wrist].parent != lower)
            return false;
        arm[side] = upper;
    }
    Mask next{};
    for (unsigned i = 0; i < m.count; ++i)
        next[i] = !Below(i, arm[0], m) && !Below(i, arm[1], m);
    out = next;
    return true;
}
struct Key {
    std::uintptr_t stack = 0, player = 0, modifier = 0, bones = 0, descriptors = 0, source = 0, base = 0,
                   resources = 0, primitive = 0, definitions = 0, lookup = 0;
    unsigned count = 0;
    std::uint32_t itemRef = 0, otherItemRef = 0, recenter = 0;
};
inline bool Same(const Key& a, const Key& b) {
    return a.stack == b.stack && a.player == b.player && a.modifier == b.modifier && a.bones == b.bones &&
           a.descriptors == b.descriptors && a.source == b.source && a.base == b.base &&
           a.resources == b.resources && a.primitive == b.primitive && a.definitions == b.definitions &&
           a.lookup == b.lookup && a.count == b.count && a.itemRef == b.itemRef &&
           a.otherItemRef == b.otherItemRef && a.recenter == b.recenter;
}
inline bool RifleClip(std::uintptr_t actual, std::uintptr_t rifle, std::uintptr_t two,
                      std::uintptr_t rifle1p) {
    return actual && (actual == rifle || actual == two || actual == rifle1p);
}
inline bool PistolClip(std::uintptr_t actual, std::uintptr_t gun, std::uintptr_t gun1p,
                       std::uintptr_t guns1p) {
    return actual && (actual == gun || actual == gun1p || actual == guns1p);
}
struct Lease {
    bool valid = false;
    Key key{};
    Mask body{};
    std::array<Descriptor, Max> saved{};
};
inline unsigned Restore(const Lease& lease, Descriptor* output, unsigned count) {
    if (!lease.valid || !output || count != lease.key.count || !count || count > Max)
        return 0;
    unsigned n = 0;
    for (unsigned i = 0; i < count; ++i)
        if (lease.body[i]) {
            output[i] = lease.saved[i];
            ++n;
        }
    return n;
}
inline unsigned Commit(Lease& lease, const Key& current, bool expectedClip, Descriptor* output,
                       unsigned count) {
    if (!lease.valid)
        return 0;
    const bool allowed = expectedClip && Same(lease.key, current);
    const auto n = allowed ? Restore(lease, output, count) : 0;
    lease.valid = false;
    return n;
}
} // namespace H2AimPoseChannels
