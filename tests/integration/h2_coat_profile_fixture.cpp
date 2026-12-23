// Exact captured assets are private local inputs, never distributed by this test.
#include <windows.h>
#include "game/player/native_skin.hpp"
#include "game/player/h2_head_skin_policy.hpp"
#include "game/player/h2_coat_rebind_math.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>
namespace NativeSkin {
bool CurrentCoatPalette(IDirect3DDevice8*, std::uintptr_t, CoatPalette&) {
    return false;
}
} // namespace NativeSkin
extern "C" bool H2CoatFixtureProfile(std::uintptr_t, std::uintptr_t, std::uintptr_t);
extern "C" bool H2CoatFixtureVertices(const NativeSkin::CoatPalette*, const unsigned char*, unsigned char*);
extern "C" bool H2CoatFixtureVerticesFor(const NativeSkin::CoatPalette*, const unsigned char*, unsigned char*,
                                         unsigned);
int main(int argc, char** argv) {
    if (argc != 4 && argc != 5)
        return 1;
    const bool suit = argc == 5 && std::strcmp(argv[4], "suit") == 0;
    const unsigned bodyCount = suit ? 612 : 789, headCount = suit ? 181 : 243;
    std::ifstream a(argv[1], std::ios::binary), b(argv[2], std::ios::binary);
    std::vector<unsigned char> body((std::istreambuf_iterator<char>(a)), {}),
        head((std::istreambuf_iterator<char>(b)), {});
    if (body.size() != bodyCount * 52 || head.size() != headCount * 52)
        return 2;
    std::vector<unsigned char> memory(70000);
    const auto base = reinterpret_cast<std::uintptr_t>(memory.data());
    const unsigned primitive = 64, headMesh = 512, bodyMesh = 768, headData = 1200, bodyData = 15000,
                   segments = 57000;
    auto put32 = [&](unsigned offset, unsigned value) { std::memcpy(memory.data() + offset, &value, 4); };
    auto put16 = [&](unsigned offset, unsigned short value) {
        std::memcpy(memory.data() + offset, &value, 2);
    };
    put32(primitive + 8, suit ? bodyMesh : headMesh);
    put16(headMesh + 0x16, static_cast<unsigned short>(headCount));
    put32(headMesh + 0x1c, headData);
    put32(headMesh + 8, suit ? 0 : bodyMesh);
    put16(bodyMesh + 0x16, static_cast<unsigned short>(bodyCount));
    put32(bodyMesh + 0x1c, bodyData);
    put32(bodyMesh + 8, suit ? headMesh : 0);
    put32(bodyMesh + 0xa0, suit ? 6 : 5);
    put32(bodyMesh + 0xa4, segments);
    const unsigned coatMapping[] = {60, 12, 12, 84, 48, 276, 48, 504, 96, 732};
    const unsigned suitMapping[] = {60, 12, 12, 96, 36, 276, 36, 504, 24, 732, 24, 780};
    std::memcpy(memory.data() + segments, suit ? suitMapping : coatMapping,
                suit ? sizeof suitMapping : sizeof coatMapping);
    std::memcpy(memory.data() + headData, head.data(), head.size());
    std::memcpy(memory.data() + bodyData, body.data(), body.size());
    const auto check = [&]() { return H2CoatFixtureProfile(base, base + primitive, base + bodyMesh); };
    if (!check() || !check())
        return 3;
    memory[bodyData + 111] ^= 1;
    if (check())
        return 4;
    memory[bodyData + 111] ^= 1;
    if (!check())
        return 5;
    memory[headData + 111] ^= 1;
    if (check())
        return 6;
    memory[headData + 111] ^= 1;
    if (!check())
        return 7;
    const auto link = (suit ? bodyMesh : headMesh) + 8;
    put32(link, 0);
    if (check())
        return 8;
    put32(link, suit ? headMesh : bodyMesh);
    if (!check())
        return 9;
    put32(segments, 59);
    if (check())
        return 10;
    put32(segments, 60);
    if (!check())
        return 11;
    std::ifstream c(argv[3], std::ios::binary);
    std::vector<unsigned char> palette((std::istreambuf_iterator<char>(c)), {});
    if (palette.size() != 4 + 4 * 69 * 48)
        return 12;
    using namespace NativeHeadSkinMath;
    std::array<Definition, MaximumBones> defs{};
    std::array<CameraPose, MaximumBones> poses{};
    std::array<Matrix, MaximumBones> original{}, filtered{};
    std::memcpy(defs.data(), palette.data() + 4, 69 * 48);
    std::memcpy(poses.data(), palette.data() + 4 + 69 * 48, 69 * 48);
    std::memcpy(original.data(), palette.data() + 4 + 3 * 69 * 48, 69 * 48);
    bool mask[MaximumBones]{};
    Vec3 target{};
    unsigned hidden = 0;
    if (!H2HeadSkinPolicy::Mask(defs.data(), 69, 5, 4, mask) ||
        !NeckTarget(defs.data(), 69, 5, 4, poses[5], poses[4], target) ||
        !CopyWithoutHead(original.data(), 69, mask, target, filtered.data(), hidden))
        return 13;
    NativeSkin::CoatPalette p;
    p.count = 69;
    p.head = 5;
    p.neck = 4;
    std::memcpy(p.original, original.data(), 69 * 48);
    std::memcpy(p.filtered, filtered.data(), 69 * 48);
    std::vector<unsigned char> fixed(body.size());
    if (!H2CoatFixtureVerticesFor(&p, body.data(), fixed.data(), bodyCount))
        return 14;
    const unsigned coatSelected[] = {140, 158, 164, 221, 223, 225, 227, 229, 238, 240, 786},
                   suitSelected[] = {100, 102, 104, 199, 202};
    const auto* selected = suit ? suitSelected : coatSelected;
    const unsigned selectedCount = suit ? 5 : 11;
    unsigned edits = 0;
    // A UV seam can contain multiple vertex records with identical positions,
    // weights and indices. Every copy of every selected point must be fixed.
    for (unsigned n = 0; n < selectedCount; ++n)
        for (unsigned vertex = 0; vertex < bodyCount; ++vertex) {
            const bool same = !std::memcmp(body.data() + selected[n] * 52, body.data() + vertex * 52, 28);
            const bool included =
                std::find(selected, selected + selectedCount, vertex) != selected + selectedCount;
            if (same && !included)
                return 19;
        }
    const auto* mapping = suit ? suitMapping : coatMapping;
    std::array<H2CoatRebind::Segment, 6> parsed{};
    std::memcpy(parsed.data(), mapping, (suit ? 6 : 5) * sizeof(parsed[0]));
    unsigned strictChest = 0;
    for (unsigned i = 0; i < bodyCount; ++i) {
        const bool isSelected = std::find(selected, selected + selectedCount, i) != selected + selectedCount;
        const auto* vertex = body.data() + i * 52;
        float weights[4];
        std::memcpy(weights, vertex + 12, 12);
        weights[3] = 1 - weights[0] - weights[1] - weights[2];
        bool headWeight = false, spineWeight = false, otherWeight = false;
        for (unsigned n = 0; n < 4; ++n)
            if (weights[n] > 0.00001f) {
                unsigned bone = 0;
                if (!H2CoatRebind::RegisterBone(parsed.data(), suit ? 6 : 5, vertex[24 + n], 69, bone))
                    return 20;
                headWeight |= bone == 5;
                spineWeight |= bone == 3;
                otherWeight |= bone != 3 && bone != 4 && bone != 5;
            }
        if (headWeight && spineWeight && !otherWeight) {
            ++strictChest;
            if (!isSelected)
                return 21;
        }
        const bool changed = std::memcmp(body.data() + i * 52, fixed.data() + i * 52, 52) != 0;
        if (changed != isSelected)
            return 15;
        if (changed) {
            ++edits;
            if (std::memcmp(body.data() + i * 52 + 12, fixed.data() + i * 52 + 12, 12))
                return 16;
            const auto skin = [&](const unsigned char* v, const Matrix* matrices, unsigned offset) {
                std::array<float, 3> out{};
                float pos[3], weights[4];
                std::memcpy(pos, v + offset, 12);
                std::memcpy(weights, v + 12, 12);
                weights[3] = 1 - weights[0] - weights[1] - weights[2];
                for (unsigned n = 0; n < 4; ++n)
                    if (weights[n] > 0) {
                        unsigned bone = 0;
                        if (!H2CoatRebind::RegisterBone(parsed.data(), suit ? 6 : 5, v[24 + n], 69, bone))
                            return std::array<float, 3>{NAN, NAN, NAN};
                        for (unsigned j = 0; j < 3; ++j) {
                            const auto* m = matrices[bone].values + j * 4;
                            float x = offset ? 0 : m[3];
                            for (unsigned k = 0; k < 3; ++k)
                                x += m[k] * pos[k];
                            out[j] += weights[n] * x;
                        }
                    }
                return out;
            };
            for (unsigned offset : {0u, 28u}) {
                const auto before = skin(body.data() + i * 52, original.data(), offset),
                           after = skin(fixed.data() + i * 52, filtered.data(), offset);
                for (unsigned j = 0; j < 3; ++j)
                    if (!std::isfinite(after[j]) || std::fabs(before[j] - after[j]) > 0.001f)
                        return 18;
            }
        }
    }
    if (edits != selectedCount)
        return 17;
    if (strictChest != (suit ? 5u : 4u))
        return 22;
    std::puts(
        suit ? "H2 exact suit/head profile, full strict chest coverage and five seam-closed vertices PASS"
             : "H2 exact coat/head profile, front/back collar coverage and eleven seam-closed vertices PASS");
}
