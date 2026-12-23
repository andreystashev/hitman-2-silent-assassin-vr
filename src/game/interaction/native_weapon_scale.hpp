#pragma once
#include "game/player/native_camera_math.hpp"
#include "h2_firearm_grip.hpp"
#include <cstdint>
namespace NativeWeaponScale {
using Log = void (*)(const char*);
struct DrawWitness {
    std::uint32_t tick = 0, drawId = 0, sourceId = 0, primitive = 0;
    std::uintptr_t draw = 0, cacheBase = 0, cacheEntity = 0, item = 0, sourceBase = 0, sourceCacheBase = 0;
};
struct Stats {
    bool installed = false;
    std::uint64_t candidates = 0, applied = 0, rejected = 0;
    std::uint32_t hookCalls = 0, rigidCalls = 0, skinnedCalls = 0, badArguments = 0, frameRefreshes = 0,
                  frameContextRejected = 0, frameSceneRejected = 0;
    std::uint32_t activeHands = 0, markerRejected = 0, markerReason = 0, graphRejected = 0,
                  candidateBases = 0, indexedFrames = 0, cacheFrames = 0, matchedFrames = 0;
    std::uint32_t setterCalls = 0;
    std::uint32_t sourceIndexedBases = 0, sourceCachedBases = 0, primitiveOnlyMatches = 0;
    std::uint32_t physicalCandidates = 0, physicalRejected = 0, physicalPlacement = 0, physicalHidden = 0,
                  physicalTravel = 0;
    DrawWitness unmatched;
};
// Install the verified mesh-transform hook used by the tracked reload parts.
// The requested pistol factor applies only when experimental geometry is enabled.
bool Install(float factor, bool openGL, Log log);
float Factor();
// Requested model-specific scale for a verified inventory or held item.
float ModelFactor(std::uintptr_t item);
// Exact scale proven by a recent owned draw; returns one for stock families.
float AppliedFactor(std::uintptr_t item);
bool Marker(std::uintptr_t item, NativeCameraMath::Vec3& weaponLocal);
bool GripModel(std::uintptr_t item, float units, H2FirearmGrip::Model& model);
bool HeldGrip(std::uintptr_t player, unsigned side, std::uint32_t reference, float units,
              H2FirearmGrip::Model& model, float& scale);
bool MagazineSeat(std::uintptr_t item, NativeCameraMath::Vec3& weaponLocal);
bool ReloadMount(std::uintptr_t item, unsigned side, std::uint64_t pair, NativeCameraMath::CameraPose& root);
bool RenderedGrip(std::uintptr_t item, NativeCameraMath::CameraPose& root, float& scale);
bool StockHeldPose(std::uintptr_t item, NativeCameraMath::CameraPose& root);
Stats Snapshot();
} // namespace NativeWeaponScale
