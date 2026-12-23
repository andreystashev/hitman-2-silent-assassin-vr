#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "native_pair_equip.hpp"
#include "h2_pair_equip_guard.hpp"
#include <atomic>
#include <cstring>

static_assert(sizeof(void*) == 4, "H2 pair preflight requires x86");
namespace {
using Equip = void(__thiscall*)(void*, std::uint32_t);
Equip original = nullptr;
std::uint32_t image = 0;
NativePairEquip::Log logger = nullptr;
std::atomic<bool> installed{false};
std::atomic<std::uint64_t> checked{0}, blockedInsufficient{0}, blockedUnknown{0};
template <class T> bool Read(std::uint32_t at, T& value) {
    SIZE_T bytes = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof(value),
                             &bytes) &&
           bytes == sizeof(value);
}
bool Match(std::uint32_t at, const unsigned char* expected, unsigned size) {
    unsigned char bytes[24]{};
    SIZE_T got = 0;
    return size <= sizeof bytes &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), bytes, size, &got) &&
           got == size && H2ExeProfile::MatchesAt(image, at, bytes, expected, size);
}
// Exact 428400/5B02F0 ref decode, with safe reads and generation check.
std::uint32_t Resolve(std::uint32_t ref) {
    std::uint32_t system = 0, db = 0, locator = 0;
    if (!Read(image + H2ExeProfile::Rva(0x2a8c64), system) || !Read(system + 0x98, db) ||
        !Read(db + 4, locator))
        return 0;
    auto read = [](auto at, auto& value) { return Read(at, value); };
    return H2PairEquipGuard::ResolveRef(image, locator, ref, read);
}
void __fastcall EquipHook(void* self, void*, std::uint32_t ref) {
    const auto read = [](auto at, auto& value) { return Read(at, value); };
    const auto result =
        H2PairEquipGuard::Check(image, reinterpret_cast<std::uint32_t>(self), ref, read, Resolve);
    if (result.decision == H2PairEquipGuard::Decision::DenyInsufficient) {
        ++checked;
        ++blockedInsufficient;
        if (logger)
            logger(
                "Silverballer pair not equipped: the mission has fewer than two free native weapon slots.");
        return;
    }
    if (result.decision == H2PairEquipGuard::Decision::DenyUnknown) {
        ++checked;
        ++blockedUnknown;
        if (logger)
            logger("Silverballer pair not equipped: the native weapon slot capacity could not be verified.");
        return;
    }
    if (result.decision == H2PairEquipGuard::Decision::Allow)
        ++checked;
    original(self, ref);
}
} // namespace
namespace NativePairEquip {
bool Install(Log log) {
    if (installed)
        return true;
    image = reinterpret_cast<std::uint32_t>(GetModuleHandleW(nullptr));
    logger = log;
    const unsigned char equip[] = {0x6a, 0xff, 0x68, 0xc7, 0x44, 0x63, 0, 0x64, 0xa1, 0, 0, 0, 0, 0x50};
    const unsigned char pool[] = {0x53, 0x55, 0x56, 0x57, 0x8b, 0xf9, 0x8b, 0x57,
                                  0x48, 0x32, 0xdb, 0x85, 0xd2, 0x74, 0x1d};
    const unsigned char conversion[] = {0x51, 0x53, 0x55, 0x56, 0x57, 0x8b, 0x7c,
                                        0x24, 0x18, 0x85, 0xff, 0x8b, 0xf1};
    const unsigned char resolver[] = {0x56, 0x8b, 0x74, 0x24, 8,    0x85, 0xf6, 0x57,
                                      0x8b, 0xf9, 0x75, 7,    0x5f, 0x33, 0xc0, 0x5e};
    const unsigned char generation[] = {0x8b, 0x51, 0x10, 0x8b, 0x49, 4,    0x56, 0x8b,
                                        0x74, 0x24, 8,    0x8b, 0xc2, 0x23, 0xd6, 0x8b};
    const unsigned char property[] = {0x83, 0xec, 0x0c, 0x53, 0x8b, 0x5c, 0x24, 0x18,
                                      0x85, 0xdb, 0x55, 0x8b, 0x6c, 0x24, 0x18, 0x56};
    const unsigned char iterator[] = {0x8b, 0x54, 0x24, 4,    0x8b, 0x42, 4,    0x56,
                                      0x3b, 0x41, 0x10, 0x57, 0x75, 0x0e, 0x8b, 2};
    const unsigned char child[] = {0x53, 0x55, 0x56, 0x8b, 0xd9, 0x8b, 3,    0x57,
                                   0xff, 0x50, 0x24, 0x85, 0xc0, 0x8b, 0x6c, 0x24};
    const unsigned char clone[] = {0x56, 0x57, 0x8b, 0xf9, 0x8b, 7,    0xff, 0x90,
                                   0xac, 2,    0,    0,    0x8b, 0x0d, 0x64, 0x8c};
    const unsigned char baseClass[] = {0xb8, 0xa4, 0x71, 0x68, 0, 0xc3};
    const unsigned char h2Class[] = {0xb8, 0x28, 0xd9, 0x68, 0, 0xc3};
    const unsigned char baseRegistration[] = {0x68, 0xe0, 0xa6, 0x47, 0,    0x6a, 0,    0x6a,
                                              0,    0x68, 0xd2, 7,    0x10, 0,    0x68, 0x9c,
                                              0x71, 0x68, 0,    0x68, 0xf5, 0,    0,    0};
    const unsigned char h2Registration[] = {0x68, 0xe0, 0x58, 0x50, 0,    0x6a, 0, 0x6a, 0, 0x68, 0x2a, 4,
                                            0x10, 0,    0x68, 0xa4, 0x71, 0x68, 0, 0x68, 5, 1,    0,    0};
    std::uint32_t slot = 0;
    if (!image || !Match(image + H2ExeProfile::Rva(0x1183a0), equip, sizeof equip) ||
        !Match(image + H2ExeProfile::Rva(0x28e00), pool, sizeof pool) ||
        !Match(image + H2ExeProfile::Rva(0x118e80), conversion, sizeof conversion) ||
        !Match(image + H2ExeProfile::Rva(0x28400), resolver, sizeof resolver) ||
        !Match(image + H2ExeProfile::Rva(0x1b02f0), generation, sizeof generation) ||
        !Match(image + H2ExeProfile::Rva(0x1b1790), property, sizeof property) ||
        !Match(image + H2ExeProfile::Rva(0x1ae2f0), iterator, sizeof iterator) ||
        !Match(image + H2ExeProfile::Rva(0x410e0), child, sizeof child) ||
        !Match(image + H2ExeProfile::Rva(0x72cf0), clone, sizeof clone) ||
        !Match(image + H2ExeProfile::Rva(0x74e80), baseClass, sizeof baseClass) ||
        !Match(image + H2ExeProfile::Rva(0x103e30), h2Class, sizeof h2Class) ||
        !Match(image + H2ExeProfile::Rva(0x726d0), baseRegistration, sizeof baseRegistration) ||
        !Match(image + H2ExeProfile::Rva(0x103cf0), h2Registration, sizeof h2Registration) ||
        !Read(image + H2ExeProfile::Rva(0x258b60) + 0x458, slot) ||
        slot != image + H2ExeProfile::Rva(0x1183a0))
        return false;
    auto target = reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x1183a0));
    if (MH_CreateHook(target, reinterpret_cast<void*>(&EquipHook), reinterpret_cast<void**>(&original)) !=
        MH_OK)
        return false;
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        return false;
    }
    installed = true;
    if (logger)
        logger("H2 Silverballer native dual-equip capacity preflight installed.");
    return true;
}
Stats Snapshot() {
    return {installed.load(), checked.load(), blockedInsufficient.load(), blockedUnknown.load()};
}
} // namespace NativePairEquip
