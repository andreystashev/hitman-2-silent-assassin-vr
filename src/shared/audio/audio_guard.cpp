#define WIN32_LEAN_AND_MEAN
#include "audio_guard.hpp"
#include "audio_route.hpp"
#include "shared/h2_audio_ipc.hpp"
#include "shared/h2_audio_lifecycle.hpp"
#include "shared/h2_connection.hpp"
#include "host/meta_runtime.hpp"
#include "shared/vr_ipc.hpp"
#include <cstdio>
#include <cwctype>

namespace AudioGuard {
namespace {
FILE* logFile = nullptr;
std::wstring EventName(DWORD pid) {
    return L"Local\\Hitman2VR.AudioReady." + std::to_wstring(pid);
}
void Log(const char* text) {
    if (logFile) {
        std::fprintf(logFile, "[%lu] %s\n", GetTickCount(), text);
        std::fflush(logFile);
    }
}
std::string Escape(const std::string& value) {
    std::string result;
    for (unsigned char c : value) {
        if (c == '"' || c == '\\')
            result += '\\';
        if (c >= 32)
            result += char(c);
    }
    return result;
}
void Status(const std::wstring& folder, DWORD pid, const char* phase, const AudioRoute::Status& value) {
    const auto path = folder + L"Hitman2VR-audio-status.json";
    const auto temporary = path + L".tmp";
    FILE* file = _wfopen(temporary.c_str(), L"wb");
    if (!file)
        return;
    std::fprintf(file,
                 "{\n  \"version\":\"0.5\",\"gamePid\":%lu,\"phase\":\"%s\",\n"
                 "  \"state\":\"%s\",\"device\":\"%s\",\"message\":\"%s\",\n"
                 "  \"policyAvailable\":%s,\"applied\":%s,\"verified\":%s,\n"
                 "  \"activeSessions\":%u,\"headsetSessions\":%u,\"error\":%ld\n}\n",
                 pid, phase, Escape(value.state).c_str(), Escape(value.deviceName).c_str(),
                 Escape(value.message).c_str(), value.policyAvailable ? "true" : "false",
                 value.applied ? "true" : "false", value.verified ? "true" : "false", value.sessions,
                 value.verifiedSessions, static_cast<long>(value.error));
    std::fclose(file);
    MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
bool HostReady(DWORD pid) {
    wchar_t name[128]{};
    VRIPC::MappingName(name, 128, pid);
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (!mapping)
        return false;
    const auto* shared = static_cast<const VRIPC::SharedFrames*>(
        MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, offsetof(VRIPC::SharedFrames, eyes)));
    const bool ready = shared && shared->magic == VRIPC::kMagic && shared->version == VRIPC::kVersion &&
                       shared->gamePid == pid && shared->hostReady &&
                       GetTickCount() - DWORD(shared->hostHeartbeatTick) < 5000;
    if (shared)
        UnmapViewOfFile(shared);
    CloseHandle(mapping);
    return ready;
}
} // namespace
int Run(DWORD pid, const std::wstring& folder, HANDLE game) {
    // One helper per game PID, including repeated --attach calls.
    const auto mutexName = L"Local\\Hitman2VR.AudioOwner." + std::to_wstring(pid);
    HANDLE owner = CreateMutexW(nullptr, TRUE, mutexName.c_str());
    if (!owner)
        return 20;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(owner);
        return 0;
    }
    // Serialize a bootstrap/real-game respawn sharing one journal. The old
    // helper releases this only after it has finished restoring its route.
    HANDLE journalOwner = CreateMutexW(nullptr, FALSE, L"Local\\Hitman2VR.AudioJournalOwner");
    const DWORD locked = journalOwner ? WaitForSingleObject(journalOwner, 3500) : WAIT_FAILED;
    if (locked != WAIT_OBJECT_0 && locked != WAIT_ABANDONED) {
        if (journalOwner)
            CloseHandle(journalOwner);
        ReleaseMutex(owner);
        CloseHandle(owner);
        return 21;
    }
    logFile = _wfopen((folder + L"Hitman2VR-audio.log").c_str(), L"wb");
    AudioRoute::Initialize(folder, pid, Log);
    wchar_t mode[64]{};
    const auto ini = folder + L"vr.ini";
    GetPrivateProfileStringW(L"Connection", L"Mode", L"Meta", mode, 64, ini.c_str());
    auto selected = Hitman2Connection::Parse(mode);
    if (selected == Hitman2Connection::Mode::Auto)
        selected =
            MetaRuntime::Installed(true) ? Hitman2Connection::Mode::Meta : Hitman2Connection::Mode::OpenXR;
    const std::string configured = selected == Hitman2Connection::Mode::Meta      ? "Meta"
                                   : selected == Hitman2Connection::Mode::VDXR    ? "VDXR"
                                   : selected == Hitman2Connection::Mode::SteamVR ? "SteamVR"
                                                                                  : "OpenXR";
    // The new game's primary thread is still suspended: DirectSound/OpenAL
    // must see the per-app endpoint before opening the initial audio device.
    AudioRoute::Tick(L"", configured, true);
    Status(folder, pid, "before_game_audio", AudioRoute::Snapshot());
    HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, EventName(pid).c_str());
    if (ready) {
        SetEvent(ready);
        CloseHandle(ready);
    }
    H2AudioLifecycle::Gate gate{GetTickCount(), false};
    while (WaitForSingleObject(game, 1000) == WAIT_TIMEOUT) {
        const bool active = gate.Active(GetTickCount(), HostReady(pid));
        std::wstring guid;
        std::string backend = configured;
        wchar_t name[100]{};
        H2AudioIPC::Name(name, 100, pid);
        HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
        if (mapping) {
            const auto* shared = static_cast<const H2AudioIPC::Shared*>(
                MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(H2AudioIPC::Shared)));
            H2AudioIPC::Frame frame;
            if (shared && H2AudioIPC::Read(shared, pid, GetTickCount(), frame)) {
                guid = frame.guid;
                backend =
                    AudioRoute::RuntimeFamily(frame.runtime, configured, static_cast<unsigned>(frame.kind));
            }
            if (shared)
                UnmapViewOfFile(shared);
            CloseHandle(mapping);
        }
        AudioRoute::Tick(guid, backend, active);
        Status(folder, pid, active ? "running" : "waiting_vr", AudioRoute::Snapshot());
    }
    auto finalStatus = AudioRoute::Snapshot();
    const bool restored = AudioRoute::Shutdown();
    finalStatus.state = restored ? "restored" : "restore_failed";
    finalStatus.message =
        restored ? "Previous per-application preferences restored or a manual selection preserved."
                 : "Audio preference restore failed; recovery journal retained for the next launch. Check "
                   "Windows Volume mixer.";
    finalStatus.applied = !restored && finalStatus.applied;
    finalStatus.verified = false;
    finalStatus.error = restored ? S_OK : E_FAIL;
    Status(folder, pid, "stopped", finalStatus);
    if (logFile) {
        std::fclose(logFile);
        logFile = nullptr;
    }
    ReleaseMutex(journalOwner);
    CloseHandle(journalOwner);
    ReleaseMutex(owner);
    CloseHandle(owner);
    return 0;
}
} // namespace AudioGuard
