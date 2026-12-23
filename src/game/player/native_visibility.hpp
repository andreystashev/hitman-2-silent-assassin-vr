#pragma once
#include <cstdint>
struct IDirect3DDevice8;

namespace NativeVisibility {
struct Stats {
    bool installed = false;
    std::uint64_t candidates = 0, worldBody = 0, rejected = 0, tieDraws = 0, shellDraws = 0;
    std::uintptr_t player = 0;
    bool drawListExtended = false;
    unsigned extraDrawEntries = 0, skippedDrawEntries = 0;
    unsigned nativeLod = 0, selectedLod = 0, invalidDrawQueues = 0;
};
using Log = void (*)(const char*);
// H2 first person explicitly selects the cut-down LOD3 primitive set. Select
// the original world LOD0 only for the verified current gameplay submission.
// The modifier, mesh masks and bone/skin palettes are never changed here.
bool Install(bool openGlReplay, Log log);
void InstallCartridgeDraw(IDirect3DDevice8* device);
void MarkMagazineDraw();
void MarkOpaqueAmmoDraw(std::uintptr_t geometry);
bool TakeOpaqueAmmoDraw();
bool SelectCartridgeDraw(std::uintptr_t scene, std::uintptr_t draw);
int CartridgeStripIndices(int count, bool triangleStrip);
Stats Snapshot();
} // namespace NativeVisibility
