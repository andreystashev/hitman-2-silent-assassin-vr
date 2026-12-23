// Actual production bridge publication and independently mapped consumer.
// Runs only private processes/sections; no game, headset or input is opened.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// Replace only this translation unit's commit API. All tests still execute
// production VRBridge::Publish and its actual reservation/commit helpers.
namespace {
bool failCommit = false;
void* FixtureVirtualAlloc(void* address, SIZE_T bytes, DWORD type, DWORD protection) {
    if (failCommit && type == MEM_COMMIT) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return nullptr;
    }
    return VirtualAlloc(address, bytes, type, protection);
}
} // namespace
#define VirtualAlloc FixtureVirtualAlloc
#include "game/vr_bridge.cpp"
#undef VirtualAlloc
#include <cassert>
#include <vector>
#include <cstdlib>
#include <string>

namespace {
unsigned checks = 0;
void Check(bool value, const char* what) {
    ++checks;
    if (!value)
        std::fprintf(stderr, "IPC check failed: %s (Win32 %lu)\n", what, GetLastError());
    assert(value);
}
struct Step {
    unsigned width, height, kind;
};
constexpr Step Steps[] = {{0, 0, 0},
                          {1600, 1200, VRIPC::kSceneFrame},
                          {3840, 2160, VRIPC::kSceneFrame},
                          {5120, 1440, VRIPC::kSceneFrame},
                          {2160, 3840, VRIPC::kSceneFrame},
                          {800, 600, VRIPC::kUiFrame},
                          {0, 0, 0},
                          {0, 0, 0},
                          {3840, 2160, VRIPC::kSceneFrame},
                          {0, 0, 0},
                          {0, 0, 0},
                          {7680, 4320, VRIPC::kSceneFrame},
                          {1600, 1200, VRIPC::kSceneFrame}};
constexpr unsigned Packed4KStep = 2;
unsigned char Pixel(std::size_t at, unsigned id, unsigned eye) {
    return static_cast<unsigned char>((at / 4096 + id * 17 + eye * 83) & 255);
}
void EventName(wchar_t* name, std::size_t count, const wchar_t* kind, DWORD pid) {
    std::swprintf(name, count, L"Local\\Hitman2VR-Transport-%ls-%lu", kind, pid);
}
bool ReadEye(const VRIPC::EyeFrame& eye, VRIPC::EyeMetadata& meta, std::vector<unsigned char>& pixels) {
    const LONG before = eye.sequence;
    if (!before || (before & 1))
        return false;
    MemoryBarrier();
    std::memcpy(&meta, &eye.metadata, sizeof(meta));
    std::size_t bytes = 0;
    if (!VRIPC::ImageBytes(meta.width, meta.height, meta.stride, bytes) || !meta.frameId)
        return false;
    pixels.resize(bytes);
    std::memcpy(pixels.data(), eye.pixels, bytes);
    MemoryBarrier();
    return eye.sequence == before;
}
std::size_t Committed(const VRIPC::SharedFrames* shared) {
    const auto begin = reinterpret_cast<std::uintptr_t>(shared), end = begin + sizeof(*shared);
    std::size_t result = 0;
    for (auto at = begin; at < end;) {
        MEMORY_BASIC_INFORMATION info{};
        Check(VirtualQuery(reinterpret_cast<void*>(at), &info, sizeof(info)) == sizeof(info),
              "query private section");
        const auto stop = (std::min)(end, reinterpret_cast<std::uintptr_t>(info.BaseAddress) +
                                              static_cast<std::uintptr_t>(info.RegionSize));
        Check(stop > at, "query advances");
        if (info.State == MEM_COMMIT)
            result += stop - at;
        at = stop;
    }
    return result;
}
int Reader(DWORD pid) {
    wchar_t name[120]{};
    VRIPC::MappingName(name, 120, pid);
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    Check(mapping != nullptr, "reader opens producer section");
    const auto* shared = static_cast<const VRIPC::SharedFrames*>(
        MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(VRIPC::SharedFrames)));
    Check(shared != nullptr, "reader maps reserved section before growth");
    EventName(name, 120, L"request", pid);
    HANDLE request = OpenEventW(SYNCHRONIZE, FALSE, name);
    Check(request != nullptr, "reader request event");
    EventName(name, 120, L"ack", pid);
    HANDLE ack = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    Check(ack != nullptr, "reader ack event");
    Check(VRIPC::Compatible(shared, pid), "initial cross-process ABI");
    Check(SetEvent(ack) != FALSE, "reader ready");
    for (;;) {
        Check(WaitForSingleObject(request, 20000) == WAIT_OBJECT_0, "reader receives publication");
        const auto step = static_cast<unsigned>(shared->hostSubmittedFrames);
        if (!step) {
            Check(SetEvent(ack) != FALSE, "reader final acknowledgement");
            break;
        }
        if (step == 9) {
            Check(!VRIPC::Compatible(shared, pid), "unknown protocol is rejected before pixel access");
        } else {
            Check(VRIPC::Compatible(shared, pid), "published protocol is compatible");
            for (unsigned side = 0; side < 2; ++side) {
                VRIPC::EyeMetadata meta{};
                std::vector<unsigned char> pixels;
                const bool valid = ReadEye(shared->eyes[side], meta, pixels);
                if (step == 6 || step == 7 || step == 10) {
                    Check(!valid, "reset/unfinished/bad-stride frame is rejected");
                    continue;
                }
                Check(valid, "newly committed pixels readable from pre-existing consumer view");
                const auto frame = Steps[step].kind == VRIPC::kSceneFrame ? step * 2 + side : step;
                Check(meta.width == Steps[step].width && meta.height == Steps[step].height &&
                          meta.poseValid == Steps[step].kind && meta.frameId == frame,
                      "metadata follows actual source resize and eye parity");
                Check(meta.sensorTime == double(step) + .25 * side &&
                          meta.headPosition[0] == (side ? 1.f : -1.f) / 32 &&
                          meta.fov[0] == 1.f + .25f * side,
                      "each eye retains its own capture pose, FOV and sensor time");
                bool equal = true;
                for (std::size_t at = 0; at < pixels.size(); ++at) {
                    const auto expected = step == Packed4KStep && at % 4 == 3 ? 255 : Pixel(at, step, side);
                    if (pixels[at] != expected) {
                        equal = false;
                        break;
                    }
                }
                Check(equal, "every published byte matches its eye and frame");
            }
        }
        Check(SetEvent(ack) != FALSE, "reader acknowledges complete verification");
    }
    UnmapViewOfFile(shared);
    CloseHandle(mapping);
    CloseHandle(request);
    CloseHandle(ack);
    std::printf("Independent %zu-bit IPC reader: %u checks passed.\n", sizeof(void*) * 8, checks);
    return 0;
}
void Publish(VRIPC::SharedFrames* shared, unsigned step) {
    const auto mode = Steps[step];
    const auto bytes = std::size_t(mode.width) * mode.height * 4;
    std::vector<unsigned char> pixels[2];
    const bool packed = step == Packed4KStep;
    std::vector<unsigned char> stereoSurface(packed ? bytes * 2 : 0);
    VRIPC::EyeMetadata meta[2]{};
    const auto tick = GetTickCount();
    const bool stereo = mode.kind == VRIPC::kSceneFrame;
    for (unsigned side = 0; side < 2; ++side) {
        auto& eye = meta[side];
        eye.width = mode.width;
        eye.height = mode.height;
        eye.stride = mode.width * 4;
        eye.tick = tick;
        eye.frameId = stereo ? step * 2 + side : step;
        eye.poseValid = mode.kind;
        eye.headOrientation[3] = 1;
        for (auto& tangent : eye.fov)
            tangent = 1;
        eye.sensorTime = double(step) + .25 * side;
        eye.headPosition[0] = (side ? 1.f : -1.f) / 32;
        eye.fov[0] = 1.f + .25f * side;
        if (packed) {
            for (unsigned row = 0; row < mode.height; ++row) {
                const auto from = std::size_t(row) * eye.stride;
                auto* destination = stereoSurface.data() + from * 2 + side * eye.stride;
                for (unsigned col = 0; col < eye.stride; ++col)
                    destination[col] = Pixel(from + col, step, side);
            }
        } else {
            pixels[side].resize(bytes);
            for (std::size_t at = 0; at < bytes; ++at)
                pixels[side][at] = Pixel(at, step, side);
        }
        if (!stereo)
            Check(VRBridge::Publish(side, eye, pixels[side].data(), eye.stride, false),
                  "actual bridge publishes a menu eye");
    }
    if (packed) {
        const unsigned stride = meta[0].stride * 2;
        Check(VRBridge::PublishPair(meta[0], stereoSurface.data(), meta[1],
                                    stereoSurface.data() + meta[0].stride, stride, true, true, stride),
              "packed 4K pair preserves both eyes and makes alpha opaque");
    } else if (stereo)
        Check(VRBridge::PublishPair(meta[0], pixels[0].data(), meta[1], pixels[1].data(), meta[1].stride,
                                    false),
              "actual bridge publishes both eyes of a scene together");
    const std::size_t peak = step >= 11 ? 132710400u : 33177600u;
    Check(Committed(shared) <= 2 * peak + 32768,
          "commit bounded by largest published image, not 512MB capacity");
    Check(VRBridge::mapping.load() == shared, "resolution changes retain the same mapped address");
    for (unsigned side = 0; side < 2; ++side)
        Check(VRBridge::committedPixels[side] >= bytes && VRBridge::committedPixels[side] <= peak,
              "per-eye committed high-water remains bounded");
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && !std::wcscmp(argv[1], L"--reader"))
        return Reader(static_cast<DWORD>(std::wcstoul(argv[2], nullptr, 10)));
    const DWORD pid = GetCurrentProcessId();
    wchar_t name[120]{};
    VRIPC::MappingName(name, 120, pid);
    std::size_t imageBytes = 0;
    Check(VRIPC::ImageBytes(8192, 8192, 32768, imageBytes) && imageBytes == 268435456,
          "8K square capacity has exact nonoverflowing byte count");
    Check(!VRIPC::ImageBytes(0, 1, 0, imageBytes) && !imageBytes, "zero source rejected");
    Check(!VRIPC::ImageBytes(8192, 8193, 32768, imageBytes) && !imageBytes, "over-height source rejected");
    Check(!VRIPC::ImageBytes(0xffffffffu, 0xffffffffu, 0xfffffffcu, imageBytes) && !imageBytes,
          "32-bit overflow source rejected");
    Check(!VRIPC::CommitRange(nullptr, 4096), "null commit rejected");
    Check(!VRIPC::CommitRange(reinterpret_cast<void*>(~std::uintptr_t(0) - 15), 32),
          "wrapping commit range rejected");
    HANDLE mapping = nullptr;
    VRIPC::SharedFrames* shared = nullptr;
    failCommit = true;
    Check(!VRIPC::CreateMapping(name, pid, mapping, shared) && GetLastError() == ERROR_NOT_ENOUGH_MEMORY &&
              !mapping && !shared,
          "header commit failure returns no half-initialized section");
    failCommit = false;
    Check(VRIPC::CreateMapping(name, pid, mapping, shared),
          "producer reserves pointer-free production mapping");
    const auto initialCommit = Committed(shared);
    Check(initialCommit <= 8192, "initial commit contains metadata pages only");
    std::printf("Initial reserved IPC backing: %zu bytes (capacity %zu).\n", initialCommit, sizeof(*shared));
    HANDLE duplicate = nullptr;
    VRIPC::SharedFrames* rejected = nullptr;
    Check(!VRIPC::CreateMapping(name, pid, duplicate, rejected) && GetLastError() == ERROR_ALREADY_EXISTS &&
              !duplicate && !rejected,
          "existing section is never overwritten");
    EventName(name, 120, L"request", pid);
    HANDLE request = CreateEventW(nullptr, FALSE, FALSE, name);
    Check(request != nullptr, "producer request event");
    EventName(name, 120, L"ack", pid);
    HANDLE ack = CreateEventW(nullptr, FALSE, FALSE, name);
    Check(ack != nullptr, "producer ack event");
    wchar_t own[MAX_PATH]{};
    Check(GetModuleFileNameW(nullptr, own, MAX_PATH) != 0, "private executable identity");
    const wchar_t* executable = argc == 2 ? argv[1] : own;
    auto command = L"\"" + std::wstring(executable) + L"\" --reader " + std::to_wstring(pid);
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
    HANDLE outputRead = nullptr, outputWrite = nullptr;
    Check(CreatePipe(&outputRead, &outputWrite, &attributes, 0) != FALSE, "private consumer output pipe");
    Check(SetHandleInformation(outputRead, HANDLE_FLAG_INHERIT, 0) != FALSE,
          "consumer cannot inherit pipe reader");
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = startup.hStdError = outputWrite;
    PROCESS_INFORMATION child{};
    Check(CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                         nullptr, &startup, &child) != FALSE,
          "start independent private consumer");
    CloseHandle(outputWrite);
    CloseHandle(child.hThread);
    Check(WaitForSingleObject(ack, 15000) == WAIT_OBJECT_0, "consumer maps before producer commits pixels");
    VRBridge::mapping = shared;
    VRBridge::requested = true;
    shared->captureEnabled = shared->hostReady = 1;
    const auto next = [&](unsigned step) {
        InterlockedExchange(&shared->hostSubmittedFrames, step);
        Check(SetEvent(request) != FALSE, "notify consumer");
        Check(WaitForSingleObject(ack, 15000) == WAIT_OBJECT_0, "consumer verifies before next mutation");
    };
    for (unsigned step = 1; step <= 5; ++step) {
        shared->hostHeartbeatTick = GetTickCount();
        Publish(shared, step);
        if (step == 1) {
            Check(Committed(shared) < 20 * 1024 * 1024, "1600x1200 commits less than20MB for both eyes");
            std::printf("1600x1200 two-eye backing: %zu bytes.\n", Committed(shared));
            const LONG before = shared->eyes[0].sequence;
            const auto metadata = shared->eyes[0].metadata;
            const auto committed = VRBridge::committedPixels[0];
            VRIPC::EyeMetadata larger = metadata;
            larger.width = 3840;
            larger.height = 2160;
            larger.stride = larger.width * 4;
            std::vector<unsigned char> pixels(std::size_t(larger.stride) * larger.height, 0x7f);
            failCommit = true;
            Check(!VRBridge::Publish(0, larger, pixels.data(), larger.stride, false),
                  "actual publication reports injected commit failure");
            failCommit = false;
            Check(VRBridge::Snapshot().error == ERROR_NOT_ENOUGH_MEMORY,
                  "commit failure exposes the Win32 OOM diagnostic");
            Check(shared->eyes[0].sequence == before && !(before & 1),
                  "failed commit never leaves an odd or changed sequence");
            Check(std::memcmp(&shared->eyes[0].metadata, &metadata, sizeof(metadata)) == 0,
                  "failed commit retains complete previous metadata");
            Check(VRBridge::committedPixels[0] == committed,
                  "failed commit never advances producer high-water");
        }
        if (step == 2)
            Check(VRBridge::Snapshot().error == 0,
                  "successful retry clears the prior commit failure diagnostic");
        next(step);
    }
    const auto peakCommitted = Committed(shared);
    const auto leftHighWater = VRBridge::committedPixels[0], rightHighWater = VRBridge::committedPixels[1];
    for (auto& eye : shared->eyes)
        InterlockedExchange(&eye.sequence, 0);
    next(6);
    Check(Committed(shared) == peakCommitted && VRBridge::committedPixels[0] == leftHighWater &&
              VRBridge::committedPixels[1] == rightHighWater,
          "F9/reset retains backing and per-eye high-water for in-flight readers");
    for (auto& eye : shared->eyes)
        InterlockedIncrement(&eye.sequence);
    next(7);
    for (auto& eye : shared->eyes)
        InterlockedExchange(&eye.sequence, 0);
    shared->hostHeartbeatTick = GetTickCount();
    Publish(shared, 8);
    next(8);
    shared->version = VRIPC::kVersion - 1;
    next(9);
    shared->version = VRIPC::kVersion;
    shared->version = VRIPC::kVersion + 1;
    next(9);
    shared->version = VRIPC::kVersion;
    Check(!VRIPC::Compatible(shared, pid + 1), "different game PID rejected");
    shared->bytes -= 64;
    Check(!VRIPC::Compatible(shared, pid), "old mapping size rejected");
    shared->bytes += 64;
    shared->magic ^= 1;
    Check(!VRIPC::Compatible(shared, pid), "other game magic rejected");
    shared->magic ^= 1;
    VRBridge::SetInputContext(VRIPC::kInputCinematic);
    VRBridge::SetMovementYaw(.3f, -.2f);
    Check(shared->inputContext == VRIPC::kInputCinematic && shared->bodyTurn == -.2f &&
              shared->movementYaw == .3f && !(shared->movementSequence & 1),
          "Hitman 2 input contexts and body-turn ABI retained");
    for (auto& eye : shared->eyes) {
        InterlockedIncrement(&eye.sequence);
        eye.metadata.stride -= 4;
        InterlockedIncrement(&eye.sequence);
    }
    next(10);
    shared->hostHeartbeatTick = GetTickCount();
    Publish(shared, 11);
    next(11);
    Check(VRBridge::committedPixels[0] == 132710400 && VRBridge::committedPixels[1] == 132710400,
          "actual 8K publication commits its exact image size per eye");
    std::printf("7680x4320 two-eye backing: %zu bytes; image bytes %zu per eye.\n", Committed(shared),
                VRBridge::committedPixels[0]);
    shared->hostHeartbeatTick = GetTickCount();
    Publish(shared, 12);
    next(12);
    Check(VRBridge::committedPixels[0] == 132710400 && VRBridge::committedPixels[1] == 132710400,
          "8K-to-small resize keeps high-water pages safe for in-flight readers");
    VRIPC::EyeMetadata bad{};
    bad.width = 8193;
    bad.height = 1;
    bad.stride = bad.width * 4;
    bad.poseValid = VRIPC::kUiFrame;
    unsigned char pixel[4]{};
    shared->hostHeartbeatTick = GetTickCount();
    const auto sequence = shared->eyes[0].sequence;
    Check(!VRBridge::Publish(0, bad, pixel, bad.stride, false) && shared->eyes[0].sequence == sequence,
          "over-limit source rejects before touching sequence/pixels");
    if (sizeof(std::size_t) == 4) {
        bad.width = 8192;
        bad.height = 8192;
        bad.stride = 32768;
        Check(!FrameCopy::ValidLayout(bad.width, bad.height, 0xffffffffu),
              "32-bit source pitch times height overflow rejected");
        Check(!VRBridge::Publish(0, bad, pixel, 0xffffffffu, false) && shared->eyes[0].sequence == sequence,
              "actual bridge rejects source-pitch overflow before memory access or commit");
    }
    std::size_t committed = 0;
    Check(!VRIPC::CommitEyePixels(shared->eyes[0], VRIPC::kMaxImageBytes + 1, committed) && !committed,
          "oversized commit rejects");
    Check(!VRIPC::CommitEyePixels(shared->eyes[0], 0, committed) && !committed,
          "zero pixel commitment rejected");
    committed = VRIPC::kMaxImageBytes + 1;
    Check(!VRIPC::CommitEyePixels(shared->eyes[0], 1, committed), "invalid producer high-water rejected");
    next(0);
    Check(WaitForSingleObject(child.hProcess, 15000) == WAIT_OBJECT_0, "private reader exits");
    DWORD code = 1;
    Check(GetExitCodeProcess(child.hProcess, &code) && !code, "private consumer passes all checks");
    CloseHandle(child.hProcess);
    char output[4096]{};
    DWORD outputBytes = 0;
    Check(ReadFile(outputRead, output, sizeof(output) - 1, &outputBytes, nullptr) && outputBytes,
          "independent consumer reports its results");
    std::fwrite(output, 1, outputBytes, stdout);
    CloseHandle(outputRead);
    VRBridge::mapping = nullptr;
    VRBridge::requested = false;
    UnmapViewOfFile(shared);
    CloseHandle(mapping);
    CloseHandle(request);
    CloseHandle(ack);
    std::printf("Production %zu-bit bridge IPCv%u: %u checks passed; "
                "1600x1200/4K/8K/ultrawide/portrait/resize/reset/odd/version guarded.\n",
                sizeof(void*) * 8, VRIPC::kVersion, checks);
    return 0;
}
