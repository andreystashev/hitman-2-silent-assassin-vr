#pragma once
// Composition root for H2's adapter. Presentation, persistence and process
// lifecycle remain separate; only h2_settings.cpp knows the shared window.
#include <memory>
#include "launcher/settings/model.hpp"
#include "launcher/settings/store.hpp"
#include "launcher/settings/launch.hpp"
#include "h2_game_discovery.hpp"

namespace Hitman2SettingsAdapter {
inline App Create(const std::wstring& folder) {
    auto context = std::make_shared<Context>();
    context->folder = folder + (folder.empty() || folder.back() == L'\\' ? L"" : L"\\");
    context->ini = context->folder + L"vr.ini";

    auto discover = [] { return H2GameDiscovery::Resolve(L""); };
    auto values = ReadValues(*context);
    if (values.game.empty())
        values.game = discover();
    auto app = Describe(values, context->folder);
    app.changed = [context](Model& model) { Refresh(*context, model); };
    app.validate = Validate;
    app.save = [context](Model& model, std::wstring& error) { return Save(*context, model, error); };
    app.discover = discover;
    // Inspect and launch receive a model snapshot from the shared worker.
    // They read immutable package paths, never the mutable game-options cache.
    app.inspect = [context](const Model& model, std::wstring& report) {
        Hitman2Connection::Choice choice;
        if (!Preflight(*context, model, choice, report))
            return false;
        report = L"Game version, selected runtime and packaged host are valid. This check does not "
                 L"launch the game or confirm headset presentation.";
        return true;
    };
    app.launch = [context](const Model& model, std::wstring& error,
                           std::function<void(const std::wstring&)> progress) {
        return Launch(*context, model, error, std::move(progress));
    };
    app.actions.push_back({L"Open logs folder", [context](const Model&) {
                               ShellExecuteW(nullptr, L"open", context->folder.c_str(), nullptr, nullptr,
                                             SW_SHOWNORMAL);
                           }});
    Refresh(*context, app.model);
    return app;
}
} // namespace Hitman2SettingsAdapter
