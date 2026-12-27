#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "native_weapon_scale.hpp"
#include "h2_weapon_scale_ownership.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "native_weapon.hpp"
#include "native_weapon_math.hpp"
#include "h2_weapon_scale_policy.hpp"
#include "h2_break_action.hpp"
#include "game/player/native_camera.hpp"
#include "native_inventory.hpp"
#include "native_world_items.hpp"
#include "h2_item_motion.hpp"
#include "game/player/native_body.hpp"
#include "game/player/native_hands.hpp"
#include <algorithm>
#include "game/player/native_rig_math.hpp"
#include "game/player/native_visibility.hpp"
#include "game/player/native_rig.hpp"
#include "native_grip.hpp"
#include "render/h2_renderer_backend.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "game/vr_bridge.hpp"
#include <array>
#include <atomic>
#include <cstring>

static_assert(sizeof(void*) == 4, "H2 weapon scale requires x86");
extern "C" {
void* H2WeaponScaleContinue = nullptr;
void* H2WeaponScaleRigidContinue = nullptr;
void __cdecl H2WeaponScalePre(const std::uint32_t*);
void __cdecl H2WeaponScalePreRigidD3D(const std::uint32_t*);
void __cdecl H2WeaponScalePreRigidGL(const std::uint32_t*);
void __cdecl H2WeaponScalePost();
}
namespace {
using namespace NativeCameraMath;
std::uintptr_t image = 0, renderer = 0;
bool glBackend = false;
std::atomic<bool> installed{false};
std::atomic<float> factor{1.f};
H2RendererProfile::Build rendererBuild = H2RendererProfile::Build::Unknown;
std::uintptr_t RenderAt(std::uintptr_t rva) {
    const auto mapped = H2RendererProfile::Rva(rendererBuild, rva);
    return mapped ? renderer + mapped : 0;
}
std::atomic<std::uint64_t> candidates{0}, applied{0}, rejected{0};
std::atomic<std::uint32_t> hookCalls{0}, rigidCalls{0}, skinnedCalls{0}, badArguments{0}, frameRefreshes{0},
    frameContextRejected{0}, frameSceneRejected{0};
std::atomic<std::uint32_t> activeHands{0}, markerRejected{0}, markerReason{0}, graphRejected{0},
    candidateBases{0}, indexedFrames{0}, cacheFrames{0}, matchedFrames{0};
std::atomic<std::uint32_t> setterCalls{0};
std::atomic<std::uint32_t> physicalCandidates{0}, physicalRejected{0}, physicalPlacement{0},
    physicalHidden{0}, physicalTravel{0};
std::atomic<std::uint32_t> sourceIndexedBases{0}, sourceCachedBases{0}, primitiveOnlyMatches{0};
SRWLOCK lock = SRWLOCK_INIT;
NativeWeaponScale::DrawWitness unmatched;
struct Lease {
    std::uintptr_t player = 0, item = 0, itemBase = 0, markerBase = 0;
    std::uint32_t handRef = 0, markerRef = 0, recenter = 0, tick = 0;
    float scale = 1.f;
    unsigned hand = 2;
    CameraPose mounted{};
    bool contacted = false, leftStock = false;
};
std::array<Lease, 2> leases{};
struct Pending {
    bool valid = false;
    Lease lease;
    CameraPose pose;
};
thread_local Pending pending;
using Setter = void(__thiscall*)(void*, const CameraPose*, const Vec3*, float, float);
using HeldRoot = void(__thiscall*)(void*, Basis*, Vec3*);
Setter originalSetter = nullptr;
HeldRoot nativeHeldRoot = nullptr;
template <class T> bool Read(std::uintptr_t address, T& result) {
    SIZE_T got = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), &result, sizeof result,
                             &got) &&
           got == sizeof result;
}
const auto reader = [](auto at, auto& result) { return Read(at, result); };
bool Match(std::uintptr_t address, const unsigned char* expected, std::size_t size) {
    unsigned char bytes[32]{};
    SIZE_T got = 0;
    return size <= sizeof bytes &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), bytes, size, &got) &&
           got == size && H2ExeProfile::MatchesAt(image, address, bytes, expected, size);
}
std::uintptr_t Resolve(std::uint32_t reference) {
    std::uintptr_t system = 0, db = 0, locator = 0;
    if (!reference || !Read(image + H2ExeProfile::Rva(0x2A8C64), system) || !system ||
        !Read(system + 0x98, db) || !db || !Read(db + 4, locator) || !locator)
        return 0;
    using Fn = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
    return reinterpret_cast<Fn>(image + H2ExeProfile::Rva(0x24330))(reinterpret_cast<void*>(db), reference);
}
bool TemplateName(std::uintptr_t item, std::array<char, 64>& name) {
    if (!NativeWeaponMath::WeaponClass(item, reader))
        return false;
    std::uint32_t ref = 0;
    std::uintptr_t type = 0, text = 0;
    return Read(item + 0x60, ref) && (type = Resolve(ref)) && Read(type + 4, text) && Read(text, name) &&
           std::memchr(name.data(), 0, name.size());
}
bool Weapon(std::uintptr_t item) {
    std::array<char, 64> name{};
    if (!TemplateName(item, name))
        return false;
    for (const char* prefix : {"Gun", "Smg", "Rifle", "Shotgun", "CloseCombat"}) {
        const auto size = std::strlen(prefix);
        if (!std::strncmp(name.data(), prefix, size) && name[size] >= 'A' && name[size] <= 'Z')
            return true;
    }
    return false;
}
float ItemFactor(std::uintptr_t item) {
    if (!H2WeaponScalePolicy::CustomAdjustments)
        return 1.f;
    std::array<char, 64> name{};
    if (!TemplateName(item, name))
        return 1.f;
    return H2WeaponScalePolicy::ModelFactor(name.data(), name.size(), factor.load());
}
bool MarkerInternal(std::uintptr_t item, Vec3& marker, std::uintptr_t& root, std::uintptr_t& markerBase,
                    std::uint32_t& markerRef, unsigned* reason = nullptr) {
    const auto fail = [&](unsigned value) {
        if (reason)
            *reason = value;
        return false;
    };
    std::uintptr_t table = 0, getter = 0, owner = 0, entity = 0, check = 0;
    std::uint32_t ref = 0, again = 0;
    CameraPose rawMarker;
    Vec3 nativeMarker;
    if (!Weapon(item))
        return fail(1);
    if (!Read(item, table) || !Read(table + 0x2B8, getter) || getter != image + H2ExeProfile::Rva(0x74350) ||
        !Read(item + 8, root) || !root || !Read(root + 0x54, owner) || owner != item ||
        !Read(item + 0x68, ref) || !ref)
        return fail(2);
    if (!(entity = Resolve(ref)) || !Read(entity + 8, markerBase) || !markerBase ||
        !Read(markerBase + 0x54, owner) || owner != entity)
        return fail(3);
    if (!Read(markerBase, rawMarker) || !H2WeaponScaleOwner::NativeMarker(rawMarker, nativeMarker))
        return fail(4);
    if (!Read(item + 0x68, again) || again != ref || !Read(item + 8, check) || check != root ||
        Resolve(ref) != entity)
        return fail(6);
    marker = nativeMarker;
    markerRef = ref;
    if (reason)
        *reason = 0;
    return true;
}
bool Chassis(std::uintptr_t entity) {
    std::uintptr_t name = 0;
    std::array<char, 24> text{};
    if (!Read(entity + 4, name) || !Read(name, text) || !text[0] || !std::memchr(text.data(), 0, text.size()))
        return false;
    for (const char* part :
         {"PosBox", "Slide", "Clip", "Magazine", "Trigger", "Hammer", "Flame", "Muzzle", "Bolt", "Shell"})
        if (!std::strncmp(text.data(), part, std::strlen(part)))
            return false;
    return true;
}
std::uintptr_t PartTransform(std::uintptr_t root, const std::uintptr_t* bases, unsigned count,
                             const char* standard, const char* alternate, CameraPose& position) {
    for (unsigned i = 1; i < count; ++i) {
        std::uintptr_t node = 0, name = 0;
        std::array<char, 24> text{};
        if (!Read(bases[i] + 0x54, node) || !Read(node + 4, name) || !Read(name, text) ||
            (std::strncmp(text.data(), standard, text.size()) &&
             std::strncmp(text.data(), alternate, text.size())))
            continue;
        if (!H2WeaponScaleOwner::Local(bases[i], root, reader, position))
            continue;
        return bases[i];
    }
    return 0;
}
bool PartPosition(std::uintptr_t root, const std::uintptr_t* bases, unsigned count, const char* standard,
                  const char* alternate, Vec3& position) {
    CameraPose pose;
    if (!PartTransform(root, bases, count, standard, alternate, pose))
        return false;
    position = pose.position;
    return true;
}
void FitFromMagazine(std::uintptr_t base, const CameraPose& clip, const Basis& gun, float units,
                     Vec3& contact, H2FirearmGrip::Fit& fit) {
    std::uintptr_t engine = 0, renderer = 0, resources = 0;
    std::uint32_t mesh = 0;
    Vec3 bounds[2]{};
    if (!Read(image + H2ExeProfile::Rva(0x2A8C64), engine) || !Read(engine + 0x18A0, renderer) ||
        !Read(renderer + 0x20, resources) || !Read(base + 0x68, mesh) ||
        !H2WeaponScaleOwner::MeshBounds(resources, mesh, reader, bounds))
        return;
    const auto span = Scale(Subtract(bounds[0], bounds[1]), 1.f / units);
    if (span.x <= 0 || span.y <= 0 || span.z <= 0)
        return;
    const auto projected = [&](Vec3 axis) {
        return std::abs(Dot(clip.basis.right, axis)) * span.x + std::abs(Dot(clip.basis.up, axis)) * span.y +
               std::abs(Dot(clip.basis.forward, axis)) * span.z;
    };
    const float width = projected(gun.right), height = projected(gun.up), length = projected(gun.forward);
    if (width < .005f || width > .05f || height < .035f || height > .23f || length < .016f || length > .11f)
        return;
    // The stock clip pivot is a mechanical seat above the palm on several
    // weapons. Use the body of the verified clip mesh to locate the handle,
    // leaving a thin margin for the outside grip panels.
    const auto center = Scale(Add(bounds[0], bounds[1]), .5f);
    const auto correction =
        Subtract(H2FirearmGrip::Transform(clip.basis, center), Scale(gun.up, .07f * height * units));
    if (Dot(correction, correction) > .065f * .065f * units * units)
        return;
    contact = Add(clip.position, correction);
    fit.halfWidth = std::clamp(width * .5f + .004f, .010f, .028f);
    fit.front = std::clamp(length * .5f + .003f, .017f, .037f);
}
bool GripGeometry(std::uintptr_t item, Vec3 marker, float units, std::uintptr_t root,
                  const std::uintptr_t* bases, unsigned count, H2FirearmGrip::Model& model,
                  bool fitStock = false) {
    std::uint32_t muzzleRef = 0;
    std::uintptr_t muzzleNode = 0, muzzleBase = 0, owner = 0;
    Vec3 muzzle;
    std::array<char, 64> name{};
    if (!TemplateName(item, name) || !NativeGrip::FirearmTemplateName(name.data(), name.size()) ||
        !Read(item + 0xab, muzzleRef) || !(muzzleNode = Resolve(muzzleRef)) ||
        !Read(muzzleNode + 8, muzzleBase) || !Read(muzzleBase + 0x54, owner) || owner != muzzleNode ||
        !Read(muzzleBase + 0x24, muzzle))
        return false;
    // Physical reload still needs the authored barrel axis in stock mode.
    if (!H2WeaponScalePolicy::CustomAdjustments && !fitStock)
        return H2FirearmGrip::ReadModel(marker, muzzle, units, nullptr, nullptr, model);
    Vec3 magazine, trigger;
    auto fit = H2FirearmGrip::ModelFit(name.data());
    const Vec3 *magazinePoint = nullptr, *triggerPoint = nullptr;
    const bool pistol =
        H2WeaponScalePolicy::Classify(name.data(), name.size()) == H2WeaponScalePolicy::Kind::Pistol;
    const bool uzi = !std::strcmp(name.data(), "SmgUzi");
    const bool gripMagazine = (pistol && std::strcmp(name.data(), "GunColtPython") &&
                               std::strcmp(name.data(), "GunSawnOffShotgun")) ||
                              uzi;
    CameraPose clip;
    if (PartPosition(root, bases, count, "Trigger", "TriggerGuard", trigger))
        triggerPoint = &trigger;
    if (!H2FirearmGrip::ReadModel(marker, muzzle, units, nullptr, triggerPoint, model, fit))
        return false;
    if (!gripMagazine)
        return true;
    if (const auto part = PartTransform(root, bases, count, "Clip", "Magazine", clip)) {
        magazine = clip.position;
        if (uzi)
            magazine.y += .062f * units; // the Uzi's axial magazine pivot is below the grip sleeve
        FitFromMagazine(part, clip, model.axes, units, magazine, fit);
        magazinePoint = &magazine;
    }
    return H2FirearmGrip::ReadModel(marker, muzzle, units, magazinePoint, triggerPoint, model, fit);
}
bool Context(std::uintptr_t& player) {
    if (!installed || !VRBridge::Ready())
        return false;
    const auto context = NativeCamera::InputContext();
    if (context != VRIPC::kInputGame && context != VRIPC::kInputOptic &&
        !(context == VRIPC::kInputInventory && NativeInventory::Active()))
        return false;
    player = NativeCamera::Snapshot().player;
    std::uintptr_t table = 0;
    unsigned mode = 0;
    return player && Read(player, table) && table == image + H2ExeProfile::Rva(0x258B60) &&
           Read(player + 0x11F0, mode) && (context == VRIPC::kInputOptic || mode == 1);
}
struct FrameItem {
    Lease lease;
    CameraPose nativeRoot{}, viewRoot{};
    std::uintptr_t viewCamera = 0;
    bool haveNativeRoot = false, haveViewRoot = false, attachmentReady = false, breakAction = false;
    std::array<std::uintptr_t, 65> bases{};
    std::array<std::uint32_t, 65> primitives{};
    unsigned count = 0;
};
bool PlacePhysicalPart(const FrameItem& frame, bool viewSpace, const NativeWeapon::PhysicalPart& part,
                       const CameraPose& child, CameraPose& pose, const CameraPose* drawRoot = nullptr) {
    using Mode = NativeWeapon::PhysicalPartMode;
    if (part.mode == Mode::Hidden) {
        pose.position = viewSpace ? Vec3{0, 0, -100000.f} : Add(pose.position, {0, -100000.f, 0});
        return true;
    }
    if (part.mode == Mode::LocalPlacement)
        return H2WeaponScaleMath::ReplaceChildPose(pose, child, part.placement, pose);
    if (part.mode == Mode::Placement) {
        auto placed = part.placement;
        if (part.wrist < 2) {
            NativeRig::VisualFrame rig;
            const auto current = NativeCamera::CurrentFrame();
            if (NativeRig::VisualSnapshot(rig) && rig.player == frame.lease.player &&
                rig.stereoPair == current.pair && GetTickCount() - rig.tick <= 100 &&
                rig.arm[part.wrist].active && !rig.arm[part.wrist].holding) {
                const auto& hand = rig.arm[part.wrist].wrist;
                if (ValidatePose(hand, .05f)) {
                    const auto transform = [&](Vec3 v) { return H2FirearmGrip::Transform(hand.basis, v); };
                    const auto& local = part.inHand;
                    placed = {{transform(local.basis.forward), transform(local.basis.up),
                               transform(local.basis.right)},
                              Add(hand.position, transform(local.position))};
                }
            }
        }
        const auto& target = drawRoot ? *drawRoot : frame.viewRoot;
        if (!H2WeaponScaleMath::ValidBasis(placed.basis) || !H2WeaponScaleMath::Bounded(placed.position) ||
            ((viewSpace || drawRoot) &&
             !H2WeaponScaleMath::RemountDraw(placed, frame.nativeRoot, target, 1.f, placed)))
            return false;
        const auto scale = frame.lease.scale;
        placed.basis = {Scale(placed.basis.forward, scale), Scale(placed.basis.up, scale),
                        Scale(placed.basis.right, scale)};
        pose = placed;
        return true;
    }
    Vec3 travel = part.offset;
    if (!Finite(travel))
        return false;
    if (viewSpace) {
        Vec3 native;
        if (!H2WeaponScaleMath::Inverse(frame.nativeRoot.basis, travel, native))
            return false;
        travel = H2WeaponScaleMath::Transform(frame.viewRoot.basis, native);
    }
    const auto next = Add(pose.position, travel);
    if (!Finite(next))
        return false;
    pose.position = next;
    return true;
}
struct FrameCache {
    bool initialized = false, usable = false, includesRight = false, indexObserved = false,
         cacheObserved = false, matchObserved = false;
    H2WeaponScaleOwner::FrameKey key;
    std::uintptr_t player = 0, manager = 0, table = 0;
    std::array<FrameItem, 2> items{};
    float requested = 1.f;
};
thread_local FrameCache frameCache;
// These blades use the wrist as their attachment marker. The grip centers
// below are in the rigid item root, after the stock mesh's local transform.
bool KnifeHandle(const char* name, Vec3& center) {
    if (!std::strcmp(name, "CloseCombatKitchenKnife"))
        center = {-.14f, .52f, -14.2f};
    else if (!std::strcmp(name, "CloseCombatKnifePentagon") || !std::strcmp(name, "CloseCombatPentagonKnife"))
        center = {.13f, .09f, -9.46f};
    else if (!std::strcmp(name, "CloseCombatScalpel"))
        center = {.31f, -.32f, .01f};
    else
        return false;
    return true;
}
void PrepareAttachment(FrameItem& candidate, const H2WeaponScaleOwner::FrameKey& key, Vec3 marker) {
    if (candidate.attachmentReady)
        return;
    auto& lease = candidate.lease;
    const unsigned side = lease.hand;
    const bool custom = H2WeaponScalePolicy::CustomAdjustments;
    const bool tracked =
        key.camera && (custom || !side) && NativeCamera::InputContext() != VRIPC::kInputOptic;
    NativeRig::VisualFrame rig;
    const auto now = GetTickCount();
    const bool rigLive = tracked && NativeRig::VisualSnapshot(rig) && rig.player == lease.player &&
                         rig.stereoPair == key.pair && now - rig.tick <= 100;
    // World geometry can draw before the arm solve. Keep the static item
    // graph but wait for the pose of this pair before fitting the grip.
    candidate.attachmentReady = !tracked || rigLive;
    if (nativeHeldRoot && (!candidate.haveNativeRoot || rigLive)) {
        nativeHeldRoot(reinterpret_cast<void*>(lease.item), &candidate.nativeRoot.basis,
                       &candidate.nativeRoot.position);
        candidate.haveNativeRoot = ValidatePose(candidate.nativeRoot, .05f);
        candidate.haveViewRoot = false;
    }
    if (!rigLive || !candidate.haveNativeRoot)
        return;
    CameraPose support;
    // The second wrist is solved against the native held root. Applying a
    // one-handed visual grip correction afterwards separates gun and hand.
    if (NativeGrip::SupportSocket(lease.player, support))
        return;
    const auto& arm = rig.arm[side];
    if (!arm.active || !arm.holding || !ValidatePose(arm.wrist, .05f))
        return;
    const float units = NativeGrip::UnitsPerMetre();
    H2FirearmGrip::Model model;
    const bool firearm = GripGeometry(lease.item, marker, units, lease.itemBase, candidate.bases.data(),
                                      candidate.count, model, true);
    if (custom && firearm) {
        const auto palm = H2FirearmGrip::Palm(arm.wrist, units, arm.fingers, arm.fingersValid);
        lease.mounted = H2FirearmGrip::Mounted(model, arm.wrist, palm, side, lease.scale);
        lease.contacted = ValidatePose(lease.mounted, .05f);
    } else if (!custom && !side && (firearm || NativeGrip::IsMeleeOwned(lease.player, side))) {
        const auto& native = candidate.nativeRoot;
        std::array<char, 64> name{};
        const bool named = TemplateName(lease.item, name);
        candidate.breakAction =
            named && (H2BreakAction::Revolver(name.data()) || H2BreakAction::Weapon(name.data()));
        auto local = firearm ? model.contact : marker;
        const bool knife = !firearm && named && KnifeHandle(name.data(), local);
        const bool fitPalm =
            knife || candidate.breakAction || (named && !std::strcmp(name.data(), "RifleM4A1"));
        const auto mounted = Add(native.position, H2FirearmGrip::Transform(native.basis, local));
        const auto palm = H2FirearmGrip::Palm(arm.wrist, units, arm.fingers, arm.fingersValid);
        // Seat slim handles behind the finger pads, closer to the knuckles.
        const auto clearance = knife ? Vec3{.009f, 0.f, .025f} : Vec3{0.f, 0.f, fitPalm ? .009f : .023f};
        const auto target =
            Subtract(palm, H2FirearmGrip::Transform(arm.wrist.basis, Scale(clearance, units)));
        const auto delta = Subtract(target, mounted);
        const float depth = Dot(delta, arm.wrist.basis.forward);
        const float lateral = (firearm || fitPalm) ? Dot(delta, arm.wrist.basis.up) : 0.f;
        const float along = fitPalm ? Dot(delta, arm.wrist.basis.right) : 0.f;
        if (std::isfinite(depth) && std::isfinite(lateral) && std::isfinite(along) &&
            std::fabs(depth) < .16f * units && std::fabs(lateral) < .13f * units &&
            std::fabs(along) < .16f * units) {
            lease.mounted = native;
            const float crossLimit = (fitPalm ? .055f : .026f) * units;
            const auto shift =
                Add(Scale(arm.wrist.basis.right, std::clamp(along, -.085f * units, .085f * units)),
                    Add(Scale(arm.wrist.basis.forward, std::clamp(depth, -.065f * units, .042f * units)),
                        Scale(arm.wrist.basis.up, std::clamp(lateral, -crossLimit, crossLimit))));
            lease.mounted.position = Add(native.position, shift);
            lease.contacted = true;
            lease.leftStock = true;
        }
    }
}
bool Refresh(const H2WeaponScaleOwner::FrameKey& key, std::uintptr_t table, bool includeRight) {
    FrameCache next;
    next.initialized = true;
    next.key = key;
    next.requested = NativeWeaponScale::Factor();
    next.includesRight = includeRight;
    std::uintptr_t system = 0, main = 0, setter = 0;
    ++frameRefreshes;
    if (!Context(next.player) || (!key.camera && NativeCamera::InputContext() != VRIPC::kInputOptic)) {
        ++frameContextRejected;
        frameCache = next;
        return false;
    }
    if (!Read(image + H2ExeProfile::Rva(0x2A8C64), system) || !system || !Read(system + 0x170C, main) ||
        main != key.scene || !Read(key.scene, next.table) || !next.table || (table && next.table != table) ||
        !Read(next.table + 0x120, setter) || setter != RenderAt(glBackend ? 0x33F0 : 0x3500) ||
        !Read(key.scene + 0xB1, next.manager) || !next.manager) {
        ++frameSceneRejected;
        frameCache = next;
        return false;
    }
    // Stock right-hand geometry needs no intervention until physical reload
    // publishes a moving part. A late reload can expand the current cache.
    for (unsigned side = 0; side < (includeRight ? 2u : 1u); ++side) {
        H2HandLayout::Hand hand;
        if (!H2HandLayout::ReadHand(image, next.player, side, reader, hand) || !hand.active)
            continue;
        ++activeHands;
        const auto item = Resolve(hand.reference);
        if (!item) {
            ++markerRejected;
            continue;
        }
        const float itemScale = ItemFactor(item);
        auto& candidate = next.items[side];
        std::uintptr_t root = 0, markerBase = 0;
        std::uint32_t markerRef = 0;
        Vec3 marker;
        unsigned reason = 0;
        if (!MarkerInternal(item, marker, root, markerBase, markerRef, &reason)) {
            markerReason = reason;
            ++markerRejected;
            continue;
        }
        if (!H2WeaponScaleOwner::Enumerate(image, item, reader, candidate.bases, candidate.count)) {
            ++graphRejected;
            continue;
        }
        candidateBases += candidate.count;
        for (unsigned i = 0; i < candidate.count; ++i) {
            std::uint16_t id = 0;
            std::uintptr_t cacheBase = 0;
            Read(candidate.bases[i] + 0x68, candidate.primitives[i]);
            if (Read(candidate.bases[i] + 0x5A, id) && (id & 0x7fff)) {
                ++sourceIndexedBases;
                if (Read(next.manager + 0x1FF8u + std::uintptr_t(id & 0x7fff) * 0x3cu, cacheBase) &&
                    cacheBase == candidate.bases[i])
                    ++sourceCachedBases;
            }
        }
        H2HandLayout::Hand again;
        if (!H2HandLayout::ReadHand(image, next.player, side, reader, again) || !again.active ||
            again.reference != hand.reference || Resolve(again.reference) != item) {
            candidate.count = 0;
            continue;
        }
        candidate.lease = {next.player,
                           item,
                           root,
                           markerBase,
                           hand.reference,
                           markerRef,
                           static_cast<std::uint32_t>(VRBridge::RecenterAck()),
                           0,
                           itemScale,
                           side};
    }
    next.usable = true;
    frameCache = next;
    return true;
}
#define SCALE_HOOK(name, pre, source, continuation)                                                          \
    [[maybe_unused]] __attribute__((naked)) void name() {                                                    \
        __asm__ __volatile__(                                                                                \
            "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"                     \
            "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tsubl $12,%esp\n\tpushl %eax\n\t"              \
            "call _" #pre "\n\taddl $16,%esp\n\tfxrstor (%esp)\n\tmovl 512(%esp),%esp\n\tpopal\n\tpopfl\n\t" \
            "call *0x120(%" #source ")\n\t"                                                                  \
            "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"                     \
            "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tcall _H2WeaponScalePost\n\t"                  \
            "fxrstor (%esp)\n\tmovl 512(%esp),%esp\n\tpopal\n\tpopfl\n\tjmp *_" #continuation "\n\t");       \
    }
SCALE_HOOK(Hook, H2WeaponScalePre, edx, H2WeaponScaleContinue)
SCALE_HOOK(RigidD3DHook, H2WeaponScalePreRigidD3D, eax, H2WeaponScaleRigidContinue)
SCALE_HOOK(RigidGLHook, H2WeaponScalePreRigidGL, edx, H2WeaponScaleRigidContinue)
#undef SCALE_HOOK

} // namespace
#ifdef H2_WEAPON_SCALE_FIXTURE
extern "C" void* H2WeaponScaleFixtureHook() {
    return reinterpret_cast<void*>(&Hook);
}
extern "C" void* H2WeaponScaleRigidFixtureHook(bool gl) {
    return gl ? reinterpret_cast<void*>(&RigidGLHook) : reinterpret_cast<void*>(&RigidD3DHook);
}
#endif
static void PreArguments(std::uintptr_t draw, std::uintptr_t scene, std::uintptr_t table,
                         std::uint32_t* args) {
    pending.valid = false;
#ifdef H2_WEAPON_SCALE_FIXTURE
    if (args) {
        CameraPose pose;
        std::uintptr_t actualTable = 0;
        CameraPose identity;
        identity.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
        if (args[0] == draw && Read(scene, actualTable) && actualTable && (!table || actualTable == table) &&
            Read(draw, pose) && args[1] == draw + 0x24 &&
            H2WeaponScaleMath::ScaleDraw(pose, identity, {}, 1.5f, pending.pose)) {
            args[0] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pending.pose));
            args[1] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pending.pose.position));
            pending.valid = true;
        }
        return;
    }
#endif
    if (!args)
        return;
    ++hookCalls;
    if (!draw || args[0] != draw || args[1] != draw + 0x24) {
        ++badArguments;
        return;
    }
    const bool custom = H2WeaponScalePolicy::CustomAdjustments;
    const bool physicalActive = NativeWeapon::PhysicalPartsActive();
    const auto frame = NativeCamera::CurrentFrame();
    const auto now = GetTickCount();
    const H2WeaponScaleOwner::FrameKey key{scene, frame.pair, now / 16, frame.eye, frame.cameraApplied};
    const bool includeRight = custom || physicalActive;
    if (!includeRight && !key.camera)
        return;
    // Context and live renderer identity are verified on cache refresh and
    // again for each actual owned draw, rather than for every world mesh.
    if (!frameCache.initialized || frameCache.requested != NativeWeaponScale::Factor() ||
        !H2WeaponScaleOwner::SameFrame(frameCache.key, key) || (includeRight && !frameCache.includesRight))
        Refresh(key, table, includeRight);
    const auto& left = frameCache.items[0];
    if (!frameCache.usable ||
        (!custom && !physicalActive && (!left.count || (left.attachmentReady && !left.lease.contacted))))
        return;
    std::uint16_t drawId = 0;
    if (!Read(draw + 0x44, drawId) || !(drawId & 0x7fff))
        return;
    if (!frameCache.indexObserved) {
        frameCache.indexObserved = true;
        ++indexedFrames;
    }
    const auto cache = frameCache.manager + 0x1FF8u + std::uintptr_t(drawId & 0x7fff) * 0x3cu;
    std::uintptr_t base = 0;
    if (cache < frameCache.manager || !Read(cache, base) || !base)
        return;
    if (!frameCache.cacheObserved) {
        frameCache.cacheObserved = true;
        ++cacheFrames;
    }
    // Evidence only: a shared resource offset cannot establish ownership and
    // never authorizes scaling. This bounded snapshot explains a future
    // source/instance disagreement without another elevated process reader.
    static thread_local DWORD witnessed = 0;
    if (custom && (!witnessed || DWORD(now - witnessed) >= 1000)) {
        std::uint32_t primitive = 0;
        if (Read(draw + 0x40, primitive) && primitive) {
            bool sampled = false;
            for (const auto& known : frameCache.items) {
                for (unsigned i = 0; i < known.count; ++i) {
                    if (known.bases[i] == base || known.primitives[i] != primitive)
                        continue;
                    NativeWeaponScale::DrawWitness sample;
                    sample.tick = now;
                    sample.drawId = drawId & 0x7fff;
                    sample.primitive = primitive;
                    sample.draw = draw;
                    sample.cacheBase = base;
                    sample.item = known.lease.item;
                    sample.sourceBase = known.bases[i];
                    std::uint16_t sourceId = 0;
                    Read(base + 0x54, sample.cacheEntity);
                    if (Read(known.bases[i] + 0x5A, sourceId)) {
                        sample.sourceId = sourceId & 0x7fff;
                        if (sample.sourceId)
                            Read(frameCache.manager + 0x1FF8u + std::uintptr_t(sample.sourceId) * 0x3cu,
                                 sample.sourceCacheBase);
                    }
                    AcquireSRWLockExclusive(&lock);
                    unmatched = sample;
                    ReleaseSRWLockExclusive(&lock);
                    ++primitiveOnlyMatches;
                    witnessed = now;
                    sampled = true;
                    break;
                }
                if (sampled)
                    break;
            }
        }
    }
    for (unsigned side = 0; side < 2; ++side) {
        if (!custom && !physicalActive && side)
            continue;
        auto& known = frameCache.items[side];
        if (!known.count)
            continue;
        bool found = false;
        for (unsigned i = 0; i < known.count; ++i)
            if (known.bases[i] == base) {
                found = true;
                break;
            }
        if (!found)
            continue;
        if (!frameCache.matchObserved) {
            frameCache.matchObserved = true;
            ++matchedFrames;
        }
        ++candidates;
        const auto& savedLease = known.lease;
        std::uintptr_t player = 0, sceneTable = 0, setter = 0, entity = 0, entityBase = 0, itemBase = 0,
                       markerBase = 0;
        std::uint16_t baseId = 0;
        std::uint32_t markerRef = 0;
        Vec3 marker;
        CameraPose child, drawPose;
        H2HandLayout::Hand hand;
        if (!Context(player) || player != savedLease.player || !Read(scene, sceneTable) ||
            sceneTable != frameCache.table || (table && sceneTable != table) ||
            !Read(sceneTable + 0x120, setter) || setter != RenderAt(glBackend ? 0x33F0 : 0x3500) ||
            !Read(base + 0x5A, baseId) || (baseId & 0x7fff) != (drawId & 0x7fff) ||
            !Read(base + 0x54, entity) || !entity || !Read(entity + 8, entityBase) || entityBase != base ||
            !H2HandLayout::ReadHand(image, frameCache.player, side, reader, hand) || !hand.active ||
            hand.reference != savedLease.handRef || Resolve(hand.reference) != savedLease.item ||
            static_cast<std::uint32_t>(VRBridge::RecenterAck()) != savedLease.recenter ||
            ItemFactor(savedLease.item) != savedLease.scale ||
            !H2WeaponScaleOwner::Local(base, savedLease.itemBase, reader, child) ||
            !MarkerInternal(savedLease.item, marker, itemBase, markerBase, markerRef) ||
            itemBase != savedLease.itemBase || markerBase != savedLease.markerBase ||
            markerRef != savedLease.markerRef ||
            !H2WeaponScaleOwner::Contains(image, savedLease.item, base, reader) || !Read(draw, drawPose)) {
            ++rejected;
            continue;
        }
        NativeWeapon::PhysicalPart physical;
        const bool physicalPart = NativeWeapon::PhysicalPartPose(savedLease.item, entity, physical);
        if (physicalPart)
            ++physicalCandidates;
        PrepareAttachment(known, key, marker);
        bool contacted = false, worldSpace = false, viewSpace = false;
        if (known.haveNativeRoot) {
            Vec3 point;
            const float units = NativeGrip::UnitsPerMetre(), maximum = .50f * units;
            const auto nearby = [&](Vec3 a, Vec3 b) {
                const auto delta = Subtract(a, b);
                return Finite(delta) && Dot(delta, delta) <= maximum * maximum;
            };
            const auto markerIn = [&](const CameraPose& root, float factor = 1.f) {
                return Add(root.position, H2FirearmGrip::Transform(root.basis, Scale(marker, factor)));
            };
            if (H2WeaponScaleMath::Inverse(child.basis, Subtract(marker, child.position), point)) {
                const auto oldMarker =
                    Add(drawPose.position, H2WeaponScaleMath::Transform(drawPose.basis, point));
                const auto nativeMarker = markerIn(known.nativeRoot);
                worldSpace = nearby(nativeMarker, oldMarker);
                if (worldSpace) {
                    if (savedLease.contacted)
                        contacted =
                            nearby(markerIn(savedLease.mounted, savedLease.scale), oldMarker) &&
                            H2WeaponScaleMath::RemountDraw(drawPose, known.nativeRoot, savedLease.mounted,
                                                           savedLease.scale, pending.pose);
                } else if (key.camera && NativeCamera::InputContext() != VRIPC::kInputOptic &&
                           oldMarker.z > 0 && oldMarker.z < 15.f * units) {
                    // The first-person weapon pass uses its own camera
                    // transform. The secondary draw before stereo projection
                    // can have a different camera and depth in the same eye.
                    // Keep animated parts on the chassis root of their view.
                    std::uintptr_t drawCamera = 0;
                    if (Read(scene + 0x2f, drawCamera)) {
                        if (known.viewCamera != drawCamera) {
                            known.viewCamera = drawCamera;
                            known.haveViewRoot = false;
                        }
                        if (!known.haveViewRoot && Chassis(entity))
                            known.haveViewRoot = H2WeaponScaleMath::DrawRoot(drawPose, child, known.viewRoot);
                        viewSpace = known.haveViewRoot && nearby(markerIn(known.viewRoot), oldMarker);
                    }
                    // The stock left-hand pass offsets the entire gun from its
                    // world attachment. Cartridges are projected independently.
                    // Fit the chassis and moving parts to that same attachment,
                    // even when the barrels draw before the chassis.
                    if (known.breakAction && savedLease.leftStock) {
                        const auto nativeView = NativeRigMath::ToModel(frame.eyePose, known.nativeRoot);
                        const auto heldView = NativeRigMath::ToModel(frame.eyePose, savedLease.mounted);
                        contacted = H2WeaponScaleMath::FitBreechDraw(drawPose, child, nativeView, heldView,
                                                                     units, pending.pose);
                        if (contacted)
                            viewSpace = true;
                    }
                    if (!contacted && viewSpace && savedLease.contacted) {
                        CameraPose heldView;
                        contacted = H2WeaponScaleMath::RemountDraw(savedLease.mounted, known.nativeRoot,
                                                                   known.viewRoot, 1.f, heldView) &&
                                    H2WeaponScaleMath::RemountDraw(drawPose, known.viewRoot, heldView,
                                                                   savedLease.scale, pending.pose);
                    }
                }
            }
        }
        // Prefer the chassis root when the draw is already identified.
        // Reconstruct a root from the magazine only for an unclassified pass.
        CameraPose partRoot;
        const bool independent = physicalPart && !worldSpace && !viewSpace &&
                                 physical.mode == NativeWeapon::PhysicalPartMode::Placement &&
                                 known.haveNativeRoot &&
                                 H2WeaponScaleMath::DrawRoot(drawPose, child, partRoot);
        using PartMode = NativeWeapon::PhysicalPartMode;
        const bool physicalSpace =
            physicalPart && (worldSpace || viewSpace || independent || physical.mode == PartMode::Hidden ||
                             physical.mode == PartMode::LocalPlacement);
        if (physicalPart && !physicalSpace)
            ++physicalRejected;
        if (!contacted) {
            if (savedLease.scale == 1.f) {
                if (!physicalSpace)
                    continue;
                pending.pose = drawPose;
            } else if (!H2WeaponScaleMath::ScaleDraw(drawPose, child, marker, savedLease.scale, pending.pose))
                continue;
        }
        H2HandLayout::Hand again;
        std::uintptr_t checkBase = 0, checkManager = 0, checkEntity = 0;
        const auto latest = NativeCamera::CurrentFrame();
        const H2WeaponScaleOwner::FrameKey latestKey{scene, latest.pair, GetTickCount() / 16, latest.eye,
                                                     latest.cameraApplied};
        if (!H2WeaponScaleOwner::SameFrame(key, latestKey) || !Read(scene + 0xB1, checkManager) ||
            checkManager != frameCache.manager || !Read(cache, checkBase) || checkBase != base ||
            !Read(base + 0x54, checkEntity) || checkEntity != entity ||
            !H2HandLayout::ReadHand(image, frameCache.player, side, reader, again) || !again.active ||
            again.reference != hand.reference || Resolve(again.reference) != savedLease.item ||
            !Read(savedLease.item + 8, checkBase) || checkBase != itemBase) {
            ++rejected;
            continue;
        }
        if (physicalSpace) {
            if (!PlacePhysicalPart(known, viewSpace, physical, child, pending.pose,
                                   independent ? &partRoot : nullptr)) {
                ++physicalRejected;
                if (!custom)
                    continue;
            } else
                switch (physical.mode) {
                case NativeWeapon::PhysicalPartMode::Placement:
                    NativeVisibility::MarkMagazineDraw();
                    ++physicalPlacement;
                    break;
                case NativeWeapon::PhysicalPartMode::LocalPlacement:
                    ++physicalPlacement;
                    break;
                case NativeWeapon::PhysicalPartMode::Hidden:
                    ++physicalHidden;
                    break;
                case NativeWeapon::PhysicalPartMode::Travel:
                    ++physicalTravel;
                    break;
                }
        }
        pending.lease = savedLease;
        pending.lease.tick = now;
        pending.lease.contacted = contacted;
        args[0] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pending.pose));
        args[1] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&pending.pose.position));
        pending.valid = true;
        return;
    }
}
static void PreCommon(const std::uint32_t* saved, unsigned drawIndex, unsigned sceneIndex,
                      unsigned tableIndex) {
    pending.valid = false;
    if (!saved)
        return;
    auto* args = reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uintptr_t>(saved) + 36);
    PreArguments(saved[drawIndex], saved[sceneIndex], saved[tableIndex], args);
}
static void Publish(const Lease& lease) {
    // The two leases belong to physical hands, not the first two item
    // pointers ever drawn. After swapping both pistols, a stale first item
    // must not force every new draw to overwrite the other hand's lease.
    AcquireSRWLockExclusive(&lock);
    if (lease.item && lease.hand < leases.size()) {
        auto& current = leases[lease.hand];
        // A secondary scale-only draw should not replace the just-confirmed
        // mounted root of the same physical item in the primary view.
        const bool secondary = !lease.contacted && current.contacted && current.player == lease.player &&
                               current.item == lease.item && current.handRef == lease.handRef &&
                               current.recenter == lease.recenter && current.scale == lease.scale &&
                               lease.tick - current.tick <= 20;
        if (!secondary)
            current = lease;
    }
    ReleaseSRWLockExclusive(&lock);
    ++applied;
}
struct HeldPropDraw {
    std::array<std::uintptr_t, 65> bases{};
    unsigned count = 0;
    CameraPose source{}, mounted{};
    float units = 100.f;
    bool opaque = false;
};
static bool RemountHeldPropDraw(std::uintptr_t scene, std::uintptr_t draw, const NativeCamera::Frame& frame,
                                CameraPose& result, std::uintptr_t& geometry, bool& opaque) {
    if (!frame.cameraApplied || !frame.pair || frame.eye >= 2 || !frame.renderCamera)
        return false;
    std::uintptr_t system = 0, main = 0, view = 0, manager = 0;
    if (!Read(image + H2ExeProfile::Rva(0x2a8c64), system) || !Read(system + 0x170c, main) || main != scene ||
        !Read(scene + 0x2f, view) || view != frame.renderCamera || !Read(scene + 0xb1, manager) || !manager)
        return false;
    struct Pair {
        std::uint64_t index = 0;
        HeldPropDraw ammo[2]{};
    };
    static thread_local Pair pair;
    // Both eye passes consume the same item graph and world-space palm pose.
    if (pair.index != frame.pair) {
        pair = {};
        pair.index = frame.pair;
        NativeRig::VisualFrame rig;
        NativeHands::VisualTargets targets;
        const bool solved = NativeRig::VisualSnapshot(rig) && rig.stereoPair == frame.pair;
        const bool tracked = NativeHands::GetVisualTargets(targets) && targets.stereoPair == frame.pair;
        for (unsigned side = 0; side < 2; ++side) {
            NativeWorldItems::HeldVisualProp held;
            if (!NativeWorldItems::ReadHeldVisualProp(side, held))
                continue;
            const CameraPose* wrist = nullptr;
            if (solved && rig.player == held.player && rig.arm[side].active)
                wrist = &rig.arm[side].wrist;
            else if (tracked && targets.player == held.player && targets.active[side])
                wrist = &targets.pose[side];
            auto& entry = pair.ammo[side];
            if (!wrist)
                continue;
            const bool attached = !held.opaque && NativeWeaponScale::StockHeldPose(held.object, entry.source);
            if ((!attached && !NativeBody::WorldRoot(held.object, reader, entry.source)) ||
                !H2WeaponScaleOwner::Enumerate(image, held.object, reader, entry.bases, entry.count))
                continue;
            if (held.opaque)
                entry.mounted =
                    H2ItemMotion::SupplyHandPose(*wrist, held.center, held.palmClearance, held.units, side);
            else if (held.binocular && attached)
                entry.mounted = H2ItemMotion::BinocularHandPose(*wrist, entry.source, held.units, side);
            else
                entry.mounted = H2ItemMotion::OpticHandPose(*wrist, held.center, held.units, side,
                                                            attached ? &entry.source.basis : nullptr);
            if (!held.opaque && !held.binocular && solved && wrist == &rig.arm[side].wrist) {
                const auto& arm = rig.arm[side];
                const auto palm = H2FirearmGrip::Palm(*wrist, held.units, arm.fingers, arm.fingersValid);
                const auto nominal = Add(
                    wrist->position,
                    H2WeaponScaleMath::Transform(wrist->basis, {.108f * held.units, 0, .022f * held.units}));
                entry.mounted.position = Add(entry.mounted.position, Subtract(palm, nominal));
            }
            entry.units = held.units;
            entry.opaque = held.opaque;
        }
    }
    if (!pair.ammo[0].count && !pair.ammo[1].count)
        return false;
    std::uint16_t id = 0;
    std::uintptr_t base = 0;
    if (!Read(draw + 0x44, id) || !(id &= 0x7fffu) || !Read(manager + 0x1ff8u + id * 0x3cu, base) || !base)
        return false;
    for (const auto& entry : pair.ammo) {
        const auto end = entry.bases.begin() + entry.count;
        if (std::find(entry.bases.begin(), end, base) == end)
            continue;
        CameraPose original, child, root;
        std::uint16_t baseId = 0;
        if (!Read(base + 0x5a, baseId) || (baseId & 0x7fff) != id || !Read(draw, original) ||
            !H2WeaponScaleOwner::Local(base, entry.bases[0], reader, child) ||
            !H2WeaponScaleMath::DrawRoot(original, child, root))
            return false;
        const auto viewSource = NativeRigMath::ToModel(frame.eyePose, entry.source);
        const auto error = [&](const CameraPose& source) {
            const auto delta = Subtract(source.position, root.position);
            return Dot(delta, delta);
        };
        const bool inView = error(viewSource) < error(entry.source);
        const auto& source = inView ? viewSource : entry.source;
        const float tolerance = .25f * entry.units;
        if (error(source) > tolerance * tolerance)
            return false;
        const auto destination =
            inView ? NativeRigMath::ToModel(frame.eyePose, entry.mounted) : entry.mounted;
        if (!H2WeaponScaleMath::RemountDraw(original, root, destination, 1.f, result))
            return false;
        geometry = base;
        opaque = entry.opaque;
        return true;
    }
    return false;
}
static void __attribute__((thiscall)) SetterHook(void* scene, const CameraPose* basis, const Vec3* position,
                                                 float nearOffset, float scale) {
    // Every native mesh path reaches the verified common setter. The old
    // B7AF/8EC5 hooks covered only two material paths and missed ordinary
    // weapon draws such as D3D+9228. Never inspect beyond a matrix unless the
    // native position pointer proves the exact contiguous draw-record layout.
    ++setterCalls;
    if (NativeVisibility::SelectCartridgeDraw(reinterpret_cast<std::uintptr_t>(scene),
                                              reinterpret_cast<std::uintptr_t>(basis))) {
        originalSetter(scene, basis, position, nearOffset, scale);
        return;
    }
    CameraPose prop;
    std::uintptr_t propGeometry = 0;
    bool opaque = false;
    if (basis &&
        reinterpret_cast<std::uintptr_t>(position) == reinterpret_cast<std::uintptr_t>(basis) + 0x24 &&
        NativeWorldItems::HeldVisualPropMask() &&
        RemountHeldPropDraw(reinterpret_cast<std::uintptr_t>(scene), reinterpret_cast<std::uintptr_t>(basis),
                            NativeCamera::CurrentFrame(), prop, propGeometry, opaque)) {
        if (opaque)
            NativeVisibility::MarkOpaqueAmmoDraw(propGeometry);
        originalSetter(scene, &prop, &prop.position, nearOffset, scale);
        return;
    }
    std::uint32_t args[] = {static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(basis)),
                            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(position))};
    pending.valid = false;
    if (basis && reinterpret_cast<std::uintptr_t>(position) == reinterpret_cast<std::uintptr_t>(basis) + 0x24)
        PreArguments(reinterpret_cast<std::uintptr_t>(basis), reinterpret_cast<std::uintptr_t>(scene), 0,
                     args);
    if (!pending.valid) {
        originalSetter(scene, basis, position, nearOffset, scale);
        return;
    }
    // Copy before calling through: a nested native setter must not replace
    // this draw's private matrix or publish a different item's lease.
    const auto prepared = pending;
    pending.valid = false;
    originalSetter(scene, &prepared.pose, &prepared.pose.position, nearOffset, scale);
    Publish(prepared.lease);
}
#ifdef H2_WEAPON_SCALE_FIXTURE
extern "C" void* H2WeaponScaleSetterFixtureHook(void* original) {
    originalSetter = reinterpret_cast<Setter>(original);
    return reinterpret_cast<void*>(&SetterHook);
}
#endif
extern "C" void __cdecl H2WeaponScalePre(const std::uint32_t* saved) {
    ++skinnedCalls;
    PreCommon(saved, 1, 2, 5);
}
extern "C" void __cdecl H2WeaponScalePreRigidD3D(const std::uint32_t* saved) {
    ++rigidCalls;
    PreCommon(saved, 0, 4, 7);
}
extern "C" void __cdecl H2WeaponScalePreRigidGL(const std::uint32_t* saved) {
    ++rigidCalls;
    PreCommon(saved, 0, 2, 5);
}
extern "C" void __cdecl H2WeaponScalePost() {
    if (!pending.valid)
        return;
    pending.valid = false;
    Publish(pending.lease);
}
namespace NativeWeaponScale {
bool Install(float value, bool openGL, Log log) {
    if (installed)
        return true;
    if (!std::isfinite(value) || value < .5f || value > 2.f)
        return false;
    const auto module = GetModuleHandleW(openGL ? L"RenderOpenGL.dll" : L"RenderD3D.dll");
    if (!module && value == 1.f)
        return true;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    renderer = reinterpret_cast<std::uintptr_t>(module);
    glBackend = openGL;
    rendererBuild = H2RendererProfile::Identify(module);
    if (rendererBuild == H2RendererProfile::Build::Unknown)
        return false;
    const unsigned char resolve[] = {0x8B, 0x49, 4, 0xE9, 0x38, 0x41, 0, 0};
    const unsigned char getter[] = {0x8B, 0x41, 0x68, 0x85, 0xC0, 0x75, 1, 0xC3};
    const unsigned char heldRoot[] = {0x8B, 0x44, 0x24, 8,    0x83, 0xEC, 0x38,
                                      0x56, 0x57, 0x8B, 0x7C, 0x24, 0x44};
    const unsigned char markerBasis[] = {0x8B, 0x42, 0x18, 0x89, 0x41, 0x18, 0x8B, 0x42, 0x1C};
    const unsigned char markerPos[] = {0x8B, 0x4E, 8, 0x8D, 0x44, 0x24, 0x20, 0x83, 0xC1, 0x24};
    const unsigned char search[] = {0x53, 0x55, 0x56, 0x8B, 0xD9, 0x8B, 3, 0x57, 0xFF, 0x50, 0x24};
    const unsigned char lookup[] = {0x8B, 0x44, 0x24, 4, 0x25, 0xFF, 0x7F, 0, 0,    0x6B, 0xC0,
                                    0x3C, 0x8D, 0x84, 8, 0xF8, 0x1F, 0,    0, 0xC2, 4,    0};
    const unsigned char d3dCall[] = {0x8D, 0x46, 0x24, 0xD9, 0x1C, 0x24, 0x50, 0x56, 0x8B, 0xCD,
                                     0x89, 0x74, 0x24, 0x28, 0xFF, 0x92, 0x20, 1,    0,    0};
    const unsigned char glCall[] = {0x8D, 0x46, 0x24, 0x50, 0x56, 0x8B, 0xCD, 0xFF, 0x92, 0x20, 1, 0, 0};
    const unsigned char d3dRigid[] = {0x8D, 0x4F, 0x24, 0xD9, 0x1C, 0x24, 0x51, 0x57,
                                      0x8B, 0xCB, 0xFF, 0x90, 0x20, 1,    0,    0};
    const unsigned char glRigid[] = {0x8D, 0x47, 0x24, 0xD9, 0x1C, 0x24, 0x50, 0x57,
                                     0x8B, 0xCD, 0xFF, 0x92, 0x20, 1,    0,    0};
    if (!image || !renderer || (openGL && !H2RendererBackend::VerifyOpenGL(module)) ||
        !Match(image + H2ExeProfile::Rva(0x24330), resolve, sizeof resolve) ||
        !Match(image + H2ExeProfile::Rva(0x74350), getter, sizeof getter) ||
        !Match(image + H2ExeProfile::Rva(0x738E0), heldRoot, sizeof heldRoot) ||
        !Match(image + H2ExeProfile::Rva(0x1C2B80), markerBasis, sizeof markerBasis) ||
        !Match(image + H2ExeProfile::Rva(0x73922), markerPos, sizeof markerPos) ||
        !Match(image + H2ExeProfile::Rva(0x410E0), search, sizeof search) ||
        !Match(RenderAt(openGL ? 0x109F0 : 0x15CF0), lookup, sizeof lookup) ||
        !Match(RenderAt(openGL ? 0x8D55 : 0xB7A1), openGL ? glCall : d3dCall,
               openGL ? sizeof glCall : sizeof d3dCall) ||
        !Match(RenderAt(openGL ? 0x6E55 : 0x8EBB), openGL ? glRigid : d3dRigid, sizeof d3dRigid))
        return false;
    const unsigned char d3dSetter[] = {0x83, 0xEC, 0x44, 0x53, 0x56, 0x8B, 0x74,
                                       0x24, 0x50, 0x85, 0xF6, 0x8B, 0xD9};
    const unsigned char glSetter[] = {0x83, 0xEC, 0x78, 0x57, 0x68, 0x00, 0x17, 0x00, 0x00};
    const auto site = RenderAt(openGL ? 0x33F0 : 0x3500);
    if (!Match(site, openGL ? glSetter : d3dSetter, openGL ? sizeof glSetter : sizeof d3dSetter))
        return false;
    void* trampoline = nullptr;
    if (MH_CreateHook(reinterpret_cast<void*>(site), reinterpret_cast<void*>(&SetterHook), &trampoline) !=
        MH_OK)
        return false;
    originalSetter = reinterpret_cast<Setter>(trampoline);
    nativeHeldRoot = reinterpret_cast<HeldRoot>(image + H2ExeProfile::Rva(0x738E0));
    factor = value;
    installed = true;
    if (MH_EnableHook(reinterpret_cast<void*>(site)) != MH_OK) {
        installed = false;
        factor = 1.f;
        MH_RemoveHook(reinterpret_cast<void*>(site));
        originalSetter = nullptr;
        return false;
    }
    if (log)
        log(H2WeaponScalePolicy::CustomAdjustments
                ? "H2 firearm grip and model scale installed."
                : "H2 stock weapon geometry with tracked reload parts installed.");
    return true;
}
float Factor() {
    return installed && H2WeaponScalePolicy::CustomAdjustments ? factor.load() : 1.f;
}
float ModelFactor(std::uintptr_t item) {
    return installed ? ItemFactor(item) : 1.f;
}
bool Marker(std::uintptr_t item, Vec3& result) {
    std::uintptr_t root = 0, base = 0;
    std::uint32_t ref = 0;
    Vec3 marker;
    if (!installed || !MarkerInternal(item, marker, root, base, ref))
        return false;
    result = marker;
    return true;
}
bool GripModel(std::uintptr_t item, float units, H2FirearmGrip::Model& model) {
    std::uintptr_t root = 0, base = 0;
    std::uint32_t ref = 0;
    Vec3 marker;
    if (!installed || !MarkerInternal(item, marker, root, base, ref))
        return false;
    if (!H2WeaponScalePolicy::CustomAdjustments)
        return GripGeometry(item, marker, units, root, nullptr, 0, model);
    std::array<std::uintptr_t, 65> bases{};
    unsigned count = 0;
    return H2WeaponScaleOwner::Enumerate(image, item, reader, bases, count) &&
           GripGeometry(item, marker, units, root, bases.data(), count, model);
}
bool HeldGrip(std::uintptr_t player, unsigned side, std::uint32_t reference, float units,
              H2FirearmGrip::Model& model, float& scale) {
    H2HandLayout::Hand hand;
    if (!H2WeaponScalePolicy::CustomAdjustments || !installed ||
        !H2HandLayout::ReadHand(image, player, side, reader, hand) || !hand.active ||
        reference != hand.reference)
        return false;
    const auto item = Resolve(reference);
    if (!item)
        return false;
    struct Sample {
        std::uintptr_t player = 0, item = 0;
        std::uint32_t reference = 0, tick = 0;
        float units = 0, setting = 1.f, scale = 1.f;
        H2FirearmGrip::Model model{};
        bool valid = false;
    };
    static thread_local Sample samples[2];
    auto& sample = samples[side];
    const auto now = GetTickCount();
    const auto setting = Factor();
    if (sample.player != player || sample.item != item || sample.reference != reference ||
        sample.units != units || sample.setting != setting || (!sample.valid && now - sample.tick > 200)) {
        sample = {player, item, reference, now, units, setting, ModelFactor(item)};
        sample.valid = GripModel(item, units, sample.model);
    }
    if (!sample.valid)
        return false;
    model = sample.model;
    scale = sample.scale;
    return true;
}
bool MagazineSeat(std::uintptr_t item, Vec3& weaponLocal) {
    std::uintptr_t root = 0, base = 0;
    std::uint32_t ref = 0;
    Vec3 marker;
    std::array<std::uintptr_t, 65> bases{};
    unsigned count = 0;
    return installed && MarkerInternal(item, marker, root, base, ref) &&
           H2WeaponScaleOwner::Enumerate(image, item, reader, bases, count) &&
           PartPosition(root, bases.data(), count, "Clip", "Magazine", weaponLocal);
}
bool StockHeldPose(std::uintptr_t item, CameraPose& root) {
    if (!installed || !nativeHeldRoot || !item)
        return false;
    CameraPose pose;
    nativeHeldRoot(reinterpret_cast<void*>(item), &pose.basis, &pose.position);
    if (!ValidatePose(pose, .05f))
        return false;
    root = pose;
    return true;
}
bool ReloadMount(std::uintptr_t item, unsigned side, std::uint64_t pair, CameraPose& root) {
    // Shell submission can precede the first gun draw of the pair. Solve
    // from the same native attachment as that draw for the current pair.
    std::uintptr_t player = 0;
    H2HandLayout::Hand hand;
    const auto current = NativeCamera::CurrentFrame();
    if (side >= 2 || !item || !pair || pair != current.pair || !current.cameraApplied || !Context(player) ||
        !H2HandLayout::ReadHand(image, player, side, reader, hand) || !hand.active ||
        Resolve(hand.reference) != item)
        return false;
    FrameItem frame;
    auto& lease = frame.lease;
    lease.item = item;
    lease.hand = side;
    lease.player = player;
    lease.scale = ItemFactor(item);
    Vec3 marker;
    if (!MarkerInternal(item, marker, lease.itemBase, lease.markerBase, lease.markerRef) ||
        !H2WeaponScaleOwner::Enumerate(image, item, reader, frame.bases, frame.count))
        return false;
    PrepareAttachment(frame, {0, pair, GetTickCount() / 16, current.eye, true}, marker);
    if (!frame.haveNativeRoot || !frame.attachmentReady)
        return false;
    root = lease.contacted ? lease.mounted : frame.nativeRoot;
    return true;
}
bool RenderedGrip(std::uintptr_t item, CameraPose& root, float& scale) {
    std::uintptr_t player = 0;
    if (!item || !Context(player))
        return false;
    CameraPose support;
    if (NativeGrip::SupportSocket(player, support))
        return false;
    std::array<Lease, 2> published;
    AcquireSRWLockShared(&lock);
    published = leases;
    ReleaseSRWLockShared(&lock);
    for (const auto& lease : published) {
        H2HandLayout::Hand hand;
        if (!lease.contacted || (!H2WeaponScalePolicy::CustomAdjustments && !lease.leftStock) ||
            lease.player != player || lease.item != item || lease.hand >= 2 ||
            GetTickCount() - lease.tick > 100 ||
            lease.recenter != static_cast<std::uint32_t>(VRBridge::RecenterAck()) ||
            !H2HandLayout::ReadHand(image, player, lease.hand, reader, hand) || !hand.active ||
            hand.reference != lease.handRef || Resolve(hand.reference) != item)
            continue;
        root = lease.mounted;
        scale = lease.scale;
        return true;
    }
    return false;
}
float AppliedFactor(std::uintptr_t item) {
    if (!installed || !item)
        return 1.f;
    const float requested = ItemFactor(item);
    if (requested == 1.f)
        return 1.f;
    std::array<Lease, 2> published;
    AcquireSRWLockShared(&lock);
    published = leases;
    ReleaseSRWLockShared(&lock);
    std::uintptr_t player = 0;
    if (!Context(player))
        return 1.f;
    for (const auto& lease : published) {
        if (lease.item != item || lease.player != player || lease.hand >= 2 || lease.scale != requested ||
            (GetTickCount() - lease.tick > 250 && NativeCamera::InputContext() != VRIPC::kInputOptic) ||
            lease.recenter != static_cast<std::uint32_t>(VRBridge::RecenterAck()))
            continue;
        H2HandLayout::Hand hand;
        std::uintptr_t root = 0, base = 0;
        std::uint32_t markerRef = 0;
        Vec3 marker;
        if (!H2HandLayout::ReadHand(image, player, lease.hand, reader, hand) || !hand.active ||
            hand.reference != lease.handRef || Resolve(hand.reference) != item ||
            !MarkerInternal(item, marker, root, base, markerRef) || root != lease.itemBase ||
            base != lease.markerBase || markerRef != lease.markerRef)
            continue;
        return lease.scale;
    }
    return 1.f;
}
Stats Snapshot() {
    Stats s;
    s.installed = installed;
    s.candidates = candidates;
    s.applied = applied;
    s.rejected = rejected;
    s.hookCalls = hookCalls;
    s.rigidCalls = rigidCalls;
    s.skinnedCalls = skinnedCalls;
    s.badArguments = badArguments;
    s.frameRefreshes = frameRefreshes;
    s.frameContextRejected = frameContextRejected;
    s.frameSceneRejected = frameSceneRejected;
    s.activeHands = activeHands;
    s.markerRejected = markerRejected;
    s.markerReason = markerReason;
    s.graphRejected = graphRejected;
    s.candidateBases = candidateBases;
    s.indexedFrames = indexedFrames;
    s.cacheFrames = cacheFrames;
    s.matchedFrames = matchedFrames;
    s.setterCalls = setterCalls;
    s.sourceIndexedBases = sourceIndexedBases;
    s.sourceCachedBases = sourceCachedBases;
    s.primitiveOnlyMatches = primitiveOnlyMatches;
    s.physicalCandidates = physicalCandidates;
    s.physicalRejected = physicalRejected;
    s.physicalPlacement = physicalPlacement;
    s.physicalHidden = physicalHidden;
    s.physicalTravel = physicalTravel;
    AcquireSRWLockShared(&lock);
    s.unmatched = unmatched;
    ReleaseSRWLockShared(&lock);
    return s;
}
} // namespace NativeWeaponScale
