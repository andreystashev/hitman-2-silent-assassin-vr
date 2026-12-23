#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "h2_nightvision_pass.hpp"
#include <atomic>
#include <cstring>

static_assert(sizeof(void*) == 4, "H2 night vision pass requires x86");
namespace {
using Render = void(__thiscall*)(void*, void*, void*);
Render original = nullptr;
std::uintptr_t image = 0;
std::atomic<bool> installed{false};
std::atomic<std::uint64_t> calls{0}, activeCalls{0};
thread_local bool active = false;
template <class T> bool Read(std::uintptr_t address, T& value) {
    SIZE_T got = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value,
                             sizeof(value), &got) &&
           got == sizeof(value);
}
bool Match(std::uintptr_t address, const unsigned char* expected, std::size_t size) {
    unsigned char bytes[16]{};
    SIZE_T got = 0;
    return size <= sizeof(bytes) &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), bytes, size,
                             &got) &&
           got == size && H2ExeProfile::MatchesAt(image, address, bytes, expected, size);
}
void __fastcall RenderHook(void* camera, void*, void* renderer, void* argument) {
    ++calls;
    const auto address = reinterpret_cast<std::uintptr_t>(camera);
    std::uintptr_t vt = 0;
    unsigned char disabled = 1;
    const bool isPass = Read(address, vt) && vt == image + H2ExeProfile::Rva(0x2542f8) &&
                        Read(address + 0x192, disabled) && disabled == 0;
    if (isPass)
        ++activeCalls;
    H2NightvisionPass::Lease scope(active, isPass);
    original(camera, renderer, argument);
}
} // namespace
namespace H2NightvisionPass {
bool Install(Log log) {
    if (installed)
        return true;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    constexpr unsigned char signature[] = {0x83, 0xec, 0x6c, 0x56, 0x8b, 0xf1, 0x8a,
                                           0x86, 0x92, 0x01, 0,    0,    0x84, 0xc0};
    std::uintptr_t slot = 0;
    if (!image || !Match(image + H2ExeProfile::Rva(0xeeea0), signature, sizeof(signature)) ||
        !Read(image + H2ExeProfile::Rva(0x2542f8) + 0x25c, slot) ||
        slot != image + H2ExeProfile::Rva(0xeeea0)) {
        if (log)
            log("H2 night-vision render signature mismatch; native classification retained.");
        return false;
    }
    void* target = reinterpret_cast<void*>(image + H2ExeProfile::Rva(0xeeea0));
    if (MH_CreateHook(target, reinterpret_cast<void*>(&RenderHook), reinterpret_cast<void**>(&original)) !=
        MH_OK) {
        if (log)
            log("H2 night-vision render hook creation failed; native classification retained.");
        return false;
    }
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        original = nullptr;
        if (log)
            log("H2 night-vision render hook enable failed; native classification retained.");
        return false;
    }
    installed = true;
    if (log)
        log("H2 scoped night-vision render classification installed.");
    return true;
}
bool Active() {
    return active;
}
Stats Snapshot() {
    return {installed.load(), calls.load(), activeCalls.load()};
}
} // namespace H2NightvisionPass
