#pragma once
#include "game/player/h2_skeleton.hpp"
#include "game/player/native_rig_math.hpp"
#include <array>
#include <cmath>
#include <cstring>

// H2 cumulative skin bones. This deliberately touches only the verified
// index-finger chain; the game retains every other finger, wrist and arm.
namespace H2TriggerFinger {
using namespace NativeCameraMath;
using NativeRigMath::Bone;
inline bool Apply(Bone* bones, const H2Skeleton::Metadata& metadata, unsigned side, float trigger,
                  float units) {
    if (!bones || side > 1 || !std::isfinite(trigger) || trigger < 0 || trigger > 1 ||
        !std::isfinite(units) || units <= 0 || metadata.count < 1 ||
        metadata.count > H2Skeleton::MaximumBones)
        return false;
    const auto wrist = metadata.Find(side ? "RIGHT_HAND" : "LEFT_HAND");
    const auto index0 = metadata.Find(side ? "RIGHT_FINGER_1" : "LEFT_FINGER_1");
    const auto index1 = metadata.Find(side ? "RIGHT_FINGER_1_1" : "LEFT_FINGER_1_1");
    const auto index2 = metadata.Find(side ? "RIGHT_FINGER_1_2" : "LEFT_FINGER_1_2");
    const auto middle = metadata.Find(side ? "RIGHT_FINGER_2" : "LEFT_FINGER_2");
    if (wrist >= metadata.count || index0 >= metadata.count || index1 >= metadata.count ||
        index2 >= metadata.count || middle >= metadata.count || metadata.definition[index0].parent != wrist ||
        metadata.definition[index1].parent != index0 || metadata.definition[index2].parent != index1 ||
        metadata.definition[middle].parent != wrist)
        return false;
    for (unsigned i : {wrist, index0, index1, index2, middle})
        if (!ValidatePose({bones[i].basis, bones[i].position}, .05f))
            return false;
    const Vec3 first = Subtract(bones[index1].position, bones[index0].position);
    const Vec3 second = Subtract(bones[index2].position, bones[index1].position);
    const Vec3 across = Subtract(bones[middle].position, bones[index0].position);
    const auto norm = [](Vec3 v) { return std::sqrt(Dot(v, v)); };
    const float length0 = norm(first), length1 = norm(second), width = norm(across);
    if (!std::isfinite(length0 + length1 + width) || length0 < units * .005f || length0 > units * .10f ||
        length1 < units * .005f || length1 > units * .10f || width < units * .005f || width > units * .10f)
        return false;
    const Vec3 direction = Scale(first, 1.f / length0), adjacent = Scale(across, 1.f / width);
    Vec3 palm = Cross(direction, adjacent);
    const float area = norm(palm);
    if (!std::isfinite(area) || area < .2f)
        return false;
    palm = Scale(palm, 1.f / area);
    const float facing = Dot(palm, bones[wrist].basis.forward);
    if (!std::isfinite(facing) || std::fabs(facing) < .2f || Dot(direction, bones[wrist].basis.right) < .1f)
        return false;
    if (facing < 0)
        palm = Scale(palm, -1.f);
    Vec3 hinge = Cross(direction, palm);
    const float hingeLength = norm(hinge);
    if (!std::isfinite(hingeLength) || hingeLength < .2f)
        return false;
    hinge = Scale(hinge, 1.f / hingeLength);
    if (trigger == 0)
        return true; // exact native neutral pose, no writes
    std::array<Bone, 3> out{bones[index0], bones[index1], bones[index2]};
    // Modest per-joint travel relative to the native authored grasp. Actual
    // trigger geometry is game-specific, so the physical range is bounded.
    constexpr float angles[3] = {.20f, .25f, .15f};
    for (unsigned joint = 0; joint < 3; ++joint) {
        const float half = angles[joint] * trigger * .5f, sine = std::sin(half);
        const Quat turn{hinge.x * sine, hinge.y * sine, hinge.z * sine, std::cos(half)};
        const Vec3 pivot = out[joint].position;
        for (unsigned child = joint; child < 3; ++child) {
            auto& b = out[child];
            b.position = Add(pivot, Rotate(turn, Subtract(b.position, pivot)));
            b.basis = {Rotate(turn, b.basis.forward), Rotate(turn, b.basis.up), Rotate(turn, b.basis.right)};
        }
    }
    for (const auto& b : out)
        if (!ValidatePose({b.basis, b.position}, .05f))
            return false;
    bones[index0] = out[0];
    bones[index1] = out[1];
    bones[index2] = out[2];
    return true;
}
} // namespace H2TriggerFinger
