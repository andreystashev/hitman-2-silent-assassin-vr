#include "game/player/native_body.hpp"
#include "game/player/native_camera.hpp"
#include "game/player/native_head_contact.hpp"
#include "game/player/native_camera_body_follow.hpp"
#include "game/player/native_hands_math.hpp"
#include "game/player/h2_view_policy.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace NativeCameraMath;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
bool Near(float a, float b) {
    return std::fabs(a - b) < .001f;
}
bool Same(Vec3 a, Vec3 b) {
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z);
}
Basis Heading(float yaw) {
    return {{std::sin(yaw), 0, std::cos(yaw)}, {0, 1, 0}, {std::cos(yaw), 0, -std::sin(yaw)}};
}
Quat Head(float yaw) {
    return {0, -std::sin(yaw * .5f), 0, std::cos(yaw * .5f)};
}
} // namespace
int main() {
    constexpr float initial = .35f, units = 100;
    const Vec3 standingEye{0, 168.39f, -8.88f}, lean{.12f, -.10f, -.05f};
    const NativeCamera::Settings defaults;
    Check(!defaults.stabilizeEyeXZ && defaults.maxLeanMetres == .35f,
          "default camera anchors peeking to the current anatomical eyes");
    const Vec3 handDelta[2] = {{-.35f, -.25f, -.45f}, {.35f, -.25f, -.45f}};
    const float controllerRows[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    NativeBodyFollow::Engine follow;
    for (unsigned n = 0; n <= 40; ++n) {
        const float yaw = initial + n * .03f, physicalYaw = 2.f + n * .01f;
        NativeBody::EyeAnchor anchor;
        anchor.root = {Heading(yaw), {-float(n) * .5f, 0, -float(n) * 3.f}};
        anchor.animated = anchor.eyes = anchor.standingEyes = true;
        anchor.standingEyeLocal = standingEye;
        // Native sneak/crouch moves the anatomical head forward as well as
        // down. Replacing only its X/Z with standing eyes would leave the
        // camera behind that head, between the shoulders.
        anchor.eyeLocal = {standingEye.x + 15.f * std::sin(n * .7f), standingEye.y - (n >= 20 ? 30.f : 0.f),
                           standingEye.z + 12.f * std::cos(n * .4f)};
        anchor.eyeWorld =
            Add(anchor.root.position, NativeBody::Transform(anchor.root.basis, anchor.eyeLocal));
        const auto anatomical = anchor;
        Check(!NativeBody::StabilizeGameplayEyes(anchor, true, defaults.stabilizeEyeXZ),
              "default gameplay does not project a sneaking head onto the standing eye axis");
        const Vec3 expectedAnchor = anatomical.eyeWorld;
        Check(Same(anchor.eyeWorld, expectedAnchor) && Same(anchor.eyeLocal, anatomical.eyeLocal),
              "backward movement and crouch preserve the complete animated anatomical eye position");
        NativeBodyFollow::Sample sample;
        sample.player = 17;
        sample.tick = 1000 + n * 16;
        sample.native = anchor.root.basis;
        sample.relativeHead = Head(physicalYaw);
        sample.valid = sample.armed = true;
        const auto heading = follow.Tick(sample);
        CameraPose center;
        Check(H2ViewPolicy::FollowWorldCenter(anchor.root, {}, true, anchor.eyeWorld, center),
              "actual camera policy selects stable eye anchor");
        NativeBodyFollow::Compensate(center.basis, heading.consumed);
        // Headset height and forward motion must not move the eye socket.
        const Vec3 measured = n % 2 ? Vec3{-.45f, -.9f, .49f} : lean;
        const Vec3 physicalHead{measured.x, 1.6f + measured.y, measured.z};
        Vec3 limited;
        const float sideOffset = n % 2 ? -.35f : .12f;
        Check(H2ViewPolicy::LimitHeadDisplacement(measured, defaults.maxLeanMetres, limited) &&
                  Same(limited, {sideOffset, 0, 0}),
              "head travel is restricted to the reference right axis");
        CameraPose tracked;
        Check(Compose(center, sample.relativeHead, limited, {}, units, tracked) &&
                  Same(tracked.position, Add(expectedAnchor, Scale(center.basis.right, units * sideOffset))),
              "peeking while moving backward or crouching preserves stance and eye depth");
        Check(Same(tracked.basis.forward, Heading(initial + physicalYaw).forward),
              "acknowledged body rotation cannot replace the physical headset heading during backwalk");
        for (unsigned side = 0; side < 2; ++side) {
            CameraPose hand;
            const Vec3 controller = Add(physicalHead, handDelta[side]);
            Check(NativeHandsMath::ControllerTarget(center, tracked.position, {}, controllerRows, controller,
                                                    physicalHead, side, units, 1.25f, hand) &&
                      Same(hand.position, Add(tracked.position,
                                              Scale(MapTracking(Heading(initial), handDelta[side]), units))),
                  "both tracked hands share the same stable camera reference, including when the headset "
                  "turns");
            CameraPose eye;
            const float ipd = side ? .032f : -.032f;
            Check(Compose(center, sample.relativeHead, limited, {ipd, 0, 0}, units, eye) &&
                      Same(Subtract(eye.position, tracked.position), Scale(tracked.basis.right, ipd * units)),
                  "both stereo eyes keep their measured offset from the tracked head during backwalk");
        }
    }
    NativeBody::EyeAnchor action;
    action.root = {Heading(.6f), {1, 0, 2}};
    action.animated = action.eyes = action.standingEyes = true;
    action.standingEyeLocal = standingEye;
    action.eyeLocal = {10, 130, 15};
    action.eyeWorld = {11, 130, 17};
    const auto original = action;
    Check(!NativeBody::StabilizeGameplayEyes(action, false) && Same(action.eyeLocal, original.eyeLocal) &&
              Same(action.eyeWorld, original.eyeWorld),
          "native action observers retain their authored eye position");
    auto optional = original;
    Check(NativeBody::StabilizeGameplayEyes(optional, true, true) &&
              Near(optional.eyeLocal.x, standingEye.x) && Near(optional.eyeLocal.z, standingEye.z) &&
              Near(optional.eyeLocal.y, original.eyeLocal.y),
          "standing-axis experiment remains available only when explicitly enabled");
    Vec3 limited;
    const Vec3 measured{.45f, -.9f, .49f};
    Check(H2ViewPolicy::LimitHeadDisplacement(measured, .35f, limited) && Same(limited, {.35f, 0, 0}) &&
              H2ViewPolicy::LimitHeadDisplacement(measured, 0, limited) && Same(limited, {}),
          "right lean is bounded and can be disabled");
    Check(H2ViewPolicy::LimitHeadDisplacement({0, .2f, -.45f}, .35f, limited) && Same(limited, {}) &&
              H2ViewPolicy::LimitHeadDisplacement({0, -.4f, .45f}, .35f, limited) && Same(limited, {}),
          "neither leaning forward nor leaning back moves the eyes");
    for (float yaw : {-2.4f, -1.5707963f, .6f, 1.5707963f, 3.14f}) {
        auto reference = Heading(.3f);
        const auto body = reference;
        NativeBodyFollow::Compensate(reference, yaw);
        const Vec3 physicallyRight{std::cos(yaw), 0, std::sin(yaw)};
        const Vec3 physicallyAhead{std::sin(yaw), 0, -std::cos(yaw)};
        Check(H2ViewPolicy::LimitHeadDisplacement(Scale(physicallyAhead, .4f), .35f, limited, yaw) &&
                  Same(limited, {}),
              "physical forward lean is ignored even after the avatar has turned");
        Check(H2ViewPolicy::LimitHeadDisplacement(Add(Scale(physicallyRight, -.2f), physicallyAhead), .35f,
                                                  limited, yaw) &&
                  Same(MapTracking(reference, limited), Scale(body.right, -.2f)),
              "lean remains strictly across the shoulders after a physical turn");
    }
    const NativeHeadContact::Volume volume{Heading(0), 5, 10, 5};
    for (float sign : {-1.f, 1.f}) {
        const auto wall = [&](Vec3, Vec3 to, NativeHeadContact::Hit& hit) {
            if (to.x * sign >= 25.f)
                hit = {true, {sign * 25, 0, 0}, {-sign, 0, 0}};
            return true;
        };
        float fraction = 0;
        Check(NativeHeadContact::Sweep({}, {sign * 35, 0, 0}, volume, units, wall, fraction) &&
                  Near(35 * fraction, 13.8f),
              "corners of the combined near plane stay short of the wall in both directions");
        Check(NativeHeadContact::Sweep({}, {sign * 10, 0, 0}, volume, units, wall, fraction) &&
                  Near(fraction, 1.f),
              "unobstructed peek keeps its entire range");
    }
    const auto sentinel = limited;
    Check(
        !H2ViewPolicy::LimitHeadDisplacement({std::numeric_limits<float>::quiet_NaN(), 0, 0}, .8f, limited) &&
            Same(limited, sentinel) && !H2ViewPolicy::LimitHeadDisplacement(lean, -1, limited) &&
            Same(limited, sentinel),
        "invalid tracking or position limit fails atomically");
    std::printf("H2 anatomical backwalk/crouch camera and hands: %u checks PASS\n", checks);
}
