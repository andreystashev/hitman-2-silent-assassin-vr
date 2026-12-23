#pragma once
#include "shared/h2_exe_profile.hpp"
#include <cstdint>
// Embedded H2 ZIKHAND objects. These offsets are not the Contracts layout.
namespace H2HandLayout {
struct Hand {
    std::uint32_t reference = 0;
    bool active = false;
};
inline bool SharedItem(const Hand& a, const Hand& b) {
    return a.active && b.active && a.reference && a.reference == b.reference;
}
template <class Read>
bool ReadHand(std::uintptr_t image, std::uintptr_t player, unsigned side, Read read, Hand& out) {
    if (!image || !player || side > 1)
        return false;
    const auto at = player + (side ? 0x374 : 0x30C);
    std::uint32_t table = 0, bone = 0, ref = 0;
    unsigned char active = 0;
    if (!read(at, table) || table != image + H2ExeProfile::Rva(0x24ADEC) || !read(at + 0x56, bone) ||
        bone != (side ? 21u : 17u) || !read(at + 0x55, active) || !read(at + 0x51, ref))
        return false;
    out = {ref, active != 0 && ref != 0};
    return true;
}
template <class Read, class Resolve>
int OwnedHand(std::uintptr_t image, std::uintptr_t player, std::uintptr_t item, Read read, Resolve resolve) {
    if (!item)
        return -1;
    for (int side = 1; side >= 0; --side) {
        Hand hand;
        if (ReadHand(image, player, static_cast<unsigned>(side), read, hand) && hand.active &&
            resolve(hand.reference) == item)
            return side;
    }
    return -1;
}
} // namespace H2HandLayout
