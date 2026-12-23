#include "game/player/h2_skin_registry.hpp"
#include <cassert>
#include <limits>
struct Record {
    std::uintptr_t draw = 0, data = 0;
    std::size_t bytes = 0;
};
int main() {
    H2SkinRegistry::Registry<Record, 2> r;
    r.Observe(0, 0x1000, 0x100, true);
    assert(r.Add({1, 0x1000, 0x100}));
    r.Observe(1, 0x1000, 0, true);
    assert(r.FindDraw(1)); // zero bones consume no bytes, even at the same address
    r.Observe(1, 0x2000, 0x100, true);
    assert(r.FindDraw(1) && r.FindRange(0x1040, 16));
    assert(!r.FindRange(0x2040, 16)); // NPC allocation is never a player record.
    r.Observe(2, 0x1080, 0x100, true);
    assert(!r.FindDraw(1) && !r.FindRange(0x1040, 16));
    r.Observe(3, 0x3000, 0x100, true);
    assert(r.Add({2, 0x3000, 0x100}));
    r.Observe(4, 0x4000, 0x100, true);
    assert(r.Add({3, 0x4000, 0x100}));
    assert(r.FindDraw(2) && r.FindDraw(3));
    r.Observe(5, 0, 0, false);
    assert(!r.FindDraw(2) && !r.FindDraw(3)); // unknown is not a known zero allocation
    r.Observe(6, 0x5000, 0x100, true);
    assert(r.Add({4, 0x5000, 0x100}));
    r.Observe(0, 0x6000, 0x100, true);
    assert(!r.FindDraw(4));
    assert(r.Add({5, 0x6000, 0x100}));
    r.Observe(1, std::numeric_limits<std::uintptr_t>::max() - 8, 16, true);
    assert(!r.FindDraw(5));
    r.Observe(1, 0x7000, 0x100, true);
    assert(r.Add({6, 0x7000, 0x100}));
    assert(!r.FindRange(0x70f0, 32));
    assert(!r.Add({6, 0x8000, 0x100}));
    assert(!r.FindDraw(6));
    r.Observe(0, 0x9000, 0x100, true);
    assert(r.Add({7, 0x9000, 0x100}));
    r.Clear();
    assert(!r.FindDraw(7)); // unconditional batch-entry hook
    r.Observe(3, 0xa000, 0x100, true);
    assert(r.Add({8, 0xa000, 0x100}));
    r.Observe(0, 0xa000, 0, true);
    assert(!r.FindDraw(8)); // zero-bone first record still begins a new batch
}
