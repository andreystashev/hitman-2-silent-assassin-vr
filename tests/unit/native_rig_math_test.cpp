#include "game/player/native_rig_math.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>

using namespace NativeCameraMath;
using namespace NativeRigMath;
namespace {
int failures = 0, checks = 0;
void Check(bool okay, const char* label) {
    ++checks;
    if (!okay) {
        ++failures;
        if (failures < 20)
            std::printf("FAIL: %s\n", label);
    }
}
bool Near(Vec3 a, Vec3 b, float tolerance = .002f) {
    return NativeArmMath::Length(Subtract(a, b)) < tolerance;
}
Basis Along(Vec3 direction) {
    Vec3 right, up;
    NativeArmMath::Unit(direction, right);
    const Vec3 seed = std::fabs(right.y) < .8f ? Vec3{0, 1, 0} : Vec3{0, 0, 1};
    NativeArmMath::Unit(Subtract(seed, Scale(right, Dot(seed, right))), up);
    return {Cross(right, up), up, right};
}
} // namespace
int main() {
    constexpr unsigned count = 12, upper = 3, lower = 4, wrist = 5;
    const std::uint32_t parents[count] = {0, 0, 0, 2, 3, 4, 5, 6, 0, 8, 9, 10};
    std::array<Bone, count> animated{};
    for (auto& b : animated)
        b.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    // Read-only native Contracts standing-pose arm lengths/coordinates.
    animated[upper].position = {18.8f, 144.05f, 1.69f};
    animated[lower].position = Add(animated[upper].position, {2.8944f, -26.2732f, .4736f});
    animated[wrist].position = Add(animated[lower].position, {3.2268f, -25.3678f, -4.3685f});
    animated[upper].basis = Along(Subtract(animated[lower].position, animated[upper].position));
    animated[lower].basis = Along(Subtract(animated[wrist].position, animated[lower].position));
    animated[wrist].basis = Along({.2f, -.8f, -.3f});
    animated[6].basis = animated[wrist].basis;
    animated[7].basis = animated[wrist].basis;
    animated[6].position = Add(animated[wrist].position, Transform(animated[wrist].basis, {4.f, 1.f, 0}));
    animated[7].position = Add(animated[6].position, Transform(animated[wrist].basis, {3.f, 0, .5f}));
    for (unsigned i = 8; i < count; ++i)
        animated[i].position = {-float(i), 100.f + float(i), 2.f};
    const float upperLength =
        NativeArmMath::Length(Subtract(animated[lower].position, animated[upper].position));
    const float lowerLength =
        NativeArmMath::Length(Subtract(animated[wrist].position, animated[lower].position));
    const Vec3 fingerLocal =
        Inverse(animated[wrist].basis, Subtract(animated[7].position, animated[wrist].position));
    const Quat rotation{.18257418f, .36514836f, -.18257418f, .89442719f};
    Basis absolute;
    absolute.forward = Rotate(rotation, {0, 0, 1});
    absolute.up = Rotate(rotation, {0, 1, 0});
    absolute.right = Rotate(rotation, {1, 0, 0});
    Check(ValidateBasis(absolute), "test wrist orientation is native orthonormal");
    for (int x = -3; x <= 3; ++x)
        for (int y = -3; y <= 3; ++y)
            for (int z = -3; z <= 3; ++z) {
                CameraPose target{absolute, Add(animated[upper].position,
                                                {float(x) * 19.f, float(y) * 19.f, float(z) * 19.f})};
                std::array<Bone, count> posed;
                Result result;
                const bool okay = SolveArm(animated.data(), parents, count, upper, lower, wrist, target,
                                           {.75f, -.7f, .45f}, posed.data(), result);
                Check(okay, "native subtree solve succeeds for workspace target");
                if (!okay)
                    continue;
                Check(Near(posed[upper].position, animated[upper].position),
                      "shoulder remains attached to clavicle");
                Check(
                    std::fabs(NativeArmMath::Length(Subtract(posed[lower].position, posed[upper].position)) -
                              upperLength) < .002f,
                    "native upper-arm length preserved");
                Check(
                    std::fabs(NativeArmMath::Length(Subtract(posed[wrist].position, posed[lower].position)) -
                              lowerLength) < .002f,
                    "native forearm length preserved");
                Check(Near(Scale(posed[upper].basis.right, upperLength),
                           Subtract(posed[lower].position, posed[upper].position)),
                      "upper-arm local X follows solved segment");
                Check(Near(Scale(posed[lower].basis.right, lowerLength),
                           Subtract(posed[wrist].position, posed[lower].position)),
                      "forearm local X follows solved segment");
                Check(Near(posed[wrist].basis.right, absolute.right) &&
                          Near(posed[wrist].basis.up, absolute.up) &&
                          Near(posed[wrist].basis.forward, absolute.forward),
                      "absolute tracked wrist rotation preserved");
                Check(Near(Inverse(posed[wrist].basis, Subtract(posed[7].position, posed[wrist].position)),
                           fingerLocal),
                      "finger descendants retain animated wrist-relative pose");
                Check(!std::memcmp(posed.data() + 8, animated.data() + 8, 4 * sizeof(Bone)),
                      "opposite arm is byte-for-byte unchanged");
                Check(!std::memcmp(posed.data(), animated.data(), upper * sizeof(Bone)),
                      "head and clavicle are byte-for-byte unchanged");
                const float distance =
                    NativeArmMath::Length(Subtract(target.position, animated[upper].position));
                Check(distance > upperLength + lowerLength ? result.clamped : true,
                      "unreachable controller position reports anatomical clamp");
                if (distance > 1.f && distance < upperLength + lowerLength - .01f)
                    Check(Near(posed[wrist].position, target.position),
                          "reachable target is reached exactly");
            }
    // Native root is a proper R/U/F coordinate transform despite stored F/U/R
    // rows having negative determinant. Include a translated, rotated root.
    CameraPose root{absolute, {48.f, 22.f, 9900.f}}, local{animated[wrist].basis, animated[wrist].position};
    const CameraPose world = ToWorld(root, {local.basis, local.position});
    const CameraPose roundtrip = ToModel(root, world);
    Check(Near(roundtrip.position, local.position, .003f) && Near(roundtrip.basis.right, local.basis.right) &&
              Near(roundtrip.basis.up, local.basis.up),
          "native model/world wrist roundtrip handles translated reflected storage basis");
    std::array<Bone, count> untouched = animated;
    Result result;
    CameraPose invalid{absolute, {1, 2, 3}};
    invalid.basis.right.x = std::numeric_limits<float>::quiet_NaN();
    Check(!SolveArm(animated.data(), parents, count, upper, lower, wrist, invalid, {0, 1, 0},
                    untouched.data(), result) &&
              !std::memcmp(untouched.data(), animated.data(), sizeof(animated)),
          "invalid wrist rejects without mutating bones");
    auto cyclic = std::array<std::uint32_t, count>{};
    std::memcpy(cyclic.data(), parents, sizeof(parents));
    cyclic[7] = 7;
    Check(!SolveArm(animated.data(), cyclic.data(), count, upper, lower, wrist, local, {0, 1, 0},
                    untouched.data(), result) &&
              !std::memcmp(untouched.data(), animated.data(), sizeof(animated)),
          "cyclic hierarchy rejects without mutating bones");
    auto aliased = animated;
    Check(SolveArm(aliased.data(), parents, count, upper, lower, wrist, {absolute, {20, 130, 20}}, {0, -1, 0},
                   aliased.data(), result),
          "in-place native bone array is supported");
    const Bone rest[] = {animated[upper], animated[lower], animated[wrist]};
    auto walking = animated;
    for (unsigned i = upper; i <= 7; ++i)
        walking[i].position.y += 8.f;
    constexpr float crouch = -25.f;
    const CameraPose reachable{absolute, Add(rest[0].position, {10.f, crouch - 20.f, 20.f})};
    Check(SolveRestArm(walking.data(), parents, count, upper, lower, wrist, rest, {0, crouch, 0}, 100.f,
                       reachable, {0, -1, 0}, untouched.data(), result),
          "stable arm solves against a crouched rest shoulder");
    Check(Near(result.joints.shoulder, Add(rest[0].position, {0, crouch, 0})) &&
              Near(untouched[wrist].position, reachable.position),
          "step sway cannot shift the shoulder or tracked wrist");
    Check(Near(Inverse(untouched[wrist].basis, Subtract(untouched[7].position, untouched[wrist].position)),
               fingerLocal),
          "stable shoulders preserve the authored wrist-relative fingers");
    auto sleeveParents = std::array<std::uint32_t, count>{};
    std::memcpy(sleeveParents.data(), parents, sizeof(parents));
    sleeveParents[8] = lower;
    walking[8].position = Add(walking[lower].position, Transform(walking[lower].basis, {12.f, 2.f, 0.f}));
    Check(
        SolveRestArm(walking.data(), sleeveParents.data(), count, upper, lower, wrist, rest, {0, crouch, 0},
                     100.f, reachable, {0, -1, 0}, untouched.data(), result) &&
            Near(Inverse(untouched[lower].basis, Subtract(untouched[8].position, untouched[lower].position)),
                 {12.f, 2.f, 0.f}),
        "the forearm sleeve helper follows the elbow, even when a running pose has shifted both forward");
    auto stopping = walking;
    const Bone clavicle{absolute, Subtract(rest[0].position, {9.f, 0.f, 0.f})};
    stopping[2] = clavicle;
    for (unsigned i = 2; i <= 8; ++i)
        stopping[i].position.z += 22.f;
    const CameraPose close{absolute, Add(rest[0].position, {0.f, -4.f, 3.f})};
    Check(
        SolveRestArm(stopping.data(), sleeveParents.data(), count, upper, lower, wrist, rest, {}, 100.f,
                     close, {0, -1, 0}, untouched.data(), result, &clavicle, 12.5f) &&
            result.clamped && Near(untouched[2].position, clavicle.position) &&
            Near(result.joints.shoulder, rest[0].position) &&
            Near(Inverse(untouched[lower].basis, Subtract(untouched[8].position, untouched[lower].position)),
                 {12.f, 2.f, 0.f}) &&
            std::fabs(NativeArmMath::Length(Subtract(result.joints.wrist, result.joints.shoulder)) - 12.5f) <
                .002f,
        "a forward stopping pose keeps the clavicle and sleeve attached while preventing a folded elbow");
    // Model-space eye travel measured in a sprint and abrupt stop on C2-1.
    // Compare the entire rendered chain relative to the view, including the
    // transition through the old full-extension clamp.
    for (float depth : {34.f, 55.f}) {
        std::array<Bone, count> reference{};
        const auto goal = Add(rest[0].position, {3, -15, -depth});
        for (Vec3 stance : {Vec3{}, Vec3{-4, -2, -19}, Vec3{5, -3, -13}, Vec3{-7, -10, 27}, Vec3{-3, -15, 23},
                            Vec3{1, -3, 10}}) {
            Check(SolveRestArm(stopping.data(), sleeveParents.data(), count, upper, lower, wrist, rest,
                               stance, 100.f, {absolute, Add(goal, stance)}, {0, -1, 0}, untouched.data(),
                               result, &clavicle, 12.5f),
                  "braking solves from the current eye socket");
            if (stance.z == 0)
                reference = untouched;
            for (unsigned i : {2u, upper, lower, wrist, 8u})
                Check(Near(Subtract(untouched[i].position, stance), reference[i].position) &&
                          Near(untouched[i].basis.right, reference[i].basis.right),
                      "stationary controller holds clavicle, elbow and sleeve steady relative to the eyes");
        }
    }
    const CameraPose extended{absolute, Add(rest[0].position, {75.f, 0, 0})};
    Check(SolveRestArm(walking.data(), parents, count, upper, lower, wrist, rest, {}, 100.f, extended,
                       {0, -1, 0}, untouched.data(), result) &&
              result.joints.shoulder.x > rest[0].position.x &&
              result.joints.shoulder.x <= rest[0].position.x + 25.f,
          "extended controller moves the shoulder only within the reach allowance");
    for (float sign : {-1.f, 1.f}) {
        auto neutral = animated, rolled = animated, bent = animated;
        const Vec3 axis{sign, 0, 0};
        neutral[lower].basis = rolled[lower].basis = bent[lower].basis = Along(axis);
        neutral[wrist].basis = rolled[wrist].basis = bent[wrist].basis = Along(axis);
        const auto turn = [&](Vec3 direction, float degrees) {
            const float halfAngle = degrees * .00872664626f;
            const auto imag = Scale(direction, std::sin(halfAngle));
            const Quat q{imag.x, imag.y, imag.z, std::cos(halfAngle)};
            const auto hand = neutral[wrist].basis;
            return Basis{Rotate(q, hand.forward), Rotate(q, hand.up), Rotate(q, hand.right)};
        };
        const Basis tracked = turn(axis, 90.f);
        FollowWristRoll(rolled.data(), parents, count, lower, wrist, axis, tracked);
        FollowWristRoll(bent.data(), parents, count, lower, wrist, axis, turn({0, 1, 0}, 65.f));
        const Vec3 rolledUp = rolled[lower].basis.up, neutralUp = neutral[lower].basis.up;
        Check(Dot(rolledUp, neutralUp) > .85f && Dot(rolledUp, tracked.up) > .4f &&
                  Near(rolled[lower].basis.right, axis),
              "both cuffs share a limited part of anatomical wrist roll");
        Check(Near(bent[lower].basis.up, neutralUp), "wrist bending does not twist the sleeve");
        Check(!std::memcmp(rolled.data() + wrist, neutral.data() + wrist, (count - wrist) * sizeof(Bone)),
              "forearm roll leaves the wrist, fingers and other arm intact");
        auto beforeWrap = neutral, afterWrap = neutral;
        FollowWristRoll(beforeWrap.data(), parents, count, lower, wrist, axis, turn(axis, 179.9f));
        FollowWristRoll(afterWrap.data(), parents, count, lower, wrist, axis, turn(axis, -179.9f));
        Check(Near(beforeWrap[lower].basis.up, afterWrap[lower].basis.up),
              "a complete wrist turn crosses 180 degrees without a sleeve flip");
    }
    std::printf("Native rig pose math: %d checks, %s\n", checks, failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
