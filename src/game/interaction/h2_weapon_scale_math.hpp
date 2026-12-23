#pragma once
#include "game/player/native_camera_math.hpp"
#include <cmath>

// Pure affine calculations. F/U/R storage is native H2 layout: right*x +
// up*y + forward*z. Scaled draw matrices are not rigid camera poses.
namespace H2WeaponScaleMath {
using namespace NativeCameraMath;
inline bool ValidScale(float s) {
    return std::isfinite(s) && s >= .01f && s <= 100.f;
}
inline bool Bounded(Vec3 v) {
    return Finite(v) && std::fabs(v.x) <= 1e7f && std::fabs(v.y) <= 1e7f && std::fabs(v.z) <= 1e7f;
}
inline bool ScalePoint(Vec3 pivot, Vec3 point, float s, Vec3& out) {
    if (!ValidScale(s) || !Bounded(pivot) || !Bounded(point))
        return false;
    const Vec3 result = Add(pivot, Scale(Subtract(point, pivot), s));
    if (!Bounded(result))
        return false;
    out = result;
    return true;
}
inline bool ScaleLocal(Vec3 point, float s, Vec3& out) {
    if (!ValidScale(s) || !Bounded(point))
        return false;
    const Vec3 result = Scale(point, s);
    if (!Bounded(result))
        return false;
    out = result;
    return true;
}
inline Vec3 Transform(const Basis& b, Vec3 p) {
    return Add(Add(Scale(b.right, p.x), Scale(b.up, p.y)), Scale(b.forward, p.z));
}
// Full 3x3 inverse, including mirrored, scaled and sheared bases. Reject
// near-singular inputs relative to axis lengths, not merely tiny determinant.
inline bool Inverse(const Basis& b, Vec3 v, Vec3& out) {
    if (!Bounded(b.right) || !Bounded(b.up) || !Bounded(b.forward) || !Bounded(v))
        return false;
    const auto& r = b.right;
    const auto& u = b.up;
    const auto& f = b.forward;
    const double a = r.x, d = r.y, g = r.z, c = f.x, e = u.y, h = u.z, bb = u.x, ff = f.y, j = f.z;
    const double crx = e * j - ff * h, cry = ff * g - d * j, crz = d * h - e * g;
    const double det = a * crx + bb * cry + c * crz;
    const double nr = std::sqrt(a * a + d * d + g * g), nu = std::sqrt(bb * bb + e * e + h * h),
                 nf = std::sqrt(c * c + ff * ff + j * j);
    if (!std::isfinite(det) || !std::isfinite(nr) || !std::isfinite(nu) || !std::isfinite(nf) || nr < 1e-5 ||
        nu < 1e-5 || nf < 1e-5 || nr > 1e4 || nu > 1e4 || nf > 1e4 || std::fabs(det) < 1e-5 * nr * nu * nf)
        return false;
    const double x = (v.x * crx + v.y * (c * h - bb * j) + v.z * (bb * ff - c * e)) / det;
    const double y = (v.x * cry + v.y * (a * j - c * g) + v.z * (c * d - a * ff)) / det;
    const double z = (v.x * crz + v.y * (bb * g - a * h) + v.z * (a * e - bb * d)) / det;
    const Vec3 result{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
    if (!Bounded(result))
        return false;
    out = result;
    return true;
}
inline bool ValidBasis(const Basis& b) {
    Vec3 ignored;
    return Inverse(b, {}, ignored);
}
// C maps child coordinates into weapon-local coordinates. D is the actual
// renderer matrix for the same child. marker is the common hand pivot in
// weapon-local coordinates. No world/modelview assumption is made.
inline bool ScaleDraw(const CameraPose& draw, const CameraPose& child, Vec3 marker, float s,
                      CameraPose& out) {
    if (!ValidScale(s) || !Bounded(draw.position) || !Bounded(child.position) || !Bounded(marker) ||
        !ValidBasis(draw.basis))
        return false;
    Vec3 childPivot;
    if (!Inverse(child.basis, Subtract(marker, child.position), childPivot))
        return false;
    const Vec3 drawPivot = Add(draw.position, Transform(draw.basis, childPivot));
    CameraPose result;
    result.basis = {Scale(draw.basis.forward, s), Scale(draw.basis.up, s), Scale(draw.basis.right, s)};
    if (!ScalePoint(drawPivot, draw.position, s, result.position) || !ValidBasis(result.basis))
        return false;
    out = result;
    return true;
}
// Draw contains the currently evaluated native part pose. Applying a common
// root change preserves any animation that lives only in the renderer draw.
inline bool RemountDraw(const CameraPose& draw, const CameraPose& nativeRoot, const CameraPose& heldRoot,
                        float scale, CameraPose& out) {
    if (!ValidScale(scale) || !Bounded(draw.position) || !Bounded(nativeRoot.position) ||
        !Bounded(heldRoot.position) || !ValidBasis(draw.basis) || !ValidatePose(nativeRoot, .05f) ||
        !ValidatePose(heldRoot, .05f))
        return false;
    const auto move = [&](Vec3 native, Vec3& target) {
        Vec3 local;
        if (!Inverse(nativeRoot.basis, native, local))
            return false;
        target = Transform(heldRoot.basis, Scale(local, scale));
        return Bounded(target);
    };
    CameraPose pose;
    if (!move(draw.basis.forward, pose.basis.forward) || !move(draw.basis.up, pose.basis.up) ||
        !move(draw.basis.right, pose.basis.right) ||
        !move(Subtract(draw.position, nativeRoot.position), pose.position))
        return false;
    pose.position = Add(heldRoot.position, pose.position);
    if (!Bounded(pose.position) || !ValidBasis(pose.basis))
        return false;
    out = pose;
    return true;
}
inline bool DrawRoot(const CameraPose& draw, const CameraPose& child, CameraPose& out) {
    CameraPose root;
    const auto axis = [&](Vec3 rootAxis, Vec3& drawAxis) {
        Vec3 part;
        if (!Inverse(child.basis, rootAxis, part))
            return false;
        drawAxis = Transform(draw.basis, part);
        return true;
    };
    if (!ValidBasis(draw.basis) || !axis({0, 0, 1}, root.basis.forward) || !axis({0, 1, 0}, root.basis.up) ||
        !axis({1, 0, 0}, root.basis.right))
        return false;
    root.position = Subtract(draw.position, Transform(root.basis, child.position));
    if (!ValidatePose(root, .05f) || !Bounded(root.position))
        return false;
    out = root;
    return true;
}
inline bool FitBreechDraw(const CameraPose& draw, const CameraPose& child, const CameraPose& nativeView,
                          const CameraPose& heldView, float units, CameraPose& out) {
    CameraPose source;
    if (!DrawRoot(draw, child, source) || !ValidatePose(nativeView, .05f) || !(units > 0.f))
        return false;
    // Other passes (especially shadows) can submit the same part with a
    // different view. Only correct a nearby first-person attachment.
    const auto delta = Subtract(source.position, nativeView.position);
    const float limit = .10f * units;
    return Dot(delta, delta) < limit * limit && Dot(source.basis.forward, nativeView.basis.forward) > .98f &&
           Dot(source.basis.up, nativeView.basis.up) > .98f &&
           Dot(source.basis.right, nativeView.basis.right) > .98f &&
           RemountDraw(draw, source, heldView, 1.f, out);
}
inline bool ReplaceChildPose(const CameraPose& draw, const CameraPose& child, const CameraPose& replacement,
                             CameraPose& out) {
    const auto map = [&](Vec3 axis, Vec3& result) {
        Vec3 local;
        if (!Inverse(child.basis, axis, local))
            return false;
        result = Transform(draw.basis, local);
        return Bounded(result);
    };
    CameraPose next;
    if (!map(replacement.basis.forward, next.basis.forward) || !map(replacement.basis.up, next.basis.up) ||
        !map(replacement.basis.right, next.basis.right) ||
        !map(Subtract(replacement.position, child.position), next.position))
        return false;
    next.position = Add(draw.position, next.position);
    if (!Bounded(next.position) || !ValidBasis(next.basis))
        return false;
    out = next;
    return true;
}
} // namespace H2WeaponScaleMath
