#pragma once
#include "game/player/native_camera_math.hpp"
#include <cstring>

namespace H2FirearmGrip {
using namespace NativeCameraMath;

inline Vec3 Transform(const Basis& basis, Vec3 v) {
    return Add(Add(Scale(basis.right, v.x), Scale(basis.up, v.y)), Scale(basis.forward, v.z));
}

struct Fit {
    float halfWidth = .015f;
    float front = .023f;
    float triggerForward = .045f;
    float triggerUp = .034f;
};
struct Model {
    Vec3 contact{}, trigger{};
    Basis axes{};
    Fit fit{};
};

inline Fit ModelFit(const char* name) {
    if (!name)
        return {};
    struct Entry {
        const char* name;
        Fit fit;
    };
    constexpr Entry entries[] = {
        {"GunHardballer", {.013f, .021f, .042f, .035f}},
        {"GunHardballerSilenced", {.013f, .021f, .042f, .035f}},
        {"GunBeretta92", {.016f, .024f, .049f, .035f}},
        {"GunBeretta92Silenced", {.016f, .024f, .049f, .035f}},
        {"GunColtPython", {.019f, .025f, .047f, .038f}},
        {"GunDesertEagle", {.018f, .027f, .040f, .022f}},
        {"GunPSM", {.011f, .018f, .031f, .028f}},
        {"GunRuger22Silenced", {.013f, .020f, .035f, .032f}},
        {"GunSawnOffShotgun", {.016f, .031f, .057f, .018f}},
        {"RifleShotgun", {.018f, .031f, .060f, .022f}},
        {"RifleFranchiSpas12", {.018f, .027f, .051f, .031f}},
        {"RifleAKSU", {.016f, .027f, .049f, .038f}},
        {"RifleM4A1", {.016f, .029f, .049f, .036f}},
        {"RifleM60", {.020f, .030f, .049f, .032f}},
        {"RifleSniperBarrettM95", {.018f, .031f, .058f, .034f}},
        {"RifleSniperCrossbow", {.020f, .030f, .052f, .034f}},
        {"RifleSniperDragunov", {.021f, .033f, .058f, .035f}},
        {"RifleSniperDragunovFakeAmmo", {.021f, .033f, .058f, .035f}},
        {"RifleSniperR93", {.018f, .030f, .053f, .034f}},
        {"RifleSniperWaltherCustom", {.021f, .033f, .055f, .034f}},
        {"RifleSniperWaltherWA2000", {.021f, .033f, .055f, .034f}},
        {"SmgMP5", {.016f, .025f, .047f, .034f}},
        {"SmgMP5SD6", {.016f, .025f, .047f, .034f}},
        {"SmgUzi", {.017f, .030f, .064f, .056f}},
    };
    for (const auto& e : entries)
        if (!std::strcmp(name, e.name))
            return e.fit;
    return {};
}

// The original PosBox_Hand is a wrist socket, behind the handle. The
// projectile align identifies the asset's barrel axis. Use the magazine's
// authored centre for pistols with that node, or the trigger-relative handle
// centre for long guns that expose a trigger transform.
inline bool ReadModel(Vec3 socket, Vec3 muzzle, float units, const Vec3* magazine, const Vec3* trigger,
                      Model& out, Fit fit = {}) {
    if (!Finite(socket) || !Finite(muzzle) || !std::isfinite(units) || units <= 0)
        return false;
    const auto delta = Scale(Subtract(muzzle, socket), 1.f / units);
    const float x = std::fabs(delta.x), z = std::fabs(delta.z);
    if (std::max(x, z) < .055f || std::max(x, z) > 1.8f || std::min(x, z) * 1.6f > std::max(x, z))
        return false;
    const Vec3 barrel =
        x > z ? Vec3{std::copysign(1.f, delta.x), 0, 0} : Vec3{0, 0, std::copysign(1.f, delta.z)};
    const Vec3 up{0, 1, 0};
    Model model;
    model.axes = {barrel, up, Cross(up, barrel)};
    model.fit = fit;
    model.contact = Add(socket, Scale(barrel, std::min(.075f, std::max(x, z) * .32f) * units));
    // Several wrist sockets sit on the outside of the visible grip. The
    // authored muzzle identifies the transverse centre of those assemblies.
    const auto lateral = Dot(delta, model.axes.right);
    if (std::abs(lateral) < .045f)
        model.contact = Add(model.contact, Scale(model.axes.right, lateral * units));
    if (magazine && Finite(*magazine)) {
        const auto v = Scale(Subtract(*magazine, socket), 1.f / units);
        if (Dot(v, v) < .034f && Dot(v, barrel) > .014f)
            model.contact = *magazine;
    } else if (trigger && Finite(*trigger)) {
        const auto v = Scale(Subtract(*trigger, socket), 1.f / units);
        if (Dot(v, v) < .08f && Dot(v, barrel) > .035f)
            model.contact = Subtract(
                *trigger, Scale(Add(Scale(barrel, fit.triggerForward), Scale(up, fit.triggerUp)), units));
    }
    model.trigger =
        Add(model.contact, Scale(Add(Scale(barrel, fit.triggerForward), Scale(up, fit.triggerUp)), units));
    const auto triggerCentre = Dot(Subtract(muzzle, model.trigger), model.axes.right);
    if (std::abs(triggerCentre) < .045f * units)
        model.trigger = Add(model.trigger, Scale(model.axes.right, triggerCentre));
    if (trigger && Finite(*trigger)) {
        const auto v = Scale(Subtract(*trigger, model.contact), 1.f / units);
        const auto distance = Dot(v, barrel);
        if (distance > .016f && distance < .10f && std::abs(v.y) < .075f &&
            std::abs(Dot(v, model.axes.right)) < .035f)
            model.trigger = *trigger;
    }
    out = model;
    return true;
}

inline Vec3 Palm(const CameraPose& wrist, float units, Vec3 middle, Vec3 ring) {
    if (Finite(middle) && Finite(ring)) {
        const auto knuckles = Scale(Add(middle, ring), .5f);
        const auto center = Add(knuckles, Transform(wrist.basis, {.017f * units, 0, .021f * units}));
        const auto offset = Scale(Subtract(center, wrist.position), 1.f / units);
        const float fingersAxis = Dot(offset, wrist.basis.right);
        if (Finite(center) && fingersAxis >= .04f && fingersAxis <= .18f && Dot(offset, offset) < .04f)
            return center;
    }
    return Add(wrist.position, Transform(wrist.basis, {.108f * units, 0, .025f * units}));
}

inline Vec3 Palm(const CameraPose& wrist, float units, const CameraPose (&fingers)[5][3], bool haveFingers) {
    return haveFingers ? Palm(wrist, units, fingers[2][0].position, fingers[3][0].position)
                       : Add(wrist.position, Transform(wrist.basis, {.108f * units, 0, .025f * units}));
}

// Output is rigid, with the scale applied around the actual model contact.
// The two hands mirror thumb direction and share the same barrel axis.
inline CameraPose Mounted(const Model& model, const CameraPose& wrist, Vec3 palm, unsigned side,
                          float scale) {
    const auto top = Scale(wrist.basis.up, side == 0 ? -1.f : 1.f);
    const auto barrel = wrist.basis.right;
    const Basis socket{barrel, top, Cross(top, barrel)};
    const auto axis = [&](Vec3 v) {
        return Transform(socket,
                         {Dot(v, model.axes.right), Dot(v, model.axes.up), Dot(v, model.axes.forward)});
    };
    const Basis modelBasis{axis({0, 0, 1}), axis({0, 1, 0}), axis({1, 0, 0})};
    return {modelBasis, Subtract(palm, Scale(Transform(modelBasis, model.contact), scale))};
}

} // namespace H2FirearmGrip
