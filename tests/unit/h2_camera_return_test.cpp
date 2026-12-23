#include "game/player/h2_view_policy.hpp"
#include <cstdio>
#include <cstdlib>
using namespace H2ViewPolicy;
unsigned checks = 0;
void Check(bool b, const char* s) {
    ++checks;
    if (!b) {
        std::fprintf(stderr, "FAIL: %s\n", s);
        std::exit(1);
    }
}
int main() {
    const std::array<std::uint32_t, 3> original{{3, 0, 0}};
    const std::array<std::uint32_t, 5> double3{{3, 3, 1, 3, 3}}, triple3{{3, 3, 3, 1, 3}},
        duplicated{{3, 3, 1, 1, 3}}, lost{{3, 3, 3, 3, 3}}, fp{{1, 3, 3, 3, 3}};
    Check(OwnedFirstPersonDepth(double3, original) == 2 && OwnedFirstPersonDepth(triple3, original) == 3 &&
              OwnedFirstPersonDepth(duplicated, original) == 2,
          "nested and native duplicated FP entries retain depth");
    for (auto stack : {double3, triple3, duplicated})
        for (unsigned forced : {0u, 1u}) {
            CompletedActionCamera state;
            auto tick = [&](unsigned action, bool empty, std::uint32_t now) {
                return state.Tick(42, 77, stack, original, true, true, true, empty, action, forced, now);
            };
            Check(tick(1, false, 100).observer, "actual ladder action selects observer");
            auto d = tick(0, true, 200);
            Check(d.observer && !d.pops && !d.reacquire,
                  "early action exit preserves observer without another FP push");
            Check(!tick(0, true, 1199).pops, "settlement requires full second");
            d = tick(0, true, 1200);
            Check(d.pops == OwnedFirstPersonDepth(stack, original) && !d.reacquire,
                  "settled exact nested stack requests bounded native pops");
            state.Reset();
            tick(1, false, 10);
            tick(0, true, 20);
            Check(!tick(0, false, 2020).pops, "active operation blocks overdue recovery");
            Check(!tick(0, true, 2021).pops, "operation completion starts a new stability window");
        }
    CompletedActionCamera state;
    auto d = state.Tick(42, 77, lost, original, true, true, true, true, 0, 1, 1);
    Check(!d.reacquire, "all-mode3 stack without witnessed action is untouched");
    state.Tick(42, 77, double3, original, true, true, true, false, 1, 1, 10);
    d = state.Tick(42, 77, lost, original, true, true, true, true, 0, 1, 20);
    Check(d.observer && !d.reacquire, "observed eviction retains observer during cleanup");
    d = state.Tick(42, 77, lost, original, true, true, true, true, 0, 1, 1020);
    Check(d.reacquire && !d.pops, "settled witnessed eviction reacquires once");
    for (unsigned blocked = 0; blocked < 4; ++blocked) {
        state.Reset();
        state.Tick(42, 77, double3, original, true, true, true, false, 1, 1, 10);
        d = state.Tick(42, 77, lost, original, blocked != 0, blocked != 1, blocked != 2, blocked != 3, 0, 1,
                       20);
        d = state.Tick(42, 77, lost, original, blocked != 0, blocked != 1, blocked != 2, blocked != 3, 0, 1,
                       2020);
        Check(!d.reacquire && !d.pops,
              "foreign ownership, menu, unhealthy actor and active operation each block repair");
    }
    state.Reset();
    state.Tick(42, 77, double3, original, true, true, true, false, 1, 1, 10);
    auto foreign = lost;
    foreign[0] = 2;
    state.Tick(42, 77, foreign, original, true, true, true, true, 0, 1, 20);
    state.Tick(42, 77, lost, original, true, true, true, true, 0, 1, 30);
    d = state.Tick(42, 77, lost, original, true, true, true, true, 0, 1, 2030);
    Check(!d.reacquire, "foreign camera mode clears action evidence");
    state.Reset();
    state.Tick(42, 77, double3, original, true, true, true, false, 1, 1, 10);
    state.Tick(42, 77, fp, original, true, true, true, true, 0, 0, 20);
    d = state.Tick(42, 77, fp, original, true, true, true, true, 0, 0, 1020);
    Check(d.rebase && !state.observed, "normal FP completion retires action evidence");
    std::printf("H2 nested ladder camera policy: %u checks PASS\n", checks);
}
