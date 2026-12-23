#include "shared/h2_performance_log.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
namespace {
unsigned checks = 0;
void Check(bool value, const char* label) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
} // namespace
int main() {
    using namespace H2Performance;
    Sampler sampler;
    Snapshot first;
    first.tickMs = 10000;
    first.context = 2;
    first.ready = first.focused = true;
    first.width = 1600;
    first.height = 1200;
    first.counts[Presents] = 1000;
    first.counts[SceneEyes] = 2000;
    first.counts[StereoPairs] = 1000;
    first.counts[HostSubmits] = 9000;
    first.timings[GlReplay] = {500000, 1000000, 900, 8, 0};
    const auto baseline = sampler.Take(first);
    Check(baseline.baseline && baseline.dtMs == 0 && baseline.counts[Presents] == 0,
          "first row doesn't label lifetime totals as an interval");
    auto second = first;
    second.tickMs += 2000;
    second.counts[Presents] += 80;
    second.counts[SceneEyes] += 160;
    second.counts[StereoPairs] += 80;
    second.counts[HostSubmits] += 180;
    second.timings[GlReplay].calls += 10000;
    second.timings[GlReplay].totalUs += 240000;
    second.timings[GlReplay].maxLifetimeUs = 1000;
    auto window = sampler.Take(second);
    Check(!window.baseline && !window.transition && !window.counterReset && window.dtMs == 2000,
          "steady comparable two-second interval");
    Check(Rate(window.counts[Presents], window.dtMs) == 40 &&
              Rate(window.counts[StereoPairs], window.dtMs) == 40 &&
              Rate(window.counts[HostSubmits], window.dtMs) == 90,
          "game pairs remain distinct from compositor submissions");
    Check(std::fabs(MeanMs(window.timings[GlReplay]) - .024) < 1e-12 &&
              MsPerPresent(window.timings[GlReplay], window.counts[Presents]) == 3,
          "per-draw mean and per-frame budget are different denominators");
    Check(window.timings[GlReplay].maxLifetimeUs == 1000, "maximum explicitly remains lifetime maximum");
    auto menu = second;
    menu.tickMs += 1000;
    menu.context = 1;
    menu.counts[Presents] += 50;
    window = sampler.Take(menu);
    Check(window.transition && window.counts[Presents] == 50,
          "menu transition is marked rather than pooled as gameplay");
    menu.tickMs += 1000;
    menu.ready = false;
    menu.counts[HostSubmits] = 0;
    window = sampler.Take(menu);
    Check(window.transition && window.counterReset && window.counts[HostSubmits] == 0,
          "host restart cannot underflow submission rate");
    menu.tickMs += 1000;
    menu.timings[GlReplay] = {1, 10, 10, 10, 0};
    window = sampler.Take(menu);
    Check(window.counterReset && window.timings[GlReplay].calls == 1 &&
              window.timings[GlReplay].totalUs == 10,
          "instrumentation reset cannot wrap timing totals");
    Check(Rate(100, 0) == 0 && MeanMs({}) == 0 && MsPerPresent({}, 0) == 0,
          "empty intervals never emit NaN or infinity");
    Check(sampler.Take(menu).baseline, "duplicate tick rebases instead of dividing by zero");
    PairCounter pairs;
    Check(!pairs.Published(1, 1), "right-only capture isn't a pair");
    Check(!pairs.Published(0, 2) && pairs.Published(1, 2), "matching successful halves form one pair");
    Check(!pairs.Published(1, 2), "duplicate right capture doesn't count twice");
    Check(!pairs.Published(0, 3) && !pairs.Published(1, 4), "different pairs never join");
    std::printf("H2 performance interval sampling: %u checks PASS\n", checks);
}
