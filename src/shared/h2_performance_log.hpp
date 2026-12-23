#pragma once
#include <array>
#include <cstdint>

// Status-thread sampling only. Durations are CPU wall time, including any
// driver waits; they do not measure GPU execution. Inclusive scopes overlap.
namespace H2Performance {
enum Count : unsigned {
    Presents,
    CapturedEyes,
    SceneEyes,
    StereoPairs,
    Panels,
    HostSubmits,
    Draws,
    Replayed,
    Failures,
    Rejected,
    CountSize
};
inline const char* CountName(unsigned index) {
    constexpr const char* names[] = {"presents",    "capturedEyes", "sceneEyes", "stereoPairs", "panels",
                                     "hostSubmits", "draws",        "replayed",  "failures",    "rejected"};
    return names[index];
}
enum Timing : unsigned {
    GlOriginalDraw,
    GlReplay,
    GlReadback,
    GlTransform,
    GlPublish,
    GlCapture,
    GlPresent,
    GlGame,
    GlFrameInterval,
    D3dCopy,
    D3dLock,
    D3dPublish,
    D3dPresent,
    D3dFrameInterval,
    TimingSize
};
inline const char* TimingName(unsigned index) {
    constexpr const char* names[] = {"glOriginalDraw",  "glReplay",        "glReadback", "glTransform",
                                     "glPublish",       "glCapture",       "glPresent",  "glGame",
                                     "glFrameInterval", "d3dCopy",         "d3dLock",    "d3dPublish",
                                     "d3dPresent",      "d3dFrameInterval"};
    return names[index];
}
struct Metric {
    std::uint64_t calls = 0, totalUs = 0, maxLifetimeUs = 0, lastUs = 0, slow = 0;
};
struct Snapshot {
    std::uint64_t tickMs = 0;
    long context = 0;
    unsigned width = 0, height = 0, optic = 0;
    bool openGl = false, focused = false, ready = false, nightvision = false;
    std::array<std::uint64_t, CountSize> counts{};
    std::array<Metric, TimingSize> timings{};
};
struct Window {
    std::uint64_t dtMs = 0;
    bool baseline = true, transition = false, counterReset = false;
    std::array<std::uint64_t, CountSize> counts{};
    std::array<Metric, TimingSize> timings{};
};
inline double Rate(std::uint64_t count, std::uint64_t dtMs) {
    return dtMs ? 1000.0 * double(count) / double(dtMs) : 0;
}
inline double MeanMs(const Metric& metric) {
    return metric.calls ? double(metric.totalUs) / (1000.0 * double(metric.calls)) : 0;
}
inline double MsPerPresent(const Metric& metric, std::uint64_t presents) {
    return presents ? double(metric.totalUs) / (1000.0 * double(presents)) : 0;
}
class Sampler {
    Snapshot previous{};
    bool valid = false;

  public:
    Window Take(const Snapshot& now) {
        Window result;
        if (valid && now.tickMs > previous.tickMs) {
            result.baseline = false;
            result.dtMs = now.tickMs - previous.tickMs;
            result.transition = now.context != previous.context || now.ready != previous.ready ||
                                now.focused != previous.focused || now.openGl != previous.openGl ||
                                now.width != previous.width || now.height != previous.height ||
                                now.optic != previous.optic || now.nightvision != previous.nightvision;
            const auto difference = [&](std::uint64_t value, std::uint64_t before) {
                if (value < before) {
                    result.counterReset = true;
                    return value;
                }
                return value - before;
            };
            for (unsigned i = 0; i < CountSize; ++i)
                result.counts[i] = difference(now.counts[i], previous.counts[i]);
            for (unsigned i = 0; i < TimingSize; ++i) {
                const auto& current = now.timings[i];
                const auto& before = previous.timings[i];
                auto& out = result.timings[i];
                out.calls = difference(current.calls, before.calls);
                out.totalUs = difference(current.totalUs, before.totalUs);
                out.slow = difference(current.slow, before.slow);
                out.maxLifetimeUs = current.maxLifetimeUs;
                out.lastUs = current.lastUs;
            }
        }
        previous = now;
        valid = true;
        return result;
    }
};
// Count completed D3D stereo captures rather than estimating pairs by halving
// the eye count. Failed/dropped halves and duplicate right eyes aren't pairs.
class PairCounter {
    std::uint64_t leftPair = 0;
    bool pending = false;

  public:
    void Reset() { pending = false; }
    bool Published(unsigned eye, std::uint64_t pair) {
        if (eye == 0) {
            leftPair = pair;
            pending = true;
            return false;
        }
        const bool complete = eye == 1 && pending && leftPair == pair;
        pending = false;
        return complete;
    }
};
} // namespace H2Performance
