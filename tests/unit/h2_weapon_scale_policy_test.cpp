#include "game/interaction/h2_weapon_scale_policy.hpp"
#include "game/interaction/h2_weapon_scale_math.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <initializer_list>
using namespace H2WeaponScalePolicy;
unsigned checks = 0;
void Check(bool v, const char* what) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}
int main() {
    for (const char* name : {"GunHardballer", "GunHardballerSilenced", "GunBeretta92Silenced", "GunPython"})
        Check(Classify(name, std::strlen(name) + 1) == Kind::Pistol &&
                  Factor(Classify(name, std::strlen(name) + 1), 1.1f) == 1.1f,
              "pistol family receives110percent including paired item templates");
    for (const char* name : {"CloseCombatKnife", "CloseCombatKatana", "CloseCombatGolfClub"})
        Check(Classify(name, std::strlen(name) + 1) == Kind::Melee &&
                  Factor(Classify(name, std::strlen(name) + 1), 1.1f) == 1.f,
              "cold weapon family retains native size even when pistols are enlarged");
    for (const char* name : {"SmgMP5SD6", "SmgAKSU", "RifleM4", "RifleSVD", "ShotgunSP12", "Binocular", "Gun",
                             "Gunlower", "CloseCombat", "OtherGunHardballer"})
        Check(Factor(Classify(name, std::strlen(name) + 1), 1.3f) == 1.f,
              "other or malformed templates retain original size");
    char unterminated[64];
    std::memset(unterminated, 'A', sizeof unterminated);
    std::memcpy(unterminated, "Gun", 3);
    Check(Classify(unterminated, sizeof unterminated) == Kind::Original &&
              Classify(nullptr, 0) == Kind::Original,
          "unreadable template fails closed");
    Check(Factor(Kind::Pistol, std::numeric_limits<float>::quiet_NaN()) == 1.f &&
              Factor(Kind::Melee, 4.f) == 1.f,
          "invalid setting cannot propagate to geometry");
    Check(ModelFactor("GunDesertEagle", sizeof("GunDesertEagle"), 1.24f) == 1.f &&
              ModelFactor("GunSawnOffShotgun", sizeof("GunSawnOffShotgun"), 1.24f) == 1.f,
          "large sidearms keep authored size");
    Check(ModelFactor("GunHardballer", sizeof("GunHardballer"), 1.24f) == 1.12f &&
              ModelFactor("GunPSM", sizeof("GunPSM"), 1.24f) == 1.20f,
          "pistol caps match the size of the actual models");
    Check(ModelFactor("GunDesertEagle", sizeof("GunDesertEagle"), .95f) == .95f,
          "an explicit reduction stays available");
    using namespace NativeCameraMath;
    Vec3 enlarged, original;
    const Vec3 grip{3, 5, 7}, muzzle{3, 5, 27};
    Check(H2WeaponScaleMath::ScalePoint(grip, muzzle, Factor(Kind::Pistol, 1.1f), enlarged) &&
              std::fabs(enlarged.z - 29.f) < 1e-5f &&
              H2WeaponScaleMath::ScalePoint(grip, muzzle, Factor(Kind::Original, 1.1f), original) &&
              original.z == 27,
          "pistol muzzle enlarges around grip while long gun socket remains original");
    std::printf("H2 weapon family scaling: %u checks passed.\n", checks);
}
