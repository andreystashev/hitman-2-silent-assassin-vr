#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include "gl_capture.hpp"
#include "gl_stereo_math.hpp"
#include "gl_pixel_transform.hpp"
#include "gl_swap_control.hpp"
#include "gl_replay_scope.hpp"
#include <atomic>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>
#include <limits>
#include <new>

namespace OpenGLCapture {
namespace {
int (*cartridgeStripFilter)(int, bool) = nullptr;
bool (*opaqueAmmoDraw)() = nullptr;
constexpr GLenum FBO = 0x8D40, FBOBinding = 0x8CA6, RBO = 0x8D41, RBOBinding = 0x8CA7;
constexpr GLenum ReadFBO = 0x8CA8, DrawFBO = 0x8CA9;
constexpr GLenum Color = 0x8CE0, DepthStencil = 0x821A, Complete = 0x8CD5;
using Gen = void(APIENTRY*)(GLsizei, GLuint*);
using Delete = void(APIENTRY*)(GLsizei, const GLuint*);
using Bind = void(APIENTRY*)(GLenum, GLuint);
using Storage = void(APIENTRY*)(GLenum, GLenum, GLsizei, GLsizei);
using Attach = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint);
using Check = GLenum(APIENTRY*)(GLenum);
using Blit = void(APIENTRY*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
Gen genFbo = nullptr, genRbo = nullptr;
Delete deleteFbo = nullptr, deleteRbo = nullptr;
Bind bindFbo = nullptr, bindRbo = nullptr;
Storage storage = nullptr;
Attach attach = nullptr;
Check check = nullptr;
Blit blit = nullptr;
Prepare prepare = nullptr;
Publish publish = nullptr;
Boundary boundary = nullptr;
Log logger = nullptr;
ScreenPass nativeScreenPass = nullptr;
ScreenPass nativeMainCamera = nullptr;
ScreenPass nativeInventoryCamera = nullptr;
std::uintptr_t swapFinishReturn = 0;
bool nativeImports = false;
PublishPair publishPair = nullptr;
PublishGPU publishGPU = nullptr;
std::atomic<bool> installed{false}, enabled{false}, hasContext{false}, hasFbo{false};
std::atomic<bool> disableVSync{true};
using GetInterval = int(WINAPI*)();
using SetInterval = BOOL(WINAPI*)(int);
GetInterval getInterval = nullptr;
SetInterval setInterval = nullptr;
SwapControl::Policy swapPolicy;
std::atomic<bool> swapControlAvailable{false};
std::atomic<int> swapIntervalBefore{-1}, swapIntervalAfter{-1};
std::atomic<std::uint64_t> swapIntervalChanges{0}, swapIntervalFailures{0};
std::atomic<std::uint64_t> presents{0}, draws{0}, replayed{0}, pairs{0}, panels{0}, rejected{0}, failures{0};
std::atomic<std::uint64_t> worldDraws{0}, screenDraws{0}, panelOverrides{0};
std::atomic<std::uint64_t> nativeScreenDraws{0};
std::atomic<std::uint64_t> nativePairs{0}, nativeFallbacks{0};
std::atomic<std::uint64_t> rasterDraws{0}, frontPanels{0}, emptyPanelsSkipped{0}, originalDraws{0};
std::atomic<std::uint64_t> panelPixelHash{0}, panelPixelChanges{0};
std::atomic<unsigned> panelReadBuffer{0};
NativePerf::Metric captureTime, readbackTime, pixelTransformTime, callbackTime, replayTime, presentTime,
    frameInterval, gameTime, originalDrawTime;
std::uint64_t previousPresent = 0, previousFrameEnd = 0, panelSerial = 0;
HDC clientDC = nullptr;
RECT clientRect{};
std::uint64_t captureReadTicks = 0, captureTransformTicks = 0, captureCallbackTicks = 0;
struct Accumulate {
    std::uint64_t& total;
    std::uint64_t start = NativePerf::Now();
    explicit Accumulate(std::uint64_t& value) : total(value) {}
    ~Accumulate() { total += NativePerf::Now() - start; }
};
struct CaptureSample {
    std::uint64_t start = NativePerf::Now();
    CaptureSample() { captureReadTicks = captureTransformTicks = captureCallbackTicks = 0; }
    ~CaptureSample() {
        captureTime.Add(NativePerf::Microseconds(NativePerf::Now() - start));
        readbackTime.Add(NativePerf::Microseconds(captureReadTicks));
        pixelTransformTime.Add(NativePerf::Microseconds(captureTransformTicks));
        callbackTime.Add(NativePerf::Microseconds(captureCallbackTicks));
    }
};
bool SendFrame(unsigned eye, const VRIPC::EyeMetadata& metadata, const std::uint8_t* data) {
    Accumulate measure(captureCallbackTicks);
    return publish(eye, metadata, data);
}
std::atomic<bool> gammaLoaded{false};
OpenGLPixelTransform::Gamma gamma;
SRWLOCK gammaLock = SRWLOCK_INIT;
std::atomic<unsigned> width{0}, height{0};
HGLRC context = nullptr;
DWORD renderThread = 0;
GLuint framebuffers[2]{}, colors[2]{}, depths[2]{};
unsigned targetWidth = 0, targetHeight = 0;
View view{};
bool viewReady = false, sceneDrawn = false, frameFailed = false;
struct NativePair {
    View view;
    HDC dc = nullptr;
    bool rightEye = false, projected = false, leftReady = false, rightReady = false, presented = false,
         boundary = false;
};
thread_local NativePair nativePair;
GLuint immediateList = 0;
bool recording = false;
std::vector<std::uint8_t> raw, pixels, leftPixels;
void ResourceFailure(unsigned code, unsigned w, unsigned h, const char* reason, unsigned detail = 0) {
    ++failures;
    // Failed target creation can be retried by every world draw. Keep its
    // actual dimensions and driver result visible without flooding the log.
    static unsigned lastCode = 0, lastWidth = 0, lastHeight = 0, lastDetail = 0;
    if (logger && (code != lastCode || w != lastWidth || h != lastHeight || detail != lastDetail)) {
        char message[320];
        std::snprintf(message, sizeof(message),
                      "OpenGL capture %u x %u: %s (0x%x); no resolution override was applied.", w, h, reason,
                      detail);
        logger(message);
        lastCode = code;
        lastWidth = w;
        lastHeight = h;
        lastDetail = detail;
    }
}
// A native loading/movie update can draw GL_FRONT and flush without swapping.
// Track what received actual content rather than whichever draw buffer the
// game restores before presentation. Clear-only loading iterations retain the
// last complete XR panel instead of alternating it with an empty backbuffer.
struct Content {
    bool drawn = false, raster = false, fullRaster = false, world = false;
};
Content frontContent{}, backContent{};
GLenum lastContentBuffer = GL_BACK;

unsigned BufferMask(GLenum buffer) {
    switch (buffer) {
    case GL_FRONT:
    case GL_FRONT_LEFT:
    case GL_FRONT_RIGHT:
        return 1;
    case GL_BACK:
    case GL_BACK_LEFT:
    case GL_BACK_RIGHT:
        return 2;
    case GL_FRONT_AND_BACK:
        return 3;
    default:
        return 0;
    }
}

template <class T> bool Resolve(T& fn, const char* name) {
    const auto p = wglGetProcAddress(name);
    const auto value = reinterpret_cast<std::uintptr_t>(p);
    if (!p || value <= 3 || value == ~std::uintptr_t(0))
        return false;
    fn = reinterpret_cast<T>(p);
    return true;
}
// All state touched by capture is restored on the same current context.
struct Scope {
    GLint framebuffer = 0, renderbuffer = 0, matrixMode = 0;
    Scope() {
        glGetIntegerv(FBOBinding, &framebuffer);
        glGetIntegerv(RBOBinding, &renderbuffer);
        glGetIntegerv(GL_MATRIX_MODE, &matrixMode);
        glPushAttrib(GL_ALL_ATTRIB_BITS);
        glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        glMatrixMode(GL_PROJECTION);
        glPushMatrix();
        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
    }
    ~Scope() {
        glMatrixMode(GL_MODELVIEW);
        glPopMatrix();
        glMatrixMode(GL_PROJECTION);
        glPopMatrix();
        bindFbo(FBO, framebuffer);
        bindRbo(RBO, renderbuffer);
        glPopClientAttrib();
        glPopAttrib();
        glMatrixMode(matrixMode);
    }
};
bool Context() {
    const auto current = wglGetCurrentContext();
    if (!current)
        return false;
    if (current == context)
        return GetCurrentThreadId() == renderThread;
    // Context names are not portable. Never delete old-context names in a new
    // namespace. The driver frees them with the old game context.
    context = current;
    renderThread = GetCurrentThreadId();
    hasContext = true;
    hasFbo = false;
    if (!gammaLoaded) {
        std::uint16_t ramp[3][256]{};
        if (GetDeviceGammaRamp(wglGetCurrentDC(), ramp)) {
            AcquireSRWLockExclusive(&gammaLock);
            gamma.Set(&ramp[0][0]);
            gammaLoaded = true;
            ReleaseSRWLockExclusive(&gammaLock);
        }
    }
    getInterval = nullptr;
    setInterval = nullptr;
    Resolve(getInterval, "wglGetSwapIntervalEXT");
    Resolve(setInterval, "wglSwapIntervalEXT");
    blit = nullptr;
    Resolve(blit, "glBlitFramebuffer");
    std::memset(framebuffers, 0, sizeof(framebuffers));
    std::memset(colors, 0, sizeof(colors));
    std::memset(depths, 0, sizeof(depths));
    targetWidth = targetHeight = 0;
    viewReady = sceneDrawn = recording = false;
    immediateList = 0;
    frontContent = {};
    backContent = {};
    previousPresent = previousFrameEnd = 0;
    clientDC = nullptr;
    const bool ok = Resolve(genFbo, "glGenFramebuffers") && Resolve(deleteFbo, "glDeleteFramebuffers") &&
                    Resolve(bindFbo, "glBindFramebuffer") && Resolve(genRbo, "glGenRenderbuffers") &&
                    Resolve(deleteRbo, "glDeleteRenderbuffers") && Resolve(bindRbo, "glBindRenderbuffer") &&
                    Resolve(storage, "glRenderbufferStorage") &&
                    Resolve(attach, "glFramebufferRenderbuffer") &&
                    Resolve(check, "glCheckFramebufferStatus");
    if (logger) {
        char message[256];
        std::snprintf(message, sizeof(message), "Native OpenGL context: %s; FBO entry points %s.",
                      glGetString(GL_VERSION), ok ? "available" : "unavailable");
        logger(message);
    }
    if (!ok) {
        bindFbo = nullptr;
        return false;
    }
    return true;
}
bool Targets(unsigned w, unsigned h) {
    std::size_t bytes = 0;
    if (!VRIPC::ImageBytes(w, h, w * 4, bytes)) {
        ResourceFailure(1, w, h, "outside the shared-frame capacity");
        return false;
    }
    if (targetWidth == w && targetHeight == h && hasFbo)
        return true;
    GLint maximum = 0;
    glGetIntegerv(0x84E8, &maximum);
    if (maximum <= 0 || w > static_cast<unsigned>(maximum) || h > static_cast<unsigned>(maximum)) {
        ResourceFailure(2, w, h, "exceeds GL_MAX_RENDERBUFFER_SIZE", static_cast<unsigned>(maximum));
        return false;
    }
    Scope saved;
    deleteFbo(2, framebuffers);
    deleteRbo(2, colors);
    deleteRbo(2, depths);
    hasFbo = false;
    targetWidth = targetHeight = 0;
    genFbo(2, framebuffers);
    genRbo(2, colors);
    genRbo(2, depths);
    for (unsigned eye = 0; eye < 2; ++eye) {
        bindFbo(FBO, framebuffers[eye]);
        bindRbo(RBO, colors[eye]);
        storage(RBO, 0x8058, w, h);
        attach(FBO, Color, RBO, colors[eye]);
        bindRbo(RBO, depths[eye]);
        storage(RBO, 0x88F0, w, h);
        attach(FBO, DepthStencil, RBO, depths[eye]);
        glDrawBuffer(Color);
        glReadBuffer(Color);
        const auto status = check(FBO);
        if (status != Complete) {
            ResourceFailure(4, w, h, "eye framebuffer allocation is incomplete", status);
            return false;
        }
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glStencilMask(~0u);
        glClearColor(0, 0, 0, 1);
        glClearDepth(1);
        glClearStencil(0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    }
    targetWidth = w;
    targetHeight = h;
    width = w;
    height = h;
    hasFbo = true;
    return true;
}
bool DefaultTarget() {
    GLint current = 0;
    glGetIntegerv(FBOBinding, &current);
    return current == 0;
}
bool Ready() {
    return enabled && Context() && bindFbo && DefaultTarget();
}
bool FullViewport(unsigned* w = nullptr, unsigned* h = nullptr, bool countRejected = true) {
    GLint viewport[4]{};
    glGetIntegerv(GL_VIEWPORT, viewport);
    // Reduced viewports belong to shadow/mirror passes, not the main camera.
    const auto dc = wglGetCurrentDC();
    if (dc != clientDC) {
        clientDC = nullptr;
        if (GetClientRect(WindowFromDC(dc), &clientRect))
            clientDC = dc;
    }
    if (!clientDC || viewport[0] || viewport[1] || viewport[2] != clientRect.right ||
        viewport[3] != clientRect.bottom) {
        if (countRejected)
            ++rejected;
        return false;
    }
    if (w)
        *w = viewport[2];
    if (h)
        *h = viewport[3];
    return true;
}
void MarkContent(bool raster, bool fullRaster, bool world) {
    GLint buffer = GL_BACK;
    glGetIntegerv(GL_DRAW_BUFFER, &buffer);
    const auto mask = BufferMask(buffer);
    for (auto* content : {(mask & 1) ? &frontContent : nullptr, (mask & 2) ? &backContent : nullptr})
        if (content) {
            content->drawn = true;
            content->raster |= raster;
            content->fullRaster |= fullRaster;
            content->world |= world;
        }
    if (mask)
        lastContentBuffer = (mask & 2) ? GL_BACK : GL_FRONT;
}
void ContentDrawn(bool raster = false, bool fullRaster = false) {
    if (!Ready())
        return;
    // Native world geometry still belongs to the gameplay frame when camera
    // preparation fails. Replay's sceneDrawn flag alone cannot prove this.
    bool world = false;
    if (!raster && glIsEnabled(GL_DEPTH_TEST) && FullViewport(nullptr, nullptr, false)) {
        float projection[16];
        glGetFloatv(GL_PROJECTION_MATRIX, projection);
        world = OpenGLStereoMath::Classify(projection, true, nativeScreenPass && nativeScreenPass()) ==
                OpenGLStereoMath::Pass::World;
    }
    MarkContent(raster, fullRaster, world);
}
bool FullRaster(GLsizei w, GLsizei h) {
    RECT client{};
    if (!GetClientRect(WindowFromDC(wglGetCurrentDC()), &client) || client.right <= 0 || client.bottom <= 0)
        return false;
    GLfloat position[4]{}, zoomX = 0, zoomY = 0;
    glGetFloatv(GL_CURRENT_RASTER_POSITION, position);
    glGetFloatv(GL_ZOOM_X, &zoomX);
    glGetFloatv(GL_ZOOM_Y, &zoomY);
    const float endX = position[0] + w * zoomX, endY = position[1] + h * zoomY;
    if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(endX) ||
        !std::isfinite(endY))
        return false;
    constexpr float epsilon = .001f;
    if (std::fmin(position[0], endX) > epsilon || std::fmin(position[1], endY) > epsilon ||
        std::fmax(position[0], endX) < client.right - epsilon ||
        std::fmax(position[1], endY) < client.bottom - epsilon)
        return false;
    if (glIsEnabled(GL_SCISSOR_TEST)) {
        GLint box[4]{};
        glGetIntegerv(GL_SCISSOR_BOX, box);
        if (box[0] > 0 || box[1] > 0 || double(box[0]) + box[2] < client.right ||
            double(box[1]) + box[3] < client.bottom)
            return false;
    }
    return true;
}
bool RasterPanel(const Content& content) {
    return !sceneDrawn && !content.world && content.fullRaster;
}
bool PrepareScene(unsigned w, unsigned h) {
    if (viewReady)
        return view.scene && !frameFailed;
    View next{};
    if (!prepare(next) || !next.scene)
        return false;
    if (!Targets(w, h)) {
        frameFailed = true;
        return false;
    }
    view = next;
    viewReady = true;
    return true;
}
bool PrepareScene() {
    unsigned w = 0, h = 0;
    return FullViewport(&w, &h) && PrepareScene(w, h);
}
template <class Draw> void Replay(Draw draw, bool contentDrawn = true) {
    if (!Ready())
        return;
    NativePerf::Measure replayMeasure(replayTime);
    float projection[16], modelview[16];
    glGetFloatv(GL_PROJECTION_MATRIX, projection);
    const bool depthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    unsigned w = 0, h = 0;
    const bool fullViewport = FullViewport(&w, &h, false);
    // Content provenance and stereo replay observe the same completed native
    // draw. Share its GL queries rather than asking the driver for the same
    // framebuffer, viewport, projection and depth state twice per primitive.
    // Record native content before camera preparation, including when that
    // preparation fails, so a world frame cannot become a loading panel.
    bool nativeScreen = false, screenKnown = false;
    if (contentDrawn) {
        bool world = false;
        if (depthTest && fullViewport) {
            nativeScreen = nativeScreenPass && nativeScreenPass();
            screenKnown = true;
            world =
                OpenGLStereoMath::Classify(projection, true, nativeScreen) == OpenGLStereoMath::Pass::World;
        }
        MarkContent(false, false, world);
    }
    if (!fullViewport) {
        ++rejected;
        return;
    }
    if (!PrepareScene(w, h))
        return;
    if (!screenKnown)
        nativeScreen = nativeScreenPass && nativeScreenPass();
    const auto pass = OpenGLStereoMath::Classify(projection, depthTest, nativeScreen);
    glGetFloatv(GL_MODELVIEW_MATRIX, modelview);
    OpenGLReplayState::Scope saved(bindFbo, projection, modelview);
    const float farPlane = std::fabs(projection[10] + 1.f) < 1e-6f ? std::numeric_limits<float>::infinity()
                                                                   : projection[14] / (projection[10] + 1.f);
    static bool projectionLogged = false;
    if (!projectionLogged && logger) {
        projectionLogged = true;
        char message[256];
        std::snprintf(message, sizeof(message), "OpenGL projection: x=%g y=%g z=%g w=%g depth=%g far=%g.",
                      projection[0], projection[5], projection[10], projection[11], projection[14], farPlane);
        logger(message);
    }
    for (unsigned eye = 0; eye < 2; ++eye) {
        bindFbo(FBO, framebuffers[eye]);
        if (pass == OpenGLStereoMath::Pass::World) {
            float p[16];
            if (!OpenGLStereoMath::ProjectionForNative(p, view.eyes[eye].fov, view.nearUnits, farPlane,
                                                       projection)) {
                frameFailed = true;
                ++rejected;
                return;
            }
            // Native modelview reflects Y. Only vertical scale follows that
            // sign; the optical-centre skew remains the declared headset FOV.
            const float ySign = projection[5] < 0 ? -1.f : 1.f;
            glMatrixMode(GL_PROJECTION);
            glLoadMatrixf(p);
            const float t[]{-view.offsets[eye][0] * view.unitsPerMetre,
                            -ySign * view.offsets[eye][1] * view.unitsPerMetre,
                            -view.offsets[eye][2] * view.unitsPerMetre};
            float shifted[16];
            for (unsigned column = 0; column < 16; column += 4) {
                const float w = modelview[column + 3];
                for (unsigned row = 0; row < 3; ++row)
                    shifted[column + row] = modelview[column + row] + t[row] * w;
                shifted[column + 3] = w;
            }
            glMatrixMode(GL_MODELVIEW);
            glLoadMatrixf(shifted);
        } else {
            // Perspective screen sprites still need the eye's optical centre:
            // identical desktop pixels are different rays with asymmetric
            // headset FOVs, making a single reticle appear doubled. Orthographic
            // fades and 2D compositing retain their native raster placement.
            // Keep the native depth range and apply no fake IPD to glare/NVG.
            float p[16];
            const bool corrected = OpenGLStereoMath::ScreenProjectionForNative(
                p, view.eyes[eye].fov, projection, nativeScreen ? view.eyes[1 - eye].fov : nullptr);
            glMatrixMode(GL_PROJECTION);
            glLoadMatrixf(corrected ? p : projection);
            glMatrixMode(GL_MODELVIEW);
            glLoadMatrixf(modelview);
        }
        draw();
        ++replayed;
    }
    if (pass == OpenGLStereoMath::Pass::World)
        ++worldDraws;
    else
        ++screenDraws;
    if (nativeScreen)
        ++nativeScreenDraws;
    sceneDrawn = true;
}
void APIENTRY DrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
    const auto complete = count;
    if (cartridgeStripFilter)
        count = cartridgeStripFilter(count, mode == GL_TRIANGLE_STRIP);
    if (count <= 0)
        return;
    const bool cartridge = count < complete && glIsEnabled(GL_TEXTURE_2D);
    GLint environment = GL_MODULATE;
    if (cartridge) {
        glGetTexEnviv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, &environment);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    }
    ++draws;
    ++originalDraws;
    const bool ammo = opaqueAmmoDraw && opaqueAmmoDraw();
    GLboolean blend = GL_FALSE, depthWrite = GL_TRUE;
    if (ammo) {
        blend = glIsEnabled(GL_BLEND);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }
    {
        NativePerf::Measure measure(originalDrawTime);
        glDrawElements(mode, count, type, indices);
    }
    if (!nativePair.dc)
        Replay([&]() { glDrawElements(mode, count, type, indices); }, count > 0);
    if (ammo) {
        glDepthMask(depthWrite);
        if (blend)
            glEnable(GL_BLEND);
    }
    if (cartridge)
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, environment);
}
void APIENTRY Begin(GLenum mode) {
    // A display list copies immediate-mode vertices, colors and UVs. Client
    // pointers are never retained across calls or game updates.
    if (!nativePair.dc && Ready()) {
        if (PrepareScene()) {
            if (!immediateList)
                immediateList = glGenLists(1);
            if (immediateList) {
                glNewList(immediateList, GL_COMPILE_AND_EXECUTE);
                recording = true;
            }
        }
    }
    glBegin(mode);
}
void APIENTRY End() {
    glEnd();
    ++originalDraws;
    if (nativePair.dc)
        return;
    if (!recording) {
        ContentDrawn();
        return;
    }
    glEndList();
    recording = false;
    Replay([]() { glCallList(immediateList); });
}
void APIENTRY Clear(GLbitfield mask) {
    glClear(mask);
    if (nativePair.dc)
        return;
    unsigned w = 0, h = 0;
    if (!Ready() || !FullViewport(&w, &h) || !Targets(w, h))
        return;
    if ((mask & GL_COLOR_BUFFER_BIT) && !glIsEnabled(GL_SCISSOR_TEST)) {
        GLint buffer = GL_BACK;
        glGetIntegerv(GL_DRAW_BUFFER, &buffer);
        const auto buffers = BufferMask(buffer);
        if (buffers & 1)
            frontContent = {};
        if (buffers & 2)
            backContent = {};
    }
    Scope saved;
    for (unsigned eye = 0; eye < 2; ++eye) {
        bindFbo(FBO, framebuffers[eye]);
        glClear(mask);
    }
}
bool Read(unsigned w, unsigned h, std::vector<std::uint8_t>& output) {
    std::size_t bytes = 0;
    if (!VRIPC::ImageBytes(w, h, w * 4, bytes)) {
        ResourceFailure(1, w, h, "outside the shared-frame capacity");
        return false;
    }
    try {
        raw.resize(bytes);
        output.resize(bytes);
    } catch (const std::bad_alloc&) {
        ResourceFailure(3, w, h, "not enough CPU memory for readback");
        return false;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_PACK_SWAP_BYTES, GL_FALSE);
    glPixelStorei(GL_PACK_LSB_FIRST, GL_FALSE);
    {
        Accumulate measure(captureReadTicks);
        glReadPixels(0, 0, w, h, 0x80E1, GL_UNSIGNED_BYTE, raw.data());
    }
    Accumulate transform(captureTransformTicks);
    AcquireSRWLockShared(&gammaLock);
    const bool converted =
        OpenGLPixelTransform::FlipBGRA(output.data(), output.size(), std::size_t(w) * 4, raw.data(),
                                       raw.size(), std::size_t(w) * 4, w, h, gamma);
    ReleaseSRWLockShared(&gammaLock);
    return converted;
}
bool Panel(const View& completed, HDC dc, GLenum buffer) {
    CaptureSample measure;
    RECT client{};
    if (!GetClientRect(WindowFromDC(dc), &client) || client.right <= 0 || client.bottom <= 0 ||
        static_cast<unsigned>(client.right) > VRIPC::kMaxWidth ||
        static_cast<unsigned>(client.bottom) > VRIPC::kMaxHeight)
        return false;
    bindFbo(FBO, 0);
    glReadBuffer(buffer);
    if (!Read(client.right, client.bottom, pixels))
        return false;
    // Sample RGB across the completed native image. Repeated publications
    // alone cannot establish whether a scripted view is visibly updating.
    std::uint64_t hash = 1469598103934665603ull;
    const auto step = std::max<std::size_t>(4, (pixels.size() / 4096) & ~std::size_t(3));
    for (std::size_t i = 0; i + 2 < pixels.size(); i += step)
        for (unsigned c = 0; c < 3; ++c) {
            hash ^= pixels[i + c];
            hash *= 1099511628211ull;
        }
    const auto previous = panelPixelHash.exchange(hash);
    if (previous && previous != hash)
        ++panelPixelChanges;
    panelReadBuffer = buffer;
    auto metadata = completed.eyes[0];
    metadata.width = client.right;
    metadata.height = client.bottom;
    metadata.stride = metadata.width * 4;
    metadata.frameId = ++panelSerial;
    const bool left = SendFrame(0, metadata, pixels.data());
    const bool right = SendFrame(1, metadata, pixels.data());
    if (left && right) {
        ++panels;
        return true;
    }
    ++failures;
    return false;
}
void FrameStart(std::uint64_t now = NativePerf::Now()) {
    if (previousPresent && now >= previousPresent)
        frameInterval.Add(NativePerf::Microseconds(now - previousPresent));
    if (previousFrameEnd && now >= previousFrameEnd)
        gameTime.Add(NativePerf::Microseconds(now - previousFrameEnd));
    previousPresent = now;
}
void FrameEnd() {
    viewReady = sceneDrawn = frameFailed = false;
    frontContent = {};
    backContent = {};
    clientDC = nullptr;
    if (boundary)
        boundary();
    previousFrameEnd = NativePerf::Now();
}
void APIENTRY DrawPixels(GLsizei w, GLsizei h, GLenum format, GLenum type, const void* data) {
    {
        NativePerf::Measure measure(originalDrawTime);
        glDrawPixels(w, h, format, type, data);
    }
    if (nativePair.dc || w <= 0 || h <= 0 || !Ready())
        return;
    GLboolean valid = GL_FALSE;
    glGetBooleanv(GL_CURRENT_RASTER_POSITION_VALID, &valid);
    if (valid) {
        ++rasterDraws;
        ContentDrawn(true, FullRaster(w, h));
    }
}
void APIENTRY Flush() {
    const auto start = NativePerf::Now();
    glFlush();
    const auto nativeTicks = NativePerf::Now() - start;
    // Read only an explicitly authorized native panel, and only after real
    // front-buffer raster content. Helper readback flushes are not frames.
    if (nativePair.dc || !Ready() || !frontContent.drawn || !frontContent.raster)
        return;
    View completed{};
    if (!prepare(completed) || completed.scene)
        return;
    if (completed.rasterOnly && !RasterPanel(frontContent))
        return;
    bool published = false;
    ++presents;
    FrameStart(start);
    {
        Scope saved;
        published = Panel(completed, wglGetCurrentDC(), GL_FRONT);
    }
    presentTime.Add(NativePerf::Microseconds(nativeTicks));
    if (published)
        ++frontPanels;
    FrameEnd();
}
BOOL WINAPI GammaRamp(HDC dc, void* ramp) {
    if (ramp) {
        AcquireSRWLockExclusive(&gammaLock);
        gamma.Set(static_cast<const std::uint16_t*>(ramp));
        gammaLoaded = true;
        ReleaseSRWLockExclusive(&gammaLock);
    }
    return SetDeviceGammaRamp(dc, ramp);
}
void APIENTRY Frustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble nearPlane,
                      GLdouble farPlane) {
    glFrustum(left, right, bottom, top, nearPlane, farPlane);
    if (!nativePair.dc)
        return;
    const bool screen = nativeScreenPass && nativeScreenPass();
    const bool main = nativeMainCamera && nativeMainCamera();
    const bool inventory = !main && !screen && nativeInventoryCamera && nativeInventoryCamera();
    if (!screen && !main && !inventory)
        return;
    const unsigned eye = nativePair.rightEye ? 1 : 0;
    const auto& capturedView = nativePair.view;
    float projection[16], adjusted[16];
    glGetFloatv(GL_PROJECTION_MATRIX, projection);
    const auto* fov = capturedView.eyes[eye].fov;
    const auto farUnits = inventory
                              ? std::max(static_cast<float>(farPlane), 32.f * capturedView.unitsPerMetre)
                              : static_cast<float>(farPlane);
    const bool valid = screen ? OpenGLStereoMath::ScreenProjectionForNative(adjusted, fov, projection,
                                                                            capturedView.eyes[1 - eye].fov)
                              : OpenGLStereoMath::ProjectionForNative(adjusted, fov, capturedView.nearUnits,
                                                                      farUnits, projection);
    if (valid) {
        glLoadMatrixf(adjusted);
        if (main && !screen)
            nativePair.projected = true;
    }
}
void APIENTRY Finish() {
    // SwapBuffers and the GPU transfer already order work for a native pair.
    // Preserve glFinish at the renderer's other callsite.
    if (nativePair.dc && reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) == swapFinishReturn)
        glFlush();
    else
        glFinish();
}
bool PublishScene(const View& capturedView, const GLuint (&source)[2]) {
    CaptureSample measure;
    VRIPC::EyeMetadata metadata[2]{capturedView.eyes[0], capturedView.eyes[1]};
    for (auto& eye : metadata) {
        eye.width = targetWidth;
        eye.height = targetHeight;
        eye.stride = targetWidth * 4;
    }
    GPUResult gpu = GPUResult::Fallback;
    if (publishGPU) {
        std::uint32_t ramp[256];
        AcquireSRWLockShared(&gammaLock);
        std::memcpy(ramp, gamma.rgba, sizeof ramp);
        ReleaseSRWLockShared(&gammaLock);
        Accumulate transfer(captureCallbackTicks);
        gpu = publishGPU(source, metadata, ramp);
    }
    if (gpu == GPUResult::Busy)
        return false;
    if (gpu == GPUResult::Fallback) {
        bool ok = true;
        for (unsigned eye = 0; eye < 2; ++eye) {
            auto& output = publishPair && eye == 0 ? leftPixels : pixels;
            bindFbo(FBO, source[eye]);
            glReadBuffer(source[eye] ? Color : GL_BACK);
            if (!Read(targetWidth, targetHeight, output)) {
                ok = false;
                break;
            }
            if (!publishPair)
                ok = SendFrame(eye, metadata[eye], output.data()) && ok;
        }
        if (ok && publishPair) {
            Accumulate transfer(captureCallbackTicks);
            ok = publishPair(metadata, leftPixels.data(), pixels.data());
        }
        if (!ok) {
            ++failures;
            return false;
        }
    }
    ++pairs;
    return true;
}
BOOL Present(HDC dc) {
    NativePerf::Measure measure(presentTime);
    return SwapBuffers(dc);
}
void ApplySwapInterval(HDC dc) {
    const bool swapAvailable = Context() && wglGetCurrentDC() == dc && getInterval && setInterval;
    swapControlAvailable = swapAvailable;
    if (!swapAvailable) {
        swapIntervalBefore = -1;
        swapIntervalAfter = -1;
        return;
    }
    const int before = getInterval();
    int requested = before;
    const auto change = swapPolicy.Step(reinterpret_cast<std::uintptr_t>(WindowFromDC(dc)), true,
                                        enabled && disableVSync, before, [&](int interval) {
                                            requested = interval;
                                            return setInterval(interval) != FALSE;
                                        });
    const int after = change == SwapControl::Change::None ? before : getInterval();
    swapIntervalBefore = before;
    swapIntervalAfter = after;
    if (before != after)
        ++swapIntervalChanges;
    if (change == SwapControl::Change::Failed)
        ++swapIntervalFailures;
    if (change == SwapControl::Change::Applied || change == SwapControl::Change::Restored) {
        if (after != requested)
            ++swapIntervalFailures;
    }
}
void SaveNativeLeft() {
    GLint previousRead = 0, previousDraw = 0, backBuffer = GL_BACK;
    glGetIntegerv(0x8caa, &previousRead);
    glGetIntegerv(FBOBinding, &previousDraw);
    bindFbo(ReadFBO, 0);
    glGetIntegerv(GL_READ_BUFFER, &backBuffer);
    if (backBuffer != GL_BACK)
        glReadBuffer(GL_BACK);
    bindFbo(DrawFBO, framebuffers[0]);
    const bool scissor = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
    if (scissor)
        glDisable(GL_SCISSOR_TEST);
    blit(0, 0, targetWidth, targetHeight, 0, 0, targetWidth, targetHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (scissor)
        glEnable(GL_SCISSOR_TEST);
    if (backBuffer != GL_BACK)
        glReadBuffer(backBuffer);
    bindFbo(ReadFBO, previousRead);
    bindFbo(DrawFBO, previousDraw);
}
BOOL SwapNativePair(HDC dc) {
    RECT client{};
    const bool usable = nativePair.projected && dc == nativePair.dc && Ready() &&
                        GetClientRect(WindowFromDC(dc), &client) && unsigned(client.right) == targetWidth &&
                        unsigned(client.bottom) == targetHeight;
    if (usable) {
        if (!nativePair.rightEye) {
            // Save the left eye before the next render overwrites the game buffer.
            SaveNativeLeft();
            nativePair.leftReady = true;
            return TRUE;
        }
        if (nativePair.leftReady) {
            Scope saved;
            const GLuint source[]{framebuffers[0], 0};
            nativePair.rightReady = true;
            if (PublishScene(nativePair.view, source))
                ++nativePairs;
        }
    }
    ApplySwapInterval(dc);
    const auto ok = Present(dc);
    nativePair.presented = ok != FALSE;
    nativePair.boundary = true;
    FrameEnd();
    return ok;
}
BOOL WINAPI Swap(HDC dc) {
    ++presents;
    FrameStart();
    if (nativePair.dc)
        return SwapNativePair(dc);
    ApplySwapInterval(dc);
    if (Ready()) {
        Scope saved;
        // Cinema/menu ownership may change after the first perspective draw.
        // The completed native panel takes priority over cached scene draws.
        View completed{};
        const bool current = prepare(completed);
        if (current && completed.scene && sceneDrawn && viewReady && !frameFailed) {
            PublishScene(view, framebuffers);
        } else {
            if (current && !completed.scene && (frontContent.drawn || backContent.drawn)) {
                const auto buffer =
                    (lastContentBuffer == GL_FRONT && frontContent.drawn) || !backContent.drawn ? GL_FRONT
                                                                                                : GL_BACK;
                const auto& content = buffer == GL_FRONT ? frontContent : backContent;
                if (!completed.rasterOnly || RasterPanel(content)) {
                    if (sceneDrawn)
                        ++panelOverrides;
                    Panel(completed, dc, buffer);
                } else
                    ++emptyPanelsSkipped;
            } else if (current && !completed.scene) {
                ++emptyPanelsSkipped;
            } else if (!sceneDrawn)
                ++rejected;
        }
    }
    const auto result = Present(dc);
    FrameEnd();
    return result;
}
struct Patch {
    void** slot;
    void* before;
    void* after;
};
bool Write(const Patch& patch, bool restore = false) {
    DWORD previous = 0;
    if (!VirtualProtect(patch.slot, sizeof(void*), PAGE_READWRITE, &previous))
        return false;
    InterlockedExchangePointer(patch.slot, restore ? patch.before : patch.after);
    DWORD ignored = 0;
    VirtualProtect(patch.slot, sizeof(void*), previous, &ignored);
    return true;
}
} // namespace
bool Install(HMODULE renderer, Prepare p, Publish sink, Boundary b, Log log, ScreenPass screenPass) {
    if (installed || !renderer || !p || !sink || !b)
        return false;
    const auto base = reinterpret_cast<std::uint8_t*>(renderer);
    const auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0)
        return false;
    const auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        !nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress)
        return false;
    auto imports = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(
        base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    std::vector<Patch> patches;
    unsigned required = 0;
    for (; imports->Name; ++imports) {
        const auto module = reinterpret_cast<const char*>(base + imports->Name);
        if (_stricmp(module, "OPENGL32.dll") && _stricmp(module, "GDI32.dll"))
            continue;
        if (!imports->OriginalFirstThunk)
            return false;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imports->OriginalFirstThunk);
        auto slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imports->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            const auto name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
            void* hook = nullptr;
            if (!std::strcmp(name, "glDrawElements")) {
                hook = reinterpret_cast<void*>(&DrawElements);
                required |= 1;
            }
            if (!std::strcmp(name, "glBegin")) {
                hook = reinterpret_cast<void*>(&Begin);
                required |= 2;
            }
            if (!std::strcmp(name, "glEnd")) {
                hook = reinterpret_cast<void*>(&End);
                required |= 4;
            }
            if (!std::strcmp(name, "glClear")) {
                hook = reinterpret_cast<void*>(&Clear);
                required |= 8;
            }
            if (!std::strcmp(name, "SwapBuffers")) {
                hook = reinterpret_cast<void*>(&Swap);
                required |= 16;
            }
            if (!std::strcmp(name, "SetDeviceGammaRamp"))
                hook = reinterpret_cast<void*>(&GammaRamp);
            if (!std::strcmp(name, "glDrawPixels"))
                hook = reinterpret_cast<void*>(&DrawPixels);
            if (!std::strcmp(name, "glFlush"))
                hook = reinterpret_cast<void*>(&Flush);
            if (!std::strcmp(name, "glFrustum")) {
                hook = reinterpret_cast<void*>(&Frustum);
                required |= 32;
            }
            if (!std::strcmp(name, "glFinish")) {
                hook = reinterpret_cast<void*>(&Finish);
                required |= 64;
            }
            if (hook) {
                auto slot = reinterpret_cast<void**>(&slots->u1.Function);
                patches.push_back({slot, *slot, hook});
            }
        }
    }
    if ((required & 31) != 31)
        return false;
    prepare = p;
    publish = sink;
    boundary = b;
    logger = log;
    nativeScreenPass = screenPass;
    unsigned done = 0;
    for (; done < patches.size(); ++done)
        if (!Write(patches[done]))
            break;
    if (done != patches.size()) {
        while (done)
            Write(patches[--done], true);
        return false;
    }
    nativeImports = (required & 96) == 96;
    installed = true;
    return true;
}
void SetEnabled(bool value) {
    enabled = value;
}
void SetSceneCapture(PublishPair cpu, PublishGPU gpu) {
    publishPair = cpu;
    publishGPU = gpu;
}
void SetNativeStereo(ScreenPass mainCamera, std::uintptr_t finishReturn, ScreenPass inventoryCamera) {
    nativeMainCamera = mainCamera;
    nativeInventoryCamera = inventoryCamera;
    swapFinishReturn = finishReturn;
}
bool BeginNativePair(const View& input) {
    if (nativePair.dc || !nativeImports || !nativeMainCamera || !input.scene || !Ready() || !blit)
        return false;
    const auto dc = wglGetCurrentDC();
    RECT client{};
    if (!GetClientRect(WindowFromDC(dc), &client) || client.right <= 0 || client.bottom <= 0 ||
        !Targets(client.right, client.bottom))
        return false;
    nativePair.view = input;
    nativePair.dc = dc;
    return true;
}
bool NativeLeftReady() {
    return nativePair.leftReady;
}
void BeginNativeRightEye() {
    nativePair.rightEye = true;
    nativePair.projected = false;
}
bool EndNativePair() {
    const bool complete = nativePair.rightReady && nativePair.presented;
    if (!nativePair.boundary)
        FrameEnd();
    nativePair = {};
    if (!complete)
        ++nativeFallbacks;
    return complete;
}
void SetDisableVSync(bool value) {
    disableVSync = value;
}
void SetCartridgeStripFilter(int (*filter)(int, bool)) {
    cartridgeStripFilter = filter;
}
void SetOpaqueAmmoDraw(bool (*filter)()) {
    opaqueAmmoDraw = filter;
}
Stats Snapshot() {
    Stats s;
    s.installed = installed;
    s.enabled = enabled;
    s.context = hasContext;
    s.framebuffers = hasFbo;
    s.presents = presents;
    s.draws = draws;
    s.replayed = replayed;
    s.pairs = pairs;
    s.panels = panels;
    s.rejected = rejected;
    s.failures = failures;
    s.worldDraws = worldDraws;
    s.screenDraws = screenDraws;
    s.panelOverrides = panelOverrides;
    s.gammaLoaded = gammaLoaded;
    s.nativePairs = nativePairs;
    s.nativeFallbacks = nativeFallbacks;
    s.nativeScreenDraws = nativeScreenDraws;
    s.rasterDraws = rasterDraws;
    s.frontPanels = frontPanels;
    s.emptyPanelsSkipped = emptyPanelsSkipped;
    s.originalDraws = originalDraws;
    s.panelPixelHash = panelPixelHash;
    s.panelPixelChanges = panelPixelChanges;
    s.panelReadBuffer = panelReadBuffer;
    s.swapControlAvailable = swapControlAvailable;
    s.swapIntervalBefore = swapIntervalBefore;
    s.swapIntervalAfter = swapIntervalAfter;
    s.swapIntervalChanges = swapIntervalChanges;
    s.swapIntervalFailures = swapIntervalFailures;
    s.captureTime = captureTime.Snapshot();
    s.readbackTime = readbackTime.Snapshot();
    s.callbackTime = callbackTime.Snapshot();
    s.pixelTransformTime = pixelTransformTime.Snapshot();
    s.replayTime = replayTime.Snapshot();
    s.presentTime = presentTime.Snapshot();
    s.frameInterval = frameInterval.Snapshot();
    s.gameTime = gameTime.Snapshot();
    s.originalDrawTime = originalDrawTime.Snapshot();
    s.width = width;
    s.height = height;
    return s;
}
} // namespace OpenGLCapture
