#pragma once
#include "game/player/native_camera_math.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace H2ItemMotion {
using namespace NativeCameraMath;

struct EntityReference {
    std::uint32_t reference = 0;
    std::uintptr_t object = 0;
    template <class Resolve> bool Live(Resolve resolve) const {
        return reference && object && resolve(reference) == object;
    }
    bool operator==(const EntityReference& other) const {
        return reference == other.reference && object == other.object;
    }
};

struct GripEdge {
    enum class Event { None, Press, Release };
    bool armed = false, down = false;
    void Pause(bool trackedHold) {
        armed = false;
        if (!trackedHold)
            down = false;
    }
    Event Update(float value) {
        if (!std::isfinite(value)) {
            *this = {};
            return Event::None;
        }
        if (value <= .25f) {
            const bool released = down;
            armed = true;
            down = false;
            return released ? Event::Release : Event::None;
        }
        if (value < .65f || !armed || down)
            return Event::None;
        armed = false;
        down = true;
        return Event::Press;
    }
};

struct Sample {
    std::uint32_t tick = 0;
    CameraPose pose{};
};
struct Motion {
    std::array<Sample, 12> samples{};
    unsigned count = 0;
    // Controller samples are in metres in the headset's reference space.
    void Track(std::uint32_t tick, const CameraPose& pose) {
        if (!tick || !ValidatePose(pose, .05f)) {
            count = 0;
            return;
        }
        if (count) {
            const auto& last = samples[count - 1];
            const auto elapsed = tick - last.tick;
            if (!elapsed)
                return;
            const auto step = Subtract(pose.position, last.pose.position);
            // The host can publish twice between sensor updates. A short
            // polling interval overstates the speed of the next real sample.
            const float limit = .035f + .014f * std::max(elapsed, 12u);
            if (elapsed > 95 || Dot(step, step) > limit * limit)
                count = 0;
        }
        if (count == samples.size()) {
            std::move(samples.begin() + 1, samples.end(), samples.begin());
            --count;
        }
        samples[count++] = {tick, pose};
    }
};

struct Impulse {
    Vec3 velocity{}, spin{};
};
inline float Length(Vec3 v) {
    return std::sqrt(Dot(v, v));
}
inline float Smooth(float value) {
    const float t = std::clamp(value, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
inline Impulse Estimate(const Motion& motion, std::uint32_t now, const Basis& reference,
                        const Quat& inverse) {
    Impulse impulse;
    if (motion.count < 2)
        return impulse;
    const auto& last = motion.samples[motion.count - 1];
    if (now - last.tick > 65)
        return impulse;
    unsigned first = 0;
    while (first + 1 < motion.count && last.tick - motion.samples[first].tick > 86)
        ++first;
    const auto span = last.tick - motion.samples[first].tick;
    if (span < 18)
        return impulse;

    // A weighted slope over the final gesture dampens jitter without relying
    // on a single input sample. Keep small, deliberately upward tosses.
    float weight = 0.f, time = 0.f, timeSquared = 0.f;
    Vec3 position{}, positionTime{};
    for (unsigned i = first; i < motion.count; ++i) {
        const float t = -.001f * (last.tick - motion.samples[i].tick);
        const float proximity = 1.f + t / .09f;
        const float w = .35f + .65f * proximity * proximity;
        const auto offset = Subtract(motion.samples[i].pose.position, last.pose.position);
        weight += w;
        time += w * t;
        timeSquared += w * t * t;
        position = Add(position, Scale(offset, w));
        positionTime = Add(positionTime, Scale(offset, w * t));
    }
    const float variance = timeSquared - time * time / weight;
    if (variance < 1e-5f)
        return impulse;
    const auto velocity = Scale(Subtract(positionTime, Scale(position, time / weight)), 1.f / variance);
    const float speed = Length(velocity);
    const auto map = [&](Vec3 vector) { return MapTracking(reference, Rotate(inverse, vector)); };
    Vec3 launch{};
    if (speed > .001f) {
        const float throwGain = Smooth((speed - .20f) / .49f);
        const float tossGain =
            Smooth((velocity.y - .21f) / .35f) * Smooth((velocity.y / speed - .55f) / .30f);
        launch = Scale(velocity, std::max(throwGain, tossGain) * 1.20f);
    }
    // Grip can open a few tracking samples after the forward stroke brakes.
    // Keep that stroke only while the hand remains near its release point.
    float carry = 0.f;
    Vec3 carryDirection{};
    for (unsigned end = first + 1; end < motion.count; ++end) {
        const auto& finish = motion.samples[end];
        if (last.tick - finish.tick > 42)
            continue;
        for (unsigned start = first; start < end; ++start) {
            const auto& begin = motion.samples[start];
            const auto duration = finish.tick - begin.tick;
            if (duration < 18 || duration > 68)
                continue;
            const auto stroke = Subtract(finish.pose.position, begin.pose.position);
            const float travel = std::hypot(stroke.x, stroke.z);
            if (travel < .055f || travel < std::abs(stroke.y) ||
                Length(Subtract(last.pose.position, finish.pose.position)) > .045f)
                continue;
            const Vec3 direction{stroke.x / travel, 0, stroke.z / travel};
            const float retreat = Dot(Subtract(finish.pose.position, last.pose.position), direction);
            if (retreat > .024f || Dot(velocity, direction) < -.24f)
                continue;
            const float current = Dot(launch, direction);
            const float carried = Smooth((travel - .055f) / .055f) * 1000.f * travel / duration;
            if (carried - current > carry) {
                carry = carried - current;
                carryDirection = direction;
            }
        }
    }
    launch = Add(launch, Scale(carryDirection, carry));
    // Keep the measured upward stroke when the wrist brakes before opening.
    // Require real travel over several milliseconds to reject pose jitter.
    for (unsigned end = first + 1; end < motion.count; ++end) {
        const auto& high = motion.samples[end];
        if (last.tick - high.tick > 48)
            continue;
        for (unsigned start = 0; start < end; ++start) {
            const auto& low = motion.samples[start];
            const auto duration = high.tick - low.tick;
            if (duration < 16 || duration > 66)
                continue;
            const auto rise = Subtract(high.pose.position, low.pose.position);
            const float retreat = high.pose.position.y - last.pose.position.y;
            if (rise.y < .029f || rise.y < .85f * std::hypot(rise.x, rise.z) ||
                retreat > std::min(.06f, .48f * rise.y))
                continue;
            const float upward = 1000.f * rise.y / duration;
            if (upward < .48f)
                continue;
            const float loft = std::clamp(1.5f * upward, 1.45f, 3.6f);
            const float assist = Smooth((rise.y - .024f) / .024f);
            launch.y = std::max(launch.y, velocity.y + (loft - velocity.y) * assist);
        }
    }
    const float horizontal = std::hypot(launch.x, launch.z);
    if (launch.y >= -.12f && horizontal > 1.25f)
        launch.y += .36f * Smooth((horizontal - 1.25f) / 2.5f);
    const float launchSpeed = Length(launch);
    impulse.velocity = map(Scale(launch, launchSpeed > 9.5f ? 9.5f / launchSpeed : 1.f));

    // Transform the axes before crossing them to account for the reflected
    // tracking-to-game coordinate convention.
    const auto& a = motion.samples[first].pose.basis;
    const auto& b = last.pose.basis;
    const auto swing = Add(Cross(map(a.forward), map(b.forward)),
                           Add(Cross(map(a.up), map(b.up)), Cross(map(a.right), map(b.right))));
    const float magnitude = Length(swing);
    if (magnitude > .001f) {
        const float cosAngle = std::clamp(
            (Dot(a.forward, b.forward) + Dot(a.up, b.up) + Dot(a.right, b.right) - 1.f) * .5f, -1.f, 1.f);
        const float radians = std::atan2(.5f * magnitude, cosAngle) / (.001f * span);
        const float limited = std::min(radians * .70f, 9.f) * Smooth((radians - .8f) / 2.f);
        impulse.spin = Scale(swing, limited / magnitude);
    }
    return impulse;
}

// H2 ZGEOM_QRigidBody's SetVelocity takes two bases, two origins and a step.
// The base-game drop path uses 18 ms. Positions are in H2 world units.
struct VelocityFrame {
    Basis previous{}, present{};
    Vec3 previousOrigin{}, origin{};
    float seconds = .018f;
};
static_assert(sizeof(VelocityFrame) == 100, "H2 rigid body velocity payload");

inline VelocityFrame Release(const Impulse& impulse, const CameraPose& item, float unitsPerMetre) {
    VelocityFrame frame{item.basis, item.basis, item.position, item.position};
    frame.previousOrigin = Subtract(item.position, Scale(impulse.velocity, frame.seconds * unitsPerMetre));
    const float spin = Length(impulse.spin);
    if (spin > .001f) {
        const float halfAngle = -.5f * frame.seconds * spin;
        const auto axis = Scale(impulse.spin, std::sin(halfAngle) / spin);
        const Quat rotation{axis.x, axis.y, axis.z, std::cos(halfAngle)};
        frame.previous = {Rotate(rotation, item.basis.forward), Rotate(rotation, item.basis.up),
                          Rotate(rotation, item.basis.right)};
    }
    return frame;
}

// Velocities here are solver displacements for one native physics step.
// Free flight retains native gravity. A contact can redirect existing
// movement but should not launch a nearly stationary item off a surface.
inline bool SoftenRigidImpact(Vec3 before, Vec3 after, float units, Vec3& result) {
    const auto change = Subtract(after, before);
    const auto length = Length(change);
    if (length < .007f * units)
        return false;
    const auto normal = Scale(change, 1.f / length);
    const float incoming = Dot(before, normal), outgoing = Dot(after, normal);
    if (incoming < 0.f && (outgoing > 0.f || (incoming < -.004f * units && outgoing > -.003f * units))) {
        const float rebound = std::clamp(outgoing * .28f, -.002f * units, -incoming * .32f + .002f * units);
        const float friction = Length(after) < .018f * units ? .55f : .82f;
        result = Add(Scale(Subtract(after, Scale(normal, outgoing)), friction), Scale(normal, rebound));
        return true;
    }
    const float speed = Length(after);
    const float maximum = Length(before) + .007f * units;
    if (speed <= maximum)
        return false;
    result = Scale(after, maximum / speed);
    return true;
}

inline bool QuietRigidMotion(Vec3 incoming, Vec3 outgoing, float spin, float units) {
    return Length(incoming) < .019f * units && Length(outgoing) < .0125f * units && spin < .009f * units;
}

inline Vec3 DragStep(Vec3 from, Vec3 target, float unitsPerMetre, float seconds) {
    const auto delta = Subtract(target, from);
    const float distance = Length(delta);
    if (distance < .005f * unitsPerMetre || seconds <= 0.f)
        return from;
    const float weight = -std::expm1(-seconds * (10.f + 11.f * Smooth(distance / (.24f * unitsPerMetre))));
    const float speed = 3.0f * unitsPerMetre;
    return Add(from, Scale(delta, std::min(weight, seconds * speed / distance)));
}

// A hidden inventory object can be parked far outside the playable level.
// Start from the fallen actor. Try the side facing the player first, then
// search around a ledge or wall for a supporting surface.
struct NpcDropSite {
    Vec3 point;
    bool supported;
};
template <class Trace>
NpcDropSite NpcDropPoint(Vec3 actor, Vec3 player, unsigned index, float units, Trace trace) {
    auto toward = Subtract(player, actor);
    toward.y = 0.f;
    const float length = Length(toward);
    toward = length > .01f * units ? Scale(toward, 1.f / length) : Vec3{1, 0, 0};
    const Vec3 side{-toward.z, 0, toward.x};
    constexpr float diagonal = .70710678f;
    constexpr float bearings[][2] = {{1, 0},  {diagonal, diagonal},  {diagonal, -diagonal},  {0, 1},
                                     {0, -1}, {-diagonal, diagonal}, {-diagonal, -diagonal}, {-1, 0}};
    const auto start = Add(actor, {0, .52f * units, 0});
    for (unsigned i = 0; i < 8; ++i) {
        const auto& bearing = bearings[(index + i) % 8];
        const auto offset = Add(Scale(toward, bearing[0]), Scale(side, bearing[1]));
        const auto top = Add(start, Scale(offset, (.59f + .18f * ((index / 8) % 2)) * units));
        float fraction = 1.f;
        if (trace(start, top, fraction))
            continue;
        const Vec3 down{0, -1.45f * units, 0};
        if (!trace(top, Add(top, down), fraction) || !(fraction > .16f && fraction <= 1.f))
            continue;
        return {Add(top, Scale(down, fraction)), true};
    }
    return {Add(actor, {0, .12f * units, 0}), false};
}

inline float ReachScore(const CameraPose& wrist, Vec3 item, float unitsPerMetre) {
    const auto offset = Subtract(item, wrist.position);
    const float reach = std::clamp(Dot(offset, wrist.basis.right), 0.f, .16f * unitsPerMetre);
    const auto delta = Subtract(offset, Scale(wrist.basis.right, reach));
    return Dot(delta, delta);
}
constexpr float PickupMiss = 2.f;
constexpr float DirectPickupReach = .36f;
constexpr float FloorPickupReach = 1.75f;
inline bool PickupIndexFresh(bool mutationHooks, std::uint32_t indexedAt, std::uint32_t now,
                             std::uint32_t indexedRevision, std::uint32_t worldRevision, bool force) {
    constexpr std::uint32_t reconciliationMs = 1500, pressRefreshMs = 120;
    if (!mutationHooks || !indexedAt || indexedRevision != worldRevision)
        return false;
    return now - indexedAt < (force ? pressRefreshMs : reconciliationMs);
}
inline bool AtFloor(float height) {
    return std::isfinite(height) && height >= -.45f && height <= .28f;
}
inline float PickupScore(const CameraPose& wrist, Vec3 item, float unitsPerMetre, bool floor = true) {
    if (!ValidatePose(wrist, .05f) || !Finite(item) || !std::isfinite(unitsPerMetre) || unitsPerMetre <= 0.f)
        return PickupMiss;
    const auto offset = Scale(Subtract(item, wrist.position), 1.f / unitsPerMetre);
    const auto distance = Length(offset);
    if (!floor)
        return distance <= DirectPickupReach ? distance : PickupMiss;
    if (distance > FloorPickupReach)
        return PickupMiss;
    if (distance <= .25f)
        return distance;
    const float depth = Dot(offset, wrist.basis.right);
    if (depth <= 0.f)
        return PickupMiss;
    const auto perpendicular = Subtract(offset, Scale(wrist.basis.right, depth));
    const float radius = .085f + depth * .24f;
    const float aim = Dot(perpendicular, perpendicular) / (radius * radius);
    return aim <= 1.f ? .26f + .14f * depth + 1.42f * aim : PickupMiss;
}

inline float PickupSegment(const CameraPose& wrist, Vec3 grip, Vec3 muzzle, float unitsPerMetre, Vec3& point,
                           bool floor = true) {
    point = grip;
    float best = PickupScore(wrist, grip, unitsPerMetre, floor);
    const auto span = Subtract(muzzle, grip);
    const float lengthSquared = Dot(span, span);
    if (!Finite(muzzle) || lengthSquared < .001f || lengthSquared > 2.25f * unitsPerMetre * unitsPerMetre)
        return best;
    const auto nearest = std::clamp(Dot(Subtract(wrist.position, grip), span) / lengthSquared, 0.f, 1.f);
    for (const float step : {nearest, .25f, .5f, .75f, 1.f}) {
        const auto sample = Add(grip, Scale(span, step));
        const auto score = PickupScore(wrist, sample, unitsPerMetre, floor);
        if (score < best) {
            point = sample;
            best = score;
        }
    }
    return best;
}

inline Vec3 PickupLocal(const Basis& basis, Vec3 point) {
    return {Dot(point, basis.right), Dot(point, basis.up), Dot(point, basis.forward)};
}
inline Vec3 PickupWorld(const CameraPose& pose, Vec3 point) {
    return Add(pose.position, Add(Scale(pose.basis.right, point.x),
                                  Add(Scale(pose.basis.up, point.y), Scale(pose.basis.forward, point.z))));
}
// Some mission props rotate around a pivot far outside their visible mesh.
inline Vec3 PropCenter(const CameraPose& pose, Vec3 low, Vec3 high) {
    return PickupWorld(pose, Scale(Add(low, high), .5f));
}
inline Vec3 PropOnGround(const Basis& axis, Vec3 low, Vec3 high, Vec3 ground, float units) {
    const auto half = Scale(Subtract(high, low), .5f);
    const float rise =
        std::abs(axis.right.y) * half.x + std::abs(axis.up.y) * half.y + std::abs(axis.forward.y) * half.z;
    const auto center = Add(ground, {0, rise + .006f * units, 0});
    return Subtract(center, PropCenter({axis, {}}, low, high));
}
inline bool PropNearWrist(bool valid, Vec3 position, Vec3 wrist, float units) {
    const auto delta = Subtract(position, wrist);
    const auto reach = .30f * units;
    return valid && Dot(delta, delta) <= reach * reach;
}
inline bool ReturnedToPickup(Vec3 previous, Vec3 position, Vec3 pickup, float units, unsigned elapsed,
                             unsigned age) {
    if (age < 100 || !elapsed || elapsed >= 190 || previous.y <= pickup.y - 2.f * units)
        return false;
    const auto step = std::max(.70f, .013f * elapsed) * units;
    return Length(Subtract(position, pickup)) < .16f * units && Length(Subtract(position, previous)) > step;
}
inline bool JumpedAfterImpact(Vec3 previous, Vec3 position, float units, unsigned elapsed) {
    if (elapsed >= 190)
        return false;
    const auto delta = Subtract(position, previous);
    // Natural projectiles and out-of-level recovery must stay native.
    const auto step = std::max(.70f, .013f * elapsed) * units;
    return std::fabs(delta.y) < 1.5f * units && Dot(delta, delta) > step * step;
}
inline CameraPose SupplyHandPose(const CameraPose& wrist, Vec3 center, float palmClearance, float units,
                                 unsigned side) {
    const auto thumb = side ? 1.f : -1.f;
    CameraPose held{{Scale(wrist.basis.forward, thumb), Scale(wrist.basis.up, thumb), wrist.basis.right}, {}};
    const auto palm = PickupWorld(wrist, {.108f * units, 0.f, .022f * units + palmClearance});
    held.position = Subtract(palm, PickupWorld(held, center));
    return held;
}
// Optics rest between the thumb and the fingers; their body must clear
// the cuff. Both wrists have mirrored thumb axes.
inline CameraPose OpticHandPose(const CameraPose& wrist, Vec3 center, float units, unsigned side,
                                const Basis* nativeBasis = nullptr) {
    auto pose = SupplyHandPose(wrist, center, 0.f, units, side);
    const float thumb = side ? 1.f : -1.f;
    const auto palm = Add(PickupWorld(pose, center), Add(Scale(wrist.basis.right, .025f * units),
                                                         Scale(wrist.basis.up, thumb * .030f * units)));
    if (nativeBasis && ValidateBasis(*nativeBasis, .05f))
        pose.basis = *nativeBasis;
    pose.position = {};
    pose.position = Subtract(palm, PickupWorld(pose, center));
    return pose;
}
// The native binocular marker is authored for the right glove. The left
// attachment preserves the model axes but puts its origin on the back side
// of the hand. Mirror just that signed palm-normal displacement.
inline CameraPose BinocularHandPose(const CameraPose& wrist, CameraPose native, float units, unsigned side) {
    if (side || !ValidatePose(wrist, .05f) || !ValidatePose(native, .05f))
        return native;
    const float depth = Dot(Subtract(native.position, wrist.position), wrist.basis.forward);
    if (depth < 0.f && depth > -.20f * units)
        native.position = Subtract(native.position, Scale(wrist.basis.forward, 2.f * depth));
    return native;
}
inline float PickupBox(const CameraPose& wrist, const CameraPose& item, Vec3 low, Vec3 high,
                       float unitsPerMetre, bool floor, Vec3& point) {
    const auto local = PickupLocal(item.basis, Subtract(wrist.position, item.position));
    const auto clamp = [&](Vec3 p) {
        return Vec3{std::clamp(p.x, low.x, high.x), std::clamp(p.y, low.y, high.y),
                    std::clamp(p.z, low.z, high.z)};
    };
    point = PickupWorld(item, clamp(local));
    const float best = PickupScore(wrist, point, unitsPerMetre, floor);
    if (!floor || best <= .25f)
        return best;
    const auto ray = PickupLocal(item.basis, wrist.basis.right);
    const float origin[]{local.x, local.y, local.z}, direction[]{ray.x, ray.y, ray.z};
    const float minimum[]{low.x, low.y, low.z}, maximum[]{high.x, high.y, high.z};
    float enter = 0.f, leave = FloorPickupReach * unitsPerMetre;
    for (unsigned axis = 0; axis < 3; ++axis) {
        if (std::fabs(direction[axis]) < .00001f) {
            if (origin[axis] < minimum[axis] || origin[axis] > maximum[axis]) {
                enter = leave + 1.f;
                break;
            }
        } else {
            float first = (minimum[axis] - origin[axis]) / direction[axis],
                  last = (maximum[axis] - origin[axis]) / direction[axis];
            if (first > last)
                std::swap(first, last);
            enter = std::max(enter, first);
            leave = std::min(leave, last);
            if (enter > leave)
                break;
        }
    }
    const auto center = Scale(Add(low, high), .5f);
    const float depth =
        enter <= leave ? enter
                       : std::clamp(Dot(Subtract(center, local), ray), 0.f, FloorPickupReach * unitsPerMetre);
    const auto aimed = PickupWorld(item, clamp(Add(local, Scale(ray, depth))));
    const float score = PickupScore(wrist, aimed, unitsPerMetre, true);
    if (score >= best)
        return best;
    point = aimed;
    return score;
}

// Tracking-space +Z is behind the visor. Use the physical headset's yaw so
// looking down or rolling the head cannot move a holster into the chest.
inline bool ShoulderPocket(Vec3 head, Vec3 controller, Vec3 headBack, unsigned side, bool latched = false) {
    if (!Finite(head) || !Finite(controller) || !Finite(headBack) || side > 1)
        return false;
    const float horizontal = std::hypot(headBack.x, headBack.z);
    if (horizontal < .2f)
        return false;
    const Vec3 back{headBack.x / horizontal, 0, headBack.z / horizontal};
    const auto delta = Subtract(controller, head);
    const float depth = Dot(delta, back);
    const float across = Dot(delta, Cross({0, 1, 0}, back)) * (side ? 1.f : -1.f);
    const float vertical = (delta.y + .14f) / .30f;
    const float lateral = (across - .30f) / .26f;
    const float behind = (depth - .19f) / .32f;
    return depth >= (latched ? .015f : .055f) && across >= (latched ? .035f : .075f) &&
           vertical * vertical + lateral * lateral + behind * behind <= (latched ? 1.28f : 1.f);
}
constexpr unsigned NoHolster = 2;
inline bool UsesLargeShoulder(bool stockLarge, std::string_view name) {
    constexpr std::array<std::string_view, 9> sidearms{
        "GunHardballer", "GunHardballerSilenced", "GunBeretta92", "GunBeretta92Silenced",
        "GunColtPython", "GunDesertEagle",        "GunPSM",       "GunRuger22Silenced",
        "GunRuger22"};
    constexpr std::string_view pairSuffix = "_PICKUP";
    if (name.size() > pairSuffix.size() && name.substr(name.size() - pairSuffix.size()) == pairSuffix)
        name.remove_suffix(pairSuffix.size());
    return stockLarge && std::find(sidearms.begin(), sidearms.end(), name) == sidearms.end();
}
// An available limb on a second actor wins over the body already
// being dragged. A second grip on the same actor is still valid alone.
struct BodyChoice {
    struct Candidate {
        std::uintptr_t actor = 0;
        float score = 0;
    };
    Candidate free, held;
    explicit BodyChoice(float limit) : free{0, limit}, held{0, limit} {}
    Candidate& For(bool alreadyHeld) { return alreadyHeld ? held : free; }
    std::uintptr_t Selected() const { return free.actor ? free.actor : held.actor; }
};
inline float BodyReachScore(Vec3 point, Vec3 palm, Vec3 aim, float units) {
    const auto delta = Subtract(point, palm);
    if (Dot(delta, delta) > 1.92f * 1.92f * units * units)
        return INFINITY;
    const float reach = (aim.y < -.13f ? 1.88f : .33f) * units;
    const float projection = Dot(delta, aim);
    const float along = std::clamp(projection, 0.f, reach);
    const auto lateral = Subtract(delta, Scale(aim, along));
    const float lateralSquared = Dot(lateral, lateral);
    const float radius = .115f * units + .075f * along;
    float score = lateralSquared <= radius * radius ? lateralSquared + .012f * along * along : INFINITY;
    const float direct = .24f * units;
    if (Dot(delta, delta) <= direct * direct)
        score = std::min(score, Dot(delta, delta));
    const float horizontalSquared = delta.x * delta.x + delta.z * delta.z;
    const float belowRadius = (aim.y < -.35f ? .30f : .18f) * units;
    if (aim.y <= .12f && delta.y < -.26f * units && horizontalSquared <= belowRadius * belowRadius &&
        projection >= -.22f * units)
        score = std::min(score, .29f * horizontalSquared + .005f * delta.y * delta.y);
    return score;
}
inline unsigned StorageShoulder(unsigned hand, bool leftOccupied, bool rightOccupied) {
    if (leftOccupied == rightOccupied)
        return hand;
    return leftOccupied ? 1u : 0u;
}
inline unsigned ShoulderSlot(Vec3 head, Vec3 controller, Vec3 headBack, unsigned previous = NoHolster) {
    if (previous < NoHolster && ShoulderPocket(head, controller, headBack, previous, true))
        return previous;
    for (unsigned slot = 0; slot < NoHolster; ++slot)
        if (ShoulderPocket(head, controller, headBack, slot))
            return slot;
    return NoHolster;
}
} // namespace H2ItemMotion
