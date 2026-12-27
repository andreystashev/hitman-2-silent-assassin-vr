#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "vr_bridge.hpp"
#include "shared/h2_connection.hpp"
#include "launcher/h2_launch_connection.hpp"
#include "host/meta_runtime.hpp"
#include "shared/frame_copy.hpp"
#include "shared/stereo_pair.hpp"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace VRBridge {
namespace {
std::wstring hostPath, hostDirectory;
LogCallback logCallback = nullptr;
std::atomic<bool> requested{false}, hostRunning{false};
std::atomic<LONG> bridgeError{0};
std::atomic<VRIPC::SharedFrames*> mapping{nullptr};
HANDLE mapHandle = nullptr, hostProcess = nullptr;
SRWLOCK publishLock = SRWLOCK_INIT;
bool closing = false;
void (*cpuPublished)(unsigned) = nullptr;
std::size_t committedPixels[2]{};
void Log(const char* text) {
    if (logCallback)
        logCallback(text);
}
void LogValue(const char* label, const std::wstring& value) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0,
                                         nullptr, nullptr);
    if (size <= 0)
        return;
    std::string text(static_cast<std::size_t>(size), 0);
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), text.data(), size, nullptr,
                        nullptr);
    text.insert(0, label);
    Log(text.c_str());
}
LONG Read(volatile LONG& value) {
    return InterlockedCompareExchange(&value, 0, 0);
}
bool OpenMapping() {
    if (mapping.load())
        return true;
    wchar_t name[100];
    VRIPC::MappingName(name, 100, GetCurrentProcessId());
    VRIPC::SharedFrames* frames = nullptr;
    if (!VRIPC::CreateMapping(name, GetCurrentProcessId(), mapHandle, frames)) {
        bridgeError = static_cast<LONG>(GetLastError());
        Log(bridgeError == ERROR_ALREADY_EXISTS
                ? "VR IPC name already exists; refusing to overwrite another host session."
                : "VR IPC reservation or metadata commit failed.");
        return false;
    }
    mapping = frames;
    return true;
}
bool Start() {
    if (hostPath.empty()) {
        bridgeError = ERROR_INVALID_PARAMETER;
        return false;
    }
    if (!OpenMapping())
        return false;
    auto* frames = mapping.load();
    AcquireSRWLockExclusive(&publishLock);
    InterlockedExchange(&frames->hostReady, 0);
    InterlockedExchange(&frames->shutdown, 0);
    InterlockedExchange(&frames->captureEnabled, 1);
    InterlockedExchange(&frames->hostError, 0);
    InterlockedExchange(&frames->hostSubmittedFrames, 0);
    InterlockedExchange(&frames->trackingTick, 0);
    InterlockedExchange(&frames->trackingSequence, 0);
    InterlockedExchange(&frames->eyes[0].sequence, 0);
    InterlockedExchange(&frames->eyes[1].sequence, 0);
    ReleaseSRWLockExclusive(&publishLock);
    auto command = L"\"" + hostPath + L"\" --pid " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(hostPath.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        hostDirectory.c_str(), &startup, &process)) {
        bridgeError = static_cast<LONG>(GetLastError());
        InterlockedExchange(&frames->captureEnabled, 0);
        char message[192];
        std::snprintf(message, sizeof message,
                      "Cannot start the selected VR host (Windows error %ld); reinstall the complete Hitman "
                      "2 VR package.",
                      static_cast<long>(bridgeError.load()));
        Log(message);
        return false;
    }
    CloseHandle(process.hThread);
    hostProcess = process.hProcess;
    hostRunning = true;
    closing = false;
    bridgeError = 0;
    Log("Hitman 2 VR host started; awaiting D3D11 swapchains and headset focus.");
    return true;
}
} // namespace
void Initialize(const wchar_t* folder, LogCallback callback) {
    logCallback = callback;
    const std::wstring ini = std::wstring(folder) + L"vr.ini";
    H2LaunchConnection::Plan plan;
    std::wstring error;
    const bool metaInstalled = MetaRuntime::Installed(true);
    if (!H2LaunchConnection::Prepare(ini, folder, metaInstalled, plan, error)) {
        hostPath.clear();
        bridgeError = ERROR_INVALID_PARAMETER;
        Log("Invalid VR connection profile or incomplete x64 host package. Open Hitman2VR settings.");
        LogValue("VR connection error: ", error);
        return;
    }
    if (Hitman2Connection::IsOpenXR(plan.connection.mode))
        SetEnvironmentVariableW(L"XR_RUNTIME_JSON", plan.connection.runtimeJson.c_str());
    hostPath = plan.host;
    hostDirectory = folder;
    LogValue("VR connection selected: ", Hitman2Connection::Name(plan.connection.mode));
    LogValue("VR host selected: ", hostPath);
    if (!plan.connection.runtimeJson.empty())
        LogValue("OpenXR runtime selected: ", plan.connection.runtimeJson);
}
bool Requested() {
    return requested.load();
}
void Request(bool enable) {
    requested = enable;
}
void Tick() {
    auto* frames = mapping.load();
    if (hostProcess && WaitForSingleObject(hostProcess, 0) == WAIT_OBJECT_0) {
        DWORD exitCode = 0;
        GetExitCodeProcess(hostProcess, &exitCode);
        CloseHandle(hostProcess);
        hostProcess = nullptr;
        hostRunning = false;
        if (frames) {
            InterlockedExchange(&frames->hostReady, 0);
            InterlockedExchange(&frames->captureEnabled, 0);
        }
        if (!closing && requested.load()) {
            bridgeError =
                frames && Read(frames->hostError) ? Read(frames->hostError) : static_cast<LONG>(exitCode);
            requested = false;
            char message[192];
            std::snprintf(message, sizeof message,
                          "Hitman 2 VR host exited (process exit %lu, VR error %ld). See Hitman2VRHost.log, "
                          "then press F9 to retry.",
                          exitCode, static_cast<long>(bridgeError.load()));
            Log(message);
        } else
            Log("Hitman 2 VR host stopped.");
        closing = false;
    }
    if (hostProcess && !requested.load() && !closing) {
        closing = true;
        InterlockedExchange(&frames->captureEnabled, 0);
        InterlockedExchange(&frames->shutdown, 1);
        Log("Headset output stopping.");
    }
    if (!hostProcess && requested.load() && !Start())
        requested = false;
}
bool Ready() {
    auto* frames = mapping.load();
    return frames && requested.load() && Read(frames->captureEnabled) && !Read(frames->shutdown) &&
           Read(frames->hostReady) &&
           GetTickCount() - static_cast<DWORD>(Read(frames->hostHeartbeatTick)) < 3000;
}
bool EyeConfig(int eye, float* offset, float* fov) {
    if (eye < 0 || eye > 1 || !Ready())
        return false;
    auto* frames = mapping.load();
    std::memcpy(offset, frames->eyeOffset[eye], 3 * sizeof(float));
    std::memcpy(fov, frames->eyeFov[eye], 4 * sizeof(float));
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(offset[i]) || std::fabs(offset[i]) > 0.2f)
            return false;
    for (int i = 0; i < 4; ++i)
        if (!std::isfinite(fov[i]) || fov[i] <= 0.01f || fov[i] > 10.0f)
            return false;
    return Ready();
}
Tracking HeadPose() {
    Tracking sample{};
    sample.valid = false;
    auto* frames = mapping.load();
    if (!frames || !Ready())
        return sample;
    // Rendering can read between two consecutive compositor publications.
    // Retry a torn snapshot before relinquishing the tracked camera and arms.
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        const LONG before = Read(frames->trackingSequence);
        if (before & 1)
            continue;
        const DWORD tick = static_cast<DWORD>(Read(frames->trackingTick));
        sample.tick = tick;
        std::memcpy(sample.orientation, frames->trackingOrientation, 4 * sizeof(float));
        std::memcpy(sample.position, frames->trackingPosition, 3 * sizeof(float));
        MemoryBarrier();
        if (before != Read(frames->trackingSequence))
            continue;
        if (!tick || GetTickCount() - tick > 250)
            return Tracking{};
        double squared = 0;
        for (float v : sample.orientation)
            squared += double(v) * v;
        if (!std::isfinite(squared) || squared < 0.9 || squared > 1.1)
            return Tracking{};
        for (float v : sample.position)
            if (!std::isfinite(v))
                return Tracking{};
        sample.valid = true;
        return sample;
    }
    return Tracking{};
}
void RequestRecenter() {
    if (auto* frames = mapping.load())
        InterlockedExchange(&frames->recenterRequest, 1);
}
long RecenterAck() {
    auto* frames = mapping.load();
    return frames ? Read(frames->recenterAck) : 0;
}
void SetCPUPublished(void (*notify)(unsigned)) {
    cpuPublished = notify;
}
bool Publish(unsigned eye, const VRIPC::EyeMetadata& metadata, const std::uint8_t* pixels,
             std::uint32_t sourceStride, bool forceOpaque) {
    if (!sourceStride)
        sourceStride = metadata.stride;
    std::size_t bytes = 0;
    if (eye > 1 || !Ready() || !pixels ||
        !VRIPC::ImageBytes(metadata.width, metadata.height, metadata.stride, bytes) ||
        !FrameCopy::ValidLayout(metadata.width, metadata.height, sourceStride) ||
        (metadata.poseValid != VRIPC::kUiFrame && metadata.poseValid != VRIPC::kContextFrame &&
         metadata.poseValid != VRIPC::kSceneFrame && metadata.poseValid != VRIPC::kScopeFrame))
        return false;
    auto& frame = mapping.load()->eyes[eye];
    AcquireSRWLockExclusive(&publishLock);
    if (!Ready()) {
        ReleaseSRWLockExclusive(&publishLock);
        return false;
    }
    // Commit before opening the seqlock: an OOM keeps the last complete frame
    // readable, and no reader can observe an indefinitely odd sequence.
    if (!VRIPC::CommitEyePixels(frame, bytes, committedPixels[eye])) {
        bridgeError = static_cast<LONG>(GetLastError());
        ReleaseSRWLockExclusive(&publishLock);
        Log("VR IPC pixel commit failed; the previous complete frame is retained.");
        return false;
    }
    InterlockedIncrement(&frame.sequence);
    frame.metadata = metadata;
    FrameCopy::BGRA(frame.pixels, pixels, metadata.width, metadata.height, sourceStride, forceOpaque);
    if (cpuPublished)
        cpuPublished(1u << eye); // Invalidate older GPU slots before publishing the even CPU sequence.
    InterlockedIncrement(&frame.sequence);
    bridgeError = 0;
    ReleaseSRWLockExclusive(&publishLock);
    return true;
}
bool PublishPair(const VRIPC::EyeMetadata& left, const std::uint8_t* leftPixels,
                 const VRIPC::EyeMetadata& right, const std::uint8_t* rightPixels, std::uint32_t rightStride,
                 bool rightOpaque, bool leftOpaque, std::uint32_t leftStride) {
    if (!leftStride)
        leftStride = left.stride;
    std::size_t bytes = 0;
    if (!leftPixels || !rightPixels || !StereoPair::Matches(left, right, VRIPC::kSceneFrame) ||
        !VRIPC::ImageBytes(left.width, left.height, left.stride, bytes) ||
        !FrameCopy::ValidLayout(left.width, left.height, leftStride) ||
        !FrameCopy::ValidLayout(right.width, right.height, rightStride))
        return false;
    AcquireSRWLockExclusive(&publishLock);
    if (!Ready()) {
        ReleaseSRWLockExclusive(&publishLock);
        return false;
    }
    auto& eyes = mapping.load()->eyes;
    if (!VRIPC::CommitEyePixels(eyes[0], bytes, committedPixels[0]) ||
        !VRIPC::CommitEyePixels(eyes[1], bytes, committedPixels[1])) {
        bridgeError = static_cast<LONG>(GetLastError());
        ReleaseSRWLockExclusive(&publishLock);
        Log("VR IPC stereo pixel commit failed; the previous complete pair is retained.");
        return false;
    }
    for (auto& eye : eyes)
        InterlockedIncrement(&eye.sequence);
    eyes[0].metadata = left;
    eyes[1].metadata = right;
    FrameCopy::BGRA(eyes[0].pixels, leftPixels, left.width, left.height, leftStride, leftOpaque);
    FrameCopy::BGRA(eyes[1].pixels, rightPixels, right.width, right.height, rightStride, rightOpaque);
    if (cpuPublished)
        cpuPublished(3);
    for (auto& eye : eyes)
        InterlockedIncrement(&eye.sequence);
    bridgeError = 0;
    ReleaseSRWLockExclusive(&publishLock);
    return true;
}
void SetPanelSize(unsigned widthMm, unsigned distanceMm) {
    if (auto* shared = mapping.load()) {
        InterlockedExchange(&shared->panelWidthMm, static_cast<LONG>(widthMm));
        InterlockedExchange(&shared->panelDistanceMm, static_cast<LONG>(distanceMm));
    }
}
void SetInputContext(LONG context) {
    if (auto* shared = mapping.load())
        InterlockedExchange(&shared->inputContext, context);
}
void SetMovementYaw(float radians, float bodyTurn) {
    if (!std::isfinite(radians) || !std::isfinite(bodyTurn))
        return;
    if (auto* shared = mapping.load()) {
        InterlockedIncrement(&shared->movementSequence);
        shared->movementYaw = radians;
        shared->bodyTurn = bodyTurn;
        InterlockedExchange(&shared->movementTick, static_cast<LONG>(GetTickCount()));
        InterlockedIncrement(&shared->movementSequence);
    }
}
Stats Snapshot() {
    Stats result{};
    result.requested = requested.load();
    result.running = hostRunning.load();
    result.ready = Ready();
    result.error = bridgeError.load();
    auto* frames = mapping.load();
    if (!frames)
        return result;
    if (Read(frames->hostError))
        result.error = Read(frames->hostError);
    result.submitted = Read(frames->hostSubmittedFrames);
    result.visible = Read(frames->hostVisible);
    result.hmdPresent = Read(frames->hostHmdPresent);
    result.leftSequence = Read(frames->eyes[0].sequence);
    result.rightSequence = Read(frames->eyes[1].sequence);
    return result;
}
} // namespace VRBridge
