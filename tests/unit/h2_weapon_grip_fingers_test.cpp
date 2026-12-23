#include "game/interaction/h2_weapon_grip_fingers.hpp"
#include "game/interaction/h2_trigger_finger.hpp"
#include "game/player/h2_hand_layout.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace H2WeaponGripFingers;
namespace {
unsigned checks = 0;
void Check(bool v, const char* why) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
bool Near(Vec3 a, Vec3 b) {
    const auto d = Subtract(a, b);
    return Dot(d, d) < 1e-6f;
}
float Len(Vec3 a, Vec3 b) {
    const auto d = Subtract(a, b);
    return std::sqrt(Dot(d, d));
}
void Make(H2Skeleton::Metadata& m, std::array<Bone, 64>& bones, bool curled) {
    m = {};
    m.count = 33;
    m.base = 0x100;
    m.resources = 0x200;
    m.primitive = 0x300;
    m.definitions = 0x400;
    for (unsigned side = 0; side < 2; ++side) {
        const unsigned wrist = 1 + side * 16;
        std::snprintf(m.definition[wrist].name, 20, "%s_HAND", side ? "RIGHT" : "LEFT");
        m.definition[wrist].parent = 0;
        bones[wrist].position = {side ? 30.f : -30.f, 120, 0};
        for (unsigned f = 0; f < 5; ++f)
            for (unsigned j = 0; j < 3; ++j) {
                const auto id = wrist + 1 + f * 3 + j;
                std::snprintf(m.definition[id].name, 20, "%s_FINGER_%u%s", side ? "RIGHT" : "LEFT", f,
                              j == 0   ? ""
                              : j == 1 ? "_1"
                                       : "_2");
                m.definition[id].parent = j ? id - 1 : wrist;
                const Vec3 root = Add(bones[wrist].position, {0, (static_cast<float>(f) - 2) * 2, 0});
                const Vec3 p1 = Add(root, {0, 0, -4});
                bones[id].position =
                    j == 0   ? root
                    : j == 1 ? p1
                             : (side && curled && f >= 2 ? Add(p1, {3, 0, 0}) : Add(p1, {0, 0, -3}));
            }
    }
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 2 || argc == 3) {
        std::FILE* f = std::fopen(argv[1], "rb");
        if (!f)
            return 2;
        H2Skeleton::Metadata m;
        m.count = 69;
        m.base = 1;
        m.resources = 2;
        m.primitive = 3;
        m.definitions = 4;
        std::array<Bone, 96> bones{};
        const auto a = std::fread(m.definition.data(), sizeof(m.definition[0]), m.count, f);
        const auto b = std::fread(bones.data(), sizeof(Bone), m.count, f);
        std::fclose(f);
        Cache c;
        const auto native = bones;
        Check(a == m.count && b == m.count, "real H2 rig contains complete bone arrays");
        if (argc == 2) {
            Check(Observe(c, 1, bones.data(), m, 100), "real H2 rig accepts a closed authored right hand");
            Check(Apply(c, 1, bones.data(), m, 100), "real H2 left hand accepts mirrored native grip");
            Check(H2TriggerFinger::Apply(bones.data(), m, 0, 1, 100),
                  "real H2 mirrored grip retains procedural trigger movement");
        }
        bones = native;
        Cache empty;
        bool fallback = false;
        Check(Apply(empty, 1, bones.data(), m, 100, &fallback) && fallback,
              "real H2 rig accepts the first-use bounded fallback grip");
        Check(H2TriggerFinger::Apply(bones.data(), m, 0, 1, 100),
              "fallback also preserves the left trigger helper on the captured H2 rig");
        std::printf("H2 captured rig grip: %u checks passed.\n", checks);
        return 0;
    }
    H2Skeleton::Metadata m;
    std::array<Bone, 64> b{}, original{};
    Make(m, b, true);
    original = b;
    Cache cache;
    Check(Observe(cache, 1, b.data(), m, 100), "verified curled right native hand records grip");
    Check(Apply(cache, 1, b.data(), m, 100), "verified authored grip applies to left native bones");
    Check(!std::memcmp(&b[1], &original[1], sizeof(Bone)) &&
              !std::memcmp(&b[17], &original[17], 16 * sizeof(Bone)),
          "wrists and donor right hand remain unchanged");
    Chains l, r;
    Check(Find(m, 0, l) && Find(m, 1, r), "all five exact chains and parent links validated");
    for (unsigned f = 0; f < 5; ++f)
        for (unsigned j = 0; j < 2; ++j) {
            const auto leftDelta = Subtract(b[l.index[f][j + 1]].position, b[l.index[f][j]].position);
            Vec3 leftLocal = NativeRigMath::Inverse(b[l.wrist].basis, leftDelta),
                 rightLocal = cache.finger[f].segment[j];
            leftLocal = Scale(leftLocal, 1.f / std::sqrt(Dot(leftLocal, leftLocal)));
            rightLocal.y = -rightLocal.y;
            Check(Near(leftLocal, rightLocal), "each native joint follows the mirrored donor direction");
            Check(std::fabs(Len(b[l.index[f][j + 1]].position, b[l.index[f][j]].position) -
                            Len(original[l.index[f][j + 1]].position, original[l.index[f][j]].position)) <
                      .001f,
                  "each segment preserves the target model's length");
        }
    for (unsigned f = 0; f < 5; ++f)
        Check(Near(b[l.index[f][0]].position, original[l.index[f][0]].position),
              "finger base stays at native knuckle");
    auto transformed = original;
    const Quat leftTurn{0, .5f, 0, .8660254f}, rightTurn{.38268343f, 0, 0, .92387953f};
    const Vec3 leftMove{8, 15, -9}, rightMove{-2, 9, 17};
    for (unsigned side = 0; side < 2; ++side) {
        const auto q = side ? rightTurn : leftTurn;
        const auto t = side ? rightMove : leftMove;
        for (unsigned i = 1 + side * 16; i < 17 + side * 16; ++i) {
            auto& bone = transformed[i];
            bone.position = Add(Rotate(q, bone.position), t);
            bone.basis = {Rotate(q, bone.basis.forward), Rotate(q, bone.basis.up),
                          Rotate(q, bone.basis.right)};
        }
    }
    Cache moved;
    Check(Observe(moved, 1, transformed.data(), m, 100) && Apply(moved, 1, transformed.data(), m, 100),
          "independently rotated native wrists retain a usable grip");
    for (unsigned f = 0; f < 5; ++f)
        for (unsigned j = 0; j < 3; ++j) {
            const auto i = l.index[f][j];
            Check(Near(transformed[i].position, Add(Rotate(leftTurn, b[i].position), leftMove)),
                  "grip follows its own wrist under arbitrary controller rotation");
        }
    Check(H2TriggerFinger::Apply(b.data(), m, 0, 1, 100),
          "left trigger can animate index after mirrored grip");
    // Use native-sized finger origins to exercise the model-aware branch, not
    // the chooser fallback above which starts digits at the fake fixture wrist.
    auto ring = original;
    for (unsigned side = 0; side < 2; ++side) {
        NativeHandGeometry::Shape shape;
        Check(NativeHandGeometry::Fallback(side, 0, 0, shape),
              "fixture anatomy has native-sized knuckle spacing");
        const auto& chain = side ? r : l;
        const auto wrist = ring[chain.wrist].position;
        for (unsigned f = 0; f < 5; ++f)
            for (unsigned j = 0; j < 3; ++j)
                ring[chain.index[f][j]].position = Add(wrist, Scale(shape.finger[f].joint[j], 100.f));
        H2FirearmGrip::Model thin, thick;
        Check(H2FirearmGrip::ReadModel({}, {0, 7, 27}, 100, nullptr, nullptr, thin,
                                       H2FirearmGrip::ModelFit("GunPSM")) &&
                  H2FirearmGrip::ReadModel({}, {0, 7, 37}, 100, nullptr, nullptr, thick,
                                           H2FirearmGrip::ModelFit("GunDesertEagle")),
              "compact and wider weapons have independently shaped grips and trigger contacts");
        auto narrow = ring, wide = ring, pull = ring;
        Check(ApplyFirearm(thin, 1.f, narrow.data(), m, 100, side, 0) &&
                  ApplyFirearm(thick, 1.f, wide.data(), m, 100, side, 0) &&
                  ApplyFirearm(thick, 1.f, pull.data(), m, 100, side, 1),
              "both hands support model and trigger fits");
        Check(!Near(narrow[chain.index[3][2]].position, wide[chain.index[3][2]].position),
              "narrow and thick grips curl ring finger differently");
        Check(!Near(wide[chain.index[1][2]].position, pull[chain.index[1][2]].position) &&
                  Near(wide[chain.index[3][2]].position, pull[chain.index[3][2]].position),
              "finger moves toward the trigger without changing the grip around the handle");
        Check(!std::memcmp(&ring[chain.wrist], &pull[chain.wrist], sizeof(Bone)) &&
                  Near(pull[chain.index[1][0]].position, ring[chain.index[1][0]].position),
              "trigger targeting preserves wrist and knuckle");
    }
    auto guarded = original;
    bool fallback = false;
    Check(Apply(cache, 2, guarded.data(), m, 100, &fallback) && fallback,
          "another player gets the bounded fallback instead of somebody else's cached grip");
    auto changed = m;
    changed.definitions++;
    guarded = original;
    Check(Apply(cache, 1, guarded.data(), changed, 100, &fallback) && fallback,
          "changed skeleton does not reuse an old cached native grip");
    for (unsigned f = 0; f < 5; ++f) {
        Check(!Near(guarded[l.index[f][2]].position, original[l.index[f][2]].position),
              "first-use fallback moves every finger and thumb into a grasp");
        for (unsigned j = 0; j < 2; ++j)
            Check(std::fabs(Len(guarded[l.index[f][j + 1]].position, guarded[l.index[f][j]].position) -
                            Len(original[l.index[f][j + 1]].position, original[l.index[f][j]].position)) <
                      .001f,
                  "fallback preserves the model's segment lengths");
        Check(Near(guarded[l.index[f][0]].position, original[l.index[f][0]].position),
              "fallback preserves the native knuckle");
    }
    Check(H2TriggerFinger::Apply(guarded.data(), changed, 0, 1, 100),
          "first-use fallback still permits native trigger index animation");
    guarded = original;
    changed = m;
    changed.definition[l.index[2][1]].parent = l.wrist;
    Check(!Apply(cache, 1, guarded.data(), changed, 100) &&
              !std::memcmp(guarded.data(), original.data(), sizeof(Bone) * m.count),
          "bad left hierarchy refuses without partial writes");
    std::array<Bone, 64> open{};
    Make(m, open, false);
    Cache empty;
    Check(!Observe(empty, 1, open.data(), m, 100) && !empty.valid,
          "open idle hand cannot become a pistol donor");
    auto freeOpen = open, freeClosed = open, freeIndex = open;
    Check(ApplyFreeHand(freeOpen.data(), m, 100, 0, 0, 0) &&
              ApplyFreeHand(freeClosed.data(), m, 100, 0, 1, 0) &&
              ApplyFreeHand(freeIndex.data(), m, 100, 0, 0, 1),
          "left free hand accepts open, grip and trigger directions on its native joints");
    Check(!Near(freeOpen[l.index[3][2]].position, freeClosed[l.index[3][2]].position) &&
              Near(freeOpen[l.index[1][2]].position, freeClosed[l.index[1][2]].position) &&
              !Near(freeOpen[l.index[1][2]].position, freeIndex[l.index[1][2]].position) &&
              Near(freeOpen[l.index[3][2]].position, freeIndex[l.index[3][2]].position),
          "grip curls the fingers and trigger curls only the free index");
    Check(!std::memcmp(&freeClosed[l.wrist], &open[l.wrist], sizeof(Bone)) &&
              !std::memcmp(&freeClosed[r.wrist], &open[r.wrist], sizeof(Bone) * 16),
          "free hand animation preserves both wrists and the other hand");
    open[17 + 1 + 3 * 2 + 1].position = open[17 + 1 + 3 * 2].position;
    Check(!Observe(empty, 1, open.data(), m, 100), "degenerate source joint is rejected");
    Check(H2HandLayout::SharedItem({9, true}, {9, true}) &&
              !H2HandLayout::SharedItem({9, true}, {10, true}) &&
              !H2HandLayout::SharedItem({9, false}, {9, true}),
          "paired pistol is shared only by two active hands with the same nonzero reference");
    std::printf("H2 weapon grip fingers: %u checks passed.\n", checks);
}
