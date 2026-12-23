// Executes the original RenderOpenGL GEOMTEX billboard expansion and depth
// flags on private memory in a hidden GL context, through production replay.
// No live game is opened, injected or controlled.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include "render/h2_renderer_backend.hpp"
#include "game/ui/h2_native_crosshair.hpp"
#include "render/gl_capture.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
namespace {
using namespace NativeCameraMath;
unsigned checks = 0, published = 0;
VRIPC::EyeMetadata eyes[2];
std::vector<unsigned char> pixels[2];
void Check(bool condition, const char* label) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t address, const T& value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof value);
}
std::array<float, 4 * 9> vertices;
std::array<unsigned short, 4> indices;
void* __fastcall VertexLock(void*, void*, unsigned*, unsigned* offset) {
    *offset = 0;
    return vertices.data();
}
void __fastcall Unlock(void*, void*) {
}
void* __fastcall IndexLock(void*, void*, unsigned*, unsigned* offset) {
    *offset = 0;
    return indices.data();
}
void __fastcall Texture(void*, void*, unsigned, int, unsigned) {
}
void __fastcall DrawMode(void*, void*, unsigned, unsigned, unsigned) {
}
void __fastcall StateMode(void*, void*, unsigned, unsigned) {
}
extern "C" __attribute__((naked)) void DepthFlags(void*, unsigned) {
    __asm__ __volatile__("pushl %ebx\n\tmovl 12(%esp),%ebx\n\tcall *8(%esp)\n\tpopl %ebx\n\tret\n\t");
}
bool Prepare(OpenGLCapture::View& view) {
    view.scene = true;
    view.unitsPerMetre = 100;
    view.nearUnits = 5;
    for (unsigned i = 0; i < 2; ++i) {
        view.offsets[i][0] = i ? .032f : -.032f;
        auto& eye = view.eyes[i];
        eye.poseValid = VRIPC::kSceneFrame;
        eye.frameId = 40 + i;
        eye.headOrientation[3] = 1;
        eye.fov[0] = i ? .85f : 1.15f;
        eye.fov[1] = i ? 1.15f : .85f;
        eye.fov[2] = i ? 1.1f : .85f;
        eye.fov[3] = i ? .9f : 1.15f;
    }
    return true;
}
bool Publish(unsigned eye, const VRIPC::EyeMetadata& metadata, const unsigned char* data) {
    ++published;
    eyes[eye] = metadata;
    pixels[eye].assign(data, data + std::size_t(metadata.stride) * metadata.height);
    return true;
}
void Boundary() {
}
void Log(const char* message) {
    std::puts(message);
}
double RayX(unsigned eye) {
    double sum = 0, count = 0;
    const auto& metadata = eyes[eye];
    for (unsigned y = 0; y < metadata.height; ++y)
        for (unsigned x = 0; x < metadata.width; ++x) {
            const auto* p = pixels[eye].data() + y * metadata.stride + x * 4;
            if (p[0] > 200 && p[1] > 200 && p[2] > 200) {
                sum += x + .5;
                ++count;
            }
        }
    Check(count > 15, "native GEOMTEX reticle is visible after production replay");
    return -metadata.fov[0] + sum / count / metadata.width * (metadata.fov[0] + metadata.fov[1]);
}
bool ResolveImports(HMODULE renderer, void*& clear, void*& swap) {
    auto* base = reinterpret_cast<unsigned char*>(renderer);
    auto* nt =
        reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* descriptors = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(
        base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; descriptors->Name; ++descriptors) {
        const auto* module = reinterpret_cast<char*>(base + descriptors->Name);
        if (_stricmp(module, "OPENGL32.dll") && _stricmp(module, "GDI32.dll"))
            continue;
        const auto library = GetModuleHandleA(module);
        if (!library)
            return false;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptors->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptors->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            const auto* name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
            const auto function = GetProcAddress(library, name);
            if (!function)
                return false;
            DWORD old = 0;
            if (!VirtualProtect(&slots->u1.Function, sizeof(void*), PAGE_READWRITE, &old))
                return false;
            slots->u1.Function = reinterpret_cast<std::uintptr_t>(function);
            DWORD ignored = 0;
            VirtualProtect(&slots->u1.Function, sizeof(void*), old, &ignored);
            if (!std::strcmp(name, "glClear"))
                clear = &slots->u1.Function;
            if (!std::strcmp(name, "SwapBuffers"))
                swap = &slots->u1.Function;
        }
    }
    return clear && swap;
}
} // namespace
int main(int argc, char** argv) {
    Check(argc == 2, "original renderer path supplied");
    WNDCLASSW klass{};
    klass.hInstance = GetModuleHandleW(nullptr);
    klass.lpfnWndProc = DefWindowProcW;
    klass.lpszClassName = L"H2NativeCrosshairFixture";
    klass.style = CS_OWNDC;
    Check(RegisterClassW(&klass) != 0, "private window class");
    const auto window = CreateWindowW(klass.lpszClassName, L"H2 native crosshair fixture", WS_POPUP, 0, 0,
                                      640, 480, nullptr, nullptr, klass.hInstance, nullptr);
    Check(window != nullptr, "hidden window");
    const auto dc = GetDC(window);
    PIXELFORMATDESCRIPTOR format{};
    format.nSize = sizeof format;
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.iPixelType = PFD_TYPE_RGBA;
    format.cColorBits = 32;
    format.cDepthBits = 24;
    const int pixelFormat = ChoosePixelFormat(dc, &format);
    Check(pixelFormat && SetPixelFormat(dc, pixelFormat, &format), "GL pixel format");
    const auto context = wglCreateContext(dc);
    Check(context && wglMakeCurrent(dc, context), "hidden current GL context");
    const auto renderer = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    Check(renderer && H2RendererBackend::VerifyOpenGL(renderer),
          "original verified renderer privately mapped");
    void* clearSlot = nullptr;
    void* swapSlot = nullptr;
    Check(ResolveImports(renderer, clearSlot, swapSlot), "renderer GL/GDI imports resolved privately");
    const auto base = reinterpret_cast<std::uintptr_t>(renderer);
    // Isolate the original depth-mask/compare block. The rest of SetFlags
    // needs the game's material system; this block only consumes EBX + GL.
    const unsigned char expected[] = {0xf7, 0xc3, 0, 0, 4, 0};
    Check(!std::memcmp(reinterpret_cast<void*>(base + 0x5521), expected, sizeof expected),
          "original native depth-state block signature");
    DWORD old = 0;
    Check(VirtualProtect(reinterpret_cast<void*>(base + 0x5578), 1, PAGE_EXECUTE_READWRITE, &old),
          "private tail isolation");
    *reinterpret_cast<unsigned char*>(base + 0x5578) = 0xc3;
    DWORD ignored = 0;
    VirtualProtect(reinterpret_cast<void*>(base + 0x5578), 1, old, &ignored);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    Put<unsigned char>(base + 0x4b391, 1);
    Put<unsigned>(base + 0x4b38d, GL_LESS);
    DepthFlags(reinterpret_cast<void*>(base + 0x5521), H2NativeCrosshair::DrawFlags(false));
    GLint compare = 0;
    GLboolean writes = GL_TRUE;
    glGetIntegerv(GL_DEPTH_FUNC, &compare);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &writes);
    Check(glIsEnabled(GL_DEPTH_TEST) && compare == GL_LEQUAL && !writes,
          "old actual native reticle retains depth testing and disables depth writes");
    DepthFlags(reinterpret_cast<void*>(base + 0x5521), H2NativeCrosshair::DrawFlags(true));
    glGetIntegerv(GL_DEPTH_FUNC, &compare);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &writes);
    Check(compare == GL_ALWAYS && !writes,
          "corrected marker remains on top without writing depth at true reference depth");
    std::array<std::uintptr_t, 5> vertexTable{}, indexTable{};
    vertexTable[1] = reinterpret_cast<std::uintptr_t>(&VertexLock);
    vertexTable[2] = reinterpret_cast<std::uintptr_t>(&Unlock);
    indexTable[3] = reinterpret_cast<std::uintptr_t>(&IndexLock);
    indexTable[4] = reinterpret_cast<std::uintptr_t>(&Unlock);
    std::array<unsigned char, 32> vertexBuffer{}, indexBuffer{};
    Put(reinterpret_cast<std::uintptr_t>(vertexBuffer.data()),
        reinterpret_cast<std::uintptr_t>(vertexTable.data()));
    Put<unsigned>(reinterpret_cast<std::uintptr_t>(vertexBuffer.data()) + 8, 36);
    Put<unsigned>(reinterpret_cast<std::uintptr_t>(vertexBuffer.data()) + 12, 0x107);
    Put(reinterpret_cast<std::uintptr_t>(vertexBuffer.data()) + 16,
        reinterpret_cast<std::uintptr_t>(vertices.data()));
    Put(reinterpret_cast<std::uintptr_t>(indexBuffer.data()),
        reinterpret_cast<std::uintptr_t>(indexTable.data()));
    Put(base + 0x4b4a4, reinterpret_cast<std::uintptr_t>(vertexBuffer.data()));
    Put(base + 0x4b4ac, reinterpret_cast<std::uintptr_t>(indexBuffer.data()));
    std::array<std::uintptr_t, 0x370 / 4> renderTable{};
    renderTable[0x120 / 4] = base + 0x33f0;
    renderTable[0x324 / 4] = reinterpret_cast<std::uintptr_t>(&Texture);
    renderTable[0x35c / 4] = reinterpret_cast<std::uintptr_t>(&DrawMode);
    renderTable[0x360 / 4] = reinterpret_cast<std::uintptr_t>(&StateMode);
    std::array<unsigned char, 0x1400> renderObject{};
    Put(reinterpret_cast<std::uintptr_t>(renderObject.data()),
        reinterpret_cast<std::uintptr_t>(renderTable.data()));
    std::array<unsigned char, 0x60> packet{};
    const Basis basis{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    Put(reinterpret_cast<std::uintptr_t>(packet.data()), basis);
    Put<unsigned>(reinterpret_cast<std::uintptr_t>(packet.data()) + 0x4c, 4);
    std::array<unsigned char, 0x30> texture{};
    std::array<std::uintptr_t, 4> node{0, reinterpret_cast<std::uintptr_t>(packet.data()), 0,
                                       reinterpret_cast<std::uintptr_t>(texture.data())};
    std::uintptr_t head = reinterpret_cast<std::uintptr_t>(node.data());
    std::array<std::uintptr_t, 4> list{0, 1, reinterpret_cast<std::uintptr_t>(&head), 1};
    H2NativeCrosshair::Sprite original{{0, 0, 0, 0, 0, 0, 1, 0, 0}, 0xffffffff}, laidOut;
    const float fov[] = {1.15f, .85f, .85f, 1.15f};
    Check(H2NativeCrosshair::Layout(original, fov, 10, 12, 12, 640, 480, laidOut),
          "native reticle artwork layout");
    H2NativeCrosshair::Geometry geometry{1, &laidOut};
    Put(reinterpret_cast<std::uintptr_t>(packet.data()) + 0x50, reinterpret_cast<std::uintptr_t>(&geometry));
    using Projection = void(__thiscall*)(void*, float, float, float, float, float, float, bool);
    const auto projection = reinterpret_cast<Projection>(base + H2RendererBackend::OpenGL.projection);
    using Billboards = void(__thiscall*)(void*, void*);
    const auto billboards = reinterpret_cast<Billboards>(base + 0x8020);
    Check(OpenGLCapture::Install(renderer, Prepare, Publish, Boundary, Log),
          "production GL replay installed on actual native renderer imports");
    OpenGLCapture::SetEnabled(true);
    auto Clear = [&]() {
        glViewport(0, 0, 640, 480);
        glDepthMask(GL_TRUE);
        glClearColor(0, 0, 0, 1);
        reinterpret_cast<void(APIENTRY*)(GLbitfield)>(*reinterpret_cast<void**>(clearSlot))(
            GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDepthMask(GL_FALSE);
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_LIGHTING);
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_CULL_FACE);
        projection(nullptr, -1, 1, -1, 1, 1, 1000, false);
    };
    auto Draw = [&](Vec3 position) {
        Put(reinterpret_cast<std::uintptr_t>(packet.data()) + 0x24, position);
        head = reinterpret_cast<std::uintptr_t>(node.data());
        billboards(renderObject.data(), list.data());
        reinterpret_cast<BOOL(WINAPI*)(HDC)>(*reinterpret_cast<void**>(swapSlot))(dc);
    };
    const Vec3 source{.6f, .3f, 10}, target{30, 15, 500};
    DepthFlags(reinterpret_cast<void*>(base + 0x5521), H2NativeCrosshair::DrawFlags(false));
    Clear();
    Draw(source);
    Check(published == 2, "old native sprite replayed to both eyes");
    const double oldLeft = RayX(0), oldRight = RayX(1);
    Check(std::fabs(oldLeft - oldRight) > .5,
          "actual original near-plane GEOMTEX reproduces excessive binocular double");
    auto position = source;
    Check(H2NativeCrosshair::PlaceReplayAtAim(laidOut, position, 10, target),
          "production GL depth correction");
    DepthFlags(reinterpret_cast<void*>(base + 0x5521), H2NativeCrosshair::DrawFlags(true));
    Clear();
    Draw(position);
    Check(published == 4, "corrected native sprite replayed to both eyes");
    const double left = RayX(0), right = RayX(1);
    Check(std::fabs(left - (30 + 3.2) / 500) < .004 && std::fabs(right - (30 - 3.2) / 500) < .004,
          "actual native GEOMTEX rays match physical five-metre target for both eyes");
    Check(std::fabs(left - right) < .02,
          "native crosshair disparity now agrees with real target instead of HUD depth");
    std::printf("H2 actual native GL crosshair stereo depth: %u checks PASS\n", checks);
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
}
