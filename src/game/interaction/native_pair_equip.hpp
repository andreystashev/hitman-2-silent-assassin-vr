#pragma once
#include <cstdint>
namespace NativePairEquip {
using Log = void (*)(const char*);
struct Stats {
    bool installed = false;
    std::uint64_t checked = 0, blockedInsufficient = 0, blockedUnknown = 0;
};
bool Install(Log log);
Stats Snapshot();
} // namespace NativePairEquip
