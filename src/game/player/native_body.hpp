#pragma once
#include <cstdint>
#include <cmath>
#include <cstring>
#include "native_camera_math.hpp"
#include "h2_skeleton.hpp"
#include "game/h2_geometry_layout.hpp"

// Read-only H2 GOG player geometry. Unlike Blood Money's SDK,
// ZGEOM+4 is a name; its BaseGeom is at +8. BaseGeom rows use reversed X/Z
// multiplication, verified against native 618730/618840.
namespace NativeBody {
using namespace NativeCameraMath;
struct EyeAnchor {
    CameraPose root{};
    Vec3 headLocal{}, headWorld{}, eyeLocal{}, eyeWorld{};
    bool eyes = false;
    unsigned headIndex = 0;
    bool animated = false;
    Vec3 standingEyeLocal{};
    Vec3 standingHeadLocal{};
    bool standingEyes = false;
    std::uintptr_t primitive = 0;
    Vec3 neckLocal{}, standingNeckLocal{};
    bool neckValid = false;
};
inline Vec3 Transform(const Basis& matrix, Vec3 vector) {
    return Add(Add(Scale(matrix.right, vector.x), Scale(matrix.up, vector.y)),
               Scale(matrix.forward, vector.z));
}
// ZBaseGeom::GetRootTM traverses the native parent at +0x50. A single
// checked transfer supplies the local pose and that parent for each node.
using RootNode = H2GeometryLayout::TransformNode;
template <class Reader> bool WorldRoot(std::uintptr_t player, Reader read, CameraPose& output) {
    std::uintptr_t geometry = 0, visited[32]{};
    if (!player || !read(player + 8, geometry) || !geometry)
        return false;
    CameraPose next;
    next.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    unsigned depth = 0;
    while (geometry) {
        if (depth == 32)
            return false;
        for (unsigned i = 0; i < depth; ++i)
            if (visited[i] == geometry)
                return false;
        visited[depth++] = geometry;
        RootNode node{};
        CameraPose local;
        std::uintptr_t parent = 0;
        if (read(geometry, node)) {
            local = node.local;
            parent = node.parent;
        } else if (!read(geometry, local.basis) || !read(geometry + 0x24, local.position) ||
                   !read(geometry + 0x50, parent))
            return false;
        if (!ValidatePose(local, .05f))
            return false;
        next.basis.forward = Transform(local.basis, next.basis.forward);
        next.basis.up = Transform(local.basis, next.basis.up);
        next.basis.right = Transform(local.basis, next.basis.right);
        next.position = Add(Transform(local.basis, next.position), local.position);
        geometry = parent;
    }
    if (!ValidatePose(next, .05f))
        return false;
    output = next;
    return true;
}

// H2 eye anchor uses named eyes from the player's current outfit skeleton.
template <class Reader>
bool ReadEyeAnchor(std::uintptr_t image, std::uintptr_t player, Reader read, EyeAnchor& output,
                   float unitsPerMetre = 100.f) {
    if (!image || !player || !std::isfinite(unitsPerMetre) || unitsPerMetre <= 0)
        return false;
    H2Skeleton::Metadata m;
    EyeAnchor a;
    if (!WorldRoot(player, read, a.root) || !H2Skeleton::Load(image, player, read, m))
        return false;
    const auto head = m.Find("HEAD"), left = m.Find("LEFT_EYE"), right = m.Find("RIGHT_EYE");
    if (head >= m.count)
        return false;
    const auto valid = [&](Vec3 p) {
        return Finite(p) && p.y > .35f * unitsPerMetre && p.y < 2.5f * unitsPerMetre &&
               std::hypot(p.x, p.z) < 1.5f * unitsPerMetre;
    };
    std::uintptr_t bones = 0;
    a.animated = H2Skeleton::Animated(image, m, read, bones);
    if (!a.animated)
        bones = m.standing;
    a.headIndex = head;
    a.primitive = m.primitive;
    if (!read(bones + head * 48 + 36, a.headLocal) || !valid(a.headLocal))
        return false;
    a.eyeLocal = a.headLocal;
    Vec3 l, r;
    if (left < m.count && right < m.count && left != right && m.definition[left].parent == head &&
        m.definition[right].parent == head && read(bones + left * 48 + 36, l) &&
        read(bones + right * 48 + 36, r) && valid(l) && valid(r)) {
        const Vec3 separation = Subtract(l, r), midpoint = Scale(Add(l, r), .5f),
                   offset = Subtract(midpoint, a.headLocal);
        const float d = Dot(separation, separation), u = unitsPerMetre * unitsPerMetre;
        if (d >= .02f * .02f * u && d <= .10f * .10f * u && Dot(offset, offset) <= .30f * .30f * u) {
            a.eyeLocal = midpoint;
            a.eyes = true;
        }
    }
    Vec3 standingHead, standingLeft, standingRight;
    if (a.eyes && read(m.standing + head * 48 + 36, standingHead) && valid(standingHead) &&
        read(m.standing + left * 48 + 36, standingLeft) && valid(standingLeft) &&
        read(m.standing + right * 48 + 36, standingRight) && valid(standingRight)) {
        const Vec3 separation = Subtract(standingLeft, standingRight),
                   midpoint = Scale(Add(standingLeft, standingRight), .5f);
        const float d = Dot(separation, separation), u = unitsPerMetre * unitsPerMetre;
        const auto offset = Subtract(midpoint, standingHead);
        if (d >= .02f * .02f * u && d <= .10f * .10f * u && Dot(offset, offset) <= .30f * .30f * u) {
            a.standingEyeLocal = midpoint;
            a.standingEyes = true;
            a.standingHeadLocal = standingHead;
        }
    }
    a.headWorld = Add(a.root.position, Transform(a.root.basis, a.headLocal));
    a.eyeWorld = Add(a.root.position, Transform(a.root.basis, a.eyeLocal));
    const auto neck = m.definition[head].parent;
    if (a.animated && a.standingEyes && neck > 0 && neck < head &&
        !std::memcmp(m.definition[neck].name, "NECK", 5)) {
        const auto offset = neck * 48 + 36;
        a.neckValid = read(bones + offset, a.neckLocal) && read(m.standing + offset, a.standingNeckLocal) &&
                      valid(a.neckLocal) && valid(a.standingNeckLocal);
    }
    if (!Finite(a.headWorld) || !Finite(a.eyeWorld))
        return false;
    output = a;
    return true;
}
// Optional standing-axis experiment. It discards native crouch/sneak forward
// head translation as well as gait motion, so it must not replace the current
// anatomical eye by default. Action observers always retain their raw eyes.
inline bool StabilizeGameplayLateral(EyeAnchor& anchor, bool ordinaryGameplay) {
    if (!ordinaryGameplay || !anchor.animated || !anchor.eyes || !anchor.standingEyes ||
        !ValidatePose(anchor.root, .05f) || !Finite(anchor.eyeLocal) || !Finite(anchor.standingEyeLocal))
        return false;
    auto local = anchor.eyeLocal;
    local.x = anchor.standingEyeLocal.x;
    const auto world = Add(anchor.root.position, Transform(anchor.root.basis, local));
    if (!Finite(world))
        return false;
    anchor.eyeLocal = local;
    anchor.eyeWorld = world;
    return true;
}
inline bool StabilizeGameplayEyes(EyeAnchor& anchor, bool ordinaryGameplay, bool enabled = true) {
    if (!enabled || !ordinaryGameplay || !anchor.animated || !anchor.eyes || !anchor.standingEyes ||
        !ValidatePose(anchor.root, .05f) || !Finite(anchor.eyeLocal) || !Finite(anchor.standingEyeLocal))
        return false;
    auto local = anchor.eyeLocal;
    local.x = anchor.standingEyeLocal.x;
    local.z = anchor.standingEyeLocal.z;
    const auto world = Add(anchor.root.position, Transform(anchor.root.basis, local));
    if (!Finite(world))
        return false;
    anchor.eyeLocal = local;
    anchor.eyeWorld = world;
    return true;
}
} // namespace NativeBody
