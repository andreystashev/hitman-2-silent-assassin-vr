#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "h2_skeleton_reader.hpp"
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "native_rig.hpp"
#include "h2_view_policy.hpp"
#include "native_rig_math.hpp"
#include "native_hands.hpp"
#include "game/interaction/native_inventory.hpp"
#include "native_body.hpp"
#include "h2_hand_layout.hpp"
#include "game/interaction/native_grip.hpp"
#include "h2_animation_state.hpp"
#include "game/interaction/h2_trigger_finger.hpp"
#include "game/interaction/h2_weapon_grip_fingers.hpp"
#include "game/interaction/native_weapon.hpp"
#include "game/interaction/native_weapon_scale.hpp"
#include "game/interaction/h2_weapon_scale_policy.hpp"
#include "game/interaction/h2_melee_grip_fingers.hpp"
#include "h2_native_aim_pose.hpp"
#include "h2_first_person_shoulders.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "shared/h2_stereo_frame_clock.hpp"
#include "native_camera.hpp"
#include "game/interaction/native_melee.hpp"
#include "game/interaction/native_world_items.hpp"
#include "game/vr_bridge.hpp"
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>

static_assert(sizeof(void*) == 4, "H2 native rig requires x86");
namespace {
bool (*alignBodyGrip)(std::uintptr_t, unsigned, std::uint64_t, NativeCameraMath::CameraPose&) = nullptr;
using namespace NativeCameraMath;
using NativeRigMath::Bone;
constexpr std::uintptr_t kD3DFinishRva = 0x1E9C0, kGLFinishRva = 0x1CBF0;
using FinishBones = void(__thiscall*)(void*, Bone*, std::uint32_t, void*);
FinishBones originalFinish = nullptr;
std::uintptr_t image = 0, renderer = 0;
std::atomic<bool> installed{false};
std::atomic<std::uint64_t> calls{0}, playerCalls{0}, applied[2]{}, rejected{0}, clamped[2]{};
std::atomic<std::uint64_t> reloadAnimationPasses{0}, meleeAnimationPasses{0}, chamberAnimationPasses[2]{};
std::atomic<std::uint64_t> fingerFrames[2]{};
std::atomic<std::uint64_t> gripFingerFrames{0}, reloadWeaponFrames[2]{};
bool shoulderShimVerified = false;
bool npcHistoryVerified = false;
std::atomic<std::uint64_t> firstPersonShoulderFixes{0}, firstPersonShoulderRejected{0};
std::atomic<float> targetError[2]{};
std::atomic<std::uintptr_t> lastPlayer{0}, lastBones{0};
SRWLOCK visualLock = SRWLOCK_INIT;
NativeRig::VisualFrame visual;
thread_local H2MeleeGripFingers::Cache meleeFingerGrip[2];
thread_local H2WeaponGripFingers::Cache stockGunGrasp[2];
struct PairedRigPose {
    std::uint64_t pass = 0, tracking = 0;
    std::uintptr_t player = 0, modifier = 0, bones = 0, primitive = 0;
    unsigned count = 0;
    std::array<Bone, NativeRigMath::MaximumBones> pose;
};
thread_local PairedRigPose pairedRig;
// The renderer's animation cache stores 48 bytes of pose and 36 bytes of
// transition history per bone, in two adjacent arrays.
constexpr auto npcBytesPerBone = sizeof(Bone) + 36;
struct NpcPose {
    std::uint64_t pair = 0;
    std::uintptr_t actor = 0, modifier = 0, base = 0, cache = 0;
    const Bone* buffer = nullptr;
    std::uint32_t primitive = 0;
    unsigned count = 0;
    std::array<unsigned char, NativeRigMath::MaximumBones * npcBytesPerBone> state;
};
constexpr unsigned npcPoseSlots = 64;
thread_local std::unique_ptr<NpcPose[]> npcPoses;
template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T n = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof value, &n) &&
           n == sizeof value;
}
bool Matching(std::uintptr_t at, const unsigned char* signature, std::size_t n) {
    unsigned char bytes[32]{};
    SIZE_T got = 0;
    return n <= sizeof bytes &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), bytes, n, &got) && got == n &&
           !std::memcmp(bytes, signature, n);
}
bool Writable(std::uintptr_t at, std::size_t bytes) {
    MEMORY_BASIC_INFORMATION p{};
    if (!at || at + bytes < at || !VirtualQuery(reinterpret_cast<void*>(at), &p, sizeof p) ||
        p.State != MEM_COMMIT || (p.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    const auto mode = p.Protect & 0xFF;
    return (mode == PAGE_READWRITE || mode == PAGE_WRITECOPY || mode == PAGE_EXECUTE_READWRITE ||
            mode == PAGE_EXECUTE_WRITECOPY) &&
           at + bytes <= reinterpret_cast<std::uintptr_t>(p.BaseAddress) + p.RegionSize;
}
std::uintptr_t NpcCacheEntry(std::uintptr_t base, const Bone* bones) {
    std::uintptr_t system = 0, scene = 0, manager = 0, owner = 0, buffer = 0;
    std::uint16_t handle = 0;
    if (!Read(image + H2ExeProfile::Rva(0x2a8c64), system) || !system || !Read(system + 0x170c, scene) ||
        !scene || !Read(scene + 0xb1, manager) || !manager || !Read(base + 0x5a, handle) || !handle)
        return 0;
    const auto cache = manager + 0x1ff8 + (handle & 0x7fffu) * 0x3c;
    return Read(cache, owner) && owner == base && Read(cache + 0x18, buffer) &&
                   buffer == reinterpret_cast<std::uintptr_t>(bones)
               ? cache
               : 0;
}
bool VerifyNpcHistory(std::uintptr_t module, H2RendererProfile::Build build, bool gl) {
    const auto local = H2RendererProfile::Rva(build, gl ? 0x19006u : 0x1ca46u);
    const auto advance = H2RendererProfile::Rva(build, gl ? 0x1dcfeu : 0x1faceu);
    const unsigned char split[] = {0x8b, 0x4b, 0x18, 0x8b, 0x5f, 0x09, 0x8b, 0x54, 0x24, 0x18,
                                   0x51, 0x8d, 0x1c, 0x5b, 0x55, 0xc1, 0xe3, 0x04, 0x03, 0xd9};
    const unsigned char strides[] = {0x83, 0xc0, 0x24, 0x50, 0x83, 0xc7, 0x30, 0x57};
    return local && advance && Matching(module + local - 0x41, split, sizeof split) &&
           Matching(module + advance + 18, strides, sizeof strides);
}
NpcPose* NpcPoseEntry(std::uint64_t pair, std::uintptr_t actor, std::uint32_t primitive, bool insert) {
    if (!npcPoses) {
        if (!insert)
            return nullptr;
        npcPoses.reset(new (std::nothrow) NpcPose[npcPoseSlots]);
        if (!npcPoses)
            return nullptr;
    }
    const auto start = ((actor >> 4) ^ (actor >> 12) ^ primitive) % npcPoseSlots;
    for (unsigned offset = 0; offset < npcPoseSlots; ++offset) {
        auto& entry = npcPoses[(start + offset) % npcPoseSlots];
        if (entry.pair != pair)
            return insert ? &entry : nullptr;
        if (entry.actor == actor && entry.primitive == primitive)
            return &entry;
    }
    return nullptr;
}
void SynchronizeNpcPose(std::uintptr_t actor, std::uintptr_t modifier, Bone* bones, std::uint32_t primitive) {
    const auto pass = H2StereoFrameClock::current;
    if (!npcHistoryVerified || !pass.pair || !actor || actor == NativeCamera::GameplayPlayer() || !bones ||
        !primitive)
        return;
    const auto address = reinterpret_cast<std::uintptr_t>(bones);
    if (pass.eye == H2StereoFrameClock::Eye::Right) {
        const auto* entry = NpcPoseEntry(pass.pair, actor, primitive, false);
        if (!entry || entry->modifier != modifier || entry->buffer != bones)
            return;
        std::uintptr_t base = 0, owned = 0;
        unsigned count = 0;
        const auto bytes = entry->count * npcBytesPerBone;
        if (Read(actor + 8, base) && base == entry->base && Read(actor + 0x6c, owned) && owned == modifier &&
            Read(modifier + 9, count) && count == entry->count &&
            NpcCacheEntry(base, bones) == entry->cache && Writable(address, bytes))
            std::memcpy(reinterpret_cast<void*>(address), entry->state.data(), bytes);
        return;
    }
    std::uintptr_t owned = 0, base = 0, system = 0, render = 0, resources = 0;
    unsigned count = 0, modifierCount = 0;
    if (!Read(actor + 0x6c, owned) || owned != modifier || !NativeWorldItems::IsNpc(actor) ||
        !Read(actor + 8, base) || !base || !Read(image + H2ExeProfile::Rva(0x2a8c64), system) ||
        !Read(system + 0x18a0, render) || !Read(render + 0x20, resources) || !resources ||
        !Read(resources + primitive + 0x84, count) || count < 2 || count > NativeRigMath::MaximumBones ||
        !Read(modifier + 9, modifierCount) || modifierCount != count ||
        !Writable(address, count * npcBytesPerBone))
        return;
    const auto cache = NpcCacheEntry(base, bones);
    if (!cache)
        return;
    auto* entry = NpcPoseEntry(pass.pair, actor, primitive, true);
    if (!entry)
        return;
    // The stock evaluator blends from its previous output even at the same
    // tick. Keep the first eye's pose for drawing and its transition history
    // for the next game update.
    if (entry->pair != pass.pair || entry->modifier != modifier || entry->buffer != bones ||
        entry->cache != cache) {
        entry->pair = pass.pair;
        entry->actor = actor;
        entry->modifier = modifier;
        entry->base = base;
        entry->cache = cache;
        entry->buffer = bones;
        entry->primitive = primitive;
        entry->count = count;
        std::memcpy(entry->state.data(), reinterpret_cast<const void*>(address), count * npcBytesPerBone);
    }
}
bool VerifyShoulderShim(std::uintptr_t finish) {
    const unsigned char lookup[] = {0x0f, 0xb6, 0x48, 0x0e, 0x0f, 0xb6, 0x40, 0x12};
    const unsigned char first[] = {0xd9, 0x01, 0x8d, 0x44, 0x10, 0x2c, 0xd8, 0x05};
    const unsigned char second[] = {0xd9, 0x19, 0xd9, 0x00, 0xd8, 0x05};
    const unsigned char tail[] = {0xd9, 0x18, 0x5e, 0xc2, 0x0c, 0};
    std::uintptr_t a = 0, b = 0;
    float amount = 0;
    return Matching(finish + 0x88, lookup, sizeof lookup) && Matching(finish + 0xa4, first, sizeof first) &&
           Matching(finish + 0xb0, second, sizeof second) && Matching(finish + 0xba, tail, sizeof tail) &&
           Read(finish + 0xac, a) && Read(finish + 0xb6, b) && a == b && Read(a, amount) && amount == 10.f;
}
bool ShoulderIdentity(std::uintptr_t modifier, Bone* bones, std::uint32_t primitive, std::uintptr_t player,
                      H2FirstPersonShoulders::Identity& output) {
    if (!shoulderShimVerified || !VRBridge::Ready() || NativeCamera::InputContext() != VRIPC::kInputGame)
        return false;
    const auto frame = NativeCamera::CurrentFrame();
    std::uintptr_t vt = 0, owned = 0, controller = 0, operation = 0, animated = 0;
    unsigned mode = 0;
    unsigned char action = 1;
    if (!frame.cameraApplied || NativeCamera::Snapshot().player != player || !Read(player, vt) ||
        vt != image + H2ExeProfile::Rva(0x258b60) || !Read(player + 0x6c, owned) || owned != modifier ||
        !Read(player + 0x11f0, mode) || mode != 1 || !Read(player + 0x11e0, action) || action ||
        !Read(player + 0x1f5, controller) || (controller && (!Read(controller, operation) || operation)))
        return false;
    H2AnimationState::Ownership ownership;
    if (H2AnimationState::Capture(
            image, player, [](auto at, auto& v) { return Read(at, v); }, ownership) ||
        H2AnimationState::CaptureMeleeTail(
            image, player, [](auto at, auto& v) { return Read(at, v); }, ownership))
        return false;
    NativeHands::VisualTargets tracked;
    if (!NativeHands::GetVisualTargets(tracked) || tracked.player != player ||
        tracked.stereoPair != frame.pair || (!tracked.active[0] && !tracked.active[1]))
        return false;
    H2Skeleton::Metadata m;
    H2AimPoseChannels::Mask body{};
    if (!H2Skeleton::Load(image, player, H2Skeleton::ProcessReader{}, m) ||
        m.primitive - m.resources != primitive || !H2AimPoseChannels::BodyMask(m, body) ||
        !H2Skeleton::Animated(
            image, m, [](auto at, auto& v) { return Read(at, v); }, animated) ||
        animated != reinterpret_cast<std::uintptr_t>(bones) || !Writable(animated, m.count * sizeof(Bone)))
        return false;
    H2FirstPersonShoulders::Identity next;
    auto& key = next.key;
    key.player = player;
    key.modifier = modifier;
    key.bones = animated;
    key.base = m.base;
    key.resources = m.resources;
    key.primitive = m.primitive;
    key.definitions = m.definitions;
    key.lookup = m.lookup;
    key.count = m.count;
    if (!Read(player + 0x5c, key.source))
        return false;
    H2HandLayout::Hand hand[2];
    for (unsigned side = 0; side < 2; ++side)
        if (!H2HandLayout::ReadHand(
                image, player, side, [](auto at, auto& v) { return Read(at, v); }, hand[side]))
            return false;
    key.itemRef = hand[1].active ? hand[1].reference : 0;
    key.otherItemRef = hand[0].active ? hand[0].reference : 0;
    key.recenter = static_cast<std::uint32_t>(VRBridge::RecenterAck());
    next.pair = frame.pair;
    next.tick = GetTickCount();
    next.clavicle[0] = m.Find("LEFT_CLAVICLE");
    next.clavicle[1] = m.Find("RIGHT_CLAVICLE");
    unsigned char left = 0xff, right = 0xff;
    if (!Read(m.lookup + 0x0e, left) || !Read(m.lookup + 0x12, right) || left != next.clavicle[0] ||
        right != next.clavicle[1])
        return false;
    output = next;
    return true;
}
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
void Solve(std::uintptr_t modifier, Bone* bones, std::uint32_t primitive, std::uintptr_t player) {
    unsigned vt = 0, mode = 0;
    unsigned char action = 0;
    std::uintptr_t ownedModifier = 0;
    if (!Read(player, vt) || vt != image + H2ExeProfile::Rva(0x258B60) || !Read(player + 0x11F0, mode) ||
        mode != 1 || !Read(player + 0x11E0, action) || !Read(player + 0x6C, ownedModifier) ||
        ownedModifier != modifier)
        return;
    ++playerCalls;
    const auto address = reinterpret_cast<std::uintptr_t>(bones);
    lastPlayer = player;
    lastBones = address;
    const H2Skeleton::ProcessReader read;
    H2AnimationState::Ownership ownership;
    if (!H2AnimationState::Capture(image, player, read, ownership))
        H2AnimationState::CaptureMeleeTail(image, player, read, ownership);
    const bool reload =
        ownership.hands == 3 && (ownership.dualReload || ownership.kind == 0xC || ownership.kind == 0xD);
    unsigned independent = 0;
    if (reload && !ownership.dualReload) {
        H2HandLayout::Hand left, right;
        if (H2HandLayout::ReadHand(image, player, 0, read, left) &&
            H2HandLayout::ReadHand(image, player, 1, read, right)) {
            if (H2AnimationState::IndependentLeftReload(ownership, left.active, left.reference, right.active,
                                                        right.reference,
                                                        NativeGrip::IsFirearmOwned(player, 0)))
                independent = 1u;
            else if (H2AnimationState::IndependentRightReload(ownership, left.active, left.reference,
                                                              right.active, right.reference,
                                                              NativeGrip::IsFirearmOwned(player, 1)))
                independent = 2u;
        }
    }
    // A verified one-hand reload may set the general action flag. Its other
    // firearm still needs a current solved wrist; unrelated actions stay native.
    if (action && !independent && !H2ViewPolicy::StaleLocomotionAction(image, player, read))
        return;
    if (ownership.hands == 3 && !reload) {
        NativeRig::Suspend();
        ++meleeAnimationPasses;
        return;
    }
    if (reload) {
        NativeRig::Suspend();
        ++reloadAnimationPasses;
        if (ownership.dualReload) {
            ++reloadWeaponFrames[0];
            ++reloadWeaponFrames[1];
        } else
            ++reloadWeaponFrames[ownership.kind == 0xC ? 0 : 1];
        if (ownership.dualReload ||
            (!independent &&
             H2AnimationState::NativeScopedReload(ownership, NativeGrip::IsScopedFirearmOwned(player, 1))))
            return;
    }
    if (!reload)
        for (unsigned side = 0; side < 2; ++side)
            if (ownership.hands & (1u << side))
                ++chamberAnimationPasses[side];
    NativeHands::VisualTargets tracked;
    if (!NativeHands::GetVisualTargets(tracked) || tracked.player != player)
        return;
    H2Skeleton::Metadata metadata;
    CameraPose root;
    if (!H2Skeleton::Load(image, player, read, metadata) ||
        metadata.primitive - metadata.resources != primitive || !NativeBody::WorldRoot(player, read, root) ||
        !Writable(address, metadata.count * sizeof(Bone))) {
        ++rejected;
        return;
    }
    const auto stereoPass = H2StereoFrameClock::current;
    const auto size = metadata.count * sizeof(Bone);
    const bool trackedPose = stereoPass.pair && tracked.stereoPair && !ownership.hands;
    // The native evaluator can blend a different pose on the second draw.
    // Use the completed rig for this same update, including its wrist and
    // finger bases, before the renderer mounts and skins the held item.
    if (trackedPose && stereoPass.eye == H2StereoFrameClock::Eye::Right &&
        pairedRig.pass == stereoPass.pair && pairedRig.tracking == tracked.stereoPair &&
        pairedRig.player == player && pairedRig.modifier == modifier && pairedRig.bones == address &&
        pairedRig.primitive == metadata.primitive && pairedRig.count == metadata.count) {
        std::memcpy(bones, pairedRig.pose.data(), size);
        return;
    }
    std::array<Bone, NativeRigMath::MaximumBones> work{}, next{};
    std::array<std::uint32_t, NativeRigMath::MaximumBones> parents{};
    SIZE_T bytes = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), work.data(), size,
                           &bytes) ||
        bytes != size) {
        ++rejected;
        return;
    }
    H2NativeAimPose::ObserveBody(player, metadata, work.data(), root);
    for (unsigned i = 0; i < metadata.count; ++i)
        parents[i] = metadata.definition[i].parent;
    if (reload && !independent) {
        const unsigned side = ownership.kind == 0xD ? 1u : 0u;
        H2HandLayout::Hand hand[2];
        const bool handsValid = H2HandLayout::ReadHand(image, player, 0, read, hand[0]) &&
                                H2HandLayout::ReadHand(image, player, 1, read, hand[1]);
        // A second distinct item needs the game's original dual-weapon clip.
        if (!handsValid ||
            !H2AnimationState::SingleReloadItem(side, hand[0].active, hand[0].reference, hand[1].active,
                                                hand[1].reference) ||
            !tracked.active[side] || !NativeGrip::IsFirearmOwned(player, side))
            return;
        const H2AnimationState::Arm arms[2] = {
            {metadata.Find("LEFT_UPPER_ARM"), metadata.Find("LEFT_FOREARM"), metadata.Find("LEFT_HAND")},
            {metadata.Find("RIGHT_UPPER_ARM"), metadata.Find("RIGHT_FOREARM"), metadata.Find("RIGHT_HAND")}};
        const auto target = NativeRigMath::ToModel(root, tracked.pose[side]);
        if (!H2AnimationState::SolveReload(work.data(), parents.data(), metadata.count, arms, side, target,
                                           next.data()))
            return;
        H2AnimationState::Ownership verified;
        if (!H2AnimationState::Capture(image, player, read, verified) || verified.kind != ownership.kind ||
            verified.hands != 3 || verified.dualReload != ownership.dualReload)
            return;
        // The helper commits only after both arms solve. Keep the weapon's
        // physical wrist and the game's support-hand animation as one pose.
        for (unsigned i = 0; i < metadata.count; ++i)
            if (NativeRigMath::Descendant(i, arms[0].upper, parents.data()) ||
                NativeRigMath::Descendant(i, arms[1].upper, parents.data()))
                std::memcpy(reinterpret_cast<Bone*>(address) + i, next.data() + i, sizeof(Bone));
        return;
    }
    if (independent)
        ownership.hands = independent; // the other firearm remains controller-tracked.
    const bool chamber = ownership.kind == 0xE || ownership.kind == 0xF;
    const bool previewFirearm[] = {NativeInventory::HoldingFirearm(0), NativeInventory::HoldingFirearm(1)};
    const bool customWeaponGeometry = H2WeaponScalePolicy::CustomAdjustments;
    CameraPose supportSocket;
    bool heldSupport = false;
    unsigned primary = 1;
    if ((!ownership.hands || chamber) && !previewFirearm[0] && !previewFirearm[1]) {
        NativeGrip::Constrain(player, root, metadata, work.data(), tracked);
        heldSupport = NativeGrip::SupportSocket(player, supportSocket, &primary);
    }
    NativeRig::VisualFrame frame;
    frame.tick = tracked.tick;
    frame.player = player;
    frame.bones = address;
    frame.stereoPair = tracked.stereoPair;
    const float units = NativeGrip::UnitsPerMetre();
    bool rightAuthoredGrip = false;
    if (!customWeaponGeometry && !(ownership.hands & 2u) && NativeGrip::IsFirearmOwned(player, 1)) {
        const unsigned group = NativeGrip::IsPistolOwned(player, 1) ? 0u : 1u;
        rightAuthoredGrip =
            H2WeaponGripFingers::Observe(stockGunGrasp[group], player, work.data(), metadata, units);
    }
    Vec3 standingLeft{}, standingRight{};
    const auto leftEye = metadata.Find("LEFT_EYE"), rightEye = metadata.Find("RIGHT_EYE");
    const bool restAnchor =
        tracked.bodyEyesValid && !ownership.hands && leftEye < metadata.count && rightEye < metadata.count &&
        Read(metadata.standing + leftEye * sizeof(Bone) + offsetof(Bone, position), standingLeft) &&
        Read(metadata.standing + rightEye * sizeof(Bone) + offsetof(Bone, position), standingRight) &&
        Finite(standingLeft) && Finite(standingRight);
    // The running brake moves the eyes through the entire torso in model Z.
    // Match all three components of the same eye sample used by both wrists.
    const Vec3 stance =
        restAnchor ? Subtract(NativeRigMath::Inverse(root.basis, Subtract(tracked.bodyEyes, root.position)),
                              Scale(Add(standingLeft, standingRight), .5f))
                   : Vec3{};
    bool weaponSolved = false;
    unsigned solvedWeaponWrist = metadata.count;
    for (unsigned pass = 0; pass < 2; ++pass) {
        const unsigned side = heldSupport ? (pass ? 1 - primary : primary) : pass;
        const bool supporting = heldSupport && side != primary;
        if (tracked.active[side] && (!(ownership.hands & (1u << side)) ||
                                     H2AnimationState::TrackChamberWrist(
                                         ownership, side, NativeGrip::IsFirearmOwned(player, side)))) {
            if (supporting && !weaponSolved)
                continue;
            const auto upper = metadata.Find(side ? "RIGHT_UPPER_ARM" : "LEFT_UPPER_ARM");
            const auto lower = metadata.Find(side ? "RIGHT_FOREARM" : "LEFT_FOREARM");
            const auto wrist = metadata.Find(side ? "RIGHT_HAND" : "LEFT_HAND");
            const auto clavicle = metadata.Find(side ? "RIGHT_CLAVICLE" : "LEFT_CLAVICLE");
            Bone rest[3];
            const bool restValid = restAnchor && upper < metadata.count && lower < metadata.count &&
                                   wrist < metadata.count &&
                                   Read(metadata.standing + upper * sizeof(Bone), rest[0]) &&
                                   Read(metadata.standing + lower * sizeof(Bone), rest[1]) &&
                                   Read(metadata.standing + wrist * sizeof(Bone), rest[2]) &&
                                   ValidatePose({rest[0].basis, rest[0].position}, .05f) &&
                                   NativeRigMath::ValidStance(stance, units);
            Bone restShoulder;
            const bool hasClavicle = restValid && clavicle < upper && parents[upper] == clavicle &&
                                     Read(metadata.standing + clavicle * sizeof(Bone), restShoulder) &&
                                     ValidatePose({restShoulder.basis, restShoulder.position}, .05f);
            NativeRigMath::Result result;
            auto wristTarget = tracked.pose[side];
            const bool bodyGrip =
                alignBodyGrip && alignBodyGrip(player, side, tracked.stereoPair, wristTarget);
            const bool magazine = NativeWeapon::HoldingSpareMagazine(player, side);
            const bool guided =
                bodyGrip || NativeWeapon::SeatedMagazineWrist(player, side, wristTarget) || magazine;
            if (!guided && !ownership.hands && !previewFirearm[0] && !previewFirearm[1] && !heldSupport &&
                upper < metadata.count && NativeCamera::InputContext() == VRIPC::kInputGame) {
                const auto shoulderLocal = restValid ? Add(rest[0].position, stance) : work[upper].position;
                const auto shoulder = Add(root.position, NativeRigMath::Transform(root.basis, shoulderLocal));
                NativeMelee::ConstrainWrist(player, side, shoulder, wristTarget);
            }
            auto target = NativeRigMath::ToModel(root, wristTarget);
            if (supporting) {
                // Build the supporting target from the actual completed weapon
                // wrist in model space. Independent world float rounding/clamps
                // must not separate it from the rendered weapon attachment.
                const CameraPose weapon{work[solvedWeaponWrist].basis, work[solvedWeaponWrist].position};
                target = NativeRigMath::ToWorld(weapon, {supportSocket.basis, supportSocket.position});
            }
            const Vec3 pole{side ? -.75f : .75f, -.7f, .45f};
            const auto wristCorrection = Subtract(wristTarget.position, tracked.pose[side].position);
            const bool constrained = Dot(wristCorrection, wristCorrection) > .0001f * units * units;
            const float minimumReach =
                (guided || heldSupport || ownership.hands) ? 0.f : (constrained ? .04f : .125f) * units;
            const bool stable = restValid && NativeRigMath::SolveRestArm(
                                                 work.data(), parents.data(), metadata.count, upper, lower,
                                                 wrist, rest, stance, units, target, pole, next.data(),
                                                 result, hasClavicle ? &restShoulder : nullptr, minimumReach);
            if (!stable && !NativeRigMath::SolveArm(work.data(), parents.data(), metadata.count, upper, lower,
                                                    wrist, target, pole, next.data(), result, minimumReach)) {
                ++rejected;
                continue;
            }
            H2HandLayout::Hand hand;
            const bool handKnown = H2HandLayout::ReadHand(image, player, side, read, hand);
            const bool firearm =
                handKnown && hand.active &&
                (NativeGrip::IsFirearmOwned(player, side) || NativeGrip::IsPistolOwned(player, side));
            const bool preview = handKnown && previewFirearm[side];
            bool fitted = false;
            if (customWeaponGeometry && !(ownership.hands & (1u << side)) && (preview || firearm) &&
                !supporting) {
                H2FirearmGrip::Model model;
                float scale = 1.f;
                const bool known =
                    preview ? NativeInventory::HeldGrip(side, model, scale)
                            : NativeWeaponScale::HeldGrip(player, side, hand.reference, units, model, scale);
                fitted = known && H2WeaponGripFingers::ApplyFirearm(model, scale, next.data(), metadata,
                                                                    units, side, tracked.trigger[side]);
                if (fitted || H2WeaponGripFingers::ApplyDirections(H2WeaponGripFingers::Fallback, next.data(),
                                                                   metadata, units, side))
                    ++gripFingerFrames;
            }
            if (!customWeaponGeometry && (firearm || preview) && !(ownership.hands & (1u << side)) &&
                !supporting) {
                const unsigned group = NativeGrip::IsPistolOwned(player, side) ? 0u : 1u;
                // A VR-equipped weapon can still be using the game's open idle pose.
                if ((side == 0 || !rightAuthoredGrip) &&
                    H2WeaponGripFingers::ApplySide(stockGunGrasp[group], player, next.data(), metadata, units,
                                                   side))
                    ++gripFingerFrames;
                if (tracked.trigger[side] > .08f &&
                    H2TriggerFinger::Apply(next.data(), metadata, side, tracked.trigger[side], units))
                    ++fingerFrames[side];
            }
            const bool melee = handKnown && hand.active && !preview && NativeGrip::IsMeleeOwned(player, side);
            if (H2MeleeGripFingers::Apply(meleeFingerGrip[side], player, melee ? hand.reference : 0, side,
                                          melee, (ownership.hands & (1u << side)) != 0, work.data(),
                                          next.data(), metadata, NativeGrip::UnitsPerMetre()))
                ++gripFingerFrames;
            if (supporting) {
                if (H2WeaponGripFingers::ApplyFreeHand(next.data(), metadata, units, side, .76f, .55f))
                    ++gripFingerFrames;
            } else if (handKnown && !hand.active && !preview && !heldSupport &&
                       !(ownership.hands & (1u << side))) {
                const bool magazine = NativeWeapon::HoldingSpareMagazine(player, side);
                if (H2WeaponGripFingers::ApplyFreeHand(next.data(), metadata, units, side,
                                                       magazine ? .72f : tracked.grip[side],
                                                       magazine ? .45f : tracked.trigger[side]))
                    ++gripFingerFrames;
            }
            if (customWeaponGeometry && tracked.trigger[side] > 0 && (firearm || preview) &&
                (fitted || H2TriggerFinger::Apply(next.data(), metadata, side, tracked.trigger[side], units)))
                ++fingerFrames[side];
            const auto armRoot = stable && hasClavicle ? clavicle : upper;
            for (unsigned i = armRoot; i < metadata.count; ++i)
                if (NativeRigMath::Descendant(i, armRoot, parents.data()))
                    std::memcpy(reinterpret_cast<Bone*>(address) + i, next.data() + i, sizeof(Bone));
            work = next;
            if (heldSupport && side == primary) {
                weaponSolved = true;
                solvedWeaponWrist = wrist;
            }
            auto& arm = frame.arm[side];
            arm.active = true;
            arm.shoulder = Add(root.position, NativeRigMath::Transform(root.basis, result.joints.shoulder));
            arm.elbow = Add(root.position, NativeRigMath::Transform(root.basis, result.joints.elbow));
            arm.wrist = NativeRigMath::ToWorld(root, work[wrist]);
            arm.holding = handKnown && hand.active;
            H2WeaponGripFingers::Chains chains;
            if (handKnown && H2WeaponGripFingers::Find(metadata, side, chains)) {
                arm.fingersValid = true;
                for (unsigned finger = 0; finger < 5; ++finger)
                    for (unsigned joint = 0; joint < 3; ++joint) {
                        auto& pose = arm.fingers[finger][joint];
                        pose = NativeRigMath::ToWorld(root, work[chains.index[finger][joint]]);
                        arm.fingersValid = arm.fingersValid && ValidatePose(pose, .05f);
                    }
            }
            targetError[side] =
                NativeArmMath::Length(Subtract(arm.wrist.position, tracked.pose[side].position));
            if (result.clamped)
                ++clamped[side];
            ++applied[side];
        }
    }
    if (trackedPose && stereoPass.eye == H2StereoFrameClock::Eye::Left &&
        (frame.arm[0].active || frame.arm[1].active)) {
        pairedRig.pass = stereoPass.pair;
        pairedRig.tracking = tracked.stereoPair;
        pairedRig.player = player;
        pairedRig.modifier = modifier;
        pairedRig.bones = address;
        pairedRig.primitive = metadata.primitive;
        pairedRig.count = metadata.count;
        std::memcpy(pairedRig.pose.data(), work.data(), size);
    }
    AcquireSRWLockExclusive(&visualLock);
    visual = frame;
    ReleaseSRWLockExclusive(&visualLock);
}
void __fastcall FinishHook(void* modifier, void*, Bone* bones, std::uint32_t primitive, void* owner) {
    FloatingState incoming;
    incoming.SaveAndClear();
    const auto mod = reinterpret_cast<std::uintptr_t>(modifier),
               player = reinterpret_cast<std::uintptr_t>(owner);
    H2FirstPersonShoulders::Identity before;
    H2FirstPersonShoulders::Lease lease;
    const bool candidate = ShoulderIdentity(mod, bones, primitive, player, before) &&
                           H2FirstPersonShoulders::Capture(before, bones, lease);
    incoming.Restore();
    originalFinish(modifier, bones, primitive, owner);
    FloatingState nativeResult;
    nativeResult.SaveAndClear();
    if (candidate) {
        H2FirstPersonShoulders::Identity after;
        if (ShoulderIdentity(mod, bones, primitive, player, after) &&
            H2FirstPersonShoulders::Restore(lease, after, true, bones))
            ++firstPersonShoulderFixes;
        else
            ++firstPersonShoulderRejected;
    }
    ++calls;
    Solve(mod, bones, primitive, player);
    SynchronizeNpcPose(player, mod, bones, primitive);
    nativeResult.Restore();
}
} // namespace
namespace NativeRig {
void SetBodyGripAlignment(bool (*callback)(std::uintptr_t, unsigned, std::uint64_t,
                                           NativeCameraMath::CameraPose&)) {
    alignBodyGrip = callback;
}
bool Install(bool enabled, Log log, bool openGlReplay) {
    if (installed)
        return true;
    if (!enabled)
        return false;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    renderer = reinterpret_cast<std::uintptr_t>(
        GetModuleHandleW(openGlReplay ? L"RenderOpenGL.dll" : L"RenderD3D.dll"));
    const auto build = H2RendererProfile::Identify(reinterpret_cast<HMODULE>(renderer));
    const auto finish = H2RendererProfile::Rva(build, openGlReplay ? kGLFinishRva : kD3DFinishRva);
    const auto callerRva = H2RendererProfile::Rva(build, openGlReplay ? 0x19241u : 0x1CC81u);
    const unsigned char signature[] = {0x56, 0xE8, 0x5A, 0xF1, 0xFF, 0xFF, 0x84, 0xC0,
                                       0x75, 0x1C, 0x8B, 0x89, 0x64, 0x02, 0,    0};
    const unsigned char d3dCaller[] = {0x8B, 0xCB, 0xE8, 0x38, 0x1D, 0, 0, 0x8B, 0x56, 0x54};
    const unsigned char glCaller[] = {0x8B, 0xCB, 0xE8, 0xA8, 0x39, 0, 0, 0x8B, 0x56, 0x54};
    if (!renderer || !finish || !callerRva || !Matching(renderer + finish, signature, sizeof signature) ||
        !Matching(renderer + callerRva, openGlReplay ? glCaller : d3dCaller, sizeof d3dCaller)) {
        if (log)
            log("H2 renderer cumulative-bone signatures differ; native rig refused.");
        return false;
    }
    shoulderShimVerified = VerifyShoulderShim(renderer + finish);
    npcHistoryVerified = VerifyNpcHistory(renderer, build, openGlReplay);
    void* target = reinterpret_cast<void*>(renderer + finish);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&FinishHook),
                      reinterpret_cast<void**>(&originalFinish)) != MH_OK)
        return false;
    // OpenGL backend verification includes the untouched cumulative-bone
    // signature. Install body correction before enabling our rig detour.
    H2NativeAimPose::Install(openGlReplay, log);
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        return false;
    }
    installed = true;
    if (log)
        log(shoulderShimVerified
                ? "H2 verified first-person cumulative shoulder offset removed for tracked ordinary gameplay."
                : "H2 first-person shoulder offset signature differs; native shoulder output retained.");
    if (log)
        log("H2 native rig: verified renderer cumulative bones after native constraints, before skin/shadow "
            "construction.");
    return true;
}
void Suspend() {
    AcquireSRWLockExclusive(&visualLock);
    visual = {};
    ReleaseSRWLockExclusive(&visualLock);
}
bool VisualSnapshot(VisualFrame& out) {
    AcquireSRWLockShared(&visualLock);
    const auto copy = visual;
    ReleaseSRWLockShared(&visualLock);
    if (GetTickCount() - copy.tick > 100 || (!copy.arm[0].active && !copy.arm[1].active))
        return false;
    out = copy;
    return true;
}
Stats Snapshot() {
    Stats s;
    s.installed = installed;
    s.calls = calls;
    s.playerCalls = playerCalls;
    s.rejected = rejected;
    s.player = lastPlayer;
    s.bones = lastBones;
    s.firstPersonShoulderVerified = shoulderShimVerified;
    s.firstPersonShoulderFixes = firstPersonShoulderFixes;
    s.firstPersonShoulderRejected = firstPersonShoulderRejected;
    s.reloadAnimationPasses = reloadAnimationPasses;
    s.gripFingerFrames = gripFingerFrames;
    s.meleeAnimationPasses = meleeAnimationPasses;
    for (unsigned i = 0; i < 2; ++i) {
        s.chamberAnimationPasses[i] = chamberAnimationPasses[i];
        s.fingerFrames[i] = fingerFrames[i];
        s.reloadWeaponFrames[i] = reloadWeaponFrames[i];
    }
    for (unsigned i = 0; i < 2; ++i) {
        s.applied[i] = applied[i];
        s.clamped[i] = clamped[i];
        s.targetError[i] = targetError[i];
    }
    return s;
}
} // namespace NativeRig
