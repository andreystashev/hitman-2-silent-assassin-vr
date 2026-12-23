#include "game/interaction/h2_melee_grip_fingers.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace NativeCameraMath;
using NativeRigMath::Bone;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
bool Near(Vec3 a, Vec3 b) {
    const auto d = Subtract(a, b);
    return Dot(d, d) < 1e-5f;
}
float Length(Vec3 v) {
    return std::sqrt(Dot(v, v));
}
void Make(H2Skeleton::Metadata& m, std::array<Bone, 64>& bones) {
    m = {};
    m.count = 33;
    m.base = 1;
    m.resources = 2;
    m.primitive = 3;
    m.definitions = 4;
    for (unsigned side = 0; side < 2; ++side) {
        const auto wrist = 1 + side * 16;
        std::snprintf(m.definition[wrist].name, 20, "%s_HAND", side ? "RIGHT" : "LEFT");
        bones[wrist].position = {side ? 20.f : -20.f, 140, 35};
        for (unsigned f = 0; f < 5; ++f)
            for (unsigned j = 0; j < 3; ++j) {
                const auto id = wrist + 1 + 3 * f + j;
                std::snprintf(m.definition[id].name, 20, "%s_FINGER_%u%s", side ? "RIGHT" : "LEFT", f,
                              j == 0   ? ""
                              : j == 1 ? "_1"
                                       : "_2");
                m.definition[id].parent = j ? id - 1 : wrist;
                bones[id].position =
                    Add(bones[wrist].position, {4.f + 3.f * j, (static_cast<float>(f) - 2) * 1.5f, 0});
            }
    }
}
void CheckGrasp(const Bone* source, const Bone* closed, const H2Skeleton::Metadata& m, unsigned side) {
    H2WeaponGripFingers::Chains chain;
    Check(H2WeaponGripFingers::Find(m, side, chain), "complete original finger hierarchy");
    Check(!std::memcmp(source + chain.wrist, closed + chain.wrist, sizeof(Bone)),
          "wrist and native item attachment remain byte-identical");
    for (unsigned f = 0; f < 5; ++f) {
        const auto* ids = chain.index[f];
        Check(Near(source[ids[0]].position, closed[ids[0]].position),
              "native finger base stays at its original knuckle");
        Check(!Near(source[ids[2]].position, closed[ids[2]].position),
              "thumb and fingers move from open palm to grasp");
        for (unsigned j = 0; j < 2; ++j)
            Check(std::fabs(Length(Subtract(source[ids[j + 1]].position, source[ids[j]].position)) -
                            Length(Subtract(closed[ids[j + 1]].position, closed[ids[j]].position))) < .001f,
                  "grasp preserves this outfit's segment lengths");
        if (f) {
            const auto a = Subtract(closed[ids[1]].position, closed[ids[0]].position),
                       b = Subtract(closed[ids[2]].position, closed[ids[1]].position);
            Check(Dot(a, b) / (Length(a) * Length(b)) < .85f,
                  "all four digits including the index close around the handle");
        }
    }
    for (unsigned i = 0; i < m.count; ++i) {
        bool finger = false;
        for (unsigned f = 0; f < 5; ++f)
            for (unsigned j = 0; j < 3; ++j)
                finger |= i == chain.index[f][j];
        if (!finger)
            Check(!std::memcmp(source + i, closed + i, sizeof(Bone)),
                  "other hand, torso and all non-finger bones are untouched");
    }
}
} // namespace
int main(int argc, char** argv) {
    H2Skeleton::Metadata m;
    std::array<Bone, 64> open{};
    Make(m, open);
    for (unsigned side = 0; side < 2; ++side) {
        H2MeleeGripFingers::Cache cache;
        auto closed = open;
        Check(H2MeleeGripFingers::Apply(cache, 1, 10, side, true, false, open.data(), closed.data(), m, 100),
              "held melee closes initially open native hand in either renderer");
        CheckGrasp(open.data(), closed.data(), m, side);
        const auto grasp = closed;
        H2WeaponGripFingers::Chains chain;
        H2WeaponGripFingers::Find(m, side, chain);
        H2WeaponGripFingers::Cache donor;
        Check(H2WeaponGripFingers::ObserveSide(donor, 1, grasp.data(), m, 100, side, true),
              "completed grasp qualifies as a fully closed native donor");
        Check(
            H2MeleeGripFingers::Apply(cache, 1, 10, side, true, false, grasp.data(), closed.data(), m, 100) &&
                cache.pose.valid,
            "same-item native closed donor is captured before solving");
        closed = open;
        Check(
            H2MeleeGripFingers::Apply(cache, 1, 10, side, true, false, open.data(), closed.data(), m, 100) &&
                cache.pose.valid,
            "later open idle frame cannot overwrite the verified same-item grasp");
        for (unsigned f = 0; f < 5; ++f)
            for (unsigned j = 0; j < 3; ++j)
                Check(Near(closed[chain.index[f][j]].position, grasp[chain.index[f][j]].position),
                      "cached native donor follows its original local finger pose");
        closed = open;
        Check(!H2MeleeGripFingers::Apply(cache, 1, 10, side, false, false, open.data(), closed.data(), m,
                                         100) &&
                  !std::memcmp(closed.data(), open.data(), sizeof open) && !cache.pose.valid,
              "empty hand is unchanged and releases the held-item cache");
        Check(
            !H2MeleeGripFingers::Apply(cache, 1, 10, side, true, true, open.data(), closed.data(), m, 100) &&
                !std::memcmp(closed.data(), open.data(), sizeof open),
            "native melee/reload action retains all of its authored fingers");
        Check(
            H2MeleeGripFingers::Apply(cache, 1, 10, side, true, false, grasp.data(), closed.data(), m, 100) &&
                cache.pose.valid,
            "restore native donor for ownership rejection");
        closed = open;
        Check(
            H2MeleeGripFingers::Apply(cache, 1, 11, side, true, false, open.data(), closed.data(), m, 100) &&
                !cache.pose.valid,
            "different weapon cannot inherit the previous item's native donor");
        auto invalid = m;
        invalid.definition[chain.index[2][1]].parent = chain.wrist;
        closed = open;
        Check(!H2MeleeGripFingers::Apply(cache, 1, 11, side, true, false, open.data(), closed.data(), invalid,
                                         100) &&
                  !std::memcmp(closed.data(), open.data(), sizeof open),
              "invalid outfit hierarchy refuses without partial skin writes");
        auto moved = open;
        const Quat rotation{.1825742f, .3651484f, .1825742f, .8944272f};
        for (auto& bone : moved) {
            bone.position = Add(Rotate(rotation, bone.position), {500, 30, -800});
            bone.basis = {Rotate(rotation, bone.basis.forward), Rotate(rotation, bone.basis.up),
                          Rotate(rotation, bone.basis.right)};
        }
        const auto source = moved;
        cache = {};
        Check(H2MeleeGripFingers::Apply(cache, 1, 10, side, true, false, source.data(), moved.data(), m, 100),
              "grasp follows arbitrary controller rotation and mission translation");
        CheckGrasp(source.data(), moved.data(), m, side);
    }
    if (argc == 2) {
        std::FILE* file = std::fopen(argv[1], "rb");
        if (!file)
            return 2;
        H2Skeleton::Metadata real;
        real.count = 69;
        real.base = 1;
        real.resources = 2;
        real.primitive = 3;
        real.definitions = 4;
        std::array<Bone, 96> native{};
        const auto definitions =
            std::fread(real.definition.data(), sizeof(real.definition[0]), real.count, file);
        const auto boneCount = std::fread(native.data(), sizeof(Bone), real.count, file);
        std::fclose(file);
        Check(definitions == real.count && boneCount == real.count,
              "private captured H2 outfit contains complete original arrays");
        for (unsigned side = 0; side < 2; ++side) {
            auto idle = native;
            H2WeaponGripFingers::Chains chain;
            Check(H2WeaponGripFingers::Find(real, side, chain),
                  "real native hand and all finger chains found");
            for (unsigned f = 0; f < 5; ++f)
                for (unsigned j = 1; j < 3; ++j) {
                    const auto id = chain.index[f][j], parent = chain.index[f][j - 1];
                    const float length = Length(Subtract(native[id].position, native[parent].position));
                    idle[id].position =
                        Add(idle[parent].position, Scale(native[chain.wrist].basis.right, length));
                }
            auto closed = idle;
            H2MeleeGripFingers::Cache cache;
            Check(H2MeleeGripFingers::Apply(cache, 1, 10, side, true, false, idle.data(), closed.data(), real,
                                            100),
                  "real H2 outfit's open palm gets a bounded native-axis grasp");
            CheckGrasp(idle.data(), closed.data(), real, side);
        }
    }
    std::printf("H2 held melee finger grasp: %u checks PASS\n", checks);
}
