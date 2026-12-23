#include "game/interaction/h2_native_support_math.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <vector>
using namespace H2NativeSupportMath;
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
    const auto delta = Subtract(a, b);
    return Dot(delta, delta) < .000001f;
}
bool Near(const CameraPose& a, const CameraPose& b) {
    return Near(a.position, b.position) && Near(a.basis.forward, b.basis.forward) &&
           Near(a.basis.up, b.basis.up) && Near(a.basis.right, b.basis.right);
}
CameraPose Pose(Vec3 position, float yaw = 0, float roll = 0) {
    const auto rotation = Multiply(Quat{0, std::sin(yaw * .5f), 0, std::cos(yaw * .5f)},
                                   Quat{0, 0, std::sin(roll * .5f), std::cos(roll * .5f)});
    return {{Rotate(rotation, {0, 0, 1}), Rotate(rotation, {0, 1, 0}), Rotate(rotation, {1, 0, 0})},
            position};
}
CameraPose Compose(const CameraPose& parent, const CameraPose& child) {
    return NativeRigMath::ToWorld(parent, {child.basis, child.position});
}
H2Skeleton::Metadata Model() {
    H2Skeleton::Metadata m;
    m.count = 16;
    const char* names[] = {"GROUND",      "PELVIS",         "SPINE",           "SPINE_1",       "NECK",
                           "HEAD",        "LEFT_CLAVICLE",  "LEFT_UPPER_ARM",  "LEFT_FOREARM",  "LEFT_HAND",
                           "LEFT_FINGER", "RIGHT_CLAVICLE", "RIGHT_UPPER_ARM", "RIGHT_FOREARM", "RIGHT_HAND",
                           "RIGHT_FINGER"};
    const unsigned parent[] = {0, 0, 1, 2, 3, 4, 4, 6, 7, 8, 9, 4, 11, 12, 13, 14};
    for (unsigned i = 0; i < m.count; ++i) {
        std::strcpy(m.definition[i].name, names[i]);
        m.definition[i].parent = parent[i];
    }
    return m;
}
std::vector<unsigned char> Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return {(std::istreambuf_iterator<char>(in)), {}};
}
void Captured(const char* path) {
    const auto bytes = Load(path);
    unsigned count = 0;
    Check(bytes.size() >= 4, "private captured skeleton header");
    std::memcpy(&count, bytes.data(), 4);
    Check(count == 69 && bytes.size() == 4 + 4 * count * 48, "exact captured native 69-bone layout");
    H2Skeleton::Metadata m;
    m.count = count;
    std::array<Bone, H2Skeleton::MaximumBones> raw{}, corrected{};
    std::memcpy(m.definition.data(), bytes.data() + 4, count * 48);
    std::memcpy(raw.data(), bytes.data() + 4 + count * 48, count * 48);
    const auto neck = m.Find("NECK"), left = m.Find("LEFT_HAND"), right = m.Find("RIGHT_HAND");
    const unsigned clavicle[] = {m.Find("LEFT_CLAVICLE"), m.Find("RIGHT_CLAVICLE")};
    Check(neck < count && left < count && right < count && clavicle[0] < count && clavicle[1] < count,
          "real named arm hierarchy");
    // These known private captures precede the first-person shoulder fix.
    // FinishBones adds model +Z10 to CLAVICLE after its descendants have
    // already been composed. Remove exactly that audited late-only shift
    // before comparing evaluated local transforms with cumulative wrists.
    for (unsigned side = 0; side < 2; ++side) {
        const auto before = Subtract(raw[clavicle[side]].position, raw[neck].position);
        auto after = before;
        after.z -= 10;
        Check(NativeArmMath::Length(before) > 8 && NativeArmMath::Length(after) < 5,
              "private capture contains the known late-only first-person clavicle shift");
        raw[clavicle[side]].position.z -= 10;
    }
    corrected = raw;
    const CameraPose parent{raw[neck].basis, raw[neck].position};
    CameraPose local[2];
    for (unsigned side = 0; side < 2; ++side)
        local[side] =
            NativeRigMath::ToModel(parent, {raw[clavicle[side]].basis, raw[clavicle[side]].position});
    const auto expected = NativeRigMath::ToModel({raw[right].basis, raw[right].position},
                                                 {raw[left].basis, raw[left].position});
    CameraPose output;
    Recovery witness;
    Check(Recover(m, raw.data(), local, output, &witness) && Near(output, expected),
          "real 69-bone identity recovery preserves the original native hand relation");
    for (unsigned side = 0; side < 2; ++side) {
        auto replacement = local[side];
        replacement.position = Add(replacement.position, side ? Vec3{3, -2, -7} : Vec3{-4, 1, 5});
        const auto turn = Pose({}, side ? .27f : -.41f, side ? -.19f : .13f);
        replacement.basis = Compose(turn, {replacement.basis, {}}).basis;
        const auto nextClavicle = Compose(parent, replacement);
        const CameraPose oldClavicle{raw[clavicle[side]].basis, raw[clavicle[side]].position};
        // Definition records are not a contiguous parent array.
        for (unsigned i = clavicle[side]; i < count; ++i) {
            unsigned ancestor = i;
            while (ancestor > clavicle[side])
                ancestor = m.definition[ancestor].parent;
            if (ancestor != clavicle[side])
                continue;
            const auto armChain = NativeRigMath::ToModel(oldClavicle, {raw[i].basis, raw[i].position});
            const auto changed = Compose(nextClavicle, armChain);
            corrected[i] = {changed.basis, changed.position};
        }
    }
    const auto direct = NativeRigMath::ToModel({corrected[right].basis, corrected[right].position},
                                               {corrected[left].basis, corrected[left].position});
    Check(!Near(direct, expected),
          "different clavicle corrections visibly change the naive support relation on the real skeleton");
    const auto saved = corrected;
    Check(Recover(m, corrected.data(), local, output, &witness) && Near(output, expected),
          "real 69-bone corrected clavicles recover the captured native support");
    Check(!std::memcmp(corrected.data(), saved.data(), sizeof corrected),
          "real body/arm/finger array remains byte-identical after mathematical recovery");
}
} // namespace
int main(int argc, char** argv) {
    const auto m = Model();
    CameraPose local[2] = {Pose({-5, 1, -2}, .18f, .12f), Pose({5, 0, -3}, -.14f, -.21f)};
    const CameraPose arm[2] = {Pose({17, -14, 37}, -.08f, .17f), Pose({8, -17, 11}, .12f, -.06f)};
    CameraPose reference;
    bool haveReference = false;
    std::array<Bone, H2Skeleton::MaximumBones> current{};
    for (float yaw : {0.f, .7f, -2.1f})
        for (float roll : {0.f, .26f}) {
            const auto parent = Pose({20, 142, -8}, yaw, roll);
            current[4] = {parent.basis, parent.position};
            CameraPose rawWrist[2];
            for (unsigned side = 0; side < 2; ++side) {
                const unsigned clavicle = side ? 11 : 6, wrist = side ? 14 : 9;
                const auto rawClavicle = Compose(parent, local[side]);
                rawWrist[side] = Compose(rawClavicle, arm[side]);
                const auto fixedLocal =
                    Pose(side ? Vec3{3, 0, 0} : Vec3{-3, 0, 0}, side ? .42f : -.3f, side ? .11f : -.16f);
                const auto fixedClavicle = Compose(parent, fixedLocal),
                           fixedWrist = Compose(fixedClavicle, arm[side]);
                current[clavicle] = {fixedClavicle.basis, fixedClavicle.position};
                current[wrist] = {fixedWrist.basis, fixedWrist.position};
            }
            const auto expected = NativeRigMath::ToModel(rawWrist[1], rawWrist[0]);
            const auto naive = NativeRigMath::ToModel({current[14].basis, current[14].position},
                                                      {current[9].basis, current[9].position});
            Check(NativeArmMath::Length(Subtract(naive.position, expected.position)) > 5,
                  "individual corrected clavicles create a material naive foregrip offset");
            const auto saved = current;
            CameraPose support;
            Recovery witness;
            Check(Recover(m, current.data(), local, support, &witness) && Near(support, expected),
                  "raw clavicle locals reconstruct the original native left/right relation");
            Check(Near(witness.wrist[0], rawWrist[0]) && Near(witness.wrist[1], rawWrist[1]),
                  "both reconstructed wrists match the untouched original animation");
            Check(!std::memcmp(current.data(), saved.data(), sizeof current),
                  "recovery never modifies the corrected live body or arms");
            if (haveReference)
                Check(Near(support, reference),
                      "common parent rotation cancels from recovered hand-relative support");
            else {
                reference = support;
                haveReference = true;
            }
        }
    CameraPose sentinel = Pose({123, 456, 789});
    Recovery sentinelWitness;
    sentinelWitness.wrist[0] = sentinel;
    const auto rejected = [&](H2Skeleton::Metadata metadata, const Bone* bones, CameraPose(&raw)[2]) {
        auto output = sentinel;
        auto witness = sentinelWitness;
        Check(!Recover(metadata, bones, raw, output, &witness) &&
                  !std::memcmp(&output, &sentinel, sizeof output) &&
                  !std::memcmp(&witness, &sentinelWitness, sizeof witness),
              "invalid native anatomy or pose fails without modifying either output");
    };
    auto changed = m;
    rejected(changed, nullptr, local);
    changed.count = H2Skeleton::MaximumBones + 1;
    rejected(changed, current.data(), local);
    changed = m;
    changed.definition[11].parent = 3;
    rejected(changed, current.data(), local);
    changed = m;
    changed.definition[12].parent = 6;
    rejected(changed, current.data(), local);
    changed = m;
    changed.definition[13].parent = 13;
    rejected(changed, current.data(), local);
    changed = m;
    std::memset(changed.definition[14].name, 0, sizeof changed.definition[14].name);
    rejected(changed, current.data(), local);
    auto broken = local[0];
    local[0].basis.up = local[0].basis.forward;
    rejected(m, current.data(), local);
    local[0] = broken;
    const auto saved = current;
    current[6].basis.forward.x = std::numeric_limits<float>::quiet_NaN();
    rejected(m, current.data(), local);
    current = saved;
    current[14].position.z = std::numeric_limits<float>::infinity();
    rejected(m, current.data(), local);
    current = saved;
    current[8].basis.up = current[8].basis.forward;
    rejected(m, current.data(), local);
    current = saved;
    for (int i = 1; i < argc; ++i)
        Captured(argv[i]);
    std::printf("H2 native clavicle support recovery: %u checks PASS\n", checks);
}
