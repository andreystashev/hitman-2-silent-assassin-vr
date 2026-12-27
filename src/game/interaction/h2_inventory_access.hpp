#pragma once

#include "shared/h2_exe_profile.hpp"
#include <array>
#include <cstdint>

namespace H2InventoryAccess {
// CInventory::Command returns the embedded REFTAB for MSG_GETINVENTORYLIST2.
// Both executable profiles have the same object layout and instruction body.
struct Profile {
    std::uintptr_t inventoryTable = 0, command = 0, listMessage = 0, listTable = 0, derivedFrom = 0;
};
inline Profile CurrentProfile() {
    using H2ExeProfile::Build;
    switch (H2ExeProfile::selectedBuild) {
    case Build::Legacy:
        return {0x24cf10, 0x9e270, 0x2aca40, 0x23b438, 0x3e880};
    case Build::Steam:
        return {0x24aeb8, 0x9c730, 0x2aaa38, 0x239418, 0x3d040};
    default:
        return {};
    }
}
constexpr unsigned inventoryOffset = 0x40f, listOffset = 0x122, messageOffset = 0xfaa;

template <class Read> bool VerifyList(std::uintptr_t image, const Profile& profile, Read read) {
    if (!image || !profile.inventoryTable || !profile.listMessage)
        return false;
    std::uintptr_t command = 0;
    constexpr std::array<unsigned char, 3> compare{0x66, 0x3b, 0x35};
    constexpr std::array<unsigned char, 22> branch{0x75, 0x16, 0x8b, 0x54, 0x24, 0x1c, 0x81, 0xc1,
                                                   0x22, 1,    0,    0,    0x5f, 0x89, 0x0a, 0x33,
                                                   0xc0, 0x5e, 0x83, 0xc4, 0xc,  0xc2};
    std::array<unsigned char, compare.size()> seenCompare{};
    std::array<unsigned char, branch.size()> seenBranch{};
    std::uintptr_t message = 0;
    std::uint16_t pop = 0;
    return read(image + profile.inventoryTable + 0x34, command) && command == image + profile.command &&
           read(command + 0xfe, seenCompare) && seenCompare == compare && read(command + 0x101, message) &&
           message == image + profile.listMessage && read(command + 0x105, seenBranch) &&
           seenBranch == branch && read(command + 0x11b, pop) && pop == 8;
}
template <class Read>
std::uintptr_t List(std::uintptr_t image, const Profile& profile, std::uintptr_t actor, Read read) {
    if (!actor || !profile.inventoryTable)
        return 0;
    std::uintptr_t inventory = 0, table = 0;
    if (!read(actor + inventoryOffset, inventory) || !inventory || !read(inventory, table) ||
        table != image + profile.inventoryTable || !read(inventory + listOffset, table) ||
        table != image + profile.listTable)
        return 0;
    return inventory + listOffset;
}
template <class Read>
std::uintptr_t Borrow(std::uintptr_t image, const Profile& profile, std::uintptr_t player, Read read) {
    std::uint16_t actorMessage = 0, registeredMessage = 0;
    if (!player || !read(player + messageOffset, actorMessage) || !actorMessage ||
        !read(image + profile.listMessage, registeredMessage) || actorMessage != registeredMessage)
        return 0;
    return List(image, profile, player, read);
}
template <class Read> bool VerifyDerived(std::uintptr_t image, const Profile& profile, Read read) {
    constexpr std::array<unsigned char, 38> code{0x8b, 0x41, 0xc,  0x85, 0xc0, 0x74, 0x15, 0x8b, 0x4c, 0x24,
                                                 4,    0x90, 0x8d, 0x64, 0x24, 0,    0x39, 0x48, 0x23, 0x74,
                                                 0xc,  0x8b, 0x40, 0xc,  0x85, 0xc0, 0x75, 0xf4, 0x32, 0xc0,
                                                 0xc2, 4,    0,    0xb0, 1,    0xc2, 4,    0};
    std::array<unsigned char, code.size()> seen{};
    return image && profile.derivedFrom && read(image + profile.derivedFrom, seen) && seen == code;
}
} // namespace H2InventoryAccess
