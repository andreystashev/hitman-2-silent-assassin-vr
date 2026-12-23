#pragma once
#include <cstdint>

namespace H2AudioLifecycle {
// A new game needs its route before the host has attached. Once a host has
// actually been ready, dropping it (F9/off/crash) relinquishes the route
// immediately; restoring the host may reapply it without restarting guard.
struct Gate {
    std::uint32_t started = 0;
    bool seenHost = false;
    bool Active(std::uint32_t now, bool hostReady) {
        if (hostReady)
            seenHost = true;
        return hostReady || (!seenHost && now - started < 30000u);
    }
};
} // namespace H2AudioLifecycle
