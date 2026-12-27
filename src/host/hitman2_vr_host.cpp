// Hitman2VRHost.exe (x64): PC VR compositor host for Hitman 2: Silent Assassin.
// Reads alternating-eye kSceneFrame pairs (or monoscopic kUiFrame panels)
// from the game's VRIPC shared mapping, publishes live LibOVR tracking back
// into the mapping for the game's transform hook, and submits either a
// tracked stereo EyeFov layer or a head-locked quad, mirroring the Blood
// Money / Contracts hosts.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include "shared/hands_ipc.hpp"
#include "shared/h2_version.hpp"
#include "shared/controller_input.hpp"
#include "shared/h2_body_turn_settings.hpp"
#include "shared/native_ui_ipc.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include <new>
#define OVR_CAPI_NO_UTILS
#include <OVR_CAPI.h>
#include <OVR_CAPI_D3D.h>
#include "shared/vr_ipc.hpp"
#include "on12_frame_consumer.hpp"
#include "wgc_frame_consumer.hpp"
#include "shared/frame_metrics.hpp"
#include "shared/cpu_timer.hpp"
#include "shared/stereo_pair.hpp"
#include "opaque_mono.hpp"
#include "shared/h2_audio_ipc.hpp"
#include "shared/audio/audio_guard.hpp"
#include "theater_panel.hpp"
#include "game/ui/h2_main_menu_layout.hpp"
#include "meta_runtime.hpp"

#ifdef HITMAN2_OPENXR_HOST
#include "h2_openxr_adapter.hpp"
#include "shared/h2_connection.hpp"
// Complete application mirror for the optional recorder, including VR HUD.
// Other dynamic exports continue to use the Windows API normally.
#define GetProcAddress Hitman2OpenXR::MirrorExport
#include "recording_mirror.hpp"
#undef GetProcAddress
#else
#include "recording_mirror.hpp"
#endif

static_assert(sizeof(void*) == 8, "The PC VR compositor host must be compiled for x64.");
static_assert(sizeof(ovrTrackingState) == 312, "Unexpected LibOVR tracking ABI.");

namespace {
[[maybe_unused]] constexpr int kRuntimeMissing = -91001, kExportMissing = -91002, kGraphicsFailed = -91003;
constexpr int kBadFrame = -91004, kSourceMissing = -91005, kSourceProtocol = -91006;
FILE* logFile = nullptr;
std::wstring outputDirectory;

void Log(const char* message) {
    std::printf("%s\n", message);
    std::fflush(stdout);
    if (logFile) {
        std::fprintf(logFile, "[%lu] %s\n", GetTickCount(), message);
        std::fflush(logFile);
    }
}

template <class T> void Release(T*& resource) {
    if (resource) {
        resource->Release();
        resource = nullptr;
    }
}
template <class T> bool Resolve(HMODULE module, const char* name, T& function) {
    function = reinterpret_cast<T>(GetProcAddress(module, name));
    return function != nullptr;
}

struct FramePollTimer {
    H2On12::Handle timer;
    FramePollTimer() {
        // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, available since Windows 10 1803.
        timer.p = CreateWaitableTimerExW(nullptr, nullptr, 2, TIMER_MODIFY_STATE | SYNCHRONIZE);
    }
    void Wait() {
        LARGE_INTEGER due{};
        due.QuadPart = -10'000; // One millisecond, in 100 ns units.
        if (timer.p && SetWaitableTimer(timer.p, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer.p, 8);
        else
            Sleep(1);
    }
};

bool FrameSubmissionDue(bool updated, std::uint64_t elapsed, std::uint64_t interval) {
#ifdef HITMAN2_OPENXR_HOST
    (void)updated;
    (void)elapsed;
    (void)interval;
    return Hitman2OpenXR::state.frameBegun;
#else
    return updated || elapsed >= interval;
#endif
}

bool FinitePose(const ovrPosef& pose) {
    const auto& q = pose.Orientation;
    const auto& p = pose.Position;
    const float length = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return std::isfinite(length) && length > 0.9f && length < 1.1f && std::isfinite(p.x) &&
           std::isfinite(p.y) && std::isfinite(p.z);
}

ovrVector3f Rotate(const ovrQuatf& q, const ovrVector3f& value) {
    const ovrVector3f twiceCross{2 * (q.y * value.z - q.z * value.y), 2 * (q.z * value.x - q.x * value.z),
                                 2 * (q.x * value.y - q.y * value.x)};
    return {value.x + q.w * twiceCross.x + q.y * twiceCross.z - q.z * twiceCross.y,
            value.y + q.w * twiceCross.y + q.z * twiceCross.x - q.x * twiceCross.z,
            value.z + q.w * twiceCross.z + q.x * twiceCross.y - q.y * twiceCross.x};
}

class Renderer {
  public:
    HMODULE module = nullptr;
    ovrSession session = nullptr;
    bool initialized = false;
    ovrHmdDesc hmd{};
    ovrEyeRenderDesc eyeDescription[2]{};
    ovrSizei recommendedSize[2]{};
    ovrTextureSwapChain chains[2]{};
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    std::vector<ID3D11Texture2D*> textures[2];
    std::vector<std::shared_ptr<H2On12::UploadTarget>> gpuTargets[2];
    unsigned width = 0, height = 0;
    int error = 0;
    char errorText[512] = "Starting PC VR compositor.";
    ovrResult lastSubmit = ovrSuccess;
    ovrSessionStatus previousStatus{};
    bool statusKnown = false;
    unsigned long long submitted = 0;
    FrameMetrics::RateWindow submitRate;
    std::uint64_t uploadCalls = 0, uploadTotalUs = 0, submitTotalUs = 0;
    ovrLayerQuad quad{};
    ovrLayerEyeFov layer{};
    float panelWidth = 2.6f, panelDistance = 2.2f;
    TheaterPanel::Anchor panelAnchor;
    TheaterPanel::Pose inventoryPose;
    bool inventoryOnWrist = false;
    const char* renderMode = "waiting";
    decltype(&ovr_Initialize) initialize = nullptr;
    decltype(&ovr_Shutdown) shutdown = nullptr;
    decltype(&ovr_Create) create = nullptr;
    decltype(&ovr_Destroy) destroy = nullptr;
    decltype(&ovr_SetTrackingOriginType) setOrigin = nullptr;
    decltype(&ovr_GetHmdDesc) getHmd = nullptr;
    decltype(&ovr_GetRenderDesc) getEye = nullptr;
    decltype(&ovr_GetFovTextureSize) getSize = nullptr;
    decltype(&ovr_GetTrackingState) getTracking = nullptr;
    decltype(&ovr_GetTimeInSeconds) getTime = nullptr;
    decltype(&ovr_GetPredictedDisplayTime) getDisplayTime = nullptr;
    decltype(&ovr_GetSessionStatus) getStatus = nullptr;
    decltype(&ovr_GetLastErrorInfo) lastError = nullptr;
    decltype(&ovr_RecenterTrackingOrigin) recenter = nullptr;
    decltype(&ovr_GetInputState) getInput = nullptr;
    decltype(&ovr_CreateTextureSwapChainDX) createChain = nullptr;
    decltype(&ovr_GetTextureSwapChainLength) chainLength = nullptr;
    decltype(&ovr_GetTextureSwapChainCurrentIndex) chainIndex = nullptr;
    decltype(&ovr_GetTextureSwapChainBufferDX) chainBuffer = nullptr;
    decltype(&ovr_CommitTextureSwapChain) commitChain = nullptr;
    decltype(&ovr_DestroyTextureSwapChain) destroyChain = nullptr;
    decltype(&ovr_SubmitFrame) submit = nullptr;

    ~Renderer() { Close(); }
    void Error(int code, const char* text) {
        error = code;
        std::snprintf(errorText, sizeof(errorText), "%s", text);
        Log(errorText);
    }
    void ApiError(ovrResult result, const char* operation) {
        ovrErrorInfo info{};
        if (lastError)
            lastError(&info);
        char message[512];
        std::snprintf(message, sizeof(message), "%s failed (%d): %.420s", operation, result,
                      info.ErrorString);
        Error(result, message);
    }
    bool Hr(HRESULT result, const char* operation) {
        if (SUCCEEDED(result))
            return true;
        char message[256];
        std::snprintf(message, sizeof(message), "%s failed (HRESULT 0x%08lx).", operation,
                      static_cast<unsigned long>(result));
        Error(kGraphicsFailed, message);
        return false;
    }
    void CloseChains() {
        for (unsigned eye = 0; eye < 2; ++eye) {
            gpuTargets[eye].clear();
            for (auto& texture : textures[eye])
                Release(texture);
            textures[eye].clear();
            if (chains[eye] && destroyChain && session)
                destroyChain(session, chains[eye]);
            chains[eye] = nullptr;
        }
        width = height = 0;
        quad = {};
        layer = {};
    }
    void Close() {
        CloseChains();
        Release(context);
        Release(device);
        if (session && destroy)
            destroy(session);
        session = nullptr;
        if (initialized && shutdown)
            shutdown();
        initialized = false;
        if (module)
            FreeLibrary(module);
        module = nullptr;
    }
    bool Connect() {
#ifdef HITMAN2_OPENXR_HOST
        Hitman2OpenXR::SetLog(&Log);
        initialize = &Hitman2OpenXR::Initialize;
        shutdown = &Hitman2OpenXR::Shutdown;
        create = &Hitman2OpenXR::Create;
        destroy = &Hitman2OpenXR::DestroySession;
        setOrigin = &Hitman2OpenXR::SetOrigin;
        getHmd = &Hitman2OpenXR::Hmd;
        getEye = &Hitman2OpenXR::Eye;
        getSize = &Hitman2OpenXR::Size;
        getTracking = &Hitman2OpenXR::Tracking;
        getTime = &Hitman2OpenXR::Time;
        getDisplayTime = &Hitman2OpenXR::DisplayTime;
        getStatus = &Hitman2OpenXR::Status;
        lastError = &Hitman2OpenXR::ErrorInfo;
        recenter = &Hitman2OpenXR::Recenter;
        getInput = &Hitman2OpenXR::Input;
        createChain = &Hitman2OpenXR::CreateChain;
        chainLength = &Hitman2OpenXR::ChainLength;
        chainIndex = &Hitman2OpenXR::ChainIndex;
        chainBuffer = &Hitman2OpenXR::ChainBuffer;
        commitChain = &Hitman2OpenXR::CommitChain;
        destroyChain = &Hitman2OpenXR::DestroyChain;
        submit = &Hitman2OpenXR::Submit;
#else
        const auto runtime = MetaRuntime::Load();
        module = runtime.module;
        if (!module) {
            Error(kRuntimeMissing, runtime.message.c_str());
            return false;
        }
        Log(runtime.message.c_str());
        const char* missing = nullptr;
#define GET(member, name)                                                                                    \
    if (!missing && !Resolve(module, name, member))                                                          \
    missing = name
        GET(initialize, "ovr_Initialize");
        GET(shutdown, "ovr_Shutdown");
        GET(create, "ovr_Create");
        GET(destroy, "ovr_Destroy");
        GET(setOrigin, "ovr_SetTrackingOriginType");
        GET(getHmd, "ovr_GetHmdDesc");
        GET(getEye, "ovr_GetRenderDesc");
        GET(getSize, "ovr_GetFovTextureSize");
        GET(getTracking, "ovr_GetTrackingState");
        GET(getTime, "ovr_GetTimeInSeconds");
        GET(getDisplayTime, "ovr_GetPredictedDisplayTime");
        GET(getStatus, "ovr_GetSessionStatus");
        GET(lastError, "ovr_GetLastErrorInfo");
        GET(recenter, "ovr_RecenterTrackingOrigin");
        GET(getInput, "ovr_GetInputState");
        GET(createChain, "ovr_CreateTextureSwapChainDX");
        GET(chainLength, "ovr_GetTextureSwapChainLength");
        GET(chainIndex, "ovr_GetTextureSwapChainCurrentIndex");
        GET(chainBuffer, "ovr_GetTextureSwapChainBufferDX");
        GET(commitChain, "ovr_CommitTextureSwapChain");
        GET(destroyChain, "ovr_DestroyTextureSwapChain");
        GET(submit, "ovr_SubmitFrame");
#undef GET
        if (missing) {
            char message[160];
            std::snprintf(message, sizeof(message), "Meta runtime is missing export %s.", missing);
            Error(kExportMissing, message);
            return false;
        }
#endif
        ovrInitParams params{};
        params.Flags = ovrInit_RequestVersion;
        params.RequestedMinorVersion = OVR_MINOR_VERSION;
        params.ConnectionTimeoutMS = 2000;
        ovrResult result = initialize(&params);
        if (OVR_FAILURE(result)) {
            ApiError(result, "ovr_Initialize");
            return false;
        }
        initialized = true;
        ovrGraphicsLuid luid{};
        result = create(&session, &luid);
        if (OVR_FAILURE(result)) {
            ApiError(result, "ovr_Create");
            return false;
        }
        result = setOrigin(session, ovrTrackingOrigin_FloorLevel);
        if (OVR_FAILURE(result)) {
            ApiError(result, "ovr_SetTrackingOriginType(FloorLevel)");
            return false;
        }
        hmd = getHmd(session);
        for (unsigned eye = 0; eye < 2; ++eye) {
            eyeDescription[eye] = getEye(session, static_cast<ovrEyeType>(eye), hmd.DefaultEyeFov[eye]);
            recommendedSize[eye] =
                getSize(session, static_cast<ovrEyeType>(eye), hmd.DefaultEyeFov[eye], 1.0f);
        }
        IDXGIFactory1* factory = nullptr;
        if (!Hr(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)),
                "CreateDXGIFactory1"))
            return false;
        IDXGIAdapter1* selected = nullptr;
        for (unsigned index = 0;; ++index) {
            IDXGIAdapter1* adapter = nullptr;
            if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND)
                break;
            if (!adapter)
                break;
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter->GetDesc1(&desc)) &&
                std::memcmp(&desc.AdapterLuid, luid.Reserved, sizeof(luid.Reserved)) == 0) {
                selected = adapter;
                break;
            }
            adapter->Release();
        }
        factory->Release();
        if (!selected) {
            Error(kGraphicsFailed,
                  "The runtime's graphics adapter LUID is unavailable. The host must use the headset's GPU.");
            return false;
        }
        D3D_FEATURE_LEVEL level{};
#ifdef HITMAN2_OPENXR_HOST
        const D3D_FEATURE_LEVEL choices[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                             D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        std::vector<D3D_FEATURE_LEVEL> levels;
        for (auto choice : choices)
            if (choice >= Hitman2OpenXR::state.requirements.minFeatureLevel)
                levels.push_back(choice);
        HRESULT hr = levels.empty() ? E_FAIL
                                    : D3D11CreateDevice(selected, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                                        D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels.data(),
                                                        static_cast<unsigned>(levels.size()),
                                                        D3D11_SDK_VERSION, &device, &level, &context);
#else
        HRESULT hr =
            D3D11CreateDevice(selected, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                              nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context);
#endif
        selected->Release();
        if (!Hr(hr, "D3D11CreateDevice on Meta adapter"))
            return false;
#ifdef HITMAN2_OPENXR_HOST
        if (!Hitman2OpenXR::AttachDevice(device)) {
            ApiError(Hitman2OpenXR::state.error, "OpenXR graphics/session setup");
            return false;
        }
#endif
        char message[240];
        std::snprintf(message, sizeof(message),
                      "PC VR compositor connected: %.64s; IPD %.4f m; refresh %.1f Hz.", hmd.ProductName,
                      eyeDescription[1].HmdToEyeOffset.x - eyeDescription[0].HmdToEyeOffset.x,
                      hmd.DisplayRefreshRate);
        Log(message);
        error = 0;
        std::snprintf(errorText, sizeof(errorText), "PC VR compositor connected; waiting for game frames.");
        return true;
    }
    bool Status(ovrSessionStatus& out) {
        // The installed runtime may append status fields beyond SDK 1.10.
        struct Storage {
            ovrSessionStatus value;
            unsigned char extra[64];
        } storage{};
        ovrResult result = getStatus(session, &storage.value);
        if (OVR_FAILURE(result)) {
            ApiError(result, "ovr_GetSessionStatus");
            return false;
        }
        out = storage.value;
#ifdef HITMAN2_OPENXR_HOST
        // A real runtime view sample, never default symmetric placeholder FOV,
        // authorizes publishing an eye calibration to the game.
        if (Hitman2OpenXR::Configured()) {
            hmd = getHmd(session);
            for (unsigned eye = 0; eye < 2; ++eye) {
                eyeDescription[eye] = getEye(session, static_cast<ovrEyeType>(eye), hmd.DefaultEyeFov[eye]);
                recommendedSize[eye] =
                    getSize(session, static_cast<ovrEyeType>(eye), hmd.DefaultEyeFov[eye], 1.f);
            }
        }
#endif
        if (!statusKnown || std::memcmp(&previousStatus, &out, sizeof(out)) != 0) {
            char message[200];
            std::snprintf(message, sizeof(message),
                          "PC VR session: visible=%d present=%d mounted=%d displayLost=%d shouldQuit=%d.",
                          out.IsVisible, out.HmdPresent, out.HmdMounted, out.DisplayLost, out.ShouldQuit);
            Log(message);
            if (!out.IsVisible) {
#ifdef HITMAN2_OPENXR_HOST
                Log("Headset output is not visible yet. Wear the HMD and bring Hitman 2 VR to the foreground "
                    "in the selected VR runtime.");
#else
                Log("Headset output is not visible yet. Wear the HMD and close the Link desktop/Dash panel.");
#endif
            }
            previousStatus = out;
            statusKnown = true;
        }
        return true;
    }
    bool EnsureChains(unsigned imageWidth, unsigned imageHeight) {
        if (width == imageWidth && height == imageHeight && chains[0] && chains[1])
            return true;
        if (imageWidth < 16 || imageHeight < 16 || imageWidth > VRIPC::kMaxWidth ||
            imageHeight > VRIPC::kMaxHeight) {
            Error(kBadFrame, "Capture dimensions are outside the shared-frame limits.");
            return false;
        }
        CloseChains();
        for (unsigned eye = 0; eye < 2; ++eye) {
            ovrTextureSwapChainDesc desc{};
            desc.Type = ovrTexture_2D;
            desc.Format = OVR_FORMAT_B8G8R8A8_UNORM_SRGB;
            desc.ArraySize = 1;
            desc.Width = static_cast<int>(imageWidth);
            desc.Height = static_cast<int>(imageHeight);
            desc.MipLevels = 1;
            desc.SampleCount = 1;
            desc.StaticImage = ovrFalse;
            desc.MiscFlags = ovrTextureMisc_DX_Typeless;
            desc.BindFlags = ovrTextureBind_DX_RenderTarget;
            ovrResult result = createChain(session, device, &desc, &chains[eye]);
            if (OVR_FAILURE(result)) {
                char operation[128];
                std::snprintf(operation, sizeof(operation), "ovr_CreateTextureSwapChainDX (%u x %u, eye %u)",
                              imageWidth, imageHeight, eye);
                ApiError(result, operation);
                return false;
            }
            int count = 0;
            result = chainLength(session, chains[eye], &count);
            if (OVR_FAILURE(result) || count < 1 || count > 16) {
                ApiError(OVR_FAILURE(result) ? result : ovrError_InvalidParameter,
                         "ovr_GetTextureSwapChainLength");
                return false;
            }
            try {
                textures[eye].resize(static_cast<unsigned>(count), nullptr);
            } catch (const std::bad_alloc&) {
                Error(kGraphicsFailed, "Not enough memory to track the eye swapchain textures.");
                CloseChains();
                return false;
            }
            for (int index = 0; index < count; ++index) {
                result = chainBuffer(session, chains[eye], index, __uuidof(ID3D11Texture2D),
                                     reinterpret_cast<void**>(&textures[eye][static_cast<unsigned>(index)]));
                if (OVR_FAILURE(result)) {
                    ApiError(result, "ovr_GetTextureSwapChainBufferDX");
                    return false;
                }
            }
        }
        width = imageWidth;
        height = imageHeight;
        layer.Header.Type = ovrLayerType_EyeFov;
        layer.Header.Flags = ovrLayerFlag_HighQuality;
        for (unsigned eye = 0; eye < 2; ++eye) {
            layer.ColorTexture[eye] = chains[eye];
            layer.Viewport[eye].Size = {static_cast<int>(width), static_cast<int>(height)};
        }
        quad.Header.Type = ovrLayerType_Quad;
        quad.Header.Flags = ovrLayerFlag_HighQuality | ovrLayerFlag_HeadLocked;
        quad.ColorTexture = chains[0];
        quad.Viewport = {};
        quad.Viewport.Size = {static_cast<int>(width), static_cast<int>(height)};
        quad.QuadPoseCenter = {};
        quad.QuadPoseCenter.Orientation.w = 1;
        quad.QuadPoseCenter.Position.z = -panelDistance;
        quad.QuadSize = {panelWidth, panelWidth * static_cast<float>(height) / static_cast<float>(width)};
        char message[128];
        std::snprintf(message, sizeof(message), "Two eye swapchains created: %u x %u BGRA sRGB.", width,
                      height);
        Log(message);
        return true;
    }
    bool Upload(unsigned eye, const unsigned char* pixels, unsigned stride) {
        const auto uploadStart = FrameMetrics::Counter();
        int index = 0;
        ovrResult result = chainIndex(session, chains[eye], &index);
        if (OVR_FAILURE(result)) {
            ApiError(result, "ovr_GetTextureSwapChainCurrentIndex");
            return false;
        }
        if (index < 0 || static_cast<unsigned>(index) >= textures[eye].size()) {
            Error(kBadFrame, "Meta returned an invalid swapchain texture index.");
            return false;
        }
        context->UpdateSubresource(textures[eye][static_cast<unsigned>(index)], 0, nullptr, pixels, stride,
                                   0);
        result = commitChain(session, chains[eye]);
        if (OVR_FAILURE(result)) {
            ApiError(result, "ovr_CommitTextureSwapChain");
            return false;
        }
        uploadTotalUs += FrameMetrics::Microseconds(uploadStart);
        ++uploadCalls;
        return true;
    }
    bool UploadGPU(unsigned eye, ID3D11Texture2D* image,
                   const std::shared_ptr<H2On12::ImageLease>& lease = {}, unsigned cropX = 0,
                   unsigned cropY = 0, bool scope = false) {
        const auto start = FrameMetrics::Counter();
        OpaqueMono::Rect fit{};
        if (scope) {
            float aspect = 0;
            if (!PrepareOpaqueMono(aspect))
                return false;
            fit = OpaqueMono::Fit(width, height, aspect, float(width) / height);
        }
        int index = 0;
        const auto result = chainIndex(session, chains[eye], &index);
        if (OVR_FAILURE(result) || index < 0 || static_cast<unsigned>(index) >= textures[eye].size())
            return false;
        auto* texture = textures[eye][static_cast<unsigned>(index)];
        if (lease) {
            try {
                gpuTargets[eye].resize(textures[eye].size());
                auto& target = gpuTargets[eye][static_cast<unsigned>(index)];
                if (!target) {
                    auto created = std::make_shared<H2On12::UploadTarget>();
                    if (!created->Create(device, texture))
                        return false;
                    target = std::move(created);
                }
                if (!lease->Draw(target->rtv.p, width, height, cropX, cropY, fit) ||
                    (target->intermediate.p && !H2On12::CopyTo(context, texture, target->intermediate.p)))
                    return false;
            } catch (const std::bad_alloc&) {
                return false;
            }
        } else if (!H2On12::CopyTo(context, texture, image))
            return false;
        if (OVR_FAILURE(commitChain(session, chains[eye])))
            return false;
        uploadTotalUs += FrameMetrics::Microseconds(start);
        ++uploadCalls;
        return true;
    }
    std::vector<std::uint32_t> opaquePixels;
    bool PrepareOpaqueMono(float& aspect) {
        const auto& left = hmd.DefaultEyeFov[0];
        const auto& right = hmd.DefaultEyeFov[1];
        const float horizontal = std::max({left.LeftTan, left.RightTan, right.LeftTan, right.RightTan});
        const float vertical = std::max({left.UpTan, left.DownTan, right.UpTan, right.DownTan});
        if (!std::isfinite(horizontal + vertical) || horizontal <= 0 || vertical <= 0)
            return false;
        layer = {};
        layer.Header.Type = ovrLayerType_EyeFov;
        layer.Header.Flags = ovrLayerFlag_HighQuality | ovrLayerFlag_HeadLocked;
        for (unsigned eye = 0; eye < 2; ++eye) {
            layer.ColorTexture[eye] = chains[0];
            layer.Viewport[eye].Size = {static_cast<int>(width), static_cast<int>(height)};
            layer.Fov[eye] = {vertical, vertical, horizontal, horizontal};
            layer.RenderPose[eye].Orientation.w = 1;
        }
        aspect = horizontal / vertical;
        return true;
    }
    bool UploadOpaqueMono(const unsigned char* pixels, unsigned stride) {
        float aspect = 0;
        if (!PrepareOpaqueMono(aspect))
            return false;
        try {
            if (!OpaqueMono::Compose(pixels, width, height, stride, aspect, opaquePixels))
                return false;
        } catch (const std::bad_alloc&) {
            Error(kGraphicsFailed,
                  "Not enough memory to compose the native scope image at its original resolution.");
            return false;
        }
        return Upload(0, reinterpret_cast<const unsigned char*>(opaquePixels.data()), width * 4);
    }
    void SetRenderMode(const char* mode) {
        if (std::strcmp(renderMode, mode) == 0)
            return;
        const bool previousScene =
            std::strcmp(renderMode, "scene") == 0 || std::strcmp(renderMode, "scene_hold") == 0;
        const bool nextScene = std::strcmp(mode, "scene") == 0 || std::strcmp(mode, "scene_hold") == 0;
        renderMode = mode;
        // Receiving the next half-pair is routine; keep its detailed state in
        // status JSON without flushing a log line on every eye transition.
        if (previousScene && nextScene)
            return;
        char message[160];
        std::snprintf(message, sizeof(message), "Compositor render mode: %s.", mode);
        Log(message);
        if (std::strcmp(mode, "stale") == 0)
            Log("Source frames stopped updating; holding the last committed layer. Return focus to the game "
                "window.");
    }
    bool SubmitQuad(double) {
        TheaterPanel::Pose pose;
        const bool worldPanel =
            panelAnchor.context == VRIPC::kInputMap || panelAnchor.context == VRIPC::kInputInventory;
        if (inventoryOnWrist || (worldPanel && panelAnchor.Locate(panelDistance, pose))) {
            if (inventoryOnWrist)
                pose = inventoryPose;
            quad.Header.Flags = ovrLayerFlag_HighQuality;
            quad.QuadPoseCenter.Orientation = {pose.orientation[0], pose.orientation[1], pose.orientation[2],
                                               pose.orientation[3]};
            quad.QuadPoseCenter.Position = {pose.position[0], pose.position[1], pose.position[2]};
        } else {
            // Menus and movies follow the headset at display time. This offset
            // is relative to the view, so it must exclude the sampled head pose.
            quad.Header.Flags = ovrLayerFlag_HighQuality | ovrLayerFlag_HeadLocked;
            quad.QuadPoseCenter = {};
            quad.QuadPoseCenter.Orientation.w = 1;
            quad.QuadPoseCenter.Position.z = -panelDistance;
        }
        const float size = inventoryOnWrist ? .58f : panelWidth;
        quad.QuadSize = {size, size * static_cast<float>(height) / static_cast<float>(width)};
        const ovrLayerHeader* layers[] = {&quad.Header};
        ovrViewScaleDesc scale{};
        scale.HmdSpaceToWorldScaleInMeters = 1.0f;
        const auto submitStart = FrameMetrics::Counter();
        lastSubmit = submit(session, static_cast<long long>(submitted + 1), &scale, layers, 1);
        if (OVR_FAILURE(lastSubmit)) {
            ApiError(lastSubmit, "ovr_SubmitFrame");
            return false;
        }
        submitTotalUs += FrameMetrics::Microseconds(submitStart);
#ifdef HITMAN2_OPENXR_HOST
        if (!Hitman2OpenXR::LastSubmissionHadLayers())
            return true;
#endif
        submitRate.Observe(GetTickCount());
        ++submitted;
        return true;
    }
    bool SubmitStereo(double sampleTime) {
        panelAnchor.Reset();
        layer.SensorSampleTime = sampleTime;
        const ovrLayerHeader* layers[] = {&layer.Header};
        const bool mono = (layer.Header.Flags & ovrLayerFlag_HeadLocked) != 0;
        ovrViewScaleDesc scale{};
        scale.HmdSpaceToWorldScaleInMeters = 1.0f;
        if (!mono)
            for (unsigned eye = 0; eye < 2; ++eye)
                scale.HmdToEyeOffset[eye] = eyeDescription[eye].HmdToEyeOffset;
        const auto submitStart = FrameMetrics::Counter();
        lastSubmit = submit(session, static_cast<long long>(submitted + 1), &scale, layers, 1);
        if (OVR_FAILURE(lastSubmit)) {
            ApiError(lastSubmit, "ovr_SubmitFrame");
            return false;
        }
        submitTotalUs += FrameMetrics::Microseconds(submitStart);
#ifdef HITMAN2_OPENXR_HOST
        if (!Hitman2OpenXR::LastSubmissionHadLayers())
            return true;
#endif
        submitRate.Observe(GetTickCount());
        ++submitted;
        return true;
    }
};

struct Source {
    HANDLE mapping = nullptr, process = nullptr;
    VRIPC::SharedFrames* shared = nullptr;
    DWORD pid = 0;
    HANDLE uiMapping = nullptr;
    NativeUIIPC::Shared* ui = nullptr;
    NativeUIIPC::Frame uiFrame{};
    DWORD uiConnectTick = 0;
    ControllerInput::Context nativeContext = ControllerInput::Context::Suspended;
    unsigned nativeBlocked = 0;
    bool nativeStickBlocked[2]{}, nativePicker = false;
    bool recenterAwaitingPose = false;
    // 6DOF hands channel: the compositor host is the single producer of
    // controller poses (same tracking state the head pose uses).
    HandsIPC::SharedTracking* hands = nullptr;
    Hands::TrackingFrame lastHands{};
    std::uint64_t handsPublished = 0;
    bool fireAllowed[2]{};
    DWORD fireInputTick = 0;
    void PublishFilteredHands() {
        if (!hands)
            return;
        auto frame = lastHands;
        const DWORD now = GetTickCount();
        // Fire arming zeroes the published trigger so immersive consumers never
        // see a stale level after the mouse-click path released the weapon.
        for (unsigned hand = 0; hand < 2; ++hand)
            if (!fireAllowed[hand] || now - fireInputTick > 100)
                frame.hands[hand].trigger = 0;
        const LONG consumer = InterlockedCompareExchange(&hands->consumerHeartbeatTick, 0, 0);
        InterlockedExchange(
            &hands->connected,
            consumer != 0 && now - static_cast<DWORD>(consumer) <= HandsIPC::ConsumerTimeoutMs ? 1 : 0);
        HandsIPC::PublishFrame(hands, frame);
        ++handsPublished;
    }
    // Arms the game-side trigger levels (mapper fire[]) between tracking polls.
    void SetFire(bool left, bool right, DWORD now) {
        const bool changed = fireAllowed[0] != left || fireAllowed[1] != right;
        fireAllowed[0] = left;
        fireAllowed[1] = right;
        fireInputTick = now;
        if (changed)
            PublishFilteredHands();
    }
    void PublishHands(const Renderer& renderer, const ovrTrackingState& tracking,
                      const ovrSessionStatus& sessionStatus) {
        if (!FinitePose(tracking.HeadPose.ThePose))
            return;
        const DWORD now = GetTickCount();
        Hands::TrackingFrame frame{};
        const auto& head = tracking.HeadPose.ThePose;
        const float quat[4] = {head.Orientation.x, head.Orientation.y, head.Orientation.z,
                               head.Orientation.w};
        Hands::RotationFromQuat(quat, frame.head.rotation);
        frame.head.position[0] = head.Position.x;
        frame.head.position[1] = head.Position.y;
        frame.head.position[2] = head.Position.z;
        frame.head.sensorTime = tracking.HeadPose.TimeInSeconds;
        frame.head.tick = now;
        frame.head.orientationValid = (tracking.StatusFlags & ovrStatus_OrientationTracked) != 0;
        frame.head.positionValid = (tracking.StatusFlags & ovrStatus_PositionTracked) != 0;
        for (int hand = 0; hand < 2; ++hand) {
            const unsigned int flags = tracking.HandStatusFlags[hand];
            const ovrPosef& pose = tracking.HandPoses[hand].ThePose;
            if ((flags & ovrStatus_OrientationTracked) != 0 && (flags & ovrStatus_PositionTracked) != 0 &&
                FinitePose(pose)) {
                const float rotation[4] = {pose.Orientation.x, pose.Orientation.y, pose.Orientation.z,
                                           pose.Orientation.w};
                Hands::RotationFromQuat(rotation, frame.hands[hand].pose.rotation);
                frame.hands[hand].pose.position[0] = pose.Position.x;
                frame.hands[hand].pose.position[1] = pose.Position.y;
                frame.hands[hand].pose.position[2] = pose.Position.z;
                frame.hands[hand].pose.sensorTime = tracking.HandPoses[hand].TimeInSeconds;
                frame.hands[hand].pose.tick = now;
                frame.hands[hand].pose.orientationValid = true;
                frame.hands[hand].pose.positionValid = true;
            }
            if (!renderer.getInput)
                continue;
            const ovrControllerType type = hand == 0 ? ovrControllerType_LTouch : ovrControllerType_RTouch;
            // The installed runtime may append fields beyond SDK 1.10.
            struct Storage {
                ovrInputState value;
                unsigned char extra[64];
            } storage{};
            if (OVR_FAILURE(renderer.getInput(renderer.session, type, &storage.value)))
                continue;
            const ovrInputState& input = storage.value;
            if ((input.ControllerType & type) == 0)
                continue;
            const float trigger = input.IndexTrigger[hand], grip = input.HandTrigger[hand];
            const float stickX = input.Thumbstick[hand].x, stickY = input.Thumbstick[hand].y;
            const bool ranged = trigger >= -0.01f && trigger <= 1.01f && grip >= -0.01f && grip <= 1.01f &&
                                stickX >= -1.01f && stickX <= 1.01f && stickY >= -1.01f && stickY <= 1.01f &&
                                std::isfinite(trigger) && std::isfinite(grip) && std::isfinite(stickX) &&
                                std::isfinite(stickY);
            if (!ranged)
                continue;
            frame.hands[hand].trigger = trigger;
            frame.hands[hand].grip = grip;
            frame.hands[hand].stick[0] = stickX;
            frame.hands[hand].stick[1] = stickY;
            frame.hands[hand].buttons = input.Buttons & (hand == 0 ? ovrButton_LMask : ovrButton_RMask);
            frame.hands[hand].touches =
                input.Touches & (hand == 0 ? (ovrTouch_LButtonMask | ovrTouch_LPoseMask)
                                           : (ovrTouch_RButtonMask | ovrTouch_RPoseMask));
            frame.hands[hand].inputValid = true;
        }
        frame.present = sessionStatus.HmdPresent != 0;
        frame.mounted = sessionStatus.HmdMounted != 0;
        frame.tick = now;
        lastHands = frame;
        PublishFilteredHands();
    }
    void UpdateUI(DWORD now) {
        if (!ui && now - uiConnectTick >= 500) {
            uiConnectTick = now;
            wchar_t name[100];
            NativeUIIPC::Name(name, 100, pid);
            uiMapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
            if (uiMapping)
                ui = static_cast<NativeUIIPC::Shared*>(
                    MapViewOfFile(uiMapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(NativeUIIPC::Shared)));
            if (!ui && uiMapping) {
                CloseHandle(uiMapping);
                uiMapping = nullptr;
            }
        }
        if (!NativeUIIPC::Compatible(ui, pid)) {
            if (ui)
                UnmapViewOfFile(ui);
            if (uiMapping)
                CloseHandle(uiMapping);
            ui = nullptr;
            uiMapping = nullptr;
            uiFrame = {};
            return;
        }
        InterlockedExchange(&ui->hostPid, GetCurrentProcessId());
        InterlockedExchange(&ui->hostTick, now);
        NativeUIIPC::Frame next;
        if (NativeUIIPC::Read(ui, next))
            uiFrame = next;
    }
    bool NavigateAction(int direction, DWORD now) {
        if (!NativeUIIPC::Compatible(ui, pid) || !NativeUIIPC::Fresh(uiFrame, now) ||
            !NativeUIIPC::ValidActions(uiFrame.actions) || !direction)
            return false;
        if (InterlockedCompareExchange(&ui->command, 0, 0))
            return true;
        InterlockedExchange(&ui->actionPanelSerial, uiFrame.actions.serial);
        InterlockedExchange(&ui->actionPanelSelected, uiFrame.actions.selected);
        InterlockedExchange(&ui->commandTick, now);
        MemoryBarrier();
        InterlockedCompareExchange(&ui->command,
                                   static_cast<LONG>(direction < 0 ? NativeUIIPC::Command::ActionPrevious
                                                                   : NativeUIIPC::Command::ActionNext),
                                   0);
        return true;
    }
    bool PublishNativeControls(const ControllerInput::Input& input, const ControllerInput::Settings& settings,
                               ControllerInput::Context context, DWORD now, bool previewInventory = false,
                               bool closeHeldInventory = false, bool wristInventory = false,
                               bool wristHud = false, unsigned opticMovement = 0) {
        const bool active = context == ControllerInput::Context::Map ||
                            context == ControllerInput::Context::Optic ||
                            context == ControllerInput::Context::Inventory;
        unsigned mask = 0;
        if (active) {
            if (context == ControllerInput::Context::Optic) {
                if (input.rightY > settings.menuThreshold)
                    mask |= NativeUIIPC::ZoomIn;
                if (input.rightY < -settings.menuThreshold)
                    mask |= NativeUIIPC::ZoomOut;
            } else {
                if (input.rightTrigger > settings.trigger)
                    mask |= NativeUIIPC::ZoomIn;
                if (input.leftTrigger > settings.trigger)
                    mask |= NativeUIIPC::ZoomOut;
            }
            if ((input.buttons & ControllerInput::A) ||
                (context == ControllerInput::Context::Inventory && input.rightTrigger > settings.trigger))
                mask |= NativeUIIPC::Select;
            if (input.buttons & ControllerInput::X)
                mask |= NativeUIIPC::Legend;
            if (context == ControllerInput::Context::Map && (input.buttons & ControllerInput::Y))
                mask |= NativeUIIPC::FloorMenu;
            if (input.buttons & (ControllerInput::B | ControllerInput::Menu))
                mask |= NativeUIIPC::Back;
        }
        const bool picker = context == ControllerInput::Context::Map && NativeUIIPC::Fresh(uiFrame, now) &&
                            (uiFrame.enabled & NativeUIIPC::FloorPicker);
        if (context != nativeContext || picker != nativePicker) {
            nativeBlocked = mask;
            nativeContext = context;
            nativePicker = picker;
            nativeStickBlocked[0] = std::hypot(input.leftX, input.leftY) > settings.deadzone;
            nativeStickBlocked[1] = std::hypot(input.rightX, input.rightY) > settings.deadzone;
        }
        nativeBlocked &= mask;
        mask &= ~nativeBlocked;
        mask |= opticMovement;
        if (previewInventory)
            mask |= NativeUIIPC::PreviewInventory;
        if (wristInventory)
            mask |= NativeUIIPC::WristInventory;
        if (wristHud)
            mask |= NativeUIIPC::WristHud;
        if (closeHeldInventory && context == ControllerInput::Context::Inventory)
            mask |= NativeUIIPC::Back;
        if (std::hypot(input.leftX, input.leftY) <= settings.deadzone)
            nativeStickBlocked[0] = false;
        if (std::hypot(input.rightX, input.rightY) <= settings.deadzone)
            nativeStickBlocked[1] = false;
        if (!NativeUIIPC::Compatible(ui, pid) || !NativeUIIPC::Fresh(uiFrame, now))
            return false;
        const auto axis = [&](float v, unsigned side) {
            return active && !nativeStickBlocked[side]
                       ? static_cast<LONG>(
                             (std::fabs(v) > settings.deadzone
                                  ? std::copysign(
                                        (std::fabs(v) - settings.deadzone) / (1.f - settings.deadzone), v)
                                  : 0.f) *
                             1000.f)
                       : 0L;
        };
        InterlockedIncrement(&ui->controlSequence);
        MemoryBarrier();
        ui->leftX = axis(input.leftX, 0);
        ui->leftY = axis(input.leftY, 0);
        ui->rightX = axis(input.rightX, 1);
        ui->rightY = axis(input.rightY, 1);
        ui->buttons = mask;
        ui->controlTick = now;
        MemoryBarrier();
        InterlockedIncrement(&ui->controlSequence);
        return active;
    }
    ~Source() {
        if (ui)
            UnmapViewOfFile(ui);
        if (uiMapping)
            CloseHandle(uiMapping);
        if (shared) {
            InterlockedExchange(&shared->hostReady, 0);
            UnmapViewOfFile(shared);
        }
        // A mapped view keeps the section alive after the host is gone; the
        // consumer would poll the stale heartbeat for the full timeout. An
        // explicit shutdown makes it detach and reopen immediately.
        if (hands) {
            InterlockedExchange(&hands->shutdown, 1);
            InterlockedExchange(&hands->hostPid, 0);
            UnmapViewOfFile(hands);
        }
        if (mapping)
            CloseHandle(mapping);
        if (process)
            CloseHandle(process);
    }
    bool Open(DWORD gamePid, bool publishHands) {
        pid = gamePid;
        process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (!process) {
            Log("Cannot open the source game process.");
            return false;
        }
        wchar_t name[100];
        VRIPC::MappingName(name, 100, pid);
        const DWORD deadline = GetTickCount() + 5000;
        do {
            mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
            if (mapping)
                break;
            if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT)
                break;
            Sleep(50);
        } while (static_cast<LONG>(deadline - GetTickCount()) > 0);
        if (!mapping) {
            Log("The game's VR capture mapping is absent. Enable capture with F9 first.");
            return false;
        }
        // Inspect only the fixed header first. An older, smaller transport
        // cannot be mapped at the current capacity and needs an explicit
        // protocol error rather than a misleading buffer-allocation error.
        auto* header = static_cast<VRIPC::SharedFrames*>(
            MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, offsetof(VRIPC::SharedFrames, eyes)));
        if (!header) {
            Log("Cannot map the game's VR capture header.");
            return false;
        }
        const bool compatible = header->magic == VRIPC::kMagic && header->version == VRIPC::kVersion &&
                                header->bytes == sizeof(VRIPC::SharedFrames) && header->gamePid == pid;
        UnmapViewOfFile(header);
        if (!compatible) {
            Log("Game capture and VR host use incompatible IPC versions; use the DLL and host from the same "
                "package.");
            return false;
        }
        shared = static_cast<VRIPC::SharedFrames*>(
            MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(VRIPC::SharedFrames)));
        if (!shared) {
            Log("Cannot map the game's VR frame buffers.");
            return false;
        }
        if (shared->magic != VRIPC::kMagic || shared->version != VRIPC::kVersion ||
            shared->bytes != sizeof(VRIPC::SharedFrames) || shared->gamePid != pid) {
            InterlockedExchange(&shared->hostError, kSourceProtocol);
            Log("Game capture and VR host use incompatible IPC versions.");
            return false;
        }
        InterlockedExchange(&shared->hostReady, 0);
        InterlockedExchange(&shared->hostError, 0);
        InterlockedExchange(&shared->hostSubmittedFrames, 0);
        InterlockedExchange(&shared->trackingTick, 0);
        InterlockedExchange(&shared->trackingSequence, 0);
        InterlockedExchange(&shared->recenterRequest, 0);
        InterlockedExchange(&shared->recenterAck, 0);
        if (publishHands) {
            hands = HandsIPC::CreateProducer(pid);
            if (hands)
                Log("6DOF hands channel claimed; publishing controller poses.");
            else
                Log("Hands channel unavailable; the game runs without hand tracking.");
        }
        return true;
    }
    bool Running() const {
        return shared && InterlockedCompareExchange(&shared->captureEnabled, 0, 0) != 0 &&
               InterlockedCompareExchange(&shared->shutdown, 0, 0) == 0 &&
               WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    }
    void PublishConfiguration(const Renderer& renderer) {
#ifdef HITMAN2_OPENXR_HOST
        if (!Hitman2OpenXR::Configured()) {
            InterlockedExchange(&shared->hostReady, 0);
            return;
        }
        if (InterlockedCompareExchange(&shared->hostReady, 0, 0))
            return;
#endif
        for (unsigned eye = 0; eye < 2; ++eye) {
            const auto& offset = renderer.eyeDescription[eye].HmdToEyeOffset;
            const auto& fov = renderer.hmd.DefaultEyeFov[eye];
            shared->eyeOffset[eye][0] = offset.x;
            shared->eyeOffset[eye][1] = offset.y;
            shared->eyeOffset[eye][2] = offset.z;
            shared->eyeFov[eye][0] = fov.LeftTan;
            shared->eyeFov[eye][1] = fov.RightTan;
            shared->eyeFov[eye][2] = fov.UpTan;
            shared->eyeFov[eye][3] = fov.DownTan;
            shared->recommendedWidth[eye] = static_cast<unsigned>(renderer.recommendedSize[eye].w);
            shared->recommendedHeight[eye] = static_cast<unsigned>(renderer.recommendedSize[eye].h);
        }
        MemoryBarrier();
        InterlockedExchange(&shared->hostReady, 1);
    }
    // Latest predicted head pose for the game's transform hook; also serves
    // F7 recenter requests from the game and feeds the hands channel.
    void PublishTracking(Renderer& renderer, const ovrSessionStatus& sessionStatus) {
        if (!recenterAwaitingPose && InterlockedCompareExchange(&shared->recenterRequest, 0, 0) != 0) {
            ovrResult result = renderer.recenter ? renderer.recenter(renderer.session) : ovrSuccess;
            if (OVR_FAILURE(result))
                renderer.ApiError(result, "ovr_RecenterTrackingOrigin");
            else {
#ifdef HITMAN2_OPENXR_HOST
                if (renderer.error == ovrError_InvalidOperation && !Hitman2OpenXR::state.error)
                    renderer.error = 0;
#endif
                InterlockedExchange(&shared->recenterRequest, 0);
                // The SDK origin changed, but the shared pose still belongs
                // to the old origin. Acknowledge only with the first valid
                // sample in the new origin, never repeat the SDK recenter
                // while waiting for tracking to return.
                recenterAwaitingPose = true;
                renderer.panelAnchor.Reset();
                renderer.panelAnchor.tracked = false;
            }
        }
        const double displayTime =
            renderer.getDisplayTime(renderer.session, static_cast<long long>(renderer.submitted + 1));
        const ovrTrackingState tracking = renderer.getTracking(renderer.session, displayTime, ovrFalse);
        PublishHands(renderer, tracking, sessionStatus);
        if (!(tracking.StatusFlags & ovrStatus_OrientationTracked) ||
            !FinitePose(tracking.HeadPose.ThePose)) {
            renderer.panelAnchor.Update(
                {}, false, static_cast<std::uint32_t>(InterlockedCompareExchange(&shared->recenterAck, 0, 0)),
                InterlockedCompareExchange(&shared->inputContext, 0, 0));
            // Do not let the game accept an old-origin pose as fresh while a
            // successful recenter is waiting for its first tracked sample.
            if (InterlockedCompareExchange(&shared->trackingTick, 0, 0) != 0) {
                InterlockedIncrement(&shared->trackingSequence);
                InterlockedExchange(&shared->trackingTick, 0);
                InterlockedIncrement(&shared->trackingSequence);
            }
            return;
        }
        const auto& q = tracking.HeadPose.ThePose.Orientation;
        const auto& p = tracking.HeadPose.ThePose.Position;
        InterlockedIncrement(&shared->trackingSequence);
        shared->trackingOrientation[0] = q.x;
        shared->trackingOrientation[1] = q.y;
        shared->trackingOrientation[2] = q.z;
        shared->trackingOrientation[3] = q.w;
        shared->trackingPosition[0] = p.x;
        shared->trackingPosition[1] = p.y;
        shared->trackingPosition[2] = p.z;
        MemoryBarrier();
        InterlockedExchange(&shared->trackingTick, static_cast<LONG>(GetTickCount()));
        // The game brackets HeadPose() with recenterAck reads. Publishing the
        // new epoch while the pose sequence is odd makes either the pose or
        // that epoch check reject every old/new-origin mixture.
        const bool acknowledgedRecenter = recenterAwaitingPose;
        if (acknowledgedRecenter) {
            InterlockedIncrement(&shared->recenterAck);
            recenterAwaitingPose = false;
        }
        InterlockedIncrement(&shared->trackingSequence);
        if (acknowledgedRecenter)
            Log("Tracking origin recentered at the game's request.");
        TheaterPanel::Pose panelHead;
        panelHead.orientation[0] = q.x;
        panelHead.orientation[1] = q.y;
        panelHead.orientation[2] = q.z;
        panelHead.orientation[3] = q.w;
        panelHead.position[0] = p.x;
        panelHead.position[1] = p.y;
        panelHead.position[2] = p.z;
        renderer.panelAnchor.Update(
            panelHead, (tracking.StatusFlags & ovrStatus_PositionTracked) != 0,
            static_cast<std::uint32_t>(InterlockedCompareExchange(&shared->recenterAck, 0, 0)),
            InterlockedCompareExchange(&shared->inputContext, 0, 0));
    }
};

struct CapturedEye {
    FrameMetrics::RateWindow sourceRate;
    std::uint64_t readCalls = 0, readTotalUs = 0, rejectedReads = 0;
    LONG sequence = 0, cpuSequence = 0;
    VRIPC::EyeMetadata metadata{};
    std::vector<unsigned char> pixels;
    std::vector<unsigned char> readScratch;
    bool allocationFailed = false;
    H2On12::Object<ID3D11Texture2D> gpuTexture;
    std::shared_ptr<H2On12::ImageLease> gpuLease;
    H2On12::Backend gpuBackend = H2On12::Backend::On12;
    bool on12Transport = false;
    bool wgcTransport = false;
    unsigned cropX = 0, cropY = 0;
};
using CommittedFrames = StereoPair::CommittedFrames<VRIPC::EyeMetadata>;

bool ValidMetadata(const VRIPC::EyeMetadata& metadata, bool stereo) {
    std::size_t bytes = 0;
    if (metadata.width < 16 || metadata.height < 16 || metadata.width > VRIPC::kMaxWidth ||
        metadata.height > VRIPC::kMaxHeight ||
        !VRIPC::ImageBytes(metadata.width, metadata.height, metadata.stride, bytes) || metadata.frameId == 0)
        return false;
    if (metadata.poseValid == VRIPC::kUiFrame || metadata.poseValid == VRIPC::kContextFrame ||
        metadata.poseValid == VRIPC::kScopeFrame)
        return !stereo;
    if (metadata.poseValid != VRIPC::kSceneFrame)
        return false;
    if (!std::isfinite(metadata.sensorTime) || metadata.sensorTime < 0)
        return false;
    for (float position : metadata.headPosition)
        if (!std::isfinite(position))
            return false;
    for (float tangent : metadata.fov)
        if (!std::isfinite(tangent) || tangent <= 0.01f || tangent > 10.0f)
            return false;
    const double squared = double(metadata.headOrientation[0]) * metadata.headOrientation[0] +
                           double(metadata.headOrientation[1]) * metadata.headOrientation[1] +
                           double(metadata.headOrientation[2]) * metadata.headOrientation[2] +
                           double(metadata.headOrientation[3]) * metadata.headOrientation[3];
    return squared > 0.9 && squared < 1.1;
}

bool ReadEye(const VRIPC::EyeFrame& shared, CapturedEye& eye, DWORD minimumTick) {
    auto* sequence = const_cast<volatile LONG*>(&shared.sequence);
    const LONG before = InterlockedCompareExchange(sequence, 0, 0);
    if (before == 0 || (before & 1) != 0 || before == eye.cpuSequence)
        return false;
    const auto readStart = FrameMetrics::Counter();
    VRIPC::EyeMetadata metadata{};
    std::memcpy(&metadata, &shared.metadata, sizeof(metadata));
    if (!ValidMetadata(metadata, false) || static_cast<LONG>(metadata.tick - minimumTick) < 0)
        return false;
    if ((eye.wgcTransport || eye.on12Transport) &&
        (static_cast<LONG>(metadata.tick - eye.metadata.tick) < 0 ||
         (eye.metadata.poseValid == VRIPC::kSceneFrame && metadata.poseValid == VRIPC::kSceneFrame &&
          metadata.frameId <= eye.metadata.frameId))) {
        MemoryBarrier();
        if (InterlockedCompareExchange(sequence, 0, 0) == before)
            eye.cpuSequence = before;
        return false;
    }
    const std::size_t bytes = static_cast<std::size_t>(metadata.stride) * metadata.height;
    try {
        eye.readScratch.resize(bytes);
    } catch (const std::bad_alloc&) {
        eye.allocationFailed = true;
        return false;
    }
    std::memcpy(eye.readScratch.data(), shared.pixels, bytes);
    MemoryBarrier();
    const LONG after = InterlockedCompareExchange(sequence, 0, 0);
    if (before != after || (after & 1) != 0) {
        ++eye.rejectedReads;
        return false;
    }
    eye.pixels.swap(eye.readScratch);
    eye.cpuSequence = after;
    ++eye.sequence;
    eye.metadata = metadata;
    eye.on12Transport = false;
    eye.wgcTransport = false;
    eye.cropX = eye.cropY = 0;
    eye.gpuLease.reset();
    eye.gpuTexture.Reset();
    eye.readTotalUs += FrameMetrics::Microseconds(readStart);
    ++eye.readCalls;
    eye.sourceRate.Observe(GetTickCount());
    return true;
}

[[maybe_unused]] bool ReadEyeOn12(H2On12::Consumer& consumer, CapturedEye& eye, unsigned side,
                                  DWORD minimumTick, DWORD pid, ID3D11Device* device,
                                  ID3D11DeviceContext* context) {
    const auto begin = FrameMetrics::Counter();
    consumer.Poll(pid, device, context);
    if (eye.sequence && static_cast<LONG>(eye.metadata.tick - minimumTick) > 0)
        minimumTick = eye.metadata.tick;
    VRIPC::EyeMetadata metadata{};
    ID3D11Texture2D* texture = nullptr;
    if (!consumer.ReadLatest(side, minimumTick, metadata, texture, eye.gpuTexture.p))
        return false;
    if (!ValidMetadata(metadata, true)) {
        consumer.RequestCPU("invalid_scene_metadata");
        return false;
    }
    eye.metadata = metadata;
    eye.gpuTexture.Reset();
    eye.gpuTexture.p = texture;
    texture->AddRef();
    eye.on12Transport = true;
    eye.wgcTransport = false;
    eye.cropX = eye.cropY = 0;
    eye.gpuBackend = consumer.backend;
    InterlockedIncrement(&eye.sequence);
    eye.sourceRate.Observe(GetTickCount());
    eye.readTotalUs += FrameMetrics::Microseconds(begin);
    ++eye.readCalls;
    return true;
}

bool ReadGPUPanel(H2On12::Consumer& consumer, CapturedEye (&eyes)[2], DWORD minimumTick, DWORD pid,
                  ID3D11Device* device, ID3D11DeviceContext* context) {
    const auto begin = FrameMetrics::Counter();
    if (!consumer.Poll(pid, device, context, true, true))
        return false;
    // A panel must supersede the most recent complete input, including a
    // CPU fallback. Use the next tick when switching from a scene frame.
    for (const auto& eye : eyes)
        if (eye.sequence) {
            const auto tick = eye.metadata.tick + (eye.metadata.poseValid == VRIPC::kSceneFrame ? 1u : 0u);
            if (static_cast<LONG>(tick - minimumTick) > 0)
                minimumTick = tick;
        }
    H2On12::Consumer::Panel panel;
    if (!consumer.ReadLatestPanel(minimumTick, panel))
        return false;
    auto metadata = panel.meta;
    H2MainMenuLayout::CropRect crop{0, 0, metadata.width, metadata.height};
    if (metadata.poseValid == VRIPC::kGpuStockMenuFrame) {
        crop = H2MainMenuLayout::Crop(metadata.width, metadata.height);
        metadata.width = crop.width;
        metadata.height = crop.height;
        metadata.stride = crop.width * 4;
        metadata.poseValid = VRIPC::kUiFrame;
    }
    if (!ValidMetadata(metadata, false)) {
        consumer.RequestCPU("invalid_panel_metadata");
        return false;
    }
    auto& frame = eyes[0];
    frame.metadata = metadata;
    frame.cropX = crop.x;
    frame.cropY = crop.y;
    frame.gpuTexture.Reset();
    frame.gpuLease = std::move(panel.lease);
    frame.on12Transport = true;
    frame.gpuBackend = consumer.backend;
    frame.wgcTransport = false;
    ++frame.sequence;
    frame.sourceRate.Observe(GetTickCount());
    frame.readTotalUs += FrameMetrics::Microseconds(begin);
    ++frame.readCalls;
    return true;
}

bool ReadGPUPair(H2On12::Consumer& consumer, CapturedEye (&eyes)[2], DWORD minimumTick, DWORD pid,
                 ID3D11Device* device, ID3D11DeviceContext* context) {
    const auto begin = FrameMetrics::Counter();
    if (!consumer.Poll(pid, device, context, true, true))
        return false;
    DWORD minimum[2] = {minimumTick, minimumTick};
    for (unsigned eye = 0; eye < 2; ++eye)
        if (eyes[eye].sequence) {
            const auto tick =
                eyes[eye].metadata.tick + (eyes[eye].metadata.poseValid != VRIPC::kSceneFrame ? 1u : 0u);
            if (static_cast<LONG>(tick - minimumTick) > 0)
                minimum[eye] = tick;
        }
    H2On12::Consumer::Pair pair;
    if (!consumer.ReadLatestPair(minimum, pair))
        return false;
    if (!ValidMetadata(pair.meta[0], true) || !ValidMetadata(pair.meta[1], true)) {
        consumer.RequestCPU("invalid_scene_metadata");
        return false;
    }
    const auto elapsed = FrameMetrics::Microseconds(begin);
    for (unsigned eye = 0; eye < 2; ++eye) {
        auto& frame = eyes[eye];
        frame.metadata = pair.meta[eye];
        frame.gpuTexture.Reset();
        frame.gpuLease = std::move(pair.lease[eye]);
        frame.on12Transport = true;
        frame.gpuBackend = consumer.backend;
        frame.wgcTransport = false;
        frame.cropX = frame.cropY = 0;
        ++frame.sequence;
        frame.sourceRate.Observe(GetTickCount());
        frame.readTotalUs += elapsed / 2;
        ++frame.readCalls;
    }
    return true;
}

bool ReadWGCPair(H2Wgc::Consumer& consumer, CapturedEye (&eyes)[2], DWORD minimumTick, DWORD pid,
                 ID3D11Device* device, ID3D11DeviceContext* context, bool gameplay) {
    const auto begin = FrameMetrics::Counter();
    DWORD minimum[2] = {minimumTick, minimumTick};
    ID3D11Texture2D* preserve[2]{};
    for (unsigned eye = 0; eye < 2; ++eye) {
        if (eyes[eye].sequence && static_cast<LONG>(eyes[eye].metadata.tick - minimumTick) > 0)
            minimum[eye] = eyes[eye].metadata.tick;
        preserve[eye] = eyes[eye].gpuTexture.p;
    }
    VRIPC::EyeMetadata metadata[2]{};
    ID3D11Texture2D* textures[2]{};
    if (!consumer.ReadPair(pid, device, context, gameplay, minimum, metadata, textures, preserve))
        return false;
    if (!ValidMetadata(metadata[0], true) || !ValidMetadata(metadata[1], true)) {
        consumer.InvalidMetadata();
        return false;
    }
    const auto elapsed = FrameMetrics::Microseconds(begin);
    for (unsigned eye = 0; eye < 2; ++eye) {
        auto& frame = eyes[eye];
        frame.metadata = metadata[eye];
        frame.gpuLease.reset();
        frame.gpuTexture.Reset();
        textures[eye]->AddRef();
        frame.gpuTexture.p = textures[eye];
        frame.on12Transport = false;
        frame.wgcTransport = true;
        frame.cropX = frame.cropY = 0;
        ++frame.sequence;
        frame.sourceRate.Observe(GetTickCount());
        frame.readTotalUs += elapsed / 2;
        ++frame.readCalls;
    }
    return true;
}

ovrPosef EyePose(const VRIPC::EyeMetadata& frame, const ovrVector3f& offset) {
    ovrPosef pose{{frame.headOrientation[0], frame.headOrientation[1], frame.headOrientation[2],
                   frame.headOrientation[3]},
                  {frame.headPosition[0], frame.headPosition[1], frame.headPosition[2]}};
    const auto rotated = Rotate(pose.Orientation, offset);
    pose.Position.x += rotated.x;
    pose.Position.y += rotated.y;
    pose.Position.z += rotated.z;
    return pose;
}

// ---- Touch controller to keyboard/mouse translation (SendInput) ----
struct Controls : ControllerInput::Settings {
    Controls() {
        menuWasd = false;
        menuMouse = true;
    }
    bool enabled = true, trackedFire = false;
};

bool SendKey(WORD vk, bool down) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    // Old DirectInput titles read scancodes and ignore virtual-key events.
    const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
    if (scan) {
        input.ki.wVk = 0;
        input.ki.wScan = static_cast<WORD>(scan & 0xff);
        input.ki.dwFlags |= KEYEVENTF_SCANCODE;
        // Some layouts (including the installed Russian layout) return the
        // keypad scan without E0 for navigation VKs, even with VSC_EX.
        // DirectInput needs E0 to distinguish arrows from NumPad 2/4/6/8.
        const bool navigation = (vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE;
        if ((scan & 0xff00) == 0xe000 || navigation)
            input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    if (!down)
        input.ki.dwFlags |= KEYEVENTF_KEYUP;
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}
bool SendMouseButton(DWORD downFlag, DWORD upFlag, bool down) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = down ? downFlag : upFlag;
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

// Game->host camera heading (radians toward right) published by the native
// camera path; used to rotate stick movement into the game's WASD axes.
bool ReadMovementYaw(VRIPC::SharedFrames* shared, DWORD now, float& yaw, float& bodyTurn,
                     std::uint32_t* bodyTick = nullptr, std::uint32_t* bodySequence = nullptr) {
    if (bodyTick)
        *bodyTick = 0;
    if (bodySequence)
        *bodySequence = 0;
    if (!shared)
        return false;
    const LONG before = InterlockedCompareExchange(&shared->movementSequence, 0, 0);
    if (before == 0 || (before & 1) != 0)
        return false;
    const DWORD tick = static_cast<DWORD>(InterlockedCompareExchange(&shared->movementTick, 0, 0));
    const float value = shared->movementYaw, turn = shared->bodyTurn;
    MemoryBarrier();
    const LONG after = InterlockedCompareExchange(&shared->movementSequence, 0, 0);
    if (before != after || (after & 1) != 0 || tick == 0 || now - tick > 250 || !std::isfinite(value) ||
        !std::isfinite(turn))
        return false;
    yaw = value;
    bodyTurn = now - tick <= H2BodyTurn::MaximumSampleAgeMs ? turn : 0;
    if (bodyTick)
        *bodyTick = tick;
    if (bodySequence)
        *bodySequence = static_cast<std::uint32_t>(after);
    return true;
}

struct GameWindow {
    DWORD pid;
    HWND handle = nullptr;
};
BOOL CALLBACK FindGameWindow(HWND window, LPARAM data) {
    auto& game = *reinterpret_cast<GameWindow*>(data);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == game.pid && IsWindowVisible(window) && !GetWindow(window, GW_OWNER)) {
        game.handle = window;
        return FALSE;
    }
    return TRUE;
}
bool FocusGame(DWORD pid) {
    GameWindow game{pid};
    EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&game));
    if (!game.handle)
        return false;
    if (IsIconic(game.handle))
        ShowWindow(game.handle, SW_RESTORE);
    return SetForegroundWindow(game.handle) != FALSE;
}

// Mapper-driven Touch controls (port of the Contracts host integration):
// context-aware key/mouse synthesis, wrist menu and hold-recenter,
// wheel for H2 native action choices (the native list RE is pending, so the
// mapper's actionStep drives the same mouse wheel the game already accepts).
class TouchControls {
  public:
    // A controller gesture can return focus to this VR game. The gesture is
    // consumed: normal polling must observe neutral before sending any input.
    bool FocusIntent(const Renderer& renderer) {
        struct Storage {
            ovrInputState value;
            unsigned char extra[64];
        } storage{};
        if (!renderer.getInput ||
            OVR_FAILURE(renderer.getInput(renderer.session, ovrControllerType_Touch, &storage.value))) {
            focusHeld_ = true;
            return false;
        }
        const auto& in = storage.value;
        if (!(in.ControllerType & ovrControllerType_Touch)) {
            focusHeld_ = true;
            return false;
        }
        bool held =
            (in.Buttons & (ovrButton_A | ovrButton_B | ovrButton_X | ovrButton_Y | ovrButton_Enter)) != 0;
        for (unsigned side = 0; side < 2; ++side)
            if (in.ControllerType & (1u << side)) {
                const auto stick = in.Thumbstick[side];
                if (!std::isfinite(stick.x) || !std::isfinite(stick.y) ||
                    !std::isfinite(in.IndexTrigger[side])) {
                    focusHeld_ = true;
                    return false;
                }
                held = held || std::hypot(stick.x, stick.y) > .55f || in.IndexTrigger[side] > .55f;
            }
        const bool edge = held && !focusHeld_;
        focusHeld_ = held;
        return edge;
    }

    ~TouchControls() { Suspend(nullptr); }
    void Suspend(Source* source) {
        floorPickerActive_ = false;
        if (source) {
            source->SetFire(false, false, GetTickCount());
        }
        menuCommand_ = WristMenu::Command::None;
        actionsLatched_ = false;
        heldInventory_ = {};
        wristOpen = false;
        wristSelected = 0;
        controllerMask = 0;
        lastPoll = 0;
        if (source && source->ui)
            InterlockedExchange(&source->ui->controlTick, 0);
        if (source)
            source->nativeContext = ControllerInput::Context::Suspended;
        ReleaseAll();
        mapper.Reset();
        fireArmed_[0] = fireArmed_[1] = false;
    }
    void Poll(const Renderer& renderer, const Controls& controls, DWORD now, Source& source,
              ControllerInput::Context context, const ovrSessionStatus& status) {
        source_ = &source;
        const bool active = controls.enabled && renderer.getInput && status.IsVisible && status.HmdPresent &&
                            status.HmdMounted;
        if (!active) {
            Suspend(&source);
            lastPoll = now;
            return;
        }
        if (lastPoll && now - lastPoll < 3)
            return;
        lastPoll = now;
        // The installed runtime may append fields beyond SDK 1.10.
        struct Storage {
            ovrInputState value;
            unsigned char extra[64];
        } storage{};
        if (OVR_FAILURE(renderer.getInput(renderer.session, ovrControllerType_Touch, &storage.value))) {
            Suspend(&source);
            return;
        }
        const ovrInputState& input = storage.value;
        const unsigned connected = input.ControllerType & ovrControllerType_Touch;
        if (!connected) {
            Suspend(&source);
            return;
        }
        if (connected != controllerMask) {
            // A newly connected controller may still report held buttons.
            // Release the old session and require neutral before re-arming.
            Suspend(&source);
            controllerMask = connected;
            lastPoll = now;
        }
        ControllerInput::Input sample{};
        const auto nativeContext = source.shared
                                       ? InterlockedCompareExchange(&source.shared->inputContext, 0, 0)
                                       : VRIPC::kInputUnknown;
        sample.opticalRifle = nativeContext == VRIPC::kInputOptic;
        sample.opticalMobile = sample.opticalRifle || nativeContext == VRIPC::kInputBinocular;
        for (unsigned hand = 0; hand < 2; ++hand) {
            if ((connected & (1u << hand)) == 0)
                continue;
            const float x = input.Thumbstick[hand].x, y = input.Thumbstick[hand].y;
            const float trigger = input.IndexTrigger[hand], grip = input.HandTrigger[hand];
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(trigger) || !std::isfinite(grip) ||
                std::fabs(x) > 1.01f || std::fabs(y) > 1.01f || trigger < -.01f || trigger > 1.01f ||
                grip < -.01f || grip > 1.01f) {
                Suspend(&source);
                return;
            }
            if (hand == ovrHand_Left) {
                sample.leftX = x;
                sample.leftY = y;
                sample.leftTrigger = trigger;
                sample.leftGrip = grip;
                if (input.Buttons & ovrButton_X)
                    sample.buttons |= ControllerInput::X;
                if (input.Buttons & ovrButton_Y)
                    sample.buttons |= ControllerInput::Y;
                if (input.Buttons & ovrButton_LThumb)
                    sample.buttons |= ControllerInput::LThumb;
                if (input.Buttons & ovrButton_Enter)
                    sample.buttons |= ControllerInput::Menu;
            } else {
                sample.rightX = x;
                sample.rightY = y;
                sample.rightTrigger = trigger;
                sample.rightGrip = grip;
                if (input.Buttons & ovrButton_A)
                    sample.buttons |= ControllerInput::A;
                if (input.Buttons & ovrButton_B)
                    sample.buttons |= ControllerInput::B;
                if (input.Buttons & ovrButton_RThumb)
                    sample.buttons |= ControllerInput::RThumb;
            }
        }
        if (context == ControllerInput::Context::Suspended) {
            Suspend(&source);
            return;
        }
        const bool inventoryOpen =
            NativeUIIPC::Fresh(source.uiFrame, now) && (source.uiFrame.enabled & NativeUIIPC::InventoryOpen);
        context = ControllerInput::VerifiedInventory(context, inventoryOpen);
        // Keep held-E navigation across action-list refreshes, but a verified
        // two-column inventory owns controls even while Y remains held.
        if (actionsLatched_ && (context == ControllerInput::Context::Game ||
                                (context == ControllerInput::Context::Inventory && !inventoryOpen)))
            context = ControllerInput::Context::Actions;
        sample.movementYawValid = ReadMovementYaw(source.shared, now, sample.movementYaw, sample.bodyTurn,
                                                  &sample.bodyTurnTick, &sample.bodyTurnSequence);
        sample.dragging = NativeUIIPC::Fresh(source.uiFrame, now) && source.uiFrame.gameplay &&
                          (source.uiFrame.enabled & NativeUIIPC::Dragging);
        sample.leftMagazineRelease = NativeUIIPC::Fresh(source.uiFrame, now) &&
                                     (source.uiFrame.enabled & NativeUIIPC::LeftMagazineRelease);
        const bool floorPicker = context == ControllerInput::Context::Map &&
                                 NativeUIIPC::Fresh(source.uiFrame, now) &&
                                 (source.uiFrame.enabled & NativeUIIPC::FloorPicker);
        if (floorPicker != floorPickerActive_) {
            mapper.Reset();
            mouseX = mouseY = automaticMouseX = 0;
            floorPickerActive_ = floorPicker;
        }
        const bool holdActions = (sample.buttons & ControllerInput::ActionButton) != 0;
        const bool inActionFlow = context == ControllerInput::Context::Game ||
                                  context == ControllerInput::Context::Actions ||
                                  context == ControllerInput::Context::Inventory;
        if (!inActionFlow && !(heldInventory_.opening && context == ControllerInput::Context::Menu))
            heldInventory_ = {};
        if (heldInventory_.opening && inventoryOpen) {
            heldInventory_.opening = false;
            heldInventory_.open = true;
        }
        if (heldInventory_.opening && now - heldInventory_.started > 1000) {
            heldInventory_.opening = false;
            heldInventory_.waitForRelease = holdActions;
        }
        bool rearmActions = false;
        if (heldInventory_.open && !inventoryOpen &&
            (!heldInventory_.returnToActions || !holdActions ||
             context != ControllerInput::Context::Inventory)) {
            rearmActions = holdActions && heldInventory_.returnToActions;
            heldInventory_ = {};
            heldInventory_.waitForRelease = holdActions && !rearmActions;
        }
        if (heldInventory_.open && inventoryOpen && holdActions && !heldInventory_.returnToActions) {
            const bool neutral = std::hypot(sample.leftX, sample.leftY) <= controls.deadzone &&
                                 std::hypot(sample.rightX, sample.rightY) <= controls.deadzone;
            if (neutral)
                heldInventory_.downArmed = true;
            const auto down = [&](float x, float y) {
                return y < -controls.menuThreshold && -y > std::fabs(x);
            };
            heldInventory_.returnToActions = heldInventory_.downArmed && (down(sample.leftX, sample.leftY) ||
                                                                          down(sample.rightX, sample.rightY));
        }
        if (!holdActions)
            heldInventory_.waitForRelease = false;
        // Give the first gameplay poll a neutral Y edge so the mapper can
        // reopen the action list without requiring a second physical press.
        if (heldInventory_.opening || heldInventory_.open || heldInventory_.waitForRelease || rearmActions)
            sample.buttons &= ~ControllerInput::ActionButton;
        auto mapping = controls;
        if (NativeUIIPC::Fresh(source.uiFrame, now) && (source.uiFrame.enabled & NativeUIIPC::PhysicalReload))
            mapping.nativeReload = true;
        auto desired = mapper.Step(sample, mapping, context, now);
        if (holdActions && keys['E'] && desired.actionList && !desired.actionStep &&
            NativeUIIPC::Compatible(source.ui, source.pid) && NativeUIIPC::Fresh(source.uiFrame, now) &&
            (source.uiFrame.enabled & NativeUIIPC::InventorySelected) &&
            !InterlockedCompareExchange(&source.ui->command, 0, 0)) {
            // Releasing the native E action commits this private row. Wait
            // for its game-thread acknowledgement before opening inventory.
            heldInventory_.opening = true;
            heldInventory_.started = now;
            desired.keys['E'] = desired.actionList = false;
        }
        unsigned opticMovement = 0;
        if (context == ControllerInput::Context::Optic && sample.opticalMobile) {
            if (desired.keys['W'])
                opticMovement |= NativeUIIPC::OpticForward;
            if (desired.keys['S'])
                opticMovement |= NativeUIIPC::OpticBack;
            if (desired.keys['A'])
                opticMovement |= NativeUIIPC::OpticLeft;
            if (desired.keys['D'])
                opticMovement |= NativeUIIPC::OpticRight;
            if (desired.keys[ControllerInput::Shift])
                opticMovement |= NativeUIIPC::OpticRun;
        }
        const bool nativeControls = source.PublishNativeControls(
            sample, controls, context, now, heldInventory_.opening,
            heldInventory_.open && (!holdActions || heldInventory_.returnToActions),
            (heldInventory_.opening || heldInventory_.open) && holdActions, inActionFlow && holdActions,
            opticMovement);
        if (nativeControls && context == ControllerInput::Context::Inventory) {
            for (unsigned key :
                 std::array<unsigned, 8>{ControllerInput::Up, ControllerInput::Down, ControllerInput::Left,
                                         ControllerInput::Right, 'W', 'A', 'S', 'D'})
                desired.keys[key] = false;
            desired.mouseX = desired.mouseY = 0;
            desired.wheel = 0;
            desired.leftMouse = false;
        }
        if (nativeControls && context == ControllerInput::Context::Map) {
            for (unsigned key :
                 {ControllerInput::Up, ControllerInput::Down, ControllerInput::Left, ControllerInput::Right})
                desired.keys[key] = false;
            desired.leftMouse = desired.leftMouse && (sample.buttons & ControllerInput::A);
            desired.rightMouse = false;
            desired.wheel = 0;
            if (floorPicker) {
                desired.mouseX = desired.mouseY = 0;
                desired.leftMouse = desired.rightMouse = false;
                desired.keys['M'] = false;
                desired.keys[ControllerInput::Escape] = false;
            }
        }
        if (nativeControls && context == ControllerInput::Context::Optic)
            desired.wheel = 0;
        wristOpen = desired.handMenuOpen;
        wristSelected = desired.handMenuSelected;
        if (source.uiFrame.requestSerial && source.uiFrame.requestSerial != panelRequestSerial_) {
            panelRequestSerial_ = source.uiFrame.requestSerial;
            if (NativeUIIPC::Fresh(source.uiFrame, now) && now - source.uiFrame.requestTick <= 250 &&
                context == ControllerInput::Context::Game) {
                const auto request = static_cast<NativeUIIPC::PanelRequest>(source.uiFrame.request);
                if (request == NativeUIIPC::PanelRequest::Map ||
                    request == NativeUIIPC::PanelRequest::Briefing ||
                    (request == NativeUIIPC::PanelRequest::Inventory && heldInventory_.opening &&
                     holdActions)) {
                    menuCommand_ = request == NativeUIIPC::PanelRequest::Map ? WristMenu::Command::Map
                                   : request == NativeUIIPC::PanelRequest::Inventory
                                       ? WristMenu::Command::Inventory
                                       : WristMenu::Command::Briefing;
                    menuCommandTick_ = now;
                }
            }
        }
        if (menuCommand_ == WristMenu::Command::Inventory &&
            (heldInventory_.open || (heldInventory_.opening && !holdActions)))
            menuCommand_ = WristMenu::Command::None;
        if (desired.actionList &&
            (context == ControllerInput::Context::Game || context == ControllerInput::Context::Actions))
            actionsLatched_ = true;
        else if (!desired.actionList)
            actionsLatched_ = false;
        // Wrist menu commands resolve BEFORE the recenter flag is consumed.
        const auto command = desired.handMenuCommand;
        if (command == WristMenu::Command::Inventory || command == WristMenu::Command::Map ||
            command == WristMenu::Command::Briefing || command == WristMenu::Command::Sneak ||
            command == WristMenu::Command::Pause) {
            menuCommand_ = command;
            menuCommandTick_ = now;
        } else if (command == WristMenu::Command::Recenter)
            desired.recenter = true;
        // H2 has a native B binding for mission briefing; the wrist command
        // needs only the same short input pulse as map and pause.
        if (menuCommand_ != WristMenu::Command::None && now - menuCommandTick_ < 70) {
            if (menuCommand_ != WristMenu::Command::Sneak) {
                desired.mouseX = desired.mouseY = desired.bodyMouseX = 0;
                desired.bodyTurnActive = false;
            }
            if (menuCommand_ == WristMenu::Command::Inventory)
                desired.rightMouse = true;
            else
                desired.keys[menuCommand_ == WristMenu::Command::Map        ? 'M'
                             : menuCommand_ == WristMenu::Command::Briefing ? 'B'
                             : menuCommand_ == WristMenu::Command::Sneak    ? ControllerInput::Space
                                                                            : ControllerInput::Escape] = true;
            desired.fire[0] = desired.fire[1] = false;
        } else
            menuCommand_ = WristMenu::Command::None;
        if (heldInventory_.opening) {
            for (unsigned key : {'W', 'A', 'S', 'D'})
                desired.keys[key] = false;
            desired.mouseX = desired.mouseY = desired.bodyMouseX = 0;
            desired.bodyTurnActive = false;
            desired.fire[0] = desired.fire[1] = false;
        }
        if (controls.trackedFire &&
            (context == ControllerInput::Context::Game || context == ControllerInput::Context::Actions ||
             context == ControllerInput::Context::Optic)) {
            for (unsigned hand = 0; hand < 2; ++hand) {
                const bool valid = source.lastHands.present && source.lastHands.mounted &&
                                   Hands::Fresh(source.lastHands.head, now) &&
                                   Hands::Fresh(source.lastHands.hands[hand].pose, now);
                if (!valid)
                    fireArmed_[hand] = false;
                else if (input.IndexTrigger[hand] <= controls.trigger)
                    fireArmed_[hand] = true;
                desired.fire[hand] = desired.fire[hand] && valid && fireArmed_[hand];
            }
        } else if (context != ControllerInput::Context::Game)
            fireArmed_[0] = fireArmed_[1] = false;
        source.SetFire(desired.fire[0], desired.fire[1], now);
        if (desired.recenter) {
            InterlockedExchange(&source.shared->recenterRequest, 1);
            Log("Tracking recenter requested by holding the right stick click.");
        }
        if (!desired.bodyTurnActive)
            automaticMouseX = 0;
        automaticMouseX += desired.bodyMouseX;
        mouseX += desired.mouseX;
        mouseY += desired.mouseY;
        if (std::fabs(mouseX) >= 1.f || std::fabs(mouseY) >= 1.f || std::fabs(automaticMouseX) >= 1.f) {
            INPUT move{};
            move.type = INPUT_MOUSE;
            move.mi.dwFlags = MOUSEEVENTF_MOVE;
            move.mi.dx = static_cast<LONG>(std::lround(mouseX) + std::lround(automaticMouseX));
            move.mi.dy = static_cast<LONG>(std::lround(mouseY));
            if (SendInput(1, &move, sizeof(INPUT)) == 1) {
                mouseX -= std::lround(mouseX);
                mouseY -= std::lround(mouseY);
                automaticMouseX -= std::lround(automaticMouseX);
            } else
                mouseX = mouseY = automaticMouseX = 0;
        }
        // Apply native selection before releasing E, even when Y release
        // lands between the host's poll and the next game UI update.
        const bool nativeStep = desired.actionStep && source.NavigateAction(desired.actionStep, now);
        if (source.ui && keys['E'] && !desired.keys['E'] &&
            InterlockedCompareExchange(&source.ui->command, 0, 0) &&
            now - static_cast<DWORD>(source.ui->commandTick) <= 120)
            desired.keys['E'] = true;
        for (unsigned vk = 0; vk < keys.size(); ++vk)
            Key(static_cast<WORD>(vk), desired.keys[vk]);
        // H2 selects native actions through its mouse wheel. The first wheel
        // event may share the opening poll; put E down first so the native
        // input queue sees the action modifier before selection.
        if (desired.actionStep && !nativeStep) {
            INPUT scroll{};
            scroll.type = INPUT_MOUSE;
            scroll.mi.dwFlags = MOUSEEVENTF_WHEEL;
            scroll.mi.mouseData = static_cast<DWORD>(-desired.actionStep * WHEEL_DELTA);
            SendInput(1, &scroll, sizeof scroll);
        }
        // One application per button: fire and menu clicks combine on the same
        // state, a second call would undo the first within the same poll.
        Mouse(false, desired.leftMouse || desired.fire[1]); // H2: right trigger fires
        Mouse(true, desired.rightMouse);                    // H2: RMB is inventory (LT is unmapped)
        if (desired.wheel) {
            INPUT wheel{};
            wheel.type = INPUT_MOUSE;
            wheel.mi.dwFlags = MOUSEEVENTF_WHEEL;
            wheel.mi.mouseData = static_cast<DWORD>(desired.wheel * WHEEL_DELTA);
            SendInput(1, &wheel, sizeof(INPUT));
        }
    }
    void Release() { Suspend(source_); }
    // Panel state for the renderer's wrist layer (valid after the last Poll).
    bool WristOpen() const { return wristOpen; }
    unsigned WristSelected() const { return wristSelected; }
    bool InventoryOnWrist() const { return heldInventory_.open; }

  private:
    void ReleaseAll() {
        for (unsigned vk = 0; vk < keys.size(); ++vk)
            Key(static_cast<WORD>(vk), false);
        Mouse(false, false);
        Mouse(true, false);
        mouseX = mouseY = automaticMouseX = 0;
    }
    void Key(WORD vk, bool down) {
        const auto slot = static_cast<unsigned>(vk & 0xff);
        if (slot < keys.size() && keys[slot] == down)
            return;
        if (SendKey(vk, down) && slot < keys.size())
            keys[slot] = down;
    }
    bool fireArmed_[2]{};
    bool floorPickerActive_ = false;
    bool focusHeld_ = true; // Require neutral before a focus gesture.
    void Mouse(bool right, bool active) {
        bool& previous = mouseButtons[right ? 1 : 0];
        if (previous == active)
            return;
        const DWORD down = right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
        const DWORD up = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
        if (SendMouseButton(down, up, active))
            previous = active;
    }
    ControllerInput::Mapper mapper;
    WristMenu::Command menuCommand_ = WristMenu::Command::None;
    DWORD menuCommandTick_ = 0;
    unsigned panelRequestSerial_ = 0;
    struct HeldInventory {
        bool opening = false, open = false, waitForRelease = false, downArmed = false,
             returnToActions = false;
        DWORD started = 0;
    } heldInventory_;
    bool actionsLatched_ = false;
    unsigned controllerMask = 0;
    bool wristOpen = false;
    unsigned wristSelected = 0;
    Source* source_ = nullptr;
    DWORD lastPoll = 0;
    float mouseX = 0, mouseY = 0, automaticMouseX = 0;
    bool mouseButtons[2]{};
    std::array<bool, 256> keys{};
};

void WriteStatus(const Renderer& renderer, const Source* source, const ovrSessionStatus& sessionStatus,
                 const CapturedEye* eyes, const char* phase, const CommittedFrames* committed = nullptr) {
    const auto path = outputDirectory + L"Hitman2VRHost-status.json";
    const auto temporary = outputDirectory + L"Hitman2VRHost-status.tmp";
    FILE* status = _wfopen(temporary.c_str(), L"wb");
    if (!status)
        return;
    const DWORD now = GetTickCount();
    const bool uploaded = committed && (committed->IsStereo() || committed->IsPanel());
    const unsigned ageLeft = uploaded ? now - committed->metadata[0].tick : 0;
    const unsigned ageRight = committed && committed->IsStereo() ? now - committed->metadata[1].tick : 0;
    const bool ready = source && source->shared
                           ? InterlockedCompareExchange(&source->shared->hostReady, 0, 0) != 0
                           : renderer.session && renderer.device &&
                                 std::strstr(phase, "finished") == nullptr &&
                                 std::strstr(phase, "error") == nullptr;
    std::fprintf(status,
                 "{\n  \"version\":\"" HITMAN2_VR_VERSION
                 "-hitman2-vr-host\",\"hostPid\":%lu,\"gamePid\":%lu,\"phase\":\"%s\",\n"
                 "  \"hostReady\":%s,\"hmdPresent\":%s,\"hmdMounted\":%s,\"visible\":%s,\n"
                 "  \"framesSubmitted\":%llu,\"submitResult\":%d,\"error\":%d,\n"
                 "  "
                 "\"sourceWidth\":%u,\"sourceHeight\":%u,\"leftFrameAgeMs\":%u,\"rightFrameAgeMs\":%u,"
                 "\"renderMode\":\"%s\",\n"
                 "  \"transport\":\"%s\",\"runtimeRefreshHz\":%.2f,\"hostSubmitHz\":%.2f,"
                 "\"observedLeftHz\":%.2f,\"observedRightHz\":%.2f,\n"
                 "  \"leftFrameId\":%llu,\"rightFrameId\":%llu,\"leftPoseValid\":%u,\"rightPoseValid\":%u,"
                 "\"stereoPairAvailable\":%s,\n"
                 "  "
                 "\"ipcReadCpuMeanMs\":%.3f,\"uploadCpuMeanMs\":%.3f,\"submitCpuMeanMs\":%.3f,"
                 "\"ipcRejectedReads\":%llu,"
                 "\"nativeUiFlags\":%u\n}\n",
                 GetCurrentProcessId(), source ? source->pid : 0, phase, ready ? "true" : "false",
                 sessionStatus.HmdPresent ? "true" : "false", sessionStatus.HmdMounted ? "true" : "false",
                 sessionStatus.IsVisible ? "true" : "false", renderer.submitted, renderer.lastSubmit,
                 renderer.error, renderer.width, renderer.height, ageLeft, ageRight, renderer.renderMode,
                 eyes && eyes[0].wgcTransport && eyes[1].wgcTransport ? "gpu_windows_capture"
                 : eyes && eyes[0].on12Transport && eyes[1].on12Transport
                     ? (eyes[0].gpuBackend == H2On12::Backend::OpenGL ? "gpu_shared_opengl"
                        : eyes[0].gpuBackend == H2On12::Backend::Dxvk ? "gpu_shared_dxvk_d3d12"
                                                                      : "gpu_shared_d3d12_on12")
                     : "cpu_shared_memory",
                 renderer.hmd.DisplayRefreshRate, renderer.submitRate.Hz(now),
                 eyes ? eyes[0].sourceRate.Hz(now) : 0, eyes ? eyes[1].sourceRate.Hz(now) : 0,
                 static_cast<unsigned long long>(uploaded ? committed->metadata[0].frameId : 0),
                 static_cast<unsigned long long>(
                     committed && committed->IsStereo() ? committed->metadata[1].frameId : 0),
                 uploaded ? committed->metadata[0].poseValid : 0,
                 committed && committed->IsStereo() ? committed->metadata[1].poseValid : 0,
                 committed && committed->IsStereo() ? "true" : "false",
                 eyes ? (eyes[0].readTotalUs + eyes[1].readTotalUs) /
                            (1000.0 * std::max<std::uint64_t>(1, eyes[0].readCalls + eyes[1].readCalls))
                      : 0,
                 renderer.uploadTotalUs / (1000.0 * std::max<std::uint64_t>(1, renderer.uploadCalls)),
                 renderer.submitTotalUs / (1000.0 * std::max<unsigned long long>(1, renderer.submitted)),
                 static_cast<unsigned long long>(eyes ? eyes[0].rejectedReads + eyes[1].rejectedReads : 0),
                 source ? source->uiFrame.enabled : 0u);
    if (std::fclose(status) == 0)
        MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

int RunCapture(DWORD pid, unsigned seconds) {
    Source source;
    const auto settingsPath = outputDirectory + L"vr.ini";
    if (!source.Open(pid, GetPrivateProfileIntW(L"Hands", L"Enabled", 1, settingsPath.c_str()) != 0)) {
        Renderer unused;
        unused.error = kSourceMissing;
        CapturedEye none[2]{};
        WriteStatus(unused, &source, {}, none, "source_missing");
        return 2;
    }
    Renderer renderer;
    const unsigned panelWidth = GetPrivateProfileIntW(L"VR", L"PanelWidthMm", 2900, settingsPath.c_str());
    const unsigned panelDistance =
        GetPrivateProfileIntW(L"VR", L"PanelDistanceMm", 2200, settingsPath.c_str());
    renderer.panelWidth = (panelWidth >= 1500 && panelWidth <= 6000 ? panelWidth : 2900) / 1000.f;
    renderer.panelDistance = (panelDistance >= 750 && panelDistance <= 4000 ? panelDistance : 2200) / 1000.f;
    if (!renderer.Connect()) {
        InterlockedExchange(&source.shared->hostError, renderer.error);
        CapturedEye none[2]{};
        WriteStatus(renderer, &source, {}, none, "runtime_error");
        return 3;
    }
    // Start the same per-game helper if VR was enabled with F9 or attached to
    // an already-running game. It never changes the system default endpoint.
    if (!AudioGuard::Start(pid, outputDirectory))
        Log("Audio helper unavailable; existing Windows output remains in use.");
    wchar_t audioName[100]{};
    H2AudioIPC::Name(audioName, 100, pid);
    HANDLE audioMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                             sizeof(H2AudioIPC::Shared), audioName);
    auto* audioShared =
        audioMapping ? static_cast<H2AudioIPC::Shared*>(
                           MapViewOfFile(audioMapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(H2AudioIPC::Shared)))
                     : nullptr;
    if (audioShared) {
        *audioShared = H2AudioIPC::Shared{};
        audioShared->gamePid = pid;
    }
    H2AudioIPC::Frame audioFrame;
    audioFrame.hostPid = GetCurrentProcessId();
#ifdef HITMAN2_OPENXR_HOST
    audioFrame.kind = 2;
    std::wcsncpy(audioFrame.guid, Hitman2OpenXR::state.audioGuid.c_str(), 127);
    MultiByteToWideChar(CP_UTF8, 0, Hitman2OpenXR::state.runtimeName, -1, audioFrame.runtime, 128);
    PFN_xrGetAudioOutputDeviceGuidOculus getAudioGuid = nullptr;
    if (Hitman2OpenXR::state.api.GetInstanceProcAddr)
        Hitman2OpenXR::state.api.GetInstanceProcAddr(Hitman2OpenXR::state.instance,
                                                     "xrGetAudioOutputDeviceGuidOculus",
                                                     reinterpret_cast<PFN_xrVoidFunction*>(&getAudioGuid));
#else
    audioFrame.kind = 1;
    std::wcscpy(audioFrame.runtime, L"Meta");
    using GetAudioGuid = ovrResult(OVR_CDECL*)(wchar_t*);
    const auto getAudioGuid =
        reinterpret_cast<GetAudioGuid>(GetProcAddress(renderer.module, "ovr_GetAudioDeviceOutGuidStr"));
#endif
    DWORD audioGuidTick = 0;
    source.PublishConfiguration(renderer);
    Controls controls;
    controls.enabled = GetPrivateProfileIntW(L"Controls", L"Enabled", 1, settingsPath.c_str()) != 0;
    controls.trackedFire = GetPrivateProfileIntW(L"Hands", L"Enabled", 1, settingsPath.c_str()) != 0;
    controls.immersiveGrip = GetPrivateProfileIntW(L"Hands", L"NativeGrips", 1, settingsPath.c_str()) != 0;
    controls.mouseSensitivity =
        static_cast<float>(GetPrivateProfileIntW(L"Controls", L"MouseSensitivity", 14, settingsPath.c_str()));
    controls.rightStickTurnScale =
        std::clamp(GetPrivateProfileIntW(L"Controls", L"RightStickTurnPercent", 250, settingsPath.c_str()),
                   25u, 500u) /
        100.f;
    controls.bodyFollowSpeed =
        std::clamp(GetPrivateProfileIntW(L"Controls", L"BodyFollowSpeedPercent", 200, settingsPath.c_str()),
                   25u, 400u) /
        100.f;
    const auto bodyCalibration = H2BodyTurnSettings::Load(settingsPath, source.pid);
    controls.bodyFollowCountsPerRadian = bodyCalibration.countsPerRadian;
    {
        char message[240];
        std::snprintf(message, sizeof message,
                      "H2 body follow calibration: %s; native MouseSpeed=%.4f, counts/radian=%.3f.",
                      H2BodyTurnSettings::ReasonText(bodyCalibration.reason), bodyCalibration.mouseSpeed,
                      bodyCalibration.countsPerRadian);
        Log(message);
    }
    const unsigned deadzone =
        GetPrivateProfileIntW(L"Controls", L"DeadzonePercent", 35, settingsPath.c_str());
    const unsigned trigger = GetPrivateProfileIntW(L"Controls", L"TriggerPercent", 55, settingsPath.c_str());
    controls.deadzone = (deadzone >= 5 && deadzone <= 70 ? deadzone : 35) / 100.f;
    controls.trigger = (trigger >= 20 && trigger <= 95 ? trigger : 55) / 100.f;
    if (controls.mouseSensitivity < 1 || controls.mouseSensitivity > 100)
        controls.mouseSensitivity = 14;
    // Mapper knobs (Contracts parity; see vr.ini [Controls] comments).
    const unsigned menuThreshold =
        GetPrivateProfileIntW(L"Controls", L"MenuThresholdPercent", 55, settingsPath.c_str());
    controls.menuThreshold = (menuThreshold >= 30 && menuThreshold <= 80 ? menuThreshold : 55) / 100.f;
    controls.menuMouseSensitivity = static_cast<float>(
        GetPrivateProfileIntW(L"Controls", L"MenuMouseSensitivity", 10, settingsPath.c_str()));
    controls.rightStickPitch =
        GetPrivateProfileIntW(L"Controls", L"RightStickPitch", 0, settingsPath.c_str()) != 0;
    controls.menuWasd = GetPrivateProfileIntW(L"Controls", L"MenuWasd", 0, settingsPath.c_str()) != 0;
    controls.menuMouse = GetPrivateProfileIntW(L"Controls", L"MenuMouse", 1, settingsPath.c_str()) != 0;
    controls.movementHeadRelative =
        GetPrivateProfileIntW(L"Controls", L"MovementHeadRelative", 1, settingsPath.c_str()) != 0;
    controls.inventoryWheel =
        GetPrivateProfileIntW(L"Controls", L"InventoryWheel", 0, settingsPath.c_str()) != 0;
    TouchControls touch;
    CapturedEye eyes[2]{};
    H2On12::Consumer on12Consumer;
    H2Wgc::Consumer wgcConsumer;
    CommittedFrames committed;
    RecordingMirror::Capture recording(pid); // Release mirror before runtime/device.
    ovrSessionStatus status{};
    DWORD start = GetTickCount(), lastStatus = start, lastWaitingMessage = start;
    auto lastSubmitCounter = FrameMetrics::Counter();
    const auto submitInterval =
        static_cast<std::uint64_t>(1'000'000.f / std::max(45.f, renderer.hmd.DisplayRefreshRate));
#ifndef HITMAN2_OPENXR_HOST
    FramePollTimer pollTimer;
#endif
    int exitCode = 0;
    while (source.Running() && (!seconds || GetTickCount() - start < seconds * 1000)) {
        [[maybe_unused]] bool submittedThisIteration = false;
        if (!renderer.Status(status)) {
            exitCode = 4;
            break;
        }
        if (audioShared) {
            const DWORD now = GetTickCount();
            if (getAudioGuid && (!audioGuidTick || now - audioGuidTick >= 2000)) {
                wchar_t guid[128]{};
#ifdef HITMAN2_OPENXR_HOST
                const bool valid = getAudioGuid(Hitman2OpenXR::state.instance, guid) == XR_SUCCESS;
#else
                const bool valid = OVR_SUCCESS(getAudioGuid(guid));
#endif
                if (valid && !guid[127])
                    std::wcscpy(audioFrame.guid, guid);
                else
                    audioFrame.guid[0] = 0;
                audioGuidTick = now;
            }
            audioFrame.tick = static_cast<LONG>(now);
            H2AudioIPC::Publish(audioShared, audioFrame);
        }
        InterlockedExchange(&source.shared->hostHeartbeatTick, static_cast<LONG>(GetTickCount()));
        InterlockedExchange(&source.shared->hostVisible, status.IsVisible ? 1 : 0);
        InterlockedExchange(&source.shared->hostHmdPresent, status.HmdPresent ? 1 : 0);
        if (status.ShouldQuit || status.DisplayLost) {
            renderer.Error(ovrError_DisplayLost, "Meta requested compositor shutdown or the Link display was "
                                                 "lost. Toggle F9 after reconnecting.");
            exitCode = 4;
            break;
        }
        source.PublishConfiguration(renderer);
        source.PublishTracking(renderer, status);
        source.UpdateUI(GetTickCount());
        const LONG context = InterlockedCompareExchange(&source.shared->inputContext, 0, 0);
        // Context may change on the game thread after the tracking sample.
        // Use the same context for placement and input/render mode selection.
        renderer.panelAnchor.Update(
            renderer.panelAnchor.head, renderer.panelAnchor.tracked,
            static_cast<std::uint32_t>(InterlockedCompareExchange(&source.shared->recenterAck, 0, 0)),
            context);
        ControllerInput::Context mapperContext = ControllerInput::Context::Menu;
        switch (context) {
        case VRIPC::kInputGame:
            mapperContext = ControllerInput::Context::Game;
            break;
        case VRIPC::kInputInventory:
            mapperContext = ControllerInput::Context::Inventory;
            break;
        case VRIPC::kInputMap:
            mapperContext = ControllerInput::Context::Map;
            break;
        case VRIPC::kInputSuspended:
            mapperContext = ControllerInput::Context::Suspended;
            break;
        case VRIPC::kInputCinematic:
            mapperContext = ControllerInput::Context::Cinematic;
            break;
        case VRIPC::kInputOptic:
            mapperContext = ControllerInput::Context::Optic;
            break;
        case VRIPC::kInputBinocular:
        case VRIPC::kInputKeyhole:
            mapperContext = ControllerInput::Context::Optic;
            break;
        default:
            break; // kInputUnknown behaves like the menu for navigation
        }
        DWORD foregroundPid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
        if (status.IsVisible && status.HmdPresent && status.HmdMounted && foregroundPid == source.pid)
            touch.Poll(renderer, controls, GetTickCount(), source, mapperContext, status);
        else {
            touch.Release();
            if (controls.enabled && status.IsVisible && status.HmdPresent && status.HmdMounted &&
                foregroundPid != source.pid && touch.FocusIntent(renderer) && FocusGame(source.pid))
                Log("Controller gesture returned focus to Hitman 2; release it before navigation.");
        }
        const auto& leftController = source.lastHands.hands[0].pose;
        const auto panelNow = GetTickCount();
        renderer.inventoryOnWrist =
            touch.InventoryOnWrist() && context == VRIPC::kInputInventory && renderer.panelAnchor.tracked &&
            Hands::Fresh(leftController, panelNow) && Hands::Fresh(source.lastHands.head, panelNow) &&
            TheaterPanel::InventoryWrist(leftController.position, renderer.panelAnchor.head,
                                         renderer.inventoryPose);
        for (unsigned eye = 0; eye < 2; ++eye)
            ReadEye(source.shared->eyes[eye], eyes[eye], start);
        ReadGPUPanel(on12Consumer, eyes, start, source.pid, renderer.device, renderer.context);
        ReadGPUPair(on12Consumer, eyes, start, source.pid, renderer.device, renderer.context);
        const auto captureNow = GetTickCount();
        const bool sceneContext = context != VRIPC::kInputMenu && context != VRIPC::kInputSuspended &&
                                  context != VRIPC::kInputMap &&
                                  (context != VRIPC::kInputInventory ||
                                   (NativeUIIPC::Fresh(source.uiFrame, captureNow) &&
                                    (source.uiFrame.enabled & NativeUIIPC::InventoryCarousel)));
        ReadWGCPair(wgcConsumer, eyes, start, source.pid, renderer.device, renderer.context, sceneContext);
        if (eyes[0].allocationFailed || eyes[1].allocationFailed) {
            renderer.Error(kGraphicsFailed, "Not enough memory to read the game's original-resolution VR "
                                            "frames; no resolution override was applied.");
            exitCode = 5;
            break;
        }
        const DWORD now = GetTickCount();
        const bool fresh[2] = {eyes[0].sequence && now - eyes[0].metadata.tick <= 1000,
                               eyes[1].sequence && now - eyes[1].metadata.tick <= 1000};
        const unsigned latestEye =
            fresh[0] && (!fresh[1] || static_cast<LONG>(eyes[0].metadata.tick - eyes[1].metadata.tick) > 0 ||
                         (eyes[0].metadata.tick == eyes[1].metadata.tick &&
                          eyes[0].metadata.frameId >= eyes[1].metadata.frameId))
                ? 0
                : 1;
        const auto latestKind = fresh[latestEye] ? eyes[latestEye].metadata.poseValid : 0;
        // Timestamp proximity alone pairs a new left eye with an old right
        // eye. Accept only the even/odd frames from one tracked-pose pair.
        // New menu frames must also take priority over the previous scene.
        const bool stereo =
            fresh[0] && fresh[1] && sceneContext && eyes[0].wgcTransport == eyes[1].wgcTransport &&
            eyes[0].on12Transport == eyes[1].on12Transport && latestKind == VRIPC::kSceneFrame &&
            StereoPair::Matches(eyes[0].metadata, eyes[1].metadata, VRIPC::kSceneFrame);
        const unsigned monoEye = latestEye;
        const bool opaque = latestKind == VRIPC::kScopeFrame;
        const bool mono =
            fresh[monoEye] && (latestKind == VRIPC::kUiFrame || latestKind == VRIPC::kContextFrame || opaque);
        if (stereo || mono) {
            const auto& selected = eyes[stereo ? 0 : monoEye].metadata;
            const bool modeChanged =
                (stereo ? !committed.IsStereo() : !committed.IsPanel()) ||
                (committed.IsPanel() && committed.metadata[0].poseValid != selected.poseValid);
            // EnsureChains updates width and height, so compare before calling
            // it; recreated swapchains contain no previously uploaded images.
            const bool dimensionsChanged =
                renderer.width != selected.width || renderer.height != selected.height;
            if (!renderer.EnsureChains(selected.width, selected.height)) {
                exitCode = 5;
                break;
            }
            if (dimensionsChanged)
                committed.Reset();
            const bool needsUpload = stereo ? !committed.SameStereo(eyes[0].metadata, eyes[1].metadata,
                                                                    eyes[0].sequence, eyes[1].sequence)
                                            : !committed.SamePanel(selected, eyes[monoEye].sequence);
            if (needsUpload) {
                bool uploadFailed = false;
                for (unsigned eye = 0; eye < (stereo ? 2u : 1u); ++eye) {
                    const unsigned sourceEye = stereo ? eye : monoEye;
                    const auto& f = eyes[sourceEye].metadata;
                    if (!((eyes[sourceEye].on12Transport || eyes[sourceEye].wgcTransport)
                              ? renderer.UploadGPU(eye, eyes[sourceEye].gpuTexture.p,
                                                   eyes[sourceEye].gpuLease, eyes[sourceEye].cropX,
                                                   eyes[sourceEye].cropY, opaque)
                          : opaque ? renderer.UploadOpaqueMono(eyes[sourceEye].pixels.data(), f.stride)
                                   : renderer.Upload(eye, eyes[sourceEye].pixels.data(), f.stride))) {
                        uploadFailed = true;
                        break;
                    }
                }
                if (uploadFailed) {
                    const bool recoverableGPU =
                        stereo ? (eyes[0].wgcTransport || (eyes[0].gpuLease && eyes[1].gpuLease))
                               : bool(eyes[monoEye].gpuLease);
                    if (recoverableGPU && SUCCEEDED(renderer.device->GetDeviceRemovedReason())) {
                        if (stereo && eyes[0].wgcTransport)
                            wgcConsumer.InvalidTexture();
                        else
                            on12Consumer.RequestCPU("gpu_swapchain_upload_failed");
                        for (auto& eye : eyes) {
                            eye.gpuLease.reset();
                            eye.gpuTexture.Reset();
                            eye.sequence = 0;
                            eye.wgcTransport = false;
                        }
                        // A swapchain may already have advanced. Wait for
                        // the fresh complete CPU image before submitting it.
                        committed.Reset();
                        continue;
                    }
                    exitCode = 5;
                    break;
                }
                if (stereo) {
                    renderer.layer.Header.Flags = ovrLayerFlag_HighQuality;
                    for (unsigned eye = 0; eye < 2; ++eye) {
                        const auto& f = eyes[eye].metadata;
                        renderer.layer.ColorTexture[eye] = renderer.chains[eye];
                        renderer.layer.RenderPose[eye] =
                            EyePose(f, renderer.eyeDescription[eye].HmdToEyeOffset);
                        renderer.layer.Fov[eye] = ovrFovPort{f.fov[2], f.fov[3], f.fov[0], f.fov[1]};
                    }
                    committed.CommitStereo(eyes[0].metadata, eyes[1].metadata, eyes[0].sequence,
                                           eyes[1].sequence, VRIPC::kSceneFrame);
                } else
                    committed.CommitPanel(selected, eyes[monoEye].sequence);
            }
            renderer.SetRenderMode(stereo ? "scene" : opaque ? "scope" : "panel");
            if (FrameSubmissionDue(needsUpload || modeChanged, FrameMetrics::Microseconds(lastSubmitCounter),
                                   submitInterval)) {
                const double sampleTime = committed.SensorTime();
                const bool ok =
                    stereo || opaque ? renderer.SubmitStereo(sampleTime) : renderer.SubmitQuad(sampleTime);
                if (!ok) {
                    exitCode = 6;
                    break;
                }
                lastSubmitCounter = FrameMetrics::Counter();
                submittedThisIteration = true;
                InterlockedExchange(&source.shared->hostSubmittedFrames,
                                    static_cast<LONG>(renderer.submitted));
            }
        } else {
            // Incoming half-pairs never replace committed pixels, poses or
            // source timestamps. Continue timewarping the last complete layer
            // at headset cadence until the matching eye arrives.
            if (committed.IsStereo() && renderer.chains[0] && renderer.chains[1]) {
                renderer.SetRenderMode("scene_hold");
                if (FrameSubmissionDue(false, FrameMetrics::Microseconds(lastSubmitCounter),
                                       submitInterval)) {
                    if (!renderer.SubmitStereo(committed.SensorTime())) {
                        exitCode = 6;
                        break;
                    }
                    lastSubmitCounter = FrameMetrics::Counter();
                    submittedThisIteration = true;
                    InterlockedExchange(&source.shared->hostSubmittedFrames,
                                        static_cast<LONG>(renderer.submitted));
                }
            } else if (committed.IsPanel() && renderer.chains[0]) {
                const bool scope = committed.metadata[0].poseValid == VRIPC::kScopeFrame;
                renderer.SetRenderMode(scope ? "scope_hold" : "stale");
                if (FrameSubmissionDue(false, FrameMetrics::Microseconds(lastSubmitCounter),
                                       submitInterval)) {
                    if (!(scope ? renderer.SubmitStereo(0) : renderer.SubmitQuad(0))) {
                        exitCode = 6;
                        break;
                    }
                    lastSubmitCounter = FrameMetrics::Counter();
                    submittedThisIteration = true;
                    InterlockedExchange(&source.shared->hostSubmittedFrames,
                                        static_cast<LONG>(renderer.submitted));
                }
            } else
                renderer.SetRenderMode("waiting");
            if (GetTickCount() - lastWaitingMessage > 5000) {
                Log("Waiting for game frames. Keep the game window rendering.");
                lastWaitingMessage = GetTickCount();
            }
        }
        for (auto& eye : eyes)
            if (eye.gpuLease) {
                eye.gpuLease.reset();
                const bool submittedPanel = mono && (&eye == &eyes[monoEye]);
                if (!stereo && !submittedPanel)
                    eye.sequence = 0; // No swapchain owns this discarded eye.
            }
        const unsigned recordingKind =
            std::strcmp(renderer.renderMode, "scene") == 0 ||
                    std::strcmp(renderer.renderMode, "scene_hold") == 0
                ? VRIPC::kSceneFrame
            : std::strcmp(renderer.renderMode, "scope") == 0 ||
                    std::strcmp(renderer.renderMode, "scope_hold") == 0
                ? VRIPC::kScopeFrame
            : std::strcmp(renderer.renderMode, "panel") == 0 || std::strcmp(renderer.renderMode, "stale") == 0
                ? VRIPC::kUiFrame
                : 0;
        recording.Tick(renderer.module, renderer.session, renderer.device, renderer.context, GetTickCount(),
                       recordingKind, renderer.submitted, submittedThisIteration);
        if (GetTickCount() - lastStatus > 1000) {
            WriteStatus(renderer, &source, status, eyes,
                        renderer.submitted ? "submitting" : "waiting_for_frames", &committed);
            lastStatus = GetTickCount();
        }
#ifdef HITMAN2_OPENXR_HOST
        if (!Hitman2OpenXR::FinishIdle()) {
            renderer.ApiError(Hitman2OpenXR::state.error, "OpenXR idle frame");
            exitCode = 6;
            break;
        }
        if (!Hitman2OpenXR::state.running)
            Sleep(5);
#else
        if (!submittedThisIteration)
            pollTimer.Wait();
#endif
    }
    if (renderer.error)
        InterlockedExchange(&source.shared->hostError, renderer.error);
    InterlockedExchange(&source.shared->hostReady, 0);
    WriteStatus(renderer, &source, status, eyes, exitCode ? "stopped_error" : "stopped", &committed);
    if (audioShared) {
        UnmapViewOfFile(audioShared);
        audioShared = nullptr;
    }
    if (audioMapping)
        CloseHandle(audioMapping);
    Log("PC VR compositor host stopped.");
    return exitCode;
}

int RunDiagnostic(bool pattern, unsigned seconds) {
    Renderer renderer;
    CapturedEye none[2]{};
    if (!renderer.Connect()) {
        WriteStatus(renderer, nullptr, {}, none, "runtime_error");
        return 3;
    }
    ovrSessionStatus status{};
    if (!renderer.Status(status)) {
        WriteStatus(renderer, nullptr, status, none, "runtime_error");
        return 4;
    }
    if (!pattern) {
        char message[180];
        std::snprintf(message, sizeof(message),
                      "Native rendering check: HMD present=%d, mounted=%d; Meta D3D11 device ready.",
                      status.HmdPresent, status.HmdMounted);
        Log(message);
        WriteStatus(renderer, nullptr, status, none, "check_passed");
        return 0;
    }
    renderer.SetRenderMode("panel");
    constexpr unsigned width = 1024, height = 1024;
    if (!renderer.EnsureChains(width, height)) {
        WriteStatus(renderer, nullptr, status, none, "swapchain_error");
        return 5;
    }
    std::vector<unsigned char> pixels(width * height * 4);
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            unsigned char* color = pixels.data() + (y * width + x) * 4;
            const bool line = (x % 128) < 4 || (y % 128) < 4;
            color[0] = line ? 90 : 12;
            color[1] = line ? 90 : 12;
            color[2] = line ? 90 : 12;
            color[3] = 255;
        }
    Log("Submitting a native mono grid diagnostic to the headset.");
    const DWORD start = GetTickCount();
    int exitCode = 0;
    while (GetTickCount() - start < seconds * 1000) {
        if (!renderer.Status(status) || status.ShouldQuit || status.DisplayLost) {
            exitCode = 4;
            break;
        }
#ifdef HITMAN2_OPENXR_HOST
        if (!Hitman2OpenXR::state.running || !Hitman2OpenXR::Configured()) {
            if (!Hitman2OpenXR::FinishIdle()) {
                exitCode = 4;
                break;
            }
            Sleep(5);
            continue;
        }
#endif
        if (!renderer.Upload(0, pixels.data(), width * 4)) {
            exitCode = 5;
            break;
        }
        if (!renderer.SubmitQuad(0)) {
            exitCode = 6;
            break;
        }
        Sleep(10);
    }
#ifdef HITMAN2_OPENXR_HOST
    if (!exitCode && !renderer.submitted) {
        renderer.Error(-92011, "OpenXR test pattern never became visible. Enter PC VR and retry.");
        exitCode = 4;
    }
#endif
    WriteStatus(renderer, nullptr, status, none, exitCode ? "diagnostic_error" : "diagnostic_finished");
    char message[160];
    std::snprintf(message, sizeof(message), "Native diagnostic finished: %llu frames submitted; result %d.",
                  renderer.submitted, renderer.lastSubmit);
    Log(message);
    return exitCode;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    DWORD pid = 0;
    bool check = false, pattern = false;
    unsigned seconds = 0;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--pid") == 0 && i + 1 < argc)
            pid = std::wcstoul(argv[++i], nullptr, 10);
        else if (std::wcscmp(argv[i], L"--seconds") == 0 && i + 1 < argc)
            seconds = std::min(30u, static_cast<unsigned>(std::wcstoul(argv[++i], nullptr, 10)));
        else if (std::wcscmp(argv[i], L"--check") == 0)
            check = true;
        else if (std::wcscmp(argv[i], L"--test-pattern") == 0)
            pattern = true;
        else {
            std::fprintf(stderr, "Usage: Hitman2VRHost --pid GAME_PID [--seconds N] | --check | "
                                 "--test-pattern [--seconds N]\n");
            return 1;
        }
    }
    if (!pid && !check && !pattern) {
        std::fprintf(stderr, "Enable VR output with F9 in the game, or use --check / --test-pattern.\n");
        return 1;
    }
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    outputDirectory = path;
    const auto slash = outputDirectory.find_last_of(L"\\/");
    outputDirectory = slash == std::wstring::npos ? L"" : outputDirectory.substr(0, slash + 1);
    logFile = _wfopen((outputDirectory + L"Hitman2VRHost.log").c_str(), L"ab");
    Log("Hitman 2 PC VR compositor host " HITMAN2_VR_DISPLAY_VERSION " (x64).");
#ifdef HITMAN2_OPENXR_HOST
    Hitman2OpenXR::SetLog(&Log);
    if (check || pattern) {
        wchar_t mode[64]{}, custom[32768]{};
        const auto ini = outputDirectory + L"vr.ini";
        GetPrivateProfileStringW(L"Connection", L"Mode", L"OpenXR", mode, 64, ini.c_str());
        GetPrivateProfileStringW(L"Connection", L"RuntimeJson", L"", custom, 32768, ini.c_str());
        auto requested = Hitman2Connection::Parse(mode);
        if (requested == Hitman2Connection::Mode::Meta || requested == Hitman2Connection::Mode::Auto)
            requested = Hitman2Connection::Mode::OpenXR;
        Hitman2Connection::Choice choice;
        std::wstring error;
        if (!Hitman2Connection::Resolve(requested, custom, false, choice, error)) {
            std::fwprintf(stderr, L"%ls\n", error.c_str());
            if (logFile)
                std::fclose(logFile);
            return 3;
        }
        SetEnvironmentVariableW(L"XR_RUNTIME_JSON", choice.runtimeJson.c_str());
    }
    const int result = check     ? Hitman2OpenXR::Probe(outputDirectory + L"Hitman2OpenXR-probe.json")
                       : pattern ? RunDiagnostic(true, seconds ? seconds : 5)
                                 : RunCapture(pid, seconds);
#else
    const int result =
        (check || pattern) ? RunDiagnostic(pattern, seconds ? seconds : 5) : RunCapture(pid, seconds);
#endif
    if (logFile) {
        std::fclose(logFile);
        logFile = nullptr;
    }
    return result;
}
