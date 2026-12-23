// Exact private captured meshes are local inputs, never packaged or committed.
#include "game/player/h2_head_skin_policy.hpp"
#include "game/player/h2_coat_rebind_math.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
using namespace NativeHeadSkinMath;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
std::vector<unsigned char> Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return {(std::istreambuf_iterator<char>(in)), {}};
}
void Verify(const std::vector<unsigned char>& vertices, unsigned count, const Matrix* native,
            const Matrix* filtered, const bool* mask, unsigned bones, unsigned maximumAffected) {
    constexpr H2CoatRebind::Segment segments[] = {{60, 12}, {12, 84}, {48, 276}, {48, 504}, {96, 732}};
    Check(vertices.size() == count * H2CoatRebind::Stride, "captured full-body vertex count and stride");
    unsigned affected = 0, unchanged = 0, torso = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto* vertex = vertices.data() + i * H2CoatRebind::Stride;
        float position[3], weights[4];
        std::memcpy(position, vertex, 12);
        std::memcpy(weights, vertex + 12, 12);
        weights[3] = 1.f - weights[0] - weights[1] - weights[2];
        float before[3]{}, after[3]{};
        bool headWeighted = false;
        for (unsigned k = 0; k < 4; ++k) {
            Check(std::isfinite(weights[k]) && weights[k] >= -1e-5f && weights[k] <= 1.00001f,
                  "finite skin weight");
            if (weights[k] <= 0.f)
                continue;
            unsigned bone = 0;
            Check(H2CoatRebind::RegisterBone(segments, std::size(segments), vertex[24 + k], bones, bone),
                  "actual palette remap resolves every weighted bone");
            headWeighted |= mask[bone] && weights[k] > .0001f;
            for (unsigned axis = 0; axis < 3; ++axis) {
                const auto* a = native[bone].values + axis * 4;
                const auto* b = filtered[bone].values + axis * 4;
                float av = a[3], bv = b[3];
                for (unsigned n = 0; n < 3; ++n) {
                    av += a[n] * position[n];
                    bv += b[n] * position[n];
                }
                before[axis] += weights[k] * av;
                after[axis] += weights[k] * bv;
            }
        }
        if (headWeighted)
            ++affected;
        else {
            Check(!std::memcmp(before, after, sizeof before),
                  "unmasked torso/limb vertex retains exact native skinned position");
            ++unchanged;
        }
        if (position[1] > 90.f && position[1] < 140.f) {
            Check(!headWeighted && !std::memcmp(before, after, sizeof before),
                  "abdomen/chest interior cannot be deleted or folded by head filtering");
            ++torso;
        }
    }
    Check(affected <= maximumAffected && unchanged == count - affected && torso > 30,
          "only head-derived weights can affect the full outfit, with the torso interior intact");
    std::printf(
        "Captured body%u: %u head-influenced, %u exactly unchanged, %u torso-interior vertices intact.\n",
        count, affected, unchanged, torso);
}
} // namespace
int main(int argc, char** argv) {
    Check(argc == 4, "789-body, 698-body and private native palette arguments");
    const auto coat = Load(argv[1]), other = Load(argv[2]), snapshot = Load(argv[3]);
    constexpr unsigned count = 69;
    Check(snapshot.size() == 4 + 4 * count * 48, "exact 69-bone captured palette layout");
    std::array<Definition, MaximumBones> definitions{};
    std::array<CameraPose, MaximumBones> poses{};
    std::array<Matrix, MaximumBones> native{}, filtered{};
    std::memcpy(definitions.data(), snapshot.data() + 4, count * 48);
    std::memcpy(poses.data(), snapshot.data() + 4 + count * 48, count * 48);
    std::memcpy(native.data(), snapshot.data() + 4 + 3 * count * 48, count * 48);
    bool mask[MaximumBones]{};
    Vec3 target;
    unsigned hidden = 0;
    Check(H2HeadSkinPolicy::Mask(definitions.data(), count, 5, 4, mask) &&
              NeckTarget(definitions.data(), count, 5, 4, poses[5], poses[4], target) &&
              CopyWithoutHead(native.data(), count, mask, target, filtered.data(), hidden),
          "production H2 head mask and palette filter accept real skeleton/pose");
    for (unsigned i = 0; i < count; ++i)
        if (!mask[i])
            Check(!std::memcmp(&native[i], &filtered[i], sizeof(Matrix)),
                  "every non-head skin matrix stays byte-identical");
    Verify(coat, 789, native.data(), filtered.data(), mask, count, 57);
    Verify(other, 698, native.data(), filtered.data(), mask, count, 0);
    std::printf("H2 full-body head-filter invariant: %u checks PASS\n", checks);
}
