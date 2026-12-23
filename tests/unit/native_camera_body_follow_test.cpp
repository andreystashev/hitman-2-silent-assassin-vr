#include "game/player/native_camera_body_follow.hpp"
#include "game/player/native_hands_math.hpp"
#include "game/player/native_body.hpp"
#include "game/player/h2_view_policy.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace NativeCameraMath;
using namespace NativeBodyFollow;
namespace {
unsigned checks = 0;
void Check(bool value, const char* name) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        std::exit(1);
    }
}
bool Near(float a, float b) {
    return std::fabs(a - b) < .0001f;
}
bool Same(Vec3 a, Vec3 b) {
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z);
}
Basis Heading(float angle) {
    return {{std::sin(angle), 0, std::cos(angle)}, {0, 1, 0}, {std::cos(angle), 0, -std::sin(angle)}};
}
Quat PhysicalRight(float angle) {
    return {0, -std::sin(angle * .5f), 0, std::cos(angle * .5f)};
}
} // namespace
int main() {
    Engine engine;
    Sample sample;
    sample.player = 0x1234;
    sample.tick = 1000;
    sample.native = Heading(0);
    sample.relativeHead = PhysicalRight(.6f);
    sample.valid = sample.armed = true;
    auto first = engine.Tick(sample);
    Check(Near(first.error, .6f) && Near(first.turn, .6f) && Near(first.consumed, 0),
          "physical right heading requests positive native turn");
    sample.tick += 16;
    sample.native = Heading(.1f);
    auto followed = engine.Tick(sample);
    Check(Near(followed.consumed, .1f) && Near(followed.error, .5f),
          "actual completed native yaw is consumed");
    CameraPose anchor;
    anchor.basis = sample.native;
    anchor.position = {3, 166, -14};
    Compensate(anchor.basis, followed.consumed);
    CameraPose view;
    Check(Compose(anchor, sample.relativeHead, {}, {}, 100, view) &&
              Same(view.basis.forward, Heading(.6f).forward),
          "native body follow does not double HMD rotation");
    const Vec3 expectedPosition = anchor.position;
    Check(Same(view.position, expectedPosition),
          "body heading compensation never moves anatomical eye origin");
    const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    CameraPose handBefore, handAfter;
    CameraPose previous;
    previous.basis = Heading(0);
    previous.position = anchor.position;
    Check(NativeHandsMath::ControllerTarget(previous, previous.position, {}, identity, {.2f, 1.3f, -.4f},
                                            {0, 1.6f, 0}, 1, 100, 1.25f, handBefore) &&
              NativeHandsMath::ControllerTarget(anchor, anchor.position, {}, identity, {.2f, 1.3f, -.4f},
                                                {0, 1.6f, 0}, 1, 100, 1.25f, handAfter) &&
              Same(handBefore.position, handAfter.position) &&
              Same(handBefore.basis.right, handAfter.basis.right),
          "hands use the same compensated world reference as camera");
    sample.tick += 16;
    sample.native = Heading(.3f);
    sample.manual = true;
    auto manual = engine.Tick(sample);
    Check(Near(manual.consumed, .1f) && Near(manual.turn, 0),
          "manual stick turn is never consumed as auto body following");
    sample.tick += 16;
    sample.native = Heading(.4f);
    sample.manual = false;
    auto manualTail = engine.Tick(sample);
    Check(Near(manualTail.consumed, .1f), "last manual native update remains in world reference");
    sample.tick += 16;
    sample.native = Heading(.5f);
    sample.armed = false;
    auto unfocused = engine.Tick(sample);
    Check(Near(unfocused.consumed, .1f) && Near(unfocused.turn, 0),
          "focus loss suspends input without jumping camera reference");
    sample.tick += 16;
    sample.native = Heading(.6f);
    sample.armed = true;
    auto resumed = engine.Tick(sample);
    Check(Near(resumed.consumed, .1f), "focus resume does not consume the unfocused native turn");
    sample.tick += 500;
    sample.native = Heading(.7f);
    Check(Near(engine.Tick(sample).consumed, .1f), "stale acknowledgement is not consumed");
    sample.tick += 16;
    sample.native = Heading(2.7f);
    Check(Near(engine.Tick(sample).consumed, .1f),
          "scripted heading jump is not attributed to mouse following");
    sample.recenter = 1;
    sample.tick += 16;
    Check(Near(engine.Tick(sample).consumed, 0), "explicit recenter resets body compensation");
    sample.tick += 16;
    sample.native = Heading(2.8f);
    engine.Tick(sample);
    sample.player = 0x5678;
    sample.tick += 16;
    Check(Near(engine.Tick(sample).consumed, 0),
          "new player never inherits another actor's body compensation");
    sample.valid = false;
    sample.tick += 16;
    Check(Near(engine.Tick(sample).turn, 0), "tracking loss revokes native turning");
    sample.valid = true;
    sample.relativeHead = {std::sin(.785398163f), 0, 0, std::cos(.785398163f)};
    sample.tick += 16;
    Check(Near(engine.Tick(sample).turn, 0), "vertical HMD gaze never requests arbitrary yaw");
    sample.relativeHead = PhysicalRight(2.f);
    sample.tick += 16;
    Check(Near(engine.Tick(sample).turn, 2.f), "full large heading error reaches host adaptive catch-up");
    sample.enabled = false;
    sample.tick += 16;
    Check(Near(engine.Tick(sample).turn, 0), "configured body follow off preserves native manual turning");
    Engine action;
    Sample actionSample;
    actionSample.player = 17;
    actionSample.tick = 300;
    actionSample.native = Heading(0);
    actionSample.relativeHead = PhysicalRight(.8f);
    actionSample.valid = actionSample.armed = true;
    Check(Near(action.Tick(actionSample).turn, .8f), "normal gameplay requests body yaw before action");
    actionSample.enabled = false;
    actionSample.tick += 16;
    actionSample.native = Heading(.2f);
    const auto actionFrame = action.Tick(actionSample);
    Check(Near(actionFrame.consumed, 0) && Near(actionFrame.turn, 0),
          "first disabled action frame never attributes native action yaw to the previous request");
    actionSample.enabled = true;
    actionSample.tick += 16;
    actionSample.native = Heading(.3f);
    const auto actionExit = action.Tick(actionSample);
    Check(Near(actionExit.consumed, 0) && Near(actionExit.turn, .8f),
          "reenabling after an action does not consume its final yaw without a fresh pending request");
    actionSample.tick += 16;
    actionSample.native = Heading(.4f);
    Check(Near(action.Tick(actionSample).consumed, .1f),
          "only a subsequent fresh request can consume a new native yaw");
    // Turning the head does not rotate stationary physical controllers. The
    // two device rows deliberately point in opposite directions.
    const float opposite[9] = {-1, 0, 0, 0, 1, 0, 0, 0, -1};
    CameraPose independentBase;
    independentBase.basis = Heading(.35f);
    independentBase.position = {10, 160, -25};
    const Vec3 headPosition{.03f, 1.6f, -.04f}, hands[2] = {{-.40f, 1.25f, -.2f}, {.43f, 1.23f, .18f}};
    CameraPose startHands[2];
    for (unsigned side = 0; side < 2; ++side)
        Check(NativeHandsMath::ControllerTarget(independentBase, independentBase.position, {},
                                                side ? opposite : identity, hands[side], headPosition, side,
                                                100, 1.25f, startHands[side]),
              "opposed tracked hands have valid native targets");
    for (float yaw : {0.f, 1.570796327f, 3.141592654f, -1.570796327f}) {
        CameraPose head;
        Check(Compose(independentBase, PhysicalRight(yaw), {}, {}, 100, head),
              "head-only turn produces a valid HMD view");
        for (unsigned side = 0; side < 2; ++side) {
            CameraPose hand;
            Check(NativeHandsMath::ControllerTarget(independentBase, head.position, {},
                                                    side ? opposite : identity, hands[side], headPosition,
                                                    side, 100, 1.25f, hand) &&
                      Same(hand.position, startHands[side].position) &&
                      Same(hand.basis.forward, startHands[side].basis.forward) &&
                      Same(hand.basis.right, startHands[side].basis.right),
                  "head-only yaw leaves each differently oriented controller fixed in world space");
        }
    }
    Engine turn180;
    Sample physical;
    physical.player = 9;
    physical.tick = 100;
    physical.valid = physical.armed = true;
    physical.native = Heading(.35f);
    physical.relativeHead = PhysicalRight(3.141592654f);
    const auto wanted = turn180.Tick(physical);
    Check(std::fabs(std::fabs(wanted.turn) - 3.141592654f) < .0001f,
          "180-degree HMD turn requests the entire wrapped error");
    // Preserve the sign chosen at the pi seam, not a floating-point guess.
    const float direction = wanted.turn < 0 ? -1.f : 1.f;
    for (unsigned n = 1; n <= 24; ++n) {
        physical.tick += 16;
        physical.native = Heading(.35f + direction * 3.141592654f * n / 24.f);
        const auto out = turn180.Tick(physical);
        CameraPose adjusted = independentBase;
        adjusted.basis = physical.native;
        Compensate(adjusted.basis, out.consumed);
        CameraPose head;
        Check(Compose(adjusted, physical.relativeHead, {}, {}, 100, head),
              "acknowledged 180-degree body rotation keeps a valid HMD view");
        for (unsigned side = 0; side < 2; ++side) {
            CameraPose hand;
            Check(NativeHandsMath::ControllerTarget(adjusted, head.position, {}, side ? opposite : identity,
                                                    hands[side], headPosition, side, 100, 1.25f, hand) &&
                      Same(hand.position, startHands[side].position) &&
                      Same(hand.basis.forward, startHands[side].basis.forward) &&
                      Same(hand.basis.right, startHands[side].basis.right),
                  "acknowledged body yaw does not rotate either tracked hand away from world position");
        }
    }
    Engine jump;
    Sample j;
    j.player = 1;
    j.tick = 1000;
    j.native = Heading(0);
    j.relativeHead = PhysicalRight(2.8f);
    j.valid = j.armed = true;
    jump.Tick(j);
    j.tick += 16;
    j.native = Heading(1.3f);
    Check(Near(jump.Tick(j).consumed, 0),
          "unacknowledged 1.3-radian scene jump is not silently treated as a physical body-follow turn");
    // Real camera sequence: physical head turns 180 degrees, the game
    // acknowledges automatic body yaw, then the right stick adds manual yaw.
    // The camera center must remain on the standing anatomical eye axis of
    // the CURRENT body, including after an earlier accumulated automatic yaw.
    Engine combined;
    Sample c;
    c.player = 123;
    c.tick = 5000;
    c.valid = c.armed = true;
    const float pi = 3.141592654f, initial = .35f;
    c.native = Heading(initial);
    c.relativeHead = PhysicalRight(pi);
    auto request = combined.Tick(c);
    const float sign = request.turn < 0 ? -1.f : 1.f;
    for (unsigned n = 1; n <= 24; ++n) {
        c.tick += 16;
        c.native = Heading(initial + sign * pi * n / 24.f);
        combined.Tick(c);
    }
    const Vec3 standingEye{0, 168.39f, -8.88f}, bodyRoot{10, 0, -25};
    for (float manual : {0.f, pi * .5f, pi}) {
        c.tick += 16;
        c.manual = true;
        c.native = Heading(initial + sign * pi + manual);
        const auto out = combined.Tick(c);
        Check(std::fabs(std::fabs(out.consumed) - pi) < .0002f,
              "manual yaw never consumes earlier automatic body turn");
        const Vec3 anatomicalEye = Add(bodyRoot, NativeBody::Transform(c.native, standingEye));
        CameraPose captured{c.native, anatomicalEye}, center;
        Check(H2ViewPolicy::FollowWorldCenter(captured, {}, true, anatomicalEye, center),
              "native anatomical eye center is selected");
        Compensate(center.basis, out.consumed);
        CameraPose head;
        Check(Compose(center, c.relativeHead, {}, {}, 100, head) && Same(head.position, anatomicalEye),
              "basis compensation preserves current body eye location after auto and manual yaw");
        Check(Same(head.basis.forward, c.native.forward),
              "tracked head and body face the same direction after turn");
        for (float ipd : {-.032f, .032f}) {
            CameraPose stereo;
            Check(Compose(center, c.relativeHead, {}, {ipd, 0, 0}, 100, stereo) &&
                      Same(Subtract(stereo.position, head.position), Scale(head.basis.right, ipd * 100)),
                  "each eye is offset from the same anatomical center");
        }
        CameraPose h[2];
        const Vec3 headAtRest{0, 1.6f, 0};
        for (unsigned side = 0; side < 2; ++side)
            Check(NativeHandsMath::ControllerTarget(center, head.position, {}, side ? opposite : identity,
                                                    hands[side], headAtRest, side, 100, 1.25f, h[side]),
                  "both oppositely directed controllers share the anatomical camera center");
    }
    // Between alternating eye renders retain first eye's horizontal pivot,
    // while actor translation and the latest native eye height still follow.
    const Vec3 firstEye = Add(bodyRoot, NativeBody::Transform(Heading(initial + sign * pi), standingEye));
    const Vec3 rootDelta{3, 0, 4},
        liveEye = Add(Add(bodyRoot, rootDelta),
                      NativeBody::Transform(Heading(initial + sign * pi + .02f), standingEye));
    Vec3 pairEye;
    CameraPose pairCenter;
    Check(H2ViewPolicy::PairEyePosition(firstEye, rootDelta, liveEye, pairEye) &&
              H2ViewPolicy::FollowWorldCenter({Heading(initial + sign * pi), firstEye}, rootDelta, true,
                                              pairEye, pairCenter) &&
              Near(pairCenter.position.x, firstEye.x + rootDelta.x) &&
              Near(pairCenter.position.z, firstEye.z + rootDelta.z) && Near(pairCenter.position.y, liveEye.y),
          "second eye retains pair pivot and follows actor translation and posture");
    // Exhaustively verify signs and compensation at many native/head headings,
    // including the +/-pi boundary where wrapped differences are essential.
    for (int i = -30; i <= 30; ++i)
        for (int j = -25; j <= 25; ++j) {
            const float initial = i * .1f, physical = j * .1f, delta = physical < 0 ? -.04f : .04f;
            Engine test;
            Sample s;
            s.player = 1;
            s.tick = 0xfffffff0u;
            s.native = Heading(initial);
            s.relativeHead = PhysicalRight(physical);
            s.valid = s.armed = true;
            const auto before = test.Tick(s);
            s.tick = 0x10;
            s.native = Heading(initial + delta);
            const auto after = test.Tick(s);
            Basis basis = s.native;
            Compensate(basis, after.consumed);
            CameraPose result;
            Check(Compose({basis, {}}, s.relativeHead, {}, {}, 100, result) &&
                      Same(result.basis.forward,
                           Heading(initial + physical + (before.turn == 0 ? delta : 0)).forward),
                  "all native and HMD yaw signs, wrap and double-turn compensation");
        }
    std::printf("Native body heading follow: %u checks passed.\n", checks);
}
