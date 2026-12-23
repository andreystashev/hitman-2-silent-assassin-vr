#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include "render/h2_renderer_backend.hpp"
#include "render/gl_stereo_math.hpp"
#include "game/player/native_camera_math.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

// Only maps the real DLL into this standalone fixture without DllMain or its
// game's imports, then resolves the four OpenGL imports the projection method
// actually uses. No game process is opened or modified.
bool ResolveProjectionImports(HMODULE image) {
    auto* base = reinterpret_cast<unsigned char*>(image);
    auto* nt =
        reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* table = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(
        base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    const auto opengl = GetModuleHandleW(L"opengl32.dll");
    if (!opengl)
        return false;
    unsigned seen = 0;
    for (; table->Name; ++table) {
        if (_stricmp(reinterpret_cast<char*>(base + table->Name), "OPENGL32.dll"))
            continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + table->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + table->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            const auto* name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
            const char* allowed[] = {"glMatrixMode", "glLoadIdentity", "glFrustum", "glOrtho",
                                     "glLoadMatrixf"};
            for (unsigned i = 0; i < 5; ++i)
                if (!std::strcmp(name, allowed[i])) {
                    const auto address = GetProcAddress(opengl, name);
                    if (!address)
                        return false;
                    DWORD old = 0;
                    if (!VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE,
                                        &old))
                        return false;
                    slots->u1.Function = reinterpret_cast<std::uintptr_t>(address);
                    DWORD ignored = 0;
                    VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &ignored);
                    seen |= 1u << i;
                }
        }
    }
    return seen == 31;
}
namespace {
using namespace NativeCameraMath;
Vec3 ViewVector(Vec3 vector, const Basis& eye) {
    return {Dot(vector, eye.right), Dot(vector, eye.up), Dot(vector, eye.forward)};
}
Vec3 MultiplyPoint(const float* matrix, Vec3 point) {
    return {matrix[0] * point.x + matrix[4] * point.y + matrix[8] * point.z + matrix[12],
            matrix[1] * point.x + matrix[5] * point.y + matrix[9] * point.z + matrix[13],
            matrix[2] * point.x + matrix[6] * point.y + matrix[10] * point.z + matrix[14]};
}
// glReadPixels is flipped into top-row-first BGRA before the host upload.
// Reconstruct the compositor's physical ray using the declared EyeFov values,
// rather than comparing only two matrices that can share the same mistake.
void HostRay(const float* matrix, Vec3 glView, const float* fov, float& x, float& y) {
    const float w = matrix[11] * glView.z;
    const float ndcX = (matrix[0] * glView.x + matrix[8] * glView.z) / w;
    const float ndcY = (matrix[5] * glView.y + matrix[9] * glView.z) / w;
    const float u = (ndcX + 1) * .5f, v = (1 - ndcY) * .5f;
    x = -fov[0] + u * (fov[0] + fov[1]);
    y = fov[2] - v * (fov[2] + fov[3]);
}
} // namespace
int main(int argc, char** argv) {
    assert(argc == 2);
    auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW k{};
    k.hInstance = instance;
    k.lpfnWndProc = DefWindowProcW;
    k.lpszClassName = L"H2NativeProjectionFixture";
    k.style = CS_OWNDC;
    assert(RegisterClassW(&k));
    const auto window = CreateWindowW(k.lpszClassName, L"H2 GL projection fixture", WS_POPUP, 0, 0, 64, 64,
                                      nullptr, nullptr, instance, nullptr);
    assert(window);
    const auto dc = GetDC(window);
    PIXELFORMATDESCRIPTOR fmt{};
    fmt.nSize = sizeof(fmt);
    fmt.nVersion = 1;
    fmt.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    fmt.iPixelType = PFD_TYPE_RGBA;
    fmt.cColorBits = 32;
    fmt.cDepthBits = 24;
    const int index = ChoosePixelFormat(dc, &fmt);
    assert(index && SetPixelFormat(dc, index, &fmt));
    const auto context = wglCreateContext(dc);
    assert(context && wglMakeCurrent(dc, context));
    const auto renderer = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    assert(renderer);
    assert(H2RendererBackend::VerifyOpenGL(renderer));
    assert(ResolveProjectionImports(renderer));
    using Projection = void(__thiscall*)(void*, float, float, float, float, float, float, bool);
    const auto projection = reinterpret_cast<Projection>(reinterpret_cast<std::uintptr_t>(renderer) +
                                                         H2RendererBackend::OpenGL.projection);
    const float l = -.8f, r = 1.2f, b = -.7f, t = 1.1f, n = 1.f, f = 1000.f;
    for (bool ortho : {false, true}) {
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        // H2's native function swaps its third/fourth arguments on the way
        // to OpenGL: test the actual inversion, not an assumed D3D mapping.
        if (ortho)
            glOrtho(l, r, t, b, n, f);
        else
            glFrustum(l, r, t, b, n, f);
        float expected[16]{}, actual[16]{};
        glGetFloatv(GL_PROJECTION_MATRIX, expected);
        projection(nullptr, l, r, b, t, n, f, ortho);
        glGetFloatv(GL_PROJECTION_MATRIX, actual);
        for (unsigned i = 0; i < 16; ++i)
            if (std::fabs(expected[i] - actual[i]) >= 1e-6f)
                std::fprintf(stderr, "ortho=%d index=%u expected=%g actual=%g\n", ortho, i, expected[i],
                             actual[i]);
        for (unsigned i = 0; i < 16; ++i)
            assert(std::fabs(expected[i] - actual[i]) < 1e-6f);
        if (!ortho) {
            const float fov[] = {-l / n, r / n, t / n, -b / n};
            float replay[16]{};
            assert(OpenGLStereoMath::ProjectionForNative(replay, fov, n, f, actual));
            for (unsigned i = 0; i < 16; ++i)
                if (i != 9)
                    assert(std::fabs(replay[i] - actual[i]) < 1e-6f);
            // The raw native function reverses the vertical extent and skew.
            // Headset FOV uses physical Up/Down rays, requiring its own skew
            // after the native modelview has independently reflected Y.
            assert(std::fabs(replay[9] + actual[9]) < 1e-6f);
        }
        assert(glGetError() == GL_NO_ERROR);
    }
    using Setter = void(__thiscall*)(void*, const CameraPose*, const Vec3*, float, float);
    const auto setter = reinterpret_cast<Setter>(reinterpret_cast<std::uintptr_t>(renderer) + 0x33f0);
    const CameraPose root{{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {}};
    const float declared[2][4] = {{.8f, 1.2f, .7f, 1.3f}, {1.1f, .9f, 1.2f, .8f}};
    unsigned rayChecks = 0, legacyMismatches = 0;
    for (float roll : {-1.1f, -.5f, 0.f, .5f, 1.1f})
        for (float pitch : {-.25f, 0.f, .3f})
            for (float overscan : {1.f, 1.18f}) {
                const Quat rotation = Multiply(Quat{std::sin(pitch * .5f), 0, 0, std::cos(pitch * .5f)},
                                               Quat{0, 0, std::sin(roll * .5f), std::cos(roll * .5f)});
                CameraPose eye;
                assert(Compose(root, rotation, {}, {}, 100, eye));
                const CameraPose draw{{ViewVector(root.basis.forward, eye.basis),
                                       ViewVector(root.basis.up, eye.basis),
                                       ViewVector(root.basis.right, eye.basis)},
                                      ViewVector(Subtract(root.position, eye.position), eye.basis)};
                setter(nullptr, &draw, &draw.position, 0.f, 0.f);
                float nativeView[16]{};
                glGetFloatv(GL_MODELVIEW_MATRIX, nativeView);
                projection(nullptr, -.5f, .5f, -.5f, .5f, 1, 1000, false);
                float nativeProjection[16]{};
                glGetFloatv(GL_PROJECTION_MATRIX, nativeProjection);
                for (unsigned side = 0; side < 2; ++side) {
                    float fov[4], other[4];
                    for (unsigned j = 0; j < 4; ++j) {
                        fov[j] = declared[side][j] * overscan;
                        other[j] = declared[1 - side][j] * overscan;
                    }
                    float world[16], screen[16], nvg[16];
                    assert(OpenGLStereoMath::ProjectionForNative(world, fov, 1, 1000, nativeProjection));
                    assert(OpenGLStereoMath::ScreenProjectionForNative(screen, fov, nativeProjection));
                    assert(OpenGLStereoMath::ScreenProjectionForNative(nvg, fov, nativeProjection, other));
                    for (float x : {-30.f, 0.f, 30.f})
                        for (float y : {-20.f, 0.f, 20.f}) {
                            const Vec3 point{x, y, 200}, physical = ViewVector(point, eye.basis),
                                                         view = MultiplyPoint(nativeView, point);
                            const float expectedX = physical.x / physical.z,
                                        expectedY = physical.y / physical.z;
                            for (const auto* matrix : {world, screen}) {
                                float actualX = 0, actualY = 0;
                                HostRay(matrix, view, fov, actualX, actualY);
                                assert(std::fabs(actualX - expectedX) < .00001f &&
                                       std::fabs(actualY - expectedY) < .00001f);
                                ++rayChecks;
                            }
                            float actualX = 0, actualY = 0;
                            HostRay(nvg, view, fov, actualX, actualY);
                            const float extentX = .25f * (fov[0] + fov[1] + other[0] + other[1]);
                            const float extentY = .25f * (fov[2] + fov[3] + other[2] + other[3]);
                            assert(std::fabs(actualX - expectedX * nativeProjection[0] * extentX) < .00001f &&
                                   std::fabs(actualY + expectedY * nativeProjection[5] * extentY) < .00001f);
                            ++rayChecks;
                            float legacy[16];
                            std::memcpy(legacy, world, sizeof legacy);
                            legacy[9] *= -1;
                            HostRay(legacy, view, fov, actualX, actualY);
                            legacyMismatches += std::fabs(actualY - expectedY) > .1f;
                        }
                }
            }
    assert(legacyMismatches > 0 && glGetError() == GL_NO_ERROR);
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    FreeLibrary(renderer);
    std::printf(
        "H2 actual GL setter/projection/host rays: %u checks PASS; legacy mirrored-skew failures=%u\n",
        rayChecks, legacyMismatches);
    return 0;
}
