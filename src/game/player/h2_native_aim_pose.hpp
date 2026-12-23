#pragma once
#include <cstdint>
#include "h2_body_pose_diagnostics.hpp"
namespace H2Skeleton {
struct Metadata;
}
namespace H2NativeAimPose {
using Log = void (*)(const char*);
struct BodyPosture {
    std::uint32_t tick = 0;
    std::uintptr_t player = 0;
    H2BodyPoseDiagnostics::Measurement measured{};
    float maximumSpineGap = 0, maximumNeckGap = 0;
};
struct LocalWitness {
    std::uint32_t tick = 0;
    std::uintptr_t player = 0;
    NativeCameraMath::Vec3 clavicleBefore[2]{}, clavicleAfter[2]{};
    float rotationChange[3]{};
}; // SPINE_1, NECK, HEAD, radians removed after native constraints.
struct Stats {
    bool installed = false;
    std::uint64_t observed = 0, restored = 0, rejected = 0, probed = 0;
    unsigned lastReason = 0;
    std::uint64_t clavicleRestored[2]{};
    BodyPosture posture{};
    std::uint64_t localCalls = 0, localRestored = 0, localRejected = 0, localClavicleChanged[2]{};
    LocalWitness local{};
};
bool Install(bool openGlReplay, Log log);
// Called with the exact cumulative pose copied by the owned player rig hook.
void ObserveBody(std::uintptr_t player, const H2Skeleton::Metadata& metadata,
                 const NativeRigMath::Bone* bones, const NativeCameraMath::CameraPose& root);
// Fresh original AIM clavicle locals for D3D/GL, evaluated on private history
// before body restoration. LEFT then RIGHT; never changes the live skeleton.
bool GetNativeClavicles(std::uintptr_t player, const H2Skeleton::Metadata& metadata, std::uint64_t pair,
                        NativeCameraMath::CameraPose (&output)[2], bool* corrected = nullptr);
Stats Snapshot();
} // namespace H2NativeAimPose
