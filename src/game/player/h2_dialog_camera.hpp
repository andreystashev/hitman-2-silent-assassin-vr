#pragma once
#include "shared/h2_exe_profile.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "MinHook.h"
#include <atomic>
#include <cstdint>
#include <cstring>

// ZCAMERA_NewDialogCamera owns conversations independently of CutSequence.
// Its native update writes the parent camera pose even while the generic
// player camera controller continues updating. A stale-player-camera timeout
// cannot identify this ownership.
namespace H2DialogCamera {
using Log = void (*)(const char*);
struct State {
    std::uintptr_t routine = 0, owner = 0;
    unsigned enabled = 0, dialog = 0;
};
struct Stats : State {
    bool installed = false, active = false, lifecycleOwned = false;
    std::uintptr_t scene = 0;
    std::uint32_t tick = 0;
    std::uint64_t updates = 0, activeUpdates = 0;
};
inline std::uintptr_t image = 0;
inline std::atomic<bool> installed{false};
inline std::atomic<std::uintptr_t> routine{0};
inline std::atomic<std::uintptr_t> observedOwner{0}, observedScene{0};
inline std::atomic<bool> lifecycleOwned{false};
inline std::atomic<std::uint32_t> observed{0};
inline std::atomic<std::uint64_t> updates{0}, activeUpdates{0};
using Update = void(__thiscall*)(void*);
inline Update original = nullptr;
inline void (*applyView)(std::uintptr_t) = nullptr;
using Message = unsigned(__thiscall*)(void*, unsigned, void*);
inline Message originalMessage = nullptr;
template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T got = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof value, &got) &&
           got == sizeof value;
}
template <class Reader> bool Capture(std::uintptr_t base, std::uintptr_t object, Reader read, State& out) {
    std::uintptr_t table = 0, owner = 0, ownerTable = 0;
    unsigned char enabled = 0, dialog = 0;
    if (!base || !object || !read(object, table) || table != base + H2ExeProfile::Rva(0x2529c8) ||
        !read(object + 0x6e, owner) || !owner || !read(owner, ownerTable) ||
        (ownerTable != base + H2ExeProfile::Rva(0x2405b0) &&
         ownerTable != base + H2ExeProfile::Rva(0x253fa8)) ||
        !read(object + 0x72, enabled) || enabled > 1 || !read(object + 0x91, dialog) || dialog > 1)
        return false;
    out = {object, owner, enabled, dialog};
    return true;
}
inline std::uintptr_t Scene() {
    std::uintptr_t system = 0, scene = 0;
    return Read(image + H2ExeProfile::Rva(0x2a8c64), system) && Read(system + 0x170c, scene) ? scene : 0;
}
inline void Observe(std::uintptr_t object, bool message) {
    State state;
    const auto scene = Scene();
    if (scene &&
        Capture(
            image, object, [](auto at, auto& v) { return Read(at, v); }, state) &&
        (state.enabled || state.dialog)) {
        const bool same =
            routine.load() == object && observedOwner.load() == state.owner && observedScene.load() == scene;
        const bool owned = message || (same && lifecycleOwned.load());
        ++activeUpdates;
        observedOwner = state.owner;
        observedScene = scene;
        routine = object;
        observed = GetTickCount();
        lifecycleOwned = owned;
    } else if (routine.load() == object) {
        routine = 0;
        observed = 0;
        observedOwner = 0;
        observedScene = 0;
        lifecycleOwned = false;
    }
}
inline void __fastcall UpdateHook(void* self, void*) {
    original(self);
    ++updates;
    Observe(reinterpret_cast<std::uintptr_t>(self), false);
    if (applyView && routine.load() == reinterpret_cast<std::uintptr_t>(self))
        applyView(observedOwner.load());
}
inline unsigned __fastcall MessageHook(void* self, void*, unsigned message, void* argument) {
    const auto result = originalMessage(self, message, argument);
    // Native start/stop messages are authoritative for fixed conversation
    // cameras: their per-frame motion update may be inactive. Read the exact
    // post-message flags instead of guessing script message identifiers.
    Observe(reinterpret_cast<std::uintptr_t>(self), true);
    if (applyView && routine.load() == reinterpret_cast<std::uintptr_t>(self))
        applyView(observedOwner.load());
    return result;
}
inline bool Active(std::uint32_t now = GetTickCount(), State* output = nullptr) {
    const auto tick = observed.load();
    State state;
    if (!installed || !tick ||
        !Capture(
            image, routine.load(), [](auto at, auto& v) { return Read(at, v); }, state) ||
        state.owner != observedOwner.load() || (!state.enabled && !state.dialog))
        return false;
    if (lifecycleOwned) {
        const auto scene = observedScene.load();
        if (!scene || Scene() != scene)
            return false;
    } else if (now - tick > 250)
        return false;
    if (output)
        *output = state;
    return true;
}
inline bool Match(std::uintptr_t at, const unsigned char* expected, std::size_t size) {
    unsigned char bytes[16]{};
    SIZE_T got = 0;
    return size <= sizeof bytes &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), bytes, size, &got) &&
           got == size && H2ExeProfile::MatchesAt(image, at, bytes, expected, size);
}
inline bool Signatures(std::uintptr_t base) {
    const unsigned char entry[] = {0x83, 0xec, 0x44, 0x56, 0x8b, 0xf1, 0x8a, 0x46, 0x72, 0x84, 0xc0};
    const unsigned char messageEntry[] = {0x66, 0x8b, 0x44, 0x24, 4, 0x53, 0x55, 0x56, 0x8b, 0xf1};
    const unsigned char start[] = {0xc6, 0x86, 0x91, 0, 0, 0, 1};
    const unsigned char stop[] = {0x88, 0x9e, 0x91, 0, 0, 0};
    const unsigned char pose[] = {0x8b, 0x4e, 0x6e, 0x8b, 0x11, 0x8d, 0x44, 0x24, 0x0c};
    const unsigned char finish[] = {0x5e, 0x83, 0xc4, 0x44, 0xc3};
    std::uintptr_t update = 0, message = 0;
    return Read(base + H2ExeProfile::Rva(0x2529c8) + 0x2c, update) &&
           update == base + H2ExeProfile::Rva(0xc9be0) &&
           Read(base + H2ExeProfile::Rva(0x2529c8) + 0x34, message) &&
           message == base + H2ExeProfile::Rva(0xc98d0) && Match(update, entry, sizeof entry) &&
           Match(message, messageEntry, sizeof messageEntry) &&
           Match(base + H2ExeProfile::Rva(0xc9997), start, sizeof start) &&
           Match(base + H2ExeProfile::Rva(0xc9a3d), stop, sizeof stop) &&
           Match(base + H2ExeProfile::Rva(0xc9d8c), pose, sizeof pose) &&
           Match(base + H2ExeProfile::Rva(0xc9da1), finish, sizeof finish);
}
inline bool Install(std::uintptr_t base, Log log) {
    if (installed)
        return true;
    image = base;
    if (!Signatures(base)) {
        if (log)
            log("H2 dialog camera signatures differ; native cut-sequence classification retained.");
        return false;
    }
    void* targets[] = {reinterpret_cast<void*>(base + H2ExeProfile::Rva(0xc9be0)),
                       reinterpret_cast<void*>(base + H2ExeProfile::Rva(0xc98d0))};
    void* hooks[] = {reinterpret_cast<void*>(&UpdateHook), reinterpret_cast<void*>(&MessageHook)};
    void** originals[] = {reinterpret_cast<void**>(&original), reinterpret_cast<void**>(&originalMessage)};
    unsigned created = 0;
    for (; created < 2; ++created)
        if (MH_CreateHook(targets[created], hooks[created], originals[created]) != MH_OK)
            break;
    bool okay = created == 2;
    if (okay)
        for (unsigned i = 0; i < 2; ++i)
            if (MH_QueueEnableHook(targets[i]) != MH_OK) {
                okay = false;
                break;
            }
    if (okay)
        okay = MH_ApplyQueued() == MH_OK;
    if (!okay) {
        for (unsigned i = 0; i < created; ++i) {
            MH_DisableHook(targets[i]);
            MH_RemoveHook(targets[i]);
        }
        original = nullptr;
        originalMessage = nullptr;
        return false;
    }
    installed = true;
    if (log)
        log("H2 native dialog-camera ownership observer installed.");
    return true;
}
inline Stats Snapshot() {
    Stats out;
    out.installed = installed;
    out.tick = observed;
    out.updates = updates;
    out.activeUpdates = activeUpdates;
    State state;
    Capture(image, routine.load(), [](auto at, auto& v) { return Read(at, v); }, state);
    static_cast<State&>(out) = state;
    out.active = Active();
    out.lifecycleOwned = lifecycleOwned;
    out.scene = observedScene;
    return out;
}
} // namespace H2DialogCamera
