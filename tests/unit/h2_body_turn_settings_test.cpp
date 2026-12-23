#include "shared/h2_body_turn_settings.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
namespace {
unsigned checks = 0;
void Check(bool okay, const char* what) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}
void Write(const std::wstring& path, const std::string& bytes) {
    auto file =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "fixture create");
    DWORD written = 0;
    Check(WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
              written == bytes.size(),
          "fixture bytes written");
    CloseHandle(file);
}
std::string Utf16(const std::wstring& s) {
    std::string b = "\xff\xfe";
    b.append(reinterpret_cast<const char*>(s.data()), s.size() * sizeof(wchar_t));
    return b;
}
std::string Bytes(const std::wstring& path) {
    Hitman2GameOptions::Detail::Text t;
    std::wstring error;
    Check(Hitman2GameOptions::Detail::Read(path, t, error), "fixture read");
    return t.bytes;
}
} // namespace
int main() {
    using namespace H2BodyTurnSettings;
    wchar_t temp[32768]{};
    Check(GetTempPathW(32768, temp) > 0, "temporary parent");
    const std::wstring root = std::wstring(temp) + L"H2-Turn-\x0418\x0433\x0440\x0430-" +
                              std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount());
    Check(CreateDirectoryW(root.c_str(), nullptr) != FALSE, "private Unicode fixture directory");
    const auto exe = root + L"\\hitman2.exe", package = root + L"\\vr.ini", game = root + L"\\Hitman2.ini";
    Write(exe, "fixture, never executed");
    const std::wstring packageText =
        L"[Other]\r\nGameExe=C:\\ignored\\hitman2.exe\r\n[Launcher] ; chosen\r\nGameExe=\"" + exe +
        L"\" ; keep\r\n";
    Write(package, Utf16(packageText));
    auto check = [&](const std::string& text, bool valid, Reason reason, float speed) {
        Write(game, text);
        const auto originalPackage = Bytes(package), originalGame = Bytes(game);
        const auto value = Load(package);
        Check(value.valid == valid && value.reason == reason, "calibration state and failure reason");
        Check(std::fabs(value.mouseSpeed - speed) < .0001f, "resolved mouse speed");
        if (valid)
            Check(std::fabs(value.countsPerRadian -
                            static_cast<float>(1.0 / (double(speed) * 3.14159265358979323846 / 180 * .04))) <
                      .001f,
                  "physical native conversion");
        else
            Check(value.countsPerRadian == 0, "invalid calibration has no gain");
        Check(Bytes(package) == originalPackage && Bytes(game) == originalGame,
              "both configurations read only");
    };
    check("; MouseSpeed 9\r\n[Video]\r\nWindow 1\r\n", true, Reason::None, 1.f);
    check("# MouseSpeed 99\n mOuSeSpEeD = \"1.25\" ; comment\n", true, Reason::None, 1.25f);
    check(Utf16(L"; UTF-16\r\nMOUSESPEED 2.5 # comment\r\n"), true, Reason::None, 2.5f);
    check("\xef\xbb\xbfMouseSpeed 0.001\r\n", true, Reason::None, .1f);
    check("MouseSpeed 999\n", true, Reason::None, 70.f);
    check("MouseSpeed 1\nMouseSpeed 2\n", false, Reason::MouseSpeedAmbiguous, 1.f);
    check("MouseSpeed nope\n", false, Reason::MouseSpeedInvalid, 1.f);
    check("MouseSpeed \"1\"junk\n", false, Reason::MouseSpeedInvalid, 1.f);
    check("MouseSpeed nan\n", false, Reason::MouseSpeedInvalid, 1.f);
    check("UseGameController\nMouseSpeed 2\n", false, Reason::GameControllerEnabled, 1.f);
    check("UseGameController 0\n", false, Reason::GameControllerEnabled, 1.f);
    Write(package, Utf16(packageText + L"GameExe=\"" + exe + L"\"\r\n"));
    auto invalid = Load(package);
    Check(!invalid.valid && invalid.reason == Reason::GameExeMissingOrAmbiguous,
          "ambiguous package GameExe rejected");
    Write(package, Utf16(L"[Launcher]\r\nGameExe=relative\\hitman2.exe\r\n"));
    invalid = Load(package);
    Check(!invalid.valid && invalid.reason == Reason::GamePathInvalid, "relative game path rejected");
    Write(game, "MouseSpeed 0.8\r\n");
    Write(package, Utf16(L"[Launcher]\r\nGameExe=\r\n"));
    auto automatic = LoadForGame(exe);
    Check(automatic.valid && std::fabs(automatic.mouseSpeed - .8f) < .0001f &&
              automatic.countsPerRadian > 1700,
          "blank automatic GameExe calibrates from the actual Unicode game executable directory");
    const auto blankPackage = Bytes(package), actualGame = Bytes(game);
    Write(package, Utf16(L"[Launcher]\r\nGameExe=C:\\nonexistent-other-install\\hitman2.exe\r\n"));
    automatic = LoadForGame(exe);
    Check(automatic.valid && std::fabs(automatic.mouseSpeed - .8f) < .0001f,
          "actual process path overrides a stale explicit setting for another game installation");
    Check(ProcessExecutable(GetCurrentProcessId()).find(L"h2_body_turn_settings_test.exe") !=
              std::wstring::npos,
          "query-limited process inspection resolves the actual current executable");
    Write(package, Utf16(packageText));
    invalid = Load(package, GetCurrentProcessId());
    Check(!invalid.valid && invalid.reason == Reason::GamePathInvalid,
          "a queryable unrelated executable cannot borrow calibration from a configured game path");
    const auto fallback = Load(package, 0xffffffffu);
    Check(fallback.valid && std::fabs(fallback.mouseSpeed - .8f) < .0001f,
          "an unavailable PID retains explicit-path compatibility for offline callers");
    Check(Bytes(game) == actualGame,
          "actual game configuration remains byte-exact after PID and path calibration");
    Write(package, blankPackage);
    Check(Bytes(package) == blankPackage && Bytes(game) == actualGame,
          "automatic calibration leaves blank portable settings untouched");
    Check(DeleteFileW(game.c_str()) && DeleteFileW(package.c_str()) && DeleteFileW(exe.c_str()) &&
              RemoveDirectoryW(root.c_str()),
          "remove only private fixture files");
    std::printf("H2 body-turn calibration: %u checks passed.\n", checks);
}
