#pragma once
#include "h2_game_options.hpp"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>

// Read only once at host startup. The game interprets the mere presence of
// UseGameController as selecting its native controller path, including "0".
namespace H2BodyTurnSettings {
enum class Reason {
    None,
    PackageUnreadable,
    GameExeMissingOrAmbiguous,
    GamePathInvalid,
    GameConfigUnreadable,
    GameControllerEnabled,
    MouseSpeedAmbiguous,
    MouseSpeedInvalid
};
struct Calibration {
    bool valid = false;
    float mouseSpeed = 1.f, countsPerRadian = 0.f;
    Reason reason = Reason::PackageUnreadable;
};
inline const char* ReasonText(Reason reason) {
    switch (reason) {
    case Reason::None:
        return "ready";
    case Reason::PackageUnreadable:
        return "package settings unreadable";
    case Reason::GameExeMissingOrAmbiguous:
        return "game executable setting missing or ambiguous";
    case Reason::GamePathInvalid:
        return "game executable path invalid";
    case Reason::GameConfigUnreadable:
        return "game configuration unreadable";
    case Reason::GameControllerEnabled:
        return "native game controller mode enabled";
    case Reason::MouseSpeedAmbiguous:
        return "duplicate MouseSpeed settings";
    case Reason::MouseSpeedInvalid:
        return "invalid MouseSpeed setting";
    }
    return "unknown";
}
inline bool AbsoluteGamePath(const std::wstring& path) {
    const bool drive = path.size() >= 3 &&
                       ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
                       path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
    const bool unc =
        path.size() > 4 && (path[0] == L'\\' || path[0] == L'/') && (path[1] == L'\\' || path[1] == L'/');
    const auto slash = path.find_last_of(L"\\/");
    return (drive || unc) && slash != std::wstring::npos &&
           Hitman2GameOptions::Detail::Same(path.substr(slash + 1), L"hitman2.exe");
}
inline bool ValidSuffix(const std::wstring& text, const Hitman2GameOptions::Detail::Line& line) {
    auto pos = line.valueEnd;
    while (pos < line.end &&
           (text[pos] == L' ' || text[pos] == L'\t' || text[pos] == L'\r' || text[pos] == L'\n'))
        ++pos;
    return pos == line.end || text[pos] == L';' || text[pos] == L'#';
}
inline std::wstring LauncherLines(const std::wstring& text) {
    using namespace Hitman2GameOptions::Detail;
    std::wstring lines;
    bool selected = false;
    for (std::size_t at = 0; at < text.size();) {
        const auto newline = text.find(L'\n', at),
                   end = newline == std::wstring::npos ? text.size() : newline + 1;
        const auto trimmed = Trim(text.substr(at, end - at));
        if (!trimmed.empty() && trimmed.front() == L'[') {
            const auto close = trimmed.find(L']');
            const auto rest = close == std::wstring::npos ? L"" : Trim(trimmed.substr(close + 1));
            selected = close != std::wstring::npos && Same(Trim(trimmed.substr(1, close - 1)), L"Launcher") &&
                       (rest.empty() || rest.front() == L';' || rest.front() == L'#');
        } else if (selected)
            lines.append(text, at, end - at);
        at = end;
    }
    return lines;
}
inline Calibration LoadForGame(const std::wstring& gameExe) {
    using namespace Hitman2GameOptions::Detail;
    Calibration result;
    std::wstring error;
    if (!AbsoluteGamePath(gameExe) || !File(gameExe)) {
        result.reason = Reason::GamePathInvalid;
        return result;
    }
    Text game;
    if (!Read(Join(Parent(gameExe), L"Hitman2.ini"), game, error)) {
        result.reason = Reason::GameConfigUnreadable;
        return result;
    }
    if (!Find(game.value, L"UseGameController").empty()) {
        result.reason = Reason::GameControllerEnabled;
        return result;
    }
    const auto speed = Find(game.value, L"MouseSpeed");
    if (speed.size() > 1) {
        result.reason = Reason::MouseSpeedAmbiguous;
        return result;
    }
    if (!speed.empty()) {
        if (!ValidSuffix(game.value, speed[0])) {
            result.reason = Reason::MouseSpeedInvalid;
            return result;
        }
        const auto value = Trim(speed[0].content);
        wchar_t* end = nullptr;
        const double parsed = value.empty() ? 0.0 : std::wcstod(value.c_str(), &end);
        if (value.empty() || !end || *end || !std::isfinite(parsed)) {
            result.reason = Reason::MouseSpeedInvalid;
            return result;
        }
        result.mouseSpeed = static_cast<float>(std::clamp(parsed, .1, 70.0));
    }
    constexpr double pi = 3.14159265358979323846;
    result.countsPerRadian =
        static_cast<float>(1.0 / (static_cast<double>(result.mouseSpeed) * pi / 180.0 * .04));
    result.valid = true;
    result.reason = Reason::None;
    return result;
}
inline std::wstring ProcessExecutable(DWORD pid) {
    if (!pid)
        return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    wchar_t path[32768]{};
    DWORD count = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    const bool found = QueryFullProcessImageNameW(process, 0, path, &count) != FALSE;
    CloseHandle(process);
    return found ? std::wstring(path, count) : std::wstring();
}
inline Calibration Load(const std::wstring& packageVrIni, DWORD gamePid = 0) {
    using namespace Hitman2GameOptions::Detail;
    // The source process is authoritative, including when automatic discovery
    // deliberately leaves GameExe blank or the package names another install.
    // A queryable wrong executable is rejected, never replaced by an INI path.
    const auto running = ProcessExecutable(gamePid);
    if (!running.empty())
        return LoadForGame(running);
    Calibration result;
    Text package;
    std::wstring error;
    if (!Read(packageVrIni, package, error))
        return result;
    const auto launcher = LauncherLines(package.value);
    const auto paths = Find(launcher, L"GameExe");
    if (paths.size() != 1) {
        result.reason = Reason::GameExeMissingOrAmbiguous;
        return result;
    }
    const auto gameExe = Trim(paths[0].content);
    if (!ValidSuffix(launcher, paths[0])) {
        result.reason = Reason::GamePathInvalid;
        return result;
    }
    return LoadForGame(gameExe);
}
} // namespace H2BodyTurnSettings
