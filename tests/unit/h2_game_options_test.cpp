#include "shared/h2_game_options.hpp"
#include "launcher/h2_launch_game_options.hpp"
#include <cstdio>
#include <cstdlib>

namespace {
unsigned checks = 0;
std::wstring folder, game, ini;
void Check(bool value, const char* text) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
void Write(const std::wstring& path, const std::string& bytes) {
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "create isolated fixture file");
    DWORD n = 0;
    Check(WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) && n == bytes.size(),
          "write complete fixture bytes");
    CloseHandle(file);
}
std::string ReadBytes(const std::wstring& path) {
    Hitman2GameOptions::Detail::Text text;
    std::wstring error;
    Check(Hitman2GameOptions::Detail::Read(path, text, error), "read isolated file");
    return text.bytes;
}
Hitman2GameOptions::State Read() {
    Hitman2GameOptions::State state;
    std::wstring error;
    Check(Hitman2GameOptions::Read(game, state, error) && state.loaded && error.empty(),
          "read native game options");
    return state;
}
void Apply(const Hitman2GameOptions::State& state) {
    std::wstring error;
    Check(Hitman2GameOptions::Apply(game, state, error) && error.empty(), "apply isolated game options");
}
std::string Utf16(const std::wstring& text) {
    std::string bytes = "\xff\xfe";
    bytes.append(reinterpret_cast<const char*>(text.data()), text.size() * 2);
    return bytes;
}
} // namespace
int main() {
    using namespace Hitman2GameOptions;
    wchar_t temp[32768]{};
    Check(GetTempPathW(32768, temp) != 0, "temporary parent");
    folder = std::wstring(temp) + L"Hitman2-Game-Options-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
             std::to_wstring(GetTickCount());
    Check(CreateDirectoryW(folder.c_str(), nullptr) != FALSE, "private fixture directory");
    game = folder + L"\\hitman2.exe";
    ini = folder + L"\\hitman2.ini";
    Check(CreateDirectoryW((folder + L"\\Scenes").c_str(), nullptr) != FALSE &&
              CreateDirectoryW((folder + L"\\Scenes\\AllLevels").c_str(), nullptr) != FALSE,
          "private original-scene fixture directories");
    const auto scene = folder + L"\\Scenes\\AllLevels\\LevelMenu.ZIP";
    Write(scene, "fixture-only");
    Write(game, "never executed");
    const std::string original = "; keep heading\r\nDefaultScene=MainMenu.gms ; custom startup\r\nResolution "
                                 "1920x1080\r\nUnknownKeep 77\r\n;EnableCheats 1\r\nEnableConsole 0\r\n";
    Write(ini, original);
    auto state = Read();
    Check(!state.cheats && !state.missionSelect, "console alone does not mean native cheats are enabled");
    Apply(state);
    Check(ReadBytes(ini) == original,
          "unchanged options preserve all bytes including custom startup and independent console");
    state.cheats = true;
    Apply(state);
    auto output = ReadBytes(ini);
    Check(output.find("EnableCheats 1\r\n") != std::string::npos &&
              output.find("EnableConsole 1\r\n") != std::string::npos,
          "cheats checkbox enables both original native presence options");
    Check(output.find("DefaultScene=MainMenu.gms ; custom startup") != std::string::npos &&
              output.find("UnknownKeep 77") != std::string::npos,
          "cheats do not change custom scene or unknown graphics settings");
    Check(ReadBytes(ini + L".hitman2-vr-options.bak") == original,
          "immutable backup preserves the entire pre-change configuration");
    Write(ini, "DefaultScene=AllLevels/Logos.gms\nEnableCheats 0\nEnableConsole 0\nEnableCheats 1 ; "
               "duplicate\n# EnableConsole 1\n");
    state = Read();
    Check(state.cheats, "EnableCheats0 is ON because native code tests key presence");
    state.cheats = false;
    Apply(state);
    output = ReadBytes(ini);
    Detail::Text decoded;
    std::wstring error;
    Check(Detail::Read(ini, decoded, error) && Detail::Find(decoded.value, L"EnableCheats").empty() &&
              Detail::Find(decoded.value, L"EnableConsole").empty(),
          "OFF removes every real key rather than writing an ineffective zero");
    Check(output.find("# EnableConsole 1") != std::string::npos &&
              output.find("DefaultScene=AllLevels/Logos.gms") != std::string::npos,
          "commented examples and scene remain intact while disabling cheats");
    Write(ini, "DefaultScene=MainMenu.gms ; keep comment\nResolution 2560x1440\n");
    state = Read();
    state.missionSelect = true;
    Apply(state);
    output = ReadBytes(ini);
    Check(output.find("DefaultScene=AllLevels\\LevelMenu.gms ; keep comment") != std::string::npos &&
              output.find("Resolution 2560x1440") != std::string::npos,
          "native selector replaces only startup scene and retains inline comments");
    Check(!Read().cheats && Read().missionSelect,
          "mission selector requires no cheat flags or save modifications");
    state = Read();
    state.missionSelect = false;
    Apply(state);
    Check(ReadBytes(ini) == "DefaultScene=MainMenu.gms ; keep comment\nResolution 2560x1440\n",
          "turning selector off restores previous custom startup after a fresh settings read");
    Check(DeleteFileW((ini + L".hitman2-vr-startup-scene.txt").c_str()) != FALSE,
          "remove only known fixture metadata");
    Write(ini, "DefaultScene=AllLevels\\LevelMenu.gms\n");
    state = Read();
    state.missionSelect = false;
    Apply(state);
    Check(ReadBytes(ini) == "DefaultScene=AllLevels\\Logos.gms\n",
          "unmanaged pre-existing selector can return to the original logos path");
    const auto unicode = Utf16(L"; "
                               L"\x041f\x0440\x0438\x043c\x0435\x0440\r\nDefaultScene=AllLevels\\Logos."
                               L"gms\r\nEnableConsole\r\nWindow 1\r\n");
    Write(ini, unicode);
    state = Read();
    state.cheats = true;
    state.missionSelect = true;
    Apply(state);
    Check(Detail::Read(ini, decoded, error) && decoded.encoding == Detail::Text::Utf16 &&
              decoded.value.find(L"; \x041f\x0440\x0438\x043c\x0435\x0440\r\n") != std::wstring::npos,
          "UTF-16 BOM and Unicode comments are retained");
    Check(decoded.value.find(L"EnableConsole 1\r\n") != std::wstring::npos,
          "presence-only key gets a valid separator when enabled");
    state = Read();
    const auto before = ReadBytes(ini);
    state.cheats = false;
    std::wstring different = game + L"other";
    Check(!Apply(different, state, error) && ReadBytes(ini) == before,
          "changing selected game path requires reloading actual options");
    state = Read();
    state.missionSelect = false;
    Write(ini, Utf16(L"DefaultScene=AnotherCustom.gms\r\nEnableCheats 1\r\n"));
    const auto concurrent = ReadBytes(ini);
    Check(!Apply(game, state, error) && ReadBytes(ini) == concurrent,
          "external startup edits are rejected without being overwritten");
    Write(ini, "DefaultScene=AllLevels/Logos.gms\nDefaultScene=MainMenu.gms\n");
    Check(!Read(game, state, error), "ambiguous duplicate startup scene is rejected");
    const auto profile = folder + L"\\vr.ini";
    const auto configured = Utf16(L"DefaultScene=AllLevels\\LevelMenu.gms\r\nResolution 3840x2160\r\nWindow "
                                  L"1\r\nEnableCheats 1\r\nEnableConsole 1\r\nUnknownKeep 77\r\n");
    Write(ini, configured);
    Write(profile, "[Connection]\nMode=Meta\n");
    Check(H2LaunchGameOptions::ApplyStored(profile, game, error) && ReadBytes(ini) == configured,
          "legacy mod profiles without Game preferences keep the installation's explicit choices and exact "
          "bytes");
    Write(profile, Utf16(L"[Game]\r\nCheats=0\r\nMissionSelect=0\r\n"));
    Check(H2LaunchGameOptions::ApplyStored(profile, game, error) && !Read().cheats && !Read().missionSelect,
          "fresh release preferences disable native presence-only cheats and the mission selector before a "
          "command-line launch");
    Check(Detail::Read(ini, decoded, error) && decoded.encoding == Detail::Text::Utf16 &&
              decoded.value.find(L"Resolution 3840x2160\r\nWindow 1\r\n") != std::wstring::npos &&
              decoded.value.find(L"UnknownKeep 77") != std::wstring::npos,
          "release modifiers preserve high-resolution windowed mode, Unicode encoding and unknown native "
          "settings");
    Write(profile, "[Game]\nCheats=1\nMissionSelect=1\n");
    Check(H2LaunchGameOptions::ApplyStored(profile, game, error) && Read().cheats && Read().missionSelect,
          "saved enabled modifiers work through the same non-GUI launch path");
    Write(ini, "DefaultScene=AllLevels/LevelMenu.gms\nEnableCheats 1\nEnableConsole 0\n");
    Check(H2LaunchGameOptions::ApplyStored(profile, game, error) && Read().consoleValueOn,
          "an enabled profile restores the console when cheats were already active");
    Write(profile, "[Game]\nCheats=0\nMissionSelect=0\n");
    Check(H2LaunchGameOptions::ApplyStored(profile, game, error) && !Read().cheats && !Read().missionSelect,
          "saved disabled modifiers can undo a previous enabled launch");
    const auto preferencesBefore = ReadBytes(ini);
    state = Read();
    Write(profile, "[Game]\nCheats=1\nMissionSelect=unexpected\n");
    Check(!H2LaunchGameOptions::ReadStored(profile, state, error) && !state.cheats && !state.missionSelect,
          "invalid second preference leaves the complete desired state unchanged");
    Check(!H2LaunchGameOptions::ApplyStored(profile, game, error) && ReadBytes(ini) == preferencesBefore,
          "invalid saved game preference fails before any native INI write");
    Write(profile, "[Game]\nCheats=\n");
    Check(!H2LaunchGameOptions::ApplyStored(profile, game, error) && ReadBytes(ini) == preferencesBefore,
          "an explicit empty preference is rejected rather than treated as a missing legacy key");
    {
        H2LaunchGameOptions::Session session;
        const std::string desktop = "DefaultScene=AllLevels/Logos.gms\r\nResolution 1920x1080 ; "
                                    "desktop\r\nEnableConsole\r\nMusicVolume 88";
        Write(ini, desktop);
        Write(profile, "[Game]\nCheats=1\nMissionSelect=1\nVRResolution=3840x2160\n");
        Check(session.Begin(profile, game, error) && Read().missionSelect && Read().cheats &&
                  Read().consoleValueOn && ReadBytes(ini).find("Resolution 3840x2160") != std::string::npos &&
                  ReadBytes(ini).find("Window 1") != std::string::npos,
              "only the running VR session gets a 4K window and the requested gameplay profile");
        Check(session.Finish(error) && ReadBytes(ini) == desktop,
              "the desktop profile returns byte for byte on exit");
        Check(session.Begin(profile, game, error), "start a second VR session");
        auto saved = ReadBytes(ini);
        saved.replace(saved.find("MusicVolume 88"), 14, "MusicVolume 47");
        Write(ini, saved);
        Check(session.Finish(error) && !Read().missionSelect && !Read().cheats &&
                  ReadBytes(ini).find("MusicVolume 47") != std::string::npos &&
                  ReadBytes(ini).find("Window") == std::string::npos &&
                  ReadBytes(ini).find("1920x1080 ; desktop") != std::string::npos,
              "VR profile restoration preserves sound settings changed while playing");
        Write(ini + L".hitman2-vr-desktop", desktop);
        Write(ini + L".hitman2-vr-active", saved);
        Write(ini, saved);
        Write(profile, "[Game]\nVRResolution=bad\n");
        Check(!session.Begin(profile, game, error) && ReadBytes(ini) == desktop,
              "interrupted session recovery precedes validation of the next profile");
        Write(ini, unicode);
        Write(profile, "[Game]\nVRResolution=3840x2160\nCheats=1\n");
        Check(session.Begin(profile, game, error) && session.Finish(error) && ReadBytes(ini) == unicode,
              "restore UTF-16 profiles on early launcher exit");
    }
    Write(ini, "DefaultScene=AllLevels/Logos.gms\n");
    state = Read();
    state.missionSelect = true;
    Check(DeleteFileW(scene.c_str()) != FALSE, "remove known private selector asset fixture");
    const auto missing = ReadBytes(ini);
    Check(!Apply(game, state, error) && ReadBytes(ini) == missing,
          "missing selector asset fails without changing game options");
    const auto gameBefore = ReadBytes(game);
    Check(gameBefore == "never executed", "game executable is never modified");
    for (const auto& file :
         {ini, game, profile, ini + L".hitman2-vr-options.bak", ini + L".hitman2-vr-startup-scene.txt"})
        if (Detail::File(file))
            Check(DeleteFileW(file.c_str()) != FALSE, "delete only enumerated private fixture files");
    Check(RemoveDirectoryW((folder + L"\\Scenes\\AllLevels").c_str()) != FALSE &&
              RemoveDirectoryW((folder + L"\\Scenes").c_str()) != FALSE &&
              RemoveDirectoryW(folder.c_str()) != FALSE,
          "remove empty private fixture directories");
    std::printf("Hitman2 native game options: %u checks passed; presence-aware cheats, original mission "
                "selector, custom startup restore, Unicode and concurrent edits.\n",
                checks);
}
