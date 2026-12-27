#pragma once
#include "shared/h2_exe_profile.hpp"
#include "native_camera_math.hpp"
#include "h2_camera_math.hpp"
#include <array>
#include <cstdint>
namespace H2ViewPolicy {
// CUI D69 bit0 is the held-E list; bit3 is the transient quick holster UI.
// Neither owns a full-screen camera. Bits1/2 are inventory selection panels.
constexpr bool InventoryPanel(std::uint8_t flags) {
    return (flags & 6u) != 0;
}
constexpr bool TrackedPlayerCamera(unsigned mode) {
    return mode == 1 || mode == 3;
}
constexpr bool AnimatedCamera(unsigned mode, bool action) {
    return action || mode == 3;
}
constexpr bool CutSequence(std::uint32_t count) {
    return count > 0 && count <= 64;
}
// Project first. Reaching forward or lowering the headset cannot move the
// camera in depth or consume any of the available sideways travel.
inline bool LimitHeadDisplacement(NativeCameraMath::Vec3 measured, float metres,
                                  NativeCameraMath::Vec3& output, float bodyYaw = 0.f) {
    using namespace NativeCameraMath;
    if (!Finite(measured) || !std::isfinite(metres) || metres < 0.f || metres > 1.5f ||
        !std::isfinite(bodyYaw))
        return false;
    // Body follow rotates the reference basis back by the acknowledged yaw.
    // Express the avatar's right axis in those same tracking coordinates.
    const Vec3 side{std::cos(bodyYaw), 0, std::sin(bodyYaw)};
    const float distance = Dot(measured, side);
    if (!std::isfinite(distance))
        return false;
    output = Scale(side, std::clamp(distance, -metres, metres));
    return true;
}
enum class PriorityContext { None, Menu, Cinematic };
constexpr PriorityContext PreemptContext(bool paused, bool dead, bool cinematic) {
    return paused || dead ? PriorityContext::Menu
           : cinematic    ? PriorityContext::Cinematic
                          : PriorityContext::None;
}
inline NativeCameraMath::Vec3 CameraEyeOffset(bool centeredReplay, NativeCameraMath::Vec3 eye) {
    return centeredReplay ? NativeCameraMath::Vec3{} : eye;
}
constexpr bool SuppressHitAnimation(bool signatureVerified, bool currentPlayer, bool activeVrGameplay,
                                    unsigned mode, bool correctCall, bool correctClip) {
    return signatureVerified && currentPlayer && activeVrGameplay && mode == 1 && correctCall && correctClip;
}
struct NativeCrosshair {
    std::uintptr_t texture = 0, geometry = 0;
    float depth = 0, width = 0, height = 0;
};
// Use the actual native muzzle ray at the same five-metre reference used by
// the former VR marker. This is a direction aid, not a collision hit query.
inline bool ProjectNativeAim(const NativeCameraMath::CameraPose& eye, const float* fov,
                             NativeCameraMath::Vec3 muzzle, NativeCameraMath::Vec3 direction, float units,
                             float (&out)[2]) {
    using namespace NativeCameraMath;
    if (!ValidatePose(eye) || !Finite(muzzle) || !Finite(direction) || !std::isfinite(units) || units <= 0)
        return false;
    const float length = std::sqrt(Dot(direction, direction));
    if (!std::isfinite(length) || length < .9f || length > 1.1f)
        return false;
    const auto target = Add(muzzle, Scale(direction, 5.f * units / length));
    const auto relative = Subtract(target, eye.position);
    const float view[] = {Dot(relative, eye.basis.right), Dot(relative, eye.basis.up),
                          Dot(relative, eye.basis.forward)};
    if (!std::isfinite(view[2]) || view[2] < .1f * units)
        return false;
    float result[2];
    if (!H2CameraMath::ProjectPoint(fov, view, result))
        return false;
    out[0] = result[0];
    out[1] = result[1];
    return true;
}
// WeaponAmmo's 23rd GEOMTEX is CrossHairs; slots 0..21 are ammo.
template <class Read>
bool CrosshairSlot(std::uintptr_t image, std::uintptr_t hud, Read read, NativeCrosshair& out,
                   bool explicitlyEnabled = false) {
    std::uintptr_t vt = 0, texture = 0, geometry = 0, vertices = 0;
    std::uint32_t count = 0;
    float depth = 0, width = 0, height = 0;
    constexpr auto index = 22u, geometrySlot = 0x1D9u + index * 0x2Cu, textureSlot = 0xC5u + index * 4u;
    if (!image || !hud || !read(hud, vt) || vt != image + H2ExeProfile::Rva(0x25D340) ||
        !read(hud + textureSlot, texture) || !texture || !read(hud + geometrySlot, geometry) || !geometry ||
        !read(geometry, count) || count > 1 || (!count && !explicitlyEnabled) ||
        !read(geometry + 4, vertices) || !vertices || !read(hud + 0x5F5, depth) ||
        !read(hud + 0x5F9, width) || !read(hud + 0x5FD, height) || !std::isfinite(depth) ||
        !std::isfinite(width) || !std::isfinite(height) || depth <= 0 || width <= 0 || height <= 0)
        return false;
    out = {texture, geometry, depth, width, height};
    return true;
}
template <class Read> bool OperationsEmpty(std::uintptr_t image, std::uintptr_t player, Read read) {
    std::uintptr_t queue = 0, vt = 0, head = 0, tail = 0, controller = 0, active = 0;
    if (!read(player + 0x1F5, controller) || (controller && (!read(controller, active) || active)))
        return false;
    if (!read(player + 0x1F1, queue))
        return false;
    if (!queue)
        return true;
    return read(queue, vt) && vt == image + H2ExeProfile::Rva(0x23B4B0) && read(queue + 0x1C, head) &&
           read(queue + 0x20, tail) && !head && !tail;
}
// A native action byte may remain set during ordinary movement after its
// operation finishes. Require actual locomotion and a verified empty queue.
template <class Read> bool StaleLocomotionAction(std::uintptr_t image, std::uintptr_t player, Read read) {
    unsigned flags = 0;
    std::uint8_t input = 0;
    return read(player + 0x440, flags) && read(player + 0x11d3, input) && ((flags & 0x1fu) || input == 1) &&
           OperationsEmpty(image, player, read);
}
// The action object created by OperateOnTarget at 116273 has this vtable
// and stores the final constructor argument (true for that caller) at +1C.
// The same class is also constructed by other paths with argument false.
template <class Read> bool ActiveOperateOnTarget(std::uintptr_t image, std::uintptr_t player, Read read) {
    std::uintptr_t controller = 0, object = 0, vt = 0;
    std::uint8_t operation = 0;
    return read(player + 0x1F5, controller) && controller && read(controller, object) && object &&
           read(object, vt) && vt == image + H2ExeProfile::Rva(0x259410) && read(object + 0x1C, operation) &&
           operation == 1;
}
struct OperationObserver {
    std::uintptr_t player = 0, source = 0;
    std::array<std::uint32_t, 5> stack{};
    bool active = false;
    void Reset() { *this = {}; }
    bool Tick(std::uintptr_t owner, std::uintptr_t camera, const std::array<std::uint32_t, 5>& current,
              bool confirmed, bool waiting) {
        if (confirmed && owner && camera) {
            player = owner;
            source = camera;
            stack = current;
            active = true;
            return true;
        }
        if (active && waiting && owner == player && camera == source && current == stack)
            return true;
        Reset();
        return false;
    }
};
inline bool CanRecoverStale(bool gameplay, bool autoFirstPerson, bool owned, bool operationsEmpty,
                            unsigned action, unsigned forced, const std::array<std::uint32_t, 5>& stack,
                            const std::array<std::uint32_t, 3>& original) {
    return gameplay && autoFirstPerson && owned && operationsEmpty && action == 0 && forced <= 1 &&
           stack[0] == 3 && stack[1] == 1 && stack[2] == original[0];
}
// A completed native forced camera may remain above our first-person lease
// even when its action transition was missed by the camera hook. Only a
// stable, verified gameplay state may authorize recovery of that top entry.
struct StaleLeaseWatch {
    std::uintptr_t player = 0, source = 0;
    std::array<std::uint32_t, 5> stack{};
    std::uint32_t since = 0;
    bool waiting = false;
    void Reset() { *this = {}; }
    bool Tick(std::uintptr_t currentPlayer, std::uintptr_t currentSource,
              const std::array<std::uint32_t, 5>& currentStack, bool eligible, std::uint32_t now) {
        if (!eligible || !currentPlayer || !currentSource) {
            Reset();
            return false;
        }
        if (!waiting || player != currentPlayer || source != currentSource || stack != currentStack) {
            player = currentPlayer;
            source = currentSource;
            stack = currentStack;
            since = now;
            waiting = true;
            return false;
        }
        return static_cast<std::uint32_t>(now - since) >= 1000;
    }
};
// Tunnel Rat can push multiple native mode3 entries and finish its action
// before the delayed camera cleanup finishes. Retain the observer until an
// idle, unchanged stack has settled; never insert another FP lease mid-exit.
inline unsigned OwnedFirstPersonDepth(const std::array<std::uint32_t, 5>& stack,
                                      const std::array<std::uint32_t, 3>& original) {
    for (unsigned depth = 1; depth <= 3; ++depth) {
        if (stack[depth - 1] != 3)
            return 0;
        if (stack[depth] == 1) {
            // Native pop leaves slots 3/4 unchanged, so a first-person
            // entry in slot 3 can be duplicated while moving toward the top.
            for (unsigned below = depth + 1; below < stack.size(); ++below) {
                if (stack[below] == original[0])
                    return depth;
                if (stack[below] != 1)
                    return 0;
            }
            return 0;
        }
    }
    return 0;
}
inline bool OnlyThirdPerson(const std::array<std::uint32_t, 5>& stack) {
    for (auto mode : stack)
        if (mode != 3)
            return false;
    return true;
}
struct CompletedActionCamera {
    std::uintptr_t player = 0;
    bool observed = false;
    StaleLeaseWatch stable;
    struct Decision {
        bool observer = false, reacquire = false, rebase = false;
        unsigned pops = 0;
    };
    void Reset() { *this = {}; }
    Decision Tick(std::uintptr_t owner, std::uintptr_t source, const std::array<std::uint32_t, 5>& stack,
                  const std::array<std::uint32_t, 3>& original, bool owned, bool gameplay, bool healthy,
                  bool operationsEmpty, unsigned action, unsigned forced, std::uint32_t now) {
        if (player != owner) {
            Reset();
            player = owner;
        }
        if (!owner || !owned || action > 1 || forced > 1 || (stack[0] != 1 && stack[0] != 3)) {
            Reset();
            return {};
        }
        if (action) {
            observed = true;
            stable.Reset();
            return {true, false, false, 0};
        }
        if (stack[0] == 1) {
            if (stable.Tick(owner, source, stack,
                            observed && gameplay && healthy && operationsEmpty && stack[1] == original[0],
                            now)) {
                observed = false;
                stable.Reset();
                return {false, false, true, 0};
            }
            return {};
        }
        const auto depth = OwnedFirstPersonDepth(stack, original);
        // A fully overwritten lease requires a witnessed native action on
        // this owner. An unknown/foreign camera mode never authorizes repair.
        const bool lost = observed && OnlyThirdPerson(stack);
        const bool ready =
            stable.Tick(owner, source, stack, gameplay && healthy && operationsEmpty && (depth || lost), now);
        return {observed && stack[0] == 3, ready && lost, false, ready ? depth : 0};
    }
};
// Consecutive native Present calls contain different simulation frames. Keep
// the pair's tracked headset sample and eye calibration fixed, while moving
// the common camera/hand base with the player's current body or eye anchor.
inline bool RootDelta(NativeCameraMath::Vec3 captured, NativeCameraMath::Vec3 current, float units,
                      NativeCameraMath::Vec3& output) {
    using namespace NativeCameraMath;
    if (!Finite(captured) || !Finite(current) || !std::isfinite(units) || units <= 0)
        return false;
    const auto delta = Subtract(current, captured);
    if (Dot(delta, delta) > .5f * .5f * units * units)
        return false;
    output = delta;
    return true;
}
inline bool FollowWorldCenter(const NativeCameraMath::CameraPose& captured, NativeCameraMath::Vec3 rootDelta,
                              bool animatedEyes, NativeCameraMath::Vec3 eyeWorld,
                              NativeCameraMath::CameraPose& output) {
    using namespace NativeCameraMath;
    if (!ValidatePose(captured, .05f) || !Finite(rootDelta) || (animatedEyes && !Finite(eyeWorld)))
        return false;
    auto next = captured;
    next.position = animatedEyes ? eyeWorld : Add(captured.position, rootDelta);
    if (!ValidatePose(next, .05f))
        return false;
    output = next;
    return true;
}
// The pair captured its yaw and tracking together. Keep the horizontal eye
// offset from that same yaw while still following current locomotion and
// native posture height; a second-eye body turn cannot move the shared pivot.
inline bool PairEyePosition(NativeCameraMath::Vec3 capturedEyes, NativeCameraMath::Vec3 rootDelta,
                            NativeCameraMath::Vec3 liveEyes, NativeCameraMath::Vec3& output) {
    using namespace NativeCameraMath;
    if (!Finite(capturedEyes) || !Finite(rootDelta) || !Finite(liveEyes))
        return false;
    Vec3 result{capturedEyes.x + rootDelta.x, liveEyes.y, capturedEyes.z + rootDelta.z};
    if (!Finite(result))
        return false;
    output = result;
    return true;
}

// H2's third-person action pushes mode3 on top of the existing FP mode and
// sets both 11E0 and 11EF. Its action exit normally clears them and pops the
// action mode. If that exit has left a mode3 lease behind, recover only when
// this exact player was observed in an action, our FP lease was acquired,
// and the verified top of the native stack is the previous mode1.
struct ActionLifecycle {
    std::uintptr_t player = 0;
    std::uint32_t lastActive = 0;
    bool observed = false;
    struct Decision {
        bool observer = false, recover = false;
    };
    void Reset() { *this = {}; }
    Decision Tick(std::uintptr_t owner, unsigned mode, unsigned action, unsigned forced, unsigned previous,
                  bool owned, std::uint32_t now) {
        if (player != owner) {
            Reset();
            player = owner;
        }
        if (!owner || (mode != 1 && mode != 3) || action > 1 || forced > 1) {
            Reset();
            return {};
        }
        if (action) {
            observed = true;
            lastActive = now;
            return {true, false};
        }
        if (mode == 1) {
            observed = false;
            return {};
        }
        if (observed && owned && previous == 1) {
            return {true, static_cast<std::uint32_t>(now - lastActive) >= 200};
        }
        observed = false;
        return {};
    }
};
// An action can swap the skeleton or skip its evaluation for an eye.
// Keep the last evaluated point relative to the actor through that gap.
// Never reuse a world position from before the truck or actor moved.
struct ActionEyes {
    std::uintptr_t player = 0;
    std::uint32_t tick = 0;
    NativeCameraMath::Vec3 measured{};
    void Reset() { *this = {}; }
    NativeCameraMath::Vec3 Local(std::uintptr_t owner, std::uint32_t now, float units,
                                 const NativeCameraMath::Vec3* eyes, bool animated) {
        if (owner != player)
            Reset();
        const bool available = eyes && NativeCameraMath::Finite(*eyes);
        if (owner && available && animated) {
            player = owner;
            tick = now;
            measured = *eyes;
        }
        if (player && now - tick <= 200u)
            return measured;
        if (available)
            return *eyes;
        return {0.f, 1.66f * units, 0.f};
    }
};
struct ActionTracking {
    std::uintptr_t player = 0;
    std::uint32_t ack = 0;
    unsigned mode = 0;
    NativeCameraMath::Quat reference{};
    NativeCameraMath::Vec3 position{};
    bool valid = false;
    void Reset() { *this = {}; }
    bool Apply(std::uintptr_t owner, std::uint32_t recenter, unsigned currentMode,
               NativeCameraMath::Quat head, NativeCameraMath::Vec3 at, NativeCameraMath::Quat& relative,
               NativeCameraMath::Vec3& lean) {
        using namespace NativeCameraMath;
        Quat normalized;
        if (!owner || !NormalizeQuaternion(head, normalized) || !Finite(at))
            return false;
        if (!valid || player != owner || ack != recenter || mode != currentMode) {
            player = owner;
            ack = recenter;
            mode = currentMode;
            reference = normalized;
            position = at;
            valid = true;
        }
        return RelativeTrackingPose(normalized, at, reference, position, relative, lean);
    }
};
} // namespace H2ViewPolicy
