#pragma once
#include "native_head_skin_math.hpp"

namespace H2HeadSkinPolicy {
using namespace NativeHeadSkinMath;
inline bool Mask(const Definition* definitions, unsigned count, unsigned head, unsigned neck,
                 bool (&mask)[MaximumBones], bool hideNeck = false) {
    if (!NearHeadMask(definitions, count, head, neck, mask))
        return false;
    // The neck also skins collar, lapel and tie vertices on several outfits.
    mask[neck] = hideNeck;
    return true;
}
} // namespace H2HeadSkinPolicy
