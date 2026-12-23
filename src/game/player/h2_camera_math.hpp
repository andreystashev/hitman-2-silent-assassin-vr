#pragma once
#include "native_camera_math.hpp"
#include <algorithm>
#include <cmath>

// The SA renderer predates Contracts' CameraSpace. Its native camera builds
// its own inward clip planes, then RenderD3D builds a finite LH projection.
namespace H2CameraMath {
struct VisibilityFrustum {
    float fovRadians = 0.f, nearUnits = 0.f, farUnits = 0.f;
    int width = 0, height = 0;
    float aspect = 0.f;
};

// Arguments of hitman2.exe+0x30C30. cameraViewportRatio is camera+0x17D:
// ScaleHeight / ScaleWidth from its independent viewport rectangle.
// Verified against the original x87 function using Unicorn, including
// nonsquare viewports and ratios other than one.
inline bool BuildVisibilityFrustum(const float* fov, float nearUnits, float farUnits, int width, int height,
                                   float cameraViewportRatio, VisibilityFrustum& output) {
    if (!NativeCameraMath::ValidFov(fov) || !std::isfinite(nearUnits) || nearUnits <= 0.f ||
        !std::isfinite(farUnits) || farUnits <= nearUnits || width <= 0 || height <= 0 ||
        !std::isfinite(cameraViewportRatio) || cameraViewportRatio <= 0.f)
        return false;
    const float horizontal = std::max(fov[0], fov[1]);
    const float vertical = std::max(fov[2], fov[3]);
    VisibilityFrustum result;
    result.fovRadians = 2.f * std::atan(horizontal);
    result.nearUnits = nearUnits;
    result.farUnits = farUnits;
    result.width = width;
    result.height = height;
    result.aspect = (vertical / horizontal) * (static_cast<float>(width) / height) / cameraViewportRatio;
    if (!std::isfinite(result.aspect) || result.aspect <= 0.f)
        return false;
    output = result;
    return true;
}

struct ProjectionFrustum {
    float left = 0.f, right = 0.f, bottom = 0.f, top = 0.f, nearUnits = 0.f, farUnits = 0.f;
};

// Row-major LH projection built from the same l/r/b/t/n/f the engine's
// RenderD3D projection builder (EXE-relative RenderD3D+0x3490 caller path)
// consumes. Sign convention verified against the original function by
// execution (2026-10-24 review): the skew terms keep the engine's own
// M[8]=+(l+r)/(r-l), M[9]=+(t+b)/(t-b) placement - NOT the mirrored D3DX
// PerspectiveOffCenterLH form. Depth matches LH 0..1 (M[10]=f/(f-n),
// M[11]=1, M[14]=-n*f/(f-n)). Symmetric frustums hide a wrong sign; always
// test with asymmetric tangents.
inline bool BuildEyeProjectionMatrix(const ProjectionFrustum& frustum, float out[16]) {
    if (!out)
        return false;
    const float l = frustum.left, r = frustum.right, b = frustum.bottom, t = frustum.top;
    const float n = frustum.nearUnits, f = frustum.farUnits;
    if (!std::isfinite(l) || !std::isfinite(r) || !std::isfinite(b) || !std::isfinite(t) ||
        !std::isfinite(n) || !std::isfinite(f) || n <= 0.f || f <= n || r <= l || t <= b)
        return false;
    float m[16]{};
    m[0] = 2.f * n / (r - l);
    m[5] = 2.f * n / (t - b);
    m[8] = (l + r) / (r - l);
    m[9] = (t + b) / (t - b);
    m[10] = f / (f - n);
    m[11] = 1.f;
    m[14] = -n * f / (f - n);
    for (float value : m)
        if (!std::isfinite(value))
            return false;
    for (unsigned i = 0; i < 16; ++i)
        out[i] = m[i];
    return true;
}

struct HudScalars {
    float scaleX = 1.f, scaleY = 1.f, perspective = 0.f, fovRadians = 0.f;
};

// Temporary camera+38/+3C/+54/+58 values for the native HUD draw only.
// Use unscaled SDK eye FOV: overscan and visibility guards must not move
// HUD edges outside either eye's actual view. Pixel geometry (EXE+BA7E0)
// uses Pers alone, so also cap H by the viewport's vertical coverage.
inline bool BuildHudScalars(const float* leftFov, const float* rightFov, float pixelViewportAspect,
                            HudScalars& output) {
    if (!NativeCameraMath::ValidFov(leftFov) || !NativeCameraMath::ValidFov(rightFov) ||
        !std::isfinite(pixelViewportAspect) || pixelViewportAspect <= 0.f)
        return false;
    const float horizontalSafe = .8f * std::min({leftFov[0], leftFov[1], rightFov[0], rightFov[1]});
    const float verticalSafe = .8f * std::min({leftFov[2], leftFov[3], rightFov[2], rightFov[3]});
    const float horizontal = static_cast<float>(std::min(
        static_cast<double>(horizontalSafe), static_cast<double>(verticalSafe) * pixelViewportAspect));
    HudScalars result;
    result.scaleY = horizontal / verticalSafe;
    result.perspective = .5f / horizontal;
    result.fovRadians = 2.f * std::atan(horizontal);
    if (!std::isfinite(result.scaleY) || result.scaleY <= 0.f || !std::isfinite(result.perspective) ||
        result.perspective <= 0.f || !std::isfinite(result.fovRadians) || result.fovRadians <= 0.f)
        return false;
    output = result;
    return true;
}

// Arguments of RenderD3D.dll+0x3490, with its final bool=false (perspective).
// Its builder (+0x1750) uses (left+right)/(right-left) for M[8], so horizontal
// and vertical extents below deliberately account for that native sign.
// The result exactly matches NativeCameraMath::ApplyEyeProjection(...,false).
inline bool BuildEyeFrustum(const float* fov, float nearUnits, float farUnits, ProjectionFrustum& output) {
    if (!NativeCameraMath::ValidFov(fov) || !std::isfinite(nearUnits) || nearUnits <= 0.f ||
        !std::isfinite(farUnits) || farUnits <= nearUnits)
        return false;
    const ProjectionFrustum result = {-fov[1] * nearUnits, fov[0] * nearUnits, -fov[2] * nearUnits,
                                      fov[3] * nearUnits,  nearUnits,          farUnits};
    if (!std::isfinite(result.left) || !std::isfinite(result.right) || !std::isfinite(result.bottom) ||
        !std::isfinite(result.top))
        return false;
    output = result;
    return true;
}

// H2's Project / Unproject (EXE+30820 / +30880) use centered screen
// coordinates, +/-0.5 at the viewport edges and positive screen Y down.
// They also serve geometry laid out as screen UI. Use the actual eye FOV
// here even when the native visibility planes include a larger guard band.
inline bool ProjectPoint(const float* fov, const float* input3, float* output2) {
    if (!NativeCameraMath::ValidFov(fov) || !input3 || !output2 || !std::isfinite(input3[0]) ||
        !std::isfinite(input3[1]) || !std::isfinite(input3[2]))
        return false;
    const float depth = std::max(input3[2], .001f); // original H2 Project clamps Z
    const float horizontal = fov[0] + fov[1], vertical = fov[2] + fov[3];
    const float x = (input3[0] / depth + (fov[0] - fov[1]) * .5f) / horizontal;
    const float y = (-input3[1] / depth + (fov[2] - fov[3]) * .5f) / vertical;
    if (!std::isfinite(x) || !std::isfinite(y))
        return false;
    output2[0] = x;
    output2[1] = y;
    return true;
}

// The output's existing Z is the caller-supplied plane depth; preserve it.
inline bool UnprojectPoint(const float* fov, const float* input2, float* output3) {
    if (!NativeCameraMath::ValidFov(fov) || !input2 || !output3 || !std::isfinite(input2[0]) ||
        !std::isfinite(input2[1]) || !std::isfinite(output3[2]))
        return false;
    const float depth = output3[2];
    const float x = depth * (input2[0] * (fov[0] + fov[1]) + (fov[1] - fov[0]) * .5f);
    const float y = depth * ((fov[2] - fov[3]) * .5f - input2[1] * (fov[2] + fov[3]));
    if (!std::isfinite(x) || !std::isfinite(y))
        return false;
    output3[0] = x;
    output3[1] = y;
    return true;
}
} // namespace H2CameraMath
