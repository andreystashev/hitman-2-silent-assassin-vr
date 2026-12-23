#pragma once
#include <cstdint>
#include "native_camera_math.hpp"

namespace NativeRig {
void SetBodyGripAlignment(bool (*callback)(std::uintptr_t, unsigned, std::uint64_t,
                                           NativeCameraMath::CameraPose&));
using NativeCameraMath::CameraPose;
using NativeCameraMath::Vec3;
struct ArmPose {
    Vec3 shoulder{}, elbow{};
    CameraPose wrist{};
    bool active = false, holding = false;
    // Same solved world-space skeleton as wrist/skin/shadows. Native order:
    // thumb, index, middle, ring, pinky; three phalange joints per finger.
    CameraPose fingers[5][3]{};
    bool fingersValid = false;
};
struct VisualFrame {
    ArmPose arm[2]{};
    std::uint32_t tick = 0;
    std::uintptr_t player = 0, bones = 0;
    std::uint64_t stereoPair = 0;
};
struct Stats {
    bool installed = false;
    std::uint64_t calls = 0, playerCalls = 0, applied[2]{}, rejected = 0, clamped[2]{};
    std::uint64_t fingerFrames[2]{};
    std::uint64_t gripFingerFrames = 0, reloadWeaponFrames[2]{};
    std::uint64_t reloadAnimationPasses = 0, meleeAnimationPasses = 0, chamberAnimationPasses[2]{};
    bool firstPersonShoulderVerified = false;
    std::uint64_t firstPersonShoulderFixes = 0, firstPersonShoulderRejected = 0;
    float targetError[2]{};
    std::uintptr_t player = 0, bones = 0;
};
using Log = void (*)(const char*);
// Hook the verified cumulative-bone stage, after native constraints and before
// native skin palette generation. The original game's bones are modified;
// this is not an additional rendered arm or shadow proxy.
bool Install(bool enabled, Log log, bool openGlReplay = false);
void Suspend();
// Actual world-space joints and wrist basis just written to the native rig.
// Use this complete sample for connected-arm rendering: it includes anatomical
// reach clamping and the same animation-stage latency as the native mesh.
bool VisualSnapshot(VisualFrame& output);
Stats Snapshot();
} // namespace NativeRig
