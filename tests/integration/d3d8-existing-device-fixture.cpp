// Reproduces a late-injection probe failure without taking fullscreen or
// touching a running game. A private factory hook refuses every new device
// with DEVICELOST while an already-created hidden device remains usable.
#include "render/d3d8_capture.cpp"
#include <cstdio>
#include <cstdlib>
#include <string>
namespace Fixture {
unsigned checks = 0, denied = 0, frames = 0;
void Check(bool v, const char* why) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s win32=%lu\n", why, GetLastError());
        std::exit(1);
    }
}
HRESULT STDMETHODCALLTYPE RefuseDevice(IDirect3D8*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                       IDirect3DDevice8** device) {
    ++denied;
    if (device)
        *device = nullptr;
    return D3DERR_DEVICELOST;
}
bool Frame(const std::uint8_t* data, bool opaque, std::uint32_t width, std::uint32_t height,
           std::uint32_t stride, std::uint64_t, std::uint32_t, void*) {
    Check(data && opaque && width == 16 && height == 16 && stride >= 64,
          "existing device supplies real correctly sized pixels");
    Check(data[0] == 0x34 && data[1] == 0 && data[2] == 0x12,
          "existing device readback matches private clear colour");
    ++frames;
    return true;
}
} // namespace Fixture
int wmain(int argc, wchar_t** argv) {
    using namespace Fixture;
    Check(argc == 2, "absolute D3D8 backend argument required");
    const std::wstring path = argv[1], directory = path.substr(0, path.find_last_of(L"/\\"));
    Check(path.size() > 3 && path[1] == L':', "backend path is absolute");
    Check(SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS) != FALSE,
          "safe private dependency lookup");
    const auto cookie = AddDllDirectory(directory.c_str());
    Check(cookie != nullptr, "private dependency directory");
    const auto bridge = LoadLibraryExW((directory + L"/d3d9.dll").c_str(), nullptr,
                                       LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto module = LoadLibraryExW(path.c_str(), nullptr,
                                       LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    Check(module != nullptr, "chosen D3D8 backend loads");
    const auto create =
        reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(module, "Direct3DCreate8"));
    auto* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    Check(d3d != nullptr, "private backend factory creates");
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"H2ExistingDeviceFixture";
    Check(RegisterClassW(&wc) != 0, "private class registered");
    const auto window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                                        0, 0, 16, 16, nullptr, nullptr, wc.hInstance, nullptr);
    Check(window && !IsWindowVisible(window), "private window stays hidden");
    D3DDISPLAYMODE mode{};
    Check(SUCCEEDED(d3d->GetAdapterDisplayMode(0, &mode)), "private display mode read");
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = pp.BackBufferHeight = 16;
    pp.BackBufferFormat = mode.Format;
    pp.hDeviceWindow = window;
    IDirect3DDevice8* device = nullptr;
    Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window,
                                      D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp,
                                      &device)) &&
              device,
          "private preexisting device creates");
    Check(MH_Initialize() == MH_OK, "private hook engine initialized");
    auto** factoryTable = *reinterpret_cast<void***>(d3d);
    void* originalCreate = nullptr;
    Check(MH_CreateHook(factoryTable[15], reinterpret_cast<void*>(&RefuseDevice), &originalCreate) == MH_OK &&
              MH_EnableHook(factoryTable[15]) == MH_OK,
          "every further private CreateDevice is forced to DEVICELOST");
    Check(!D3D8Capture::Install(Frame, nullptr, nullptr, nullptr, nullptr, path.c_str()),
          "original dummy-device path reproduces install failure");
    Check(D3D8Capture::Snapshot().installResult == D3DERR_DEVICELOST && denied == 2,
          "HAL and REF both reproduce exact reported DEVICELOST result");
    const auto refusals = denied;
    const auto references = device->AddRef();
    device->Release();
    Check(D3D8Capture::Install(Frame, nullptr, nullptr, nullptr, nullptr, path.c_str(), nullptr, nullptr,
                               nullptr, nullptr, device),
          "existing device installs all production hooks while new devices are still forbidden");
    Check(denied == refusals, "borrowed installation performs no second device creation");
    const auto afterReferences = device->AddRef();
    device->Release();
    Check(afterReferences == references, "installation balances its borrowed device reference");
    D3D8Capture::SetEnabled(true);
    Check(SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff120034, 1, 0)),
          "private existing device renders");
    Check(SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr)) && frames == 1,
          "production capture and Present work on the existing device");
    Check(D3D8Capture::Snapshot().installed && D3D8Capture::Snapshot().presentHook &&
              D3D8Capture::Snapshot().resetHook && !D3D8Capture::Snapshot().constantHook,
          "presentation hooks install without unused shader interception");
    D3D8Capture::SetEnabled(false);
    Check(SUCCEEDED(device->Reset(&pp)), "reset releases production cached readback references");
    Check(MH_Uninitialize() == MH_OK, "all private hooks removed");
    device->Release();
    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    RemoveDllDirectory(cookie);
    FreeLibrary(module);
    if (bridge)
        FreeLibrary(bridge);
    std::printf("D3D8 existing-device capture under forced DEVICELOST probes: %u checks PASS\n", checks);
}
