#pragma once
#include "shared/h2_connection.hpp"
#include "shared/h2_profile_settings.hpp"

// All launch entry points use the same package/profile checks. This reads
// metadata only: it never starts Steam, loads a runtime or changes registration.
namespace H2LaunchConnection {
struct Plan {
    Hitman2Connection::Choice connection;
    std::wstring host;
};
inline bool X64Image(const std::wstring& path, bool dll) {
    using namespace Hitman2Connection;
    Detail::Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return false;
    IMAGE_DOS_HEADER dos{};
    DWORD read = 0;
    if (!ReadFile(file.value, &dos, sizeof dos, &read, nullptr) || read != sizeof dos ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 64 || dos.e_lfanew > 4 * 1024 * 1024)
        return false;
    LARGE_INTEGER offset{};
    offset.QuadPart = dos.e_lfanew;
    IMAGE_NT_HEADERS64 nt{};
    if (!SetFilePointerEx(file.value, offset, nullptr, FILE_BEGIN) ||
        !ReadFile(file.value, &nt, sizeof nt, &read, nullptr) || read != sizeof nt)
        return false;
    return nt.Signature == IMAGE_NT_SIGNATURE && nt.FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
           nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
           bool(nt.FileHeader.Characteristics & IMAGE_FILE_DLL) == dll;
}
inline bool Prepare(const std::wstring& settings, const std::wstring& folder, bool metaInstalled, Plan& plan,
                    std::wstring& error) {
    using namespace Hitman2Connection;
    plan = {};
    const auto mode = Parse(H2ProfileSettings::ReadValue(settings, L"Connection", L"Mode", L"Meta"));
    const auto custom = H2ProfileSettings::ReadValue(settings, L"Connection", L"RuntimeJson");
    if (!Resolve(mode, custom, metaInstalled, plan.connection, error))
        return false;
    if (plan.connection.mode == Mode::Meta && !metaInstalled)
        return Detail::Fail(error, L"The installed x64 Meta PC runtime was not found. Install Quest Link, or "
                                   L"choose SteamVR / Virtual Desktop in the connection settings.");
    plan.host = Detail::Join(folder, IsOpenXR(plan.connection.mode) ? L"Hitman2OpenXRHost.exe"
                                                                    : L"Hitman2VRHost.exe");
    if (!X64Image(plan.host, false))
        return Detail::Fail(
            error,
            L"The selected x64 VR host is missing or invalid. Reinstall the complete Hitman 2 VR package.");
    if (IsOpenXR(plan.connection.mode) && !X64Image(Detail::Join(folder, L"openxr_loader.dll"), true))
        return Detail::Fail(
            error,
            L"The x64 OpenXR loader is missing or invalid. Reinstall the complete Hitman 2 VR package.");
    return true;
}
} // namespace H2LaunchConnection
