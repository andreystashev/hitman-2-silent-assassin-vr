#include "shared/h2_exe_profile.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "game/interaction/h2_inventory_access.hpp"
#include "game/ui/h2_ui_data.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <vector>
namespace {
unsigned checks = 0;
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
struct Memory {
    std::map<std::uintptr_t, unsigned char> bytes;
    template <class T> void Put(std::uintptr_t address, const T& value) {
        const auto* source = reinterpret_cast<const unsigned char*>(&value);
        for (std::size_t i = 0; i < sizeof value; ++i)
            bytes[address + i] = source[i];
    }
    template <class T> bool Read(std::uintptr_t address, T& value) const {
        auto* target = reinterpret_cast<unsigned char*>(&value);
        for (std::size_t i = 0; i < sizeof value; ++i) {
            const auto found = bytes.find(address + i);
            if (found == bytes.end())
                return false;
            target[i] = found->second;
        }
        return true;
    }
};
void Helpers(const char* hash) {
    using namespace H2ExeProfile;
    Check(InitializeFromHash(hash), "known game identity selected for helper fixture");
    constexpr std::uintptr_t image = 0x400000, player = 0x10000, map = 0x20000;
    Memory memory;
    const auto reader = [&](auto address, auto& value) { return memory.Read(address, value); };
    const auto inventoryProfile = H2InventoryAccess::CurrentProfile();
    constexpr std::uintptr_t inventory = 0x30000;
    memory.Put(player + H2InventoryAccess::inventoryOffset, inventory);
    memory.Put(inventory, image + inventoryProfile.inventoryTable);
    memory.Put(inventory + H2InventoryAccess::listOffset, image + inventoryProfile.listTable);
    memory.Put(player + H2InventoryAccess::messageOffset, std::uint16_t(87));
    memory.Put(image + inventoryProfile.listMessage, std::uint16_t(87));
    Check(H2InventoryAccess::Borrow(image, inventoryProfile, player, reader) ==
              inventory + H2InventoryAccess::listOffset,
          "verified profile reads the original embedded inventory list");
    memory.Put(player + H2InventoryAccess::messageOffset, std::uint16_t(88));
    Check(!H2InventoryAccess::Borrow(image, inventoryProfile, player, reader),
          "a different registered message requires the stock lookup");
    memory.Put(inventory + H2InventoryAccess::listOffset, std::uintptr_t(0));
    Check(!H2InventoryAccess::List(image, inventoryProfile, player, reader),
          "invalid embedded list vtable rejected");
    for (unsigned side = 0; side < 2; ++side) {
        const auto hand = player + (side ? 0x374u : 0x30cu);
        memory.Put(hand, static_cast<std::uint32_t>(image + Rva(0x24adec)));
        memory.Put(hand + 0x56, side ? 21u : 17u);
        memory.Put(hand + 0x55, std::uint8_t(1));
        memory.Put(hand + 0x51, 72u + side);
        H2HandLayout::Hand result;
        Check(H2HandLayout::ReadHand(image, player, side, reader, result) && result.active &&
                  result.reference == 72u + side,
              "both native hands use build vtable and unchanged embedded fields");
    }
    const auto table = static_cast<std::uint32_t>(image + Rva(H2UIData::MapVtable));
    memory.Put(map, table);
    memory.Put(map + H2UIData::MapFlags, std::uint8_t(0));
    memory.Put(table + 0x8c, static_cast<std::uint32_t>(image + Rva(H2UIData::MapCommand)));
    Check(H2UIData::CanOpenMapFloors(image, map, reader),
          "map helper accepts translated vtable and method at unchanged slot");
    memory.Put(map + H2UIData::MapFlags, std::uint8_t(1));
    Check(!H2UIData::CanOpenMapFloors(image, map, reader), "open native picker cannot be reopened");
    if (IsSteam()) {
        memory.Put(player + 0x30c, static_cast<std::uint32_t>(image + 0x24adec));
        H2HandLayout::Hand hand;
        Check(!H2HandLayout::ReadHand(image, player, 0, reader, hand),
              "Steam helper rejects legacy object vtable");
        memory.Put(map, static_cast<std::uint32_t>(image + H2UIData::MapVtable));
        Check(!H2UIData::MapPickerOpen(image, map, reader), "Steam helper rejects legacy UI vtable");
    }
}
} // namespace
int main(int argc, char** argv) {
    using namespace H2ExeProfile;
    Check(!InitializeFromHash(nullptr) && Rva(0x258b60) == 0 && ReverseRva(0x256b08) == 0,
          "missing identity fails closed");
    Check(!InitializeFromHash("unrecognized executable") && selectedBuild == Build::Unsupported,
          "unrecognized identity rejected");
    const unsigned char oldSignature[] = {0x83, 0xec, 0x10};
    Check(!Matches(0x30c30, oldSignature, oldSignature, sizeof oldSignature),
          "unsupported identity cannot accept signature bytes");
    Check(InitializeFromHash(LegacySha256), "legacy identity accepted");
    for (const auto& entry : entries)
        Check(Rva(entry.legacy) == entry.legacy && ReverseRva(entry.legacy) == entry.legacy,
              "legacy RVA coordinates preserved");
    Check(Matches(0x30c30, oldSignature, oldSignature, sizeof oldSignature),
          "legacy signature validation retained");
    Check(InitializeFromHash(SteamSha256), "Steam identity accepted");
    std::set<std::uintptr_t> mapped;
    for (std::size_t i = 0; i < EntryCount; ++i) {
        const auto& entry = entries[i];
        Check(!i || entries[i - 1].legacy < entry.legacy,
              "profile legacy keys strictly sorted for binary search");
        Check(entry.steam && mapped.insert(entry.steam).second,
              "Steam coordinates are nonzero and uniquely reversible");
        Check(Rva(entry.legacy) == entry.steam && ReverseRva(entry.steam) == entry.legacy,
              "every Steam seam round-trips correctly");
        Check(Matches(entry.legacy, entry.prefix, oldSignature, PrefixBytes),
              "Steam validates canonical build bytes");
        unsigned char changed[PrefixBytes];
        std::memcpy(changed, entry.prefix, sizeof changed);
        changed[0] ^= 1;
        Check(!Matches(entry.legacy, changed, oldSignature, PrefixBytes), "changed Steam seam rejected");
    }
    Check(Rva(0x12345) == 0 && ReverseRva(0x12345) == 0, "unmapped Steam references fail closed");
    Check(ExpectedBytes(0xc6d42, PrefixBytes + 1) == nullptr, "signature cannot read beyond audited prefix");
    Check(Rva(0xc6d42) == 0xc5062 && Rva(0xc6d5d) == 0xc507d,
          "camera signature and hook translated independently");
    Check(Rva(0x258b60) == 0x256b08 && Rva(0x2a8c64) == 0x2a6c5c,
          "vtable and engine global use distinct audited coordinates");
    Check(Rva(0xb91e0) == 0xb7750 && Rva(0x1340a0) == 0x132770,
          "both equipment hit tests have Steam mappings");
    Check(Rva(0x5ec46) == 0x5d396 && Rva(0x11eaf0) == 0x11d0f0, "Steam idle pose selector and caller");
    Check(Rva(0x16d490) == 0x16c250 && Rva(0x11a920) == 0x118f20,
          "weapon type and uniform are separate Steam queries");
    Check(Rva(0x73470) == 0x711e0, "folded getter uses its explicit mapping");
    Check(Rva(0x742f0) == 0x729e0 && Rva(0x76f80) == 0x75650,
          "native item template and chamber setter have independent Steam mappings");
    Helpers(LegacySha256);
    Helpers(SteamSha256);
    if (argc > 2) {
        std::fputs("Optional argument: privately analyzed Steam mapped-image buffer\n", stderr);
        return 2;
    }
    if (argc == 2) {
        std::ifstream input(argv[1], std::ios::binary);
        const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(input), {}};
        Check(bytes.size() == 0x300000, "complete private Steam analysis image read");
        for (const auto& entry : entries) {
            Check(entry.steam + PrefixBytes <= bytes.size(), "mapped seam lies within Steam analysis image");
            Check(Matches(entry.legacy, bytes.data() + entry.steam, oldSignature, PrefixBytes),
                  "profile prefix matches independently read Steam analysis bytes");
        }
        const auto actual = [&](std::uintptr_t address, auto& value) {
            constexpr std::uintptr_t image = 0x400000;
            if (address < image || address - image > bytes.size() ||
                sizeof(value) > bytes.size() - (address - image))
                return false;
            std::memcpy(&value, bytes.data() + (address - image), sizeof(value));
            return true;
        };
        const auto inventoryProfile = H2InventoryAccess::CurrentProfile();
        Check(H2InventoryAccess::VerifyList(0x400000, inventoryProfile, actual),
              "original Steam command returns the same embedded list");
        Check(H2InventoryAccess::VerifyDerived(0x400000, inventoryProfile, actual),
              "original Steam class traversal signature verified");
    }
    InitializeFromHash(LegacySha256);
    std::printf("Hitman 2 executable profiles: %u checks passed; both builds, explicit mappings, rejection "
                "paths, hand/UI integration and optional real-image prefixes.\n",
                checks);
    return 0;
}
