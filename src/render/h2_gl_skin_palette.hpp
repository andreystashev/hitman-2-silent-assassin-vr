#pragma once
#include "game/player/native_head_skin_math.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

// RenderOpenGL+8D95 copies DWORD spans from a full, bind-corrected skin
// palette to a draw-local stack table. The table can cut through 3x4 matrices;
// all spans and copied bytes must be verified before changing any entry.
namespace H2GLSkinPalette {
using NativeHeadSkinMath::Matrix;
struct Segment {
    std::uint32_t words, offsetWords;
};
inline bool Apply(bool playerOwned, bool worldColor, const Matrix* native, const Matrix* filtered,
                  unsigned bones, const Segment* segments, unsigned segmentCount, std::uint32_t* local,
                  std::size_t localCapacityWords) {
    if (!playerOwned || !worldColor || !native || !filtered || !local || !segments || !bones ||
        bones > NativeHeadSkinMath::MaximumBones || !segmentCount || segmentCount > 256)
        return false;
    const auto totalWords = std::size_t(bones) * 12u;
    const auto* source = reinterpret_cast<const std::uint32_t*>(native);
    const auto* replacement = reinterpret_cast<const std::uint32_t*>(filtered);
    std::size_t cursor = 0;
    for (unsigned i = 0; i < segmentCount; ++i) {
        const auto offset = std::size_t(segments[i].offsetWords), words = std::size_t(segments[i].words);
        if (!words || offset > totalWords || words > totalWords - offset || cursor > localCapacityWords ||
            words > localCapacityWords - cursor ||
            std::memcmp(local + cursor, source + offset, words * sizeof(std::uint32_t)))
            return false;
        cursor += words;
    }
    cursor = 0;
    for (unsigned i = 0; i < segmentCount; ++i) {
        const auto& segment = segments[i];
        std::memcpy(local + cursor, replacement + segment.offsetWords,
                    std::size_t(segment.words) * sizeof(std::uint32_t));
        cursor += segment.words;
    }
    return true;
}
} // namespace H2GLSkinPalette
