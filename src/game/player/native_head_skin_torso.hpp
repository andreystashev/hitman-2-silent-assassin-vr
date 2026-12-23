#pragma once
#include "native_head_skin_math.hpp"
#include <algorithm>
#include <array>
#include <initializer_list>

// Native FPS animation pitches the chest toward the mouse-controlled view.
// VR has independent head pitch. The skin pass and the suit tie share this
// correction while the original bones, arms and eye anchors stay intact.
namespace NativeHeadSkinTorso {
using namespace NativeHeadSkinMath;
inline Vec3 Transform(const Matrix& m, Vec3 v) {
    return {m.values[0] * v.x + m.values[1] * v.y + m.values[2] * v.z,
            m.values[4] * v.x + m.values[5] * v.y + m.values[6] * v.z,
            m.values[8] * v.x + m.values[9] * v.y + m.values[10] * v.z};
}
inline bool UprightRotation(const Matrix& source, Matrix& output, float& angle, float limit = .61f) {
    if (!std::isfinite(limit) || limit <= 0.f || limit > .61f)
        return false;
    // Skin rotations are proper Cartesian matrices, unlike cumulative F/U/R.
    // Reject scale/shear instead of undoing an outfit's deliberate shape.
    const Vec3 x = {source.values[0], source.values[4], source.values[8]};
    const Vec3 y = {source.values[1], source.values[5], source.values[9]};
    const Vec3 z = {source.values[2], source.values[6], source.values[10]};
    for (Vec3 axis : {x, y, z})
        if (!Finite(axis) || std::fabs(Dot(axis, axis) - 1) > .025f)
            return false;
    if (std::fabs(Dot(x, y)) > .025f || std::fabs(Dot(x, z)) > .025f || std::fabs(Dot(y, z)) > .025f ||
        Dot(Cross(x, y), z) < .975f)
        return false;
    const float horizontal = std::hypot(z.x, z.z);
    if (horizontal < .01f)
        return false;
    const float s = z.x / horizontal, c = z.z / horizontal;
    const Matrix yaw = {{c, 0, s, 0, 0, 1, 0, 0, -s, 0, c, 0}};
    Matrix correction;
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned col = 0; col < 3; ++col)
            for (unsigned k = 0; k < 3; ++k)
                correction.values[row * 4 + col] += yaw.values[row * 4 + k] * source.values[col * 4 + k];
    const float cosine = std::clamp(
        (correction.values[0] + correction.values[5] + correction.values[10] - 1) * .5f, -1.f, 1.f);
    const float requested = std::acos(cosine);
    if (!std::isfinite(requested))
        return false;
    const float nextAngle = std::min(requested, limit);
    // A hard rejection at 35 degrees made the entire chest jump back to its
    // native bent pose on one eye while the other eye retained correction.
    // Saturate the SAME rigid correction continuously instead. Authored action
    // cameras already bypass this filter; no original bone is modified.
    if (requested > limit) {
        const float denominator = 2.f * std::sin(requested);
        if (std::fabs(denominator) < .001f)
            return false;
        const Vec3 axis = {(correction.values[9] - correction.values[6]) / denominator,
                           (correction.values[2] - correction.values[8]) / denominator,
                           (correction.values[4] - correction.values[1]) / denominator};
        const float c0 = std::cos(nextAngle), s0 = std::sin(nextAngle), t = 1 - c0;
        correction = {{t * axis.x * axis.x + c0, t * axis.x * axis.y - s0 * axis.z,
                       t * axis.x * axis.z + s0 * axis.y, 0, t * axis.x * axis.y + s0 * axis.z,
                       t * axis.y * axis.y + c0, t * axis.y * axis.z - s0 * axis.x, 0,
                       t * axis.x * axis.z - s0 * axis.y, t * axis.y * axis.z + s0 * axis.x,
                       t * axis.z * axis.z + c0, 0}};
    }
    output = correction;
    angle = nextAngle;
    return true;
}
inline Vec3 NeckRetraction(Vec3 neck, Vec3 standingNeck, Vec3 standingEyes, Vec3 standingHead, float units) {
    const auto face = Subtract(standingEyes, standingHead);
    const auto length = std::hypot(face.x, face.z);
    if (!Finite(neck) || !Finite(standingNeck) || !std::isfinite(length) || !std::isfinite(units) ||
        units <= 0 || length < .005f * units || length > .30f * units)
        return {};
    const Vec3 forward{face.x / length, 0, face.z / length};
    const auto advance = Dot(Subtract(neck, standingNeck), forward) / units;
    const auto excess = std::max(0.f, advance - .035f);
    const auto retract = std::min(.20f, excess * excess / (excess + .012f));
    return Scale(forward, -retract * units);
}
// Apply the same neutral neck-to-eye relationship as the tracked arms.
// Retain authored height changes beyond the small gait correction.
inline Vec3 CollarOffset(Vec3 neck, Vec3 standingNeck, Vec3 stance, float units, Vec3 fallback) {
    if (!Finite(neck) || !Finite(standingNeck) || !Finite(stance) || !std::isfinite(units) || units <= 0.f ||
        std::hypot(stance.x, stance.z) > .75f * units || std::fabs(stance.y) > 1.2f * units)
        return fallback;
    auto delta = Subtract(Add(standingNeck, stance), neck);
    delta.y = std::clamp(delta.y, -.055f * units, .055f * units);
    if (std::hypot(delta.x, delta.z) > .4f * units)
        return fallback;
    return delta;
}
inline bool Upright(Matrix* palette, unsigned count, const Definition* definitions, unsigned upper,
                    unsigned neck, Vec3 pivot, float& angle, float limit = .61f, Vec3 retraction = {}) {
    if (!palette || !definitions || count > MaximumBones || upper == 0 || upper >= count || neck >= count ||
        definitions[neck].parent != upper || std::memcmp(definitions[upper].name, "SPINE_1", 8) ||
        std::memcmp(definitions[neck].name, "NECK", 5) || !Finite(pivot))
        return false;
    Matrix correction;
    float nextAngle = 0;
    if (!UprightRotation(palette[upper], correction, nextAngle, limit))
        return false;
    Matrix next[2];
    const unsigned selected[2] = {upper, neck};
    for (unsigned at = 0; at < 2; ++at) {
        const Matrix& old = palette[selected[at]];
        for (float value : old.values)
            if (!std::isfinite(value))
                return false;
        for (unsigned row = 0; row < 3; ++row)
            for (unsigned col = 0; col < 3; ++col)
                for (unsigned k = 0; k < 3; ++k)
                    next[at].values[row * 4 + col] +=
                        correction.values[row * 4 + k] * old.values[k * 4 + col];
        const Vec3 oldTranslation = {old.values[3], old.values[7], old.values[11]};
        const Vec3 translated =
            Add(Add(pivot, retraction), Transform(correction, Subtract(oldTranslation, pivot)));
        next[at].values[3] = translated.x;
        next[at].values[7] = translated.y;
        next[at].values[11] = translated.z;
    }
    // Shared rigid correction at a fixed neck preserves its weighted collar.
    palette[upper] = next[0];
    palette[neck] = next[1];
    angle = nextAngle;
    return true;
}
inline Vec3 PoseRotation(const Basis& standing, const Basis& posed, Vec3 v) {
    return Add(Add(Scale(posed.right, Dot(standing.right, v)), Scale(posed.up, Dot(standing.up, v))),
               Scale(posed.forward, Dot(standing.forward, v)));
}
inline bool AttachmentCorrection(const CameraPose& standingChest, const CameraPose& chest, Vec3 pivot,
                                 CameraPose& local, Vec3 retraction = {}) {
    if (!ValidatePose(standingChest, .05f) || !ValidatePose(chest, .05f) || !Finite(pivot))
        return false;
    const auto skin = [&](Vec3 v) { return PoseRotation(standingChest.basis, chest.basis, v); };
    const auto x = skin({1, 0, 0}), y = skin({0, 1, 0}), z = skin({0, 0, 1});
    const Matrix source = {{x.x, y.x, z.x, 0, x.y, y.y, z.y, 0, x.z, y.z, z.z, 0}};
    Matrix rotation;
    float angle = 0;
    if (!UprightRotation(source, rotation, angle))
        return false;
    const auto position = Subtract(Add(pivot, retraction), Transform(rotation, pivot));
    CameraPose corrected{
        {Transform(rotation, {0, 0, 1}), Transform(rotation, {0, 1, 0}), Transform(rotation, {1, 0, 0})},
        position};
    if (!ValidatePose(corrected, .05f))
        return false;
    local = corrected;
    return true;
}
using SuitTieVertices = std::array<Vec3, 23>;
inline bool FitSuitTie(SuitTieVertices& positions) {
    for (const auto& v : positions)
        if (!Finite(v) || std::fabs(v.x) > 80.f || std::fabs(v.y) > 30.f || std::fabs(v.z) > 80.f)
            return false;
    // The authored mesh stores the free blade first, then the fixed collar pins.
    // Bring the tip in and clear the folds at the middle and immediately below the knot.
    const auto blend = [](float a, float b, float t) { return a + (b - a) * std::clamp(t, 0.f, 1.f); };
    for (unsigned i = 0; i < 13; ++i) {
        auto& v = positions[i];
        if (v.x < 19.f)
            v.z += blend(-2.f, 1.2f, (v.x + 8.f) / 27.f);
        else if (v.x < 27.f)
            v.z += blend(1.2f, 1.8f, (v.x - 19.f) / 8.f);
        else
            v.z += blend(1.8f, 0.f, (v.x - 27.f) / 4.5f);
    }
    return true;
}
} // namespace NativeHeadSkinTorso
