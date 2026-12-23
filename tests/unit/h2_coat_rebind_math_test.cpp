#include "game/player/h2_coat_rebind_math.hpp"
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

using namespace H2CoatRebind;
int main(int argc, char** argv) {
    // Captured player body vertex 223, weights NECK=.5, HEAD=.5; byte
    // 12 selects the HEAD matrix in this outfit's concatenated remap.
    const std::uint8_t sample[Stride] = {0xda, 0x59, 0x96, 0x3d, 0x94, 0x2f, 0x27, 0x43, 0x00, 0x6e, 0x55,
                                         0x41, 0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x00, 0x3f, 0x00, 0x00,
                                         0x00, 0x00, 0x09, 0x0c, 0x00, 0x00, 0x9f, 0x90, 0x2c, 0x3d, 0x53,
                                         0x17, 0x7c, 0x3f, 0x64, 0xf6, 0x2c, 0xbe, 0xff, 0xff, 0xff, 0xff,
                                         0x97, 0xaa, 0x8c, 0x3e, 0x3c, 0x06, 0x7e, 0x3e};
    const Segment body[] = {{60, 12}, {12, 84}, {48, 276}, {48, 504}, {96, 732}};
    unsigned bone = 0, reg = 0;
    bool changed = false;
    std::uint8_t out[Stride]{};
    assert(RegisterBone(body, 5, 12, 69, bone) && bone == 5);
    assert(FindBoneRegister(body, 5, 69, 4, reg) && reg == 9);
    assert(RebindVertex(sample, Stride, true, body, 5, 69, 5, 4, out, changed) && changed);
    assert(out[IndexOffset] == 9 && out[IndexOffset + 1] == 9);
    for (std::size_t i = 0; i < Stride; ++i)
        if (i != IndexOffset + 1)
            assert(out[i] == sample[i]);
    assert(!RebindVertex(sample, Stride, false, body, 5, 69, 5, 4, out, changed) && !changed);
    const Segment face[] = {{12, 60}, {192, 84}};
    assert(!FindBoneRegister(face, 2, 69, 4, reg));
    assert(!RebindVertex(sample, Stride, true, face, 2, 69, 5, 4, out, changed) && !changed);
    auto bad = sample;
    (void)bad;
    std::uint8_t corrupt[Stride];
    std::memcpy(corrupt, sample, Stride);
    corrupt[IndexOffset + 1] = 0xfe;
    std::memset(out, 0x5a, Stride);
    assert(!RebindVertex(corrupt, Stride, true, body, 5, 69, 5, 4, out, changed) && !changed);
    for (auto v : out)
        assert(v == 0x5a);
    // An unused index may be arbitrary; it must not affect a zero weight.
    std::memcpy(corrupt, sample, Stride);
    corrupt[IndexOffset + 2] = 0xfe;
    assert(RebindVertex(corrupt, Stride, true, body, 5, 69, 5, 4, out, changed) && changed);
    // Implicit fourth weight is respected too.
    float one = 1.0f, zero = 0.0f;
    std::memcpy(corrupt + WeightOffset, &zero, 4);
    std::memcpy(corrupt + WeightOffset + 4, &zero, 4);
    std::memcpy(corrupt + WeightOffset + 8, &zero, 4);
    corrupt[IndexOffset + 3] = 12;
    assert(RebindVertex(corrupt, Stride, true, body, 5, 69, 5, 4, out, changed) && changed &&
           out[IndexOffset + 3] == 9);
    std::memcpy(corrupt + WeightOffset, &one, 4);
    std::memcpy(corrupt + WeightOffset + 4, &one, 4);
    assert(!RebindVertex(corrupt, Stride, true, body, 5, 69, 5, 4, out, changed) && !changed);
    const Segment invalid[] = {{60, 12}, {12, 900}};
    assert(!RegisterBone(invalid, 2, 12, 69, bone));
    if (argc == 3) {
        std::ifstream f(argv[1], std::ios::binary), p(argv[2], std::ios::binary);
        std::vector<std::uint8_t> vertices((std::istreambuf_iterator<char>(f)), {});
        std::vector<std::uint8_t> file((std::istreambuf_iterator<char>(p)), {});
        assert(vertices.size() == 789 * Stride && file.size() == 4 + 4 * 69 * 48);
        Matrix native[69], filtered[69];
        std::memcpy(native, file.data() + 4 + 3 * 69 * 48, sizeof(native));
        std::memcpy(filtered, native, sizeof(native));
        bool hidden[69]{};
        hidden[5] = true;
        for (unsigned i = 6; i < 69; ++i) {
            unsigned parent;
            std::memcpy(&parent, file.data() + 4 + i * 48 + 12, 4);
            assert(parent < i);
            hidden[i] = hidden[parent];
        }
        float target[3];
        std::memcpy(target, file.data() + 4 + 69 * 48 + 4 * 48 + 36, 12);
        for (unsigned i = 0; i < 69; ++i)
            if (hidden[i]) {
                filtered[i] = {};
                for (unsigned j = 0; j < 3; ++j)
                    filtered[i].m[4 * j + 3] = target[j];
            }
        unsigned compensated = 0;
        for (unsigned index = 0; index < 789; ++index) {
            const auto* vert = vertices.data() + index * Stride;
            assert(CompensateVertex(vert, Stride, true, body, 5, 69, 5, 4, native, filtered, out, changed));
            if (!changed)
                continue;
            ++compensated;
            float weights[4];
            std::memcpy(weights, vert + WeightOffset, 12);
            weights[3] = 1 - weights[0] - weights[1] - weights[2];
            for (unsigned offset : {0u, 0x1cu}) {
                float original[3], edited[3];
                std::memcpy(original, vert + offset, 12);
                std::memcpy(edited, out + offset, 12);
                double expected[3]{}, actual[3]{};
                for (unsigned slot = 0; slot < 4; ++slot)
                    if (weights[slot] > 0) {
                        unsigned before = 0, after = 0;
                        assert(RegisterBone(body, 5, vert[IndexOffset + slot], 69, before));
                        assert(RegisterBone(body, 5, out[IndexOffset + slot], 69, after));
                        for (unsigned j = 0; j < 3; ++j) {
                            double va = offset == 0 ? native[before].m[j * 4 + 3] : 0;
                            double vb = offset == 0 ? filtered[after].m[j * 4 + 3] : 0;
                            for (unsigned k = 0; k < 3; ++k) {
                                va += native[before].m[j * 4 + k] * original[k];
                                vb += filtered[after].m[j * 4 + k] * edited[k];
                            }
                            expected[j] += weights[slot] * va;
                            actual[j] += weights[slot] * vb;
                        }
                    }
                double error = 0;
                for (unsigned j = 0; j < 3; ++j)
                    error += (expected[j] - actual[j]) * (expected[j] - actual[j]);
                assert(error < (offset == 0 ? 1e-4 : 1e-8));
            }
        }
        assert(compensated == 57);
        std::cout << "Verified actual outfit: " << compensated
                  << " vertices, position <0.01 cm, normal <0.0001\n";
        Matrix singular[69]{};
        std::memset(out, 0x5a, Stride);
        assert(!CompensateVertex(sample, Stride, true, body, 5, 69, 5, 4, native, singular, out, changed) &&
               !changed);
        for (auto v : out)
            assert(v == 0x5a);
    }
}
