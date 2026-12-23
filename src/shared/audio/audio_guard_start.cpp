#define WIN32_LEAN_AND_MEAN
#include "audio_guard.hpp"
namespace AudioGuard {
bool Start(DWORD pid, const std::wstring& folder) {
    if (!GetPrivateProfileIntW(L"Audio", L"Enabled", 1, (folder + L"vr.ini").c_str()))
        return true;
    const auto owner = L"Local\\Hitman2VR.AudioOwner." + std::to_wstring(pid);
    HANDLE existing = OpenMutexW(SYNCHRONIZE, FALSE, owner.c_str());
    if (existing) {
        CloseHandle(existing);
        return true;
    }
    HANDLE ready =
        CreateEventW(nullptr, TRUE, FALSE, (L"Local\\Hitman2VR.AudioReady." + std::to_wstring(pid)).c_str());
    if (!ready)
        return false;
    const auto exe = folder + L"LaunchVR.exe";
    std::wstring command = L"\"" + exe + L"\" --audio-route " + std::to_wstring(pid);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const bool created =
        CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       folder.c_str(), &startup, &process) != FALSE;
    bool initialized = false;
    if (created) {
        HANDLE handles[]{ready, process.hProcess};
        initialized = WaitForMultipleObjects(2, handles, FALSE, 4000) == WAIT_OBJECT_0;
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(ready);
    return initialized;
}
} // namespace AudioGuard
