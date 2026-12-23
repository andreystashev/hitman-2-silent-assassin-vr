#pragma once
#include "native_camera_math.hpp"
#include <algorithm>
#include <cstdint>

namespace H2GaitAnchor {
using namespace NativeCameraMath;

struct Sample {
    std::uintptr_t player = 0, outfit = 0;
    std::uint32_t recenter = 0, tick = 0;
    Vec3 root{}, eyes{};
    float units = 100.f;
    bool lowered = false;
};

class Filter {
  public:
    struct Result {
        Vec3 correction{};
        bool holdHeight = false;
        float speed = 0.f;
    };

    void Reset() {
        valid = false;
        moving = false;
        speed = 0.f;
    }

    Result Update(const Sample& sample) {
        if (!sample.player || !sample.outfit || !Finite(sample.root) || !Finite(sample.eyes) ||
            !std::isfinite(sample.units) || sample.units <= 0.f) {
            Reset();
            return {};
        }
        const auto elapsed = sample.tick - last.tick;
        const auto travel = Subtract(sample.root, last.root);
        const auto change = Subtract(sample.eyes, last.eyes);
        const float units = sample.units;
        if (!valid || sample.player != last.player || sample.outfit != last.outfit ||
            sample.recenter != last.recenter || units != last.units || sample.lowered != last.lowered ||
            elapsed > 120 || Dot(travel, travel) > .60f * .60f * units * units ||
            Dot(change, change) > .27f * .27f * units * units) {
            anchor = sample.eyes;
            moving = false;
            speed = 0.f;
            last = sample;
            valid = true;
            return {};
        }
        if (elapsed) {
            const float dt = static_cast<float>(elapsed);
            const float horizontal = std::hypot(travel.x, travel.z);
            const bool displaced = horizontal > .00012f * dt * units;
            const float measured = horizontal * 1000.f / (dt * units);
            speed += (std::min(measured, 8.f) - speed) * dt / (65.f + dt);
            if (displaced)
                lastMotion = sample.tick;
            moving = displaced || (moving && sample.tick - lastMotion < 180);
            const float response = moving ? 460.f : 140.f;
            anchor = Add(anchor, Scale(Subtract(sample.eyes, anchor), dt / (response + dt)));
        }
        last = sample;
        const auto delta = Subtract(anchor, sample.eyes);
        const float heightLimit = .12f * units;
        const float lateralLimit = .025f * units;
        const Vec3 correction{std::clamp(delta.x, -lateralLimit, lateralLimit),
                              std::clamp(delta.y, -heightLimit, heightLimit), 0.f};
        return {correction, moving || Dot(correction, correction) > .000001f * units * units, speed};
    }

  private:
    Sample last{};
    Vec3 anchor{};
    std::uint32_t lastMotion = 0;
    float speed = 0.f;
    bool valid = false, moving = false;
};
} // namespace H2GaitAnchor
