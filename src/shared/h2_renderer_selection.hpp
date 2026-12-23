#pragma once
#include <cwchar>
namespace H2RendererSelection {
inline constexpr wchar_t OriginalWgcName[] = L"Original (DirectX 8 + Windows Graphics Capture)";
enum class Mode { Original, OriginalWgc, Dxvk, OpenGL, On12, Invalid };
inline Mode Parse(const wchar_t* value) {
    if (!value)
        return Mode::Invalid;
    if (!_wcsicmp(value, L"Original") || !_wcsicmp(value, L"D3D8"))
        return Mode::Original;
    if (!_wcsicmp(value, OriginalWgcName) || !_wcsicmp(value, L"Original (WGC)"))
        return Mode::OriginalWgc;
    if (!_wcsicmp(value, L"DXVK"))
        return Mode::Dxvk;
    if (!_wcsicmp(value, L"On12"))
        return Mode::On12;
    if (!_wcsicmp(value, L"OpenGL"))
        return Mode::OpenGL;
    return Mode::Invalid;
}
inline const wchar_t* Name(Mode mode) {
    switch (mode) {
    case Mode::Original:
        return L"Original";
    case Mode::OriginalWgc:
        return OriginalWgcName;
    case Mode::Dxvk:
        return L"DXVK";
    case Mode::On12:
        return L"On12";
    case Mode::OpenGL:
        return L"OpenGL";
    default:
        return nullptr;
    }
}
inline const wchar_t* Backend(Mode mode) {
    if (mode == Mode::Invalid)
        return nullptr;
    return mode == Mode::OpenGL ? L"OpenGL" : L"D3D8";
}
inline const wchar_t* Launcher(Mode mode) {
    switch (mode) {
    case Mode::Original:
        return L"Play-Hitman2-Original-VR.cmd";
    case Mode::OriginalWgc:
        return L"Play-Hitman2-Original-WGC-VR.cmd";
    case Mode::Dxvk:
        return L"Play-Hitman2-DXVK-VR.cmd";
    case Mode::On12:
        return L"Play-Hitman2-On12-VR.cmd";
    case Mode::OpenGL:
        return L"Play-Hitman2-OpenGL-VR.cmd";
    default:
        return nullptr;
    }
}
} // namespace H2RendererSelection
