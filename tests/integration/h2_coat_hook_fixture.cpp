// Isolated x86 MinHook and FPU/flags test. Does not load the game.
#include <windows.h>
#include "MinHook.h"
#include "game/player/native_skin.hpp"
#include <cstdio>
#include <cstring>
namespace NativeSkin {
bool CurrentCoatPalette(IDirect3DDevice8*, std::uintptr_t, CoatPalette&) {
    return false;
}
} // namespace NativeSkin
extern "C" {
void* H2CoatFixtureBefore();
void* H2CoatFixtureAfter();
extern void* H2CoatBeforeTrampoline;
extern void* H2CoatAfterTrampoline;
__attribute__((naked, noinline)) unsigned BeforeTarget() {
    __asm__ __volatile__("movl 0x1366(%ebp),%eax\n\tret\n\t");
}
__attribute__((naked, noinline)) unsigned AfterTarget() {
    __asm__ __volatile__("movl 0x40(%ebp),%ecx\n\tmovl 0x18(%esp),%eax\n\tret\n\t");
}
__attribute__((naked, noinline)) unsigned CallTarget(void*, void*, float*) {
    __asm__ __volatile__("pushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\tmovl 20(%esp),%ebp\n\tmovl "
                         "24(%esp),%edx\n\tfld1\n\tstc\n\tcall *%edx\n\tmovl 28(%esp),%ecx\n\tfstps "
                         "(%ecx)\n\tpopl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret\n\t");
}
}
int main() {
    unsigned char scene[0x1400]{};
    const unsigned value = 0x12345678;
    std::memcpy(scene + 0x1366, &value, 4);
    const auto call = [&](void* target, unsigned expected) {
        float f = 0;
        return CallTarget(scene, target, &f) == expected && f == 1.f;
    };
    if (!call(reinterpret_cast<void*>(&BeforeTarget), value) ||
        !call(reinterpret_cast<void*>(&AfterTarget), reinterpret_cast<unsigned>(scene)))
        return 1;
    if (MH_Initialize() != MH_OK ||
        MH_CreateHook(reinterpret_cast<void*>(&BeforeTarget), H2CoatFixtureBefore(),
                      &H2CoatBeforeTrampoline) != MH_OK ||
        MH_CreateHook(reinterpret_cast<void*>(&AfterTarget), H2CoatFixtureAfter(), &H2CoatAfterTrampoline) !=
            MH_OK ||
        MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        return 2;
    if (!call(reinterpret_cast<void*>(&BeforeTarget), value) ||
        !call(reinterpret_cast<void*>(&AfterTarget), reinterpret_cast<unsigned>(scene)))
        return 3;
    if (MH_DisableHook(MH_ALL_HOOKS) != MH_OK || MH_Uninitialize() != MH_OK)
        return 4;
    std::puts("H2 private coat hook ABI, displaced instructions and x87 state PASS");
    return 0;
}
