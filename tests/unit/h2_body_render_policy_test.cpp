#include "game/player/h2_body_render_policy.hpp"
#include "game/player/h2_head_skin_policy.hpp"
#include "game/player/native_head_skin_pair.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace {
unsigned checks = 0;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
} // namespace
int main() {
    using namespace H2BodyRenderPolicy;
    using namespace NativeHeadSkinMath;
    for (bool gl : {false, true}) {
        const auto plan = Select(gl);
        Check(plan.headFilter, "Original/DXVK and OpenGL default to the verified head-only body path");
        Check(plan.coatRebind == !gl, "only D3D uses the verified draw-local clothing rebind");
        Check(plan.FullBody(true, true),
              "verified camera and head filter permit original full-body geometry");
        Check(!plan.FullBody(false, true) && !plan.FullBody(true, false) && !plan.FullBody(false, false),
              "failed camera/head-filter installation cannot expose an unfiltered full player head");
        const auto off = Select(gl, false, false);
        Check(!off.headFilter && !off.coatRebind && !off.FullBody(true, true),
              "explicit compatibility opt-out preserves native primitive selection");
    }
    Check(Select(false, true, false).headFilter && !Select(true, true, false).headFilter,
          "D3D setting cannot silently override the OpenGL head-filter setting");
    Check(!Select(false, false, true).headFilter && Select(true, false, true).headFilter,
          "OpenGL setting cannot silently override the D3D head-filter setting");
    constexpr unsigned count = 12, head = 5, neck = 4, upper = 3;
    const char* names[] = {"ROOT",     "PELVIS",    "SPINE",    "SPINE_1",   "NECK",      "HEAD",
                           "LEFT_EYE", "RIGHT_EYE", "LEFT_ARM", "LEFT_HAND", "RIGHT_ARM", "RIGHT_HAND"};
    const unsigned parents[] = {0, 0, 1, 2, 3, 4, 5, 5, 4, 8, 4, 10};
    std::array<Definition, MaximumBones> definitions{};
    std::array<Matrix, MaximumBones> native{}, filtered{}, replayed{};
    for (unsigned i = 0; i < count; ++i) {
        definitions[i].parent = parents[i];
        std::strcpy(definitions[i].name, names[i]);
        auto& matrix = native[i];
        matrix.values[0] = .8f;
        matrix.values[2] = .6f;
        matrix.values[5] = 1;
        matrix.values[8] = -.6f;
        matrix.values[10] = .8f;
        matrix.values[3] = float(i * 2);
        matrix.values[7] = 100.f + float(i * 5);
        matrix.values[11] = float(i * 3);
    }
    bool mask[MaximumBones]{};
    unsigned hidden = 0;
    const Vec3 target{2, 120, 3};
    Check(H2HeadSkinPolicy::Mask(definitions.data(), count, head, neck, mask),
          "production H2 mask accepts the outfit's named head/neck hierarchy");
    Check(mask[head] && mask[6] && mask[7] && !mask[neck] && !mask[upper] && !mask[2],
          "the gameplay policy selects the head subtree and leaves the collar weights intact");
    Check(!mask[8] && !mask[9] && !mask[10] && !mask[11],
          "arms parented below NECK remain outside the head-only mask");
    Check(CopyWithoutHead(native.data(), count, mask, target, filtered.data(), hidden) && hidden == 3,
          "production filter collapses the three head and eye matrices");
    for (unsigned i = 0; i < count; ++i)
        if (!mask[i])
            Check(!std::memcmp(&native[i], &filtered[i], sizeof(Matrix)),
                  "native bent spine, pelvis and arms stay byte-identical after head filtering");
    Check(filtered[head].values[0] == 0 && filtered[head].values[3] == target.x &&
              filtered[head].values[7] == target.y && filtered[head].values[11] == target.z,
          "head geometry collapses to its same-pose anatomical neck target");
    NativeHeadSkinPair::Key key{37, 1, 2, 3, 4, count, upper, neck, target};
    key.upperSource = native[upper];
    NativeHeadSkinPair::Correction pair;
    Check(pair.Capture(key, filtered.data(), mask, false, 0) && !pair.torso,
          "stereo-pair cache records the head-only correction without old torso rotation");
    replayed = native;
    replayed[9].values[3] += 7;
    const auto current = replayed;
    Check(pair.Apply(key, replayed.data()), "matching stereo eye reuses its proven head-only correction");
    for (unsigned i = 0; i < count; ++i)
        if (!mask[i])
            Check(!std::memcmp(&current[i], &replayed[i], sizeof(Matrix)),
                  "stereo reuse preserves the current spine and hand poses");
    std::printf("Default full-body head-only policy: %u checks PASS\n", checks);
}
