#pragma once
#include "shared/h2_exe_profile.hpp"
#include <cstdint>
namespace H2DragState {
// H2 ZPlayer drag adapters 05C4A0/05C5C0 set actor+440 bits 0800/1000
// and store the dragged actor reference at +43C. Release clears both.
template <class Read, class Resolve>
bool Active(std::uintptr_t image, std::uintptr_t player, Read read, Resolve resolve) {
    std::uint32_t table = 0, flags = 0, reference = 0;
    if (!image || !player || !read(player, table) || table != image + H2ExeProfile::Rva(0x258B60) ||
        !read(player + 0x440, flags) || !(flags & 0x1800u) || !read(player + 0x43C, reference) || !reference)
        return false;
    const auto body = resolve(reference);
    std::uint32_t bodyTable = 0;
    if (!body || body == player || !read(body, bodyTable) ||
        bodyTable < image + H2ExeProfile::Rva(0x230000) || bodyTable >= image + H2ExeProfile::Rva(0x2A8000))
        return false;
    std::uint32_t againFlags = 0, againReference = 0;
    return read(player + 0x440, againFlags) && againFlags == flags && read(player + 0x43C, againReference) &&
           againReference == reference;
}
} // namespace H2DragState
