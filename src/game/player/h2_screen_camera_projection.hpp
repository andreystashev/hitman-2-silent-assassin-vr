#pragma once
#include "h2_camera_math.hpp"

// A native screen-effect camera (night vision) has its own authored lens.
// Preserve that lens's shared extent and depth interval, then align it to
// each compositor eye. These are H2's LH RenderD3D arguments, not D3DX's
// mirrored off-centre convention. The camera pose receives no stereo offset.
namespace H2ScreenCameraProjection {
inline bool Build(const H2CameraMath::ProjectionFrustum& native, const float* fov, const float* otherFov,
                  H2CameraMath::ProjectionFrustum& output) {
    using namespace H2CameraMath;
    if (!NativeCameraMath::ValidFov(fov) || !NativeCameraMath::ValidFov(otherFov))
        return false;
    float matrix[16];
    if (!BuildEyeProjectionMatrix(native, matrix))
        return false;
    const float horizontal = fov[0] + fov[1], vertical = fov[2] + fov[3];
    const float x = .5f * (horizontal + otherFov[0] + otherFov[1]) / horizontal;
    const float y = .5f * (vertical + otherFov[2] + otherFov[3]) / vertical;
    const float focalX = matrix[0] * x, focalY = matrix[5] * y;
    const float centreX = (fov[0] - fov[1]) / horizontal + matrix[8] * x;
    const float centreY = (fov[3] - fov[2]) / vertical + matrix[9] * y;
    const float halfWidth = native.nearUnits / focalX, halfHeight = native.nearUnits / focalY;
    const ProjectionFrustum next{halfWidth * (centreX - 1.f),
                                 halfWidth * (centreX + 1.f),
                                 halfHeight * (centreY - 1.f),
                                 halfHeight * (centreY + 1.f),
                                 native.nearUnits,
                                 native.farUnits};
    // Validate the reconstructed native arguments atomically. In particular,
    // a huge/asymmetric authored lens must not emit collapsed finite bounds.
    if (!BuildEyeProjectionMatrix(next, matrix))
        return false;
    output = next;
    return true;
}
} // namespace H2ScreenCameraProjection
