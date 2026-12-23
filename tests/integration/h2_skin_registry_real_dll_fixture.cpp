// Standalone x86 install check. The renderer is never loaded into a game.
#include <windows.h>
#include "MinHook.h"
#include "game/player/native_skin.hpp"
#include "game/player/native_camera.hpp"
#include "game/vr_bridge.hpp"
#include "render/h2_renderer_backend.hpp"
#include <cstdio>
#include <cstring>
namespace NativeCamera {
Frame CurrentFrame() {
    return {};
}
long InputContext() {
    return 0;
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return false;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
int wmain(int argc, wchar_t** argv) {
    if (argc != 2)
        return 1;
    auto module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!module)
        return 2;
    auto* bytes = reinterpret_cast<unsigned char*>(module);
    const unsigned char epoch[] = {0xc7, 0x44, 0x24, 0x14, 0, 0, 0, 0};
    const unsigned char observer[] = {0x8b, 0x78, 0x18, 0x8b, 0x9e, 0x90, 0, 0, 0};
    if (std::memcmp(bytes + 0xae32, epoch, sizeof epoch) ||
        std::memcmp(bytes + 0xae71, observer, sizeof observer))
        return 3;
    if (MH_Initialize() != MH_OK || !NativeSkin::Install(nullptr, false))
        return 4;
    if (!std::memcmp(bytes + 0xae32, epoch, sizeof epoch) ||
        !std::memcmp(bytes + 0xae71, observer, sizeof observer))
        return 5;
    if (MH_DisableHook(MH_ALL_HOOKS) != MH_OK || std::memcmp(bytes + 0xae32, epoch, sizeof epoch) ||
        std::memcmp(bytes + 0xae71, observer, sizeof observer) || MH_Uninitialize() != MH_OK)
        return 6;
    FreeLibrary(module);
    std::puts("H2 skin batch and record hooks install on real D3D renderer and restore PASS");
    return 0;
}
