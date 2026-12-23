// Bounded standalone backend/readback probe. Creates only a private hidden
// window and D3D8 device; never opens the game, IPC, HMD, or input APIs.
// Includes the production Present/Reset/Capture adapter byte-for-byte.
#include "render/d3d8_capture.cpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>

namespace BackendProbe {
unsigned checks = 0, width = 1600, height = 1200;
std::vector<std::uint8_t> published;
std::uint64_t publishedId = 0;
bool callbackValid = false;
std::uint32_t colors[4]{};

void Check(bool value, const char* message) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s (Win32 %lu)\n", message, GetLastError());
        std::exit(1);
    }
}
std::wstring Directory(const std::wstring& path) {
    const auto slash = path.find_last_of(L"/\\");
    return slash == std::wstring::npos ? L"" : path.substr(0, slash);
}
std::wstring PathOf(HMODULE module) {
    wchar_t path[32768]{};
    const auto count = GetModuleFileNameW(module, path, 32768);
    return {path, count};
}
std::string Utf8(const std::wstring& input) {
    const int count = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr,
                                          0, nullptr, nullptr);
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), result.data(), count,
                        nullptr, nullptr);
    for (char& value : result)
        if (value == '\\')
            value = '/';
    return result;
}
bool Frame(const std::uint8_t* pixels, bool opaque, std::uint32_t w, std::uint32_t h, std::uint32_t stride,
           std::uint64_t id, std::uint32_t, void*) {
    callbackValid = w == width && h == height && stride >= w * 4 && id > publishedId && opaque;
    if (!callbackValid)
        return false;
    published.resize(static_cast<std::size_t>(w) * h * 4);
    callbackValid = FrameCopy::BGRA(published.data(), pixels, w, h, stride, opaque);
    publishedId = id;
    return callbackValid;
}
void Verify() {
    Check(callbackValid && published.size() == static_cast<std::size_t>(width) * height * 4,
          "production callback copied the current dimensions into owned memory");
    bool equal = true;
    for (unsigned y = 0; y < height && equal; ++y)
        for (unsigned x = 0; x < width; ++x) {
            std::uint32_t actual = 0;
            std::memcpy(&actual, published.data() + (static_cast<std::size_t>(y) * width + x) * 4, 4);
            const unsigned quadrant = (x >= width / 2 ? 1u : 0u) + (y >= height / 2 ? 2u : 0u);
            if (actual != (colors[quadrant] | 0xff000000u)) {
                equal = false;
                break;
            }
        }
    Check(equal,
          "all readback BGRA pixels match the rendered quadrant colours, orientation and opaque alpha");
}
void Render(IDirect3DDevice8* device, unsigned serial) {
    colors[0] = 0x00314b97u ^ (serial * 0x00010101u & 0x003f3f3fu);
    colors[1] = 0x007b35c1u ^ (serial * 0x00030101u & 0x003f3f3fu);
    colors[2] = 0x00129762u ^ (serial * 0x00010301u & 0x003f3f3fu);
    colors[3] = 0x00d48e19u ^ (serial * 0x00010103u & 0x003f3f3fu);
    const LONG midX = static_cast<LONG>(width / 2), midY = static_cast<LONG>(height / 2);
    const D3DRECT regions[4] = {{0, 0, midX, midY},
                                {midX, 0, static_cast<LONG>(width), midY},
                                {0, midY, midX, static_cast<LONG>(height)},
                                {midX, midY, static_cast<LONG>(width), static_cast<LONG>(height)}};
    Check(SUCCEEDED(device->BeginScene()), "private native BeginScene succeeds");
    for (unsigned q = 0; q < 4; ++q)
        Check(SUCCEEDED(device->Clear(1, regions + q, D3DCLEAR_TARGET, colors[q], 1.f, 0)),
              "native colour rectangle clear succeeds");
    Check(SUCCEEDED(device->EndScene()), "private native EndScene succeeds");
    callbackValid = false;
    Check(SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr)),
          "real hooked private device Present succeeds");
    Verify();
}
} // namespace BackendProbe

int wmain(int argc, wchar_t** argv) {
    using namespace BackendProbe;
    std::wstring backend, configuration, artifacts;
    unsigned frames = 64;
    bool expectDxvk = false;
    for (int i = 1; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--backend") && i + 1 < argc)
            backend = argv[++i];
        else if (!wcscmp(argv[i], L"--config") && i + 1 < argc)
            configuration = argv[++i];
        else if (!wcscmp(argv[i], L"--artifacts") && i + 1 < argc)
            artifacts = argv[++i];
        else if (!wcscmp(argv[i], L"--frames") && i + 1 < argc)
            frames = static_cast<unsigned>(wcstoul(argv[++i], nullptr, 10));
        else if (!wcscmp(argv[i], L"--expect-dxvk"))
            expectDxvk = true;
        else {
            std::fprintf(stderr,
                         "Usage: probe --backend ABSOLUTE-d3d8.dll --artifacts ABSOLUTE-private-cache "
                         "[--config ABSOLUTE-config] [--frames1..256] [--expect-dxvk]\n");
            return 2;
        }
    }
    Check(backend.size() > 3 && backend[1] == L':' && !Directory(backend).empty() && frames > 0 &&
              frames <= 256,
          "bounded probe requires an absolute backend path and frame count");
    Check(artifacts.size() > 3 && artifacts[1] == L':',
          "logs and shader cache require an explicit private artifact directory");
    Check(SetEnvironmentVariableW(L"DXVK_CONFIG", nullptr) && SetEnvironmentVariableW(L"DXVK_HUD", L"0") &&
              SetEnvironmentVariableW(L"DXVK_LOG_PATH", artifacts.c_str()) &&
              SetEnvironmentVariableW(L"DXVK_SHADER_CACHE_PATH", artifacts.c_str()),
          "backend logging, shader cache and environment overrides stay inside this private probe");
    Check(SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS) != FALSE,
          "DLL resolution is confined to explicit backend and system directories");
    const auto cookie = AddDllDirectory(Directory(backend).c_str());
    Check(cookie != nullptr, "explicit isolated backend DLL directory registered");
    Check(SetEnvironmentVariableW(L"DXVK_CONFIG_FILE",
                                  configuration.empty() ? nullptr : configuration.c_str()) != FALSE,
          "configuration is scoped to this probe process");
    const auto library = LoadLibraryExW(backend.c_str(), nullptr,
                                        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    Check(library != nullptr, "explicit x86 backend loads");
    Check(!_wcsicmp(PathOf(library).c_str(), backend.c_str()),
          "the requested backend is the actual loaded DLL");
    const auto create =
        reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(library, "Direct3DCreate8"));
    Check(create != nullptr, "backend exports native D3D8 entry point");
    auto* d3d = create(D3D_SDK_VERSION);
    Check(d3d != nullptr, "native Direct3DCreate8 creates backend interface");
    const auto d3d9Module = GetModuleHandleW(L"d3d9.dll");
    if (expectDxvk)
        Check(d3d9Module && !_wcsicmp(Directory(PathOf(d3d9Module)).c_str(), Directory(backend).c_str()),
              "DXVK uses matching isolated d3d9 rather than the system DLL");
    D3DADAPTER_IDENTIFIER8 adapter{};
    Check(SUCCEEDED(d3d->GetAdapterIdentifier(0, 0, &adapter)), "physical graphics adapter identified");
    WNDCLASSW type{};
    type.lpfnWndProc = DefWindowProcW;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"Hitman2VRPrivateBackendProbe";
    Check(RegisterClassW(&type) != 0, "private probe window class registered");
    const auto window =
        CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, type.lpszClassName, L"", WS_POPUP, 0, 0, width,
                        height, nullptr, nullptr, type.hInstance, nullptr);
    Check(window != nullptr && !IsWindowVisible(window), "probe window remains hidden without activation");
    const auto parameters = [&]() {
        D3DPRESENT_PARAMETERS pp{};
        pp.BackBufferWidth = width;
        pp.BackBufferHeight = height;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.BackBufferCount = 1;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = window;
        pp.Windowed = TRUE;
        pp.FullScreen_PresentationInterval = D3DPRESENT_INTERVAL_DEFAULT;
        return pp;
    };
    auto pp = parameters();
    IDirect3DDevice8* device = nullptr;
    Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                      &device)) &&
              device,
          "private HAL hardware-vertex device created");
    D3DDEVICE_CREATION_PARAMETERS actualCreation{};
    Check(SUCCEEDED(device->GetCreationParameters(&actualCreation)) &&
              actualCreation.DeviceType == D3DDEVTYPE_HAL &&
              actualCreation.BehaviorFlags == D3DCREATE_HARDWARE_VERTEXPROCESSING,
          "actual probe device preserves the game's hardware-vertex creation mode");
    const auto mh = MH_Initialize();
    Check(mh == MH_OK || mh == MH_ERROR_ALREADY_INITIALIZED, "private production hook engine initialized");
    Check(D3D8Capture::Install(&Frame, nullptr, nullptr, nullptr, nullptr, backend.c_str()),
          "actual production Present/Reset/Capture hooks installed on chosen backend");
    D3D8Capture::SetEnabled(true);
    for (unsigned frame = 0; frame < 5; ++frame)
        Render(device, frame);
    const auto before = D3D8Capture::Snapshot();
    const auto start = FrameMetrics::Counter();
    for (unsigned frame = 0; frame < frames; ++frame)
        Render(device, frame + 5);
    const double wall = FrameMetrics::Microseconds(start) / 1000.;
    const auto measured = D3D8Capture::Snapshot();
    // Same-size devices must never share a system-memory readback surface.
    // Steam may replace the game device without Reset on the old instance.
    IDirect3DDevice8* replacement = nullptr;
    pp = parameters();
    Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                      &replacement)) &&
              replacement,
          "independent same-sized replacement device created");
    Render(replacement, 117);
    Render(device, 118);
    replacement->Release();
    // Exercise actual ResetHook cache invalidation and a differently sized
    // copy/lock before returning to the original production-sized source.
    width = 800;
    height = 600;
    pp = parameters();
    Check(SUCCEEDED(device->Reset(&pp)), "real private Reset handles alternate source dimensions");
    Render(device, 123);
    width = 1600;
    height = 1200;
    pp = parameters();
    Check(SUCCEEDED(device->Reset(&pp)), "real private Reset restores full source dimensions");
    Render(device, 124);
    const auto final = D3D8Capture::Snapshot();
    Check(
        final.captured == frames + 9 && !final.failures && !final.callbackDrops && final.width == width &&
            final.height == height,
        "all production readbacks, same-size device switches and resolution changes complete without drops");
    const auto d3d8Path = Utf8(PathOf(library)),
               d3d9Path = d3d9Module ? Utf8(PathOf(d3d9Module)) : std::string();
    const auto timing = D3D8Timing::Since(measured.timings, before.timings);
    std::printf("{\"checks\":%u,\"frames\":%u,\"sourceWidth\":%u,\"sourceHeight\":%u,\"allPixelsVerified\":"
                "true,\"hiddenWindow\":true,\"backend\":\"%s\",\"d3d9\":\"%s\",\"adapter\":\"%s\",\"vendor\":"
                "%u,\"device\":%u,\"wallMs\":%.3f,\"copyRectsMs\":%.4f,\"lockRectMs\":%.4f,\"publishMs\":%."
                "4f,\"nativePresentMs\":%.4f,\"deviceFlags\":%u,\"limits\":\"Private H2 capture colour "
                "workload only; not game FPS, stereo or headset proof\"}\n",
                checks, frames, width, height, d3d8Path.c_str(), d3d9Path.c_str(), adapter.Description,
                static_cast<unsigned>(adapter.VendorId), static_cast<unsigned>(adapter.DeviceId), wall,
                D3D8Timing::MeanMs(timing.copyRects), D3D8Timing::MeanMs(timing.lockRect),
                D3D8Timing::MeanMs(timing.publish), D3D8Timing::MeanMs(timing.present),
                static_cast<unsigned>(actualCreation.BehaviorFlags));
    D3D8Capture::SetEnabled(false);
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    device->Release();
    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(type.lpszClassName, type.hInstance);
    RemoveDllDirectory(cookie);
    FreeLibrary(library);
    return 0;
}
