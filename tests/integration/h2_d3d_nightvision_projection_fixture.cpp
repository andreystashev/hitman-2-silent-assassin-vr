// Exercises the original RenderD3D projection setter on a hidden private
// D3D8/DXVK device, then checks actual rasterized marker rays in compositor
// coordinates. Never opens or controls the game or the headset.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include "game/player/h2_screen_camera_projection.hpp"
#include "shared/h2_renderer_profile.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

namespace {
unsigned checks = 0;
void Check(bool v, const char* why) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s win32=%lu\n", why, GetLastError());
        std::exit(1);
    }
}
bool Near(float a, float b, float tolerance = 1e-5f) {
    return std::fabs(a - b) < tolerance;
}
using Projection = void(__thiscall*)(void*, float, float, float, float, float, float, bool);
struct Vertex {
    float x, y, z;
    DWORD color;
};
void HostRay(float ndcX, float ndcY, const float* fov, float& x, float& y) {
    x = ndcX * (fov[0] + fov[1]) * .5f + (fov[1] - fov[0]) * .5f;
    y = ndcY * (fov[2] + fov[3]) * .5f + (fov[2] - fov[3]) * .5f;
}
std::array<float, 2> DrawRay(IDirect3DDevice8* device, const float* fov) {
    constexpr unsigned width = 256, height = 256;
    const Vertex vertices[] = {
        {.06f, -.035f, 1, 0xff00ff00}, {.10f, -.035f, 1, 0xff00ff00}, {.08f, .025f, 1, 0xff00ff00}};
    Check(SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000, 1, 0)), "clear private target");
    Check(SUCCEEDED(device->BeginScene()), "begin private scene");
    Check(SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, vertices, sizeof(Vertex))),
          "rasterize native-lens marker");
    Check(SUCCEEDED(device->EndScene()), "end private scene");
    IDirect3DSurface8 *target = nullptr, *image = nullptr;
    Check(SUCCEEDED(device->GetRenderTarget(&target)) && target, "private target acquired");
    D3DSURFACE_DESC desc{};
    Check(SUCCEEDED(target->GetDesc(&desc)), "query target format");
    Check(SUCCEEDED(device->CreateImageSurface(width, height, desc.Format, &image)) && image,
          "create private readback");
    Check(SUCCEEDED(device->CopyRects(target, nullptr, 0, image, nullptr)), "copy actual rasterized frame");
    D3DLOCKED_RECT lock{};
    Check(SUCCEEDED(image->LockRect(&lock, nullptr, D3DLOCK_READONLY)), "lock private pixels");
    double sx = 0, sy = 0;
    unsigned count = 0;
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            const auto* pixel = static_cast<const unsigned char*>(lock.pBits) + y * lock.Pitch + x * 4;
            if (pixel[1] > 220 && pixel[0] < 20 && pixel[2] < 20) {
                sx += x + .5;
                sy += y + .5;
                ++count;
            }
        }
    image->UnlockRect();
    image->Release();
    target->Release();
    Check(count > 8, "actual GPU marker has visible pixels");
    float x = 0, y = 0;
    HostRay(static_cast<float>(sx / count / width * 2 - 1), static_cast<float>(1 - sy / count / height * 2),
            fov, x, y);
    return {x, y};
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    using namespace H2CameraMath;
    Check(argc == 3, "requires original RenderD3D.dll and absolute D3D8 backend paths");
    const std::wstring backend = argv[2];
    Check(backend.size() > 3 && backend[1] == L':', "absolute backend path");
    Check(SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS) != FALSE,
          "safe dependency search");
    const auto backendFolder = backend.substr(0, backend.find_last_of(L"/\\"));
    const auto cookie = AddDllDirectory(backendFolder.c_str());
    Check(cookie != nullptr, "private backend dependency directory");
    // DXVK D3D8 resolves its D3D9 bridge by basename. Explicitly preload the
    // matching private module so Windows cannot substitute system D3D9.
    auto bridgePath = backendFolder + L"/d3d9.dll";
    if (GetFileAttributesW(bridgePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        wchar_t system[MAX_PATH]{};
        Check(GetSystemDirectoryW(system, MAX_PATH) != 0, "system D3D9 for standalone On12 backend");
        bridgePath = std::wstring(system) + L"/d3d9.dll";
    }
    const auto bridge = LoadLibraryExW(bridgePath.c_str(), nullptr,
                                       LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    Check(bridge != nullptr, "matching private D3D9 bridge preloaded");
    const auto backendModule = LoadLibraryExW(
        backend.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    Check(backendModule != nullptr, "private D3D8 backend loaded");
    const auto create =
        reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(backendModule, "Direct3DCreate8"));
    Check(create != nullptr, "D3D8 factory resolved");
    auto* d3d = create(D3D_SDK_VERSION);
    Check(d3d != nullptr, "private D3D8 instance");
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"H2NVGPrivateFixture";
    Check(RegisterClassW(&wc) != 0, "private hidden window class");
    const auto window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                                        0, 0, 256, 256, nullptr, nullptr, wc.hInstance, nullptr);
    Check(window && !IsWindowVisible(window), "private window remains hidden");
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = pp.BackBufferHeight = 256;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    pp.Windowed = TRUE;
    IDirect3DDevice8* device = nullptr;
    Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp,
                                      &device)) &&
              device,
          "private D3D8 device");
    D3DMATRIX identity{};
    identity.m[0][0] = identity.m[1][1] = identity.m[2][2] = identity.m[3][3] = 1;
    Check(SUCCEEDED(device->SetTransform(D3DTS_VIEW, &identity)) &&
              SUCCEEDED(device->SetTransform(D3DTS_WORLD, &identity)),
          "authored screen-camera identity pose without IPD");
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    device->SetTexture(0, nullptr);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    const auto renderer = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    Check(renderer != nullptr, "original renderer privately mapped without initialization");
    const auto base = reinterpret_cast<std::uintptr_t>(renderer);
    const auto build = H2RendererProfile::Identify(renderer);
    Check(build == H2RendererProfile::Build::GogD3D || build == H2RendererProfile::Build::SteamD3D,
          "verified Steam or GOG native renderer");
    const auto setterRva = H2RendererProfile::Rva(build, 0x3490);
    const unsigned char prefix[] = {0x8a, 0x44, 0x24, 0x1c, 0x83, 0xec, 0x40, 0x84, 0xc0, 0x56, 0x8b, 0xf1};
    Check(!std::memcmp(reinterpret_cast<void*>(base + setterRva), prefix, sizeof prefix),
          "original native projection setter ABI verified");
    const auto projection = reinterpret_cast<Projection>(base + setterRva);
    std::array<unsigned char, 0x1380> nativeRenderer{};
    std::memcpy(nativeRenderer.data() + 0x1366, &device, sizeof device);
    const float eyes[2][4] = {{.8f, 1.2f, .7f, 1.3f}, {1.3f, .9f, 1.2f, .8f}};
    const ProjectionFrustum sources[] = {{-.05f, .05f, -.05f, .05f, .1f, 1000},
                                         {-.04f, .06f, -.06f, .04f, .1f, 1000}};
    unsigned legacyMismatch = 0;
    for (const auto& source : sources)
        for (float overscan : {1.f, 1.18f}) {
            std::array<std::array<float, 2>, 2> rasterRays{};
            float sourceMatrix[16];
            Check(BuildEyeProjectionMatrix(source, sourceMatrix), "authored NVG lens builds");
            const float nativeX = .08f * sourceMatrix[0] + sourceMatrix[8],
                        nativeY = -.015f * sourceMatrix[5] + sourceMatrix[9];
            const float sharedX = .25f * (eyes[0][0] + eyes[0][1] + eyes[1][0] + eyes[1][1]) * overscan;
            const float sharedY = .25f * (eyes[0][2] + eyes[0][3] + eyes[1][2] + eyes[1][3]) * overscan;
            for (unsigned eye = 0; eye < 2; ++eye) {
                float fov[4], other[4];
                for (unsigned i = 0; i < 4; ++i) {
                    fov[i] = eyes[eye][i] * overscan;
                    other[i] = eyes[1 - eye][i] * overscan;
                }
                ProjectionFrustum aligned;
                Check(H2ScreenCameraProjection::Build(source, fov, other, aligned),
                      "eye-aligned native screen lens builds");
                Check(aligned.nearUnits == source.nearUnits && aligned.farUnits == source.farUnits,
                      "NVG near/far remain authored");
                projection(nativeRenderer.data(), aligned.left, aligned.right, aligned.bottom, aligned.top,
                           aligned.nearUnits, aligned.farUnits, false);
                D3DMATRIX actual{};
                Check(SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &actual)),
                      "query projection set through actual native renderer");
                const auto* matrix = reinterpret_cast<const float*>(&actual);
                float rayX = 0, rayY = 0;
                HostRay(.08f * matrix[0] + matrix[8], -.015f * matrix[5] + matrix[9], fov, rayX, rayY);
                Check(Near(rayX, nativeX * sharedX) && Near(rayY, nativeY * sharedY),
                      "native GPU matrix produces shared physical compositor rays");
                Check(Near(matrix[10], sourceMatrix[10]) && Near(matrix[14], sourceMatrix[14]) &&
                          matrix[11] == 1 && matrix[12] == 0 && matrix[13] == 0,
                      "native depth and zero stereo translation preserved");
                rasterRays[eye] = DrawRay(device, fov);
                Check(Near(rasterRays[eye][0], nativeX * sharedX, .015f) &&
                          Near(rasterRays[eye][1], nativeY * sharedY, .015f),
                      "actual raster marker matches authored lens in physical headset rays");
                HostRay(nativeX, nativeY, fov, rayX, rayY);
                legacyMismatch +=
                    !Near(rayX, nativeX * sharedX, .02f) || !Near(rayY, nativeY * sharedY, .02f);
            }
            Check(Near(rasterRays[0][0], rasterRays[1][0], .015f) &&
                      Near(rasterRays[0][1], rasterRays[1][1], .015f),
                  "same NVG marker fuses across asymmetric eyes");
        }
    Check(legacyMismatch > 0, "legacy identical desktop projection reproduces angular double image");
    ProjectionFrustum sentinel{1, 2, 3, 4, 5, 6}, output = sentinel;
    float bad[4] = {1, 1, std::numeric_limits<float>::quiet_NaN(), 1};
    Check(!H2ScreenCameraProjection::Build(sources[0], bad, eyes[0], output) &&
              !std::memcmp(&sentinel, &output, sizeof output),
          "invalid headset lens leaves native output intact");
    auto invalid = sources[0];
    invalid.nearUnits = 0;
    Check(!H2ScreenCameraProjection::Build(invalid, eyes[0], eyes[1], output),
          "invalid native depth is refused");
    D3DMATRIX after{};
    device->GetTransform(D3DTS_VIEW, &after);
    Check(!std::memcmp(&identity, &after, sizeof after),
          "projection correction never moves the authored screen camera");
    FreeLibrary(renderer);
    device->Release();
    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    RemoveDllDirectory(cookie);
    FreeLibrary(backendModule);
    FreeLibrary(bridge);
    std::printf("H2 native D3D NVG projection/raster rays: %u checks PASS; legacy double-image cases=%u\n",
                checks, legacyMismatch);
}
