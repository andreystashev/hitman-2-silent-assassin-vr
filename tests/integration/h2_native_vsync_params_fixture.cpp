// Executes the supported renderer's ACTUAL D3DPRESENT_PARAMETERS builder on
// private CPU records. No Direct3D factory/device, game or headset is opened.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include "shared/h2_renderer_profile.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
namespace {
unsigned checks = 0;
const char* stage = "entry";
LONG WINAPI Failure(EXCEPTION_POINTERS* failure) {
    std::fprintf(stderr, "Native fixture exception stage=%s address=%p code=%08lx EAX=%08lx ESI=%08lx\n",
                 stage, failure->ExceptionRecord->ExceptionAddress, failure->ExceptionRecord->ExceptionCode,
                 failure->ContextRecord->Eax, failure->ContextRecord->Esi);
    return EXCEPTION_EXECUTE_HANDLER;
}
void Check(bool value, const char* text) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
template <class T> void Put(void* data, unsigned at, const T& value) {
    std::memcpy(static_cast<unsigned char*>(data) + at, &value, sizeof value);
}
// Both independently hashed renderer builds have this identical bounded
// builder. Only its five relocated global operands differ in mapped memory.
bool Verify(std::uintptr_t base) {
    const char* hex =
        "33c08d966a130000b90d0000008bfaf3aba1682104108b0833c0384157899e7e1300000f94c08986861300008b0d68210410"
        "8b018b88a01800008a417584c0740cc7867613000002000000eb06899e7613000089ae72130000a1682104108b088b416489"
        "028b0d682104108b118b426889866e130000899e8a130000c7868e130000470000008b0d682104108b018a485784c9741f8b"
        "90a01800008a427884c0740cc7869a13000000000080eb06899e9a130000";
    std::vector<unsigned char> expected;
    for (unsigned i = 0; hex[i]; i += 2) {
        unsigned value = 0;
        if (std::sscanf(hex + i, "%2x", &value) != 1)
            return false;
        expected.push_back(static_cast<unsigned char>(value));
    }
    unsigned relocated = 0;
    for (unsigned i = 0; i + 4 <= expected.size(); ++i) {
        std::uint32_t pointer = 0;
        std::memcpy(&pointer, expected.data() + i, 4);
        if (pointer == 0x10042168) {
            pointer = static_cast<std::uint32_t>(base + 0x42168);
            std::memcpy(expected.data() + i, &pointer, 4);
            ++relocated;
            i += 3;
        }
    }
    return expected.size() == 0xb4 && relocated == 5 &&
           !std::memcmp(reinterpret_cast<void*>(base + 0x1b21), expected.data(), expected.size()) &&
           *reinterpret_cast<unsigned char*>(base + 0x1bd5) == 0xa1;
}
__attribute__((naked)) void Run(void*, void*, unsigned) {
    __asm__ __volatile__("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                         "movl 20(%esp),%eax\n\tmovl 24(%esp),%esi\n\tmovl 28(%esp),%ebp\n\tmovl "
                         "$1,%ebx\n\tcld\n\tcall *%eax\n\t"
                         "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret\n\t");
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(Failure);
    static_assert(sizeof(void*) == 4 && sizeof(D3DPRESENT_PARAMETERS) == 52,
                  "actual x86 renderer/presentation ABI");
    Check(argc == 2, "one original RenderD3D.dll path required");
    const auto module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    const auto build = H2RendererProfile::Identify(module);
    Check(build == H2RendererProfile::Build::GogD3D || build == H2RendererProfile::Build::SteamD3D,
          "original supported GOG/Steam file hash and PE identity");
    const auto base = reinterpret_cast<std::uintptr_t>(module);
    Check(Verify(base),
          "entire native builder, internal branches and all relocated global operands verified");
    DWORD codeProtection = 0;
    auto* finish = reinterpret_cast<unsigned char*>(base + 0x1bd5);
    Check(VirtualProtect(finish, 1, PAGE_EXECUTE_READWRITE, &codeProtection) != FALSE,
          "private builder continuation writable");
    const auto saved = *finish;
    *finish = 0xc3;
    FlushInstructionCache(GetCurrentProcess(), finish, 1);
    std::array<unsigned char, 0x1900> system{};
    std::array<unsigned char, 0x100> resources{};
    const auto systemAddress = reinterpret_cast<std::uintptr_t>(system.data()),
               resourceAddress = reinterpret_cast<std::uintptr_t>(resources.data());
    std::uintptr_t systemPointer = systemAddress;
    auto* global = reinterpret_cast<std::uintptr_t*>(base + 0x42168);
    DWORD globalProtection = 0;
    Check(VirtualProtect(global, sizeof(*global), PAGE_READWRITE, &globalProtection) != FALSE,
          "private engine-global import slot writable");
    const auto savedGlobal = *global;
    stage = "private global";
    *global = reinterpret_cast<std::uintptr_t>(&systemPointer);
    Put(system.data(), 0x18a0, resourceAddress);
    for (unsigned fullscreen : {0u, 1u})
        for (unsigned buffered : {0u, 1u})
            for (unsigned width : {800u, 1600u})
                for (unsigned format : {21u, 22u}) {
                    D3DPRESENT_PARAMETERS baseline{};
                    for (unsigned disabled : {0u, 1u, 255u}) {
                        std::array<unsigned char, 0x2000> renderer;
                        renderer.fill(0xa5);
                        const auto original = renderer;
                        Put(system.data(), 0x57, static_cast<unsigned char>(fullscreen));
                        Put(system.data(), 0x64, width);
                        Put(system.data(), 0x68, width * 3 / 4);
                        Put(resources.data(), 0x75, static_cast<unsigned char>(buffered));
                        Put(resources.data(), 0x78, static_cast<unsigned char>(disabled));
                        const auto originalSystem = system;
                        const auto originalResources = resources;
                        stage = "actual builder";
                        Run(reinterpret_cast<void*>(base + 0x1b21), renderer.data(), format);
                        D3DPRESENT_PARAMETERS actual{};
                        std::memcpy(&actual, renderer.data() + 0x136a, sizeof actual);
                        const auto expectedInterval =
                            fullscreen ? (disabled ? D3DPRESENT_INTERVAL_IMMEDIATE : D3DPRESENT_INTERVAL_ONE)
                                       : D3DPRESENT_INTERVAL_DEFAULT;
                        Check(
                            actual.FullScreen_PresentationInterval == expectedInterval,
                            "actual native fullscreen flag chooses ONE/IMMEDIATE and windowed stays DEFAULT");
                        Check(actual.Windowed == !fullscreen,
                              "actual native windowed field remains D3D8-compatible");
                        Check(actual.BackBufferWidth == width && actual.BackBufferHeight == width * 3 / 4 &&
                                  actual.BackBufferFormat == format &&
                                  actual.BackBufferCount == (buffered ? 2u : 1u) &&
                                  actual.MultiSampleType == D3DMULTISAMPLE_NONE &&
                                  actual.SwapEffect == D3DSWAPEFFECT_DISCARD && !actual.hDeviceWindow &&
                                  actual.EnableAutoDepthStencil &&
                                  actual.AutoDepthStencilFormat == D3DFMT_D32 && !actual.Flags &&
                                  !actual.FullScreen_RefreshRateInHz,
                              "resolution, format, buffering, swap effect, depth and remaining native "
                              "parameters preserved");
                        Check(!std::memcmp(renderer.data(), original.data(), 0x136a) &&
                                  !std::memcmp(renderer.data() + 0x136a + sizeof actual,
                                               original.data() + 0x136a + sizeof actual,
                                               renderer.size() - 0x136a - sizeof actual),
                              "builder writes only its exact 13-DWORD native parameters record");
                        Check(system == originalSystem && resources == originalResources,
                              "original engine/resource inputs remain read-only");
                        if (!disabled)
                            baseline = actual;
                        else {
                            auto comparable = actual;
                            comparable.FullScreen_PresentationInterval =
                                baseline.FullScreen_PresentationInterval;
                            Check(!std::memcmp(&comparable, &baseline, sizeof baseline),
                                  "DisableVSync changes only the presentation interval");
                        }
                    }
                }
    *global = savedGlobal;
    *finish = saved;
    FlushInstructionCache(GetCurrentProcess(), finish, 1);
    DWORD ignored = 0;
    VirtualProtect(global, sizeof(*global), globalProtection, &ignored);
    VirtualProtect(finish, 1, codeProtection, &ignored);
    FreeLibrary(module);
    std::printf("H2 actual native VSync parameters (%s): %u checks PASS; CPU records only, no D3D "
                "device/game/session.\n",
                H2RendererProfile::Name(build), checks);
}
