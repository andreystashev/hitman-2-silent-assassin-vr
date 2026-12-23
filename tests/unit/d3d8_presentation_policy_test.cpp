#include "render/d3d8_presentation_policy.hpp"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
namespace {
unsigned checks = 0;
void Check(bool value) {
    ++checks;
    if (!value)
        std::exit(1);
}
} // namespace
int main() {
    using namespace D3D8Presentation;
    for (const unsigned interval : {0u, 1u, 2u, 3u, 4u, kWineDefault, 7u, 0x80000000u}) {
        const bool known = interval <= 4 || interval == kWineDefault;
        Check(EffectiveInterval(interval, true, true, true) == (known ? 0 : interval));
        Check(EffectiveInterval(interval, true, false, true) == interval);
        Check(EffectiveInterval(interval, true, true, false) == interval);
        Check(EffectiveInterval(interval, false, true, true) == interval);
    }
    std::printf("D3D8 Wine per-Present interval policy: %u checks PASS\n", checks);
}
