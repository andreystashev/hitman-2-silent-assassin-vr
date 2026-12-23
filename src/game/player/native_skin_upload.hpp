#pragma once
#include "native_head_skin_math.hpp"
#include <array>

namespace NativeSkinUpload {
using namespace NativeHeadSkinMath;
struct Key {
    std::uint64_t record = 0, pair = 0;
    std::uintptr_t player = 0, cache = 0, data = 0, bones = 0;
    unsigned count = 0, eye = 0;
    std::uintptr_t primitive = 0;
    bool Valid() const {
        return record && pair && player && cache && data && bones && primitive && count &&
               count <= MaximumBones && eye < 2;
    }
    bool operator==(const Key& b) const {
        return record == b.record && pair == b.pair && player == b.player && cache == b.cache &&
               data == b.data && bones == b.bones && count == b.count && eye == b.eye &&
               primitive == b.primitive;
    }
    bool SameOwnedPose(const Key& b) const {
        return Valid() && b.Valid() && pair == b.pair && player == b.player && cache == b.cache &&
               data == b.data && bones == b.bones && count == b.count && eye == b.eye &&
               primitive == b.primitive;
    }
};
// A renderer record can upload its palette in several register ranges. Ranges
// from identical source bytes share one private corrected palette. Preparation
// is not a draw boundary: the renderer may reuse an allocation across draws.
// Mixing an earlier corrected chest with a later rejected neck range can tear
// weighted collar triangles even though each isolated range is in bounds.
struct Batch {
    Key key{};
    bool attempted = false, accepted = false;
    std::array<Matrix, MaximumBones> matrices{}, original{};
    // Candidate only: callers must also prove actual bound GPU constants
    // match the corrected matrices before using this for a draw.
    bool Reusable(const Key& current, const Matrix* source) const {
        return attempted && accepted && source && key.SameOwnedPose(current) &&
               !std::memcmp(original.data(), source, static_cast<std::size_t>(key.count) * sizeof(Matrix));
    }
    template <class Build> bool Prepare(const Key& next, const Matrix* source, Build build) {
        if (!next.Valid() || !source) {
            attempted = accepted = false;
            return false;
        }
        const auto size = static_cast<std::size_t>(next.count) * sizeof(Matrix);
        if (!attempted || !(key == next) || std::memcmp(original.data(), source, size)) {
            key = next;
            attempted = true;
            std::memcpy(original.data(), source, size);
            accepted = build(matrices.data());
        }
        return accepted;
    }
    bool Copy(std::size_t offset, std::size_t bytes, float* output) const {
        const auto size = static_cast<std::size_t>(key.count) * sizeof(Matrix);
        if (!attempted || !accepted || !output || !bytes || offset % 16 || bytes % 16 || offset >= size ||
            bytes > size - offset)
            return false;
        std::memcpy(output, reinterpret_cast<const unsigned char*>(matrices.data()) + offset, bytes);
        return true;
    }
};
} // namespace NativeSkinUpload
