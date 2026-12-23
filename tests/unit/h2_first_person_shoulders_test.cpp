#include "game/player/h2_first_person_shoulders.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace H2FirstPersonShoulders;
namespace {
unsigned checks = 0;
void Check(bool v, const char* name) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        std::exit(1);
    }
}
} // namespace
int main() {
    Identity id;
    id.key.count = 16;
    id.key.player = 7;
    id.key.bones = 8;
    id.key.modifier = 9;
    id.tick = 100;
    id.pair = 10;
    id.clavicle[0] = 6;
    id.clavicle[1] = 11;
    std::array<Bone, Max> source{}, native{};
    for (unsigned i = 0; i < id.key.count; ++i)
        source[i].position = {float(i), float(i + 100), float(i) - 5.f};
    source[6].position = {3.0786f, 150, 0};
    source[11].position = {-3.0786f, 150, 0};
    auto shift = [&]() {
        native = source;
        native[6].position.z += 10;
        native[11].position.z += 10;
    };
    Lease saved;
    Check(Capture(id, source.data(), saved), "anatomical cumulative pose captured");
    shift();
    Check(Restore(saved, id, true, native.data()) == 2 && !saved.valid,
          "exact late first-person shoulder shim removed once");
    Check(!std::memcmp(source.data(), native.data(), sizeof source),
          "body, arm descendants, bases and all other bytes retain pre-shim pose");
    Check(!Restore(saved, id, true, native.data()), "correction cannot replay");
    auto reject = [&](Identity current, bool owned, const char* name) {
        Check(Capture(id, source.data(), saved), "fresh private pose captured");
        const auto before = native;
        Check(!Restore(saved, current, owned, native.data()) && !saved.valid &&
                  !std::memcmp(before.data(), native.data(), sizeof native),
              name);
    };
    shift();
    auto other = id;
    other.key.player++;
    reject(other, true, "different player cannot borrow pose");
    other = id;
    other.key.recenter++;
    reject(other, true, "recenter revokes saved pose");
    other = id;
    other.key.itemRef++;
    reject(other, true, "equipment swap revokes saved pose");
    other = id;
    other.pair++;
    reject(other, true, "different stereo pair cannot borrow pose");
    other = id;
    other.tick += 51;
    reject(other, true, "stale observation revokes saved pose");
    reject(id, false, "lost ownership leaves native output intact");
    shift();
    native[6].position.x += 1;
    reject(id, true, "additional native clavicle correction preserved");
    shift();
    native[7].position.z += 1;
    reject(id, true, "native arm descendant change revokes entire correction");
    shift();
    native[3].basis.forward.x = .1f;
    reject(id, true, "native torso rotation revokes entire correction");
    shift();
    native[11] = source[11];
    reject(id, true, "one-sided native edit is not the verified shim");
    native = source;
    reject(id, true, "unchanged native pose is not counted as corrected");
    source[3].position.x = std::numeric_limits<float>::quiet_NaN();
    Lease sentinel;
    sentinel.identity.key.player = 99;
    Check(!Capture(id, source.data(), sentinel) && sentinel.identity.key.player == 99,
          "invalid cumulative pose fails atomically");
    std::printf("H2 exact cumulative first-person shoulders: %u checks PASS\n", checks);
}
