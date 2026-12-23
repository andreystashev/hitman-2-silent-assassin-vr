// Runs the actual GL palette callbacks on private H2-layout memory. The GL
// state queries are isolated observations; no game, window or context is used.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include "game/player/native_camera.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace Fixture {
using namespace NativeCameraMath;
unsigned checks = 0;
bool ready = true, depth = true, stencil = false, polygon = false;
long context = VRIPC::kInputGame;
GLint buffer = GL_BACK, width = 1920, height = 1080;
NativeCamera::Frame frame;
float modelview[16] = {1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0, 0, 168, 0, 1};
float projection[16] = {1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1.002f, -1, 0, 0, -1, 0};
void Check(bool value, const char* why) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
HGLRC Context() {
    return reinterpret_cast<HGLRC>(1);
}
HDC DC() {
    return reinterpret_cast<HDC>(1);
}
HWND Window(HDC) {
    return reinterpret_cast<HWND>(1);
}
BOOL Client(HWND, RECT* rect) {
    *rect = {0, 0, 1920, 1080};
    return TRUE;
}
void Integer(GLenum kind, GLint* out) {
    if (kind == GL_DRAW_BUFFER)
        *out = buffer;
    else if (kind == GL_VIEWPORT) {
        out[0] = out[1] = 0;
        out[2] = width;
        out[3] = height;
    }
}
void Boolean(GLenum, GLboolean* out) {
    for (unsigned i = 0; i < 4; ++i)
        out[i] = GL_TRUE;
}
void Float(GLenum kind, GLfloat* out) {
    std::memcpy(out, kind == GL_PROJECTION_MATRIX ? projection : modelview, 16 * sizeof(float));
}
GLboolean Enabled(GLenum kind) {
    return (kind == GL_DEPTH_TEST            ? depth
            : kind == GL_STENCIL_TEST        ? stencil
            : kind == GL_POLYGON_OFFSET_FILL ? polygon
                                             : false)
               ? GL_TRUE
               : GL_FALSE;
}
} // namespace Fixture
#define wglGetCurrentContext Fixture::Context
#define wglGetCurrentDC Fixture::DC
#define WindowFromDC Fixture::Window
#define GetClientRect Fixture::Client
#define glGetIntegerv Fixture::Integer
#define glGetBooleanv Fixture::Boolean
#define glGetFloatv Fixture::Float
#define glIsEnabled Fixture::Enabled
#include "game/player/native_skin.cpp"

namespace NativeGrip {
float UnitsPerMetre() {
    return 100.f;
}
} // namespace NativeGrip
namespace NativeWorldItems {
unsigned SupplyGripMask() {
    return 0;
}
} // namespace NativeWorldItems
#undef wglGetCurrentContext
#undef wglGetCurrentDC
#undef WindowFromDC
#undef GetClientRect
#undef glGetIntegerv
#undef glGetBooleanv
#undef glGetFloatv
#undef glIsEnabled
namespace NativeCamera {
Frame CurrentFrame() {
    return Fixture::frame;
}
long InputContext() {
    return Fixture::context;
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return Fixture::ready;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_DisableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_QueueEnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_QueueDisableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_ApplyQueued() {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
namespace Fixture {
template <class T> void Put(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
} // namespace Fixture
int main() {
    using namespace Fixture;
    using NativeHeadSkinMath::Matrix;
    const auto allocation = VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Check(allocation != nullptr, "private engine layout allocation");
    image = reinterpret_cast<std::uintptr_t>(allocation);
    installed = true;
    const auto player = image + 0x10000, base = image + 0x14000, system = image + 0x18000,
               render = image + 0x1c000, scene = image + 0x20000;
    const auto resources = image + 0x30000, cache = image + 0x40000, draw = image + 0x44000,
               node = image + 0x48000, bones = image + 0x50000, data = image + 0x54000;
    constexpr unsigned boneCount = 7;
    const auto mesh = resources + 0x100;
    Put(image + 0x2a8c64, system);
    Put(system + 0x170c, scene);
    Put(system + 0x18a0, render);
    Put(render + 0x20, resources);
    Put(player, image + 0x258b60);
    Put(player + 8, base);
    Put(player + 0x11f0, 1u);
    Put(base, CameraPose{});
    Put(base + 0x54, player);
    Put(base + 0x68, 0x100u);
    Put(mesh + 0x84, boneCount);
    Put(mesh + 0x98, 0x1000u);
    Put(mesh + 0x90, 0x2000u);
    Put(mesh + 0x9c, 0x3000u);
    const char* names[] = {"GROUND", "SPINE_1", "NECK", "HEAD", "LEFT_EYE", "LEFT_HAND", "RIGHT_HAND"};
    const unsigned parents[] = {0, 0, 1, 2, 3, 1, 1};
    const Vec3 positions[] = {{},           {0, 120, 0},    {0, 150, 0},    {0, 157, 0},
                              {0, 168, -8}, {20, 130, -30}, {-20, 130, -30}};
    std::array<Matrix, boneCount> original{};
    for (unsigned i = 0; i < boneCount; ++i) {
        H2Skeleton::Definition definition{};
        definition.parent = parents[i];
        std::strcpy(definition.name, names[i]);
        Put(resources + 0x1000 + i * 48, definition);
        CameraPose pose;
        pose.position = positions[i];
        Put(resources + 0x2000 + i * 48, pose);
        Put(bones + i * 48, pose);
        original[i].values[0] = original[i].values[5] = original[i].values[10] = 1;
        Put(data + i * 48, original[i]);
    }
    Put(cache, base);
    Put(cache + 0x18, bones);
    Put(draw + 0x50, data);
    Put(draw + 0x40, 0x100u);
    Put(node + 4, draw);
    Put(mesh + 0xa0, 1u);
    Put(mesh + 0xa4, 0x4000u);
    const H2GLSkinPalette::Segment segment{boneCount * 12, 0};
    Put(resources + 0x4000, segment);
    std::array<std::uint32_t, 8> observedSaved{};
    observedSaved[7] = cache;
    observedSaved[1] = draw;
    observedSaved[2] = scene;
    std::array<unsigned char, 2048> savedBytes{};
    auto* saved = reinterpret_cast<std::uint32_t*>(savedBytes.data());
    saved[0] = mesh;
    const auto stack = reinterpret_cast<std::uintptr_t>(saved) + 36;
    Put(stack + 0x14, node);
    Put(stack + 0x24, resources);
    frame.cameraApplied = true;
    frame.eyePose.position = {0, 168, 0};
    frame.pair = 1;
    const auto run = [&](bool expected) {
        std::memcpy(reinterpret_cast<void*>(stack + 0x88), original.data(), sizeof original);
        H2GLSkinObserve(observedSaved.data());
        const auto before = applied.load();
        H2GLSkinFilter(saved);
        Check(applied.load() == before + unsigned(expected),
              "the actual GL callbacks apply only to the proven normal player view");
        const auto* result = reinterpret_cast<const Matrix*>(stack + 0x88);
        constexpr float collarTarget = 148.2f;
        for (unsigned i = 0; i < boneCount; ++i) {
            if (expected && (i == 3 || i == 4))
                Check(result[i].values[0] == 0 && result[i].values[5] == 0 && result[i].values[10] == 0 &&
                          std::fabs(result[i].values[7] - collarTarget) < .001f,
                      "normal first person masks head and eyes at the collar target");
            else
                Check(!std::memcmp(&result[i], &original[i], sizeof(Matrix)),
                      "the standing neck, body and arm palette words remain byte-identical");
        }
        Check(!std::memcmp(reinterpret_cast<void*>(data), original.data(), sizeof original),
              "shared native palette remains untouched");
    };
    run(true);
    frame.eye = 1;
    run(true);
    frame.eye = 0;
    // A pass with the formerly assumed +Y modelview is not this native view.
    modelview[5] = 1;
    modelview[13] = -168;
    run(false);
    modelview[5] = -1;
    modelview[13] = 168;
    modelview[12] = 1;
    run(false);
    modelview[12] = 0;
    buffer = GL_FRONT;
    run(false);
    buffer = GL_BACK;
    depth = false;
    run(false);
    depth = true;
    stencil = true;
    run(false);
    stencil = false;
    polygon = true;
    run(false);
    polygon = false;
    width = 960;
    run(false);
    width = 1920;
    Put(player + 0x11e0, std::uint8_t(1));
    run(false);
    Put(player + 0x11e0, std::uint8_t(0));
    Put(player + 0x11f0, 3u);
    run(false);
    Put(player + 0x11f0, 1u);
    ready = false;
    run(false);
    ready = true;
    context = VRIPC::kInputMenu;
    run(false);
    context = VRIPC::kInputGame;
    frame.cameraApplied = false;
    run(false);
    frame.cameraApplied = true;
    Check(matched.load() == 2 && rejected.load() == 0,
          "normal views reach the complete segment filter without rejecting valid skin data");
    VirtualFree(allocation, 0, MEM_RELEASE);
    std::printf("H2 production OpenGL head palette filter: %u checks PASS\n", checks);
}
