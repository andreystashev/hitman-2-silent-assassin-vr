#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace H2BodyTurn {
constexpr float Pi = 3.14159265358979323846f;
constexpr std::uint32_t MaximumSampleAgeMs = 50;
inline float CountsPerRadian(float nativeMouseSpeed) {
    if (!std::isfinite(nativeMouseSpeed))
        return 0;
    return 1.f / (std::clamp(nativeMouseSpeed, .1f, 70.f) * (.04f * Pi / 180.f));
}
struct Command {
    float mouse = 0;
    bool fresh = false;
};
// Angular velocity is independent of the menu/manual-stick mouse multiplier.
// A native sample can authorize only a bounded amount of automatic movement.
// Reusing a stalled sample never keeps feeding an unbounded input queue.
class Servo {
    std::uint32_t sequence_ = 0;
    float spent_ = 0;

  public:
    void Reset() {
        sequence_ = 0;
        spent_ = 0;
    }
    Command Step(float error, std::uint32_t sampleTick, std::uint32_t sequence, std::uint32_t now,
                 float elapsedMs, float countsPerRadian, float speedScale = 2.f) {
        if (!sampleTick || !sequence || (sequence & 1u) || now - sampleTick > MaximumSampleAgeMs ||
            !std::isfinite(error) || std::fabs(error) > Pi + .001f || !std::isfinite(elapsedMs) ||
            elapsedMs < 0 || !std::isfinite(countsPerRadian) || countsPerRadian <= 0 ||
            !std::isfinite(speedScale) || speedScale <= 0) {
            Reset();
            return {};
        }
        if (sequence_ != sequence) {
            sequence_ = sequence;
            spent_ = 0;
        }
        const float stop = std::max(.018f, .55f / countsPerRadian);
        const float remaining = std::min(std::max(0.f, std::fabs(error) - stop), .6f) - spent_;
        if (remaining <= 0)
            return {0, true};
        const float maximum = std::clamp(speedScale, .25f, 4.f) * (2.f * Pi);
        const float rate = std::min(std::fabs(error) * 12.f, maximum);
        const float angle = std::min(remaining, rate * std::min(elapsedMs, 50.f) * .001f);
        spent_ += angle;
        return {std::copysign(angle * countsPerRadian, error), true};
    }
};
} // namespace H2BodyTurn
