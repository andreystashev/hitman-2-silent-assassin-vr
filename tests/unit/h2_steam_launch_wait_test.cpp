#include "launcher/h2_steam_launch_wait.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
unsigned checks = 0;
void Check(bool value, const char* what) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}
std::string Line(unsigned app, unsigned action, const char* message) {
    return "[2026-10-28 20:40:37] GameAction [AppID " + std::to_string(app) + ", ActionID " +
           std::to_string(action) + "] : LaunchApp " + message + "\n";
}
void Write(const std::wstring& path, const std::string& text) {
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "create fixture log");
    DWORD count = 0;
    Check(WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) &&
              count == text.size(),
          "write fixture log");
    CloseHandle(file);
}
} // namespace
int main() {
    using namespace H2SteamLaunchWait;
    const auto pending = Line(6850, 57, "changed task to ShowInterstitials with \"\"") +
                         Line(6850, 57, "waiting for user response to ShowInterstitials \"\"");
    auto state = Parse(pending);
    Check(state.found && state.action == 57 && state.pending == Pending::Interstitial,
          "exact App6850 pending confirmation detected");
    state = Parse(pending + Line(250820, 58, "changed task to Completed with \"\""));
    Check(state.action == 57 && state.pending == Pending::Interstitial,
          "unrelated SteamVR launch cannot clear game confirmation");
    state = Parse(pending + Line(68500, 59, "changed task to Completed with \"\""));
    Check(state.action == 57 && state.pending == Pending::Interstitial,
          "AppID prefix cannot match another game");
    state = Parse(pending + Line(6850, 57, "continues with user response \"ShowInterstitials\""));
    Check(state.found && state.pending == Pending::None,
          "continued confirmation clears older pending status");
    state = Parse(pending + Line(6850, 58, "changed task to RunningInstallScript with \"\""));
    Check(state.action == 58 && state.pending == Pending::None,
          "new launch phase supersedes old pending status");
    state = Parse(pending + Line(6850, 57, "waiting for user response to CreatingProcess \"\""));
    Check(state.pending == Pending::CreatingProcess,
          "creating process is distinct from a confirmation interstitial");
    state = Parse(pending + Line(6850, 57, "waiting for user response to UnknownTask \"\""));
    Check(state.pending == Pending::Other, "unknown Steam task is not misreported as interstitial");
    state = Parse(pending +
                  "[partial] GameAction [AppID 6850, ActionID 57] : LaunchApp continues with user response");
    Check(state.pending == Pending::Interstitial,
          "unflushed partial last line cannot clear complete diagnosis");
    Check(!Parse(Line(6850, 57, "unused").replace(0, 99, "unrelated")).found, "malformed action is ignored");
    state = Parse("GameAction [AppID 6850, ActionID 99999999999999999999999] : LaunchApp waiting for user "
                  "response to ShowInterstitials \"\"\n");
    Check(!state.found, "unbounded action identifier is rejected");
    wchar_t temp[32768]{};
    Check(GetTempPathW(32768, temp) != 0, "temporary parent");
    const auto folder = std::wstring(temp) + L"H2-Steam-Wait-\x0418\x0433\x0440\x044b-" +
                        std::to_wstring(GetCurrentProcessId());
    const auto logs = folder + L"\\logs", path = logs + L"\\console_log.txt",
               client = folder + L"\\steam.exe";
    Check(CreateDirectoryW(folder.c_str(), nullptr) != FALSE &&
              CreateDirectoryW(logs.c_str(), nullptr) != FALSE,
          "private Unicode Steam folder");
    Check(!Read(client).found, "absent client log is nonfatal");
    Write(path, std::string(256 * 1024, 'x') + '\n' + pending);
    state = Read(client);
    Check(state.pending == Pending::Interstitial && state.action == 57,
          "bounded tail reaches latest matching event without reading whole log");
    Write(path, pending + Line(6850, 57, "changed task to Completed with \"\""));
    Check(Read(client).pending == Pending::None, "real-file completion supersedes stale confirmation");
    Write(path, pending + std::string(256 * 1024, 'x') + '\n');
    Check(!Read(client).found, "events outside the bounded tail are ignored");
    Check(DeleteFileW(path.c_str()) != FALSE && RemoveDirectoryW(logs.c_str()) != FALSE &&
              RemoveDirectoryW(folder.c_str()) != FALSE,
          "remove private log fixture");
    std::printf("Hitman2 Steam launch wait diagnostics: %u checks PASS; bounded read-only log, exactApp6850, "
                "newer-state precedence, unrelatedApps and partial records; no Steam/game launched.\n",
                checks);
}
