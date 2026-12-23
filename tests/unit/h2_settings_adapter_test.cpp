// Characterize the H2 launcher contract without a supported game or headset.
// Checks and fixture setup deliberately remain active in NDEBUG builds.
#include "launcher/h2_settings_adapter.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>

namespace {
unsigned checks = 0;

void Check(bool okay, const char* description) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", description);
        std::exit(1);
    }
}

struct Fixture {
    std::wstring folder, ini;

    Fixture() {
        wchar_t parent[MAX_PATH]{}, temporary[MAX_PATH]{};
        Check(GetTempPathW(MAX_PATH, parent) != 0, "find isolated fixture parent");
        Check(GetTempFileNameW(parent, L"h2s", 0, temporary) != 0, "reserve isolated fixture name");
        Check(DeleteFileW(temporary) != FALSE, "remove reserved fixture file");
        Check(CreateDirectoryW(temporary, nullptr) != FALSE, "create isolated fixture directory");
        folder = temporary;
        ini = folder + L"\\vr.ini";
        Put(L"Launcher", L"GameExe", L"C:\\fixture\\unsupported-hitman2.exe");
    }

    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    ~Fixture() {
        // Flush the Windows profile cache before deleting its private files.
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
        DeleteFileW((ini + L"." + std::to_wstring(GetCurrentProcessId()) + L".settings.tmp").c_str());
        DeleteFileW(ini.c_str());
        RemoveDirectoryW(folder.c_str());
    }

    void Put(const wchar_t* section, const wchar_t* key, const wchar_t* value) const {
        Check(WritePrivateProfileStringW(section, key, value, ini.c_str()) != FALSE,
              "write isolated INI fixture");
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, ini.c_str());
    }

    std::wstring Read(const wchar_t* section, const wchar_t* key) const {
        wchar_t value[32768]{};
        GetPrivateProfileStringW(section, key, L"<missing>", value, 32768, ini.c_str());
        return value;
    }

    std::string Bytes() const {
        HANDLE file = CreateFileW(ini.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, 0, nullptr);
        Check(file != INVALID_HANDLE_VALUE, "read private INI bytes");
        LARGE_INTEGER size{};
        const bool sized = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart < 1024 * 1024;
        std::string bytes(sized ? static_cast<std::size_t>(size.QuadPart) : 0, '\0');
        DWORD got = 0;
        const bool read =
            sized && (bytes.empty() ||
                      (ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) &&
                       got == bytes.size()));
        CloseHandle(file);
        Check(read, "read complete private INI snapshot");
        return bytes;
    }
};

void CheckDefaults() {
    Fixture fixture;
    auto app = Hitman2SettingsAdapter::Create(fixture.folder);
    std::wstring error;
    Check(VrModLauncher::ValidateModel(app.model, error), "default adapter model is structurally valid");
    Check(app.model.Get(L"connection").value == L"Meta", "default connection is Meta");
    Check(app.model.Get(L"renderer").value == L"Original", "default renderer is Original");
    Check(app.model.Get(L"game").value == fixture.Read(L"Launcher", L"GameExe"),
          "saved executable path is retained without discovery");
    Check(!app.model.Get(L"runtime").enabled, "Meta disables the runtime editor");
    Check(!app.model.Get(L"cheats").enabled && !app.model.Get(L"missions").enabled,
          "unsupported executable disables native game options");
    Check(!app.inspect(app.model, error) && !error.empty(),
          "unsupported executable cannot pass launch inspection");
}

void CheckLegacyConnectionNames() {
    Fixture fixture;
    for (const auto& entry :
         {std::pair{L"meta", L"Meta"}, std::pair{L"meta-link", L"Meta"}, std::pair{L"steamvr", L"SteamVR"},
          std::pair{L"vdxr", L"VDXR"}, std::pair{L"oPeNxR", L"OpenXR"}, std::pair{L"AUTO", L"Auto"}}) {
        fixture.Put(L"Connection", L"Mode", entry.first);
        auto app = Hitman2SettingsAdapter::Create(fixture.folder);
        std::wstring error;
        Check(VrModLauncher::ValidateModel(app.model, error),
              "legacy connection alias/case opens the shared UI");
        Check(app.model.Get(L"connection").value == entry.second,
              "valid legacy connection normalizes to the matching option");
    }
    fixture.Put(L"Connection", L"Mode", L"unknown-runtime");
    auto app = Hitman2SettingsAdapter::Create(fixture.folder);
    std::wstring error;
    Check(!VrModLauncher::ValidateModel(app.model, error),
          "actually invalid connection is not silently normalized");
}

void CheckPersistence() {
    Fixture fixture;
    fixture.Put(L"Weapons", L"Crosshair", L"1");
    fixture.Put(L"Weapons", L"PhysicalReload", L"1");
    fixture.Put(L"UI", L"WristMenu", L"0");
    fixture.Put(L"Foreign", L"Keep", L"unrelated value");
    fixture.Put(L"VR", L"BodyYawFollow", L"0");
    fixture.Put(L"VR", L"AutoStart", L"0");
    auto app = Hitman2SettingsAdapter::Create(fixture.folder);
    app.model.Get(L"game").value = L"D:\\Uninstalled Game\\hitman2.exe";
    app.model.Get(L"connection").value = L"SteamVR";
    std::wstring error;
    Check(app.save(app.model, error), "settings can be saved before a supported game is installed");
    Check(fixture.Read(L"Launcher", L"GameExe") == L"D:\\Uninstalled Game\\hitman2.exe",
          "game path maps to Launcher.GameExe");
    Check(fixture.Read(L"Connection", L"Mode") == L"SteamVR", "connection maps to Connection.Mode");
    Check(fixture.Read(L"VR", L"AutoStart") == L"1", "RC1 always enables VR startup");
    Check(fixture.Read(L"Weapons", L"Crosshair") == L"1", "launcher preserves the in-game crosshair setting");
    Check(fixture.Read(L"UI", L"WristMenu") == L"0", "launcher preserves the existing wrist HUD preference");
    Check(fixture.Read(L"Game", L"Cheats") == L"0" && fixture.Read(L"Game", L"MissionSelect") == L"0",
          "game modifiers persist for checked CLI launch");
    Check(fixture.Read(L"Weapons", L"PhysicalReload") == L"1",
          "launcher preserves the in-game physical reload setting");
    Check(fixture.Read(L"Foreign", L"Keep") == L"unrelated value", "unknown INI sections survive saving");
    Check(fixture.Read(L"VR", L"BodyYawFollow") == L"0",
          "unmapped settings in a modified section survive saving");
    Check(fixture.Read(L"Launcher", L"GameExe") == app.model.Get(L"game").value,
          "save keeps the executable field in sync");
}

void CheckRenderers() {
    Fixture fixture;
    fixture.Put(L"Renderer", L"Mode", L"OpenGL");
    auto fallback = Hitman2SettingsAdapter::Create(fixture.folder);
    Check(fallback.model.Get(L"renderer").value == L"OpenGL", "renderer falls back to Renderer.Mode");
    fixture.Put(L"Renderer", L"Mode", L"D3D8");
    auto legacy = Hitman2SettingsAdapter::Create(fixture.folder);
    Check(legacy.model.Get(L"renderer").value == L"Original", "legacy D3D8 backend normalizes to Original");
    fixture.Put(L"Launcher", L"Renderer", L"DXVK");
    fixture.Put(L"Renderer", L"Mode", L"OpenGL");
    auto app = Hitman2SettingsAdapter::Create(fixture.folder);
    Check(app.model.Get(L"renderer").value == L"DXVK", "launcher renderer takes precedence over backend");
    std::wstring error;
    for (const auto* renderer :
         {L"Original", H2RendererSelection::OriginalWgcName, L"DXVK", L"OpenGL", L"On12"}) {
        app.model.Get(L"renderer").value = renderer;
        Check(app.save(app.model, error), "supported renderer setting saves");
        Check(fixture.Read(L"Launcher", L"Renderer") == renderer, "renderer stores its launcher identity");
        Check(fixture.Read(L"Renderer", L"Mode") ==
                  (std::wstring(renderer) == L"OpenGL" ? L"OpenGL" : L"D3D8"),
              "renderer stores the corresponding game backend");
    }
}

void CheckRuntimeAndRefresh() {
    Fixture fixture;
    fixture.Put(L"Connection", L"RuntimeJson", L"C:\\stale-runtime.json");
    auto app = Hitman2SettingsAdapter::Create(fixture.folder);
    std::wstring error;
    Check(app.model.Get(L"runtime").value == L"C:\\stale-runtime.json",
          "Meta preserves dormant runtime text in the editor");
    for (const auto& entry : {std::pair{L"Auto", false}, std::pair{L"Meta", false}, std::pair{L"VDXR", true},
                              std::pair{L"SteamVR", true}, std::pair{L"OpenXR", true}}) {
        app.model.Get(L"connection").value = entry.first;
        app.changed(app.model);
        Check(app.model.Get(L"runtime").enabled == entry.second,
              "runtime availability follows the connection profile");
    }
    app.model.Get(L"connection").value = L"Meta";
    app.model.Get(L"cheats").value = L"1";
    app.model.Get(L"missions").value = L"1";
    app.changed(app.model);
    Check(app.model.Get(L"cheats").value == L"1" && app.model.Get(L"missions").value == L"1",
          "refresh of the same game does not reset unsaved checkbox edits");
    app.model.Get(L"game").value = L"D:\\other\\hitman2.exe";
    app.changed(app.model);
    Check(app.model.Get(L"cheats").value == L"0" && app.model.Get(L"missions").value == L"0",
          "changing the game reloads native option values");
    Check(!app.model.Get(L"cheats").enabled && !app.model.Get(L"missions").enabled,
          "replacement unsupported executable keeps native options disabled");
    Check(app.save(app.model, error), "Meta saves without validating a dormant runtime JSON");
    Check(fixture.Read(L"Connection", L"RuntimeJson") == L"C:\\stale-runtime.json",
          "RC1 preserves dormant runtime JSON in the saved configuration");
    Check(app.model.Get(L"runtime").value == L"C:\\stale-runtime.json",
          "saving Meta leaves dormant editor text unchanged");
}

void CheckRejectedSaves() {
    Fixture fixture;
    auto reject = [&](const wchar_t* field, const wchar_t* value, const char* description) {
        auto app = Hitman2SettingsAdapter::Create(fixture.folder);
        app.model.Get(field).value = value;
        const auto before = fixture.Bytes();
        std::wstring error;
        Check(!app.save(app.model, error) && !error.empty(), description);
        Check(fixture.Bytes() == before, "rejected save does not change vr.ini bytes");
    };
    reject(L"connection", L"unknown", "unknown connection is rejected");
    reject(L"renderer", L"unknown", "unknown renderer is rejected");
    reject(L"game", L"", "empty game path is rejected");
    auto app = Hitman2SettingsAdapter::Create(fixture.folder);
    app.model.Get(L"connection").value = L"OpenXR";
    app.model.Get(L"runtime").value = L"relative-runtime.json";
    const auto before = fixture.Bytes();
    std::wstring error;
    Check(!app.save(app.model, error) && !error.empty(), "invalid custom OpenXR runtime is rejected");
    Check(fixture.Bytes() == before, "invalid custom runtime leaves vr.ini unchanged");
}
} // namespace

int main() {
    CheckDefaults();
    CheckLegacyConnectionNames();
    CheckPersistence();
    CheckRenderers();
    CheckRuntimeAndRefresh();
    CheckRejectedSaves();
    std::printf("H2 settings adapter: %u checks passed; defaults, persistence, renderers, runtime policy, "
                "refresh and rejected saves; no game/headset.\n",
                checks);
}
