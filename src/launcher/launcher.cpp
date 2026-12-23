// LaunchVR.exe (x86): starts Hitman 2: Silent Assassin and injects
// Hitman2VR.dll, following the Blood Money / Contracts launcher's process
// lifecycle and checks.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cwchar>
#include <cstdint>
#include <string>
#include <vector>
#include "shared/profile.hpp"
#include "h2_game_discovery.hpp"
#include "h2_launch_vsync.hpp"
#include "shared/h2_renderer_selection.hpp"
#include "h2_launch_game_options.hpp"
#include "h2_launch_connection.hpp"
#include "h2_steam_launch_wait.hpp"
#include "host/meta_runtime.hpp"
#include "shared/audio/audio_guard.hpp"

namespace {
enum class ExistingModule { Missing, SamePath, OtherPath, Unavailable };

bool RegularFile(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring NormalizePath(std::wstring path) {
    for (wchar_t& c : path)
        if (c == L'/')
            c = L'\\';
    if (path.compare(0, 4, L"\\\\?\\") == 0)
        path.erase(0, 4);
    return path;
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
    const auto first = NormalizePath(a), second = NormalizePath(b);
    return _wcsicmp(first.c_str(), second.c_str()) == 0;
}

DWORD ParsePid(const wchar_t* argument) {
    if (!argument || !argument[0] || argument[0] < L'0' || argument[0] > L'9')
        return 0;
    wchar_t* end = nullptr;
    errno = 0;
    const unsigned long value = wcstoul(argument, &end, 10);
    return !errno && end != argument && !*end && value > 0 && value <= ULONG_MAX ? static_cast<DWORD>(value)
                                                                                 : 0;
}

// Quote for Windows argv parsing, not for cmd.exe. Backslashes must double
// before an embedded quote and at the end of a quoted argument.
std::wstring QuoteWindowsArgument(const wchar_t* argument) {
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (const wchar_t* cursor = argument; *cursor; ++cursor) {
        if (*cursor == L'\\') {
            ++backslashes;
            continue;
        }
        if (*cursor == L'\"')
            quoted.append(backslashes * 2 + 1, L'\\');
        else
            quoted.append(backslashes, L'\\');
        backslashes = 0;
        quoted += *cursor;
    }
    quoted.append(backslashes * 2, L'\\');
    quoted += L'\"';
    return quoted;
}

std::wstring SteamLaunchCommand(const std::wstring& client) {
    return QuoteWindowsArgument(client.c_str()) + L" -applaunch 6850";
}

bool InPaths(const std::wstring& selected, const std::vector<std::wstring>& candidates) {
    for (const auto& candidate : candidates)
        if (SamePath(selected, candidate))
            return true;
    return false;
}

std::wstring SteamClient() {
    // Use the registered installed client, never a PATH lookup or a game-side
    // executable. Steam owns authentication, DRM initialization and startup.
    std::vector<std::wstring> candidates;
    H2GameDiscovery::Detail::Add(candidates, H2GameDiscovery::Detail::Registry(
                                                 HKEY_CURRENT_USER, L"SOFTWARE\\Valve\\Steam", L"SteamExe"));
    for (const auto& root : H2GameDiscovery::SystemSources().steamRoots)
        H2GameDiscovery::Detail::Add(candidates, H2GameDiscovery::Detail::Join(root, L"steam.exe"));
    for (const auto& candidate : candidates) {
        if (!H2GameDiscovery::Detail::Absolute(candidate))
            continue;
        wchar_t full[32768]{};
        const DWORD count = GetFullPathNameW(candidate.c_str(), 32768, full, nullptr);
        if (!count || count >= 32768)
            continue;
        const std::wstring path = NormalizePath(full);
        const auto slash = path.find_last_of(L'\\');
        DWORD binaryType = 0;
        if (slash != std::wstring::npos && _wcsicmp(path.c_str() + slash + 1, L"steam.exe") == 0 &&
            RegularFile(path) && RegularFile(path.substr(0, slash + 1) + L"steamclient.dll") &&
            GetBinaryTypeW(path.c_str(), &binaryType) &&
            (binaryType == SCS_32BIT_BINARY || binaryType == SCS_64BIT_BINARY))
            return path;
    }
    return {};
}

bool PrepareSteamLaunch(const std::wstring& selected, std::wstring& client) {
    if (!InPaths(selected, H2GameDiscovery::SteamCandidates(H2GameDiscovery::SystemSources()))) {
        std::puts("The selected Steam EXE is not the installed App 6850 copy. Select Hitman 2 from the "
                  "registered Steam library; no game was started.");
        return false;
    }
    client = SteamClient();
    if (client.empty()) {
        std::puts("The installed Steam client was not found. Install/open Steam, sign in and select its "
                  "registered Hitman 2 installation.");
        return false;
    }
    return true;
}

std::uint64_t FileTimeValue(FILETIME value) {
    return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
}

bool RequestedSteamProcess(DWORD pid, const std::vector<DWORD>& before, const std::wstring& selected,
                           const std::wstring& actual, const char* digest, std::uint64_t created,
                           std::uint64_t requested) {
    return pid && std::find(before.begin(), before.end(), pid) == before.end() && created >= requested &&
           SamePath(selected, actual) && digest && !std::strcmp(digest, kSteamSha256);
}

bool GameProcesses(std::vector<DWORD>& pids) {
    pids.clear();
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    const BOOL first = Process32FirstW(snapshot, &entry);
    if (first)
        do {
            if (_wcsicmp(entry.szExeFile, L"hitman2.exe") == 0)
                pids.push_back(entry.th32ProcessID);
        } while (Process32NextW(snapshot, &entry));
    const DWORD error = GetLastError();
    CloseHandle(snapshot);
    return first || error == ERROR_NO_MORE_FILES;
}

bool ProcessIdentity(HANDLE process, std::wstring& path, char digest[65], std::uint64_t& created) {
    wchar_t filename[32768]{};
    DWORD count = 32768;
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!QueryFullProcessImageNameW(process, 0, filename, &count) ||
        !GetProcessTimes(process, &creation, &exit, &kernel, &user) || !HashFile(filename, digest))
        return false;
    path.assign(filename, count);
    created = FileTimeValue(creation);
    return true;
}

bool IsTokenElevated(bool& elevated) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation{};
    DWORD bytes = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &bytes);
    CloseHandle(token);
    if (!ok)
        return false;
    elevated = elevation.TokenIsElevated != 0;
    return true;
}

ExistingModule InspectModule(DWORD pid, const std::wstring& expected, DWORD& error) {
    error = ERROR_SUCCESS;
    const auto normalized = NormalizePath(expected);
    const wchar_t* name = wcsrchr(normalized.c_str(), L'\\');
    if (!name)
        return ExistingModule::Unavailable;
    ++name;
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 8; ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH)
            break;
        Sleep(1);
    }
    if (snapshot == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        return ExistingModule::Unavailable;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    ExistingModule result = ExistingModule::Missing;
    if (Module32FirstW(snapshot, &entry))
        do {
            if (_wcsicmp(entry.szModule, name) == 0) {
                result = SamePath(entry.szExePath, expected) ? ExistingModule::SamePath
                                                             : ExistingModule::OtherPath;
                if (result == ExistingModule::OtherPath)
                    break;
            }
        } while (Module32NextW(snapshot, &entry));
    else {
        error = GetLastError();
        result = ExistingModule::Unavailable;
    }
    CloseHandle(snapshot);
    return result;
}

bool RemoteLoad(HANDLE process, const wchar_t* path) {
    const SIZE_T size = (wcslen(path) + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote)
        return false;
    SIZE_T written = 0;
    if (!WriteProcessMemory(process, remote, path, size, &written) || written != size) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    const auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    HANDLE thread = load ? CreateRemoteThread(process, nullptr, 0, load, remote, 0, nullptr) : nullptr;
    if (!thread) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    const DWORD wait = WaitForSingleObject(thread, 15000);
    DWORD result = 0;
    if (wait == WAIT_OBJECT_0) {
        GetExitCodeThread(thread, &result);
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    }
    CloseHandle(thread);
    return wait == WAIT_OBJECT_0 && result != 0;
}

struct Package {
    std::wstring launcher, folder, module;
};

bool FindPackage(Package& package) {
    wchar_t path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* tail = wcsrchr(path, L'\\');
    if (!length || length >= MAX_PATH || !tail) {
        std::puts("Cannot resolve the launcher's directory.");
        return false;
    }
    package.launcher.assign(path, length);
    package.folder.assign(path, static_cast<size_t>(tail - path + 1));
    package.module = package.folder + L"Hitman2VR.dll";
    if (!RegularFile(package.module)) {
        std::wprintf(L"Required file is missing beside the launcher: %ls\n", package.module.c_str());
        return false;
    }
    return true;
}

int RelaunchElevated(const Package& package, int argc, wchar_t** argv, int failureCode) {
    bool elevated = false;
    if (!IsTokenElevated(elevated)) {
        std::puts("Cannot check launcher privileges; elevation was not requested.");
        return failureCode;
    }
    if (elevated) {
        std::puts("Launcher is already elevated. Check the game's Windows compatibility settings and access "
                  "permissions.");
        return failureCode;
    }

    // Re-run this exact package with its original arguments. Preserve the
    // current directory too, since an original EXE argument may be relative.
    std::wstring parameters;
    for (int index = 1; index < argc; ++index) {
        if (index > 1)
            parameters += L' ';
        parameters += QuoteWindowsArgument(argv[index]);
    }
    const DWORD directorySize = GetCurrentDirectoryW(0, nullptr);
    if (!directorySize)
        return failureCode;
    std::wstring directory(directorySize, L'\0');
    const DWORD directoryLength = GetCurrentDirectoryW(directorySize, directory.data());
    if (!directoryLength || directoryLength >= directorySize)
        return failureCode;
    directory.resize(directoryLength);

    std::puts("Windows requires administrator access for this game. Confirm the Windows prompt to continue "
              "with this VR package.");
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof request;
    request.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    request.lpVerb = L"runas";
    request.lpFile = package.launcher.c_str();
    request.lpParameters = parameters.c_str();
    request.lpDirectory = directory.c_str();
    request.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&request)) {
        const DWORD error = GetLastError();
        if (error == ERROR_CANCELLED)
            std::puts("Administrator access was cancelled. No new game was started.");
        else
            std::printf("Could not restart the VR launcher with administrator access: %lu\n", error);
        return failureCode;
    }
    if (!request.hProcess) {
        std::puts("Windows did not return an elevated launcher process handle.");
        return failureCode;
    }
    DWORD exitCode = static_cast<DWORD>(failureCode);
    const DWORD waited = WaitForSingleObject(request.hProcess, INFINITE);
    if (waited != WAIT_OBJECT_0 || !GetExitCodeProcess(request.hProcess, &exitCode))
        exitCode = static_cast<DWORD>(failureCode);
    CloseHandle(request.hProcess);
    return static_cast<int>(exitCode);
}

int AttachElevated(const Package& package, DWORD processId, int failureCode) {
    auto pid = std::to_wstring(processId);
    wchar_t option[] = L"--attach";
    wchar_t* arguments[] = {const_cast<wchar_t*>(package.launcher.c_str()), option, pid.data()};
    return RelaunchElevated(package, 3, arguments, failureCode);
}

bool LoadPackage(HANDLE process, DWORD pid, const Package& package, DWORD* inspectionError = nullptr) {
    DWORD error = ERROR_SUCCESS;
    const ExistingModule module = InspectModule(pid, package.module, error);
    if (inspectionError)
        *inspectionError = error;
    if (module == ExistingModule::OtherPath) {
        std::puts("A Hitman2VR.dll from another folder is already loaded. Restart the game using this "
                  "launcher to avoid duplicate hooks.");
        return false;
    }
    if (module == ExistingModule::Unavailable) {
        std::printf("Cannot inspect the game's loaded modules (Windows error %lu). No DLL loaded.\n", error);
        return false;
    }
    if (module == ExistingModule::Missing && !RemoteLoad(process, package.module.c_str())) {
        std::puts("Hitman2VR.dll loading failed or timed out. Check Hitman2VR.log.");
        return false;
    }
    return true;
}

bool SupportedProcess(HANDLE process) {
    wchar_t exe[MAX_PATH]{};
    DWORD length = MAX_PATH;
    char digest[65]{};
    if (QueryFullProcessImageNameW(process, 0, exe, &length) && HashFile(exe, digest) &&
        IsSupportedExeHash(digest))
        return true;
    std::printf("Unsupported process EXE. SHA256: %s\nNo DLLs loaded.\n", digest);
    return false;
}

void PrintReady() {
    std::puts("Hitman2VR.dll loaded. Check Hitman2VR-status.json beside this launcher.");
    std::puts("VR starts automatically using the connection selected in vr.ini. F9 toggles headset output.");
    std::fflush(stdout);
}

bool PrepareConnection(const Package& package) {
    H2LaunchConnection::Plan plan;
    std::wstring error;
    if (!H2LaunchConnection::Prepare(package.folder + L"vr.ini", package.folder, MetaRuntime::Installed(true),
                                     plan, error)) {
        std::fwprintf(stderr, L"VR connection: %ls\nNo new game was started.\n", error.c_str());
        return false;
    }
    std::wprintf(L"VR connection: %ls\nSelected host: %ls\n", Hitman2Connection::Name(plan.connection.mode),
                 plan.host.c_str());
    if (!plan.connection.runtimeJson.empty())
        std::wprintf(L"OpenXR runtime: %ls\n", plan.connection.runtimeJson.c_str());
    return true;
}

bool NativeD3DVSyncRequested(const Package& package) {
    const auto ini = package.folder + L"vr.ini";
    return H2LaunchVSync::Requested(
        H2ProfileSettings::ReadValue(ini, L"Launcher", L"Renderer", L"Original"),
        H2ProfileSettings::ReadValue(ini, L"Renderer", L"Mode", L"D3D8"),
        std::wcstol(H2ProfileSettings::ReadValue(ini, L"Renderer", L"DisableVSync", L"1").c_str(), nullptr,
                    10) != 0);
}

bool NativeWindowedRequested(const Package& package) {
    const auto ini = package.folder + L"vr.ini";
    const auto renderer = H2ProfileSettings::ReadValue(ini, L"Launcher", L"Renderer", L"Original");
    return H2RendererSelection::Parse(renderer.c_str()) == H2RendererSelection::Mode::OriginalWgc;
}

int LaunchSteamGame(const Package& package, const std::wstring& selected,
                    H2LaunchGameOptions::Session& profile) {
    std::wstring client;
    if (!PrepareSteamLaunch(selected, client))
        return 4;
    std::vector<DWORD> before;
    if (!GameProcesses(before)) {
        std::puts("Cannot inspect running processes; Steam was not asked to start the game.");
        return 8;
    }
    if (!before.empty()) {
        std::puts("Hitman 2 is already running. Close it before starting a new Steam VR session.");
        return 8;
    }
    H2LaunchVSync::Session vsync, windowed(H2LaunchVSync::Option::Windowed);
    std::wstring displayError;
    if (!vsync.Begin(selected, NativeD3DVSyncRequested(package), displayError) ||
        !windowed.Begin(selected, NativeWindowedRequested(package), displayError)) {
        std::fwprintf(stderr, L"%ls\n", displayError.c_str());
        return 11;
    }
    FILETIME requestTime{};
    GetSystemTimeAsFileTime(&requestTime);
    const auto requested = FileTimeValue(requestTime);
    auto command = SteamLaunchCommand(client);
    const auto directory = client.substr(0, client.find_last_of(L'\\'));
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION steam{};
    if (!CreateProcessW(client.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        directory.c_str(), &startup, &steam)) {
        std::printf("Could not ask the installed Steam client to launch App 6850 (Windows error %lu). Open "
                    "Steam and sign in, then retry.\n",
                    GetLastError());
        return 4;
    }
    CloseHandle(steam.hThread);
    CloseHandle(steam.hProcess);
    std::puts("Steam App 6850 launch requested. Waiting for the selected official game (up to 120 seconds). "
              "Complete any Steam sign-in/update prompt in the Steam client.");
    std::fflush(stdout);
    const auto started = GetTickCount64();
    auto nextDiagnostic = started + 3000;
    bool warnedConfirmation = false;
    HANDLE process = nullptr;
    DWORD pid = 0;
    bool elevatedAttach = false;
    while (GetTickCount64() - started < 120000 && !process) {
        std::vector<DWORD> candidates;
        if (!GameProcesses(candidates)) {
            std::puts("Cannot inspect the Steam-started game; no DLL was loaded.");
            return 8;
        }
        for (const auto candidate : candidates) {
            const auto query = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, candidate);
            if (!query)
                continue;
            std::wstring actual;
            char digest[65]{};
            std::uint64_t created = 0;
            if (ProcessIdentity(query, actual, digest, created) &&
                RequestedSteamProcess(candidate, before, selected, actual, digest, created, requested) &&
                WaitForSingleObject(query, 0) == WAIT_TIMEOUT) {
                process =
                    OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                                    PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE,
                                FALSE, candidate);
                if (process) {
                    pid = candidate;
                    CloseHandle(query);
                    break;
                }
                if (GetLastError() == ERROR_ACCESS_DENIED) {
                    process = query;
                    pid = candidate;
                    elevatedAttach = true;
                    break;
                }
            }
            CloseHandle(query);
        }
        if (!process) {
            const auto now = GetTickCount64();
            if (now >= nextDiagnostic) {
                nextDiagnostic = now + 2000;
                if (!warnedConfirmation &&
                    H2SteamLaunchWait::Read(client).pending == H2SteamLaunchWait::Pending::Interstitial) {
                    warnedConfirmation = true;
                    std::puts("Steam is waiting for launch confirmation before creating Hitman 2. Check the "
                              "Steam desktop window and your headset dashboard, answer the pending prompt, "
                              "and keep this launcher open. The VR mod has not been injected yet.");
                    std::fflush(stdout);
                }
            }
            Sleep(100);
        }
    }
    if (!process) {
        if (H2SteamLaunchWait::Read(client).pending == H2SteamLaunchWait::Pending::Interstitial)
            std::puts("Steam still reports a pending App 6850 launch confirmation (ShowInterstitials). Check "
                      "the Steam desktop window and headset dashboard, answer the prompt, then retry. No "
                      "game process was matched and no DLL was loaded.");
        else
            std::puts("Steam did not start the selected official game within 120 seconds. Check Steam "
                      "sign-in, downloads and the App 6850 installation, including any desktop or headset "
                      "launch confirmation. No DLL was loaded.");
        std::fflush(stdout);
        return 10;
    }
    std::printf("Matched official Steam game PID %lu by path, SHA256 and creation time.\n", pid);
    profile.Track(process);
    vsync.Track(process);
    windowed.Track(process);
    if (elevatedAttach) {
        // Keep this exact process object alive through elevation so its PID
        // cannot be recycled for a different process before --attach opens it.
        const auto result = AttachElevated(package, pid, 7);
        CloseHandle(process);
        return result;
    }
    if (!AudioGuard::Start(pid, package.folder))
        std::puts("Audio helper unavailable; continuing with the existing Windows audio output.");
    WaitForInputIdle(process, 15000);
    Sleep(2000);
    if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
        DWORD exitCode = 0;
        GetExitCodeProcess(process, &exitCode);
        CloseHandle(process);
        std::printf("The Steam-started game exited before VR injection (exit code %lu). Check its Steam "
                    "launch and game logs.\n",
                    exitCode);
        return 4;
    }
    // Revalidate the selected identity immediately before loading the package.
    std::wstring actual;
    char digest[65]{};
    std::uint64_t created = 0;
    if (!ProcessIdentity(process, actual, digest, created) ||
        !RequestedSteamProcess(pid, before, selected, actual, digest, created, requested)) {
        CloseHandle(process);
        std::puts("Steam game identity changed before injection; no DLL was loaded.");
        return 2;
    }
    DWORD error = ERROR_SUCCESS;
    const bool okay = LoadPackage(process, pid, package, &error);
    if (!okay && error == ERROR_ACCESS_DENIED) {
        const auto result = AttachElevated(package, pid, 7);
        CloseHandle(process);
        return result;
    }
    CloseHandle(process);
    if (okay)
        PrintReady();
    return okay ? 0 : 7;
}

int SelfTest() {
    bool ok = ParsePid(L"42") == 42 && ParsePid(L"0") == 0 && ParsePid(L"-1") == 0 && ParsePid(L"+42") == 0 &&
              ParsePid(L"42junk") == 0 && ParsePid(L"4294967296") == 0 &&
              SamePath(L"C:\\VR\\Hitman2VR.dll", L"c:/vr/hitman2vr.dll") &&
              SamePath(L"\\\\?\\C:\\VR\\Hitman2VR.dll", L"C:\\VR\\Hitman2VR.dll") &&
              !SamePath(L"C:\\old\\Hitman2VR.dll", L"C:\\VR\\Hitman2VR.dll");
    const wchar_t* arguments[] = {L"",
                                  L"--attach",
                                  L"42",
                                  L"X:\\Games\\Legacy edition\\hitman2.exe",
                                  L"relative path\\",
                                  L"embedded\"quote",
                                  L"slash\\\\\"quote",
                                  L"\\\\",
                                  L"tab\targument",
                                  L"%TEMP% & | ^ < > !",
                                  L"Unicode \x0442\x0435\x0441\x0442"};
    std::wstring command = L"\"LaunchVR.exe\"";
    for (const wchar_t* argument : arguments)
        command += L" " + QuoteWindowsArgument(argument);
    int count = 0;
    LPWSTR* parsed = CommandLineToArgvW(command.c_str(), &count);
    const int expected = static_cast<int>(sizeof arguments / sizeof arguments[0]);
    if (!parsed || count != expected + 1)
        ok = false;
    else
        for (int index = 0; index < expected; ++index)
            if (wcscmp(parsed[index + 1], arguments[index]) != 0)
                ok = false;
    if (parsed)
        LocalFree(parsed);
    const std::wstring steamPath = L"C:\\Steam client \x0442\x0435\x0441\x0442\\steam.exe";
    parsed = CommandLineToArgvW(SteamLaunchCommand(steamPath).c_str(), &count);
    if (!parsed || count != 3 || std::wcscmp(parsed[0], steamPath.c_str()) ||
        std::wcscmp(parsed[1], L"-applaunch") || std::wcscmp(parsed[2], L"6850"))
        ok = false;
    if (parsed)
        LocalFree(parsed);
    const std::wstring selected =
        L"X:\\Relocated Steam\\steamapps\\common\\Hitman 2 Silent Assassin\\hitman2.exe";
    const std::vector<DWORD> before{1, 2, 3};
    ok = ok && RequestedSteamProcess(42, before, selected, selected, kSteamSha256, 100, 100) &&
         RequestedSteamProcess(42, before, selected,
                               L"x:/relocated steam/steamapps/common/Hitman 2 Silent Assassin/hitman2.exe",
                               kSteamSha256, 101, 100) &&
         !RequestedSteamProcess(2, before, selected, selected, kSteamSha256, 101, 100) &&
         !RequestedSteamProcess(42, before, selected, selected, kSteamSha256, 99, 100) &&
         !RequestedSteamProcess(42, before, selected, L"D:\\Another install\\hitman2.exe", kSteamSha256, 101,
                                100) &&
         !RequestedSteamProcess(42, before, selected, selected, kSupportedSha256, 101, 100) &&
         !RequestedSteamProcess(0, before, selected, selected, kSteamSha256, 101, 100) &&
         InPaths(selected, {L"D:\\old\\hitman2.exe", selected}) &&
         !InPaths(selected, {L"D:\\old\\hitman2.exe"});
    std::puts(ok ? "Launcher PID/path/argument and Steam command/new-process identity tests passed; no game, "
                   "Steam, VR runtime or elevation prompt opened."
                 : "Launcher PID/path/argument/Steam identity tests failed.");
    return ok ? 0 : 12;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && wcscmp(argv[1], L"--self-test") == 0)
        return SelfTest();
    if ((argc == 2 || argc == 3) && wcscmp(argv[1], L"--resolve-game") == 0) {
        std::wstring selected;
        if (argc == 3)
            selected = H2GameDiscovery::Resolve(argv[2]);
        else {
            wchar_t path[32768]{};
            const DWORD size = GetModuleFileNameW(nullptr, path, 32768);
            if (!size || size >= 32768)
                return 1;
            const std::wstring launcher(path, size);
            selected = H2GameDiscovery::FromSettings(launcher.substr(0, launcher.find_last_of(L"\\/") + 1) +
                                                     L"vr.ini");
        }
        if (selected.empty() || !H2GameDiscovery::Supported(selected)) {
            std::fputs("No supported Hitman 2 installation found. Select its hitman2.exe in settings.\n",
                       stderr);
            return 2;
        }
        std::wprintf(L"%ls\n", selected.c_str());
        return 0;
    }
    if ((argc == 2 || argc == 3) && wcscmp(argv[1], L"--steam-launch-plan") == 0) {
        const auto selected = argc == 3 ? H2GameDiscovery::Resolve(argv[2]) : H2GameDiscovery::Resolve(L"");
        char digest[65]{};
        std::wstring client;
        if (selected.empty() || !HashFile(selected.c_str(), digest) || std::strcmp(digest, kSteamSha256) ||
            !PrepareSteamLaunch(selected, client))
            return 2;
        std::wprintf(L"Game: %ls\nSteam client: %ls\nCommand: %ls\nNo processes were started.\n",
                     selected.c_str(), client.c_str(), SteamLaunchCommand(client).c_str());
        return 0;
    }
    if (argc == 3 && wcscmp(argv[1], L"--audio-route") == 0) {
        const DWORD pid = ParsePid(argv[2]);
        Package package{};
        if (!pid || !FindPackage(package))
            return 1;
        HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process)
            return 1;
        if (!SupportedProcess(process)) {
            CloseHandle(process);
            return 2;
        }
        const int result = AudioGuard::Run(pid, package.folder, process);
        CloseHandle(process);
        return result;
    }
    if (argc == 2 && (wcscmp(argv[1], L"--help") == 0 || wcscmp(argv[1], L"-h") == 0)) {
        std::puts("Usage:\n"
                  "  LaunchVR.exe  (saved selection, otherwise Steam first)\n"
                  "  LaunchVR.exe \"path\\to\\Hitman 2\\hitman2.exe\"\n"
                  "  LaunchVR.exe --attach PID\n"
                  "  LaunchVR.exe --resolve-game [hitman2.exe]\n"
                  "  LaunchVR.exe --steam-launch-plan [hitman2.exe]  (read-only)\n"
                  "  LaunchVR.exe --self-test\n"
                  "The DLL loads only when the game EXE hash matches a supported Steam or legacy build.\n"
                  "Official App 6850 is started through the installed Steam client; sign in to Steam first.\n"
                  "Close an existing game before a new launch; --attach uses that running process.\n"
                  "If Windows compatibility requires administrator access, the launcher requests it "
                  "automatically.\n"
                  "The same package and arguments are used after elevation.\n"
                  "Use Hitman2VRHost.exe --check to check headset availability.");
        return 0;
    }
    if (argc == 2 && wcscmp(argv[1], L"--check-vr") == 0) {
        std::puts("Use Hitman2VRHost.exe --check for the headset check.");
        return 0;
    }
    Package package{};
    if (argc == 3 && wcscmp(argv[1], L"--attach") == 0) {
        const DWORD pid = ParsePid(argv[2]);
        if (!pid) {
            std::puts("--attach requires a positive numeric process ID.");
            return 1;
        }
        if (!FindPackage(package))
            return 3;
        if (!PrepareConnection(package))
            return 13;
        HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                         PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                     FALSE, pid);
        if (!process) {
            const DWORD error = GetLastError();
            std::printf("OpenProcess failed: %lu\n", error);
            if (error == ERROR_ACCESS_DENIED)
                return RelaunchElevated(package, argc, argv, 1);
            return 1;
        }
        if (!SupportedProcess(process)) {
            CloseHandle(process);
            return 2;
        }
        const bool ok = LoadPackage(process, pid, package);
        CloseHandle(process);
        if (ok) {
            AudioGuard::Start(pid, package.folder);
            PrintReady();
        }
        return ok ? 0 : 7;
    }
    if (argc != 1 && argc != 2) {
        std::puts("Use LaunchVR.exe --help for launch options.");
        return 1;
    }
    if (!FindPackage(package))
        return 3;
    const auto selected =
        argc == 2 ? std::wstring(argv[1]) : H2GameDiscovery::FromSettings(package.folder + L"vr.ini");
    if (selected.empty()) {
        std::puts(
            "No supported Hitman 2 installation found. Select its hitman2.exe in Hitman2VR.exe settings.");
        return 2;
    }
    wchar_t exe[MAX_PATH]{};
    const DWORD length = GetFullPathNameW(selected.c_str(), MAX_PATH, exe, nullptr);
    if (!length || length >= MAX_PATH)
        return 1;
    char digest[65]{};
    if (!HashFile(exe, digest) || !IsSupportedExeHash(digest)) {
        std::printf("Unsupported EXE. SHA256: %s\nNo game launched or patched.\n", digest);
        return 2;
    }
    std::printf("Game build: %s\n", SupportedExeBuildName(digest));
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (snapshot == INVALID_HANDLE_VALUE) {
        std::puts("Cannot inspect running processes.");
        return 8;
    }
    bool running = false;
    if (Process32FirstW(snapshot, &entry))
        do {
            if (_wcsicmp(entry.szExeFile, L"hitman2.exe") == 0) {
                running = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    if (running) {
        std::puts("Hitman 2 is already running. Close it before launching this package, or use --attach PID "
                  "for the same build.");
        return 8;
    }
    // Silent Assassin and Contracts both use the same legacy singleton name.
    // H2 otherwise exits successfully before loading its renderer, obscuring
    // the reason for a seemingly successful VR launch that shows no window.
    HANDLE legacyMutex = OpenMutexW(SYNCHRONIZE, FALSE, L"Hitboy");
    const DWORD mutexError = legacyMutex ? ERROR_SUCCESS : GetLastError();
    if (legacyMutex)
        CloseHandle(legacyMutex);
    if (legacyMutex || mutexError == ERROR_ACCESS_DENIED) {
        std::puts("Another Glacier game is already using the shared legacy 'Hitboy' mutex (for example Blood "
                  "Money or Contracts). Close that game before launching Hitman 2 VR.");
        return 9;
    }
    if (!PrepareConnection(package))
        return 13;
    std::wstring gameOptionsError;
    H2LaunchGameOptions::Session profile;
    if (!profile.Begin(package.folder + L"vr.ini", exe, gameOptionsError)) {
        std::fwprintf(stderr, L"%ls\nNo game was started.\n", gameOptionsError.c_str());
        return 14;
    }
    if (!std::strcmp(digest, kSteamSha256))
        return LaunchSteamGame(package, exe, profile);
    H2LaunchVSync::Session vsync, windowed(H2LaunchVSync::Option::Windowed);
    std::wstring displayError;
    if (!vsync.Begin(exe, NativeD3DVSyncRequested(package), displayError) ||
        !windowed.Begin(exe, NativeWindowedRequested(package), displayError)) {
        std::fwprintf(stderr, L"%ls\n", displayError.c_str());
        return 11;
    }
    wchar_t dir[MAX_PATH]{};
    wcscpy(dir, exe);
    wchar_t* tail = wcsrchr(dir, L'\\');
    if (!tail)
        return 1;
    *tail = 0;
    std::wstring command = L"\"" + std::wstring(exe) + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, dir, &si,
                        &pi)) {
        const DWORD error = GetLastError();
        std::printf("CreateProcess failed: %lu\n", error);
        if (error == ERROR_ELEVATION_REQUIRED) {
            if (!windowed.Finish(displayError) || !vsync.Finish(displayError) ||
                !profile.Finish(displayError)) {
                std::fwprintf(stderr, L"%ls\n", displayError.c_str());
                return 11;
            }
            return RelaunchElevated(package, argc, argv, 4);
        }
        return 4;
    }
    profile.Track(pi.hProcess);
    vsync.Track(pi.hProcess);
    windowed.Track(pi.hProcess);
    if (!AudioGuard::Start(pi.dwProcessId, package.folder))
        std::puts("Audio helper unavailable; continuing with the existing Windows audio output.");
    if (ResumeThread(pi.hThread) == DWORD(-1)) {
        std::printf("Cannot resume newly started game: %lu\n", GetLastError());
        TerminateProcess(pi.hProcess, 4);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return 4;
    }
    CloseHandle(pi.hThread);
    WaitForInputIdle(pi.hProcess, 15000);
    Sleep(2000); // let the game finish early single-threaded startup first
    DWORD inspectionError = ERROR_SUCCESS;
    const bool ok = LoadPackage(pi.hProcess, pi.dwProcessId, package, &inspectionError);
    CloseHandle(pi.hProcess);
    if (!ok) {
        if (inspectionError == ERROR_ACCESS_DENIED) {
            // Compatibility settings can elevate the child even when CreateProcess
            // succeeds. Attach to that child after elevation instead of launching
            // another copy, which would hit the game's singleton mutex.
            std::wstring pid = std::to_wstring(pi.dwProcessId);
            wchar_t attachOption[] = L"--attach";
            wchar_t* attachArgs[] = {argv[0], attachOption, pid.data()};
            return RelaunchElevated(package, 3, attachArgs, 7);
        }
        return 7;
    }
    PrintReady();
    return 0;
}
