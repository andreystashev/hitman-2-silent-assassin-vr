#pragma once
#include "h2_item_motion.hpp"

namespace H2TruckBed {
using namespace NativeCameraMath;
using H2ItemMotion::PickupLocal;
using H2ItemMotion::PickupWorld;

// CheckInsideBox has vertical Y in the military truck, vertical Z in
// the covered trucks. Normalize it once to floor-relative coordinates.
struct Bed {
    CameraPose floor{};
    Vec3 half{};
    Vec3 Local(Vec3 point) const { return PickupLocal(floor.basis, Subtract(point, floor.position)); }
    bool Contains(Vec3 p, float margin = 0.f) const {
        return std::abs(p.x) <= half.x - margin && std::abs(p.z) <= half.z - margin;
    }
    bool Passenger(Vec3 feet) const {
        const auto p = Local(feet);
        // The ride controller raises the actor origin by about 48 cm on
        // attachment. Include a raised or standing origin within the bed,
        // while excluding the roof and the surrounding ground.
        return Contains(p, 3.f) && p.y >= -24.f && p.y <= std::min(half.y * 2.f - 24.f, 150.f);
    }
};
inline bool FromBox(CameraPose box, Vec3 extents, Bed& bed) {
    if (!ValidatePose(box, .06f) || !Finite(extents))
        return false;
    if (std::fabs(box.basis.forward.y) > .75f) {
        const float sign = box.basis.forward.y > 0 ? 1.f : -1.f;
        const auto up = Scale(box.basis.forward, sign);
        box.basis.forward = Scale(box.basis.up, -sign);
        box.basis.up = up;
        std::swap(extents.y, extents.z);
    } else if (std::fabs(box.basis.right.y) > .75f) {
        const float sign = box.basis.right.y > 0 ? 1.f : -1.f;
        const auto up = Scale(box.basis.right, sign);
        box.basis.right = Scale(box.basis.up, -sign);
        box.basis.up = up;
        std::swap(extents.x, extents.y);
    } else if (box.basis.up.y < -.75f) {
        box.basis.up = Scale(box.basis.up, -1.f);
        box.basis.forward = Scale(box.basis.forward, -1.f);
    }
    if (box.basis.up.y < .75f || extents.x < 65 || extents.x > 180 || extents.y < 65 || extents.y > 200 ||
        extents.z < 120 || extents.z > 400)
        return false;
    box.position = Subtract(box.position, Scale(box.basis.up, extents.y));
    bed = {box, extents};
    return true;
}
// The military truck in Tubeway Torpedo has this authored cargo volume.
// The same model in St Petersburg Stakeout carries only road position boxes.
inline bool MilitaryVolume(Vec3 model, CameraPose& local, Vec3& half) {
    if (!Finite(model) || model.x < 120.f || model.x > 140.f || model.y < 185.f || model.y > 210.f ||
        model.z < 380.f || model.z > 420.f)
        return false;
    local = {{{0, 0, -1}, {0, 1, 0}, {-1, 0, 0}}, {.76f, 101.15f, -146.87f}};
    half = {120.f, 100.f, 190.f};
    return true;
}
// Hidden Valley's covered truck has a vertically rotated authored box.
inline bool CoveredVolume(Vec3 model, CameraPose& local, Vec3& half) {
    if (!Finite(model) || model.x < 130.f || model.x > 150.f || model.y < 160.f || model.y > 195.f ||
        model.z < 410.f || model.z > 550.f)
        return false;
    local = {{{0, 1, 0}, {0, 0, -1}, {1, 0, 0}}, {.58f, 118.34f, -115.02f}};
    half = {120.f, 300.f, 120.f};
    return true;
}
inline CameraPose VolumeWorld(const CameraPose& vehicle, const CameraPose& local) {
    const auto axis = [&](Vec3 v) { return PickupWorld({vehicle.basis, {}}, v); };
    return {{axis(local.basis.forward), axis(local.basis.up), axis(local.basis.right)},
            PickupWorld(vehicle, local.position)};
}
struct Drop {
    Vec3 start{}, end{}, pivot{};
    Basis basis{};
    float duration = 0.f;
    CameraPose Pose(const Bed& bed, float seconds) const {
        const auto t = std::clamp(seconds / duration, 0.f, 1.f);
        auto point = Add(start, Scale(Subtract(end, start), t));
        point.y = start.y + (end.y - start.y) * t * t;
        const auto vector = [&](Vec3 v) { return PickupWorld({bed.floor.basis, {}}, v); };
        return {{vector(basis.forward), vector(basis.up), vector(basis.right)},
                PickupWorld(bed.floor, Subtract(point, pivot))};
    }
};
inline bool Place(const Bed& bed, const CameraPose& item, Vec3 velocity, Vec3 low, Vec3 high, Drop& drop) {
    if (!ValidatePose(item, .06f) || !Finite(velocity) || !Finite(low) || !Finite(high))
        return false;
    const auto vector = [&](Vec3 v) { return PickupLocal(bed.floor.basis, v); };
    const Basis axis{vector(item.basis.forward), vector(item.basis.up), vector(item.basis.right)};
    const auto start = bed.Local(H2ItemMotion::PropCenter(item, low, high));
    const auto v = vector(velocity);
    // A deliberate throw or a release beyond the tailgate keeps stock physics.
    if (!bed.Contains(start) || start.y < -5.f || start.y > bed.half.y * 2.f + 5.f ||
        Dot(v, v) > 1.15f * 1.15f)
        return false;
    const auto pivot = H2ItemMotion::PropCenter({axis, {}}, low, high);
    const auto height = H2ItemMotion::PropOnGround(axis, low, high, {}, 100.f).y + pivot.y;
    const float seconds = std::sqrt(std::max(0.f, start.y - height) / 490.f);
    const Vec3 end{start.x + v.x * 100.f * seconds, height, start.z + v.z * 100.f * seconds};
    if (!bed.Contains(end, 2.f))
        return false;
    drop = {start, end, pivot, axis, std::max(.01f, seconds)};
    return true;
}
} // namespace H2TruckBed
