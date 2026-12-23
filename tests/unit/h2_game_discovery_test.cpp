#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include "launcher/h2_game_discovery.hpp"
namespace {
unsigned checks = 0;
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
void Write(const std::wstring& path, const std::string& bytes) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "fixture file created");
    DWORD written = 0;
    const bool okay = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                      written == bytes.size();
    CloseHandle(file);
    Check(okay, "fixture file written");
}
std::string Quote(const std::wstring& path) {
    const int count = WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), nullptr, 0,
                                          nullptr, nullptr);
    std::string bytes(static_cast<std::size_t>(count), 0);
    WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), bytes.data(), count, nullptr,
                        nullptr);
    std::string result = "\"";
    for (const char c : bytes) {
        if (c == '\\' || c == '"')
            result += '\\';
        result += c;
    }
    return result + '"';
}
std::string Manifest(const std::string& folder = "Hitman 2 Silent Assassin") {
    return "\"AppState\" {\"appid\" \"6850\" \"installdir\" \"" + folder + "\"}";
}
} // namespace
int main() {
    using namespace H2GameDiscovery;
    Check(SystemSources().fallbackExecutables.empty(),
          "automatic discovery never invents a developer-specific legacy location");
    wchar_t temp[32768]{};
    Check(GetTempPathW(32768, temp) > 0, "temp directory available");
    const auto root = std::wstring(temp) + L"h2-game-discovery-" + std::to_wstring(GetCurrentProcessId());
    const auto steam = root + L"\\Steam", library = root + L"\\Library \x0442\x0435\x0441\x0442",
               legacy = root + L"\\Legacy\\hitman2.exe";
    const auto first = steam + L"\\steamapps\\common\\Hitman 2 Silent Assassin\\hitman2.exe",
               second = library + L"\\steamapps\\common\\Hitman 2 Silent Assassin\\hitman2.exe";
    const auto settings = root + L"\\vr.ini";
    Write(settings, "\xef\xbb\xbf[Launcher]\r\nGameExe=" + std::filesystem::path(second).u8string() + "\r\n");
    Check(FromSettings(settings) == second,
          "UTF-8 BOM settings preserve the selected Unicode game path before the first save");
    Sources sources{{steam}, {legacy}};
    Write(steam + L"\\steamapps\\libraryfolders.vdf",
          "// \"path\" \"C:\\\\unrelated\"\n\"libraryfolders\" {\"0\" {\"path\" " + Quote(steam) +
              "} \"1\" {\"path\" " + Quote(library) + "} \"2\" {\"path\" " + Quote(library) + "}}\n");
    Write(library + L"\\steamapps\\appmanifest_6850.acf", Manifest());
    auto paths = SteamCandidates(sources);
    Check(paths.size() == 1 && paths[0] == second,
          "additional Steam library, Unicode path and duplicate library handled");
    const auto supported = [&](const std::wstring& path) { return path == second || path == legacy; };
    Check(Resolve(L"", sources, supported) == second,
          "verified Steam copy preferred over existing legacy copy");
    Check(Resolve(legacy, sources, supported) == legacy, "explicit legacy selection preserved");
    Check(Resolve(L"Z:\\missing\\hitman2.exe", sources, supported) == L"Z:\\missing\\hitman2.exe",
          "invalid explicit choice is not silently redirected");
    Write(steam + L"\\steamapps\\appmanifest_6850.acf", Manifest());
    Check(Resolve(L"", sources, supported) == second, "unrecognized first Steam executable skipped");
    Check(Resolve(L"", sources, [&](const auto& path) { return path == legacy; }) == legacy,
          "legacy fallback available when no supported Steam copy exists");
    Check(Resolve(L"", sources, [](const auto&) { return false; }).empty(),
          "no invented path when no supported installation exists");
    Write(library + L"\\steamapps\\appmanifest_6850.acf",
          "\"AppState\" {\"appid\" \"6860\" \"installdir\" \"Hitman 2 Silent Assassin\"}");
    paths = SteamCandidates(sources);
    Check(paths.size() == 1 && paths[0] == first, "manifest for wrong app rejected");
    Write(library + L"\\steamapps\\appmanifest_6850.acf", Manifest("..\\\\escape"));
    Check(SteamCandidates(sources).size() == 1, "manifest installdir traversal rejected");
    Write(library + L"\\steamapps\\appmanifest_6850.acf",
          "\"AppState\" {\"appid\" \"6850\" \"installdir\" \"Hitman 2 Silent Assassin\"");
    Check(SteamCandidates(sources).size() == 1, "truncated manifest rejected");
    Write(library + L"\\steamapps\\appmanifest_6850.acf",
          "\"AppState\" {\"appid\" \"6850\" \"installdir\" \"A\" \"installdir\" \"B\"}");
    Check(SteamCandidates(sources).size() == 1, "ambiguous manifest rejected");
    Write(steam + L"\\steamapps\\libraryfolders.vdf", "\"LibraryFolders\" {\"1\" " + Quote(library) + "}");
    Write(library + L"\\steamapps\\appmanifest_6850.acf", Manifest());
    Check(SteamCandidates(sources).size() == 2, "legacy Steam libraryfolders format supported");
    Check(!Supported(root + L"\\missing.exe"), "missing executable fails SHA validation");
    Write(root + L"\\unknown.exe", "not a supported game");
    Check(!Supported(root + L"\\unknown.exe"), "unknown executable fails SHA validation");
    std::filesystem::remove_all(root);
    std::printf("Hitman 2 installation discovery: %u checks passed; Steam first, explicit legacy selection, "
                "Unicode libraries, malformed manifests and unsupported files.\n",
                checks);
    return 0;
}
