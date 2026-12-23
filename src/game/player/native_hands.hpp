#pragma once
#include <cstdint>
#include "native_camera_math.hpp"
#include "shared/hands_ipc.hpp"

namespace NativeHands {
struct Settings {
    bool enabled = true;
    // Pose the original cumulative arm bones before native skin/shadow palettes.
    // Visible tracked hand meshes can consume VisualTargets independently.
    bool nativeArmIK = true;
    bool nativeGrip = true;
    float unitsPerMetre = 100.f;
    float maximumReachMetres = 1.25f;
};
struct VisualTargets {
    NativeCameraMath::CameraPose pose[2]{};
    float grip[2]{}, trigger[2]{};
    bool active[2]{};
    std::uint32_t sampleTick[2]{};
    std::uint32_t tick = 0;
    std::uint64_t stereoPair = 0;
    std::uintptr_t player = 0;
    NativeCameraMath::Vec3 bodyEyes{};
    bool bodyEyesValid = false;
    NativeCameraMath::Basis trackingBase{};
    NativeCameraMath::Quat trackingReference{};
    std::uint32_t recenter = 0;
};
bool GetVisualTargets(VisualTargets& targets);
bool GetVisualTargets(VisualTargets& targets, Hands::TrackingFrame& source);
// Camera/render thread only. This reads raw fresh input independently of
// controller position tracking, so manual turning can suspend body following.
bool ReadRightStick(float& horizontal);
bool ReadTracking(Hands::TrackingFrame& frame);
struct Stats {
    bool installed = false, connected = false, hostAlive = false;
    bool fresh[2]{}, owned[2]{};
    std::uint64_t applied[2]{}, released = 0, interrupted = 0, rejected = 0;
    std::uintptr_t player = 0;
};
using Log = void (*)(const char*);
// Call after MinHook initialization. Player anchors belong to the supported
// H2 executable; the native skeleton and weapon hooks are separate modules.
bool Configure(Settings settings, Log log, bool openGlReplay = false);
// Game camera/render thread only. base supplies the untracked reference axes;
// trackedCenter is the actual VR head position WITHOUT an eye/IPD offset.
// Its translation has already undergone the camera's head-height/lean policy.
void Apply(std::uintptr_t player, const NativeCameraMath::CameraPose& base,
           const NativeCameraMath::CameraPose& trackedCenter, NativeCameraMath::Quat referenceOrientation,
           std::uint32_t recenterAck, const NativeCameraMath::Vec3* cameraHeadTracking = nullptr,
           std::uint64_t stereoPair = 0, const NativeCameraMath::Vec3* bodyEyes = nullptr);
// A nonzero stereoPair freezes one accepted hand sample for both eyes.
// Shutdown, invalid tracking and original sensor age still revoke it.
// Same thread, on menus, tracking loss, camera changes, or leaving VR.
// Discards pending tracking; original animation rebuilds the bones next update.
void Suspend(bool preserveGrip = false);
Stats Snapshot();
} // namespace NativeHands
