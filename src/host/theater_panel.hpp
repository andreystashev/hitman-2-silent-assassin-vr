#pragma once
#include <cmath>
#include <cstdint>

// Tracking-space placement for the map and native inventory. The compositor
// places menus and movies directly in view space.
namespace TheaterPanel {
struct Pose {
    float orientation[4]{0, 0, 0, 1}, position[3]{};
};
inline bool InventoryWrist(const float (&hand)[3], const Pose& head, Pose& result) {
    const float x = hand[0] - head.position[0], y = hand[1] + .16f - head.position[1],
                z = hand[2] - head.position[2];
    const float distanceSquared = x * x + y * y + z * z;
    if (!std::isfinite(distanceSquared) || distanceSquared < .24f * .24f || distanceSquared > 1.20f * 1.20f)
        return false;
    const float horizontal = std::hypot(x, z);
    if (horizontal < .13f)
        return false;
    // This is an upright tracking-space quad. Its local +Z points toward
    // the viewer, independently of the controller's roll and grip pose.
    const float yaw = .5f * std::atan2(-x, -z);
    const float pitch = .5f * std::atan2(y, horizontal);
    result = {{std::cos(yaw) * std::sin(pitch), std::sin(yaw) * std::cos(pitch),
               -std::sin(yaw) * std::sin(pitch), std::cos(yaw) * std::cos(pitch)},
              {hand[0], hand[1] + .16f, hand[2]}};
    return true;
}
struct Anchor {
    Pose head{}, screen{};
    bool tracked = false, anchored = false;
    std::uint32_t epoch = 0;
    int context = -1;
    void Reset() { anchored = false; }
    void Update(const Pose& sample, bool valid, std::uint32_t originEpoch, int inputContext) {
        if (epoch != originEpoch || context != inputContext) {
            Reset();
            epoch = originEpoch;
            context = inputContext;
        }
        const auto& q = sample.orientation;
        const auto& p = sample.position;
        const float length = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
        tracked = valid && std::isfinite(length) && length > .9f && length < 1.1f && std::isfinite(p[0]) &&
                  std::isfinite(p[1]) && std::isfinite(p[2]);
        if (tracked)
            head = sample;
    }
    bool Locate(float distance, Pose& result) {
        if (!std::isfinite(distance) || distance <= 0)
            return false;
        if (!anchored) {
            if (!tracked)
                return false;
            const auto& q = head.orientation;
            const float x = 2.f * (q[0] * q[2] + q[3] * q[1]);
            const float z = 1.f - 2.f * (q[0] * q[0] + q[1] * q[1]);
            // At near-vertical gaze there is no reliable horizontal heading.
            if (x * x + z * z < .01f)
                return false;
            const float yaw = std::atan2(x, z);
            screen = {};
            screen.orientation[1] = std::sin(yaw * .5f);
            screen.orientation[3] = std::cos(yaw * .5f);
            screen.position[0] = head.position[0] - std::sin(yaw) * distance;
            screen.position[1] = head.position[1];
            screen.position[2] = head.position[2] - std::cos(yaw) * distance;
            anchored = true;
        }
        result = screen;
        return true;
    }
};
} // namespace TheaterPanel
