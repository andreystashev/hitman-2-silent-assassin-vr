#pragma once
#include <windows.h>
#include <cstdint>
#include <cwchar>
#include <cstring>

// Independent of the stereo/hands/UI ABI. The host publishes only its
// current runtime identity; the audio guard owns the process preference.
namespace H2AudioIPC {
constexpr std::uint32_t Magic = 0x32445541, Version = 1;
struct Frame {
    LONG hostPid = 0, tick = 0, kind = 0;
    wchar_t guid[128]{}, runtime[128]{};
};
struct Shared {
    std::uint32_t magic = Magic, version = Version, bytes = sizeof(Shared), gamePid = 0;
    volatile LONG sequence = 0;
    Frame frame{};
};
static_assert(sizeof(wchar_t) == 2 && sizeof(Frame) == 524 && sizeof(Shared) == 544,
              "Audio hint ABI x86/x64");
inline void Name(wchar_t* out, std::size_t count, DWORD pid) {
    swprintf(out, count, L"Local\\Hitman2VR-Audio-%lu", pid);
}
inline bool Valid(const Shared* shared, DWORD pid) {
    return shared && shared->magic == Magic && shared->version == Version &&
           shared->bytes == sizeof(Shared) && shared->gamePid == pid;
}
inline void Publish(Shared* shared, const Frame& frame) {
    InterlockedIncrement(&shared->sequence);
    MemoryBarrier();
    shared->frame = frame;
    MemoryBarrier();
    InterlockedIncrement(&shared->sequence);
}
inline bool Read(const Shared* shared, DWORD pid, DWORD now, Frame& frame) {
    if (!Valid(shared, pid))
        return false;
    for (unsigned i = 0; i < 3; ++i) {
        const auto before = InterlockedCompareExchange(const_cast<volatile LONG*>(&shared->sequence), 0, 0);
        if (before & 1)
            continue;
        MemoryBarrier();
        const auto candidate = shared->frame;
        MemoryBarrier();
        if (before != InterlockedCompareExchange(const_cast<volatile LONG*>(&shared->sequence), 0, 0))
            continue;
        if (candidate.hostPid <= 0 || !candidate.tick || (candidate.kind != 1 && candidate.kind != 2) ||
            now - static_cast<DWORD>(candidate.tick) > 3000 || !std::wmemchr(candidate.guid, 0, 128) ||
            !std::wmemchr(candidate.runtime, 0, 128))
            return false;
        frame = candidate;
        return true;
    }
    return false;
}
} // namespace H2AudioIPC
