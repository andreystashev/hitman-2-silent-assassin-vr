// Execute the supported renderer's actual modelview setter in private memory.
// Only its two GL imports are recorded; no game, window or GL context is used.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "render/h2_renderer_backend.hpp"
#include "render/h2_gl_skin_view.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace {
using namespace NativeCameraMath;
unsigned checks = 0, modes = 0, loads = 0;
float actual[16]{};
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
void WINAPI MatrixMode(unsigned mode) {
    Check(mode == 0x1700, "native setter selects GL_MODELVIEW");
    ++modes;
}
void WINAPI LoadMatrix(const float* matrix) {
    std::memcpy(actual, matrix, sizeof actual);
    ++loads;
}
bool ResolveImports(HMODULE module) {
    auto* base = reinterpret_cast<unsigned char*>(module);
    auto* nt =
        reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* descriptors = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(
        base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    unsigned found = 0;
    for (auto* descriptor = descriptors; descriptor->Name; ++descriptor) {
        if (_stricmp(reinterpret_cast<char*>(base + descriptor->Name), "OPENGL32.dll"))
            continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptor->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptor->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            const auto* name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
            std::uintptr_t target = 0;
            if (!std::strcmp(name, "glMatrixMode")) {
                target = reinterpret_cast<std::uintptr_t>(&MatrixMode);
                found |= 1;
            } else if (!std::strcmp(name, "glLoadMatrixf")) {
                target = reinterpret_cast<std::uintptr_t>(&LoadMatrix);
                found |= 2;
            }
            if (!target)
                continue;
            DWORD old = 0;
            if (!VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old))
                return false;
            slots->u1.Function = target;
            DWORD ignored = 0;
            VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &ignored);
        }
    }
    return found == 3;
}
Basis Heading(float yaw) {
    return {{std::sin(yaw), 0, std::cos(yaw)}, {0, 1, 0}, {std::cos(yaw), 0, -std::sin(yaw)}};
}
Vec3 ViewVector(Vec3 point, const Basis& eye) {
    return {Dot(point, eye.right), Dot(point, eye.up), Dot(point, eye.forward)};
}
} // namespace
int main(int argc, char** argv) {
    Check(argc == 2, "supported RenderOpenGL path supplied");
    const auto module = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    Check(module && H2RendererBackend::VerifyOpenGL(module),
          "real renderer backing hash and native code verified");
    Check(ResolveImports(module), "only the actual setter's two GL imports are recorded");
    using Setter = void(__thiscall*)(void*, const CameraPose*, const Vec3*, float, float);
    const auto setter = reinterpret_cast<Setter>(reinterpret_cast<std::uintptr_t>(module) + 0x33f0);
    for (float yaw : {0.f, .7f, -1.2f})
        for (float rootYaw : {0.f, .35f, -.9f})
            for (unsigned translated = 0; translated < 2; ++translated) {
                CameraPose eye{Heading(yaw), translated ? Vec3{-5100, -670, -11600} : Vec3{}},
                    root{Heading(rootYaw), translated ? Vec3{-5105, -800, -11620} : Vec3{3, 5, 7}};
                const CameraPose draw{{ViewVector(root.basis.forward, eye.basis),
                                       ViewVector(root.basis.up, eye.basis),
                                       ViewVector(root.basis.right, eye.basis)},
                                      ViewVector(Subtract(root.position, eye.position), eye.basis)};
                const auto beforeModes = modes, beforeLoads = loads;
                setter(nullptr, &draw, &draw.position, 0.f, 0.f);
                Check(modes == beforeModes + 1 && loads == beforeLoads + 1,
                      "native RET16 setter records exactly one full modelview matrix");
                Check(H2GLSkinView::MainView(actual, eye, root),
                      "production head filter accepts the actual native modelview including inverted Y");
                float wrong[16];
                std::memcpy(wrong, actual, sizeof wrong);
                for (unsigned column = 0; column < 4; ++column)
                    wrong[column * 4 + 1] *= -1;
                Check(!H2GLSkinView::MainView(wrong, eye, root),
                      "the old positive-Y convention rejects a different view");
                std::memcpy(wrong, actual, sizeof wrong);
                wrong[12] += 1;
                Check(!H2GLSkinView::MainView(wrong, eye, root),
                      "translated auxiliary view is still refused");
            }
    FreeLibrary(module);
    std::printf("H2 actual OpenGL head-filter modelview convention: %u checks PASS\n", checks);
}
