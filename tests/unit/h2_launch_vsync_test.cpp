#include "launcher/h2_launch_vsync.hpp"
#include <cstdio>
#include <cstdlib>
namespace {
unsigned checks = 0;
void Check(bool condition, const char* label) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
void Write(const std::wstring& path, const std::string& bytes) {
    const auto file =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        std::exit(2);
    DWORD n = 0;
    const bool okay =
        WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) && n == bytes.size();
    CloseHandle(file);
    if (!okay)
        std::exit(2);
}
Hitman2GameOptions::Detail::Text Read(const std::wstring& path) {
    Hitman2GameOptions::Detail::Text text;
    std::wstring error;
    if (!Hitman2GameOptions::Detail::Read(path, text, error))
        std::exit(2);
    return text;
}
bool Has(const std::wstring& path) {
    return !Hitman2GameOptions::Detail::Find(Read(path).value, L"DisableVSync").empty();
}
std::string UTF16(const std::wstring& text) {
    std::string bytes = "\xff\xfe";
    bytes.append(reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t));
    return bytes;
}
} // namespace
int main() {
    using H2LaunchVSync::Session;
    namespace D = Hitman2GameOptions::Detail;
    for (const wchar_t* renderer : {L"Original", L"DXVK", L"dxvk", L"On12", L"on12"}) {
        Check(H2LaunchVSync::Requested(renderer, L"D3D8", true),
              "all native D3D backends honor desktop VSync disable before device creation");
        Check(!H2LaunchVSync::Requested(renderer, L"D3D8", false),
              "an explicit VSync-preserving request is honored for each native D3D backend");
        Check(!H2LaunchVSync::Requested(renderer, L"OpenGL", true),
              "OpenGL mode never modifies native D3D startup flags");
    }
    Check(!H2LaunchVSync::Requested(L"OpenGL", L"D3D8", true) &&
              !H2LaunchVSync::Requested(L"Unknown", L"D3D8", true),
          "OpenGL and unrecognized renderer choices do not request a D3D flag");
    wchar_t temp[32768]{};
    if (!GetTempPathW(32768, temp))
        return 2;
    const auto directory = std::wstring(temp) + L"H2-vsync-session-" +
                           std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount());
    if (!CreateDirectoryW(directory.c_str(), nullptr))
        return 2;
    const auto exe = directory + L"\\hitman2.exe", ini = directory + L"\\hitman2.ini",
               journal = ini + L".hitman2-vr-vsync";
    Write(exe, "private fake EXE; never executed");
    std::wstring error;
    const std::string original =
        "; original configuration\r\nResolution 1600x1200\r\nDrawDll RenderD3D.dll\r\nUnknownOption keep";
    Write(ini, original);
    {
        Session session;
        Check(session.Begin(exe, false, error) && !session.Changed() && Read(ini).bytes == original &&
                  !D::File(journal),
              "disabled request leaves the native profile byte-for-byte unchanged");
    }
    {
        Session session;
        Check(session.Begin(exe, true, error) && session.Changed() && Has(ini),
              "enabled request adds the native presence flag before game startup");
        Check(Read(journal).bytes == original, "recovery journal contains the original INI verbatim");
        Check(Read(ini).value.find(L"DrawDll RenderD3D.dll") != std::wstring::npos &&
                  Read(ini).value.find(L"UnknownOption keep") != std::wstring::npos,
              "unrelated renderer and custom options remain unchanged");
        Check(session.Finish(error) && !session.Changed() && !Has(ini) && Read(ini).bytes == original &&
                  !D::File(journal),
              "Finish restores exact original bytes, encoding and missing final newline");
    }
    for (const std::string key : {"DisableVSync 0\r\n", "DisableVSync=\"0\"\r\n", "DisableVSync\r\n",
                                  "DisableVSync 1\r\nDisableVSync 0\r\n"}) {
        const auto intentional = original + "\r\n" + key;
        Write(ini, intentional);
        Session session;
        Check(session.Begin(exe, true, error) && !session.Changed() && Read(ini).bytes == intentional &&
                  !D::File(journal),
              "preexisting native presence, including quoted zero, is preserved without a journal");
    }
    const auto unicode =
        UTF16(L"; \u0418\u0433\u0440\u043e\u0432\u044b\u0435 \u043e\u043f\u0446\u0438\u0438\r\nResolution "
              L"1600x1200\r\nCustom \u0414\u0430\r\n");
    Write(ini, unicode);
    {
        Session session;
        Check(session.Begin(exe, true, error) && Read(ini).bytes.compare(0, 2, "\xff\xfe") == 0 && Has(ini),
              "UTF-16 remains readable and unchanged in encoding during the session");
        Check(session.Finish(error) && Read(ini).bytes == unicode,
              "UTF-16 Unicode content restores byte-for-byte");
    }
    const std::string utf8 = "\xef\xbb\xbfResolution 1600x1200\nCustom keep\n";
    Write(ini, utf8);
    {
        Session session;
        Check(session.Begin(exe, true, error) && Read(ini).bytes.compare(0, 3, "\xef\xbb\xbf") == 0 &&
                  session.Finish(error) && Read(ini).bytes == utf8,
              "UTF-8 BOM and LF endings survive the complete launch scope");
    }
    Write(ini, original);
    {
        Session session;
        Check(session.Begin(exe, true, error), "destructor fixture begins");
    }
    Check(Read(ini).bytes == original && !D::File(journal),
          "destructor restores a session without an explicit Finish");
    Write(ini, original);
    {
        Session session;
        Check(session.Begin(exe, true, error), "external edit fixture begins");
        Write(ini, Read(ini).bytes + "ExternalOption keep-me\r\n");
        Check(session.Finish(error) && !Has(ini) &&
                  Read(ini).value.find(L"ExternalOption keep-me") != std::wstring::npos && !D::File(journal),
              "restoration removes only our added flag while retaining unrelated edits");
    }
    Write(ini, original);
    {
        Session session;
        Check(session.Begin(exe, true, error), "external native flag fixture begins");
        Write(ini, original + "\r\nDisableVSync \"0\"\r\n");
        const auto edited = Read(ini).bytes;
        Check(session.Finish(error) && Read(ini).bytes == edited && Has(ini) && !D::File(journal),
              "an explicit external zero-presence flag wins over automatic restoration");
    }
    Write(journal, original);
    Write(ini, original + "\r\nDisableVSync 1\r\n");
    {
        Session session;
        Check(session.Begin(exe, false, error) && !session.Changed() && Read(ini).bytes == original &&
                  !D::File(journal),
              "a crash journal is recovered before a later VSync-disabled request");
    }
    Write(journal, original);
    Write(ini, original + "\r\nDisableVSync 1\r\nNewAfterCrash retained\r\n");
    {
        Session session;
        Check(session.Begin(exe, false, error) && !Has(ini) &&
                  Read(ini).value.find(L"NewAfterCrash retained") != std::wstring::npos && !D::File(journal),
              "crash recovery removes only the added flag and preserves later user settings");
    }
    Write(journal, "DisableVSync 0\r\n");
    Write(ini, original);
    {
        Session session;
        Check(!session.Begin(exe, true, error) && Read(ini).bytes == original &&
                  Read(journal).bytes == "DisableVSync 0\r\n",
              "an invalid preexisting journal is not overwritten and the game profile remains unchanged");
        DeleteFileW(journal.c_str());
    }
    for (const wchar_t* dimensions :
         {L"3840x2160", L"7680x4320", L"5120x1440", L"2160x3840", L"7680x2160", L"future-driver-mode"}) {
        const auto unchanged = UTF16(std::wstring(L"Resolution ") + dimensions + L"\r\nCustom keep\r\n");
        Write(ini, unchanged);
        Session session;
        Check(session.Begin(exe, true, error) &&
                  D::Find(Read(ini).value, L"Resolution")[0].content == dimensions && session.Finish(error) &&
                  Read(ini).bytes == unchanged,
              "launch option preserves high-resolution and arbitrary mode text without resampling or "
              "selecting display modes");
    }
    const auto windowJournal = ini + L".hitman2-vr-window";
    Write(ini, original);
    {
        Session window(H2LaunchVSync::Option::Windowed);
        Check(window.Begin(exe, true, error) && Read(windowJournal).bytes == original &&
                  D::Find(Read(ini).value, L"Window")[0].content == L"1",
              "WGC starts with the native windowed presence flag");
        Check(window.Finish(error) && Read(ini).bytes == original && !D::File(windowJournal),
              "WGC restores the user's original display settings");
    }
    Write(windowJournal, original);
    Write(ini, original + "\r\nWindow 1\r\nOther keep\r\n");
    {
        Session window(H2LaunchVSync::Option::Windowed);
        Check(window.Begin(exe, false, error) && D::Find(Read(ini).value, L"Window").empty() &&
                  D::Find(Read(ini).value, L"Other").size() == 1 && !D::File(windowJournal),
              "normal launch recovers a previous WGC session");
    }
    DeleteFileW(exe.c_str());
    DeleteFileW(ini.c_str());
    Check(RemoveDirectoryW(directory.c_str()) != FALSE, "private fixtures and recovery files are cleaned up");
    std::printf("H2 native VSync launch session: %u checks PASS\n", checks);
}
