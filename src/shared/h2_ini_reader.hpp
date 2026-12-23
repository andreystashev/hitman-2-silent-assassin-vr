#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <string>

// Win32 profile I/O stays at the application boundary. The borrowed path must
// outlive the reader. This class never writes settings or normalizes values.
namespace H2IniReader {
class Profile {
  public:
    explicit Profile(const wchar_t* path) : path_(path) {}

    std::uint32_t Integer(const wchar_t* section, const wchar_t* key, int fallback) const {
        return GetPrivateProfileIntW(section, key, fallback, path_);
    }

    std::wstring Text(const wchar_t* section, const wchar_t* key, const wchar_t* fallback) const {
        // Matches the released renderer-mode read, including its capacity.
        wchar_t value[32]{};
        GetPrivateProfileStringW(section, key, fallback, value, 32, path_);
        return value;
    }

  private:
    const wchar_t* path_;
};
} // namespace H2IniReader
