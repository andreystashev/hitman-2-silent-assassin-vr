#include "launcher/h2_launch_connection.hpp"
#include <cstdio>
#include <cstdlib>

namespace {
unsigned checks = 0;
std::vector<std::wstring> files;
void Check(bool okay, const char* reason) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", reason);
        std::exit(1);
    }
}
void Write(const std::wstring& path, const std::string& bytes) {
    const auto file =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "create private file");
    DWORD written = 0;
    Check(WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
              written == bytes.size(),
          "write private file");
    CloseHandle(file);
    if (std::find(files.begin(), files.end(), path) == files.end())
        files.push_back(path);
}
void PE(const std::wstring& path, bool x64, bool dll) {
    IMAGE_DOS_HEADER dos{};
    dos.e_magic = IMAGE_DOS_SIGNATURE;
    dos.e_lfanew = 128;
    IMAGE_NT_HEADERS64 nt{};
    nt.Signature = IMAGE_NT_SIGNATURE;
    nt.FileHeader.Machine = x64 ? IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386;
    nt.OptionalHeader.Magic = x64 ? IMAGE_NT_OPTIONAL_HDR64_MAGIC : IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    nt.FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | (dll ? IMAGE_FILE_DLL : 0);
    std::string bytes(128 + sizeof nt, 0);
    std::memcpy(bytes.data(), &dos, sizeof dos);
    std::memcpy(bytes.data() + 128, &nt, sizeof nt);
    Write(path, bytes);
}
std::string UTF8(const std::wstring& text) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                      nullptr, nullptr);
    std::string bytes(static_cast<std::size_t>(n), 0);
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), bytes.data(), n, nullptr,
                        nullptr);
    return bytes;
}
} // namespace
int main() {
    namespace C = Hitman2Connection;
    namespace L = H2LaunchConnection;
    wchar_t temporary[32768]{};
    Check(GetTempPathW(32768, temporary) != 0, "temporary fixture parent");
    const auto folder = std::wstring(temporary) + L"H2-launch-profile-\x0418\x0433\x0440\x044b-" +
                        std::to_wstring(GetCurrentProcessId());
    Check(CreateDirectoryW(folder.c_str(), nullptr) != FALSE, "private Unicode package");
    const auto ini = folder + L"\\vr.ini", manifest = folder + L"\\runtime.json",
               runtime = folder + L"\\runtime.dll";
    const auto meta = folder + L"\\Hitman2VRHost.exe", xr = folder + L"\\Hitman2OpenXRHost.exe",
               loader = folder + L"\\openxr_loader.dll";
    PE(meta, true, false);
    PE(xr, true, false);
    PE(loader, true, true);
    PE(runtime, true, true);
    Write(manifest, "{\"runtime\":{\"library_path\":\"runtime.dll\"}}");
    const auto Profile = [&](const wchar_t* mode, bool utf16 = false) {
        const auto text =
            std::wstring(L"[Connection]\r\nMode=") + mode + L"\r\nRuntimeJson=" + manifest + L"\r\n";
        auto bytes = UTF8(text);
        if (utf16) {
            bytes = "\xff\xfe";
            bytes.append(reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t));
        } else
            bytes.insert(0, "\xef\xbb\xbf");
        Write(ini, bytes);
    };
    L::Plan plan;
    std::wstring error;
    for (const auto mode : {C::Mode::SteamVR, C::Mode::VDXR, C::Mode::OpenXR}) {
        Profile(C::Name(mode));
        Check(L::Prepare(ini, folder, true, plan, error) && plan.connection.mode == mode && plan.host == xr &&
                  plan.connection.runtimeJson == manifest,
              "UTF8 BOM explicit OpenXR family stays selected even when Meta is installed");
    }
    Profile(L"SteamVR", true);
    Check(L::Prepare(ini, folder, true, plan, error) && plan.connection.mode == C::Mode::SteamVR,
          "UTF16 SteamVR stays selected");
    Profile(L"Meta");
    Check(L::Prepare(ini, folder, true, plan, error) && plan.connection.mode == C::Mode::Meta &&
              plan.host == meta,
          "explicit Meta uses native host");
    Check(!L::Prepare(ini, folder, false, plan, error) && !error.empty(),
          "missing Meta runtime fails before starting a flat game");
    Profile(L"Auto");
    Check(L::Prepare(ini, folder, true, plan, error) && plan.connection.mode == C::Mode::Meta,
          "automatic installed Meta route");
    Check(L::Prepare(ini, folder, false, plan, error) && plan.connection.mode == C::Mode::OpenXR &&
              plan.host == xr,
          "automatic custom OpenXR route without Meta");
    Profile(L"SteamVR");
    PE(xr, false, false);
    Check(!L::Prepare(ini, folder, true, plan, error), "x86 VR host rejected before game launch");
    PE(xr, true, true);
    Check(!L::Prepare(ini, folder, true, plan, error), "DLL cannot masquerade as the selected host EXE");
    Write(xr, "broken package");
    Check(!L::Prepare(ini, folder, true, plan, error), "truncated host rejected before game launch");
    PE(xr, true, false);
    PE(loader, false, true);
    Check(!L::Prepare(ini, folder, true, plan, error), "x86 OpenXR loader rejected");
    PE(loader, true, false);
    Check(!L::Prepare(ini, folder, true, plan, error), "EXE cannot masquerade as OpenXR loader DLL");
    PE(loader, true, true);
    Check(DeleteFileW(xr.c_str()) != FALSE, "remove private host for missing-file test");
    Check(!L::Prepare(ini, folder, true, plan, error), "missing host rejected");
    PE(xr, true, false);
    Profile(L"Unknown");
    Check(!L::Prepare(ini, folder, true, plan, error), "unknown connection never silently routes to Meta");
    for (auto at = files.rbegin(); at != files.rend(); ++at)
        Check(DeleteFileW(at->c_str()) != FALSE, "remove private file");
    Check(RemoveDirectoryW(folder.c_str()) != FALSE, "remove empty private fixture");
    std::printf("Hitman2 launch connection preflight: %u checks PASS; all five routes, UTF8/UTF16, "
                "host/loader architecture and missing packages; no game/runtime launched.\n",
                checks);
}
