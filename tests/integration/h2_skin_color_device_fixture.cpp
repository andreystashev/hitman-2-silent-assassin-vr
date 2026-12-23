// Runs the production primary-color predicate on a hidden private D3D8 device.
// No renderer/game/HMD is loaded and no existing window/device is touched.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include "game/player/native_skin.hpp"
#include "game/interaction/native_world_items.hpp"

namespace NativeGrip {
float UnitsPerMetre() {
    return 100.f;
}
} // namespace NativeGrip
namespace NativeWorldItems {
unsigned SupplyGripMask() {
    return 0;
}
} // namespace NativeWorldItems
#include "game/player/native_camera.hpp"
#include "render/h2_renderer_backend.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
namespace NativeCamera {
Frame CurrentFrame() {
    return {};
}
long InputContext() {
    return 0;
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return false;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
extern "C" bool H2SkinColorFixture(IDirect3DDevice8*);
namespace {
unsigned checks = 0;
void Check(bool v, const char* name) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s win32=%lu\n", name, GetLastError());
        std::exit(1);
    }
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    Check(argc == 2, "absolute backend DLL argument");
    const std::wstring path = argv[1];
    Check(path.size() > 3 && path[1] == L':', "backend path is absolute");
    Check(SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS) != FALSE,
          "safe dependency search");
    const auto cookie = AddDllDirectory(path.substr(0, path.find_last_of(L"/\\")).c_str());
    Check(cookie != nullptr, "private dependency directory");
    const auto dll = LoadLibraryExW(path.c_str(), nullptr,
                                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    Check(dll != nullptr, "load private backend");
    const auto create = reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(dll, "Direct3DCreate8"));
    Check(create != nullptr, "D3D8 entry");
    auto* d3d = create(D3D_SDK_VERSION);
    Check(d3d != nullptr, "D3D8 instance");
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"H2SkinColorFixture";
    Check(RegisterClassW(&wc) != 0, "private class");
    const auto window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                                        0, 0, 128, 128, nullptr, nullptr, wc.hInstance, nullptr);
    Check(window && !IsWindowVisible(window), "hidden private window");
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = 128;
    pp.BackBufferHeight = 128;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    pp.Windowed = TRUE;
    IDirect3DDevice8* device = nullptr;
    Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                      &device)) &&
              device,
          "private device");
    Check(H2SkinColorFixture(device), "default primary backbuffer accepted");
    Check(SUCCEEDED(device->SetRenderState(D3DRS_COLORWRITEENABLE, 0)), "disable private color writes");
    Check(!H2SkinColorFixture(device) && NativeSkin::Snapshot().coatColor.lastReason == 2,
          "depth-only backbuffer rejected");
    Check(SUCCEEDED(device->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA)),
          "enable only private alpha writes");
    Check(!H2SkinColorFixture(device) && NativeSkin::Snapshot().coatColor.lastReason == 2,
          "alpha-only pass cannot qualify as a gameplay color pass");
    Check(SUCCEEDED(device->SetRenderState(D3DRS_COLORWRITEENABLE, 15)), "restore color writes");
    IDirect3DSurface8 *back = nullptr, *other = nullptr;
    Check(SUCCEEDED(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back)) && back, "own backbuffer");
    Check(SUCCEEDED(
              device->CreateRenderTarget(128, 128, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &other)) &&
              other,
          "same-size auxiliary surface");
    Check(SUCCEEDED(device->SetRenderTarget(other, nullptr)), "bind private auxiliary");
    Check(!H2SkinColorFixture(device) && NativeSkin::Snapshot().coatColor.lastReason == 32,
          "same dimensions and format cannot prove a primary target");
    Check(SUCCEEDED(device->SetRenderTarget(back, nullptr)) && H2SkinColorFixture(device),
          "restored primary accepted");
    other->Release();
    other = nullptr;
    back->Release();
    back = nullptr;
    Check(SUCCEEDED(device->Reset(&pp)),
          "private device resets after predicate releases every acquired surface");
    Check(H2SkinColorFixture(device),
          "new primary surface after reset is accepted without stale identity caching");
    const auto state = NativeSkin::Snapshot().coatColor;
    std::printf("H2 production color predicate: %u checks passed; direct=%llu canonical=%llu RGBmask=%lu\n",
                checks, static_cast<unsigned long long>(state.direct),
                static_cast<unsigned long long>(state.canonical),
                static_cast<unsigned long>(state.lastColorWrite));
    device->Release();
    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    RemoveDllDirectory(cookie);
    FreeLibrary(dll);
}
