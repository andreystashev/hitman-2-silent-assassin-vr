#include "game/player/h2_body_pose_diagnostics.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace H2BodyPoseDiagnostics;
void Check(bool okay, const char* why) {
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
bool Same(float a, float b) {
    return std::fabs(std::remainder(a - b, 6.28318530718f)) < .0001f;
}
int main() {
    Input in;
    in.root.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    in.standingEyes = {0, 168, -9};
    in.standingHead = {0, 157, -1};
    in.eyes = in.standingEyes;
    for (unsigned i = 0; i < 3; ++i) {
        in.standing[i].basis = in.root.basis;
        in.standing[i].position = {0, 116.f + i * 20, -1};
        in.posed[i] = in.standing[i];
    }
    in.clavicle[0] = {3, 136, -1};
    in.clavicle[1] = {-3, 136, -1};
    in.shoulder[0] = {18, 140, 0};
    in.shoulder[1] = {-18, 140, 0};
    Measurement m;
    Check(Calculate(in, m) && m.valid, "coherent pose accepted");
    Check(Same(m.rootYaw, m.spineYaw) && Same(m.rootYaw, m.neckYaw) && Same(m.rootYaw, m.headYaw),
          "standing anatomy matches root");
    in.posed[0].basis = {{1, 0, 0}, {0, 1, 0}, {0, 0, -1}};
    Check(Calculate(in, m) && Same(m.spineYaw, m.rootYaw + 1.57079632679f),
          "independent torso twist is visible even with unchanged root");
    Check(Same(m.neckYaw, m.rootYaw) && Same(m.headYaw, m.rootYaw),
          "one bone measurement cannot rotate the others");
    in.root.basis = {{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    Check(Calculate(in, m) && Same(m.spineYaw, m.rootYaw + 1.57079632679f),
          "root rotation preserves independent torso error");
    Check(std::fabs(m.neckToClavicle[0] - 3.f) < .0001f && m.eyeToShoulder[0] > 30.f,
          "anatomical joint and eye distances measured in input units");
    const auto previous = m;
    in.posed[2].basis.forward.x = std::numeric_limits<float>::quiet_NaN();
    Check(!Calculate(in, m) && m.headYaw == previous.headYaw,
          "invalid source does not overwrite last measurement");
    std::puts("H2 body pose diagnostics: 7 checks passed.");
}
