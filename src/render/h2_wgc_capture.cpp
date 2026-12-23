#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include <atomic>
#include <cwchar>
#include "h2_wgc_capture.hpp"

namespace H2Wgc {
namespace {
using H2On12::Object;

struct PhysicalCoordinates {
    using SetDpi = HANDLE(WINAPI*)(HANDLE);
    static inline const auto set = reinterpret_cast<SetDpi>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
    HANDLE previous = set ? set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) : nullptr;
    ~PhysicalCoordinates() {
        if (previous)
            set(previous);
    }
};
struct EyeWindow {
    HWND window = nullptr;
    Object<IDirect3DSwapChain8> chain;
    Object<IDirect3DSurface8> buffer;
    void Close() {
        buffer.Reset();
        chain.Reset();
        if (window) {
            if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId())
                DestroyWindow(window);
            else
                PostMessageW(window, WM_CLOSE, 0, 0);
        }
        window = nullptr;
    }
};

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCHITTEST)
        return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    if (message == WM_NCDESTROY)
        RemovePropW(window, WindowGeneration);
    return DefWindowProcW(window, message, w, l);
}

Mapping mapping;
EyeWindow eyes[2];
Object<IDirect3DSurface8> stamp;
IDirect3DDevice8* owner = nullptr;
HWND focus = nullptr;
RECT screen{};
WindowOffer offer{};
Frame frame{};
bool gpuPair = false, openingPacked = false, disablePacked = false;
D3DFORMAT format = D3DFMT_UNKNOWN;
unsigned generation = 0, serial = 0;
DWORD offeredAt = 0, lastScene = 0, displayCheck = 0, retryAt = 0;
std::atomic<bool> active{false}, packedCapture{false};
std::atomic<Fault> lastFault{Fault::Inactive};
std::atomic<HRESULT> lastResult{S_OK};
std::atomic<std::uint64_t> submitted{0}, failed{0}, fallbacks{0};

void Stop() {
    if (active.exchange(false))
        ++fallbacks;
    packedCapture = false;
    if (offer.generation && mapping.view)
        Write(mapping.view->windows, WindowOffer{});
    frame = {};
    gpuPair = false;
    offer = {};
    for (auto& eye : eyes)
        eye.Close();
    stamp.Reset();
    owner = nullptr;
    focus = nullptr;
}
bool Fail(Fault fault, HRESULT result) {
    if (openingPacked || offer.Packed())
        disablePacked = true;
    openingPacked = false;
    lastFault = fault;
    lastResult = result;
    ++failed;
    Stop();
    retryAt = GetTickCount() + 2000;
    return false;
}
bool Check(HRESULT hr, Fault fault) {
    return SUCCEEDED(hr) || Fail(fault, hr);
}

bool MonitorRect(RECT& rect) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(focus, MONITOR_DEFAULTTOPRIMARY), &monitor))
        return false;
    rect = monitor.rcMonitor;
    return true;
}
bool Fits(const RECT& rect, unsigned width, unsigned height) {
    return rect.right > rect.left && rect.bottom > rect.top && width <= unsigned(rect.right - rect.left) &&
           height <= unsigned(rect.bottom - rect.top);
}

bool Open(IDirect3DDevice8* device, const D3DSURFACE_DESC& desc, DWORD now) {
    Stop();
    if (!ValidSize(desc.Width, desc.Height) || desc.MultiSampleType != D3DMULTISAMPLE_NONE ||
        (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8))
        return Fail(Fault::Backbuffer, E_INVALIDARG);
    D3DDEVICE_CREATION_PARAMETERS params{};
    if (SUCCEEDED(device->GetCreationParameters(&params)))
        focus = params.hFocusWindow;
    if (!MonitorRect(screen) || !Fits(screen, desc.Width, desc.Height))
        return Fail(Fault::Display, E_INVALIDARG);
    const auto pid = GetCurrentProcessId();
    const auto birth = ProcessCreation(GetCurrentProcess());
    if (!mapping.Open(pid, birth, true))
        return Fail(Fault::Window, E_FAIL);
    if (!++generation)
        ++generation;
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = WindowClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return Fail(Fault::Window, HRESULT_FROM_WIN32(GetLastError()));

    WindowOffer next{generation, desc.Width, desc.Height, {}};
    openingPacked = !disablePacked && Fits(screen, desc.Width * 2, desc.Height);
    const auto captureWidth = openingPacked ? desc.Width * 2 : desc.Width;
    for (unsigned side = 0; side < (openingPacked ? 1u : 2u); ++side) {
        auto& eye = eyes[side];
        // Showing a new top-level window during creation can deactivate H2.
        // Set its final position and show it in a single non-activating call.
        eye.window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, WindowClass,
                                     side ? L"Hitman 2 VR - right eye" : L"Hitman 2 VR - left eye", WS_POPUP,
                                     screen.left, screen.top, captureWidth, desc.Height, nullptr, nullptr,
                                     instance, nullptr);
        if (!eye.window ||
            !SetPropW(eye.window, WindowGeneration, reinterpret_cast<HANDLE>(std::uintptr_t(generation))) ||
            !SetWindowPos(eye.window, HWND_BOTTOM, screen.left, screen.top, captureWidth, desc.Height,
                          SWP_NOACTIVATE | SWP_SHOWWINDOW) ||
            !IsWindowVisible(eye.window))
            return Fail(Fault::Window, E_FAIL);
        next.handles[side] = reinterpret_cast<std::uintptr_t>(eye.window);

        D3DPRESENT_PARAMETERS swap{};
        swap.Windowed = TRUE;
        swap.hDeviceWindow = eye.window;
        swap.SwapEffect = D3DSWAPEFFECT_DISCARD;
        swap.BackBufferWidth = captureWidth;
        swap.BackBufferHeight = desc.Height;
        swap.BackBufferFormat = desc.Format;
        if (!Check(device->CreateAdditionalSwapChain(&swap, eye.chain.Put()), Fault::Swapchain) ||
            !Check(eye.chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, eye.buffer.Put()), Fault::Swapchain))
            return false;
    }
    if (!Check(device->CreateImageSurface(MarkerWidth, 1, desc.Format, stamp.Put()), Fault::Swapchain))
        return false;
    owner = device;
    format = desc.Format;
    offeredAt = displayCheck = now;
    offer = next;
    packedCapture = offer.Packed();
    openingPacked = false;
    lastFault = Fault::None;
    lastResult = S_OK;
    Write(mapping.view->windows, offer);
    return true;
}

bool ReceiverAlive() {
    Receiver reply{};
    const bool replied = Read(mapping.view->receiver, reply) && reply.generation == offer.generation;
    if (replied && reply.fault != Fault::None)
        return Fail(reply.fault, reply.result);
    const DWORD now = GetTickCount();
    const bool receiving = replied && reply.tick && DWORD(now - reply.tick) <= MaxAgeMs;
    if (active.exchange(receiving) && !receiving)
        ++fallbacks;
    const auto since = replied && reply.tick ? reply.tick : offeredAt;
    return DWORD(now - since) <= StartupMs || Fail(Fault::ConsumerTimeout, HRESULT_FROM_WIN32(WAIT_TIMEOUT));
}

bool TagEye(unsigned side) {
    D3DLOCKED_RECT locked{};
    if (!Check(stamp->LockRect(&locked, nullptr, 0), Fault::Marker))
        return false;
    if (!locked.pBits || locked.Pitch < LONG(MarkerWidth * 4)) {
        stamp->UnlockRect();
        return Fail(Fault::Marker, E_FAIL);
    }
    auto* bits = static_cast<std::uint32_t*>(locked.pBits);
    for (unsigned x = 0; x < MarkerWidth; ++x)
        bits[x] = MarkerPixel(frame.serial, offer.generation, side, x);
    const HRESULT unlock = stamp->UnlockRect();
    if (!Check(unlock, Fault::Marker))
        return false;
    const RECT one{0, 0, MarkerWidth, 1};
    const RECT sources[MarkerCount]{one, one};
    const POINT offsets[MarkerCount]{{LONG(MarkerX(offer.width, 0)), LONG(MarkerY(offer.height, 0))},
                                     {LONG(MarkerX(offer.width, 1)), LONG(MarkerY(offer.height, 1))}};
    return Check(owner->CopyRects(stamp.p, sources, MarkerCount, eyes[side].buffer.p, offsets),
                 Fault::Marker);
}
} // namespace

bool IsSystemD3D8() {
    const auto module = GetModuleHandleW(L"d3d8.dll");
    wchar_t path[MAX_PATH]{}, system[MAX_PATH]{}, wow[MAX_PATH]{};
    const auto length = module ? GetModuleFileNameW(module, path, MAX_PATH) : 0;
    if (!length || length == MAX_PATH)
        return false;
    auto* file = std::wcsrchr(path, L'\\');
    if (!file || _wcsicmp(file + 1, L"d3d8.dll"))
        return false;
    *file = 0;
    const auto nativeSize = GetSystemDirectoryW(system, MAX_PATH);
    const auto wowSize = GetSystemWow64DirectoryW(wow, MAX_PATH);
    return (nativeSize && nativeSize < MAX_PATH && !_wcsicmp(system, path)) ||
           (wowSize && wowSize < MAX_PATH && !_wcsicmp(wow, path));
}

CaptureResult Capture(IDirect3DDevice8* device, unsigned eye, const VRIPC::EyeMetadata& metadata) {
    const DWORD now = GetTickCount();
    const bool pairSelected = eye != 0 && gpuPair;
    const auto fallback = pairSelected ? CaptureResult::Drop : CaptureResult::Cpu;
    if (eye == 0) {
        frame = {};
        gpuPair = false;
        if (retryAt && static_cast<LONG>(now - retryAt) < 0)
            return fallback;
    } else if (!owner || !frame.eyes[0].frameId || metadata.frameId != frame.eyes[0].frameId + 1)
        return fallback;
    // Match the capture windows' physical coordinates through D3D8 Present
    // as well as creation. A DPI-virtualized destination can crop the stamps.
    PhysicalCoordinates coordinates;
    Object<IDirect3DSurface8> back;
    D3DSURFACE_DESC desc{};
    if (!Check(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, back.Put()), Fault::Backbuffer) ||
        !Check(back->GetDesc(&desc), Fault::Backbuffer))
        return fallback;
    const bool changed =
        device != owner || desc.Width != offer.width || desc.Height != offer.height || desc.Format != format;
    if (changed && (eye != 0 || !Open(device, desc, now)))
        return fallback;
    if (eye == 0 && DWORD(now - displayCheck) >= 500) {
        RECT current{};
        displayCheck = now;
        if (!MonitorRect(current) || !EqualRect(&current, &screen)) {
            Fail(Fault::Display, E_INVALIDARG);
            return fallback;
        }
    }
    if (eye == 0 && !ReceiverAlive())
        return fallback;
    lastScene = now;

    const bool packed = offer.Packed();
    const RECT source{0, 0, LONG(desc.Width), LONG(desc.Height)};
    const POINT destination{LONG(eye * desc.Width), 0};
    const auto copied = packed ? device->CopyRects(back.p, &source, 1, eyes[0].buffer.p, &destination)
                               : device->CopyRects(back.p, nullptr, 0, eyes[eye].buffer.p, nullptr);
    if (!Check(copied, Fault::Copy))
        return fallback;
    auto& view = frame.eyes[eye];
    view = metadata;
    view.width = desc.Width;
    view.height = desc.Height;
    view.stride = desc.Width * 4;
    if (eye == 0) {
        gpuPair = active.load();
        return gpuPair ? CaptureResult::Gpu : CaptureResult::Cpu;
    }

    if (!++serial)
        ++serial;
    frame.serial = serial;
    frame.generation = offer.generation;
    if (!PairMetadata(frame, offer)) {
        Fail(Fault::Marker, E_INVALIDARG);
        return fallback;
    }
    if (!TagEye(0) || (!packed && !TagEye(1)))
        return fallback;
    Write(mapping.view->frames[frame.serial % SlotCount], frame);
    for (unsigned stream = 0; stream < offer.Streams(); ++stream)
        if (!Check(eyes[stream].chain->Present(nullptr, nullptr, nullptr, nullptr), Fault::Present))
            return fallback;
    ++submitted;
    frame = {};
    gpuPair = false;
    return pairSelected ? CaptureResult::Gpu : CaptureResult::Cpu;
}
void Idle() {
    if (owner && DWORD(GetTickCount() - lastScene) > 900)
        Stop();
}
void Reset() {
    Stop();
    retryAt = 0;
}
ProducerStats ProducerSnapshot() {
    return {submitted.load(), failed.load(),     fallbacks.load(),    active.load(),
            lastFault.load(), lastResult.load(), packedCapture.load()};
}
} // namespace H2Wgc
