#pragma once
#include <cstdint>
#include "game/player/native_camera_math.hpp"
namespace NativeOptic {
enum class Mode { None, Rifle, Binocular, Keyhole };
constexpr std::uint32_t RifleEntryWindowMs = 2000;
using Log = void (*)(const char*);
bool Install(Log log);
Mode Current(std::uintptr_t player = 0);
// Only the ScopeCamera geometry selected by MainCameraControl may be changed.
bool Apply(std::uintptr_t geometry, NativeCameraMath::CameraPose& pose, std::uintptr_t& player);
unsigned Tick(std::uintptr_t player, bool allowed, unsigned reservedGrip);
bool ExitKeyhole(std::uintptr_t player);
unsigned RifleHand(std::uintptr_t player);
bool Target(std::uintptr_t player, std::uintptr_t weapon, unsigned side, NativeCameraMath::Vec3& target,
            float range);
struct Stats {
    std::uint64_t updates = 0, views = 0, entries = 0, exits = 0, nativeFireBlocked = 0;
    Mode mode = Mode::None;
    std::uintptr_t geometry = 0, player = 0;
    unsigned rifleHand = 2;
};
Stats Snapshot();
} // namespace NativeOptic
