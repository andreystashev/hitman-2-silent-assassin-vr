#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
namespace H2WeaponScalePolicy {
// Keep experimental model sizing and pose adjustments disabled together while
// the native weapon geometry is reviewed. This also gates the shot-origin fix.
inline bool CustomAdjustments = false;
enum class Kind { Original, Pistol, Melee };
inline Kind Classify(const char* name, std::size_t bytes) {
    if (!name || !bytes || bytes > 64 || !std::memchr(name, 0, bytes))
        return Kind::Original;
    const auto length = std::strlen(name);
    const auto begins = [&](const char* prefix) {
        const auto n = std::strlen(prefix);
        return length > n && !std::memcmp(name, prefix, n) && name[n] >= 'A' && name[n] <= 'Z';
    };
    if (begins("Gun"))
        return Kind::Pistol;
    if (begins("CloseCombat"))
        return Kind::Melee;
    return Kind::Original;
}
inline float Factor(Kind kind, float requested) {
    // Only pistols opt in. Long guns keep their authored two-hand socket and
    // cold weapons keep their native blade/handle proportions.
    return kind == Kind::Pistol && std::isfinite(requested) && requested >= .5f && requested <= 2.f
               ? requested
               : 1.f;
}
inline float ModelFactor(const char* name, std::size_t bytes, float requested) {
    const float stock = Factor(Classify(name, bytes), requested);
    if (stock <= 1.f)
        return stock;
    struct Limit {
        const char* name;
        float maximum;
    };
    constexpr Limit limits[] = {
        {"GunDesertEagle", 1.f},          {"GunSawnOffShotgun", 1.f},
        {"GunColtPython", 1.04f},         {"GunBeretta92", 1.08f},
        {"GunBeretta92Silenced", 1.08f},  {"GunHardballer", 1.12f},
        {"GunHardballerSilenced", 1.12f}, {"GunPSM", 1.20f},
        {"GunRuger22Silenced", 1.16f},
    };
    for (const auto& limit : limits)
        if (!std::strcmp(name, limit.name))
            return std::min(stock, limit.maximum);
    return std::min(stock, 1.10f);
}
} // namespace H2WeaponScalePolicy
