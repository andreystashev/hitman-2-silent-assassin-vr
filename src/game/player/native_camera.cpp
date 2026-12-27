#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "h2_skeleton_reader.hpp"
#include "MinHook.h"
#include "native_camera.hpp"
#include "h2_gait_anchor.hpp"
#include "game/ui/h2_weapon_hud_render.hpp"
#include "native_camera_math.hpp"
#include "h2_camera_math.hpp"
#include "h2_screen_camera_projection.hpp"
#include "render/h2_nightvision_pass.hpp"
#include "native_camera_body_follow.hpp"
#include "native_body.hpp"
#include "native_hands.hpp"
#include "game/interaction/native_inventory.hpp"
#include "game/interaction/native_grip.hpp"
#include "game/interaction/native_melee.hpp"
#include "h2_animation_state.hpp"
#include "h2_hand_layout.hpp"
#include "h2_view_policy.hpp"
#include "game/ui/h2_ui_data.hpp"
#include "game/ui/h2_main_menu_layout.hpp"
#include "game/ui/native_ui.hpp"
#include "game/interaction/native_optic.hpp"
#include "game/interaction/native_world_items.hpp"
#include "game/interaction/native_weapon.hpp"
#include "render/h2_renderer_backend.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "shared/h2_exe_profile.hpp"
#include "game/ui/h2_native_crosshair.hpp"
#include "h2_dialog_camera.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

static_assert(sizeof(void*) == 4, "Hitman 2 camera hooks require x86");
extern "C" {
void* Hitman2CameraTrampoline = nullptr;
void __cdecl Hitman2CameraApply(const std::uint32_t* saved);
}
namespace {
using namespace NativeCameraMath;
// GOG 1.01 build, verified against the unpacked original image. H2 has no
// Contracts CameraSpace copy: ZCAMERA owns the frustum and RenderD3D builds
// its projection.
constexpr std::uintptr_t kPoseRva = 0xC6D5D, kFrustumRva = 0x30C30;
constexpr std::uintptr_t kSourceVtableRva = 0x253FA8, kPlayerVtableRva = 0x258B60;
constexpr std::uintptr_t kBaseCameraVtableRva = 0x2405B0;
constexpr std::uintptr_t kForceRva = 0x120740, kReleaseRva = 0x120760;
constexpr std::uintptr_t kActionReleaseRva = 0x120820, kPopRva = 0x120870;
constexpr std::uintptr_t kProjectionRva = 0x3490;
constexpr unsigned char kPoseSignature[] = {0x8B, 0x55, 0,    0x57, 0x8D, 0x44, 0x24, 0x14, 0x50, 0x8D, 0x4C,
                                            0x24, 0x34, 0x51, 0x8B, 0xCD, 0xFF, 0x92, 0x84, 0,    0,    0,
                                            0x8B, 0x4E, 0x6E, 0x8B, 0x11, 0x8D, 0x44, 0x24, 0x14, 0x50, 0x8D,
                                            0x44, 0x24, 0x34, 0x50, 0xFF, 0x92, 0x80, 0,    0,    0};
constexpr unsigned char kFrustumSignature[] = {0xDB, 0x44, 0x24, 0x10, 0x81, 0xEC, 0x98, 0,
                                               0,    0,    0x56, 0x8B, 0xF1, 0xD8, 0x56, 0x4C};
constexpr unsigned char kProjectionSignature[] = {0x8A, 0x44, 0x24, 0x1C, 0x83, 0xEC,
                                                  0x40, 0x84, 0xC0, 0x56, 0x8B, 0xF1};
constexpr unsigned char kForceSignature[] = {0x56, 0x6A, 1,    0x8B, 0xF1, 0xE8, 0xF6, 0,    0,   0,
                                             0xC6, 0x86, 0xEF, 0x11, 0,    0,    1,    0x5E, 0xC3};
constexpr unsigned char kReleaseSignature[] = {0x53, 0x55, 0x56, 0x57, 0x8B, 0xF1, 0xE8,
                                               0xB5, 0,    0,    0,    0x8B, 0x1E};
constexpr unsigned char kActionReleaseSignature[] = {0x8A, 0x81, 0xEF, 0x11, 0,    0, 0x84, 0xC0, 0x74,
                                                     0x0C, 0xC6, 0x81, 0xEF, 0x11, 0, 0,    0};
constexpr unsigned char kPopSignature[] = {0x8B, 0x81, 0xF0, 0x11, 0,    0,    0x8D, 0x91, 0xF0,
                                           0x11, 0,    0,    0x81, 0xC1, 0xF4, 0x11, 0,    0};
constexpr unsigned char kUISignature[] = {0x6A, 0xFF, 0x64, 0xA1, 0, 0, 0, 0, 0x68, 0xAD, 0x4E, 0x63, 0};
constexpr unsigned char kProjectSignature[] = {0xF6, 0x41, 0x44, 1,    0x74, 0x1D, 0xD9,
                                               0x41, 0x38, 0x8B, 0x44, 0x24, 8};
constexpr unsigned char kUnprojectSignature[] = {0xF6, 0x41, 0x44, 1, 0x74, 0x1D,
                                                 0x8B, 0x44, 0x24, 8, 0xD9, 0};
constexpr unsigned char kHudSignature[] = {0x81, 0xEC, 0x6C, 1,    0,    0, 0x53, 0x56,
                                           0x8B, 0xF1, 0x8A, 0x86, 0x10, 6, 0,    0};
constexpr unsigned char kWidgetSignature[] = {0x83, 0xEC, 0x3C, 0x53, 0x55, 0x56, 0x8B, 0xF1};
using Frustum = void(__thiscall*)(void*, float, float, float, int, int, float);
using Projection = void(__thiscall*)(void*, float, float, float, float, float, float, bool);
using CameraMode = void(__thiscall*)(void*);
using UpdateUI = void(__thiscall*)(void*);
using ProjectPoint = void(__thiscall*)(void*, float*, const float*);
using RenderUI = void(__thiscall*)(void*, void*, void*, const void*, const void*);
using DrawSprites = std::uintptr_t(__thiscall*)(void*, std::uintptr_t, const H2WristHud::Matrix*, const Vec3*,
                                                const Vec3*, std::uint32_t, std::uintptr_t);
using DrawCompassBackground = void(__thiscall*)(void*, std::uintptr_t, const H2WristHud::Matrix*, const Vec3*,
                                                const Vec3*, float, std::uintptr_t);
using DrawCompassFace = void(__thiscall*)(void*, void*, const H2WristHud::Matrix*, const Vec3*, const Vec3*,
                                          float);
using PlayHitAnimation = std::uintptr_t(__thiscall*)(void*, std::uintptr_t, unsigned);
Frustum originalFrustum = nullptr;
Projection originalProjection = nullptr;
UpdateUI originalUI = nullptr;
ProjectPoint originalProject = nullptr, originalUnproject = nullptr;
RenderUI originalHud = nullptr, originalWidget = nullptr;
NativeCamera::NativeMenuDraw optionsDraw = nullptr;
std::atomic<int> crosshairOverride{-1};
DrawSprites originalSprites = nullptr;
thread_local float menuSpriteScale = 1.f;
thread_local const H2MainMenuLayout::Placement* loadoutDraw = nullptr;
thread_local bool menuPanel = false, loadoutPanel = false;
DrawCompassBackground originalCompassBackground = nullptr;
DrawCompassFace originalCompassFace = nullptr;
std::uintptr_t compassBackgroundReturn = 0, compassFaceReturn = 0, compassFaceMethod = 0;
NativeCamera::NativePanelDraw originalStress = nullptr;
std::uintptr_t stressReturn = 0, stressMethod = 0;
PlayHitAnimation originalHitAnimation = nullptr;
using CarryPose = std::uintptr_t(__thiscall*)(void*, void*);
CarryPose originalCarryPose = nullptr;
std::uintptr_t carryPoseReturn = 0;
NativeCamera::Settings settings;
NativeCamera::Log logger = nullptr;
std::uintptr_t image = 0, rendererImage = 0, renderCamera = 0, ownedFirstPerson = 0;
H2RendererProfile::Build rendererBuild = H2RendererProfile::Build::Unknown;
std::uintptr_t RendererRva(std::uintptr_t legacy) {
    return H2RendererProfile::Rva(rendererBuild, legacy);
}
// A nested action pushes two entries into H2's five-slot mode stack: only
// the first three values of the original stack survive both pushes.
std::array<std::uint32_t, 3> ownedOriginalStack{};
bool ownedStackValid = false;
std::uint32_t observedMissionGeneration = 0;
std::uintptr_t visibilityCamera = 0;
std::atomic<bool> installed{false};
std::atomic<bool> hitAnimationHookInstalled{false};
std::atomic<std::uint64_t> hitAnimationSuppressions{0};
std::atomic<bool> nativeCrosshairReady{false};
std::atomic<std::uint64_t> nativeCrosshairDraws{0};
std::atomic<std::uint64_t> nativeCrosshairQueued{0}, nativeCrosshairGeometryRejected{0},
    nativeCrosshairQueueRejected{0};
std::atomic<std::uint64_t> nativeCrosshairHandQueued[2]{};
static_assert(sizeof(H2NativeCrosshair::Geometry) == 8, "native GEOMTEX header");
thread_local H2NativeCrosshair::Queue crosshairFrames;
std::atomic<std::uint64_t> calls{0}, applied{0}, projections{0}, clipUpdates{0}, fpRequests{0}, rejected{0};
std::atomic<std::uint64_t> nightvisionProjections{0};
std::atomic<std::uint64_t> nightvisionProjectionRejected{0}, nightvisionEyeProjections[2]{};
std::atomic<std::uint64_t> headAnchors{0};
std::atomic<std::uint64_t> headAnchorStandingFallbacks{0}, headAnchorMissing{0};
std::atomic<std::uint64_t> bodyRootFollowFrames{0}, bodyRootPairResets{0};
std::atomic<std::uint64_t> stableBodyAnchorFrames{0};
std::atomic<float> nativeEyeOffsetX{0}, nativeEyeOffsetZ{0};
std::atomic<std::uint64_t> bodyEyeCompensations{0};
std::atomic<float> bodyYawConsumed{0}, bodyYawError{0}, bodyYawRequest{0};
std::atomic<bool> bodyFacingValid{false};
std::atomic<float> bodyFacingYaw{0}, nativeViewYaw{0}, trackedViewYaw{0};
std::atomic<std::uint64_t> cameraReturnPops{0}, cameraReturnReacquisitions{0};
std::atomic<std::uint64_t> staleLeaseRecovered{0}, staleLeaseActionBlocked{0}, staleLeaseOperationBlocked{0},
    staleLeaseOwnershipBlocked{0};
std::atomic<std::uint64_t> cpuProjects{0}, cpuUnprojects{0};
std::atomic<std::uint64_t> hudLayouts{0}, hudWidgets{0};
thread_local std::uintptr_t hudCamera = 0;
constexpr unsigned nativeActionRows = (0x272a - 0x26ee) / 12;
constexpr unsigned actionBackground = nativeActionRows;
constexpr unsigned actionSelection = nativeActionRows + 1;
constexpr unsigned actionScrollUp = nativeActionRows + 2;
constexpr unsigned actionScrollDown = nativeActionRows + 3;
constexpr unsigned actionOther = nativeActionRows + 4;
struct HudSprite {
    H2WristHud::Matrix matrix{};
    Vec3 origin{}, velocity{};
    std::uintptr_t texture = 0, geometry = 0;
    std::uint32_t flags = 0;
    unsigned part = actionOther;
};
struct ActionSprites {
    std::uintptr_t display = 0;
    std::array<HudSprite, 96> draws{};
    std::array<H2WristHud::Rect, actionOther + 1> bounds{};
    unsigned count = 0, part = actionOther, selection = nativeActionRows;
    bool failed = false;
};
struct WristPass {
    H2WristHud::Panel panel = H2WristHud::Panel::Health;
    H2WristHud::Placement placement;
    void* renderer = nullptr;
    Vec3 anchor{};
    Vec3 widgetOrigin{}, widgetAnchor{};
    ActionSprites* actions = nullptr;
    ActionSprites* vitals = nullptr;
    bool active = false, owned = false, widgetPlaced = false;
};
struct RootHudPass {
    std::uintptr_t hud = 0, crosshair = 0;
    void* renderer = nullptr;
    WristPass health, ammunition, stress;
    std::uintptr_t compassFace = 0, stressWidget = 0;
    std::array<std::uintptr_t, 4> healthWidgets{};
    struct TextRun {
        std::array<std::uintptr_t, 4> layers{};
    };
    std::array<TextRun, 5> captions{};
    ActionSprites reading;
    float eyeMetres = 0.f;
    ActionSprites healthSprites, stressSprites;
    bool weaponCards = false, equipmentVisible = false, wristVitals = false;
};
thread_local H2WeaponHud::Overlay weaponOverlay;
thread_local struct WeaponHudPair {
    std::uint64_t pair = 0;
    std::uintptr_t player = 0;
    H2WeaponHud::Caption held[2];
    NativeWorldItems::PickupCaption pickup[2];
} weaponHudPair;
thread_local RootHudPass* hudPass = nullptr;
thread_local WristPass* wristPass = nullptr;
thread_local float widgetScale = 1.f;
std::atomic<std::uintptr_t> lastSource{0}, lastVtable{0}, lastRender{0}, lastPlayer{0};
std::atomic<unsigned> playerMode{0};
std::atomic<DWORD> gameplayTick{0};
std::atomic<std::uintptr_t> uiObject{0};
std::atomic<DWORD> uiTick{0};
SRWLOCK frameLock = SRWLOCK_INIT;
std::atomic<std::uint32_t> frameRevision{0};
NativeCamera::Frame frame;
NativeCamera::AnchorWitness anchorWitness;
struct GameplayView {
    std::uintptr_t player = 0;
    std::uint32_t recenter = 0;
    DWORD tick = 0;
    CameraPose pose{};
    float headRows[9]{};
} gameplayView;
bool published = false;
unsigned eye = 0;
std::uint64_t nextPair = 1;
struct Pair {
    bool valid = false;
    std::uintptr_t source = 0, player = 0;
    DWORD tick = 0;
    LONG recenter = 0;
    std::uint64_t id = 0;
    CameraPose center;
    VRBridge::Tracking tracking{};
    Vec3 bodyRoot{}, eyeWorld{};
    bool bodyRootValid = false, animatedEyes = false, stableEyes = false;
    float gaitHeight = 0.f;
} pair;
H2GaitAnchor::Filter gaitAnchor;
NativeHeadContact::Certificate peek;
Quat referenceOrientation;
Vec3 referencePosition;
bool referenceValid = false;
NativeBodyFollow::Engine bodyFollow;
H2ViewPolicy::ActionLifecycle actionLifecycle;
H2ViewPolicy::ActionEyes actionEyes;
H2ViewPolicy::StaleLeaseWatch staleLeaseWatch;
H2ViewPolicy::CompletedActionCamera completedActionCamera;
H2ViewPolicy::OperationObserver operationObserver;
H2ViewPolicy::ActionTracking actionTracking;
bool actionViewActive = false;
Basis gameplayBasis;
std::uintptr_t gameplayBasisPlayer = 0;
LONG referenceAck = 0;
std::uintptr_t referencePlayer = 0;

template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T got = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof(value), &got) &&
           got == sizeof(value);
}
// A base one-hand reload does not own the camera or the other held firearm.
// Validate from native ownership alone: depending on solved/tracked targets
// here would make resuming those targets impossible after an action suspend.
unsigned CameraAction(std::uintptr_t player, unsigned mode, unsigned action) {
    if (mode != 1 || action != 1)
        return action;
    const auto read = [](auto at, auto& value) { return Read(at, value); };
    // A transient action level can outlive its native queued operation.
    // Ordinary first-person locomotion keeps its tracked hands in that gap.
    if (H2ViewPolicy::StaleLocomotionAction(image, player, read))
        return 0;
    H2AnimationState::Ownership ownership;
    H2HandLayout::Hand hands[2];
    if (!H2AnimationState::Capture(image, player, read, ownership) ||
        !H2HandLayout::ReadHand(image, player, 0, read, hands[0]) ||
        !H2HandLayout::ReadHand(image, player, 1, read, hands[1]) || !NativeGrip::IsFirearmOwned(player, 0) ||
        !NativeGrip::IsFirearmOwned(player, 1))
        return action;
    const bool independent =
        H2AnimationState::IndependentLeftReload(ownership, hands[0].active, hands[0].reference,
                                                hands[1].active, hands[1].reference, true) ||
        H2AnimationState::IndependentRightReload(ownership, hands[0].active, hands[0].reference,
                                                 hands[1].active, hands[1].reference, true);
    if (!independent)
        return action;
    H2AnimationState::Ownership checked;
    H2HandLayout::Hand current[2];
    if (!H2AnimationState::Capture(image, player, read, checked) || checked.hands != ownership.hands ||
        checked.kind != ownership.kind || checked.dualReload != ownership.dualReload)
        return action;
    for (unsigned side = 0; side < 2; ++side)
        if (!H2HandLayout::ReadHand(image, player, side, read, current[side]) || !current[side].active ||
            current[side].reference != hands[side].reference)
            return action;
    unsigned checkedMode = 0;
    std::uint8_t checkedAction = 0;
    if (!Read(player + 0x11f0, checkedMode) || checkedMode != mode || !Read(player + 0x11e0, checkedAction) ||
        checkedAction != action)
        return action;
    return 0;
}
bool Matching(std::uintptr_t at, const unsigned char* signature, std::size_t count) {
    unsigned char bytes[64]{};
    SIZE_T got = 0;
    if (!at || count > sizeof(bytes) ||
        !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), bytes, count, &got) ||
        got != count)
        return false;
    return H2ExeProfile::MatchesAt(image, at, bytes, signature, count);
}
void WriteLog(const char* message) {
    if (logger)
        logger(message);
}
// The idle upper-body selector returns zero for a neutral stance. Only
// this caller tests for zero before submitting the carry pose. The actual
// anesthetic interaction uses a separate operation and clip.
std::uintptr_t TrackedCarryPose(std::uintptr_t player, std::uintptr_t clip, std::uintptr_t caller) {
    if (!clip || caller != carryPoseReturn || !player || player != lastPlayer.load() || !settings.enabled ||
        !VRBridge::Ready())
        return clip;
    std::uintptr_t hold = 0;
    return Read(player + 0xe18, hold) && clip == hold ? 0 : clip;
}
std::uintptr_t __fastcall CarryPoseHook(void* self, void*, void* options) {
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    return TrackedCarryPose(reinterpret_cast<std::uintptr_t>(self), originalCarryPose(self, options), caller);
}
bool InstallCarryPose() {
    constexpr unsigned char entry[] = {0x51, 0x53, 0x55, 0x8b, 0xd9, 0x8b, 0x83, 0x40,
                                       4,    0,    0,    0xf6, 0xc4, 0x10, 0x56, 0x57};
    constexpr unsigned char idle[] = {0xff, 0x90, 0xc4, 5, 0, 0, 0x85, 0xc0, 0x74, 0x21, 0xdb, 0x40, 0x5c};
    const auto select = image + H2ExeProfile::Rva(0x11eaf0);
    const auto call = image + H2ExeProfile::Rva(0x5ec46);
    std::uintptr_t method = 0;
    if (!Matching(select, entry, sizeof entry) || !Matching(call, idle, sizeof idle) ||
        !Read(image + H2ExeProfile::Rva(kPlayerVtableRva) + 0x5c4, method) || method != select)
        return false;
    carryPoseReturn = call + 6;
    auto* target = reinterpret_cast<void*>(select);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&CarryPoseHook),
                      reinterpret_cast<void**>(&originalCarryPose)) != MH_OK)
        return false;
    if (MH_EnableHook(target) == MH_OK)
        return true;
    MH_RemoveHook(target);
    originalCarryPose = nullptr;
    return false;
}
std::uintptr_t __fastcall HitAnimationHook(void* self, void*, std::uintptr_t clip, unsigned flags) {
    const auto player = reinterpret_cast<std::uintptr_t>(self);
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    std::uintptr_t vt = 0, hitClip = 0;
    unsigned mode = 0;
    const bool valid = Read(player, vt) && vt == image + H2ExeProfile::Rva(kPlayerVtableRva) &&
                       Read(player + 0x11F0, mode) && Read(player + 0x209, hitClip);
    if (H2ViewPolicy::SuppressHitAnimation(valid, player == lastPlayer.load(),
                                           settings.enabled && VRBridge::Requested() && VRBridge::Ready() &&
                                               NativeCamera::InputContext() == VRIPC::kInputGame,
                                           mode, caller == image + H2ExeProfile::Rva(0x11AEAA),
                                           flags == 1 && clip && clip == hitClip)) {
        ++hitAnimationSuppressions;
        return 0;
    }
    return originalHitAnimation(self, clip, flags);
}
// OperateOnTarget inserts an operation into this native player queue before
// pushing mode3 without setting the action byte. A nonempty or unfamiliar
// queue is never treated as proof that the operation has ended.
bool EmptyPlayerOperations(std::uintptr_t player) {
    // 070830 moves the front operation out of the queue into the active
    // controller at player+1F5; the empty queue alone is insufficient.
    return H2ViewPolicy::OperationsEmpty(image, player, [](auto at, auto& value) { return Read(at, value); });
}
bool HealthyPlayer(std::uintptr_t player) {
    const auto ui = uiObject.load();
    std::uintptr_t vt = 0, uiPlayer = 0, hud = 0, hudVt = 0;
    int health = 0;
    return GetTickCount() - uiTick.load() < 500 && Read(ui, vt) &&
           vt == image + H2ExeProfile::Rva(0x25AB00) && Read(ui + 0x14C, uiPlayer) && uiPlayer == player &&
           Read(ui + 0xC28, hud) && Read(hud, hudVt) && hudVt == image + H2ExeProfile::Rva(0x25D340) &&
           Read(hud + 0x671, health) && health > 0 && health <= 100;
}
void TraceCameraLease(std::uintptr_t player, std::uint8_t action, std::uint8_t forced,
                      const std::array<std::uint32_t, 5>& stack, bool exact, bool observed) {
    struct Trace {
        std::uintptr_t player = 0, owner = 0;
        std::array<std::uint32_t, 5> stack{};
        std::array<std::uint32_t, 3> original{};
        unsigned action = 0, forced = 0;
        bool valid = false, ownedValid = false, exact = false, observed = false;
    };
    static Trace previous;
    Trace current;
    current.player = player;
    current.owner = ownedFirstPerson;
    current.stack = stack;
    current.original = ownedOriginalStack;
    current.action = action;
    current.forced = forced;
    current.ownedValid = ownedStackValid;
    current.exact = exact;
    current.observed = observed;
    current.valid = true;
    if (previous.valid && previous.player == current.player && previous.owner == current.owner &&
        previous.stack == current.stack && previous.original == current.original &&
        previous.action == current.action && previous.forced == current.forced &&
        previous.ownedValid == current.ownedValid && previous.exact == current.exact &&
        previous.observed == current.observed)
        return;
    previous = current;
    char message[320];
    std::snprintf(message, sizeof(message),
                  "H2 camera lease: player=%08x owner=%08x valid=%u action=%u forced=%u "
                  "stack=[%u,%u,%u,%u,%u] original=[%u,%u,%u] exact=%u observed=%u",
                  static_cast<unsigned>(player), static_cast<unsigned>(ownedFirstPerson),
                  unsigned(ownedStackValid), unsigned(action), unsigned(forced), stack[0], stack[1], stack[2],
                  stack[3], stack[4], ownedOriginalStack[0], ownedOriginalStack[1], ownedOriginalStack[2],
                  unsigned(exact), unsigned(observed));
    WriteLog(message);
}
void Save(const NativeCamera::Frame& value, const NativeCamera::AnchorWitness* witness = nullptr) {
    AcquireSRWLockExclusive(&frameLock);
    frame = value;
    if (witness)
        anchorWitness = *witness;
    frameRevision.fetch_add(1, std::memory_order_release);
    ReleaseSRWLockExclusive(&frameLock);
}
void SaveGameplayView(std::uintptr_t player, std::uint32_t recenter, DWORD tick, const CameraPose& pose,
                      Quat head) {
    Quat normalized;
    if (!player || !ValidatePose(pose) || !NormalizeQuaternion(head, normalized))
        return;
    GameplayView next;
    next.player = player;
    next.recenter = recenter;
    next.tick = tick;
    next.pose = pose;
    const float q[] = {normalized.x, normalized.y, normalized.z, normalized.w};
    Hands::RotationFromQuat(q, next.headRows);
    AcquireSRWLockExclusive(&frameLock);
    gameplayView = next;
    ReleaseSRWLockExclusive(&frameLock);
}
bool Level(CameraPose& pose) {
    const float length = std::hypot(pose.basis.forward.x, pose.basis.forward.z);
    if (!std::isfinite(length) || length < .01f)
        return false;
    pose.basis.forward = {pose.basis.forward.x / length, 0, pose.basis.forward.z / length};
    pose.basis.up = {0, 1, 0};
    pose.basis.right = Cross(pose.basis.up, pose.basis.forward);
    return ValidatePose(pose);
}
void ReleaseOwned(std::uintptr_t player) {
    if (ownedFirstPerson == player) {
        std::uint8_t forced = 0, action = 0;
        unsigned mode = 0;
        std::array<std::uint32_t, 3> below{};
        if (!Read(player + 0x11EF, forced) || !Read(player + 0x11E0, action) || !Read(player + 0x11F0, mode))
            return;
        // Native actions can temporarily own a different mode above ours.
        // Never pop it while it is active, even on a menu/cinematic boundary.
        if (action || mode != 1)
            return;
        const bool exact = ownedStackValid && Read(player + 0x11F4, below) && below == ownedOriginalStack;
        if (!exact) {
            ownedFirstPerson = 0;
            ownedStackValid = false;
            return;
        }
        if (forced)
            reinterpret_cast<CameraMode>(image +
                                         H2ExeProfile::Rva(kReleaseRva))(reinterpret_cast<void*>(player));
        else {
            // Native action exit clears the shared 11EF flag while exposing
            // our still-pushed mode1. Pop it only if the surviving original
            // pre-acquisition stack is unchanged, then emit the same native
            // release event as the ordinary mod-owned FP release.
            reinterpret_cast<CameraMode>(image + H2ExeProfile::Rva(kPopRva))(reinterpret_cast<void*>(player));
            reinterpret_cast<CameraMode>(image +
                                         H2ExeProfile::Rva(kReleaseRva))(reinterpret_cast<void*>(player));
        }
        ownedFirstPerson = 0;
        ownedStackValid = false;
    }
}
void __fastcall UIHook(void* self, void*) {
    // Inventory consumes cached input handles inside this update, before
    // NativeUI::Update publishes its resulting state.
    NativeUI::BeginInventoryUpdate(reinterpret_cast<std::uintptr_t>(self));
    originalUI(self);
    std::uintptr_t vt = 0;
    if (Read(reinterpret_cast<std::uintptr_t>(self), vt) && vt == image + H2ExeProfile::Rva(0x25AB00)) {
        uiObject = reinterpret_cast<std::uintptr_t>(self);
        uiTick = GetTickCount();
        std::uintptr_t player = 0;
        if (NativeCamera::CinematicActive() && Read(reinterpret_cast<std::uintptr_t>(self) + 0x14C, player))
            ReleaseOwned(player);
        NativeUI::Update(reinterpret_cast<std::uintptr_t>(self));
    }
}
bool EyeCamera(void* camera, NativeCamera::Frame& current) {
    // D3D NVG uses its authored CPU layout; align its GPU lens exactly once.
    if (!settings.openGlReplay && H2NightvisionPass::Active())
        return false;
    current = NativeCamera::CurrentFrame();
    unsigned flags = 0;
    const auto at = reinterpret_cast<std::uintptr_t>(camera);
    if (at == hudCamera)
        return false; // scoped HUD scalars describe inset rays
    if (!Read(at + 0x44, flags) || (flags & 1))
        return false;
    if (current.cameraApplied && at == renderCamera)
        return true;
    // H2 also prepares screen-space geometry before MainCameraControl updates
    // this frame's pose. Its unprojection must already describe the next eye,
    // rather than reusing the prior culling cache (or the other eye's FOV).
    if (at != lastRender.load() || !H2ViewPolicy::TrackedPlayerCamera(playerMode.load()) ||
        !VRBridge::Ready() || NativeCamera::MenuActive() || GetTickCount() - gameplayTick.load() > 250)
        return false;
    float offset[3];
    current.eye = eye;
    if (!VRBridge::EyeConfig(eye, offset, current.fov))
        return false;
    for (float& side : current.fov)
        side *= settings.renderFovScale;
    return true;
}
void __fastcall ProjectHook(void* camera, void*, float* output, const float* input) {
    NativeCamera::Frame current;
    if (output && input && EyeCamera(camera, current) &&
        H2CameraMath::ProjectPoint(current.fov, input, output)) {
        ++cpuProjects;
        return;
    }
    originalProject(camera, output, input);
}
void __fastcall UnprojectHook(void* camera, void*, float* output, const float* input) {
    NativeCamera::Frame current;
    // H2 leaves output.z initialized by the caller; it is the requested depth.
    // UI unprojection must use rendered FOV, independently of culling margins.
    if (output && input && EyeCamera(camera, current) &&
        H2CameraMath::UnprojectPoint(current.fov, input, output)) {
        ++cpuUnprojects;
        return;
    }
    originalUnproject(camera, output, input);
}
WristPass MakeWristPass(H2WristHud::Panel panel, void* renderer, void* camera,
                        const NativeCamera::Frame& frame, const NativeHands::VisualTargets& hands) {
    WristPass pass;
    std::uintptr_t table = 0, method = 0;
    const unsigned side = H2WristHud::Hand(panel);
    const auto context = NativeCamera::InputContext();
    if (!settings.nativeWristHud || !originalSprites || !frame.cameraApplied ||
        frame.renderCamera != reinterpret_cast<std::uintptr_t>(camera) ||
        (context != VRIPC::kInputGame && (context != VRIPC::kInputInventory || !NativeInventory::Active())) ||
        !Read(reinterpret_cast<std::uintptr_t>(renderer), table) || !Read(table + 0x17C, method) ||
        method != rendererImage + RendererRva(settings.openGlReplay ? 0xE420 : 0x13720))
        return pass;
    pass.panel = panel;
    pass.renderer = renderer;
    pass.owned = true;
    if (!hands.active[side] || hands.player != lastPlayer.load() || hands.stereoPair != frame.pair ||
        !H2WristHud::Anchor(panel, frame.eyePose, hands.pose[side], frame.fov, settings.unitsPerMetre,
                            pass.anchor))
        return pass;
    pass.active = true;
    return pass;
}
H2WristHud::Rect SpriteBounds(const HudSprite& draw) {
    H2NativeCrosshair::Geometry geometry;
    std::array<H2NativeCrosshair::Sprite, 384> sprites;
    SIZE_T bytes = 0;
    if (!Read(draw.geometry, geometry) || !geometry.vertices || !geometry.count ||
        geometry.count > sprites.size() ||
        !ReadProcessMemory(GetCurrentProcess(), geometry.vertices, sprites.data(),
                           geometry.count * sizeof(sprites[0]), &bytes) ||
        bytes != geometry.count * sizeof(sprites[0]))
        return {};
    H2WristHud::Rect total;
    for (unsigned i = 0; i < geometry.count; ++i) {
        const auto* v = sprites[i].values;
        total.Include(H2WristHud::Billboard(draw.matrix, draw.origin, {v[0], v[1], v[2]}, v[7], v[8]));
    }
    return total;
}
void ReplayOriginal(void* renderer, ActionSprites& capture) {
    for (unsigned i = 0; i < capture.count; ++i) {
        const auto& d = capture.draws[i];
        originalSprites(renderer, d.texture, &d.matrix, &d.origin, &d.velocity, d.flags, d.geometry);
    }
    capture.count = 0;
}
void PaintActionPart(void* renderer, const ActionSprites& capture, unsigned part, H2WristHud::Rect target,
                     float depth) {
    for (unsigned i = 0; i < capture.count; ++i) {
        const auto& d = capture.draws[i];
        if (d.part != part)
            continue;
        H2WristHud::Matrix matrix;
        Vec3 position;
        if (H2WristHud::FitBillboards(d.matrix, d.origin, capture.bounds[part], target, depth, matrix,
                                      position))
            originalSprites(renderer, d.texture, &matrix, &position, &d.velocity, d.flags, d.geometry);
    }
}
void PaintActionPanel(const WristPass& pass, ActionSprites& capture, const NativeCamera::Frame& frame) {
    if (capture.failed)
        return; // the original draw calls have already been replayed
    const auto edge = pass.anchor;
    float width = 0.f, height = 0.f;
    unsigned rows = 0;
    while (rows < nativeActionRows && capture.bounds[rows].Size()) {
        width = std::max(width, capture.bounds[rows].Width());
        height = std::max(height, capture.bounds[rows].Height());
        ++rows;
    }
    H2WristHud::ActionLayout layout;
    if (!rows || !capture.bounds[actionBackground].Size() ||
        !layout.Configure(edge, frame.fov, height, width))
        return;
    if (hudPass && hudPass->weaponCards) {
        H2WeaponHud::Caption action;
        action.name[0] = 'Y';
        const Vec3 badge{edge.x - H2WristHud::ButtonOffset * edge.z, edge.y, edge.z};
        weaponOverlay.Queue(frame.pair, frame.eye, H2WeaponHud::Overlay::ActionButton, badge, frame.fov,
                            action, hudPass->hud);
    }
    for (unsigned i = 0; i < rows; ++i) {
        const auto strip = layout.Strip(edge, i);
        const unsigned background =
            NativeUI::ActionsExpanded() && i == capture.selection && capture.bounds[actionSelection].Size()
                ? actionSelection
                : actionBackground;
        const float depth = edge.z * 1.002f;
        const auto placed = H2WristHud::Rect::Centered(strip.MidX() * 1.002f, strip.MidY() * 1.002f,
                                                       strip.Width() * 1.002f, strip.Height() * 1.002f);
        PaintActionPart(pass.renderer, capture, background, placed, depth);
        PaintActionPart(pass.renderer, capture, i, layout.Caption(strip, capture.bounds[i]), edge.z);
    }
    for (unsigned part : {actionScrollUp, actionScrollDown}) {
        const auto& arrow = capture.bounds[part];
        if (!arrow.Size())
            continue;
        const bool above = arrow.MidY() > capture.bounds[0].MidY();
        const float x = edge.x + layout.width * .5f;
        const float y = edge.y + (above ? .85f : -static_cast<float>(rows) + .15f) * layout.height;
        const float w = .018f * edge.z;
        PaintActionPart(pass.renderer, capture, part,
                        H2WristHud::Rect::Centered(x, y, w, w * arrow.Height() / arrow.Width()), edge.z);
    }
}
void ReadCaptions(RootHudPass& pass, const NativeCamera::Frame& frame) {
    float offset[3]{}, fov[4]{};
    if (!settings.openGlReplay && VRBridge::EyeConfig(frame.eye, offset, fov))
        pass.eyeMetres = offset[0];
    // Both builds keep the subtitle and its border on the HUD. The four
    // notification records have independent icon, text and outline widgets.
    Read(pass.hud + 0x6bd, pass.captions[0].layers[0]);
    Read(pass.hud + 0x6c1, pass.captions[0].layers[1]);
    std::uintptr_t info = 0, table = 0;
    if (!Read(pass.hud + 0x6c9, info) || !Read(info, table) ||
        table != image + (H2ExeProfile::IsSteam() ? 0x258d08u : 0x25ad60u))
        return;
    for (unsigned row = 0; row < 4; ++row)
        Read(info + 0x7e + row * 0x18, pass.captions[1 + row].layers);
}
bool CaptureCaption(RootHudPass& pass, HudSprite sprite) {
    auto& capture = pass.reading;
    if (capture.failed)
        return false;
    // The scrollable message body can own a different page list than
    // its prefix. Prefer the enclosing widget, including nested glyphs.
    const auto append = [&](unsigned row) {
        if (capture.count == capture.draws.size()) {
            ReplayOriginal(pass.renderer, capture);
            capture.failed = true;
            return false;
        }
        sprite.part = row;
        capture.draws[capture.count++] = sprite;
        capture.bounds[row].Include(SpriteBounds(sprite));
        return true;
    };
    if (capture.part < pass.captions.size())
        return append(capture.part);
    for (unsigned i = 0; i < pass.captions.size(); ++i) {
        for (auto widget : pass.captions[i].layers) {
            // The native widget submits geometry from +0x40 and textures
            // from +0x3c. The two allocations need not be adjacent, in
            // particular for the multiline message and its dark outline.
            struct Pages {
                unsigned count;
                std::uintptr_t textures, geometry;
            } pages{};
            if (!widget || !Read(widget + 0x38, pages) ||
                !H2WristHud::OwnsPageSprite(pages.geometry, pages.count, sprite.geometry))
                continue;
            return append(i);
        }
    }
    return false;
}
void PaintCaptions(RootHudPass& pass) {
    const auto& capture = pass.reading;
    if (!capture.count)
        return;
    // Each notification is a prefix, message and outlines. Use one transform
    // for their combined bounds and keep the original layer submission order.
    std::array<H2WristHud::Rect, 5> target{};
    for (unsigned j = 0; j < capture.count; ++j) {
        const auto& d = capture.draws[j];
        const unsigned i = d.part;
        if (!target[i].Size()) {
            unsigned row = 0;
            if (i)
                for (unsigned k = 1; k < target.size(); ++k)
                    if (capture.bounds[k].Size() && capture.bounds[k].MidY() > capture.bounds[i].MidY())
                        ++row;
            target[i] = H2WristHud::ReadingPanel(capture.bounds[i], d.origin.z, pass.eyeMetres, i == 0, row);
        }
        H2WristHud::Matrix matrix;
        Vec3 position;
        // Every visible layer belongs to the relocated row. An empty or
        // invalid native row must not leave an isolated outline on the HUD.
        if (H2WristHud::FitBillboards(d.matrix, d.origin, capture.bounds[i], target[i], d.origin.z, matrix,
                                      position))
            originalSprites(pass.renderer, d.texture, &matrix, &position, &d.velocity, d.flags, d.geometry);
    }
}
std::uintptr_t __fastcall SpriteHook(void* renderer, void*, std::uintptr_t texture,
                                     const H2WristHud::Matrix* matrix, const Vec3* origin,
                                     const Vec3* velocity, std::uint32_t flags, std::uintptr_t geometry) {
    if (matrix && origin && loadoutDraw) {
        // Font and nine-slice borders have different pivots. Map the
        // composed sprite origins and their pixel axes, preserving depth.
        const auto map = *loadoutDraw;
        auto scaled = *matrix;
        auto moved = *origin;
        moved.x = origin->x * map.scale + map.dx * scaled[2].x;
        moved.y = origin->y * map.scale - map.dy * scaled[1].y;
        scaled[1] = Scale(scaled[1], map.scale);
        scaled[2] = Scale(scaled[2], map.scale);
        return originalSprites(renderer, texture, &scaled, &moved, velocity, flags, geometry);
    }
    if (matrix && menuSpriteScale != 1.f) {
        auto scaled = *matrix;
        scaled[1] = Scale(scaled[1], menuSpriteScale);
        return originalSprites(renderer, texture, &scaled, origin, velocity, flags, geometry);
    }
    auto* pass = wristPass;
    if (!pass && hudPass && renderer == hudPass->renderer && matrix && origin && velocity && geometry &&
        CaptureCaption(*hudPass, {*matrix, *origin, *velocity, texture, geometry, flags, 0}))
        return 1;
    if (hudPass && renderer == hudPass->renderer &&
        reinterpret_cast<std::uintptr_t>(matrix) == hudPass->hud + 0x5D1) {
        if (geometry && geometry == hudPass->crosshair)
            return 0;
        if (hudPass->weaponCards || (hudPass->ammunition.owned && !hudPass->equipmentVisible))
            return 0;
        pass = &hudPass->ammunition;
    }
    if (pass && (pass->actions || pass->vitals) && renderer == pass->renderer) {
        auto& capture = *(pass->actions ? pass->actions : pass->vitals);
        if (!capture.failed && matrix && origin && velocity && geometry &&
            capture.count < capture.draws.size()) {
            auto& entry = capture.draws[capture.count++];
            entry = {*matrix, *origin, *velocity, texture, geometry, flags, capture.part};
            capture.bounds[capture.part].Include(SpriteBounds(entry));
            return 1; // Native WidgetDraw does not use the queue handle.
        }
        if (pass->panel == H2WristHud::Panel::Stress)
            return 0;
        if (!capture.failed)
            ReplayOriginal(renderer, capture);
        capture.failed = true;
        return originalSprites(renderer, texture, matrix, origin, velocity, flags, geometry);
    }
    H2WristHud::Matrix adjusted;
    Vec3 position;
    if (pass && pass->active && renderer == pass->renderer && matrix && origin &&
        pass->placement.Apply(*matrix, *origin, pass->anchor, settings.unitsPerMetre, pass->panel, adjusted,
                              position)) {
        // Both renderer wrappers copy the supplied matrix and position into
        // their native draw entry. Only the immutable sprite list is deferred.
        return originalSprites(renderer, texture, &adjusted, &position, velocity, flags, geometry);
    }
    if (matrix && widgetScale != 1.f) {
        for (unsigned row = 0; row < adjusted.size(); ++row)
            adjusted[row] = Scale((*matrix)[row], widgetScale);
        return originalSprites(renderer, texture, &adjusted, origin, velocity, flags, geometry);
    }
    return originalSprites(renderer, texture, matrix, origin, velocity, flags, geometry);
}
void __fastcall CompassBackgroundHook(void* renderer, void*, std::uintptr_t texture,
                                      const H2WristHud::Matrix* basis, const Vec3* position,
                                      const Vec3* velocity, float depth, std::uintptr_t geometry) {
    if (hudPass && renderer == hudPass->renderer &&
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) == compassBackgroundReturn)
        return;
    originalCompassBackground(renderer, texture, basis, position, velocity, depth, geometry);
}
void __fastcall CompassFaceHook(void* self, void*, void* renderer, const H2WristHud::Matrix* basis,
                                const Vec3* position, const Vec3* velocity, float depth) {
    if (hudPass && hudPass->compassFace == reinterpret_cast<std::uintptr_t>(self) &&
        renderer == hudPass->renderer &&
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) == compassFaceReturn)
        return;
    originalCompassFace(self, renderer, basis, position, velocity, depth);
}
void AttachCompass(RootHudPass& pass) {
    if (!compassFaceReturn)
        return;
    if (!originalCompassBackground) {
        std::uintptr_t table = 0, method = 0;
        MEMORY_BASIC_INFORMATION region{};
        if (Read(reinterpret_cast<std::uintptr_t>(pass.renderer), table) && Read(table + 0x180, method) &&
            VirtualQuery(reinterpret_cast<void*>(method), &region, sizeof(region)) &&
            reinterpret_cast<std::uintptr_t>(region.AllocationBase) == rendererImage &&
            (region.Protect &
             (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
            auto* target = reinterpret_cast<void*>(method);
            if (MH_CreateHook(target, reinterpret_cast<void*>(&CompassBackgroundHook),
                              reinterpret_cast<void**>(&originalCompassBackground)) == MH_OK &&
                MH_EnableHook(target) != MH_OK) {
                MH_RemoveHook(target);
                originalCompassBackground = nullptr;
            }
        }
    }
    std::uintptr_t system = 0, db = 0, locator = 0, table = 0, method = 0;
    std::uint32_t reference = 0;
    if (!Read(image + H2ExeProfile::Rva(0x2A8C64), system) || !Read(system + 0x98, db) ||
        !Read(db + 4, locator) || !locator || !Read(pass.hud + 0x6A9, reference) || !reference)
        return;
    using Resolve = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
    const auto resolve = reinterpret_cast<Resolve>(image + H2ExeProfile::Rva(0x24330));
    const auto face = resolve(reinterpret_cast<void*>(db), reference);
    if (!Read(face, table) || !Read(table + 0x208, method) || method < image + H2ExeProfile::CodeBeginRva() ||
        method >= image + H2ExeProfile::CodeEndRva())
        return;
    if (!compassFaceMethod) {
        auto* target = reinterpret_cast<void*>(method);
        if (MH_CreateHook(target, reinterpret_cast<void*>(&CompassFaceHook),
                          reinterpret_cast<void**>(&originalCompassFace)) != MH_OK)
            return;
        if (MH_EnableHook(target) != MH_OK) {
            MH_RemoveHook(target);
            return;
        }
        compassFaceMethod = method;
    }
    if (method == compassFaceMethod)
        pass.compassFace = face;
}
void __fastcall StressHook(void* self, void*, void* renderer, void* camera, const void* basis,
                           const void* position) {
    auto* previous = wristPass;
    if (hudPass && hudPass->stressWidget == reinterpret_cast<std::uintptr_t>(self) &&
        renderer == hudPass->renderer && hudPass->wristVitals &&
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) == stressReturn) {
        if (!hudPass->stress.active)
            return;
        wristPass = &hudPass->stress;
    }
    originalStress(self, renderer, camera, basis, position);
    wristPass = previous;
}
void AttachStress(RootHudPass& pass) {
    if (!pass.wristVitals || !stressReturn)
        return;
    std::uintptr_t widget = 0, table = 0, method = 0;
    if (!Read(pass.hud + 0x689, widget) || !Read(widget, table) || !Read(table + 0xC4, method) ||
        method < image + H2ExeProfile::CodeBeginRva() || method >= image + H2ExeProfile::CodeEndRva())
        return;
    if (!stressMethod) {
        auto* target = reinterpret_cast<void*>(method);
        if (MH_CreateHook(target, reinterpret_cast<void*>(&StressHook),
                          reinterpret_cast<void**>(&originalStress)) != MH_OK)
            return;
        if (MH_EnableHook(target) != MH_OK) {
            MH_RemoveHook(target);
            return;
        }
        stressMethod = method;
    }
    if (method == stressMethod)
        pass.stressWidget = widget;
}
bool WristWidgetPosition(WristPass& pass, const void* position, Vec3& result) {
    Vec3 incoming;
    if (!Read(reinterpret_cast<std::uintptr_t>(position), incoming) || !Finite(incoming))
        return false;
    if (!pass.widgetPlaced) {
        std::uintptr_t system = 0;
        int width = 0, height = 0;
        float screen[2]{};
        const auto frame = NativeCamera::CurrentFrame();
        const float ray[]{pass.anchor.x, pass.anchor.y, pass.anchor.z};
        if (!H2CameraMath::ProjectPoint(frame.fov, ray, screen) ||
            !Read(image + H2ExeProfile::Rva(0x2A8C64), system) || !Read(system + 0x64, width) ||
            !Read(system + 0x68, height) || width < 64 || height < 64)
            return false;
        pass.widgetOrigin = incoming;
        pass.widgetAnchor = {(screen[0] + .5f) * width, (screen[1] + .5f) * height, incoming.z};
        pass.widgetPlaced = true;
    }
    result = Add(pass.widgetAnchor, Subtract(incoming, pass.widgetOrigin));
    return true;
}
using MenuGroup = H2MainMenuLayout::Group;
using ButtonTest = void(__thiscall*)(void*, void*, const Vec3*, const void*);
ButtonTest listTest = nullptr, navigationTest = nullptr;
bool loadoutLayoutReady = false;
thread_local bool previousLoadout = false;

MenuGroup MenuNodeGroup(std::uintptr_t node) {
    std::uintptr_t owner = 0, name = 0;
    std::array<char, 40> label{};
    // Scroll arrows are one level deeper than the list's text and background.
    for (unsigned depth = 0; node && depth < 2; ++depth) {
        if (!Read(node + 0x54, owner) || !owner || !Read(owner + 4, name) || !name || !Read(name, label) ||
            !std::memchr(label.data(), 0, label.size()))
            break;
        const auto group = H2MainMenuLayout::Control(label.data());
        if (group != MenuGroup::Arrow)
            return group;
        if (!Read(node + 0x50, node))
            break;
    }
    return MenuGroup::Other;
}
bool HasLoadoutRows(std::uintptr_t node) {
    // Navigation is painted before the columns. Check its siblings even
    // on the very first frame, as Back and Continue exist in other scenes.
    for (unsigned step = 0; step < 6 && Read(node + 0x60, node) && node; ++step)
        if (MenuNodeGroup(node) == MenuGroup::Available)
            return true;
    return false;
}
MenuGroup ObserveMenuWidget(std::uintptr_t widget) {
    std::uintptr_t node = 0;
    if (!Read(widget + 8, node))
        return MenuGroup::Other;
    MenuGroup group = MenuGroup::Other;
    for (unsigned depth = 0; depth < (menuPanel ? 2u : 12u) && node; ++depth) {
        if (depth == 1) {
            group = MenuNodeGroup(node);
            if (!loadoutPanel &&
                (group == MenuGroup::Pointer || (group == MenuGroup::Navigation && !HasLoadoutRows(node))))
                group = MenuGroup::Other;
        }
        if (!menuPanel) {
            std::uintptr_t owner = 0, name = 0;
            std::array<char, 40> label{};
            if (Read(node + 0x54, owner) && owner && Read(owner + 4, name) && name && Read(name, label) &&
                std::memchr(label.data(), 0, label.size()) &&
                (!lstrcmpiA(label.data(), "AllLevels/MenuSetupMain.zip") ||
                 !lstrcmpiA(label.data(), "AllLevels/MenuSetup.zip")))
                menuPanel = true;
        }
        if (!Read(node + 0x50, node))
            break;
    }
    if (!menuPanel)
        return MenuGroup::Other;
    if (group != MenuGroup::Other)
        loadoutPanel = true;
    return group;
}
H2MainMenuLayout::Placement MenuPlacement(MenuGroup group, const void* position = nullptr) {
    std::uintptr_t system = 0;
    int width = 0, height = 0;
    if (!Read(image + H2ExeProfile::Rva(0x2A8C64), system) || !system || !Read(system + 0x64, width) ||
        !Read(system + 0x68, height))
        return {};
    Vec3 cursor{};
    if (group == MenuGroup::Pointer && !Read(reinterpret_cast<std::uintptr_t>(position), cursor))
        return {};
    return H2MainMenuLayout::Place(group, float(width), float(height), cursor.x, cursor.y);
}
// Stock hit tests take the negated, centered cursor relative to Buttons.
// Invert the draw transform only for the leaf control being tested.
template <bool navigation>
void __fastcall LoadoutHit(void* self, void*, void* result, const Vec3* delta, const void* basis) {
    const auto test = navigation ? navigationTest : listTest;
    if ((loadoutPanel || previousLoadout) && loadoutLayoutReady && delta && VRBridge::Ready()) {
        const auto owner = reinterpret_cast<std::uintptr_t>(self) - (navigation ? 0xb4 : 0);
        std::uintptr_t node = 0;
        if (Read(owner + 8, node)) {
            const auto group = MenuNodeGroup(node);
            if (navigation ? group == MenuGroup::Navigation
                           : (group == MenuGroup::Available || group == MenuGroup::Equipped)) {
                const auto map = MenuPlacement(group);
                const Vec3 local{-map.LocalX(-delta->x), -map.LocalY(-delta->y), delta->z};
                test(self, result, &local, basis);
                return;
            }
        }
    }
    test(self, result, delta, basis);
}
bool InstallLoadoutLayout() {
    constexpr unsigned char list[] = {0x83, 0xec, 0x38, 0x53, 0x56, 0x8b, 0xf1,
                                      0x8b, 0x46, 8,    0x83, 0xc0, 0x24};
    constexpr unsigned char button[] = {0x83, 0xec, 0x60, 0x53, 0x56, 0x8b, 0xf1, 0x8b,
                                        6,    0x57, 0xff, 0x10, 0x8b, 0x48, 8};
    const auto rows = image + H2ExeProfile::Rva(0xb91e0);
    const auto bar = image + H2ExeProfile::Rva(0x1340a0);
    if (!originalSprites || !Matching(rows, list, sizeof list) || !Matching(bar, button, sizeof button))
        return false;
    auto* first = reinterpret_cast<void*>(rows);
    auto* second = reinterpret_cast<void*>(bar);
    if (MH_CreateHook(first, reinterpret_cast<void*>(&LoadoutHit<false>),
                      reinterpret_cast<void**>(&listTest)) != MH_OK)
        return false;
    if (MH_CreateHook(second, reinterpret_cast<void*>(&LoadoutHit<true>),
                      reinterpret_cast<void**>(&navigationTest)) == MH_OK) {
        if (MH_EnableHook(first) == MH_OK && MH_EnableHook(second) == MH_OK)
            return true;
        MH_RemoveHook(second);
    }
    MH_RemoveHook(first);
    return false;
}
void __fastcall WidgetHook(void* self, void*, void* renderer, void* camera, const void* basis,
                           const void* position) {
    const auto widget = reinterpret_cast<std::uintptr_t>(self);
    if (!hudPass && !wristPass && VRBridge::Ready()) {
        const auto group = ObserveMenuWidget(widget);
        if (group != MenuGroup::Other && loadoutLayoutReady) {
            const auto placement = MenuPlacement(group, position);
            const auto previous = loadoutDraw;
            loadoutDraw = &placement;
            originalWidget(self, renderer, camera, basis, position);
            loadoutDraw = previous;
            return;
        }
    }
    if (optionsDraw && optionsDraw(originalWidget, self, renderer, camera, basis, position))
        return;
    if (NativeInventory::IsLabel(widget)) {
        const auto frame = NativeCamera::CurrentFrame();
        Vec3 label, anchor;
        if (frame.cameraApplied && NativeInventory::LabelPosition(frame.eyePose, frame.fov,
                                                                  settings.unitsPerMetre, label, &anchor)) {
            H2WeaponHud::Caption caption;
            std::uintptr_t hud = 0;
            if (settings.nativeWristHud && !settings.openGlReplay && H2StockHudArt::Ready() &&
                NativeInventory::LabelCaption(caption, hud) &&
                weaponOverlay.Queue(frame.pair, frame.eye, H2WeaponHud::Overlay::Wheel, anchor, frame.fov,
                                    caption, hud))
                return;
            const float previousScale = widgetScale;
            widgetScale = 1.f;
            auto* dirty = reinterpret_cast<unsigned char*>(self) + 0x95;
            *dirty = 1;
            originalWidget(self, renderer, camera, basis, &label);
            *dirty = 1;
            widgetScale = previousScale;
        }
        return;
    }
    const bool scoped = hudCamera && hudCamera == reinterpret_cast<std::uintptr_t>(camera);
    auto* dirty = reinterpret_cast<unsigned char*>(self) + 0x95;
    if (scoped)
        *dirty = 1;
    if (hudPass && !wristPass && renderer == hudPass->renderer) {
        for (unsigned row = 0; row < hudPass->captions.size(); ++row) {
            const auto& layers = hudPass->captions[row].layers;
            if (!widget || std::find(layers.begin(), layers.end(), widget) == layers.end())
                continue;
            auto& capture = hudPass->reading;
            const auto saved = capture.part;
            capture.part = row;
            originalWidget(self, renderer, camera, basis, position);
            capture.part = saved;
            if (scoped) {
                *dirty = 1;
                ++hudWidgets;
            }
            return;
        }
    }
    auto* previous = wristPass;
    if (hudPass && renderer == hudPass->renderer &&
        std::find(hudPass->healthWidgets.begin(), hudPass->healthWidgets.end(), widget) !=
            hudPass->healthWidgets.end())
        wristPass = &hudPass->health;
    auto* pass = wristPass;
    Vec3 moved;
    if (pass && pass->actions) {
        auto& capture = *pass->actions;
        const auto offset = reinterpret_cast<std::uintptr_t>(position) - capture.display;
        const unsigned before = capture.part;
        if (offset >= 0x26ee && offset < 0x272a && (offset - 0x26ee) % 12 == 0)
            capture.part = (offset - 0x26ee) / 12;
        else if (offset == 0x272a)
            capture.part = actionBackground;
        else if (offset == 0x2736)
            capture.part = actionSelection;
        else if (offset == 0x2742)
            capture.part = actionScrollUp;
        else if (offset == 0x274e)
            capture.part = actionScrollDown;
        else
            capture.part = actionOther;
        originalWidget(self, renderer, camera, basis, position);
        capture.part = before;
    } else if (pass && pass->active && pass->panel == H2WristHud::Panel::Weapon &&
               WristWidgetPosition(*pass, position, moved)) {
        wristPass = nullptr;
        originalWidget(self, renderer, camera, basis, &moved);
    } else if (!pass || !pass->owned || pass->active)
        originalWidget(self, renderer, camera, basis, position);
    wristPass = previous;
    // Leave the cache dirty for the next flat/menu draw after VR ends.
    if (scoped) {
        *dirty = 1;
        ++hudWidgets;
    }
}
void RenderNativeCrosshair(std::uintptr_t hud, void* renderer, void* camera) {
    const auto requested = crosshairOverride.load();
    if (!nativeCrosshairReady || !(requested < 0 ? settings.nativeCrosshair : requested > 0) ||
        NativeCamera::InputContext() != VRIPC::kInputGame)
        return;
    const auto player = lastPlayer.load();
    const auto current = NativeCamera::CurrentFrame();
    const auto at = reinterpret_cast<std::uintptr_t>(camera);
    std::uintptr_t table = 0, draw = 0;
    H2ViewPolicy::NativeCrosshair cross;
    if (!current.cameraApplied || current.eye > 1 || (!settings.openGlReplay && !current.projectionApplied) ||
        at != renderCamera ||
        !H2ViewPolicy::CrosshairSlot(
            image, hud, [](auto address, auto& value) { return Read(address, value); }, cross, true) ||
        !Read(reinterpret_cast<std::uintptr_t>(renderer), table) || !Read(table + 0x17C, draw) ||
        draw != rendererImage + RendererRva(settings.openGlReplay ? 0xE420 : 0x13720))
        return;
    std::uintptr_t vertices = 0;
    unsigned count = 0;
    int pixelWidth = 0, pixelHeight = 0;
    H2NativeCrosshair::Sprite sprite, laidOut;
    if (!Read(cross.geometry, count) || count > 1 || !Read(cross.geometry + 4, vertices) ||
        !Read(vertices, sprite) || !Read(hud + 0x179, pixelWidth) || !Read(hud + 0x1D5, pixelHeight) ||
        !H2NativeCrosshair::Layout(sprite, current.fov, cross.depth, pixelWidth, pixelHeight, cross.width,
                                   cross.height, laidOut)) {
        ++nativeCrosshairGeometryRejected;
        return;
    }
    NativeWeapon::AimFrame aim;
    if (!NativeWeapon::SnapshotTargets(aim))
        return;
    using Locate = void(__thiscall*)(void*, void*, float, float, Vec3*, float);
    using Draw = std::uintptr_t(__thiscall*)(void*, std::uintptr_t, const void*, const Vec3*, const Vec3*,
                                             std::uint32_t, std::uintptr_t);
    Vec3 zero{};
    for (unsigned hand = 0; hand < 2; ++hand) {
        const auto& target = aim.hand[hand];
        const H2NativeCrosshair::Ray ray{target.muzzle, target.direction, target.player, target.weapon,
                                         target.active};
        float screen[2]{};
        // SnapshotTargets publishes actual equipped firearm rays only. A
        // tracked support hand on a rifle does not invent a second reticle.
        if (!H2NativeCrosshair::ProjectAim(current.eyePose, current.fov, ray, player, settings.unitsPerMetre,
                                           screen))
            continue;
        Vec3 position{};
        reinterpret_cast<Locate>(image + H2ExeProfile::Rva(0x162320))(
            reinterpret_cast<void*>(hud), camera, cross.width * (screen[0] + .5f),
            cross.height * (screen[1] + .5f), &position, 0);
        auto spriteForDraw = laidOut;
        if (settings.openGlReplay) {
            Vec3 aimPoint;
            if (!H2NativeCrosshair::AimCameraPoint(current.eyePose, ray, player, settings.unitsPerMetre,
                                                   aimPoint) ||
                !H2NativeCrosshair::PlaceReplayAtAim(spriteForDraw, position, cross.depth, aimPoint)) {
                ++nativeCrosshairGeometryRejected;
                continue;
            }
        }
        auto* storage = crosshairFrames.Prepare(current.eye, hand, current.pair, spriteForDraw, position);
        if (!storage)
            continue;
        const auto queued = reinterpret_cast<Draw>(draw)(
            renderer, cross.texture, reinterpret_cast<const void*>(hud + 0x5D1), &storage->position, &zero,
            H2NativeCrosshair::DrawFlags(settings.openGlReplay),
            reinterpret_cast<std::uintptr_t>(&storage->geometry));
        ++nativeCrosshairDraws;
        if (queued) {
            ++nativeCrosshairQueued;
            ++nativeCrosshairHandQueued[hand];
        } else
            ++nativeCrosshairQueueRejected;
    }
}
void __fastcall HudHook(void* self, void*, void* renderer, void* camera, const void* basis,
                        const void* position) {
    const auto current = NativeCamera::CurrentFrame();
    const auto at = reinterpret_cast<std::uintptr_t>(camera);
    RootHudPass pass;
    pass.hud = reinterpret_cast<std::uintptr_t>(self);
    pass.renderer = renderer;
    std::uintptr_t table = 0;
    const auto context = NativeCamera::InputContext();
    const bool gameplay = context == VRIPC::kInputGame;
    const bool trackedInventory = context == VRIPC::kInputInventory && NativeInventory::Active();
    const bool sceneHud = (gameplay || trackedInventory || context == VRIPC::kInputCinematic ||
                           VRIPC::OpticalContext(context)) &&
                          VRBridge::Requested() && VRBridge::Ready() && Read(pass.hud, table) &&
                          table == image + H2ExeProfile::Rva(0x25D340);
    if (sceneHud && settings.nativeWristHud && current.cameraApplied && at == renderCamera && !menuPanel)
        ReadCaptions(pass, current);
    const bool gameplayHud = sceneHud && originalSprites && current.cameraApplied && at == renderCamera &&
                             (gameplay || trackedInventory);
    NativeHands::VisualTargets hands;
    if (gameplayHud) {
        Read(pass.hud + 0x5A1, pass.crosshair); // last stock GEOMTEX slot
        NativeHands::GetVisualTargets(hands);
        pass.health = MakeWristPass(H2WristHud::Panel::Health, renderer, camera, current, hands);
        pass.ammunition = MakeWristPass(H2WristHud::Panel::Ammunition, renderer, camera, current, hands);
        pass.stress = MakeWristPass(H2WristHud::Panel::Stress, renderer, camera, current, hands);
        pass.equipmentVisible = NativeUI::WristHudVisible();
        if (!pass.equipmentVisible)
            pass.health.active = pass.stress.active = false;
        if (pass.health.active) {
            pass.health.vitals = &pass.healthSprites;
            pass.healthSprites.part = 0;
        }
        if (pass.stress.active) {
            pass.stress.vitals = &pass.stressSprites;
            pass.stressSprites.part = 0;
        }
        pass.weaponCards = pass.ammunition.owned && !settings.openGlReplay && H2StockHudArt::Ready();
        for (unsigned i = 0; i < pass.healthWidgets.size(); ++i)
            Read(pass.hud + 0x659 + 4 * i, pass.healthWidgets[i]);
    }
    if (sceneHud) {
        pass.wristVitals = settings.nativeWristHud && originalSprites;
        AttachCompass(pass);
        AttachStress(pass);
    }
    float offsets[3], left[4], right[4], viewportWidth = 0, viewportHeight = 0;
    std::uintptr_t system = 0;
    int width = 0, height = 0;
    H2CameraMath::HudScalars inset;
    float oldScaleX = 0, oldScaleY = 0, oldPers = 0, oldFov = 0;
    const bool scoped =
        current.cameraApplied && current.projectionApplied && at == renderCamera &&
        VRBridge::EyeConfig(0, offsets, left) && VRBridge::EyeConfig(1, offsets, right) &&
        Read(image + H2ExeProfile::Rva(0x2A8C64), system) && Read(system + 0x64, width) &&
        Read(system + 0x68, height) && width > 0 && height > 0 && Read(at + 0x175, viewportWidth) &&
        Read(at + 0x179, viewportHeight) && std::isfinite(viewportWidth) && std::isfinite(viewportHeight) &&
        viewportWidth > 0 && viewportHeight > 0 &&
        H2CameraMath::BuildHudScalars(left, right, (width * viewportWidth) / (height * viewportHeight),
                                      inset) &&
        Read(at + 0x38, oldScaleX) && Read(at + 0x3C, oldScaleY) && Read(at + 0x54, oldPers) &&
        Read(at + 0x58, oldFov);
    const auto draw = [&] {
        auto* previous = hudPass;
        if (sceneHud)
            hudPass = &pass;
        originalHud(self, renderer, camera, basis, position);
        hudPass = previous;
        PaintCaptions(pass);
        const WristPass* vitals[] = {&pass.health, &pass.stress};
        for (unsigned row = 0; row < 2; ++row) {
            const auto& vital = *vitals[row];
            if (vital.vitals && !vital.vitals->failed)
                PaintActionPart(renderer, *vital.vitals, 0,
                                H2WristHud::VitalsStrip(vital.anchor, vital.vitals->bounds[0], row),
                                vital.anchor.z);
        }
        if (gameplay && pass.crosshair)
            RenderNativeCrosshair(pass.hud, renderer, camera);
        if (pass.weaponCards && hands.player == lastPlayer.load() && hands.stereoPair == current.pair) {
            auto& panel = weaponHudPair;
            if (panel.pair != current.pair || panel.player != hands.player) {
                panel = {};
                panel.pair = current.pair;
                panel.player = hands.player;
                for (unsigned side = 0; side < 2; ++side) {
                    if (pass.equipmentVisible &&
                        !NativeInventory::HeldCaption(hands.player, side, panel.held[side]))
                        panel.held[side] = {};
                    if (gameplay && hands.active[side])
                        NativeWorldItems::FocusedPickup(hands.player, side, panel.pickup[side]);
                }
            }
            for (unsigned side = 0; side < 2; ++side) {
                Vec3 anchor;
                if (panel.held[side].name[0] && hands.active[side] &&
                    H2WristHud::WeaponAnchor(current.eyePose, hands.pose[side], current.fov,
                                             settings.unitsPerMetre, side, anchor))
                    weaponOverlay.Queue(current.pair, current.eye, side, anchor, current.fov,
                                        panel.held[side], pass.hud);
                const auto& pickup = panel.pickup[side];
                if (gameplay && pickup.name[0] && (!side || pickup.object != panel.pickup[0].object) &&
                    H2WristHud::PickupAnchor(current.eyePose, pickup.position, current.fov,
                                             settings.unitsPerMetre, anchor)) {
                    H2WeaponHud::Caption offer;
                    std::copy(pickup.name.begin(), pickup.name.end(), offer.name.begin());
                    weaponOverlay.Queue(current.pair, current.eye, H2WeaponHud::Overlay::Pickup + side,
                                        anchor, current.fov, offer, pass.hud);
                }
            }
        }
    };
    if (!scoped) {
        draw();
        return;
    }
    // Layout is camera-space geometry. Keep the actual asymmetric GPU eye
    // projection and visibility planes; inset only the native UI layout rays.
    std::memcpy(reinterpret_cast<void*>(at + 0x38), &inset.scaleX, sizeof(float));
    std::memcpy(reinterpret_cast<void*>(at + 0x3C), &inset.scaleY, sizeof(float));
    std::memcpy(reinterpret_cast<void*>(at + 0x54), &inset.perspective, sizeof(float));
    std::memcpy(reinterpret_cast<void*>(at + 0x58), &inset.fovRadians, sizeof(float));
    const auto previous = hudCamera;
    hudCamera = at;
    auto* dirty = reinterpret_cast<unsigned char*>(self) + 0x601;
    *dirty = 1;
    draw();
    *dirty = 1;
    hudCamera = previous;
    std::memcpy(reinterpret_cast<void*>(at + 0x38), &oldScaleX, sizeof(float));
    std::memcpy(reinterpret_cast<void*>(at + 0x3C), &oldScaleY, sizeof(float));
    std::memcpy(reinterpret_cast<void*>(at + 0x54), &oldPers, sizeof(float));
    std::memcpy(reinterpret_cast<void*>(at + 0x58), &oldFov, sizeof(float));
    ++hudLayouts;
}
__attribute__((naked)) void PoseHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"
        "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tsubl $12,%esp\n\tpushl %eax\n\t"
        "call _Hitman2CameraApply\n\taddl $16,%esp\n\tfxrstor (%esp)\n\tmovl 512(%esp),%esp\n\t"
        "popal\n\tpopfl\n\tjmp *_Hitman2CameraTrampoline\n\t");
}
float MainNearUnits(const NativeCamera::Frame& frame) {
    const float lookDown = std::clamp((-frame.eyePose.basis.forward.y - .34f) / .48f, 0.f, 1.f);
    const float nearMetres =
        frame.firstPersonSequence
            ? settings.nearMetres
            : settings.nearMetres + (std::min(settings.nearMetres, .022f) - settings.nearMetres) * lookDown;
    return nearMetres * settings.unitsPerMetre;
}
void __fastcall FrustumHook(void* camera, void*, float fov, float nearPlane, float farPlane, int width,
                            int height, float aspect) {
    const auto current = NativeCamera::CurrentFrame();
    const auto at = reinterpret_cast<std::uintptr_t>(camera);
    const bool mainView = current.cameraApplied && at == renderCamera;
    const bool wheelView = current.cameraApplied && !mainView &&
                           NativeInventory::Place(at, current.eyePose, settings.unitsPerMetre, current.pair);
    if ((settings.openGlReplay || !H2NightvisionPass::Active()) && (mainView || wheelView)) {
        float unionFov[4], otherOffset[3], otherFov[4];
        std::memcpy(unionFov, current.fov, sizeof(unionFov));
        if (VRBridge::EyeConfig(1 - current.eye, otherOffset, otherFov))
            for (unsigned side = 0; side < 4; ++side)
                unionFov[side] = std::max(unionFov[side], otherFov[side] * settings.renderFovScale);
        for (float& side : unionFov)
            side *= settings.cullingFovScale;
        // The actual game function generates inward planes, CPU projection
        // scalars and both view-space/world-space visibility bounds together.
        H2CameraMath::VisibilityFrustum frustum;
        float viewportRatio = 0;
        unsigned flags = 0;
        const float units = settings.unitsPerMetre;
        const float nearUnits = wheelView ? std::min(nearPlane, .12f * units) : MainNearUnits(current);
        const float farUnits = wheelView ? std::max(farPlane, 32.f * units) : farPlane;
        if (Read(at + 0x17D, viewportRatio) && Read(at + 0x44, flags) && !(flags & 1) &&
            H2CameraMath::BuildVisibilityFrustum(unionFov, nearUnits, farUnits, width, height, viewportRatio,
                                                 frustum)) {
            fov = frustum.fovRadians;
            nearPlane = frustum.nearUnits;
            farPlane = frustum.farUnits;
            aspect = frustum.aspect;
            // Original frustum caching does not compare its FOV/near arguments.
            flags |= 2;
            std::memcpy(reinterpret_cast<void*>(at + 0x44), &flags, sizeof(flags));
            if (mainView)
                visibilityCamera = at;
            ++clipUpdates;
        }
    } else if (visibilityCamera == at) {
        unsigned flags = 0;
        if (Read(at + 0x44, flags)) {
            flags |= 2;
            std::memcpy(reinterpret_cast<void*>(at + 0x44), &flags, sizeof(flags));
        }
        visibilityCamera = 0;
    }
    originalFrustum(camera, fov, nearPlane, farPlane, width, height, aspect);
}
void __fastcall ProjectionHook(void* renderer, void*, float left, float right, float bottom, float top,
                               float nearPlane, float farPlane, bool orthographic) {
    auto current = NativeCamera::CurrentFrame();
    std::uintptr_t camera = 0;
    NativeInventory::EndViewerLighting();
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - rendererImage;
    const bool sceneCaller =
        caller == RendererRva(0x17ABB) || caller == RendererRva(0x1BB53) || caller == RendererRva(0x1BC1B);
    if (!settings.openGlReplay && H2NightvisionPass::Active()) {
        if (sceneCaller && !orthographic && current.cameraApplied && current.eye < 2 &&
            NativeCamera::InputContext() == VRIPC::kInputGame) {
            float offset[3], otherFov[4];
            H2CameraMath::ProjectionFrustum aligned;
            if (VRBridge::EyeConfig(1 - current.eye, offset, otherFov)) {
                for (float& side : otherFov)
                    side *= settings.renderFovScale;
                const H2CameraMath::ProjectionFrustum authored{left, right, bottom, top, nearPlane, farPlane};
                if (H2ScreenCameraProjection::Build(authored, current.fov, otherFov, aligned)) {
                    originalProjection(renderer, aligned.left, aligned.right, aligned.bottom, aligned.top,
                                       aligned.nearUnits, aligned.farUnits, false);
                    ++nightvisionProjections;
                    ++nightvisionEyeProjections[current.eye];
                    return;
                }
            }
            ++rejected;
            ++nightvisionProjectionRejected;
        }
        // An unverified screen-camera lens must retain the native path,
        // including mono optics/menus. Never fall through to the wider world
        // projection or replace a native zoom with the headset world FOV.
        originalProjection(renderer, left, right, bottom, top, nearPlane, farPlane, orthographic);
        return;
    }
    const bool scene = sceneCaller && current.cameraApplied && !orthographic &&
                       Read(reinterpret_cast<std::uintptr_t>(renderer) + 0x2F, camera);
    if (scene && NativeInventory::Place(camera, current.eyePose, settings.unitsPerMetre, current.pair)) {
        NativeInventory::BeginViewerLighting(reinterpret_cast<std::uintptr_t>(renderer));
        H2CameraMath::ProjectionFrustum frustum;
        // The small wheel models are positioned on the original viewer's
        // rays at up to 18 times wrist depth. The stock lens only brackets
        // its centred rotating model and clips the ring as the wrist tilts.
        const float wheelNear = std::min(nearPlane, .12f * settings.unitsPerMetre);
        const float wheelFar = std::max(farPlane, 32.f * settings.unitsPerMetre);
        if (H2CameraMath::BuildEyeFrustum(current.fov, wheelNear, wheelFar, frustum)) {
            originalProjection(renderer, frustum.left, frustum.right, frustum.bottom, frustum.top,
                               frustum.nearUnits, frustum.farUnits, false);
            return;
        }
    }
    const bool main = scene && camera == renderCamera;
    if (main) {
        const float nearUnits = MainNearUnits(current);
        H2CameraMath::ProjectionFrustum frustum;
        float projection[16]{};
        if (H2CameraMath::BuildEyeFrustum(current.fov, nearUnits, farPlane, frustum) &&
            H2CameraMath::BuildEyeProjectionMatrix(frustum, projection)) {
            originalProjection(renderer, frustum.left, frustum.right, frustum.bottom, frustum.top,
                               frustum.nearUnits, frustum.farUnits, false);
            // Hand meshes transform with the exact eye frustum the engine just
            // consumed (engine-verified skew sign convention, see the builder).
            std::memcpy(current.projection, projection, sizeof(projection));
            current.projectionApplied = true;
            Save(current);
            ++projections;
            return;
        }
        ++rejected;
    }
    originalProjection(renderer, left, right, bottom, top, nearPlane, farPlane, orthographic);
}
} // namespace

namespace {
using SetRenderPose = void(__thiscall*)(void*, const Basis*, const Vec3*);
SetRenderPose RenderPoseSetter(std::uintptr_t owner) {
    std::uintptr_t table = 0, setter = 0;
    if (!Read(owner, table) || !Read(table + 0x80, setter) || setter != image + H2ExeProfile::Rva(0x3D160))
        return nullptr;
    return reinterpret_cast<SetRenderPose>(setter);
}
void WriteRenderPose(const NativeCamera::Frame& frame) {
    if (auto setPose = RenderPoseSetter(frame.renderCamera))
        setPose(reinterpret_cast<void*>(frame.renderCamera), &frame.eyePose.basis, &frame.eyePose.position);
}
void ApplyDialogView(std::uintptr_t owner) {
    const auto frame = NativeCamera::CurrentFrame();
    if (!frame.cameraApplied || !frame.firstPersonSequence || owner != frame.renderCamera ||
        !VRBridge::Ready() || NativeCamera::InputContext() != VRIPC::kInputCinematic)
        return;
    WriteRenderPose(frame);
}
} // namespace

extern "C" void __cdecl Hitman2CameraApply(const std::uint32_t* saved) {
    ++calls;
    const auto source = static_cast<std::uintptr_t>(saved[2]); // EBP
    const auto render = static_cast<std::uintptr_t>(saved[6]); // ECX
    const auto stack = reinterpret_cast<std::uintptr_t>(saved) + 36;
    std::uintptr_t vt = 0, player = 0, playerVt = 0;
    unsigned mode = 0;
    lastSource = source;
    lastRender = render;
    if (!Read(source, vt))
        return;
    lastVtable = vt;
    CameraPose optical;
    std::memcpy(&optical.basis, reinterpret_cast<void*>(stack + 0x30), sizeof(Basis));
    std::memcpy(&optical.position, reinterpret_cast<void*>(stack + 0x14), sizeof(Vec3));
    const auto context = NativeCamera::InputContext();
    const auto nativeOptical = optical.basis;
    if (settings.enabled && VRBridge::Ready() && VRIPC::OpticalContext(context) &&
        NativeOptic::Apply(source, optical, player)) {
        std::memcpy(reinterpret_cast<void*>(stack + 0x30), &optical.basis, sizeof(Basis));
        std::memcpy(reinterpret_cast<void*>(stack + 0x14), &optical.position, sizeof(Vec3));
        const float yaw = std::atan2(Dot(optical.basis.forward, nativeOptical.right),
                                     Dot(optical.basis.forward, nativeOptical.forward));
        lastPlayer = player;
        gameplayTick = GetTickCount();
        pair.valid = false;
        bodyFollow.Disarm();
        VRBridge::SetMovementYaw(std::isfinite(yaw) ? yaw : 0.f, 0);
        NativeHands::Suspend(true);
        return;
    }
    bool owner = false;
    if (vt == image + H2ExeProfile::Rva(kSourceVtableRva))
        owner = Read(source + 0x19A, player);
    else if (vt == image + H2ExeProfile::Rva(kBaseCameraVtableRva)) {
        // Generic MainCameraControl is not the player-owned HM2 controller.
        // Confirm its render target, then use CUI's engine-resolved player.
        // This owner is refreshed by the native UI update on the game thread.
        const auto control = static_cast<std::uintptr_t>(saved[1]);
        std::uintptr_t target = 0, uiVt = 0;
        const auto ui = uiObject.load();
        owner = Read(control + 0x6E, target) && target == render && GetTickCount() - uiTick.load() < 500 &&
                Read(ui, uiVt) && uiVt == image + H2ExeProfile::Rva(0x25AB00) && Read(ui + 0x14C, player);
    }
    if (!owner || !Read(player, playerVt) || playerVt != image + H2ExeProfile::Rva(kPlayerVtableRva) ||
        !Read(player + 0x11F0, mode))
        return;
    lastPlayer = player;
    playerMode = mode;
    gameplayTick = GetTickCount();
    std::uint8_t action = 0, forced = 0;
    unsigned previousMode = 0;
    if (!Read(player + 0x11E0, action) || !Read(player + 0x11EF, forced) ||
        !Read(player + 0x11F4, previousMode))
        return;
    const auto resetMissionView = []() {
        ownedFirstPerson = 0;
        ownedStackValid = false;
        gameplayBasisPlayer = 0;
        actionEyes.Reset();
        staleLeaseWatch.Reset();
        operationObserver.Reset();
        completedActionCamera.Reset();
        actionLifecycle.Reset();
        actionTracking.Reset();
        actionViewActive = false;
        pair.valid = false;
        referenceValid = false;
        gaitAnchor.Reset();
        bodyFollow = {};
        NativeHands::Suspend();
    };
    const auto missionGeneration = NativeWorldItems::MissionGeneration();
    if (observedMissionGeneration != missionGeneration) {
        observedMissionGeneration = missionGeneration;
        resetMissionView();
        WriteLog("H2 camera reset after native hero lifecycle event.");
    }
    const bool dialogue = context == VRIPC::kInputCinematic && H2DialogCamera::Active();
    const bool playerCut = context == VRIPC::kInputCinematic &&
                           (action == 1 || (mode == 3 && actionViewActive &&
                                            actionLifecycle.player == player && actionLifecycle.observed));
    if (!settings.enabled || !VRBridge::Ready() || (NativeCamera::MenuActive() && !dialogue && !playerCut)) {
        staleLeaseWatch.Reset();
        completedActionCamera.stable.Reset();
        operationObserver.Reset();
        if (!VRBridge::Requested())
            ReleaseOwned(player);
        // Keep action evidence across a transient headset disconnect while
        // our native first-person lease is still present.
        if (!VRBridge::Requested() && !ownedFirstPerson) {
            actionLifecycle.Reset();
            completedActionCamera.Reset();
        }
        actionTracking.Reset();
        actionViewActive = false;
        actionEyes.Reset();
        const bool optic = VRIPC::OpticalContext(context);
        NativeHands::Suspend(optic);
        bodyFollow.Disarm();
        VRBridge::SetMovementYaw(0, 0);
        pair.valid = false;
        if (!optic)
            referenceValid = false;
        return;
    }
    // Mission reload can reuse the same actor address. A fresh native
    // stack has no first-person entry and no action to pop.
    if (ownedFirstPerson == player && ownedStackValid && mode == 3 && !forced && !action && !previousMode &&
        context == VRIPC::kInputGame && HealthyPlayer(player) && EmptyPlayerOperations(player)) {
        std::array<std::uint32_t, 5> fresh{};
        if (Read(player + 0x11f0, fresh) && fresh == std::array<std::uint32_t, 5>{3, 0, 0, 0, 0}) {
            NativeWorldItems::MissionRestarted(player);
            observedMissionGeneration = NativeWorldItems::MissionGeneration();
            resetMissionView();
            WriteLog("H2 camera reset on reused actor after mission restart.");
        }
    }
    std::array<std::uint32_t, 3> beneathAction{};
    const bool exactActionStack = ownedFirstPerson == player && ownedStackValid &&
                                  Read(player + 0x11F8, beneathAction) && beneathAction == ownedOriginalStack;
    const bool actionWasObserved = actionLifecycle.player == player && actionLifecycle.observed;
    const auto cameraAction = CameraAction(player, mode, action);
    const auto actionDecision = actionLifecycle.Tick(player, mode, cameraAction, forced, previousMode,
                                                     exactActionStack, GetTickCount());
    if (actionWasObserved && !action && mode == 1 && ownedFirstPerson == player && ownedStackValid) {
        std::array<std::uint32_t, 3> below{};
        if (Read(player + 0x11F4, below) && below[0] == ownedOriginalStack[0] &&
            below[1] == ownedOriginalStack[1] && below[2] == ownedOriginalStack[1])
            ownedOriginalStack = below;
    }
    std::array<std::uint32_t, 5> traceStack{};
    const bool stackRead = Read(player + 0x11F0, traceStack);
    if (stackRead)
        TraceCameraLease(player, action, forced, traceStack, exactActionStack, actionLifecycle.observed);
    const bool ownTop = stackRead && ownedFirstPerson == player && ownedStackValid && traceStack[0] == 3 &&
                        traceStack[1] == 1 && traceStack[2] == ownedOriginalStack[0];
    const bool operationsEmpty = mode == 3 && !action ? EmptyPlayerOperations(player) : false;
    if (mode == 3 && forced) {
        if (action)
            ++staleLeaseActionBlocked;
        else if (!ownTop)
            ++staleLeaseOwnershipBlocked;
        else if (!operationsEmpty)
            ++staleLeaseOperationBlocked;
    }
    const bool healthy = mode == 3 && !action && HealthyPlayer(player);
    const bool eligible = stackRead && H2ViewPolicy::CanRecoverStale(
                                           context == VRIPC::kInputGame && healthy, settings.autoFirstPerson,
                                           ownedFirstPerson == player && ownedStackValid, operationsEmpty,
                                           action, forced, traceStack, ownedOriginalStack);
    const auto completed = completedActionCamera.Tick(
        player, source, traceStack, ownedOriginalStack,
        stackRead && ownedFirstPerson == player && ownedStackValid,
        context == VRIPC::kInputGame && settings.autoFirstPerson,
        mode == 3 ? healthy : completedActionCamera.observed && HealthyPlayer(player),
        mode == 3 ? operationsEmpty : completedActionCamera.observed && EmptyPlayerOperations(player),
        cameraAction, forced, GetTickCount());
    if (completed.rebase) {
        std::array<std::uint32_t, 3> below{};
        if (Read(player + 0x11F4, below) && below[0] == ownedOriginalStack[0])
            ownedOriginalStack = below;
    }
    const bool staleRecovery = completed.pops || completed.reacquire;
    const bool operationGuard = stackRead && settings.autoFirstPerson && context == VRIPC::kInputGame &&
                                healthy && ownTop && forced == 1 && action == 0;
    const bool activeOperation =
        operationGuard && H2ViewPolicy::ActiveOperateOnTarget(
                              image, player, [](auto at, auto& value) { return Read(at, value); });
    const bool hadOperationView = operationObserver.active;
    const bool operationView =
        operationObserver.Tick(player, source, traceStack, activeOperation, eligible && forced == 1);
    if (operationView != hadOperationView)
        WriteLog(operationView ? "H2 confirmed OperateOnTarget observer entered."
                               : "H2 OperateOnTarget observer ended.");
    // OperateOnTarget can push a nested external camera before its action
    // flag arrives, and pop the flag before the camera. Keep the owned view
    // head-relative on both edges without claiming unrelated cinematics.
    const bool nestedPlayerView = context == VRIPC::kInputGame && settings.autoFirstPerson && mode == 3 &&
                                  ownedFirstPerson == player && ownedStackValid && stackRead &&
                                  H2ViewPolicy::OwnedFirstPersonDepth(traceStack, ownedOriginalStack) > 0;
    const bool externalPlayerView = mode == 3 && settings.autoFirstPerson && context == VRIPC::kInputGame &&
                                    (forced || ownedFirstPerson == player);
    const bool observer = dialogue || playerCut || actionDecision.observer || operationView ||
                          completed.observer || nestedPlayerView || externalPlayerView;
    if (observer != actionViewActive) {
        pair.valid = false;
        actionViewActive = observer;
    }
    if (staleRecovery) {
        // A ladder may leave two or three mode3 entries, or overwrite all
        // five slots. Revalidate the idle actor and exact observed stack.
        std::uint8_t checkedAction = 0, checkedForced = 0;
        std::uintptr_t checkedVtable = 0;
        std::array<std::uint32_t, 5> checkedStack{};
        const bool knownDepth = completed.pops && H2ViewPolicy::OwnedFirstPersonDepth(
                                                      traceStack, ownedOriginalStack) == completed.pops;
        const bool witnessedLoss = completed.reacquire && completedActionCamera.observed &&
                                   H2ViewPolicy::OnlyThirdPerson(traceStack);
        if ((!knownDepth && !witnessedLoss) || ownedFirstPerson != player || !ownedStackValid ||
            !Read(player, checkedVtable) || checkedVtable != image + H2ExeProfile::Rva(kPlayerVtableRva) ||
            !Read(player + 0x11E0, checkedAction) || checkedAction != 0 ||
            !Read(player + 0x11EF, checkedForced) || checkedForced != forced ||
            !Read(player + 0x11F0, checkedStack) || checkedStack != traceStack ||
            !EmptyPlayerOperations(player) || !HealthyPlayer(player) || !VRBridge::Ready() ||
            NativeCamera::InputContext() != VRIPC::kInputGame) {
            completedActionCamera.stable.Reset();
            return;
        }
        unsigned pops = completed.pops;
        if (completed.reacquire && forced)
            pops = 1; // Clear the completed native forced lease first.
        for (unsigned n = 0; n < pops; ++n) {
            auto expected = checkedStack;
            // The real pop moves THREE slots; slots three and four stay put.
            for (unsigned i = 0; i < 3; ++i)
                expected[i] = checkedStack[i + 1];
            reinterpret_cast<CameraMode>(image +
                                         H2ExeProfile::Rva((n == 0 && forced ? kActionReleaseRva : kPopRva)))(
                reinterpret_cast<void*>(player));
            ++cameraReturnPops;
            if (!Read(player + 0x11F0, checkedStack) || checkedStack != expected) {
                ownedFirstPerson = 0;
                ownedStackValid = false;
                completedActionCamera.Reset();
                return;
            }
        }
        if (completed.reacquire) {
            // The original FP entry was evicted. This path requires an action
            // witnessed on OUR lease and one second of unchanged idle state.
            // It cannot push another mode1 during a transient action exit.
            const std::array<std::uint32_t, 3> below{{checkedStack[0], checkedStack[1], checkedStack[2]}};
            reinterpret_cast<CameraMode>(image +
                                         H2ExeProfile::Rva(kForceRva))(reinterpret_cast<void*>(player));
            ownedOriginalStack = below;
            ++fpRequests;
            ++cameraReturnReacquisitions;
        }
        std::array<std::uint32_t, 4> after{};
        if (Read(player + 0x11F0, after) && after[0] == 1) {
            ownedOriginalStack = {after[1], after[2], after[3]};
            ownedStackValid = true;
        } else {
            ownedFirstPerson = 0;
            ownedStackValid = false;
        }
        ++staleLeaseRecovered;
        staleLeaseWatch.Reset();
        operationObserver.Reset();
        completedActionCamera.Reset();
        actionLifecycle.Reset();
        actionTracking.Reset();
        actionViewActive = false;
        pair.valid = false;
        bodyFollow.Disarm();
        NativeHands::Suspend();
        WriteLog(completed.reacquire
                     ? "H2 reacquired first-person after completed native action evicted its lease."
                     : "H2 restored first-person after settled nested native action cameras.");
        return;
    }
    if (settings.autoFirstPerson && !observer && !eligible && !action && mode == 3 && !forced &&
        (ownedFirstPerson != player || !ownedStackValid)) {
        std::array<std::uint32_t, 3> beforeForce{};
        if (!Read(player + 0x11F0, beforeForce))
            return;
        reinterpret_cast<CameraMode>(image + H2ExeProfile::Rva(kForceRva))(reinterpret_cast<void*>(player));
        ownedFirstPerson = player;
        ownedOriginalStack = beforeForce;
        ownedStackValid = true;
        ++fpRequests;
        pair.valid = false;
        NativeHands::Suspend();
        WriteLog("H2 native first-person camera acquired.");
        return;
    }
    if (!observer && !H2ViewPolicy::TrackedPlayerCamera(mode)) {
        pair.valid = false;
        bodyFollow.Disarm();
        VRBridge::SetMovementYaw(0, 0);
        NativeHands::Suspend();
        return;
    }
    CameraPose base;
    std::memcpy(&base.basis, reinterpret_cast<void*>(stack + 0x30), sizeof(Basis));
    std::memcpy(&base.position, reinterpret_cast<void*>(stack + 0x14), sizeof(Vec3));
    if (!ValidatePose(base) || (settings.levelHorizon && !Level(base))) {
        ++rejected;
        return;
    }
    // Native lockpicking/other authored actions push mode3. Keep the last
    // gameplay heading while taking translation from this outfit's eye bones;
    // the orbiting third-person camera must not rotate the user's VR view.
    const bool animated = H2ViewPolicy::AnimatedCamera(mode, cameraAction != 0) || dialogue;
    if (animated && !observer && gameplayBasisPlayer == player)
        base.basis = gameplayBasis;
    else if (!animated && !observer) {
        gameplayBasis = base.basis;
        gameplayBasisPlayer = player;
    }
    const auto before = NativeCamera::CurrentFrame();
    const DWORD now = GetTickCount();
    const LONG ack = VRBridge::RecenterAck();
    NativeBody::EyeAnchor liveAnchor;
    const bool anchorRead =
        settings.headBoneAnchor && NativeBody::ReadEyeAnchor(image, player, H2Skeleton::ProcessReader{},
                                                             liveAnchor, settings.unitsPerMetre);
    const Vec3 nativeEyeWorld = anchorRead ? liveAnchor.eyeWorld : Vec3{};
    const bool dragging = context == VRIPC::kInputGame && NativeWorldItems::BodyGripMask() != 0;
    bool stableEyeAnchor = false;
    if (anchorRead) {
        const auto nativeEyes = liveAnchor.eyeLocal;
        if (liveAnchor.standingEyes) {
            nativeEyeOffsetX = nativeEyes.x - liveAnchor.standingEyeLocal.x;
            nativeEyeOffsetZ = nativeEyes.z - liveAnchor.standingEyeLocal.z;
        }
        // Grabbing a limb must not switch from the current head pose to
        // standing XZ. Only use the drag fallback for missing skeleton frames.
        const bool ordinary = !observer && !animated && mode == 1;
        if (NativeBody::StabilizeGameplayEyes(liveAnchor, ordinary, settings.stabilizeEyeXZ) ||
            NativeBody::StabilizeGameplayLateral(liveAnchor, ordinary)) {
            stableEyeAnchor = true;
            ++stableBodyAnchorFrames;
        }
    }
    CameraPose currentRoot;
    const bool currentRootValid =
        anchorRead ? (currentRoot = liveAnchor.root, true)
                   : NativeBody::WorldRoot(
                         player, [](auto at, auto& value) { return Read(at, value); }, currentRoot);
    const auto localEyes = actionEyes.Local(player, now, settings.unitsPerMetre,
                                            anchorRead && liveAnchor.eyes ? &liveAnchor.eyeLocal : nullptr,
                                            anchorRead && liveAnchor.animated);
    const bool attached = settings.headBoneAnchor && currentRootValid;
    const bool sequenceEyes = observer && attached;
    if (attached && (dragging || observer) && (!anchorRead || !liveAnchor.animated)) {
        liveAnchor.eyeLocal = localEyes;
        liveAnchor.eyeWorld = Add(currentRoot.position, NativeBody::Transform(currentRoot.basis, localEyes));
        liveAnchor.eyes = true;
    }
    const bool liveEyes = liveAnchor.eyes && (liveAnchor.animated || dragging);
    if (sequenceEyes) {
        const auto localFace = Subtract(liveAnchor.standingEyeLocal, liveAnchor.standingHeadLocal);
        const auto face = NativeBody::Transform(currentRoot.basis, {localFace.x, 0.f, localFace.z});
        const auto facing = std::hypot(face.x, face.z);
        if (liveAnchor.standingEyes && std::isfinite(facing) && facing > .01f) {
            const Vec3 forward{face.x / facing, 0.f, face.z / facing};
            base.basis = {forward, {0, 1, 0}, {forward.z, 0, -forward.x}};
        } else if (gameplayBasisPlayer == player)
            base.basis = gameplayBasis;
        if (liveAnchor.eyes)
            base.position = liveAnchor.eyeWorld;
        else
            base.position =
                Add(liveAnchor.headWorld, Scale(base.basis.forward, .075f * settings.unitsPerMetre));
    }
    Vec3 rootDelta{};
    if (pair.valid && !observer && pair.bodyRootValid && currentRootValid &&
        !H2ViewPolicy::RootDelta(pair.bodyRoot, currentRoot.position, settings.unitsPerMetre, rootDelta)) {
        pair.valid = false;
        ++bodyRootPairResets;
    }
    if (pair.valid && !observer && settings.headBoneAnchor &&
        (pair.animatedEyes != liveEyes || pair.stableEyes != stableEyeAnchor)) {
        // A valid live eye cannot be paired with a different fallback pose.
        pair.valid = false;
        ++bodyRootPairResets;
    }
    if (pair.valid && !observer && pair.animatedEyes && liveEyes) {
        Vec3 eyeDelta;
        if (!H2ViewPolicy::RootDelta(pair.eyeWorld, liveAnchor.eyeWorld, settings.unitsPerMetre, eyeDelta)) {
            pair.valid = false;
            ++bodyRootPairResets;
        }
    }
    if (!pair.valid || pair.source != source || pair.player != player || pair.recenter != ack ||
        now - pair.tick > 100 || (eye == 0 && !before.cameraApplied)) {
        auto tracking = VRBridge::HeadPose();
        if (!tracking.valid || VRBridge::RecenterAck() != ack) {
            pair.valid = false;
            NativeHands::Suspend();
            return;
        }
        if (eye == 1)
            eye = 0; // an expired/missing half starts a new LEFT-first pair
        pair.valid = true;
        pair.source = source;
        pair.player = player;
        pair.tick = now;
        pair.recenter = ack;
        pair.id = nextPair++;
        pair.center = base;
        pair.tracking = tracking;
        pair.bodyRootValid = currentRootValid;
        pair.bodyRoot = currentRoot.position;
        pair.animatedEyes = liveEyes;
        pair.stableEyes = stableEyeAnchor;
        pair.gaitHeight = 0.f;
        if (liveEyes)
            pair.eyeWorld = liveAnchor.eyeWorld;
        const bool ordinaryEyes = liveEyes && !animated && !observer && mode == 1;
        const bool lowered =
            liveAnchor.standingEyes &&
            liveAnchor.standingEyeLocal.y - liveAnchor.eyeLocal.y > .25f * settings.unitsPerMetre;
        if (settings.stabilizeGait && ordinaryEyes && context == VRIPC::kInputGame) {
            const auto gait = gaitAnchor.Update({player, liveAnchor.primitive,
                                                 static_cast<std::uint32_t>(ack), now, currentRoot.position,
                                                 liveAnchor.eyeLocal, settings.unitsPerMetre, lowered});
            // Keep the current anatomical eye on the same movement as the
            // skeleton. Smooth only small vertical variations between steps.
            const float stepLimit =
                (.012f + .023f * std::clamp(gait.speed / 1.4f, 0.f, 1.f)) * settings.unitsPerMetre;
            pair.gaitHeight = std::clamp(gait.correction.y, -stepLimit, stepLimit);
            if (std::abs(pair.gaitHeight) > .001f)
                ++stableBodyAnchorFrames;
        } else
            gaitAnchor.Reset();
    }
    float offset[3], fov[4];
    if (!VRBridge::EyeConfig(eye, offset, fov))
        return;
    for (float& side : fov)
        side *= settings.renderFovScale;
    const auto& tracking = pair.tracking;
    Quat head{tracking.orientation[0], tracking.orientation[1], tracking.orientation[2],
              tracking.orientation[3]};
    Vec3 position{tracking.position[0], tracking.position[1], tracking.position[2]};
    Quat relative;
    Vec3 lean;
    if (observer && !sequenceEyes) {
        if (!actionTracking.Apply(player, static_cast<std::uint32_t>(ack), mode, head, position, relative,
                                  lean))
            return;
    } else {
        actionTracking.Reset();
        if (!referenceValid || referenceAck != ack || referencePlayer != player) {
            if (!MakeYawReference(head, referenceOrientation))
                return;
            referencePosition = position;
            referenceAck = ack;
            referencePlayer = player;
            referenceValid = true;
            bodyFollow = {};
        }
        if (!RelativeTrackingPose(head, position, referenceOrientation, referencePosition, relative, lean))
            return;
    }
    CameraPose center = pair.center;
    if (observer) {
        center = base;
    } else {
        rootDelta = {};
        if (pair.bodyRootValid && currentRootValid &&
            H2ViewPolicy::RootDelta(pair.bodyRoot, currentRoot.position, settings.unitsPerMetre, rootDelta) &&
            Dot(rootDelta, rootDelta) > .000001f)
            ++bodyRootFollowFrames;
        Vec3 pairedEyes = liveAnchor.eyeWorld;
        if (liveEyes && pair.animatedEyes && pair.bodyRootValid && currentRootValid)
            H2ViewPolicy::PairEyePosition(pair.eyeWorld, rootDelta, liveAnchor.eyeWorld, pairedEyes);
        pairedEyes.y += pair.gaitHeight;
        CameraPose followed;
        if (H2ViewPolicy::FollowWorldCenter(pair.center, rootDelta, liveEyes, pairedEyes, followed))
            center = followed;
    }
    if (settings.headBoneAnchor) {
        if (liveEyes)
            ++headAnchors;
        else if (anchorRead && !liveAnchor.animated)
            ++headAnchorStandingFallbacks;
        else
            ++headAnchorMissing;
    }
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    float stick = 0;
    NativeHands::ReadRightStick(stick);
    NativeBodyFollow::Sample follow;
    follow.player = player;
    follow.recenter = static_cast<std::uint32_t>(ack);
    follow.tick = now;
    follow.native = center.basis;
    follow.relativeHead = relative;
    follow.valid = true;
    follow.armed = foreground == GetCurrentProcessId();
    follow.manual = std::fabs(stick) > settings.manualTurnDeadzone;
    follow.enabled = settings.bodyYawFollow && !animated && !observer;
    const auto heading = bodyFollow.Tick(follow);
    bodyYawConsumed = heading.consumed;
    bodyYawError = heading.error;
    bodyYawRequest = heading.turn;
    // The observer already starts in the actual native action orientation.
    // Gameplay body-follow compensation belongs only to its gameplay frame.
    if (!observer) {
        NativeBodyFollow::Compensate(center.basis, heading.consumed);
        // The eye socket must remain attached to the body's current yaw.
        // Removing accumulated auto yaw from this POSITION put it behind the
        // actor after a large turn, including subsequent manual stick turns.
        // Freeze only the two eyes' shared sample; compensate orientation once.
    }
    const bool canPeek = liveEyes && !animated && !observer && mode == 1 && context == VRIPC::kInputGame;
    if (!H2ViewPolicy::LimitHeadDisplacement(lean, canPeek ? settings.maxLeanMetres : 0.f, lean,
                                             heading.consumed)) {
        ++rejected;
        return;
    }
    Vec3 bodyEyes = center.position;
    center.position =
        Add(center.position, Scale(center.basis.forward, settings.eyeForwardMetres * settings.unitsPerMetre));
    center.position.y += settings.eyeHeightMetres * settings.unitsPerMetre;
    CameraPose posed, trackedCenter;
    const auto eyeOffset =
        H2ViewPolicy::CameraEyeOffset(settings.openGlReplay, {offset[0], offset[1], offset[2]});
    if (!Compose(center, relative, lean, eyeOffset, settings.unitsPerMetre, posed) ||
        !Compose(center, relative, lean, {}, settings.unitsPerMetre, trackedCenter)) {
        ++rejected;
        return;
    }
    auto controllers = trackedCenter;
    if (sequenceEyes || (!observer && mode == 1 && context == VRIPC::kInputGame)) {
        const auto motion = Subtract(trackedCenter.position, center.position);
        auto clearance =
            NeckClearance(trackedCenter.basis, center.basis.right, settings.unitsPerMetre, motion);
        if (sequenceEyes)
            clearance = Add(clearance, Scale(center.basis.forward, .045f * settings.unitsPerMetre));
        const auto units = settings.unitsPerMetre;
        if (canPeek && Dot(lean, lean) > .004f * .004f) {
            const float nearPlane = std::max(1.f, settings.nearMetres * units);
            float horizontal = std::max(fov[0], fov[1]), vertical = std::max(fov[2], fov[3]);
            float otherOffset[3], other[4];
            if (VRBridge::EyeConfig(1 - eye, otherOffset, other)) {
                horizontal = std::max(horizontal, std::max(other[0], other[1]) * settings.renderFovScale);
                vertical = std::max(vertical, std::max(other[2], other[3]) * settings.renderFovScale);
            }
            const NativeHeadContact::Volume volume{
                trackedCenter.basis, nearPlane, nearPlane * horizontal + .05f * units, nearPlane * vertical};
            const auto travel = Add(motion, clearance);
            const auto reference = static_cast<std::uint32_t>(ack);
            float fraction = 0.f;
            if (peek.Reusable(player, source, reference, now, center.position, travel, volume, units))
                fraction = peek.fraction;
            else if (NativeMelee::ConstrainHead(player, center.position, travel, volume, fraction))
                peek = {player, source, reference, now, center.position, travel, volume, fraction};
            else
                peek = {};
            const auto blocked = Scale(motion, 1.f - fraction);
            posed.position = Subtract(posed.position, blocked);
            controllers.position = Subtract(controllers.position, blocked);
            clearance = Scale(clearance, fraction);
        } else
            peek = {};
        // The head tilts past the collar. Only a small part of physical
        // side travel belongs to the shoulder girdle, never the full peek.
        bodyEyes = Add(bodyEyes, Scale(Subtract(controllers.position, center.position), .24f));
        posed.position = Add(posed.position, clearance);
        trackedCenter.position = Add(controllers.position, clearance);
    }
    if (!animated && !observer && mode == 1)
        SaveGameplayView(player, static_cast<std::uint32_t>(ack), now, trackedCenter, head);
    const auto forward = trackedCenter.basis.forward;
    nativeViewYaw = std::atan2(pair.center.basis.forward.x, pair.center.basis.forward.z);
    trackedViewYaw = std::atan2(forward.x, forward.z);
    bodyFacingValid = false;
    if (liveAnchor.standingEyes && currentRootValid) {
        const auto localFace = Subtract(liveAnchor.standingEyeLocal, liveAnchor.standingHeadLocal);
        const auto facing = NativeBody::Transform(currentRoot.basis, {localFace.x, 0, localFace.z});
        if (Finite(facing) && std::hypot(facing.x, facing.z) > .01f) {
            bodyFacingYaw = std::atan2(facing.x, facing.z);
            bodyFacingValid = true;
        }
    }
    if (observer)
        VRBridge::SetMovementYaw(0, 0);
    else
        VRBridge::SetMovementYaw(
            std::atan2(Dot(forward, pair.center.basis.right), Dot(forward, pair.center.basis.forward)),
            heading.turn);
    const Vec3 headTracking{tracking.position[0], tracking.position[1], tracking.position[2]};
    if (animated || observer)
        NativeHands::Suspend();
    else
        NativeHands::Apply(player, center, controllers, referenceOrientation, static_cast<std::uint32_t>(ack),
                           &headTracking, pair.id, liveEyes ? &bodyEyes : nullptr);
    std::memcpy(reinterpret_cast<void*>(stack + 0x30), &posed.basis, sizeof(Basis));
    std::memcpy(reinterpret_cast<void*>(stack + 0x14), &posed.position, sizeof(Vec3));
    const bool sameRender = renderCamera == render;
    renderCamera = render;
    NativeCamera::Frame next;
    next.firstPersonSequence = sequenceEyes;
    if (!observer && !animated && liveEyes && liveAnchor.standingEyes && currentRootValid) {
        const auto local = Subtract(bodyEyes, currentRoot.position);
        const auto& b = currentRoot.basis;
        next.upperBodyOffset = Subtract({Dot(local, b.right), Dot(local, b.up), Dot(local, b.forward)},
                                        liveAnchor.standingEyeLocal);
        next.upperBodyValid = Finite(next.upperBodyOffset);
    }
    // Actions use the animated torso and limbs. Head masking is independent.
    next.hideTorso = false;
    next.cameraApplied = true;
    next.eye = eye;
    next.pair = pair.id;
    next.tracking = tracking;
    next.projectionApplied = before.projectionApplied && before.pair == pair.id && sameRender;
    if (next.projectionApplied)
        std::memcpy(next.projection, before.projection, sizeof(next.projection));
    std::memcpy(next.fov, fov, sizeof(fov));
    next.eyePose = posed;
    next.renderCamera = render;
    NativeCamera::AnchorWitness witness;
    witness.tick = now;
    witness.pair = pair.id;
    witness.player = player;
    witness.valid = liveEyes && !observer;
    witness.stabilized = stableEyeAnchor || std::abs(pair.gaitHeight) > .001f;
    witness.nativeEye = nativeEyeWorld;
    witness.anchor = center.position;
    witness.head = trackedCenter.position;
    witness.trackingOffset = Subtract(trackedCenter.position, center.position);
    Save(next, &witness);
    ++applied;
}

namespace NativeCamera {
bool StockMenuPanel() {
    return menuPanel && !loadoutPanel;
}
void SetOptionsDraw(NativeMenuDraw draw) {
    optionsDraw = draw;
}
void DrawMenuSprite(NativePanelDraw draw, void* object, void* renderer, void* camera, const void* basis,
                    const Vec3& position, float verticalScale) {
    const auto previous = menuSpriteScale;
    menuSpriteScale = verticalScale;
    draw(object, renderer, camera, basis, &position);
    menuSpriteScale = previous;
}
void SetCrosshair(bool enabled) {
    crosshairOverride = enabled ? 1 : 0;
}
bool Install(Settings value, Log log) {
    if (installed.load())
        return true;
    settings = value;
    logger = log;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto backend = GetModuleHandleW(settings.openGlReplay ? L"RenderOpenGL.dll" : L"RenderD3D.dll");
    rendererImage = reinterpret_cast<std::uintptr_t>(backend);
    rendererBuild = H2RendererProfile::Identify(backend);
    if (!rendererImage || rendererBuild == H2RendererProfile::Build::Unknown)
        return false;
    if (settings.openGlReplay && !H2RendererBackend::VerifyOpenGL(backend)) {
        WriteLog("H2 OpenGL renderer hash or signatures mismatch; centered camera refused.");
        return false;
    }
    if (settings.nativeWristHud && !settings.openGlReplay && !H2StockHudArt::Install(backend))
        WriteLog("H2 stock HUD texture reader unavailable; original native panels retained.");
    if (!Matching(image + H2ExeProfile::Rva(0xC6D42), kPoseSignature, sizeof(kPoseSignature)) ||
        !Matching(image + H2ExeProfile::Rva(kFrustumRva), kFrustumSignature, sizeof(kFrustumSignature)) ||
        !Matching(image + H2ExeProfile::Rva(kForceRva), kForceSignature, sizeof(kForceSignature)) ||
        !Matching(image + H2ExeProfile::Rva(kReleaseRva), kReleaseSignature, sizeof(kReleaseSignature)) ||
        !Matching(image + H2ExeProfile::Rva(kActionReleaseRva), kActionReleaseSignature,
                  sizeof(kActionReleaseSignature)) ||
        !Matching(image + H2ExeProfile::Rva(kPopRva), kPopSignature, sizeof(kPopSignature)) ||
        (!settings.openGlReplay && !Matching(rendererImage + RendererRva(kProjectionRva),
                                             kProjectionSignature, sizeof(kProjectionSignature))) ||
        !Matching(image + H2ExeProfile::Rva(0x1364E0), kUISignature, sizeof(kUISignature)) ||
        !Matching(image + H2ExeProfile::Rva(0x30820), kProjectSignature, sizeof(kProjectSignature)) ||
        !Matching(image + H2ExeProfile::Rva(0x30880), kUnprojectSignature, sizeof(kUnprojectSignature)) ||
        !Matching(image + H2ExeProfile::Rva(0x1628B0), kHudSignature, sizeof(kHudSignature)) ||
        !Matching(image + H2ExeProfile::Rva(0xBA910), kWidgetSignature, sizeof(kWidgetSignature))) {
        WriteLog("H2 native camera signature mismatch; engine hooks refused.");
        return false;
    }
    void* targets[] = {reinterpret_cast<void*>(image + H2ExeProfile::Rva(kPoseRva)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(kFrustumRva)),
                       reinterpret_cast<void*>(rendererImage + RendererRva(kProjectionRva)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x1364E0)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x30820)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x30880)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x1628B0)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0xBA910))};
    void* hooks[] = {reinterpret_cast<void*>(&PoseHook),       reinterpret_cast<void*>(&FrustumHook),
                     reinterpret_cast<void*>(&ProjectionHook), reinterpret_cast<void*>(&UIHook),
                     reinterpret_cast<void*>(&ProjectHook),    reinterpret_cast<void*>(&UnprojectHook),
                     reinterpret_cast<void*>(&HudHook),        reinterpret_cast<void*>(&WidgetHook)};
    void** originals[] = {&Hitman2CameraTrampoline,
                          reinterpret_cast<void**>(&originalFrustum),
                          reinterpret_cast<void**>(&originalProjection),
                          reinterpret_cast<void**>(&originalUI),
                          reinterpret_cast<void**>(&originalProject),
                          reinterpret_cast<void**>(&originalUnproject),
                          reinterpret_cast<void**>(&originalHud),
                          reinterpret_cast<void**>(&originalWidget)};
    constexpr unsigned count = sizeof(targets) / sizeof(targets[0]);
    if (settings.openGlReplay)
        targets[2] = nullptr; // GL replay owns per-eye projection.
    bool created[count]{};
    bool ok = true;
    for (unsigned i = 0; i < count; ++i)
        if (targets[i]) {
            if (MH_CreateHook(targets[i], hooks[i], originals[i]) != MH_OK) {
                ok = false;
                break;
            }
            created[i] = true;
        }
    if (ok)
        for (unsigned i = 0; i < count; ++i)
            if (targets[i] && MH_QueueEnableHook(targets[i]) != MH_OK) {
                ok = false;
                break;
            }
    if (ok)
        ok = MH_ApplyQueued() == MH_OK;
    if (!ok) {
        for (unsigned i = 0; i < count; ++i)
            if (created[i]) {
                MH_DisableHook(targets[i]);
                MH_RemoveHook(targets[i]);
            }
        WriteLog("H2 native camera hook installation failed.");
        return false;
    }
    installed = true;
    WriteLog("H2 native pose, ZCAMERA visibility and RenderD3D projection hooks installed.");
    const unsigned char crosshairLocate[] = {0x83, 0xEC, 0x14, 0xD9, 0x81, 0xF9, 0x05, 0, 0};
    // These are the complete identical 51-byte slot implementations in the
    // supported D3D and GL renderers, including their ret 0x18 ABI and shape.
    const unsigned char crosshairDraw[] = {
        0x8B, 0x44, 0x24, 0x14, 0x8B, 0x54, 0x24, 0x10, 0x50, 0x8B, 0x44, 0x24, 0x10, 0x52, 0x8B, 0x54, 0x24,
        0x10, 0x50, 0x8B, 0x44, 0x24, 0x10, 0x52, 0x50, 0xE8, 0xE2, 0,    0,    0,    0x85, 0xC0, 0x74, 0x0E,
        0x8B, 0x4C, 0x24, 0x18, 0xC7, 0x40, 0x4C, 0x04, 0,    0,    0,    0x89, 0x48, 0x50, 0xC2, 0x18, 0};
    nativeCrosshairReady =
        Matching(image + H2ExeProfile::Rva(0x162320), crosshairLocate, sizeof crosshairLocate) &&
        Matching(rendererImage + RendererRva(settings.openGlReplay ? 0xE420 : 0x13720), crosshairDraw,
                 sizeof crosshairDraw);
    auto* sprites =
        reinterpret_cast<void*>(rendererImage + RendererRva(settings.openGlReplay ? 0xE420 : 0x13720));
    if (nativeCrosshairReady && MH_CreateHook(sprites, reinterpret_cast<void*>(&SpriteHook),
                                              reinterpret_cast<void**>(&originalSprites)) == MH_OK) {
        if (MH_EnableHook(sprites) != MH_OK) {
            MH_RemoveHook(sprites);
            originalSprites = nullptr;
        }
    }
    WriteLog(originalSprites ? "H2 original HUD sprites and fonts use the tracked wrist layout."
                             : "H2 wrist HUD sprite hook unavailable; native screen layout active.");
    loadoutLayoutReady = InstallLoadoutLayout();
    WriteLog(loadoutLayoutReady ? "H2 equipment menu layout and hit tests installed."
                                : "H2 equipment menu uses native layout.");
    // The compass front and back bypass the ordinary HUD widget renderer.
    // Scope the two shared geometry methods to these adjacent native calls.
    constexpr unsigned char compassBackCall[] = {0x52, 0x8b, 0x11, 0x52, 0x8b, 0xcb,
                                                 0xff, 0x90, 0x80, 1,    0,    0};
    constexpr unsigned char compassFaceCall[] = {0x50, 0x8d, 0x86, 0x84, 0, 0, 0,    0x50,
                                                 0x8d, 0x86, 0x9d, 0,    0, 0, 0x50, 0x53,
                                                 0x8b, 0xcd, 0xff, 0x92, 8, 2, 0,    0};
    const auto compassBack = image + H2ExeProfile::Rva(0x16315b);
    const auto compassFace = image + H2ExeProfile::Rva(0x163173);
    if (Matching(compassBack, compassBackCall, sizeof(compassBackCall)) &&
        Matching(compassFace, compassFaceCall, sizeof(compassFaceCall))) {
        compassBackgroundReturn = compassBack + sizeof(compassBackCall);
        compassFaceReturn = compassFace + sizeof(compassFaceCall);
    }
    constexpr unsigned char stressCall[] = {0x8b, 0x8e, 0x89, 6,    0,    0,    0x8b, 0x11, 0x55,
                                            0x50, 0x57, 0x53, 0xff, 0x92, 0xc4, 0,    0,    0};
    const auto stress = image + H2ExeProfile::Rva(0x162b69);
    if (Matching(stress, stressCall, sizeof(stressCall)))
        stressReturn = stress + sizeof(stressCall);
    WriteLog(InstallCarryPose() ? "H2 tracked anesthetic carry pose installed."
                                : "H2 native anesthetic carry pose retained.");
    // H2 11AD90 applies damage, death checks and pain sound first; the sole
    // call at 11AEA4 starts the living player's separate hit reaction clip.
    // Keep all other uses of this shared animation method unchanged.
    const unsigned char hitCall[] = {0x8B, 0x86, 0x09, 0x02, 0,    0, 0x8B, 0x16, 0x6A, 1,    0x50, 0x8B,
                                     0xCE, 0xFF, 0x92, 0x18, 0x02, 0, 0,    0x5F, 0x5E, 0xC2, 4,    0};
    const unsigned char hitTarget[] = {0x64, 0xA1, 0, 0, 0, 0, 0x6A, 0xFF, 0x68, 0xBB, 0xE3, 0x62, 0};
    void* hitTargetAddress = reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x7EFB0));
    if (Matching(image + H2ExeProfile::Rva(0x11AE97), hitCall, sizeof hitCall) &&
        Matching(image + H2ExeProfile::Rva(0x7EFB0), hitTarget, sizeof hitTarget) &&
        MH_CreateHook(hitTargetAddress, reinterpret_cast<void*>(&HitAnimationHook),
                      reinterpret_cast<void**>(&originalHitAnimation)) == MH_OK) {
        if (MH_EnableHook(hitTargetAddress) == MH_OK) {
            hitAnimationHookInstalled = true;
            WriteLog("H2 living-player hit animation filter installed.");
        } else {
            MH_RemoveHook(hitTargetAddress);
            WriteLog("H2 hit animation filter unavailable; native reaction retained.");
        }
    } else
        WriteLog("H2 hit animation signatures mismatch; native reaction retained.");
    if (H2DialogCamera::Install(image, log))
        H2DialogCamera::applyView = ApplyDialogView;
    return true;
}
Frame CurrentFrame() {
    struct CachedFrame {
        Frame value;
        std::uint32_t revision = 0;
        bool initialized = false;
    };
    static thread_local CachedFrame cache;
    // Geometry callbacks ask for the same camera thousands of times per eye.
    // A published revision allows those readers to reuse their private copy.
    const auto revision = frameRevision.load(std::memory_order_acquire);
    if (!cache.initialized || cache.revision != revision) {
        AcquireSRWLockShared(&frameLock);
        cache.value = frame;
        cache.revision = frameRevision.load(std::memory_order_relaxed);
        cache.initialized = true;
        ReleaseSRWLockShared(&frameLock);
    }
    return cache.value;
}
void DrawWeaponOverlay(IDirect3DDevice8* device, const Frame& finished) {
    if (finished.cameraApplied)
        weaponOverlay.Draw(device, finished.pair, finished.eye);
}
void DropWeaponOverlayDevice() {
    weaponOverlay.LoseDevice();
}
void DrawWristPanel(H2WristHud::Panel panel, NativePanelDraw draw, void* object, void* renderer, void* camera,
                    const void* basis, const void* position) {
    if (panel == H2WristHud::Panel::Weapon && hudPass && hudPass->renderer == renderer &&
        (hudPass->weaponCards || (hudPass->ammunition.owned && !hudPass->equipmentVisible)))
        return;
    NativeHands::VisualTargets hands;
    NativeHands::GetVisualTargets(hands);
    const auto current = CurrentFrame();
    auto pass = MakeWristPass(panel, renderer, camera, current, hands);
    if (pass.owned && !pass.active)
        return;
    ActionSprites capture;
    if (pass.active && panel == H2WristHud::Panel::Actions) {
        capture.display = reinterpret_cast<std::uintptr_t>(object);
        const auto read = [](auto address, auto& value) { return Read(address, value); };
        if (hudPass && hudPass->weaponCards) {
            H2UIData::ActionList list;
            if (H2UIData::ReadActionList(image, capture.display, read, list) &&
                weaponOverlay.QueueActions(current.pair, current.eye, capture.display, list, pass.anchor,
                                           current.fov, NativeUI::ActionsExpanded()))
                return;
        }
        unsigned start = 0, selection = 0, count = 0;
        // SelectListDraw refresh (EXE+15BF30) colors each glyph row using
        // (first visible index + row) modulo the current action count.
        if (NativeUI::ActionsExpanded() && Read(capture.display + 0x26a6, start) &&
            Read(capture.display + 0x26aa, selection) && Read(capture.display + 0x96, count))
            capture.selection = H2WristHud::VisibleActionIndex(start, selection, count);
        pass.actions = &capture;
    }
    auto* previous = wristPass;
    const auto previousCamera = hudCamera;
    wristPass = pass.active ? &pass : nullptr;
    if (pass.active)
        hudCamera = reinterpret_cast<std::uintptr_t>(camera);
    draw(object, renderer, camera, basis, position);
    wristPass = previous;
    hudCamera = previousCamera;
    if (pass.actions)
        PaintActionPanel(pass, capture, current);
}
std::uintptr_t GameplayPlayer() {
    return lastPlayer.load();
}
std::uint32_t GameplayCameraTick() {
    return gameplayTick.load();
}
bool LastGameplayView(std::uintptr_t player, std::uint32_t ack, CameraPose& pose, float (&headRows)[9]) {
    AcquireSRWLockShared(&frameLock);
    const auto copy = gameplayView;
    ReleaseSRWLockShared(&frameLock);
    if (!VRBridge::Ready() || !player || copy.player != player || copy.recenter != ack || !copy.tick ||
        GetTickCount() - copy.tick > 120000 || !ValidatePose(copy.pose))
        return false;
    pose = copy.pose;
    std::memcpy(headRows, copy.headRows, sizeof(copy.headRows));
    return true;
}
void Published() {
    published = true;
}
bool PrepareRightEye(const Frame& left, Frame& right) {
    if (left.eye != 0 || !left.cameraApplied || !left.projectionApplied || !left.tracking.valid ||
        !RenderPoseSetter(left.renderCamera))
        return false;
    float leftOffset[3], rightOffset[3], unusedFov[4];
    right = left;
    if (!VRBridge::EyeConfig(0, leftOffset, unusedFov) || !VRBridge::EyeConfig(1, rightOffset, right.fov))
        return false;
    const Vec3 delta{rightOffset[0] - leftOffset[0], rightOffset[1] - leftOffset[1],
                     rightOffset[2] - leftOffset[2]};
    right.eyePose.position =
        Add(left.eyePose.position, Scale(MapTracking(left.eyePose.basis, delta), settings.unitsPerMetre));
    for (auto& side : right.fov)
        side *= settings.renderFovScale;
    right.eye = 1;
    right.projectionApplied = false;
    return ValidatePose(right.eyePose);
}
bool PrepareOpenGLEyes(const Frame& center, const float (&offsets)[2][3],
                       const VRIPC::EyeMetadata (&metadata)[2], Frame (&frames)[2]) {
    if (!settings.openGlReplay || !center.cameraApplied || !center.tracking.valid ||
        !RenderPoseSetter(center.renderCamera))
        return false;
    for (unsigned eye = 0; eye < 2; ++eye) {
        auto& frame = frames[eye];
        frame = center;
        const auto& offset = offsets[eye];
        const auto delta = MapTracking(center.eyePose.basis, {offset[0], offset[1], offset[2]});
        frame.eyePose.position = Add(center.eyePose.position, Scale(delta, settings.unitsPerMetre));
        if (!ValidatePose(frame.eyePose))
            return false;
        frame.eye = eye;
        std::memcpy(frame.fov, metadata[eye].fov, sizeof frame.fov);
    }
    return true;
}
void SetRenderEye(const Frame& frame) {
    eye = frame.eye;
    renderCamera = frame.renderCamera;
    WriteRenderPose(frame);
    Save(frame);
}
void RestoreRenderCamera(const Frame& left) {
    WriteRenderPose(left);
}
void Boundary() {
    previousLoadout = loadoutPanel;
    menuPanel = loadoutPanel = false;
    const auto previous = CurrentFrame();
    if (settings.openGlReplay) {
        eye = 0;
        pair.valid = false;
    } else if (published && previous.cameraApplied && previous.projectionApplied)
        eye = 1 - previous.eye;
    else {
        eye = 0;
        pair.valid = false;
    }
    if (!VRBridge::Ready()) {
        eye = 0;
        pair.valid = false;
        referenceValid = false;
    }
    if (!previous.cameraApplied || !VRBridge::Ready())
        gaitAnchor.Reset();
    if (!previous.cameraApplied || !VRBridge::Ready()) {
        NativeHands::Suspend(NativeOptic::Current() != NativeOptic::Mode::None);
        bodyFollow.Disarm();
        VRBridge::SetMovementYaw(0, 0);
    }
    published = false;
    renderCamera = 0;
    Save({});
}
Stats Snapshot() {
    Stats s;
    s.installed = installed.load();
    s.centeredReplay = s.installed && settings.openGlReplay && settings.enabled;
    s.calls = calls.load();
    s.applied = applied.load();
    s.projections = projections.load();
    s.clipUpdates = clipUpdates.load();
    s.nightvisionProjections = nightvisionProjections.load();
    s.nightvisionProjectionRejected = nightvisionProjectionRejected.load();
    for (unsigned side = 0; side < 2; ++side)
        s.nightvisionEyeProjections[side] = nightvisionEyeProjections[side].load();
    s.headAnchors = headAnchors.load();
    s.firstPersonRequests = fpRequests.load();
    s.rejected = rejected.load();
    s.source = lastSource.load();
    s.sourceVtable = lastVtable.load();
    s.stableBodyAnchorFrames = stableBodyAnchorFrames.load();
    s.nativeEyeHorizontalOffset[0] = nativeEyeOffsetX.load();
    s.nativeEyeHorizontalOffset[1] = nativeEyeOffsetZ.load();
    s.bodyEyeCompensations = bodyEyeCompensations;
    s.bodyYawConsumed = bodyYawConsumed;
    s.bodyYawError = bodyYawError;
    s.bodyYawRequest = bodyYawRequest;
    s.bodyFacingValid = bodyFacingValid;
    s.bodyFacingYaw = bodyFacingYaw;
    s.nativeViewYaw = nativeViewYaw;
    s.trackedViewYaw = trackedViewYaw;
    s.headAnchorStandingFallbacks = headAnchorStandingFallbacks.load();
    s.headAnchorMissing = headAnchorMissing.load();
    s.bodyRootFollowFrames = bodyRootFollowFrames.load();
    s.bodyRootPairResets = bodyRootPairResets.load();
    s.cameraReturnPops = cameraReturnPops.load();
    s.cameraReturnReacquisitions = cameraReturnReacquisitions.load();
    s.staleLeaseRecovered = staleLeaseRecovered.load();
    s.staleLeaseActionBlocked = staleLeaseActionBlocked.load();
    s.staleLeaseOperationBlocked = staleLeaseOperationBlocked.load();
    s.staleLeaseOwnershipBlocked = staleLeaseOwnershipBlocked.load();
    s.hitAnimationHookInstalled = hitAnimationHookInstalled;
    s.hitAnimationSuppressions = hitAnimationSuppressions;
    s.nativeCrosshairReady = nativeCrosshairReady;
    s.nativeCrosshairDraws = nativeCrosshairDraws;
    s.nativeCrosshairQueued = nativeCrosshairQueued;
    s.nativeCrosshairGeometryRejected = nativeCrosshairGeometryRejected;
    s.nativeCrosshairQueueRejected = nativeCrosshairQueueRejected;
    AcquireSRWLockShared(&frameLock);
    s.anchor = anchorWitness;
    ReleaseSRWLockShared(&frameLock);
    for (unsigned hand = 0; hand < 2; ++hand)
        s.nativeCrosshairHandQueued[hand] = nativeCrosshairHandQueued[hand];
    std::uintptr_t vt = 0, uiPlayer = 0, hud = 0, hudVt = 0, engine = 0, scene = 0;
    std::uint8_t action = 0, forced = 0, d69 = 0, d6a = 0, d7f = 0;
    std::array<std::uint32_t, 5> stack{};
    const auto player = lastPlayer.load(), ui = uiObject.load();
    s.diagnosticPlayerValid = Read(player, vt) && vt == image + H2ExeProfile::Rva(kPlayerVtableRva) &&
                              Read(player + 0x11E0, action) && Read(player + 0x11EF, forced) &&
                              Read(player + 0x11F0, stack);
    if (s.diagnosticPlayerValid) {
        s.diagnosticAction = action;
        s.diagnosticForced = forced;
        for (unsigned i = 0; i < 5; ++i)
            s.diagnosticStack[i] = stack[i];
    }
    s.diagnosticUiValid = GetTickCount() - uiTick.load() < 500 && Read(ui, vt) &&
                          vt == image + H2ExeProfile::Rva(0x25AB00) && Read(ui + 0x14C, uiPlayer) &&
                          uiPlayer == player && Read(ui + 0xD69, d69) && Read(ui + 0xD6A, d6a) &&
                          Read(ui + 0xD7F, d7f);
    if (s.diagnosticUiValid) {
        s.diagnosticUiD69 = d69;
        s.diagnosticUiD6A = d6a;
        s.diagnosticUiD7F = d7f;
        s.diagnosticHealthValid = Read(ui + 0xC28, hud) && Read(hud, hudVt) &&
                                  hudVt == image + H2ExeProfile::Rva(0x25D340) &&
                                  Read(hud + 0x671, s.diagnosticHealth);
    }
    s.diagnosticCutValid = Read(image + H2ExeProfile::Rva(0x2A8C64), engine) &&
                           Read(engine + 0x170C, scene) && Read(scene + 0xF5, s.diagnosticCutCount);
    const auto dialog = H2DialogCamera::Snapshot();
    s.dialogCameraInstalled = dialog.installed;
    s.dialogCameraActive = dialog.active;
    s.dialogCameraUpdates = dialog.updates;
    s.dialogCameraActiveUpdates = dialog.activeUpdates;
    s.dialogCameraRoutine = dialog.routine;
    s.dialogCameraOwner = dialog.owner;
    s.dialogCameraTick = dialog.tick;
    s.dialogCameraEnabled = dialog.enabled;
    s.dialogCameraSpeaking = dialog.dialog;
    s.dialogCameraLifecycleOwned = dialog.lifecycleOwned;
    s.dialogCameraScene = dialog.scene;
    s.renderCamera = lastRender.load();
    s.player = lastPlayer.load();
    s.playerMode = playerMode.load();
    s.gameplayTick = gameplayTick.load();
    s.cpuProjects = cpuProjects.load();
    s.cpuUnprojects = cpuUnprojects.load();
    s.hudLayouts = hudLayouts.load();
    s.hudWidgets = hudWidgets.load();
    return s;
}
bool CinematicActive() {
    if (H2DialogCamera::Active())
        return true;
    // CutSequence starts increment Scene+F5 at4917CE/491B5F and decrements it
    // on native completion at492385. Lockpicking does not use this counter.
    std::uintptr_t engine = 0, scene = 0;
    std::uint32_t count = 0;
    return Read(image + H2ExeProfile::Rva(0x2A8C64), engine) && Read(engine + 0x170C, scene) &&
           Read(scene + 0xF5, count) && H2ViewPolicy::CutSequence(count);
}
long InputContext() {
    std::uintptr_t engine = 0, database = 0;
    std::uint8_t paused = 0, loading = 0, changing = 0;
    const bool databaseValid =
        Read(image + H2ExeProfile::Rva(0x2A8C64), engine) && Read(engine + 0x98, database);
    if (databaseValid &&
        ((Read(database + 0xBAA, loading) && loading) || (Read(database + 0xBA9, changing) && changing)))
        return VRIPC::kInputSuspended;
    const auto player = lastPlayer.load();
    std::uintptr_t vt = 0;
    const bool validPlayer = Read(player, vt) && vt == image + H2ExeProfile::Rva(kPlayerVtableRva);
    const auto ui = uiObject.load();
    std::uintptr_t uiPlayer = 0;
    const bool validUi = GetTickCount() - uiTick.load() < 500 && Read(ui, vt) &&
                         vt == image + H2ExeProfile::Rva(0x25AB00) && Read(ui + 0x14C, uiPlayer) &&
                         validPlayer && uiPlayer == player;
    std::uintptr_t hud = 0, hudVt = 0;
    int health = 100;
    const bool dead = validUi && Read(ui + 0xC28, hud) && Read(hud, hudVt) &&
                      hudVt == image + H2ExeProfile::Rva(0x25D340) && Read(hud + 0x671, health) &&
                      health == 0;
    const bool isPaused = databaseValid && Read(database + 0xB9C, paused) && paused;
    // Native inventory open 13ADF7 pauses the engine itself. A validated
    // active CUI/list is more specific than the shared pause flag.
    if (H2UIData::InventoryContext(false, dead,
                                   validUi && H2UIData::InventoryOpen(image, ui, [](auto at, auto& value) {
                                       return Read(at, value);
                                   })))
        return VRIPC::kInputInventory;
    const auto priority = H2ViewPolicy::PreemptContext(isPaused, dead, CinematicActive());
    if (priority == H2ViewPolicy::PriorityContext::Menu)
        return VRIPC::kInputMenu;
    if (priority == H2ViewPolicy::PriorityContext::Cinematic)
        return VRIPC::kInputCinematic;
    std::uint8_t map = 0;
    if (validPlayer && Read(player + 0xD45, map) && map)
        return VRIPC::kInputMap;
    if (validUi) {
        std::uint8_t inventory = 0, mapFlags = 0;
        if (Read(ui + 0xD6A, mapFlags) && (mapFlags & 0x80))
            return VRIPC::kInputMap;
        if (Read(ui + 0xD69, inventory) && H2ViewPolicy::InventoryPanel(inventory))
            return VRIPC::kInputInventory;
    }
    const auto optic = NativeOptic::Current(validPlayer ? player : 0);
    if (optic == NativeOptic::Mode::Rifle)
        return VRIPC::kInputOptic;
    if (optic == NativeOptic::Mode::Binocular)
        return VRIPC::kInputBinocular;
    if (optic == NativeOptic::Mode::Keyhole)
        return VRIPC::kInputKeyhole;
    return validPlayer ? VRIPC::kInputGame : VRIPC::kInputUnknown;
}
bool MenuActive() {
    const auto context = InputContext();
    return context != VRIPC::kInputUnknown && context != VRIPC::kInputGame &&
           !(context == VRIPC::kInputInventory && NativeInventory::Active());
}
void ResearchTick() {
}
} // namespace NativeCamera
