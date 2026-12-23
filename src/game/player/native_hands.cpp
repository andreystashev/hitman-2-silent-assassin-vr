#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "native_hands.hpp"
#include "native_hands_math.hpp"
#include "native_rig.hpp"
#include "game/interaction/native_grip.hpp"
#include "shared/hands_ipc.hpp"
#include <atomic>

static_assert(sizeof(void*) == 4, "Hitman 2 native hands require x86");
namespace {
using namespace NativeCameraMath;
// Playable ZHITMAN2 vtable and camera-mode field (mode 1 = first person).
constexpr std::uintptr_t kPlayerVtableRva = 0x258B60, kPlayerModeOffset = 0x11F0;
NativeHands::Settings settings;
std::uintptr_t image = 0, owner = 0;
std::uint32_t lastRecenter = 0;
std::atomic<bool> installed{false}, connected{false}, hostAlive{false};
std::atomic<bool> fresh[2]{};
std::atomic<std::uint64_t> released{0}, rejected{0};
std::atomic<std::uintptr_t> publishedPlayer{0};
HandsIPC::SharedTracking* shared = nullptr;
DWORD openAttempt = 0;
Hands::TrackingFrame cachedFrame;
LONG cachedHost = 0;
bool haveCachedFrame = false;
Hands::TrackingFrame pairFrame;
std::uint64_t handsPair = 0;
LONG pairHost = 0;
bool havePairFrame = false;
SRWLOCK visualLock = SRWLOCK_INIT;
NativeHands::VisualTargets visualTargets;
Hands::TrackingFrame visualInput;

template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T count = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof(value),
                             &count) &&
           count == sizeof(value);
}
bool CurrentPlayer(std::uintptr_t player) {
    std::uintptr_t vtable = 0;
    unsigned mode = 0;
    return player && Read(player, vtable) && vtable == image + H2ExeProfile::Rva(kPlayerVtableRva) &&
           Read(player + kPlayerModeOffset, mode) && mode == 1;
}
void DetachChannel(DWORD now) {
    // OpenConsumer closes its section handle after mapping. The view can
    // outlive a terminated producer while the name disappears; another host
    // then creates a DIFFERENT section with the same name. Never keep polling
    // that orphaned view or send its heartbeat to an already replaced host.
    if (shared)
        UnmapViewOfFile(shared);
    shared = nullptr;
    connected = false;
    hostAlive = false;
    haveCachedFrame = false;
    cachedHost = 0;
    cachedFrame = {};
    openAttempt = now; // bounded reconnect: at most one open attempt per second
}
bool Sample(Hands::TrackingFrame& frame) {
    const DWORD now = GetTickCount();
    if (!shared && (openAttempt == 0 || now - openAttempt >= 1000)) {
        openAttempt = now;
        shared = HandsIPC::OpenConsumer(GetCurrentProcessId());
        connected = shared != nullptr;
    }
    if (!shared)
        return false;
    // Producer connected acknowledges OUR heartbeat. Waiting for connected
    // before sending the first heartbeat deadlocks a newly opened consumer.
    InterlockedExchange(&shared->consumerHeartbeatTick, static_cast<LONG>(now));
    const LONG heartbeat = InterlockedCompareExchange(&shared->heartbeatTick, 0, 0);
    const LONG host = InterlockedCompareExchange(&shared->hostPid, 0, 0);
    const bool shutdown = InterlockedCompareExchange(&shared->shutdown, 0, 0) != 0;
    const DWORD heartbeatNow = GetTickCount();
    const LONG heartbeatAge = static_cast<LONG>(heartbeatNow - static_cast<DWORD>(heartbeat));
    if (shutdown || heartbeatAge > static_cast<LONG>(HandsIPC::ConsumerTimeoutMs)) {
        DetachChannel(heartbeatNow);
        return false;
    }
    const bool alive = host > 0 && heartbeatAge >= 0;
    hostAlive = alive;
    if (!alive) {
        haveCachedFrame = false;
        cachedHost = 0;
        return false;
    }
    if (cachedHost != host) {
        haveCachedFrame = false;
        cachedHost = host;
    }
    Hands::TrackingFrame candidate;
    const bool read = HandsIPC::ReadFrame(shared, candidate);
    if (InterlockedCompareExchange(&shared->shutdown, 0, 0) != 0) {
        DetachChannel(GetTickCount());
        return false;
    }
    if (InterlockedCompareExchange(&shared->hostPid, 0, 0) != host) {
        haveCachedFrame = false;
        cachedHost = 0;
        hostAlive = false;
        return false;
    }
    const DWORD sampleNow = GetTickCount();
    if (read) {
        // An explicit invalid/unmounted frame must revoke the previous pose.
        // Only a torn seqlock read may reuse the last accepted payload.
        haveCachedFrame = candidate.present && candidate.mounted && Hands::Fresh(candidate.head, sampleNow);
        if (!haveCachedFrame)
            return false;
        cachedFrame = candidate;
    } else if (!haveCachedFrame || !cachedFrame.present || !cachedFrame.mounted ||
               !Hands::Fresh(cachedFrame.head, sampleNow)) {
        haveCachedFrame = false;
        return false;
    }
    frame = cachedFrame; // Preserve original sample ticks; no freshness extension.
    return true;
}
} // namespace

namespace NativeHands {
bool ReadTracking(Hands::TrackingFrame& frame) {
    return Sample(frame);
}
bool Configure(Settings value, Log log, bool openGlReplay) {
    if (installed)
        return true;
    settings = value;
    NativeGrip::Configure(settings.nativeGrip, settings.unitsPerMetre);
    if (!settings.enabled)
        return false;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    // ZIKHAND::SetTarget only stores action callbacks/targets; it does not
    // drive these rendered arm bones. The verified skeleton stage consumes
    // these world-space tracking samples instead, before skin/shadow palettes.
    if (settings.nativeArmIK && !NativeRig::Install(true, log, openGlReplay) && log)
        log("Native skeleton hook unavailable; tracked hand targets remain available.");
    installed = true;
    if (log)
        log("Tracked 6DOF hand targets enabled; native action-target state is preserved.");
    return true;
}

void Apply(std::uintptr_t player, const CameraPose& base, const CameraPose& trackedCenter,
           Quat referenceOrientation, std::uint32_t recenterAck, const Vec3* cameraHeadTracking,
           std::uint64_t stereoPair, const Vec3* bodyEyes) {
    if (!installed)
        return;
    if (!CurrentPlayer(player) || !ValidatePose(base) || !ValidatePose(trackedCenter)) {
        Suspend();
        ++rejected;
        return;
    }
    if (owner != player || lastRecenter != recenterAck) {
        Suspend();
        haveCachedFrame = false;
        owner = player;
        lastRecenter = recenterAck;
    }
    publishedPlayer = player;
    Hands::TrackingFrame frame;
    if (!Sample(frame)) {
        Suspend();
        return;
    }
    const DWORD now = GetTickCount();
    if (stereoPair) {
        if (!havePairFrame || handsPair != stereoPair || pairHost != cachedHost) {
            pairFrame = frame;
            handsPair = stereoPair;
            pairHost = cachedHost;
            havePairFrame = true;
        } else {
            // A compositor poll between eyes must not move the glove in only
            // one eye. Still honor an explicit tracking loss immediately and
            // never make a frozen sample younger than its original sensor tick.
            for (unsigned side = 0; side < 2; ++side)
                if (!Hands::Fresh(frame.hands[side].pose, now))
                    pairFrame.hands[side].pose.orientationValid = false;
        }
        frame = pairFrame;
    } else
        havePairFrame = false;
    // The head sample must be the one used by the frozen stereo camera pair.
    const Vec3 head = cameraHeadTracking && Finite(*cameraHeadTracking)
                          ? *cameraHeadTracking
                          : Vec3{frame.head.position[0], frame.head.position[1], frame.head.position[2]};
    VisualTargets nextVisual;
    nextVisual.tick = now;
    nextVisual.player = player;
    nextVisual.stereoPair = stereoPair;
    nextVisual.trackingBase = base.basis;
    nextVisual.recenter = recenterAck;
    if (!NormalizeQuaternion(referenceOrientation, nextVisual.trackingReference)) {
        Suspend();
        return;
    }
    if (bodyEyes && Finite(*bodyEyes)) {
        nextVisual.bodyEyes = *bodyEyes;
        nextVisual.bodyEyesValid = true;
    }
    for (int side = 0; side < 2; ++side) {
        const auto& pose = frame.hands[side].pose;
        const bool valid = Hands::Fresh(pose, now);
        fresh[side] = valid;
        if (!valid)
            continue;
        CameraPose target;
        if (!NativeHandsMath::ControllerTarget(
                base, trackedCenter.position, referenceOrientation, pose.rotation,
                {pose.position[0], pose.position[1], pose.position[2]}, head, side, settings.unitsPerMetre,
                settings.maximumReachMetres, target)) {
            ++rejected;
            continue;
        }
        nextVisual.pose[side] = target;
        nextVisual.active[side] = true;
        nextVisual.sampleTick[side] = pose.tick;
        nextVisual.grip[side] = frame.hands[side].grip;
        nextVisual.trigger[side] = frame.hands[side].trigger;
    }
    AcquireSRWLockExclusive(&visualLock);
    visualTargets = nextVisual;
    visualInput = frame;
    ReleaseSRWLockExclusive(&visualLock);
}
void Suspend(bool preserveGrip) {
    if (!preserveGrip)
        NativeGrip::Suspend();
    AcquireSRWLockExclusive(&visualLock);
    for (int side = 0; side < 2; ++side)
        if (visualTargets.active[side])
            ++released;
    visualTargets = {};
    visualInput = {};
    ReleaseSRWLockExclusive(&visualLock);
    for (auto& active : fresh)
        active = false;
    if (!preserveGrip)
        owner = 0;
    publishedPlayer = 0;
    havePairFrame = false;
    handsPair = 0;
    pairHost = 0;
    pairFrame = {};
    // Animation rebuilds cumulative bones every update. Clearing the pending
    // sample relinquishes the rig without writing stale animation back.
    NativeRig::Suspend();
}
static bool CopyVisualTargets(VisualTargets& targets, Hands::TrackingFrame* source) {
    AcquireSRWLockShared(&visualLock);
    auto copy = visualTargets;
    if (source)
        *source = visualInput;
    ReleaseSRWLockShared(&visualLock);
    const DWORD now = GetTickCount();
    if (static_cast<LONG>(now - copy.tick) < 0 || now - copy.tick > 100)
        return false;
    for (unsigned side = 0; side < 2; ++side)
        if (static_cast<LONG>(now - copy.sampleTick[side]) < 0 || now - copy.sampleTick[side] > 100)
            copy.active[side] = false;
    if (!copy.active[0] && !copy.active[1])
        return false;
    targets = copy;
    return true;
}
bool GetVisualTargets(VisualTargets& targets) {
    return CopyVisualTargets(targets, nullptr);
}
bool GetVisualTargets(VisualTargets& targets, Hands::TrackingFrame& source) {
    return CopyVisualTargets(targets, &source);
}
bool ReadRightStick(float& horizontal) {
    horizontal = 0.f;
    // Manual body turning still has priority when visible tracked hands are
    // disabled. Sampling raw host input does not install or pose the rig.
    Hands::TrackingFrame frame;
    if (!Sample(frame))
        return false;
    const DWORD now = GetTickCount();
    if (!frame.hands[1].inputValid || static_cast<LONG>(now - frame.tick) < 0 || now - frame.tick > 100 ||
        !std::isfinite(frame.hands[1].stick[0]))
        return false;
    horizontal = frame.hands[1].stick[0];
    return true;
}
Stats Snapshot() {
    Stats result;
    result.installed = installed;
    result.connected = connected;
    result.hostAlive = hostAlive;
    result.player = publishedPlayer;
    result.released = released;
    result.rejected = rejected;
    const auto rig = NativeRig::Snapshot();
    NativeRig::VisualFrame actual;
    const bool active = NativeRig::VisualSnapshot(actual) && actual.player == result.player;
    VisualTargets visible;
    const bool visibleValid = GetVisualTargets(visible) && visible.player == result.player;
    for (int side = 0; side < 2; ++side) {
        result.fresh[side] = fresh[side] && visibleValid && visible.active[side];
        result.owned[side] = active && actual.arm[side].active;
        result.applied[side] = rig.applied[side];
    }
    return result;
}
} // namespace NativeHands
