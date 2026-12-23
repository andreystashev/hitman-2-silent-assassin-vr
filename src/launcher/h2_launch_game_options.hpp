#pragma once
#include "shared/h2_game_options.hpp"
#include "shared/h2_profile_settings.hpp"
#include <cstdio>

// Game-side preferences belong to the mod profile. Missing keys in older
// profiles keep the selected installation's existing choices. The packaged
// profile explicitly selects the cheats and mission-selector settings.
namespace H2LaunchGameOptions {
inline bool ReadStored(const std::wstring& settings, Hitman2GameOptions::State& desired,
                       std::wstring& error) {
    error.clear();
    auto next = desired;
    const auto flag = [&](const wchar_t* key, bool& target) {
        const auto value = H2ProfileSettings::ReadValue(settings, L"Game", key, L"\n");
        if (value == L"\n")
            return true;
        if (value == L"0" || value == L"1") {
            target = value == L"1";
            return true;
        }
        error = std::wstring(L"[Game] ") + key + L" in vr.ini must be 0 or 1. Save the game modifiers again.";
        return false;
    };
    if (!flag(L"Cheats", next.cheats) || !flag(L"MissionSelect", next.missionSelect))
        return false;
    next.consoleSpecified = H2ProfileSettings::ReadValue(settings, L"Game", L"Cheats", L"\n") != L"\n";
    desired = next;
    return true;
}
inline bool ApplyStored(const std::wstring& settings, const std::wstring& gameExe, std::wstring& error) {
    Hitman2GameOptions::State desired;
    return Hitman2GameOptions::Read(gameExe, desired, error) && ReadStored(settings, desired, error) &&
           Hitman2GameOptions::Apply(gameExe, desired, error);
}

// Keep the user's desktop INI separate from the launcher profile. Each journal
// is an ordinary INI in its original encoding. Recover an interrupted launch
// before taking the next snapshot.
namespace D = Hitman2GameOptions::Detail;
class Session {
    std::wstring ini, saved, applied;
    HANDLE game = nullptr;
    bool active = false;
    bool Restore(std::wstring& error) {
        if (!D::File(saved))
            return true;
        D::Text original, vr, current;
        if (!D::Read(saved, original, error) || !D::Read(ini, current, error))
            return false;
        if (current.bytes != original.bytes && D::File(applied)) {
            if (!D::Read(applied, vr, error))
                return false;
            std::string result = original.bytes;
            if (current.bytes != vr.bytes) {
                // Keep unrelated game options saved during play, and any keys
                // the user explicitly changed away from the staged values.
                for (auto key :
                     {L"Resolution", L"Window", L"EnableCheats", L"EnableConsole", L"DefaultScene"}) {
                    const auto old = D::Find(original.value, key), set = D::Find(vr.value, key),
                               live = D::Find(current.value, key);
                    if (live.size() != set.size() || live.size() > 1 ||
                        (!live.empty() && live.front().content != set.front().content))
                        continue;
                    if (old.size() == set.size() &&
                        (old.empty() || old.front().content == set.front().content))
                        continue;
                    std::wstring prior;
                    for (const auto& line : old)
                        prior += original.value.substr(line.begin, line.end - line.begin);
                    if (!live.empty())
                        current.value.replace(live[0].begin, live[0].end - live[0].begin, prior);
                    else if (!prior.empty()) {
                        if (!current.value.empty() && current.value.back() != L'\n')
                            current.value += L"\r\n";
                        current.value += prior;
                    }
                }
                if (!D::Encode(current, result, error))
                    return false;
            }
            D::Text check;
            if (!D::Read(ini, check, error) || check.bytes != current.bytes)
                return D::Fail(error, L"hitman2.ini changed during VR recovery.");
            if (result != current.bytes && !D::Atomic(ini, result, error))
                return false;
        }
        if (!DeleteFileW(saved.c_str()))
            return D::Fail(error, L"Could not remove the VR profile recovery file.");
        if (D::File(applied))
            DeleteFileW(applied.c_str());
        return true;
    }

  public:
    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    bool Begin(const std::wstring& settings, const std::wstring& exe, std::wstring& error) {
        if (active || game)
            return D::Fail(error, L"VR game profile already in use.");
        ini = D::Join(D::Parent(exe), L"hitman2.ini");
        saved = ini + L".hitman2-vr-desktop";
        applied = ini + L".hitman2-vr-active";
        if (!D::Regular(ini) || !D::Regular(saved) || !D::Regular(applied))
            return D::Fail(error, L"A game profile file is a link or directory.");
        if (!Restore(error))
            return false;
        Hitman2GameOptions::State desired;
        D::Text staged;
        if (!Hitman2GameOptions::Read(exe, desired, error) || !ReadStored(settings, desired, error) ||
            !Hitman2GameOptions::Apply(exe, desired, error, &staged))
            return false;
        const auto resolution = H2ProfileSettings::ReadValue(settings, L"Game", L"VRResolution", L"");
        if (!resolution.empty()) {
            const auto split = resolution.find(L'x');
            if (split < 3 || split > 5 || resolution.size() - split - 1 < 3 ||
                resolution.size() - split - 1 > 5 || resolution.find_first_not_of(L"0123456789") != split ||
                resolution.find_first_not_of(L"0123456789", split + 1) != std::wstring::npos)
                return D::Fail(error, L"VRResolution must use WIDTHxHEIGHT, for example 3840x2160.");
            const std::wstring one = L"1";
            D::Patch(staged, L"Resolution", &resolution);
            D::Patch(staged, L"Window", &one);
        }
        std::string bytes;
        if (!D::Encode(staged, bytes, error))
            return false;
        if (bytes == staged.bytes)
            return true;
        if (!D::Atomic(applied, bytes, error) || !CopyFileW(ini.c_str(), saved.c_str(), TRUE))
            return D::Fail(error, L"Could not save the desktop profile before launch.");
        D::Text check;
        if (!D::Read(saved, check, error) || check.bytes != staged.bytes || !D::Read(ini, check, error) ||
            check.bytes != staged.bytes) {
            DeleteFileW(saved.c_str());
            DeleteFileW(applied.c_str());
            return D::Fail(error, L"hitman2.ini changed during VR startup.");
        }
        active = true;
        return D::Atomic(ini, bytes, error);
    }
    void Track(HANDLE process) {
        if (active && !game)
            DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &game, SYNCHRONIZE, FALSE, 0);
    }
    bool Finish(std::wstring& error) {
        if (game) {
            WaitForSingleObject(game, INFINITE);
            CloseHandle(game);
            game = nullptr;
        }
        if (active && !Restore(error))
            return false;
        active = false;
        return true;
    }
    ~Session() {
        std::wstring error;
        if (!Finish(error))
            std::fwprintf(stderr, L"VR profile: %ls\n", error.c_str());
    }
};
} // namespace H2LaunchGameOptions
