#include "shared/h2_renderer_selection.hpp"
#include <cstdio>
#include <cwchar>
int main() {
    using namespace H2RendererSelection;
    struct Case {
        Mode mode;
        const wchar_t* name;
        const wchar_t* backend;
        const wchar_t* launcher;
    };
    const Case cases[] = {{Mode::On12, L"On12", L"D3D8", L"Play-Hitman2-On12-VR.cmd"},
                          {Mode::Original, L"Original", L"D3D8", L"Play-Hitman2-Original-VR.cmd"},
                          {Mode::OriginalWgc, OriginalWgcName, L"D3D8", L"Play-Hitman2-Original-WGC-VR.cmd"},
                          {Mode::Dxvk, L"DXVK", L"D3D8", L"Play-Hitman2-DXVK-VR.cmd"},
                          {Mode::OpenGL, L"OpenGL", L"OpenGL", L"Play-Hitman2-OpenGL-VR.cmd"}};
    for (const auto& c : cases)
        if (Parse(c.name) != c.mode || std::wcscmp(Name(c.mode), c.name) ||
            std::wcscmp(Backend(c.mode), c.backend) || std::wcscmp(Launcher(c.mode), c.launcher))
            return 1;
    if (Parse(L"d3d8") != Mode::Original || Parse(L"Original (WGC)") != Mode::OriginalWgc ||
        Parse(L"unknown") != Mode::Invalid || Name(Mode::Invalid) || Backend(Mode::Invalid) ||
        Launcher(Mode::Invalid))
        return 2;
    std::puts("H2 renderer selection PASS");
    return 0;
}
