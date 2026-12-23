#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

// vr.ini is consumed by Win32 profile APIs AND the renderer PowerShell tools.
// UTF-8 BOM is not a Win32 profile encoding: its first section is missed and
// WritePrivateProfileString appends another section. Save one Unicode profile
// with unique section/key names, preserving unrelated settings and comments.
namespace H2ProfileSettings {
struct Setting {
    std::wstring section, key, value;
};
namespace Detail {
inline bool Fail(std::wstring& error, const wchar_t* message) {
    error = message;
    return false;
}
inline std::wstring Trim(const std::wstring& value) {
    const auto begin = value.find_first_not_of(L" \t\r\n");
    return begin == std::wstring::npos ? L""
                                       : value.substr(begin, value.find_last_not_of(L" \t\r\n") - begin + 1);
}
inline bool Same(const std::wstring& left, const std::wstring& right) {
    return !_wcsicmp(left.c_str(), right.c_str());
}
inline bool Read(const std::wstring& path, std::string& bytes, bool& exists, std::wstring& error) {
    const auto file =
        CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const auto why = GetLastError();
        exists = false;
        bytes.clear();
        return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND ||
               Fail(error, L"Could not read vr.ini.");
    }
    exists = true;
    LARGE_INTEGER size{};
    DWORD read = 0;
    bool okay = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= 1024 * 1024;
    if (okay) {
        bytes.resize(static_cast<std::size_t>(size.QuadPart));
        okay = bytes.empty() ||
               (ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) &&
                read == bytes.size());
    }
    CloseHandle(file);
    return okay || Fail(error, L"Could not read the complete vr.ini (maximum 1 MiB).");
}
inline bool Decode(const std::string& bytes, std::wstring& text, std::wstring& error) {
    text.clear();
    if (bytes.compare(0, 2, "\xff\xfe") == 0 || bytes.compare(0, 2, "\xfe\xff") == 0) {
        if (bytes.size() % 2)
            return Fail(error, L"vr.ini contains incomplete UTF-16 text.");
        const bool big = static_cast<unsigned char>(bytes[0]) == 0xfe;
        text.resize((bytes.size() - 2) / 2);
        for (std::size_t i = 0; i < text.size(); ++i) {
            const auto a = static_cast<unsigned char>(bytes[2 + i * 2]),
                       b = static_cast<unsigned char>(bytes[3 + i * 2]);
            text[i] = wchar_t(big ? (a * 256 + b) : (a + b * 256));
        }
    } else {
        const auto start = bytes.compare(0, 3, "\xef\xbb\xbf") == 0 ? 3u : 0u;
        const int size = static_cast<int>(bytes.size() - start);
        if (size) {
            UINT page = CP_UTF8;
            int count =
                MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, bytes.data() + start, size, nullptr, 0);
            if (!count && !start) {
                page = CP_ACP;
                count = MultiByteToWideChar(page, 0, bytes.data(), size, nullptr, 0);
            }
            if (!count)
                return Fail(error, L"vr.ini contains invalid text.");
            text.resize(count);
            if (MultiByteToWideChar(page, page == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, bytes.data() + start,
                                    size, text.data(), count) != count)
                return Fail(error, L"Could not decode vr.ini.");
        }
    }
    return text.find(L'\0') == std::wstring::npos || Fail(error, L"vr.ini contains an embedded NUL.");
}
struct Line {
    std::wstring text, key;
};
struct Section {
    std::wstring name;
    std::vector<Line> lines;
};
inline std::size_t Find(const std::vector<Section>& sections, const std::wstring& name) {
    for (std::size_t i = 0; i < sections.size(); ++i)
        if (Same(sections[i].name, name))
            return i;
    return sections.size();
}
inline bool Name(const std::wstring& value, bool section) {
    return !value.empty() && value.find_first_of(section ? L"[]\r\n" : L"[]=\r\n") == std::wstring::npos &&
           value.find(L'\0') == std::wstring::npos;
}
} // namespace Detail
inline bool Canonical(const std::wstring& input, const std::vector<Setting>& changes, std::wstring& output,
                      std::wstring& error) {
    using namespace Detail;
    std::vector<Line> prefix;
    std::vector<Section> sections;
    std::size_t section = 0;
    bool selected = false;
    for (std::size_t begin = 0; begin < input.size();) {
        const auto newline = input.find(L'\n', begin),
                   end = newline == std::wstring::npos ? input.size() : newline;
        auto line = input.substr(begin, end - begin);
        if (!line.empty() && line.back() == L'\r')
            line.pop_back();
        const auto trimmed = Trim(line);
        if (!trimmed.empty() && trimmed.front() == L'[') {
            const auto close = trimmed.find(L']');
            if (close == std::wstring::npos)
                return Fail(error, L"vr.ini contains an incomplete section name.");
            const auto name = Trim(trimmed.substr(1, close - 1)), rest = Trim(trimmed.substr(close + 1));
            if (!Name(name, true) || (!rest.empty() && rest.front() != L';' && rest.front() != L'#'))
                return Fail(error, L"vr.ini contains an invalid section header.");
            section = Find(sections, name);
            if (section == sections.size())
                sections.push_back({name, {}});
            selected = true;
            if (!rest.empty())
                sections[section].lines.push_back({rest, {}});
        } else {
            std::wstring key;
            const auto equals = trimmed.find(L'=');
            if (!trimmed.empty() && trimmed.front() != L';' && trimmed.front() != L'#' &&
                equals != std::wstring::npos)
                key = Trim(trimmed.substr(0, equals));
            auto& lines = selected ? sections[section].lines : prefix;
            bool duplicate = false;
            if (!key.empty())
                for (const auto& old : lines)
                    if (!old.key.empty() && Same(old.key, key)) {
                        duplicate = true;
                        break;
                    }
            if (!duplicate)
                lines.push_back({line, key});
        }
        begin = newline == std::wstring::npos ? input.size() : newline + 1;
    }
    for (const auto& change : changes) {
        if (!Name(change.section, true) || !Name(change.key, false) ||
            change.value.find_first_of(L"\r\n") != std::wstring::npos ||
            change.value.find(L'\0') != std::wstring::npos)
            return Fail(error, L"A VR setting contains an invalid section, key or value.");
        auto at = Find(sections, change.section);
        if (at == sections.size())
            sections.push_back({change.section, {}});
        auto& lines = sections[at].lines;
        auto existing = std::find_if(lines.begin(), lines.end(), [&](const auto& line) {
            return !line.key.empty() && Same(line.key, change.key);
        });
        const auto replacement = change.key + L"=" + change.value;
        if (existing == lines.end())
            lines.push_back({replacement, change.key});
        else
            existing->text = replacement;
    }
    std::wstring next;
    for (const auto& line : prefix)
        next += line.text + L"\r\n";
    for (const auto& item : sections) {
        next += L"[" + item.name + L"]\r\n";
        for (const auto& line : item.lines)
            next += line.text + L"\r\n";
    }
    output = next;
    return true;
}
inline std::wstring ReadValue(const std::wstring& path, const wchar_t* section, const wchar_t* key,
                              const wchar_t* fallback = L"") {
    std::string bytes;
    bool exists = false;
    std::wstring text, canonical, error;
    if (!Detail::Read(path, bytes, exists, error) || !exists || !Detail::Decode(bytes, text, error) ||
        !Canonical(text, {}, canonical, error))
        return fallback;
    bool selected = false;
    for (std::size_t begin = 0; begin < canonical.size();) {
        const auto newline = canonical.find(L'\n', begin),
                   end = newline == std::wstring::npos ? canonical.size() : newline;
        const auto line = Detail::Trim(canonical.substr(begin, end - begin));
        if (!line.empty() && line.front() == L'[' && line.back() == L']')
            selected = Detail::Same(line.substr(1, line.size() - 2), section);
        else if (selected && !line.empty() && line.front() != L';' && line.front() != L'#') {
            const auto equals = line.find(L'=');
            if (equals != std::wstring::npos && Detail::Same(Detail::Trim(line.substr(0, equals)), key)) {
                auto value = Detail::Trim(line.substr(equals + 1));
                if (value.size() >= 2 && ((value.front() == L'"' && value.back() == L'"') ||
                                          (value.front() == L'\'' && value.back() == L'\'')))
                    value = value.substr(1, value.size() - 2);
                return value;
            }
        }
        begin = newline == std::wstring::npos ? canonical.size() : newline + 1;
    }
    return fallback;
}
class Transaction {
    std::wstring destination, temporary;
    std::string original;
    bool existed = false;

  public:
    Transaction() = default;
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction() {
        if (!temporary.empty())
            DeleteFileW(temporary.c_str());
    }
    bool Prepare(const std::wstring& path, const std::vector<Setting>& changes, std::wstring& error) {
        if (!temporary.empty())
            return Detail::Fail(error, L"VR settings are already being prepared.");
        std::wstring text, canonical;
        if (!Detail::Read(path, original, existed, error) || !Detail::Decode(original, text, error) ||
            !Canonical(text, changes, canonical, error))
            return false;
        destination = path;
        static volatile LONG serial = 0;
        temporary = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                    std::to_wstring(InterlockedIncrement(&serial)) + L".settings.tmp";
        const auto file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            temporary.clear();
            return Detail::Fail(error, L"Could not prepare vr.ini for saving.");
        }
        std::string encoded = "\xff\xfe";
        encoded.append(reinterpret_cast<const char*>(canonical.data()), canonical.size() * sizeof(wchar_t));
        DWORD wrote = 0;
        const bool okay =
            WriteFile(file, encoded.data(), static_cast<DWORD>(encoded.size()), &wrote, nullptr) &&
            wrote == encoded.size() && FlushFileBuffers(file);
        CloseHandle(file);
        return okay || Detail::Fail(error, L"Could not write the complete VR settings.");
    }
    bool Commit(std::wstring& error) {
        if (temporary.empty())
            return Detail::Fail(error, L"VR settings have not been prepared.");
        std::string current;
        bool exists = false;
        if (!Detail::Read(destination, current, exists, error))
            return false;
        if (exists != existed || current != original)
            return Detail::Fail(error, L"vr.ini changed while saving. Reload settings and retry.");
        if (!MoveFileExW(temporary.c_str(), destination.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return Detail::Fail(error, L"Could not replace vr.ini. Retry saving.");
        temporary.clear();
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, destination.c_str());
        return true;
    }
};
} // namespace H2ProfileSettings
