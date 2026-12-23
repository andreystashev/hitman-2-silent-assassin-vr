#include "game/player/h2_torso_diagnostics.hpp"
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>

int main() {
    using namespace H2TorsoDiagnostics;
    std::array<std::uint8_t, 612 * 52> vertices{};
    for (unsigned index : {100u, 102u, 104u, 199u, 202u}) {
        auto* record = vertices.data() + index * 52;
        const float position[] = {0, 10, 0}, weights[] = {.5f, .5f, 0};
        std::memcpy(record, position, 12);
        std::memcpy(record + 12, weights, 12);
        record[24] = 9;
        record[25] = 15;
    }
    const H2CoatRebind::Segment segments[] = {{72, 0}};
    std::array<NativeHeadSkinMath::Matrix, 6> original{}, filtered{};
    for (auto& m : original) {
        m.values[0] = m.values[5] = m.values[10] = 1.f;
    }
    filtered = original;
    filtered[5] = {};
    Witness result;
    assert(Calculate(vertices.data(), vertices.size(), segments, 1, original.data(), filtered.data(), 6,
                     result));
    assert(result.valid && result.profileMatched && result.vertices == 612);
    for (unsigned i = 0; i < 5; ++i)
        assert(result.native[i][1] == 10.f && result.filtered[i][1] == 5.f &&
               result.displacementUnits[i] == 5.f);
    auto bad = vertices;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(bad.data() + 102 * 52 + 12, &nan, 4);
    result.tick = 77;
    assert(!Calculate(bad.data(), bad.size(), segments, 1, original.data(), filtered.data(), 6, result) &&
           result.tick == 77);
    bad = vertices;
    bad[102 * 52 + 25] = 255;
    assert(!Calculate(bad.data(), bad.size(), segments, 1, original.data(), filtered.data(), 6, result));
    assert(!Calculate(vertices.data(), vertices.size() - 1, segments, 1, original.data(), filtered.data(), 6,
                      result));
    std::array<std::uint8_t, 789 * 52> coat{};
    for (unsigned index : {140u, 158u, 221u, 223u, 225u}) {
        const float position[] = {0, 20, 0}, weights[] = {.5f, .5f, 0};
        auto* record = coat.data() + index * 52;
        std::memcpy(record, position, 12);
        std::memcpy(record + 12, weights, 12);
        record[24] = 9;
        record[25] = 15;
    }
    assert(Calculate(coat.data(), coat.size(), segments, 1, original.data(), filtered.data(), 6, result));
    assert(result.valid && result.profileMatched && result.vertices == 789 && result.indices[0] == 140 &&
           result.indices[4] == 225);
    for (unsigned i = 0; i < 5; ++i)
        assert(result.native[i][1] == 20.f && result.filtered[i][1] == 10.f &&
               result.displacementUnits[i] == 10.f);
    result.tick = 91;
    assert(
        !Calculate(coat.data(), coat.size() - 52, segments, 1, original.data(), filtered.data(), 6, result) &&
        result.tick == 91);
}
