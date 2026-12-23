#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>
#include <cwchar>
#include <type_traits>

// 6DOF controller/hand transport for Hitman 2: Silent Assassin VR.
// Byte-compatible port of the Blood Money mod's proven hands ABI
// (vr-prototype/hands/src/hands_tracking.hpp + hands_ipc.hpp): the producer
// (Hitman2VRHost.exe, which already owns the LibOVR session) publishes a
// TrackingFrame into `Local\Hitman2VRHands-<pid>`; the game side reads it. Byte layout matches the Contracts hands ABI.
// A separate mapping keeps the frame transport (vr_ipc.hpp) untouched, so the
// stereo/controls iteration can continue independently of hands work.
namespace Hands {

constexpr int Left = 0;
constexpr int Right = 1;

// Native Meta tracking space: metres, +X right, +Y up, -Z forward.
// rotation is a row-vector device-to-tracking matrix: the right/up/back
// device axes are stored as complete rows (see RotationFromQuat below).
// A cleared pose is invalid.
struct Pose {
    float rotation[9]{};
    float position[3]{};
    double sensorTime = 0;
    DWORD tick = 0;
    bool orientationValid = false;
    bool positionValid = false;
};

struct Hand {
    Pose pose{};
    float trigger = 0;
    float grip = 0;
    float stick[2]{};
    // Raw LibOVR masks restricted to this hand; values retain SDK bit numbers.
    uint32_t buttons = 0;
    uint32_t touches = 0;
    bool inputValid = false;
};

struct TrackingFrame {
    Pose head{};
    Hand hands[2]{}; // Left = 0, Right = 1.
    DWORD tick = 0;
    bool present = false;
    bool mounted = false;
};

// Row-major device-to-tracking rotation for a LibOVR quaternion (x,y,z,w).
inline void RotationFromQuat(const float q[4], float out[9]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float xx = x * x, yy = y * y, zz = z * z;
    out[0] = 1 - 2 * (yy + zz);
    out[1] = 2 * (x * y + w * z);
    out[2] = 2 * (x * z - w * y);
    out[3] = 2 * (x * y - w * z);
    out[4] = 1 - 2 * (xx + zz);
    out[5] = 2 * (y * z + w * x);
    out[6] = 2 * (x * z + w * y);
    out[7] = 2 * (y * z - w * x);
    out[8] = 1 - 2 * (xx + yy);
}

// A hand sample is fresh enough to steer rendering for 100 ms after its tick,
// matching the Blood Money consumer (ValidHand).
inline bool Fresh(const Pose& pose, DWORD now) {
    return pose.orientationValid && pose.positionValid && static_cast<LONG>(now - pose.tick) >= 0 &&
           now - pose.tick <= 100;
}

} // namespace Hands

namespace HandsIPC {

constexpr uint32_t Magic = 0x48563248; // memory bytes "H2VH", distinct from Contracts.
constexpr uint32_t Version = 1;
constexpr DWORD ConsumerTimeoutMs = 5000;

#pragma pack(push, 8)
struct alignas(64) SharedTracking {
    uint32_t magic;
    uint32_t version;
    uint32_t bytes;
    uint32_t gamePid;
    // Only the host writes sequence/payload; odd sequence means a write is in
    // progress. The consumer copies the payload between matching even
    // Interlocked sequence reads.
    volatile LONG sequence;
    volatile LONG shutdown;
    volatile LONG heartbeatTick;
    volatile LONG consumerHeartbeatTick;
    volatile LONG connected;
    volatile LONG error;
    // Positive PID: active writer; negative PID: that writer is initializing.
    // A claimant must prove the previous process stopped before changing it.
    volatile LONG hostPid;
    char errorText[512];
    Hands::TrackingFrame frame;
};
#pragma pack(pop)

static_assert(sizeof(LONG) == 4 && sizeof(DWORD) == 4 && sizeof(bool) == 1,
              "Unexpected Win32 IPC scalar ABI");
static_assert(std::is_standard_layout<Hands::Pose>::value, "Pose IPC must have standard layout");
static_assert(std::is_standard_layout<Hands::Hand>::value, "Hand IPC must have standard layout");
static_assert(std::is_standard_layout<Hands::TrackingFrame>::value, "Frame IPC must have standard layout");
static_assert(std::is_trivially_copyable<Hands::TrackingFrame>::value, "Frame IPC must be copyable");
static_assert(sizeof(Hands::Pose) == 64, "Unexpected pose IPC size");
static_assert(offsetof(Hands::Pose, sensorTime) == 48, "Unexpected pose timestamp offset");
static_assert(offsetof(Hands::Pose, orientationValid) == 60, "Unexpected pose validity offset");
static_assert(sizeof(Hands::Hand) == 96 && offsetof(Hands::Hand, inputValid) == 88,
              "Unexpected hand IPC ABI");
static_assert(sizeof(Hands::TrackingFrame) == 264, "Unexpected tracking frame IPC size");
static_assert(offsetof(Hands::TrackingFrame, hands) == 64, "Unexpected frame hand offset");
static_assert(offsetof(Hands::TrackingFrame, tick) == 256, "Unexpected frame tick offset");
static_assert(std::is_standard_layout<SharedTracking>::value, "Shared IPC must have standard layout");
static_assert(alignof(SharedTracking) == 64 && sizeof(SharedTracking) == 832,
              "Unexpected shared IPC size/alignment");
static_assert(offsetof(SharedTracking, sequence) == 16, "Unexpected sequence offset");
static_assert(offsetof(SharedTracking, shutdown) == 20, "Unexpected shutdown offset");
static_assert(offsetof(SharedTracking, heartbeatTick) == 24, "Unexpected host heartbeat offset");
static_assert(offsetof(SharedTracking, consumerHeartbeatTick) == 28, "Unexpected consumer heartbeat offset");
static_assert(offsetof(SharedTracking, connected) == 32, "Unexpected connection offset");
static_assert(offsetof(SharedTracking, error) == 36, "Unexpected error offset");
static_assert(offsetof(SharedTracking, hostPid) == 40, "Unexpected host claim offset");
static_assert(offsetof(SharedTracking, errorText) == 44, "Unexpected error text offset");
static_assert(offsetof(SharedTracking, frame) == 560, "Unexpected frame offset");

inline bool MappingName(DWORD gamePid, wchar_t* destination, size_t characters) {
    if (!gamePid || !destination || !characters)
        return false;
    const int written = std::swprintf(destination, characters, L"Local\\Hitman2VRHands-%lu", gamePid);
    return written > 0 && static_cast<size_t>(written) < characters;
}

inline bool Compatible(const SharedTracking& shared, DWORD gamePid) {
    return shared.magic == Magic && shared.version == Version && shared.bytes == sizeof(SharedTracking) &&
           shared.gamePid == gamePid;
}

// ---- Producer side (Hitman2VRHost.exe) ----
// Creates (or opens) the mapping and claims writer ownership. Returns null
// when another live host already claimed it (open its process to liveness).
inline SharedTracking* CreateProducer(DWORD gamePid) {
    wchar_t name[64];
    if (!MappingName(gamePid, name, 64))
        return nullptr;
    const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                              static_cast<DWORD>(sizeof(SharedTracking)), name);
    if (!mapping)
        return nullptr;
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    auto* shared = static_cast<SharedTracking*>(
        MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedTracking)));
    // Keep the mapping handle open for the producer's lifetime: closing it
    // drops the section name even while the view keeps the memory alive, and
    // the consumer's OpenFileMappingW then never finds the channel.
    if (!shared) {
        CloseHandle(mapping);
        return nullptr;
    }
    const auto reject = [&]() -> SharedTracking* {
        UnmapViewOfFile(shared);
        CloseHandle(mapping);
        return nullptr;
    };
    if (existed && !Compatible(*shared, gamePid))
        return reject();
    const LONG self = static_cast<LONG>(GetCurrentProcessId());
    if (self <= 0)
        return reject();
    const LONG initializing = -self;
    const LONG owner = InterlockedCompareExchange(&shared->hostPid, initializing, 0);
    if (owner != 0) {
        // Keep initialization exclusive too. An exited process can still be
        // opened while a launcher/diagnostic retains its process handle.
        const DWORD ownerPid = owner < 0 ? 0u - static_cast<DWORD>(owner) : static_cast<DWORD>(owner);
        HANDLE previous = OpenProcess(SYNCHRONIZE, FALSE, ownerPid);
        if (previous) {
            const DWORD state = WaitForSingleObject(previous, 0);
            CloseHandle(previous);
            if (state != WAIT_OBJECT_0)
                return reject();
        } else if (GetLastError() != ERROR_INVALID_PARAMETER) {
            // Access denied does not establish that another writer stopped.
            return reject();
        }
        if (InterlockedCompareExchange(&shared->hostPid, initializing, owner) != owner)
            return reject();
    }
    // No payload from the former writer may become readable during startup.
    // Sequence zero remains unpublished until the first actual tracking frame.
    InterlockedExchange(&shared->sequence, 1);
    MemoryBarrier();
    shared->frame = {};
    shared->magic = Magic;
    shared->version = Version;
    shared->bytes = static_cast<uint32_t>(sizeof(SharedTracking));
    shared->gamePid = gamePid;
    shared->errorText[0] = '\0';
    InterlockedExchange(&shared->heartbeatTick, static_cast<LONG>(GetTickCount()));
    InterlockedExchange(&shared->consumerHeartbeatTick, 0);
    InterlockedExchange(&shared->connected, 0);
    InterlockedExchange(&shared->error, 0);
    InterlockedExchange(&shared->shutdown, 0);
    InterlockedExchange(&shared->sequence, 0);
    InterlockedExchange(&shared->hostPid, self);
    return shared;
}

// Seqlock publish: (seq+1)|1 -> payload -> memory barrier -> seq+1.
inline void PublishFrame(SharedTracking* shared, const Hands::TrackingFrame& frame) {
    if (!shared ||
        InterlockedCompareExchange(&shared->hostPid, 0, 0) != static_cast<LONG>(GetCurrentProcessId()) ||
        InterlockedCompareExchange(&shared->shutdown, 0, 0))
        return;
    const LONG sequence = InterlockedCompareExchange(&shared->sequence, 0, 0);
    const DWORD writing = (static_cast<DWORD>(sequence) + 1u) | 1u;
    InterlockedExchange(&shared->sequence, static_cast<LONG>(writing));
    MemoryBarrier();
    shared->frame = frame;
    MemoryBarrier();
    InterlockedExchange(&shared->sequence, static_cast<LONG>(writing + 1u));
    InterlockedExchange(&shared->heartbeatTick, static_cast<LONG>(GetTickCount()));
}

// ---- Consumer side (Hitman2VR.dll) ----
inline SharedTracking* OpenConsumer(DWORD gamePid) {
    wchar_t name[64];
    if (!MappingName(gamePid, name, 64))
        return nullptr;
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!mapping)
        return nullptr;
    auto* shared = static_cast<SharedTracking*>(
        MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedTracking)));
    CloseHandle(mapping);
    if (shared && !Compatible(*shared, gamePid)) {
        UnmapViewOfFile(shared);
        return nullptr;
    }
    return shared;
}

// Three-attempt seqlock read, mirroring the Blood Money consumer. False means
// torn read or a silent host; the previous output is left untouched.
inline bool ReadFrame(SharedTracking* shared, Hands::TrackingFrame& out) {
    if (!shared)
        return false;
    InterlockedExchange(&shared->consumerHeartbeatTick, static_cast<LONG>(GetTickCount()));
    for (int attempt = 0; attempt < 3; ++attempt) {
        const LONG host = InterlockedCompareExchange(&shared->hostPid, 0, 0);
        if (host <= 0 || InterlockedCompareExchange(&shared->shutdown, 0, 0))
            continue;
        const LONG before = InterlockedCompareExchange(&shared->sequence, 0, 0);
        if (before == 0 || (before & 1) != 0)
            continue;
        Hands::TrackingFrame copy = shared->frame;
        MemoryBarrier();
        const LONG after = InterlockedCompareExchange(&shared->sequence, 0, 0);
        if (before == after && host == InterlockedCompareExchange(&shared->hostPid, 0, 0) &&
            !InterlockedCompareExchange(&shared->shutdown, 0, 0)) {
            out = copy;
            return true;
        }
    }
    return false;
}

} // namespace HandsIPC
