#pragma once
#include "game/player/native_camera_math.hpp"
#include <cmath>

namespace H2GLSkinView {
using namespace NativeCameraMath;
// The candidate GL modelview must map the verified player-root model into the
// tracked central camera. RenderOpenGL+33F0 negates both Y and Z when it
// writes glLoadMatrixf; the native projection separately inverts Y again.
inline bool MainView(const float* matrix, const CameraPose& eye, const CameraPose& root) {
    if (!matrix || !ValidatePose(eye, .05f) || !ValidatePose(root, .05f))
        return false;
    const Vec3 basis[] = {root.basis.right, root.basis.up, root.basis.forward};
    const Vec3 delta = Subtract(root.position, eye.position);
    const Vec3 columns[] = {basis[0], basis[1], basis[2], delta};
    for (unsigned column = 0; column < 4; ++column) {
        const float expected[] = {Dot(columns[column], eye.basis.right), -Dot(columns[column], eye.basis.up),
                                  -Dot(columns[column], eye.basis.forward), column == 3 ? 1.f : 0.f};
        for (unsigned row = 0; row < 4; ++row) {
            const auto actual = matrix[column * 4 + row];
            const float tolerance = column == 3 ? .25f : .005f;
            if (!std::isfinite(actual) || std::fabs(actual - expected[row]) > tolerance)
                return false;
        }
    }
    return true;
}
} // namespace H2GLSkinView
