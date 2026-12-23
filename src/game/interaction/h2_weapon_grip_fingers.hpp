#pragma once
#include "h2_firearm_grip.hpp"
#include "game/player/h2_skeleton.hpp"
#include "game/player/native_rig_math.hpp"
#include "game/player/native_hand_geometry.hpp"
#include <array>
#include <cmath>
#include <cstdio>

// Copies a verified native grasp without altering the wrist or arm. Donor
// directions use canonical right-hand coordinates; Side helpers can capture
// and apply either hand. Observe/Apply retain the existing right-to-left
// pistol transfer. The caller must verify held-item and animation ownership.
namespace H2WeaponGripFingers {
using namespace NativeCameraMath;
using NativeRigMath::Bone;
struct Finger {
    Vec3 segment[2]{}, tip{};
};
// Bounded initial grasp, measured as normalized directions from an H2 native
// firearm pose. It is an approximation for pistols until a verified native
// pistol grip is observed; no source positions or mesh data are embedded.
inline constexpr Finger Fallback[5] = {
    {{{.413465f, .341188f, .844179f}, {.930899f, .035910f, .363507f}}, {.991255f, -.118375f, .058316f}},
    {{{.974701f, -.063191f, -.214393f}, {.673918f, -.022875f, .738452f}}, {-.284094f, .039441f, .957985f}},
    {{{.918617f, -.168312f, .357511f}, {-.210102f, -.053945f, .976190f}}, {-.982248f, .155710f, -.104614f}},
    {{{.935707f, .033113f, .351222f}, {-.080768f, .045400f, .995699f}}, {-.981916f, -.008518f, .189124f}},
    {{{.911029f, .087620f, .402925f}, {-.200728f, .165925f, .965493f}}, {-.794053f, .090926f, .601010f}}};
struct Cache {
    std::uintptr_t player = 0, base = 0, resources = 0, primitive = 0, definitions = 0;
    unsigned count = 0;
    bool valid = false;
    Finger finger[5]{};
};
struct Chains {
    unsigned wrist = 0, index[5][3]{};
};
inline bool Find(const H2Skeleton::Metadata& m, unsigned side, Chains& out) {
    if (side > 1 || m.count < 2 || m.count > H2Skeleton::MaximumBones)
        return false;
    Chains next;
    next.wrist = m.Find(side ? "RIGHT_HAND" : "LEFT_HAND");
    if (next.wrist >= m.count)
        return false;
    for (unsigned f = 0; f < 5; ++f)
        for (unsigned j = 0; j < 3; ++j) {
            char name[20];
            std::snprintf(name, sizeof name, "%s_FINGER_%u%s", side ? "RIGHT" : "LEFT", f,
                          j == 0   ? ""
                          : j == 1 ? "_1"
                                   : "_2");
            const auto at = m.Find(name);
            if (at >= m.count || m.definition[at].parent != (j ? next.index[f][j - 1] : next.wrist))
                return false;
            next.index[f][j] = at;
        }
    out = next;
    return true;
}
inline bool Same(const Cache& c, std::uintptr_t player, const H2Skeleton::Metadata& m) {
    return c.player == player && c.base == m.base && c.resources == m.resources &&
           c.primitive == m.primitive && c.definitions == m.definitions && c.count == m.count;
}
inline bool Unit(Vec3 v, Vec3& out) {
    return NativeArmMath::Unit(v, out);
}
inline bool ObserveSide(Cache& cache, std::uintptr_t player, const Bone* bones, const H2Skeleton::Metadata& m,
                        float units, unsigned side, bool fullGrasp = false) {
    if (!Same(cache, player, m))
        cache = {};
    if (!player || !bones || !std::isfinite(units) || units <= 0)
        return false;
    Chains right;
    if (!Find(m, side, right) || !ValidatePose({bones[right.wrist].basis, bones[right.wrist].position}, .05f))
        return false;
    Cache candidate;
    candidate.player = player;
    candidate.base = m.base;
    candidate.resources = m.resources;
    candidate.primitive = m.primitive;
    candidate.definitions = m.definitions;
    candidate.count = m.count;
    const Basis wrist = bones[right.wrist].basis;
    unsigned curled = 0;
    for (unsigned f = 0; f < 5; ++f) {
        Vec3 dirs[2];
        for (unsigned j = 0; j < 3; ++j) {
            const auto& b = bones[right.index[f][j]];
            if (!ValidatePose({b.basis, b.position}, .05f))
                return false;
        }
        for (unsigned j = 0; j < 2; ++j) {
            const auto delta =
                Subtract(bones[right.index[f][j + 1]].position, bones[right.index[f][j]].position);
            const float len = std::sqrt(Dot(delta, delta));
            if (!std::isfinite(len) || len < units * .005f || len > units * .10f || !Unit(delta, dirs[j]))
                return false;
            candidate.finger[f].segment[j] = NativeRigMath::Inverse(wrist, dirs[j]);
            if (side == 0)
                candidate.finger[f].segment[j].y = -candidate.finger[f].segment[j].y;
        }
        // Pistol donors need two curled non-index fingers. Melee donors
        // require all four, including the index around the handle.
        if (f >= (fullGrasp ? 1u : 2u) && Dot(dirs[0], dirs[1]) < .85f)
            ++curled;
        candidate.finger[f].tip = NativeRigMath::Inverse(wrist, bones[right.index[f][2]].basis.right);
        if (side == 0)
            candidate.finger[f].tip.y = -candidate.finger[f].tip.y;
    }
    if (curled < (fullGrasp ? 4u : 2u))
        return false;
    candidate.valid = true;
    cache = candidate;
    return true;
}
inline bool Observe(Cache& cache, std::uintptr_t player, const Bone* bones, const H2Skeleton::Metadata& m,
                    float units) {
    return ObserveSide(cache, player, bones, m, units, 1);
}
inline bool ApplyDirections(const Finger (&pose)[5], Bone* bones, const H2Skeleton::Metadata& m, float units,
                            unsigned side) {
    if (!bones || !std::isfinite(units) || units <= 0)
        return false;
    Chains left;
    if (!Find(m, side, left) || !ValidatePose({bones[left.wrist].basis, bones[left.wrist].position}, .05f))
        return false;
    std::array<Bone, 15> next;
    for (unsigned f = 0; f < 5; ++f)
        for (unsigned j = 0; j < 3; ++j) {
            const auto& b = bones[left.index[f][j]];
            if (!ValidatePose({b.basis, b.position}, .05f))
                return false;
            next[f * 3 + j] = b;
        }
    const Basis wrist = bones[left.wrist].basis;
    for (unsigned f = 0; f < 5; ++f) {
        auto* b = next.data() + f * 3;
        for (unsigned j = 0; j < 2; ++j) {
            const auto delta = Subtract(b[j + 1].position, b[j].position);
            const float len = std::sqrt(Dot(delta, delta));
            if (!std::isfinite(len) || len < units * .005f || len > units * .10f)
                return false;
            auto local = pose[f].segment[j];
            if (side == 0)
                local.y = -local.y;
            const auto target = NativeRigMath::Transform(wrist, local);
            Quat q;
            if (!NativeRigMath::Align(delta, target, q))
                return false;
            const auto pivot = b[j].position;
            for (unsigned k = j; k < 3; ++k) {
                b[k].position = Add(pivot, Rotate(q, Subtract(b[k].position, pivot)));
                b[k].basis = {Rotate(q, b[k].basis.forward), Rotate(q, b[k].basis.up),
                              Rotate(q, b[k].basis.right)};
            }
        }
        auto localTip = pose[f].tip;
        if (side == 0)
            localTip.y = -localTip.y;
        Quat tip;
        if (!NativeRigMath::Align(b[2].basis.right, NativeRigMath::Transform(wrist, localTip), tip))
            return false;
        b[2].basis = {Rotate(tip, b[2].basis.forward), Rotate(tip, b[2].basis.up),
                      Rotate(tip, b[2].basis.right)};
    }
    for (const auto& b : next)
        if (!ValidatePose({b.basis, b.position}, .05f))
            return false;
    for (unsigned f = 0; f < 5; ++f)
        for (unsigned j = 0; j < 3; ++j)
            bones[left.index[f][j]] = next[f * 3 + j];
    return true;
}
inline bool ApplySide(const Cache& cache, std::uintptr_t player, Bone* bones, const H2Skeleton::Metadata& m,
                      float units, unsigned side, bool* usedFallback = nullptr) {
    if (!player)
        return false;
    const bool fallback = !cache.valid || !Same(cache, player, m);
    if (!ApplyDirections(fallback ? Fallback : cache.finger, bones, m, units, side))
        return false;
    if (usedFallback)
        *usedFallback = fallback;
    return true;
}

inline bool TriggerChain(Vec3 base, Vec3 point, float first, float second, Vec3& upper, Vec3& lower) {
    Vec3 ray, bend;
    const auto reach = Subtract(point, base);
    const float distance = std::sqrt(Dot(reach, reach));
    if (!std::isfinite(distance) || !Unit(reach, ray))
        return false;
    const float closest = std::fabs(first - second) + .001f, farthest = first + second - .001f;
    if (closest >= farthest)
        return false;
    const auto natural = Fallback[1].segment[0];
    if (!Unit(Subtract(natural, Scale(ray, Dot(ray, natural))), bend))
        return false;
    const float span = std::clamp(distance, closest, farthest);
    const float along = (first * first - second * second + span * span) / (2.f * span);
    const auto elbow =
        Add(Scale(ray, along), Scale(bend, std::sqrt(std::max(0.f, first * first - along * along))));
    return Unit(elbow, upper) && Unit(Subtract(Scale(ray, span), elbow), lower);
}

inline bool ApplyFirearm(const H2FirearmGrip::Model& model, float scale, Bone* bones,
                         const H2Skeleton::Metadata& m, float units, unsigned side, float trigger) {
    if (!bones || !std::isfinite(units) || units <= 0 || !std::isfinite(scale) || scale < .5f ||
        scale > 2.f || !std::isfinite(trigger) || trigger < 0 || trigger > 1)
        return false;
    Chains chains;
    if (!Find(m, side, chains))
        return false;
    const CameraPose wrist{bones[chains.wrist].basis, bones[chains.wrist].position};
    if (!ValidatePose(wrist, .05f))
        return false;
    const auto knuckle = [&](unsigned f) { return bones[chains.index[f][0]].position; };
    const Vec3 palm = H2FirearmGrip::Palm(wrist, units, knuckle(2), knuckle(3));
    const auto canonical = [&](Vec3 world) {
        auto local = NativeRigMath::Inverse(wrist.basis, Scale(Subtract(world, wrist.position), 1.f / units));
        if (side == 0)
            local.y = -local.y;
        return local;
    };
    const auto width = model.fit.halfWidth * scale;
    const auto front = model.fit.front * scale;
    const auto center = canonical(palm);
    if (!Finite(center) || width < .004f || width > .057f || front < .005f || front > .082f)
        return false;
    Finger pose[5];
    std::copy(std::begin(Fallback), std::end(Fallback), pose);
    for (unsigned finger = 2; finger < 5; ++finger) {
        const auto id = chains.index[finger];
        const auto start = canonical(knuckle(finger));
        const auto first = NativeHandGeometry::Length(
            Scale(Subtract(bones[id[1]].position, bones[id[0]].position), 1.f / units));
        if (first < .005f || first > .10f)
            return false;
        const auto margin = NativeHandGeometry::Radius(finger) * .8f;
        const Vec3 nearSide{center.x + front + margin, start.y, center.z - width * .42f};
        Vec3 direction;
        if (!Unit(Subtract(nearSide, start), direction) || direction.x < .18f)
            continue;
        if (!Unit(Add(Scale(direction, .7f), Scale(Fallback[finger].segment[0], .3f)),
                  pose[finger].segment[0]))
            continue;
        const auto joint = Add(start, Scale(pose[finger].segment[0], first));
        const Vec3 farSide{center.x + front + margin * .45f, start.y, center.z + width + margin};
        if (Unit(Subtract(farSide, joint), direction) && direction.z > .15f)
            Unit(Add(Scale(direction, .68f), Scale(Fallback[finger].segment[1], .32f)),
                 pose[finger].segment[1]);
    }
    const auto mounted = H2FirearmGrip::Mounted(model, wrist, palm, side, scale);
    const auto target = canonical(
        Add(mounted.position, H2FirearmGrip::Transform(mounted.basis, Scale(model.trigger, scale))));
    if (Finite(target)) {
        const auto& id = chains.index[1];
        const auto base = canonical(knuckle(1));
        const auto p1 = canonical(bones[id[1]].position), p2 = canonical(bones[id[2]].position);
        const float first = NativeHandGeometry::Length(Subtract(p1, base)),
                    second = NativeHandGeometry::Length(Subtract(p2, p1));
        if (first >= .005f && first <= .10f && second >= .005f && second <= .10f) {
            Vec3 direction;
            const auto tip = Add(target, Vec3{.012f * (1.f - trigger), .004f * (1.f - trigger),
                                              -(width + .004f) * (1.f - trigger)});
            if (Unit(Add(Scale(Vec3{.3f, 0, .95f}, 1.f - trigger), Scale(Vec3{-.42f, 0, .91f}, trigger)),
                     direction)) {
                const auto end = Subtract(tip, Scale(direction, second * .65f));
                Vec3 a, b;
                if (TriggerChain(base, end, first, second, a, b) && a.x > .18f) {
                    pose[1].segment[0] = a;
                    pose[1].segment[1] = b;
                    pose[1].tip = direction;
                }
            }
        }
    }
    return ApplyDirections(pose, bones, m, units, side);
}
inline bool ApplyFreeHand(Bone* bones, const H2Skeleton::Metadata& m, float units, unsigned side, float grip,
                          float trigger) {
    NativeHandGeometry::Shape shape;
    if (!NativeHandGeometry::Fallback(side, grip, trigger, shape))
        return false;
    Finger pose[5];
    for (unsigned finger = 0; finger < 5; ++finger) {
        const auto& joint = shape.finger[finger].joint;
        const auto direction = [&](unsigned segment) {
            auto vector = Subtract(joint[segment + 1], joint[segment]);
            if (side == 0)
                vector.y = -vector.y;
            return vector;
        };
        pose[finger] = {{direction(0), direction(1)}, direction(2)};
    }
    return ApplyDirections(pose, bones, m, units, side);
}
inline bool Apply(const Cache& cache, std::uintptr_t player, Bone* bones, const H2Skeleton::Metadata& m,
                  float units, bool* usedFallback = nullptr) {
    return ApplySide(cache, player, bones, m, units, 0, usedFallback);
}
} // namespace H2WeaponGripFingers
