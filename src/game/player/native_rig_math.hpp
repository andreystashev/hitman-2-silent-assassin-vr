#pragma once
#include "native_arm_math.hpp"
#include <array>
#include <cstring>

namespace NativeRigMath {
using namespace NativeCameraMath;
struct Bone {
    Basis basis{};
    Vec3 position{};
};
static_assert(sizeof(Bone) == 48, "Native cumulative bone stride");
constexpr unsigned MaximumBones = 128;
inline Vec3 Transform(const Basis& basis, Vec3 point) {
    return Add(Add(Scale(basis.right, point.x), Scale(basis.up, point.y)), Scale(basis.forward, point.z));
}
inline Vec3 Inverse(const Basis& basis, Vec3 point) {
    return {Dot(point, basis.right), Dot(point, basis.up), Dot(point, basis.forward)};
}
inline CameraPose ToModel(const CameraPose& root, const CameraPose& world) {
    CameraPose result;
    result.position = Inverse(root.basis, Subtract(world.position, root.position));
    result.basis = {Inverse(root.basis, world.basis.forward), Inverse(root.basis, world.basis.up),
                    Inverse(root.basis, world.basis.right)};
    return result;
}
inline CameraPose ToWorld(const CameraPose& root, const Bone& bone) {
    CameraPose result;
    result.position = Add(root.position, Transform(root.basis, bone.position));
    result.basis = {Transform(root.basis, bone.basis.forward), Transform(root.basis, bone.basis.up),
                    Transform(root.basis, bone.basis.right)};
    return result;
}
inline bool Align(Vec3 from, Vec3 to, Quat& rotation) {
    Vec3 a, b;
    if (!NativeArmMath::Unit(from, a) || !NativeArmMath::Unit(to, b))
        return false;
    const float dot = std::clamp(Dot(a, b), -1.f, 1.f);
    if (dot < -.99999f) {
        Vec3 axis = Cross(a, std::fabs(a.x) < .8f ? Vec3{1, 0, 0} : Vec3{0, 1, 0});
        if (!NativeArmMath::Unit(axis, axis))
            return false;
        rotation = {axis.x, axis.y, axis.z, 0};
        return true;
    }
    const Vec3 cross = Cross(a, b);
    const float w = 1.f + dot, length = std::sqrt(Dot(cross, cross) + w * w);
    if (!std::isfinite(length) || length < 1e-7f)
        return false;
    rotation = {cross.x / length, cross.y / length, cross.z / length, w / length};
    return true;
}
inline bool Descendant(unsigned index, unsigned ancestor, const std::uint32_t* parents) {
    while (index > ancestor)
        index = parents[index];
    return index == ancestor;
}
inline void RotateTree(Bone* bones, const std::uint32_t* parents, unsigned count, unsigned ancestor,
                       Vec3 pivot, Quat rotation) {
    for (unsigned i = ancestor; i < count; ++i)
        if (Descendant(i, ancestor, parents)) {
            auto& bone = bones[i];
            bone.position = Add(pivot, Rotate(rotation, Subtract(bone.position, pivot)));
            bone.basis = {Rotate(rotation, bone.basis.forward), Rotate(rotation, bone.basis.up),
                          Rotate(rotation, bone.basis.right)};
        }
}
inline void RebaseTree(Bone* bones, const std::uint32_t* parents, unsigned count, unsigned joint,
                       const Bone& target) {
    const auto original = bones[joint];
    for (unsigned i = joint + 1; i < count; ++i)
        if (Descendant(i, joint, parents)) {
            auto& bone = bones[i];
            const auto map = [&](Vec3 point) {
                return Transform(target.basis, Inverse(original.basis, point));
            };
            bone.position = Add(target.position, map(Subtract(bone.position, original.position)));
            bone.basis = {map(bone.basis.forward), map(bone.basis.up), map(bone.basis.right)};
        }
    bones[joint] = target;
}
// The stock sleeve blends the forearm and hand matrices at the cuff. Share
// the hand's axial roll with the forearm to keep those weights from wrapping
// all the way around a fixed sleeve. Remove wrist bending before comparing the
// two roll axes, and keep the forearm contribution continuous through 180°.
inline void FollowWristRoll(Bone* bones, const std::uint32_t* parents, unsigned count, unsigned lower,
                            unsigned wrist, Vec3 axis, const Basis& target) {
    const auto& from = bones[wrist].basis;
    if (Dot(from.right, axis) < -.8f || Dot(target.right, axis) < -.8f)
        return;
    Quat fromBend, targetBend;
    if (!Align(from.right, axis, fromBend) || !Align(target.right, axis, targetBend))
        return;
    const auto currentUp = Rotate(fromBend, from.up);
    const auto desiredUp = Rotate(targetBend, target.up);
    const float roll = .48f * Dot(axis, Cross(currentUp, desiredUp));
    const float half = roll * .5f;
    const auto xyz = Scale(axis, std::sin(half));
    const Quat twist{xyz.x, xyz.y, xyz.z, std::cos(half)};
    auto& forearm = bones[lower];
    const auto elbow = forearm.position;
    for (unsigned i = lower; i < count; ++i)
        if (Descendant(i, lower, parents) && !Descendant(i, wrist, parents)) {
            auto& bone = bones[i];
            bone.basis = {Rotate(twist, bone.basis.forward), Rotate(twist, bone.basis.up),
                          Rotate(twist, bone.basis.right)};
            bone.position = Add(elbow, Rotate(twist, Subtract(bone.position, elbow)));
        }
}
struct Result {
    NativeArmMath::Joints joints{};
    bool clamped = false;
};
// Input/output may alias. Only the actual arm subtree is changed; fingertips
// retain their animation-local pose while following the absolute tracked wrist.
// Failure leaves output untouched, including invalid parents or wrist bases.
inline bool SolveArm(const Bone* input, const std::uint32_t* parents, unsigned count, unsigned upper,
                     unsigned lower, unsigned wrist, const CameraPose& target, Vec3 pole, Bone* output,
                     Result& result, float minimumReach = 0.f) {
    if (!input || !parents || !output || count < 2 || count > MaximumBones || upper == 0 || upper >= lower ||
        lower >= wrist || wrist >= count || parents[lower] != upper || parents[wrist] != lower ||
        !ValidatePose(target, .05f))
        return false;
    for (unsigned i = 1; i < count; ++i)
        if (parents[i] >= i)
            return false;
    for (unsigned i = upper; i < count; ++i)
        if (Descendant(i, upper, parents))
            if (!ValidatePose({input[i].basis, input[i].position}, .05f))
                return false;
    NativeArmMath::Joints animated{input[upper].position, input[lower].position, input[wrist].position},
        solved;
    bool clamped = false;
    if (!NativeArmMath::Solve(animated, target.position, pole, solved, &clamped, minimumReach))
        return false;
    std::array<Bone, MaximumBones> next;
    std::memcpy(next.data(), input, count * sizeof(Bone));
    Quat rotateUpper, rotateLower;
    if (!Align(Subtract(animated.elbow, animated.shoulder), Subtract(solved.elbow, solved.shoulder),
               rotateUpper))
        return false;
    RotateTree(next.data(), parents, count, upper, animated.shoulder, rotateUpper);
    const auto forearm = Subtract(solved.wrist, solved.elbow);
    Vec3 axis;
    if (!NativeArmMath::Unit(forearm, axis) ||
        !Align(Subtract(next[wrist].position, next[lower].position), axis, rotateLower))
        return false;
    RotateTree(next.data(), parents, count, lower, next[lower].position, rotateLower);
    FollowWristRoll(next.data(), parents, count, lower, wrist, axis, target.basis);
    RebaseTree(next.data(), parents, count, wrist, {target.basis, solved.wrist});
    next[upper].position = solved.shoulder;
    next[lower].position = solved.elbow;
    next[wrist].position = solved.wrist;
    next[wrist].basis = target.basis;
    for (unsigned i = upper; i < count; ++i)
        if (Descendant(i, upper, parents))
            if (!ValidatePose({next[i].basis, next[i].position}, .05f))
                return false;
    std::memcpy(output, next.data(), count * sizeof(Bone));
    result = {solved, clamped};
    return true;
}

// Stable shoulder location and authored segment lengths for ordinary VR arms.
// Finger animation follows the wrist in its local frame.
inline bool ValidStance(Vec3 offset, float units) {
    return Finite(offset) && std::fabs(offset.y) <= 1.2f * units &&
           std::hypot(offset.x, offset.z) <= .75f * units;
}
inline bool SolveRestArm(const Bone* input, const std::uint32_t* parents, unsigned count, unsigned upper,
                         unsigned lower, unsigned wrist, const Bone (&rest)[3], Vec3 stanceOffset,
                         float units, const CameraPose& target, Vec3 pole, Bone* output, Result& result,
                         const Bone* restClavicle = nullptr, float minimumReach = 0.f) {
    if (!input || !parents || count > MaximumBones || upper == 0 || upper >= lower || lower >= wrist ||
        wrist >= count || parents[lower] != upper || parents[wrist] != lower || !std::isfinite(units) ||
        units <= 0.f || !ValidStance(stanceOffset, units))
        return false;
    for (unsigned i = 1; i < count; ++i)
        if (parents[i] >= i)
            return false;
    for (const auto& joint : rest)
        if (!ValidatePose({joint.basis, joint.position}, .05f))
            return false;
    for (unsigned joint : {upper, lower, wrist})
        if (!ValidatePose({input[joint].basis, input[joint].position}, .05f))
            return false;
    auto shoulder = Add(rest[0].position, stanceOffset);
    const float reach = NativeArmMath::Length(Subtract(rest[1].position, rest[0].position)) +
                        NativeArmMath::Length(Subtract(rest[2].position, rest[1].position));
    const auto reachVector = Subtract(target.position, shoulder);
    const float distance = NativeArmMath::Length(reachVector);
    if (!restClavicle && std::isfinite(distance) && distance > reach * .96f && distance > 0.f)
        shoulder =
            Add(shoulder, Scale(reachVector, std::min(distance - reach * .96f, units * .25f) / distance));
    const auto offset = Subtract(shoulder, rest[0].position);
    std::array<Bone, MaximumBones> stable;
    std::memcpy(stable.data(), input, count * sizeof(Bone));
    const auto clavicle = parents[upper];
    if (restClavicle) {
        if (!clavicle || !ValidatePose({restClavicle->basis, restClavicle->position}, .05f) ||
            !ValidatePose({input[clavicle].basis, input[clavicle].position}, .05f))
            return false;
        RebaseTree(stable.data(), parents, count, clavicle,
                   {restClavicle->basis, Add(restClavicle->position, offset)});
    }
    // Carry sleeve and twist bones with the joint they belong to when replacing the gait pose.
    RebaseTree(stable.data(), parents, count, upper, {rest[0].basis, shoulder});
    RebaseTree(stable.data(), parents, count, lower, {rest[1].basis, Add(rest[1].position, offset)});
    RebaseTree(stable.data(), parents, count, wrist, {rest[2].basis, Add(rest[2].position, offset)});
    if (restClavicle && distance > reach * .98f) {
        // Rotate the shoulder in its socket at full reach, as in Contracts.
        const auto pivot = stable[clavicle].position;
        const auto neutral = Subtract(shoulder, pivot);
        const auto goal = Add(neutral, Scale(reachVector, (distance - reach * .98f) / distance));
        Vec3 from, to, axis;
        if (NativeArmMath::Unit(neutral, from) && NativeArmMath::Unit(goal, to) &&
            NativeArmMath::Unit(Cross(from, to), axis)) {
            const float half = .5f * std::min(.42f, std::acos(std::clamp(Dot(from, to), -1.f, 1.f)));
            const auto turn = Scale(axis, std::sin(half));
            RotateTree(stable.data(), parents, count, clavicle, pivot,
                       {turn.x, turn.y, turn.z, std::cos(half)});
        }
    }
    return SolveArm(stable.data(), parents, count, upper, lower, wrist, target, pole, output, result,
                    minimumReach);
}
} // namespace NativeRigMath
