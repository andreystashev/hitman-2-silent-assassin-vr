#pragma once
#include "shared/h2_game_options.hpp"
#include <cstdio>

// Native RenderD3D reads DisableVSync by PRESENCE before creating its device.
// Scope that original engine option to this launch; never Reset a live device
// or change a global driver setting. The journal is the original INI verbatim.
namespace H2LaunchVSync {
// Original and DXVK both consume the native RenderD3D presentation parameters.
// Apply the engine's pre-device flag for either backend; a process-local DXVK
// environment override would not reach a game started by an existing Steam.
inline bool Requested(const std::wstring& renderer, const std::wstring& mode, bool disable) {
    return disable && !_wcsicmp(mode.c_str(), L"D3D8") &&
           (!_wcsicmp(renderer.c_str(), L"Original") || !_wcsicmp(renderer.c_str(), L"DXVK") ||
            !_wcsicmp(renderer.c_str(), L"On12"));
}
enum class Option { VSync, Windowed };
class Session {
    std::wstring ini, journal;
    HANDLE game = nullptr;
    bool changed = false;
    const wchar_t* const key;
    const wchar_t* const suffix;
    static bool Remove(const std::wstring& path, std::wstring& error) {
        return DeleteFileW(path.c_str()) ||
               Hitman2GameOptions::Detail::Fail(error,
                                                L"Could not remove the VR display-option recovery file.");
    }
    bool RestoreSaved(std::wstring& error) {
        namespace D = Hitman2GameOptions::Detail;
        if (!D::File(journal))
            return true;
        if (!D::Regular(ini) || !D::Regular(journal))
            return D::Fail(error, L"A VR display-option recovery path is a link or directory.");
        D::Text original, current;
        if (!D::Read(journal, original, error) || !D::Read(ini, current, error))
            return false;
        if (!D::Find(original.value, key).empty())
            return D::Fail(error, L"Invalid VR display-option recovery file.");
        auto applied = original;
        const std::wstring one = L"1";
        D::Patch(applied, key, &one);
        std::string appliedBytes;
        if (!D::Encode(applied, appliedBytes, error))
            return false;
        const auto before = current.bytes;
        std::string restored;
        if (current.bytes == appliedBytes)
            restored = original.bytes; // Includes original encoding and EOF exactly.
        else {
            const auto expected = D::Find(applied.value, key), actual = D::Find(current.value, key);
            // Preserve any external changes to the window or VSync setting.
            if (actual.size() != 1 || expected.size() != 1 || actual[0].content != L"1" ||
                current.value.substr(actual[0].begin, actual[0].end - actual[0].begin) !=
                    applied.value.substr(expected[0].begin, expected[0].end - expected[0].begin)) {
                changed = false;
                return Remove(journal, error);
            }
            D::Patch(current, key, nullptr);
            if (!D::Encode(current, restored, error))
                return false;
        }
        D::Text check;
        if (!D::Read(ini, check, error) || check.bytes != before)
            return D::Fail(
                error, L"hitman2.ini changed during VR display-option recovery. Retry after the game exits.");
        if (restored != before && !D::Atomic(ini, restored, error))
            return false;
        changed = false;
        return Remove(journal, error);
    }

  public:
    explicit Session(Option option = Option::VSync)
        : key(option == Option::Windowed ? L"Window" : L"DisableVSync"),
          suffix(option == Option::Windowed ? L".hitman2-vr-window" : L".hitman2-vr-vsync") {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    bool Begin(const std::wstring& executable, bool requested, std::wstring& error) {
        namespace D = Hitman2GameOptions::Detail;
        if (changed || game)
            return D::Fail(error, L"A VR display-option session is already active.");
        ini = D::Join(D::Parent(executable), L"hitman2.ini");
        journal = ini + suffix;
        if (!D::Regular(ini) || !D::Regular(journal))
            return D::Fail(error, L"A VR display-option configuration path is a link or directory.");
        if (!RestoreSaved(error))
            return false;
        if (!requested)
            return true;
        D::Text original;
        if (!D::Read(ini, original, error))
            return false;
        // An existing key is intentional, including empty, quoted zero, or
        // multiple native presence entries. Preserve it and create no journal.
        if (!D::Find(original.value, key).empty())
            return true;
        auto applied = original;
        const std::wstring one = L"1";
        D::Patch(applied, key, &one);
        std::string bytes;
        if (!D::Encode(applied, bytes, error))
            return false;
        const auto file = CreateFileW(journal.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return D::Fail(
                error, L"Could not create VR display-option recovery file. Check game-folder permissions.");
        DWORD written = 0;
        const bool saved =
            WriteFile(file, original.bytes.data(), DWORD(original.bytes.size()), &written, nullptr) &&
            written == original.bytes.size() && FlushFileBuffers(file);
        CloseHandle(file);
        if (!saved) {
            DeleteFileW(journal.c_str());
            return D::Fail(error, L"Could not save the original display configuration.");
        }
        D::Text check;
        if (!D::Read(ini, check, error) || check.bytes != original.bytes) {
            DeleteFileW(journal.c_str());
            return D::Fail(error, L"hitman2.ini changed during VR display-option preparation. Retry.");
        }
        if (!D::Atomic(ini, bytes, error)) {
            DeleteFileW(journal.c_str());
            return false;
        }
        changed = true;
        return true;
    }
    void Track(HANDLE process) {
        if (changed && !game)
            DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &game, SYNCHRONIZE, FALSE, 0);
    }
    bool Finish(std::wstring& error) {
        if (game) {
            WaitForSingleObject(game, INFINITE);
            CloseHandle(game);
            game = nullptr;
        }
        return journal.empty() || RestoreSaved(error);
    }
    bool Changed() const { return changed; }
    ~Session() {
        std::wstring error;
        if (!Finish(error))
            std::fwprintf(stderr, L"VR display option %ls: %ls\n", key, error.c_str());
    }
};
} // namespace H2LaunchVSync
