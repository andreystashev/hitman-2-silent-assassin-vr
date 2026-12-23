#include "render/d3d8_timing.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
namespace {
unsigned checks = 0;
void Check(bool value, const char* message) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
} // namespace
int main() {
    using namespace D3D8Timing;
    Sample sample;
    Check(MeanMs(sample.copyRects) == 0 && RateHz(sample.presentInterval) == 0,
          "empty interval is safe and reports no rate");
    sample.copyRects.Add(1200);
    sample.copyRects.Add(1800, false);
    sample.lockRect.Add(400);
    sample.publish.Add(2400);
    sample.present.Add(1000, false);
    sample.presentInterval.Add(16667);
    sample.presentInterval.Add(16667);
    Check(sample.copyRects.calls == 2 && sample.copyRects.failures == 1 &&
              std::fabs(MeanMs(sample.copyRects) - 1.5) < .0001,
          "CopyRects measures successes and failures together");
    Check(std::fabs(RateHz(sample.presentInterval) - 59.9988) < .01,
          "Present rate uses consecutive entry intervals");
    const auto previous = sample;
    sample.copyRects.Add(700);
    sample.present.Add(2300);
    sample.presentInterval.Add(20000);
    const auto window = Since(sample, previous);
    Check(window.copyRects.calls == 1 && window.copyRects.failures == 0 &&
              std::fabs(MeanMs(window.copyRects) - .7) < .0001,
          "window excludes earlier captures");
    Check(window.lockRect.calls == 0 && MeanMs(window.lockRect) == 0 && window.present.calls == 1 &&
              window.present.failures == 0,
          "idle and failure counters do not leak between windows");
    Check(std::fabs(RateHz(window.presentInterval) - 50) < .0001,
          "interval rate reflects current window rather than lifetime");
    Sample reset;
    reset.copyRects.Add(40, false);
    const auto restarted = Since(reset, sample);
    Check(restarted.copyRects.calls == 1 && restarted.copyRects.microseconds == 40 &&
              restarted.copyRects.failures == 1,
          "reset counters never unsigned-wrap");
    std::printf("D3D8 capture timing: %u checks passed.\n", checks);
}
