#include "shared/stereo_projection.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace {
int failures = 0;
const float fov[4] = {1.1f, 0.9f, 1.2f, 0.8f};
void Check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}
bool Near(float a, float b, float tolerance = 0.00001f) {
    return std::fabs(a - b) <= tolerance;
}
float Depth(const float* matrix, float z) {
    return (z * matrix[10] + matrix[14]) / z;
}
void Infinite() {
    float matrix[16];
    Check(NativeCameraMath::ApplyEyeProjection(matrix, fov, 100.f, 0.f, true), "source infinite projection");
    const float unitsPerMetre = 100.f;
    const float nearUnits = 50.f * unitsPerMetre / 1000.f;
    Check(StereoProjection::Replace(matrix, fov, nearUnits), "replace infinite projection");
    Check(Near(-matrix[14], 5.f), "50 mm near becomes 5 game units at 100 units/metre");
    Check(Near(Depth(matrix, 0.05f * unitsPerMetre), 0.f), "near plane is five centimetres");
    Check(Depth(matrix, 4.f) < 0.f && Depth(matrix, 6.f) > 0.f, "five-centimetre depth clipping");
    Check(matrix[10] == 1.f, "infinite far remains infinite");
    Check(Depth(matrix, 600.f) < 1.f && Depth(matrix, 10000.f) < 1.f,
          "geometry at six and one hundred metres remains inside far depth");
    Check(Near(matrix[8], 0.1f) && Near(matrix[9], -0.2f), "asymmetric eye projection retained");
}
void Finite() {
    float matrix[16];
    Check(NativeCameraMath::ApplyEyeProjection(matrix, fov, 500.f, 1000.f, false),
          "source finite projection");
    Check(StereoProjection::Replace(matrix, fov, 5.f), "replace finite projection");
    Check(Near(matrix[10], 1000.f / 995.f) && Near(matrix[14], -5000.f / 995.f),
          "finite far remains one thousand game units after near change");
    Check(Depth(matrix, 700.f) < 1.f, "geometry beyond old six-metre regression remains visible");
    Check(Near(Depth(matrix, 1000.f), 1.f) && Depth(matrix, 1100.f) > 1.f,
          "original finite far still clips geometry");

    // The smallest finite depth coefficient above one must stay finite.
    float huge[16]{};
    huge[0] = huge[5] = huge[11] = 1.f;
    huge[10] = std::nextafter(1.f, 2.f);
    huge[14] = -1.f;
    Check(StereoProjection::Replace(huge, fov, 1.f), "huge finite projection accepted");
    Check(huge[10] > 1.f, "next float above one is not mistaken for infinite far");
}
void Invalid() {
    float original[16];
    Check(NativeCameraMath::ApplyEyeProjection(original, fov, 100.f, 1000.f, false), "invalid tests source");
    struct InvalidField {
        unsigned index;
        float value;
    };
    const InvalidField cases[] = {{0, std::numeric_limits<float>::quiet_NaN()},
                                  {5, std::numeric_limits<float>::infinity()},
                                  {10, 0.9f},
                                  {11, -1.f},
                                  {14, 0.f},
                                  {14, 1.f},
                                  {15, 1.f}};
    for (const auto& item : cases) {
        float matrix[16], before[16];
        std::memcpy(matrix, original, sizeof matrix);
        matrix[item.index] = item.value;
        std::memcpy(before, matrix, sizeof before);
        Check(!StereoProjection::Replace(matrix, fov, 5.f), "invalid source rejected");
        Check(std::memcmp(matrix, before, sizeof matrix) == 0, "invalid source untouched");
    }
    const float nearCases[] = {0.f, -1.f, 1000.f, std::numeric_limits<float>::infinity()};
    for (float nearUnits : nearCases) {
        float matrix[16];
        std::memcpy(matrix, original, sizeof matrix);
        Check(!StereoProjection::Replace(matrix, fov, nearUnits), "invalid replacement near rejected");
        Check(std::memcmp(matrix, original, sizeof matrix) == 0, "invalid near leaves source untouched");
    }
    float matrix[16];
    std::memcpy(matrix, original, sizeof matrix);
    float invalidFov[4] = {1.f, 0.f, 1.f, 1.f};
    Check(!StereoProjection::Replace(matrix, invalidFov, 5.f), "invalid FOV rejected");
    Check(std::memcmp(matrix, original, sizeof matrix) == 0, "invalid FOV leaves source untouched");
    Check(!StereoProjection::Replace(nullptr, fov, 5.f), "null matrix rejected");
    Check(!StereoProjection::Replace(matrix, nullptr, 5.f), "null FOV rejected");
}
} // namespace

int main() {
    Infinite();
    Finite();
    Invalid();
    if (failures)
        return 1;
    std::puts("stereo projection tests passed");
    return 0;
}
