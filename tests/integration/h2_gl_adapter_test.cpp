#include "render/h2_gl_capture.cpp"
#include <cassert>
#include <cstdio>

namespace Fixture {
NativeCamera::Frame frame{};
LONG context = VRIPC::kInputGame, publishedContext = 0;
bool ready = true, eyesReady = true, headTracked = true, carousel = false;
unsigned boundaries = 0;
std::uint32_t playerTick = 0;
} // namespace Fixture
namespace NativeInventory {
bool Active() {
    return Fixture::carousel;
}
bool IsPreviewCamera(std::uintptr_t) {
    return false;
}
} // namespace NativeInventory
namespace NativeCamera {
Frame CurrentFrame() {
    return Fixture::frame;
}
std::uint32_t GameplayCameraTick() {
    return Fixture::playerTick;
}
long InputContext() {
    return Fixture::context;
}
bool StockMenuPanel() {
    return false;
}
void Boundary() {
    ++Fixture::boundaries;
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return Fixture::ready;
}
Tracking HeadPose() {
    Tracking value;
    value.valid = Fixture::headTracked;
    return value;
}
void SetInputContext(LONG context) {
    Fixture::publishedContext = context;
}
bool EyeConfig(int eye, float* offset, float* fov) {
    if (!Fixture::eyesReady)
        return false;
    offset[0] = eye ? .032f : -.032f;
    offset[1] = offset[2] = 0;
    for (unsigned i = 0; i < 4; ++i)
        fov[i] = 1;
    return true;
}
bool Publish(unsigned, const VRIPC::EyeMetadata&, const std::uint8_t*, std::uint32_t, bool) {
    return true;
}
} // namespace VRBridge
namespace OpenGLCapture {
bool Install(HMODULE, Prepare, Publish, Boundary, Log) {
    return true;
}
void SetEnabled(bool) {
}
Stats Snapshot() {
    return {};
}
} // namespace OpenGLCapture
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
int main() {
    OpenGLCapture::View view{};
    assert(!H2GLCapture::Prepare(view));
    H2GLCapture::Settings request{};
    assert(!H2GLCapture::Install(nullptr, request, nullptr));
    H2GLCapture::settings = request;
    H2GLCapture::configured = true;
    Fixture::frame.cameraApplied = true;
    Fixture::frame.tracking.valid = true;
    Fixture::frame.tracking.orientation[3] = 1;
    Fixture::frame.tracking.position[0] = .4f;
    assert(H2GLCapture::Prepare(view) && view.scene && !view.rasterOnly);
    assert(view.eyes[0].poseValid == VRIPC::kSceneFrame && view.eyes[0].frameId == 2 &&
           view.eyes[1].frameId == 3);
    assert(view.eyes[0].tick == view.eyes[1].tick && view.eyes[0].headPosition[0] == .4f &&
           view.offsets[0][0] < 0 && view.offsets[1][0] > 0);
    assert(view.eyes[0].fov[0] == request.renderFovScale);
    H2GLCapture::Boundary();
    assert(Fixture::boundaries == 1);
    view = {};
    assert(H2GLCapture::Prepare(view) && view.eyes[0].frameId == 4);
    Fixture::playerTick = GetTickCount();
    Fixture::frame.tracking.valid = false;
    view = {};
    assert(H2GLCapture::Prepare(view) && !view.scene && view.rasterOnly &&
           Fixture::publishedContext == VRIPC::kInputSuspended);
    Fixture::playerTick = GetTickCount() - 251;
    view = {};
    assert(H2GLCapture::Prepare(view) && !view.scene && !view.rasterOnly &&
           Fixture::publishedContext == VRIPC::kInputCinematic);
    Fixture::headTracked = false;
    view = {};
    assert(H2GLCapture::Prepare(view) && !view.scene && view.rasterOnly &&
           Fixture::publishedContext == VRIPC::kInputSuspended);
    Fixture::headTracked = true;
    Fixture::context = VRIPC::kInputSuspended;
    view = {};
    assert(H2GLCapture::Prepare(view) && !view.scene && view.rasterOnly);
    Fixture::context = VRIPC::kInputCinematic;
    view = {};
    assert(H2GLCapture::Prepare(view) && !view.scene && !view.rasterOnly &&
           view.eyes[0].poseValid == VRIPC::kUiFrame);
    Fixture::context = VRIPC::kInputOptic;
    view = {};
    assert(H2GLCapture::Prepare(view) && !view.scene && view.eyes[0].poseValid == VRIPC::kScopeFrame);
    Fixture::context = VRIPC::kInputMenu;
    view = {};
    assert(H2GLCapture::Prepare(view) && !view.scene && view.eyes[0].poseValid == VRIPC::kUiFrame);
    Fixture::context = VRIPC::kInputInventory;
    Fixture::frame.tracking.valid = true;
    view = {};
    assert(H2GLCapture::Prepare(view) && !view.scene && view.eyes[0].poseValid == VRIPC::kUiFrame);
    Fixture::carousel = true;
    view = {};
    assert(H2GLCapture::Prepare(view) && view.scene && view.eyes[0].poseValid == VRIPC::kSceneFrame &&
           Fixture::publishedContext == VRIPC::kInputInventory);
    Fixture::context = VRIPC::kInputGame;
    Fixture::frame.tracking.valid = true;
    Fixture::eyesReady = false;
    view = {};
    assert(!H2GLCapture::Prepare(view));
    Fixture::ready = false;
    assert(!H2GLCapture::Prepare(view));
    std::puts("H2 GL adapter metadata and transitions PASS");
    return 0;
}
