#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace OpenGLStereoMath {
enum class Pass { World, Screen };
// A perspective matrix alone does not make a draw world geometry. Native
// screen sprites can retain that matrix while disabling depth testing.
inline Pass Classify(const float* projection, bool depthTest, bool nativeScreenPass = false) {
    if (!projection || !depthTest || nativeScreenPass)
        return Pass::Screen;
    return std::fabs(projection[11] + 1.f) < .001f && std::fabs(projection[15]) < .001f ? Pass::World
                                                                                        : Pass::Screen;
}
struct Gamma {
    std::uint8_t lut[3][256]{};
    Gamma() {
        for (unsigned c = 0; c < 3; ++c)
            for (unsigned i = 0; i < 256; ++i)
                lut[c][i] = static_cast<std::uint8_t>(i);
    }
    void Set(const std::uint16_t* ramp) {
        for (unsigned c = 0; c < 3; ++c)
            for (unsigned i = 0; i < 256; ++i)
                lut[c][i] = static_cast<std::uint8_t>((static_cast<unsigned>(ramp[c * 256 + i]) + 128) / 257);
    }
    void Apply(std::uint8_t* bgra, std::size_t pixels) const {
        for (std::size_t i = 0; i < pixels; ++i) {
            auto* p = bgra + i * 4;
            p[0] = lut[2][p[0]];
            p[1] = lut[1][p[1]];
            p[2] = lut[0][p[2]];
        }
    }
};
// Column-major OpenGL, right-handed eye space, NDC depth -1..1.
inline bool Perspective(const float* p) {
    if (!p)
        return false;
    for (unsigned i = 0; i < 16; ++i)
        if (!std::isfinite(p[i]))
            return false;
    return std::fabs(p[11] + 1.f) < .001f && std::fabs(p[15]) < .001f;
}
inline bool Projection(float* output, const float* fov, float nearPlane, float farPlane) {
    const bool infiniteFar = std::isinf(farPlane) && farPlane > 0;
    if (!output || !fov || !std::isfinite(nearPlane) || (!std::isfinite(farPlane) && !infiniteFar) ||
        nearPlane <= 0 || farPlane <= nearPlane)
        return false;
    for (unsigned i = 0; i < 4; ++i)
        if (!std::isfinite(fov[i]) || fov[i] < .05f || fov[i] > 5.f)
            return false;
    float p[16]{};
    p[0] = 2 / (fov[0] + fov[1]);
    p[5] = 2 / (fov[2] + fov[3]);
    p[8] = (fov[1] - fov[0]) / (fov[0] + fov[1]);
    p[9] = (fov[2] - fov[3]) / (fov[2] + fov[3]);
    p[10] = infiniteFar ? -1.f : -(farPlane + nearPlane) / (farPlane - nearPlane);
    p[11] = -1;
    p[14] = infiniteFar ? -2 * nearPlane : -2 * farPlane * nearPlane / (farPlane - nearPlane);
    for (float v : p)
        if (!std::isfinite(v))
            return false;
    std::memcpy(output, p, sizeof(p));
    return true;
}
inline bool ProjectionForNative(float* output, const float* fov, float nearPlane, float farPlane,
                                const float* nativeProjection) {
    if (!nativeProjection || !std::isfinite(nativeProjection[5]) ||
        !Projection(output, fov, nearPlane, farPlane))
        return false;
    // H2's modelview already negates physical Y and Z. Reverse the vertical
    // SCALE to undo that Y reflection, but keep the headset optical-centre
    // skew: it multiplies Z, whose sign is unchanged by this adjustment.
    // Flipping both mirrors asymmetric Up/Down FOV and makes roll timewarp
    // use an optical centre different from the rendered image.
    const float sign = nativeProjection[5] < 0 ? -1.f : 1.f;
    output[5] *= sign;
    return true;
}
// Camera-facing sprites can keep a perspective projection with depth testing
// disabled (reticles and the night-vision camera). Their rays still need each
// eye's optical centre. Keep the game's depth range: these sprites may sit
// closer than the world near plane. Their modelview receives no eye offset.
inline bool ScreenProjectionForNative(float* output, const float* fov, const float* nativeProjection,
                                      const float* otherFov = nullptr) {
    if (!output || !Perspective(nativeProjection) || !fov)
        return false;
    for (unsigned i = 0; i < 4; ++i)
        if (!std::isfinite(fov[i]) || fov[i] < .05f || fov[i] > 5.f)
            return false;
    float next[16];
    std::memcpy(next, nativeProjection, sizeof next);
    const float sign = nativeProjection[5] < 0 ? -1.f : 1.f;
    next[0] = 2 / (fov[0] + fov[1]);
    next[5] = sign * 2 / (fov[2] + fov[3]);
    next[8] = (fov[1] - fov[0]) / (fov[0] + fov[1]);
    next[9] = (fov[2] - fov[3]) / (fov[2] + fov[3]);
    if (otherFov) {
        for (unsigned i = 0; i < 4; ++i)
            if (!std::isfinite(otherFov[i]) || otherFov[i] < .05f || otherFov[i] > 5.f)
                return false;
        // A separate native screen-effect camera (NVG) has an authored focal
        // scale. Replacing that with the wide world FOV shrinks its mask.
        // Preserve its extent in the shared view, then account only for the
        // relative eye FOVs and optical centres, without any stereo offset.
        const float x = .5f * (fov[0] + fov[1] + otherFov[0] + otherFov[1]) / (fov[0] + fov[1]);
        const float y = .5f * (fov[2] + fov[3] + otherFov[2] + otherFov[3]) / (fov[2] + fov[3]);
        next[0] = nativeProjection[0] * x;
        next[5] = nativeProjection[5] * y;
        next[8] += nativeProjection[8] * x;
        next[9] += nativeProjection[9] * y;
    }
    std::memcpy(output, next, sizeof next);
    return true;
}
inline bool FlipBGRA(std::uint8_t* destination, const std::uint8_t* source, unsigned width, unsigned height) {
    if (!destination || !source || !width || !height || width > 8192 || height > 8192 ||
        destination == source)
        return false;
    const auto stride = std::size_t(width) * 4;
    for (unsigned y = 0; y < height; ++y)
        std::memcpy(destination + stride * y, source + stride * (height - y - 1), stride);
    return true;
}
} // namespace OpenGLStereoMath
