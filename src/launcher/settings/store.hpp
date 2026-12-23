#pragma once
// H2-specific settings policies. No controls, HWNDs or window worker ownership.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "model.hpp"
#include <cstdlib>
#include "shared/profile.hpp"
#include "shared/h2_connection.hpp"
#include "context.hpp"
#include "shared/h2_renderer_selection.hpp"
#include "shared/h2_profile_settings.hpp"
#include "launcher/h2_launch_game_options.hpp"

namespace Hitman2SettingsAdapter {
using namespace VrModLauncher;
inline std::wstring Read(const Context &context, const wchar_t *section, const wchar_t *key,
                         const wchar_t *fallback) {
    return H2ProfileSettings::ReadValue(context.ini, section, key, fallback);
}
// This is the only platform-dependent translation from package INI to UI values.
inline Values ReadValues(const Context &context) {
    Values values;
    values.connection = Read(context, L"Connection", L"Mode", L"Meta");
    const auto connection = Hitman2Connection::Parse(values.connection);
    if (connection != Hitman2Connection::Mode::Invalid)
        values.connection = Hitman2Connection::Name(connection);
    values.runtime = Read(context, L"Connection", L"RuntimeJson", L"");
    values.game = Read(context, L"Launcher", L"GameExe", L"");
    values.renderer = Read(context, L"Launcher", L"Renderer", L"");
    if (values.renderer.empty())
        values.renderer = Read(context, L"Renderer", L"Mode", L"D3D8");
    const auto mode = H2RendererSelection::Parse(values.renderer.c_str());
    if (mode != H2RendererSelection::Mode::Invalid)
        values.renderer = H2RendererSelection::Name(mode);
    return values;
}
inline bool Bool(const Model &model, const wchar_t *id) {
    return model.Get(id).value == L"1";
}
inline void Refresh(Context &context, Model &model) {
    model.Get(L"runtime").enabled =
        Hitman2Connection::IsOpenXR(Hitman2Connection::Parse(model.Get(L"connection").value));
    auto &game = model.Get(L"game").value;
    const auto a = GetFileAttributesW(game.c_str());
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY))
        game = Hitman2Connection::Detail::Join(game, L"hitman2.exe");
    if (context.gameRefreshed && context.lastGame == game)
        return;
    context.gameRefreshed = true;
    context.lastGame = game;
    context.options = {};
    std::wstring error;
    char hash[65]{};
    const bool loaded = HashFile(game.c_str(), hash) && IsSupportedExeHash(hash) &&
                        Hitman2GameOptions::Read(game, context.options, error);
    auto desired = context.options;
    if (loaded)
        H2LaunchGameOptions::ReadStored(context.ini, desired, error);
    for (const auto *id : {L"cheats", L"missions"})
        model.Get(id).enabled = loaded;
    model.Get(L"cheats").value = loaded && desired.cheats ? L"1" : L"0";
    model.Get(L"missions").value = loaded && desired.missionSelect ? L"1" : L"0";
}
inline bool Validate(Model &model, std::wstring &error) {
    const auto mode = Hitman2Connection::Parse(model.Get(L"connection").value);
    if (mode == Hitman2Connection::Mode::Invalid) {
        error = L"Choose a headset connection.";
        return false;
    }
    if (H2RendererSelection::Parse(model.Get(L"renderer").value.c_str()) ==
        H2RendererSelection::Mode::Invalid) {
        error = L"Choose a game renderer.";
        return false;
    }
    if (model.Get(L"game").value.empty()) {
        error = L"Select hitman2.exe.";
        return false;
    }
    if (Hitman2Connection::IsOpenXR(mode) && !model.Get(L"runtime").value.empty() &&
        !Hitman2Connection::ValidateRuntime(model.Get(L"runtime").value, error))
        return false;
    return true;
}
inline bool Save(Context &context, Model &model, std::wstring &error) {
    Refresh(context, model);
    if (!Validate(model, error))
        return false;
    const auto renderer = H2RendererSelection::Parse(model.Get(L"renderer").value.c_str());
    H2ProfileSettings::Transaction saved;
    if (!saved.Prepare(context.ini,
                       {{L"Launcher", L"GameExe", model.Get(L"game").value},
                        {L"Connection", L"Mode", model.Get(L"connection").value},
                        {L"Connection", L"RuntimeJson", model.Get(L"runtime").value},
                        {L"VR", L"AutoStart", L"1"},
                        {L"Game", L"Cheats", model.Get(L"cheats").value},
                        {L"Game", L"MissionSelect", model.Get(L"missions").value},
                        {L"Launcher", L"Renderer", H2RendererSelection::Name(renderer)},
                        {L"Renderer", L"Mode", H2RendererSelection::Backend(renderer)}},
                       error))
        return false;
    // Save only the mod profile. LaunchVR applies stored game modifiers after
    // connection/package preflight, preserving the RC1 no-mutation failure path.
    if (!saved.Commit(error))
        return false;
    context.lastGame.clear();
    Refresh(context, model);
    return true;
}
} // namespace Hitman2SettingsAdapter
