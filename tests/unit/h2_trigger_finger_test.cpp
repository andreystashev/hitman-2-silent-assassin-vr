#include "game/interaction/h2_trigger_finger.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
using namespace NativeCameraMath;
using NativeRigMath::Bone;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* label) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
bool Near(Vec3 a, Vec3 b, float epsilon = .001f) {
    const auto d = Subtract(a, b);
    return Dot(d, d) < epsilon * epsilon;
}
float Length(Vec3 a, Vec3 b) {
    const auto d = Subtract(a, b);
    return std::sqrt(Dot(d, d));
}
void Make(H2Skeleton::Metadata& m, Bone* b, unsigned side) {
    m = {};
    m.count = 7;
    const char* names[2][4] = {{"LEFT_HAND", "LEFT_FINGER_1", "LEFT_FINGER_1_1", "LEFT_FINGER_1_2"},
                               {"RIGHT_HAND", "RIGHT_FINGER_1", "RIGHT_FINGER_1_1", "RIGHT_FINGER_1_2"}};
    for (unsigned i = 0; i < 4; ++i)
        std::strcpy(m.definition[i + 1].name, names[side][i]);
    std::strcpy(m.definition[5].name, side ? "RIGHT_FINGER_2" : "LEFT_FINGER_2");
    m.definition[1].parent = 0;
    m.definition[2].parent = 1;
    m.definition[3].parent = 2;
    m.definition[4].parent = 3;
    m.definition[5].parent = 1;
    m.definition[6].parent = 0;
    for (unsigned i = 0; i < 7; ++i)
        b[i] = {};
    b[2].position = {0, 0, 0};
    b[3].position = {0, 0, -4};
    b[4].position = {0, 0, -7};
    b[5].position = {0, side ? -2.f : 2.f, 0};
}
} // namespace
int main() {
    for (unsigned side = 0; side < 2; ++side) {
        H2Skeleton::Metadata m;
        Bone b[7], before[7];
        Make(m, b, side);
        std::memcpy(before, b, sizeof b);
        Check(H2TriggerFinger::Apply(b, m, side, 0, 100) && !std::memcmp(b, before, sizeof b),
              "neutral trigger preserves the entire native pose");
        Check(H2TriggerFinger::Apply(b, m, side, 1, 100),
              "verified owned-hand index chain permits a bounded trigger curl");
        Check(!std::memcmp(&b[0], &before[0], sizeof(Bone) * 2) &&
                  !std::memcmp(&b[5], &before[5], sizeof(Bone) * 2),
              "wrist, middle finger and unrelated bones remain byte-identical");
        Check(std::fabs(Length(b[2].position, b[3].position) - 4) < .001f &&
                  std::fabs(Length(b[3].position, b[4].position) - 3) < .001f,
              "joint rotations preserve both native segment lengths");
        Check(b[4].position.x > before[4].position.x, "both mirrored hands curl toward their native palm");
        Bone half[7];
        std::memcpy(half, before, sizeof half);
        Check(H2TriggerFinger::Apply(half, m, side, .5f, 100) && half[4].position.x > 0 &&
                  half[4].position.x < b[4].position.x,
              "analog trigger controls progressive travel");
        Bone transformed[7];
        std::memcpy(transformed, before, sizeof transformed);
        Quat q{0, .5f, 0, .8660254f};
        const Vec3 translation{17, 50, -9};
        for (auto& v : transformed) {
            v.position = Add(Rotate(q, v.position), translation);
            v.basis = {Rotate(q, v.basis.forward), Rotate(q, v.basis.up), Rotate(q, v.basis.right)};
        }
        Check(H2TriggerFinger::Apply(transformed, m, side, 1, 100) &&
                  Near(transformed[4].position, Add(Rotate(q, b[4].position), translation)),
              "curl follows an arbitrarily rotated and translated wrist");
        Make(m, b, side);
        std::memcpy(before, b, sizeof b);
        m.definition[3].parent = 1;
        Check(!H2TriggerFinger::Apply(b, m, side, 1, 100) && !std::memcmp(b, before, sizeof b),
              "unexpected skeleton parent rejects without mutation");
        Make(m, b, side);
        std::strcpy(m.definition[2].name, "WRONG");
        std::memcpy(before, b, sizeof b);
        Check(!H2TriggerFinger::Apply(b, m, side, 1, 100) && !std::memcmp(b, before, sizeof b),
              "unexpected finger names reject without mutation");
        Make(m, b, side);
        b[5].position = b[2].position;
        std::memcpy(before, b, sizeof b);
        Check(!H2TriggerFinger::Apply(b, m, side, 1, 100) && !std::memcmp(b, before, sizeof b),
              "degenerate palm rejects without mutation");
        Make(m, b, side);
        std::memcpy(before, b, sizeof b);
        Check(!H2TriggerFinger::Apply(b, m, side, std::numeric_limits<float>::quiet_NaN(), 100) &&
                  !std::memcmp(b, before, sizeof b),
              "invalid tracking trigger never mutates the rig");
    }
    std::printf("H2 trigger finger: %u checks passed.\n", checks);
}
