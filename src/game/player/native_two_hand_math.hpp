#pragma once
#include "native_camera_math.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string_view>

namespace NativeTwoHandMath {
using namespace NativeCameraMath;
struct Settings {
    float units = 100.f, foregrip = .30f, capture = .20f, supportScale = 1.f;
};
inline bool Valid(const Settings& value) {
    return std::isfinite(value.units) && value.units > 0 && value.units <= 100000 &&
           std::isfinite(value.foregrip) && value.foregrip >= .12f && value.foregrip <= .60f &&
           std::isfinite(value.capture) && value.capture >= .03f && value.capture <= .25f &&
           std::isfinite(value.supportScale) && value.supportScale >= .01f && value.supportScale <= 100.f;
}
// A stock paired Hardballer template also reports hands=2. Treat the exact
// bounded long-gun TEMPLATE name, firearm class, projectile and hands count
// as independent requirements; an instance/display name is insufficient.
inline bool LongGun(bool firearm, bool projectile, unsigned hands, const char* name, std::size_t bytes) {
    if (!firearm || !projectile || hands != 2 || !name || !bytes || bytes > 64)
        return false;
    std::size_t length = 0;
    while (length < bytes && name[length]) {
        const char c = name[length];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
              c == '-'))
            return false;
        ++length;
    }
    if (length == bytes)
        return false;
    // H2 uses RifleAKSU/SmgMP5SD6/ShotgunSpas12 (Contracts adds '_').
    for (const char* prefix : {"Rifle", "Smg", "Shotgun"}) {
        const auto n = std::strlen(prefix);
        if (length > n && !std::memcmp(name, prefix, n) &&
            ((name[n] >= 'A' && name[n] <= 'Z') || (name[n] == '_' && length > n + 1)))
            return true;
    }
    return false;
}
// Apply the shortest proper world rotation taking the original wrist +X
// (the reflected F/U/R matrix's final row) to the support-hand line. This
// preserves controller roll and the native matrix's negative determinant.
inline bool AimAlong(const CameraPose& source, Vec3 direction, CameraPose& output) {
    if (!ValidatePose(source) || !Finite(direction))
        return false;
    const float length = std::sqrt(Dot(direction, direction));
    if (!std::isfinite(length) || length < .0001f)
        return false;
    direction = Scale(direction, 1.f / length);
    const float cosine = std::clamp(Dot(source.basis.right, direction), -1.f, 1.f);
    const Vec3 axis = Cross(source.basis.right, direction);
    const auto turn = [&](Vec3 v) {
        if (cosine < -.9999f) {
            const Vec3 up = source.basis.up;
            return Subtract(Scale(up, 2.f * Dot(up, v)), v);
        }
        return Add(v, Add(Cross(axis, v), Scale(Cross(axis, Cross(axis, v)), 1.f / (1.f + cosine))));
    };
    CameraPose next = source;
    next.basis = {turn(source.basis.forward), turn(source.basis.up), direction};
    if (!ValidatePose(next))
        return false;
    output = next;
    return true;
}
inline Vec3 Transform(const Basis& basis, Vec3 vector) {
    return Add(Add(Scale(basis.right, vector.x), Scale(basis.up, vector.y)), Scale(basis.forward, vector.z));
}
inline Vec3 Inverse(const Basis& basis, Vec3 vector) {
    return {Dot(vector, basis.right), Dot(vector, basis.up), Dot(vector, basis.forward)};
}
inline CameraPose RelativePose(const CameraPose& parent, const CameraPose& world) {
    return {{Inverse(parent.basis, world.basis.forward), Inverse(parent.basis, world.basis.up),
             Inverse(parent.basis, world.basis.right)},
            Inverse(parent.basis, Subtract(world.position, parent.position))};
}
inline CameraPose MirrorSupport(CameraPose pose) {
    const auto mirror = [](Vec3 direction) { return Vec3{direction.x, -direction.y, direction.z}; };
    return {{mirror(pose.basis.forward), Scale(mirror(pose.basis.up), -1.f), mirror(pose.basis.right)},
            mirror(pose.position)};
}
// Contact is the centre of the fore-end in the primary wrist frame, in
// metres. Several stock idle animations have no usable second wrist at all.
// The wrist itself sits behind and beside that contact, cupping the stock.
inline bool StockSupport(std::string_view name, unsigned primary, float units, CameraPose& socket) {
    struct Profile {
        std::string_view model;
        float along, height, lateral;
    };
    constexpr Profile profiles[] = {{"RifleAKSU", .414f, .060f, .033f},
                                    {"RifleM4A1", .385f, .064f, .047f},
                                    {"RifleM60", .465f, .067f, .018f},
                                    {"RifleShotgun", .426f, .064f, .018f},
                                    {"RifleFranchiSpas12", .478f, .052f, .017f},
                                    {"SmgMP5", .357f, .071f, .035f},
                                    {"SmgMP5SD6", .390f, .064f, .034f},
                                    {"SmgUzi", .288f, .054f, .033f},
                                    {"RifleSniperDragunov", .490f, .063f, .017f},
                                    {"RifleSniperDragunovFakeAmmo", .490f, .063f, .017f},
                                    {"RifleSniperR93", .434f, .063f, .017f},
                                    {"RifleSniperBarrettM95", .448f, .077f, .020f},
                                    {"RifleSniperCrossbow", .420f, .060f, .016f},
                                    {"RifleSniperWaltherCustom", .411f, .063f, .017f},
                                    {"RifleSniperWaltherWA2000", .411f, .063f, .017f}};
    if (primary > 1 || !std::isfinite(units) || units <= 0)
        return false;
    for (const auto& p : profiles)
        if (p.model == name) {
            // Fingers rise toward the barrel from below, with the palm facing
            // inward. Mirroring the assembly swaps the supporting thumb too.
            const Basis cup{{0, .8f, .6f}, {-.6f, .48f, -.64f}, {.8f, .36f, -.48f}};
            const Vec3 contact{p.along, p.height, primary ? p.lateral : 0.f};
            const auto wrist = Subtract(contact, Transform(cup, {.096f, 0, .026f}));
            socket = {cup, Scale(wrist, units)};
            if (!primary)
                socket = MirrorSupport(socket);
            return true;
        }
    return false;
}

// Offset only the acquisition zone. Changing the attachment itself moves
// the rendered hand off the stock every time a bolt animation plays.
inline bool MatchesStock(const CameraPose& candidate, const CameraPose& stock, float units) {
    const auto delta = Subtract(candidate.position, stock.position);
    // Reject a valid skeleton in an unrelated equip, idle or aim pose.
    return Dot(delta, delta) <= .0121f * units * units;
}
inline bool OnChargingHandle(Vec3 point, Vec3 handle, Vec3 barrel, float units, bool required,
                             bool nearSupport) {
    if (!std::isfinite(units) || units <= 0 || !Finite(point) || !Finite(handle) || !Finite(barrel))
        return false;
    const auto delta = Scale(Subtract(point, handle), 1.f / units);
    // With a round chambered, keep a deliberate grip on the real handle
    // available. Do not let the whole charging rail claim the fore-end.
    const bool overlap = nearSupport && !required;
    const float along = std::clamp(Dot(delta, barrel),
                                   required  ? -.105f
                                   : overlap ? -.015f
                                             : -.055f,
                                   required  ? .125f
                                   : overlap ? .010f
                                             : .065f);
    const auto miss = Subtract(delta, Scale(barrel, along));
    const float radius = required ? .15f : overlap ? .040f : .085f;
    return Dot(miss, miss) <= radius * radius;
}

inline CameraPose ClearAction(CameraPose socket, const CameraPose& primary, Vec3 action, float units) {
    const auto local = Inverse(primary.basis, Subtract(action, primary.position));
    const auto offset = Subtract(socket.position, local);
    if (Dot(offset, offset) < .0196f * units * units) {
        const float shift = std::clamp(local.x + .145f * units - socket.position.x, 0.f, .065f * units);
        socket.position.x += std::min(shift, std::max(0.f, .68f * units - socket.position.x));
    }
    return socket;
}
// Rotate the AUTHORED support vector onto the physical hand line. A foregrip
// is not generally on wrist +X: native weapons include lateral/height offsets.
inline bool AimSupport(const CameraPose& source, Vec3 local, Vec3 direction, CameraPose& output) {
    if (!ValidatePose(source) || !Finite(local) || !Finite(direction))
        return false;
    Vec3 from = Transform(source.basis, local);
    const float a = std::sqrt(Dot(from, from)), b = std::sqrt(Dot(direction, direction));
    if (!std::isfinite(a) || !std::isfinite(b) || a < .0001f || b < .0001f)
        return false;
    from = Scale(from, 1.f / a);
    direction = Scale(direction, 1.f / b);
    const float cosine = std::clamp(Dot(from, direction), -1.f, 1.f);
    Vec3 axis = Cross(from, direction);
    if (cosine < -.9999f) {
        axis =
            Cross(from, std::fabs(Dot(from, source.basis.up)) < .9f ? source.basis.up : source.basis.forward);
        const float length = std::sqrt(Dot(axis, axis));
        if (length < .0001f)
            return false;
        axis = Scale(axis, 1.f / length);
    }
    const auto turn = [&](Vec3 vector) {
        if (cosine < -.9999f)
            return Subtract(Scale(axis, 2.f * Dot(axis, vector)), vector);
        return Add(vector,
                   Add(Cross(axis, vector), Scale(Cross(axis, Cross(axis, vector)), 1.f / (1.f + cosine))));
    };
    CameraPose next = source;
    next.basis = {turn(source.basis.forward), turn(source.basis.up), turn(source.basis.right)};
    if (!ValidatePose(next))
        return false;
    output = next;
    return true;
}
inline bool ValidSupport(const CameraPose& support, float units) {
    if (!ValidatePose(support, .05f) || !std::isfinite(units) || units <= 0)
        return false;
    const auto local = Scale(support.position, 1.f / units);
    const float length = std::sqrt(Dot(local, local));
    // Arms-down/resting poses point sideways/down, not forward on the gun.
    // Accept a native long-gun hold only, never synthesize a guessed anchor.
    return length >= .12f && length <= .80f && local.x >= .10f && std::fabs(local.y) <= .30f &&
           std::fabs(local.z) <= .30f;
}
// Validate the *original* authored socket, not the enlarged socket against
// the original bounds. The upper bound still rejects implausibly large holds.
inline bool ValidScaledSupport(const CameraPose& support, float units, float factor) {
    if (!std::isfinite(factor) || factor < .01f || factor > 100.f || !ValidatePose(support, .05f) ||
        !std::isfinite(units) || units <= 0)
        return false;
    const float length = std::sqrt(Dot(support.position, support.position)) / units;
    if (!std::isfinite(length) || length > 1.5f)
        return false;
    auto authored = support;
    authored.position = Scale(authored.position, 1.f / factor);
    return ValidSupport(authored, units);
}
// A fore-end spans a section of the barrel. Test the same section for
// focus, reload arbitration and capture. Only the final wrist uses a socket.
constexpr float CaptureRadius = .195f;
inline float SupportDistance(Vec3 span, const CameraPose& primary, Vec3 socket, Vec3 approach, float units) {
    auto local = Inverse(primary.basis, span);
    const float lo = socket.x - .055f * units;
    const float hi = std::max(approach.x, socket.x) + .055f * units;
    socket.x = std::clamp(local.x, lo, hi);
    auto delta = Subtract(local, socket);
    return std::sqrt(Dot(delta, delta)) / units;
}
struct Sample {
    std::uintptr_t player = 0, weapon = 0;
    bool allowed = false;
    float grip = 0;
    CameraPose hand[2]{};
    bool supportValid = false;
    CameraPose support{};
    Vec3 approach{};
    bool useApproach = false;
    unsigned tick = 0, primary = 1;
};
struct Result {
    bool active = false, captured = false, released = false, rejected = false;
    float distance = 0, separation = 0;
    CameraPose hand[2]{};
};
struct Gesture {
    std::uintptr_t player = 0, weapon = 0;
    bool active = false, armed = false, held = false;
    unsigned approachTick = 0;
    // Last successfully applied authored socket, also consumed by the rig.
    // This is refreshed during a hold instead of freezing an equip pose.
    CameraPose capturedSupport{};
    bool Reset() {
        const bool was = active;
        *this = {};
        return was;
    }
    Result Tick(const Settings& settings, const Sample& sample) {
        Result out;
        if (player != sample.player || weapon != sample.weapon) {
            out.released = Reset();
            player = sample.player;
            weapon = sample.weapon;
        }
        const bool valid = sample.player && sample.weapon && sample.allowed && Valid(settings) &&
                           sample.supportValid &&
                           ValidScaledSupport(sample.support, settings.units, settings.supportScale) &&
                           std::isfinite(sample.grip) && sample.grip >= 0 && sample.grip <= 1 &&
                           ValidatePose(sample.hand[0]) && ValidatePose(sample.hand[1]);
        if (!valid) {
            out.released = active || out.released;
            active = armed = held = false;
            approachTick = 0;
            return out;
        }
        const Vec3 delta = Subtract(sample.hand[0].position, sample.hand[1].position);
        out.separation = std::sqrt(Dot(delta, delta)) / settings.units;
        const auto& anchor = sample.support;
        const Vec3 target = sample.useApproach && !active ? sample.approach : anchor.position;
        out.distance = SupportDistance(delta, sample.hand[1], anchor.position, target, settings.units);
        // A foregrip is held, independently of the inventory item's toggle
        // grab. Releasing it must restore the raw wrist immediately, including
        // inside an optical view; analog hysteresis still avoids grip jitter.
        if (sample.grip <= .25f) {
            approachTick = 0;
            held = false;
            armed = true;
            out.released = active || out.released;
            active = false;
            return out;
        }
        const bool pressed = sample.grip >= .65f && !held && armed;
        if (sample.grip >= .65f) {
            held = true;
            armed = false;
        }
        // Allow an early squeeze during the last few centimetres of reach.
        // A grip held across menus or weapon changes never starts this window.
        if (pressed && out.distance <= settings.capture + .095f)
            approachTick = sample.tick;
        if (approachTick && sample.tick - approachTick > 220)
            approachTick = 0;
        if (!active && !pressed && (!approachTick || sample.grip < .65f))
            return out;
        const bool inReach =
            std::isfinite(out.separation) && out.separation >= .12f && out.separation <= .80f;
        if (!inReach || (!active && out.distance > settings.capture)) {
            out.released = active || out.released;
            out.rejected = pressed || active;
            active = false;
            return out;
        }
        CameraPose right;
        if (!AimSupport(sample.hand[1], anchor.position, delta, right)) {
            out.released = active || out.released;
            out.rejected = true;
            active = false;
            return out;
        }
        approachTick = 0;
        capturedSupport = anchor;
        out.hand[1] = right;
        out.hand[0] = sample.hand[0];
        out.hand[0].position = Add(right.position, Transform(right.basis, capturedSupport.position));
        out.hand[0].basis = {Transform(right.basis, capturedSupport.basis.forward),
                             Transform(right.basis, capturedSupport.basis.up),
                             Transform(right.basis, capturedSupport.basis.right)};
        out.captured = !active;
        out.active = active = true;
        return out;
    }
};
// Convert a constrained right wrist back to proper tracking-device rows.
// ControllerTarget uses the default native camera as the common reference;
// this inverse contains no game- or weapon-specific controller offsets.
inline bool DeviceRows(const CameraPose& wrist, float* rows, unsigned primary = 1) {
    if (!rows || !ValidatePose(wrist))
        return false;
    const Basis base;
    const auto tracking = [&](Vec3 v) {
        return Vec3{Dot(v, base.right), Dot(v, base.up), -Dot(v, base.forward)};
    };
    const float sign = primary ? 1.f : -1.f;
    const Vec3 r = tracking(Scale(wrist.basis.forward, -sign)), u = tracking(Scale(wrist.basis.up, sign)),
               b = tracking(Scale(wrist.basis.right, -1.f));
    const float next[9] = {r.x, r.y, r.z, u.x, u.y, u.z, b.x, b.y, b.z};
    for (unsigned i = 0; i < 9; ++i)
        rows[i] = next[i];
    return true;
}
// Evaluate both sides of a grip edge using the SAME physical hand sample.
// A non-committing probe cannot consume the edge before the scope draws.
struct RotationTransition {
    float before[9]{}, after[9]{};
    bool changed = false;
    Result result;
};
inline bool TrackingRotation(Gesture& gesture, const Settings& settings, const Sample& sample,
                             const float* raw, bool commit, RotationTransition& out) {
    if (!raw)
        return false;
    for (unsigned i = 0; i < 9; ++i)
        if (!std::isfinite(raw[i]))
            return false;
    RotationTransition next;
    std::memcpy(next.before, raw, sizeof(next.before));
    std::memcpy(next.after, raw, sizeof(next.after));
    const bool previouslyActive =
        gesture.active && gesture.player == sample.player && gesture.weapon == sample.weapon;
    bool previousValid = true;
    if (previouslyActive) {
        auto prior = gesture;
        auto held = sample;
        held.grip = .7f;
        const auto old = prior.Tick(settings, held);
        previousValid = old.active && DeviceRows(old.hand[1], next.before, sample.primary);
    }
    auto candidate = gesture;
    next.result = candidate.Tick(settings, sample);
    if (next.result.active && !DeviceRows(next.result.hand[1], next.after, sample.primary))
        return false;
    next.changed = previousValid && (previouslyActive != next.result.active);
    if (commit)
        gesture = candidate;
    out = next;
    return true;
}
} // namespace NativeTwoHandMath
