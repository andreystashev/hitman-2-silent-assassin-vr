#pragma once
#include <cstdint>

// CPU wall-time measurements, never a claim of GPU execution time. The
// CopyRects/LockRect calls can include waits for prior GPU work.
namespace D3D8Timing {
struct Counter {
    std::uint64_t microseconds = 0, calls = 0, failures = 0;
    void Add(std::uint64_t elapsed, bool success = true) {
        microseconds += elapsed;
        ++calls;
        if (!success)
            ++failures;
    }
};
struct Sample {
    Counter copyRects, lockRect, publish, present, presentInterval;
};
inline Counter Since(const Counter& current, const Counter& previous) {
    // Handle instrumentation reset without wrapping to huge durations.
    if (current.microseconds < previous.microseconds || current.calls < previous.calls ||
        current.failures < previous.failures)
        return current;
    return {current.microseconds - previous.microseconds, current.calls - previous.calls,
            current.failures - previous.failures};
}
inline Sample Since(const Sample& current, const Sample& previous) {
    return {Since(current.copyRects, previous.copyRects), Since(current.lockRect, previous.lockRect),
            Since(current.publish, previous.publish), Since(current.present, previous.present),
            Since(current.presentInterval, previous.presentInterval)};
}
inline double MeanMs(const Counter& counter) {
    return counter.calls ? double(counter.microseconds) / (double(counter.calls) * 1000.0) : 0.0;
}
inline double RateHz(const Counter& intervals) {
    return intervals.microseconds ? double(intervals.calls) * 1000000.0 / double(intervals.microseconds)
                                  : 0.0;
}
} // namespace D3D8Timing
