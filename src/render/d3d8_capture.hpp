#pragma once
#include <cstdint>
#include "d3d8_timing.hpp"

struct IDirect3DDevice8;
struct IDirect3DSurface8;
namespace VRIPC {
struct EyeMetadata;
}

// Hooks an existing D3D8 game's presentation methods. MinHook must already be
// initialized. The hook targets the shared IDirect3DDevice8 implementation in
// the d3d8 module the game loaded. Hitman 2 renders through the RenderD3D.dll
// plugin which links d3d8.dll (including a local wrapper when installed);
// a probe device from the same module exposes the same vtable code
// addresses. An existing game device can instead supply those addresses
// without creating a competing device on an exclusive/fullscreen adapter.
namespace D3D8Capture {
// Pixels are borrowed until the synchronous callback returns. Stride may
// include row padding; forceOpaque requests alpha normalization by the sink.
using FrameCallback = bool (*)(const std::uint8_t* bgra, bool forceOpaque, std::uint32_t width,
                               std::uint32_t height, std::uint32_t stride, std::uint64_t frameId,
                               std::uint32_t tick, void* user);
using FrameBoundaryCallback = void (*)(void* user);
// kind 0 = D3DTS_VIEW, 1 = D3DTS_PROJECTION, 2 = D3DTS_WORLD. Modified in
// place (row-major D3DMATRIX); return false to pass the original through.
// Called on the game's render thread inside the device call.
using TransformCallback = bool (*)(int kind, float matrix[16], void* user);
// An upload of registerCount consecutive four-float vertex shader registers.
// registerIndex is essential for identifying matrix uploads without treating
// material, lighting or skinning constants as a world-view-projection matrix.
// Return false to pass through the original data. The copy is only borrowed
// for this synchronous call; the game's input buffer is never modified.
using ConstantCallback = bool (*)(IDirect3DDevice8* device, std::uintptr_t caller, unsigned registerIndex,
                                  const void* source, float* rows, unsigned registerCount, void* user);
// Draw hook on the game's render thread, inside Present and BEFORE the frame
// readback: anything rendered here (tracked hand meshes) lands in the
// published frame. Borrowed device; save/restore all state you touch.
using PresentDeviceCallback = void (*)(IDirect3DDevice8* device, void* user);

using TransportCallback = bool (*)(IDirect3DDevice8*, D3D8Timing::Sample&, void*);
// A true result consumes this frame, skipping the ordinary one-eye readback.
void SetTransportCallbacks(TransportCallback frame, void (*reset)(), void (*suspend)() = nullptr);
using PackedPairCallback = bool (*)(const VRIPC::EyeMetadata&, const VRIPC::EyeMetadata&,
                                    const std::uint8_t* left, const std::uint8_t* right,
                                    std::uint32_t stride);
enum class PairReadback { Unavailable, Pending, Published, Dropped };
// Called by the transport callback only, with the capture resource lock held.
PairReadback ReadStereoEye(IDirect3DDevice8* device, unsigned eye, VRIPC::EyeMetadata metadata,
                           D3D8Timing::Sample& timing, PackedPairCallback publish);
using DesktopPresent = bool (*)(IDirect3DDevice8*, bool captureSucceeded);
using PresentResult = void (*)(IDirect3DDevice8*, bool presented, bool succeeded);
void SetPresentPolicy(DesktopPresent present, PresentResult result);

struct Stats {
    bool installed;
    bool enabled;
    bool presentHook;
    bool resetHook;
    bool constantHook;
    std::uint64_t presents;
    std::uint64_t captured;
    std::uint64_t callbackDrops;
    std::uint64_t failures;
    std::uint32_t width;
    std::uint32_t height;
    std::int32_t lastCaptureResult;
    std::int32_t lastPresentResult;
    std::int32_t installResult;
    std::int32_t formatCode;
    std::uint64_t viewTransforms;
    std::uint64_t projectionTransforms;
    std::uint64_t worldTransforms;
    std::uint64_t modifiedTransforms;
    std::uint64_t constantUploads;
    std::uint64_t modifiedConstantUploads;
    std::uint32_t lastConstantRegister;
    std::uint32_t lastConstantCount;
    bool vsyncHookInstalled;
    std::uint32_t lastRequestedInterval;
    std::uint32_t lastEffectiveInterval;
    std::uint64_t winePresents;
    std::uint64_t vsyncOverrides;
    D3D8Timing::Sample timings;
};

// d3d8Path optionally names the d3d8 module to probe (absolute path selects
// a game folder wrapper for tests outside the game). A null path uses
// the module the process already loaded, loading "d3d8.dll" if needed.
// onTransform, when set, intercepts every VIEW/PROJECTION/WORLD SetTransform.
// onConstants intercepts vertex shader constants; no shader data is changed
// unless the callback identifies and explicitly accepts the upload.
// existingDevice is borrowed for installation only; the caller retains its
// own reference. When supplied, no probe window or second device is created.
bool Install(FrameCallback callback, void* user, FrameBoundaryCallback boundary = nullptr,
             TransformCallback onTransform = nullptr, void* transformUser = nullptr,
             const wchar_t* d3d8Path = nullptr, ConstantCallback onConstants = nullptr,
             void* constantUser = nullptr, PresentDeviceCallback onPresentDevice = nullptr,
             void* presentDeviceUser = nullptr, IDirect3DDevice8* existingDevice = nullptr);
void SetEnabled(bool enabled);
// Only the explicitly verified WineD3D backend has an interval override.
// Its native per-Present request is retained and forwarded again with VR off.
// No D3D8 presentation parameters, device resets or driver settings change.
void SetDisableVSync(bool disable);
Stats Snapshot();
} // namespace D3D8Capture
