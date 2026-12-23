#pragma once
#include <array>
#include <cstdint>

namespace NativeReloadAudio {
enum class Cue {
    Eject,
    Take,
    Seat,
    Rack,
    Holster,
    Draw,
    HolsterReady,
    Swing,
    BladeHit,
    BluntHit,
    FistHit,
    DryFire,
    Count
};
using PlayCue = void (*)(const char* type, Cue event, unsigned side);
using Counts = std::array<std::array<std::uint64_t, static_cast<unsigned>(Cue::Count)>, 2>;
bool Initialize(void (*log)(const char*));
void Play(const char* type, Cue event, unsigned side);
Counts Snapshot();
void Shutdown();
} // namespace NativeReloadAudio
