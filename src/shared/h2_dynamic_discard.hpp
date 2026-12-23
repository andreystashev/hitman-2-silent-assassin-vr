#pragma once
#include <d3d9.h>
namespace H2DynamicDiscard {
// D3D9 DISCARD requires DYNAMIC, not WRITEONLY. Preserve the game's explicit
// request for the small default-pool quad buffers observed in Contracts (same D3D8 translation policy).
// This changes no Lock without DISCARD, data, descriptor or COM identity.
inline bool Preserve(unsigned bytes, DWORD usage, D3DPOOL pool, bool enabled = true) {
    static const bool configured = []() {
        wchar_t value[8]{};
        return !GetEnvironmentVariableW(L"HITMAN2_VR_STREAM_QUADS", value, 8) || value[0] != L'0';
    }();
    return configured && enabled && bytes && bytes <= 4096 && (usage & D3DUSAGE_DYNAMIC) &&
           pool == D3DPOOL_DEFAULT;
}
} // namespace H2DynamicDiscard
