#pragma once
#include "game/player/native_rig_math.hpp"
#include <limits>

// A held foregrip is one rigid relation. Clamping the two wrists separately
// can leave the visible hand behind after the weapon wrist reaches its limit.
namespace H2ForegripReach {
using namespace NativeCameraMath;
struct Reach {
    Vec3 shoulder{};
    float minimum = 0, maximum = 0;
};
inline bool Bounds(const NativeArmMath::Joints& arm, Reach& output, float precision = 0) {
    const float a = NativeArmMath::Length(Subtract(arm.elbow, arm.shoulder));
    const float b = NativeArmMath::Length(Subtract(arm.wrist, arm.elbow)), sum = a + b;
    if (!Finite(arm.shoulder) || !std::isfinite(sum) || a < .0001f || b < .0001f || sum > 100000.f)
        return false;
    const float margin = std::min(std::min(a, b) * .01f, std::max(sum * .00001f, .000001f));
    // Leave a small numerical reserve so the production arm solver does not
    // independently project a point on the outer reach boundary.
    const float reserve = std::max(margin * 2.f, precision);
    output = {arm.shoulder, std::fabs(a - b) + reserve, sum - reserve};
    return output.minimum < output.maximum;
}
inline bool Inside(Vec3 point, const Reach& reach) {
    const float distance = NativeArmMath::Length(Subtract(point, reach.shoulder));
    return std::isfinite(distance) && distance <= reach.maximum + .00001f;
}
inline Vec3 Project(Vec3 point, const Reach& reach) {
    const auto delta = Subtract(point, reach.shoulder);
    const float distance = NativeArmMath::Length(delta);
    return distance > reach.maximum ? Add(reach.shoulder, Scale(delta, reach.maximum / distance)) : point;
}
// Closest point in the intersection of the two outer reach balls. The left
// ball is expressed as allowable RIGHT-wrist positions by removing the rigid
// weapon-to-foregrip offset. Neither arm nor the weapon mesh is rescaled.
inline bool Constrain(const NativeArmMath::Joints (&arms)[2], CameraPose (&hand)[2]) {
    if (!ValidatePose(hand[0], .05f) || !ValidatePose(hand[1], .05f))
        return false;
    float ulp = 0;
    const auto coordinatePrecision = [&](Vec3 value) {
        for (const float coordinate : {value.x, value.y, value.z})
            ulp = std::max(ulp,
                           std::nextafter(coordinate, std::numeric_limits<float>::infinity()) - coordinate);
    };
    for (unsigned side = 0; side < 2; ++side) {
        coordinatePrecision(hand[side].position);
        coordinatePrecision(arms[side].shoulder);
        coordinatePrecision(arms[side].elbow);
        coordinatePrecision(arms[side].wrist);
    }
    Reach left, right;
    if (!Bounds(arms[0], left, ulp * 8.f) || !Bounds(arms[1], right, ulp * 8.f))
        return false;
    const auto offset = Subtract(hand[0].position, hand[1].position);
    // Subtract a common origin before the sphere-intersection arithmetic.
    // Large mission coordinates must not round the circle boundary itself.
    const auto origin = right.shoulder;
    right.shoulder = {};
    left.shoulder = Subtract(Subtract(left.shoulder, origin), offset);
    const auto requested = Subtract(hand[1].position, origin);
    Vec3 selected = requested;
    if (!Inside(requested, left) || !Inside(requested, right)) {
        const auto onRight = Project(requested, right), onLeft = Project(requested, left);
        if (Inside(onRight, left))
            selected = onRight;
        else if (Inside(onLeft, right))
            selected = onLeft;
        else {
            const auto between = Subtract(left.shoulder, right.shoulder);
            const float distance = NativeArmMath::Length(between);
            if (!std::isfinite(distance) || distance < .000001f || distance > left.maximum + right.maximum)
                return false;
            const auto along = Scale(between, 1.f / distance);
            const double axial = (double(right.maximum) * right.maximum -
                                  double(left.maximum) * left.maximum + double(distance) * distance) /
                                 (2. * distance);
            const double radius2 = double(right.maximum) * right.maximum - axial * axial;
            if (radius2 < -.0001)
                return false;
            const auto center = Add(right.shoulder, Scale(along, static_cast<float>(axial)));
            const auto delta = Subtract(requested, center);
            Vec3 radial;
            if (!NativeArmMath::Unit(Subtract(delta, Scale(along, Dot(delta, along))), radial)) {
                auto fallback = hand[1].basis.up;
                if (!NativeArmMath::Unit(Subtract(fallback, Scale(along, Dot(fallback, along))), radial)) {
                    fallback = hand[1].basis.forward;
                    if (!NativeArmMath::Unit(Subtract(fallback, Scale(along, Dot(fallback, along))), radial))
                        return false;
                }
            }
            selected = Add(center, Scale(radial, static_cast<float>(std::sqrt(std::max(0., radius2)))));
        }
    }
    const auto weapon = Add(selected, origin), support = Add(weapon, offset);
    // Extremely folded configurations have no reliable native arm plane.
    // Refuse the hold rather than detach a wrist through a second clamp.
    const float r = NativeArmMath::Length(Subtract(selected, right.shoulder));
    const float l = NativeArmMath::Length(Subtract(selected, left.shoulder));
    if (!Inside(selected, right) || !Inside(selected, left) || r < right.minimum || l < left.minimum ||
        !Finite(support))
        return false;
    hand[1].position = weapon;
    hand[0].position = support;
    return true;
}
} // namespace H2ForegripReach
