#include "shared/h2_profile_settings.hpp"
#include "shared/h2_renderer_selection.hpp"
#include <cstdio>
#include <cstdlib>
namespace {
unsigned checks = 0;
void Check(bool condition, const char* label) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
void Write(const std::wstring& path, const std::string& bytes) {
    const auto file =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "private fixture opened");
    DWORD wrote = 0;
    Check(WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &wrote, nullptr) &&
              wrote == bytes.size(),
          "private fixture written");
    CloseHandle(file);
}
std::wstring Native(const std::wstring& path, const wchar_t* section, const wchar_t* key) {
    wchar_t value[32768]{};
    GetPrivateProfileStringW(section, key, L"missing", value, 32768, path.c_str());
    return value;
}
std::wstring Read(const std::wstring& path) {
    std::string bytes;
    std::wstring text, error;
    bool exists = false;
    Check(H2ProfileSettings::Detail::Read(path, bytes, exists, error) && exists &&
              H2ProfileSettings::Detail::Decode(bytes, text, error),
          "canonical fixture decoded");
    Check(bytes.compare(0, 2, "\xff\xfe") == 0,
          "saved profile uses Win32 and PowerShell native UTF-16 LE encoding");
    return text;
}
unsigned Occurrences(const std::wstring& text, const wchar_t* value) {
    unsigned count = 0;
    std::size_t at = 0;
    while ((at = text.find(value, at)) != std::wstring::npos) {
        ++count;
        at += std::wcslen(value);
    }
    return count;
}
} // namespace
int main() {
    using namespace H2ProfileSettings;
    wchar_t temp[32768]{};
    Check(GetTempPathW(32768, temp) != 0, "private temporary parent");
    const auto file = std::wstring(temp) + L"H2-profile-settings-" + std::to_wstring(GetCurrentProcessId()) +
                      L"-" + std::to_wstring(GetTickCount()) + L".ini";
    const std::string bom = "\xef\xbb\xbf";
    Write(file, bom + "[Launcher]\r\nGameExe=old.exe\r\nRenderer=Original\r\n[Renderer]\r\nMode=D3D8\r\n");
    Check(Native(file, L"Launcher", L"GameExe") == L"missing",
          "actual Win32 profile reader misses the UTF-8 BOM first section");
    Check(WritePrivateProfileStringW(L"Launcher", L"GameExe", L"new.exe", file.c_str()) != FALSE,
          "legacy writer reproduces appending a new Launcher section");
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, file.c_str());
    std::string legacyBytes;
    std::wstring legacyText, error;
    bool exists = false;
    Check(Detail::Read(file, legacyBytes, exists, error) && Detail::Decode(legacyBytes, legacyText, error) &&
              Occurrences(legacyText, L"[Launcher]") == 2,
          "legacy UTF-8 BOM profile save produces the reported duplicate section");
    const std::wstring exe = L"D:\\Games\\\u0418\u0433\u0440\u044b\\Hitman 2\\hitman2.exe",
                       runtime = L"E:\\VR\\\u0428\u043b\u0435\u043c\\runtime.json";
    Write(file,
          bom + "; keep header\r\n[Launcher]\r\nGameExe=first.exe\r\nRenderer=Original\r\n; keep original "
                "comment\r\n[VR]\r\nAutoStart=1\r\nHeadPositionMm=0\r\n[Renderer]\r\nDisableVSync=1\r\nMode="
                "OpenGL\r\n[launcher]\r\nGameExe=second.exe\r\nRenderer=OpenGL\r\nExtra=retained\r\n["
                "Connection]\r\nMode=Meta\r\n");
    Check(ReadValue(file, L"Launcher", L"GameExe") == L"first.exe" &&
              ReadValue(file, L"Launcher", L"Renderer") == L"Original",
          "startup read decodes first UTF-8 BOM section without mutating or hiding it");
    for (const auto mode : {H2RendererSelection::Mode::Original, H2RendererSelection::Mode::OriginalWgc,
                            H2RendererSelection::Mode::Dxvk, H2RendererSelection::Mode::OpenGL,
                            H2RendererSelection::Mode::Original}) {
        Transaction saved;
        Check(saved.Prepare(file,
                            {{L"Launcher", L"GameExe", exe},
                             {L"Launcher", L"Renderer", H2RendererSelection::Name(mode)},
                             {L"Renderer", L"Mode", H2RendererSelection::Backend(mode)},
                             {L"Connection", L"Mode", L"OpenXR"},
                             {L"Connection", L"RuntimeJson", runtime}},
                            error) &&
                  saved.Commit(error),
              "renderer selection committed as one canonical profile");
        Check(Native(file, L"Launcher", L"GameExe") == exe &&
                  Native(file, L"Connection", L"RuntimeJson") == runtime,
              "Unicode game and runtime paths round-trip through actual Win32 profile APIs");
        Check(Native(file, L"Launcher", L"Renderer") == H2RendererSelection::Name(mode) &&
                  Native(file, L"Renderer", L"Mode") == H2RendererSelection::Backend(mode),
              "visible renderer choice and module backend agree after every save");
        const auto text = Read(file);
        Check(Occurrences(text, L"[Launcher]") == 1 && Occurrences(text, L"[launcher]") == 0 &&
                  Occurrences(text, L"GameExe=") == 1,
              "strict launch scripts see exactly one section and one game path after repeated saves");
        Check(text.find(L"; keep header") != std::wstring::npos &&
                  text.find(L"; keep original comment") != std::wstring::npos &&
                  Native(file, L"Launcher", L"Extra") == L"retained" &&
                  Native(file, L"Renderer", L"DisableVSync") == L"1" &&
                  Native(file, L"VR", L"HeadPositionMm") == L"0",
              "unrelated controls, future settings and comments survive canonicalization");
    }
    {
        Transaction pending;
        Check(pending.Prepare(file, {{L"VR", L"AutoStart", L"0"}}, error),
              "concurrent edit fixture prepared");
        Write(file, "[VR]\r\nAutoStart=1\r\nConcurrent=preserved\r\n");
        Check(!pending.Commit(error) && ReadValue(file, L"VR", L"Concurrent") == L"preserved",
              "concurrent external profile edit is not overwritten");
    }
    std::wstring result = L"unchanged";
    Check(!Canonical(L"[broken", {}, result, error) && result == L"unchanged",
          "malformed section fails atomically");
    Check(!Canonical(L"[VR]\nAutoStart=1\n", {{L"VR", L"AutoStart", L"1\nInjected=1"}}, result, error),
          "newline injection is rejected");
    Check(DeleteFileW(file.c_str()) != FALSE, "private fixture removed");
    std::printf("H2 canonical VR profile persistence: %u checks PASS\n", checks);
}
