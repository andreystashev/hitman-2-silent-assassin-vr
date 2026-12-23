#include "game/interaction/h2_drag_state.hpp"
#include <cstdio>
#include <cstdlib>
#include <map>
namespace {
unsigned checks = 0;
void Check(bool v, const char* t) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", t);
        std::exit(1);
    }
}
} // namespace
int main() {
    constexpr std::uintptr_t image = 0x400000, player = 0x10000, body = 0x20000;
    std::map<std::uintptr_t, std::uint32_t> memory{
        {player, image + 0x258B60}, {player + 0x440, 0x800}, {player + 0x43C, 47}, {body, image + 0x249000}};
    const auto read = [&](auto at, auto& value) {
        auto i = memory.find(at);
        if (i == memory.end())
            return false;
        value = i->second;
        return true;
    };
    const auto resolve = [&](std::uint32_t reference) { return reference == 47 ? body : 0; };
    Check(H2DragState::Active(image, player, read, resolve),
          "native left-side drag with live body reference is recognized");
    memory[player + 0x440] = 0x1000;
    Check(H2DragState::Active(image, player, read, resolve), "native other-side drag is recognized");
    memory[player + 0x440] = 0;
    Check(!H2DragState::Active(image, player, read, resolve),
          "reference without active drag flags cannot cancel run");
    memory[player + 0x440] = 0x800;
    memory[player + 0x43C] = 0;
    Check(!H2DragState::Active(image, player, read, resolve),
          "drag flags without a body do not claim ownership");
    memory[player + 0x43C] = 48;
    Check(!H2DragState::Active(image, player, read, resolve),
          "stale or invalid native body reference is rejected");
    memory[player + 0x43C] = 47;
    memory[player] = 0;
    Check(!H2DragState::Active(image, player, read, resolve), "foreign player cannot publish drag state");
    memory[player] = image + 0x258B60;
    unsigned reads = 0;
    const auto changing = [&](auto at, auto& value) {
        if (at == player + 0x43C && ++reads == 2) {
            value = 0;
            return true;
        }
        return read(at, value);
    };
    Check(!H2DragState::Active(image, player, changing, resolve),
          "a body released during capture cannot publish dragging");
    std::printf("H2 native body-drag state: %u checks passed.\n", checks);
}
