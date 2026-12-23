// Production OpenXR compositor with a private fake XR runtime and real WARP
// textures. Never creates a real XR instance, session, game or input event.
#ifdef __clang__
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#endif
#define HITMAN2_OPENXR_HOST
#define wmain Hitman2OpenXRUnusedMain
#include "host/hitman2_vr_host.cpp"
#undef wmain
#include <map>
#include <deque>
#include <cstdlib>
#include <limits>

namespace XRFixture {
using namespace Hitman2OpenXR;
unsigned checks = 0, waits = 0, begins = 0, ends = 0, actualLayers = 0, locateViews = 0, profiles = 0;
unsigned poseQueries = 0;
XrResult syncResult = XR_SUCCESS;
bool render = true, viewsValid = true, waited = false, begun = false;
bool aimActive[2] = {true, true}, aimOrientationValid[2] = {true, true}, gripPositionValid[2] = {true, true},
     invalidAim[2] = {false, false}, invalidGripPosition[2] = {false, false}, invalidGripOrientation = false;
XrQuaternionf aimOrientation[2] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
unsigned destroyedGrip = 0, destroyedAim = 0;
XrSpaceLocationFlags locationFlags =
    XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
XrTime now = 1000000000;
XrPosef head = Identity();
float fovScale = 1;
std::string calls;
std::deque<XrSessionState> events;
std::vector<XrCompositionLayerProjectionView> lastProjection;
std::vector<XrCompositionLayerQuad> lastQuads;
XrSpace projectionSpace = XR_NULL_HANDLE;
std::vector<XrReferenceSpaceCreateInfo> references;
std::map<XrSwapchain, ID3D11Texture2D*> images;
std::map<XrSwapchain, int> imageState;
std::uintptr_t handle = 100;
std::map<std::string, XrPath> paths;
void Check(bool okay, const char* text) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
template <class T> T Handle() {
    return reinterpret_cast<T>(++handle);
}
XrResult XRAPI_PTR CreateSession(XrInstance, const XrSessionCreateInfo* create, XrSession* output) {
    Check(create && create->next &&
              static_cast<const XrGraphicsBindingD3D11KHR*>(create->next)->device != nullptr,
          "OpenXR session uses the exact supplied D3D11 device");
    *output = Handle<XrSession>();
    return XR_SUCCESS;
}
XrResult XRAPI_PTR DestroySession(XrSession) {
    return XR_SUCCESS;
}
XrResult XRAPI_PTR DestroyInstance(XrInstance) {
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Spaces(XrSession, unsigned capacity, unsigned* count, XrReferenceSpaceType* output) {
    *count = 2;
    if (capacity) {
        output[0] = XR_REFERENCE_SPACE_TYPE_STAGE;
        output[1] = XR_REFERENCE_SPACE_TYPE_VIEW;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Reference(XrSession, const XrReferenceSpaceCreateInfo* create, XrSpace* output) {
    references.push_back(*create);
    *output = Handle<XrSpace>();
    return XR_SUCCESS;
}
XrResult XRAPI_PTR DestroySpace(XrSpace space) {
    for (unsigned hand = 0; hand < 2; ++hand) {
        if (space == state.actions.spaces[hand])
            ++destroyedGrip;
        if (space == state.actions.aimSpaces[hand])
            ++destroyedAim;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Formats(XrSession, unsigned capacity, unsigned* count, std::int64_t* output) {
    *count = 2;
    if (capacity) {
        output[0] = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        output[1] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Path(XrInstance, const char* name, XrPath* output) {
    auto& path = paths[name];
    if (!path)
        path = ++handle;
    *output = path;
    return XR_SUCCESS;
}
XrResult XRAPI_PTR ActionSet(XrInstance, const XrActionSetCreateInfo*, XrActionSet* output) {
    *output = Handle<XrActionSet>();
    return XR_SUCCESS;
}
XrResult XRAPI_PTR DestroySet(XrActionSet) {
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Action(XrActionSet, const XrActionCreateInfo*, XrAction* output) {
    *output = Handle<XrAction>();
    return XR_SUCCESS;
}
XrResult XRAPI_PTR ActionSpace(XrSession, const XrActionSpaceCreateInfo*, XrSpace* output) {
    *output = Handle<XrSpace>();
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Suggest(XrInstance, const XrInteractionProfileSuggestedBinding* info) {
    ++profiles;
    Check(info->countSuggestedBindings >= 10,
          "controller profile contains pose, trigger, grip and menu/stick actions");
    for (unsigned hand = 0; hand < 2; ++hand) {
        const std::string prefix = hand ? "/user/hand/right" : "/user/hand/left";
        for (const auto& expected : std::array<std::pair<XrAction, const char*>, 2>{
                 {{state.actions.pose, "/input/grip/pose"}, {state.actions.aimPose, "/input/aim/pose"}}}) {
            const auto found = paths.find(prefix + expected.second);
            bool bound = false;
            if (found != paths.end())
                for (unsigned i = 0; i < info->countSuggestedBindings; ++i)
                    if (info->suggestedBindings[i].action == expected.first &&
                        info->suggestedBindings[i].binding == found->second)
                        bound = true;
            Check(bound, "each supported interaction profile binds the correct hand's grip and aim actions");
        }
    }
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Attach(XrSession, const XrSessionActionSetsAttachInfo*) {
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Poll(XrInstance, XrEventDataBuffer* output) {
    if (events.empty())
        return XR_EVENT_UNAVAILABLE;
    auto* value = reinterpret_cast<XrEventDataSessionStateChanged*>(output);
    *value = {XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED};
    value->session = state.session;
    value->state = events.front();
    events.pop_front();
    return XR_SUCCESS;
}
XrResult XRAPI_PTR BeginSession(XrSession, const XrSessionBeginInfo*) {
    calls += 'S';
    return XR_SUCCESS;
}
XrResult XRAPI_PTR EndSession(XrSession) {
    calls += 's';
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Wait(XrSession, const XrFrameWaitInfo*, XrFrameState* output) {
    Check(!waited && !begun, "xrWaitFrame never overlaps an unfinished frame");
    calls += 'W';
    ++waits;
    waited = true;
    now += 16666667;
    output->predictedDisplayTime = now;
    output->predictedDisplayPeriod = 16666667;
    output->shouldRender = render ? XR_TRUE : XR_FALSE;
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Begin(XrSession, const XrFrameBeginInfo*) {
    Check(waited && !begun, "every xrBeginFrame follows exactly one wait");
    calls += 'B';
    ++begins;
    waited = false;
    begun = true;
    return XR_SUCCESS;
}
XrResult XRAPI_PTR End(XrSession, const XrFrameEndInfo* info) {
    Check(begun && !waited, "every xrEndFrame matches an open frame");
    calls += 'E';
    ++ends;
    begun = false;
    Check(info->displayTime == now && info->environmentBlendMode == XR_ENVIRONMENT_BLEND_MODE_OPAQUE,
          "end frame retains exact predicted display time and opaque blend mode");
    lastProjection.clear();
    lastQuads.clear();
    projectionSpace = XR_NULL_HANDLE;
    actualLayers = info->layerCount;
    for (unsigned n = 0; n < info->layerCount; ++n) {
        if (info->layers[n]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const auto* layer = reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[n]);
            projectionSpace = layer->space;
            lastProjection.assign(layer->views, layer->views + layer->viewCount);
        } else if (info->layers[n]->type == XR_TYPE_COMPOSITION_LAYER_QUAD)
            lastQuads.push_back(*reinterpret_cast<const XrCompositionLayerQuad*>(info->layers[n]));
    }
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Locate(XrSpace space, XrSpace, XrTime time, XrSpaceLocation* output) {
    Check(time == now, "tracking uses the current predicted OpenXR time");
    output->locationFlags = locationFlags;
    output->pose = head;
    for (unsigned hand = 0; hand < 2; ++hand) {
        if (space == state.actions.spaces[hand]) {
            output->locationFlags = (gripPositionValid[hand] ? XR_SPACE_LOCATION_POSITION_VALID_BIT : 0) |
                                    (invalidGripOrientation ? 0 : XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
            output->pose.position = {invalidGripPosition[hand] ? std::numeric_limits<float>::quiet_NaN()
                                                               : (hand ? .28f : -.28f),
                                     1.65f, -.8f};
            output->pose.orientation = invalidGripOrientation
                                           ? XrQuaternionf{std::numeric_limits<float>::quiet_NaN(), 0, 0, 0}
                                           : XrQuaternionf{.70710678f, 0, 0, .70710678f};
        }
        if (space == state.actions.aimSpaces[hand]) {
            output->locationFlags = aimOrientationValid[hand] ? XR_SPACE_LOCATION_ORIENTATION_VALID_BIT : 0;
            output->pose.orientation = aimOrientation[hand];
            if (invalidAim[hand])
                output->pose.orientation.w = std::numeric_limits<float>::quiet_NaN();
            output->pose.position = {std::numeric_limits<float>::quiet_NaN(), 99, 98};
        }
    }
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Views(XrSession, const XrViewLocateInfo* info, XrViewState* output, unsigned capacity,
                         unsigned* count, XrView* views) {
    ++locateViews;
    Check(info->displayTime == now && info->space == state.world && capacity == 2,
          "runtime eye calibration uses predicted views in the shared world origin");
    *count = 2;
    output->viewStateFlags =
        viewsValid ? (XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT) : 0;
    for (unsigned eye = 0; eye < 2; ++eye) {
        views[eye] = {XR_TYPE_VIEW};
        views[eye].pose = Compose(head, {{0, 0, 0, 1}, {eye ? .032f : -.032f, 0, 0}});
        const XrQuaternionf cant = {0, eye ? .015f : -.015f, 0, std::sqrt(1 - .015f * .015f)};
        views[eye].pose.orientation = Multiply(head.orientation, cant);
        views[eye].fov = {std::atan(-(eye ? 1.1f : 1.4f) * fovScale),
                          std::atan((eye ? 1.4f : 1.1f) * fovScale), std::atan(1.25f * fovScale),
                          std::atan(-1.05f * fovScale)};
    }
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Sync(XrSession, const XrActionsSyncInfo*) {
    return syncResult;
}
XrResult XRAPI_PTR PoseState(XrSession, const XrActionStateGetInfo* info, XrActionStatePose* output) {
    ++poseQueries;
    const unsigned hand = info->subactionPath == state.actions.hands[1] ? 1 : 0;
    output->isActive = (info->action != state.actions.aimPose || aimActive[hand]) ? XR_TRUE : XR_FALSE;
    return XR_SUCCESS;
}
XrResult XRAPI_PTR FloatState(XrSession, const XrActionStateGetInfo* info, XrActionStateFloat* output) {
    output->isActive = XR_TRUE;
    output->currentState = info->action == state.actions.trigger ? .7f : .6f;
    return XR_SUCCESS;
}
XrResult XRAPI_PTR BoolState(XrSession, const XrActionStateGetInfo* info, XrActionStateBoolean* output) {
    output->isActive = XR_TRUE;
    output->currentState = info->action == state.actions.primary || info->action == state.actions.click;
    return XR_SUCCESS;
}
XrResult XRAPI_PTR VectorState(XrSession, const XrActionStateGetInfo*, XrActionStateVector2f* output) {
    output->isActive = XR_TRUE;
    output->currentState = {.2f, -.3f};
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Swapchain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* output) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = info->width;
    desc.Height = info->height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = static_cast<DXGI_FORMAT>(info->format);
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* texture = nullptr;
    if (FAILED(state.device->CreateTexture2D(&desc, nullptr, &texture)))
        return XR_ERROR_RUNTIME_FAILURE;
    *output = Handle<XrSwapchain>();
    images[*output] = texture;
    imageState[*output] = 0;
    return XR_SUCCESS;
}
XrResult XRAPI_PTR DestroySwapchain(XrSwapchain chain) {
    auto found = images.find(chain);
    if (found != images.end()) {
        Hitman2OpenXR::Release(found->second);
        images.erase(found);
    }
    imageState.erase(chain);
    return XR_SUCCESS;
}
XrResult XRAPI_PTR SwapchainImages(XrSwapchain chain, unsigned capacity, unsigned* count,
                                   XrSwapchainImageBaseHeader* output) {
    *count = 1;
    if (capacity)
        reinterpret_cast<XrSwapchainImageD3D11KHR*>(output)->texture = images[chain];
    return XR_SUCCESS;
}
XrResult XRAPI_PTR Acquire(XrSwapchain chain, const XrSwapchainImageAcquireInfo*, unsigned* index) {
    Check(imageState[chain] == 0, "OpenXR image acquired only once");
    imageState[chain] = 1;
    calls += 'A';
    *index = 0;
    return XR_SUCCESS;
}
XrResult XRAPI_PTR WaitImage(XrSwapchain chain, const XrSwapchainImageWaitInfo* info) {
    Check(imageState[chain] == 1 && info->timeout == XR_INFINITE_DURATION,
          "OpenXR image is waited before any GPU write");
    imageState[chain] = 2;
    calls += 'I';
    return XR_SUCCESS;
}
XrResult XRAPI_PTR ReleaseImage(XrSwapchain chain, const XrSwapchainImageReleaseInfo*) {
    Check(imageState[chain] == 2, "OpenXR release follows acquire and wait");
    imageState[chain] = 0;
    calls += 'R';
    return XR_SUCCESS;
}
void ConfigureApi() {
    auto& api = state.api;
    api.CreateSession = &CreateSession;
    api.DestroySession = &DestroySession;
    api.DestroyInstance = &DestroyInstance;
    api.EnumerateReferenceSpaces = &Spaces;
    api.CreateReferenceSpace = &Reference;
    api.DestroySpace = &DestroySpace;
    api.EnumerateSwapchainFormats = &Formats;
    api.StringToPath = &Path;
    api.CreateActionSet = &ActionSet;
    api.DestroyActionSet = &DestroySet;
    api.CreateAction = &Action;
    api.CreateActionSpace = &ActionSpace;
    api.SuggestInteractionProfileBindings = &Suggest;
    api.AttachSessionActionSets = &Attach;
    api.PollEvent = &Poll;
    api.BeginSession = &BeginSession;
    api.EndSession = &EndSession;
    api.WaitFrame = &Wait;
    api.BeginFrame = &Begin;
    api.EndFrame = &End;
    api.LocateSpace = &Locate;
    api.LocateViews = &Views;
    api.SyncActions = &Sync;
    api.GetActionStatePose = &PoseState;
    api.GetActionStateFloat = &FloatState;
    api.GetActionStateBoolean = &BoolState;
    api.GetActionStateVector2f = &VectorState;
    api.CreateSwapchain = &Swapchain;
    api.DestroySwapchain = &DestroySwapchain;
    api.EnumerateSwapchainImages = &SwapchainImages;
    api.AcquireSwapchainImage = &Acquire;
    api.WaitSwapchainImage = &WaitImage;
    api.ReleaseSwapchainImage = &ReleaseImage;
}
void Bind(Renderer& renderer) {
    renderer.session = reinterpret_cast<ovrSession>(&state);
    renderer.getHmd = &Hmd;
    renderer.getEye = &Eye;
    renderer.getSize = &Size;
    renderer.getStatus = &Status;
    renderer.getTracking = &Tracking;
    renderer.getDisplayTime = &DisplayTime;
    renderer.getTime = &Time;
    renderer.getInput = &Input;
    renderer.recenter = &Recenter;
    renderer.lastError = &ErrorInfo;
    renderer.createChain = &CreateChain;
    renderer.chainLength = &ChainLength;
    renderer.chainIndex = &ChainIndex;
    renderer.chainBuffer = &ChainBuffer;
    renderer.commitChain = &CommitChain;
    renderer.destroyChain = &DestroyChain;
    renderer.submit = &Submit;
    renderer.device = state.device;
    if (renderer.device)
        renderer.device->AddRef();
    renderer.context = state.context;
    if (renderer.context)
        renderer.context->AddRef();
}
std::vector<unsigned char> Read(ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    Check(SUCCEEDED(state.device->CreateTexture2D(&desc, nullptr, &staging)),
          "create isolated readback texture");
    state.context->CopyResource(staging, texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(SUCCEEDED(state.context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped)),
          "read back actual composed WARP pixels");
    std::vector<unsigned char> out(std::size_t(desc.Width) * desc.Height * 4);
    for (unsigned y = 0; y < desc.Height; ++y)
        std::memcpy(out.data() + std::size_t(y) * desc.Width * 4,
                    static_cast<const unsigned char*>(mapped.pData) + std::size_t(y) * mapped.RowPitch,
                    desc.Width * 4);
    state.context->Unmap(staging, 0);
    Hitman2OpenXR::Release(staging);
    return out;
}
unsigned White(const std::vector<unsigned char>& image) {
    unsigned count = 0;
    for (std::size_t p = 0; p + 3 < image.size(); p += 4)
        if (image[p] > 180 && image[p + 1] > 180 && image[p + 2] > 180)
            ++count;
    return count;
}
} // namespace XRFixture
int main(int argc, char** argv) {
    const bool trackingOnly = argc == 2 && !std::strcmp(argv[1], "--tracking-only");
    using namespace XRFixture;
    using namespace Hitman2OpenXR;
    // These rejection paths must execute before touching a D3D device or XR
    // driver. A sentinel device proves an unsupported extent cannot fall
    // through to allocation and cannot be silently downscaled.
    state.device = reinterpret_cast<ID3D11Device*>(std::uintptr_t(1));
    state.dimensions[0].maxImageRectWidth = 4096;
    state.dimensions[0].maxImageRectHeight = 4096;
    state.dimensions[1].maxImageRectWidth = 3840;
    state.dimensions[1].maxImageRectHeight = 2160;
    ovrTextureSwapChainDesc extent{};
    extent.Width = 5120;
    extent.Height = 1440;
    ovrTextureSwapChain refused = reinterpret_cast<ovrTextureSwapChain>(std::uintptr_t(1));
    Check(CreateChain(nullptr, nullptr, &extent, &refused) == ovrError_InvalidParameter && !refused &&
              std::strstr(state.message, "5120 x 1440"),
          "oversize native width reports the runtime limit before any device call");
    extent.Width = 3840;
    extent.Height = 2161;
    Check(CreateChain(nullptr, nullptr, &extent, &refused) == ovrError_InvalidParameter && !refused &&
              std::strstr(state.message, "3840 x 2161"),
          "right-eye runtime height limit rejects the whole unchanged-size chain");
    extent.Width = 8193;
    extent.Height = 16;
    Check(CreateChain(nullptr, nullptr, &extent, &refused) == ovrError_InvalidParameter && !refused,
          "transport overflow clears an output chain without allocating");
    state.device = nullptr;
    state.error = 0;
    for (auto& dimension : state.dimensions) {
        dimension.maxImageRectWidth = dimension.maxImageRectHeight = 8192;
    }
    ConfigureApi();
    state.instance = Handle<XrInstance>();
    state.system = 1;
    head.position.y = 1.7f;
    if (trackingOnly) {
        state.session = Handle<XrSession>();
        state.base = Handle<XrSpace>();
        state.world = Handle<XrSpace>();
        state.view = Handle<XrSpace>();
        Check(state.CreateActions(), "create production controller actions without a GPU");
    } else {
        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* context = nullptr;
        D3D_FEATURE_LEVEL level{};
        Check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                          D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                          &device, &level, &context)),
              "create private WARP device without a headset");
        Check(state.Attach(device),
              "production adapter creates its session, spaces and all action bindings through fake OpenXR");
        Hitman2OpenXR::Release(device);
        Hitman2OpenXR::Release(context);
        Check(profiles == 5 && references.size() == 3 &&
                  references[0].referenceSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE &&
                  references[2].referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW,
              "Quest/Index/Vive/WMR/HP profiles and common floor/head reference spaces are retained");
    }
    {
        Renderer renderer;
        Bind(renderer);
        Source source;
        wchar_t mappingName[100];
        std::swprintf(mappingName, 100, L"Local\\Hitman2OpenXR-Test-%lu", GetCurrentProcessId());
        Check(VRIPC::CreateMapping(mappingName, GetCurrentProcessId(), source.mapping, source.shared),
              "private H2 IPC mapping with only headers initially committed");
        source.pid = GetCurrentProcessId();
        InterlockedExchange(&source.shared->inputContext, VRIPC::kInputGame);
        ovrSessionStatus status{};
        source.PublishConfiguration(renderer);
        Check(!source.shared->hostReady, "no default symmetric IPD/FOV may authorize game capture");
        Check(!FrameSubmissionDue(true, 100, 11), "OpenXR cannot submit before a runtime frame begins");
        events = {XR_SESSION_STATE_READY, XR_SESSION_STATE_FOCUSED};
        viewsValid = false;
        Check(renderer.Status(status) && !Configured(),
              "running OpenXR session waits for valid tracked stereo views");
        source.PublishConfiguration(renderer);
        Check(!source.shared->hostReady && waits == 1 && begins == 1 && ends == 0,
              "startup needs no captured IPC image to begin its XR frame");
        Check(FinishIdle() && ends == 1 && actualLayers == 0,
              "startup without game images still ends an empty OpenXR frame");
        viewsValid = true;
        Check(renderer.Status(status) && Configured(),
              "valid predicted views complete initial stereo calibration");
        source.PublishConfiguration(renderer);
        Check(source.shared->hostReady &&
                  std::fabs(source.shared->eyeOffset[1][0] - source.shared->eyeOffset[0][0] - .064f) <
                      1e-5f &&
                  source.shared->eyeFov[0][0] != source.shared->eyeFov[0][1],
              "actual common host publishes measured 64mm IPD and asymmetric canted-view FOV");
        float configuration[14]{};
        std::memcpy(configuration, source.shared->eyeOffset, sizeof(source.shared->eyeOffset));
        std::memcpy(configuration + 6, source.shared->eyeFov, sizeof(source.shared->eyeFov));
        const unsigned viewQueries = locateViews;
        head.position.x = .4f;
        head.orientation = {0, .2f, 0, std::sqrt(.96f)};
        fovScale = 2;
        Check(renderer.Status(status) && Configured(), "head motion retains calibrated frame readiness");
        source.PublishConfiguration(renderer);
        Check(locateViews == viewQueries &&
                  !std::memcmp(configuration, source.shared->eyeOffset, sizeof(source.shared->eyeOffset)) &&
                  !std::memcmp(configuration + 6, source.shared->eyeFov, sizeof(source.shared->eyeFov)),
              "session configuration stays immutable across head motion and runtime FOV drift");
        source.shared->recommendedWidth[0] = 777;
        source.PublishConfiguration(renderer);
        Check(source.shared->recommendedWidth[0] == 777,
              "ready IPC eye calibration is not rewritten without a sequence boundary");
        head = Identity();
        head.position.y = 1.7f;
        Check(renderer.Status(status), "sample neutral recording pose");
        source.PublishTracking(renderer, status);
        Check(source.lastHands.head.orientationValid && source.lastHands.hands[0].inputValid &&
                  source.lastHands.hands[1].inputValid && source.lastHands.hands[0].trigger == .7f &&
                  source.lastHands.hands[1].stick[1] == -.3f,
              "actual common host receives head/hand poses and equivalent Touch-style input");
        Check(std::fabs(source.lastHands.hands[0].pose.rotation[4] - 1) < 1e-5f &&
                  std::fabs(source.lastHands.hands[0].pose.rotation[5]) < 1e-5f,
              "a 90-degree grip pitch does not tilt a level pointing hand when aim orientation is level");
        aimOrientation[0] = {0, .70710678f, 0, .70710678f};
        aimOrientation[1] = {0, -.70710678f, 0, .70710678f};
        Check(renderer.Status(status), "sample independent predicted pointing poses for both hands");
        source.PublishTracking(renderer, status);
        Check(source.lastHands.hands[0].pose.position[0] == -.28f &&
                  source.lastHands.hands[1].pose.position[0] == .28f &&
                  std::fabs(source.lastHands.hands[0].pose.rotation[2] + 1) < 1e-5f &&
                  std::fabs(source.lastHands.hands[1].pose.rotation[2] - 1) < 1e-5f,
              "host publishes each grip position with its own aim orientation, independent of grip pitch and "
              "unused aim position");
        Check(source.lastHands.head.rotation[0] == 1 && source.lastHands.head.rotation[4] == 1 &&
                  source.lastHands.head.rotation[8] == 1,
              "controller aim conversion does not alter head orientation");
        invalidGripOrientation = true;
        Check(renderer.Status(status), "sample valid grip positions with unavailable grip orientations");
        Check(state.tracking.HandStatusFlags[0] && state.tracking.HandStatusFlags[1],
              "unused grip orientations cannot invalidate otherwise valid pointing poses");
        invalidGripOrientation = false;
        aimActive[0] = false;
        Check(renderer.Status(status), "sample with the left aim action inactive");
        source.PublishTracking(renderer, status);
        Check(!source.lastHands.hands[0].pose.orientationValid && !source.lastHands.hands[0].inputValid &&
                  source.lastHands.hands[1].inputValid,
              "missing left aim invalidates only the affected hand instead of publishing a wrongly oriented "
              "or stale pose");
        aimActive[0] = true;
        aimOrientationValid[1] = false;
        Check(renderer.Status(status), "sample with right aim orientation unavailable");
        source.PublishTracking(renderer, status);
        Check(source.lastHands.hands[0].inputValid && !source.lastHands.hands[1].pose.orientationValid &&
                  !source.lastHands.hands[1].inputValid,
              "missing right aim orientation does not contaminate left controller tracking");
        aimOrientationValid[1] = true;
        invalidAim[0] = true;
        Check(renderer.Status(status), "sample a non-finite aim quaternion");
        Check(!state.tracking.HandStatusFlags[0] && state.tracking.HandStatusFlags[1] &&
                  !(state.input.ControllerType & ovrControllerType_LTouch),
              "invalid aim quaternion cannot become tracked or drive left-hand controls");
        invalidAim[0] = false;
        gripPositionValid[1] = false;
        Check(renderer.Status(status), "sample an unavailable right grip position");
        Check(state.tracking.HandStatusFlags[0] && !state.tracking.HandStatusFlags[1],
              "missing grip position invalidates only its own hand");
        gripPositionValid[1] = true;
        invalidGripPosition[0] = true;
        Check(renderer.Status(status), "sample a non-finite grip position marked valid by the runtime");
        Check(!state.tracking.HandStatusFlags[0] && state.tracking.HandStatusFlags[1],
              "non-finite grip position cannot become a tracked hand");
        invalidGripPosition[0] = false;
        aimOrientation[0] = aimOrientation[1] = {0, 0, 0, 1};
        Check(renderer.Status(status), "restore neutral aim before downstream compositor tests");
        if (trackingOnly) {
            const auto oldAck = source.shared->recenterAck;
            locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            source.shared->recenterRequest = 1;
            source.PublishTracking(renderer, status);
            Check(source.shared->recenterRequest == 1 && source.shared->recenterAck == oldAck,
                  "invalid-position recenter remains pending");
            locationFlags |= XR_SPACE_LOCATION_POSITION_VALID_BIT;
            Check(renderer.Status(status), "tracking returns before recenter retry");
            source.PublishTracking(renderer, status);
            Check(source.shared->recenterRequest == 0 && renderer.error == 0 &&
                      source.shared->recenterAck == oldAck,
                  "successful recenter clears transient error and waits for new-origin pose");
            Check(renderer.Status(status), "sample a fresh new-origin pose");
            source.PublishTracking(renderer, status);
            Check(source.shared->recenterAck == oldAck + 1,
                  "H2 acknowledges recenter only alongside a fresh pose");
            const auto beforeQueries = poseQueries;
            syncResult = XR_SESSION_NOT_FOCUSED;
            Check(renderer.Status(status), "focus transition keeps rendering alive");
            Check(!state.tracking.HandStatusFlags[0] && !state.tracking.HandStatusFlags[1] &&
                      !state.input.ControllerType && poseQueries == beforeQueries,
                  "unsynchronized actions never publish stale hands or buttons");
            syncResult = XR_SUCCESS;
            Check(renderer.Status(status) && state.input.ControllerType == ovrControllerType_Touch,
                  "actions resume after focus returns");
            Check(FinishIdle() && waits == begins && begins == ends,
                  "tracking frame lifecycle remains balanced");
            state.Close();
            Check(destroyedGrip == 2 && destroyedAim == 2, "both grip/aim spaces are destroyed");
            std::printf("Hitman2 OpenXR tracking: %u checks passed without a game, headset or GPU.\n",
                        checks);
            return 0;
        }
        Check(renderer.EnsureChains(3840, 2160),
              "production OpenXR chains retain the exact original 4K frame size");
        std::vector<unsigned char> fullResolution(std::size_t(3840) * 2160 * 4, 0);
        for (std::size_t n = 0; n < fullResolution.size(); n += 4) {
            fullResolution[n] = static_cast<unsigned char>((n / 4) % 251);
            fullResolution[n + 3] = 255;
        }
        Check(renderer.Upload(0, fullResolution.data(), 3840 * 4),
              "production 4K host upload uses the full original row pitch");
        auto* fullChain = reinterpret_cast<Chain*>(renderer.chains[0]);
        Check(Read(images[fullChain->handle]) == fullResolution,
              "real WARP/OpenXR bridge retains every 4K pixel through the final row without "
              "cropping/downscale");
        fullResolution.clear();
        fullResolution.shrink_to_fit();
        Check(renderer.EnsureChains(64, 64),
              "common renderer creates both production OpenXR-backed eye chains");
        std::vector<unsigned char> blue(64 * 64 * 4);
        for (std::size_t i = 0; i < blue.size(); i += 4) {
            blue[i] = 255;
            blue[i + 3] = 255;
        }
        Check(renderer.Upload(0, blue.data(), 64 * 4) && renderer.Upload(1, blue.data(), 64 * 4),
              "actual upload acquires/waits/renders/releases both OpenXR images");
        Check(calls.find("AIRAIR") != std::string::npos,
              "each uploaded eye follows the exact acquire-wait-release order");
        auto* left = reinterpret_cast<Chain*>(renderer.chains[0]);
        const auto nativeBlue = Read(images[left->handle]);
        Check(nativeBlue[0] > 250 && nativeBlue[1] < 3 && nativeBlue[2] < 3,
              "real GPU blit preserves BGRA colour in the XR-owned image");
        const auto previousFormat = state.format;
        state.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        ovrTextureSwapChainDesc rgbaDesc{};
        rgbaDesc.Width = rgbaDesc.Height = 16;
        ovrTextureSwapChain rgbaChain = nullptr;
        Check(OVR_SUCCESS(CreateChain(renderer.session, renderer.device, &rgbaDesc, &rgbaChain)),
              "runtime offering RGBA swapchains can use the same BGRA capture input");
        auto* rgba = reinterpret_cast<Chain*>(rgbaChain);
        std::vector<unsigned char> red(16 * 16 * 4);
        for (std::size_t i = 0; i < red.size(); i += 4) {
            red[i + 2] = 255;
            red[i + 3] = 255;
        }
        state.context->UpdateSubresource(rgba->texture, 0, nullptr, red.data(), 16 * 4, 0);
        Check(OVR_SUCCESS(CommitChain(renderer.session, rgbaChain)),
              "RGBA runtime image commits with a real GPU colour-format conversion");
        const auto converted = Read(images[rgba->handle]);
        Check(converted[0] > 250 && converted[1] < 3 && converted[2] < 3,
              "RGBA runtime receives red without exchanging red/blue channels");
        DestroyChain(renderer.session, rgbaChain);
        state.format = previousFormat;
        for (unsigned eye = 0; eye < 2; ++eye) {
            renderer.layer.Fov[eye] = renderer.hmd.DefaultEyeFov[eye];
            const auto& offset = renderer.eyeDescription[eye].HmdToEyeOffset;
            renderer.layer.RenderPose[eye] =
                Pose(Compose(head, {{0, 0, 0, 1}, {offset.x, offset.y, offset.z}}));
        }
        MirrorDesc mirrorDesc{OVR_FORMAT_B8G8R8A8_UNORM_SRGB, 160, 90, 0, 2 | 0x40};
        ovrMirrorTexture mirror = nullptr;
        Check(OVR_SUCCESS(CreateMirror(renderer.session, renderer.device, &mirrorDesc, &mirror)),
              "OpenXR provides the existing complete-mirror ABI without LibOVR exports");
        Check(renderer.SubmitStereo(now * 1e-9) && renderer.submitted == 1 && lastProjection.size() == 2 &&
                  projectionSpace == state.world,
              "normal stereo submits two exact captured world poses in an OpenXR projection layer");
        Check(
            std::fabs(lastProjection[0].pose.position.x - renderer.layer.RenderPose[0].Position.x) < 1e-6f &&
                std::fabs(lastProjection[0].fov.angleLeft + std::atan(renderer.layer.Fov[0].LeftTan)) < 1e-6f,
            "submission does not substitute newly sampled eye poses or symmetric FOV");
        auto baseline = Read(reinterpret_cast<Mirror*>(mirror)->texture);
        Check(White(baseline) == 0 && baseline[(45 * 160 + 80) * 4] > 250,
              "rectilinear mirror starts with the complete blue world, without lens distortion");
        const auto oldAcquires = std::count(calls.begin(), calls.end(), 'A');
        Check(renderer.Status(status) && renderer.SubmitStereo(0),
              "committed source layers can be held through an unchanged game frame");
        Check(std::count(calls.begin(), calls.end(), 'A') == oldAcquires,
              "held layers reuse durable source textures without writing released OpenXR images");
        // The common loop used to throttle an already XR-paced frame with a
        // millisecond timer. A short tick interval, especially while waiting
        // for the other captured eye, then sent ZERO layers in FinishIdle.
        // Run its actual submission decision with unchanged durable images.
        for (DWORD interval : {22u, 13u, 11u, 8u})
            for (DWORD elapsed : {0u, 1u, 7u}) {
                Check(renderer.Status(status), "begin next runtime-paced frame with unchanged game captures");
                const bool due = FrameSubmissionDue(false, elapsed, interval);
                if (due)
                    Check(renderer.SubmitStereo(0), "shared loop resubmits the last coherent stereo pair");
                Check(FinishIdle() && actualLayers == 1 && lastProjection.size() == 2,
                      "no empty black frame when rounded source cadence is below the Meta timer threshold");
                Check(!FrameSubmissionDue(false, 100, interval), "closed OpenXR frame cannot submit twice");
            }
        Check(std::count(calls.begin(), calls.end(), 'A') == oldAcquires,
              "all timer-edge holds preserve committed XR image ownership");
        Check(renderer.Status(status) && renderer.SubmitStereo(0) && lastQuads.empty(),
              "the original in-scene HUD needs no compositor quads");
        TheaterPanel::Pose upright, turnedHead, tiltedHead;
        turnedHead.orientation[1] = std::sin(.5f);
        turnedHead.orientation[3] = std::cos(.5f);
        turnedHead.position[0] = .3f;
        tiltedHead.orientation[0] = std::sin(.3f);
        tiltedHead.orientation[3] = std::cos(.3f);
        tiltedHead.position[1] = 1.5f;
        tiltedHead.position[2] = .4f;
        const auto checkCenteredPanel = [&](LONG input, const TheaterPanel::Pose& sample) {
            renderer.panelAnchor.Update(sample, true, 0, input);
            Check(renderer.Status(status) && renderer.SubmitQuad(0) && lastQuads.size() == 1 &&
                      (renderer.quad.Header.Flags & ovrLayerFlag_HeadLocked) &&
                      lastQuads[0].space == state.view,
                  "Meta head lock places the OpenXR panel in view space");
            const auto& pose = lastQuads[0].pose;
            Check(pose.position.x == 0 && pose.position.y == 0 &&
                      pose.position.z == -renderer.panelDistance && pose.orientation.x == 0 &&
                      pose.orientation.y == 0 && pose.orientation.z == 0 && pose.orientation.w == 1 &&
                      lastQuads[0].size.width == renderer.panelWidth &&
                      lastQuads[0].eyeVisibility == XR_EYE_VISIBILITY_BOTH,
                  "menus and movies stay centered for both eyes at the configured size and distance");
        };
        for (LONG input :
             {VRIPC::kInputUnknown, VRIPC::kInputMenu, VRIPC::kInputCinematic, VRIPC::kInputSuspended}) {
            checkCenteredPanel(input, upright);
            checkCenteredPanel(input, turnedHead);
            checkCenteredPanel(input, tiltedHead);
        }
        renderer.panelAnchor.Update(upright, true, 0, VRIPC::kInputMap);
        Check(renderer.Status(status) && renderer.SubmitQuad(0) && lastQuads.size() == 1 &&
                  lastQuads[0].space == state.world,
              "map uses tracking space after a head-locked panel");
        const auto fixedMapPose = lastQuads[0].pose;
        renderer.panelAnchor.Update(turnedHead, true, 0, VRIPC::kInputMap);
        Check(renderer.Status(status) && renderer.SubmitQuad(0) && lastQuads.size() == 1 &&
                  lastQuads[0].space == state.world &&
                  std::memcmp(&lastQuads[0].pose, &fixedMapPose, sizeof(fixedMapPose)) == 0,
              "turning the head leaves the open map fixed");
        renderer.panelAnchor.Update(turnedHead, true, 0, VRIPC::kInputInventory);
        renderer.inventoryOnWrist = true;
        renderer.inventoryPose.position[0] = -.24f;
        Check(renderer.Status(status) && renderer.SubmitQuad(0) && lastQuads.size() == 1 &&
                  lastQuads[0].space == state.world &&
                  lastQuads[0].pose.position.x == renderer.inventoryPose.position[0],
              "wrist inventory stays on the controller");
        renderer.inventoryOnWrist = false;
        checkCenteredPanel(VRIPC::kInputMenu, tiltedHead);
        Check(renderer.EnsureChains(64, 48), "native4:3 screen dimensions rebuild both source chains");
        std::vector<unsigned char> menuPixels(64 * 48 * 4);
        for (unsigned y = 0; y < 48; ++y)
            for (unsigned x = 0; x < 64; ++x) {
                auto* pixel = menuPixels.data() + (y * 64 + x) * 4;
                pixel[3] = 255;
                if (y < 2)
                    pixel[2] = 255;
                else if (y >= 46)
                    pixel[1] = 255;
                else
                    pixel[0] = 255;
            }
        Check(renderer.Upload(0, menuPixels.data(), 64 * 4) && renderer.Status(status) &&
                  renderer.SubmitQuad(0),
              "actual4:3 native screen is uploaded and submitted with the complete mirror");
        const auto menuMirror = Read(reinterpret_cast<Mirror*>(mirror)->texture);
        unsigned top = 0, bottom = 0;
        for (unsigned y = 0; y < 90; ++y)
            for (unsigned x = 0; x < 160; ++x) {
                const auto* pixel = menuMirror.data() + (y * 160 + x) * 4;
                if (y < 20 && pixel[2] > 200 && pixel[0] < 40 && pixel[1] < 40)
                    ++top;
                if (y > 70 && pixel[1] > 200 && pixel[0] < 40 && pixel[2] < 40)
                    ++bottom;
            }
        Check(top > 50 && bottom > 50, "rectilinear native4:3 recording retains thin top/bottom edge rows "
                                       "with letterboxing instead of cropping");
        DestroyMirror(renderer.session, mirror);
        const auto submitted = renderer.submitted;
        render = false;
        Check(renderer.Status(status) && renderer.SubmitQuad(0) && renderer.submitted == submitted &&
                  actualLayers == 0,
              "shouldRender=false ends an empty XR frame without claiming a game-image submission");
        render = true;
        events.push_back(XR_SESSION_STATE_VISIBLE);
        Check(renderer.Status(status), "focus loss retains a valid visible session");
        ovrInputState input{};
        Check(OVR_SUCCESS(Input(renderer.session, ovrControllerType_Touch, &input)) &&
                  !input.ControllerType && !input.Buttons && input.IndexTrigger[0] == 0,
              "focus loss clears controller inputs rather than retaining held triggers/buttons");
        events.push_back(XR_SESSION_STATE_FOCUSED);
        Check(renderer.Status(status), "focus returns without replacing the XR session");
        const auto beforeUnfocusedQueries = poseQueries;
        syncResult = XR_SESSION_NOT_FOCUSED;
        Check(renderer.Status(status),
              "positive OpenXR not-focused result keeps the rendering session alive");
        ovrInputState transient{};
        Check(OVR_SUCCESS(Input(renderer.session, ovrControllerType_Touch, &transient)) &&
                  !transient.ControllerType && !transient.Buttons && transient.IndexTrigger[0] == 0 &&
                  !state.tracking.HandStatusFlags[0] && !state.tracking.HandStatusFlags[1] &&
                  poseQueries == beforeUnfocusedQueries,
              "transient not-focused sync clears hands and buttons without querying stale action values");
        Check(state.tracking.StatusFlags & ovrStatus_OrientationTracked,
              "head rendering survives transient input-focus loss");
        syncResult = XR_SUCCESS;
        Check(renderer.Status(status) && state.input.ControllerType == ovrControllerType_Touch,
              "controller input resumes on the first successful synchronized frame");
        head.position = {.7f, 1.7f, -.4f};
        head.orientation = {0, std::sin(.3f), 0, std::cos(.3f)};
        const auto originalWorld = state.world;
        Check(state.Recenter() && state.world != originalWorld && !Configured(),
              "recenter invalidates the shared calibration boundary until a fresh sample");
        Check(std::fabs(references.back().poseInReferenceSpace.position.x - .7f) < 1e-6f &&
                  std::fabs(references.back().poseInReferenceSpace.position.z + .4f) < 1e-6f &&
                  references.back().poseInReferenceSpace.position.y == 0,
              "recenter changes common yaw/XZ origin without detaching floor-relative head/hands");
        source.PublishConfiguration(renderer);
        Check(!source.shared->hostReady, "recenter cannot leave old eye readiness published");
        Check(renderer.Status(status) && Configured(),
              "fresh head tracking reauthorizes the frozen session calibration after recenter");
        source.PublishConfiguration(renderer);
        Check(source.shared->hostReady &&
                  !std::memcmp(configuration + 6, source.shared->eyeFov, sizeof(source.shared->eyeFov)),
              "recenter republishes the same coherent asymmetric eye calibration");
        events.push_back(XR_SESSION_STATE_STOPPING);
        Check(renderer.Status(status) && !state.running && !Configured() && !begun,
              "STOPPING ends its open frame and session without stale readiness");
        source.PublishConfiguration(renderer);
        Check(!source.shared->hostReady, "stopped OpenXR session cannot authorize game capture");
        Check(JsonString(L"quote\" slash\\ line\n \x041f") ==
                  '"' + std::string("quote\\\" slash\\\\ line\\u000a \\u041f") + '"',
              "probe JSON escapes quotes, slashes, controls and Unicode safely");
    }
    Check(waits == begins && begins == ends, "all production wait/begin/end frames remain balanced through "
                                             "startup, rendering, focus, recenter and stop");
    state.Close();
    Check(images.empty(),
          "all fake XR swapchain image textures are released after the common renderer closes");
    Check(destroyedGrip == 2 && destroyedAim == 2,
          "grip and aim action spaces for both controllers are destroyed on shutdown");
    std::printf("Hitman2 OpenXR common host: %u checks passed; fake XR plus real WARP "
                "upload/composition/recording, no headset/game/input.\n",
                checks);
}
