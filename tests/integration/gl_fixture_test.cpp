#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include "render/gl_capture.hpp"
#include "render/gl_stereo_math.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {
unsigned published = 0, boundaries = 0;
bool unequalFov = false;
VRIPC::EyeMetadata eyes[2]{};
std::vector<unsigned char> pixels[2];
enum class FrameMode { Scene, Cinematic, Suspended, Scope };
FrameMode mode = FrameMode::Scene;
bool Prepare(OpenGLCapture::View& view) {
    view.scene = mode == FrameMode::Scene;
    view.rasterOnly = mode == FrameMode::Suspended;
    view.nearUnits = 1;
    for (unsigned i = 0; i < 2; ++i) {
        view.offsets[i][0] = i ? .032f : -.032f;
        auto& m = view.eyes[i];
        m.poseValid = view.scene                 ? VRIPC::kSceneFrame
                      : mode == FrameMode::Scope ? VRIPC::kScopeFrame
                                                 : VRIPC::kUiFrame;
        m.frameId = 20 + i;
        m.tick = 1234;
        m.headOrientation[3] = 1;
        for (float& side : m.fov)
            side = 1;
    }
    view.eyes[0].fov[0] = 1.15f;
    view.eyes[0].fov[1] = .85f;
    view.eyes[1].fov[0] = .85f;
    view.eyes[1].fov[1] = 1.15f;
    view.eyes[0].fov[2] = .85f;
    view.eyes[0].fov[3] = 1.15f;
    view.eyes[1].fov[2] = 1.1f;
    view.eyes[1].fov[3] = .9f;
    if (unequalFov) {
        view.eyes[0].fov[0] = 1.25f;
        view.eyes[0].fov[1] = .95f;
        view.eyes[1].fov[0] = .75f;
        view.eyes[1].fov[1] = 1.05f;
        view.eyes[0].fov[2] = .75f;
        view.eyes[0].fov[3] = 1.45f;
        view.eyes[1].fov[2] = 1.25f;
        view.eyes[1].fov[3] = .55f;
    }
    return true;
}
bool Publish(unsigned eye, const VRIPC::EyeMetadata& m, const unsigned char* bytes) {
    ++published;
    eyes[eye] = m;
    pixels[eye].assign(bytes, bytes + std::size_t(m.stride) * m.height);
    return true;
}
void Boundary() {
    ++boundaries;
}
void Log(const char* message) {
    std::puts(message);
}
double RedCenter(unsigned eye) {
    double xsum = 0, count = 0;
    const auto& m = eyes[eye];
    for (unsigned y = 0; y < m.height; ++y)
        for (unsigned x = 0; x < m.width; ++x) {
            const auto* p = pixels[eye].data() + y * m.stride + x * 4;
            if (p[2] > 200 && p[1] < 20 && p[0] < 20) {
                xsum += x;
                ++count;
            }
        }
    assert(count > 30);
    return xsum / count;
}
double SpriteCenter(unsigned eye, bool blue) {
    double xsum = 0, count = 0;
    const auto& m = eyes[eye];
    for (unsigned y = 0; y < m.height; ++y)
        for (unsigned x = 0; x < m.width; ++x) {
            const auto* p = pixels[eye].data() + y * m.stride + x * 4;
            if (blue ? (p[0] > 200 && p[1] < 20 && p[2] < 20) : (p[0] < 20 && p[1] > 200 && p[2] > 200)) {
                xsum += x + .5;
                ++count;
            }
        }
    assert(count > 20);
    return xsum / count;
}
double SpriteRay(unsigned eye) {
    const auto& m = eyes[eye];
    const auto& fov = m.fov;
    return (2 * SpriteCenter(eye, true) / m.width - 1) * (fov[0] + fov[1]) * .5 + (fov[1] - fov[0]) * .5;
}
double SpriteRayY(unsigned eye) {
    const auto& m = eyes[eye];
    double sum = 0, count = 0;
    for (unsigned y = 0; y < m.height; ++y)
        for (unsigned x = 0; x < m.width; ++x) {
            const auto* p = pixels[eye].data() + y * m.stride + x * 4;
            if (p[0] > 200 && p[1] < 20 && p[2] < 20) {
                sum += y + .5;
                ++count;
            }
        }
    assert(count > 20);
    const double v = sum / count / m.height;
    return m.fov[2] - v * (m.fov[2] + m.fov[3]);
}
} // namespace
int main(int argc, char** argv) {
    // Preserve native NVG extent while shifting its optical centre. Source
    // depth is independent of the world's near plane and negative native Y
    // projection must remain negative.
    const float nativeFov[] = {.5f, .5f, .5f, .5f}, leftFov[] = {1.15f, .85f, .9f, 1.1f},
                rightFov[] = {.85f, 1.15f, 1.1f, .9f};
    float native[16], mapped[16];
    assert(OpenGLStereoMath::Projection(native, nativeFov, .1f, 1000));
    native[5] *= -1;
    assert(OpenGLStereoMath::ScreenProjectionForNative(mapped, leftFov, native, rightFov));
    assert(mapped[0] == native[0] && mapped[5] == native[5] && mapped[10] == native[10] &&
           mapped[14] == native[14]);
    assert(std::fabs(mapped[8] + .15f) < .00001f && std::fabs(mapped[9] + .1f) < .00001f);
    assert(argc == 3);
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW klass{};
    klass.hInstance = instance;
    klass.lpfnWndProc = DefWindowProcW;
    klass.lpszClassName = L"H2GLOffscreenFixture";
    klass.style = CS_OWNDC;
    assert(RegisterClassW(&klass));
    const auto window = CreateWindowW(klass.lpszClassName, L"H2 isolated renderer fixture", WS_POPUP, 0, 0,
                                      320, 240, nullptr, nullptr, instance, nullptr);
    assert(window);
    const auto dc = GetDC(window);
    PIXELFORMATDESCRIPTOR fmt{};
    fmt.nSize = sizeof(fmt);
    fmt.nVersion = 1;
    fmt.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    fmt.iPixelType = PFD_TYPE_RGBA;
    fmt.cColorBits = 32;
    fmt.cDepthBits = 24;
    fmt.cStencilBits = 8;
    const int chosen = ChoosePixelFormat(dc, &fmt);
    assert(chosen && SetPixelFormat(dc, chosen, &fmt));
    const auto context = wglCreateContext(dc);
    assert(context && wglMakeCurrent(dc, context));
    using GetInterval = int(WINAPI*)();
    using SetInterval = BOOL(WINAPI*)(int);
    const auto getInterval = reinterpret_cast<GetInterval>(wglGetProcAddress("wglGetSwapIntervalEXT"));
    const auto setInterval = reinterpret_cast<SetInterval>(wglGetProcAddress("wglSwapIntervalEXT"));
    const auto validProc = [](auto p) {
        const auto value = reinterpret_cast<std::uintptr_t>(p);
        return value > 3 && value != ~std::uintptr_t(0);
    };
    const bool swapAvailable = validProc(getInterval) && validProc(setInterval);
    const int previousInterval = swapAvailable ? getInterval() : -1;
    // Exercise the production disable/restore policy only in this fixture's
    // private context. No game window or driver-wide setting is touched.
    const bool controlledSwap =
        swapAvailable && previousInterval >= 0 && setInterval(1) && getInterval() == 1;
    const auto renderer = LoadLibraryA(argv[1]), capture = LoadLibraryA(argv[2]);
    assert(renderer && capture);
    const auto draw = reinterpret_cast<void (*)(unsigned, unsigned)>(GetProcAddress(renderer, "DrawFixture"));
    const auto present = reinterpret_cast<BOOL (*)(HDC)>(GetProcAddress(renderer, "PresentFixture"));
    const auto reducedViewport = reinterpret_cast<void (*)(unsigned, unsigned)>(
        GetProcAddress(renderer, "DrawReducedViewportFixture"));
    const auto nativePanel = reinterpret_cast<void (*)(unsigned, unsigned, unsigned)>(
        GetProcAddress(renderer, "DrawNativePanelFixture"));
    const auto rasterPanel =
        reinterpret_cast<void (*)(unsigned, unsigned)>(GetProcAddress(renderer, "DrawRasterPanelFixture"));
    using Install = bool (*)(HMODULE, OpenGLCapture::Prepare, OpenGLCapture::Publish, OpenGLCapture::Boundary,
                             OpenGLCapture::Log);
    const auto install = reinterpret_cast<Install>(GetProcAddress(capture, "GLInstall"));
    const auto enable = reinterpret_cast<void (*)(bool)>(GetProcAddress(capture, "GLEnable"));
    const auto stats = reinterpret_cast<void (*)(OpenGLCapture::Stats*)>(GetProcAddress(capture, "GLStats"));
    const auto screenPass = reinterpret_cast<void (*)(bool)>(GetProcAddress(capture, "GLScreenPass"));
    const auto nativeScreen =
        reinterpret_cast<void (*)(bool)>(GetProcAddress(renderer, "SetFixtureNativeScreen"));
    const auto drawNativeEye = reinterpret_cast<void (*)(unsigned, unsigned, unsigned)>(
        GetProcAddress(renderer, "DrawNativeEyeFixture"));
    const auto beginNative =
        reinterpret_cast<bool (*)(const OpenGLCapture::View*)>(GetProcAddress(capture, "GLBeginNative"));
    const auto beginNativeRight = reinterpret_cast<bool (*)()>(GetProcAddress(capture, "GLBeginNativeRight"));
    const auto endNative = reinterpret_cast<bool (*)()>(GetProcAddress(capture, "GLEndNative"));
    assert(draw && present && reducedViewport && nativePanel && rasterPanel && install && enable && stats &&
           screenPass && nativeScreen);
    assert(drawNativeEye && beginNative && beginNativeRight && endNative);
    assert(!install(nullptr, Prepare, Publish, Boundary, Log));
    assert(install(renderer, Prepare, Publish, Boundary, Log));
    enable(true);
    // EXE calls remain untouched: only the imported renderer owns capture.
    glClear(GL_COLOR_BUFFER_BIT);
    assert(SwapBuffers(dc));
    assert(published == 0);
    draw(320, 240);
    assert(present(dc));
    assert(published == 2 && boundaries == 1);
    assert(eyes[0].frameId == 20 && eyes[1].frameId == 21 && eyes[0].tick == eyes[1].tick);
    assert(eyes[0].width == 320 && eyes[1].height == 240 && RedCenter(0) > RedCenter(1) + 5);
    assert(std::fabs(SpriteRay(0) - .18) < .01 && std::fabs(SpriteRay(1) - .18) < .01);
    assert(std::fabs(SpriteRay(0) - SpriteRay(1)) < .01);
    assert(std::fabs(SpriteRayY(0) - .12) < .02 && std::fabs(SpriteRayY(1) - .12) < .02);
    assert(std::fabs(SpriteRayY(0) - SpriteRayY(1)) < .02);
    assert(std::fabs(SpriteCenter(0, false) - 30) < 1 && std::fabs(SpriteCenter(1, false) - 30) < 1);
    OpenGLCapture::Stats state{};
    stats(&state);
    assert(state.pairs == 1 && state.replayed == 8 && state.screenDraws == 2);
    assert(state.swapControlAvailable == swapAvailable);
    if (swapAvailable)
        assert(state.swapIntervalAfter == getInterval());
    if (controlledSwap)
        assert(state.swapIntervalBefore == 1 && state.swapIntervalAfter == 0 &&
               state.swapIntervalChanges == 1 && state.swapIntervalFailures == 0);
    // The native NVG render lease classifies perspective draws as screen
    // overlays even when their original renderer retains depth testing.
    screenPass(true);
    nativeScreen(true);
    unequalFov = true;
    draw(320, 240);
    assert(present(dc));
    assert(published == 4 && boundaries == 2);
    assert(std::fabs(SpriteRay(0) - .36) < .01 && std::fabs(SpriteRay(1) - .36) < .01);
    assert(std::fabs(SpriteRay(0) - SpriteRay(1)) < .01);
    assert(std::fabs(SpriteRayY(0) - .24) < .02 && std::fabs(SpriteRayY(1) - .24) < .02);
    assert(std::fabs(SpriteRayY(0) - SpriteRayY(1)) < .02);
    assert(std::fabs(SpriteCenter(0, false) - SpriteCenter(1, false)) < 1);
    screenPass(false);
    nativeScreen(false);
    unequalFov = false;
    // The native conversation takes ownership after scene draws have already
    // occurred. It must replace the cached scene, then keep updating each
    // frame even though the actual cinema viewport is letterboxed.
    draw(320, 240);
    mode = FrameMode::Cinematic;
    nativePanel(320, 240, 0);
    assert(present(dc));
    assert(published == 6);
    assert(eyes[0].poseValid == VRIPC::kUiFrame && eyes[1].frameId == eyes[0].frameId &&
           pixels[0] == pixels[1]);
    assert(pixels[0][2] > 150 && pixels[0][1] < 20);
    const auto firstPanel = eyes[0].frameId;
    nativePanel(320, 240, 1);
    assert(present(dc));
    assert(published == 8 && eyes[0].frameId > firstPanel);
    assert(pixels[0][1] > 150 && pixels[0][2] < 20 && pixels[0] == pixels[1]);
    mode = FrameMode::Scope;
    nativePanel(320, 240, 0);
    assert(present(dc));
    assert(published == 10 && eyes[0].poseValid == VRIPC::kScopeFrame);
    mode = FrameMode::Suspended;
    nativePanel(320, 240, 1);
    assert(present(dc));
    assert(published == 10);
    // A genuine complete raster loading image is allowed; another 3D native
    // frame during a short gameplay/transition lease cannot masquerade as it.
    rasterPanel(320, 240);
    assert(present(dc));
    assert(published == 12 && eyes[0].poseValid == VRIPC::kUiFrame && pixels[0][0] > 250);
    mode = FrameMode::Scene;
    draw(320, 240);
    assert(present(dc));
    assert(published == 14 && eyes[0].poseValid == VRIPC::kSceneFrame);
    assert(std::fabs(SpriteRay(0) - SpriteRay(1)) < .01);
    stats(&state);
    assert(state.panelOverrides == 1 && state.panels == 4 && state.emptyPanelsSkipped >= 1);
    const auto leftBefore = pixels[0], rightBefore = pixels[1];
    const auto replayedBefore = state.replayed, rejectedBefore = state.rejected;
    draw(320, 240);
    reducedViewport(320, 240);
    GLint viewport[4]{};
    glGetIntegerv(GL_VIEWPORT, viewport);
    assert(viewport[0] == 10 && viewport[1] == 15 && viewport[2] == 160 && viewport[3] == 120);
    GLfloat color[4]{};
    glGetFloatv(GL_CURRENT_COLOR, color);
    assert(color[0] == 0 && color[1] == 1 && color[2] == 1);
    unsigned char desktop[4]{};
    glReadBuffer(GL_BACK);
    glReadPixels(90, 60, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, desktop);
    assert(desktop[0] > 250 && desktop[1] < 5 && desktop[2] > 250);
    assert(present(dc));
    assert(published == 16 && pixels[0] == leftBefore && pixels[1] == rightBefore);
    stats(&state);
    assert(state.replayed == replayedBefore + 8 && state.rejected >= rejectedBefore + 2);
    // The two native draws update the default framebuffer once per eye. Only
    // the completed pair can enter the transport or advance the game boundary.
    OpenGLCapture::View nativeView;
    assert(Prepare(nativeView));
    const auto nativeStart = boundaries;
    assert(beginNative(&nativeView));
    drawNativeEye(320, 240, 0);
    glGetFloatv(GL_PROJECTION_MATRIX, mapped);
    assert(std::fabs(mapped[8] + .15f) < .01f);
    assert(present(dc) && published == 16 && boundaries == nativeStart && beginNativeRight());
    drawNativeEye(320, 240, 1);
    glGetFloatv(GL_PROJECTION_MATRIX, mapped);
    assert(std::fabs(mapped[8] - .15f) < .01f);
    assert(present(dc) && endNative() && published == 18 && boundaries == nativeStart + 1);
    assert(pixels[0][2] > 250 && pixels[0][1] < 5 && pixels[1][1] > 250 && pixels[1][2] < 5);
    // A missing right-eye lens keeps the previous pair and permits replay to recover.
    assert(beginNative(&nativeView));
    drawNativeEye(320, 240, 0);
    assert(present(dc) && beginNativeRight());
    rasterPanel(320, 240);
    assert(present(dc) && !endNative() && published == 18 && boundaries == nativeStart + 2);
    draw(320, 240);
    assert(present(dc) && published == 20 && pixels[0] == leftBefore && pixels[1] == rightBefore);
    stats(&state);
    assert(state.nativePairs == 1 && state.nativeFallbacks == 1);
    enable(false);
    draw(320, 240);
    assert(present(dc));
    assert(published == 20);
    stats(&state);
    if (controlledSwap)
        assert(state.swapIntervalBefore == 0 && state.swapIntervalAfter == 1 &&
               state.swapIntervalChanges == 2 && state.swapIntervalFailures == 0);
    std::printf("OpenGL swap control: available=%u controlled=%u restored=%d changes=%llu failures=%llu\n",
                swapAvailable ? 1u : 0u, controlledSwap ? 1u : 0u, state.swapIntervalAfter,
                static_cast<unsigned long long>(state.swapIntervalChanges),
                static_cast<unsigned long long>(state.swapIntervalFailures));
    if (swapAvailable && previousInterval >= 0)
        assert(setInterval(previousInterval));
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    std::puts("H2 OpenGL native pair, incomplete pair recovery and renderer replay fixture PASS");
    return 0;
}
