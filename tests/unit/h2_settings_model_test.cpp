// Presentation contract: runs on any C++17 host without a window, INI or game.
#include "launcher/settings/model.hpp"
#include <cstdio>
#include <cstdlib>

namespace {
unsigned checks = 0;
void Check(bool value, const char* description) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", description);
        std::exit(1);
    }
}
} // namespace
int main() {
    using namespace Hitman2SettingsAdapter;
    Values values;
    values.game = L"D:\\Games\\Hitman 2\\hitman2.exe";
    values.runtime = L"D:\\Runtime\\runtime.json";
    auto app = Describe(values, L"D:\\VR\\");
    std::wstring error;
    Check(ValidateModel(app.model, error), "default presentation has unique IDs and valid values");
    Check(app.model.pages.size() == 3 && app.model.pages[0].id == L"connection" &&
              app.model.pages[1].id == L"modifiers" && app.model.pages[2].id == L"support",
          "page order and identifiers remain compatible");
    Check(app.model.pages[0].fields.size() == 3 && app.model.pages[1].fields.size() == 3 &&
              app.model.pages[2].fields.size() == 1,
          "desktop modifiers contain game and renderer options");
    Check(app.model.Get(L"game").value == values.game && app.model.Get(L"runtime").value == values.runtime,
          "Unicode Windows paths are presentation values, not filesystem operations");
    Check(app.model.Get(L"connection").choices ==
              std::vector<std::wstring>{L"Auto", L"Meta", L"VDXR", L"SteamVR", L"OpenXR"},
          "connection choices and order remain unchanged");
    Check(app.model.Get(L"renderer").choices ==
              std::vector<std::wstring>{L"Original", H2RendererSelection::OriginalWgcName, L"DXVK", L"OpenGL",
                                        L"On12"},
          "renderer choices and order remain unchanged");
    Check(app.model.Get(L"logs").kind == Kind::Note && app.model.Get(L"logs").value == L"D:\\VR\\",
          "support field displays the package folder");
    Check(!app.changed && !app.save && !app.inspect && !app.launch && !app.discover && app.actions.empty(),
          "describing a model does not install any IO or process services");
    values.connection = L"SteamVR";
    values.renderer = L"OpenGL";
    app = Describe(values, L"");
    Check(app.model.Get(L"cheats").value == L"0" && app.model.Get(L"missions").value == L"0",
          "native game options await the store's supported-game refresh");
    values.renderer = L"unknown";
    Check(!ValidateModel(Describe(values, L"").model, error),
          "unknown renderer remains invalid for validation");
    std::printf("H2 settings model: %u checks passed (no window, files or game).\n", checks);
}
