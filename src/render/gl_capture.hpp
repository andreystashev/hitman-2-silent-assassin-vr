#pragma once
#include "shared/vr_ipc.hpp"
#include "gl_native_perf.hpp"

namespace OpenGLCapture {
struct View {
    VRIPC::EyeMetadata eyes[2]{};
    float offsets[2][3]{};
    float unitsPerMetre = 100.f, nearUnits = 5.f;
    bool scene = false;
    // Explicit transition/loading lease from the native view adapter. Only
    // actual raster content may be shown, never an arbitrary desktop frame.
    bool rasterOnly = false;
};
using Prepare = bool (*)(View&);
using Publish = bool (*)(unsigned, const VRIPC::EyeMetadata&, const std::uint8_t*);
using PublishPair = bool (*)(const VRIPC::EyeMetadata (&)[2], const std::uint8_t*, const std::uint8_t*);
enum class GPUResult { Fallback, Busy, Published };
using PublishGPU = GPUResult (*)(const unsigned (&)[2], const VRIPC::EyeMetadata (&)[2],
                                 const std::uint32_t*);
using Boundary = void (*)();
using ScreenPass = bool (*)();
using Log = void (*)(const char*);
struct Stats {
    bool installed = false, enabled = false, context = false, framebuffers = false;
    std::uint64_t presents = 0, draws = 0, replayed = 0, pairs = 0, panels = 0, rejected = 0, failures = 0;
    std::uint64_t worldDraws = 0, screenDraws = 0, panelOverrides = 0, nativeScreenDraws = 0;
    std::uint64_t nativePairs = 0, nativeFallbacks = 0;
    std::uint64_t rasterDraws = 0, frontPanels = 0, emptyPanelsSkipped = 0, originalDraws = 0;
    std::uint64_t panelPixelHash = 0, panelPixelChanges = 0;
    unsigned panelReadBuffer = 0;
    // Current owned window's observed interval around the latest swap policy
    // step, plus lifetime change/failure counts. Unavailable intervals are -1.
    bool swapControlAvailable = false;
    int swapIntervalBefore = -1, swapIntervalAfter = -1;
    std::uint64_t swapIntervalChanges = 0, swapIntervalFailures = 0;
    // captureTime includes readback, pixel transforms and sink callbacks.
    // These three are disjoint subsets accumulated per captured pair/panel. Replay
    // and original indexed/raster draw samples are per graphics operation;
    // gameTime includes those operations between presentation boundaries.
    NativePerf::Sample captureTime{}, readbackTime{}, pixelTransformTime{}, callbackTime{}, replayTime{},
        presentTime{}, frameInterval{}, gameTime{}, originalDrawTime{};
    bool gammaLoaded = false;
    unsigned width = 0, height = 0;
};
// Experimental: the caller must first identify and validate the exact H2
// RenderOpenGL module. Only that module's imports are patched, never the EXE
// or another OpenGL consumer. Both module and callbacks must remain loaded.
bool Install(HMODULE verifiedRenderer, Prepare, Publish, Boundary, Log, ScreenPass = nullptr);
void SetSceneCapture(PublishPair, PublishGPU);
void SetNativeStereo(ScreenPass mainCamera, std::uintptr_t swapFinishReturn,
                     ScreenPass inventoryCamera = nullptr);
bool BeginNativePair(const View& view);
bool NativeLeftReady();
void BeginNativeRightEye();
bool EndNativePair();
void SetEnabled(bool);
void SetDisableVSync(bool);
void SetOpaqueAmmoDraw(bool (*filter)());
void SetCartridgeStripFilter(int (*filter)(int, bool));
Stats Snapshot();
} // namespace OpenGLCapture
