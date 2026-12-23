#include "game/player/h2_head_skin_policy.hpp"
#include "game/player/h2_body_render_policy.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
namespace {
unsigned checks = 0;
void Check(bool v, const char* t) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", t);
        std::exit(1);
    }
}
} // namespace
int main() {
    for (const bool openGl : {false, true}) {
        const auto body = H2BodyRenderPolicy::Select(openGl);
        Check(body.FullBody(true, true), "the verified head filter preserves the native torso");
    }
    using namespace NativeHeadSkinMath;
    Definition definitions[7]{};
    for (unsigned i = 1; i < 7; ++i)
        definitions[i].parent = i - 1;
    std::strcpy(definitions[1].name, "SPINE_1");
    std::strcpy(definitions[2].name, "NECK");
    std::strcpy(definitions[3].name, "HEAD");
    definitions[5].parent = 2;
    definitions[6].parent = 0;
    bool mask[MaximumBones]{};
    Check(H2HeadSkinPolicy::Mask(definitions, 7, 3, 2, mask) && !mask[2] && mask[3] && mask[4] && !mask[1] &&
              !mask[5],
          "the gameplay mask keeps neck weights for the collar and tie");
    std::array<Matrix, 7> original{}, filtered{};
    for (unsigned i = 0; i < 7; ++i)
        for (unsigned n = 0; n < 12; ++n)
            original[i].values[n] = float(i * 12 + n) * .01f;
    unsigned hidden = 0;
    Check(CopyWithoutHead(original.data(), 7, mask, {0, 150, 10}, filtered.data(), hidden) && hidden == 2 &&
              filtered[3].values[0] == 0.f && filtered[3].values[7] == 150.f,
          "the head collapses while the jacket collar and upper chest stay skinned");
    for (unsigned i = 0; i < 7; ++i)
        if (!mask[i])
            Check(!std::memcmp(&original[i], &filtered[i], sizeof(Matrix)),
                  "every unmasked body and limb matrix is preserved byte for byte");
    Check(H2HeadSkinPolicy::Mask(definitions, 7, 3, 2, mask, true) && mask[2] && !mask[5],
          "the scripted close-camera view can still hide the neck without collapsing shoulders");
    definitions[3].parent = 1;
    Check(!H2HeadSkinPolicy::Mask(definitions, 7, 3, 2, mask), "a foreign head hierarchy is rejected");
    std::printf("H2 body-preserving head mask: %u checks passed.\n", checks);
}
