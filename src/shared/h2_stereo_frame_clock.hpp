#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

namespace H2StereoFrameClock {
enum class Eye { None, Left, Right };
struct RenderPass {
    std::uint64_t pair = 0;
    Eye eye = Eye::None;
};
inline thread_local RenderPass current;
inline thread_local std::uint64_t serial = 0;
template <class T> inline bool Read(std::uintptr_t at, T& value) {
    SIZE_T bytes = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), &value, sizeof value,
                             &bytes) &&
           bytes == sizeof value;
}
template <std::size_t N> inline bool Matches(std::uintptr_t at, const unsigned char (&expected)[N]) {
    unsigned char bytes[N]{};
    return Read(at, bytes) && !std::memcmp(bytes, expected, N);
}
// The tail advances both the renderer's animation-cache age and the engine
// frame number, including when the first Present of a stereo pair is skipped.
inline bool VerifiedTail(std::uintptr_t tail, std::uintptr_t animationAdvance) {
    constexpr unsigned char managerCall[]{0x8b, 0x8e, 0xb1, 0,    0, 0, 0x8b, 0x01, 0xff, 0x50,
                                          0x2c, 0x88, 0x9e, 0xfa, 0, 0, 0,    0x8b, 0x0d};
    constexpr unsigned char engineAdvance[]{0x8b, 0x01, 0xff, 0x40, 0x34, 0x5e, 0x5b, 0xc3};
    constexpr unsigned char advance[]{0xff, 0x41, 0x04, 0xc3};
    return tail > 23 && Matches(tail - 23, managerCall) && Matches(tail, engineAdvance) &&
           Matches(animationAdvance, advance);
}

struct Stamp {
    volatile LONG* address = nullptr;
    LONG original = 0;
    bool rewound = false;

    bool Capture(std::uintptr_t at) {
        address = reinterpret_cast<volatile LONG*>(at);
        return at % alignof(LONG) == 0 && Read(at, original);
    }
    LONG Next() const { return static_cast<LONG>(static_cast<std::uint32_t>(original) + 1); }
    bool Rewind() {
        const LONG observed = InterlockedCompareExchange(address, original, Next());
        rewound = observed == Next();
        return rewound || observed == original;
    }
    void Finish() {
        if (rewound)
            InterlockedCompareExchange(address, Next(), original);
    }
};

class Pair {
    std::uintptr_t systemAddress, engine, managerAddress, manager = 0;
    Stamp game, animation;
    bool valid = false;
    RenderPass previous;

    static bool SameOwner(std::uintptr_t address, std::uintptr_t owner) {
        std::uintptr_t current = 0;
        return Read(address, current) && current == owner;
    }

  public:
    Pair(std::uintptr_t systemAddress, std::uintptr_t engine, std::uintptr_t renderer,
         std::uintptr_t animationAdvance)
        : systemAddress(systemAddress), engine(engine), managerAddress(renderer + 0xb1), previous(current) {
        std::uintptr_t table = 0, method = 0;
        valid = engine && renderer && animationAdvance && Read(managerAddress, manager) &&
                Read(manager, table) && table && Read(table + 0x2c, method) && method == animationAdvance &&
                game.Capture(engine + 0x34) && animation.Capture(manager + 4);
        if (valid)
            current = {++serial, Eye::Left};
    }
    Pair(const Pair&) = delete;
    Pair& operator=(const Pair&) = delete;
    bool Ready() const { return valid; }
    ~Pair() {
        // A scene can suppress the second native render. In that case the
        // first render still owns the one advance for this game update.
        if (animation.rewound && SameOwner(managerAddress, manager))
            animation.Finish();
        if (game.rewound && SameOwner(systemAddress, engine))
            game.Finish();
        current = previous;
    }
    bool BeginRightEye() {
        if (!valid || !SameOwner(systemAddress, engine) || !SameOwner(managerAddress, manager) ||
            !game.Rewind() || !animation.Rewind())
            return false;
        current.eye = Eye::Right;
        return true;
    }
};
} // namespace H2StereoFrameClock
