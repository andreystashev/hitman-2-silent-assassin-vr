#pragma once
#include <windows.h>
#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>
#include "shared/profile.hpp"
#include "shared/h2_profile_settings.hpp"

namespace H2GameDiscovery {
struct Sources {
    std::vector<std::wstring> steamRoots, fallbackExecutables;
};
namespace Detail {
inline std::wstring Join(std::wstring root, const std::wstring& tail) {
    while (!root.empty() && (root.back() == L'\\' || root.back() == L'/'))
        root.pop_back();
    return root + L"\\" + tail;
}
inline std::wstring Key(std::wstring path) {
    for (auto& c : path)
        c = c == L'/' ? L'\\' : static_cast<wchar_t>(std::towlower(c));
    while (!path.empty() && path.back() == L'\\')
        path.pop_back();
    return path;
}
inline void Add(std::vector<std::wstring>& paths, const std::wstring& path) {
    if (path.empty())
        return;
    const auto key = Key(path);
    for (const auto& old : paths)
        if (Key(old) == key)
            return;
    paths.push_back(path);
}
inline std::wstring Registry(HKEY root, const wchar_t* name, const wchar_t* value, REGSAM view = 0) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, name, 0, KEY_QUERY_VALUE | view, &key) != ERROR_SUCCESS)
        return {};
    DWORD type = 0, size = 0;
    std::wstring result;
    if (RegQueryValueExW(key, value, nullptr, &type, nullptr, &size) == ERROR_SUCCESS && type == REG_SZ &&
        size >= sizeof(wchar_t) && size <= 65536) {
        result.resize(size / sizeof(wchar_t) + 1);
        if (RegQueryValueExW(key, value, nullptr, &type, reinterpret_cast<BYTE*>(result.data()), &size) !=
                ERROR_SUCCESS ||
            type != REG_SZ)
            result.clear();
        else
            result.resize(wcsnlen(result.c_str(), result.size()));
    }
    RegCloseKey(key);
    return result;
}
inline std::wstring Environment(const wchar_t* name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size)
        return {};
    std::wstring result(size, 0);
    const DWORD n = GetEnvironmentVariableW(name, result.data(), size);
    if (!n || n >= size)
        return {};
    result.resize(n);
    return result;
}
inline bool Read(const std::wstring& path, std::string& bytes) {
    HANDLE file =
        CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= 1024 * 1024;
    DWORD read = 0;
    if (ok) {
        bytes.resize(static_cast<std::size_t>(size.QuadPart));
        ok = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) &&
             read == bytes.size();
    }
    CloseHandle(file);
    return ok;
}
inline std::wstring Utf8(const std::string& value) {
    if (value.empty())
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
    if (!size)
        return {};
    std::wstring result(static_cast<std::size_t>(size), 0);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
                        result.data(), size);
    return result;
}
struct Entry {
    std::string key, value;
    std::vector<Entry> children;
    bool object = false;
};
// Valve KeyValues: read nesting instead of matching a path belonging to another
// app or a commented-out entry. Reject truncated/ambiguous manifests.
class Vdf {
    const std::string& bytes;
    std::size_t cursor = 0, tokens = 0;
    bool valid = true;
    void Space() {
        for (;;) {
            while (cursor < bytes.size() && static_cast<unsigned char>(bytes[cursor]) <= 32)
                ++cursor;
            if (cursor + 1 < bytes.size() && bytes[cursor] == '/' && bytes[cursor + 1] == '/') {
                while (cursor < bytes.size() && bytes[cursor] != '\n')
                    ++cursor;
            } else
                break;
        }
    }
    std::string Token() {
        Space();
        if (cursor >= bytes.size() || ++tokens > 100000) {
            valid = false;
            return {};
        }
        std::string result;
        const char first = bytes[cursor++];
        if (first == '{' || first == '}')
            return std::string(1, first);
        if (first == '"') {
            while (cursor < bytes.size()) {
                const char c = bytes[cursor++];
                if (c == '"')
                    return result;
                if (c == '\\' && cursor < bytes.size() && (bytes[cursor] == '\\' || bytes[cursor] == '"'))
                    result += bytes[cursor++];
                else
                    result += c;
            }
            valid = false;
            return {};
        }
        result += first;
        while (cursor < bytes.size() && static_cast<unsigned char>(bytes[cursor]) > 32 &&
               bytes[cursor] != '{' && bytes[cursor] != '}')
            result += bytes[cursor++];
        return result;
    }
    bool Entries(std::vector<Entry>& entries, unsigned depth, bool nested) {
        if (depth > 32)
            return false;
        for (;;) {
            Space();
            if (cursor == bytes.size())
                return !nested;
            Entry entry;
            entry.key = Token();
            if (!valid)
                return false;
            if (entry.key == "}")
                return nested;
            if (entry.key == "{")
                return false;
            entry.value = Token();
            if (!valid || entry.value == "}")
                return false;
            if (entry.value == "{") {
                entry.object = true;
                entry.value.clear();
                if (!Entries(entry.children, depth + 1, true))
                    return false;
            }
            entries.push_back(std::move(entry));
        }
    }

  public:
    explicit Vdf(const std::string& input) : bytes(input) {}
    bool Parse(std::vector<Entry>& entries) { return Entries(entries, 0, false) && valid; }
};
inline const Entry* Unique(const std::vector<Entry>& entries, const char* key) {
    const Entry* found = nullptr;
    for (const auto& entry : entries)
        if (_stricmp(entry.key.c_str(), key) == 0) {
            if (found)
                return nullptr;
            found = &entry;
        }
    return found;
}
inline bool Load(const std::wstring& path, std::vector<Entry>& entries) {
    std::string bytes;
    return Read(path, bytes) && Vdf(bytes).Parse(entries);
}
inline bool Absolute(const std::wstring& path) {
    return (path.size() > 2 &&
            ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
            path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) ||
           (path.size() > 2 && path[0] == L'\\' && path[1] == L'\\');
}
inline bool InstallFolder(const std::wstring& path) {
    return !path.empty() && path != L"." && path != L".." &&
           path.find_first_of(L"\\/:\r\n") == std::wstring::npos;
}
} // namespace Detail
inline Sources SystemSources() {
    Sources sources;
    Detail::Add(sources.steamRoots,
                Detail::Registry(HKEY_CURRENT_USER, L"SOFTWARE\\Valve\\Steam", L"SteamPath"));
    Detail::Add(sources.steamRoots, Detail::Registry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam",
                                                     L"InstallPath", KEY_WOW64_32KEY));
    const auto programs = Detail::Environment(L"ProgramFiles(x86)");
    if (!programs.empty())
        Detail::Add(sources.steamRoots, Detail::Join(programs, L"Steam"));
    // Legacy/portable copies come from the user's saved or browsed path.
    // Never infer a game installation from a developer's drive/folder name.
    return sources;
}
inline std::vector<std::wstring> SteamCandidates(const Sources& sources) {
    std::vector<std::wstring> libraries, candidates;
    for (const auto& root : sources.steamRoots)
        if (Detail::Absolute(root))
            Detail::Add(libraries, root);
    const auto initial = libraries;
    for (const auto& root : initial) {
        std::vector<Detail::Entry> entries;
        if (!Detail::Load(Detail::Join(root, L"steamapps\\libraryfolders.vdf"), entries))
            continue;
        const auto* folders = Detail::Unique(entries, "libraryfolders");
        if (!folders || !folders->object)
            continue;
        for (const auto& entry : folders->children) {
            if (entry.key.empty() || entry.key.find_first_not_of("0123456789") != std::string::npos)
                continue;
            const auto* path = entry.object ? Detail::Unique(entry.children, "path") : &entry;
            if (path && !path->object) {
                const auto value = Detail::Utf8(path->value);
                if (Detail::Absolute(value))
                    Detail::Add(libraries, value);
            }
        }
    }
    for (const auto& library : libraries) {
        std::vector<Detail::Entry> entries;
        if (!Detail::Load(Detail::Join(library, L"steamapps\\appmanifest_6850.acf"), entries))
            continue;
        const auto* state = Detail::Unique(entries, "AppState");
        if (!state || !state->object)
            continue;
        const auto* appid = Detail::Unique(state->children, "appid");
        const auto* directory = Detail::Unique(state->children, "installdir");
        if (!appid || appid->object || appid->value != "6850" || !directory || directory->object)
            continue;
        const auto folder = Detail::Utf8(directory->value);
        if (!Detail::InstallFolder(folder))
            continue;
        Detail::Add(candidates, Detail::Join(library, L"steamapps\\common\\" + folder + L"\\hitman2.exe"));
    }
    return candidates;
}
template <class Supported>
inline std::wstring Resolve(const std::wstring& explicitPath, const Sources& sources, Supported supported) {
    // A saved/manual selection is intentional, including an unavailable one.
    // Never silently switch the user's installation if validation later fails.
    if (!explicitPath.empty())
        return explicitPath;
    for (const auto& exe : SteamCandidates(sources))
        if (supported(exe))
            return exe;
    for (const auto& exe : sources.fallbackExecutables)
        if (supported(exe))
            return exe;
    return {};
}
inline bool Supported(const std::wstring& exe) {
    char digest[65]{};
    return HashFile(exe.c_str(), digest) && IsSupportedExeHash(digest);
}
inline std::wstring Resolve(const std::wstring& explicitPath) {
    return Resolve(explicitPath, SystemSources(), Supported);
}
inline std::wstring FromSettings(const std::wstring& ini) {
    return Resolve(H2ProfileSettings::ReadValue(ini, L"Launcher", L"GameExe"));
}
} // namespace H2GameDiscovery
