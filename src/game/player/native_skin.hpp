#pragma once
#include <array>
#include <cstdint>
#include "h2_torso_diagnostics.hpp"
struct IDirect3DDevice8;
namespace NativeSkin {
using Log = void (*)(const char*);
bool Install(Log log, bool openGlReplay = false);
void SetHeldBodyQuery(std::uintptr_t (*query)(unsigned));
bool GripDepthActive();
bool HoldingBody();
enum class GripDepthRole { None, Player, HeldBody };
struct GripDepthFrame {
    std::uint64_t pair = 0;
    unsigned eye = 0;
    GripDepthRole role = GripDepthRole::None;
    bool hideTorso = false;
};
GripDepthFrame GripDepthDraw(IDirect3DDevice8* device, std::uintptr_t draw);
struct LimbSkin {
    std::uintptr_t player = 0, resources = 0;
    std::uint64_t pair = 0;
    unsigned eye = 0, count = 0;
    std::array<bool, 96> limb{};
};
bool PlayerLimbSkin(IDirect3DDevice8* device, std::uintptr_t draw, LimbSkin& skin);
bool Filter(IDirect3DDevice8* device, std::uintptr_t caller, unsigned reg, const void* source, float* copy,
            unsigned count, void*);
struct CoatPalette {
    std::uintptr_t player = 0, primitive = 0, resources = 0, data = 0, cache = 0;
    unsigned count = 0, head = 0, neck = 0;
    float original[96][12]{}, filtered[96][12]{};
};
bool CurrentCoatPalette(IDirect3DDevice8* device, std::uintptr_t draw, CoatPalette& result);
using TorsoWitness = H2TorsoDiagnostics::Witness;
struct CoatPaletteReasons {
    std::uint64_t noRecord = 0, notReady = 0, frame = 0, identity = 0, owner = 0, source = 0, exact = 0,
                  reused = 0;
};
struct CoatReadiness {
    std::uint64_t unavailable = 0, stale = 0, vr = 0, context = 0, colorPass = 0, uploadMissing = 0,
                  uploadRejected = 0, reconstructed = 0, buildRejected = 0;
    std::uint32_t lastMask = 0, lastAgeMs = 0;
    long lastContext = 0;
};
struct ColorPassReasons {
    std::uint64_t direct = 0, canonical = 0, stateFailed = 0, colorDisabled = 0, targetFailed = 0,
                  backFailed = 0, identityFailed = 0, differentTarget = 0;
    std::uint32_t lastReason = 0, lastColorWrite = 0;
    std::int32_t lastStateResult = 0, lastTargetResult = 0, lastBackResult = 0, lastTargetIdentityResult = 0,
                 lastBackIdentityResult = 0;
    std::uintptr_t lastDevice = 0, lastTarget = 0, lastBack = 0, lastTargetIdentity = 0, lastBackIdentity = 0;
};
struct Stats {
    bool installed = false;
    std::uint64_t observed = 0, matched = 0, applied = 0, rejected = 0, auxiliary = 0, torso = 0;
    TorsoWitness torsoWitness{};
    CoatPaletteReasons coatPalette{};
    CoatReadiness coatReadiness{};
    ColorPassReasons coatColor{}, filterColor{};
};
Stats Snapshot();
} // namespace NativeSkin
