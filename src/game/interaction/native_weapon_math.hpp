#pragma once
#include <cstdint>
#include "game/player/native_camera_math.hpp"
// H2 uses the same checked F/U/R transform and controller finger axis.
namespace NativeWeaponMath {
using namespace NativeCameraMath;
inline Vec3 Transform(const Basis& matrix, Vec3 vector) {
    return Add(Add(Scale(matrix.right, vector.x), Scale(matrix.up, vector.y)),
               Scale(matrix.forward, vector.z));
}
inline bool MuzzlePoint(const CameraPose& root, Vec3 alignPosition, Vec3& output) {
    if (!ValidatePose(root, .05f) || !Finite(alignPosition) || Dot(alignPosition, alignPosition) > 1000000.f)
        return false;
    const Vec3 result = Add(root.position, Transform(root.basis, alignPosition));
    if (!Finite(result))
        return false;
    output = result;
    return true;
}
inline bool ControllerAim(const CameraPose& wrist, Vec3 muzzle, float range, float maximumDistance,
                          Vec3& output, Vec3* direction = nullptr) {
    if (!ValidatePose(wrist, .05f) || !Finite(muzzle) || !std::isfinite(range) || range < 1.f ||
        range > 1000000.f || !std::isfinite(maximumDistance) || maximumDistance <= 0.f ||
        maximumDistance > 100000.f)
        return false;
    const Vec3 offset = Subtract(muzzle, wrist.position);
    if (Dot(offset, offset) > maximumDistance * maximumDistance)
        return false;
    // NativeHandsMath's wrist +X/finger axis is its matrix's final row.
    // It equals the controller's -Z ray for both hands, including left/right
    // thumb mirroring. CameraPose::basis.forward would point across the grip.
    Vec3 ray = wrist.basis.right;
    const float length = std::sqrt(Dot(ray, ray));
    if (!std::isfinite(length) || length < .9f || length > 1.1f)
        return false;
    ray = Scale(ray, 1.f / length);
    const Vec3 result = Add(muzzle, Scale(ray, range));
    if (!Finite(result))
        return false;
    output = result;
    if (direction)
        *direction = ray;
    return true;
}
// H2 player reload request mask: bit 0 is the right firearm and bit 1
// is the left firearm. Preserve unrelated native flags.
inline std::uint32_t ReloadBit(unsigned side) {
    return side == 0 ? 2u : side == 1 ? 1u : 0u;
}
// H2 native null reload argument resolves player->vtable[4D4], the raw
// RIGHT-hand item; do not confuse it with a missing/equipped left item.
inline std::uintptr_t ReloadItem(std::uintptr_t argument, std::uintptr_t rightItem) {
    return argument ? argument : rightItem;
}
inline bool AllowNativeReload(int magazine, std::uint32_t requests, unsigned side) {
    const auto bit = ReloadBit(side);
    // A nonempty weapon can enter the stock chamber action. The game's
    // implicit empty-magazine reload needs an explicit request in VR.
    return !bit || magazine != 0 || (requests & bit) != 0;
}
inline bool CanRequestReload(int nativeReserve, bool nativeInfiniteAmmo) {
    return nativeReserve > 0 || nativeInfiniteAmmo;
}
inline bool ReloadPressed(bool controllerA, bool keyboardR) {
    return controllerA || keyboardR;
}
inline bool LeftFireAllowed(bool armed, bool trigger, bool reloading) {
    return armed && trigger && !reloading;
}
inline bool NeedLeftReloadFallback(bool leftNeedsReload, bool rightReloadable) {
    // The native R handler queues both guns if the right one needs reload,
    // but exits before examining the left when the right gun is full/absent.
    return leftNeedsReload && !rightReloadable;
}
inline bool ScopedLeftFactory(bool installed, unsigned kind, std::uintptr_t actor, std::uintptr_t leasePlayer,
                              std::uintptr_t leaseItem, std::uintptr_t currentItem, bool leftActive,
                              std::uint32_t leftRef, bool rightActive, std::uint32_t rightRef,
                              bool clipValid) {
    return installed && kind == 0xCu && actor && actor == leasePlayer && leaseItem &&
           currentItem == leaseItem && leftActive && rightActive && leftRef && rightRef &&
           leftRef != rightRef && clipValid;
}
// Right reload requested by H2's native per-item reload dispatcher. With two
// distinct held firearms, player factory's D path creates action 1000000A;
// for dual pistols its animation pointer is null and it immediately fills
// the magazine. The base factory's D action owns the original right-hand clip.
inline bool ScopedRightFactory(bool installed, unsigned kind, std::uintptr_t actor,
                               std::uintptr_t leasePlayer, std::uintptr_t leaseItem,
                               std::uintptr_t currentItem, bool leftActive, std::uint32_t leftRef,
                               bool rightActive, std::uint32_t rightRef, bool clipValid,
                               bool verifiedSharedPistol = false) {
    return installed && kind == 0xDu && actor && actor == leasePlayer && leaseItem &&
           currentItem == leaseItem && leftActive && rightActive && leftRef && rightRef &&
           (leftRef != rightRef || verifiedSharedPistol) && clipValid;
}
// One controller press may need both different guns; the native H2 loop
// only services the left item automatically when item types match. Retain the
// exact item identity while the native right-hand action gets first chance.
struct PendingLeftReload {
    std::uintptr_t player = 0, item = 0;
    std::uint32_t leftRef = 0, rightRef = 0, start = 0;
    bool waitingRight = false, sawBusy = false;
    void Reset() { *this = {}; }
    void Enqueue(std::uintptr_t actor, std::uintptr_t weapon, std::uint32_t left, std::uint32_t right,
                 std::uint32_t tick, bool waitRight) {
        if (player == actor && item == weapon && leftRef == left && rightRef == right)
            return;
        player = actor;
        item = weapon;
        leftRef = left;
        rightRef = right;
        start = tick;
        waitingRight = waitRight;
        sawBusy = false;
    }
    bool Matches(bool valid, std::uintptr_t actor, std::uintptr_t weapon, std::uint32_t left,
                 std::uint32_t right) const {
        return valid && item && player == actor && item == weapon && leftRef == left && rightRef == right;
    }
    bool Ready(std::uint32_t tick, bool busy, bool rightRequest) {
        if (busy) {
            sawBusy = true;
            return false;
        }
        if (waitingRight && rightRequest && tick - start < 2000u)
            return false;
        return !waitingRight || sawBusy || tick - start >= 250u;
    }
};
struct ReloadButton {
    bool armed = false, down = false;
    bool Step(bool valid, bool pressed) {
        if (!valid) {
            armed = false;
            down = false;
            return false;
        }
        if (!pressed) {
            armed = true;
            down = false;
            return false;
        }
        const bool edge = armed && !down;
        down = true;
        return edge;
    }
};
template <class Reader> bool WeaponClass(std::uintptr_t item, Reader read) {
    std::uintptr_t info = 0, visited[32]{};
    if (!item || !read(item + 0xC, info))
        return false;
    for (unsigned count = 0; info && count < 32; ++count) {
        for (unsigned i = 0; i < count; ++i)
            if (visited[i] == info)
                return false;
        visited[count] = info;
        std::uint32_t type = 0;
        if (!read(info + 0x23, type))
            return false;
        if (type == 0x1007D2)
            return true; // ZItemWeapon, H2 factory 0x47A6E0.
        if (!read(info + 0xC, info))
            return false;
    }
    return false;
}
} // namespace NativeWeaponMath
