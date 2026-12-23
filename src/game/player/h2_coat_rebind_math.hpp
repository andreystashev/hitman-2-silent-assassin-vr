#pragma once
// Offline-tested primitive for a separately verified clothing-only draw.
// It does not identify clothing and MUST NOT be applied to face/head meshes.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace H2CoatRebind {
struct Segment {
    std::uint32_t words, globalWords;
};
constexpr std::size_t Stride = 0x34, WeightOffset = 0x0c, IndexOffset = 0x18;
inline bool ValidSegments(const Segment* segments, std::size_t count, unsigned boneCount) {
    if (!segments || !count || count > 256 || !boneCount)
        return false;
    for (std::size_t i = 0; i < count; ++i)
        if (!segments[i].words || static_cast<std::uint64_t>(segments[i].globalWords) + segments[i].words >
                                      static_cast<std::uint64_t>(boneCount) * 12)
            return false;
    return true;
}

// Registers index 4-float units into the concatenation of segment ranges.
// The 3x4 bone matrix must be contiguous and 12-word aligned globally.
inline bool RegisterBone(const Segment* segments, std::size_t count, unsigned reg, unsigned boneCount,
                         unsigned& bone) {
    if (!ValidSegments(segments, count, boneCount))
        return false;
    std::uint64_t local = static_cast<std::uint64_t>(reg) * 4, base = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint64_t n = segments[i].words, start = segments[i].globalWords;
        if (!n || start + n > static_cast<std::uint64_t>(boneCount) * 12)
            return false;
        if (local >= base && local < base + n) {
            if (local + 12 > base + n)
                return false;
            const std::uint64_t word = start + local - base;
            if (word % 12)
                return false;
            bone = static_cast<unsigned>(word / 12);
            return bone < boneCount;
        }
        base += n;
    }
    return false;
}
inline bool FindBoneRegister(const Segment* segments, std::size_t count, unsigned boneCount, unsigned bone,
                             unsigned& result) {
    if (bone >= boneCount)
        return false;
    for (unsigned r = 0; r <= 255; ++r) {
        unsigned found;
        if (RegisterBone(segments, count, r, boneCount, found) && found == bone) {
            result = r;
            return true;
        }
    }
    return false;
}
// Caller must prove this vertex belongs to clothing: height and blended
// HEAD/NECK weights alone do not establish that it is not part of a face.
// The input is copied before any validation or editing. The original record
// and all weights are preserved, including the implicit fourth weight.
inline bool RebindVertex(const std::uint8_t* vertex, std::size_t size, bool verifiedClothing,
                         const Segment* segments, std::size_t segmentCount, unsigned boneCount, unsigned head,
                         unsigned neck, std::uint8_t (&out)[Stride], bool& changed) {
    changed = false;
    if (!vertex || size < Stride || !verifiedClothing || head >= boneCount || neck >= boneCount ||
        head == neck)
        return false;
    float w[4];
    std::memcpy(w, vertex + WeightOffset, 3 * sizeof(float));
    w[3] = 1.0f - w[0] - w[1] - w[2];
    for (float v : w)
        if (!std::isfinite(v) || v < -1e-6f || v > 1.000001f)
            return false;
    unsigned neckReg = 0;
    if (!FindBoneRegister(segments, segmentCount, boneCount, neck, neckReg))
        return false;
    std::uint8_t copy[Stride];
    std::memcpy(copy, vertex, Stride);
    bool touched = false;
    for (unsigned i = 0; i < 4; ++i)
        if (w[i] > 0.0f) {
            unsigned bone = 0;
            if (!RegisterBone(segments, segmentCount, copy[IndexOffset + i], boneCount, bone))
                return false;
            if (bone == head) {
                copy[IndexOffset + i] = static_cast<std::uint8_t>(neckReg);
                touched = true;
            }
        }
    std::memcpy(out, copy, Stride);
    changed = touched;
    return true;
}
struct Matrix {
    float m[12];
};
// Preserve the native skin-space position and normal while redirecting HEAD
// to NECK. Both matrices use the same frame's unmodified player palette.
// 'native' is the unmodified palette; 'rendered' is the actual filtered
// palette, including all collapsed descendants such as JAW. The caller must
// independently prove the vertex is clothing, and exclude
// all special/auxiliary passes. Singular transforms fail without output.
inline bool CompensateVertex(const std::uint8_t* vertex, std::size_t size, bool verifiedClothing,
                             const Segment* segments, std::size_t segmentCount, unsigned boneCount,
                             unsigned head, unsigned neck, const Matrix* native, const Matrix* rendered,
                             std::uint8_t (&out)[Stride], bool& changed) {
    changed = false;
    std::uint8_t copy[Stride];
    bool touched = false;
    if (!native || !rendered ||
        !RebindVertex(vertex, size, verifiedClothing, segments, segmentCount, boneCount, head, neck, copy,
                      touched))
        return false;
    if (!touched) {
        std::memcpy(out, copy, Stride);
        return true;
    }
    float weights[4];
    std::memcpy(weights, vertex + WeightOffset, 12);
    weights[3] = 1.0f - weights[0] - weights[1] - weights[2];
    double a[12]{}, b[12]{};
    for (unsigned k = 0; k < 4; ++k)
        if (weights[k] > 0) {
            unsigned id = 0;
            if (!RegisterBone(segments, segmentCount, vertex[IndexOffset + k], boneCount, id))
                return false;
            const unsigned dst = id == head ? neck : id;
            for (unsigned j = 0; j < 12; ++j) {
                if (!std::isfinite(native[id].m[j]) || !std::isfinite(rendered[dst].m[j]))
                    return false;
                a[j] += weights[k] * native[id].m[j];
                b[j] += weights[k] * rendered[dst].m[j];
            }
        }
    const double x = b[0], y = b[1], z = b[2], u = b[4], v = b[5], w = b[6], p = b[8], q = b[9], r = b[10];
    const double det = x * (v * r - w * q) - y * (u * r - w * p) + z * (u * q - v * p);
    if (!std::isfinite(det) || std::abs(det) < 1e-8)
        return false;
    const double inv[9] = {(v * r - w * q) / det, (z * q - y * r) / det, (y * w - z * v) / det,
                           (w * p - u * r) / det, (x * r - z * p) / det, (z * u - x * w) / det,
                           (u * q - v * p) / det, (y * p - x * q) / det, (x * v - y * u) / det};
    for (unsigned offset : {0u, 0x1cu}) {
        float input[3];
        std::memcpy(input, vertex + offset, sizeof(input));
        double original[3]{};
        for (unsigned j = 0; j < 3; ++j) {
            if (!std::isfinite(input[j]))
                return false;
            original[j] = (offset == 0 ? a[4 * j + 3] : 0.0);
            for (unsigned k = 0; k < 3; ++k)
                original[j] += a[4 * j + k] * input[k];
            if (offset == 0)
                original[j] -= b[4 * j + 3];
        }
        float result[3];
        for (unsigned j = 0; j < 3; ++j) {
            double value = 0;
            for (unsigned k = 0; k < 3; ++k)
                value += inv[3 * j + k] * original[k];
            if (!std::isfinite(value) || std::abs(value) > 1e6)
                return false;
            result[j] = static_cast<float>(value);
        }
        double error2 = 0;
        for (unsigned j = 0; j < 3; ++j) {
            double reconstructed = 0;
            for (unsigned k = 0; k < 3; ++k)
                reconstructed += b[4 * j + k] * result[k];
            const double delta = reconstructed - original[j];
            error2 += delta * delta;
        }
        if (!std::isfinite(error2) || error2 > (offset == 0 ? 1e-4 : 1e-8))
            return false;
        std::memcpy(copy + offset, result, sizeof(result));
    }
    std::memcpy(out, copy, Stride);
    changed = true;
    return true;
}
} // namespace H2CoatRebind
