#pragma once
#include <cstdint>
namespace H2NightvisionPass {
using Log = void (*)(const char*);
struct Stats {
    bool installed = false;
    std::uint64_t calls = 0, activeCalls = 0;
};
// Scoped to the native night-vision camera's synchronous render call.
bool Install(Log log);
bool Active();
Stats Snapshot();

// Nesting must restore the caller's state, including an inactive inner call.
class Lease {
  public:
    Lease(bool& state, bool active) : state_(state), previous_(state) { state_ = active; }
    ~Lease() { state_ = previous_; }
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;

  private:
    bool& state_;
    bool previous_;
};
} // namespace H2NightvisionPass
