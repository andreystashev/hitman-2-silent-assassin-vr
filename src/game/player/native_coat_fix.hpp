#pragma once
#include <cstdint>
#include <cstdint>
struct IDirect3DDevice8;
namespace NativeCoatFix {
using Log = void (*)(const char*);
bool Install(Log log, bool rebindCoat = true);
void FinishGripDepth();
void ResetDevice();
void RecordAmmoDepth(IDirect3DDevice8* device, std::uintptr_t geometry, unsigned type, unsigned minIndex,
                     unsigned vertices, unsigned start, unsigned primitives);
void RestoreGripDepth(IDirect3DDevice8* device);
struct Stats {
    bool installed = false;
    std::uint64_t candidates = 0, applied = 0, rejected = 0, restoreFailures = 0;
    std::uint64_t drawCalls = 0, indexCountMatches = 0, layoutMatches = 0, paletteUnavailable = 0;
    std::uint64_t profileRejected = 0, gpuMismatch = 0, gripDepthDraws = 0, gripDepthReplays = 0,
                  gripDepthRecords = 0, limbDraws = 0, gripLimbReplays = 0;
};
Stats Snapshot();
} // namespace NativeCoatFix
