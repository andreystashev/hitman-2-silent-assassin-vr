#pragma once
#include "game/player/native_camera_math.hpp"
#include <cstdint>
#include <cstring>

namespace H2MeleeMotion {
using namespace NativeCameraMath;

enum class Tool { None, Knife, Sword, Axe, Club, Fist, Palm, Firearm, Prop };
inline bool Bare(Tool tool) {
    return tool == Tool::Fist || tool == Tool::Palm;
}
inline bool HandContact(Tool tool) {
    return Bare(tool) || tool == Tool::Prop;
}
inline bool Blunt(Tool tool) {
    return tool == Tool::Club || tool == Tool::Firearm || tool == Tool::Prop;
}
inline bool Cutting(Tool tool) {
    return tool == Tool::Knife || tool == Tool::Sword || tool == Tool::Axe;
}
inline bool HandWeapon(Tool tool) {
    return Cutting(tool) || tool == Tool::Club;
}
// CloseCombatHit stores both vectors in the victim's frame. The damage
// handler transforms them back to world space for its spray and stain effects.
inline bool LocalImpact(const CameraPose& victim, Vec3 contact, Vec3 travel, Vec3& point, Vec3& direction) {
    if (!ValidatePose(victim, .05f) || !Finite(contact) || !Finite(travel))
        return false;
    const float speed = std::sqrt(Dot(travel, travel));
    if (!std::isfinite(speed) || speed <= .0001f)
        return false;
    const auto local = [&](Vec3 v) {
        return Vec3{Dot(v, victim.basis.right), Dot(v, victim.basis.up), Dot(v, victim.basis.forward)};
    };
    point = local(Subtract(contact, victim.position));
    direction = local(Scale(travel, 1.f / speed));
    return Finite(point) && Finite(direction);
}
constexpr unsigned NativeStaggerMs = 1200;
// Glacier's scaled game clock advances at 1024 ticks per second. Keep
// fractional milliseconds across frames, including stereo duplicate updates.
inline void AdvanceStaggerClock(std::uint32_t previous, std::uint32_t current, bool gameplay,
                                unsigned& ticks) {
    const auto delta = current - previous;
    if (gameplay && delta <= 1024u)
        ticks += delta;
}
inline unsigned StaggerMilliseconds(unsigned ticks) {
    return static_cast<unsigned>((static_cast<std::uint64_t>(ticks) * 1000u) / 1024u);
}
template <class Read>
bool LiveStaggerRecord(std::uintptr_t slot, std::uintptr_t actor, std::uintptr_t clip, unsigned playbackId,
                       Read read) {
    std::uintptr_t owner = 0, actualClip = 0;
    unsigned state = 0, id = 0;
    return slot && actor && clip && read(slot + 0x74, owner) && owner == actor && read(slot + 0x44, state) &&
           state < 0x80000000u && read(slot + 0x48, id) && id == playbackId &&
           read(slot + 0x70, actualClip) && actualClip == clip;
}
inline bool NeedsStaggerClip(bool armed, bool playing, bool attempted, unsigned elapsed) {
    // Give the normal damage action a few ticks to start before using the
    // same character's full-body clip directly. Never repeat the damage.
    return armed && !playing && !attempted && elapsed >= 64;
}
inline unsigned StaggerDuration(bool armed, bool playing) {
    // Keep the short native fallback if this model did not start a stagger.
    return armed && !playing ? 400u : NativeStaggerMs;
}
inline bool StaggerAction(unsigned flags, unsigned clipFlags, unsigned elapsed) {
    // Full-body action clips carry 0x40. Nested facial animations (0x20)
    // and looping state changes must never start another body reaction.
    return elapsed < NativeStaggerMs && flags == 1 && (clipFlags & 0x60u) == 0x40u;
}
inline Tool Weapon(const char* name) {
    if (!name)
        return Tool::None;
    if (!std::strncmp(name, "CloseCombatKnife", 16) || !std::strcmp(name, "CloseCombatKitchenKnife") ||
        !std::strcmp(name, "CloseCombatPentagonKnife") || !std::strcmp(name, "CloseCombatScalpel"))
        return Tool::Knife;
    if (!std::strcmp(name, "CloseCombatSword") || !std::strcmp(name, "CloseCombatKatana"))
        return Tool::Sword;
    if (!std::strcmp(name, "CloseCombatAxe"))
        return Tool::Axe;
    if (!std::strcmp(name, "CloseCombatGolfClub"))
        return Tool::Club;
    return Tool::None;
}

struct Edge {
    Vec3 base{}, tip{};
};
inline Vec3 At(const Edge& edge, float fraction) {
    return Add(edge.base, Scale(Subtract(edge.tip, edge.base), fraction));
}
inline float Length(Vec3 value) {
    return std::sqrt(Dot(value, value));
}
inline float DistanceToEdge(Vec3 point, const Edge& edge) {
    const auto axis = Subtract(edge.tip, edge.base);
    const auto length = Dot(axis, axis);
    const auto fraction =
        length > 0.f ? std::clamp(Dot(Subtract(point, edge.base), axis) / length, 0.f, 1.f) : 0.f;
    return Length(Subtract(point, At(edge, fraction)));
}
inline bool FirearmEdge(Vec3 grip, Vec3 muzzle, const Edge* bounds, float units, Edge& output) {
    const auto barrel = Subtract(muzzle, grip);
    const auto length = Length(barrel);
    if (!Finite(grip) || !Finite(muzzle) || !std::isfinite(units) || units <= 0.f || !std::isfinite(length) ||
        length < .035f * units || length > 1.7f * units)
        return false;
    const auto axis = Scale(barrel, 1.f / length);
    float rear = -.04f * units, front = length;
    if (bounds && Finite(bounds->base) && Finite(bounds->tip)) {
        const float a = Dot(Subtract(bounds->base, grip), axis), b = Dot(Subtract(bounds->tip, grip), axis);
        rear = std::max(-.65f * units, std::min({rear, a, b}));
        front = std::min(length + .12f * units, std::max({front, a, b}));
    }
    output = {Add(grip, Scale(axis, rear)), Add(grip, Scale(axis, front))};
    return true;
}
inline bool EdgeFromModel(Vec3 low, Vec3 high, Vec3 grip, float units, Tool tool, Edge& output) {
    if (!Finite(low) || !Finite(high) || !Finite(grip) || !std::isfinite(units) || units <= 0.f ||
        tool == Tool::None)
        return false;
    const auto span = Subtract(high, low);
    if (span.x < 0.f || span.y < 0.f || span.z < 0.f)
        return false;
    Vec3 axis{1.f, 0.f, 0.f};
    if (span.z >= span.x && span.z >= span.y)
        axis = {0.f, 0.f, 1.f};
    else if (span.y >= span.x)
        axis = {0.f, 1.f, 0.f};
    const auto centre = Scale(Add(low, high), .5f);
    const auto rear = Add(centre, Scale(axis, Dot(Subtract(low, centre), axis)));
    const auto front = Add(centre, Scale(axis, Dot(Subtract(high, centre), axis)));
    const auto length = Length(Subtract(front, rear));
    if (length < .065f * units || length > 1.8f * units)
        return false;
    const bool rearIsTip =
        Dot(Subtract(rear, grip), Subtract(rear, grip)) > Dot(Subtract(front, grip), Subtract(front, grip));
    output = rearIsTip ? Edge{front, rear} : Edge{rear, front};
    return true;
}

struct Sample {
    std::uint32_t tick = 0;
    Edge world{}, tracking{};
};
struct Stroke {
    Edge from{}, to{};
    float speed = 0.f;
};
inline bool WeaponClearedImpact(const Sample& impact, const Sample& current, Vec3 contact, float units) {
    if (current.tick - impact.tick < 75)
        return false;
    const auto travel = std::max(Length(Subtract(current.tracking.base, impact.tracking.base)),
                                 Length(Subtract(current.tracking.tip, impact.tracking.tip)));
    return travel >= .17f || (travel >= .09f && DistanceToEdge(contact, current.world) > .07f * units);
}
// Sound needs a committed motion. Tip velocity on its own magnifies small
// controller rotations, especially when holding a long blade.
struct Swish {
    Edge last{}, start{};
    Vec3 handStart{}, handLast{};
    std::uint32_t tick = 0, startTick = 0, quietSince = 0;
    bool sounded = false;
    void Reset() { *this = {}; }
    bool Step(std::uint32_t now, Edge edge, Vec3 hand) {
        if (!now || !Finite(edge.base) || !Finite(edge.tip) || !Finite(hand)) {
            Reset();
            return false;
        }
        if (now == tick)
            return false;
        const auto dt = now - tick;
        const auto previous = last;
        const auto tip = Subtract(edge.tip, last.tip), wrist = Subtract(hand, handLast);
        const bool valid = tick && dt <= 75 && Length(wrist) <= .42f && Length(tip) <= .55f;
        tick = now;
        last = edge;
        handLast = hand;
        if (!valid) {
            startTick = quietSince = 0;
            sounded = false;
            return false;
        }
        const float tipDistance = Length(tip);
        const float speed = tipDistance / (dt * .001f);
        if (speed < .80f) {
            if (!quietSince)
                quietSince = now;
            // The game can read the same controller position on several consecutive frames.
            if (now - quietSince >= 160) {
                startTick = 0;
                sounded = false;
            }
            return false;
        }
        quietSince = 0;
        const auto advance = Subtract(edge.tip, start.tip);
        const auto distanceFromStart = Length(advance);
        if (startTick && distanceFromStart > .06f &&
            Dot(tip, advance) < -.18f * tipDistance * distanceFromStart) {
            startTick = 0;
            return false;
        }
        quietSince = 0;
        if (!startTick || now - startTick > 210) {
            startTick = now - dt;
            start = previous;
            handStart = Subtract(hand, wrist);
        }
        const auto elapsed = now - startTick;
        const float reach = Length(Subtract(edge.tip, start.tip));
        const auto firstAxis = Subtract(start.tip, start.base), axis = Subtract(edge.tip, edge.base);
        const float lengths = Length(firstAxis) * Length(axis);
        const bool deliberateTurn = lengths > .001f && Dot(firstAxis, axis) < .73f * lengths;
        if (sounded || elapsed < 42 || reach < .32f || reach < .0022f * elapsed ||
            (Length(Subtract(hand, handStart)) < .18f && !deliberateTurn))
            return false;
        sounded = true;
        return true;
    }
};
struct Gesture {
    Sample previous{};
    Sample start{};
    std::uint32_t started = 0, quietSince = 0;
    bool recovering = false, qualified = false;
    void Reset() { *this = {}; }
    void Hit() {
        recovering = true;
        started = quietSince = 0;
    }
    bool Step(Sample sample, float units, Stroke& stroke, Tool tool = Tool::Knife) {
        const auto last = previous;
        if (!sample.tick || !std::isfinite(units) || units <= 0.f || !Finite(sample.world.base) ||
            !Finite(sample.world.tip) || !Finite(sample.tracking.base) || !Finite(sample.tracking.tip)) {
            Reset();
            return false;
        }
        if (sample.tick == last.tick)
            return false;
        const auto elapsed = sample.tick - last.tick;
        // Accumulate fast controller updates before judging a fist. A single
        // tracking correction during a squeeze is not a swing.
        if (tool == Tool::Fist && last.tick && elapsed < 12)
            return false;
        previous = sample;
        if (!last.tick || elapsed > 85) {
            started = quietSince = 0;
            return false;
        }
        const auto tip = Subtract(sample.tracking.tip, last.tracking.tip);
        const auto base = Subtract(sample.tracking.base, last.tracking.base);
        const auto motion = std::max(Length(tip), Length(base));
        const float speed = motion / (elapsed * .001f);
        if (speed > 12.f || motion > .42f ||
            Length(Subtract(sample.world.tip, last.world.tip)) > .64f * units ||
            Length(Subtract(sample.world.base, last.world.base)) > .64f * units) {
            started = quietSince = 0;
            return false;
        }
        if (speed < .65f) {
            if (!quietSince)
                quietSince = last.tick;
            if (sample.tick - quietSince >= 170) {
                recovering = false;
                started = 0;
            }
            return false;
        }
        quietSince = 0;
        if (recovering)
            return false;
        if (started) {
            const auto priorTip = Subtract(last.tracking.tip, start.tracking.tip);
            const auto priorBase = Subtract(last.tracking.base, start.tracking.base);
            const bool useTip = Dot(priorTip, priorTip) >= Dot(priorBase, priorBase);
            const auto prior = useTip ? priorTip : priorBase;
            if (Length(prior) > .025f && Dot(prior, useTip ? tip : base) < 0.f)
                started = 0;
        }
        if (!started || sample.tick - started > 185) {
            start = last;
            started = last.tick;
            qualified = false;
        }
        const auto reach = std::max(Length(Subtract(sample.tracking.tip, start.tracking.tip)),
                                    Length(Subtract(sample.tracking.base, start.tracking.base)));
        const float required = tool == Tool::Fist      ? .045f
                               : tool == Tool::Palm    ? .042f
                               : tool == Tool::Firearm ? .034f
                               : tool == Tool::Prop    ? .04f
                                                       : .054f;
        const float minimum = tool == Tool::Palm      ? .85f
                              : tool == Tool::Fist    ? 1.95f
                              : tool == Tool::Firearm ? 1.05f
                              : tool == Tool::Prop    ? 1.40f
                                                      : 1.30f;
        if (speed < minimum || reach < required)
            return false;
        // Include the start of a short punch or muzzle strike once. Contact
        // can precede the frame on which the movement crosses its threshold.
        const bool firstSweep = !qualified && (tool == Tool::Fist || Blunt(tool) || HandWeapon(tool)) &&
                                sample.tick - started <= 75 &&
                                Length(Subtract(sample.world.tip, start.world.tip)) <= .64f * units &&
                                Length(Subtract(sample.world.base, start.world.base)) <= .64f * units;
        stroke = {firstSweep ? start.world : last.world, sample.world, speed};
        qualified = true;
        return true;
    }
};
} // namespace H2MeleeMotion
