#pragma once
#include "shared/h2_game_options.hpp"
#include "shared/profile.hpp"
#include <iterator>

// Reversible session journal. The caller supplies an independent process
// check, run both before preparation and immediately before each INI write.
namespace H2GLConfig {
using namespace Hitman2GameOptions::Detail;
using Stopped = bool (*)();
inline std::wstring Journal(const std::wstring& ini) {
    return Parent(ini) + L"\\.hitman2-vr-gl-session";
}
inline bool SaveNew(const std::wstring& path, const std::string& bytes, std::wstring& error) {
    const auto file =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return Fail(error, L"An unfinished OpenGL session already exists or backup cannot be created.");
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                    written == bytes.size() && FlushFileBuffers(file);
    CloseHandle(file);
    return ok || Fail(error, L"Could not write the exact INI backup; it remains for recovery.");
}
inline bool Stage(const std::wstring& ini, std::wstring& error, Stopped stopped) {
    error.clear();
    if (!stopped || !stopped())
        return Fail(error, L"Hitman 2 is running or cannot be inspected; INI was not changed.");
    if (!Regular(ini))
        return Fail(error, L"INI path is a link or directory.");
    Text original;
    if (!Read(ini, original, error))
        return false;
    const auto lines = Find(original.value, L"DrawDll");
    if (lines.size() != 1)
        return Fail(error, L"Expected exactly one DrawDll line; the INI was not changed.");
    const auto folder = Journal(ini);
    const auto attr = GetFileAttributesW(folder.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        if (!CreateDirectoryW(folder.c_str(), nullptr))
            return Fail(error, L"Could not create session journal.");
    } else if (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
        return Fail(error, L"Session journal is not a regular directory.");
    const auto active = Join(folder, L"active.ini"), digestPath = Join(folder, L"active.sha256");
    if (GetFileAttributesW(digestPath.c_str()) != INVALID_FILE_ATTRIBUTES)
        return Fail(error, L"An unfinished OpenGL checksum journal exists; recovery is required.");
    if (!SaveNew(active, original.bytes, error))
        return false;
    Text backupCheck;
    char digest[65]{};
    if (!Read(active, backupCheck, error) || backupCheck.bytes != original.bytes ||
        !HashFile(active.c_str(), digest) || !SaveNew(digestPath, digest, error))
        return Fail(error, L"Could not verify the exact INI backup; journal retained.");
    Text before;
    if (!Read(ini, before, error) || before.bytes != original.bytes)
        return Fail(error, L"INI changed during backup; the session journal was retained.");
    const std::wstring gl = L"RenderOpenGL.dll";
    Patch(original, L"DrawDll", &gl);
    std::string encoded;
    if (!Encode(original, encoded, error))
        return false;
    if (!stopped())
        return Fail(error, L"Hitman 2 started during preparation; journal retained and INI unchanged.");
    if (encoded != before.bytes && !Atomic(ini, encoded, error))
        return false;
    return true;
}
inline bool Restore(const std::wstring& ini, std::wstring& error, Stopped stopped) {
    error.clear();
    if (!stopped || !stopped())
        return Fail(error, L"Hitman 2 is running or cannot be inspected; INI was not changed.");
    if (!Regular(ini))
        return Fail(error, L"INI path is a link or directory.");
    const auto folder = Journal(ini);
    const auto attr = GetFileAttributesW(folder.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT))
        return Fail(error, L"No valid OpenGL session journal exists.");
    const auto active = Join(folder, L"active.ini"), digestPath = Join(folder, L"active.sha256");
    if (!Regular(active) || !Regular(digestPath))
        return Fail(error, L"Session backup is a link or directory.");
    Text checksum;
    char actual[65]{};
    if (!Read(digestPath, checksum, error) || checksum.value.size() != 64 ||
        !HashFile(active.c_str(), actual))
        return Fail(error, L"Session backup checksum is missing or invalid; journal retained.");
    for (unsigned i = 0; i < 64; ++i)
        if (checksum.value[i] != static_cast<wchar_t>(actual[i]))
            return Fail(error, L"Session backup was modified; the current INI was not changed.");
    Text saved, current;
    if (!Read(active, saved, error) || !Read(ini, current, error))
        return false;
    const auto original = Find(saved.value, L"DrawDll"), now = Find(current.value, L"DrawDll");
    if (original.size() != 1 || now.size() != 1)
        return Fail(error, L"DrawDll is missing or duplicated; backup and current INI were retained.");
    if (!Same(now[0].content, L"RenderOpenGL.dll") && !Same(now[0].content, original[0].content))
        return Fail(error,
                    L"DrawDll changed outside this session; the current value and backup were retained.");
    const auto raw = saved.value.substr(original[0].value, original[0].valueEnd - original[0].value);
    const auto before = current.bytes;
    if (Same(now[0].content, L"RenderOpenGL.dll"))
        Patch(current, L"DrawDll", &raw);
    std::string encoded;
    if (!Encode(current, encoded, error))
        return false;
    Text check;
    if (!Read(ini, check, error) || check.bytes != before)
        return Fail(error, L"INI changed during restore; backup was retained.");
    if (!stopped())
        return Fail(error, L"Hitman 2 started during recovery; journal retained and INI unchanged.");
    if (encoded != before && !Atomic(ini, encoded, error))
        return false;
    SYSTEMTIME time{};
    GetSystemTime(&time);
    wchar_t name[120]{};
    swprintf(name, std::size(name), L"backup-%04u%02u%02u-%02u%02u%02u-%03u-%lu.ini", time.wYear, time.wMonth,
             time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds, GetCurrentProcessId());
    const auto archived = Join(folder, name);
    if (!MoveFileW(active.c_str(), archived.c_str()))
        return Fail(error, L"INI restored, but the journal could not be archived; retry recovery.");
    if (!MoveFileW(digestPath.c_str(), (archived + L".sha256").c_str()))
        return Fail(error,
                    L"INI restored and backup archived, but the checksum journal could not be archived.");
    return true;
}
} // namespace H2GLConfig
