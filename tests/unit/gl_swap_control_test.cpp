#include "render/gl_swap_control.hpp"
#include <cstdio>
#include <cstdlib>

namespace {
unsigned checks = 0;
void Check(bool result, const char* label) {
    ++checks;
    if (!result) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
} // namespace
int main() {
    using namespace SwapControl;
    for (int initial : {1, 2, -1, -2}) {
        Policy policy;
        int value = initial, calls = 0;
        auto set = [&](int next) {
            value = next;
            ++calls;
            return true;
        };
        Check(policy.Step(17, true, true, value, set) == Change::Applied && value == 0,
              "ordinary and adaptive intervals disable");
        Check(policy.Step(17, true, true, value, set) == Change::None && calls == 1,
              "already immediate does not repeat setter");
        Check(policy.Step(19, true, false, value, set) == Change::None && value == 0,
              "foreign window cannot restore lease");
        Check(policy.Step(17, true, false, value, set) == Change::Restored && value == initial,
              "VR off restores exact original signed interval");
        Check(policy.Step(17, true, false, value, set) == Change::None, "restored lease is released");
    }
    Policy policy;
    int value = 1, calls = 0;
    auto set = [&](int next) {
        value = next;
        ++calls;
        return true;
    };
    Check(policy.Step(0, true, true, value, set) == Change::None && calls == 0, "zero window is ignored");
    Check(policy.Step(17, false, true, value, set) == Change::None && calls == 0,
          "non-owned context is ignored");
    auto fail = [](int) { return false; };
    Check(policy.Step(17, true, true, value, fail) == Change::Failed, "setter failure is reported");
    Check(policy.Step(17, true, false, 0, set) == Change::None && calls == 0,
          "failed change creates no lease");
    Check(policy.Step(17, true, true, value, set) == Change::Applied, "owned lease established");
    value = -2;
    Check(policy.Step(17, true, false, value, set) == Change::None && value == -2,
          "external adaptive selection is preserved");
    for (unsigned i = 1; i <= 8; ++i)
        Check(policy.Step(100 + i, true, true, 1, set) == Change::Applied, "bounded window lease allocates");
    const int before = calls;
    Check(policy.Step(109, true, true, 1, set) == Change::None && calls == before,
          "lease capacity cannot change an untracked window");
    Check(policy.Step(101, true, false, 0, fail) == Change::Failed, "restore failure retains lease");
    Check(policy.Step(101, true, false, 0, set) == Change::Restored && value == 1,
          "retained lease retries exact restore");
    Check(policy.Step(109, true, true, -1, set) == Change::Applied, "released slot accepts adaptive window");
    std::printf("OpenGL desktop swap policy: %u checks PASS, ordinary/adaptive intervals, ownership, "
                "recovery and bounded leases.\n",
                checks);
}
