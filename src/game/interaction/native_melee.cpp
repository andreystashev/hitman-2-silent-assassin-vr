#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <MinHook.h>
#include "native_melee.hpp"
#include "h2_melee_motion.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "h2_weapon_scale_ownership.hpp"
#include "game/player/native_body.hpp"
#include "game/player/native_camera.hpp"
#include "native_grip.hpp"
#include "game/player/native_hands.hpp"
#include "native_reload_audio.hpp"
#include "native_weapon_scale.hpp"
#include "native_world_items.hpp"
#include "game/vr_bridge.hpp"
#include <atomic>
#include <cstdio>

extern "C" {
void* H2PointBlankOriginal = nullptr;
void* H2PointBlankFirePath = nullptr;
void* H2PointBlankPoseOriginal = nullptr;
void* H2PointBlankPosePath = nullptr;
bool __cdecl H2UsePointBlankFire(std::uintptr_t player, std::uintptr_t item);
bool __cdecl H2UsePointBlankPose(std::uintptr_t player, std::uintptr_t item);
}
namespace {
using namespace NativeCameraMath;
using namespace H2MeleeMotion;
std::uintptr_t image = 0;
float units = 100.f;
bool installed = false;
NativeMelee::Log impactLog = nullptr;
struct Engine {
    std::uintptr_t scene = 0, db = 0, world = 0, resources = 0;
    std::uint32_t gameTick = 0;
};
struct Held {
    std::uintptr_t object = 0, base = 0;
    std::uint32_t reference = 0;
    Tool tool = Tool::None;
};
struct Hand {
    Held held;
    Edge blade;
    Vec3 gripMarker{};
    Gesture gesture;
    Sample impactSample;
    bool shapeValid = false;
    Vec3 impactPoint{};
    bool touchingImpact = false;
};
Hand hands[2];
struct RecentImpact {
    std::uint32_t victim = 0, tick = 0;
    Vec3 direction{};
};
RecentImpact recentImpacts[2];
std::uintptr_t trackedPlayer = 0, trackedScene = 0;
std::uint32_t trackedRecenter = 0;
std::atomic<unsigned long> swings[2]{}, contacts[2]{}, hits[2]{};
std::atomic<unsigned long> suppressedAttacks{0};
std::atomic<unsigned long> pointBlankRedirects{0};
bool pointBlankInstalled = false;
std::atomic<unsigned long> fistHits[2]{};
std::atomic<unsigned long> fistKnockouts{0};
std::atomic<unsigned long> throwKnockouts{0};
std::atomic<unsigned long> knockoutAnimations{0};
std::atomic<unsigned long> throwAnimations{0};
std::atomic<std::uint32_t> lastWeapon{0}, lastTarget{0};
struct Flight {
    std::uintptr_t item = 0, scene = 0;
    std::uint32_t reference = 0;
    Edge edge{}, localBlade{};
    DWORD started = 0, updated = 0;
    float travel = 0.f;
    Tool tool = Tool::None;
    bool useBlade = false;
};
std::array<Flight, 8> flights;
unsigned nextFlight = 0;
struct PendingKnockout {
    std::uint32_t reference = 0;
    std::uintptr_t actor = 0, scene = 0;
    DWORD issued = 0;
    bool thrown = false;
};
std::array<PendingKnockout, 4> pendingKnockouts;
struct ImpactReaction {
    std::uint32_t reference = 0;
    std::uintptr_t actor = 0, scene = 0, player = 0;
    DWORD updated = 0;
    unsigned observed = 0;
    Vec3 point{}, direction{};
    bool thrown = false, armed = false, playing = false, attempted = false;
    std::uintptr_t segment = 0, clip = 0;
    unsigned playbackId = 0, redirects = 0;
    std::uint32_t gameTick = 0;
    unsigned observedTicks = 0;
    bool scriptRequested = false, scriptStarted = false;
};
// Native NPC actions and tracked contacts run on the gameplay thread.
thread_local std::array<ImpactReaction, 8> impactReactions;

// H2's COLI and the contact payload from the original CloseCombatHit action.
// Its damage message is delivered by the actor, which owns health, reactions and death.
struct Collision {
    Vec3 origin{}, delta{};
    std::uint32_t reserved[4]{};
    Vec3 point{};
    float fraction = 1.f;
    std::uint32_t geometry = 0, material = 0, face = 0, reference = 0;
    float triangle[9]{};
    std::uint8_t enabled = 1, padding[3]{};
};
#pragma pack(push, 1)
struct Damage {
    std::uint32_t kind = 8, flags = 0;
    Vec3 point{}, direction{};
    std::uint8_t alternate = 0;
    float strength = 1.f;
    std::uint32_t unused = 0, attacker = 0, tail = 0;
};
#pragma pack(pop)
static_assert(sizeof(Collision) == 0x70 && offsetof(Collision, reference) == 0x44);
static_assert(sizeof(Damage) == 0x31 && offsetof(Damage, strength) == 0x21 &&
              offsetof(Damage, attacker) == 0x29);
struct Contact {
    std::uintptr_t actor = 0;
    Vec3 point{}, direction{};
    float fraction = 1.f;
};
bool PlayImpactClip(const Contact& contact);
bool PlayPalmReaction(const Contact& contact);
using Resolve = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
using Reference = std::uint32_t(__thiscall*)(void*, void*);
using Trace = bool(__thiscall*)(void*, Collision*, int, int, int, bool, bool);
using Flags = void(__thiscall*)(void*, unsigned, unsigned);
using Collect = bool(__thiscall*)(Contact*, std::uintptr_t, const Vec3*, const Vec3*, float);
using Sweep = bool(__thiscall*)(Contact*, const Vec3*, const Vec3*, float, Collect, void*);
using MessageId = std::uint16_t(__thiscall*)(void*, const char*, unsigned, const char*, unsigned);
using Send = void(__thiscall*)(void*, void*, unsigned, void*);
using Receive = void(__thiscall*)(void*, unsigned, void*, unsigned);
using Dispatch = bool(__thiscall*)(void*, void*, void*, void*, void*);
Dispatch originalDispatch = nullptr;
std::uintptr_t traceAddress = 0, flagsAddress = 0, sweepAddress = 0, messageAddress = 0, sendAddress = 0;
const char *damageName = nullptr, *nativeActionFile = nullptr;

template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T count = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), &value, sizeof value,
                             &count) &&
           count == sizeof value;
}
const auto reader = [](auto at, auto& value) { return Read(at, value); };
template <class T> T Function(std::uintptr_t address) {
    return reinterpret_cast<T>(address);
}
void* Object(std::uintptr_t address) {
    return reinterpret_cast<void*>(address);
}
template <std::size_t Size> bool Match(std::uintptr_t address, const unsigned char (&expected)[Size]) {
    unsigned char bytes[Size]{};
    return Read(address, bytes) && !std::memcmp(bytes, expected, Size);
}
bool Class(std::uintptr_t object, std::uint32_t id) {
    std::uintptr_t table = 0;
    if (!Read(object + 0xC, table))
        return false;
    for (unsigned i = 0; i < 24 && table; ++i) {
        std::uint32_t type = 0;
        if (!Read(table + 0x23, type))
            return false;
        if (type == id)
            return true;
        if (!Read(table + 0xC, table))
            return false;
    }
    return false;
}
std::uintptr_t Entity(const Engine& engine, std::uint32_t reference) {
    return reference ? Function<Resolve>(image + H2ExeProfile::Rva(0x24330))(Object(engine.db), reference)
                     : 0;
}
std::uint32_t Ref(const Engine& engine, std::uintptr_t object) {
    const auto ref =
        Function<Reference>(image + H2ExeProfile::Rva(0x24310))(Object(engine.db), Object(object));
    return Entity(engine, ref) == object ? ref : 0;
}
bool Scene(Engine& engine) {
    std::uintptr_t system = 0, renderer = 0, table = 0, method = 0, geometry = 0, locator = 0;
    std::uint32_t flags = 0;
    return Read(image + H2ExeProfile::Rva(0x2A8C64), system) && system &&
           Read(system + 0x38, engine.gameTick) && Read(system + 0x170c, engine.scene) && engine.scene &&
           Read(system + 0x98, engine.db) && engine.db && Read(engine.db + 4, locator) && locator &&
           Read(engine.db + 0xad8, engine.world) && Read(engine.world, table) &&
           Read(table + 0x2c4, method) && method == traceAddress && Read(engine.world + 8, geometry) &&
           Read(geometry + 0x3c, flags) && !(flags & 0x400u) && Read(system + 0x18a0, renderer) && renderer &&
           Read(renderer + 0x20, engine.resources) && engine.resources;
}
Tool ItemTool(const Engine& engine, std::uintptr_t item) {
    std::uint32_t type = 0;
    std::uintptr_t name = 0;
    char text[64]{};
    return Read(item + 0x60, type) && Read(Entity(engine, type) + 4, name) && Read(name, text) &&
                   std::memchr(text, 0, sizeof text)
               ? Weapon(text)
               : Tool::None;
}
Held ToolInHand(const Engine& engine, std::uintptr_t player, const H2HandLayout::Hand& hand, int side = -1) {
    const auto item = hand.active ? Entity(engine, hand.reference) : 0;
    std::uint32_t by = 0;
    std::uintptr_t geometry = 0;
    if (!item || !Read(item + 0x64, by) || Entity(engine, by) != player || !Read(item + 8, geometry) ||
        !geometry)
        return {};
    auto tool = ItemTool(engine, item);
    if (tool == Tool::None && side >= 0)
        tool = NativeGrip::IsFirearmOwned(player, static_cast<unsigned>(side)) ? Tool::Firearm : Tool::Prop;
    return {item, geometry, hand.reference, tool};
}
bool __fastcall DispatchHook(void* actor, void*, void* item, void* state, void* equipped, void* type) {
    const auto player = reinterpret_cast<std::uintptr_t>(actor);
    const auto itemAddress = reinterpret_cast<std::uintptr_t>(item);
    std::uintptr_t table = 0, name = 0;
    char text[64]{};
    Engine engine;
    if (installed && itemAddress && type && Read(reinterpret_cast<std::uintptr_t>(type) + 4, name) &&
        Read(name, text) && std::memchr(text, 0, sizeof text) && Weapon(text) != Tool::None &&
        VRBridge::Ready() && NativeCamera::InputContext() == VRIPC::kInputGame && Read(player, table) &&
        table == image + H2ExeProfile::Rva(0x258b60) && Scene(engine)) {
        for (unsigned side = 0; side < 2; ++side) {
            H2HandLayout::Hand hand;
            if (!H2HandLayout::ReadHand(image, player, side, reader, hand) || !hand.active ||
                Entity(engine, hand.reference) != itemAddress ||
                ToolInHand(engine, player, hand).tool == Tool::None)
                continue;
            std::uint8_t fire = 0;
            if (Read(player + 0x1170, fire) && fire)
                ++suppressedAttacks;
            // H2's caller treats true as a handled weapon action.
            return true;
        }
    }
    return originalDispatch(actor, item, state, equipped, type);
}
bool InstallDispatch(std::uintptr_t entry) {
    constexpr unsigned char prologue[] = {0x64, 0xa1, 0, 0, 0, 0, 0x6a, 0xff, 0x68};
    constexpr unsigned char owner[] = {0x50, 0x64, 0x89, 0x25, 0,    0,    0,    0,    0x53, 0x55, 0x56,
                                       0x8b, 0xf1, 0x8b, 0x06, 0x57, 0xff, 0x90, 0xd4, 0x04, 0,    0};
    auto* target = Object(entry);
    if (!Match(entry, prologue) || !Match(entry + 13, owner) ||
        MH_CreateHook(target, reinterpret_cast<void*>(&DispatchHook),
                      reinterpret_cast<void**>(&originalDispatch)) != MH_OK)
        return false;
    if (MH_EnableHook(target) == MH_OK)
        return true;
    MH_RemoveHook(target);
    originalDispatch = nullptr;
    return false;
}
// UseWeapon checks the nearby-enemy field and normally branches to
// PunchAttack, returning before the normal firearm path. This seam is
// after the native exclusions for special items, with ESI=hero, EBP=item.
// Let a grip-controlled firearm reach the game's original aim/fire path.
__attribute__((naked)) void PointBlankHook() {
    __asm__ __volatile__("pushfl\n\tpushal\n\tpushl %ebp\n\tpushl %esi\n\t"
                         "call _H2UsePointBlankFire\n\taddl $8,%esp\n\ttestb %al,%al\n\tjz 1f\n\t"
                         "popal\n\tpopfl\n\txorl %eax,%eax\n\tjmp *_H2PointBlankFirePath\n\t"
                         "1: popal\n\tpopfl\n\tjmp *_H2PointBlankOriginal\n\t");
}
// The companion native pose selector would otherwise choose melee stance
// 4 for a firearm before UseWeapon runs. Its first stack argument is the
// actual ZItemWeapon, 12 bytes above ESP at this seam (two saved registers).
__attribute__((naked)) void PointBlankPoseHook() {
    __asm__ __volatile__("pushfl\n\tpushal\n\tpushl 0x30(%esp)\n\tpushl %esi\n\t"
                         "call _H2UsePointBlankPose\n\taddl $8,%esp\n\ttestb %al,%al\n\tjz 1f\n\t"
                         "popal\n\tpopfl\n\txorl %eax,%eax\n\tjmp *_H2PointBlankPosePath\n\t"
                         "1: popal\n\tpopfl\n\tjmp *_H2PointBlankPoseOriginal\n\t");
}
bool InstallPointBlank(std::uintptr_t entry, std::uintptr_t poseEntry, NativeMelee::Log log) {
    // Verify the proximity call, the complete punch-only early return,
    // and the first instruction of the original fire continuation.
    constexpr unsigned char useWeapon[] = {0x8b, 0xce, 0xe8, 0xa0, 0,    0,    0,    0x84, 0xc0, 0x74,
                                           0x11, 0x8b, 0xce, 0xe8, 0x15, 0xe3, 0xff, 0xff, 0x5f, 0x5e,
                                           0x5d, 0x5b, 0x83, 0xc4, 0x0c, 0xc2, 4,    0,    0x8b, 0x17,
                                           0x8b, 0xcf, 0xff, 0x92, 0x0c, 0x03, 0,    0};
    constexpr unsigned char proximity[] = {0x8b, 0x81, 0x10, 0x11, 0, 0, 0x85, 0xc0, 0x0f, 0x95, 0xc0, 0xc3};
    constexpr unsigned char pose[] = {0x8b, 0x86, 0x10, 0x11, 0,    0,    0x85, 0xc0, 0x74, 0x0e, 0x6a, 4,
                                      0x8b, 0xce, 0xe8, 0xa2, 0xfe, 0xff, 0xff, 0x5f, 0x5e, 0xc2, 8,    0,
                                      0x8b, 0x17, 0x8b, 0xcf, 0xff, 0x92, 0x10, 3,    0,    0};
    if (!Match(entry, useWeapon) || !Match(entry + 0xa7, proximity) || !Match(poseEntry, pose))
        return false;
    auto* site = Object(entry);
    auto* poseSite = Object(poseEntry);
    H2PointBlankFirePath = Object(entry + 0x1c);
    H2PointBlankPosePath = Object(poseEntry + 0x18);
    if (MH_CreateHook(site, reinterpret_cast<void*>(&PointBlankHook), &H2PointBlankOriginal) != MH_OK)
        return false;
    if (MH_CreateHook(poseSite, reinterpret_cast<void*>(&PointBlankPoseHook), &H2PointBlankPoseOriginal) !=
        MH_OK) {
        MH_RemoveHook(site);
        return false;
    }
    if (MH_EnableHook(site) == MH_OK && MH_EnableHook(poseSite) == MH_OK) {
        pointBlankInstalled = true;
        if (log)
            log("H2 point-blank firearm shots retain the native fire and aim pose paths.");
        return true;
    }
    MH_RemoveHook(poseSite);
    MH_RemoveHook(site);
    H2PointBlankOriginal = H2PointBlankPoseOriginal = nullptr;
    return false;
}
using LookupClip = std::uintptr_t(__thiscall*)(void*, const char*);
LookupClip AnimationLookup(std::uintptr_t table) {
    constexpr unsigned char prefix[] = {0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x5C, 0x85, 0xC0, 0x57, 0x75};
    std::uintptr_t address = 0;
    return Read(table + 0x208, address) && Match(address, prefix) ? Function<LookupClip>(address) : nullptr;
}
using ActivateSegment = std::uintptr_t(__thiscall*)(void*, std::uintptr_t, unsigned, float, float, float);
ActivateSegment originalSegment = nullptr;
std::uintptr_t actionReturn = 0, turnReturn = 0;
using ExecuteActorAnimation = std::uint32_t(__fastcall*)(void*, const char*);
ExecuteActorAnimation executeActorAnimation = nullptr;

void ImpactEvent(const ImpactReaction& reaction, const char* event) {
    if (!impactLog)
        return;
    char line[160]{};
    std::snprintf(line, sizeof line,
                  "H2 stagger target=%08x source=%s armed=%u event=%s elapsed=%u redirects=%u",
                  reaction.reference, reaction.thrown ? "throw" : "hand", unsigned(reaction.armed), event,
                  reaction.observed, reaction.redirects);
    impactLog(line);
}
void StartedStagger(ImpactReaction& reaction, const char* event) {
    if (reaction.playing)
        return;
    ImpactEvent(reaction, event);
    reaction.playing = true;
    reaction.observed = 0;
    reaction.observedTicks = 0;
    std::uintptr_t system = 0;
    if (Read(image + H2ExeProfile::Rva(0x2a8c64), system))
        Read(system + 0x38, reaction.gameTick);
    ++knockoutAnimations;
    if (reaction.thrown)
        ++throwAnimations;
}
std::uintptr_t PlayStagger(ImpactReaction& reaction, std::uintptr_t table, const char* event) {
    const auto lookup = AnimationLookup(table);
    if (!originalSegment || !lookup)
        return 0;
    auto* self = Object(reaction.actor);
    for (const auto* name : {"HitHeadFrontBig", "HitTorsoFrontBig"}) {
        const auto hit = lookup(self, name);
        unsigned mode = 0;
        if (!hit || !Read(hit + 0x7c, mode) || !StaggerAction(1, mode, reaction.observed))
            continue;
        const auto playback = originalSegment(self, hit, 1, 0.f, -1.f, 1.f);
        if (playback) {
            reaction.segment = playback;
            reaction.clip = hit;
            if (!Read(playback + 0x48, reaction.playbackId))
                reaction.segment = 0;
            StartedStagger(reaction, event);
            return playback;
        }
    }
    return 0;
}
// The stock Msg_StartAnimation path is used by scripted melee reactions.
// Request the same authored full-body hit on an armed actor so the native
// action controller owns the reaction instead of only its animation segment.
void RequestArmedStagger(ImpactReaction& reaction) {
    if (!executeActorAnimation || !reaction.armed || reaction.scriptRequested)
        return;
    std::uintptr_t table = 0;
    if (!Read(reaction.actor, table))
        return;
    const auto lookup = AnimationLookup(table);
    if (!lookup)
        return;
    for (const auto* name : {"HitHeadFrontBig", "HitTorsoFrontBig"}) {
        const auto clip = lookup(Object(reaction.actor), name);
        unsigned mode = 0;
        if (!clip || !Read(clip + 0x7c, mode) || !StaggerAction(1, mode, reaction.observed))
            continue;
        reaction.clip = clip;
        reaction.scriptRequested = true;
        executeActorAnimation(Object(reaction.actor), name);
        ImpactEvent(reaction, "native-action-request");
        return;
    }
}
// The action dispatcher reads the segment ID immediately on return.
// Animation slots are recycled, even during a single reaction. Only let
// competing actions share the exact live full-body segment for this actor.
bool StaggerLive(const ImpactReaction& reaction) {
    return LiveStaggerRecord(reaction.segment, reaction.actor, reaction.clip, reaction.playbackId, reader);
}
std::uintptr_t __fastcall StaggerHook(void* self, void*, std::uintptr_t clip, unsigned flags, float start,
                                      float end, float speed) {
    // Combat actions can cancel the hit on the very next tick. Keep the
    // native action and playback handle, replacing only its full-body clip
    // while this actor is waiting for the sleep message.
    const auto actor = reinterpret_cast<std::uintptr_t>(self);
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    // The native animation message can dispatch through a different call
    // site. Observe its exact clip and retain the real playback handle.
    if (clip)
        for (auto& reaction : impactReactions) {
            if (reaction.actor != actor || !reaction.reference || !reaction.scriptRequested ||
                reaction.scriptStarted || reaction.clip != clip)
                continue;
            const auto playback = originalSegment(self, clip, flags, start, end, speed);
            if (playback) {
                reaction.segment = playback;
                if (!Read(playback + 0x48, reaction.playbackId))
                    reaction.segment = 0;
                reaction.scriptStarted = true;
                reaction.playing = false;
                StartedStagger(reaction, "native-action");
            }
            return playback;
        }
    if ((caller == actionReturn || caller == turnReturn) && clip && (flags == 1 || flags == 5)) {
        for (auto& reaction : impactReactions) {
            if (reaction.actor != actor || !reaction.reference)
                continue;
            constexpr unsigned char turn[] = {'T', 'u', 'r', 'n', '_'};
            constexpr unsigned char hit[] = {'H', 'i', 't'};
            constexpr unsigned char aim[] = {'S', 'h', 'o', 'o', 't', '_', 'P', 'o', 's', 'e', '_'};
            const bool aiming = flags == 5 && reaction.armed && Match(clip, aim);
            if (flags != 1 && !aiming)
                break;
            if (caller == turnReturn && (!reaction.armed || !Match(clip, turn)))
                break;
            const bool nativeHit = !reaction.armed && Match(clip, hit);
            if (!reaction.armed && !nativeHit && !Match(clip, turn))
                break;
            Engine engine;
            unsigned awake = 0, mode = 0;
            std::uintptr_t table = 0;
            if (GetTickCount() - reaction.updated > 150 || !Read(clip + 0x7c, mode) ||
                (!aiming && !StaggerAction(flags, mode, reaction.observed)) || !Scene(engine) ||
                engine.scene != reaction.scene || Entity(engine, reaction.reference) != actor ||
                !Read(actor + 0x574, awake) || !awake || !Read(actor, table))
                break;
            // At fist distance the rifle pose and quick turn can arrive
            // within one tick of each other. Restarting the hit for every
            // request leaves the guard on the first frame until sleep.
            if (reaction.armed && StaggerLive(reaction)) {
                ++reaction.redirects;
                return reaction.segment;
            }
            if (aiming || caller == turnReturn || start != 0.f || end != -1.f || speed != 1.f)
                break;
            if (nativeHit) {
                const auto playback = originalSegment(self, clip, flags, start, end, speed);
                if (playback)
                    StartedStagger(reaction, "native");
                return playback;
            }
            if (const auto playback = PlayStagger(reaction, table, "action"))
                return playback;
            break;
        }
    }
    return originalSegment(self, clip, flags, start, end, speed);
}
bool InstallStagger(std::uintptr_t entry, std::uintptr_t caller) {
    constexpr unsigned char segment[] = {0x56, 0x57, 0x8b, 0x7c, 0x24, 0x0c, 0x85, 0xff, 0x8b,
                                         0xf1, 0x75, 0x07, 0x5f, 0x33, 0xc0, 0x5e, 0xc2, 0x14,
                                         0x00, 0x8a, 0x86, 0x6f, 0x06, 0,    0};
    constexpr unsigned char action[] = {0x55, 0x50, 0x57, 0xff, 0x92, 0x14, 0x02, 0, 0};
    auto* target = Object(entry);
    if (!Match(entry, segment) || !Match(caller - sizeof action, action) ||
        MH_CreateHook(target, reinterpret_cast<void*>(&StaggerHook),
                      reinterpret_cast<void**>(&originalSegment)) != MH_OK)
        return false;
    actionReturn = caller;
    const auto turn = image + (H2ExeProfile::IsSteam() ? 0x6fc59u : 0x71549u);
    constexpr unsigned char quickTurn[] = {0x6a, 0x00, 0x6a, 0x01, 0x50, 0x8b, 0xce,
                                           0xff, 0x92, 0x14, 0x02, 0x00, 0x00};
    turnReturn = Match(turn - sizeof quickTurn, quickTurn) ? turn : 0;
    if (MH_EnableHook(target) == MH_OK)
        return true;
    MH_RemoveHook(target);
    originalSegment = nullptr;
    actionReturn = 0;
    return false;
}
bool MeasureBlade(const Engine& engine, Held item, Edge& output, Vec3& grip) {
    std::array<std::uintptr_t, 65> bases{};
    unsigned count = 0;
    Vec3 low, high;
    if (!NativeWeaponScale::Marker(item.object, grip) ||
        !H2WeaponScaleOwner::Enumerate(image, item.object, reader, bases, count))
        return false;
    const bool bounds =
        H2WeaponScaleOwner::ModelBounds(bases, count, engine.resources, units, reader, low, high) &&
        EdgeFromModel(low, high, grip, units, item.tool, output);
    if (item.tool == Tool::Firearm) {
        std::uint32_t muzzleRef = 0;
        std::uintptr_t muzzle = 0;
        CameraPose local;
        if (Read(item.object + 0xAB, muzzleRef) && Read(Entity(engine, muzzleRef) + 8, muzzle) &&
            H2WeaponScaleOwner::Local(muzzle, bases[0], reader, local)) {
            H2FirearmGrip::Model model;
            auto rear = grip;
            if (NativeWeaponScale::GripModel(item.object, units, model)) {
                const auto axis = model.axes.forward;
                rear = Add(local.position, Scale(axis, Dot(Subtract(grip, local.position), axis)));
            }
            if (FirearmEdge(rear, local.position, bounds ? &output : nullptr, units, output))
                return true;
        }
    }
    if (bounds)
        return true;
    if (item.tool == Tool::Firearm)
        return false;
    // These stock rigid models use different authored local axes.
    constexpr Vec3 reaches[] = {{}, {0, 0, .19f}, {.95f, -.20f, 0}, {-.47f, .22f, 0}, {-.92f, .16f, 0}};
    const auto extent = Scale(reaches[static_cast<unsigned>(item.tool)], units);
    output = {grip, Add(grip, extent)};
    return item.tool != Tool::None;
}
struct Exclude {
    struct Entry {
        std::uintptr_t geometry = 0;
        unsigned flags = 0;
    };
    Entry saved[3]{};
    unsigned count = 0;
    bool Add(std::uintptr_t object) {
        if (!object)
            return true;
        std::uintptr_t geometry = 0;
        unsigned before = 0;
        if (count == 3 || !Read(object + 8, geometry) || !Read(geometry + 0x3c, before))
            return false;
        for (unsigned i = 0; i < count; ++i)
            if (saved[i].geometry == geometry)
                return true;
        saved[count++] = {geometry, before};
        return true;
    }
    void Begin() {
        for (unsigned i = 0; i < count; ++i)
            if (saved[i].flags & 2u)
                Function<Flags>(flagsAddress)(Object(saved[i].geometry), 0, 2);
        applied = true;
    }
    ~Exclude() {
        if (applied)
            while (count) {
                const auto& e = saved[--count];
                if (e.flags & 2u)
                    Function<Flags>(flagsAddress)(Object(e.geometry), 2, 0);
            }
    }
    bool applied = false;
};
std::uintptr_t Actor(std::uintptr_t object, std::uintptr_t player) {
    for (unsigned i = 0; i < 6 && object && object != player; ++i) {
        if (Class(object, 0x2007d0))
            return object;
        std::uintptr_t geometry = 0, parent = 0;
        if (!Read(object + 8, geometry) || !Read(geometry + 0x50, parent) || !Read(parent + 0x54, object))
            break;
    }
    return 0;
}
bool __thiscall RememberActor(Contact* contact, std::uintptr_t candidate, const Vec3* from, const Vec3* to,
                              float fraction) {
    if (!contact || !candidate || !from || !to || !std::isfinite(fraction) || fraction < 0.f ||
        fraction > 1.f || (contact->actor && fraction >= contact->fraction) || !Class(candidate, 0x2007d0))
        return true;
    const auto delta = Subtract(*to, *from);
    const float length = Length(delta);
    if (length > .001f)
        *contact = {candidate, Add(*from, Scale(delta, fraction)), Scale(delta, 1.f / length), fraction};
    return true;
}
bool Cast(const Engine& engine, Vec3 from, Vec3 to, Collision& collision) {
    collision = {};
    collision.origin = from;
    collision.delta = Subtract(to, from);
    return Length(collision.delta) > .02f &&
           Function<Trace>(traceAddress)(Object(engine.world), &collision, 0, 2, -1, true, true) &&
           Finite(collision.point) && std::isfinite(collision.fraction) && collision.fraction >= 0.f &&
           collision.fraction <= 1.f;
}
Contact Touch(const Engine& engine, std::uintptr_t player, const Stroke& stroke, Tool tool,
              const NativeWorldItems::BodyContactPoints& heldBody) {
    Contact best;
    const bool bare = HandContact(tool);
    const float radius = (bare                                      ? .085f
                          : tool == Tool::Firearm                   ? .072f
                          : tool == Tool::Axe || tool == Tool::Club ? .044f
                                                                    : .028f) *
                         units;
    const auto segments =
        bare ? 2u
             : std::clamp(static_cast<unsigned>(
                              std::ceil(Length(Subtract(stroke.to.tip, stroke.to.base)) / (.09f * units))),
                          4u, 20u);
    for (unsigned i = 0; i <= segments; ++i) {
        const float fraction = static_cast<float>(i) / segments;
        const auto from = At(stroke.from, fraction);
        auto to = At(stroke.to, fraction);
        const auto delta = Subtract(to, from);
        const auto distance = Length(delta);
        if (distance < .7f)
            continue;
        if (bare)
            to = Add(to, Scale(delta, .045f * units / distance));
        Collision world;
        const bool blocked = Cast(engine, from, to, world);
        Contact next;
        if (blocked) {
            const auto receiver = Actor(Entity(engine, world.reference), player);
            if (receiver)
                next = {receiver, world.point, Scale(delta, 1.f / distance), world.fraction};
        }
        if (!next.actor) {
            Function<Sweep>(sweepAddress)(&next, &from, &to, radius, &RememberActor, Object(player));
            if (blocked && next.fraction > world.fraction)
                next = {};
        }
        const auto path = Subtract(to, from);
        const auto limit = radius + .06f * units;
        for (unsigned point = 0; point < heldBody.count; ++point) {
            const auto at = heldBody.points[point];
            const auto t = std::clamp(Dot(Subtract(at, from), path) / Dot(path, path), 0.f, 1.f);
            if ((blocked && t > world.fraction) || (next.actor && t >= next.fraction))
                continue;
            if (Length(Subtract(at, Add(from, Scale(path, t)))) <= limit)
                next = {heldBody.actor, at, Scale(delta, 1.f / distance), t};
        }
        if (next.actor && next.actor != player && (!best.actor || next.fraction < best.fraction))
            best = next;
    }
    if (!best.actor && !bare) {
        // A thrust can start and finish with some samples already inside the
        // actor. Test the weapon span too, stopping at the first solid surface.
        const auto movement = Subtract(stroke.to.tip, stroke.from.tip);
        const auto speed = Length(movement);
        if (speed > .5f) {
            Collision wall;
            const auto& edge = stroke.to;
            const bool blocked = Cast(engine, edge.base, edge.tip, wall);
            if (blocked) {
                const auto actor = Actor(Entity(engine, wall.reference), player);
                if (actor)
                    return {actor, wall.point, Scale(movement, 1.f / speed), wall.fraction};
            }
            Function<Sweep>(sweepAddress)(&best, &edge.base, &edge.tip, radius, &RememberActor,
                                          Object(player));
            if (best.actor && (best.actor == player || (blocked && best.fraction > wall.fraction)))
                best = {};
            if (best.actor)
                best.direction = Scale(movement, 1.f / speed);
        }
    }
    return best;
}
bool KnockOutImpact(const Engine& engine, std::uintptr_t player, const Contact& contact,
                    std::uint32_t reference, bool thrown) {
    const auto victim = contact.actor;
    const auto pending = std::find_if(pendingKnockouts.begin(), pendingKnockouts.end(),
                                      [](const auto& entry) { return !entry.reference; });
    if (pending == pendingKnockouts.end() || Entity(engine, reference) != victim || !Class(victim, 0x2003e9))
        return false;
    for (const auto& entry : pendingKnockouts)
        if (entry.reference == reference)
            return false;
    std::uintptr_t table = 0, receive = 0;
    std::uint32_t awake = 0;
    const auto attacker = Ref(engine, player);
    if (!attacker || !Read(victim + 0x574, awake) || !awake || !Read(victim, table) ||
        !Read(table + 0x118, receive) || !receive)
        return false;
    const auto message =
        Function<MessageId>(messageAddress)(Object(engine.db), damageName, 0, nativeActionFile, 0xff6);
    if (!message)
        return false;
    Damage hit;
    hit.kind = 3;
    hit.strength = 24.f;
    hit.attacker = attacker;
    hit.point = contact.point;
    hit.direction = contact.direction;
    *pending = {reference, victim, engine.scene, GetTickCount(), thrown};
    Function<Receive>(receive)(Object(victim), message, &hit, 0);
    return true;
}
bool SendImpactDamage(const Engine& engine, std::uintptr_t player, const Contact& contact, unsigned kind,
                      float strength, bool viaPlayer = false) {
    const auto attacker = Ref(engine, player);
    const auto message =
        Function<MessageId>(messageAddress)(Object(engine.db), damageName, 0, nativeActionFile, 0xff6);
    if (!attacker || !message)
        return false;
    Damage hit;
    hit.kind = kind;
    hit.strength = strength;
    hit.attacker = attacker;
    hit.point = contact.point;
    hit.direction = contact.direction;
    std::uintptr_t table = 0, method = 0;
    if ((kind == 8 || kind == 9) && Class(contact.actor, 0x2003e9)) {
        CameraPose victim;
        if (!NativeBody::WorldRoot(contact.actor, reader, victim) ||
            !LocalImpact(victim, contact.point, contact.direction, hit.point, hit.direction))
            return false;
    }
    if (viaPlayer) {
        if (!Read(player, table) || !Read(table + 0x120, method) || method != sendAddress)
            return false;
        Function<Send>(method)(Object(player), Object(contact.actor), message, &hit);
    } else {
        if (!Read(contact.actor, table) || !Read(table + 0x118, method) || !method)
            return false;
        Function<Receive>(method)(Object(contact.actor), message, &hit, 0);
    }
    return true;
}
void CountKnockout(std::uintptr_t actor, std::uint32_t reference, bool thrown) {
    if (thrown)
        ++throwKnockouts;
    else
        ++fistKnockouts;
    NativeWorldItems::ObserveKnockout(actor, reference);
    // An NPC who gets back up can receive a new hit immediately.
    for (auto& impact : recentImpacts)
        if (impact.victim == reference)
            impact = {};
}
bool StartImpactReaction(const Engine& engine, std::uintptr_t player, const Contact& contact,
                         std::uint32_t reference, DWORD now, bool thrown) {
    if (!Class(contact.actor, 0x2003e9) || Entity(engine, reference) != contact.actor)
        return false;
    for (const auto& reaction : impactReactions)
        if (reaction.reference == reference && reaction.scene == engine.scene)
            return false;
    for (const auto& pending : pendingKnockouts)
        if (pending.reference == reference && pending.scene == engine.scene)
            return false;
    std::uint32_t awake = 0;
    if (!Read(contact.actor + 0x574, awake) || !awake)
        return false;
    const auto slot = std::find_if(impactReactions.begin(), impactReactions.end(),
                                   [](const auto& reaction) { return !reaction.reference; });
    if (slot == impactReactions.end())
        return false;
    // Route all blunt knockouts through the native hit receiver. A queued
    // overlay clip could be replaced by the NPC's aim or movement update.
    const bool armed = NativeWorldItems::NpcHasFirearm(contact.actor);
    *slot = {reference, contact.actor, engine.scene,      player, now,
             0,         contact.point, contact.direction, thrown, armed};
    slot->gameTick = engine.gameTick;
    if (!SendImpactDamage(engine, player, contact, 2, 12.f, true)) {
        *slot = {};
        return false;
    }
    if (!slot->playing)
        ImpactEvent(*slot, "pending");
    RequestArmedStagger(*slot);
    return true;
}
void FinishImpactReactions(const Engine& engine, std::uintptr_t player, DWORD now) {
    for (auto& reaction : impactReactions) {
        if (!reaction.reference)
            continue;
        if (reaction.scene != engine.scene || reaction.player != player ||
            Entity(engine, reaction.reference) != reaction.actor) {
            reaction = {};
            continue;
        }
        std::uint32_t conscious = 0;
        if (!Read(reaction.actor + 0x574, conscious)) {
            reaction = {};
            continue;
        }
        if (!conscious) {
            CountKnockout(reaction.actor, reaction.reference, reaction.thrown);
            reaction = {};
            continue;
        }
        const bool gameplay = NativeCamera::InputContext() == VRIPC::kInputGame;
        AdvanceStaggerClock(reaction.gameTick, engine.gameTick, gameplay, reaction.observedTicks);
        reaction.gameTick = engine.gameTick;
        reaction.observed = StaggerMilliseconds(reaction.observedTicks);
        reaction.updated = now;
        if (!gameplay)
            continue;
        const Contact contact{reaction.actor, reaction.point, reaction.direction};
        if (NeedsStaggerClip(reaction.armed, reaction.playing, reaction.attempted, reaction.observed)) {
            reaction.attempted = true;
            std::uintptr_t table = 0;
            if (Read(reaction.actor, table) && PlayStagger(reaction, table, "direct"))
                continue;
            ImpactEvent(reaction, "missing-clip");
        }
        const unsigned stagger = StaggerDuration(reaction.armed, reaction.playing);
        if (reaction.observed < stagger)
            continue;
        if (KnockOutImpact(engine, player, contact, reaction.reference, reaction.thrown)) {
            ImpactEvent(reaction, "sleep");
            reaction = {};
        } else if (reaction.observed >= stagger + 240)
            reaction = {};
    }
}
void TickThrows(const Engine& engine, std::uintptr_t player, DWORD now) {
    for (auto& flight : flights) {
        if (!flight.reference)
            continue;
        std::uint32_t owner = 0;
        CameraPose current;
        if (flight.scene != engine.scene || now - flight.started > 1300 ||
            Entity(engine, flight.reference) != flight.item || !Read(flight.item + 0x64, owner) || owner ||
            !NativeBody::WorldRoot(flight.item, reader, current)) {
            flight = {};
            continue;
        }
        const auto dt = now - flight.updated;
        if (dt < 8)
            continue;
        const auto from = flight.edge;
        const auto at = [&](Vec3 local) {
            return Add(current.position, NativeBody::Transform(current.basis, local));
        };
        const Edge to = flight.useBlade ? Edge{at(flight.localBlade.base), at(flight.localBlade.tip)}
                                        : Edge{current.position, current.position};
        flight.edge = to;
        flight.updated = now;
        const auto distance =
            std::max(Length(Subtract(to.base, from.base)), Length(Subtract(to.tip, from.tip)));
        if (dt > 150 || distance > 2.2f * units) {
            flight = {};
            continue;
        }
        if (distance < .01f * units)
            continue;
        flight.travel += distance;
        const float speed = distance * 1000.f / (dt * units);
        if (speed < 1.05f || flight.travel < .04f * units)
            continue;
        Exclude excluded;
        if (!excluded.Add(player) || !excluded.Add(flight.item))
            continue;
        excluded.Begin();
        const Stroke motion{from, to, speed};
        const auto contact = Touch(engine, player, motion, flight.useBlade ? flight.tool : Tool::Palm, {});
        if (!contact.actor)
            continue;
        const auto target = Ref(engine, contact.actor);
        const auto thrown = flight.reference;
        const auto object = flight.item;
        const bool cutting = Cutting(flight.tool);
        flight = {};
        if (!target)
            continue;
        NativeWorldItems::ObserveThrownImpact(object, thrown, current, now);
        // A flying item can intersect a ragdoll or a limb being dragged.
        // Never reissue a player attack or start a second stagger for that
        // collision. Direct, intentional blade strikes still use Deliver.
        const bool npc = Class(contact.actor, 0x2003e9);
        std::uint32_t awake = 0;
        if (npc && !Read(contact.actor + 0x574, awake))
            continue;
        const bool body = npc && !awake;
        const bool hit =
            body      ? NativeWorldItems::ImpactBody(contact.actor, contact.point, contact.direction, speed)
            : cutting ? SendImpactDamage(engine, player, contact, 9, 1.f)
                      : StartImpactReaction(engine, player, contact, target, now, true);
        if (impactLog) {
            char line[192]{};
            std::snprintf(line, sizeof line,
                          "H2 throw item=%08x target=%08x route=%s accepted=%u point=(%.1f,%.1f,%.1f)",
                          thrown, target,
                          body      ? "body-contact"
                          : cutting ? "blade"
                                    : "stagger",
                          unsigned(hit), contact.point.x, contact.point.y, contact.point.z);
            impactLog(line);
        }
        if (hit) {
            lastTarget = target;
            lastWeapon = thrown;
            NativeReloadAudio::Play(
                nullptr, cutting ? NativeReloadAudio::Cue::BladeHit : NativeReloadAudio::Cue::BluntHit, 1);
        }
    }
}
void UpdateKnockouts(const Engine& engine, DWORD now) {
    for (auto& pending : pendingKnockouts) {
        if (!pending.reference)
            continue;
        // The stock stagger can outlast the camera transition that began it.
        if (pending.scene != engine.scene || Entity(engine, pending.reference) != pending.actor ||
            now - pending.issued > 5000) {
            pending = {};
            continue;
        }
        std::uint32_t conscious = 0;
        if (!Read(pending.actor + 0x574, conscious) || conscious)
            continue;
        CountKnockout(pending.actor, pending.reference, pending.thrown);
        pending = {};
    }
}
bool PlayImpactClip(const Contact& contact) {
    constexpr unsigned char playPrefix[] = {0x8B, 0x54, 0x24, 0x08, 0x8B, 0x01, 0x68, 0, 0,   0x80,
                                            0x3F, 0x68, 0,    0,    0x80, 0xBF, 0x6A, 0, 0x52};
    std::uintptr_t table = 0, play = 0;
    if (!Read(contact.actor, table) || !Read(table + 0x21c, play) || !Match(play, playPrefix))
        return false;
    const auto clip = AnimationLookup(table);
    if (!clip)
        return false;
    CameraPose pose;
    if (!NativeBody::WorldRoot(contact.actor, reader, pose))
        return {};
    const Vec3 forward = Scale(pose.basis.forward, -1.f);
    const auto outward = Cross(Vec3{0.f, 1.f, 0.f}, forward);
    const bool rear = Dot(contact.direction, forward) > 0.f;
    const bool right = Dot(Subtract(contact.point, pose.position), outward) > 0.f;
    const char* flinch = right ? (rear ? "HitShoulderRightBack" : "HitShoulderRightFront")
                               : (rear ? "HitShoulderLeftBack" : "HitShoulderLeftFront");
    using Play = std::uintptr_t(__thiscall*)(void*, std::uintptr_t, unsigned);
    void* actor = Object(contact.actor);
    const char* choices[] = {flinch,
                             rear ? "HitTorsoBack" : "HitTorsoFront",
                             rear ? "UB_HitTorsoBack" : "UB_HitTorsoFront",
                             "HitTorsoBackSmall",
                             "HitTorsoFrontSmall",
                             "HitShoulderRightFront",
                             "HitShoulderLeftBack"};
    for (const auto* name : choices) {
        const auto reaction = clip(actor, name);
        if (reaction && Function<Play>(play)(actor, reaction, 1))
            return true;
    }
    return {};
}
bool Deliver(const Engine& engine, std::uintptr_t player, Held item, const Contact& contact,
             const Stroke& stroke) {
    const auto victim = Ref(engine, contact.actor);
    if (!victim)
        return false;
    const bool npc = Class(contact.actor, 0x2003e9);
    std::uint32_t conscious = 0;
    if (npc && !Read(contact.actor + 0x574, conscious))
        return false;
    if (Cutting(item.tool) || item.tool == Tool::Club) {
        const unsigned kind = Cutting(item.tool) ? 9u : 8u;
        const float strength = std::clamp(.45f + stroke.speed * .14f, .65f, 1.15f);
        if (Entity(engine, item.reference) != item.object ||
            !SendImpactDamage(engine, player, contact, kind, strength, true))
            return false;
    } else if (npc && !conscious) {
        if (!NativeWorldItems::ImpactBody(contact.actor, contact.point, contact.direction, stroke.speed))
            return false;
    } else if (item.tool == Tool::Palm) {
        if (!npc || !PlayImpactClip(contact))
            return false;
    } else if (item.tool == Tool::Firearm || item.tool == Tool::Fist || item.tool == Tool::Prop) {
        if (!StartImpactReaction(engine, player, contact, victim, GetTickCount(), false))
            return false;
    } else
        return false;
    lastWeapon = item.reference;
    lastTarget = victim;
    return true;
}
Sample HandSample(Edge blade, const CameraPose& mounted, const CameraPose& wrist, const Hands::Pose& raw,
                  unsigned side) {
    const auto world = [&](Vec3 p) { return Add(mounted.position, NativeBody::Transform(mounted.basis, p)); };
    const auto vec = [](const float* p) { return Vec3{p[0], p[1], p[2]}; };
    const float mirror = side ? -1.f : 1.f;
    const auto position = vec(raw.position);
    const auto local = [&](Vec3 p) {
        const auto relative = Scale(Subtract(p, wrist.position), 1.f / units);
        return Add(position, Add(Scale(vec(raw.rotation), mirror * Dot(relative, wrist.basis.forward)),
                                 Add(Scale(vec(raw.rotation + 3), -mirror * Dot(relative, wrist.basis.up)),
                                     Scale(vec(raw.rotation + 6), -Dot(relative, wrist.basis.right)))));
    };
    const Edge edge{world(blade.base), world(blade.tip)};
    return {raw.tick, edge, {local(edge.base), local(edge.tip)}};
}
} // namespace

static bool TrackedPointBlankFirearm(std::uintptr_t player, std::uintptr_t item) {
    std::uintptr_t table = 0;
    unsigned nearby = 0;
    if (!installed || !item || !VRBridge::Ready() || !Read(player + 0x1110, nearby) || !nearby ||
        !Read(player, table) || table != image + H2ExeProfile::Rva(0x258b60))
        return false;
    const auto context = NativeCamera::InputContext();
    if (context != VRIPC::kInputGame && context != VRIPC::kInputOptic)
        return false;
    Engine engine;
    if (!Scene(engine))
        return false;
    const auto side = H2HandLayout::OwnedHand(image, player, item, reader,
                                              [&](auto reference) { return Entity(engine, reference); });
    return side >= 0 && NativeGrip::IsFirearmOwned(player, static_cast<unsigned>(side));
}
extern "C" __attribute__((used, force_align_arg_pointer)) bool __cdecl
H2UsePointBlankFire(std::uintptr_t player, std::uintptr_t item) {
    if (!TrackedPointBlankFirearm(player, item))
        return false;
    ++pointBlankRedirects;
    return true;
}
extern "C" __attribute__((used, force_align_arg_pointer)) bool __cdecl
H2UsePointBlankPose(std::uintptr_t player, std::uintptr_t item) {
    return TrackedPointBlankFirearm(player, item);
}
namespace NativeMelee {
void MissionRestarted() {
    hands[0] = hands[1] = {};
    recentImpacts[0] = recentImpacts[1] = {};
    flights = {};
    nextFlight = 0;
    pendingKnockouts = {};
    impactReactions = {};
    trackedPlayer = trackedScene = 0;
    trackedRecenter = 0;
}
bool ReachClear(std::uintptr_t player, std::uintptr_t target, Vec3 from, Vec3 to, bool floorPickup,
                std::uintptr_t otherBody) {
    Engine engine;
    Exclude excluded;
    if (!installed || !Finite(from) || !Finite(to) || !Scene(engine) || !excluded.Add(player))
        return true;
    if (otherBody != target && !excluded.Add(otherBody))
        return false;
    excluded.Begin();
    Collision hit;
    if (!Cast(engine, from, to, hit) || Length(Subtract(to, hit.point)) < .025f * units)
        return true;
    auto object = Entity(engine, hit.reference);
    for (unsigned depth = 0; depth < 8 && object; ++depth) {
        if (object == target)
            return true;
        // A fallen actor can still intercept the ray above a dropped gun.
        // Trace once more with that actor excluded so walls still block Grip.
        if (floorPickup && Class(object, 0x2003e9)) {
            unsigned awake = 0;
            Exclude body;
            if (!Read(object + 0x574, awake) || awake || !body.Add(object))
                return false;
            body.Begin();
            return ReachClear(player, target, from, to, false);
        }
        std::uintptr_t geometry = 0, parent = 0;
        if (!Read(object + 8, geometry) || !Read(geometry + 0x50, parent) || !Read(parent + 0x54, object))
            break;
    }
    return false;
}
bool ReachContact(std::uintptr_t player, std::uintptr_t ignored, Vec3 from, Vec3 to, float& fraction,
                  std::uintptr_t otherBody) {
    Engine engine;
    Exclude excluded;
    if (!installed || !Finite(from) || !Finite(to) || !Scene(engine) || !excluded.Add(player) ||
        !excluded.Add(ignored) || !excluded.Add(otherBody))
        return false;
    excluded.Begin();
    Collision hit;
    if (!Cast(engine, from, to, hit))
        return false;
    fraction = hit.fraction;
    return true;
}
bool ConstrainHead(std::uintptr_t player, Vec3 origin, Vec3 travel, const NativeHeadContact::Volume& volume,
                   float& fraction) {
    Engine engine;
    Exclude excluded;
    if (!installed || !player || !Scene(engine) || !excluded.Add(player))
        return false;
    for (unsigned side = 0; side < 2; ++side) {
        H2HandLayout::Hand hand;
        if (!H2HandLayout::ReadHand(image, player, side, reader, hand) ||
            (hand.active && !excluded.Add(Entity(engine, hand.reference))))
            return false;
    }
    excluded.Begin();
    return NativeHeadContact::Sweep(
        origin, travel, volume, units,
        [&](Vec3 from, Vec3 to, NativeHeadContact::Hit& out) {
            Collision hit;
            if (!Cast(engine, from, to, hit) || Actor(Entity(engine, hit.reference), player))
                return true;
            const auto& t = hit.triangle;
            const Vec3 edge1{t[3] - t[0], t[4] - t[1], t[5] - t[2]},
                edge2{t[6] - t[0], t[7] - t[1], t[8] - t[2]};
            auto normal = Cross(edge1, edge2);
            const auto length = Length(normal);
            if (!std::isfinite(length) || length < .001f)
                return false;
            out = {true, hit.point,
                   Scale(normal, Dot(normal, Subtract(to, from)) > 0.f ? -1.f / length : 1.f / length)};
            return true;
        },
        fraction);
}
void ConstrainWrist(std::uintptr_t player, unsigned side, Vec3 shoulder, CameraPose& wrist) {
    Engine engine;
    H2HandLayout::Hand hand;
    Exclude excluded;
    const auto travel = Subtract(wrist.position, shoulder);
    const auto span = Length(travel);
    if (!installed || side > 1 || !std::isfinite(span) || span < .12f * units || !Scene(engine) ||
        !H2HandLayout::ReadHand(image, player, side, reader, hand) || !excluded.Add(player) ||
        !excluded.Add(hand.active ? Entity(engine, hand.reference) : 0))
        return;
    excluded.Begin();
    Collision hit;
    const auto actor = [&](const Collision& contact) {
        return Actor(Entity(engine, contact.reference), player) != 0;
    };
    const auto surfaceNormal = [](const Collision& contact, Vec3 direction) {
        const auto& v = contact.triangle;
        const auto normal = Cross(Subtract({v[3], v[4], v[5]}, {v[0], v[1], v[2]}),
                                  Subtract({v[6], v[7], v[8]}, {v[0], v[1], v[2]}));
        const float length = Length(normal);
        return std::isfinite(length) && length > .01f
                   ? Scale(normal, Dot(normal, direction) > 0.f ? -1.f / length : 1.f / length)
                   : Vec3{};
    };
    const auto direction = Scale(travel, 1.f / span);
    constexpr float clearance = .029f;
    if (Cast(engine, shoulder, wrist.position, hit) && !actor(hit)) {
        const auto safe =
            Add(shoulder, Scale(direction, std::max(0.f, span * hit.fraction - clearance * units)));
        const auto normal = surfaceNormal(hit, direction);
        if (Dot(normal, normal) > .5f) {
            const auto beyond = Subtract(wrist.position, hit.point);
            const auto slide = Add(wrist.position, Scale(normal, clearance * units - Dot(beyond, normal)));
            wrist.position = (!Cast(engine, safe, slide, hit) || actor(hit)) ? slide : safe;
        } else
            wrist.position = safe;
    }
    const auto& model = hands[side];
    if (!hand.active || model.held.reference != hand.reference || !model.shapeValid ||
        model.held.tool != Tool::Firearm)
        return;
    const auto barrel = wrist.basis.right;
    const float length =
        std::clamp(Length(Subtract(model.blade.tip, model.blade.base)), .08f * units, 1.2f * units);
    const auto muzzle = Add(wrist.position, Scale(barrel, length));
    if (!Cast(engine, wrist.position, muzzle, hit) || actor(hit))
        return;
    const auto normal = surfaceNormal(hit, barrel);
    const auto correction = Dot(normal, normal) > .5f ? normal : Scale(barrel, -1.f);
    const float penetration = std::max(0.f, -Dot(Subtract(muzzle, hit.point), correction));
    const auto adjusted =
        Add(wrist.position, Scale(correction, std::min(.29f * units, penetration + clearance * units)));
    if (!Cast(engine, wrist.position, adjusted, hit))
        wrist.position = adjusted;
}
bool Install(float scale, Log log) {
    impactLog = log;
    if (installed)
        return true;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!image || !std::isfinite(scale) || scale <= 0.f)
        return false;
    const bool steam = H2ExeProfile::IsSteam();
    const auto address = [&](unsigned gog, unsigned app) { return image + (steam ? app : gog); };
    traceAddress = address(0x56080, 0x547a0);
    flagsAddress = address(0x1bbfa0, 0x1bac80);
    sweepAddress = address(0x127f00, 0x126550);
    messageAddress = address(0x206e0, 0x1eed0);
    sendAddress = address(0x3e420, 0x3cbe0);
    const auto dispatch = address(0x127a36, 0x126086);
    constexpr unsigned char trace[] = {0x8b, 0x41, 8,    0x8b, 0x48, 0x3c, 0xc1, 0xe9, 0x0a,
                                       0x83, 0xec, 0x48, 0xf6, 0xd1, 0xf6, 0xc1, 1};
    constexpr unsigned char flags[] = {0x53, 0x55, 0x8b, 0x6c, 0x24, 0x10, 0x56, 0xbb,
                                       0,    0x20, 0,    0,    0x85, 0xeb, 0x57};
    constexpr unsigned char sweep[] = {0x81, 0xec, 0x90, 4,    0,    0,    0x53, 0x55,
                                       0x56, 0x8d, 0x44, 0x24, 0x20, 0x57, 0x8b, 0xe9};
    constexpr unsigned char send[] = {0x53, 0x8b, 0x5c, 0x24, 0x10, 0x55, 0x8b, 0x6c,
                                      0x24, 0x10, 0x56, 0x8b, 0x74, 0x24, 0x10};
    constexpr unsigned char call[] = {0x8b, 0x4e, 0x0c, 0x50, 0x51, 0x8b, 0x4e, 8, 0xff, 0x97, 0x20, 1, 0, 0};
    unsigned char opcode = 0;
    std::int32_t delta = 0;
    unsigned name = 0, file = 0;
    constexpr char expected[] = "MSG_DAMAGE";
    char actual[sizeof expected]{};
    if (!Match(traceAddress, trace) || !Match(flagsAddress, flags) || !Match(sweepAddress, sweep) ||
        !Match(sendAddress, send) || !Read(dispatch, opcode) || opcode != 0xe8 ||
        !Read(dispatch + 1, delta) || dispatch + 5 + delta != messageAddress || !Match(dispatch + 5, call) ||
        !Read(dispatch - 4, name) || !Read(dispatch - 11, file) || !Read(name, actual) ||
        std::memcmp(actual, expected, sizeof expected))
        return false;
    damageName = reinterpret_cast<const char*>(name);
    nativeActionFile = reinterpret_cast<const char*>(file);
    units = scale;
    installed = true;
    if (!InstallDispatch(address(0x11cd00, 0x11b300)) && log)
        log("H2 native melee trigger filter unavailable.");
    if (!InstallPointBlank(address(0x11d8e9, 0x11bee9), address(0x11c38b, 0x11a98b), log) && log)
        log("H2 point-blank firearm routing unavailable.");
    if (!InstallStagger(address(0x664c0, 0x64bd0), address(0x189f47, 0x188bf7)) && log)
        log("H2 armed stagger unavailable. Using the native short hit response.");
    const auto execute = address(0x1276f0, 0x125d40);
    constexpr unsigned char gogExecute[] = {0xa1, 0x64, 0x8c, 0x6a, 0, 0x56, 0x57, 0x6a, 0,    0x52,
                                            0x68, 0x89, 0x0f, 0,    0, 0x68, 0xf8, 2,    0x69, 0};
    constexpr unsigned char steamExecute[] = {0xa1, 0x5c, 0x6c, 0x6a, 0, 0x56, 0x57, 0x6a, 0,    0x52,
                                              0x68, 0x89, 0x0f, 0,    0, 0x68, 0xf8, 0xe2, 0x68, 0};
    constexpr unsigned char executeTail[] = {0x8b, 0xce, 0x50, 0xff, 0x97, 0x18, 1, 0, 0, 0x5f, 0x5e, 0xc3};
    if ((H2ExeProfile::IsSteam() ? Match(execute, steamExecute) : Match(execute, gogExecute)) &&
        Match(execute + 0x2a, executeTail))
        executeActorAnimation = Function<ExecuteActorAnimation>(execute);
    if (log && executeActorAnimation)
        log("H2 armed hit native animation message verified.");
    if (log)
        log("H2 tracked melee uses native scene contact and CloseCombatHit damage messages for either hand.");
    return true;
}
void TrackThrow(std::uintptr_t item, std::uint32_t reference, Vec3 origin, std::uint32_t tick) {
    Engine engine;
    if (!installed || !item || !reference || !Finite(origin) || !Scene(engine) ||
        Entity(engine, reference) != item)
        return;
    for (auto& flight : flights)
        if (flight.reference == reference)
            flight = {};
    auto& flight = flights[nextFlight++ % flights.size()];
    flight = {};
    flight.item = item;
    flight.scene = engine.scene;
    flight.reference = reference;
    flight.edge = {origin, origin};
    flight.started = flight.updated = tick;
    flight.tool = ItemTool(engine, item);
    if (!Cutting(flight.tool))
        return;
    CameraPose pose;
    Vec3 grip;
    if (NativeBody::WorldRoot(item, reader, pose) &&
        MeasureBlade(engine, {item, 0, reference, flight.tool}, flight.localBlade, grip)) {
        const auto at = [&](Vec3 local) {
            return Add(pose.position, NativeBody::Transform(pose.basis, local));
        };
        flight.edge = {at(flight.localBlade.base), at(flight.localBlade.tip)};
        flight.useBlade = true;
    }
}
void Tick(std::uintptr_t player, bool gameplay, unsigned reservedGrip) {
    if (!installed)
        return;
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    const auto now = GetTickCount();
    Hands::TrackingFrame raw;
    NativeHands::VisualTargets tracking;
    Engine engine;
    std::uintptr_t table = 0;
    unsigned mode = 0;
    std::uint8_t action = 1;
    if (!Read(player, table) || table != image + H2ExeProfile::Rva(0x258b60) || !Scene(engine)) {
        hands[0] = {};
        hands[1] = {};
        flights = {};
        trackedPlayer = trackedScene = 0;
        return;
    }
    UpdateKnockouts(engine, now);
    if (!VRBridge::Ready()) {
        impactReactions = {};
        hands[0] = {};
        hands[1] = {};
        flights = {};
        trackedPlayer = trackedScene = 0;
        return;
    }
    FinishImpactReactions(engine, player, now);
    // The victim owns a reaction that the game has already accepted.
    // Desktop focus only gates new tracked attacks.
    if (process != GetCurrentProcessId()) {
        hands[0] = {};
        hands[1] = {};
        flights = {};
        trackedPlayer = trackedScene = 0;
        return;
    }
    TickThrows(engine, player, now);
    if (!gameplay || !Read(player + 0x11f0, mode) || mode != 1 || !Read(player + 0x11e0, action) || action ||
        !NativeHands::GetVisualTargets(tracking, raw) || tracking.player != player || !tracking.tick ||
        now - tracking.tick > 100 || !raw.present || !raw.mounted) {
        hands[0] = {};
        hands[1] = {};
        trackedPlayer = trackedScene = 0;
        return;
    }
    if (trackedPlayer != player || trackedScene != engine.scene || trackedRecenter != tracking.recenter) {
        hands[0] = {};
        hands[1] = {};
        trackedPlayer = player;
        trackedScene = engine.scene;
        trackedRecenter = tracking.recenter;
        recentImpacts[0] = recentImpacts[1] = {};
    }
    H2HandLayout::Hand native[2];
    if (!H2HandLayout::ReadHand(image, player, 0, reader, native[0]) ||
        !H2HandLayout::ReadHand(image, player, 1, reader, native[1]))
        return;
    CameraPose socket;
    unsigned primary = 1;
    if (NativeGrip::SupportSocket(player, socket, &primary))
        reservedGrip |= 1u << (1 - primary);
    const auto supplyGrip = NativeWorldItems::SupplyGripMask();
    for (unsigned side = 0; side < 2; ++side) {
        auto& hand = hands[side];
        const auto& controller = raw.hands[side];
        auto item = ToolInHand(engine, player, native[side], side);
        if (!native[side].active) {
            if (supplyGrip & (1u << side)) {
                NativeWorldItems::HeldVisualProp supply;
                if (NativeWorldItems::ReadHeldVisualProp(side, supply) && supply.opaque &&
                    supply.player == player) {
                    const auto reference = Ref(engine, supply.object);
                    std::uintptr_t geometry = 0;
                    if (reference && Read(supply.object + 8, geometry) && geometry)
                        item = {supply.object, geometry, reference, Tool::Prop};
                }
            } else
                item.tool =
                    controller.grip > (hand.held.tool == Tool::Fist ? .52f : .68f) ? Tool::Fist : Tool::Palm;
        }
        const bool bare = Bare(item.tool), handContact = HandContact(item.tool);
        if (item.tool == Tool::None || (!side && H2HandLayout::SharedItem(native[0], native[1])) ||
            !tracking.active[side] || !controller.inputValid || !Hands::Fresh(controller.pose, now) ||
            (!bare && item.tool != Tool::Firearm && !(controller.grip > .25f)) ||
            (reservedGrip & (1u << side))) {
            hand = {};
            continue;
        }
        if (hand.held.object != item.object || hand.held.reference != item.reference ||
            hand.held.base != item.base || hand.held.tool != item.tool) {
            hand = {};
            hand.held = item;
            hand.shapeValid = handContact || MeasureBlade(engine, item, hand.blade, hand.gripMarker);
        }
        const auto& wrist = tracking.pose[side];
        const auto& pose = controller.pose;
        CameraPose mount;
        Sample sample;
        if (handContact) {
            const bool fist = item.tool == Tool::Fist;
            const Edge edge{{(fist ? .105f : .050f) * units, 0, 0}, {(fist ? .105f : .132f) * units, 0, 0}};
            sample = HandSample(edge, wrist, wrist, pose, side);
        } else {
            float scale = 1.f;
            if (!hand.shapeValid || (!NativeWeaponScale::RenderedGrip(item.object, mount, scale) &&
                                     !NativeWeaponScale::StockHeldPose(item.object, mount) &&
                                     !NativeBody::WorldRoot(item.object, reader, mount))) {
                hand.gesture.Reset();
                continue;
            }
            const auto grip =
                Add(mount.position, NativeBody::Transform(mount.basis, Scale(hand.gripMarker, scale)));
            if (Length(Subtract(wrist.position, grip)) > .63f * units) {
                hand.gesture.Reset();
                continue;
            }
            const Edge model{Scale(hand.blade.base, scale), Scale(hand.blade.tip, scale)};
            sample = HandSample(model, mount, wrist, pose, side);
        }
        Stroke stroke;
        const bool moving = hand.gesture.Step(sample, units, stroke, item.tool);
        if (hand.touchingImpact) {
            if (!handContact) {
                if (WeaponClearedImpact(hand.impactSample, sample, hand.impactPoint, units)) {
                    hand.touchingImpact = false;
                    hand.gesture.Reset();
                    hand.gesture.Step(sample, units, stroke, item.tool);
                }
            } else {
                hand.touchingImpact = DistanceToEdge(hand.impactPoint, sample.world) <= .22f * units;
                hand.gesture.Hit();
            }
            continue;
        }
        if (!moving)
            continue;
        ++swings[side];
        Contact contact;
        {
            Exclude excluded;
            const auto& other = native[1 - side];
            if (!excluded.Add(player) || !excluded.Add(item.object) ||
                (other.active && !excluded.Add(Entity(engine, other.reference))))
                continue;
            excluded.Begin();
            contact =
                Touch(engine, player, stroke, item.tool, NativeWorldItems::HeldBodyContactPoints(1 - side));
            if (contact.actor && item.tool != Tool::Firearm) {
                Collision wall;
                if (Cast(engine, wrist.position, contact.point, wall) &&
                    !Actor(Entity(engine, wall.reference), player) && wall.fraction < .93f)
                    contact = {};
            }
        }
        if (!contact.actor)
            continue;
        ++contacts[side];
        const auto reference = Ref(engine, contact.actor);
        // A return stroke can still pass through the same actor after the
        // controller settles. Briefly debounce that actor across both hands.
        if (reference &&
            std::any_of(std::begin(recentImpacts), std::end(recentImpacts), [&](const auto& impact) {
                if (impact.victim != reference)
                    return false;
                const auto elapsed = pose.tick - impact.tick;
                if (HandWeapon(item.tool))
                    return elapsed < 180;
                return elapsed < 920 || (elapsed < 1500 && Dot(impact.direction, contact.direction) < -.15f);
            }))
            continue;
        if (Deliver(engine, player, item, contact, stroke)) {
            using NativeReloadAudio::Cue;
            const auto cue = bare ? Cue::FistHit : Blunt(item.tool) ? Cue::BluntHit : Cue::BladeHit;
            NativeReloadAudio::Play(nullptr, cue, side);
            if (item.tool == Tool::Fist)
                ++fistHits[side];
            if (impactLog) {
                const char* route = Cutting(item.tool)           ? "blade"
                                    : item.tool == Tool::Club    ? "club"
                                    : item.tool == Tool::Firearm ? "firearm"
                                    : item.tool == Tool::Prop    ? "prop"
                                    : item.tool == Tool::Fist    ? "fist"
                                                                 : "palm";
                char line[180]{};
                std::snprintf(line, sizeof line,
                              "H2 impact hand=%s route=%s item=%08x target=%08x speed=%.2f grip=%.2f",
                              side ? "right" : "left", route, item.reference, reference, stroke.speed,
                              controller.grip);
                impactLog(line);
            }
            hand.impactPoint = contact.point;
            hand.impactSample = sample;
            hand.touchingImpact = true;
            recentImpacts[side] = {reference, pose.tick, contact.direction};
            hand.gesture.Hit();
            ++hits[side];
        }
    }
}
Stats Snapshot() {
    return {installed,
            {swings[0], swings[1]},
            {contacts[0], contacts[1]},
            {hits[0], hits[1]},
            lastWeapon,
            lastTarget,
            suppressedAttacks,
            {fistHits[0], fistHits[1]},
            fistKnockouts,
            throwKnockouts,
            knockoutAnimations,
            throwAnimations,
            pointBlankInstalled,
            pointBlankRedirects};
}
} // namespace NativeMelee
