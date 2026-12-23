// Isolated production-hook ABI fixture. Optional --backend loads a private
// hidden-window device from the named DLL; no game, VR host, IPC or input.
#include "render/d3d8_capture.cpp"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <algorithm>

namespace {
unsigned checks = 0;
void Check(bool value, const char* label) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
struct Arguments {
    void* chain;
    const RECT* source;
    const RECT* dest;
    HWND window;
    unsigned interval;
    std::uint32_t flags;
};
Arguments calls[8]{};
unsigned callCount = 0;
bool recurse = false;
HRESULT expectedResult = S_OK;
RECT src{1, 2, 3, 4}, dst{5, 6, 7, 8};
void* chain = reinterpret_cast<void*>(0x12345678u);
HWND targetWindow = reinterpret_cast<HWND>(0x87654321u);
HRESULT __cdecl WineSpy(void* c, const RECT* s, const RECT* d, HWND w, unsigned interval,
                        std::uint32_t flags) {
    Check(callCount < 8, "spy storage bounded");
    calls[callCount++] = {c, s, d, w, interval, flags};
    if (recurse) {
        recurse = false;
        D3D8Capture::WinePresentHook(c, s, d, w, 4, flags);
    }
    return expectedResult;
}
HRESULT STDMETHODCALLTYPE PresentSpy(IDirect3DDevice8*, const RECT* s, const RECT* d, HWND w,
                                     const RGNDATA*) {
    return D3D8Capture::WinePresentHook(chain, s, d, w, D3D8Presentation::kWineDefault, 0xabcdef01u);
}
D3DPRESENT_PARAMETERS resetInput{};
HRESULT STDMETHODCALLTYPE ResetSpy(IDirect3DDevice8*, D3DPRESENT_PARAMETERS* parameters) {
    Check(parameters && !std::memcmp(parameters, &resetInput, sizeof(resetInput)),
          "Reset forwards every original presentation field");
    return expectedResult;
}
void CheckArguments(unsigned interval) {
    Check(callCount && calls[0].chain == chain && calls[0].source == &src && calls[0].dest == &dst &&
              calls[0].window == targetWindow && calls[0].interval == interval &&
              calls[0].flags == 0xabcdef01u,
          "all six native arguments retain identity except the authorized interval");
}
DWORD WINAPI ForeignThread(void*) {
    D3D8Capture::WinePresentHook(chain, &src, &dst, targetWindow, 3, 0xabcdef01u);
    return 0;
}
bool Frame(const std::uint8_t*, bool, std::uint32_t, std::uint32_t, std::uint32_t, std::uint64_t,
           std::uint32_t, void*) {
    return true;
}
void MockAdapter() {
    originalWinePresent = WineSpy;
    originalPresent = PresentSpy;
    originalReset = ResetSpy;
    for (HRESULT result : {S_OK, E_FAIL, D3DERR_DEVICELOST, D3DERR_INVALIDCALL}) {
        expectedResult = result;
        callCount = 0;
        enabled = true;
        D3D8Capture::SetDisableVSync(true);
        Check(D3D8Capture::PresentHook(nullptr, &src, &dst, targetWindow, nullptr) == result,
              "Present retains success and failure HRESULTs");
        CheckArguments(0);
        Check(!insideNativePresent && !insidePresent && !insideWinePresent,
              "all thread-local guards restored after Present");
    }
    callCount = 0;
    enabled = false;
    D3D8Capture::PresentHook(nullptr, &src, &dst, targetWindow, nullptr);
    CheckArguments(D3D8Presentation::kWineDefault);
    callCount = 0;
    enabled = true;
    D3D8Capture::SetDisableVSync(false);
    D3D8Capture::PresentHook(nullptr, &src, &dst, targetWindow, nullptr);
    CheckArguments(D3D8Presentation::kWineDefault);
    D3D8Capture::SetDisableVSync(true);
    callCount = 0;
    recurse = true;
    D3D8Capture::PresentHook(nullptr, &src, &dst, targetWindow, nullptr);
    Check(callCount == 2 && calls[0].interval == 0 && calls[1].interval == 4,
          "recursive Wine call passes original interval without reapplying policy");
    const auto before = winePresents.load();
    callCount = 0;
    insideNativePresent = true;
    HANDLE thread = CreateThread(nullptr, 0, ForeignThread, nullptr, 0, nullptr);
    Check(thread && WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0,
          "independent foreign caller returns");
    CloseHandle(thread);
    insideNativePresent = false;
    CheckArguments(3);
    Check(winePresents.load() == before, "another thread cannot inherit the native Present guard");
    for (bool windowed : {false, true}) {
        resetInput = {};
        resetInput.Windowed = windowed;
        resetInput.BackBufferWidth = 1234;
        resetInput.BackBufferHeight = 567;
        resetInput.BackBufferFormat = D3DFMT_X8R8G8B8;
        resetInput.BackBufferCount = 1;
        resetInput.hDeviceWindow = targetWindow;
        resetInput.SwapEffect = D3DSWAPEFFECT_DISCARD;
        resetInput.FullScreen_PresentationInterval =
            windowed ? D3DPRESENT_INTERVAL_DEFAULT : D3DPRESENT_INTERVAL_ONE;
        for (HRESULT result : {S_OK, D3DERR_DEVICELOST}) {
            expectedResult = result;
            auto copy = resetInput;
            Check(D3D8Capture::ResetHook(nullptr, &copy) == result,
                  "Reset preserves success and lost-device HRESULTs");
        }
    }
    originalWinePresent = nullptr;
    originalPresent = nullptr;
    originalReset = nullptr;
    enabled = false;
    expectedResult = S_OK;
}
void Benchmark(IDirect3DDevice8* device) {
    constexpr unsigned frames = 60;
    D3D8Capture::SetEnabled(true);
    for (unsigned trial = 0; trial < 6; ++trial) {
        const bool disable = (trial & 1) != 0;
        D3D8Capture::SetDisableVSync(disable);
        const auto render = [&]() {
            Check(SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff102030u, 1, 0)),
                  "benchmark clear succeeds");
            Check(SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr)),
                  "benchmark Present succeeds");
        };
        for (unsigned warmup = 0; warmup < 4; ++warmup)
            render();
        const auto before = D3D8Capture::Snapshot();
        std::vector<std::uint64_t> intervals;
        intervals.reserve(frames - 1);
        std::uint64_t previous = 0;
        const auto start = FrameMetrics::Counter();
        for (unsigned frame = 0; frame < frames; ++frame) {
            const auto entry = FrameMetrics::Counter();
            if (previous)
                intervals.push_back(FrameMetrics::BetweenMicroseconds(previous, entry));
            previous = entry;
            render();
        }
        const double wallMs = FrameMetrics::Microseconds(start) / 1000.;
        const auto after = D3D8Capture::Snapshot();
        const auto timing = D3D8Timing::Since(after.timings, before.timings);
        std::sort(intervals.begin(), intervals.end());
        const double medianMs = intervals[intervals.size() / 2] / 1000.;
        Check(after.winePresents - before.winePresents == frames &&
                  after.lastRequestedInterval == D3D8Presentation::kWineDefault,
              "benchmark retains the same original Wine request for every measured native Present");
        Check(after.lastEffectiveInterval == (disable ? 0 : D3D8Presentation::kWineDefault),
              "benchmark interval matches the selected per-call policy");
        std::printf("{\"privateWineTrial\":%u,\"disableVSync\":%s,\"frames\":%u,\"width\":320,\"height\":240,"
                    "\"hiddenWindow\":true,"
                    "\"requestedInterval\":%u,\"effectiveInterval\":%u,\"medianPresentIntervalMs\":%.3f,"
                    "\"privatePresentHz\":%.2f,"
                    "\"nativePresentMeanMs\":%.3f,\"copyRectsMeanMs\":%.3f,\"lockRectMeanMs\":%.3f,"
                    "\"limit\":\"Private clear/readback workload, callback does no pixel copy; not game FPS "
                    "or headset proof\"}\n",
                    trial, disable ? "true" : "false", frames, after.lastRequestedInterval,
                    after.lastEffectiveInterval, medianMs, wallMs > 0 ? frames * 1000. / wallMs : 0,
                    D3D8Timing::MeanMs(timing.present), D3D8Timing::MeanMs(timing.copyRects),
                    D3D8Timing::MeanMs(timing.lockRect));
    }
}
void NativeAdapter(const wchar_t* path, bool benchmark) {
    Check(path && std::wcslen(path) > 3 && path[1] == L':',
          "native fixture requires an absolute backend DLL path");
    const auto module = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    Check(module != nullptr, "explicit private backend loads");
    void* imported = D3D8WinePresent::ImportedPresent(module);
    Check(imported && D3D8WinePresent::VerifiedTarget(module) == imported,
          "exact inspected Wine pair and genuine live imported symbol accepted");
    Check(!D3D8WinePresent::VerifiedTarget(GetModuleHandleW(L"kernel32.dll")), "foreign module rejected");
    auto wrong = D3D8WinePresent::kD3D8Hash;
    wrong[0] ^= 1;
    Check(!D3D8WinePresent::MatchesFile(module, 289136, wrong),
          "same binary with an unrecognized fingerprint refused");
    Check(!D3D8WinePresent::MatchesFile(module, 289137, D3D8WinePresent::kD3D8Hash),
          "unexpected binary length refused");
    const auto create =
        reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(module, "Direct3DCreate8"));
    auto* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    Check(d3d != nullptr, "private D3D8 interface creates");
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"H2PrivateWineIntervalFixture";
    Check(RegisterClassW(&wc) != 0, "private window class registered");
    HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0,
                                  320, 240, nullptr, nullptr, wc.hInstance, nullptr);
    Check(window && !IsWindowVisible(window), "private fixture window stays hidden");
    D3DDISPLAYMODE mode{};
    Check(SUCCEEDED(d3d->GetAdapterDisplayMode(0, &mode)), "private adapter display mode available");
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.BackBufferWidth = 320;
    pp.BackBufferHeight = 240;
    pp.BackBufferFormat = mode.Format;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    IDirect3DDevice8* device = nullptr;
    Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                      &device)),
          "hidden private hardware device creates");
    Check(MH_Initialize() == MH_OK, "private hook engine initialized");
    Check(D3D8Capture::Install(Frame, nullptr, nullptr, nullptr, nullptr, path),
          "production capture and verified interval hooks install");
    Check(D3D8Capture::Snapshot().vsyncHookInstalled,
          "production snapshot confirms the exact Wine pacing hook");
    for (unsigned step = 0; step < 4; ++step) {
        const bool capture = step != 0, disable = step == 1 || step == 3;
        D3D8Capture::SetEnabled(capture);
        D3D8Capture::SetDisableVSync(disable);
        Check(SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff102030u, 1, 0)),
              "native fixture clear succeeds");
        const auto before = D3D8Capture::Snapshot();
        Check(SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr)),
              "real production-hooked Present succeeds");
        const auto after = D3D8Capture::Snapshot();
        Check(after.winePresents == before.winePresents + 1 &&
                  after.lastRequestedInterval == D3D8Presentation::kWineDefault,
              "actual native windowed request observed as Wine DEFAULT");
        Check(after.lastEffectiveInterval == (capture && disable ? 0 : D3D8Presentation::kWineDefault),
              "VR and setting toggles alter only the per-call Wine interval");
        if (step == 1) {
            auto reset = pp;
            Check(SUCCEEDED(device->Reset(&reset)), "real Reset succeeds during VR capture");
            Check(reset.Windowed && reset.FullScreen_PresentationInterval == D3DPRESENT_INTERVAL_DEFAULT,
                  "windowed public D3D8 interval remains legal DEFAULT across Reset");
        }
    }
    if (benchmark)
        Benchmark(device);
    D3D8Capture::SetEnabled(false);
    Check(SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr)),
          "final disabled native Present restores request");
    Check(D3D8Capture::Snapshot().lastEffectiveInterval == D3D8Presentation::kWineDefault,
          "VR-off restored native interval without a synthetic Reset");
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    // Release the production readback references before destroying the device.
    Release(systemSurface);
    Release(systemDevice);
    device->Release();
    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    FreeLibrary(module);
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    MockAdapter();
    const wchar_t* backend = nullptr;
    bool benchmark = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::wcscmp(argv[i], L"--backend") && i + 1 < argc)
            backend = argv[++i];
        else if (!std::wcscmp(argv[i], L"--benchmark"))
            benchmark = true;
        else
            Check(false, "usage: d3d8_presentation_fixture [--backend ABSOLUTE-d3d8.dll] [--benchmark]");
    }
    Check(!benchmark || backend, "benchmark requires an explicit isolated backend");
    if (backend)
        NativeAdapter(backend, benchmark);
    std::printf("D3D8 production Wine pacing adapter: %u checks PASS; isolated hidden device only, not game "
                "FPS proof\n",
                checks);
    return 0;
}
