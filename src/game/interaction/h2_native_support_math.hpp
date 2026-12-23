#pragma once
#include "game/player/h2_skeleton.hpp"
#include "game/player/native_rig_math.hpp"

// Recover the weapon animation's hand relation without undoing the body fix.
// Ownership/freshness of the native local records belongs to the caller.
namespace H2NativeSupportMath {
using namespace NativeCameraMath;
struct Recovery {
    CameraPose clavicle[2]{}, wrist[2]{};
};
inline bool Recover(const H2Skeleton::Metadata& metadata, const NativeRigMath::Bone* current,
                    const CameraPose (&nativeClavicleLocal)[2], CameraPose& support,
                    Recovery* witness = nullptr) {
    const auto count = metadata.count;
    if (!current || count < 8 || count > H2Skeleton::MaximumBones)
        return false;
    for (unsigned i = 1; i < count; ++i)
        if (metadata.definition[i].parent >= i)
            return false;
    const auto neck = metadata.Find("NECK");
    const unsigned clavicle[2] = {metadata.Find("LEFT_CLAVICLE"), metadata.Find("RIGHT_CLAVICLE")};
    const unsigned upper[2] = {metadata.Find("LEFT_UPPER_ARM"), metadata.Find("RIGHT_UPPER_ARM")};
    const unsigned lower[2] = {metadata.Find("LEFT_FOREARM"), metadata.Find("RIGHT_FOREARM")};
    const unsigned wrist[2] = {metadata.Find("LEFT_HAND"), metadata.Find("RIGHT_HAND")};
    if (!neck || neck >= count || clavicle[0] >= count || clavicle[1] >= count ||
        clavicle[0] == clavicle[1] || !ValidatePose({current[neck].basis, current[neck].position}, .05f))
        return false;
    const CameraPose parent{current[neck].basis, current[neck].position};
    Recovery next;
    for (unsigned side = 0; side < 2; ++side) {
        if (upper[side] >= count || lower[side] >= count || wrist[side] >= count ||
            metadata.definition[clavicle[side]].parent != neck ||
            metadata.definition[upper[side]].parent != clavicle[side] ||
            metadata.definition[lower[side]].parent != upper[side] ||
            metadata.definition[wrist[side]].parent != lower[side])
            return false;
        const CameraPose correctedClavicle{current[clavicle[side]].basis, current[clavicle[side]].position};
        const CameraPose correctedWrist{current[wrist[side]].basis, current[wrist[side]].position};
        if (!ValidatePose(correctedClavicle, .05f) || !ValidatePose(correctedWrist, .05f) ||
            !ValidatePose({current[upper[side]].basis, current[upper[side]].position}, .05f) ||
            !ValidatePose({current[lower[side]].basis, current[lower[side]].position}, .05f) ||
            !ValidatePose(nativeClavicleLocal[side], .05f))
            return false;
        // Preserve every native upper-arm/elbow/wrist transform below the
        // corrected clavicle. Replace only its parent-local clavicle in this
        // temporary composition; the live cumulative array stays untouched.
        const auto armChain = NativeRigMath::ToModel(correctedClavicle, correctedWrist);
        next.clavicle[side] = NativeRigMath::ToWorld(
            parent, {nativeClavicleLocal[side].basis, nativeClavicleLocal[side].position});
        next.wrist[side] = NativeRigMath::ToWorld(next.clavicle[side], {armChain.basis, armChain.position});
        if (!ValidatePose(armChain, .05f) || !ValidatePose(next.clavicle[side], .05f) ||
            !ValidatePose(next.wrist[side], .05f))
            return false;
    }
    const auto nextSupport = NativeRigMath::ToModel(next.wrist[1], next.wrist[0]);
    if (!ValidatePose(nextSupport, .05f))
        return false;
    support = nextSupport;
    if (witness)
        *witness = next;
    return true;
}
} // namespace H2NativeSupportMath
