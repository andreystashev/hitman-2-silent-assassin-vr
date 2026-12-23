#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include "shared/h2_renderer_profile.hpp"
#include "render/h2_renderer_backend.hpp"
#include "shared/h2_stereo_frame_clock.hpp"
namespace {
unsigned checks = 0;
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
void CheckStereoClock() {
    struct Engine {
        LONG padding[13]{};
        LONG frame = 80;
    } engine;
    std::uintptr_t table[12]{};
    table[11] = 0x1234;
    struct Manager {
        std::uintptr_t vtable;
        LONG age = 160;
    } manager{reinterpret_cast<std::uintptr_t>(table)};
    const auto engineAddress = reinterpret_cast<std::uintptr_t>(&engine);
    const auto managerAddress = reinterpret_cast<std::uintptr_t>(&manager);
    auto system = engineAddress;
    unsigned char renderer[0xb1 + sizeof(std::uintptr_t)]{};
    std::memcpy(renderer + 0xb1, &managerAddress, sizeof managerAddress);
    const auto rendererAddress = reinterpret_cast<std::uintptr_t>(renderer);
    const auto systemAddress = reinterpret_cast<std::uintptr_t>(&system);
    {
        H2StereoFrameClock::Pair pair(systemAddress, engineAddress, rendererAddress, table[11]);
        const auto left = H2StereoFrameClock::current;
        ++engine.frame;
        ++manager.age;
        Check(pair.BeginRightEye() && engine.frame == 80 && manager.age == 160,
              "second native eye uses the first eye's engine and animation frames");
        Check(H2StereoFrameClock::current.pair == left.pair &&
                  H2StereoFrameClock::current.eye == H2StereoFrameClock::Eye::Right,
              "both native eyes use one tracked pose lease");
        ++engine.frame;
        ++manager.age;
    }
    Check(engine.frame == 81 && manager.age == 161 &&
              H2StereoFrameClock::current.eye == H2StereoFrameClock::Eye::None,
          "a completed pair advances both counters once");
    {
        H2StereoFrameClock::Pair pair(systemAddress, engineAddress, rendererAddress, table[11]);
        ++engine.frame;
        ++manager.age;
        Check(pair.BeginRightEye() && engine.frame == 81 && manager.age == 161,
              "the frame is available for the second render");
    }
    Check(engine.frame == 82 && manager.age == 162, "a cancelled second render retains both first advances");
    {
        H2StereoFrameClock::Pair pair(systemAddress, engineAddress, rendererAddress, table[11]);
        ++engine.frame;
        manager.age += 2;
        Check(!pair.BeginRightEye() && manager.age == 164,
              "an unexpected animation advance prevents the second eye");
    }
    Check(engine.frame == 83 && manager.age == 164,
          "the engine advance is retained after the animation clock rejects replay");
    {
        H2StereoFrameClock::Pair pair(systemAddress, engineAddress, rendererAddress, table[11] + 1);
        Check(!pair.BeginRightEye() && !H2StereoFrameClock::current.pair,
              "the wrong animation-cache method cannot own a stereo draw");
    }
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    using namespace H2RendererProfile;
    CheckStereoClock();
    Check(FromHash(nullptr) == Build::Unknown && FromHash("") == Build::Unknown,
          "unknown renderer identities rejected");
    Check(FromHash(GogD3DSha256) == Build::GogD3D && FromHash(SteamD3DSha256) == Build::SteamD3D,
          "both D3D identities recognized");
    Check(FromHash(GogOpenGLSha256) == Build::GogOpenGL && FromHash(SteamOpenGLSha256) == Build::SteamOpenGL,
          "both OpenGL identities recognized");
    for (const auto& address : D3DAddresses) {
        Check(Rva(Build::GogD3D, address.gog) == address.gog, "legacy D3D addresses preserved");
        Check(Rva(Build::SteamD3D, address.gog) == address.steam, "Steam D3D addresses mapped");
    }
    Check(Rva(Build::SteamD3D, 0x1234) == 0 && Rva(Build::Unknown, 0x3490) == 0,
          "unaudited Steam and unknown renderer seams rejected");
    Check(Rva(Build::SteamOpenGL, 0x1D202) == 0x1D202 && Rva(Build::GogOpenGL, 0x1CBF0) == 0x1CBF0,
          "OpenGL hook RVAs shared by both builds");
    Check(Identify(nullptr) == Build::Unknown && Identify(GetModuleHandleW(nullptr)) == Build::Unknown,
          "missing and unrelated loaded modules rejected");
    if (argc != 1 && argc != 5) {
        std::fputs("Optional arguments: GOG-RenderD3D Steam-RenderD3D GOG-RenderOpenGL Steam-RenderOpenGL\n",
                   stderr);
        return 2;
    }
    const Build builds[] = {Build::GogD3D, Build::SteamD3D, Build::GogOpenGL, Build::SteamOpenGL};
    for (int i = 1; i < argc; ++i) {
        // This maps the renderer for inspection only: no DllMain, imports,
        // game, headset or graphics device is initialized.
        const auto module = LoadLibraryExW(argv[i], nullptr, DONT_RESOLVE_DLL_REFERENCES);
        Check(module != nullptr, "renderer mapped without initialization");
        Check(Identify(module) == builds[i - 1],
              "loaded renderer hash and PE identity match expected profile");
        Check(RendererRva(module, 0x3490) == Rva(builds[i - 1], 0x3490), "module helper uses loaded profile");
        const auto frameTail = OpenGL(builds[i - 1]) ? 0xd911 : Rva(builds[i - 1], 0x12a60) + 0x1b1;
        const auto animationAdvance = OpenGL(builds[i - 1]) ? 0x10b20 : Rva(builds[i - 1], 0x15e20);
        const auto base = reinterpret_cast<std::uintptr_t>(module);
        Check(H2StereoFrameClock::VerifiedTail(base + frameTail, base + animationAdvance),
              "native renderer advances engine and animation-cache clocks at the guarded tail");
        Check(!H2StereoFrameClock::VerifiedTail(base + frameTail, base + animationAdvance + 1),
              "unverified animation advancement is rejected");
        if (OpenGL(builds[i - 1])) {
            Check(H2RendererBackend::VerifyOpenGL(module),
                  "production OpenGL hook signature guard accepts renderer");
            auto* projection =
                reinterpret_cast<unsigned char*>(module) + H2RendererBackend::OpenGL.projection;
            DWORD oldProtection = 0;
            Check(VirtualProtect(projection, 1, PAGE_EXECUTE_READWRITE, &oldProtection) != FALSE,
                  "inspection seam made writable");
            const auto original = *projection;
            *projection ^= 1;
            Check(!H2RendererBackend::VerifyOpenGL(module),
                  "changed loaded hook signature is rejected despite valid on-disk hash");
            *projection = original;
            DWORD ignored = 0;
            Check(VirtualProtect(projection, 1, oldProtection, &ignored) != FALSE,
                  "inspection seam protection restored");
            Check(H2RendererBackend::VerifyOpenGL(module), "restored renderer hook signature accepted");
        } else
            Check(!H2RendererBackend::VerifyOpenGL(module), "D3D identity cannot satisfy OpenGL guard");
        FreeLibrary(module);
    }
    std::printf("Hitman 2 renderer profiles: %u checks passed; exact identities, explicit D3D seams, shared "
                "OpenGL RVAs and loaded-code guards.\n",
                checks);
    return 0;
}
