#pragma once
// Session state belongs to the UI thread. Workers read folder/ini only;
// the game-options cache must never be captured as mutable worker state.
#include <string>
#include "shared/h2_game_options.hpp"

namespace Hitman2SettingsAdapter {
struct Context {
    std::wstring folder, ini, lastGame;
    bool gameRefreshed = false;
    Hitman2GameOptions::State options;
};
} // namespace Hitman2SettingsAdapter
