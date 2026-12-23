// Isolated hidden-window D3D8 fixture for the production stream lease.
// No game, HMD, input APIs, hooks or writes outside private process.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include "game/player/h2_coat_stream.hpp"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cstring>
#include <string>

using Lease = H2CoatStream::Lease<IDirect3DDevice8, IDirect3DVertexBuffer8, IDirect3DIndexBuffer8>;
unsigned checks = 0;
void check(bool value, const char* message) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s win32=%lu\n", message, GetLastError());
        std::exit(1);
    }
}
void hr(HRESULT result, const char* message) {
    ++checks;
    if (FAILED(result)) {
        std::fprintf(stderr, "FAIL: %s HRESULT=0x%08lx\n", message, static_cast<unsigned long>(result));
        std::exit(1);
    }
}
struct Vertex {
    float x, y, z, rhw;
    DWORD color;
    BYTE unused[32]{};
};
static_assert(sizeof(Vertex) == 52, "same stream stride as the real H2 body");
void upload(IDirect3DVertexBuffer8* vb, const Vertex* vertices, UINT count) {
    BYTE* p = nullptr;
    hr(vb->Lock(0, count * sizeof(Vertex), &p, 0), "VB Lock");
    check(p != nullptr, "VB storage");
    std::memcpy(p, vertices, count * sizeof(Vertex));
    hr(vb->Unlock(), "VB Unlock");
}
void bindings(IDirect3DDevice8* d, IDirect3DVertexBuffer8* expected, IDirect3DIndexBuffer8* wanted,
              unsigned base) {
    IDirect3DVertexBuffer8* vb = nullptr;
    IDirect3DIndexBuffer8* ib = nullptr;
    UINT stride = 0, gotBase = 0;
    hr(d->GetStreamSource(0, &vb, &stride), "GetStreamSource");
    hr(d->GetIndices(&ib, &gotBase), "GetIndices");
    check(vb == expected && stride == sizeof(Vertex) && ib == wanted && gotBase == base,
          "actual bindings and base vertex match");
    if (vb)
        vb->Release();
    if (ib)
        ib->Release();
}
void draw(IDirect3DDevice8* d, DWORD expected) {
    hr(d->BeginScene(), "BeginScene");
    hr(d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000, 1, 0), "Clear");
    hr(d->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE), "FVF");
    hr(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE), "disable culling");
    hr(d->SetRenderState(D3DRS_LIGHTING, FALSE), "disable lighting");
    hr(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 3, 0, 1), "DrawIndexedPrimitive");
    hr(d->EndScene(), "EndScene");
    IDirect3DSurface8* back = nullptr;
    IDirect3DSurface8* readback = nullptr;
    hr(d->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back), "GetBackBuffer");
    hr(d->CreateImageSurface(128, 128, D3DFMT_X8R8G8B8, &readback), "CreateImageSurface");
    hr(d->CopyRects(back, nullptr, 0, readback, nullptr), "CopyRects");
    D3DLOCKED_RECT locked{};
    hr(readback->LockRect(&locked, nullptr, D3DLOCK_READONLY), "readback LockRect");
    DWORD pixel = 0;
    std::memcpy(&pixel, static_cast<BYTE*>(locked.pBits) + 20 * locked.Pitch + 20 * 4, 4);
    if ((pixel & 0xffffff) != (expected & 0xffffff)) {
        std::fprintf(stderr, "FAIL: pixel expected=%08lx actual=%08lx\n",
                     static_cast<unsigned long>(expected), static_cast<unsigned long>(pixel));
        std::exit(1);
    }
    ++checks;
    hr(readback->UnlockRect(), "readback UnlockRect");
    back->Release();
    readback->Release();
}
int wmain(int argc, wchar_t** argv) {
    check((argc == 2 || argc == 3) && wcslen(argv[1]) > 3 && argv[1][1] == L':',
          "provide absolute private backend DLL");
    std::wstring path = argv[1];
    const auto slash = path.find_last_of(L"/\\");
    check(slash != std::wstring::npos, "DLL directory");
    const auto dir = path.substr(0, slash);
    check(SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS) != FALSE,
          "restricted DLL search");
    const auto cookie = AddDllDirectory(dir.c_str());
    check(cookie != nullptr, "private DLL directory");
    wchar_t cwd[MAX_PATH]{};
    check(GetCurrentDirectoryW(MAX_PATH, cwd) > 0, "private artifact directory");
    SetEnvironmentVariableW(L"DXVK_HUD", L"0");
    SetEnvironmentVariableW(L"DXVK_LOG_PATH", cwd);
    SetEnvironmentVariableW(L"DXVK_SHADER_CACHE_PATH", cwd);
    auto dll = LoadLibraryExW(path.c_str(), nullptr,
                              LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    check(dll != nullptr, "Load backend");
    auto create = reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(dll, "Direct3DCreate8"));
    check(create != nullptr, "Direct3DCreate8 export");
    auto* d3d = create(D3D_SDK_VERSION);
    check(d3d != nullptr, "Direct3DCreate8");
    if (argc == 3) {
        check(!std::wcscmp(argv[2], L"--expect-dxvk"), "known option");
        const auto d9 = GetModuleHandleW(L"d3d9.dll");
        check(d9 != nullptr, "DXVK d3d9 loaded");
        wchar_t loaded[MAX_PATH]{};
        check(GetModuleFileNameW(d9, loaded, MAX_PATH) > 0, "loaded d3d9 path");
        check(!_wcsicmp(loaded, (dir + L"\\d3d9.dll").c_str()), "matching private DXVK d3d9 loaded");
    }
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"H2CoatStreamFixture";
    check(RegisterClassW(&wc) != 0, "register hidden window");
    auto window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0,
                                  128, 128, nullptr, nullptr, wc.hInstance, nullptr);
    check(window && !IsWindowVisible(window), "window hidden and nonactivating");
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = 128;
    pp.BackBufferHeight = 128;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    pp.Windowed = TRUE;
    IDirect3DDevice8* d = nullptr;
    hr(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d),
       "CreateDevice");
    check(d != nullptr, "device exists");
    IDirect3DVertexBuffer8 *original = nullptr, *replacement = nullptr;
    IDirect3DIndexBuffer8* ib = nullptr;
    hr(d->CreateVertexBuffer(6 * sizeof(Vertex), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &original),
       "original VB");
    hr(d->CreateVertexBuffer(3 * sizeof(Vertex), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &replacement),
       "private VB");
    hr(d->CreateIndexBuffer(3 * sizeof(WORD), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib),
       "index buffer");
    const Vertex src[] = {{4, 4, 0.5f, 1, 0xff0000ff},   {124, 4, 0.5f, 1, 0xff0000ff},
                          {4, 124, 0.5f, 1, 0xff0000ff}, {4, 4, 0.5f, 1, 0xffff0000},
                          {124, 4, 0.5f, 1, 0xffff0000}, {4, 124, 0.5f, 1, 0xffff0000}};
    const Vertex fix[] = {
        {4, 4, 0.5f, 1, 0xff00ff00}, {124, 4, 0.5f, 1, 0xff00ff00}, {4, 124, 0.5f, 1, 0xff00ff00}};
    upload(original, src, 6);
    upload(replacement, fix, 3);
    BYTE* mem = nullptr;
    hr(ib->Lock(0, 3 * sizeof(WORD), &mem, 0), "IB Lock");
    const WORD ix[] = {0, 1, 2};
    std::memcpy(mem, ix, sizeof ix);
    hr(ib->Unlock(), "IB Unlock");
    hr(d->SetStreamSource(0, original, sizeof(Vertex)), "original stream");
    hr(d->SetIndices(ib, 3), "original nonzero base");
    auto exercise = [&]() {
        Lease lease;
        bindings(d, original, ib, 3);
        draw(d, 0xffff0000);
        check(!lease.Begin(d, replacement, sizeof(Vertex) + 4), "wrong stride rejects safely");
        bindings(d, original, ib, 3);
        check(!lease.Begin(d, nullptr, sizeof(Vertex)), "null replacement rejects safely");
        bindings(d, original, ib, 3);
        check(lease.Begin(d, replacement, sizeof(Vertex)), "private lease begins");
        bindings(d, replacement, ib, 0);
        draw(d, 0xff00ff00);
        check(!lease.Begin(d, replacement, sizeof(Vertex)), "nested lease rejected");
        bindings(d, replacement, ib, 0);
        check(lease.End(), "lease restores");
        bindings(d, original, ib, 3);
        draw(d, 0xffff0000);
    };
    exercise();
    hr(d->SetStreamSource(0, nullptr, 0), "unbind before reset");
    hr(d->SetIndices(nullptr, 0), "unbind indices before reset");
    hr(d->Reset(&pp), "private device Reset with managed buffers");
    hr(d->SetStreamSource(0, original, sizeof(Vertex)), "restore original stream after reset");
    hr(d->SetIndices(ib, 3), "restore original indices after reset");
    exercise();
    hr(d->SetStreamSource(0, nullptr, 0), "unbind stream");
    hr(d->SetIndices(nullptr, 0), "unbind indices");
    ib->Release();
    replacement->Release();
    original->Release();
    d->Release();
    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    RemoveDllDirectory(cookie);
    FreeLibrary(dll);
    std::printf("PASS checks=%u hidden=true nonzero_base=3 repeated_after_reset=true\n", checks);
    return 0;
}
