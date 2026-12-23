#include "render/h2_gl_config.hpp"
#include <cstdio>
#include <cwchar>
#include <tlhelp32.h>
namespace {
bool Stopped() {
#ifdef H2_GL_CONFIG_FIXTURE
    return true; // fixture-only binary; never shipped
#else
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    bool running = false;
    if (!Process32FirstW(snapshot, &entry)) {
        CloseHandle(snapshot);
        return false;
    }
    do {
        if (!_wcsicmp(entry.szExeFile, L"hitman2.exe")) {
            running = true;
            break;
        }
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return !running;
#endif
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    if (argc != 3 || (_wcsicmp(argv[1], L"stage") && _wcsicmp(argv[1], L"restore"))) {
        std::fwprintf(stderr, L"Use: H2GLConfig.exe stage|restore <absolute-hitman2.ini>\n");
        return 2;
    }
    std::wstring error;
    const bool ok = !_wcsicmp(argv[1], L"stage") ? H2GLConfig::Stage(argv[2], error, Stopped)
                                                 : H2GLConfig::Restore(argv[2], error, Stopped);
    if (!ok) {
        std::fwprintf(stderr, L"OpenGL session: %ls\n", error.c_str());
        return 1;
    }
    std::wprintf(L"OpenGL session %ls complete.\n", argv[1]);
    return 0;
}
