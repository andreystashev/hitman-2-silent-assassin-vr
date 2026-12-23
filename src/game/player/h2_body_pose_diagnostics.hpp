#pragma once
#include "native_rig_math.hpp"
#include <cmath>

// Measurements only: no skeletal/camera data is modified. Anatomical facing
// is transferred through each bone's standing-to-posed rotation; a bone's own
// forward axis is not assumed to be the character's forward axis.
namespace H2BodyPoseDiagnostics {
using namespace NativeCameraMath;
using NativeRigMath::Bone;
struct Input {
    CameraPose root{};
    Vec3 standingEyes{}, standingHead{}, eyes{};
    Bone standing[3]{}, posed[3]{}; // SPINE_1, NECK, HEAD.
    Vec3 clavicle[2]{}, shoulder[2]{};
};
struct Measurement {
    bool valid = false;
    float rootYaw = 0, spineYaw = 0, neckYaw = 0, headYaw = 0;
    float eyeToShoulder[2]{}, neckToClavicle[2]{};
};
inline bool Calculate(const Input& input, Measurement& result) {
    if (!ValidatePose(input.root, .05f) || !Finite(input.standingEyes) || !Finite(input.standingHead) ||
        !Finite(input.eyes))
        return false;
    auto face = Subtract(input.standingEyes, input.standingHead);
    face.y = 0;
    if (std::hypot(face.x, face.z) < .01f)
        return false;
    const auto worldFace = NativeRigMath::Transform(input.root.basis, face);
    Measurement next;
    next.rootYaw = std::atan2(worldFace.x, worldFace.z);
    float* heading[] = {&next.spineYaw, &next.neckYaw, &next.headYaw};
    for (unsigned i = 0; i < 3; ++i) {
        if (!ValidatePose({input.standing[i].basis, input.standing[i].position}, .05f) ||
            !ValidatePose({input.posed[i].basis, input.posed[i].position}, .05f))
            return false;
        const auto local = NativeRigMath::Inverse(input.standing[i].basis, face);
        const auto posed = NativeRigMath::Transform(input.posed[i].basis, local);
        const auto world = NativeRigMath::Transform(input.root.basis, posed);
        if (!Finite(world) || std::hypot(world.x, world.z) < .01f)
            return false;
        *heading[i] = std::atan2(world.x, world.z);
    }
    for (unsigned side = 0; side < 2; ++side) {
        if (!Finite(input.clavicle[side]) || !Finite(input.shoulder[side]))
            return false;
        const auto eye = Subtract(input.eyes, input.shoulder[side]);
        const auto clavicle = Subtract(input.posed[1].position, input.clavicle[side]);
        next.eyeToShoulder[side] = std::sqrt(Dot(eye, eye));
        next.neckToClavicle[side] = std::sqrt(Dot(clavicle, clavicle));
        if (!std::isfinite(next.eyeToShoulder[side]) || !std::isfinite(next.neckToClavicle[side]))
            return false;
    }
    next.valid = true;
    result = next;
    return true;
}
} // namespace H2BodyPoseDiagnostics
