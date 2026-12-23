#include "render/h2_gl_skin_palette.hpp"
#include <array>
#include <cstdio>
#include <cstring>
int main() {
    using namespace H2GLSkinPalette;
    std::array<Matrix, 3> native{}, filtered{};
    for (unsigned b = 0; b < 3; ++b)
        for (unsigned j = 0; j < 12; ++j)
            native[b].values[j] = float(b * 12 + j + 1);
    filtered = native;
    for (float& value : filtered[1].values)
        value = -value;
    const Segment spans[] = {{8, 4}, {8, 12}, {12, 24}}; // partial matrix, full head, body
    std::array<std::uint32_t, 28> table{};
    const auto* words = reinterpret_cast<const std::uint32_t*>(native.data());
    std::memcpy(table.data(), words + 4, 8 * 4);
    std::memcpy(table.data() + 8, words + 12, 8 * 4);
    std::memcpy(table.data() + 16, words + 24, 12 * 4);
    const auto original = table;
    if (Apply(false, true, native.data(), filtered.data(), 3, spans, 3, table.data(), table.size()) ||
        table != original)
        return 1;
    if (Apply(true, false, native.data(), filtered.data(), 3, spans, 3, table.data(), table.size()) ||
        table != original)
        return 2;
    auto corrupt = table;
    corrupt[27] ^= 1;
    const auto before = corrupt;
    if (Apply(true, true, native.data(), filtered.data(), 3, spans, 3, corrupt.data(), corrupt.size()) ||
        corrupt != before)
        return 3;
    if (Apply(true, true, native.data(), filtered.data(), 3, spans, 3, table.data(), 27) || table != original)
        return 4;
    if (!Apply(true, true, native.data(), filtered.data(), 3, spans, 3, table.data(), table.size()))
        return 5;
    const auto* changed = reinterpret_cast<const std::uint32_t*>(filtered.data());
    if (std::memcmp(table.data(), changed + 4, 8 * 4) || std::memcmp(table.data() + 8, changed + 12, 8 * 4) ||
        std::memcmp(table.data() + 16, changed + 24, 12 * 4))
        return 6;
    if (std::memcmp(&native[0], &filtered[0], sizeof(Matrix)) ||
        std::memcmp(&native[2], &filtered[2], sizeof(Matrix)))
        return 7;
    std::puts("H2 GL draw-local palette: owner, pass, segmented remap and atomic rejection PASS");
    return 0;
}
