#include "game/interaction/native_grip.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace NativeCameraMath;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* text) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
} // namespace
int main() {
    for (const char* name : {"GunBeretta92", "GunHardballer", "SmgMP5SD6", "RifleAKSU", "RifleShotgun"})
        Check(NativeGrip::FirearmTemplateName(name, std::strlen(name) + 1),
              "audited H2 firearm template is eligible");
    for (const char* name : {"CloseCombatFiberWire", "ItemBinoculars", "Gun", "Gunsmith", "rifleAKSU"})
        Check(!NativeGrip::FirearmTemplateName(name, std::strlen(name) + 1),
              "tools, empty and malformed firearm names are excluded");
    char unterminated[64];
    std::memset(unterminated, 'A', sizeof unterminated);
    std::memcpy(unterminated, "Gun", 3);
    Check(!NativeGrip::FirearmTemplateName(unterminated, sizeof unterminated),
          "unterminated template is excluded");
    CameraPose anchor, candidate;
    bool valid = false;
    candidate.position = {30, 2, 1};
    Check(NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, false) && valid &&
              anchor.position.x == 30,
          "valid idle authored socket is captured");
    candidate.position = {33, 4, 1};
    Check(NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, true) && anchor.position.x == 33 &&
              anchor.position.y == 4,
          "held grip follows the current verified native socket after an equip or aim transition");
    Check(NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, false) &&
              anchor.position.x == 33 && anchor.position.y == 4,
          "release permits the next native authored socket");
    candidate.position.x = std::numeric_limits<float>::quiet_NaN();
    Check(!NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, false) && anchor.position.x == 33,
          "invalid authored data leaves the last verified anchor untouched");
    valid = false;
    candidate.position = {-30, 0, 0};
    Check(!NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, false) && !valid,
          "replaced weapon cannot invent a backward socket");
    candidate.position = {30, 2, 1};
    const auto authoredBasis = candidate.basis;
    Check(NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, false, 1.5f) && valid &&
              anchor.position.x == 45 && anchor.position.y == 3 && anchor.position.z == 1.5f &&
              !std::memcmp(&anchor.basis, &authoredBasis, sizeof(authoredBasis)),
          "validated original socket scales 1.5x with unchanged hand orientation");
    candidate.position = {33, 4, 1};
    Check(NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, true, 1.5f) &&
              anchor.position.x == 49.5f && anchor.position.y == 6,
          "held scaled socket follows the fresh native pose with the same factor");
    candidate.position = {90, 0, 0};
    Check(!NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, false, 1.5f) &&
              anchor.position.x == 49.5f,
          "invalid original socket cannot become valid through scaling");
    candidate.position = {30, 0, 0};
    Check(!NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, false,
                                             std::numeric_limits<float>::infinity()) &&
              anchor.position.x == 49.5f,
          "invalid factor leaves cached socket unchanged");
    candidate.position = {80, 0, 0};
    Check(NativeGrip::UpdateAuthoredSupport(anchor, valid, candidate, 100, false, 1.5f) &&
              anchor.position.x == 120,
          "scaled socket may exceed the original 80cm authoring bound");
    std::printf("H2 authored foregrip: %u checks passed.\n", checks);
}
