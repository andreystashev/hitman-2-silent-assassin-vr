// Compiled only into the explicitly selected, BSD-licensed d3d8to9 renderer.
#define WIN32_LEAN_AND_MEAN
#include "shared/d3d9_on12_api.hpp"
#include <string>
extern "C" __declspec(dllexport) DWORD WINAPI H2On12RendererVersion() {
    return 1;
}

IDirect3D9* WINAPI H2Direct3DCreate9On12(UINT sdk) {
    wchar_t path[MAX_PATH]{};
    if (!GetSystemDirectoryW(path, MAX_PATH))
        return nullptr;
    const auto file = std::wstring(path) + L"\\d3d9.dll";
    static HMODULE library = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
        return nullptr;
    using Create = IDirect3D9*(WINAPI*)(UINT, Args9On12*, UINT);
    const auto create = reinterpret_cast<Create>(GetProcAddress(library, "Direct3DCreate9On12"));
    Args9On12 args{};
    args.enable = TRUE;
    return create ? create(sdk, &args, 1) : nullptr;
}

void H2On12Presentation(D3DPRESENT_PARAMETERS& parameters) {
    wchar_t value[8]{};
    // Scoped to the child game, never a global driver/display preference.
    // 0 keeps the engine's request; the preview defaults to immediate output.
    const DWORD length = GetEnvironmentVariableW(L"HITMAN2_VR_DISABLE_VSYNC", value, 8);
    bool disable = !length || value[0] != L'0';
    if (!length) {
        HMODULE self = nullptr;
        wchar_t modulePath[MAX_PATH]{};
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&H2On12Presentation), &self) &&
            GetModuleFileNameW(self, modulePath, MAX_PATH)) {
            const auto folder = std::wstring(modulePath);
            const auto slash = folder.find_last_of(L"\\/");
            if (slash != std::wstring::npos) {
                const auto ini = folder.substr(0, slash) + L"\\.hitman2-vr-on12-backup\\presentation.ini";
                disable = GetPrivateProfileIntW(L"Renderer", L"DisableVSync", 1, ini.c_str()) != 0;
            }
        }
    }
    if (disable)
        parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
}
