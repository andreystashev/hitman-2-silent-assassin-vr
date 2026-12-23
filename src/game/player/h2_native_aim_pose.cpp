#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "h2_native_aim_pose.hpp"
#include "h2_aim_pose_channels.hpp"
#include "h2_local_body_pose.hpp"
#include "h2_hand_layout.hpp"
#include "render/h2_renderer_backend.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "native_camera.hpp"
#include "game/interaction/native_grip.hpp"
#include "native_hands.hpp"
#include "game/vr_bridge.hpp"
#include <array>
#include <atomic>
#include <cstring>

static_assert(sizeof(void*) == 4, "H2 native AIM hook requires x86");
extern "C" {
void* H2AimPreTrampoline = nullptr;
void* H2AimPostTrampoline = nullptr;
void __cdecl H2AimBefore(const std::uint32_t* saved);
void __cdecl H2AimAfter(const std::uint32_t* saved);
}
namespace {
using namespace H2AimPoseChannels;
std::uintptr_t image = 0, renderer = 0;
std::atomic<bool> installed{false};
std::atomic<std::uint64_t> observed{0}, restored{0}, rejected{0}, probed{0};
std::atomic<std::uint64_t> clavicleRestored[2]{};
std::atomic<unsigned> lastReason{0};
thread_local std::array<Lease, 4> leases;
thread_local H2LocalBodyPose::Ticket localTicket;
using LocalRecord = H2LocalBodyPose::Record;
struct AnimationHistory {
    NativeCameraMath::Quat rotation;
    NativeCameraMath::Vec3 position;
    std::uint32_t clip = 0, tick = 0;
};
static_assert(sizeof(AnimationHistory) == 36, "H2 native per-bone evaluation history stride");
using EvaluateLocal = void(__stdcall*)(LocalRecord*, AnimationHistory*, void*, const Descriptor*);
using QuaternionBasis = void(__fastcall*)(NativeCameraMath::Basis*, const NativeCameraMath::Quat*);
EvaluateLocal evaluateLocal = nullptr;
QuaternionBasis quaternionBasis = nullptr;
struct EvaluationLayout {
    std::uintptr_t evaluate, caller, finish, quaternion, quaternionFinish, system, tickSeconds;
};
constexpr EvaluationLayout d3dEvaluation{0x1f8f0, 0x1face, 0x1faa4, 0x2ecd0, 0x2edc6, 0x42168, 0x42690};
constexpr EvaluationLayout glEvaluation{0x1db20, 0x1dcfe, 0x1dcd4, 0x2c310, 0x2c406, 0x3f288, 0x3f7d0};
EvaluationLayout EvaluationFor(H2RendererProfile::Build build, bool gl) {
    auto result = gl ? glEvaluation : d3dEvaluation;
    for (auto* rva : {&result.evaluate, &result.caller, &result.finish, &result.quaternion,
                      &result.quaternionFinish, &result.system, &result.tickSeconds})
        *rva = H2RendererProfile::Rva(build, *rva);
    return result;
}
EvaluationLayout evaluation = d3dEvaluation;
struct NativeClavicles {
    bool valid = false, completed = false;
    Key key{};
    std::uint32_t tick = 0;
    std::uint64_t pair = 0;
    NativeCameraMath::CameraPose local[2]{};
};
thread_local NativeClavicles nativeClavicles;
struct NativeHistory {
    bool valid = false;
    Key key{};
    std::uint32_t tick = 0;
    AnimationHistory bone[2]{};
};
thread_local NativeHistory nativeHistory;
using LocalConstraints = void(__thiscall*)(void*, LocalRecord*, std::uint32_t, void*);
LocalConstraints originalLocal = nullptr;
std::uintptr_t localReturn = 0;
std::atomic<std::uint64_t> localCalls{0}, localRestored{0}, localRejected{0}, localClavicleChanged[2]{};
SRWLOCK postureLock = SRWLOCK_INIT;
H2NativeAimPose::BodyPosture posture;
H2NativeAimPose::LocalWitness localWitness;
bool ReadBytes(std::uintptr_t at, void* out, std::size_t size) {
    SIZE_T got = 0;
    return at && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), out, size, &got) &&
           got == size;
}
template <class T> bool Read(std::uintptr_t at, T& out) {
    return ReadBytes(at, &out, sizeof out);
}
struct Reader {
    template <class T> bool operator()(std::uintptr_t at, T& out) const { return Read(at, out); }
    bool ReadDefinitions(std::uintptr_t at, H2Skeleton::Definition* out, unsigned count) const {
        return ReadBytes(at, out, std::size_t(count) * sizeof(*out));
    }
};
bool Match(std::uintptr_t at, const unsigned char* bytes, std::size_t n) {
    unsigned char found[32]{};
    return n <= sizeof found && ReadBytes(at, found, n) &&
           H2ExeProfile::MatchesAt(image, at, found, bytes, n);
}
bool VerifiedEvaluationAbi(std::uintptr_t module, bool gl = false) {
    const auto layout = EvaluationFor(H2RendererProfile::Identify(reinterpret_cast<HMODULE>(module)), gl);
    if (!layout.evaluate || !layout.caller || !layout.finish || !layout.quaternion ||
        !layout.quaternionFinish)
        return false;
    const unsigned char evaluator[] = {0x83, 0xec, 0x1c, 0x57, 0x8b, 0x7c, 0x24,
                                       0x30, 0x8b, 0x07, 0x85, 0xc0, 0x75, 0x37};
    const unsigned char caller[] = {0x55, 0x8b, 0x6c, 0x24, 0x20, 0x8b, 0x44, 0x24, 0x1c, 0x8b,
                                    0x4c, 0x24, 0x14, 0x83, 0xc5, 0x1d, 0x55, 0x51, 0x83, 0xc0,
                                    0x24, 0x50, 0x83, 0xc7, 0x30, 0x57, 0x8b, 0xce};
    const unsigned char finish[] = {0x83, 0xc4, 0x1c, 0xc2, 0x10, 0};
    const unsigned char quaternion[] = {0x83, 0xec, 0x18, 0xd9, 0x42, 0x0c, 0xd9,
                                        0x42, 0x08, 0xd9, 0x42, 0x04, 0xd9, 0x02};
    const unsigned char quatFinish[] = {0x83, 0xc4, 0x18, 0xc3};
    std::int32_t displacement = 0;
    return Match(module + layout.evaluate, evaluator, sizeof evaluator) &&
           Match(module + layout.caller, caller, sizeof caller) &&
           Read(module + layout.caller + 33, displacement) &&
           module + layout.caller + 37 + displacement == module + layout.evaluate &&
           Match(module + layout.finish, finish, sizeof finish) &&
           Match(module + layout.quaternion, quaternion, sizeof quaternion) &&
           Match(module + layout.quaternionFinish, quatFinish, sizeof quatFinish);
}
bool VerifiedAnimationSource(std::uintptr_t source) {
    // 47C6B0 creates exactly 5C93E0 / 65F640 for actor+5C. Its sample
    // method only reads compressed clip streams and writes caller outputs;
    // it does not allocate, advance animation, or mutate source/cache data.
    const unsigned char sample[] = {0xd9, 0x44, 0x24, 0x14, 0x83, 0xec, 0x14, 0xd8, 0x1d};
    const unsigned char finish[] = {0x5f, 0x5e, 0x5d, 0x5b, 0x83, 0xc4, 0x14, 0xc2, 0x14, 0};
    std::uintptr_t table = 0, method = 0;
    return Read(source, table) && table == image + H2ExeProfile::Rva(0x25f640) && Read(table + 12, method) &&
           method == image + H2ExeProfile::Rva(0x1c94e0) && Match(method, sample, sizeof sample) &&
           Match(image + H2ExeProfile::Rva(0x1c9b5b), finish, sizeof finish);
}
bool EvaluateCopiedLocal(const AnimationHistory& liveHistory, void* source, const Descriptor& descriptor,
                         NativeCameraMath::CameraPose& output, AnimationHistory* advanced = nullptr) {
    if (!evaluateLocal || !quaternionBasis || !source)
        return false;
    auto history = liveHistory;
    LocalRecord record;
    evaluateLocal(&record, &history, source, &descriptor);
    NativeCameraMath::Quat normalized;
    if (!NativeCameraMath::NormalizeQuaternion(record.rotation, normalized) ||
        !NativeCameraMath::Finite(record.position))
        return false;
    NativeCameraMath::CameraPose next;
    quaternionBasis(&next.basis, &record.rotation);
    next.position = record.position;
    if (!NativeCameraMath::ValidatePose(next))
        return false;
    if (advanced)
        *advanced = history;
    output = next;
    return true;
}
bool SameHistoryOwner(Key a, Key b) {
    // Stack storage is transient between renderer passes. Everything owning
    // animation, weapon, model and recenter remains part of continuity.
    a.stack = b.stack = 0;
    a.descriptors = b.descriptors = 0;
    return Same(a, b);
}
bool HistorySettled(const AnimationHistory& history, const Descriptor& descriptor, std::uint32_t tick,
                    float tickSeconds) {
    std::uint32_t clip = 0;
    float transition = 0;
    std::memcpy(&clip, descriptor.bytes, sizeof clip);
    std::memcpy(&transition, descriptor.bytes + 8, sizeof transition);
    if (!clip)
        return true;
    return std::isfinite(transition) && transition >= 0 && history.clip == clip &&
           static_cast<std::int32_t>(tick - history.tick) * tickSeconds >= transition;
}
bool CaptureNativeClavicles(const Key& key, const H2Skeleton::Metadata& metadata, NativeClavicles& output) {
    if (!evaluateLocal || !quaternionBasis || !VerifiedAnimationSource(key.source)) {
        nativeHistory.valid = false;
        return false;
    }
    NativeClavicles next;
    next.key = key;
    next.tick = GetTickCount();
    next.pair = NativeCamera::CurrentFrame().pair;
    NativeHistory advanced;
    advanced.key = key;
    advanced.tick = next.tick;
    const bool continuous = nativeHistory.valid && next.tick - nativeHistory.tick <= 250 &&
                            SameHistoryOwner(nativeHistory.key, key);
    std::uintptr_t system = 0, engine = 0;
    std::uint32_t engineTick = 0;
    float tickSeconds = 0;
    if (!Read(renderer + evaluation.system, system) || !Read(system, engine) ||
        !Read(engine + 0x38, engineTick) || !Read(renderer + evaluation.tickSeconds, tickSeconds) ||
        !std::isfinite(tickSeconds) || tickSeconds <= 0) {
        nativeHistory.valid = false;
        return false;
    }
    bool settled = true;
    for (unsigned side = 0; side < 2; ++side) {
        const auto index = metadata.Find(side ? "RIGHT_CLAVICLE" : "LEFT_CLAVICLE");
        Descriptor descriptor;
        AnimationHistory history;
        // Native 1FAB0 advances the two arrays by 48 and 36 bytes. The
        // history array directly follows count evaluated local records.
        if (index >= key.count || !Read(key.descriptors + index * Stride, descriptor)) {
            nativeHistory.valid = false;
            return false;
        }
        if (continuous)
            history = nativeHistory.bone[side];
        else if (!Read(key.bones + std::size_t(key.count) * 48 + std::size_t(index) * 36, history)) {
            nativeHistory.valid = false;
            return false;
        }
        if (!EvaluateCopiedLocal(history, reinterpret_cast<void*>(key.source), descriptor, next.local[side],
                                 &advanced.bone[side])) {
            nativeHistory.valid = false;
            return false;
        }
        settled = settled && HistorySettled(advanced.bone[side], descriptor, engineTick, tickSeconds);
    }
    advanced.valid = true;
    nativeHistory = advanced;
    // Do not permanently latch an equip-transition pose as the authored grip.
    // Advance private native history each frame, publish once it has settled.
    next.valid = settled;
    output = next;
    return true;
}
bool Writable(std::uintptr_t at, std::size_t bytes) {
    MEMORY_BASIC_INFORMATION p{};
    if (!at || at + bytes < at || !VirtualQuery(reinterpret_cast<void*>(at), &p, sizeof p) ||
        p.State != MEM_COMMIT || (p.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    const auto access = p.Protect & 0xff;
    return (access == PAGE_READWRITE || access == PAGE_WRITECOPY || access == PAGE_EXECUTE_READWRITE ||
            access == PAGE_EXECUTE_WRITECOPY) &&
           at + bytes <= reinterpret_cast<std::uintptr_t>(p.BaseAddress) + p.RegionSize;
}
bool VerifiedLocalAbi(std::uintptr_t module, bool gl, std::uintptr_t& returnAddress) {
    const auto build = H2RendererProfile::Identify(reinterpret_cast<HMODULE>(module));
    const auto local = H2RendererProfile::Rva(build, gl ? 0x1c230u : 0x1e000u),
               caller = H2RendererProfile::Rva(build, gl ? 0x19006u : 0x1ca46u);
    if (!local || !caller)
        return false;
    const unsigned char prefix[] = {0xb8, 0xd4, 0x12, 0, 0};
    const unsigned char call[] = {0x8b, 0x4e, 0x40, 0x8b, 0x53, 0x18, 0x55, 0x51, 0x52, 0x8b, 0xcf, 0xe8};
    const unsigned char ret[] = {0x81, 0xc4, 0xd4, 0x12, 0, 0, 0xc2, 0x0c, 0};
    std::int32_t displacement = 0;
    if (!Match(module + local, prefix, sizeof prefix) || !Match(module + caller, call, sizeof call) ||
        !Read(module + caller + 12, displacement) || module + caller + 16 + displacement != module + local ||
        !Match(module + local + 0x98f, ret, sizeof ret))
        return false;
    returnAddress = module + caller + 16;
    return true;
}
std::uintptr_t NativeStack(const std::uint32_t* saved) {
    return saved ? static_cast<std::uintptr_t>(saved[3]) + 4 : 0;
}
bool Capture(std::uintptr_t stack, Key& key, H2Skeleton::Metadata& metadata, unsigned* reason = nullptr) {
    auto fail = [&](unsigned why) {
        if (reason)
            *reason = why;
        return false;
    };
    if (!installed || !stack || !VRBridge::Ready() || NativeCamera::InputContext() != VRIPC::kInputGame ||
        !NativeCamera::CurrentFrame().cameraApplied)
        return fail(1);
    Key next;
    next.stack = stack;
    std::uintptr_t table = 0, owned = 0, expectedSource = 0, animated = 0;
    unsigned count = 0, mode = 0;
    unsigned char action = 1;
    if (!Read(stack + 0xe4, next.player) || !next.player || !Read(next.player, table) ||
        table != image + H2ExeProfile::Rva(0x258b60) || next.player != NativeCamera::Snapshot().player ||
        !Read(stack + 0x1c, next.modifier) || !next.modifier || !Read(next.player + 0x6c, owned) ||
        owned != next.modifier || !Read(next.modifier + 9, count) || !Read(stack + 0xe0, next.descriptors) ||
        !next.descriptors || !Read(stack + 0xd4, next.source) || !Read(next.player + 0x5c, expectedSource) ||
        !expectedSource || next.source != expectedSource || !Read(stack + 0xd8, next.lookup) ||
        !Read(stack + 0xe8, next.bones) || !next.bones || !Read(next.player + 0x11f0, mode) || mode != 1 ||
        !Read(next.player + 0x11e0, action) || action)
        return fail(2);
    // Fail closed for any active native operation, including an unclassified
    // one: reload/melee and later gameplay actions own their animations.
    std::uintptr_t controller = 0, operation = 0;
    if (!Read(next.player + 0x1f5, controller) || (controller && (!Read(controller, operation) || operation)))
        return fail(3);
    NativeHands::VisualTargets tracked;
    const auto now = GetTickCount();
    if (!NativeHands::GetVisualTargets(tracked) || tracked.player != next.player || !tracked.active[0] ||
        !tracked.active[1] || !tracked.tick || static_cast<LONG>(now - tracked.tick) < 0 ||
        now - tracked.tick > 100 ||
        !(NativeGrip::IsLongGunOwned(next.player) || NativeGrip::IsPistolOwned(next.player, 1) ||
          NativeGrip::IsPistolOwned(next.player, 0)))
        return fail(4);
    H2HandLayout::Hand hand, other;
    if (!H2HandLayout::ReadHand(image, next.player, 1, Reader{}, hand) ||
        !H2HandLayout::ReadHand(image, next.player, 0, Reader{}, other))
        return fail(5);
    next.itemRef = hand.active ? hand.reference : 0;
    next.otherItemRef = other.active ? other.reference : 0;
    next.recenter = static_cast<std::uint32_t>(VRBridge::RecenterAck());
    H2Skeleton::Metadata m;
    if (!H2Skeleton::Load(image, next.player, Reader{}, m) || m.count != count || m.lookup != next.lookup ||
        !H2Skeleton::Animated(image, m, Reader{}, animated) || animated != next.bones ||
        !Writable(next.descriptors, std::size_t(count) * Stride))
        return fail(6);
    next.base = m.base;
    next.resources = m.resources;
    next.primitive = m.primitive;
    next.definitions = m.definitions;
    next.count = m.count;
    key = next;
    metadata = m;
    if (reason)
        *reason = 0;
    return true;
}
// The descriptor function's stack is already gone. Rebuild all persistent
// ownership fields without dereferencing its old stack or descriptor pointer.
bool CaptureLocal(const H2LocalBodyPose::Ticket& ticket, std::uintptr_t modifier, LocalRecord* bones,
                  std::uint32_t primitive, std::uintptr_t player, Key& key, H2Skeleton::Metadata& metadata) {
    if (!installed || !ticket.valid || player != ticket.key.player || modifier != ticket.key.modifier ||
        reinterpret_cast<std::uintptr_t>(bones) != ticket.key.bones || !VRBridge::Ready() ||
        NativeCamera::InputContext() != VRIPC::kInputGame)
        return false;
    const auto frame = NativeCamera::CurrentFrame();
    if (!frame.cameraApplied || frame.pair != ticket.pair || NativeCamera::Snapshot().player != player)
        return false;
    Key next = ticket.key;
    std::uintptr_t table = 0, owned = 0, controller = 0, operation = 0, animated = 0;
    unsigned mode = 0;
    unsigned char action = 1;
    if (!Read(player, table) || table != image + H2ExeProfile::Rva(0x258b60) || !Read(player + 0x6c, owned) ||
        owned != modifier || !Read(player + 0x11f0, mode) || mode != 1 || !Read(player + 0x11e0, action) ||
        action || !Read(player + 0x1f5, controller) ||
        (controller && (!Read(controller, operation) || operation)) || !Read(player + 0x5c, next.source) ||
        !next.source)
        return false;
    NativeHands::VisualTargets tracked;
    const auto now = GetTickCount();
    if (!NativeHands::GetVisualTargets(tracked) || tracked.player != player || !tracked.active[0] ||
        !tracked.active[1] || !tracked.tick || static_cast<LONG>(now - tracked.tick) < 0 ||
        now - tracked.tick > 100 || tracked.stereoPair != ticket.pair ||
        !(NativeGrip::IsLongGunOwned(player) || NativeGrip::IsPistolOwned(player, 0) ||
          NativeGrip::IsPistolOwned(player, 1)))
        return false;
    H2HandLayout::Hand hand, other;
    if (!H2HandLayout::ReadHand(image, player, 1, Reader{}, hand) ||
        !H2HandLayout::ReadHand(image, player, 0, Reader{}, other))
        return false;
    next.itemRef = hand.active ? hand.reference : 0;
    next.otherItemRef = other.active ? other.reference : 0;
    next.recenter = static_cast<std::uint32_t>(VRBridge::RecenterAck());
    H2Skeleton::Metadata m;
    Mask mask{};
    unsigned modifierCount = 0;
    if (!H2Skeleton::Load(image, player, Reader{}, m) || m.primitive - m.resources != primitive ||
        !Read(modifier + 9, modifierCount) || modifierCount != m.count || !BodyMask(m, mask) ||
        mask != ticket.body || !H2Skeleton::Animated(image, m, Reader{}, animated) ||
        animated != reinterpret_cast<std::uintptr_t>(bones) ||
        !Writable(animated, std::size_t(m.count) * sizeof(LocalRecord)))
        return false;
    next.base = m.base;
    next.resources = m.resources;
    next.primitive = m.primitive;
    next.definitions = m.definitions;
    next.lookup = m.lookup;
    next.count = m.count;
    next.bones = animated;
    if (!H2LocalBodyPose::Matches(ticket, next, now, frame.pair))
        return false;
    key = next;
    metadata = m;
    return true;
}
// Keep extra quaternion validation/diagnostic math out of the renderer's FPU
// state. In particular acosf need not preserve a caller's live x87 values.
// Separate calls also tell the compiler no SSE temporaries span FXRSTOR.
struct FloatingState {
    alignas(16) unsigned char bytes[512];
    __attribute__((noinline)) void SaveAndClear() {
        __asm__ __volatile__("fxsave (%0)\n\tfninit" ::"r"(bytes)
                             : "memory", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    }
    __attribute__((noinline)) void Restore() {
        __asm__ __volatile__("fxrstor (%0)" ::"r"(bytes)
                             : "memory", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)",
                               "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7");
    }
};
void CompleteLocal(const H2LocalBodyPose::Ticket& ticket, std::uintptr_t mod, LocalRecord* bones,
                   std::uint32_t primitive, std::uintptr_t player, const H2Skeleton::Metadata& metadata,
                   H2LocalBodyPose::Saved& saved) {
    Key afterKey;
    H2Skeleton::Metadata afterMetadata;
    if (!CaptureLocal(ticket, mod, bones, primitive, player, afterKey, afterMetadata)) {
        ++localRejected;
        return;
    }
    H2NativeAimPose::LocalWitness witness;
    witness.player = player;
    witness.tick = GetTickCount();
    bool moved[2]{};
    for (unsigned side = 0; side < 2; ++side) {
        const auto i = metadata.Find(side ? "RIGHT_CLAVICLE" : "LEFT_CLAVICLE");
        witness.clavicleBefore[side] = saved.records[i].position;
        witness.clavicleAfter[side] = bones[i].position;
        moved[side] =
            H2LocalBodyPose::Distance(witness.clavicleBefore[side], witness.clavicleAfter[side]) > 1e-4f;
    }
    const char* names[] = {"SPINE_1", "NECK", "HEAD"};
    for (unsigned n = 0; n < 3; ++n) {
        const auto i = metadata.Find(names[n]);
        NativeCameraMath::Quat a, b;
        if (i < metadata.count && NativeCameraMath::NormalizeQuaternion(saved.records[i].rotation, a) &&
            NativeCameraMath::NormalizeQuaternion(bones[i].rotation, b)) {
            const float dot = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
            witness.rotationChange[n] = 2.f * std::acos(std::clamp(dot, 0.f, 1.f));
        }
    }
    if (H2LocalBodyPose::Restore(saved, afterKey, true, bones, afterKey.count)) {
        if (Same(nativeClavicles.key, afterKey))
            nativeClavicles.completed = true;
        ++localRestored;
        for (unsigned side = 0; side < 2; ++side)
            if (moved[side])
                ++localClavicleChanged[side];
        AcquireSRWLockExclusive(&postureLock);
        localWitness = witness;
        ReleaseSRWLockExclusive(&postureLock);
    } else {
        nativeClavicles = {};
        ++localRejected;
    }
}
void RunLocal(void* modifier, LocalRecord* bones, std::uint32_t primitive, void* owner, bool correctCaller) {
    FloatingState incoming;
    incoming.SaveAndClear();
    ++localCalls;
    const auto ticket = localTicket;
    localTicket.valid = false; // every native pass consumes any pending ticket
    if (!ticket.valid || !correctCaller) {
        nativeClavicles = {};
        incoming.Restore();
        originalLocal(modifier, bones, primitive, owner);
        if (ticket.valid)
            ++localRejected;
        return;
    }
    const auto player = reinterpret_cast<std::uintptr_t>(owner),
               mod = reinterpret_cast<std::uintptr_t>(modifier);
    Key beforeKey;
    H2Skeleton::Metadata metadata;
    H2LocalBodyPose::Saved saved;
    const bool allowed =
        CaptureLocal(ticket, mod, bones, primitive, player, beforeKey, metadata) &&
        H2LocalBodyPose::Capture(ticket, beforeKey, GetTickCount(), ticket.pair, bones, saved);
    // The native call also clears modifier state. Never omit it or call twice.
    incoming.Restore();
    originalLocal(modifier, bones, primitive, owner);
    FloatingState nativeResult;
    nativeResult.SaveAndClear();
    if (allowed)
        CompleteLocal(ticket, mod, bones, primitive, player, metadata, saved);
    else {
        nativeClavicles = {};
        ++localRejected;
    }
    nativeResult.Restore();
}
void __fastcall LocalHook(void* modifier, void*, LocalRecord* bones, std::uint32_t primitive, void* owner) {
    RunLocal(modifier, bones, primitive, owner,
             reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) == localReturn);
}
__attribute__((naked)) void PreHook() {
    __asm__ __volatile__("pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"
                         "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tsubl $12,%esp\n\tpushl %eax\n\t"
                         "call _H2AimBefore\n\taddl $16,%esp\n\tfxrstor (%esp)\n\tmovl 512(%esp),%esp\n\t"
                         "popal\n\tpopfl\n\tjmp *_H2AimPreTrampoline\n\t");
}
__attribute__((naked)) void PostHook() {
    __asm__ __volatile__("pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"
                         "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tsubl $12,%esp\n\tpushl %eax\n\t"
                         "call _H2AimAfter\n\taddl $16,%esp\n\tfxrstor (%esp)\n\tmovl 512(%esp),%esp\n\t"
                         "popal\n\tpopfl\n\tjmp *_H2AimPostTrampoline\n\t");
}
} // namespace
extern "C" void __cdecl H2AimBefore(const std::uint32_t* saved) {
    nativeClavicles = {};
    localTicket.valid = false;
    const auto stack = NativeStack(saved);
    for (auto& lease : leases)
        if (lease.valid && lease.key.stack == stack)
            lease.valid = false;
    ++probed;
    unsigned reason = 0;
    Key key;
    H2Skeleton::Metadata metadata;
    if (!Capture(stack, key, metadata, &reason)) {
        lastReason = reason;
        return;
    }
    lastReason = 0;
    Lease* chosen = nullptr;
    for (auto& lease : leases)
        if (!lease.valid) {
            chosen = &lease;
            break;
        }
    if (!chosen || !BodyMask(metadata, chosen->body) ||
        !ReadBytes(key.descriptors, chosen->saved.data(), std::size_t(key.count) * Stride)) {
        ++rejected;
        return;
    }
    Key again;
    H2Skeleton::Metadata verify;
    if (!Capture(stack, again, verify) || !Same(key, again)) {
        ++rejected;
        return;
    }
    chosen->key = key;
    chosen->valid = true;
    ++observed;
}
extern "C" void __cdecl H2AimAfter(const std::uint32_t* saved) {
    const auto stack = NativeStack(saved);
    Lease* chosen = nullptr;
    for (auto& lease : leases)
        if (lease.valid && lease.key.stack == stack) {
            chosen = &lease;
            break;
        }
    if (!chosen)
        return;
    Key current;
    H2Skeleton::Metadata metadata;
    Mask body{};
    std::uintptr_t clip = 0, rifle = 0, two = 0, rifle1p = 0, gun = 0, gun1p = 0, guns1p = 0;
    const bool okay =
        Capture(stack, current, metadata) && Same(current, chosen->key) && BodyMask(metadata, body) &&
        body == chosen->body && Read(stack + 0x50, clip) && Read(current.player + 0x2fc, rifle) &&
        Read(current.player + 0x300, two) && Read(current.player + 0xda4, rifle1p) &&
        Read(current.player + 0x304, gun) && Read(current.player + 0xda8, gun1p) &&
        Read(current.player + 0xdac, guns1p) &&
        ((NativeGrip::IsLongGunOwned(current.player) && RifleClip(clip, rifle, two, rifle1p)) ||
         ((NativeGrip::IsPistolOwned(current.player, 1) || NativeGrip::IsPistolOwned(current.player, 0)) &&
          PistolClip(clip, gun, gun1p, guns1p)));
    bool moved[2]{};
    if (okay)
        for (unsigned side = 0; side < 2; ++side) {
            const auto index = metadata.Find(side ? "RIGHT_CLAVICLE" : "LEFT_CLAVICLE");
            Descriptor overlay;
            if (index < current.count && Read(current.descriptors + index * Stride, overlay))
                moved[side] = std::memcmp(&overlay, &chosen->saved[index], sizeof overlay) != 0;
        }
    NativeClavicles captured;
    const bool capturedNative = okay && NativeGrip::IsLongGunOwned(current.player) &&
                                CaptureNativeClavicles(current, metadata, captured);
    if (Commit(*chosen, current, okay, reinterpret_cast<Descriptor*>(current.descriptors), current.count)) {
        if (capturedNative)
            nativeClavicles = captured;
        else {
            nativeClavicles = {};
            nativeClavicles.key = current;
            nativeClavicles.tick = GetTickCount();
            nativeClavicles.pair = NativeCamera::CurrentFrame().pair;
        }
        ++restored;
        for (unsigned side = 0; side < 2; ++side)
            if (moved[side])
                ++clavicleRestored[side];
        localTicket = {true, current, body, GetTickCount(), NativeCamera::CurrentFrame().pair};
    } else
        ++rejected;
}
namespace H2NativeAimPose {
using namespace NativeCameraMath;
bool GetNativeClavicles(std::uintptr_t player, const H2Skeleton::Metadata& metadata, std::uint64_t pair,
                        CameraPose (&output)[2], bool* corrected) {
    if (corrected)
        *corrected = false;
    const auto& raw = nativeClavicles;
    const auto& key = raw.key;
    if (!installed || !raw.completed || !raw.tick || GetTickCount() - raw.tick > 50 || raw.pair != pair ||
        key.player != player || key.base != metadata.base || key.resources != metadata.resources ||
        key.primitive != metadata.primitive || key.definitions != metadata.definitions ||
        key.lookup != metadata.lookup || key.count != metadata.count ||
        key.recenter != static_cast<std::uint32_t>(VRBridge::RecenterAck()))
        return false;
    std::uintptr_t modifier = 0, source = 0, animated = 0;
    H2HandLayout::Hand hand, other;
    if (!Read(player + 0x6c, modifier) || modifier != key.modifier || !Read(player + 0x5c, source) ||
        source != key.source || !H2Skeleton::Animated(image, metadata, Reader{}, animated) ||
        animated != key.bones || !H2HandLayout::ReadHand(image, player, 1, Reader{}, hand) ||
        !H2HandLayout::ReadHand(image, player, 0, Reader{}, other) ||
        (hand.active ? hand.reference : 0) != key.itemRef ||
        (other.active ? other.reference : 0) != key.otherItemRef)
        return false;
    if (corrected)
        *corrected = true;
    if (!raw.valid)
        return false;
    output[0] = raw.local[0];
    output[1] = raw.local[1];
    return true;
}
void ObserveBody(std::uintptr_t player, const H2Skeleton::Metadata& metadata,
                 const NativeRigMath::Bone* bones, const CameraPose& root) {
    if (!player || !bones || metadata.count > H2Skeleton::MaximumBones)
        return;
    struct Reference {
        std::uintptr_t player = 0, primitive = 0, standing = 0;
        unsigned count = 0, index[9]{};
        bool valid = false;
        H2BodyPoseDiagnostics::Input input;
    };
    static thread_local Reference reference;
    if (!reference.valid || reference.player != player || reference.primitive != metadata.primitive ||
        reference.standing != metadata.standing || reference.count != metadata.count) {
        Reference next;
        next.player = player;
        next.primitive = metadata.primitive;
        next.standing = metadata.standing;
        next.count = metadata.count;
        const char* names[] = {"SPINE_1",         "NECK",           "HEAD",
                               "LEFT_CLAVICLE",   "RIGHT_CLAVICLE", "LEFT_UPPER_ARM",
                               "RIGHT_UPPER_ARM", "LEFT_EYE",       "RIGHT_EYE"};
        for (unsigned i = 0; i < 9; ++i) {
            next.index[i] = metadata.Find(names[i]);
            if (next.index[i] >= metadata.count)
                return;
        }
        for (unsigned i = 0; i < 3; ++i)
            if (!Read(metadata.standing + next.index[i] * 48, next.input.standing[i]))
                return;
        Vec3 left, right;
        if (!Read(metadata.standing + next.index[7] * 48 + 36, left) ||
            !Read(metadata.standing + next.index[8] * 48 + 36, right))
            return;
        next.input.standingEyes = Scale(Add(left, right), .5f);
        next.input.standingHead = next.input.standing[2].position;
        next.valid = true;
        reference = next;
    }
    auto input = reference.input;
    input.root = root;
    for (unsigned i = 0; i < 3; ++i)
        input.posed[i] = bones[reference.index[i]];
    for (unsigned side = 0; side < 2; ++side) {
        input.clavicle[side] = bones[reference.index[3 + side]].position;
        input.shoulder[side] = bones[reference.index[5 + side]].position;
    }
    input.eyes = Scale(Add(bones[reference.index[7]].position, bones[reference.index[8]].position), .5f);
    H2BodyPoseDiagnostics::Measurement measured;
    if (!H2BodyPoseDiagnostics::Calculate(input, measured))
        return;
    AcquireSRWLockExclusive(&postureLock);
    if (posture.player != player)
        posture = {};
    posture.player = player;
    posture.tick = GetTickCount();
    posture.measured = measured;
    posture.maximumSpineGap =
        std::max(posture.maximumSpineGap,
                 std::fabs(std::remainder(measured.spineYaw - measured.rootYaw, 6.28318530718f)));
    posture.maximumNeckGap =
        std::max(posture.maximumNeckGap,
                 std::fabs(std::remainder(measured.neckYaw - measured.rootYaw, 6.28318530718f)));
    ReleaseSRWLockExclusive(&postureLock);
}
bool Install(bool openGlReplay, Log log) {
    if (installed)
        return true;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto module = GetModuleHandleW(openGlReplay ? L"RenderOpenGL.dll" : L"RenderD3D.dll");
    renderer = reinterpret_cast<std::uintptr_t>(module);
    if (!renderer || (openGlReplay && !H2RendererBackend::VerifyOpenGL(module)))
        return false;
    const auto build = H2RendererProfile::Identify(module);
    const auto pre = H2RendererProfile::Rva(build, openGlReplay ? 0x1d202u : 0x1efd2u),
               post = H2RendererProfile::Rva(build, openGlReplay ? 0x1d911u : 0x1f6e1u);
    const auto caller = H2RendererProfile::Rva(build, openGlReplay ? 0x18fddu : 0x1ca1du);
    if (!pre || !post || !caller)
        return false;
    const unsigned char before[] = {0x8b, 0x55, 0,    0x8b, 0xcd, 0xff, 0x92, 0x70, 4, 0, 0, 0x85,
                                    0xc0, 0x89, 0x44, 0x24, 0x50, 0x0f, 0x84, 0xf8, 6, 0, 0};
    const unsigned char after[] = {0x8b, 0x44, 0x24, 0x38, 0x3b, 0x43, 0x5d, 0x0f, 0x84, 0xc8, 0, 0, 0};
    const unsigned char d3dCaller[] = {0x51, 0x53, 0x50, 0x52, 0x8b, 0xcf, 0xe8, 0xa8, 0x23, 0, 0};
    const unsigned char glCaller[] = {0x51, 0x53, 0x50, 0x52, 0x8b, 0xcf, 0xe8, 0x18, 0x40, 0, 0};
    const unsigned char getter[] = {0x8b, 0x41, 0x5c, 0xc3};
    const unsigned char aimGetter[] = {0x8a, 0x81, 0x5e, 0x12, 0, 0, 0x84, 0xc0};
    std::uintptr_t method = 0;
    if (!Match(renderer + pre, before, sizeof before) || !Match(renderer + post, after, sizeof after) ||
        !Match(renderer + caller, openGlReplay ? glCaller : d3dCaller, sizeof d3dCaller) ||
        !Match(image + H2ExeProfile::Rva(0x7c610), getter, sizeof getter) ||
        !Match(image + H2ExeProfile::Rva(0x11e670), aimGetter, sizeof aimGetter) ||
        !Read(image + H2ExeProfile::Rva(0x258b60) + 0x470, method) ||
        method != image + H2ExeProfile::Rva(0x11e670)) {
        if (log)
            log("H2 AIM body channels: unverified signatures, native pose retained.");
        return false;
    }
    const auto local = H2RendererProfile::Rva(build, openGlReplay ? 0x1c230u : 0x1e000u);
    if (!VerifiedLocalAbi(renderer, openGlReplay, localReturn)) {
        if (log)
            log("H2 evaluated local body constraints: unverified ABI, pose hooks refused.");
        return false;
    }
    // Both renderers evaluate the same authored descriptors. Recover their
    // original clavicles before body correction so foregrip contact survives.
    if (!VerifiedEvaluationAbi(renderer, openGlReplay)) {
        if (log)
            log("H2 original AIM clavicles: unverified evaluator ABI; pose hooks refused.");
        return false;
    }
    evaluation = EvaluationFor(build, openGlReplay);
    evaluateLocal = reinterpret_cast<EvaluateLocal>(renderer + evaluation.evaluate);
    quaternionBasis = reinterpret_cast<QuaternionBasis>(renderer + evaluation.quaternion);
    void* targets[] = {reinterpret_cast<void*>(renderer + pre), reinterpret_cast<void*>(renderer + post),
                       reinterpret_cast<void*>(renderer + local)};
    void* hooks[] = {reinterpret_cast<void*>(&PreHook), reinterpret_cast<void*>(&PostHook),
                     reinterpret_cast<void*>(&LocalHook)};
    void** original[] = {&H2AimPreTrampoline, &H2AimPostTrampoline, reinterpret_cast<void**>(&originalLocal)};
    unsigned created = 0;
    for (; created < 3; ++created)
        if (MH_CreateHook(targets[created], hooks[created], original[created]) != MH_OK)
            break;
    bool okay = created == 3;
    if (okay)
        for (unsigned i = 0; i < 3; ++i)
            if (MH_QueueEnableHook(targets[i]) != MH_OK) {
                okay = false;
                break;
            }
    if (okay)
        okay = MH_ApplyQueued() == MH_OK;
    if (!okay) {
        for (unsigned i = 0; i < created; ++i) {
            MH_DisableHook(targets[i]);
            MH_RemoveHook(targets[i]);
        }
        return false;
    }
    installed = true;
    if (log)
        log("H2 verified firearm AIM and evaluated local body channels enabled; native upper-arm animation "
            "and actions retained.");
    return true;
}
Stats Snapshot() {
    Stats out = {installed.load(), observed.load(), restored.load(),
                 rejected.load(),  probed.load(),   lastReason.load()};
    for (unsigned side = 0; side < 2; ++side)
        out.clavicleRestored[side] = clavicleRestored[side];
    out.localCalls = localCalls;
    out.localRestored = localRestored;
    out.localRejected = localRejected;
    for (unsigned side = 0; side < 2; ++side)
        out.localClavicleChanged[side] = localClavicleChanged[side];
    AcquireSRWLockShared(&postureLock);
    out.posture = posture;
    out.local = localWitness;
    ReleaseSRWLockShared(&postureLock);
    return out;
}
} // namespace H2NativeAimPose
