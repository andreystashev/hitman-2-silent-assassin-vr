#pragma once
#include "h2_physical_reload.hpp"
#include "game/player/native_camera_math.hpp"
#include <array>
#include <cstring>

namespace H2BreakAction {
inline bool Weapon(const char* name) {
    return name && (!std::strcmp(name, "RifleShotgun") || !std::strcmp(name, "GunSawnOffShotgun"));
}
inline bool Revolver(const char* name) {
    return name && !std::strcmp(name, "GunColtPython");
}

enum class Load { Empty, Live, Spent };
enum class Grip { None, OpenBarrel, CloseBarrel, LiveRound };
inline bool Reloadable(Load load) {
    return load != Load::Live;
}
inline bool Visible(Load load) {
    return load == Load::Live;
}

// Both native cartridge meshes have their rim on the positive axis.
inline float TipOffset(bool revolver, float units) {
    return (revolver ? -.017f : -.028f) * units;
}
inline NativeCameraMath::CameraPose InHand(unsigned side, float units, bool revolver, bool crossbow = false) {
    using namespace NativeCameraMath;
    const Vec3 thumb{0, side ? 1.f : -1.f, 0};
    const Vec3 rim{-1.f, 0, 0};
    const float reach = crossbow ? .308f : revolver ? .137f : .110f;
    return {{Cross(rim, thumb), thumb, rim}, Scale({reach, .027f * thumb.y, .054f}, units)};
}

struct State {
    std::array<Load, 6> chambers{};
    unsigned capacity = 2;
    Grip grip = Grip::None;
    bool open = false, armed = false, initialized = false;
    std::uint32_t changed = 0;
    float from = 0.f;
    unsigned heldRounds = 0;
    int receiver = -1;
    std::uint32_t dockStarted = 0, lastContact = 0;

    int Loaded() const { return std::count(chambers.begin(), chambers.begin() + capacity, Load::Live); }
    bool Carrying() const { return grip == Grip::LiveRound; }
    int Find(Load load) const {
        const auto end = chambers.begin() + capacity;
        const auto at = std::find(chambers.begin(), end, load);
        return at == end ? -1 : static_cast<int>(at - chambers.begin());
    }
    void Observe(int loaded) {
        loaded = std::clamp(loaded, 0, static_cast<int>(capacity));
        if (!initialized || loaded > Loaded()) {
            for (unsigned i = 0; i < capacity; ++i)
                chambers[i] = static_cast<int>(i) < loaded ? Load::Live : Load::Empty;
            initialized = true;
            return;
        }
        // The shotgun ejects fired cases on opening. Never expose a spent
        // shell as a second pickup next to the surviving live round.
        const auto fired = capacity == 2 ? Load::Empty : Load::Spent;
        for (int live = Loaded(); live > loaded; --live)
            chambers[Find(Load::Live)] = fired;
    }
    void CancelGrip() {
        grip = Grip::None;
        heldRounds = 0;
        armed = false;
        receiver = -1;
        dockStarted = lastContact = 0;
    }

    int Receiver(const std::array<NativeCameraMath::Vec3, 6>& mouths, NativeCameraMath::Vec3 tip,
                 NativeCameraMath::Vec3 palm, float units, std::uint32_t now) {
        using namespace NativeCameraMath;
        // The wrist rolls as Grip opens. Once the cartridges touch the
        // breech, keep the chosen pair through that short withdrawal.
        const auto distance = [&](unsigned i) {
            const auto a = Subtract(tip, mouths[i]), b = Subtract(palm, mouths[i]);
            return std::min(Dot(a, a), Dot(b, b));
        };
        const float catchRadius = (capacity == 6 ? .098f : .085f) * units;
        const float holdRadius = .155f * units;
        float best = catchRadius * catchRadius;
        int next = -1;
        for (unsigned i = 0; i < capacity; ++i) {
            if (!Reloadable(chambers[i]))
                continue;
            const float d = distance(i);
            if (static_cast<int>(i) == receiver) {
                if (d <= catchRadius * catchRadius) {
                    lastContact = now;
                    return receiver;
                }
                if (d < holdRadius * holdRadius && now - lastContact <= 260)
                    return receiver;
            }
            if (d < best) {
                best = d;
                next = static_cast<int>(i);
            }
        }
        if (next >= 0)
            lastContact = now;
        return next;
    }
    float Opening(std::uint32_t now) const {
        const float t = changed ? std::clamp(static_cast<float>(now - changed) / 135.f, 0.f, 1.f) : 1.f;
        return from + ((open ? 1.f : 0.f) - from) * t * t * (3.f - 2.f * t);
    }
    void SetOpen(bool next, std::uint32_t now) {
        from = Opening(now);
        open = next;
        changed = now;
        CancelGrip();
    }
    bool BlocksShot(std::uint32_t now) const { return open || (changed && now - changed < 135); }
};

inline H2PhysicalReload::Ammo Ready(H2PhysicalReload::Ammo ammo) {
    ammo.chamber = ammo.loaded > 0;
    return ammo;
}
inline bool Extract(H2PhysicalReload::Ammo& ammo) {
    if (ammo.loaded < 1 || (!ammo.infinite && ammo.reserve >= H2PhysicalReload::MaxReserve))
        return false;
    --ammo.loaded;
    ammo.chamber = false;
    if (!ammo.infinite)
        ++ammo.reserve;
    return true;
}
inline unsigned Seat(H2PhysicalReload::Ammo& ammo, unsigned requested = 1, unsigned limit = 2) {
    const auto capacity = static_cast<unsigned>(std::clamp(static_cast<int>(limit) - ammo.loaded, 0, 2));
    const auto available = ammo.infinite ? capacity : static_cast<unsigned>(std::clamp(ammo.reserve, 0, 2));
    const auto count = std::min({capacity, available, requested});
    if (!count)
        return 0;
    ammo.loaded += static_cast<int>(count);
    ammo.chamber = false;
    if (!ammo.infinite)
        ammo.reserve -= static_cast<int>(count);
    return count;
}

inline NativeCameraMath::CameraPose RotateAt(NativeCameraMath::CameraPose pose, NativeCameraMath::Vec3 pivot,
                                             NativeCameraMath::Vec3 axis, float angle) {
    using namespace NativeCameraMath;
    const auto turn = [&](Vec3 v) {
        const float c = std::cos(angle), s = std::sin(angle);
        return Add(Add(Scale(v, c), Scale(Cross(axis, v), s)), Scale(axis, (1.f - c) * Dot(axis, v)));
    };
    pose.basis = {turn(pose.basis.forward), turn(pose.basis.up), turn(pose.basis.right)};
    pose.position = Add(pivot, turn(Subtract(pose.position, pivot)));
    return pose;
}

inline NativeCameraMath::CameraPose OpenPart(NativeCameraMath::CameraPose part, float opening) {
    // Both shotguns use this pivot and 57-degree travel in their stock
    // reload clips. Coordinates are in the original weapon root.
    constexpr NativeCameraMath::Vec3 hinge{0.f, -1.719f, -3.423f};
    return RotateAt(part, hinge, {-1.f, 0.f, 0.f}, .9948f * opening);
}
inline NativeCameraMath::CameraPose OpenCylinder(NativeCameraMath::CameraPose part, float opening) {
    // The Colt's swing-out yoke is below the cylinder, parallel to the barrel.
    constexpr NativeCameraMath::Vec3 hinge{-3.45f, 5.4f, 16.85f};
    return RotateAt(part, hinge, {0, 0, 1}, 1.32f * opening);
}
inline NativeCameraMath::CameraPose CylinderSeat(NativeCameraMath::CameraPose clip, unsigned index,
                                                 float opening) {
    using namespace NativeCameraMath;
    const float angle = static_cast<float>(index) * 1.04719755f;
    const auto& basis = clip.basis;
    const auto centre = Add(
        clip.position, Add(Scale(basis.right, 1.2103f * std::sin(angle)),
                           Add(Scale(basis.up, 2.5855f), Scale(basis.forward, 1.2103f * std::cos(angle)))));
    const CameraPose seat{{Cross(basis.up, basis.right), basis.right, basis.up}, centre};
    return OpenCylinder(seat, opening);
}
} // namespace H2BreakAction
