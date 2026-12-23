#pragma once

#include "game/player/native_camera_math.hpp"

#include <cmath>
#include <limits>

namespace StereoProjection {

// Replace only a conventional D3D left-handed perspective projection. Input
// and nearUnits are in the same game units; callers convert millimetres with
// nearMm * unitsPerMetre / 1000. Retain the engine's finite or infinite far
// plane instead of introducing an unrelated fixed visibility distance.
// Failure leaves the entire input matrix untouched.
inline bool Replace(float matrix[16], const float fov[4], float nearUnits) {
    if (!matrix)
        return false;
    for (unsigned element = 0; element < 16; ++element)
        if (!std::isfinite(matrix[element]))
            return false;
    if (std::fabs(matrix[11] - 1.f) > 0.00001f || std::fabs(matrix[15]) > 0.00001f || matrix[14] >= 0.f ||
        matrix[10] < 1.f)
        return false;

    // A large finite far plane can produce the next float above 1. Do not
    // collapse it to infinity with a depth-coefficient epsilon comparison.
    const bool infiniteFar = matrix[10] == 1.f;
    float farUnits = std::numeric_limits<float>::infinity();
    if (!infiniteFar) {
        const double recovered = static_cast<double>(matrix[14]) / (1.0 - static_cast<double>(matrix[10]));
        if (!std::isfinite(recovered) || recovered > std::numeric_limits<float>::max())
            return false;
        farUnits = static_cast<float>(recovered);
    }
    return NativeCameraMath::ApplyEyeProjection(matrix, fov, nearUnits, farUnits, infiniteFar);
}

} // namespace StereoProjection
