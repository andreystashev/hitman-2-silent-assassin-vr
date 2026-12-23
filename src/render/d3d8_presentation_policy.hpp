#pragma once
#include <cstdint>

// Wine's interval enum is not D3D8's public interval enum: its DEFAULT is
// ~0u and its IMMEDIATE is zero. Keep the original request in the D3D8
// swapchain; changing only this invocation makes VR-off restoration automatic.
namespace D3D8Presentation {
constexpr unsigned kWineDefault = ~0u;
constexpr unsigned EffectiveInterval(unsigned requested, bool nativePresent, bool vrEnabled,
                                     bool disableVSync) {
    const bool known = requested <= 4 || requested == kWineDefault;
    return known && nativePresent && vrEnabled && disableVSync ? 0 : requested;
}
} // namespace D3D8Presentation
