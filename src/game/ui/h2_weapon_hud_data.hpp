#pragma once
#include <array>
#include <cstdint>

namespace H2WeaponHud {
struct Caption {
    std::array<char, 128> name{};
    std::uint32_t reference = 0;
    int loaded = -1, reserve = -1;
    unsigned cartridge = 22;
    bool HasAmmo() const { return loaded >= 0 && reserve >= 0; }
};
} // namespace H2WeaponHud
