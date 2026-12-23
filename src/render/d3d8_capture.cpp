#include "shared/gpu_buffer_profile.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include <atomic>
#include <cstring>
#include <vector>
#include <new>
#include "MinHook.h"
#include "d3d8_capture.hpp"
#include "shared/frame_copy.hpp"
#include "shared/cpu_timer.hpp"
#include "d3d8_presentation_policy.hpp"
#include "d3d8_wine_present.hpp"
#include "shared/stereo_pair.hpp"
#include "shared/vr_ipc.hpp"

namespace {
// IDirect3DDevice8 vtable slots (IUnknown first):
// Reset=14, Present=15, SetTransform=37, SetVertexShaderConstant=79.
constexpr unsigned kResetSlot = 14, kPresentSlot = 15, kSetTransformSlot = 37, kSetConstantSlot = 79;
// Shader model 1.x guarantees 96 constants; some D3D8 wrappers expose more.
// Bound the scratch copy while preserving every original upload on overflow.
constexpr unsigned kMaxShaderConstants = 256;

using DevicePresent = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice8*, const RECT*, const RECT*, HWND,
                                                  const RGNDATA*);
using DeviceReset = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice8*, D3DPRESENT_PARAMETERS*);
using DeviceSetTransform = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice8*, D3DTRANSFORMSTATETYPE,
                                                       const D3DMATRIX*);
using DeviceSetConstant = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice8*, DWORD, const void*, DWORD);
using WinePresent = HRESULT(__cdecl*)(void*, const RECT*, const RECT*, HWND, unsigned, std::uint32_t);

D3D8Capture::FrameCallback callback = nullptr;
D3D8Capture::FrameBoundaryCallback boundaryCallback = nullptr;
void* callbackUser = nullptr;
D3D8Capture::TransformCallback transformCallback = nullptr;
void* transformUser = nullptr;
D3D8Capture::ConstantCallback constantCallback = nullptr;
void* constantUser = nullptr;
DevicePresent originalPresent = nullptr;
DeviceReset originalReset = nullptr;
DeviceSetTransform originalSetTransform = nullptr;
DeviceSetConstant originalSetConstant = nullptr;
WinePresent originalWinePresent = nullptr;
std::atomic<bool> installed{false}, enabled{false};
std::atomic<bool> disableVSync{true}, vsyncHookInstalled{false};
std::atomic<std::uint32_t> lastRequestedInterval{0}, lastEffectiveInterval{0};
std::atomic<std::uint64_t> winePresents{0}, vsyncOverrides{0};
std::atomic<std::uint64_t> presents{0}, captured{0}, callbackDrops{0}, failures{0};
std::atomic<std::int32_t> lastCaptureResult{S_OK}, lastPresentResult{S_OK}, installResult{S_OK};
std::atomic<std::uint32_t> lastWidth{0}, lastHeight{0}, lastFormatCode{0};
std::atomic<std::uint64_t> viewTransforms{0}, projectionTransforms{0}, worldTransforms{0},
    modifiedTransforms{0};
std::atomic<std::uint64_t> constantUploads{0}, modifiedConstantUploads{0};
std::atomic<std::uint32_t> lastConstantRegister{0}, lastConstantCount{0};
SRWLOCK resourceLock = SRWLOCK_INIT;
SRWLOCK timingLock = SRWLOCK_INIT;
D3D8Timing::Sample timingTotals;
std::uint64_t lastPresentEntry = 0;
IDirect3DSurface8* systemSurface = nullptr;
IDirect3DDevice8* systemDevice = nullptr; // Own a reference while its surface is cached.
D3DSURFACE_DESC systemDesc{};
std::vector<std::uint8_t> pixels; // 16-bit format conversion scratch
thread_local bool insidePresent = false;
thread_local bool insideNativePresent = false, insideWinePresent = false;
D3D8Capture::PresentDeviceCallback presentDeviceCallback = nullptr;
void* presentDeviceUser = nullptr;
D3D8Capture::TransportCallback transportCallback = nullptr;
D3D8Capture::DesktopPresent desktopPresent = nullptr;
D3D8Capture::PresentResult presentResult = nullptr;
void (*transportReset)() = nullptr;
void (*transportSuspend)() = nullptr;
thread_local bool transportStarted = false;

template <class T> void Release(T*& resource) {
    if (resource) {
        resource->Release();
        resource = nullptr;
    }
}

struct StereoReadbackSurface {
    IDirect3DDevice8* device = nullptr;
    IDirect3DSurface8* target = nullptr;
    D3DSURFACE_DESC description{};
    VRIPC::EyeMetadata left{};

    void Reset() {
        Release(target);
        Release(device);
        description = {};
        left = {};
    }

    void Prepare(IDirect3DDevice8* source, const D3DSURFACE_DESC& desc) {
        if (device == source && description.Width == desc.Width && description.Height == desc.Height &&
            description.Format == desc.Format && description.MultiSampleType == desc.MultiSampleType)
            return;
        Reset();
        device = source;
        device->AddRef();
        description = desc;
        // A lockable target lets the D3D8 driver stage both eyes in one
        // read-only lock. CopyRects to an image surface adds a separate readback.
        if (FAILED(device->CreateRenderTarget(desc.Width * 2, desc.Height, desc.Format, D3DMULTISAMPLE_NONE,
                                              TRUE, &target)))
            Release(target);
    }
} stereo;

bool Convertible(D3DFORMAT format) {
    return format == D3DFMT_A8R8G8B8 || format == D3DFMT_X8R8G8B8 || format == D3DFMT_R5G6B5 ||
           format == D3DFMT_X1R5G5B5 || format == D3DFMT_A1R5G5B5;
}

// Expand one 16-bit row into tightly packed BGRA bytes with opaque alpha.
void ExpandRow16(std::uint8_t* output, const std::uint8_t* input, std::uint32_t width, unsigned bitsRed,
                 unsigned bitsGreen, unsigned bitsBlue) {
    const unsigned shiftGreen = bitsBlue, shiftRed = bitsBlue + bitsGreen;
    const unsigned scaleRed = 8 - bitsRed, scaleGreen = 8 - bitsGreen, scaleBlue = 8 - bitsBlue;
    for (std::uint32_t x = 0; x < width; ++x) {
        std::uint16_t pixel;
        std::memcpy(&pixel, input + x * 2, 2);
        const unsigned red = (pixel >> shiftRed) & ((1u << bitsRed) - 1u);
        const unsigned green = (pixel >> shiftGreen) & ((1u << bitsGreen) - 1u);
        const unsigned blue = pixel & ((1u << bitsBlue) - 1u);
        std::uint8_t* out = output + x * 4;
        out[0] = static_cast<std::uint8_t>((blue << scaleBlue) | (blue >> (2 * scaleBlue)));
        out[1] = static_cast<std::uint8_t>((green << scaleGreen) | (green >> (2 * scaleGreen)));
        out[2] = static_cast<std::uint8_t>((red << scaleRed) | (red >> (2 * scaleRed)));
        out[3] = 255;
    }
}

HRESULT Capture(IDirect3DDevice8* device, D3D8Timing::Sample& timing) {
    IDirect3DSurface8* backbuffer = nullptr;
    HRESULT result = device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backbuffer);
    if (FAILED(result))
        return result;
    D3DSURFACE_DESC description{};
    result = backbuffer->GetDesc(&description);
    if (SUCCEEDED(result)) {
        lastFormatCode = static_cast<std::uint32_t>(description.Format);
        if (!Convertible(description.Format))
            result = E_NOTIMPL;
        std::size_t bytes = 0;
        if (!VRIPC::ImageBytes(description.Width, description.Height, description.Width * 4, bytes))
            result = D3DERR_INVALIDCALL;
    }
    if (FAILED(result)) {
        Release(backbuffer);
        return result;
    }
    // D3D8 has no GetRenderTargetData; CopyRects into a cached system-memory
    // image surface of the identical format is the supported readback path.
    if (!systemSurface || systemDevice != device || systemDesc.Width != description.Width ||
        systemDesc.Height != description.Height || systemDesc.Format != description.Format) {
        Release(systemSurface);
        Release(systemDevice);
        systemDesc = D3DSURFACE_DESC{};
        result = device->CreateImageSurface(description.Width, description.Height, description.Format,
                                            &systemSurface);
        if (SUCCEEDED(result)) {
            result = systemSurface->GetDesc(&systemDesc);
            if (SUCCEEDED(result)) {
                systemDevice = device;
                systemDevice->AddRef();
            } else
                Release(systemSurface);
        }
    }
    if (SUCCEEDED(result)) {
        const auto start = FrameMetrics::Counter();
        result = GPUBufferProfile::Timed(GPUBufferProfile::Readback, [&]() {
            return device->CopyRects(backbuffer, nullptr, 0, systemSurface, nullptr);
        });
        timing.copyRects.Add(FrameMetrics::Microseconds(start), SUCCEEDED(result));
    }
    Release(backbuffer);
    if (FAILED(result))
        return result;
    D3DLOCKED_RECT lock{};
    const auto lockStart = FrameMetrics::Counter();
    result = GPUBufferProfile::Timed(GPUBufferProfile::PixelMap, [&]() {
        return systemSurface->LockRect(&lock, nullptr, D3DLOCK_READONLY);
    });
    timing.lockRect.Add(FrameMetrics::Microseconds(lockStart), SUCCEEDED(result));
    if (FAILED(result))
        return result;
    const std::uint32_t width = description.Width, height = description.Height;
    const auto frameId = captured.fetch_add(1) + 1;
    const auto publish = [&](const std::uint8_t* data, bool opaque, std::uint32_t pitch) {
        const auto start = FrameMetrics::Counter();
        const bool success =
            callback(data, opaque, width, height, pitch, frameId, GetTickCount(), callbackUser);
        timing.publish.Add(FrameMetrics::Microseconds(start), success);
        return success;
    };
    const bool accepted = [&]() {
        if (description.Format == D3DFMT_A8R8G8B8 || description.Format == D3DFMT_X8R8G8B8)
            return publish(static_cast<const std::uint8_t*>(lock.pBits), true,
                           static_cast<std::uint32_t>(lock.Pitch));
        const std::size_t row = std::size_t(width) * 4;
        try {
            pixels.resize(row * height);
        } catch (const std::bad_alloc&) {
            result = E_OUTOFMEMORY;
            return false;
        }
        const bool sixBitGreen = description.Format == D3DFMT_R5G6B5;
        for (std::uint32_t y = 0; y < height; ++y)
            ExpandRow16(pixels.data() + y * row,
                        static_cast<const std::uint8_t*>(lock.pBits) + std::size_t(y) * lock.Pitch, width, 5,
                        sixBitGreen ? 6 : 5, 5);
        return publish(pixels.data(), false, static_cast<std::uint32_t>(row));
    }();
    if (!accepted)
        ++callbackDrops;
    systemSurface->UnlockRect();
    lastWidth = width;
    lastHeight = height;
    return result;
}
} // namespace

namespace D3D8Capture {
void SetTransportCallbacks(TransportCallback frame, void (*reset)(), void (*suspend)()) {
    transportCallback = frame;
    transportReset = reset;
    transportSuspend = suspend;
}
void SetPresentPolicy(DesktopPresent present, PresentResult result) {
    desktopPresent = present;
    presentResult = result;
}

PairReadback ReadStereoEye(IDirect3DDevice8* device, unsigned eye, VRIPC::EyeMetadata metadata,
                           D3D8Timing::Sample& timing, PackedPairCallback publish) {
    if (!device || eye > 1 || !publish)
        return PairReadback::Unavailable;
    const auto left = stereo.left;
    stereo.left = {};
    if (eye == 1 && left.poseValid != VRIPC::kSceneFrame)
        return PairReadback::Unavailable;
    const auto fallback = eye == 0 ? PairReadback::Unavailable : PairReadback::Dropped;
    IDirect3DSurface8* back = nullptr;
    if (FAILED(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back)))
        return fallback;
    D3DSURFACE_DESC desc{};
    const HRESULT described = back->GetDesc(&desc);
    std::size_t bytes = 0;
    if (FAILED(described) || desc.MultiSampleType != D3DMULTISAMPLE_NONE ||
        (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8) ||
        !VRIPC::ImageBytes(desc.Width, desc.Height, desc.Width * 4, bytes)) {
        Release(back);
        return fallback;
    }
    metadata.width = desc.Width;
    metadata.height = desc.Height;
    metadata.stride = desc.Width * 4;
    if (eye == 0)
        stereo.Prepare(device, desc);
    else if (stereo.device != device || stereo.description.Format != desc.Format ||
             !StereoPair::Matches(left, metadata, VRIPC::kSceneFrame)) {
        Release(back);
        return fallback;
    }
    if (!stereo.target) {
        Release(back);
        return fallback;
    }
    const RECT source{0, 0, LONG(desc.Width), LONG(desc.Height)};
    const POINT destination{LONG(eye * desc.Width), 0};
    const auto copyStart = FrameMetrics::Counter();
    const auto copied = device->CopyRects(back, &source, 1, stereo.target, &destination);
    timing.copyRects.Add(FrameMetrics::Microseconds(copyStart), SUCCEEDED(copied));
    Release(back);
    if (FAILED(copied)) {
        Release(stereo.target);
        return fallback;
    }
    if (eye == 0) {
        stereo.left = metadata;
        return PairReadback::Pending;
    }

    D3DLOCKED_RECT lock{};
    const auto lockStart = FrameMetrics::Counter();
    const auto mapped = GPUBufferProfile::Timed(GPUBufferProfile::PixelMap, [&]() {
        return stereo.target->LockRect(&lock, nullptr, D3DLOCK_READONLY);
    });
    const bool valid = SUCCEEDED(mapped) && lock.pBits && lock.Pitch >= LONG(2 * metadata.stride);
    timing.lockRect.Add(FrameMetrics::Microseconds(lockStart), valid);
    bool accepted = false;
    if (valid) {
        const auto* pixels = static_cast<const std::uint8_t*>(lock.pBits);
        const auto publishStart = FrameMetrics::Counter();
        accepted =
            publish(left, metadata, pixels, pixels + metadata.stride, static_cast<std::uint32_t>(lock.Pitch));
        timing.publish.Add(FrameMetrics::Microseconds(publishStart), accepted);
        captured += 2;
        lastWidth = desc.Width;
        lastHeight = desc.Height;
        lastFormatCode = desc.Format;
        if (!accepted)
            ++callbackDrops;
    }
    if (SUCCEEDED(mapped))
        stereo.target->UnlockRect();
    if (!valid)
        Release(stereo.target);
    return accepted ? PairReadback::Published : PairReadback::Dropped;
}

HRESULT __cdecl WinePresentHook(void* swapchain, const RECT* source, const RECT* dest, HWND window,
                                unsigned interval, std::uint32_t flags) {
    // Wine marshals this call to its own render thread later. Modify its
    // per-call interval before that handoff, only while our actual D3D8
    // Present is on this thread's stack. Other callers and reentry pass through.
    if (!insideNativePresent || insideWinePresent)
        return originalWinePresent(swapchain, source, dest, window, interval, flags);
    insideWinePresent = true;
    const unsigned effective =
        D3D8Presentation::EffectiveInterval(interval, true, enabled.load(), disableVSync.load());
    ++winePresents;
    lastRequestedInterval = interval;
    lastEffectiveInterval = effective;
    if (effective != interval)
        ++vsyncOverrides;
    const HRESULT result = originalWinePresent(swapchain, source, dest, window, effective, flags);
    insideWinePresent = false;
    return result;
}

HRESULT STDMETHODCALLTYPE SetConstantHook(IDirect3DDevice8* device, DWORD registerIndex, const void* data,
                                          DWORD constantCount) {
    ++constantUploads;
    lastConstantRegister = registerIndex;
    lastConstantCount = constantCount;
    if (constantCallback && data && constantCount > 0 && constantCount <= kMaxShaderConstants &&
        registerIndex < kMaxShaderConstants && constantCount <= kMaxShaderConstants - registerIndex) {
        float rows[kMaxShaderConstants * 4];
        std::memcpy(rows, data, std::size_t(constantCount) * 4 * sizeof(float));
        if (constantCallback(device, reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)),
                             static_cast<unsigned>(registerIndex), data, rows,
                             static_cast<unsigned>(constantCount), constantUser)) {
            ++modifiedConstantUploads;
            return originalSetConstant(device, registerIndex, rows, constantCount);
        }
    }
    return originalSetConstant(device, registerIndex, data, constantCount);
}

HRESULT STDMETHODCALLTYPE SetTransformHook(IDirect3DDevice8* device, D3DTRANSFORMSTATETYPE state,
                                           const D3DMATRIX* matrix) {
    // Glacier Contracts leaves D3DTS_VIEW identity and concatenates the camera
    // into WORLD; an older Glacier build may set a real VIEW. Forward VIEW,
    // PROJECTION and WORLD so the module can steer whichever the engine uses.
    if (state == D3DTS_VIEW)
        ++viewTransforms;
    else if (state == D3DTS_PROJECTION)
        ++projectionTransforms;
    else if (state == D3DTS_WORLD)
        ++worldTransforms;
    if (transformCallback && matrix &&
        (state == D3DTS_VIEW || state == D3DTS_PROJECTION || state == D3DTS_WORLD)) {
        const int kind = state == D3DTS_VIEW ? 0 : state == D3DTS_PROJECTION ? 1 : 2;
        D3DMATRIX modified = *matrix;
        if (transformCallback(kind, reinterpret_cast<float*>(&modified), transformUser)) {
            ++modifiedTransforms;
            return originalSetTransform(device, state, &modified);
        }
    }
    return originalSetTransform(device, state, matrix);
}

HRESULT STDMETHODCALLTYPE PresentHook(IDirect3DDevice8* device, const RECT* source, const RECT* dest,
                                      HWND window, const RGNDATA* dirty) {
    ++presents;
    if (insidePresent)
        return GPUBufferProfile::Timed(GPUBufferProfile::NativePresent, [&]() {
            return originalPresent(device, source, dest, window, dirty);
        });
    insidePresent = true;
    GPUBufferProfile::DeviceFrame<8, IDirect3DDevice8, IDirect3DVertexBuffer8, IDirect3DIndexBuffer8>(
        device, D3DPOOL_DEFAULT, D3DFMT_INDEX16);
    const auto entry = FrameMetrics::Counter();
    D3D8Timing::Sample timing;
    // Overlay draws (tracked hands) go into the scene before the readback.
    const bool captureEnabled = enabled.load();
    if (captureEnabled && presentDeviceCallback)
        presentDeviceCallback(device, presentDeviceUser);
    // Read before Present: discard swap effects may leave the backbuffer
    // undefined after the blit.
    HRESULT captureResult = E_FAIL;
    if (captureEnabled && callback) {
        GPUBufferProfile::Scope bufferCapture(GPUBufferProfile::Capture);
        AcquireSRWLockExclusive(&resourceLock);
        const bool handled = transportCallback && transportCallback(device, timing, callbackUser);
        transportStarted = transportCallback != nullptr;
        captureResult = handled ? S_OK : Capture(device, timing);
        lastCaptureResult = captureResult;
        if (FAILED(captureResult))
            ++failures;
        ReleaseSRWLockExclusive(&resourceLock);
    } else if (transportStarted) {
        AcquireSRWLockExclusive(&resourceLock);
        if (transportSuspend)
            transportSuspend();
        stereo.Reset();
        transportStarted = false;
        ReleaseSRWLockExclusive(&resourceLock);
    }
    const auto presentStart = FrameMetrics::Counter();
    const bool present = !desktopPresent || desktopPresent(device, SUCCEEDED(captureResult));
    HRESULT result = S_OK;
    if (present) {
        insideNativePresent = true;
        result = GPUBufferProfile::Timed(GPUBufferProfile::NativePresent, [&]() {
            return originalPresent(device, source, dest, window, dirty);
        });
        insideNativePresent = false;
        timing.present.Add(FrameMetrics::Microseconds(presentStart), SUCCEEDED(result));
    }
    if (presentResult)
        presentResult(device, present, SUCCEEDED(result));
    AcquireSRWLockExclusive(&timingLock);
    if (lastPresentEntry && entry > lastPresentEntry)
        timingTotals.presentInterval.Add(FrameMetrics::BetweenMicroseconds(lastPresentEntry, entry));
    if (entry > lastPresentEntry)
        lastPresentEntry = entry;
    const auto accumulate = [](D3D8Timing::Counter& total, const D3D8Timing::Counter& sample) {
        total.microseconds += sample.microseconds;
        total.calls += sample.calls;
        total.failures += sample.failures;
    };
    accumulate(timingTotals.copyRects, timing.copyRects);
    accumulate(timingTotals.lockRect, timing.lockRect);
    accumulate(timingTotals.publish, timing.publish);
    accumulate(timingTotals.present, timing.present);
    ReleaseSRWLockExclusive(&timingLock);
    if (boundaryCallback)
        boundaryCallback(callbackUser);
    lastPresentResult = result;
    insidePresent = false;
    return result; // a failed readback never breaks the game
}

HRESULT STDMETHODCALLTYPE ResetHook(IDirect3DDevice8* device, D3DPRESENT_PARAMETERS* parameters) {
    GPUBufferProfile::ResetDevices();
    // Drop the cached image surface with the device's swapchain state so a
    // resolution change recreates it at the new format.
    AcquireSRWLockExclusive(&resourceLock);
    if (transportReset)
        transportReset();
    stereo.Reset();
    Release(systemSurface);
    Release(systemDevice);
    systemDesc = D3DSURFACE_DESC{};
    ReleaseSRWLockExclusive(&resourceLock);
    // D3D8 requires FullScreen_PresentationInterval=DEFAULT when Windowed.
    // The Wine per-Present override needs no Reset and leaves every parameter
    // and the game's own device-resource recovery protocol untouched.
    return originalReset(device, parameters);
}

bool Install(FrameCallback onFrame, void* user, FrameBoundaryCallback onBoundary,
             TransformCallback onTransform, void* onTransformUser, const wchar_t* d3d8Path,
             ConstantCallback onConstants, void* onConstantUser, PresentDeviceCallback onPresentDevice,
             void* onPresentDeviceUser, IDirect3DDevice8* existingDevice) {
    if (installed.load())
        return true;
    if (!onFrame) {
        installResult = E_INVALIDARG;
        return false;
    }
    installResult = S_OK;
    HMODULE module = d3d8Path ? nullptr : GetModuleHandleW(L"d3d8.dll");
    if (!module) {
        module = LoadLibraryExW(d3d8Path ? d3d8Path : L"d3d8.dll", nullptr,
                                d3d8Path ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
        if (!module) {
            installResult = HRESULT_FROM_WIN32(GetLastError());
            return false;
        }
    }
    const auto create8 =
        reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(module, "Direct3DCreate8"));
    if (!create8) {
        installResult = E_FAIL;
        return false;
    }
    const wchar_t* className = L"Hitman2VRD3D8Probe";
    HINSTANCE instance = GetModuleHandleW(nullptr);
    bool registered = false;
    HWND window = nullptr;
    IDirect3D8* d3d = nullptr;
    IDirect3DDevice8* device = nullptr;
    HRESULT result = S_OK;
    if (existingDevice) {
        // Injection commonly finishes after H2 has acquired exclusive D3D8
        // ownership. A second windowed HAL/REF probe then returns DEVICELOST
        // although the game's device and its shared methods are valid.
        // Hold the supplied interface only while installing those same hooks.
        device = existingDevice;
        device->AddRef();
    } else {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = instance;
        wc.lpszClassName = className;
        registered = RegisterClassW(&wc) != 0;
        if (!registered && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            installResult = HRESULT_FROM_WIN32(GetLastError());
            return false;
        }
        window = CreateWindowExW(0, className, L"", WS_OVERLAPPED, 0, 0, 16, 16, nullptr, nullptr, instance,
                                 nullptr);
        result = window ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        if (SUCCEEDED(result))
            d3d = create8(D3D_SDK_VERSION);
        if (d3d) {
            D3DDISPLAYMODE mode{};
            result = d3d->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &mode);
            if (SUCCEEDED(result)) {
                D3DPRESENT_PARAMETERS pp{};
                pp.Windowed = TRUE;
                pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
                pp.hDeviceWindow = window;
                pp.BackBufferWidth = pp.BackBufferHeight = 16;
                pp.BackBufferFormat = mode.Format;
                result = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                           D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp,
                                           &device);
                if (FAILED(result))
                    result = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_REF, window,
                                               D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED,
                                               &pp, &device);
            }
        } else if (SUCCEEDED(result))
            result = E_FAIL;
    }
    void* targets[4]{};
    bool created[4]{}, queued[4]{};
    if (SUCCEEDED(result) && device) {
        auto** deviceTable = *reinterpret_cast<void***>(device);
        targets[0] = deviceTable[kPresentSlot];
        targets[1] = deviceTable[kResetSlot];
        if (onTransform)
            targets[2] = deviceTable[kSetTransformSlot];
        if (onConstants)
            targets[3] = deviceTable[kSetConstantSlot];
        void* detours[] = {reinterpret_cast<void*>(&PresentHook), reinterpret_cast<void*>(&ResetHook),
                           reinterpret_cast<void*>(&SetTransformHook),
                           reinterpret_cast<void*>(&SetConstantHook)};
        void** originals[] = {
            reinterpret_cast<void**>(&originalPresent), reinterpret_cast<void**>(&originalReset),
            reinterpret_cast<void**>(&originalSetTransform), reinterpret_cast<void**>(&originalSetConstant)};
        for (unsigned i = 0; i < 4; ++i) {
            if (!targets[i])
                continue;
            MH_STATUS status = MH_CreateHook(targets[i], detours[i], originals[i]);
            if (status != MH_OK) {
                result = E_FAIL;
                installResult = static_cast<std::int32_t>(status);
                break;
            }
            created[i] = true;
        }
        if (SUCCEEDED(result)) {
            callback = onFrame;
            presentDeviceCallback = onPresentDevice;
            presentDeviceUser = onPresentDeviceUser;
            callbackUser = user;
            boundaryCallback = onBoundary;
            transformCallback = onTransform;
            transformUser = onTransformUser;
            constantCallback = onConstants;
            constantUser = onConstantUser;
            for (unsigned i = 0; i < 4; ++i) {
                if (!created[i])
                    continue;
                MH_STATUS status = MH_QueueEnableHook(targets[i]);
                if (status != MH_OK) {
                    result = E_FAIL;
                    installResult = static_cast<std::int32_t>(status);
                    break;
                }
                queued[i] = true;
            }
            if (SUCCEEDED(result)) {
                MH_STATUS status = MH_ApplyQueued();
                if (status != MH_OK) {
                    result = E_FAIL;
                    installResult = static_cast<std::int32_t>(status);
                }
            }
        }
        if (FAILED(result)) {
            for (unsigned i = 0; i < 4; ++i) {
                if (created[i]) {
                    if (queued[i])
                        MH_DisableHook(targets[i]);
                    MH_RemoveHook(targets[i]);
                }
            }
            callback = nullptr;
            callbackUser = nullptr;
            boundaryCallback = nullptr;
            transformCallback = nullptr;
            transformUser = nullptr;
            constantCallback = nullptr;
            constantUser = nullptr;
            originalPresent = nullptr;
            originalReset = nullptr;
            originalSetTransform = nullptr;
            originalSetConstant = nullptr;
        }
    }
    if (SUCCEEDED(result)) {
        // Optional: refuse unknown Wine versions, other wrappers and native
        // D3D8 without weakening the ordinary capture-hook installation.
        if (void* wineTarget = D3D8WinePresent::VerifiedTarget(module)) {
            const auto status = MH_CreateHook(wineTarget, reinterpret_cast<void*>(&WinePresentHook),
                                              reinterpret_cast<void**>(&originalWinePresent));
            if (status == MH_OK) {
                if (MH_EnableHook(wineTarget) == MH_OK)
                    vsyncHookInstalled = true;
                else {
                    MH_RemoveHook(wineTarget);
                    originalWinePresent = nullptr;
                }
            }
        }
    }
    Release(device);
    Release(d3d);
    if (window)
        DestroyWindow(window);
    if (registered)
        UnregisterClassW(className, instance);
    if (FAILED(result)) {
        if (installResult.load() == S_OK)
            installResult = result;
        return false;
    }
    installResult = S_OK;
    installed = true;
    return true;
}

void SetEnabled(bool value) {
    enabled = value && installed.load();
}
void SetDisableVSync(bool value) {
    disableVSync = value;
}

Stats Snapshot() {
    Stats stats{};
    stats.installed = installed.load();
    stats.enabled = enabled.load();
    stats.presentHook = originalPresent != nullptr;
    stats.resetHook = originalReset != nullptr;
    stats.constantHook = originalSetConstant != nullptr;
    stats.presents = presents.load();
    stats.captured = captured.load();
    stats.callbackDrops = callbackDrops.load();
    stats.failures = failures.load();
    stats.width = lastWidth.load();
    stats.height = lastHeight.load();
    stats.lastCaptureResult = lastCaptureResult.load();
    stats.lastPresentResult = lastPresentResult.load();
    stats.installResult = installResult.load();
    stats.formatCode = lastFormatCode.load();
    stats.viewTransforms = viewTransforms.load();
    stats.projectionTransforms = projectionTransforms.load();
    stats.worldTransforms = worldTransforms.load();
    stats.modifiedTransforms = modifiedTransforms.load();
    stats.constantUploads = constantUploads.load();
    stats.modifiedConstantUploads = modifiedConstantUploads.load();
    stats.lastConstantRegister = lastConstantRegister.load();
    stats.lastConstantCount = lastConstantCount.load();
    stats.vsyncHookInstalled = vsyncHookInstalled.load();
    stats.lastRequestedInterval = lastRequestedInterval.load();
    stats.lastEffectiveInterval = lastEffectiveInterval.load();
    stats.winePresents = winePresents.load();
    stats.vsyncOverrides = vsyncOverrides.load();
    AcquireSRWLockShared(&timingLock);
    stats.timings = timingTotals;
    ReleaseSRWLockShared(&timingLock);
    return stats;
}
} // namespace D3D8Capture
