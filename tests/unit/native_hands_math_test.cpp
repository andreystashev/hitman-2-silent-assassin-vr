#include "game/player/native_hands_math.hpp"
#include "shared/hands_ipc.hpp"
#include <cmath>
#include <cstdio>
#include <limits>

using namespace NativeCameraMath;
namespace {
int failures = 0;
void Check(bool condition, const char* message) {
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}
bool Near(float a, float b) {
    return std::fabs(a - b) < .0001f;
}
bool Same(Vec3 a, Vec3 b) {
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z);
}
bool Same(const Basis& a, const Basis& b) {
    return Same(a.forward, b.forward) && Same(a.up, b.up) && Same(a.right, b.right);
}
} // namespace
int main() {
    CameraPose base;
    base.position = {10, 150, 20};
    const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    CameraPose left, right;
    Check(NativeHandsMath::ControllerTarget(base, base.position, {}, identity, {-0.2f, 1.3f, -.4f},
                                            {0, 1.6f, 0}, 0, 100, 1.25f, left),
          "left pose accepted");
    Check(Same(left.position, {50, 120, 40}),
          "controller translated from live head to native head, exactly once");
    Check(NativeHandsMath::ControllerTarget(base, base.position, {}, identity, {.2f, 1.3f, -.4f},
                                            {0, 1.6f, 0}, 1, 100, 1.25f, right),
          "right pose accepted");
    Check(Same(right.position, {50, 120, 0}), "right controller remains on right side");
    Check(Same(left.basis.right, base.basis.forward) && Same(right.basis.right, base.basis.forward),
          "native wrist +X/fingers point along controller -Z");
    Check(Same(Scale(left.basis.up, -1), base.basis.up) && Same(right.basis.up, base.basis.up),
          "mirrored thumbs both point up");
    Check(ValidatePose(left) && ValidatePose(right), "native wrist bases retain native handedness");

    const float angle = .5f * 3.14159265358979323846f;
    const float q[4] = {0, std::sin(angle * .5f), 0, std::cos(angle * .5f)};
    float rotation[9];
    Hands::RotationFromQuat(q, rotation);
    CameraPose turned;
    Check(NativeHandsMath::ControllerTarget(base, base.position, {}, rotation, {0, 1.6f, -.4f}, {0, 1.6f, 0},
                                            1, 100, 1.25f, turned),
          "yawed controller accepted");
    Check(Same(turned.basis.right, Scale(base.basis.right, -1)),
          "positive physical yaw turns fingers left, without matrix inversion");

    CameraPose recentered;
    const Quat reference{q[0], q[1], q[2], q[3]};
    const Vec3 hand = Rotate(reference, {.2f, -.3f, -.4f});
    const Vec3 headTracking{3.f, 1.6f, -2.f};
    Check(NativeHandsMath::ControllerTarget(base, base.position, reference, rotation, Add(headTracking, hand),
                                            headTracking, 1, 100, 1.25f, recentered),
          "recentered controller accepted");
    Check(Same(recentered.position, right.position) && Same(recentered.basis, right.basis),
          "recenter yaw uses same reference for position and rotation");
    CameraPose translatedPair;
    const Vec3 pairHead{.1f, 1.6f, 0};
    const Vec3 pairWorldHead = Add(base.position, Scale(MapTracking(base.basis, {.1f, 0, 0}), 100));
    Check(NativeHandsMath::ControllerTarget(base, pairWorldHead, {}, identity, {.2f, 1.3f, -.4f}, pairHead, 1,
                                            100, 1.25f, translatedPair),
          "translated stereo pair accepted");
    Check(Same(translatedPair.position, right.position),
          "stationary world controller remains fixed when matching camera-pair head translates");

    // Character-eye lock deliberately ignores a stale room-scale origin.
    // Controller position must remain relative to the same physical head,
    // even after a large common relocation of the user and controllers.
    CameraPose anatomical = base;
    anatomical.position = {3.08546f, 152.61857f, -27.70440f};
    CameraPose headLocked, lockedHand, movedLockedHand;
    const Vec3 physicalHead{.35f, .78f, .46f}, physicalHand{.55f, .48f, .06f};
    Check(Compose(anatomical, {}, {}, {}, 100, headLocked) && Same(headLocked.position, anatomical.position),
          "zero head translation anchors the camera at actual eye midpoint");
    Check(NativeHandsMath::ControllerTarget(anatomical, headLocked.position, {}, identity, physicalHand,
                                            physicalHead, 1, 100, 1.25f, lockedHand),
          "head-locked anatomical hand target accepted");
    const Vec3 relocated{-.8f, .6f, .9f};
    Check(NativeHandsMath::ControllerTarget(anatomical, headLocked.position, {}, identity,
                                            Add(physicalHand, relocated), Add(physicalHead, relocated), 1,
                                            100, 1.25f, movedLockedHand),
          "relocated physical user remains tracked");
    Check(Same(lockedHand.position, movedLockedHand.position) &&
              Same(lockedHand.basis, movedLockedHand.basis),
          "head locking does not drag hands toward old room origin");
    Check(Same(Subtract(lockedHand.position, anatomical.position), {40, -30, -20}),
          "hand translation shares exact anatomical camera origin and reference axes");

    CameraPose clamped;
    Check(NativeHandsMath::ControllerTarget(base, {0, 0, 0}, {}, identity, {0, 0, -10}, {0, 0, 0}, 1, 100,
                                            1.25f, clamped),
          "out-of-reach sample accepted with clamp");
    Check(Same(clamped.position, {125, 0, 0}), "hand reach clamped radially in metres");
    CameraPose previous = clamped;
    float corrupt[9] = {1, 0, 0, 0, 1, 0, 0, 0, std::numeric_limits<float>::quiet_NaN()};
    Check(!NativeHandsMath::ControllerTarget(base, {0, 0, 0}, {}, corrupt, {0, 0, 0}, {0, 0, 0}, 1, 100,
                                             1.25f, clamped),
          "invalid controller orientation rejected");
    Check(Same(previous.position, clamped.position) && Same(previous.basis, clamped.basis),
          "invalid sample leaves output untouched");
    Check(!NativeHandsMath::ControllerTarget(base, {0, 0, 0}, {}, identity, {0, 0, 0}, {0, 0, 0}, 2, 100,
                                             1.25f, clamped),
          "invalid hand side rejected");

    Hands::Pose pose;
    pose.orientationValid = true;
    pose.positionValid = true;
    pose.tick = 100;
    Check(Hands::Fresh(pose, 200) && !Hands::Fresh(pose, 201) && !Hands::Fresh(pose, 99),
          "controller tracking expires and rejects future timestamps");
    pose.tick = 0xfffffff0;
    Check(Hands::Fresh(pose, 0x20), "tracking expiry tolerates DWORD timer wrap");
    std::printf("Native hands math: %s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
