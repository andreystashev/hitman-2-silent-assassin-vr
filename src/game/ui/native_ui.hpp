#pragma once
#include <cstdint>
namespace NativeUI {
using Log = void (*)(const char*);
bool Initialize(Log log);
// Called only on the game thread after the original CUI update.
void Update(std::uintptr_t cui);
void BeginUpdate(std::uintptr_t cui);
void BeginInventoryUpdate(std::uintptr_t cui);
bool CarouselRequested();
bool WristHudVisible();
bool ActionsExpanded();
void RefreshControls();
struct Stats {
    std::uint64_t mapUpdates = 0, controls = 0, axes = 0, buttons = 0;
};
Stats Snapshot();
} // namespace NativeUI
