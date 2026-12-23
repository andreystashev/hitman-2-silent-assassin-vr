// Isolated MinHook ABI check: never loads the game or its renderer.
#include <windows.h>
#include "MinHook.h"
#include "game/player/native_camera.hpp"
#include "game/vr_bridge.hpp"
#include "render/h2_renderer_backend.hpp"
#include <cstdio>
#include <cstdint>

namespace NativeCamera {
Frame CurrentFrame() {
    return {};
}
LONG InputContext() {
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
extern "C" {
void* H2GLFixtureObserveHook();
void* H2GLFixtureFilterHook();
extern void* H2GLSkinObserveTrampoline;
extern void* H2GLSkinFilterTrampoline;
unsigned H2GLFixtureGlobal = 0x78563412;
__attribute__((naked, noinline)) unsigned ObserveTarget() {
    __asm__ __volatile__("testb $4,0x1134(%ebp)\n\tsetnz %al\n\tmovzbl %al,%eax\n\tret\n\t");
}
__attribute__((naked, noinline)) unsigned FilterTarget() {
    __asm__ __volatile__("movzwl 0x16(%edi),%eax\n\tmovl _H2GLFixtureGlobal,%ecx\n\tsetc %dl\n\tmovzbl "
                         "%dl,%edx\n\tshll $16,%edx\n\torl %edx,%eax\n\tret\n\t");
}
__attribute__((naked, noinline)) unsigned CallTarget(void*, void*, void*, float*) {
    __asm__ __volatile__(
        "pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\tmovl 20(%esp),%ebp\n\tmovl "
        "24(%esp),%edi\n\tmovl 28(%esp),%edx\n\tfld1\n\tstc\n\tcall *%edx\n\tmovl 32(%esp),%ecx\n\tfstps "
        "(%ecx)\n\tpopl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret\n\t");
}
}
int main() {
    unsigned char scene[0x1140]{}, mesh[0x20]{};
    scene[0x1134] = 4;
    mesh[0x16] = 0x34;
    mesh[0x17] = 0x12;
    const auto run = [&](void* target, unsigned expected) {
        float f = 0;
        return CallTarget(scene, mesh, target, &f) == expected && f == 1.f;
    };
    if (!run(reinterpret_cast<void*>(&ObserveTarget), 1) ||
        !run(reinterpret_cast<void*>(&FilterTarget), 0x11234))
        return 1;
    if (MH_Initialize() != MH_OK)
        return 2;
    if (MH_CreateHook(reinterpret_cast<void*>(&ObserveTarget), H2GLFixtureObserveHook(),
                      &H2GLSkinObserveTrampoline) != MH_OK ||
        MH_CreateHook(reinterpret_cast<void*>(&FilterTarget), H2GLFixtureFilterHook(),
                      &H2GLSkinFilterTrampoline) != MH_OK ||
        MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        return 3;
    if (!run(reinterpret_cast<void*>(&ObserveTarget), 1) ||
        !run(reinterpret_cast<void*>(&FilterTarget), 0x11234))
        return 4;
    scene[0x1134] = 0;
    if (!run(reinterpret_cast<void*>(&ObserveTarget), 0))
        return 5;
    if (MH_DisableHook(MH_ALL_HOOKS) != MH_OK || MH_Uninitialize() != MH_OK)
        return 6;
    std::puts("H2 GL hook ABI fixture: original instructions, flags and x87 state PASS");
}
