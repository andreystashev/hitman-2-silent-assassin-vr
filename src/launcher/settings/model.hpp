#pragma once
// Pure presentation data: no Windows, filesystem, discovery or process calls.
#include <utility>
#include "shared/h2_version.hpp"
#include "shared/h2_renderer_selection.hpp"
#include "launcher/settings/ui/model.hpp"

namespace Hitman2SettingsAdapter {
using namespace VrModLauncher;
// Keep raw INI strings: the shared model deliberately rejects malformed
// booleans/choices instead of silently rewriting the user's configuration.
struct Values {
    std::wstring connection = L"Meta", runtime, game;
    std::wstring renderer = L"Original";
};
inline Field Value(const wchar_t *id, const wchar_t *label, Kind kind, std::wstring value,
                   const wchar_t *help = L"") {
    Field field;
    field.id = id;
    field.label = label;
    field.kind = kind;
    field.value = std::move(value);
    field.help = help;
    return field;
}
inline App Describe(const Values &values, const std::wstring &folder) {
    App app;
    app.id = L"Hitman2VRSettings";
    app.title = L"Hitman 2: Silent Assassin VR " HITMAN2_VR_DISPLAY_VERSION_W L" - Settings & launch";
    app.heading = L"HITMAN 2: SILENT ASSASSIN";
    app.description =
        L"Changes apply the next time you start the mod. Current package values are shown.";
    Page connection;
    connection.id = L"connection";
    connection.label = L"Connection & game";
    auto profile = Value(L"connection", L"Headset connection", Kind::Choice, values.connection);
    profile.choices = {L"Auto", L"Meta", L"VDXR", L"SteamVR", L"OpenXR"};
    connection.fields.push_back(profile);
    connection.fields.push_back(
        Value(L"runtime", L"OpenXR runtime JSON (optional)", Kind::File, values.runtime));
    connection.fields.push_back(Value(L"game", L"Game executable or folder", Kind::File, values.game));
    Page modifiers;
    modifiers.id = L"modifiers";
    modifiers.label = L"Modifiers";
    modifiers.fields.push_back(
        Value(L"cheats", L"Enable cheats and console", Kind::Boolean, L"0",
              L"Uses the game's native cheat commands; requires the supported executable."));
    modifiers.fields.push_back(
        Value(L"missions", L"Start with the mission selector", Kind::Boolean, L"0",
              L"Opens the original level selection scene. The previous scene is preserved."));
    auto renderer = Value(L"renderer", L"Game renderer", Kind::Choice, values.renderer,
                          L"Windows Graphics Capture uses system DirectX 8 in windowed mode and falls "
                          L"back to CPU capture. "
                          L"DXVK, OpenGL and On12 are also available.");
    renderer.choices = {L"Original", H2RendererSelection::OriginalWgcName, L"DXVK", L"OpenGL", L"On12"};
    modifiers.fields.push_back(renderer);
    Page support;
    support.id = L"support";
    support.label = L"Support";
    support.fields.push_back(Value(L"logs", L"Startup and VR logs", Kind::Note, folder,
                                   L"Logs are stored locally in the mod folder. Choose which files to "
                                   L"share when asking for help."));
    app.model.pages = {connection, modifiers, support};
    return app;
}
} // namespace Hitman2SettingsAdapter
