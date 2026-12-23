#pragma once
#include "h2_coat_rebind_math.hpp"
#include "native_head_skin_math.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace H2TorsoDiagnostics {
struct Witness {
    std::uint32_t tick = 0;
    bool valid = false, profileMatched = false;
    unsigned vertices = 0;
    unsigned indices[5]{100, 102, 104, 199, 202};
    float displacementUnits[5]{}, native[5][3]{}, filtered[5][3]{};
};
inline bool Calculate(const std::uint8_t* vertexBytes, std::size_t size,
                      const H2CoatRebind::Segment* segments, unsigned segmentCount,
                      const NativeHeadSkinMath::Matrix* native, const NativeHeadSkinMath::Matrix* filtered,
                      unsigned boneCount, Witness& result) {
    constexpr std::size_t stride = H2CoatRebind::Stride;
    const unsigned vertices = size == 612 * stride ? 612 : size == 789 * stride ? 789 : 0;
    if (!vertexBytes || !vertices || !native || !filtered ||
        !H2CoatRebind::ValidSegments(segments, segmentCount, boneCount))
        return false;
    Witness next;
    next.vertices = vertices;
    next.profileMatched = true;
    if (vertices == 789) {
        const unsigned coat[] = {140, 158, 221, 223, 225};
        std::memcpy(next.indices, coat, sizeof coat);
    }
    for (unsigned i = 0; i < 5; ++i) {
        const auto* vertex = vertexBytes + next.indices[i] * stride;
        float position[3], weight[4];
        std::memcpy(position, vertex, 12);
        std::memcpy(weight, vertex + 12, 12);
        weight[3] = 1.f - weight[0] - weight[1] - weight[2];
        for (float v : position)
            if (!std::isfinite(v) || std::fabs(v) > 10000.f)
                return false;
        for (unsigned k = 0; k < 4; ++k) {
            if (!std::isfinite(weight[k]) || weight[k] < -1e-5f || weight[k] > 1.00001f)
                return false;
            if (weight[k] <= 0.f)
                continue;
            unsigned bone = 0;
            if (!H2CoatRebind::RegisterBone(segments, segmentCount, vertex[24 + k], boneCount, bone))
                return false;
            for (unsigned axis = 0; axis < 3; ++axis) {
                const auto* a = native[bone].values + axis * 4;
                const auto* b = filtered[bone].values + axis * 4;
                float av = a[3], bv = b[3];
                for (unsigned n = 0; n < 3; ++n) {
                    av += a[n] * position[n];
                    bv += b[n] * position[n];
                }
                if (!std::isfinite(av) || !std::isfinite(bv))
                    return false;
                next.native[i][axis] += weight[k] * av;
                next.filtered[i][axis] += weight[k] * bv;
            }
        }
        float delta = 0;
        for (unsigned axis = 0; axis < 3; ++axis) {
            const float v = next.native[i][axis] - next.filtered[i][axis];
            delta += v * v;
        }
        if (!std::isfinite(delta))
            return false;
        next.displacementUnits[i] = std::sqrt(delta);
    }
    next.valid = true;
    result = next;
    return true;
}
} // namespace H2TorsoDiagnostics
