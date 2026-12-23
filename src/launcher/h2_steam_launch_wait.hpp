#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <string>

// Read only a bounded tail of the registered client's log. The result is a
// diagnostic hint, never permission to dismiss a Steam prompt or inject a PID.
namespace H2SteamLaunchWait {
enum class Pending { None, Interstitial, CreatingProcess, Other };
struct State {
    bool found = false;
    std::uint64_t action = 0;
    Pending pending = Pending::None;
};
inline State Parse(const std::string& bytes) {
    State state;
    const std::string marker = "GameAction [AppID 6850, ActionID ";
    for (std::size_t start = 0; start < bytes.size();) {
        const auto end = bytes.find('\n', start);
        if (end == std::string::npos)
            break;
        const auto line = bytes.substr(start, end - start);
        start = end + 1;
        const auto at = line.find(marker);
        if (at == std::string::npos)
            continue;
        auto cursor = at + marker.size();
        const auto digits = cursor;
        std::uint64_t action = 0;
        while (cursor < line.size() && line[cursor] >= '0' && line[cursor] <= '9' && cursor - digits < 10) {
            action = action * 10 + static_cast<unsigned>(line[cursor] - '0');
            ++cursor;
        }
        if (cursor == digits || line.compare(cursor, 14, "] : LaunchApp ") != 0)
            continue;
        cursor += 14;
        state = {true, action, Pending::None};
        const std::string waiting = "waiting for user response to ";
        if (line.compare(cursor, waiting.size(), waiting) != 0)
            continue;
        cursor += waiting.size();
        const auto stop = line.find_first_of(" \t\r\"", cursor);
        const auto task = line.substr(cursor, stop == std::string::npos ? std::string::npos : stop - cursor);
        state.pending = task == "ShowInterstitials" ? Pending::Interstitial
                        : task == "CreatingProcess" ? Pending::CreatingProcess
                                                    : Pending::Other;
    }
    return state;
}
inline State Read(const std::wstring& installedClient) {
    const auto slash = installedClient.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    const auto path = installedClient.substr(0, slash + 1) + L"logs\\console_log.txt";
    const auto file =
        CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    constexpr std::size_t maximum = 128 * 1024;
    LARGE_INTEGER size{}, offset{};
    State result;
    if (GetFileSizeEx(file, &size) && size.QuadPart >= 0) {
        offset.QuadPart = size.QuadPart > maximum ? size.QuadPart - maximum : 0;
        if (SetFilePointerEx(file, offset, nullptr, FILE_BEGIN)) {
            std::string bytes(static_cast<std::size_t>(size.QuadPart - offset.QuadPart), 0);
            DWORD count = 0;
            if (bytes.empty() ||
                ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr)) {
                bytes.resize(count);
                // A cut record at the beginning cannot authorize a diagnosis.
                if (offset.QuadPart) {
                    const auto newline = bytes.find('\n');
                    bytes = newline == std::string::npos ? std::string{} : bytes.substr(newline + 1);
                }
                result = Parse(bytes);
            }
        }
    }
    CloseHandle(file);
    return result;
}
} // namespace H2SteamLaunchWait
