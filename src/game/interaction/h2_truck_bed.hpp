#pragma once
#include "h2_item_motion.hpp"
#include <string_view>

namespace H2TruckBed {
using namespace NativeCameraMath;
using H2ItemMotion::PickupLocal;
using H2ItemMotion::PickupWorld;

// Also constrain the game's cached bindings. They include keyboard input
// and can outlive a packet from the VR host. Leave a crouched exit while parked.
enum class Override { Stock, Hold, Release };
inline Override PassengerButton(std::string_view name, bool locked) {
    if (name == "Crouch")
        return Override::Hold;
    if (name == "Run" || name == "RunToggle" || name == "Sneak")
        return Override::Release;
    if (locked && (name == "MoveUp" || name == "MoveDown" || name == "MoveLeft" || name == "MoveRight"))
        return Override::Release;
    return Override::Stock;
}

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
        // attachment. Bound both origins to the lower half of the cargo box.
        return Contains(p, 3.f) && p.y >= -24.f && p.y <= std::min(half.y, 86.f);
    }
};
inline bool FromBox(CameraPose box, Vec3 extents, Bed& bed) {
    if (!ValidatePose(box, .06f) || !Finite(extents))
        return false;
    if (box.basis.forward.y > .75f) {
        const auto up = box.basis.forward;
        box.basis.forward = Scale(box.basis.up, -1.f);
        box.basis.up = up;
        std::swap(extents.y, extents.z);
    }
    if (box.basis.up.y < .75f || extents.x < 65 || extents.x > 180 || extents.y < 65 || extents.y > 200 ||
        extents.z < 120 || extents.z > 400)
        return false;
    box.position = Subtract(box.position, Scale(box.basis.up, extents.y));
    bed = {box, extents};
    return true;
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
