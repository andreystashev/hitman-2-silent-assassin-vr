// Win32 entry point for the Hitman 2 settings window.
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "h2_settings_adapter.hpp"
#include "launcher/settings/ui/window.hpp"
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    wchar_t path[32768]{};
    const auto length = GetModuleFileNameW(nullptr, path, 32768);
    if (!length || length >= 32768)
        return 2;

    const std::wstring executable(path, length);
    const auto separator = executable.find_last_of(L"\\/");
    if (separator == std::wstring::npos)
        return 2;

    int count = 0;
    auto** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    bool smoke = false;
    if (arguments) {
        for (int i = 1; i < count; ++i) {
            if (std::wcscmp(arguments[i], L"--ui-smoke") == 0)
                smoke = true;
        }
        LocalFree(arguments);
    }

    const auto directory = executable.substr(0, separator);
    auto app = Hitman2SettingsAdapter::Create(directory);
    const auto settings = directory + L"\\vr.ini";
    if (GetPrivateProfileIntW(L"Diagnostics", L"ItemReleaseTrace", 0, settings.c_str())) {
        // Diagnostic packages get a separate window identity.
        app.id += L"-ItemReleaseTrace";
        app.title += L" - Item release diagnostics";
    }
    return VrModLauncher::Run(instance, std::move(app), smoke);
}
