#pragma once
#include "game/player/native_camera_math.hpp"
#include <algorithm>
#include <cstdint>

namespace NativeScopeMath {
using namespace NativeCameraMath;
struct Proximity {
    bool valid = false, enter = false, stay = false;
    float distance = 0, angle = 0;
};
// Distance is measured from the physical trigger controller to the HMD.
// Native model origins and barrel attachment offsets are not lens positions.
// Directions may still be in world space so the foregrip-constrained barrel,
// rather than the raw controller rotation, supplies angular alignment.
inline Proximity EvaluateDirections(const float* head, const Vec3& eyes, const Vec3& triggerController,
                                    Vec3 headForward, Vec3 gunForward, float enterDistance = .32f,
                                    float exitDistance = .45f) {
    Proximity out;
    if (!head || !Finite(eyes) || !Finite(triggerController) || !Finite(headForward) || !Finite(gunForward) ||
        !std::isfinite(enterDistance) || !std::isfinite(exitDistance) || enterDistance < .1f ||
        exitDistance < enterDistance || exitDistance > .8f)
        return out;
    const Vec3 up{head[3], head[4], head[5]}, delta = Subtract(triggerController, eyes);
    const float h = std::sqrt(Dot(headForward, headForward)), g = std::sqrt(Dot(gunForward, gunForward));
    if (!Finite(up) || std::fabs(Dot(up, up) - 1.f) > .025f || !std::isfinite(h) || !std::isfinite(g) ||
        h < .01f || g < .01f)
        return out;
    headForward = Scale(headForward, 1.f / h);
    gunForward = Scale(gunForward, 1.f / g);
    // Proximity/height use physical tracking space; angular alignment uses
    // matching world directions after the foregrip has constrained the barrel.
    const Vec3 physicalForward{-head[6], -head[7], -head[8]};
    if (!Finite(physicalForward) || std::fabs(Dot(physicalForward, physicalForward) - 1.f) > .025f)
        return out;
    out.distance = std::sqrt(Dot(delta, delta));
    out.angle = std::acos(std::clamp(Dot(headForward, gunForward), -1.f, 1.f)) * 57.2957795f;
    const float vertical = std::fabs(Dot(delta, up)), front = Dot(delta, physicalForward);
    out.valid = true;
    out.enter = out.distance <= enterDistance && vertical <= .18f && front >= -.08f && out.angle <= 25;
    out.stay = out.distance <= exitDistance && vertical <= .25f && front >= -.10f && out.angle <= 40;
    return out;
}
// Use complete tracking-space rows, matching Hands::RotationFromQuat. No
// weapon/socket/wrist calibration changes are part of this gesture.
inline Proximity Evaluate(const float* head, const Vec3& eyes, const float* hand, const Vec3& wrist,
                          float enterDistance = .32f, float exitDistance = .45f) {
    Proximity out;
    if (!head || !hand || !Finite(eyes) || !Finite(wrist) || !std::isfinite(enterDistance) ||
        !std::isfinite(exitDistance) || enterDistance < .1f || exitDistance < enterDistance ||
        exitDistance > .8f)
        return out;
    const Vec3 headForward{-head[6], -head[7], -head[8]}, gunForward{-hand[6], -hand[7], -hand[8]};
    const Vec3 up{head[3], head[4], head[5]}, delta = Subtract(wrist, eyes);
    if (!Finite(headForward) || !Finite(gunForward) || !Finite(up) ||
        std::fabs(Dot(headForward, headForward) - 1) > .025f ||
        std::fabs(Dot(gunForward, gunForward) - 1) > .025f || std::fabs(Dot(up, up) - 1) > .025f)
        return out;
    out.distance = std::sqrt(Dot(delta, delta));
    out.angle = std::acos(std::clamp(Dot(headForward, gunForward), -1.f, 1.f)) * 57.2957795f;
    const float vertical = std::fabs(Dot(delta, up)), front = Dot(delta, headForward);
    out.valid = true;
    out.enter = out.distance <= enterDistance && vertical <= .18f && front >= -.08f && out.angle <= 25;
    out.stay = out.distance <= exitDistance && vertical <= .25f && front >= -.10f && out.angle <= 40;
    return out;
}
// A shouldered rifle places the trigger below the eyepiece. The actual
// two-hand barrel still has to line up with the headset before entry.
inline Proximity RifleProximity(const float* head, Vec3 eyes, const float* barrel, Vec3 trigger,
                                bool supported) {
    if (!supported)
        return Evaluate(head, eyes, barrel, trigger);
    auto p = Evaluate(head, eyes, barrel, trigger, .39f, .51f);
    if (!p.valid)
        return p;
    const auto d = Subtract(trigger, eyes);
    const float height = Dot(d, {head[3], head[4], head[5]});
    const float front = Dot(d, {-head[6], -head[7], -head[8]});
    p.enter = p.distance <= .39f && height >= -.245f && height <= .18f && front >= -.10f && p.angle <= 32.f;
    p.stay = p.distance <= .51f && height >= -.30f && height <= .25f && front >= -.13f && p.angle <= 45.f;
    return p;
}
enum class Command { None, Enter, Exit };
constexpr unsigned NativeView(unsigned state, bool active) {
    return active && (state == 1 || state == 2 || state == 3) ? state : 0;
}
// The engine's per-shot coolioFIRE message can itself open ScopeCamera.
// Only the mod's confirmed or pending near-head scope owns that message.
constexpr bool BlockFireMessage(bool vrReady, bool samePlayer, bool scopedWeapon, bool ownOptic) {
    return vrReady && samePlayer && scopedWeapon && !ownOptic;
}
constexpr bool ScopeReload(bool actionValid, std::uint32_t kind, bool dualReload, unsigned side = 1) {
    return actionValid && (kind == (side ? 0xDu : 0xCu) || dualReload);
}
struct Orientation {
    Vec3 right{}, up{}, back{};
    Basis world{};
    bool valid = false;
    static bool Device(const float* rows) {
        if (!rows)
            return false;
        const Vec3 r{rows[0], rows[1], rows[2]}, u{rows[3], rows[4], rows[5]}, b{rows[6], rows[7], rows[8]};
        return Finite(r) && Finite(u) && Finite(b) && std::fabs(Dot(r, r) - 1) < .025f &&
               std::fabs(Dot(u, u) - 1) < .025f && std::fabs(Dot(b, b) - 1) < .025f &&
               std::fabs(Dot(r, u)) < .025f && Dot(Cross(r, u), b) > .975f;
    }
    bool Capture(const float* source, Vec3 forward, Vec3 worldUp) {
        if (!Device(source) || !Finite(forward) || !Finite(worldUp))
            return false;
        float length = std::sqrt(Dot(forward, forward));
        if (length < .01f)
            return false;
        forward = Scale(forward, 1 / length);
        Vec3 side = Cross(worldUp, forward);
        length = std::sqrt(Dot(side, side));
        if (length < .01f)
            return false;
        side = Scale(side, 1 / length);
        const Basis next{forward, Cross(forward, side), side};
        if (!ValidateBasis(next))
            return false;
        right = {source[0], source[1], source[2]};
        up = {source[3], source[4], source[5]};
        back = {source[6], source[7], source[8]};
        world = next;
        valid = true;
        return true;
    }
    bool ApplyRaw(const float* current, Basis& output) const {
        if (!valid || !Device(current))
            return false;
        const auto map = [&](Vec3 v) {
            return Add(Add(Scale(world.right, Dot(v, right)), Scale(world.up, Dot(v, up))),
                       Scale(world.forward, -Dot(v, back)));
        };
        const Basis next{Scale(map({current[6], current[7], current[8]}), -1),
                         map({current[3], current[4], current[5]}),
                         map({current[0], current[1], current[2]})};
        if (!ValidateBasis(next))
            return false;
        output = next;
        return true;
    }
    bool Apply(const float* current, Basis& output) const {
        Basis raw;
        if (!ApplyRaw(current, raw))
            return false;
        const Vec3 forward = raw.forward;
        // A rifle can roll freely without banking the world in the optic.
        // Use world vertical, with a captured-direction fallback at zenith.
        Vec3 side = Cross({0, 1, 0}, forward);
        float length = std::sqrt(Dot(side, side));
        if (length < .0001f) {
            side = Subtract(world.right, Scale(forward, Dot(world.right, forward)));
            length = std::sqrt(Dot(side, side));
        }
        if (!std::isfinite(length) || length < .0001f)
            return false;
        side = Scale(side, 1.f / length);
        Basis next{forward, Cross(forward, side), side};
        if (!ValidateBasis(next))
            return false;
        output = next;
        return true;
    }
    // On a grip edge both rows describe the same physical instant. Preserve
    // the current world aim, then continue tracking from the new source.
    bool Rebase(const float* before, const float* after) {
        Basis current;
        if (!Apply(before, current) || !Device(after))
            return false;
        right = {after[0], after[1], after[2]};
        up = {after[3], after[4], after[5]};
        back = {after[6], after[7], after[8]};
        world = current;
        return true;
    }
};
struct FaceSpace {
    float side = 0, up = 0, front = 0, distance = 0;
    bool valid = false;
};
inline FaceSpace RelativeToFace(const float* head, Vec3 eyes, Vec3 hand) {
    if (!Orientation::Device(head) || !Finite(eyes) || !Finite(hand))
        return {};
    const auto d = Subtract(hand, eyes);
    return {Dot(d, {head[0], head[1], head[2]}), Dot(d, {head[3], head[4], head[5]}),
            -Dot(d, {head[6], head[7], head[8]}), std::sqrt(Dot(d, d)), true};
}
inline Proximity BinocularNear(FaceSpace p) {
    if (!p.valid)
        return {};
    const bool raised = p.distance <= .32f && std::fabs(p.up) <= .17f && p.front >= .025f;
    const bool retained = p.distance <= .44f && std::fabs(p.up) <= .25f && p.front >= -.05f;
    return {true, raised, retained, p.distance, 0.f};
}
inline bool GogglesNear(FaceSpace p) {
    return p.valid && p.distance <= .28f && std::fabs(p.up) <= .15f && p.front >= .025f;
}
struct GoggleRemoval {
    bool armed = false, holding = false;
    float startSide = 0, startFront = 0;
    bool Step(FaceSpace p, unsigned side, float grip) {
        if (!p.valid || !std::isfinite(grip)) {
            *this = {};
            return false;
        }
        if (grip <= .25f) {
            armed = true;
            holding = false;
            return false;
        }
        const float outward = side ? p.side : -p.side;
        if (holding) {
            if (outward >= startSide + .075f || p.front >= startFront + .10f) {
                holding = false;
                return true;
            }
        } else if (grip >= .65f && armed) {
            armed = false;
            if (outward >= .085f && outward <= .275f && std::fabs(p.up) <= .16f && p.front >= -.15f &&
                p.front <= .19f && p.distance <= .29f) {
                holding = true;
                startSide = outward;
                startFront = p.front;
            }
        }
        return false;
    }
};
inline bool OpticalTarget(const CameraPose& optical, float range, Vec3& target) {
    if (!ValidatePose(optical) || !std::isfinite(range) || range < 100 || range > 1000000)
        return false;
    const auto next = Add(optical.position, Scale(optical.basis.forward, range));
    if (!Finite(next))
        return false;
    target = next;
    return true;
}
struct Gesture {
    std::uintptr_t owner = 0, weapon = 0;
    bool pending = false, entering = false, blocked = false, requested = false, wasActive = false;
    std::uint32_t since = 0, lastRequest = 0;
    void Reset() { *this = {}; }
    Command Tick(std::uintptr_t player, std::uintptr_t item, bool active, bool allowed, bool fresh,
                 bool reload, const Proximity& proximity, std::uint32_t now) {
        if (owner != player || weapon != item) {
            Reset();
            owner = player;
            weapon = item;
        }
        if (wasActive && !active && !requested)
            blocked = true; // native/manual exit stays closed until lowered
        if (active)
            requested = false;
        wasActive = active;
        const bool stay = fresh && proximity.valid && proximity.stay;
        if (!stay)
            blocked = false;
        if (!allowed || !fresh || reload) {
            pending = false;
            if (reload)
                blocked = true;
            if (active && (!lastRequest || now - lastRequest >= 250)) {
                lastRequest = now;
                return Command::Exit;
            }
            return Command::None;
        }
        const bool want = active ? !stay : (!blocked && proximity.valid && proximity.enter);
        if (!want) {
            pending = false;
            return Command::None;
        }
        if (!pending || entering == active) {
            pending = true;
            entering = !active;
            since = now;
            return Command::None;
        }
        if (now - since < (active ? 180u : 120u) || (lastRequest && now - lastRequest < 250))
            return Command::None;
        pending = false;
        lastRequest = now;
        requested = !active;
        return active ? Command::Exit : Command::Enter;
    }
};
} // namespace NativeScopeMath
