#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "native_optic.hpp"
#include "native_scope_math.hpp"
#include "game/player/native_hands.hpp"
#include "game/player/native_rig.hpp"
#include "game/player/native_camera.hpp"
#include "native_grip.hpp"
#include <cstdio>
#include "game/ui/native_ui.hpp"
#include "native_world_items.hpp"
#include "native_weapon.hpp"
#include "native_weapon_math.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "game/player/h2_animation_state.hpp"
#include "game/vr_bridge.hpp"
#include <atomic>
#include <cstring>
#include "game/player/native_body.hpp"
#include "game/player/native_rig_math.hpp"
extern "C" {
void* H2OpticDisableOriginal = nullptr;
void* H2OpticDisableSkip = nullptr;
void* H2OpticEnableOriginal = nullptr;
void* H2OpticEnableSkip = nullptr;
void* H2OpticMoveOriginal = nullptr;
void* H2OpticMoveWalk = nullptr;
}
namespace {
using namespace NativeCameraMath;
std::uintptr_t image = 0;
std::atomic<std::uintptr_t> controller{0};
std::atomic<DWORD> observed{0};
std::atomic<std::uint64_t> updates{0}, views{0}, entries{0}, exits{0}, nativeFireBlocked{0};
using Update = void(__thiscall*)(void*);
Update original = nullptr;
using Enter = bool(__thiscall*)(void*);
Enter originalEnter = nullptr;
using FireMessage = void(__thiscall*)(void*);
FireMessage originalFireMessage = nullptr;
using HeldRifle = std::uintptr_t(__thiscall*)(void*);
HeldRifle originalRightHeld = nullptr;
std::uintptr_t rifleSetupReturn = 0;
bool leftRifleSetup = false;
NativeOptic::Log opticLog = nullptr;
bool installed = false;
NativeScopeMath::Orientation orientation;
NativeScopeMath::Gesture gesture;
NativeScopeMath::Gesture binocularGesture;
using ToolAction = void(__thiscall*)(void*);
ToolAction useBinocular = nullptr, toggleGoggles = nullptr;
struct HeldTool {
    std::uintptr_t object = 0;
    std::uint32_t reference = 0;
    unsigned side = 0;
};
struct ToolLease {
    std::uintptr_t player = 0, scene = 0;
    HeldTool tool;
};
ToolLease binocular{}, goggles{};
DWORD binocularPending = 0, goggleDwell = 0;
HeldTool raisedGoggles;
NativeScopeMath::GoggleRemoval removeGoggles[2];
constexpr std::uintptr_t nightvisionFlag = 0x1165;
struct MovementLease {
    std::uintptr_t scope = 0, player = 0;
} movementLease;
struct OpticalAnchor {
    std::uintptr_t player = 0;
    NativeOptic::Mode mode = NativeOptic::Mode::None;
    LONG recenter = 0;
    Vec3 local{};
    bool valid = false;
} opticalAnchor;
std::uintptr_t orientationOwner = 0;
NativeOptic::Mode orientationMode = NativeOptic::Mode::None;
LONG recenter = 0;
constexpr DWORD rifleEntryWindowMs = NativeOptic::RifleEntryWindowMs;
std::uintptr_t pendingPlayer = 0, pendingWeapon = 0;
DWORD pendingTick = 0;
std::uintptr_t scopePlayer = 0, scopeWeapon = 0;
unsigned pendingSide = 2, scopeSide = 2;
SRWLOCK poseLock = SRWLOCK_INIT;
CameraPose opticalPose;
DWORD opticalTick = 0;
std::uintptr_t opticalPlayer = 0, opticalWeapon = 0;
template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T n = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof value, &n) &&
           n == sizeof value;
}
bool Match(std::uintptr_t rva, const unsigned char* expected, std::size_t size) {
    unsigned char b[32]{};
    SIZE_T n = 0;
    return size <= sizeof b &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(image + H2ExeProfile::Rva(rva)), b,
                             size, &n) &&
           n == size && H2ExeProfile::Matches(rva, b, expected, size);
}
template <std::size_t N> bool MatchEntry(std::uintptr_t address, const unsigned char (&prefix)[N]) {
    unsigned char actual[N]{};
    return address > image + H2ExeProfile::CodeBeginRva() &&
           address + N <= image + H2ExeProfile::CodeEndRva() && Read(address, actual) &&
           !std::memcmp(actual, prefix, N);
}
void InstallToolActions() {
    // The stock CUI's Binoculars/NightvisionGoggles branches call these
    // ZHM2Player methods. Each supported EXE retains the same player flag.
    const bool steam = H2ExeProfile::IsSteam();
    const auto bino = image + (steam ? 0x11bbc0 : 0x11d5c0), nvg = image + (steam ? 0x11bb00 : 0x11d500);
    constexpr unsigned char binoCode[] = {0x83, 0xec, 0x08, 0x53, 0x56, 0x8b, 0xf1, 0x8a,
                                          0x86, 0x65, 0x11, 0,    0,    0x84, 0xc0, 0x57};
    constexpr unsigned char nvgCode[] = {0x83, 0xec, 0x08, 0xa1};
    constexpr unsigned char nvgSwitch[] = {0x8a, 0x86, 0x65, 0x11, 0, 0, 0x84, 0xc0, 0x8b, 0xce};
    std::uint32_t engineGlobal = 0;
    if (MatchEntry(bino, binoCode))
        useBinocular = reinterpret_cast<ToolAction>(bino);
    if (MatchEntry(nvg, nvgCode) && Read(nvg + 4, engineGlobal) &&
        engineGlobal == image + H2ExeProfile::Rva(0x2A8C64) && MatchEntry(nvg + 0x7a, nvgSwitch))
        toggleGoggles = reinterpret_cast<ToolAction>(nvg);
}
bool Owner(std::uintptr_t self, std::uintptr_t& player, unsigned& state, std::uintptr_t& geometry,
           bool& active) {
    std::uintptr_t table = 0;
    unsigned char flag = 0;
    return Read(self + 0x186, player) && Read(player, table) &&
           table == image + H2ExeProfile::Rva(0x258B60) && Read(self + 0x6E, geometry) && geometry &&
           Read(self + 0x15A, state) && Read(self + 0x1A9, flag) && (active = (flag != 0), true);
}
// Both rifle and binocular enter the same native ScopeCamera control
// lock. Keep keyholes and independent script locks under stock ownership.
bool MobileScope(std::uintptr_t scope, std::uintptr_t player) {
    std::uintptr_t owner = 0, geometry = 0;
    unsigned state = 0;
    bool active = false;
    return Owner(scope, owner, state, geometry, active) && owner == player && (state == 1 || state == 2);
}
extern "C" bool __cdecl H2KeepOpticControls(std::uintptr_t player, std::uintptr_t scope) {
    if (!VRBridge::Ready() || !MobileScope(scope, player))
        return false;
    if (movementLease.scope == scope && movementLease.player == player)
        return true;
    unsigned locks = 0;
    std::uint8_t enabled = 0;
    if (movementLease.scope && !MobileScope(movementLease.scope, movementLease.player))
        movementLease = {};
    if (movementLease.scope || !Read(player + 0xb26, locks) || locks || !Read(player + 0xb10, enabled) ||
        !enabled)
        return false;
    movementLease = {scope, player};
    return true;
}
extern "C" bool __cdecl H2ReleaseOpticControls(std::uintptr_t player, std::uintptr_t scope) {
    if (movementLease.scope != scope || movementLease.player != player)
        return false;
    movementLease = {};
    return true;
}
#define H2_OPTIC_CONTROL_HOOK(name, decision, continuation, skip)                                            \
    __attribute__((naked)) void name() {                                                                     \
        __asm__ __volatile__("pushfl\n\tpushal\n\tpushl %edi\n\tpushl %ecx\n\tcall _" #decision              \
                             "\n\taddl $8,%esp\n\t"                                                          \
                             "testb %al,%al\n\tjz 1f\n\tpopal\n\tpopfl\n\tjmp *_" #skip "\n\t"               \
                             "1: popal\n\tpopfl\n\tjmp *_" #continuation "\n\t");                            \
    }
H2_OPTIC_CONTROL_HOOK(ScopeDisableHook, H2KeepOpticControls, H2OpticDisableOriginal, H2OpticDisableSkip)
H2_OPTIC_CONTROL_HOOK(ScopeEnableHook, H2ReleaseOpticControls, H2OpticEnableOriginal, H2OpticEnableSkip)
#undef H2_OPTIC_CONTROL_HOOK
extern "C" bool __cdecl H2UseOpticLocomotion(std::uintptr_t player, unsigned posture) {
    return posture == 2 && movementLease.player == player && VRBridge::Ready() &&
           MobileScope(movementLease.scope, player);
}
__attribute__((naked)) void ScopeMoveHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tpushl %eax\n\tpushl %esi\n\tcall _H2UseOpticLocomotion\n\taddl $8,%esp\n\t"
        "testb %al,%al\n\tjz 1f\n\tpopal\n\tpopfl\n\tjmp *_H2OpticMoveWalk\n\t"
        "1: popal\n\tpopfl\n\tjmp *_H2OpticMoveOriginal\n\t");
}
bool InstallMobileOptics() {
    constexpr unsigned char enter[] = {0x8b, 0xf0, 0x8b, 0x16, 0x8b, 0xce, 0xff, 0x92, 0x44,
                                       0x03, 0,    0,    0x83, 0xec, 0x10, 0x33, 0xc0};
    constexpr unsigned char leave[] = {0x8b, 0xf0, 0x8b, 0x16, 0x8b, 0xce, 0xff, 0x92, 0x48,
                                       0x03, 0,    0,    0xbb, 0x01, 0,    0,    0,    0x53};
    const auto start = image + H2ExeProfile::Rva(0xF06E0);
    std::array<unsigned char, 0x800> window{};
    if (!Read(start, window))
        return false;
    const auto site = [&](const auto& signature) {
        const auto first =
            std::search(window.begin(), window.end(), std::begin(signature), std::end(signature));
        if (first == window.end() ||
            std::search(first + 1, window.end(), std::begin(signature), std::end(signature)) != window.end())
            return std::uintptr_t{};
        return start + static_cast<std::uintptr_t>(first - window.begin()) + 6;
    };
    const auto disable = site(enter), enable = site(leave);
    if (!disable || !enable || disable >= enable)
        return false;
    // Player input samples the movement axes in every camera mode, but skips
    // the native locomotion dispatcher for mode 2 when controls are enabled.
    // Reuse the adjacent stock walk/turn path for our owned scope only.
    constexpr unsigned char moveCode[] = {0x8b, 0x86, 0xf0, 0x11, 0,    0,    0x83,
                                          0xf8, 1,    0x75, 0x09, 0x8b, 0xce, 0xe8};
    const auto moveBegin = image + H2ExeProfile::Rva(0x11e670);
    const auto moveEnd = image + H2ExeProfile::Rva(0x120740);
    std::array<unsigned char, 0x2400> locomotion{};
    if (moveBegin <= image || moveEnd <= moveBegin || moveEnd - moveBegin > locomotion.size())
        return false;
    const auto size = moveEnd - moveBegin;
    SIZE_T received = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(moveBegin), locomotion.data(), size,
                           &received) ||
        received != size)
        return false;
    const auto end = locomotion.begin() + size;
    const auto match = std::search(locomotion.begin(), end, std::begin(moveCode), std::end(moveCode));
    if (match == end || end - match < 28 ||
        std::search(match + 1, end, std::begin(moveCode), std::end(moveCode)) != end ||
        std::memcmp(&match[20], "\x83\xf8\x03\x75\x07\x8b\xce\xe8", 8))
        return false;
    const auto move = moveBegin + static_cast<std::uintptr_t>(match - locomotion.begin()) + 20;
    auto* first = reinterpret_cast<void*>(disable);
    auto* second = reinterpret_cast<void*>(enable);
    auto* third = reinterpret_cast<void*>(move);
    H2OpticDisableSkip = reinterpret_cast<void*>(disable + 6);
    H2OpticEnableSkip = reinterpret_cast<void*>(enable + 6);
    H2OpticMoveWalk = reinterpret_cast<void*>(move + 5);
    if (MH_CreateHook(first, reinterpret_cast<void*>(&ScopeDisableHook), &H2OpticDisableOriginal) != MH_OK)
        return false;
    if (MH_CreateHook(second, reinterpret_cast<void*>(&ScopeEnableHook), &H2OpticEnableOriginal) != MH_OK) {
        MH_RemoveHook(first);
        return false;
    }
    if (MH_CreateHook(third, reinterpret_cast<void*>(&ScopeMoveHook), &H2OpticMoveOriginal) != MH_OK) {
        MH_RemoveHook(first);
        MH_RemoveHook(second);
        return false;
    }
    if (MH_QueueEnableHook(first) == MH_OK && MH_QueueEnableHook(second) == MH_OK &&
        MH_QueueEnableHook(third) == MH_OK && MH_ApplyQueued() == MH_OK)
        return true;
    MH_RemoveHook(first);
    MH_RemoveHook(second);
    MH_RemoveHook(third);
    return false;
}
void __fastcall UpdateHook(void* self, void*) {
    ++updates;
    std::uintptr_t player = 0, geometry = 0;
    unsigned state = 0;
    bool active = false;
    if (Owner(reinterpret_cast<std::uintptr_t>(self), player, state, geometry, active)) {
        controller = reinterpret_cast<std::uintptr_t>(self);
        observed = GetTickCount();
        if (NativeScopeMath::NativeView(state, active))
            NativeUI::RefreshControls();
    }
    if (movementLease.scope == reinterpret_cast<std::uintptr_t>(self) && movementLease.player == player &&
        !VRBridge::Ready()) {
        std::uintptr_t table = 0, disable = 0;
        if (Read(player, table) && Read(table + 0x344, disable) && disable) {
            reinterpret_cast<Update>(disable)(reinterpret_cast<void*>(player));
            movementLease = {};
        }
    }
    original(self);
    // ScopeCamera continues to update while the normal gameplay CUI and its
    // input tick are paused. Follow the lease through this native update.
    const auto mode = player ? NativeOptic::Current(player) : NativeOptic::Mode::None;
    if (mode == NativeOptic::Mode::Rifle || mode == NativeOptic::Mode::Binocular) {
        NativeOptic::Tick(player, true, 0);
        if (mode == NativeOptic::Mode::Rifle && NativeOptic::Current(player) == mode)
            NativeWeapon::Tick(player);
    } else
        opticalAnchor = {};
}
std::uintptr_t Resolve(std::uint32_t ref) {
    std::uintptr_t engine = 0, db = 0;
    if (!ref || !Read(image + H2ExeProfile::Rva(0x2A8C64), engine) || !Read(engine + 0x98, db))
        return 0;
    using F = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
    return reinterpret_cast<F>(image + H2ExeProfile::Rva(0x24330))(reinterpret_cast<void*>(db), ref);
}
std::uintptr_t Scene() {
    std::uintptr_t engine = 0, scene = 0;
    if (Read(image + H2ExeProfile::Rva(0x2A8C64), engine) && engine)
        Read(engine + 0x170c, scene);
    return scene;
}
bool OwnedTool(std::uintptr_t player, std::uintptr_t item, const char* expected) {
    std::uint32_t owner = 0, type = 0;
    std::uintptr_t name = 0;
    char text[24]{};
    return item && Read(item + 0x64, owner) && Resolve(owner) == player && Read(item + 0x60, type) &&
           Read(Resolve(type) + 4, name) && Read(name, text) && std::memchr(text, 0, sizeof text) &&
           !std::strcmp(text, expected);
}
HeldTool ToolInHand(std::uintptr_t player, const H2HandLayout::Hand (&hands)[2], const char* name) {
    for (unsigned side = 0; side < 2; ++side) {
        const auto item = hands[side].active ? Resolve(hands[side].reference) : 0;
        if (OwnedTool(player, item, name))
            return {item, hands[side].reference, side};
    }
    return {};
}
NativeScopeMath::FaceSpace Face(const Hands::TrackingFrame& tracking, unsigned side, DWORD now) {
    const auto& hand = tracking.hands[side];
    if (!hand.inputValid || !Hands::Fresh(hand.pose, now))
        return {};
    const auto vec = [](const float* xyz) { return Vec3{xyz[0], xyz[1], xyz[2]}; };
    return NativeScopeMath::RelativeToFace(tracking.head.rotation, vec(tracking.head.position),
                                           vec(hand.pose.position));
}
bool ScopedHandWeapon(std::uintptr_t player, unsigned side, std::uintptr_t& item) {
    auto read = [](auto at, auto& v) { return Read(at, v); };
    H2HandLayout::Hand hand;
    std::uint32_t ref = 0;
    std::uintptr_t type = 0, table = 0, get = 0;
    unsigned char scope = 0;
    if (!H2HandLayout::ReadHand(image, player, side, read, hand) || !hand.active ||
        !(item = Resolve(hand.reference)) || !NativeWeaponMath::WeaponClass(item, read) ||
        !Read(item + 0x60, ref) || !(type = Resolve(ref)) || !Read(type, table) ||
        !Read(table + 0x30C, get) || get != image + H2ExeProfile::Rva(0x75600) || !Read(type + 0xE2, scope) ||
        scope != 1)
        return false;
    return true;
}
std::uintptr_t __fastcall ScopeRifleHook(void* self, void*) {
    // ScopeCamera's setup selects a stock SniperScopeList entry from the
    // right ZIKHAND. Supply the left rifle only for this camera query.
    const auto player = reinterpret_cast<std::uintptr_t>(self);
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    if (caller == rifleSetupReturn && player == pendingPlayer && pendingSide == 0 &&
        GetTickCount() - pendingTick <= rifleEntryWindowMs && VRBridge::Ready()) {
        std::uintptr_t item = 0;
        if (ScopedHandWeapon(player, 0, item) && item == pendingWeapon)
            return item;
    }
    return originalRightHeld(self);
}
bool InstallLeftRifleSetup() {
    constexpr unsigned char setupCall[] = {0xff, 0x92, 0xd4, 0x04, 0,    0,    0x8b, 0xe8,
                                           0x85, 0xed, 0x89, 0x6c, 0x24, 0x10, 0x74, 0x25};
    constexpr unsigned char rightHeldCode[] = {0x8b, 0x81, 0x74, 3, 0,    0,    0x81, 0xc1,
                                               0x74, 3,    0,    0, 0xff, 0x60, 0x10};
    const bool steam = H2ExeProfile::IsSteam();
    const auto setup = image + (steam ? 0xEF974 : 0xF13B4);
    const auto getter = image + (steam ? 0x7F700 : 0x81070);
    std::uintptr_t method = 0;
    if (!MatchEntry(setup, setupCall) || !MatchEntry(getter, rightHeldCode) ||
        !Read(image + H2ExeProfile::Rva(0x258B60) + 0x4D4, method) || method != getter)
        return false;
    auto* target = reinterpret_cast<void*>(getter);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&ScopeRifleHook),
                      reinterpret_cast<void**>(&originalRightHeld)) != MH_OK)
        return false;
    rifleSetupReturn = setup + 6;
    if (MH_EnableHook(target) == MH_OK)
        return true;
    rifleSetupReturn = 0;
    MH_RemoveHook(target);
    return false;
}
bool OwnedScopedWeapon(std::uintptr_t player, std::uintptr_t item) {
    std::uintptr_t table = 0;
    if (!item || !Read(player, table) || table != image + H2ExeProfile::Rva(0x258B60))
        return false;
    for (unsigned side = 0; side < 2; ++side) {
        std::uintptr_t held = 0;
        if (ScopedHandWeapon(player, side, held) && held == item)
            return true;
    }
    return false;
}
bool RifleRows(std::uintptr_t player, std::uintptr_t item, unsigned side,
               const Hands::TrackingFrame& tracking, float* rows, float* previous = nullptr,
               bool* changed = nullptr, bool commit = true, bool* supported = nullptr) {
    return NativeGrip::ControllerRotation(player, item, tracking, rows, previous, changed, commit, side,
                                          supported) &&
           NativeScopeMath::Orientation::Device(rows);
}
bool CaptureLeftAim(std::uintptr_t player, const float* rows, std::uint32_t ack) {
    CameraPose last;
    float head[9];
    NativeScopeMath::Orientation trackingToWorld;
    Basis aim;
    return NativeCamera::LastGameplayView(player, ack, last, head) &&
           trackingToWorld.Capture(head, last.basis.forward, {0, 1, 0}) && trackingToWorld.Apply(rows, aim) &&
           orientation.Capture(rows, aim.forward, {0, 1, 0});
}
bool __fastcall EnterHook(void* self, void*) {
    // Desktop StartFire queries also queue coolioSTART. VR explicitly opens
    // the optic only after the near-head gesture, through the trampoline.
    const auto item = reinterpret_cast<std::uintptr_t>(self);
    if (VRBridge::Ready()) {
        std::uintptr_t table = 0, ownerGetter = 0;
        if (Read(item, table) && Read(table + 0x2D0, ownerGetter) &&
            ownerGetter == image + H2ExeProfile::Rva(0x74190)) {
            using OwnerFn = std::uintptr_t(__thiscall*)(void*);
            const auto player = reinterpret_cast<OwnerFn>(ownerGetter)(self);
            unsigned char ready = 0;
            if (player == NativeCamera::Snapshot().player && OwnedScopedWeapon(player, item) &&
                Read(item + 0xEE, ready) && ready <= 1)
                return ready != 0;
        }
    }
    return originalEnter(self);
}
void __fastcall FireMessageHook(void* self, void*) {
    const auto item = reinterpret_cast<std::uintptr_t>(self);
    if (VRBridge::Requested() && VRBridge::Ready()) {
        std::uintptr_t table = 0, ownerGetter = 0;
        if (Read(item, table) && Read(table + 0x2D0, ownerGetter) &&
            ownerGetter == image + H2ExeProfile::Rva(0x74190)) {
            using OwnerFn = std::uintptr_t(__thiscall*)(void*);
            const auto player = reinterpret_cast<OwnerFn>(ownerGetter)(self);
            const bool scoped = OwnedScopedWeapon(player, item);
            const auto mode = NativeOptic::Current(player);
            const bool own =
                mode == NativeOptic::Mode::Rifle && ((scopePlayer == player && scopeWeapon == item) ||
                                                     (pendingPlayer == player && pendingWeapon == item));
            if (NativeScopeMath::BlockFireMessage(true, player == NativeCamera::Snapshot().player, scoped,
                                                  own)) {
                ++nativeFireBlocked;
                return;
            }
        }
    }
    originalFireMessage(self);
}
bool Exit(std::uintptr_t player) {
    std::uintptr_t actual = 0, geometry = 0, table = 0, send = 0;
    unsigned state = 0;
    bool active = false;
    std::uint16_t message = 0;
    if (!Owner(controller.load(), actual, state, geometry, active) || actual != player || !active ||
        !Read(controller.load() + 0xA4, message) || !message || !Read(geometry, table) ||
        !Read(table + 0x120, send) || send <= image + H2ExeProfile::CodeBeginRva() ||
        send >= image + H2ExeProfile::CodeEndRva())
        return false;
    // The exact native ScopeExit path at4F0500 sends this controller's A4
    // message to its parent geometry. It clears camera/held-item state itself.
    using Send = void(__thiscall*)(void*, void*, unsigned, void*);
    reinterpret_cast<Send>(send)(reinterpret_cast<void*>(geometry), reinterpret_cast<void*>(geometry),
                                 message, nullptr);
    return true;
}
void TickBinocular(std::uintptr_t player, std::uintptr_t scene, NativeOptic::Mode mode, bool allowed,
                   const H2HandLayout::Hand (&hands)[2], const Hands::TrackingFrame& tracking, bool fresh,
                   DWORD now) {
    const bool active = mode == NativeOptic::Mode::Binocular;
    if (!useBinocular || !scene || (mode != NativeOptic::Mode::None && !active)) {
        binocular = {};
        binocularGesture.Reset();
        binocularPending = 0;
        return;
    }
    if (binocular.player != player || binocular.scene != scene) {
        binocular = {player, scene, {}};
        binocularGesture.Reset();
        binocularPending = 0;
    }
    auto item = ToolInHand(player, hands, "Binoculars");
    if (active) {
        // Leave stock, keyboard-opened optics under their original controls.
        if (!binocular.tool.object)
            return;
        item = binocular.tool;
        allowed =
            allowed && Resolve(item.reference) == item.object && OwnedTool(player, item.object, "Binoculars");
        binocularPending = 0;
    } else if (!item.object) {
        binocular.tool = {};
        binocularGesture.Reset();
        binocularPending = 0;
        return;
    }
    if (binocularPending && now - binocularPending < 500)
        return;
    if (binocularPending) {
        binocularGesture.blocked = true;
        binocularPending = 0;
    }
    const auto proximity =
        NativeScopeMath::BinocularNear(fresh ? Face(tracking, item.side, now) : NativeScopeMath::FaceSpace{});
    const auto grip = tracking.hands[item.side].grip;
    const bool holding = proximity.valid && std::isfinite(grip) && grip > .25f && grip <= 1.01f;
    switch (binocularGesture.Tick(player, item.object, active, allowed && holding, proximity.valid, false,
                                  proximity, now)) {
    case NativeScopeMath::Command::Enter:
        binocular = {player, scene, item};
        binocularPending = now;
        NativeWorldItems::BeginOpticalGrips(player, tracking);
        useBinocular(reinterpret_cast<void*>(player));
        ++entries;
        break;
    case NativeScopeMath::Command::Exit:
        if (Exit(player))
            ++exits;
        break;
    default:
        break;
    }
}
unsigned TickGoggles(std::uintptr_t player, std::uintptr_t scene, NativeOptic::Mode mode, bool allowed,
                     const H2HandLayout::Hand (&hands)[2], const Hands::TrackingFrame& tracking, bool fresh,
                     unsigned reservedGrip, DWORD now) {
    if (goggles.player != player || goggles.scene != scene)
        goggles = {};
    unsigned char worn = 0;
    if (!toggleGoggles || !scene || !Read(player + nightvisionFlag, worn) || worn > 1) {
        raisedGoggles = {};
        goggleDwell = 0;
        removeGoggles[0] = removeGoggles[1] = {};
        return 0;
    }
    if (!worn)
        goggles = {};
    if (!allowed || !fresh || mode != NativeOptic::Mode::None) {
        raisedGoggles = {};
        goggleDwell = 0;
        removeGoggles[0] = removeGoggles[1] = {};
        return 0;
    }
    if (!worn) {
        removeGoggles[0] = removeGoggles[1] = {};
        const auto item = ToolInHand(player, hands, "NightvisionGoggles");
        if (!item.object || (reservedGrip & (1u << item.side)) ||
            !NativeScopeMath::GogglesNear(Face(tracking, item.side, now))) {
            raisedGoggles = {};
            goggleDwell = 0;
            return 0;
        }
        if (raisedGoggles.object != item.object || raisedGoggles.reference != item.reference) {
            raisedGoggles = item;
            goggleDwell = now;
        }
        if (now - goggleDwell >= 140) {
            goggleDwell = now;
            if (NativeWorldItems::StowInInventory(player, item.reference, item.side)) {
                toggleGoggles(reinterpret_cast<void*>(player));
                if (Read(player + nightvisionFlag, worn) && worn == 1)
                    goggles = {player, scene, item};
                else
                    NativeWorldItems::EquipFromInventory(player, item.reference, item.side);
            }
        }
        return 1u << item.side;
    }
    raisedGoggles = {};
    goggleDwell = 0;
    unsigned reserved = 0;
    for (unsigned side = 0; side < 2; ++side) {
        const auto bit = 1u << side;
        auto& removal = removeGoggles[side];
        if (hands[side].active || (reservedGrip & bit)) {
            removal = {};
            continue;
        }
        if (removal.Step(Face(tracking, side, now), side, tracking.hands[side].grip)) {
            toggleGoggles(reinterpret_cast<void*>(player));
            if (Read(player + nightvisionFlag, worn) && !worn) {
                const auto item = goggles.tool;
                goggles = {};
                if (item.object && Resolve(item.reference) == item.object &&
                    OwnedTool(player, item.object, "NightvisionGoggles"))
                    NativeWorldItems::EquipFromInventory(player, item.reference, side);
                removeGoggles[0] = removeGoggles[1] = {};
                return bit;
            }
        }
        if (removal.holding)
            reserved |= bit;
    }
    return reserved;
}
} // namespace
namespace NativeOptic {
bool Install(Log log) {
    opticLog = log;
    if (installed)
        return true;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const unsigned char update[] = {0x56, 0x8B, 0xF1, 0x8A, 0x86, 0xAF, 1, 0, 0, 0x84, 0xC0, 0x74, 0x64};
    const unsigned char entry[] = {0x83, 0xEC, 8,    0x56, 0x8B, 0xF1, 0x8B, 6,    0xFF, 0x90, 0x2C, 3,
                                   0,    0,    0x8B, 0x10, 0x8B, 0xC8, 0xFF, 0x92, 0x0C, 3,    0,    0};
    const unsigned char scoped[] = {0x8A, 0x81, 0xE2, 0, 0, 0, 0xC3};
    if (!Match(0xF06E0, update, sizeof update) || !Match(0x77D70, entry, sizeof entry) ||
        !Match(0x77E50, entry, sizeof entry) || !Match(0x75600, scoped, sizeof scoped))
        return false;
    auto* at = reinterpret_cast<void*>(image + H2ExeProfile::Rva(0xF06E0));
    if (MH_CreateHook(at, reinterpret_cast<void*>(&UpdateHook), reinterpret_cast<void**>(&original)) != MH_OK)
        return false;
    auto* enterAt = reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x77E50));
    if (MH_CreateHook(enterAt, reinterpret_cast<void*>(&EnterHook),
                      reinterpret_cast<void**>(&originalEnter)) != MH_OK) {
        MH_RemoveHook(at);
        return false;
    }
    auto* fireAt = reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x77D70));
    if (MH_CreateHook(fireAt, reinterpret_cast<void*>(&FireMessageHook),
                      reinterpret_cast<void**>(&originalFireMessage)) != MH_OK) {
        MH_RemoveHook(enterAt);
        MH_RemoveHook(at);
        return false;
    }
    if (MH_QueueEnableHook(at) != MH_OK || MH_QueueEnableHook(enterAt) != MH_OK ||
        MH_QueueEnableHook(fireAt) != MH_OK || MH_ApplyQueued() != MH_OK) {
        MH_DisableHook(at);
        MH_RemoveHook(at);
        MH_DisableHook(enterAt);
        MH_RemoveHook(enterAt);
        MH_DisableHook(fireAt);
        MH_RemoveHook(fireAt);
        return false;
    }
    installed = true;
    leftRifleSetup = InstallLeftRifleSetup();
    InstallToolActions();
    const bool mobileOptics = InstallMobileOptics();
    if (log) {
        log(mobileOptics ? "H2 mobile rifle and binocular controls verified."
                         : "H2 optical movement callsites unavailable.");
        log("H2 native ScopeCamera controller verified: rifle/binocular mono view and proximity lifecycle "
            "enabled.");
        if (leftRifleSetup)
            log("H2 native left rifle uses the stock SniperScopeList reticle and zoom.");
        if (useBinocular && toggleGoggles)
            log("H2 native tracked binocular and night-vision use verified.");
    }
    return true;
}
Mode Current(std::uintptr_t expected) {
    if (!installed || !VRBridge::Ready() || GetTickCount() - observed.load() > 250)
        return Mode::None;
    std::uintptr_t player = 0, geometry = 0;
    unsigned state = 0;
    bool active = false;
    if (!Owner(controller.load(), player, state, geometry, active) || !active ||
        (expected && player != expected))
        return Mode::None;
    return static_cast<Mode>(NativeScopeMath::NativeView(state, active));
}
bool Apply(std::uintptr_t geometry, CameraPose& pose, std::uintptr_t& player) {
    const auto mode = Current();
    std::uintptr_t actualGeometry = 0;
    unsigned state = 0;
    bool active = false;
    if (mode == Mode::None || !Owner(controller.load(), player, state, actualGeometry, active) ||
        actualGeometry != geometry || !ValidatePose(pose))
        return false;
    // Keyhole mode has an authored door-camera pose and its own mask. Capture
    // it intact as a mono view; rifle/binocular tracking must not steer it.
    if (mode == Mode::Keyhole) {
        opticalAnchor = {};
        ++views;
        return true;
    }
    const auto ack = VRBridge::RecenterAck();
    if (opticalAnchor.player != player || opticalAnchor.mode != mode || opticalAnchor.recenter != ack)
        opticalAnchor = {player, mode, ack};
    CameraPose root;
    if (NativeBody::WorldRoot(player, [](auto at, auto& value) { return Read(at, value); }, root)) {
        if (!opticalAnchor.valid) {
            opticalAnchor.local = NativeRigMath::ToModel(root, pose).position;
            opticalAnchor.valid =
                Finite(opticalAnchor.local) && Dot(opticalAnchor.local, opticalAnchor.local) < 350.f * 350.f;
        }
        if (opticalAnchor.valid)
            pose.position = Add(root.position, NativeBody::Transform(root.basis, opticalAnchor.local));
    }
    Hands::TrackingFrame tracking;
    const auto side = scopePlayer == player ? scopeSide : pendingPlayer == player ? pendingSide : 2u;
    std::uintptr_t weapon = 0;
    const bool rifle = mode == Mode::Rifle && side < 2 && ScopedHandWeapon(player, side, weapon) &&
                       weapon == (scopePlayer == player ? scopeWeapon : pendingWeapon);
    const bool sampled = NativeHands::ReadTracking(tracking);
    const auto now = GetTickCount();
    const bool fresh = sampled && Hands::Fresh(tracking.head, now) &&
                       (mode == Mode::Binocular || (rifle && Hands::Fresh(tracking.hands[side].pose, now)));
    if (orientationOwner != player || orientationMode != mode || recenter != ack) {
        orientation = {};
        orientationOwner = player;
        orientationMode = mode;
        recenter = ack;
    }
    if (fresh) {
        float rifleRows[9], previousRows[9];
        bool gripChanged = false;
        const float* rows = rifle ? tracking.hands[side].pose.rotation : tracking.head.rotation;
        if (rifle && RifleRows(player, weapon, side, tracking, rifleRows, previousRows, &gripChanged))
            rows = rifleRows;
        if (!orientation.valid) {
            CameraPose previous;
            float priorHead[9];
            if (mode == Mode::Binocular &&
                NativeCamera::LastGameplayView(player, static_cast<std::uint32_t>(ack), previous, priorHead))
                orientation.Capture(priorHead, previous.basis.forward, {0, 1, 0});
            else if (!(rifle && side == 0 && CaptureLeftAim(player, rows, static_cast<std::uint32_t>(ack))))
                orientation.Capture(rows, pose.basis.forward, {0, 1, 0});
        }
        if (gripChanged && orientation.valid)
            orientation.Rebase(previousRows, rows);
        Basis basis;
        if (orientation.Apply(rows, basis))
            pose.basis = basis;
    } else
        orientation = {};
    AcquireSRWLockExclusive(&poseLock);
    opticalPose = pose;
    opticalPlayer = player;
    opticalWeapon = weapon;
    opticalTick = now;
    ReleaseSRWLockExclusive(&poseLock);
    ++views;
    return true;
}
unsigned Tick(std::uintptr_t player, bool allowed, unsigned reservedGrip) {
    const auto mode = Current(player);
    Hands::TrackingFrame tracking;
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    H2HandLayout::Hand hands[2];
    const auto read = [](auto at, auto& value) { return Read(at, value); };
    const bool ready = installed && VRBridge::Ready();
    const bool focused = foreground == GetCurrentProcessId();
    const bool sampled = ready && focused && NativeHands::ReadTracking(tracking);
    const auto now = GetTickCount();
    const bool fresh = sampled && tracking.present && tracking.mounted && Hands::Fresh(tracking.head, now);
    unsigned toolGrip = 0;
    if (ready && focused && H2HandLayout::ReadHand(image, player, 0, read, hands[0]) &&
        H2HandLayout::ReadHand(image, player, 1, read, hands[1])) {
        const auto scene = Scene();
        const unsigned opticSide =
            mode == Mode::Binocular && binocular.player == player && binocular.tool.object
                ? binocular.tool.side
            : mode == Mode::Rifle ? RifleHand(player)
                                  : 2u;
        const unsigned released = fresh && (mode == Mode::Rifle || mode == Mode::Binocular)
                                      ? NativeWorldItems::ObserveOpticalGrips(player, tracking, opticSide)
                                      : 0;
        if (opticSide < 2 && (released & (1u << opticSide)))
            allowed = false;
        TickBinocular(player, scene, mode, allowed, hands, tracking, fresh, now);
        toolGrip = TickGoggles(player, scene, mode, allowed, hands, tracking, fresh, reservedGrip, now);
    } else {
        binocular = {};
        binocularGesture.Reset();
        binocularPending = 0;
        raisedGoggles = {};
        goggleDwell = 0;
        removeGoggles[0] = removeGoggles[1] = {};
    }
    if (!ready) {
        gesture.Reset();
        pendingPlayer = pendingWeapon = scopePlayer = scopeWeapon = 0;
        return toolGrip;
    }
    if (!focused) {
        gesture.Reset();
        pendingPlayer = pendingWeapon = 0;
        if (mode != Mode::Rifle)
            scopePlayer = scopeWeapon = 0;
        return toolGrip;
    }
    // Native camera entry may complete after the stock transition and the
    // first ScopeCamera update. Retain the requested hand through that gap.
    const bool pending =
        pendingPlayer == player && pendingSide < 2 && now - pendingTick <= rifleEntryWindowMs;
    const bool awaiting = mode == Mode::None && pending;
    if (mode == Mode::None && !awaiting) {
        if (pendingPlayer)
            gesture.blocked = true;
        pendingPlayer = pendingWeapon = scopePlayer = scopeWeapon = 0;
        orientationMode = Mode::None;
        orientation = {};
    }
    const auto vec = [](const float* xyz) { return Vec3{xyz[0], xyz[1], xyz[2]}; };
    std::uintptr_t items[2]{};
    NativeScopeMath::Proximity proximity[2];
    bool supported[2]{};
    for (unsigned hand = 0; hand < 2; ++hand) {
        std::uintptr_t item = 0;
        if ((hand == 0 && !leftRifleSetup) || !ScopedHandWeapon(player, hand, item))
            continue;
        items[hand] = item;
        float rows[9];
        if (fresh && tracking.hands[hand].inputValid && Hands::Fresh(tracking.hands[hand].pose, now) &&
            RifleRows(player, item, hand, tracking, rows, nullptr, nullptr, false, &supported[hand]))
            proximity[hand] =
                NativeScopeMath::RifleProximity(tracking.head.rotation, vec(tracking.head.position), rows,
                                                vec(tracking.hands[hand].pose.position), supported[hand]);
    }
    if (mode == Mode::Rifle) {
        if (pending && items[pendingSide] == pendingWeapon) {
            scopePlayer = player;
            scopeWeapon = pendingWeapon;
            scopeSide = pendingSide;
        } else if (scopePlayer != player && (items[0] != 0) != (items[1] != 0)) {
            // Stock mode is already live. Recover a unique held rifle when
            // the controller first became observable after the request.
            scopeSide = items[0] ? 0u : 1u;
            scopePlayer = player;
            scopeWeapon = items[scopeSide];
        }
        pendingPlayer = pendingWeapon = 0;
    }
    unsigned side = 2;
    if (mode == Mode::Rifle && scopePlayer == player && scopeSide < 2 && items[scopeSide] == scopeWeapon)
        side = scopeSide;
    else if (awaiting && items[pendingSide] == pendingWeapon)
        side = pendingSide;
    else if (mode == Mode::None && !awaiting) {
        for (unsigned hand = 0; hand < 2; ++hand)
            if (proximity[hand].valid && (side >= 2 || (proximity[hand].enter && !proximity[side].enter) ||
                                          (proximity[hand].enter == proximity[side].enter &&
                                           proximity[hand].distance < proximity[side].distance)))
                side = hand;
    }
    if (side >= 2) {
        if (mode == Mode::Rifle && scopePlayer == player && Exit(player))
            ++exits;
        else if (!awaiting)
            gesture.Reset();
        return toolGrip;
    }
    const auto item = items[side];
    H2AnimationState::Ownership ownership;
    const bool nativeAction = H2AnimationState::Capture(
        image, player, [](auto at, auto& value) { return Read(at, value); }, ownership);
    // H2 item+F1/F2 are native firing/pending-fire flags (77F50), not reload.
    // Exit the owned optic only for a verified reload action on the scoped
    // weapon or a native dual-weapon reload.
    const bool reload =
        NativeScopeMath::ScopeReload(nativeAction, ownership.kind, ownership.dualReload, side);
    const auto grip = tracking.hands[side].grip;
    const bool holding = proximity[side].valid && std::isfinite(grip) && grip > .25f && grip <= 1.01f;
    const auto command = gesture.Tick(player, item, mode == Mode::Rifle,
                                      allowed && holding && !awaiting && !binocularPending &&
                                          (mode == Mode::None || mode == Mode::Rifle),
                                      proximity[side].valid, reload, proximity[side], now);
    if (opticLog && proximity[side].valid) {
        static DWORD lastLog = 0;
        const auto& p = proximity[side];
        if (command != NativeScopeMath::Command::None ||
            (mode == Mode::None && supported[side] && p.distance < .52f && now - lastLog > 1200)) {
            char line[168]{};
            std::snprintf(
                line, sizeof line,
                "H2 scope hand=%s support=%u distance_cm=%.1f angle=%.1f enter=%u reload=%u command=%u",
                side ? "right" : "left", unsigned(supported[side]), p.distance * 100.f, p.angle,
                unsigned(p.enter), unsigned(reload), unsigned(command));
            opticLog(line);
            lastLog = now;
        }
    }
    if (command == NativeScopeMath::Command::Enter) {
        // Start at the ACTUAL constrained/clamped native wrist ray. The old
        // desktop optical heading may lag a physical turn or a two-hand hold.
        NativeRig::VisualFrame rig;
        float rows[9];
        if (NativeRig::VisualSnapshot(rig) && rig.player == player && rig.arm[side].active &&
            rig.arm[side].holding && RifleRows(player, item, side, tracking, rows) &&
            ((side == 0 &&
              CaptureLeftAim(player, rows, static_cast<std::uint32_t>(VRBridge::RecenterAck()))) ||
             orientation.Capture(rows, rig.arm[side].wrist.basis.right, {0, 1, 0}))) {
            orientationOwner = player;
            orientationMode = Mode::Rifle;
            recenter = VRBridge::RecenterAck();
            pendingPlayer = player;
            pendingWeapon = item;
            pendingSide = side;
            pendingTick = now;
            NativeWorldItems::BeginOpticalGrips(player, tracking);
            originalEnter(reinterpret_cast<void*>(item));
            ++entries;
        } else {
            // The arm solve can lag one frame when the second hand joins.
            // Retry after another dwell instead of requiring a full lower.
            gesture.requested = false;
        }
    } else if (command == NativeScopeMath::Command::Exit && Exit(player))
        ++exits;
    return toolGrip;
}
unsigned RifleHand(std::uintptr_t player) {
    if (Current(player) != Mode::Rifle)
        return 2;
    return scopePlayer == player ? scopeSide : pendingPlayer == player ? pendingSide : 2u;
}
bool Target(std::uintptr_t player, std::uintptr_t weapon, unsigned side, Vec3& target, float range) {
    if (side >= 2 || RifleHand(player) != side)
        return false;
    AcquireSRWLockShared(&poseLock);
    const auto pose = opticalPose;
    const bool fresh =
        opticalPlayer == player && opticalWeapon == weapon && GetTickCount() - opticalTick <= 100;
    ReleaseSRWLockShared(&poseLock);
    return fresh && NativeScopeMath::OpticalTarget(pose, range, target);
}
bool ExitKeyhole(std::uintptr_t player) {
    if (Current(player) != Mode::Keyhole)
        return false;
    if (!Exit(player))
        return false;
    ++exits;
    return true;
}
Stats Snapshot() {
    Stats s;
    s.updates = updates;
    s.views = views;
    s.entries = entries;
    s.exits = exits;
    s.nativeFireBlocked = nativeFireBlocked;
    s.mode = Current();
    unsigned state = 0;
    bool active = false;
    Owner(controller.load(), s.player, state, s.geometry, active);
    s.rifleHand = RifleHand(s.player);
    return s;
}
} // namespace NativeOptic
