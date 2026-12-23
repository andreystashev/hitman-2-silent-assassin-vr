#include "game/player/h2_camera_math.hpp"
#include <cstdio>
#include <limits>

namespace {
bool Near(float a, float b) {
    return std::fabs(a - b) < .0001f;
}
int failures = 0;
void Check(bool ok, const char* message) {
    if (!ok) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}
} // namespace
int main() {
    const float fov[4] = {1.1f, .9f, 1.2f, .8f};
    for (const float ratio : {.5f, 1.f, 1.7f}) {
        H2CameraMath::VisibilityFrustum result;
        Check(H2CameraMath::BuildVisibilityFrustum(fov, 5.f, 40000.f, 1920, 1080, ratio, result),
              "visibility accepts valid camera");
        const float horizontal = std::tan(result.fovRadians * .5f);
        const float vertical =
            horizontal * (static_cast<float>(result.height) * result.aspect / result.width) * ratio;
        Check(Near(horizontal, 1.1f) && Near(vertical, 1.2f),
              "native scalar projection encloses all eye bounds");
        Check(result.nearUnits == 5.f && result.farUnits == 40000.f, "visibility retains depth bounds");
    }
    H2CameraMath::ProjectionFrustum extents;
    Check(H2CameraMath::BuildEyeFrustum(fov, 5.f, 40000.f, extents), "eye accepts asymmetric FOV");
    float expected[16]{};
    Check(NativeCameraMath::ApplyEyeProjection(expected, fov, 5.f, 40000.f, false),
          "reference projection builds");
    // Formulas independently transcribed from original RenderD3D.dll+1750.
    float actual[16]{};
    actual[0] = 2.f * extents.nearUnits / (extents.right - extents.left);
    actual[5] = 2.f * extents.nearUnits / (extents.top - extents.bottom);
    actual[8] = (extents.left + extents.right) / (extents.right - extents.left);
    actual[9] = (extents.bottom + extents.top) / (extents.top - extents.bottom);
    actual[10] = extents.farUnits / (extents.farUnits - extents.nearUnits);
    actual[11] = 1.f;
    actual[14] = -extents.nearUnits * extents.farUnits / (extents.farUnits - extents.nearUnits);
    for (unsigned i = 0; i < 16; ++i)
        Check(Near(actual[i], expected[i]), "native renderer matrix equals requested eye projection");
    const auto saved = extents;
    Check(!H2CameraMath::BuildEyeFrustum(fov, 5.f, 5.f, extents), "rejects reversed depth interval");
    Check(extents.left == saved.left, "invalid projection leaves output intact");
    H2CameraMath::VisibilityFrustum visibility;
    Check(!H2CameraMath::BuildVisibilityFrustum(fov, 5.f, 40000.f, 0, 1080, 1.f, visibility),
          "rejects empty viewport");
    Check(!H2CameraMath::BuildVisibilityFrustum(fov, 5.f, 40000.f, 1920, 1080, 0.f, visibility),
          "rejects zero native viewport ratio");
    const float invalid[4] = {1.f, 1.f, std::numeric_limits<float>::quiet_NaN(), 1.f};
    Check(!H2CameraMath::BuildVisibilityFrustum(invalid, 5.f, 40000.f, 1920, 1080, 1.f, visibility),
          "rejects invalid headset FOV");
    for (const float screenX : {-.5f, -.3f, 0.f, .2f, .5f})
        for (const float screenY : {-.5f, 0.f, .5f}) {
            const float screen[2] = {screenX, screenY};
            float point[3] = {0.f, 0.f, 10.f}, roundtrip[2]{};
            Check(H2CameraMath::UnprojectPoint(fov, screen, point), "unprojects UI plane");
            Check(point[2] == 10.f, "unprojection retains caller depth");
            Check(H2CameraMath::ProjectPoint(fov, point, roundtrip), "projects UI plane");
            Check(Near(roundtrip[0], screenX) && Near(roundtrip[1], screenY),
                  "asymmetric projection roundtrip retains edges");
            const float ndcX = (point[0] * expected[0] + point[2] * expected[8]) / point[2];
            const float ndcY = (point[1] * expected[5] + point[2] * expected[9]) / point[2];
            Check(Near(ndcX * .5f, screenX) && Near(-ndcY * .5f, screenY),
                  "unprojected UI matches actual eye GPU matrix");
        }
    const float behind[3] = {1.f, 2.f, -10.f}, atNearZero[3] = {1.f, 2.f, .001f};
    float behindScreen[2]{}, nearScreen[2]{};
    Check(H2CameraMath::ProjectPoint(fov, behind, behindScreen) &&
              H2CameraMath::ProjectPoint(fov, atNearZero, nearScreen) &&
              Near(behindScreen[0], nearScreen[0]) && Near(behindScreen[1], nearScreen[1]),
          "retains original H2 depth clamp");
    const float symmetric[4] = {1.1f, 1.1f, 1.2f, 1.2f};
    const float nativeInput[3] = {3.f, 2.f, 10.f};
    float nativeScreen[2]{};
    Check(H2CameraMath::ProjectPoint(symmetric, nativeInput, nativeScreen) &&
              Near(nativeScreen[0], 3.f * (.5f / 1.1f) / 10.f) &&
              Near(nativeScreen[1], -2.f * (.5f / 1.2f) / 10.f),
          "matches symmetric native CPU scalars");
    float unchanged[3] = {7.f, 8.f, 9.f};
    const float badScreen[2] = {std::numeric_limits<float>::infinity(), 0.f};
    Check(!H2CameraMath::UnprojectPoint(fov, badScreen, unchanged) && unchanged[0] == 7.f &&
              unchanged[1] == 8.f && unchanged[2] == 9.f,
          "invalid unprojection preserves complete output");
    const float leftEye[4] = {1.1f, .9f, 1.2f, .8f}, rightEye[4] = {.85f, 1.15f, .95f, 1.05f};
    for (const float pixelAspect : {2.f, 4.f / 3.f, 1.f, .5f}) {
        H2CameraMath::HudScalars hud;
        Check(H2CameraMath::BuildHudScalars(leftEye, rightEye, pixelAspect, hud),
              "HUD accepts asymmetric SDK eyes and pixel aspect");
        const float horizontal = .5f / hud.perspective;
        const float cpuVertical = horizontal / hud.scaleY;
        const float shapeVertical = horizontal / pixelAspect;
        Check(Near(hud.scaleX, 1.f) && Near(std::tan(hud.fovRadians * .5f), horizontal),
              "HUD native FOV and scalars agree");
        Check(Near(horizontal, std::min(.8f * .85f, .8f * .8f * pixelAspect)) && Near(cpuVertical, .8f * .8f),
              "HUD caps horizontal extent by both eyes and vertical pixel coverage");
        Check(shapeVertical <= .8f * .8f + .0001f, "HUD pixel geometry fits common vertical inset");
        for (const float* realEye : {leftEye, rightEye}) {
            Check(horizontal <= .8f * realEye[0] + .0001f && horizontal <= .8f * realEye[1] + .0001f &&
                      cpuVertical <= .8f * realEye[2] + .0001f && cpuVertical <= .8f * realEye[3] + .0001f,
                  "HUD rays stay inside 80 percent of every real eye bound");
            for (const float direction : {-1.f, 1.f})
                for (const float height : {cpuVertical, shapeVertical}) {
                    const float ray[3] = {direction * horizontal, direction * height, 1.f};
                    float screen[2]{};
                    Check(H2CameraMath::ProjectPoint(realEye, ray, screen) && std::fabs(screen[0]) < .5f &&
                              std::fabs(screen[1]) < .5f,
                          "common HUD corners fit actual asymmetric GPU eye projection");
                }
        }
    }
    H2CameraMath::HudScalars hud;
    Check(H2CameraMath::BuildHudScalars(leftEye, rightEye, 1.f, hud), "HUD fixture builds");
    const auto savedHud = hud;
    for (const float badAspect :
         {0.f, -1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
          std::numeric_limits<float>::denorm_min()})
        Check(!H2CameraMath::BuildHudScalars(leftEye, rightEye, badAspect, hud),
              "HUD rejects invalid or unrepresentable pixel aspect");
    Check(!H2CameraMath::BuildHudScalars(nullptr, rightEye, 1.f, hud) &&
              !H2CameraMath::BuildHudScalars(leftEye, nullptr, 1.f, hud) &&
              !H2CameraMath::BuildHudScalars(invalid, rightEye, 1.f, hud) &&
              !H2CameraMath::BuildHudScalars(leftEye, invalid, 1.f, hud),
          "HUD validates both complete eye FOVs");
    Check(hud.scaleX == savedHud.scaleX && hud.scaleY == savedHud.scaleY &&
              hud.perspective == savedHud.perspective && hud.fovRadians == savedHud.fovRadians,
          "invalid HUD arguments preserve all output fields");
    // Engine-verified sign convention (2026-10-24 review, executed against
    // the original RenderD3D): skew terms are +(l+r)/(r-l), +(t+b)/(t-b).
    // An asymmetric frustum must reproduce the engine matrix exactly; a
    // mirrored (D3DX-style) sign passes symmetric frustums unnoticed.
    {
        H2CameraMath::ProjectionFrustum frustum;
        frustum.left = -0.9f;
        frustum.right = 0.7f;
        frustum.bottom = -0.55f;
        frustum.top = 0.65f;
        frustum.nearUnits = 0.3f;
        frustum.farUnits = 150.f;
        float m[16]{};
        Check(H2CameraMath::BuildEyeProjectionMatrix(frustum, m),
              "eye projection builds from an asymmetric frustum");
        const float expected[16] = {2.f * frustum.nearUnits / (frustum.right - frustum.left),
                                    0,
                                    0,
                                    0,
                                    0,
                                    2.f * frustum.nearUnits / (frustum.top - frustum.bottom),
                                    0,
                                    0,
                                    (frustum.left + frustum.right) / (frustum.right - frustum.left),
                                    (frustum.bottom + frustum.top) / (frustum.top - frustum.bottom),
                                    frustum.farUnits / (frustum.farUnits - frustum.nearUnits),
                                    1.f,
                                    0,
                                    0,
                                    -frustum.nearUnits * frustum.farUnits /
                                        (frustum.farUnits - frustum.nearUnits),
                                    0};
        bool exact = true;
        for (unsigned k = 0; k < 16; ++k)
            if (m[k] != expected[k])
                exact = false;
        Check(exact, "eye projection matches the engine skew sign convention (+l+r/r-l)");
        // The sign of M[8] follows (l+r): this fixture skews left, the
        // review's engine case (+0.1) skewed right. Either way the mirrored
        // D3DX form must differ for an asymmetric frustum.
        Check(m[8] == (frustum.left + frustum.right) / (frustum.right - frustum.left),
              "M[8] equals the engine placement +(l+r)/(r-l)");
        Check(m[8] != -(frustum.left + frustum.right) / (frustum.right - frustum.left),
              "the mirrored D3DX skew form does not reproduce the engine");
        H2CameraMath::ProjectionFrustum bad = frustum;
        bad.nearUnits = 0.f;
        float scratch[16]{};
        Check(!H2CameraMath::BuildEyeProjectionMatrix(bad, scratch), "zero near distance is rejected");
        bad = frustum;
        bad.farUnits = bad.nearUnits;
        Check(!H2CameraMath::BuildEyeProjectionMatrix(bad, scratch), "far<=near is rejected");
        bad = frustum;
        bad.right = bad.left - 1.f;
        Check(!H2CameraMath::BuildEyeProjectionMatrix(bad, scratch),
              "reversed horizontal bounds are rejected");
        bad = frustum;
        bad.top = bad.bottom - 1.f;
        Check(!H2CameraMath::BuildEyeProjectionMatrix(bad, scratch), "reversed vertical bounds are rejected");
        Check(!H2CameraMath::BuildEyeProjectionMatrix(frustum, nullptr), "null output is rejected");
    }
    std::printf("H2 camera math: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
