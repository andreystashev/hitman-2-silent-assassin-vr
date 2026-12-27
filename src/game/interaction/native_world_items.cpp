#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <MinHook.h>
#include "native_world_items.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "game/player/native_camera.hpp"
#include "h2_item_motion.hpp"
#include "h2_inventory_access.hpp"
#include "h2_weapon_sight.hpp"
#include "game/vr_bridge.hpp"
#include "h2_truck_bed.hpp"
#include "h2_pair_equip_guard.hpp"
#include "game/player/h2_skeleton_reader.hpp"
#include "h2_weapon_scale_ownership.hpp"
#include "game/player/native_body.hpp"
#include "native_grip.hpp"
#include "game/player/native_hands.hpp"
#include "game/player/native_hands_math.hpp"
#include "native_optic.hpp"
#include "game/player/native_rig_math.hpp"
#include "native_melee.hpp"
#include "native_reload_audio.hpp"
#include "native_weapon.hpp"
#include "native_weapon_math.hpp"
#include "native_weapon_scale.hpp"
#include <algorithm>
#include <atomic>
#include <iterator>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <share.h>
#include <vector>

extern "C" {
void* H2ReleaseBoundsTrampoline = nullptr;
}

namespace {
using namespace NativeCameraMath;
using namespace H2ItemMotion;

constexpr std::uintptr_t playerTable = 0x258B60, bodyTable = 0x253A78;
constexpr std::uintptr_t setOwner = 0x73D00, dropItem = 0x82F70, setWorldPose = 0x3D160;
constexpr std::uintptr_t findComponent = 0x3DB70, removeComponent = 0x3DDC0, setVelocity = 0xE6520;
constexpr std::uintptr_t weaponState = 0x77F50, itemState = 0x746C0;
constexpr std::uintptr_t makeReference = 0x24310, resolveReference = 0x24330;
constexpr const char* rigidBodyName = "QRigidBody";
constexpr unsigned heroCollision = 0x20, shotCollision = 0x02;

std::uintptr_t image = 0, playerOwner = 0, sceneOwner = 0;
float units = 100.f;
bool installed = false;
NativeWorldItems::Log diagnostic = nullptr;
H2InventoryAccess::Profile inventoryProfile;
bool nativeInventoryList = false, nativeDerivedFrom = false;
std::atomic<std::uint32_t> directInventoryReads{0}, messageInventoryReads{0};
std::atomic<std::uint32_t> missionGeneration{0};
using HeroLoad = bool(__thiscall*)(void*, void*);
using HeroInit = void(__thiscall*)(void*);
HeroLoad originalHeroLoad = nullptr;
HeroInit originalHeroInit = nullptr;
using SetCollisionFlags = void(__thiscall*)(void*, unsigned, unsigned);
SetCollisionFlags setCollisionFlags = nullptr;
struct LevelBoundary {
    std::uintptr_t object = 0, geometry = 0;
};
std::array<LevelBoundary, 128> levelBoundaries{};
unsigned levelBoundaryCount = 0;
using Item = H2ItemMotion::EntityReference;
std::vector<Item> pickupIndex;
std::atomic<std::uint32_t> worldRevision{1};
std::uint32_t indexedRevision = 0;
DWORD indexedAt = 0;
std::atomic<std::uint32_t> indexedItems{0}, indexRebuilds{0}, pickupQueries{0};
std::atomic<std::uint64_t> pickupQueryMicros{0};
using WorldNext = void(__thiscall*)(void*, std::uintptr_t*);
using AttachGeom = std::uintptr_t(__thiscall*)(void*, void*, bool, bool);
using DetachGeom = std::uintptr_t(__thiscall*)(void*, void*, bool);
WorldNext nativeWorldNext = nullptr;
AttachGeom originalAttach = nullptr;
DetachGeom originalDetach = nullptr;
bool worldIndexHooks = false;
struct Truck {
    Item box, vehicle;
    Vec3 extents{};
    CameraPose localVolume{};
    H2TruckBed::Bed bed{};
    bool valid = false, modelVolume = false;
};
struct Cargo {
    Item item;
    std::uint32_t box = 0;
    H2TruckBed::Drop drop{};
    DWORD tick = 0;
};
struct Transport {
    std::array<Truck, 16> trucks{};
    unsigned count = 0;
    std::array<Cargo, 32> cargo{};
    Truck* current = nullptr;
    DWORD updated = 0, discoveryAt = 0;
} transport;
struct ReleasedCollider {
    Item item;
    std::uintptr_t component = 0, solver = 0;
    DWORD tick = 0;
    Vec3 incoming{};
    float incomingSpin = 0.f;
    bool measured = false, contactLogged = false;
    Vec3 lowPoint{};
    DWORD quietSince = 0, quietSample = 0, supportAt = 0;
    bool supported = false, restLogged = false;
    unsigned trace = 0, reportedBounces = 0;
};
thread_local std::array<ReleasedCollider, 16> releasedColliders{};
thread_local unsigned releaseColliderCursor = 0;
struct DropPlacement {
    std::uintptr_t item = 0;
    const CameraPose* pose = nullptr;
    unsigned trace = 0, rayCalls = 0;
};
thread_local DropPlacement placement;
FILE* releaseLog = nullptr;
unsigned releaseLogSequence = 0;
struct ReleaseTrace {
    Item item;
    std::uintptr_t scene = 0;
    unsigned id = 0;
    DWORD started = 0, lastSample = 0;
    Vec3 lastPosition{}, lastVelocity{};
    bool haveSample = false;
    unsigned deviations = 0;
};
std::array<ReleaseTrace, 8> releaseTraces{};
struct PoisonDrop {
    Item item;
    Vec3 pickup{};
    CameraPose last{};
    DWORD tick = 0, sample = 0, impact = 0;
    unsigned side = 0, trace = 0;
    bool hasPickup = false;
};
std::array<PoisonDrop, 8> poisonDrops{};
unsigned poisonDropCursor = 0;

using MoveItem = void(__thiscall*)(void*, const Basis*, const Vec3*);
MoveItem originalMoveItem = nullptr;
std::uintptr_t dropBoundsCaller = 0, rigidBoundsCaller = 0;
struct SupplyGrab {
    Item item;
    CameraPose original;
    Vec3 center{};
    float palmClearance = 0.f;
    std::uint32_t recenter = 0;
};
struct Hand {
    GripEdge grip;
    Motion motion;
    Item item;
    SupplyGrab supply;
    DWORD equippedAt = 0, inputAt = 0, releasedAt = 0, releaseSample = 0, nextBodyProbe = 0;
    unsigned shoulder = NoHolster, releaseSlot = NoHolster, notifiedSlot = NoHolster;
    std::uint32_t recenter = 0;
    bool objectGrip = false, wheelPreview = false;
    Impulse release{};
    CameraPose releasePose{};
};
Hand held[2];
struct OpticMount {
    Item item;
    Vec3 center{};
    bool mounted = false, binocular = false;
};
OpticMount opticMounts[2];
struct OpticalGrip {
    struct Hand {
        Item item;
        CameraPose releasePose{};
        DWORD attemptedAt = 0;
        bool released = false, posed = false;
    } hand[2];
    std::uintptr_t player = 0, scene = 0;
    DWORD started = 0;
    std::uint32_t recenter = 0;
    CameraPose localHead{};
    Quat reference{};
    bool entered = false, anchored = false;
} opticalGrip;
bool captureStartingHands = false;
bool checkStartingInventory = false;
std::uint32_t startingHands[2]{};
struct BodyPhysics {
    using Wake = void(__thiscall*)(void*);
    using Point = bool(__thiscall*)(void*, Vec3*, unsigned);
    using Pin = bool(__thiscall*)(void*, unsigned, const Vec3*);
    using Unpin = void(__thiscall*)(void*, unsigned);
    Wake wake = nullptr;
    Point point = nullptr;
    Pin pin = nullptr;
    Unpin unpin = nullptr;
    explicit operator bool() const { return wake && point && pin && unpin; }
} bodyPhysics;
struct BodyHold {
    Item actor;
    std::uintptr_t modifier = 0, ragdoll = 0, solver = 0;
    unsigned limb = 0;
    Vec3 target{}, offset{}, display{};
    DWORD lastInput = 0, lastWake = 0;
    std::uint32_t recenter = 0;
};
BodyHold bodyHolds[2];
constexpr unsigned bodyLimbs[]{10, 11, 14, 15}; // Hands and feet in the native QBody.
struct ReleasedBodyCollider {
    Item actor;
    std::uintptr_t solver = 0;
    DWORD tick = 0, poseTick = 0, lastWake = 0;
    CameraPose pose{};
    std::array<Vec3, 16> particles{};
    unsigned valid = 0;
    bool repaired = false, fromKnockout = false;
};
thread_local std::array<ReleasedBodyCollider, 8> releasedBodyColliders{};
thread_local unsigned bodyColliderCursor = 0;
using UpdateBodyBounds = void(__thiscall*)(void*, const Vec3*, const Basis*, const Vec3*, bool);
UpdateBodyBounds originalBodyBounds = nullptr;
std::uintptr_t bodyBoundsCaller = 0, rigidCachedBoundsCaller = 0;
std::array<Item, 512> sceneActors;
std::array<DWORD, 512> lootObserved{};
DWORD lootSweep = 0;
unsigned sceneActorCount = 0;
std::atomic<std::uint32_t> draggedBodies[2]{}, draggedLimbs[2]{}, bodyGrabs[2]{}, bodyReleases[2]{};
std::atomic<std::uintptr_t> draggedActors[2]{};
std::atomic<std::uintptr_t> shotgunShellGeometry{0}, shotgunShellScene{0};
std::atomic<std::uintptr_t> machineGunAmmoGeometry{0};
struct HeldContact {
    std::uintptr_t player = 0;
    Vec3 point{};
    DWORD tick = 0;
};
SRWLOCK gripContactLock = SRWLOCK_INIT;
HeldContact gripContacts[2];
struct StowedItem {
    Item item;
    bool large = false;
    DWORD visibilityCheckUntil = 0;
};
std::vector<StowedItem> shoulders[2];
std::uint32_t shoulderRevision = 0;
struct PendingRelease {
    Item item;
    Impulse impulse;
    DWORD tick = 0;
    unsigned trace = 0;
};
PendingRelease pendingReleases[2];
std::atomic<std::uint32_t> publishedHolsters[2]{}, holsterStores[2]{}, holsterDraws[2]{}, releaseCount[2]{};
std::atomic<float> releaseSpeed[2]{};
std::atomic<std::uint32_t> boundaryExclusions{0};
struct PickupCandidate {
    Item item;
    Vec3 position{};
    float score = INFINITY;
};
PickupCandidate pickupHints[2];
SRWLOCK pickupLock = SRWLOCK_INIT;
std::uintptr_t pickupPlayer = 0;
DWORD pickupTick = 0;
NativeWorldItems::PickupCaption pickupCaptions[2];
std::uint32_t pickupCaptionRefs[2]{};
DWORD pickupCaptionSince[2]{};
struct PickupShape {
    Vec3 low{}, high{};
    bool bounds = false, weapon = false, floor = false;
};
PickupShape pickupShapes[2];
float pickupFeet = std::numeric_limits<float>::quiet_NaN();
// Objects in reach of the normal world grip scan. A verb alone does not
// identify a pickup: mission scripts also use the localized pickup caption.
struct PickupRow {
    Item item{};
    std::array<char, 64> name{};
};
std::array<PickupRow, 64> pickupRows{};
unsigned pickupRowCount = 0;
unsigned pickupAttempt = 0;
DWORD pickupScan = 0, trackingAt = 0;
struct InventoryRequest {
    std::uintptr_t player = 0, scene = 0;
    std::uint32_t previous[2]{};
    unsigned side = 0;
    DWORD tick = 0;
} inventoryRequest;

template <class Value> bool Read(std::uintptr_t address, Value& value) {
    SIZE_T bytes = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value,
                             sizeof(value), &bytes) &&
           bytes == sizeof(value);
}
const auto reader = [](auto address, auto& value) { return Read(address, value); };
std::uintptr_t Address(std::uintptr_t rva) {
    const auto mapped = H2ExeProfile::Rva(rva);
    return mapped ? image + mapped : 0;
}
template <class F> F Native(std::uintptr_t rva) {
    return reinterpret_cast<F>(Address(rva));
}
bool Method(std::uintptr_t table, unsigned slot, std::uintptr_t rva) {
    std::uintptr_t value = 0;
    return Read(table + slot, value) && value && value == Address(rva);
}
std::uintptr_t CodeMethod(std::uintptr_t table, unsigned slot) {
    std::uintptr_t address = 0;
    return Read(table + slot, address) && address >= image + H2ExeProfile::CodeBeginRva() &&
                   address < image + H2ExeProfile::CodeEndRva()
               ? address
               : 0;
}
std::uintptr_t Database() {
    std::uintptr_t engine = 0, db = 0;
    return Read(Address(0x2A8C64), engine) && Read(engine + 0x98, db) ? db : 0;
}
std::uintptr_t Resolve(std::uintptr_t db, std::uint32_t reference) {
    using F = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
    return reference ? Native<F>(resolveReference)(reinterpret_cast<void*>(db), reference) : 0;
}
std::uint32_t Reference(std::uintptr_t db, std::uintptr_t object) {
    using F = std::uint32_t(__thiscall*)(void*, void*);
    const auto reference =
        Native<F>(makeReference)(reinterpret_cast<void*>(db), reinterpret_cast<void*>(object));
    return Resolve(db, reference) == object ? reference : 0;
}
template <std::size_t N> bool MatchBytes(std::uintptr_t at, const unsigned char (&expected)[N]) {
    unsigned char actual[N]{};
    return Read(at, actual) && !std::memcmp(actual, expected, N);
}

void LogRelease(unsigned id, const char* format, ...) {
    if (!releaseLog)
        return;
    std::fprintf(releaseLog, "[%lu pid=%lu drop=%u] ", GetTickCount(), GetCurrentProcessId(), id);
    va_list args;
    va_start(args, format);
    std::vfprintf(releaseLog, format, args);
    va_end(args);
    std::fputc('\n', releaseLog);
    std::fflush(releaseLog);
}
void ReleaseObjectName(std::uintptr_t object, char (&name)[80]) {
    std::uintptr_t text = 0;
    if (!Read(object + 4, text) || !Read(text, name)) {
        std::strcpy(name, "?");
        return;
    }
    name[sizeof name - 1] = 0;
    for (auto* c = name; *c; ++c)
        if (static_cast<unsigned char>(*c) < 32 || *c == '\"')
            *c = '?';
}
struct ReleaseRay {
    Vec3 origin{}, delta{};
    std::uint32_t reserved[4]{};
    Vec3 point{};
    float fraction = 1.f;
    std::uint32_t geometry = 0, material = 0, face = 0, reference = 0;
    Vec3 triangle[3]{};
    unsigned char enabled = 1, padding[3]{};
};
static_assert(sizeof(ReleaseRay) == 0x70 && offsetof(ReleaseRay, reference) == 0x44);
using TraceRay = bool(__thiscall*)(void*, ReleaseRay*, int, int, int, bool, bool);
TraceRay releaseRay = nullptr;
std::uintptr_t stockDropRayCaller = 0;
void LogReleaseRay(unsigned id, const char* event, std::uintptr_t db, int mask, bool hit,
                   const ReleaseRay& ray) {
    char name[80] = "-";
    unsigned flags = 0;
    std::uintptr_t geometry = 0;
    bool excluded = false;
    if (hit) {
        auto object = Resolve(db, ray.reference);
        if (!object)
            Read(ray.geometry + 0x54, object);
        ReleaseObjectName(object, name);
        if (!Read(object + 8, geometry) || !geometry)
            geometry = ray.geometry;
        Read(geometry + 0x3C, flags);
        for (unsigned i = 0; i < levelBoundaryCount; ++i)
            if (levelBoundaries[i].geometry == geometry) {
                excluded = true;
                break;
            }
    }
    LogRelease(id,
               "%s mask=0x%x hit=%u from=(%.2f,%.2f,%.2f) delta=(%.2f,%.2f,%.2f) point=(%.2f,%.2f,%.2f) "
               "t=%.4f collider=\"%s\" ref=0x%08x geometry=0x%08lx flags=0x%08x boundary=%u",
               event, mask, static_cast<unsigned>(hit), ray.origin.x, ray.origin.y, ray.origin.z, ray.delta.x,
               ray.delta.y, ray.delta.z, ray.point.x, ray.point.y, ray.point.z, ray.fraction, name,
               ray.reference, static_cast<unsigned long>(geometry), flags, static_cast<unsigned>(excluded));
}
bool __fastcall ObserveStockDropRay(void* world, void*, ReleaseRay* ray, int mode, int mask, int filter,
                                    bool closest, bool active) {
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    const bool hit = releaseRay(world, ray, mode, mask, filter, closest, active);
    if (placement.trace && caller == stockDropRayCaller && ray) {
        ++placement.rayCalls;
        auto captured = ReleaseRay{};
        if (Read(reinterpret_cast<std::uintptr_t>(ray), captured))
            LogReleaseRay(placement.trace, "stock_drop_ray", Database(), mask, hit, captured);
    }
    return hit;
}
bool InstallReleaseRayLog() {
    const auto target = image + (H2ExeProfile::IsSteam() ? 0x547a0 : 0x56080);
    constexpr unsigned char entry[]{0x8B, 0x41, 0x08, 0x8B, 0x48, 0x3C, 0xC1, 0xE9, 0x0A, 0x83, 0xEC, 0x48};
    if (!MatchBytes(target, entry))
        return false;
    constexpr unsigned char call[]{0xFF, 0x92, 0xC4, 0x02, 0, 0, 0x84, 0xC0, 0x0F, 0x84};
    std::array<unsigned char, 0x850> code;
    const auto drop = Address(dropItem);
    if (!Read(drop, code))
        return false;
    const auto site = std::search(code.begin(), code.end(), std::begin(call), std::end(call));
    if (site == code.end() ||
        std::search(site + sizeof call, code.end(), std::begin(call), std::end(call)) != code.end())
        return false;
    stockDropRayCaller = drop + (site - code.begin()) + 6;
    auto* address = reinterpret_cast<void*>(target);
    if (MH_CreateHook(address, reinterpret_cast<void*>(&ObserveStockDropRay),
                      reinterpret_cast<void**>(&releaseRay)) != MH_OK)
        return false;
    if (MH_EnableHook(address) == MH_OK)
        return true;
    MH_RemoveHook(address);
    releaseRay = nullptr;
    return false;
}
void ProbeRelease(unsigned id, const char* event, std::uintptr_t db, int mask, Vec3 origin, Vec3 delta) {
    if (!releaseRay || !db)
        return;
    std::uintptr_t world = 0;
    if (!Read(db + 0xAD8, world) || !world)
        return;
    ReleaseRay ray;
    ray.origin = origin;
    ray.delta = delta;
    const bool hit = releaseRay(reinterpret_cast<void*>(world), &ray, 0, mask, -1, true, true);
    LogReleaseRay(id, event, db, mask, hit, ray);
}

void ObserveReleasedItems(std::uintptr_t db, DWORD now) {
    for (auto& trace : releaseTraces) {
        if (!trace.id)
            continue;
        const DWORD age = now - trace.started;
        std::uint32_t owner = 0;
        const bool valid = trace.scene == sceneOwner &&
                           Resolve(db, trace.item.reference) == trace.item.object &&
                           Read(trace.item.object + 0x64, owner) && !owner;
        if (age >= 2600 || !valid) {
            LogRelease(trace.id, "end age_ms=%lu reason=%s", age,
                       valid ? "time_limit" : "item_changed_or_owned");
            trace = {};
            continue;
        }
        const DWORD elapsed = now - trace.lastSample;
        if (trace.haveSample && elapsed < (age < 300 ? 18u : 55u))
            continue;
        CameraPose pose;
        if (!NativeBody::WorldRoot(trace.item.object, reader, pose))
            continue;
        const auto velocity =
            trace.haveSample ? Scale(Subtract(pose.position, trace.lastPosition), 1000.f / (units * elapsed))
                             : Vec3{};
        const auto previous = trace.lastVelocity;
        const auto horizontal = Dot(Vec3{velocity.x, 0.f, velocity.z}, Vec3{previous.x, 0.f, previous.z});
        const auto deviation = age > 40 && elapsed < 120 && trace.haveSample &&
                               (horizontal < -.12f || (previous.y < -.4f && velocity.y > .18f) ||
                                Length(Subtract(velocity, previous)) > 3.f);
        LogRelease(trace.id,
                   "sample age_ms=%lu position=(%.2f,%.2f,%.2f) velocity_mps=(%.3f,%.3f,%.3f) deviation=%u",
                   age, pose.position.x, pose.position.y, pose.position.z, velocity.x, velocity.y, velocity.z,
                   static_cast<unsigned>(deviation));
        if (deviation && trace.deviations < 4) {
            ++trace.deviations;
            const auto step = Scale(previous, .11f * units);
            ProbeRelease(trace.id, "deviation_probe_shot", db, shotCollision, trace.lastPosition, step);
            ProbeRelease(trace.id, "deviation_probe_hero", db, heroCollision, trace.lastPosition, step);
            ProbeRelease(trace.id, "deviation_probe_support", db, shotCollision,
                         Add(pose.position, {0.f, .10f * units, 0.f}), {0.f, -.45f * units, 0.f});
        }
        trace.lastPosition = pose.position;
        trace.lastVelocity = velocity;
        trace.lastSample = now;
        trace.haveSample = true;
    }
}

// The native broadphase caches these low collision bits, so use its flag
// setter and restore the same objects as soon as this query has its results.
class BoundaryQuery {
    struct Entry {
        LevelBoundary boundary;
        unsigned mask;
    };
    std::array<Entry, 128> changed;
    unsigned count = 0;

  public:
    explicit BoundaryQuery(unsigned mask) {
        if (!setCollisionFlags || !mask)
            return;
        for (unsigned i = 0; i < levelBoundaryCount; ++i) {
            const auto& boundary = levelBoundaries[i];
            std::uintptr_t geometry = 0;
            unsigned flags = 0;
            if (!Read(boundary.object + 8, geometry) || geometry != boundary.geometry ||
                !Read(geometry + 0x3C, flags) || !(flags & mask))
                continue;
            changed[count++] = {boundary, flags & mask};
            setCollisionFlags(reinterpret_cast<void*>(geometry), 0, flags & mask);
        }
        if (count)
            boundaryExclusions.fetch_add(count, std::memory_order_relaxed);
    }
    ~BoundaryQuery() {
        while (count) {
            const auto& entry = changed[--count];
            std::uintptr_t geometry = 0;
            if (Read(entry.boundary.object + 8, geometry) && geometry == entry.boundary.geometry)
                setCollisionFlags(reinterpret_cast<void*>(geometry), entry.mask, 0);
        }
    }
};
bool ReleasedColliderOwned(const ReleasedCollider& release, std::uintptr_t db, DWORD now) {
    std::uintptr_t solver = 0, table = 0;
    std::uint32_t owner = 0;
    return release.item.reference && db && now - release.tick < 8000 &&
           Resolve(db, release.item.reference) == release.item.object &&
           Read(release.item.object + 0x64, owner) && !owner && Read(release.component, table) &&
           table == Address(bodyTable) && Read(release.component + 0xF9, solver) && solver == release.solver;
}
void ForgetReleasedCollider(Item item, std::uintptr_t component = 0) {
    for (auto& release : releasedColliders)
        if (release.item.reference == item.reference || (component && release.component == component))
            release = {};
}
using RigidContacts = void(__thiscall*)(void*, void*, bool);
RigidContacts originalRigidContacts = nullptr;
std::uintptr_t rigidBeforeStep = 0, rigidAfterStep = 0;
struct RigidMovement {
    std::uintptr_t particles = 0;
    std::array<Vec3, 4> current{}, steps{};
    Vec3 mean{};
    float Spin() const {
        float peak = 0.f;
        for (const auto step : steps)
            peak = std::max(peak, Length(Subtract(step, mean)));
        return peak;
    }
};
bool ReadRigidMovement(std::uintptr_t solver, RigidMovement& result) {
    unsigned count = 0;
    if (!Read(solver + 0x28, count) || count < 5 || count > 16 || !Read(solver + 0x0F, result.particles) ||
        !result.particles)
        return false;
    for (unsigned i = 0; i < result.steps.size(); ++i) {
        const auto particle = result.particles + (i + 1) * 0x34;
        Vec3 previous;
        if (!Read(particle + 0x0C, result.current[i]) || !Read(particle + 0x18, previous) ||
            !Finite(result.current[i]) || !Finite(previous))
            return false;
        auto& step = result.steps[i];
        step = Subtract(result.current[i], previous);
        if (Length(step) > 4.f * units)
            return false;
        result.mean = Add(result.mean, Scale(step, .25f));
    }
    return true;
}
bool RigidRestOnSurface(ReleasedCollider& item, const RigidMovement& motion, float spin, DWORD now) {
    if (!QuietRigidMotion(item.incoming, motion.mean, spin, units)) {
        item.quietSince = 0;
        item.supported = false;
        item.restLogged = false;
        return false;
    }
    if (!item.quietSince)
        item.quietSince = now;
    item.quietSample = now;
    item.lowPoint = *std::min_element(motion.current.begin(), motion.current.end(),
                                      [](Vec3 a, Vec3 b) { return a.y < b.y; });
    return now - item.quietSince >= 110 && item.supported && now - item.supportAt < 155;
}
void UpdateReleaseSupports(std::uintptr_t db, DWORD now) {
    for (auto& item : releasedColliders) {
        if (!item.quietSince || now - item.quietSince < 85 || now - item.quietSample > 100 ||
            (item.supportAt && now - item.supportAt < 95) || !ReleasedColliderOwned(item, db, now))
            continue;
        item.supportAt = now;
        const auto above = Add(item.lowPoint, {0.f, .085f * units, 0.f});
        const auto below = Add(item.lowPoint, {0.f, -.065f * units, 0.f});
        float contact = 0.f;
        const BoundaryQuery boundaries(shotCollision);
        item.supported =
            NativeMelee::ReachContact(playerOwner, item.item.object, above, below, contact) && contact > .06f;
    }
}
void __fastcall RigidContactsHook(void* body, void*, void* candidates, bool before) {
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    const auto address = reinterpret_cast<std::uintptr_t>(body);
    ReleasedCollider* tracked = nullptr;
    if (caller == rigidBeforeStep || caller == rigidAfterStep) {
        for (auto& item : releasedColliders) {
            if (item.component != address)
                continue;
            if (ReleasedColliderOwned(item, Database(), GetTickCount())) {
                tracked = &item;
                break;
            }
        }
    }
    if (tracked && caller == rigidBeforeStep) {
        RigidMovement motion;
        tracked->measured = ReadRigidMovement(tracked->solver, motion);
        tracked->incoming = motion.mean;
        tracked->incomingSpin = motion.Spin();
    }
    originalRigidContacts(body, candidates, before);
    if (!tracked || caller != rigidAfterStep)
        return;
    const bool measured = tracked->measured;
    tracked->measured = false;
    std::uintptr_t solver = 0;
    if (!Read(address + 0xF9, solver) || solver != tracked->solver)
        return;
    RigidMovement motion;
    const bool sampled = measured && ReadRigidMovement(tracked->solver, motion);
    if (tracked->trace && !tracked->contactLogged) {
        LogRelease(tracked->trace, "rigid_contact_solver velocities_available=%u",
                   static_cast<unsigned>(sampled));
        tracked->contactLogged = true;
    }
    if (!sampled)
        return;
    Vec3 reduced = motion.mean;
    const bool linearImpact = SoftenRigidImpact(tracked->incoming, motion.mean, units, reduced);
    const float spin = motion.Spin();
    const float limit = tracked->incomingSpin * 1.5f + .012f * units;
    const bool resting = RigidRestOnSurface(*tracked, motion, spin, GetTickCount());
    if (!resting && !linearImpact && spin <= limit)
        return;
    const float spinFactor = resting ? 0.f : linearImpact ? .45f : std::min(.70f, limit / spin);
    if (resting)
        reduced = {};
    for (unsigned i = 0; i < motion.steps.size(); ++i) {
        const auto angular = Scale(Subtract(motion.steps[i], motion.mean), spinFactor);
        const auto previous = Subtract(motion.current[i], Add(reduced, angular));
        std::memcpy(reinterpret_cast<void*>(motion.particles + (i + 1) * 0x34 + 0x18), &previous,
                    sizeof previous);
    }
    if (resting && tracked->trace && !tracked->restLogged) {
        tracked->restLogged = true;
        LogRelease(tracked->trace, "rigid_contact_rest stopped residual motion on support");
    }
    if (!resting && tracked->trace && tracked->reportedBounces < 5) {
        ++tracked->reportedBounces;
        LogRelease(tracked->trace,
                   "rigid_contact_damped incoming_step=%.2f outgoing_step=%.2f reduced_step=%.2f",
                   Length(tracked->incoming), Length(motion.mean), Length(reduced));
    }
}
bool InstallRigidContacts() {
    const auto first = image + (H2ExeProfile::IsSteam() ? 0xE485E : 0xE624E);
    const auto second = first + 0x15;
    constexpr unsigned char start[]{0x6A, 1, 0x57, 0x8B, 0xCE, 0xE8};
    constexpr unsigned char finish[]{0x6A, 0, 0x57, 0x8B, 0xCE, 0xE8};
    constexpr unsigned char entry[]{0x81, 0xEC, 0x1C, 0x03, 0, 0, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xF1};
    std::int32_t a = 0, b = 0;
    if (!MatchBytes(first, start) || !MatchBytes(second, finish) || !Read(first + 6, a) ||
        !Read(second + 6, b))
        return false;
    rigidBeforeStep = first + 10;
    rigidAfterStep = second + 10;
    const auto target = rigidBeforeStep + a;
    if (target != rigidAfterStep + b || !MatchBytes(target, entry))
        return false;
    auto* code = reinterpret_cast<void*>(target);
    if (MH_CreateHook(code, reinterpret_cast<void*>(&RigidContactsHook),
                      reinterpret_cast<void**>(&originalRigidContacts)) != MH_OK)
        return false;
    if (MH_EnableHook(code) == MH_OK)
        return true;
    MH_RemoveHook(code);
    return false;
}
extern "C" std::uintptr_t __cdecl H2ReleaseBounds(void* collector, std::uintptr_t caller, unsigned mask,
                                                  std::uintptr_t component) {
    bool tracked = caller == dropBoundsCaller && placement.item;
    if (mask == heroCollision && caller == rigidBoundsCaller) {
        for (auto& release : releasedColliders) {
            if (release.component != component || !release.item.reference)
                continue;
            if ((tracked = ReleasedColliderOwned(release, Database(), GetTickCount())))
                break;
            release = {};
        }
    }
    BoundaryQuery boundaries(tracked ? shotCollision : 0);
    using Collect = std::uintptr_t(__thiscall*)(void*, unsigned);
    return reinterpret_cast<Collect>(H2ReleaseBoundsTrampoline)(collector, tracked ? shotCollision : mask);
}
__attribute__((naked)) void ReleaseBoundsHook() {
    __asm__ __volatile__("pushl %esi\n\tpushl 8(%esp)\n\tpushl 8(%esp)\n\tpushl %ecx\n\t"
                         "call _H2ReleaseBounds\n\taddl $16,%esp\n\tret $4\n\t");
}
bool InstallReleaseBounds() {
    const bool steam = H2ExeProfile::IsSteam();
    const auto builder = image + (steam ? 0x20D940 : 0x20ED20);
    constexpr unsigned char entry[]{0x56, 0x8B, 0x74, 0x24, 0x08, 0x8B, 0xC1, 0x8B, 0x0D};
    const auto caller = [&](std::uintptr_t at, unsigned char move) {
        unsigned char code[9];
        std::int32_t displacement = 0;
        if (!Read(at, code) || code[0] != 0x6A || code[1] != 0x20 || code[2] != 0x8B || code[3] != move ||
            code[4] != 0xE8)
            return std::uintptr_t{};
        std::memcpy(&displacement, code + 5, sizeof displacement);
        return at + 9 + displacement == builder ? at + 9 : 0;
    };
    dropBoundsCaller = caller(image + (steam ? 0x819D1 : 0x83381), 0xCB);
    rigidBoundsCaller = caller(image + (steam ? 0xE4855 : 0xE6245), 0xCF);
    if (!dropBoundsCaller || !rigidBoundsCaller || !MatchBytes(builder, entry))
        return false;
    auto* target = reinterpret_cast<void*>(builder);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&ReleaseBoundsHook), &H2ReleaseBoundsTrampoline) !=
        MH_OK)
        return false;
    if (MH_EnableHook(target) == MH_OK)
        return true;
    MH_RemoveHook(target);
    return false;
}
void FindBodyPhysics() {
    constexpr unsigned char wake[] = {0xB0, 1, 0x88, 0x41, 0x14, 0xC7, 0x41, 0x16, 0xE8, 3,
                                      0,    0, 0xC7, 0x41, 0x1A, 0,    0,    0x16, 0x43};
    constexpr unsigned char point[] = {0x8B, 0x44, 0x24, 4, 0x33, 0xD2, 0x89, 0x10, 0x89, 0x50,
                                       4,    0x89, 0x50, 8, 0x8B, 0x89, 0x64, 2,    0,    0};
    constexpr unsigned char pin[] = {0x83, 0xEC, 0x0C, 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x1C, 0x56, 0x57,
                                     0x8B, 0x7C, 0x24, 0x20, 0x8B, 0xF1, 0x8B, 0x44, 0xBE, 0x3F};
    constexpr unsigned char unpin[] = {0x8B, 0x44, 0x24, 4, 0xC7, 0x44, 0x81, 0x3F, 0, 0, 0, 0, 0xC2, 4, 0};
    std::vector<unsigned char> code;
    const auto begin = H2ExeProfile::CodeBeginRva(), end = H2ExeProfile::CodeEndRva();
    if (H2ExeProfile::IsSteam() && end > begin) {
        code.resize(end - begin);
        SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(image + begin), code.data(),
                               code.size(), &got) ||
            got != code.size())
            return;
    }
    const auto find = [&](std::uintptr_t rva, const auto& signature) -> std::uintptr_t {
        if (code.empty())
            return MatchBytes(image + rva, signature) ? image + rva : 0;
        const auto found = std::search(code.begin(), code.end(), std::begin(signature), std::end(signature));
        if (found == code.end() ||
            std::search(found + 1, code.end(), std::begin(signature), std::end(signature)) != code.end())
            return 0;
        return image + begin + std::distance(code.begin(), found);
    };
    bodyPhysics = {reinterpret_cast<BodyPhysics::Wake>(find(0x214B90, wake)),
                   reinterpret_cast<BodyPhysics::Point>(find(0x213980, point)),
                   reinterpret_cast<BodyPhysics::Pin>(find(0x214C00, pin)),
                   reinterpret_cast<BodyPhysics::Unpin>(find(0x214CD0, unpin))};
}
bool BodyMethod(std::uintptr_t table, std::uintptr_t& activate) {
    constexpr unsigned char entry[] = {0x53, 0x8B, 0x5C, 0x24, 8,    0x84, 0xDB, 0x56, 0x8B,
                                       0xF1, 0x74, 0x32, 0x8A, 0x86, 0x6F, 6,    0,    0};
    return table >= image + H2ExeProfile::RdataBeginRva() && table < image + H2ExeProfile::RdataEndRva() &&
           Read(table + 0x32C, activate) && activate >= image + H2ExeProfile::CodeBeginRva() &&
           activate < image + H2ExeProfile::CodeEndRva() &&
           (H2ExeProfile::IsSteam() || activate == image + 0x6A610) && MatchBytes(activate, entry);
}
bool Npc(std::uintptr_t actor) {
    std::uintptr_t info = 0;
    if (!Read(actor + 0xC, info))
        return false;
    for (unsigned i = 0; i < 24 && info; ++i) {
        std::uint32_t type = 0;
        if (!Read(info + 0x23, type))
            return false;
        if (type == 0x2003E9)
            return true;
        if (!Read(info + 0xC, info))
            return false;
    }
    return false;
}
bool BodyCandidate(std::uintptr_t actor, std::uintptr_t& activate) {
    std::uintptr_t table = 0;
    std::uint32_t conscious = 0, stockDragger = 0;
    return Read(actor, table) && BodyMethod(table, activate) && Npc(actor) &&
           Read(actor + 0x574, conscious) && !conscious && Read(actor + 0x762, stockDragger) && !stockDragger;
}
void RememberActor(std::uintptr_t db, std::uintptr_t actor, std::uintptr_t table) {
    std::uintptr_t activate = 0;
    if (!bodyPhysics || !BodyMethod(table, activate) || !Npc(actor))
        return;
    const auto end = sceneActors.begin() + sceneActorCount;
    auto slot =
        std::find_if(sceneActors.begin(), end, [actor](const Item& item) { return item.object == actor; });
    if (slot != end) {
        if (Resolve(db, slot->reference) == actor)
            return;
        const auto reference = Reference(db, actor);
        if (reference) {
            lootObserved[slot - sceneActors.begin()] = 0;
            *slot = {reference, actor};
        }
        return;
    }
    const auto reference = Reference(db, actor);
    if (!reference)
        return;
    if (sceneActorCount < sceneActors.size())
        sceneActors[sceneActorCount++] = {reference, actor};
    else {
        slot = std::find_if(sceneActors.begin(), end,
                            [db](const Item& item) { return Resolve(db, item.reference) != item.object; });
        if (slot != end) {
            lootObserved[slot - sceneActors.begin()] = 0;
            *slot = {reference, actor};
        }
    }
}
bool BodyObjects(std::uintptr_t actor, BodyHold& body) {
    return Read(actor + 0x6C, body.modifier) && body.modifier && Read(body.modifier + 0x264, body.ragdoll) &&
           body.ragdoll && Read(body.ragdoll + 0x17F, body.solver) && body.solver;
}
bool BodyParticle(const BodyHold& body, unsigned limb, Vec3& point) {
    return bodyPhysics.point(reinterpret_cast<void*>(body.modifier), &point, limb) && Finite(point);
}
void RememberReleasedPose(ReleasedBodyCollider& recent, const BodyHold& body, DWORD now) {
    CameraPose actor;
    const bool rootValid = NativeBody::WorldRoot(recent.actor.object, reader, actor);
    Vec3 torso;
    if (!BodyParticle(body, 4, torso))
        return;
    if (recent.valid && Length(Subtract(recent.particles[4], torso)) >
                            std::max(.85f, .014f * (now - recent.poseTick)) * units)
        return;
    unsigned valid = 0;
    std::array<Vec3, 16> observed{};
    for (unsigned i = 0; i < observed.size(); ++i) {
        if (BodyParticle(body, i, observed[i]) && Length(Subtract(observed[i], torso)) < 3.f * units)
            valid |= 1u << i;
    }
    if (valid != 0xFFFFu)
        return;
    // The entity root can still be at the authored animation position while
    // the live ragdoll is elsewhere. Keep a pivot from its physical torso.
    if (rootValid)
        recent.pose.basis = actor.basis;
    recent.pose.position =
        rootValid && Length(Subtract(actor.position, torso)) < .80f * units ? actor.position : torso;
    recent.poseTick = now;
    recent.valid = valid;
    recent.particles = observed;
}
void Move(std::uintptr_t item, const CameraPose& pose);
bool RecoverReleasedBody(ReleasedBodyCollider& recent) {
    std::uintptr_t activate = 0;
    CameraPose current;
    if (recent.valid != 0xFFFFu || !BodyCandidate(recent.actor.object, activate) ||
        (NativeBody::WorldRoot(recent.actor.object, reader, current) &&
         Length(Subtract(current.position, recent.pose.position)) <= 8.f * units))
        return false;
    Move(recent.actor.object, recent.pose);
    BodyHold body;
    if (!BodyObjects(recent.actor.object, body)) {
        using Activate = bool(__thiscall*)(void*, bool, bool, bool);
        if (!reinterpret_cast<Activate>(activate)(reinterpret_cast<void*>(recent.actor.object), true, false,
                                                  true) ||
            !BodyObjects(recent.actor.object, body))
            return false;
    }
    std::uintptr_t storage = 0;
    unsigned count = 0;
    if (!Read(body.solver + 0x0F, storage) || !storage || !Read(body.solver + 0x28, count) ||
        count != recent.particles.size())
        return false;
    // Rebuild the solver from the last plausible pose, with coincident
    // integration positions. This adds no velocity to the released body.
    for (unsigned i = 0; i < count; ++i) {
        const auto particle = storage + i * 0x34;
        const Vec3 integration[]{recent.particles[i], recent.particles[i], recent.particles[i], {}};
        std::memcpy(reinterpret_cast<void*>(particle), integration, sizeof integration);
    }
    bodyPhysics.wake(reinterpret_cast<void*>(body.ragdoll));
    recent.solver = body.solver;
    recent.repaired = true;
    return true;
}
void RefreshReleasedPoses(std::uintptr_t db, const NativeHands::VisualTargets& hands, DWORD now) {
    for (auto& recent : releasedBodyColliders) {
        if (!recent.actor.reference || now - recent.tick >= 9000 || now - recent.poseTick < 100)
            continue;
        BodyHold body;
        if (Resolve(db, recent.actor.reference) != recent.actor.object)
            continue;
        std::uintptr_t activate = 0;
        if (recent.fromKnockout && !BodyCandidate(recent.actor.object, activate)) {
            recent = {};
            continue;
        }
        const bool haveBody = BodyObjects(recent.actor.object, body);
        if (recent.fromKnockout && haveBody && recent.solver != body.solver) {
            recent.solver = body.solver;
            recent.valid = 0;
        }
        if (!haveBody || body.solver != recent.solver) {
            // A released pose must not inherit a large root discontinuity
            // from solver teardown. Allow ordinary drops and falling bodies.
            if (!recent.fromKnockout && !recent.repaired && now - recent.tick < 1500 &&
                RecoverReleasedBody(recent))
                recent.lastWake = now;
            continue;
        }
        RememberReleasedPose(recent, body, now);
        if (now - recent.lastWake < 325)
            continue;
        bool withinReach = false;
        for (const auto i : bodyLimbs) {
            if (withinReach)
                break;
            if (!(recent.valid & (1u << i)))
                continue;
            for (unsigned side = 0; side < 2; ++side) {
                if (hands.active[side] &&
                    Length(Subtract(recent.particles[i], hands.pose[side].position)) < 1.8f * units) {
                    withinReach = true;
                    break;
                }
            }
        }
        // Keep the settled pose available while a player is putting the
        // same body down and taking hold again. Gravity is still native.
        if (withinReach) {
            bodyPhysics.wake(reinterpret_cast<void*>(body.ragdoll));
            recent.lastWake = now;
        }
    }
}
bool BodyPinExists(std::uintptr_t db, const BodyHold& hold) {
    BodyHold current;
    unsigned assigned = 0;
    return bodyPhysics && hold.actor.reference && Resolve(db, hold.actor.reference) == hold.actor.object &&
           BodyObjects(hold.actor.object, current) && current.modifier == hold.modifier &&
           current.ragdoll == hold.ragdoll && current.solver == hold.solver &&
           Read(hold.ragdoll + 0x3F + hold.limb * 4, assigned) && assigned == 1;
}
bool BodyPinOwned(std::uintptr_t db, const BodyHold& hold) {
    Vec3 target;
    return BodyPinExists(db, hold) && Read(hold.ragdoll + 0xBF + hold.limb * sizeof(Vec3), target) &&
           Finite(target) && Length(Subtract(target, hold.target)) < .012f * units;
}
void PublishBodyContact(unsigned side, HeldContact contact) {
    AcquireSRWLockExclusive(&gripContactLock);
    gripContacts[side] = contact;
    ReleaseSRWLockExclusive(&gripContactLock);
}
void SettleReleasedLimb(const BodyHold& hold, bool lastPin) {
    std::uintptr_t particles = 0;
    unsigned count = 0;
    if (!Read(hold.solver + 0x0F, particles) || !particles || !Read(hold.solver + 0x28, count) ||
        count != 16 || hold.limb >= count)
        return;
    // QBody sweeps from the previous particle position to the current one.
    // Discard the pinned endpoint's accumulated movement on unpinning it.
    for (unsigned i = 0; i < count; ++i) {
        Vec3 current;
        if ((!lastPin && i != hold.limb) || !BodyParticle(hold, i, current))
            continue;
        const auto particle = particles + i * 0x34;
        std::memcpy(reinterpret_cast<void*>(particle), &current, sizeof current);
        std::memcpy(reinterpret_cast<void*>(particle + 0x18), &current, sizeof current);
    }
}
void __fastcall BodyBoundsHook(void* query, void*, const Vec3* center, const Basis* axes, const Vec3* half,
                               bool rebuild) {
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    if (caller == bodyBoundsCaller || caller == rigidCachedBoundsCaller) {
        const auto cache = reinterpret_cast<std::uintptr_t>(query);
        const auto matches = [&](std::uintptr_t solver) {
            std::uintptr_t owns = 0;
            return Read(solver + 0x5D, owns) && owns == cache;
        };
        unsigned mask = 0;
        if (Read(cache + 0x6A, mask) && (mask == heroCollision || mask == shotCollision)) {
            bool tracked = false;
            const auto db = Database();
            if (db && caller == rigidCachedBoundsCaller) {
                const auto now = GetTickCount();
                for (const auto& release : releasedColliders) {
                    std::uintptr_t ownedCache = 0;
                    if (release.item.reference && Read(release.component + 0x8C, ownedCache) &&
                        ownedCache == cache && ReleasedColliderOwned(release, db, now)) {
                        tracked = true;
                        break;
                    }
                }
            } else if (db) {
                for (const auto& hold : bodyHolds) {
                    if (hold.actor.reference && matches(hold.solver) && BodyPinOwned(db, hold)) {
                        tracked = true;
                        break;
                    }
                }
                if (!tracked) {
                    for (const auto& recent : releasedBodyColliders) {
                        if (!recent.actor.reference || recent.fromKnockout ||
                            GetTickCount() - recent.tick >= 8000 || !matches(recent.solver) ||
                            Resolve(db, recent.actor.reference) != recent.actor.object)
                            continue;
                        BodyHold current;
                        std::uintptr_t activate = 0;
                        if (BodyCandidate(recent.actor.object, activate) &&
                            BodyObjects(recent.actor.object, current) && current.solver == recent.solver) {
                            tracked = true;
                            break;
                        }
                    }
                }
            }
            const unsigned next = tracked ? shotCollision : heroCollision;
            if (next != mask) {
                // Each physics solver owns its query and cached face list.
                std::memcpy(reinterpret_cast<void*>(cache + 0x6A), &next, sizeof next);
                rebuild = true;
            }
            BoundaryQuery boundaries(tracked ? shotCollision : 0);
            originalBodyBounds(query, center, axes, half, rebuild);
            return;
        }
    }
    originalBodyBounds(query, center, axes, half, rebuild);
}
bool InstallBodyBounds() {
    const bool steam = H2ExeProfile::IsSteam();
    const auto builder = image + (steam ? 0x1CA570 : 0x1CB8B0);
    const auto site = image + (steam ? 0xDFA8F : 0xE147F);
    const auto rigidSite = image + (steam ? 0xE4803 : 0xE61F3);
    constexpr unsigned char entry[]{0x8A, 0x44, 0x24, 0x10, 0x83, 0xEC, 0x60, 0x84, 0xC0};
    constexpr unsigned char call[]{0x8B, 0x4E, 0x5D, 0x8D, 0x54, 0x24, 0x4C, 0x52, 0xE8};
    constexpr unsigned char rigidCall[]{0x8B, 0x8E, 0x8C, 0, 0, 0, 0xE8};
    const auto validate = [builder](std::uintptr_t site, const auto& code) {
        std::int32_t displacement = 0;
        const auto next = site + sizeof code + sizeof displacement;
        return MatchBytes(site, code) && Read(site + sizeof code, displacement) &&
                       next + displacement == builder
                   ? next
                   : 0;
    };
    bodyBoundsCaller = validate(site, call);
    rigidCachedBoundsCaller = validate(rigidSite, rigidCall);
    if (!MatchBytes(builder, entry) || !bodyBoundsCaller || !rigidCachedBoundsCaller)
        return false;
    auto* target = reinterpret_cast<void*>(builder);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&BodyBoundsHook),
                      reinterpret_cast<void**>(&originalBodyBounds)) != MH_OK)
        return false;
    if (MH_EnableHook(target) == MH_OK)
        return true;
    MH_RemoveHook(target);
    return false;
}
void LogBody(const char* event, unsigned side, const BodyHold& hold) {
    if (!diagnostic)
        return;
    char line[160]{};
    std::snprintf(line, sizeof line, "H2 body %s actor=%08x hand=%s limb=%u point=(%.1f,%.1f,%.1f)", event,
                  hold.actor.reference, side ? "right" : "left", hold.limb, hold.target.x, hold.target.y,
                  hold.target.z);
    diagnostic(line);
}
void ReleaseBody(std::uintptr_t db, unsigned side) {
    auto& hold = bodyHolds[side];
    if (!hold.actor.reference)
        return;
    LogBody("release", side, hold);
    if (db && Resolve(db, hold.actor.reference) == hold.actor.object) {
        std::uint32_t stockDragger = 0;
        auto& recent = releasedBodyColliders[bodyColliderCursor++ % releasedBodyColliders.size()];
        recent = {hold.actor, hold.solver, GetTickCount()};
        if (BodyPinExists(db, hold) && Read(hold.actor.object + 0x762, stockDragger) && !stockDragger) {
            RememberReleasedPose(recent, hold, recent.tick);
            SettleReleasedLimb(hold, bodyHolds[1 - side].ragdoll != hold.ragdoll);
            bodyPhysics.unpin(reinterpret_cast<void*>(hold.ragdoll), hold.limb);
            bodyPhysics.wake(reinterpret_cast<void*>(hold.ragdoll));
            recent.lastWake = recent.tick;
        }
    }
    PublishBodyContact(side, {});
    hold = {};
    draggedActors[side] = 0;
    draggedBodies[side] = 0;
    draggedLimbs[side] = 0;
    ++bodyReleases[side];
}
bool NativeHandsOf(std::uintptr_t player, H2HandLayout::Hand (&hands)[2]) {
    return H2HandLayout::ReadHand(image, player, 0, reader, hands[0]) &&
           H2HandLayout::ReadHand(image, player, 1, reader, hands[1]);
}
bool ItemMethods(std::uintptr_t table) {
    return Method(table, 0x2CC, setOwner) && Method(table, 0x80, setWorldPose) &&
           Method(table, 0xE8, findComponent) && Method(table, 0x138, removeComponent) &&
           (Method(table, 0x2AC, weaponState) || Method(table, 0x2AC, itemState));
}
// A synchronous inventory walk can contain many instances of the same
// native class. Verify its methods once for that walk, with no lasting cache.
struct InventoryClasses {
    struct Entry {
        std::uintptr_t table = 0;
        bool valid = false;
    };
    std::array<Entry, 16> entries{};
    unsigned count = 0;
    bool Accept(std::uintptr_t table) {
        const auto end = entries.begin() + count;
        const auto found =
            std::find_if(entries.begin(), end, [table](const auto& entry) { return entry.table == table; });
        if (found != end)
            return found->valid;
        const bool valid = ItemMethods(table);
        if (count < entries.size())
            entries[count++] = {table, valid};
        return valid;
    }
};
bool ItemState(std::uintptr_t item, std::uintptr_t table, unsigned state) {
    using F = bool(__thiscall*)(void*, unsigned, void*);
    const auto entry = Method(table, 0x2AC, weaponState) ? weaponState : itemState;
    return Native<F>(entry)(reinterpret_cast<void*>(item), state, nullptr);
}
void Move(std::uintptr_t item, const CameraPose& pose) {
    Native<MoveItem>(setWorldPose)(reinterpret_cast<void*>(item), &pose.basis, &pose.position);
}
void __fastcall DropPlacementHook(void* item, void*, const Basis* basis, const Vec3* position) {
    const auto trace = reinterpret_cast<std::uintptr_t>(item) == placement.item ? placement.trace : 0;
    if (reinterpret_cast<std::uintptr_t>(item) == placement.item && placement.pose) {
        // DropItem reparents the object and normally picks a position near
        // the actor. Start its stock physics component at the held pose.
        if (trace && position)
            LogRelease(trace, "stock_pose_call proposed=(%.2f,%.2f,%.2f) used=(%.2f,%.2f,%.2f)", position->x,
                       position->y, position->z, placement.pose->position.x, placement.pose->position.y,
                       placement.pose->position.z);
        basis = &placement.pose->basis;
        position = &placement.pose->position;
    }
    originalMoveItem(item, basis, position);
}
bool InstallDropPlacement() {
    auto* target = reinterpret_cast<void*>(Address(setWorldPose));
    if (MH_CreateHook(target, reinterpret_cast<void*>(&DropPlacementHook),
                      reinterpret_cast<void**>(&originalMoveItem)) != MH_OK)
        return false;
    if (MH_EnableHook(target) == MH_OK)
        return true;
    MH_RemoveHook(target);
    return false;
}
void SetOwner(std::uintptr_t item, std::uint32_t owner, std::uintptr_t parent) {
    using F = std::uint32_t(__thiscall*)(void*, std::uint32_t, void*, bool);
    Native<F>(setOwner)(reinterpret_cast<void*>(item), owner, reinterpret_cast<void*>(parent), true);
}
unsigned HandCount(std::uintptr_t db, std::uintptr_t object, bool allowPaired = false) {
    std::uint32_t templateRef = 0;
    if (!Read(object + 0x60, templateRef) || !templateRef)
        return false;
    const auto type = Resolve(db, templateRef);
    // The stock carry animation uses both hands for the pizza and drives
    // the whiskey bottle as a prop. VR can carry either in a single hand.
    // The wheel also holds both optical tools as native props.
    for (const char* name : {"Pizza", "Whiskey", "Binoculars", "NightvisionGoggles"})
        if (H2PairEquipGuard::Name(type, name, reader))
            return 1;
    std::uintptr_t table = 0;
    unsigned hands = 0, paired = 0;
    if (!Read(type, table) || !Method(table, 0x2E4, 0x73470) || !Read(type + 0x5C, hands) || hands > 2 ||
        !Read(type + 0x60, paired))
        return 0;
    // Stock size is independent of whether this exact template spawns a pair.
    const bool pickupPair = paired && (H2PairEquipGuard::Name(type, "GunHardballer_PICKUP", reader) ||
                                       H2PairEquipGuard::Name(type, "GunHardballerSilenced_PICKUP", reader));
    if (pickupPair && !allowPaired)
        return 0;
    if (hands == 2 && !pickupPair && NativeWeaponMath::WeaponClass(object, reader)) {
        std::uintptr_t name = 0;
        char prefix[4]{};
        // Stock hand-count 2 also describes the game's supporting pose for
        // a single pistol. The rig reserves a second hand for long guns.
        if (Read(type + 4, name) && Read(name, prefix) && std::memcmp(prefix, "Gun", 3) == 0 &&
            prefix[3] >= 'A' && prefix[3] <= 'Z')
            return 1;
    }
    return hands;
}
using H2WeaponSight::StorageSize;
struct StorageModel {
    std::uintptr_t type = 0;
    StorageSize size = StorageSize::Unknown;
    std::array<char, 64> name{};
    bool named = false;
};
StorageModel DescribeStorage(std::uintptr_t db, std::uint32_t model, bool needName) {
    StorageModel description;
    std::uintptr_t table = 0;
    unsigned size = 0;
    const auto type = Resolve(db, model);
    constexpr unsigned char sizeGetter[] = {0x8b, 0x41, 0x60, 0xc3};
    if (!Read(type, table) || !Method(table, 0x2E4, 0x73470) ||
        !MatchBytes(CodeMethod(table, 0x2EC), sizeGetter) || !Read(type + 0x60, size) || size > 1)
        return description;
    description.type = type;
    if (size || needName) {
        std::uintptr_t text = 0;
        description.named = Read(type + 4, text) && Read(text, description.name) &&
                            std::memchr(description.name.data(), 0, description.name.size());
    }
    // ZItemTemplate::GetSize selects gun/knife holstering or visible carry
    // in the stock ZHitman2 equip path. It includes melee weapons and SMGs.
    description.size =
        UsesLargeShoulder(size != 0,
                          description.named ? std::string_view(description.name.data()) : std::string_view{})
            ? StorageSize::Large
            : StorageSize::Small;
    return description;
}
StorageSize ItemSize(std::uintptr_t db, Item item, std::uint32_t& model) {
    if (!Read(item.object + 0x60, model) || !model)
        return StorageSize::Unknown;
    return DescribeStorage(db, model, false).size;
}
bool OwnedWeaponClass(std::uintptr_t item) {
    std::uintptr_t table = 0;
    if (nativeDerivedFrom && Read(item, table) &&
        CodeMethod(table, 0x1cc) == image + inventoryProfile.derivedFrom) {
        using IsDerived = bool(__thiscall*)(void*, unsigned);
        return reinterpret_cast<IsDerived>(image + inventoryProfile.derivedFrom)(
            reinterpret_cast<void*>(item), 0x1007d2);
    }
    return NativeWeaponMath::WeaponClass(item, reader);
}
bool SingleHand(std::uintptr_t db, std::uintptr_t object) {
    return HandCount(db, object) == 1;
}
bool FitsHands(std::uintptr_t db, std::uintptr_t object, bool otherHandFree, bool allowPaired = false) {
    const auto count = HandCount(db, object, allowPaired && otherHandFree);
    // A firearm's authored second hand describes its support pose. Each
    // independently equipped firearm has one native reference and one owner slot.
    return count == 1 || (count == 2 && NativeWeaponMath::WeaponClass(object, reader));
}
bool Owned(std::uintptr_t db, std::uintptr_t player, Item item, std::uintptr_t& table,
           InventoryClasses* classes = nullptr) {
    std::uint32_t owner = 0;
    return item.reference && Resolve(db, item.reference) == item.object && Read(item.object, table) &&
           (classes ? classes->Accept(table) : ItemMethods(table)) && Read(item.object + 0x64, owner) &&
           Resolve(db, owner) == player;
}
template <class Visit> bool VisitReferences(std::uintptr_t list, Visit visit) {
    std::uintptr_t listTable = 0;
    if (!Read(list, listTable) || listTable < image + H2ExeProfile::RdataBeginRva() ||
        listTable >= image + H2ExeProfile::RdataEndRva())
        return false;
    using Iterate = std::uint32_t(__thiscall*)(void*, void*);
    const auto start = reinterpret_cast<Iterate>(CodeMethod(listTable, 0x48));
    const auto next = reinterpret_cast<Iterate>(CodeMethod(listTable, 0x50));
    if (!start || !next)
        return false;
    std::array<std::uintptr_t, 3> cursor{};
    auto* nativeList = reinterpret_cast<void*>(list);
    start(nativeList, cursor.data());
    for (unsigned i = 0; i < 512; ++i) {
        const auto reference = next(nativeList, cursor.data());
        if (!cursor[0])
            return true;
        if (!visit(reference))
            return true;
    }
    return false;
}
template <class Visit>
bool VisitOwnedItems(std::uintptr_t db, std::uintptr_t owner, std::uintptr_t list, Visit visit) {
    InventoryClasses classes;
    return VisitReferences(list, [&](std::uint32_t reference) {
        const Item item{reference, Resolve(db, reference)};
        std::uintptr_t table = 0;
        return !Owned(db, owner, item, table, &classes) || visit(item);
    });
}
template <class Visit> bool VisitInventory(std::uintptr_t db, std::uintptr_t player, Visit visit) {
    std::uintptr_t table = 0, list = 0;
    std::uint16_t message = 0;
    if (!Read(player, table) || table != Address(playerTable))
        return false;
    if (nativeInventoryList && (list = H2InventoryAccess::Borrow(image, inventoryProfile, player, reader))) {
        ++directInventoryReads;
        return VisitOwnedItems(db, player, list, visit);
    }
    if (!Read(player + 0xFAA, message) || !message)
        return false;
    const auto dispatch = CodeMethod(table, 0x120);
    if (!dispatch)
        return false;
    // The stock weapon reserve query uses MSG_GETINVENTORYLIST2 with this
    // same player receiver and borrowed list. Never mutate the list here.
    using Dispatch = void(__thiscall*)(void*, void*, unsigned, void*);
    auto* receiver = reinterpret_cast<void*>(player);
    struct Payload {
        std::uintptr_t list, unused, sender;
    } data{0, 0, player};
    ++messageInventoryReads;
    reinterpret_cast<Dispatch>(dispatch)(receiver, receiver, message, &data);
    list = data.list;
    return VisitOwnedItems(db, player, list, visit);
}
// Keep stable model names alongside scene-local references. Record transitions,
// not controller samples. Positions are in the game's world coordinates.
namespace ItemJournal {
const char* Hand(unsigned side) {
    return side ? "right-hand" : "left-hand";
}
const char* Shoulder(unsigned side) {
    return side ? "right-shoulder" : "left-shoulder";
}
const char* Storage(unsigned ref) {
    for (unsigned side = 0; side < 2; ++side)
        for (const auto& entry : shoulders[side])
            if (entry.item.reference == ref)
                return Shoulder(side);
    return "inventory";
}
struct Identity {
    unsigned ref = 0;
    char name[80]{};
};
Identity Identify(std::uintptr_t db, Item item) {
    Identity id{item.reference};
    unsigned model = 0;
    if (item.object && Resolve(db, item.reference) == item.object && Read(item.object + 0x60, model))
        ReleaseObjectName(Resolve(db, model), id.name);
    return id;
}
void Write(const char* event, const Identity& id, const char* from, const char* to,
           const Vec3* point = nullptr) {
    if (!diagnostic)
        return;
    SYSTEMTIME time{};
    GetLocalTime(&time);
    CameraPose player{};
    const bool known = point || NativeBody::WorldRoot(playerOwner, reader, player);
    const auto xyz = point ? *point : player.position;
    char line[384]{};
    std::snprintf(line, sizeof line,
                  "H2 item %02u:%02u:%02u.%03u %s model=%s ref=%08x from=%s to=%s %s=(%.1f,%.1f,%.1f)",
                  unsigned(time.wHour), unsigned(time.wMinute), unsigned(time.wSecond),
                  unsigned(time.wMilliseconds), event, *id.name ? id.name : "?", id.ref, from, to,
                  point   ? "world"
                  : known ? "player"
                          : "unknown",
                  xyz.x, xyz.y, xyz.z);
    diagnostic(line);
}
void MoveItem(std::uintptr_t db, Item item, const char* event, const char* from, const char* to,
              const Vec3* point = nullptr) {
    if (diagnostic)
        Write(event, Identify(db, item), from, to, point);
}
struct Reading {
    unsigned ref = 0, stock = 0, result = 0;
    const char* where = nullptr;
};
Reading queries[2]{};
char level[5]{};
DWORD lastCheck = 0;
struct Slot {
    Item item;
    const char* location = nullptr;
    unsigned state = 0;
    bool visible = false;
    bool operator==(const Slot& b) const {
        return item.reference == b.item.reference && item.object == b.item.object && location == b.location &&
               state == b.state && visible == b.visible;
    }
};
std::vector<Slot> previous, current;
void Checkpoint(std::uintptr_t db, unsigned category) {
    if (lastCheck && previous == current)
        return;
    char line[512]{};
    unsigned used = std::snprintf(line, sizeof line, "H2 carry weapon-type=%u items=%u", category,
                                  unsigned(current.size()));
    for (const auto& slot : current) {
        if (used > sizeof line - 148) {
            diagnostic(line);
            used = std::snprintf(line, sizeof line, "H2 carry continued");
        }
        auto id = Identify(db, slot.item);
        used += std::snprintf(line + used, sizeof line - used, " %s#%08x@%s[%u%s]", id.name, id.ref,
                              slot.location, slot.state, slot.visible ? ",visible" : "");
    }
    diagnostic(line);
    previous.swap(current);
}
struct Released {
    Item item;
    DWORD at = 0;
};
std::array<Released, 16> releases{};
unsigned cursor = 0;
void Follow(std::uintptr_t db, DWORD now) {
    for (auto& entry : releases) {
        const auto item = entry.item;
        if (!item.reference || now - entry.at < 2500)
            continue;
        entry = {};
        unsigned owner = 0;
        CameraPose pose{};
        if (Resolve(db, item.reference) == item.object && Read(item.object + 0x64, owner) && !owner &&
            NativeBody::WorldRoot(item.object, reader, pose))
            MoveItem(db, item, "after-drop", "world", "world", &pose.position);
    }
}
void Forget(unsigned ref) {
    for (auto& entry : releases)
        if (entry.item.reference == ref)
            entry = {};
}
void Sight(bool disguise, unsigned stock, unsigned result, unsigned ref, const char* where,
           std::uintptr_t db) {
    if (!diagnostic)
        return;
    auto& last = queries[disguise];
    if (last.ref == ref && last.stock == stock && last.result == result && last.where == where)
        return;
    last = {ref, stock, result, where};
    const auto id = ref ? Identify(db, {ref, Resolve(db, ref)}) : Identity{};
    char line[256]{};
    std::snprintf(line, sizeof line, "H2 sight query=%s stock=%u result=%u source=%s ref=%08x location=%s",
                  disguise ? "disguise-match" : "weapon-type", stock, result, ref ? id.name : "none", ref,
                  where);
    diagnostic(line);
}
void Clear() {
    queries[0] = queries[1] = {};
    releases = {};
    lastCheck = 0;
    previous.clear();
    current.clear();
}
void Begin() {
    Clear();
    if (!diagnostic)
        return;
    char line[192]{};
    SYSTEMTIME time{};
    GetLocalTime(&time);
    std::snprintf(line, sizeof line, "H2 items scene=%s pid=%lu local=%04u-%02u-%02u %02u:%02u:%02u",
                  level[0] ? level : "unknown", GetCurrentProcessId(), unsigned(time.wYear),
                  unsigned(time.wMonth), unsigned(time.wDay), unsigned(time.wHour), unsigned(time.wMinute),
                  unsigned(time.wSecond));
    diagnostic(line);
}
} // namespace ItemJournal

// Keep the game in control of notice, distance, disguise and alert state.
// These two queries run when a script assesses a character. Never put a
// holstered weapon into a real hand, even temporarily, to answer them.
namespace WeaponSight {
using ScriptQuery = void(__thiscall*)(void*, void*);
using DisguiseQuery = bool(__thiscall*)(void*);
ScriptQuery originalType = nullptr;
DisguiseQuery originalAllowed = nullptr;
thread_local bool reading = false;
bool enabled = false;

struct Source {
    unsigned ref = 0;
    const char* location = "none";
};
bool Collect(std::uintptr_t db, std::uintptr_t player, std::uintptr_t allowed, H2WeaponSight::Carry& sight,
             Source* source = nullptr, bool snapshot = false) {
    std::uintptr_t root = 0, table = 0;
    H2HandLayout::Hand hands[2]{};
    if (reading || !player || !db || !Read(db + 0xad8, root) || !root || !Read(player, table) ||
        table != Address(playerTable) || !NativeHandsOf(player, hands))
        return false;
    // A script can query the local player after the camera has attached
    // but before the first controller update has initialized this scene.
    const bool entering = player != playerOwner || root != sceneOwner;
    if (entering &&
        (player != NativeCamera::GameplayPlayer() || !Read(root, table) || table != Address(0x245888)))
        return false;
    // The verified inventory list can be inspected directly. Keep the
    // recursion guard for the native message fallback and script callbacks.
    reading = true;
    bool valid = true;
    const auto permits = [&](std::uintptr_t model) {
        if (!allowed)
            return true;
        bool found = false;
        valid &= VisitReferences(allowed, [&](std::uint32_t ref) {
            found = Resolve(db, ref) == model;
            return !found;
        });
        return found;
    };
    const auto inspect = [&](Item item, unsigned side, bool preview) {
        const bool hand = side < 2;
        struct ItemFields {
            std::uint32_t state, model;
        } fields{};
        std::uint32_t flags = 0;
        if (!Read(item.object + 0x5c, fields)) {
            valid = false;
            return;
        }
        const auto state = fields.state;
        if (snapshot)
            ItemJournal::current.push_back({item,
                                            preview ? "wheel-preview"
                                            : hand  ? ItemJournal::Hand(side)
                                                    : ItemJournal::Storage(item.reference),
                                            state, false});
        const bool stored = preview || state == 1 || state == 2;
        if (!hand && !stored)
            return;
        if (hand && !OwnedWeaponClass(item.object))
            return;
        const auto model = DescribeStorage(db, fields.model, hand);
        const auto size = model.size;
        if (!hand && size == StorageSize::Small)
            return;
        if (!hand && !OwnedWeaponClass(item.object))
            return;
        if (size == StorageSize::Unknown) {
            valid = false;
            return;
        }
        if (!model.type || !model.named || !Read(item.object + 0x14, flags)) {
            valid = false;
            return;
        }
        const auto kind = (flags & 0x800) ? 0u : H2WeaponSight::Category(model.name.data());
        const bool starting = entering || checkStartingInventory || captureStartingHands ||
                              startingHands[0] == item.reference || startingHands[1] == item.reference;
        const bool tracked = !entering && (held[0].item.reference == item.reference ||
                                           held[1].item.reference == item.reference);
        const bool pending = hand && H2WeaponSight::PendingStow(size, starting, tracked);
        if (snapshot)
            ItemJournal::current.back().visible =
                kind && (!(stored || pending) || size == StorageSize::Large);
        const auto previous = sight;
        sight.Include(hand, stored || pending, size == StorageSize::Large, kind, model.type, permits);
        if (source &&
            (allowed ? previous.permitted && !sight.permitted : sight.category > previous.category)) {
            source->ref = item.reference;
            source->location =
                hand && !preview ? ItemJournal::Hand(side) : ItemJournal::Storage(item.reference);
        }
    };
    for (unsigned side = 0; side < 2; ++side) {
        const auto& hand = hands[side];
        if (!hand.active)
            continue;
        const Item item{hand.reference, Resolve(db, hand.reference)};
        if (!Owned(db, player, item, table)) {
            valid = false;
            break;
        }
        inspect(item, side,
                !entering && held[side].wheelPreview && held[side].item.reference == item.reference);
    }
    // The borrowed list includes both shoulder stacks, even a rifle
    // underneath a pistol, plus items put away directly with the wheel.
    const bool listed = valid && VisitInventory(db, player, [&](Item item) {
                            if (!(hands[0].active && hands[0].reference == item.reference) &&
                                !(hands[1].active && hands[1].reference == item.reference))
                                inspect(item, 2, false);
                            return valid;
                        });
    reading = false;
    sight.verifiedHands = valid && listed;
    return sight.verifiedHands;
}

// Script grants and removals can bypass the VR controls. Capture a
// compact inventory only when it changes, outside any AI query.
void Observe(std::uintptr_t db, std::uintptr_t player, DWORD now) {
    using namespace ItemJournal;
    if (!diagnostic || (lastCheck && now - lastCheck < 650))
        return;
    current.clear();
    H2WeaponSight::Carry sight;
    if (Collect(db, player, 0, sight, nullptr, true))
        Checkpoint(db, sight.category);
    lastCheck = now;
}

// The script VM uses a view of eight-byte cells. Only touch the existing
// integer result of a verified, single-actor weapon query.
std::uintptr_t IntegerCell(std::uintptr_t call, unsigned offset, std::uint32_t& value) {
    struct View {
        std::uintptr_t table;
        std::uint32_t first, count;
    } view{};
    std::uintptr_t at = 0, base = 0;
    if (!Read(call + offset, at) || !at || !Read(at, view) || !view.count || !view.table ||
        !Read(view.table, base) || !base || base > UINTPTR_MAX - 7 ||
        view.first > (UINTPTR_MAX - base - 7) / 8)
        return 0;
    const auto cell = base + 8 * view.first;
    std::uint8_t tag = 0;
    return Read(cell + 4, tag) && tag == 1 && Read(cell, value) ? cell : 0;
}
void __fastcall VisibleType(void* function, void*, void* arguments) {
    originalType(function, arguments);
    if (!enabled || reading || !arguments || !VRBridge::Ready())
        return;
    const auto call = reinterpret_cast<std::uintptr_t>(arguments);
    std::uint32_t actor = 0, original = 0;
    if (!IntegerCell(call, 4, actor) || !actor)
        return;
    const auto db = Database();
    const auto player = db ? Resolve(db, actor) : 0;
    if (!player || (player != playerOwner && player != NativeCamera::GameplayPlayer()))
        return;
    const auto result = IntegerCell(call, 8, original);
    H2WeaponSight::Carry sight;
    Source source;
    if (result && original <= 4 && Collect(db, player, 0, sight, &source)) {
        const auto kind = sight.VisibleType(original);
        ItemJournal::Sight(false, original, kind, source.ref, source.location, db);
        if (kind != original)
            *reinterpret_cast<std::uint32_t*>(result) = kind;
    }
}
bool __fastcall Allowed(void* receiver, void*) {
    const bool original = originalAllowed(receiver);
    const auto player = reinterpret_cast<std::uintptr_t>(receiver);
    std::uintptr_t allowed = 0;
    if (!enabled || reading || !player ||
        (player != playerOwner && player != NativeCamera::GameplayPlayer()) || !VRBridge::Ready() ||
        !Read(player + 0x1150, allowed) || !allowed)
        return original;
    H2WeaponSight::Carry sight;
    const auto db = Database();
    Source source;
    if (!Collect(db, player, allowed, sight, &source))
        return original;
    const bool result = sight.MatchesDisguise(original);
    ItemJournal::Sight(true, original, result, source.ref, source.location, db);
    return result;
}
bool Install() {
    constexpr unsigned char typeEntry[] = {0x8b, 0x44, 0x24, 4, 0x8b, 0x40, 4,    0x8b, 0x48,
                                           8,    0x83, 0xec, 8, 0x56, 0x57, 0x33, 0xff};
    constexpr unsigned char allowedEntry[] = {0x83, 0xec, 0xc,  0x53, 0x55, 0x56, 0x8b, 0xf1, 0x8b,
                                              6,    0x57, 0xff, 0x90, 0xdc, 4,    0,    0};
    const auto type = Address(0x16d490);
    const auto allowed = Address(0x11a920);
    if (!MatchBytes(type, typeEntry) || !MatchBytes(allowed, allowedEntry))
        return false;
    auto* a = reinterpret_cast<void*>(type);
    auto* b = reinterpret_cast<void*>(allowed);
    if (MH_CreateHook(a, reinterpret_cast<void*>(&VisibleType), reinterpret_cast<void**>(&originalType)) !=
        MH_OK)
        return false;
    if (MH_CreateHook(b, reinterpret_cast<void*>(&Allowed), reinterpret_cast<void**>(&originalAllowed)) ==
        MH_OK) {
        if (MH_EnableHook(a) == MH_OK && MH_EnableHook(b) == MH_OK) {
            enabled = true;
            return true;
        }
        MH_RemoveHook(b);
    }
    MH_RemoveHook(a);
    return false;
}
} // namespace WeaponSight

bool Stowable(std::uintptr_t db, std::uintptr_t player, unsigned hand, const H2HandLayout::Hand (&hands)[2],
              Item item, std::uintptr_t& table) {
    if (hands[1 - hand].reference == item.reference || !Owned(db, player, item, table) ||
        !FitsHands(db, item.object, !hands[1 - hand].active, true))
        return false;
    if (!hands[hand].active || hands[hand].reference != item.reference) {
        std::uint32_t state = 0;
        return Read(item.object + 0x5C, state) && (state == 1 || state == 2);
    }
    const bool weapon = NativeWeaponMath::WeaponClass(item.object, reader);
    std::uint8_t reloading = 0, chambering = 0;
    return !weapon || (Read(item.object + 0xF1, reloading) && Read(item.object + 0xF2, chambering) &&
                       !reloading && !chambering);
}
// ZItem state 1 is hidden inventory. State 2 can leave the detached mesh
// visible at the last hand transform even after ZIKHAND has cleared its ref.
constexpr unsigned hiddenInventory = 1;
constexpr unsigned nativeAmmoReserve = 2;

void HideStoredGeometry(std::uintptr_t object) {
    std::uintptr_t geometry = 0, table = 0;
    unsigned flags = 0;
    if (!Read(object + 8, geometry) || !Read(geometry + 0x3c, flags) || (flags & 0x400u) ||
        !Read(object, table))
        return;
    if (const auto hide = CodeMethod(table, 0x2c)) {
        using Visibility = void(__thiscall*)(void*);
        reinterpret_cast<Visibility>(hide)(reinterpret_cast<void*>(object));
    }
}

void HideStoredItem(std::uintptr_t db, Item item, std::uintptr_t table) {
    HideStoredGeometry(item.object);
    if (!Method(table, 0x2AC, weaponState))
        return;
    // These are the two auxiliary objects the native weapon-state setter
    // hides on a visibility transition. A weapon already hidden can skip it.
    for (unsigned offset : {0xbfu, 0xcbu}) {
        std::uint32_t reference = 0;
        if (Read(item.object + offset, reference) && reference)
            HideStoredGeometry(Resolve(db, reference));
    }
}
// VR detaches an item without running the end of the stock put-away
// action. ZIKTARGET can then keep publishing an aiming pose to scripts
// long after both weapon getters return null. End only the player's pose
// on a successful release. Do not change suspicion or witness memory.
void FinishWeaponAim(std::uintptr_t db, std::uintptr_t player, unsigned released, bool weapon) {
    H2HandLayout::Hand hands[2]{};
    std::uintptr_t table = 0, setAim = 0;
    if (!Read(player, table) || table != Address(playerTable) || !NativeHandsOf(player, hands))
        return;
    bool firearm = false;
    for (const auto& hand : hands)
        if (hand.active) {
            const auto object = Resolve(db, hand.reference);
            std::uintptr_t type = 0;
            if (!object || !Read(object, type))
                return;
            firearm |= Method(type, 0x304, 0x76FA0);
        }
    const auto target = player + 0x293;
    unsigned char active = 0, aiming = 0;
    if (!Read(target, active) || !Read(player + 0x40e, aiming) ||
        !H2WeaponSight::EndWeaponAim(weapon, firearm, active, aiming))
        return;

    constexpr unsigned char toggle[] = {0x8a, 0x54, 0x24, 0x04, 0x8a, 0x01, 0x88, 0x11, 0xc2, 0x04, 0x00};
    constexpr unsigned char pose[] = {0x8a, 0x44, 0x24, 0x04, 0x88, 0x81, 0x0e, 0x04, 0, 0, 0xc2, 0x04, 0x00};
    const bool steam = H2ExeProfile::IsSteam();
    const auto setActive = image + (steam ? 0x6e530u : 0x6fe20u);
    if (!Read(table + 0x438, setAim) || setAim != image + (steam ? 0x7fb90u : 0x81500u) ||
        !MatchBytes(setActive, toggle) || !MatchBytes(setAim, pose))
        return;
    using TargetToggle = unsigned char(__thiscall*)(void*, unsigned char);
    using AimToggle = void(__thiscall*)(void*, unsigned char);
    reinterpret_cast<TargetToggle>(setActive)(reinterpret_cast<void*>(target), 0);
    reinterpret_cast<AimToggle>(setAim)(reinterpret_cast<void*>(player), 0);
    if (diagnostic) {
        char line[128]{};
        std::snprintf(line, sizeof line, "H2 aim released=%08x target=%u aiming=%u", released,
                      unsigned(active), unsigned(aiming));
        diagnostic(line);
    }
}
bool Stow(std::uintptr_t db, std::uintptr_t player, unsigned side, const H2HandLayout::Hand (&hands)[2],
          Item item) {
    std::uintptr_t table = 0;
    if (!hands[side].active || hands[side].reference != item.reference ||
        !Stowable(db, player, side, hands, item, table))
        return false;
    if (!NativeGrip::SetHandReference(player, side, 0))
        return false;
    if (!ItemState(item.object, table, hiddenInventory)) {
        if (NativeGrip::SetHandReference(player, side, item.reference))
            ItemState(item.object, table, 0);
        return false;
    }
    HideStoredItem(db, item, table);
    FinishWeaponAim(db, player, item.reference, NativeWeaponMath::WeaponClass(item.object, reader));
    return true;
}
bool Equip(std::uintptr_t db, std::uintptr_t player, unsigned side, const H2HandLayout::Hand (&hands)[2],
           Item item, bool report = false) {
    std::uintptr_t table = 0;
    if (hands[side].active || hands[1 - side].reference == item.reference ||
        !Owned(db, player, item, table) || !FitsHands(db, item.object, !hands[1 - side].active, true))
        return false;
    if (!NativeGrip::SetHandReference(player, side, item.reference)) {
        if (report && diagnostic)
            diagnostic("H2 inventory equip: native hand reference was refused.");
        return false;
    }
    if (!ItemState(item.object, table, 0)) {
        if (report && diagnostic)
            diagnostic("H2 inventory equip: native item state did not enter held state.");
        NativeGrip::SetHandReference(player, side, 0);
        ItemState(item.object, table, hiddenInventory);
        return false;
    }
    return true;
}
Item ShoulderTop(unsigned side) {
    return shoulders[side].empty() ? Item{} : shoulders[side].back().item;
}
Item ShoulderLarge(unsigned side) {
    const auto& stack = shoulders[side];
    const auto found =
        std::find_if(stack.begin(), stack.end(), [](const StowedItem& entry) { return entry.large; });
    return found == stack.end() ? Item{} : found->item;
}
void PublishShoulder(unsigned side) {
    publishedHolsters[side].store(ShoulderTop(side).reference, std::memory_order_relaxed);
}
void ForgetShoulderItem(std::uint32_t reference) {
    for (unsigned slot = 0; slot < 2; ++slot) {
        auto& stack = shoulders[slot];
        const auto previous = stack.size();
        stack.erase(
            std::remove_if(stack.begin(), stack.end(),
                           [&](const StowedItem& entry) { return entry.item.reference == reference; }),
            stack.end());
        shoulderRevision += stack.size() != previous;
        PublishShoulder(slot);
    }
}
void RefreshShoulders(std::uintptr_t db, std::uintptr_t player, const H2HandLayout::Hand (&hands)[2],
                      bool discardHeld) {
    const auto now = GetTickCount();
    for (unsigned slot = 0; slot < 2; ++slot) {
        auto& stack = shoulders[slot];
        const auto previous = stack.size();
        stack.erase(std::remove_if(stack.begin(), stack.end(),
                                   [&](const StowedItem& entry) {
                                       const auto& item = entry.item;
                                       std::uintptr_t table = 0;
                                       if (!Owned(db, player, item, table))
                                           return true;
                                       const bool equipped =
                                           (hands[0].active && hands[0].reference == item.reference) ||
                                           (hands[1].active && hands[1].reference == item.reference);
                                       if (!equipped && entry.visibilityCheckUntil &&
                                           static_cast<LONG>(entry.visibilityCheckUntil - now) > 0) {
                                           unsigned state = 0;
                                           if (Read(item.object + 0x5c, state) && state == hiddenInventory)
                                               HideStoredItem(db, item, table);
                                       }
                                       return equipped && discardHeld;
                                   }),
                    stack.end());
        shoulderRevision += stack.size() != previous;
        PublishShoulder(slot);
    }
}
bool DropStored(std::uintptr_t db, std::uintptr_t player, unsigned slot, Item item, const CameraPose& wrist,
                DWORD now);
void ScanLevelBoundaries(std::uintptr_t root);
void ClearSceneState() {
    // Only private state is discarded here. A load may have already reused
    // the engine's entity references, addresses and physics components.
    playerOwner = sceneOwner = 0;
    opticalGrip = {};
    opticMounts[0] = opticMounts[1] = {};
    ItemJournal::level[0] = 0;
    ItemJournal::Clear();
    pickupRowCount = 0;
    pickupIndex.clear();
    indexedRevision = 0;
    indexedAt = 0;
    indexedItems = 0;
    poisonDrops = {};
    poisonDropCursor = 0;
    releaseTraces = {};
    checkStartingInventory = true;
    captureStartingHands = true;
    startingHands[0] = startingHands[1] = 0;
    ++shoulderRevision;
    sceneActorCount = 0;
    lootObserved.fill(0);
    lootSweep = 0;
    transport = {};
    levelBoundaryCount = 0;
    shotgunShellGeometry = shotgunShellScene = machineGunAmmoGeometry = 0;
    inventoryRequest = {};
    releasedColliders = {};
    releaseColliderCursor = 0;
    releasedBodyColliders = {};
    bodyColliderCursor = 0;
    for (unsigned side = 0; side < 2; ++side) {
        held[side] = {};
        pendingReleases[side] = {};
        shoulders[side].clear();
        PublishShoulder(side);
        bodyHolds[side] = {};
        PublishBodyContact(side, {});
        draggedActors[side] = 0;
        draggedBodies[side] = 0;
        draggedLimbs[side] = 0;
    }
    pickupHints[0] = pickupHints[1] = {};
    pickupShapes[0] = pickupShapes[1] = {};
    pickupFeet = std::numeric_limits<float>::quiet_NaN();
    pickupAttempt = 0;
    pickupScan = trackingAt = 0;
    AcquireSRWLockExclusive(&pickupLock);
    pickupPlayer = pickupTick = 0;
    pickupCaptions[0] = pickupCaptions[1] = {};
    pickupCaptionRefs[0] = pickupCaptionRefs[1] = 0;
    pickupCaptionSince[0] = pickupCaptionSince[1] = 0;
    ReleaseSRWLockExclusive(&pickupLock);
}
void ChangeScene(std::uintptr_t player, std::uintptr_t root) {
    opticMounts[0] = opticMounts[1] = {};
    const auto db = Database();
    if (sceneOwner == root)
        for (unsigned side = 0; side < 2; ++side)
            ReleaseBody(db, side);
    ClearSceneState();
    playerOwner = player;
    sceneOwner = root;
    ScanLevelBoundaries(root);
    ItemJournal::Begin();
}
Item StoredDuplicate(std::uintptr_t db, std::uintptr_t player, const H2HandLayout::Hand (&hands)[2],
                     Item donor, std::uint32_t model) {
    Item retained;
    unsigned count = 0;
    const bool read = VisitInventory(db, player, [&](Item item) {
        std::uint32_t storedModel = 0, state = 0;
        if (item.reference != donor.reference && item.reference != hands[0].reference &&
            item.reference != hands[1].reference && Read(item.object + 0x5c, state) &&
            (state == 1 || state == 2) && Read(item.object + 0x60, storedModel) && storedModel == model) {
            retained = item;
            if (++count == 2)
                return false;
        }
        return true;
    });
    return read && count == 2 ? retained : Item{};
}
bool Salvage(std::uintptr_t db, std::uintptr_t player, Item donor, Item retained) {
    std::uintptr_t root = 0, table = 0, retainedTable = 0;
    if (!Read(db + 0xAD8, root) || !root || !Owned(db, player, donor, table) ||
        !Owned(db, player, retained, retainedTable))
        return false;
    using GetAmmo = std::uintptr_t(__thiscall*)(void*);
    std::uint32_t state = 0;
    if (!Read(donor.object + 0x5c, state) || state != hiddenInventory)
        return false;
    int loaded = 0, before = 0, after = 0;
    if (NativeWeaponMath::WeaponClass(donor.object, reader)) {
        if (!NativeWeapon::LoadedRounds(donor.object, loaded))
            return false;
        if (loaded) {
            const auto donorAmmo = reinterpret_cast<GetAmmo>(CodeMethod(table, 0x32C));
            const auto retainedAmmo = reinterpret_cast<GetAmmo>(CodeMethod(retainedTable, 0x32C));
            if (!donorAmmo || !retainedAmmo ||
                donorAmmo(reinterpret_cast<void*>(donor.object)) !=
                    retainedAmmo(reinterpret_cast<void*>(retained.object)) ||
                !NativeWeapon::SalvageRounds(player, retained.object, loaded, before, after))
                return false;
        }
    }
    SetOwner(donor.object, 0, root);
    std::uint32_t owner = 0;
    if (Resolve(db, donor.reference) == donor.object) {
        if (!Read(donor.object + 0x64, owner) || owner) {
            if (loaded)
                NativeWeapon::UndoSalvagedRounds(player, retained.object, before, after);
            return false;
        }
        // CUI and the reload update can still hold this frame's ZREF after
        // the native inventory removal. Leave the retired, hidden geometry
        // to its scene owner so those readers can finish the update safely.
        HideStoredItem(db, donor, table);
    }
    if (diagnostic)
        diagnostic("H2 shoulder duplicate transferred its rounds to the native reserve.");
    return true;
}
bool Store(std::uintptr_t db, std::uintptr_t player, unsigned hand, unsigned slot,
           const H2HandLayout::Hand (&hands)[2], Item item, const CameraPose& wrist, DWORD now) {
    std::uintptr_t table = 0;
    std::uint32_t model = 0;
    if (!Stowable(db, player, hand, hands, item, table))
        return false;
    const auto size = ItemSize(db, item, model);
    if (size == StorageSize::Unknown)
        return false;
    RefreshShoulders(db, player, hands, false);
    const bool large = size == StorageSize::Large;
    const auto prior = large ? ShoulderLarge(slot) : Item{};
    std::uint32_t priorModel = 0;
    const bool replace = prior.reference && prior.reference != item.reference;
    if (replace && !Read(prior.object + 0x60, priorModel))
        return false;
    const auto duplicate = replace && priorModel == model ? prior
                           : !large && NativeWeaponMath::WeaponClass(item.object, reader)
                               ? StoredDuplicate(db, player, hands, item, model)
                               : Item{};
    const bool inHand = hands[hand].active && hands[hand].reference == item.reference;
    if (inHand && !Stow(db, player, hand, hands, item))
        return false;
    if (!inHand) {
        if (!ItemState(item.object, table, hiddenInventory))
            return false;
        HideStoredItem(db, item, table);
    }
    const auto id = ItemJournal::Identify(db, item);
    const bool success = duplicate.reference ? Salvage(db, player, item, duplicate)
                                             : !replace || DropStored(db, player, slot, prior, wrist, now);
    if (!success) {
        H2HandLayout::Hand current[2]{};
        if (inHand && NativeHandsOf(player, current) && Equip(db, player, hand, current, item)) {
            held[hand].grip.Pause(false);
        }
        return false;
    }
    if (inHand)
        held[hand] = {};
    ForgetShoulderItem(item.reference);
    if (!duplicate.reference) {
        if (replace)
            ForgetShoulderItem(prior.reference);
        shoulders[slot].push_back({item, large, now + 350});
        PublishShoulder(slot);
    }
    ++shoulderRevision;
    ++holsterStores[slot];
    ItemJournal::Write(duplicate.reference ? "merge" : "store", id,
                       inHand ? ItemJournal::Hand(hand) : "inventory",
                       duplicate.reference ? "reserve" : ItemJournal::Shoulder(slot));
    NativeReloadAudio::Play(nullptr, NativeReloadAudio::Cue::Holster, slot);
    return true;
}
// A mission can supply an owned item in the reserve state. Match the
// normal holster transition without equipping it or replacing a shoulder.
// Do not change item state while the game's inventory iterator is live.
void HideStartingWeapons(std::uintptr_t db, std::uintptr_t player, const H2HandLayout::Hand (&hands)[2]) {
    if (!checkStartingInventory)
        return;
    std::vector<Item> pending;
    if (!VisitInventory(db, player, [&](Item item) {
            unsigned state = 0, model = 0;
            if (!Read(item.object + 0x5c, state))
                return true;
            const auto where = hands[0].active && hands[0].reference == item.reference ? ItemJournal::Hand(0)
                               : hands[1].active && hands[1].reference == item.reference
                                   ? ItemJournal::Hand(1)
                                   : ItemJournal::Storage(item.reference);
            ItemJournal::MoveItem(db, item, "loadout", "mission", where);
            if (!NativeWeaponMath::WeaponClass(item.object, reader))
                return true;
            const bool inHand = (hands[0].active && hands[0].reference == item.reference) ||
                                (hands[1].active && hands[1].reference == item.reference);
            if (H2WeaponSight::HideOnEntry(ItemSize(db, item, model), state, inHand))
                pending.push_back(item);
            return true;
        }))
        return;
    checkStartingInventory = false;
    for (const auto item : pending) {
        std::uintptr_t table = 0;
        unsigned state = 0;
        if (!Owned(db, player, item, table) || !Read(item.object + 0x5c, state) || state > 2)
            continue;
        if (state != hiddenInventory && !ItemState(item.object, table, hiddenInventory))
            continue;
        HideStoredItem(db, item, table);
        if (diagnostic && state != hiddenInventory) {
            char message[112];
            std::snprintf(message, sizeof(message), "H2 concealed loadout weapon %08x from state %u.",
                          item.reference, state);
            diagnostic(message);
        }
    }
}
void StoreStartingWeapons(std::uintptr_t db, std::uintptr_t player, H2HandLayout::Hand (&hands)[2],
                          const NativeHands::VisualTargets& targets, DWORD now, bool busy) {
    if (captureStartingHands) {
        for (unsigned side = 0; side < 2; ++side)
            if (hands[side].active &&
                NativeWeaponMath::WeaponClass(Resolve(db, hands[side].reference), reader))
                startingHands[side] = hands[side].reference;
        if (H2HandLayout::SharedItem(hands[0], hands[1]))
            startingHands[0] = 0;
        captureStartingHands = busy;
    }
    if (busy)
        return;
    for (unsigned side = 0; side < 2; ++side) {
        auto& reference = startingHands[side];
        if (!reference)
            continue;
        if (!hands[side].active || hands[side].reference != reference || held[side].item.reference) {
            reference = 0;
            continue;
        }
        const Item item{reference, Resolve(db, reference)};
        const unsigned other = 1 - side;
        const bool shared = hands[other].active && hands[other].reference == reference;
        std::uintptr_t table = 0;
        if (!Owned(db, player, item, table))
            continue;
        if (!shared && targets.active[side] && targets.grip[side] >= .65f) {
            held[side].item = item;
            held[side].grip.down = true;
            reference = 0;
            continue;
        }
        if (shared) {
            unsigned char firing = 1, pending = 1;
            if (!Read(item.object + 0xf1, firing) || !Read(item.object + 0xf2, pending) || firing ||
                pending || !NativeGrip::SetHandReference(player, other, 0))
                continue;
            hands[other] = {};
        }
        if (Store(db, player, side, side, hands, item, targets.pose[side], now)) {
            hands[side] = {};
            reference = 0;
        } else if (shared && NativeGrip::SetHandReference(player, other, item.reference))
            H2HandLayout::ReadHand(image, player, other, reader, hands[other]);
    }
}
bool AmmunitionItem(std::uintptr_t object) {
    std::uintptr_t metadata = 0;
    std::uint32_t type = 0;
    return Read(object + 0xc, metadata) && Read(metadata + 0x23, type) && type == 0x1007d8; // ZItemAmmo
}
bool PoisonItem(std::uintptr_t db, std::uintptr_t object) {
    std::uint32_t reference = 0;
    if (!Read(object + 0x60, reference) || !reference)
        return false;
    const auto model = Resolve(db, reference);
    for (const char* name : {"PillGlassPoison", "Poison", "PoisonWater", "FishFuguPoisonPiece"})
        if (H2PairEquipGuard::Name(model, name, reader))
            return true;
    return false;
}
PoisonDrop* FindPoisonDrop(Item item) {
    for (auto& drop : poisonDrops)
        if (drop.item.reference == item.reference && drop.item.object == item.object)
            return &drop;
    return nullptr;
}
PoisonDrop& RememberPoison(Item item) {
    if (auto* drop = FindPoisonDrop(item))
        return *drop;
    auto& drop = poisonDrops[poisonDropCursor++ % poisonDrops.size()];
    drop = {};
    drop.item = item;
    return drop;
}
bool FreeItem(std::uintptr_t db, std::uintptr_t object, std::uintptr_t table, bool otherHandFree) {
    std::uint32_t owner = 0, state = 0;
    if (held[0].supply.item.object == object || held[1].supply.item.object == object || !ItemMethods(table) ||
        !Read(object + 0x64, owner) || owner || !Read(object + 0x5C, state) || state != 0)
        return false;
    return FitsHands(db, object, otherHandFree, true) || AmmunitionItem(object);
}

bool Localized(std::uintptr_t db, const char* group, const char* key, std::array<char, 64>& value) {
    std::uintptr_t strings = 0, table = 0, entry = 0;
    const auto lookup = image + (H2ExeProfile::IsSteam() ? 0x291b0u : 0x2aa30u);
    constexpr unsigned char prefix[] = {0x8b, 0x54, 0x24, 4,    0x81, 0xec, 0xc8, 0,
                                        0,    0,    0x53, 0x8b, 0xd9, 0x56, 0x57};
    unsigned char actual[sizeof prefix]{};
    if (!Read(db + 0xae0, strings) || !Read(strings, table) || !Read(table, entry) || entry != lookup ||
        !Read(entry, actual) || std::memcmp(actual, prefix, sizeof prefix) != 0)
        return false;
    using Lookup = const char*(__thiscall*)(void*, const char*, const char*);
    const auto* text = reinterpret_cast<Lookup>(entry)(reinterpret_cast<void*>(strings), group, key);
    if (!text || text == key || !Read(reinterpret_cast<std::uintptr_t>(text), value))
        return false;
    const auto end =
        std::find_if(value.begin(), value.end(), [](char c) { return c == 0 || c == '\r' || c == '\n'; });
    if (end == value.begin() || end == value.end())
        return false;
    *end = 0;
    return std::strcmp(value.data(), key) != 0;
}
bool ItemCaption(std::uintptr_t db, std::uintptr_t object, std::array<char, 64>& caption) {
    std::uint32_t typeReference = 0;
    std::uintptr_t name = 0;
    std::array<char, 64> key{};
    if (!Read(object + 0x60, typeReference) || !Read(Resolve(db, typeReference) + 4, name) ||
        !Read(name, key) || !key[0] || !std::memchr(key.data(), 0, key.size()))
        return false;
    // WeaponDisplay and stock floor actions share the short-name group.
    for (const char* group : {"AllLevels/Items/ShortNames", "AllLevels/Items/LongNames"}) {
        if (Localized(db, group, key.data(), caption))
            return true;
    }
    caption = key;
    return true;
}

Vec3 ItemMarker(std::uintptr_t db, std::uintptr_t object, unsigned offset, Vec3 fallback) {
    std::uint32_t reference = 0;
    std::uintptr_t marker = 0, markerGeometry = 0, root = 0, ancestor = 0;
    if (!Read(object + offset, reference) || !(marker = Resolve(db, reference)) ||
        !Read(marker + 8, markerGeometry) || !Read(object + 8, root))
        return fallback;
    ancestor = markerGeometry;
    for (unsigned depth = 0; depth < 5 && Read(ancestor + 0x50, ancestor) && ancestor; ++depth) {
        if (ancestor != root)
            continue;
        CameraPose pose;
        if (NativeBody::WorldRoot(marker, reader, pose))
            return pose.position;
        break;
    }
    return fallback;
}

PickupShape MeasurePickup(std::uintptr_t object, std::uintptr_t resources) {
    PickupShape shape;
    shape.weapon = NativeWeaponMath::WeaponClass(object, reader);
    std::array<std::uintptr_t, 65> bases{};
    unsigned count = 0;
    if (resources && H2WeaponScaleOwner::Enumerate(image, object, reader, bases, count))
        shape.bounds =
            H2WeaponScaleOwner::ModelBounds(bases, count, resources, units, reader, shape.low, shape.high);
    return shape;
}
bool OnBoard(std::uintptr_t object) {
    if (!transport.current)
        return false;
    for (const auto& cargo : transport.cargo)
        if (cargo.item.object == object && cargo.box == transport.current->box.reference)
            return true;
    return false;
}
bool FloorPickup(const CameraPose& pose, const PickupShape& shape) {
    const auto center =
        shape.bounds && !shape.weapon ? PropCenter(pose, shape.low, shape.high) : pose.position;
    return AtFloor((center.y - pickupFeet) / units);
}
CameraPose PickupPalm(CameraPose wrist) {
    wrist.position = Add(wrist.position, Scale(wrist.basis.right, .075f * units));
    return wrist;
}
float ReachableItem(std::uintptr_t db, std::uintptr_t object, const CameraPose& wrist, const CameraPose& pose,
                    const PickupShape& shape, Vec3& point) {
    point = pose.position;
    const auto palm = PickupPalm(wrist);
    const bool cargo = OnBoard(object);
    const bool floor = cargo || FloorPickup(pose, shape);
    const auto grip = shape.weapon && !shape.bounds ? ItemMarker(db, object, 0x68, point) : point;
    const auto muzzle = shape.weapon && !shape.bounds ? ItemMarker(db, object, 0xab, grip) : grip;
    if (shape.bounds)
        point = PropCenter(pose, shape.low, shape.high);
    else if (shape.weapon)
        point = Scale(Add(grip, muzzle), .5f);
    const auto scoreFrom = [&](const CameraPose& origin, bool aim) {
        auto target = point;
        const float score = shape.bounds ? PickupBox(origin, pose, shape.low, shape.high, units, aim, target)
                            : shape.weapon ? PickupSegment(origin, grip, muzzle, units, target, aim)
                                           : PickupScore(origin, target, units, aim);
        // A truck's collision hull can cover its own floor. Restrict the
        // exception to a hand and a tracked drop in this exact vehicle.
        const bool inside =
            cargo && transport.current->bed.Contains(transport.current->bed.Local(origin.position));
        return score < PickupMiss && (inside || NativeMelee::ReachClear(playerOwner, object, origin.position,
                                                                        target, floor))
                   ? score
                   : PickupMiss;
    };
    const float nearby = scoreFrom(palm, false);
    return nearby < PickupMiss ? nearby : scoreFrom(wrist, floor);
}

template <class Visit> void VisitWorldManual(std::uintptr_t root, Visit visit) {
    constexpr unsigned maxVisits = 12288;
    struct GeometryLinks {
        std::uintptr_t parent, object, previousOrUnused, nextOrUnused, next;
    };
    std::array<std::uintptr_t, 64> branches{};
    unsigned count = 0;
    std::uintptr_t node = 0;
    Read(root + 0x50, node);
    for (unsigned visited = 0; visited < maxVisits && (node || count); ++visited) {
        if (!node)
            node = branches[--count];
        GeometryLinks link{};
        if (!Read(node + 0x50, link)) {
            node = 0;
            continue;
        }
        std::uintptr_t table = 0, base = 0, child = 0;
        if (link.object && Read(link.object + 8, base) && base == node && Read(link.object, table) && table) {
            if (count < branches.size() && Method(table, 0x240, 0x410E0))
                Read(link.object + 0x50, child);
            visit(link.object, node, table);
        }
        const auto sibling = link.next == node ? 0 : link.next;
        if (child && child != node && child != sibling) {
            // Descend first so the stack holds the tree depth, not all rooms
            // on a level. Wide missions can have more siblings than slots.
            if (sibling)
                branches[count++] = sibling;
            node = child;
        } else
            node = sibling;
    }
}
template <class Visit> void VisitWorld(std::uintptr_t root, Visit visit) {
    std::uintptr_t table = 0, method = 0, node = 0;
    if (nativeWorldNext && Read(root, table) && Read(table + 0x54, method) &&
        method == reinterpret_cast<std::uintptr_t>(nativeWorldNext) && Read(root + 0x50, node)) {
        struct Header {
            std::uintptr_t table, name, geometry, info;
        };
        struct Entry {
            std::uintptr_t object, node, table;
        };
        std::vector<Entry> entries;
        entries.reserve(4096);
        bool valid = true;
        for (unsigned count = 0; node && count < 65536; ++count) {
            std::uintptr_t object = 0;
            Header header{};
            if (!Read(node + 0x54, object) || (object && (!Read(object, header) || !header.info))) {
                valid = false;
                break;
            }
            if (object && header.geometry == node && header.table)
                entries.push_back({object, node, header.table});
            const auto previous = node;
            nativeWorldNext(reinterpret_cast<void*>(root), &node);
            if (previous == node) {
                valid = false;
                break;
            }
        }
        if (valid && !node) {
            for (const auto& entry : entries)
                visit(entry.object, entry.node, entry.table);
            return;
        }
    }
    VisitWorldManual(root, visit);
}
// Item/actor membership only changes when a relevant native geometry subtree
// is linked or unlinked. Positions, ownership and visibility are read live.
void InvalidateWorldIndex(std::uintptr_t node) {
    std::uintptr_t object = 0, info = 0;
    std::uint32_t type = 0;
    if (!Read(node + 0x54, object) || !object)
        return;
    if (!Read(object + 0xc, info) || !Read(info + 0x23, type) || (type & 0x100000u) || Npc(object))
        ++worldRevision;
}
std::uintptr_t __fastcall AttachWorldHook(void* group, void*, void* node, bool insert, bool notify) {
    const auto result = originalAttach(group, node, insert, notify);
    InvalidateWorldIndex(reinterpret_cast<std::uintptr_t>(node));
    return result;
}
std::uintptr_t __fastcall DetachWorldHook(void* group, void*, void* node, bool notify) {
    InvalidateWorldIndex(reinterpret_cast<std::uintptr_t>(node));
    return originalDetach(group, node, notify);
}
bool InstallWorldIndex() {
    const auto next = image + (H2ExeProfile::IsSteam() ? 0x3fcc0 : 0x41540);
    const auto attach = image + (H2ExeProfile::IsSteam() ? 0x3e6c0 : 0x3ff30);
    const auto detach = image + (H2ExeProfile::IsSteam() ? 0x3ea20 : 0x40290);
    constexpr unsigned char iterator[] = {
        0x8b, 0x41, 0x4c, 0x85, 0xc0, 0x8b, 0x54, 0x24, 4,    0x56, 0x75, 0x11, 0x8b, 2,    0x3b, 0x41,
        8,    0x75, 0x0a, 0xc7, 2,    0,    0,    0,    0,    0x5e, 0xc2, 4,    0,    0x8b, 2,    0x8b,
        0x70, 0x54, 0x85, 0xf6, 0x74, 8,    0x8b, 0x76, 0x0c, 0x8b, 0x76, 0x23, 0xeb, 5,    0xbe, 2,
        0,    0x20, 0,    0xf7, 0xc6, 0,    0,    0x10, 0,    0x74, 0x0a, 0x8b, 0x40, 0x54, 0x8b, 0x40,
        0x50, 0x85, 0xc0, 0x75, 0x20, 0x8b, 2,    0x8b, 0x70, 0x60, 0x85, 0xf6, 0x75, 0x12, 0x8b, 0x40,
        0x50, 0x89, 2,    0x3b, 0x41, 8,    0x74, 0xbb, 0x85, 0xc0, 0x75, 0xe9, 0x5e, 0xc2, 4,    0,
        0x8b, 0x0a, 0x8b, 0x41, 0x60, 0x89, 2,    0x5e, 0xc2, 4,    0};
    constexpr unsigned char attachStart[] = {0x53, 0x55, 0x56, 0x8b, 0x74, 0x24, 0x10,
                                             0x57, 0x8b, 0xf9, 0x8b, 0xce, 0xe8};
    constexpr unsigned char attachLink[] = {0x8b, 0x46, 0x50, 0x33, 0xdb, 0x3b,
                                            0xc3, 0x74, 0x13, 0x8b, 0xce, 0xe8};
    constexpr unsigned char detachStart[] = {0x56, 0x8b, 0x74, 0x24, 8,    0x57, 0x8b,
                                             0xf9, 0x6a, 0,    0x8b, 0xce, 0xe8};
    constexpr unsigned char detachLink[] = {0x8b, 0x46, 0x3c, 0xa9, 0, 0x0c, 0x20, 0,
                                            0x75, 0x1e, 0xa9, 0,    0, 4,    0};
    std::uintptr_t method = 0;
    if (Read(Address(0x245888) + 0x54, method) && method == next && MatchBytes(next, iterator))
        nativeWorldNext = reinterpret_cast<WorldNext>(next);
    if (!nativeWorldNext || !MatchBytes(attach, attachStart) || !MatchBytes(attach + 17, attachLink) ||
        !MatchBytes(detach, detachStart) || !MatchBytes(detach + 17, detachLink))
        return false;
    auto* attachSite = reinterpret_cast<void*>(attach);
    auto* detachSite = reinterpret_cast<void*>(detach);
    if (MH_CreateHook(attachSite, reinterpret_cast<void*>(&AttachWorldHook),
                      reinterpret_cast<void**>(&originalAttach)) != MH_OK)
        return false;
    if (MH_CreateHook(detachSite, reinterpret_cast<void*>(&DetachWorldHook),
                      reinterpret_cast<void**>(&originalDetach)) != MH_OK) {
        MH_RemoveHook(attachSite);
        return false;
    }
    if (MH_EnableHook(attachSite) == MH_OK && MH_EnableHook(detachSite) == MH_OK)
        return true;
    MH_RemoveHook(detachSite);
    MH_RemoveHook(attachSite);
    originalAttach = nullptr;
    originalDetach = nullptr;
    return false;
}
void RegisterTruck(std::uintptr_t db, std::uintptr_t object, std::uintptr_t geometry) {
    if (!db)
        return;
    std::uintptr_t address = 0;
    char name[21]{};
    if (!Read(object + 4, address) || !Read(address, name))
        return;
    const bool military = !std::strncmp(name, "TruckMilitaryRussian", 20);
    const bool covered = !std::strncmp(name, "TruckRegular", 12);
    const bool modelVolume = military || covered;
    const bool marker = !std::strncmp(name, "CheckInsideBox", 14) || !std::strncmp(name, "TruckPosBox", 11);
    if (!modelVolume && !marker)
        return;
    std::uintptr_t vehicle = modelVolume ? object : 0;
    if (marker) {
        // Follow the original vehicle hierarchy. A road position box or a
        // script trigger on a different group is not a truck cargo bed.
        std::uintptr_t node = geometry;
        for (unsigned depth = 0; depth < 8; ++depth) {
            if (!Read(node + 0x50, node) || !node)
                break;
            std::uintptr_t owner = 0;
            char model[80]{};
            if (!Read(node + 0x54, owner) || !owner)
                break;
            ReleaseObjectName(owner, model);
            if (!std::strncmp(model, "TruckRegular", 12) ||
                !std::strncmp(model, "TruckMilitaryRussian", 20)) {
                vehicle = owner;
                break;
            }
        }
    }
    if (!vehicle)
        return;
    Truck truck;
    CameraPose pose;
    Vec3 extents;
    truck.box = {Reference(db, object), object};
    truck.vehicle = {Reference(db, vehicle), vehicle};
    if (!truck.box.reference || !truck.vehicle.reference || !Read(geometry + 0x40, extents) ||
        !NativeBody::WorldRoot(object, reader, pose))
        return;
    truck.modelVolume = modelVolume;
    if (modelVolume) {
        const bool matched = military ? H2TruckBed::MilitaryVolume(extents, truck.localVolume, truck.extents)
                                      : H2TruckBed::CoveredVolume(extents, truck.localVolume, truck.extents);
        if (!matched)
            return;
        pose = H2TruckBed::VolumeWorld(pose, truck.localVolume);
    } else
        truck.extents = extents;
    if (!H2TruckBed::FromBox(pose, truck.extents, truck.bed))
        return;
    auto end = transport.trucks.begin() + transport.count;
    const auto existing = std::find_if(transport.trucks.begin(), end,
                                       [&](const Truck& old) { return old.vehicle == truck.vehicle; });
    if (existing != end) {
        if (!existing->modelVolume || truck.modelVolume)
            return;
        for (auto& cargo : transport.cargo)
            if (cargo.box == existing->box.reference)
                cargo.box = truck.box.reference;
        *existing = truck; // Prefer the mission's own cargo volume when present.
    } else if (transport.count < transport.trucks.size())
        transport.trucks[transport.count++] = truck;
}
constexpr char shotgunShellModel[] = "Cartridge_ShotgunEmpty_01";
bool ShotgunShellModel(std::uintptr_t object, std::uintptr_t geometry) {
    std::uintptr_t address = 0;
    char name[sizeof shotgunShellModel]{};
    unsigned primitive = 0;
    return Read(object + 4, address) && Read(address, name) &&
           !std::memcmp(name, shotgunShellModel, sizeof name) && Read(geometry + 0x68, primitive) &&
           primitive;
}
void DiscoverAmmoGeometry(std::uintptr_t object, std::uintptr_t node) {
    if (shotgunShellGeometry && machineGunAmmoGeometry)
        return;
    std::uintptr_t text = 0;
    char name[32]{};
    unsigned primitive = 0;
    if (!Read(object + 4, text) || !Read(text, name) || !std::memchr(name, 0, sizeof name))
        return;
    const bool shell = !shotgunShellGeometry && !std::strcmp(name, shotgunShellModel);
    const bool belt = !machineGunAmmoGeometry && !std::strcmp(name, "Ammo_MG");
    if ((shell || belt) && Read(node + 0x68, primitive) && primitive) {
        if (shell)
            shotgunShellGeometry = node;
        if (belt)
            machineGunAmmoGeometry = node;
    }
}
struct IndexClass {
    std::uintptr_t table = 0;
    bool item = false, actor = false;
};
struct IndexClassCache {
    std::array<IndexClass, 128> classes{};
    unsigned count = 0;
    IndexClass Lookup(std::uintptr_t table) {
        const auto end = classes.begin() + count;
        const auto found =
            std::find_if(classes.begin(), end, [table](const auto& entry) { return entry.table == table; });
        if (found != end)
            return *found;
        std::uintptr_t activate = 0;
        const IndexClass entry{table, Method(table, 0x2cc, setOwner), BodyMethod(table, activate)};
        if (count < classes.size())
            classes[count++] = entry;
        return entry;
    }
};
void IndexCandidate(IndexClassCache& cache, std::uintptr_t db, std::uintptr_t object, std::uintptr_t table) {
    const auto type = cache.Lookup(table);
    if (type.actor)
        RememberActor(db, object, table);
    if (type.item) {
        const auto reference = Reference(db, object);
        if (reference)
            pickupIndex.push_back({reference, object});
    }
}
void ScanLevelBoundaries(std::uintptr_t root) {
    transport = {};
    levelBoundaryCount = 0;
    shotgunShellGeometry = 0;
    machineGunAmmoGeometry = 0;
    shotgunShellScene = root;
    const auto db = Database();
    pickupIndex.clear();
    indexedRevision = worldRevision.load();
    indexedAt = GetTickCount();
    IndexClassCache classes;
    VisitWorld(root, [&](std::uintptr_t object, std::uintptr_t geometry, std::uintptr_t table) {
        if (db)
            IndexCandidate(classes, db, object, table);
        RegisterTruck(db, object, geometry);
        if (!ItemJournal::level[0]) {
            char path[8]{};
            std::uintptr_t name = 0;
            if (Read(object + 4, name) && Read(name, path) && (path[0] == 'C' || path[0] == 'c') &&
                path[2] == '-' && path[4] == '/' && path[1] >= '0' && path[1] <= '9' && path[3] >= '0' &&
                path[3] <= '9')
                std::memcpy(ItemJournal::level, path, 4);
        }
        DiscoverAmmoGeometry(object, geometry);
        if (!setCollisionFlags || levelBoundaryCount == levelBoundaries.size())
            return;
        unsigned flags = 0;
        std::uintptr_t address = 0;
        char name[72]{};
        if (!Read(geometry + 0x3C, flags) || !(flags & (heroCollision | shotCollision)) ||
            !Read(object + 4, address) || !Read(address, name) || !std::memchr(name, 0, sizeof name))
            return;
        for (char& ch : name)
            if (ch >= 'A' && ch <= 'Z')
                ch = static_cast<char>(ch - 'A' + 'a');
        if (std::strncmp(name, "coli_", 5) && std::strncmp(name, "coli-", 5))
            return;
        for (const char* marker : {"boatarea", "border", "boundary", "barrier", "invisiblewall", "nowalk",
                                   "wall", "limit", "block"}) {
            if (!std::strstr(name + 5, marker))
                continue;
            levelBoundaries[levelBoundaryCount++] = {object, geometry};
            return;
        }
    });
    indexedItems = static_cast<std::uint32_t>(pickupIndex.size());
    ++indexRebuilds;
}
bool RefreshWorldCandidates(std::uintptr_t db, std::uintptr_t root, DWORD now, bool force = false) {
    const auto revision = worldRevision.load();
    // Reconcile periodically as well, since script code can replace an
    // instance without running the ordinary attach/detach pair.
    if (PickupIndexFresh(worldIndexHooks, indexedAt, now, indexedRevision, revision, force))
        return false;
    pickupIndex.clear();
    IndexClassCache classes;
    const bool discoverTrucks = !transport.discoveryAt || now - transport.discoveryAt >= 1500;
    if (discoverTrucks)
        transport.discoveryAt = now;
    VisitWorld(root, [&](std::uintptr_t object, std::uintptr_t node, std::uintptr_t table) {
        if (discoverTrucks)
            RegisterTruck(db, object, node);
        DiscoverAmmoGeometry(object, node);
        IndexCandidate(classes, db, object, table);
    });
    indexedRevision = revision;
    indexedAt = now;
    indexedItems = static_cast<std::uint32_t>(pickupIndex.size());
    ++indexRebuilds;
    return true;
}
std::uintptr_t PickupResources() {
    std::uintptr_t engine = 0, renderer = 0, resources = 0;
    if (Read(Address(0x2A8C64), engine) && Read(engine + 0x18A0, renderer))
        Read(renderer + 0x20, resources);
    return resources;
}
void UpdateTransport(std::uintptr_t db, std::uintptr_t player, DWORD now) {
    if (!transport.count || transport.updated == now)
        return;
    transport.updated = now;
    transport.current = nullptr;
    CameraPose feet;
    const bool valid = NativeBody::WorldRoot(player, reader, feet);
    for (unsigned i = 0; i < transport.count; ++i) {
        auto& truck = transport.trucks[i];
        CameraPose box;
        truck.valid = Resolve(db, truck.box.reference) == truck.box.object &&
                      NativeBody::WorldRoot(truck.box.object, reader, box);
        if (truck.valid && truck.modelVolume)
            box = H2TruckBed::VolumeWorld(box, truck.localVolume);
        truck.valid = truck.valid && H2TruckBed::FromBox(box, truck.extents, truck.bed);
        if (truck.valid && valid && truck.bed.Passenger(feet.position))
            transport.current = &truck;
    }
    for (auto& cargo : transport.cargo) {
        if (!cargo.item.reference)
            continue;
        const auto end = transport.trucks.begin() + transport.count;
        const auto truck = std::find_if(transport.trucks.begin(), end,
                                        [&](const Truck& t) { return t.box.reference == cargo.box; });
        std::uintptr_t table = 0;
        const auto item = cargo.item;
        if (truck == end || !truck->valid || Resolve(db, item.reference) != item.object ||
            !Read(item.object, table) || !FreeItem(db, item.object, table, true)) {
            cargo = {};
            continue;
        }
        Move(item.object, cargo.drop.Pose(truck->bed, (now - cargo.tick) * .001f));
    }
}
bool ReleaseInTruck(Item item, const CameraPose& pose, const Impulse& impulse, DWORD now) {
    const auto* truck = transport.current;
    if (!truck || !truck->valid || now - transport.updated > 100)
        return false;
    const auto slot = std::find_if(transport.cargo.begin(), transport.cargo.end(),
                                   [](const Cargo& entry) { return !entry.item.reference; });
    if (slot == transport.cargo.end())
        return false;
    const auto shape = MeasurePickup(item.object, PickupResources());
    const auto low = shape.bounds ? shape.low : Vec3{-2, -2, -2};
    const auto high = shape.bounds ? shape.high : Vec3{2, 2, 2};
    H2TruckBed::Drop drop;
    if (!H2TruckBed::Place(truck->bed, pose, impulse.velocity, low, high, drop))
        return false;
    using Remove = void(__thiscall*)(void*, const char*);
    Native<Remove>(removeComponent)(reinterpret_cast<void*>(item.object), rigidBodyName);
    ForgetReleasedCollider(item);
    *slot = {item, truck->box.reference, drop, now};
    Move(item.object, drop.Pose(truck->bed, 0.f));
    return true;
}
void OfferPickup(std::uintptr_t db, Item item, const CameraPose& wrist, const CameraPose& pose,
                 const PickupShape& shape, unsigned side) {
    Vec3 point;
    const float distance = ReachableItem(db, item.object, wrist, pose, shape, point);
    if (distance >= PickupMiss || distance >= pickupHints[side].score)
        return;
    pickupHints[side] = {item, point, distance};
    pickupShapes[side] = shape;
}
void FindAirbornePickup(std::uintptr_t db, const CameraPose& wrist, unsigned side, bool otherHandFree,
                        DWORD now) {
    // A weapon can cross the palm between two regular scene scans.
    for (const auto& release : releasedColliders) {
        const auto object = release.item.object;
        if (!object || now - release.tick >= 950 || release.supported ||
            !ReleasedColliderOwned(release, db, now))
            continue;
        CameraPose pose;
        std::uintptr_t table = 0;
        if (!NativeBody::WorldRoot(object, reader, pose) ||
            Length(Subtract(pose.position, wrist.position)) > 2.7f * units || !Read(object, table) ||
            !FreeItem(db, object, table, otherHandFree))
            continue;
        const auto shape = MeasurePickup(object, PickupResources());
        if (!FloorPickup(pose, shape))
            OfferPickup(db, release.item, wrist, pose, shape, side);
    }
}
void FindPickups(std::uintptr_t db, std::uintptr_t root, const NativeHands::VisualTargets& targets,
                 unsigned eligible, const H2HandLayout::Hand (&hands)[2], bool forceIndex) {
    LARGE_INTEGER start{}, end{}, frequency{};
    QueryPerformanceCounter(&start);
    const auto resources = PickupResources();
    const auto now = GetTickCount();
    pickupRowCount = 0;
    RefreshWorldCandidates(db, root, now, forceIndex);
    for (const auto& item : pickupIndex) {
        const auto object = item.object;
        std::uintptr_t node = 0, table = 0;
        std::uint32_t flags = 0;
        CameraPose pose;
        if (Resolve(db, item.reference) != object || !Read(object, table) || !Read(object + 8, node) ||
            !Read(node + 0x3C, flags) || (flags & 0x04000800u) ||
            !NativeBody::WorldRoot(object, reader, pose))
            continue;
        unsigned nearby = 0;
        for (unsigned side = 0; side < 2; ++side) {
            const auto delta = Subtract(pose.position, targets.pose[side].position);
            if ((eligible & (1u << side)) && Dot(delta, delta) <= 7.29f * units * units &&
                FreeItem(db, object, table, !hands[1 - side].active))
                nearby |= 1u << side;
        }
        if (!nearby)
            continue;
        auto shape = MeasurePickup(object, resources);
        shape.floor = OnBoard(object) || FloorPickup(pose, shape);
        if (pickupRowCount < pickupRows.size()) {
            auto& row = pickupRows[pickupRowCount];
            row.item = item;
            if (ItemCaption(db, object, row.name))
                ++pickupRowCount;
        }
        for (unsigned side = 0; side < 2; ++side) {
            if (!(nearby & (1u << side)))
                continue;
            OfferPickup(db, item, targets.pose[side], pose, shape, side);
        }
    }
    ++pickupQueries;
    if (QueryPerformanceCounter(&end) && QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0 &&
        end.QuadPart >= start.QuadPart)
        pickupQueryMicros +=
            static_cast<std::uint64_t>((end.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart);
}

Vec3 BodyPalm(const CameraPose& wrist) {
    return Add(wrist.position, Scale(wrist.basis.right, .07f * units));
}
float BodyReach(Vec3 point, const CameraPose& wrist) {
    return BodyReachScore(point, BodyPalm(wrist), wrist.basis.right, units);
}
std::uintptr_t OtherHeldBody(std::uintptr_t db, unsigned side) {
    const auto& other = bodyHolds[1 - side];
    return other.actor.reference && BodyPinOwned(db, other) ? other.actor.object : 0;
}
bool ClearLimbPath(std::uintptr_t actor, const CameraPose& wrist, Vec3 point, std::uintptr_t other) {
    const BoundaryQuery boundaries(shotCollision);
    return NativeMelee::ReachClear(playerOwner, actor, BodyPalm(wrist), point, false, other) ||
           NativeMelee::ReachClear(playerOwner, actor, BodyPalm(wrist), Add(point, {0.f, .065f * units, 0.f}),
                                   false, other);
}
bool NearestLimb(std::uintptr_t actor, const BodyHold& body, const CameraPose& wrist, float& score,
                 unsigned& limb, Vec3& point, std::uintptr_t other) {
    bool found = false;
    for (const auto index : bodyLimbs) {
        unsigned assigned = 0;
        Vec3 at;
        if (!Read(body.ragdoll + 0x3F + index * 4, assigned) || assigned || !BodyParticle(body, index, at))
            continue;
        const auto distance = BodyReach(at, wrist);
        if (distance < score && ClearLimbPath(actor, wrist, at, other)) {
            score = distance;
            limb = index;
            point = at;
            found = true;
        }
    }
    return found;
}
std::uintptr_t FindBody(std::uintptr_t db, std::uintptr_t root, const CameraPose& wrist, bool scanWorld,
                        unsigned side) {
    if (!bodyPhysics)
        return 0;
    const auto other = OtherHeldBody(db, side);
    BodyChoice choice(.34f * .34f * units * units);
    const auto consider = [&](std::uintptr_t actor, const ReleasedBodyCollider* recent) {
        std::uintptr_t activate = 0;
        if (!BodyCandidate(actor, activate))
            return;
        auto& [selected, nearest] = choice.For(actor == other);
        BodyHold existing;
        unsigned limb = 0;
        Vec3 point;
        if (BodyObjects(actor, existing)) {
            // Once the ragdoll owns the skeleton, the actor's authored root
            // can be far from the visible foot or hand. Use solver positions.
            if (NearestLimb(actor, existing, wrist, nearest, limb, point, other)) {
                selected = actor;
                return;
            }
            // The animated pose can still include the pinned endpoint.
            if (actor == other)
                return;
        }
        CameraPose pose;
        const bool poseValid = NativeBody::WorldRoot(actor, reader, pose);
        // The native pool can discard the solver once a dragged body settles.
        // Keep its last verified limb locations until another native pose takes over.
        if (recent && recent->valid &&
            ((poseValid && Length(Subtract(pose.position, recent->pose.position)) < .70f * units) ||
             GetTickCount() - recent->tick < 9000)) {
            for (const auto i : bodyLimbs) {
                if (!(recent->valid & (1u << i)))
                    continue;
                const auto score = BodyReach(recent->particles[i], wrist);
                if (score < nearest && ClearLimbPath(actor, wrist, recent->particles[i], other)) {
                    nearest = score;
                    selected = actor;
                }
            }
        }
        if (!poseValid)
            return;
        const auto distance = Subtract(pose.position, BodyPalm(wrist));
        if (Dot(distance, distance) > 9.f * units * units)
            return;
        // A settled body can return its ragdoll to the native pool. Use its
        // cached animation to nominate a limb before requesting a solver.
        H2Skeleton::Metadata model;
        std::uintptr_t node = 0, bones = 0;
        if (!Read(actor + 8, node) ||
            !H2Skeleton::LoadGeometry(image, node, H2Skeleton::ProcessReader{}, model) ||
            !H2Skeleton::Animated(image, model, reader, bones))
            return;
        for (const char* name : {"LEFT_HAND", "RIGHT_HAND", "LEFT_FOOT", "RIGHT_FOOT"}) {
            const auto index = model.Find(name);
            if (index >= model.count ||
                !Read(bones + index * sizeof(CameraPose) + offsetof(CameraPose, position), point) ||
                !Finite(point))
                continue;
            const auto worldPoint = Add(pose.position, NativeBody::Transform(pose.basis, point));
            const auto score = BodyReach(worldPoint, wrist);
            if (score < nearest && ClearLimbPath(actor, wrist, worldPoint, other)) {
                nearest = score;
                selected = actor;
            }
        }
    };
    for (const auto& recent : releasedBodyColliders)
        if (recent.actor.reference && Resolve(db, recent.actor.reference) == recent.actor.object)
            consider(recent.actor.object, &recent);
    for (unsigned i = 0; i < sceneActorCount; ++i) {
        const auto& item = sceneActors[i];
        if (Resolve(db, item.reference) == item.object)
            consider(item.object, nullptr);
    }
    if (!choice.free.actor && scanWorld && RefreshWorldCandidates(db, root, GetTickCount(), true)) {
        for (unsigned i = 0; i < sceneActorCount; ++i) {
            const auto& item = sceneActors[i];
            if (Resolve(db, item.reference) == item.object)
                consider(item.object, nullptr);
        }
    }
    if (!choice.free.actor && scanWorld && sceneActorCount == sceneActors.size())
        VisitWorld(root,
                   [&](std::uintptr_t actor, std::uintptr_t, std::uintptr_t) { consider(actor, nullptr); });
    return choice.Selected();
}
bool GrabBody(std::uintptr_t db, std::uintptr_t actor, const CameraPose& wrist, unsigned side,
              std::uint32_t recenter, DWORD now) {
    BodyHold hold;
    const auto reference = actor ? Reference(db, actor) : 0;
    std::uintptr_t activate = 0;
    if (!reference || !BodyCandidate(actor, activate))
        return false;
    for (auto& recent : releasedBodyColliders) {
        if (recent.actor.reference == reference && now - recent.tick < 9000) {
            if (!recent.fromKnockout)
                RecoverReleasedBody(recent);
            break;
        }
    }
    if (!BodyObjects(actor, hold)) {
        using Activate = bool(__thiscall*)(void*, bool, bool, bool);
        // The same activation arguments as the NPC's original drag update.
        if (!reinterpret_cast<Activate>(activate)(reinterpret_cast<void*>(actor), true, false, true) ||
            !BodyObjects(actor, hold))
            return false;
    }
    bodyPhysics.wake(reinterpret_cast<void*>(hold.ragdoll));
    float score = .39f * .39f * units * units;
    if (!NearestLimb(actor, hold, wrist, score, hold.limb, hold.target, OtherHeldBody(db, side)))
        return false;
    if (!bodyPhysics.pin(reinterpret_cast<void*>(hold.ragdoll), hold.limb, &hold.target))
        return false;
    hold.actor = {reference, actor};
    hold.offset = Subtract(hold.target, BodyPalm(wrist));
    hold.display = hold.target;
    hold.lastInput = hold.lastWake = now;
    hold.recenter = recenter;
    LogBody("grab", side, hold);
    bodyHolds[side] = hold;
    draggedActors[side] = actor;
    draggedBodies[side] = reference;
    draggedLimbs[side] = hold.limb;
    ++bodyGrabs[side];
    for (auto& recent : releasedBodyColliders)
        if (recent.actor.reference == reference)
            recent = {};
    PublishBodyContact(side, {playerOwner, hold.target, now});
    return true;
}
bool MoveBody(std::uintptr_t db, const CameraPose& wrist, unsigned side, DWORD now) {
    auto& hold = bodyHolds[side];
    std::uintptr_t activate = 0;
    if (!BodyPinOwned(db, hold) || !BodyCandidate(hold.actor.object, activate)) {
        if (releaseLog) {
            Vec3 target;
            std::uint32_t awake = 0, stockDragger = 0;
            Read(hold.ragdoll + 0xBF + hold.limb * sizeof(Vec3), target);
            Read(hold.actor.object + 0x574, awake);
            Read(hold.actor.object + 0x762, stockDragger);
            LogRelease(++releaseLogSequence,
                       "body_pin_lost side=%u limb=%u pinned=%u delta=%.3f conscious=%u dragger=%u", side,
                       hold.limb, static_cast<unsigned>(BodyPinExists(db, hold)),
                       Length(Subtract(target, hold.target)), awake, stockDragger);
        }
        return false;
    }
    // A remote grab reels the selected particle into the closing hand.
    // Keep the initial contact point so starting the grab cannot teleport it.
    const auto elapsed = std::min<DWORD>(now - hold.lastInput, 40);
    const auto gap = Length(hold.offset);
    if (gap > 0.f) {
        const float remaining = std::max(0.f, gap - 2.8f * units * (elapsed * .001f));
        hold.offset = Scale(hold.offset, remaining / gap);
    }
    const auto desired = Add(BodyPalm(wrist), hold.offset);
    Vec3 particle;
    if (!BodyParticle(hold, hold.limb, particle))
        return false;
    if (Length(Subtract(desired, particle)) > 2.10f * units) {
        if (releaseLog)
            LogRelease(++releaseLogSequence, "body_grip_out_of_range side=%u limb=%u distance=%.3f", side,
                       hold.limb, Length(Subtract(desired, particle)) / units);
        return false;
    }
    const float seconds = elapsed * .001f;
    // Advance a stable pin goal. Using the solver's last rendered position
    // as the origin fed floor contact jitter back into the following pin.
    const auto from = Length(Subtract(hold.target, particle)) > .22f * units ? particle : hold.target;
    auto target = DragStep(from, desired, units, seconds);
    const auto step = Subtract(target, from);
    const auto travel = Length(step);
    float contact = 0.f;
    if (travel > .005f * units) {
        const BoundaryQuery boundaries(shotCollision);
        if (NativeMelee::ReachContact(playerOwner, hold.actor.object, from, target, contact,
                                      OtherHeldBody(db, side))) {
            const float fraction = std::max(0.f, contact - .018f * units / travel);
            target = Add(from, Scale(step, fraction));
        }
    }
    if (now - hold.lastWake >= 140) {
        bodyPhysics.wake(reinterpret_cast<void*>(hold.ragdoll));
        hold.lastWake = now;
    }
    if (Length(Subtract(target, hold.target)) > .004f * units) {
        if (!bodyPhysics.pin(reinterpret_cast<void*>(hold.ragdoll), hold.limb, &target))
            return false;
        hold.target = target;
    }
    hold.display =
        Length(Subtract(particle, hold.display)) > .10f * units
            ? particle
            : Add(hold.display, Scale(Subtract(particle, hold.display), -std::expm1(-seconds * 20.f)));
    hold.lastInput = now;
    PublishBodyContact(side, {playerOwner, hold.display, now});
    return true;
}

void NotifyScriptPickup(std::uintptr_t db, std::uintptr_t player, Item item) {
    std::uintptr_t table = 0, playerTableAddress = 0;
    if (!Owned(db, player, item, table) || !Read(player, playerTableAddress) ||
        playerTableAddress != Address(playerTable))
        return;
    bool listed = false;
    if (!VisitInventory(db, player,
                        [&](Item entry) {
                            listed = entry.reference == item.reference && entry.object == item.object;
                            return !listed;
                        }) ||
        !listed || !Owned(db, player, item, table))
        return;

    // The native PickupItem class command also changes player animation
    // state. A tracked grip has already attached the object. Reproduce the
    // verified stock script notification branch using ZItem::GetItemTemplate.
    constexpr std::uintptr_t templateRva = 0x742f0;
    const auto rva = H2ExeProfile::Rva(templateRva);
    const auto getter = CodeMethod(table, 0x2c4);
    constexpr unsigned char originalEntry[] = {0x8b, 0x41, 0x60, 0x8b, 0x0d, 0x64, 0x8c, 0x6a,
                                               0x00, 0x8b, 0x89, 0x98, 0x00, 0x00, 0x00, 0x50,
                                               0xe8, 0x2b, 0x00, 0xfb, 0xff, 0xc3};
    unsigned char signature[sizeof originalEntry]{};
    if (!rva || getter != image + rva || !Read(getter, signature) ||
        !H2ExeProfile::Matches(templateRva, signature, originalEntry, sizeof signature))
        return;
    using Template = std::uintptr_t(__thiscall*)(void*);
    const auto type = reinterpret_cast<Template>(getter)(reinterpret_cast<void*>(item.object));
    std::uint32_t reference = 0;
    std::uintptr_t name = 0;
    char templateName[128]{};
    if (!type || !Read(item.object + 0x60, reference) || Resolve(db, reference) != type ||
        !Read(type + 4, name) || !Read(name, templateName) || !templateName[0] ||
        !std::memchr(templateName, 0, sizeof templateName))
        return;
    const auto lookup = image + (H2ExeProfile::IsSteam() ? 0x1eed0u : 0x206e0u);
    const auto send = image + (H2ExeProfile::IsSteam() ? 0x3cbe0u : 0x3e420u);
    constexpr unsigned char lookupEntry[]{0x64, 0xa1, 0, 0, 0, 0, 0x6a, 0xff, 0x68};
    constexpr unsigned char sendEntry[]{0x53, 0x8b, 0x5c, 0x24, 0x10, 0x55, 0x8b, 0x6c, 0x24, 0x10};
    if (CodeMethod(playerTableAddress, 0x120) != send || !MatchBytes(lookup, lookupEntry) ||
        !MatchBytes(send, sendEntry))
        return;
    using Lookup = std::uint16_t(__thiscall*)(void*, const char*, unsigned, const char*, unsigned);
    using Send = void(__thiscall*)(void*, void*, unsigned, const void*);
    const auto message =
        reinterpret_cast<Lookup>(lookup)(reinterpret_cast<void*>(db), "SCR_PICKUPITEM", 0,
                                         "Z:\\code\\engine\\geomsextend\\zlnkwhands.cpp", 0x4ac);
    if (!message || !Owned(db, player, item, table))
        return;
    auto* actor = reinterpret_cast<void*>(player);
    reinterpret_cast<Send>(send)(actor, actor, message, templateName);
    if (releaseLog)
        LogRelease(++releaseLogSequence, "script_pickup ref=0x%08x template=%s message=%u", item.reference,
                   templateName, unsigned(message));
}

bool FreeSupply(std::uintptr_t db, const SupplyGrab& grab, std::uintptr_t& table) {
    const auto& item = grab.item;
    std::uint32_t owner = 0;
    return item.reference && Resolve(db, item.reference) == item.object && Read(item.object, table) &&
           ItemMethods(table) && Read(item.object + 0x64, owner) && !owner;
}
void RestoreSupply(std::uintptr_t db, SupplyGrab& grab) {
    std::uintptr_t table = 0;
    if (FreeSupply(db, grab, table)) {
        ItemState(grab.item.object, table, 0);
        Move(grab.item.object, grab.original);
    }
    grab = {};
}
bool CollectSupply(std::uintptr_t db, std::uintptr_t player, SupplyGrab& grab, unsigned slot) {
    std::uintptr_t table = 0, geometry = 0, parentGeometry = 0, parent = 0;
    const auto owner = Reference(db, player);
    if (!owner || !FreeSupply(db, grab, table) || !Read(player + 8, geometry) ||
        !Read(geometry + 0x50, parentGeometry) || !Read(parentGeometry + 0x54, parent) || !parent ||
        !ItemState(grab.item.object, table, nativeAmmoReserve))
        return false;

    const auto item = grab.item;
    const auto id = ItemJournal::Identify(db, item);
    const auto from = ItemJournal::Hand(&grab == &held[1].supply);
    SetOwner(item.object, owner, parent); // Stock inventory message also updates the ammunition pool.
    const bool owned = Owned(db, player, item, table);
    const bool merged = Resolve(db, item.reference) != item.object;
    if (!owned && !merged) {
        if (FreeSupply(db, grab, table))
            ItemState(item.object, table, 0);
        return false;
    }
    ItemJournal::Write("ammo", id, from, "reserve");
    grab = {};
    if (owned) {
        HideStoredItem(db, item, table);
        NotifyScriptPickup(db, player, item);
    }
    if (slot < NoHolster) {
        ++holsterStores[slot];
        NativeReloadAudio::Play(nullptr, NativeReloadAudio::Cue::Holster, slot);
    }
    ++shoulderRevision;
    return true;
}

void CarrySupply(unsigned side, Item item, const CameraPose& original, const CameraPose& wrist,
                 const PickupShape& shape, std::uint32_t recenter) {
    // The stock pickup animation drives the wrist through ZIKHAND. Carry these
    // models directly against the VR palm and keep the native hand unoccupied.
    auto& supply = held[side].supply;
    const auto center = shape.bounds ? Scale(Add(shape.low, shape.high), .5f) : Vec3{};
    const auto clearance =
        shape.bounds ? std::clamp((shape.high.z - shape.low.z) * .5f, 0.f, .055f * units) : .022f * units;
    supply = {item, original, center, clearance, recenter};
    held[side].motion = {};
    held[side].grip.down = true;
    using Remove = void(__thiscall*)(void*, const char*);
    Native<Remove>(removeComponent)(reinterpret_cast<void*>(item.object), rigidBodyName);
    ForgetReleasedCollider(item);
    Move(item.object, SupplyHandPose(wrist, center, clearance, units, side));
}

Item Pickup(std::uintptr_t db, std::uintptr_t player, unsigned side, Item candidate, const CameraPose& wrist,
            bool otherHandFree, std::uint32_t recenter) {
    const auto object = candidate.object;
    if (!candidate.Live([db](std::uint32_t ref) { return Resolve(db, ref); }))
        return {};
    std::uintptr_t table = 0, geometry = 0, oldParent = 0, oldParentGeometry = 0;
    CameraPose original;
    Vec3 point;
    if (!Read(object, table) || !FreeItem(db, object, table, otherHandFree) ||
        !NativeBody::WorldRoot(object, reader, original) ||
        ReachableItem(db, object, wrist, original, pickupShapes[side], point) >= PickupMiss ||
        !Read(object + 8, geometry) || !Read(geometry + 0x50, oldParentGeometry) ||
        !Read(oldParentGeometry + 0x54, oldParent) || !oldParent)
        return {};
    const auto playerReference = Reference(db, player), reference = candidate.reference;
    if (!playerReference || !reference)
        return {};
    if (AmmunitionItem(object)) {
        CarrySupply(side, {reference, object}, original, wrist, pickupShapes[side], recenter);
        if (held[side].supply.item.reference == reference) {
            ItemJournal::Forget(reference);
            ItemJournal::MoveItem(db, {reference, object}, "pickup", "world", ItemJournal::Hand(side),
                                  &original.position);
        }
        return {};
    }

    // ZIKHAND calls the native owner transition with the actor's parent and
    // sends MSG_ADDITEMTOINVENTORY when the owner changes.
    const bool attached = NativeGrip::SetHandReference(player, side, reference);
    std::uint32_t owner = 0;
    if (Resolve(db, reference) != object || !Read(object + 0x64, owner))
        return {};
    if (!attached || owner != playerReference) {
        H2HandLayout::Hand hand;
        if (H2HandLayout::ReadHand(image, player, side, reader, hand) && hand.active &&
            hand.reference == reference)
            NativeGrip::SetHandReference(player, side, 0);
        if (owner == playerReference) {
            SetOwner(object, 0, oldParent);
            Move(object, original);
        }
        return {};
    }
    using Remove = void(__thiscall*)(void*, const char*);
    Native<Remove>(removeComponent)(reinterpret_cast<void*>(object), rigidBodyName);
    ForgetReleasedCollider({reference, object});
    ItemState(object, table, 0);
    const Item picked{reference, object};
    if (PoisonItem(db, object)) {
        auto& drop = RememberPoison(picked);
        drop.pickup = original.position;
        drop.hasPickup = true;
        drop.tick = 0;
    }
    ItemJournal::Forget(reference);
    ItemJournal::MoveItem(db, picked, "pickup", "world", ItemJournal::Hand(side), &original.position);
    NotifyScriptPickup(db, player, picked);
    return Owned(db, player, picked, table) ? picked : Item{};
}

void ApplyRelease(std::uintptr_t db, unsigned side, DWORD now) {
    auto& pending = pendingReleases[side];
    if (!pending.item.reference)
        return;
    const auto item = pending.item;
    std::uint32_t owner = 0;
    if (now - pending.tick > 140 || Resolve(db, item.reference) != item.object ||
        !Read(item.object + 0x64, owner) || owner) {
        if (pending.trace)
            LogRelease(pending.trace, "rigid_impulse_skipped age_ms=%lu owner=0x%08x", now - pending.tick,
                       owner);
        pending = {};
        return;
    }
    using Find = std::uintptr_t(__thiscall*)(void*, const char*);
    const auto body = Native<Find>(findComponent)(reinterpret_cast<void*>(item.object), rigidBodyName);
    std::uintptr_t rigidTable = 0, particles = 0;
    CameraPose pose;
    if (!Read(body, rigidTable) || rigidTable != Address(bodyTable) || !Read(body + 0xF9, particles) ||
        !particles || !Method(rigidTable, 0x84, setVelocity) ||
        !NativeBody::WorldRoot(item.object, reader, pose))
        return;
    ForgetReleasedCollider(item, body);
    auto& collider = releasedColliders[releaseColliderCursor++ % releasedColliders.size()];
    collider = {item, body, particles, now};
    collider.trace = pending.trace;
    const auto frame = Release(pending.impulse, pose, units);
    if (Length(pending.impulse.velocity) >= 1.15f)
        NativeMelee::TrackThrow(item.object, item.reference, pose.position, now);
    using SetVelocity = void(__thiscall*)(void*, const VelocityFrame*);
    Native<SetVelocity>(setVelocity)(reinterpret_cast<void*>(body), &frame);
    if (pending.trace) {
        std::uintptr_t cache = 0;
        unsigned mask = 0;
        unsigned char cached = 0;
        if (Read(body + 0x8C, cache) && cache)
            Read(cache + 0x6A, mask);
        Read(body + 0x180, cached);
        LogRelease(pending.trace,
                   "rigid_impulse_applied origin=(%.2f,%.2f,%.2f) body=0x%08lx cache=0x%08lx cache_mask=0x%x "
                   "cached=%u",
                   pose.position.x, pose.position.y, pose.position.z, static_cast<unsigned long>(body),
                   static_cast<unsigned long>(cache), mask, static_cast<unsigned>(cached));
    }
    ++releaseCount[side];
    releaseSpeed[side].store(Length(pending.impulse.velocity), std::memory_order_relaxed);
    pending = {};
}

// DropItem reads the object's position before reparenting it. Both held
// items and items hidden in an NPC inventory need a valid starting pose.
unsigned DropAt(std::uintptr_t actor, Item item, const CameraPose& pose, unsigned trace) {
    Move(item.object, pose);
    using DropFn = void(__thiscall*)(void*, void*);
    const auto previous = placement;
    placement = {item.object, &pose, trace};
    {
        const BoundaryQuery boundaries(heroCollision | shotCollision);
        Native<DropFn>(dropItem)(reinterpret_cast<void*>(actor), reinterpret_cast<void*>(item.object));
    }
    const unsigned stockRayCalls = placement.rayCalls;
    placement = previous;
    return stockRayCalls;
}

bool ReleaseToWorld(std::uintptr_t db, std::uintptr_t player, unsigned side, Item item, std::uintptr_t table,
                    const CameraPose& pose, const Impulse& impulse, DWORD now, unsigned trace = 0) {
    ItemState(item.object, table, 0);
    const unsigned stockRayCalls = DropAt(player, item, pose, trace);
    std::uint32_t owner = 0;
    const bool free = Resolve(db, item.reference) == item.object && Read(item.object + 0x64, owner) && !owner;
    if (trace) {
        CameraPose actual;
        const bool valid = NativeBody::WorldRoot(item.object, reader, actual);
        const auto gap = Subtract(actual.position, pose.position);
        LogRelease(trace,
                   "native_drop_return free=%u pose_valid=%u owner=0x%08x stock_ray_calls=%u "
                   "position=(%.2f,%.2f,%.2f) offset=(%.2f,%.2f,%.2f)",
                   static_cast<unsigned>(free), static_cast<unsigned>(valid), owner, stockRayCalls,
                   actual.position.x, actual.position.y, actual.position.z, gap.x, gap.y, gap.z);
        if (free) {
            auto& watch = releaseTraces[(trace - 1) % releaseTraces.size()];
            watch = {item, sceneOwner, trace, now, now, actual.position, impulse.velocity, valid};
            ProbeRelease(trace, "release_probe_support", db, shotCollision,
                         Add(pose.position, {0.f, .12f * units, 0.f}), {0.f, -.75f * units, 0.f});
            if (Length(impulse.velocity) > .35f) {
                const auto step = Scale(impulse.velocity, .28f * units);
                ProbeRelease(trace, "release_probe_shot", db, shotCollision, pose.position, step);
                ProbeRelease(trace, "release_probe_hero", db, heroCollision, pose.position, step);
            }
        }
    }
    if (!free)
        return false;
    ItemJournal::Forget(item.reference);
    ItemJournal::releases[ItemJournal::cursor++ % ItemJournal::releases.size()] = {item, now};
    const auto from = ItemJournal::Storage(item.reference);
    ItemJournal::MoveItem(db, item, "release",
                          std::strcmp(from, "inventory") ? from : ItemJournal::Hand(side), "world",
                          &pose.position);
    ForgetShoulderItem(item.reference);
    if (ReleaseInTruck(item, pose, impulse, now)) {
        pendingReleases[side] = {};
        for (auto& watch : poisonDrops)
            if (watch.item.reference == item.reference)
                watch = {};
        if (trace)
            LogRelease(trace, "truck_bed ref=0x%08x", transport.current->box.reference);
        return true;
    }
    if (PoisonItem(db, item.object)) {
        auto& watch = RememberPoison(item);
        watch.last = pose;
        watch.tick = watch.sample = now;
        watch.impact = 0;
        watch.side = side;
        watch.trace = trace;
    }
    // The component can begin its first step on the next player update.
    pendingReleases[side] = {item, impulse, now, trace};
    ApplyRelease(db, side, now);
    return true;
}
void PreservePoisonDrops(std::uintptr_t db, std::uintptr_t player, DWORD now) {
    for (auto& watch : poisonDrops) {
        if (!watch.tick)
            continue;
        const auto item = watch.item;
        std::uint32_t owner = 0, state = 0;
        std::uintptr_t table = 0, geometry = 0;
        unsigned flags = 0;
        if (now - watch.tick > 6000 || Resolve(db, item.reference) != item.object ||
            !Read(item.object + 0x64, owner) || owner || !Read(item.object + 0x5c, state) || state ||
            !Read(item.object + 8, geometry) || !Read(geometry + 0x3c, flags)) {
            watch.tick = 0;
            continue;
        }
        CameraPose actual;
        if ((flags & 0x400u) || !NativeBody::WorldRoot(item.object, reader, actual))
            continue;
        const auto elapsed = now - watch.sample;
        // Resolve and check the free item first so scripted changes to its
        // ownership and genuine out-of-level recovery stay native.
        const bool returned =
            watch.hasPickup && ReturnedToPickup(watch.last.position, actual.position, watch.pickup, units,
                                                elapsed, now - watch.tick);
        const bool jumped = watch.impact && now - watch.impact <= 1250 &&
                            JumpedAfterImpact(watch.last.position, actual.position, units, elapsed);
        if ((returned || jumped) && Read(item.object, table) && ItemMethods(table)) {
            using Remove = void(__thiscall*)(void*, const char*);
            Native<Remove>(removeComponent)(reinterpret_cast<void*>(item.object), rigidBodyName);
            ForgetReleasedCollider(item);
            const auto restore = watch.last;
            const auto side = watch.side;
            if (watch.trace)
                LogRelease(watch.trace, "poison_reset returned=%u jumped=%u position=(%.2f,%.2f,%.2f)",
                           static_cast<unsigned>(returned), static_cast<unsigned>(jumped), actual.position.x,
                           actual.position.y, actual.position.z);
            const bool restored = ReleaseToWorld(db, player, side, item, table, restore, {}, now);
            watch.tick = 0;
            if (restored && diagnostic)
                diagnostic("H2 restored a thrown poison prop to its last physical position.");
            continue;
        }
        if (elapsed) {
            watch.last = actual;
            watch.sample = now;
        }
    }
}

// A multi-material optic can reference a bounds header preceding several
// draw chunks. Read that verified geometry resource's local box as well.
bool OpticGeometryCenter(std::uintptr_t resources, std::uint32_t primitive, Vec3& center) {
    Vec3 bounds[2]{};
    if (!H2WeaponScaleOwner::MeshBounds(resources, primitive, reader, bounds)) {
        std::uint32_t header = 0, next = 0;
        if (!resources || !Read(resources + primitive + 0x18, header) || !header || header >= primitive ||
            primitive - header > 0x4000 || !Read(resources + primitive + 8, next) || next <= header ||
            next >= primitive || !Read(resources + header + 0x24, bounds) || !Finite(bounds[0]) ||
            !Finite(bounds[1]))
            return false;
    }
    const auto extent = Subtract(bounds[0], bounds[1]);
    const auto midpoint = Scale(Add(bounds[0], bounds[1]), .5f);
    if (extent.x < 0 || extent.y < 0 || extent.z < 0 || Dot(extent, extent) > .25f * units * units ||
        Dot(midpoint, midpoint) > .25f * units * units)
        return false;
    center = midpoint;
    return true;
}

void FitHeldOptics(std::uintptr_t db, std::uintptr_t player, const H2HandLayout::Hand (&hands)[2],
                   const NativeHands::VisualTargets& targets) {
    for (unsigned side = 0; side < 2; ++side) {
        auto& mount = opticMounts[side];
        if (!hands[side].active || !targets.active[side]) {
            mount = {};
            continue;
        }
        const Item item{hands[side].reference, Resolve(db, hands[side].reference)};
        if (item.reference != mount.item.reference || item.object != mount.item.object) {
            mount = {};
            unsigned type = 0;
            std::uintptr_t table = 0;
            if (!Owned(db, player, item, table) || !Read(item.object + 0x60, type))
                continue;
            mount.item = item;
            const auto model = Resolve(db, type);
            const bool goggles = H2PairEquipGuard::Name(model, "NightvisionGoggles", reader);
            if (!goggles && (side || !H2PairEquipGuard::Name(model, "Binoculars", reader)))
                continue;

            // The grip marker is offset from the visible binocular mesh. Seat
            // the visible model itself at the palm, using its authored geometry.
            std::array<std::uintptr_t, 65> bases{};
            unsigned count = 0;
            if (!H2WeaponScaleOwner::Enumerate(image, item.object, reader, bases, count)) {
                mount = {};
                continue;
            }
            for (unsigned i = 1; i < count; ++i) {
                std::uintptr_t entity = 0, name = 0;
                char text[32]{};
                unsigned primitive = 0;
                CameraPose local;
                if (!Read(bases[i] + 0x54, entity) || !Read(entity + 4, name) || !Read(name, text) ||
                    !std::memchr(text, 0, sizeof text) || std::strcmp(text, goggles ? "Goggles" : "Binocs") ||
                    !Read(bases[i] + 0x68, primitive) || !primitive ||
                    !H2WeaponScaleOwner::Local(bases[i], bases[0], reader, local))
                    continue;
                mount.center = local.position;
                Vec3 meshCenter;
                if (goggles && OpticGeometryCenter(PickupResources(), primitive, meshCenter))
                    mount.center = Add(local.position, NativeBody::Transform(local.basis, meshCenter));
                mount.mounted = true;
                mount.binocular = !goggles;
                break;
            }
            if (!mount.mounted) {
                mount = {};
                continue;
            }
            if (goggles) {
                // Markerless stock attachments inherit the item's root matrix.
                // Once owned, its old floor transform must be cleared or the
                // renderer applies a second world-space translation.
                const CameraPose attachment{{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {}};
                Move(item.object, attachment);
            }
        }
    }
}

void UpdateSupply(std::uintptr_t db, std::uintptr_t player, unsigned side,
                  const NativeHands::VisualTargets& targets, const Hands::TrackingFrame& tracking, DWORD now,
                  bool wheel) {
    auto& hand = held[side];
    auto& supply = hand.supply;
    const auto& raw = tracking.hands[side];
    std::uintptr_t table = 0;
    if (supply.recenter != targets.recenter || !FreeSupply(db, supply, table)) {
        RestoreSupply(db, supply);
        return;
    }
    const auto wrist = targets.pose[side];
    const auto pose = SupplyHandPose(wrist, supply.center, supply.palmClearance, units, side);
    const auto from = [](const float* v) { return Vec3{v[0], v[1], v[2]}; };
    const auto* rotation = raw.pose.rotation;
    hand.motion.Track(raw.pose.tick,
                      {{from(rotation + 6), from(rotation + 3), from(rotation)}, from(raw.pose.position)});
    hand.shoulder = NativeWorldItems::HolsterTarget(tracking, side, hand.shoulder, now);
    if (raw.grip > .25f) {
        Move(supply.item.object, pose);
        if (hand.shoulder == NoHolster)
            hand.notifiedSlot = NoHolster;
        else if (hand.notifiedSlot != hand.shoulder) {
            hand.notifiedSlot = hand.shoulder;
            NativeWorldItems::HolsterReady(hand.shoulder);
        }
        return;
    }
    hand.grip.Update(raw.grip);
    // Only an explicit storage gesture sends the original inventory messages.
    if ((wheel || hand.shoulder < NoHolster) && CollectSupply(db, player, supply, hand.shoulder))
        return;
    const auto impulse =
        Estimate(hand.motion, raw.pose.tick, targets.trackingBase, Conjugate(targets.trackingReference));
    const auto trace = releaseLog ? ++releaseLogSequence : 0;
    if (trace)
        LogRelease(trace, "supply_release side=%u ref=0x%08x velocity=%.2f", side, supply.item.reference,
                   Length(impulse.velocity));
    if (FreeSupply(db, supply, table) &&
        ReleaseToWorld(db, player, side, supply.item, table, pose, impulse, now, trace))
        supply = {};
    else
        RestoreSupply(db, supply);
    hand.notifiedSlot = NoHolster;
}

bool DropStored(std::uintptr_t db, std::uintptr_t player, unsigned slot, Item item, const CameraPose& wrist,
                DWORD now) {
    std::uintptr_t table = 0;
    if (!ValidatePose(wrist, .05f) || !Owned(db, player, item, table))
        return false;
    H2HandLayout::Hand hands[2];
    if (!NativeHandsOf(player, hands) || hands[0].reference == item.reference ||
        hands[1].reference == item.reference)
        return false;
    CameraPose pose = wrist;
    CameraPose original;
    if (NativeBody::WorldRoot(item.object, reader, original))
        pose.basis = original.basis;
    pose.position.y -= .10f * units;
    if (ReleaseToWorld(db, player, slot, item, table, pose, {}, now))
        return true;
    if (Owned(db, player, item, table))
        ItemState(item.object, table, hiddenInventory);
    return false;
}
void RestNpcProp(Item item, Vec3 support, CameraPose pose) {
    // A key can roll down a sloping quay long after it leaves the inventory.
    // Give compact props the same stationary state as authored floor pickups.
    // A later player drop creates its usual rigid body again.
    const auto shape = MeasurePickup(item.object, PickupResources());
    if (shape.weapon || (shape.bounds && Length(Subtract(shape.high, shape.low)) > .48f * units))
        return;
    pose.position = shape.bounds ? PropOnGround(pose.basis, shape.low, shape.high, support, units)
                                 : Add(support, {0, .016f * units, 0});
    using Remove = void(__thiscall*)(void*, const char*);
    Native<Remove>(removeComponent)(reinterpret_cast<void*>(item.object), rigidBodyName);
    ForgetReleasedCollider(item);
    Move(item.object, pose);
}
void DropNpcInventory(std::uintptr_t db, std::uintptr_t player, DWORD now) {
    // Let the actor's own death/knockout code and mission rules release their
    // items first. Only spill items that the incapacitated actor still owns.
    if (lootSweep && now - lootSweep < 250)
        return;
    lootSweep = now;
    std::uintptr_t playerInventory = 0, inventoryTable = 0;
    if (!Read(player + 0x40f, playerInventory) || !Read(playerInventory, inventoryTable))
        return;
    CameraPose feet;
    if (!NativeBody::WorldRoot(player, reader, feet))
        return;
    for (unsigned index = 0; index < sceneActorCount; ++index) {
        const auto [actorRef, actor] = sceneActors[index];
        auto& observed = lootObserved[index];
        if (Resolve(db, actorRef) != actor)
            continue;
        std::uintptr_t table = 0, method = 0, inventory = 0, npcInventoryTable = 0;
        if (!BodyCandidate(actor, method)) {
            observed = 0;
            continue;
        }
        if (observed == UINT32_MAX)
            continue;
        CameraPose pose;
        if (!NativeBody::WorldRoot(actor, reader, pose))
            continue;
        const auto distance = Subtract(feet.position, pose.position);
        if (Dot(distance, distance) > 625.f * units * units) {
            // A distant projectile can down an active NPC. Skip dormant
            // actors until their physical body or the player reaches the area.
            BodyHold body;
            if (!BodyObjects(actor, body))
                continue;
        }
        if (!observed) {
            observed = now;
            continue;
        }
        if (now - observed < 650 || !Read(actor, table) || !Method(table, 0x4c4, dropItem) ||
            !Read(actor + 0x40f, inventory) || !Read(inventory, npcInventoryTable) ||
            npcInventoryTable != inventoryTable)
            continue;
        H2HandLayout::Hand hands[2]{};
        if (!NativeHandsOf(actor, hands))
            continue;
        const auto list = nativeInventoryList
                              ? H2InventoryAccess::List(image, inventoryProfile, actor, reader)
                              : inventory + H2InventoryAccess::listOffset;
        if (!list)
            continue;
        std::array<Item, 64> loot{};
        unsigned count = 0;
        if (!VisitOwnedItems(db, actor, list, [&](Item item) {
                loot[count++] = item;
                return count < loot.size();
            }))
            continue;
        // A scripted prop can be equipped without a matching inventory row.
        for (const auto& hand : hands) {
            if (!hand.active || !hand.reference || count == loot.size())
                continue;
            const auto same = [&](const Item& item) { return item.reference == hand.reference; };
            if (std::none_of(loot.begin(), loot.begin() + count, same))
                loot[count++] = {hand.reference, Resolve(db, hand.reference)};
        }
        bool retry = count == loot.size();
        const auto trace = [player, excluded = actor](Vec3 from, Vec3 to, float& fraction) {
            return NativeMelee::ReachContact(player, excluded, from, to, fraction);
        };
        for (unsigned i = 0; i < count; ++i) {
            const auto& item = loot[i];
            std::uintptr_t itemTable = 0;
            if (!Owned(db, actor, item, itemTable))
                continue;
            bool detached = true;
            for (unsigned side = 0; side < 2; ++side) {
                if (!hands[side].active || hands[side].reference != item.reference)
                    continue;
                if (!NativeGrip::DetachNpcItem(actor, side, item.reference))
                    detached = false;
            }
            if (!detached) {
                retry = true;
                continue;
            }
            // The actor can release a hand item during detachment.
            if (!Owned(db, actor, item, itemTable))
                continue;
            unsigned state = 0;
            if (!Read(item.object + 0x5c, state) || (state && !ItemState(item.object, itemTable, 0))) {
                retry = true;
                continue;
            }
            CameraPose drop;
            NativeBody::WorldRoot(item.object, reader, drop);
            const auto site = NpcDropPoint(pose.position, feet.position, i, units, trace);
            drop.position = Add(site.point, {0, .12f * units, 0});
            DropAt(actor, item, drop, 0);
            if (Owned(db, actor, item, itemTable)) {
                retry = true;
                continue;
            }
            if (Resolve(db, item.reference) != item.object || !FreeItem(db, item.object, itemTable, true))
                continue;
            if (site.supported)
                RestNpcProp(item, site.point, drop);
            ItemJournal::MoveItem(db, item, "loot", "npc", "world", &drop.position);
            if (releaseLog) {
                char name[80];
                ReleaseObjectName(item.object, name);
                LogRelease(++releaseLogSequence, "npc_loot actor=0x%08x item=0x%08x name=%s", actorRef,
                           item.reference, name);
            }
        }
        if (count)
            pickupScan = 0;
        if (!retry)
            observed = UINT32_MAX;
    }
}

bool Drop(std::uintptr_t db, std::uintptr_t player, unsigned side, Item item, const CameraPose& wrist,
          Impulse impulse, DWORD now, DWORD releaseAge) {
    std::uintptr_t table = 0;
    const auto trace = releaseLog ? ++releaseLogSequence : 0;
    if (!Owned(db, player, item, table) || !ValidatePose(wrist, .05f)) {
        if (trace)
            LogRelease(trace, "release_rejected side=%u ref=0x%08x reason=ownership_or_wrist", side,
                       item.reference);
        return false;
    }
    CameraPose pose;
    float renderedScale = 1.f;
    const bool weapon = NativeWeaponMath::WeaponClass(item.object, reader);
    const auto& optic = opticMounts[side];
    const bool mountedOptic =
        optic.mounted && optic.item.reference == item.reference && optic.item.object == item.object;
    if (mountedOptic) {
        CameraPose native;
        const bool attached = NativeWeaponScale::StockHeldPose(item.object, native);
        pose = optic.binocular && attached
                   ? BinocularHandPose(wrist, native, units, side)
                   : OpticHandPose(wrist, optic.center, units, side, attached ? &native.basis : nullptr);
    }
    const bool rendered = weapon && NativeWeaponScale::RenderedGrip(item.object, pose, renderedScale);
    const bool stock = mountedOptic || (!rendered && NativeWeaponScale::StockHeldPose(item.object, pose));
    const bool root = !rendered && !stock && NativeBody::WorldRoot(item.object, reader, pose);
    if (weapon && !rendered && !stock && !root) {
        if (trace)
            LogRelease(trace, "release_rejected side=%u ref=0x%08x reason=held_pose", side, item.reference);
        return false;
    }
    const auto heldPosition = pose.position;
    Vec3 marker;
    const auto anchor =
        weapon && NativeWeaponScale::Marker(item.object, marker)
            ? Add(pose.position, NativeBody::Transform(pose.basis, Scale(marker, renderedScale)))
            : pose.position;
    const auto difference = Subtract(wrist.position, anchor);
    bool palm = false;
    if (!weapon) {
        // A prop may still have the origin of the inventory or a previous
        // room as its world root. Trace only the short path from the hand.
        if (!mountedOptic && !PropNearWrist(stock || root, pose.position, wrist.position, units)) {
            const auto shape = MeasurePickup(item.object, PickupResources());
            const auto center = shape.bounds ? Scale(Add(shape.low, shape.high), .5f) : Vec3{};
            pose = SupplyHandPose(wrist, center, 0.f, units, side);
            palm = true;
            const BoundaryQuery boundaries(shotCollision);
            if (!NativeMelee::ReachClear(player, item.object, wrist.position, pose.position))
                pose.position = wrist.position;
        }
    } else if (Dot(difference, difference) > (units * .18f) * (units * .18f)) {
        const BoundaryQuery boundaries(shotCollision);
        if (NativeMelee::ReachClear(player, item.object, anchor, wrist.position))
            pose.position = Add(pose.position, difference);
    }
    if (weapon) {
        const auto muzzle = ItemMarker(db, item.object, 0xAB, heldPosition);
        const bool longGun = Length(Subtract(muzzle, anchor)) > .30f * units;
        const float speed = Length(impulse.velocity), spin = Length(impulse.spin);
        if (speed > (longGun ? 6.4f : 8.f))
            impulse.velocity = Scale(impulse.velocity, (longGun ? 6.4f : 8.f) / speed);
        if (spin > .001f)
            impulse.spin = Scale(impulse.spin, std::min(1.f, (longGun ? 3.4f : 5.5f) / spin) *
                                                   Smooth((speed - .18f) / .85f));
    }
    if (trace) {
        char name[80]{}, scene[80]{};
        ReleaseObjectName(item.object, name);
        ReleaseObjectName(sceneOwner, scene);
        LogRelease(trace,
                   "grip_release side=%s item=\"%s\" ref=0x%08x scene=\"%s\" release_age_ms=%lu "
                   "boundaries=%u pose_source=%s scale=%.3f wrist=(%.2f,%.2f,%.2f) held=(%.2f,%.2f,%.2f) "
                   "requested=(%.2f,%.2f,%.2f) velocity_mps=(%.3f,%.3f,%.3f) spin_rad_s=(%.3f,%.3f,%.3f)",
                   side ? "right" : "left", name, item.reference, scene, releaseAge, levelBoundaryCount,
                   palm       ? "palm"
                   : rendered ? "rendered"
                   : stock    ? "stock"
                              : "root",
                   renderedScale, wrist.position.x, wrist.position.y, wrist.position.z, heldPosition.x,
                   heldPosition.y, heldPosition.z, pose.position.x, pose.position.y, pose.position.z,
                   impulse.velocity.x, impulse.velocity.y, impulse.velocity.z, impulse.spin.x, impulse.spin.y,
                   impulse.spin.z);
    }
    if (!NativeGrip::SetHandReference(player, side, 0)) {
        if (trace)
            LogRelease(trace, "release_rejected reason=detach_failed");
        return false;
    }
    if (ReleaseToWorld(db, player, side, item, table, pose, impulse, now, trace)) {
        FinishWeaponAim(db, player, item.reference, weapon);
        return true;
    }
    if (Owned(db, player, item, table))
        NativeGrip::SetHandReference(player, side, item.reference);
    return false;
}

void ClearRelease(Hand& hand) {
    hand.motion = {};
    hand.releasedAt = 0;
    hand.releaseSample = 0;
    hand.releaseSlot = NoHolster;
    hand.release = {};
}
void ClearHandInput(Hand& hand) {
    ClearRelease(hand);
    hand.grip = {};
    hand.objectGrip = false;
    hand.inputAt = hand.nextBodyProbe = 0;
    hand.shoulder = hand.notifiedSlot = NoHolster;
}
bool OpticalGripOwner(std::uintptr_t db, std::uintptr_t player) {
    std::uintptr_t root = 0, table = 0;
    return db && opticalGrip.player == player && playerOwner == player && Read(db + 0xad8, root) && root &&
           root == opticalGrip.scene && root == sceneOwner && Read(player, table) &&
           table == Address(playerTable);
}
bool OpticalInput(const Hands::TrackingFrame& tracking, unsigned side, DWORD now) {
    const auto& hand = tracking.hands[side];
    return tracking.present && tracking.mounted && Hands::Fresh(tracking.head, now) && hand.inputValid &&
           Hands::Fresh(hand.pose, now) && std::isfinite(hand.grip) && hand.grip >= 0.f && hand.grip <= 1.01f;
}
bool OpticalWrist(std::uintptr_t player, const Hands::TrackingFrame& tracking, unsigned side,
                  CameraPose& wrist) {
    if (!opticalGrip.anchored || opticalGrip.recenter != static_cast<std::uint32_t>(VRBridge::RecenterAck()))
        return false;
    CameraPose root;
    if (!NativeBody::WorldRoot(player, reader, root) || !ValidatePose(root))
        return false;
    const auto head =
        NativeRigMath::ToWorld(root, {opticalGrip.localHead.basis, opticalGrip.localHead.position});
    const auto& hand = tracking.hands[side].pose;
    const auto vec = [](const float* p) { return Vec3{p[0], p[1], p[2]}; };
    return NativeHandsMath::ControllerTarget(head, head.position, opticalGrip.reference, hand.rotation,
                                             vec(hand.position), vec(tracking.head.position), side, units,
                                             1.25f, wrist);
}
bool OpticalDrop(std::uintptr_t db, std::uintptr_t player, unsigned side, OpticalGrip::Hand& lease,
                 H2HandLayout::Hand (&hands)[2], const CameraPose& wrist, DWORD now) {
    if (lease.attemptedAt && now - lease.attemptedAt < 80)
        return false;
    lease.attemptedAt = now;
    if (!Drop(db, player, side, lease.item, wrist, {}, now, 0))
        return false;
    held[side] = {};
    hands[side] = {};
    opticMounts[side] = {};
    lease = {};
    return true;
}
unsigned FinishOpticalGrips(std::uintptr_t db, std::uintptr_t player, H2HandLayout::Hand (&hands)[2],
                            const NativeHands::VisualTargets& targets, const Hands::TrackingFrame& tracking,
                            DWORD now, bool busy) {
    if (!opticalGrip.player)
        return 0;
    if (!OpticalGripOwner(db, player)) {
        opticalGrip = {};
        return 0;
    }
    if (NativeOptic::Current(player) != NativeOptic::Mode::None)
        return 0;
    if (!opticalGrip.entered) {
        if (now - opticalGrip.started > 2000)
            opticalGrip = {};
        return 0;
    }
    unsigned reserved = 0;
    for (unsigned side = 0; side < 2; ++side) {
        auto& lease = opticalGrip.hand[side];
        std::uintptr_t table = 0;
        if (!lease.item.reference || !hands[side].active || hands[side].reference != lease.item.reference ||
            !Owned(db, player, lease.item, table)) {
            lease = {};
            continue;
        }
        if (!lease.released && OpticalInput(tracking, side, now)) {
            if (tracking.hands[side].grip <= .25f)
                lease.released = true;
            else {
                held[side].item = lease.item;
                held[side].grip.down = true;
                lease = {};
                continue;
            }
        }
        if (!lease.released)
            continue;
        reserved |= 1u << side;
        if (busy || (!lease.posed && !targets.active[side]))
            continue;
        OpticalDrop(db, player, side, lease, hands, lease.posed ? lease.releasePose : targets.pose[side],
                    now);
    }
    if (!opticalGrip.hand[0].item.reference && !opticalGrip.hand[1].item.reference)
        opticalGrip = {};
    return reserved;
}
void Suspend() {
    if (!opticalGrip.player)
        opticMounts[0] = opticMounts[1] = {};
    transport.current = nullptr;
    transport.updated = 0;
    const auto db = Database();
    for (unsigned side = 0; side < 2; ++side)
        ReleaseBody(db, side);
    for (auto& hand : held) {
        if (hand.supply.item.reference)
            RestoreSupply(db, hand.supply);
        ClearHandInput(hand);
    }
    trackingAt = 0;
    AcquireSRWLockExclusive(&pickupLock);
    pickupPlayer = 0;
    pickupTick = 0;
    ReleaseSRWLockExclusive(&pickupLock);
    pickupHints[0] = pickupHints[1] = {};
    pickupScan = 0;
}

void FinishInventorySelection(std::uintptr_t db, std::uintptr_t player, std::uintptr_t root,
                              H2HandLayout::Hand (&hands)[2], const NativeHands::VisualTargets& tracking,
                              DWORD now) {
    if (!inventoryRequest.player)
        return;
    if (inventoryRequest.player != player || inventoryRequest.scene != root ||
        now - inventoryRequest.tick > 1800) {
        inventoryRequest = {};
        return;
    }
    unsigned side = inventoryRequest.side;
    const auto changed = [&](unsigned hand) {
        return hands[hand].active && hands[hand].reference != inventoryRequest.previous[hand];
    };
    if (!changed(side)) {
        if (!changed(1 - side))
            return;
        side = 1 - side;
    }
    const auto requested = inventoryRequest.side;
    inventoryRequest = {};
    const auto reference = hands[side].reference;
    const auto object = Resolve(db, reference);
    std::uintptr_t table = 0;
    std::uint32_t owner = 0;
    if (!tracking.active[requested] || !Read(object, table) || !ItemMethods(table) ||
        !Read(object + 0x64, owner) || Resolve(db, owner) != player || hands[1 - side].reference == reference)
        return;
    if (side != requested && !hands[requested].active && SingleHand(db, object) &&
        NativeGrip::SetHandReference(player, side, 0)) {
        if (NativeGrip::SetHandReference(player, requested, reference))
            side = requested;
        else if (!NativeGrip::SetHandReference(player, side, reference))
            return;
        ItemState(object, table, 0);
        if (!NativeHandsOf(player, hands))
            return;
    }
    if (side == requested) {
        held[side].item = {reference, object};
        held[side].grip.down = tracking.grip[side] > .25f;
        held[side].equippedAt = now;
        held[side].motion = {};
        ItemJournal::MoveItem(db, held[side].item, "equip", ItemJournal::Storage(reference),
                              ItemJournal::Hand(side));
        ForgetShoulderItem(reference);
    }
}

template <std::size_t N> bool Signature(std::uintptr_t rva, const unsigned char (&expected)[N]) {
    unsigned char actual[N]{};
    return Read(Address(rva), actual) && H2ExeProfile::Matches(rva, actual, expected, N);
}
} // namespace

namespace NativeWorldItems {
void BeginOpticalGrips(std::uintptr_t player, const Hands::TrackingFrame& tracking) {
    opticalGrip = {};
    const auto db = Database();
    std::uintptr_t root = 0;
    H2HandLayout::Hand hands[2];
    if (!installed || !db || playerOwner != player || !Read(db + 0xad8, root) || root != sceneOwner ||
        !NativeHandsOf(player, hands))
        return;
    opticalGrip.player = player;
    opticalGrip.scene = root;
    opticalGrip.started = GetTickCount();
    const auto now = opticalGrip.started;
    for (unsigned side = 0; side < 2; ++side) {
        const Item item{hands[side].reference, Resolve(db, hands[side].reference)};
        std::uintptr_t table = 0;
        if (hands[side].active && hands[1 - side].reference != item.reference &&
            OpticalInput(tracking, side, now) && tracking.hands[side].grip > .25f &&
            (tracking.hands[side].grip >= .65f || held[side].grip.down) && Owned(db, player, item, table))
            opticalGrip.hand[side].item = item;
    }
    NativeHands::VisualTargets targets;
    Hands::TrackingFrame source;
    CameraPose playerRoot;
    if (!NativeHands::GetVisualTargets(targets, source) || targets.player != player ||
        !NativeBody::WorldRoot(player, reader, playerRoot) || !ValidatePose(playerRoot))
        return;
    for (unsigned side = 0; side < 2; ++side) {
        if (!targets.active[side] || !OpticalInput(source, side, now))
            continue;
        const auto& hand = source.hands[side].pose;
        const auto vec = [](const float* p) { return Vec3{p[0], p[1], p[2]}; };
        CameraPose base{targets.trackingBase, {}}, offset;
        if (!NativeHandsMath::ControllerTarget(base, {}, targets.trackingReference, hand.rotation,
                                               vec(hand.position), vec(source.head.position), side, units,
                                               1.25f, offset))
            continue;
        base.position = Subtract(targets.pose[side].position, offset.position);
        opticalGrip.localHead = NativeRigMath::ToModel(playerRoot, base);
        opticalGrip.reference = targets.trackingReference;
        opticalGrip.recenter = targets.recenter;
        opticalGrip.anchored = true;
        break;
    }
}
unsigned ObserveOpticalGrips(std::uintptr_t player, const Hands::TrackingFrame& tracking,
                             unsigned opticSide) {
    const auto db = Database();
    H2HandLayout::Hand hands[2];
    if (!OpticalGripOwner(db, player) || !NativeHandsOf(player, hands))
        return 0;
    opticalGrip.entered = true;
    const auto now = GetTickCount();
    unsigned released = 0;
    for (unsigned side = 0; side < 2; ++side) {
        auto& lease = opticalGrip.hand[side];
        std::uintptr_t table = 0;
        if (!lease.item.reference || !hands[side].active || hands[side].reference != lease.item.reference ||
            !Owned(db, player, lease.item, table)) {
            lease = {};
            continue;
        }
        if (!lease.released && OpticalInput(tracking, side, now) && tracking.hands[side].grip <= .25f) {
            lease.released = true;
            lease.posed = OpticalWrist(player, tracking, side, lease.releasePose);
        }
        if (!lease.released)
            continue;
        released |= 1u << side;
        // ScopeCamera still owns its optical item until the native exit
        // completes. Other independent items can safely drop immediately.
        if (opticSide < 2 && side != opticSide && lease.posed)
            OpticalDrop(db, player, side, lease, hands, lease.releasePose, now);
    }
    return released;
}
void MissionRestarted(std::uintptr_t player) {
    NativeWeapon::MissionRestarted();
    NativeMelee::MissionRestarted();
    ClearSceneState();
    if (player)
        ++missionGeneration;
}
std::uint32_t MissionGeneration() {
    return missionGeneration.load();
}
void ObserveThrownImpact(std::uintptr_t object, std::uint32_t reference, const CameraPose& pose,
                         std::uint32_t now) {
    auto* watch = FindPoisonDrop({reference, object});
    if (!watch || !watch->tick)
        return;
    watch->last = pose;
    watch->sample = watch->impact = now;
    if (watch->trace)
        LogRelease(watch->trace, "poison_impact position=(%.2f,%.2f,%.2f)", pose.position.x, pose.position.y,
                   pose.position.z);
}
bool LocalizedName(std::uintptr_t item, std::array<char, 64>& caption) {
    if (!image || !item)
        return false;
    const auto db = Database();
    return db && ItemCaption(db, item, caption);
}
bool FocusedPickup(std::uintptr_t player, unsigned side, PickupCaption& out) {
    if (side > 1)
        return false;
    AcquireSRWLockShared(&pickupLock);
    const auto now = GetTickCount();
    const bool found = player && pickupPlayer == player && now - pickupTick <= 150 &&
                       pickupCaptions[side].name[0] && now - pickupCaptionSince[side] >= 70;
    Item candidate;
    if (found) {
        out = pickupCaptions[side];
        candidate = {pickupCaptionRefs[side], out.object};
    }
    ReleaseSRWLockShared(&pickupLock);
    const auto db = found ? Database() : 0;
    return db && candidate.Live([db](std::uint32_t ref) { return Resolve(db, ref); });
}
bool IsDragAction(const char* caption, std::size_t capacity) {
    if (!installed || !bodyPhysics || !caption || !std::memchr(caption, 0, capacity))
        return false;
    if (lstrcmpiA(caption, "Drag") == 0 || lstrcmpiA(caption, "Drag body") == 0)
        return true;
    std::array<char, 64> translated{};
    const auto db = Database();
    return db && Localized(db, "AllLevels/Actions", "DragdeadBody", translated) &&
           lstrcmpiA(caption, translated.data()) == 0;
}
bool IsGripAction(std::uintptr_t player, const char* caption, std::size_t capacity) {
    if (!installed || !caption)
        return false;
    const auto end = static_cast<const char*>(std::memchr(caption, 0, capacity));
    std::array<char, 64> format{};
    const auto db = Database();
    if (!end || !db)
        return false;
    if (IsDragAction(caption, capacity))
        return true;
    if (!Localized(db, "AllLevels/Actions", "Pickup", format))
        return false;
    const auto field = std::strstr(format.data(), "%s");
    if (!field)
        return false;
    const auto prefix = field - format.data();
    const auto suffix = std::strlen(field + 2);
    if (end - caption <= prefix + static_cast<std::ptrdiff_t>(suffix) ||
        std::strncmp(caption, format.data(), prefix) || std::strcmp(end - suffix, field + 2))
        return false;
    const auto length = static_cast<std::size_t>(end - suffix - caption - prefix);
    const auto matchesCaption = [&](const std::array<char, 64>& name) {
        return std::strlen(name.data()) == length && !_strnicmp(name.data(), caption + prefix, length);
    };
    const auto freeVisible = [&](Item item) {
        std::uintptr_t table = 0, node = 0;
        std::uint32_t flags = 0;
        return Resolve(db, item.reference) == item.object && Read(item.object, table) &&
               Read(item.object + 8, node) && Read(node + 0x3c, flags) && !(flags & 0x04000800u) &&
               FreeItem(db, item.object, table, true);
    };
    for (unsigned i = 0; i < pickupRowCount; ++i) {
        const auto& row = pickupRows[i];
        if (matchesCaption(row.name) && freeVisible(row.item))
            return true;
    }
    // Pickup focus intentionally stops scanning when both hands are busy.
    // The native action list still needs to recognise nearby free items.
    std::uintptr_t root = 0;
    CameraPose feet;
    if (!player || !Read(db + 0xad8, root) || !root || root != sceneOwner ||
        !NativeBody::WorldRoot(player, reader, feet))
        return false;
    RefreshWorldCandidates(db, root, GetTickCount());
    for (const auto item : pickupIndex) {
        CameraPose pose;
        std::array<char, 64> name{};
        if (!freeVisible(item) || !NativeBody::WorldRoot(item.object, reader, pose) ||
            Length(Subtract(pose.position, feet.position)) > 3.f * units ||
            !ItemCaption(db, item.object, name) || !matchesCaption(name))
            continue;
        if (pickupRowCount < pickupRows.size())
            pickupRows[pickupRowCount++] = {item, name};
        return true;
    }
    return false;
}
bool SplitInventoryPair(std::uintptr_t player, std::uint32_t reference, std::uint32_t& firstPistol) {
    firstPistol = 0;
    if (!installed || !player || !reference)
        return false;
    const auto db = Database();
    if (!db)
        return false;
    const auto resolve = [&](std::uint32_t ref) { return Resolve(db, ref); };
    H2HandLayout::Hand hands[2];
    const Item original{reference, resolve(reference)};
    std::uintptr_t table = 0, root = 0, body = 0, parentGeometry = 0, parent = 0;
    if (!Owned(db, player, original, table) || !NativeHandsOf(player, hands) ||
        hands[0].reference == reference || hands[1].reference == reference || !Read(db + 0xAD8, root) ||
        !root || !Read(player + 8, body) || !Read(body + 0x50, parentGeometry) ||
        !Read(parentGeometry + 0x54, parent) || !parent)
        return false;
    const auto preflight = H2PairEquipGuard::Check(image, player, reference, reader, resolve);
    if (preflight.decision != H2PairEquipGuard::Decision::Allow) {
        if (diagnostic && preflight.decision != H2PairEquipGuard::Decision::Other)
            diagnostic(preflight.decision == H2PairEquipGuard::Decision::DenyInsufficient
                           ? "H2 pistol pair deferred: the native entity pool has fewer than two free slots."
                           : "H2 pistol pair deferred: native template or capacity validation failed.");
        return false;
    }
    std::uint32_t templateRef = 0, groupRef = 0, type = 0;
    if (!Read(original.object + 0x60, templateRef) ||
        !H2PairEquipGuard::WeaponsGroupRef(image, db, reader, groupRef))
        return false;
    const bool quiet = H2PairEquipGuard::Name(resolve(templateRef), "GunHardballerSilenced_PICKUP", reader);
    if (!H2PairEquipGuard::FindChild(resolve(groupRef), quiet ? "GunHardballerSilenced" : "GunHardballer",
                                     reader, type))
        return false;
    const auto playerRef = Reference(db, player);
    const auto method = [](std::uintptr_t object, unsigned slot) {
        std::uintptr_t table = 0, address = 0;
        if (!Read(object, table) || !Read(table + slot, address) ||
            address < image + H2ExeProfile::CodeBeginRva() || address >= image + H2ExeProfile::CodeEndRva())
            return std::uintptr_t{};
        return address;
    };
    using Clone = std::uintptr_t(__thiscall*)(void*, void*);
    using Delete = void(__thiscall*)(void*, unsigned);
    using GetValue = unsigned(__thiscall*)(void*);
    using SetValue = void(__thiscall*)(void*, unsigned);
    const auto clone = reinterpret_cast<Clone>(method(type, 0x2A8));
    const auto removeOriginal = reinterpret_cast<Delete>(method(original.object, 0x1FC));
    const auto rounds = reinterpret_cast<GetValue>(method(original.object, 0x338));
    const auto ammo = reinterpret_cast<GetValue>(method(original.object, 0x330));
    if (!playerRef || !clone || !removeOriginal || !rounds || !ammo)
        return false;
    const unsigned loaded = rounds(reinterpret_cast<void*>(original.object));
    const unsigned ammoType = ammo(reinterpret_cast<void*>(original.object));
    std::array<Item, 2> pistols{};
    bool ready = true;
    for (auto& pistol : pistols) {
        pistol.object = clone(reinterpret_cast<void*>(type), reinterpret_cast<void*>(root));
        if (!pistol.object) {
            ready = false;
            break;
        }
        pistol.reference = Reference(db, pistol.object);
        std::uintptr_t pistolTable = 0;
        const auto setRounds = reinterpret_cast<SetValue>(method(pistol.object, 0x33C));
        const auto setAmmo = reinterpret_cast<SetValue>(method(pistol.object, 0x334));
        if (!pistol.reference || !setRounds || !setAmmo || !Read(pistol.object, pistolTable) ||
            !ItemMethods(pistolTable) || !ItemState(pistol.object, pistolTable, 2)) {
            ready = false;
            break;
        }
        setRounds(reinterpret_cast<void*>(pistol.object), loaded);
        setAmmo(reinterpret_cast<void*>(pistol.object), ammoType);
        SetOwner(pistol.object, playerRef, parent);
        if (!Owned(db, player, pistol, pistolTable)) {
            ready = false;
            break;
        }
    }
    if (!ready) {
        for (const auto& pistol : pistols)
            if (pistol.object) {
                std::uintptr_t pistolTable = 0;
                if (Owned(db, player, pistol, pistolTable))
                    SetOwner(pistol.object, 0, root);
                if (const auto remove = reinterpret_cast<Delete>(method(pistol.object, 0x1FC)))
                    remove(reinterpret_cast<void*>(pistol.object), 1);
            }
        if (diagnostic)
            diagnostic("H2 pistol pair kept after a native inventory adoption failed.");
        return false;
    }
    SetOwner(original.object, 0, root);
    removeOriginal(reinterpret_cast<void*>(original.object), 1);
    for (unsigned side = 0; side < 2; ++side) {
        for (auto& entry : shoulders[side])
            if (entry.item.reference == reference)
                entry = {pistols[side], false};
        PublishShoulder(side);
    }
    firstPistol = pistols[0].reference;
    if (diagnostic)
        diagnostic("H2 pistol pair converted to two independently owned native pistols.");
    return true;
}
bool PrepareWheelSlots(std::uintptr_t player) {
    const auto db = Database();
    std::uintptr_t root = 0, rootType = 0;
    H2HandLayout::Hand hands[2];
    if (!installed || !player || !db || !Read(db + 0xAD8, root) || !Read(root, rootType) ||
        rootType != Address(0x245888) || !NativeHandsOf(player, hands))
        return false;
    if (sceneOwner != root || playerOwner != player)
        ChangeScene(player, root);
    RefreshShoulders(db, player, hands, false);
    Item assigned[]{ShoulderLarge(0), ShoulderLarge(1)};
    if (assigned[0].reference && assigned[1].reference)
        return true;
    const bool listed = VisitInventory(db, player, [&](Item item) {
        if (item.reference == hands[0].reference || item.reference == hands[1].reference ||
            item.reference == assigned[0].reference || item.reference == assigned[1].reference)
            return true;
        std::uint32_t model = 0, state = 0;
        if (ItemSize(db, item, model) != StorageSize::Large || !Read(item.object + 0x5C, state) ||
            (state != 1 && state != 2))
            return true;
        assigned[assigned[0].reference ? 1 : 0] = item;
        return !assigned[0].reference || !assigned[1].reference;
    });
    if (!listed)
        return false;
    for (unsigned slot = 0; slot < 2; ++slot) {
        if (assigned[slot].reference && !ShoulderLarge(slot).reference) {
            auto& stack = shoulders[slot];
            stack.insert(stack.begin(), {assigned[slot], true});
            ItemJournal::MoveItem(db, assigned[slot], "assign", "inventory", ItemJournal::Shoulder(slot));
            PublishShoulder(slot);
            ++shoulderRevision;
        }
    }
    return true;
}
std::uint32_t ShoulderRevision() {
    return shoulderRevision;
}
bool UseWithHeldItem(std::uintptr_t player, std::uint32_t reference) {
    if (!installed || !player || !reference)
        return false;
    const auto db = Database();
    if (!db)
        return false;
    const auto matches = [&](std::uint32_t ref, const char* name) {
        const Item item{ref, Resolve(db, ref)};
        std::uintptr_t table = 0;
        std::uint32_t type = 0;
        return Owned(db, player, item, table) && Read(item.object + 0x60, type) &&
               H2PairEquipGuard::Name(Resolve(db, type), name, reader);
    };
    H2HandLayout::Hand hands[2];
    if (!matches(reference, "PillGlassPoison") || !NativeHandsOf(player, hands))
        return false;
    for (const auto& hand : hands)
        if (hand.active && hand.reference != reference && matches(hand.reference, "DrinkingGlassChampagne"))
            return true;
    return false;
}
InventoryEquip EquipFromInventory(std::uintptr_t player, std::uint32_t reference, unsigned side,
                                  std::uint32_t* wheelPrevious) {
    const auto fail = [&](const char* reason) {
        if (diagnostic) {
            char line[160];
            std::snprintf(line, sizeof(line), "H2 inventory equip %08x side %u: %s", reference, side, reason);
            diagnostic(line);
        }
        return InventoryEquip::Blocked;
    };
    if (!installed || !reference || side > 1)
        return fail("invalid request");
    const auto db = Database();
    std::uintptr_t root = 0;
    H2HandLayout::Hand hands[2];
    if (!db || !Read(db + 0xAD8, root) || !root || !NativeHandsOf(player, hands))
        return fail("player or native hands unavailable");
    const Item item{reference, Resolve(db, reference)};
    std::uintptr_t table = 0;
    if (!Owned(db, player, item, table))
        return fail("item owner or methods are unavailable");
    // Native special-case templates use the stock confirmation path when
    // the other hand has room. Ordinary items keep the requested grip.
    const unsigned handCount = HandCount(db, item.object);
    if (handCount != 1 && !(handCount == 2 && NativeWeaponMath::WeaponClass(item.object, reader))) {
        if (diagnostic) {
            std::uint32_t type = 0, authored = 0, paired = 0;
            if (Read(item.object + 0x60, type)) {
                const auto source = Resolve(db, type);
                Read(source + 0x5c, authored);
                Read(source + 0x60, paired);
            }
            char line[180];
            std::snprintf(
                line, sizeof(line),
                "H2 inventory equip %08x side %u: stock template needed (authored hands %u, pairing %u)",
                reference, side, authored, paired);
            diagnostic(line);
        }
        return hands[1 - side].active ? InventoryEquip::Blocked : InventoryEquip::Native;
    }
    if (hands[1 - side].active && hands[1 - side].reference == reference)
        return fail("item is already in opposite hand");
    const auto previousReference = hands[side].active ? hands[side].reference : 0;
    if (hands[side].reference != reference || !hands[side].active) {
        const Item previous{hands[side].reference, Resolve(db, hands[side].reference)};
        const bool replace = hands[side].active;
        if (replace) {
            std::uint32_t model = 0;
            const auto size = ItemSize(db, previous, model);
            if (size == StorageSize::Large ||
                (size == StorageSize::Small && NativeWeaponMath::WeaponClass(previous.object, reader) &&
                 StoredDuplicate(db, player, hands, previous, model).reference))
                return fail("held weapon requires a shoulder or world release");
            if (!Stow(db, player, side, hands, previous))
                return fail("could not stow selected hand");
            ItemJournal::MoveItem(db, previous, "swap", ItemJournal::Hand(side),
                                  ItemJournal::Storage(previous.reference));
            hands[side] = {};
        }
        if (!Equip(db, player, side, hands, item, true)) {
            if (replace)
                Equip(db, player, side, hands, previous);
            return fail("could not attach item");
        }
    }
    if (playerOwner != player || sceneOwner != root)
        ChangeScene(player, root);
    inventoryRequest = {};
    held[side] = {};
    held[side].item = item;
    held[side].grip.down = true;
    held[side].equippedAt = GetTickCount();
    held[side].wheelPreview = wheelPrevious != nullptr;
    ItemJournal::MoveItem(db, item, wheelPrevious ? "preview" : "equip", ItemJournal::Storage(reference),
                          ItemJournal::Hand(side));
    if (wheelPrevious)
        *wheelPrevious = previousReference;
    else
        ForgetShoulderItem(reference);
    if (diagnostic) {
        char line[140];
        std::snprintf(line, sizeof(line),
                      "H2 inventory equip %08x side %u: attached (%u authored hand slots)", reference, side,
                      handCount);
        diagnostic(line);
    }
    return InventoryEquip::Equipped;
}
bool ReturnWheelPreview(std::uintptr_t player, std::uint32_t reference, unsigned side) {
    if (!installed || !player || !reference || side > 1)
        return false;
    const auto db = Database();
    H2HandLayout::Hand hands[2];
    if (!db || !NativeHandsOf(player, hands))
        return false;
    const Item item{reference, Resolve(db, reference)};
    if (!Stow(db, player, side, hands, item))
        return false;
    ItemJournal::MoveItem(db, item, "return", ItemJournal::Hand(side), ItemJournal::Storage(reference));
    if (playerOwner == player && held[side].item.reference == reference)
        held[side] = {};
    return true;
}
bool StowInInventory(std::uintptr_t player, std::uint32_t reference, unsigned side) {
    if (!installed || !player || !reference || side > 1)
        return false;
    const auto db = Database();
    H2HandLayout::Hand hands[2];
    std::uint32_t model = 0;
    if (!db || !NativeHandsOf(player, hands))
        return false;
    const Item item{reference, Resolve(db, reference)};
    const auto size = ItemSize(db, item, model);
    if (size == StorageSize::Large) {
        if (!PrepareWheelSlots(player))
            return false;
        const auto left = ShoulderLarge(0).reference, right = ShoulderLarge(1).reference;
        const auto slot = left == reference    ? 0u
                          : right == reference ? 1u
                                               : StorageShoulder(side, left != 0, right != 0);
        return StoreInHolster(player, reference, side, slot);
    }
    const auto duplicate = size == StorageSize::Small && NativeWeaponMath::WeaponClass(item.object, reader)
                               ? StoredDuplicate(db, player, hands, item, model)
                               : Item{};
    if (!duplicate.reference)
        return ReturnWheelPreview(player, reference, side);
    if (!Stow(db, player, side, hands, item))
        return false;
    if (!Salvage(db, player, item, duplicate)) {
        if (NativeHandsOf(player, hands))
            Equip(db, player, side, hands, item);
        return false;
    }
    held[side] = {};
    ForgetShoulderItem(reference);
    ++shoulderRevision;
    return true;
}
unsigned HolsterTarget(const Hands::TrackingFrame& frame, unsigned side, unsigned previous,
                       std::uint32_t now) {
    if (side > 1 || !frame.present || !frame.mounted || !Hands::Fresh(frame.head, now))
        return NoHolster;
    const auto& hand = frame.hands[side];
    if (!hand.inputValid || !Hands::Fresh(hand.pose, now))
        return NoHolster;
    const auto from = [](const float* values) { return Vec3{values[0], values[1], values[2]}; };
    const auto back = Cross(from(frame.head.rotation), {0, 1, 0});
    return ShoulderSlot(from(frame.head.position), from(hand.pose.position), back, previous);
}
bool CanStoreInHolster(std::uintptr_t player, std::uint32_t reference, unsigned hand) {
    if (!installed || !player || !reference || hand > 1)
        return false;
    const auto db = Database();
    H2HandLayout::Hand hands[2];
    std::uintptr_t table = 0;
    std::uint32_t model = 0;
    const Item item{reference, db ? Resolve(db, reference) : 0};
    return db && NativeHandsOf(player, hands) && Stowable(db, player, hand, hands, item, table) &&
           ItemSize(db, item, model) != StorageSize::Unknown;
}
void HolsterReady(unsigned slot) {
    NativeReloadAudio::Play(nullptr, NativeReloadAudio::Cue::HolsterReady, slot);
}
bool StoreInHolster(std::uintptr_t player, std::uint32_t reference, unsigned hand, unsigned slot) {
    if (!installed || !player || !reference || hand > 1 || slot > 1)
        return false;
    const auto db = Database();
    std::uintptr_t root = 0, rootType = 0;
    H2HandLayout::Hand hands[2];
    NativeHands::VisualTargets targets;
    if (!db || !Read(db + 0xAD8, root) || !Read(root, rootType) || rootType != Address(0x245888) ||
        !NativeHandsOf(player, hands) || !NativeHands::GetVisualTargets(targets) ||
        targets.player != player || !targets.active[hand])
        return false;
    if (sceneOwner != root || playerOwner != player)
        ChangeScene(player, root);
    return Store(db, player, hand, slot, hands, {reference, Resolve(db, reference)}, targets.pose[hand],
                 GetTickCount());
}
void InventorySelection(std::uintptr_t player, unsigned gripMask) {
    if (!installed || (gripMask != 1 && gripMask != 2))
        return;
    H2HandLayout::Hand hands[2];
    std::uintptr_t scene = 0;
    const auto db = Database();
    if (!db || !Read(db + 0xAD8, scene) || !scene || !NativeHandsOf(player, hands))
        return;
    inventoryRequest = {player,
                        scene,
                        {hands[0].active ? hands[0].reference : 0, hands[1].active ? hands[1].reference : 0},
                        gripMask == 1 ? 0u : 1u,
                        GetTickCount()};
}
static bool __fastcall HeroLoadHook(void* actor, void*, void* archive) {
    const bool loaded = originalHeroLoad(actor, archive);
    if (loaded) {
        MissionRestarted(reinterpret_cast<std::uintptr_t>(actor));
        if (diagnostic)
            diagnostic("H2 native hero load: invalidated VR mission state.");
    }
    return loaded;
}
static void __fastcall HeroInitHook(void* actor, void*) {
    originalHeroInit(actor);
    MissionRestarted(reinterpret_cast<std::uintptr_t>(actor));
    if (diagnostic)
        diagnostic("H2 native hero initialization: invalidated VR mission state.");
}
static bool InstallHeroLifecycle() {
    // ZHITMAN2::Load (vf006) and ClassInit2 (vf083). Check both the hero
    // vtable and independent instruction windows in each retail image.
    const auto load = image + (H2ExeProfile::IsSteam() ? 0x110e00 : 0x112800);
    const auto init = image + (H2ExeProfile::IsSteam() ? 0x111970 : 0x113370);
    constexpr unsigned char loadPrefix[]{0x64, 0xa1, 0, 0, 0, 0, 0x6a, 0xff, 0x68};
    constexpr unsigned char loadFrame[]{0x50, 0x64, 0x89, 0x25, 0, 0,    0,    0,    0x81,
                                        0xec, 0x84, 1,    0,    0, 0x56, 0x57, 0x8b, 0xbc,
                                        0x24, 0x9c, 1,    0,    0, 0x57, 0x8b, 0xf1, 0xe8};
    constexpr unsigned char loadReturn[]{0xb0, 1,    0x5d, 0x8b, 0x8c, 0x24, 0x8c, 1, 0, 0,
                                         0x5f, 0x5e, 0x64, 0x89, 0x0d, 0,    0,    0, 0, 0x81,
                                         0xc4, 0x90, 1,    0,    0,    0xc2, 4,    0};
    constexpr unsigned char initPrefix[]{0x51, 0x56, 0x8b, 0xf1, 0xe8};
    constexpr unsigned char initOwner[]{0x8b, 0x88, 0x98, 0, 0, 0, 0x56, 0xe8};
    constexpr unsigned char initStore[]{0x89, 0x86, 0x6d, 0x0b, 0, 0};
    std::uintptr_t method = 0;
    if (!Read(Address(playerTable) + 0x18, method) || method != load ||
        !Read(Address(playerTable) + 0x14c, method) || method != init || !MatchBytes(load, loadPrefix) ||
        !MatchBytes(load + 13, loadFrame) || !MatchBytes(load + 0xa5a, loadReturn) ||
        !MatchBytes(init, initPrefix) || !MatchBytes(init + 14, initOwner) ||
        !MatchBytes(init + 26, initStore))
        return false;
    auto* loadSite = reinterpret_cast<void*>(load);
    auto* initSite = reinterpret_cast<void*>(init);
    if (MH_CreateHook(loadSite, reinterpret_cast<void*>(&HeroLoadHook),
                      reinterpret_cast<void**>(&originalHeroLoad)) != MH_OK)
        return false;
    if (MH_CreateHook(initSite, reinterpret_cast<void*>(&HeroInitHook),
                      reinterpret_cast<void**>(&originalHeroInit)) != MH_OK) {
        MH_RemoveHook(loadSite);
        return false;
    }
    if (MH_EnableHook(loadSite) == MH_OK && MH_EnableHook(initSite) == MH_OK)
        return true;
    MH_RemoveHook(initSite);
    MH_RemoveHook(loadSite);
    originalHeroLoad = nullptr;
    originalHeroInit = nullptr;
    return false;
}
bool Initialize(bool enabled, float unitsPerMetre, Log log, const wchar_t* releaseLogPath) {
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!enabled)
        return false;
    constexpr unsigned char owner[] = {0x51, 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x10,
                                       0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x64};
    constexpr unsigned char drop[] = {0xB8, 0xC8, 0xC9, 0,    0,    0xE8, 0xD6, 0xE7,
                                      0x11, 0,    0x53, 0x56, 0x8B, 0xB4, 0x24};
    constexpr unsigned char pose[] = {0x8B, 0x49, 8, 0xE9, 8, 0xF8, 0x17, 0};
    constexpr unsigned char velocity[] = {0x83, 0xEC, 0x78, 0x53, 0x56, 0x57, 0x8D, 0x44, 0x24,
                                          0x24, 0x8B, 0xF1, 0x8B, 0x8E, 0xF9, 0,    0,    0};
    constexpr unsigned char reference[] = {0x8B, 0x49, 4, 0xE9, 0xC8, 0x40, 0, 0};
    installed = std::isfinite(unitsPerMetre) && unitsPerMetre > 0.f && Signature(setOwner, owner) &&
                Signature(dropItem, drop) && Signature(setWorldPose, pose) &&
                Signature(setVelocity, velocity) && Signature(makeReference, reference) &&
                Method(Address(playerTable), 0x4C4, dropItem) &&
                Method(Address(bodyTable), 0x84, setVelocity);
    if (installed) {
        inventoryProfile = H2InventoryAccess::CurrentProfile();
        nativeInventoryList = H2InventoryAccess::VerifyList(image, inventoryProfile, reader);
        nativeDerivedFrom = H2InventoryAccess::VerifyDerived(image, inventoryProfile, reader);
        if (log)
            log(nativeInventoryList ? "H2 verified the embedded native inventory list."
                                    : "H2 inventory list uses its original message query.");
        worldIndexHooks = InstallWorldIndex();
        if (log)
            log(worldIndexHooks ? "H2 pickup index follows native scene attachment changes."
                                : "H2 pickup index uses a fresh scene walk for each query.");
        const bool lifecycle = InstallHeroLifecycle();
        if (log)
            log(lifecycle ? "H2 native hero load and initialization hooks installed."
                          : "H2 native hero lifecycle profile unavailable.");
        const auto flags = image + (H2ExeProfile::IsSteam() ? 0x1BAC80 : 0x1BBFA0);
        constexpr unsigned char flagsPrefix[]{0x53, 0x55, 0x8B, 0x6C, 0x24, 0x10, 0x56, 0xBB,
                                              0,    0x20, 0,    0,    0x85, 0xEB, 0x57};
        if (MatchBytes(flags, flagsPrefix))
            setCollisionFlags = reinterpret_cast<SetCollisionFlags>(flags);
        const bool sight = WeaponSight::Install();
        if (log)
            log(sight ? "H2 visible weapon and disguise queries installed."
                      : "H2 uses original hand-only weapon queries.");
        FindBodyPhysics();
        const bool cachedBounds = InstallBodyBounds();
        if (log)
            log(cachedBounds ? "H2 tracked item and ragdoll collision caches use shot geometry."
                             : "H2 tracked physics collision cache profile unavailable.");
    }
    if (installed) {
        const bool releaseBounds = InstallReleaseBounds();
        if (log)
            log(releaseBounds ? "H2 tracked item collision uses shot geometry during placement and release."
                              : "H2 tracked item collision profile unavailable.");
        const bool rigidContacts = InstallRigidContacts();
        if (log)
            log(rigidContacts ? "H2 tracked rigid body bounce damping installed."
                              : "H2 tracked rigid body contact profile unavailable.");
        const bool releasePose = InstallDropPlacement();
        if (log)
            log(releasePose ? "H2 tracked item placement starts at the released hand pose."
                            : "H2 tracked item placement profile unavailable.");
        if (releaseLogPath) {
            releaseLog = _wfsopen(releaseLogPath, L"a", _SH_DENYNO);
            if (releaseLog) {
                SYSTEMTIME time;
                GetLocalTime(&time);
                const bool stockRay = InstallReleaseRayLog();
                LogRelease(0,
                           "session date=%04u-%02u-%02u time=%02u:%02u:%02u build=%s units_per_metre=%.1f "
                           "stock_ray=%u drop_pose=%u drop_bounds=%u",
                           static_cast<unsigned>(time.wYear), static_cast<unsigned>(time.wMonth),
                           static_cast<unsigned>(time.wDay), static_cast<unsigned>(time.wHour),
                           static_cast<unsigned>(time.wMinute), static_cast<unsigned>(time.wSecond),
                           H2ExeProfile::IsSteam() ? "Steam" : "GOG", unitsPerMetre,
                           static_cast<unsigned>(stockRay), static_cast<unsigned>(releasePose),
                           static_cast<unsigned>(releaseBounds));
            }
            if (log)
                log(releaseLog ? "H2 item drop diagnostics enabled in Hitman2VR-item-release.log."
                               : "H2 item drop diagnostics could not open its log.");
        }
    }
    if (installed && log)
        log(bodyPhysics ? "H2 independent native ragdoll grips ready."
                        : "H2 ragdoll grip signatures unavailable.");
    units = unitsPerMetre;
    diagnostic = log;
    if (log)
        log(installed ? "H2 tracked world item pickup, release and rigid body velocity verified."
                      : "H2 tracked world item methods unavailable for this executable.");
    return installed;
}

unsigned PreparePickupFocus(std::uintptr_t player, bool gameplay, unsigned occupiedGrip) {
    pickupAttempt = 0;
    const auto clear = []() {
        pickupHints[0] = pickupHints[1] = {};
        pickupScan = 0;
        return 0u;
    };
    if (!installed || !gameplay)
        return clear();
    const auto now = GetTickCount();
    NativeHands::VisualTargets targets;
    Hands::TrackingFrame tracking;
    if (!NativeHands::GetVisualTargets(targets) || targets.player != player ||
        !NativeHands::ReadTracking(tracking) || !tracking.present || !tracking.mounted ||
        !Hands::Fresh(tracking.head, now) || (tracking.hands[0].buttons & 0x200u))
        return clear();
    const auto db = Database();
    std::uintptr_t root = 0, rootType = 0, table = 0;
    H2HandLayout::Hand hands[2];
    if (!db || !Read(db + 0xAD8, root) || !Read(root, rootType) || rootType != Address(0x245888) ||
        !Read(player, table) || table != Address(playerTable) || !NativeHandsOf(player, hands))
        return clear();
    if (playerOwner != player || sceneOwner != root)
        ChangeScene(player, root);
    UpdateTransport(db, player, now);
    using Busy = bool(__thiscall*)(void*, int);
    if (!Method(table, 0x3BC, 0x709E0) || Native<Busy>(0x709E0)(reinterpret_cast<void*>(player), -1))
        return clear();
    CameraPose feet;
    pickupFeet = NativeBody::WorldRoot(player, reader, feet) ? feet.position.y
                                                             : std::numeric_limits<float>::quiet_NaN();
    unsigned scan = 0, pressed = 0;
    for (unsigned side = 0; side < 2; ++side) {
        const auto bit = 1u << side;
        const auto& raw = tracking.hands[side];
        auto& hint = pickupHints[side];
        if ((occupiedGrip & bit) || hands[side].active || !targets.active[side] ||
            targets.trigger[side] >= .2f || !raw.inputValid || !Hands::Fresh(raw.pose, now) ||
            !std::isfinite(raw.grip) ||
            (hands[1 - side].active && NativeGrip::ForegripInReach(player, targets, side))) {
            hint = {};
            continue;
        }
        const bool press = raw.grip >= .65f && held[side].grip.armed && !held[side].grip.down;
        CameraPose item;
        std::uintptr_t itemTable = 0;
        if (press && hint.item.object && worldIndexHooks && indexedRevision != worldRevision.load()) {
            RefreshWorldCandidates(db, root, now);
            if (std::find(pickupIndex.begin(), pickupIndex.end(), hint.item) == pickupIndex.end())
                hint = {};
        }
        if (hint.item.object) {
            const auto candidate = hint.item.object;
            if (!hint.item.Live([db](std::uint32_t ref) { return Resolve(db, ref); }) ||
                !Read(candidate, itemTable) || !FreeItem(db, candidate, itemTable, !hands[1 - side].active) ||
                !NativeBody::WorldRoot(candidate, reader, item) ||
                (hint.score = ReachableItem(db, candidate, targets.pose[side], item, pickupShapes[side],
                                            hint.position)) >= PickupMiss)
                hint = {};
            else
                pickupShapes[side].floor = OnBoard(candidate) || FloorPickup(item, pickupShapes[side]);
        }
        if (press) {
            pressed |= bit;
            if (!hint.item.object || pickupShapes[side].floor)
                FindAirbornePickup(db, targets.pose[side], side, !hands[1 - side].active, now);
        }
        if (!press || !hint.item.object)
            scan |= bit;
    }
    if (scan && (!pickupScan || now - pickupScan >= 120 || (scan & pressed))) {
        for (unsigned side = 0; side < 2; ++side)
            if (scan & (1u << side))
                pickupHints[side] = {};
        FindPickups(db, root, targets, scan, hands, (scan & pressed) != 0);
        pickupScan = now;
    }
    unsigned floorFocus = 0;
    for (unsigned side = 0; side < 2; ++side) {
        auto& hint = pickupHints[side];
        if (!hint.item.object)
            continue;
        if (pressed & (1u << side))
            pickupAttempt |= 1u << side;
        if (pickupShapes[side].floor && hint.position.y < targets.pose[side].position.y - .20f * units &&
            targets.pose[side].basis.right.y < -.18f)
            floorFocus |= 1u << side;
    }
    return floorFocus | pickupAttempt;
}

unsigned Tick(std::uintptr_t player, bool gameplay, unsigned reservedGrip, bool actionsOpen, bool wheel) {
    if (!installed)
        return 0;
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    NativeHands::VisualTargets targets;
    Hands::TrackingFrame tracking;
    const auto now = GetTickCount();
    constexpr std::uint32_t touchY = 0x200u;
    if ((!gameplay && !wheel) || foreground != GetCurrentProcessId()) {
        Suspend();
        return 0;
    }
    if (!NativeHands::GetVisualTargets(targets) || targets.player != player ||
        !NativeHands::ReadTracking(tracking) || !Hands::Fresh(tracking.head, now)) {
        // An interval between adjacent stereo samples cannot be a release.
        if (playerOwner != player || !trackingAt || now - trackingAt > 150)
            Suspend();
        return (bodyHolds[0].actor.reference ? 1u : 0u) | (bodyHolds[1].actor.reference ? 2u : 0u);
    }
    if (!tracking.present || !tracking.mounted) {
        Suspend();
        return 0;
    }
    trackingAt = now;
    const auto db = Database();
    std::uintptr_t root = 0, rootType = 0, table = 0;
    H2HandLayout::Hand hands[2];
    if (!db || !Read(db + 0xAD8, root) || !Read(root, rootType) || rootType != Address(0x245888) ||
        !Read(player, table) || table != Address(playerTable) || !NativeHandsOf(player, hands)) {
        Suspend();
        return 0;
    }
    if (playerOwner != player || sceneOwner != root)
        ChangeScene(player, root);
    UpdateTransport(db, player, now);
    DropNpcInventory(db, player, now);
    for (unsigned side = 0; side < 2; ++side)
        ApplyRelease(db, side, now);
    UpdateReleaseSupports(db, now);
    ItemJournal::Follow(db, now);
    PreservePoisonDrops(db, player, now);
    if (releaseLog)
        ObserveReleasedItems(db, now);
    RefreshReleasedPoses(db, targets, now);
    for (unsigned side = 0; side < 2; ++side) {
        if (!held[side].item.reference || hands[side].reference == held[side].item.reference)
            continue;
        if (hands[1 - side].active && hands[1 - side].reference == held[side].item.reference) {
            held[1 - side].item = held[side].item;
            held[1 - side].grip.down = targets.grip[1 - side] >= .65f;
        }
        held[side].item = {};
        ClearHandInput(held[side]);
    }
    using Busy = bool(__thiscall*)(void*, int);
    const bool busy =
        !Method(table, 0x3BC, 0x709E0) || Native<Busy>(0x709E0)(reinterpret_cast<void*>(player), -1);
    if (!busy)
        HideStartingWeapons(db, player, hands);
    StoreStartingWeapons(db, player, hands, targets, now, busy);
    if (!busy)
        FinishInventorySelection(db, player, root, hands, targets, now);
    if (!busy)
        WeaponSight::Observe(db, player, now);
    FitHeldOptics(db, player, hands, targets);
    const auto opticalReleased =
        gameplay ? FinishOpticalGrips(db, player, hands, targets, tracking, now, busy) : 0u;
    reservedGrip |= opticalReleased;
    unsigned supplyMask = 0;
    for (unsigned side = 0; side < 2; ++side) {
        auto& hand = held[side];
        if (!hand.supply.item.reference)
            continue;
        supplyMask |= 1u << side;
        const auto& raw = tracking.hands[side];
        if (hands[side].active)
            RestoreSupply(db, hand.supply);
        else if (targets.active[side] && raw.inputValid && Hands::Fresh(raw.pose, now) &&
                 std::isfinite(raw.grip) && raw.grip >= 0.f && raw.grip <= 1.01f) {
            hand.inputAt = now;
            UpdateSupply(db, player, side, targets, tracking, now, wheel);
        } else if (!hand.inputAt || now - hand.inputAt > 120)
            RestoreSupply(db, hand.supply);
    }
    if (!gameplay)
        return supplyMask;
    if ((tracking.hands[0].buttons & touchY) && !actionsOpen) {
        pickupHints[0] = pickupHints[1] = {};
        pickupScan = 0;
        for (unsigned side = 0; side < 2; ++side) {
            ReleaseBody(db, side);
            auto& hand = held[side];
            if (supplyMask & (1u << side))
                continue;
            const auto& raw = tracking.hands[side];
            ClearRelease(hand);
            hand.shoulder = hand.notifiedSlot = NoHolster;
            hand.nextBodyProbe = 0;
            // A just-equipped item may be physically held while the native
            // inventory closes. Keep that hold through the remaining Y press.
            hand.grip.Pause(hand.item.reference && targets.active[side] && raw.inputValid &&
                            Hands::Fresh(raw.pose, now) && targets.grip[side] > .25f);
        }
        return supplyMask;
    }
    const auto from = [](const float* xyz) { return Vec3{xyz[0], xyz[1], xyz[2]}; };
    RefreshShoulders(db, player, hands, !reservedGrip);
    for (unsigned side = 0; side < 2; ++side) {
        const auto bit = 1u << side;
        const bool reserved = (reservedGrip & bit) != 0;
        auto& shoulder = held[side].shoulder;
        shoulder = reserved ? NoHolster : HolsterTarget(tracking, side, shoulder, now);
        if (busy || reserved || hands[side].active)
            pickupHints[side] = {};
        const auto& raw = tracking.hands[side];
        if (!busy && !reserved && !held[side].item.reference && hands[side].active && targets.active[side] &&
            raw.inputValid && Hands::Fresh(raw.pose, now) && raw.grip >= .65f &&
            hands[1 - side].reference != hands[side].reference) {
            const Item item{hands[side].reference, Resolve(db, hands[side].reference)};
            std::uintptr_t itemTable = 0;
            if (Owned(db, player, item, itemTable) &&
                FitsHands(db, item.object, !hands[1 - side].active, true))
                held[side].item = item;
        }
    }
    unsigned mask = supplyMask, handoffGrip = 0;
    if (!busy && !actionsOpen && targets.active[0] && targets.active[1] && tracking.hands[0].inputValid &&
        tracking.hands[1].inputValid && Hands::Fresh(tracking.hands[0].pose, now) &&
        Hands::Fresh(tracking.hands[1].pose, now) && targets.trigger[0] < .15f && targets.trigger[1] < .15f) {
        const auto separation = Subtract(targets.pose[0].position, targets.pose[1].position);
        CameraPose support;
        unsigned primary = 1;
        const bool bridged = NativeGrip::SupportSocket(player, support, &primary);
        const auto reloadGrip = NativeWeapon::ReloadGripMask(player);
        for (unsigned from = 0; from < 2; ++from) {
            const unsigned to = 1 - from, bit = 1u << to;
            const auto item = held[from].item;
            if (!item.reference || !hands[from].active || hands[from].reference != item.reference ||
                hands[to].active || held[to].supply.item.reference || bodyHolds[to].actor.reference ||
                ((reservedGrip & ~reloadGrip) & bit) || NativeWeapon::HoldingSpareMagazine(player, to) ||
                tracking.hands[to].grip < .65f ||
                (Dot(separation, separation) > .060025f * units * units && !(bridged && primary == from)))
                continue;
            handoffGrip |= bit;
            if (tracking.hands[from].grip > .25f || (!held[from].grip.down && !held[from].releasedAt))
                continue;
            if (NativeGrip::TransferHeld(player, from, item.reference)) {
                ItemJournal::MoveItem(db, item, "handoff", ItemJournal::Hand(from), ItemJournal::Hand(to));
                hands[from] = {};
                H2HandLayout::ReadHand(image, player, to, reader, hands[to]);
                held[from] = {};
                held[to] = {};
                held[to].item = item;
                held[to].grip.down = true;
                pickupHints[to] = {};
                mask |= 3u;
                break;
            }
        }
    }
    for (unsigned side = 0; side < 2; ++side) {
        const auto bit = 1u << side;
        if (supplyMask & bit)
            continue;
        auto& hand = held[side];
        const auto& raw = tracking.hands[side];
        if (!targets.active[side] || !raw.inputValid || !Hands::Fresh(raw.pose, now) ||
            !std::isfinite(raw.grip) || raw.grip < 0 || raw.grip > 1.01f) {
            if (bodyHolds[side].actor.reference) {
                if (now - bodyHolds[side].lastInput > 125)
                    ReleaseBody(db, side);
                else
                    mask |= bit;
            }
            if (!hand.inputAt || now - hand.inputAt > 120) {
                if (hand.supply.item.reference)
                    RestoreSupply(db, hand.supply);
                ClearHandInput(hand);
            }
            continue;
        }
        hand.inputAt = now;
        if (bodyHolds[side].actor.reference) {
            const auto& hold = bodyHolds[side];
            if (!actionsOpen && raw.grip > .25f && !hands[side].active && !(reservedGrip & bit) &&
                hold.recenter == targets.recenter && MoveBody(db, targets.pose[side], side, now)) {
                mask |= bit;
                continue;
            }
            if (releaseLog && raw.grip > .25f)
                LogRelease(++releaseLogSequence,
                           "body_grip_interrupted side=%u native_hand=%u reserved=%u recentered=%u", side,
                           static_cast<unsigned>(hands[side].active), reservedGrip & bit,
                           static_cast<unsigned>(hold.recenter != targets.recenter));
            ReleaseBody(db, side);
            hand.grip.Pause(false);
            hand.nextBodyProbe = 0;
            if (raw.grip <= .25f)
                hand.grip.Update(raw.grip);
            mask |= bit;
            continue;
        }
        if ((reservedGrip | handoffGrip) & bit) {
            hand.nextBodyProbe = 0;
            hand.grip.Pause(hand.item.reference && hands[side].active &&
                            hands[side].reference == hand.item.reference && raw.grip > .25f);
            if (raw.grip <= .25f)
                hand.grip.Update(raw.grip);
            ClearRelease(hand);
            continue;
        }
        if (hand.equippedAt) {
            if (now - hand.equippedAt <= 650 && hands[side].active &&
                hands[side].reference == hand.item.reference && targets.grip[side] > .25f)
                hand.grip.down = true;
            hand.equippedAt = 0;
        }
        const auto pose = targets.pose[side];
        if (hand.recenter != targets.recenter) {
            ClearRelease(hand);
            hand.recenter = targets.recenter;
        }
        const bool nearStoredWeapon = hand.shoulder < NoHolster && ShoulderTop(hand.shoulder).reference;
        if (raw.grip <= .25f)
            hand.objectGrip = false;
        else if (!busy && raw.grip >= .65f && hand.grip.armed &&
                 (pickupHints[side].item.object || (pickupAttempt & bit)))
            hand.objectGrip = true;
        // Give the same hand that owns the fore-end exclusive use of
        // its grip. A body probe can otherwise steal it on a later tick.
        const bool foreEnd = !hands[side].active && hands[1 - side].active && raw.grip > .25f &&
                             NativeGrip::ForegripInReach(player, targets, side);
        if (!actionsOpen && !foreEnd && !hands[side].active && !nearStoredWeapon && !hand.objectGrip &&
            raw.grip >= .65f) {
            const bool fresh = !hand.nextBodyProbe;
            if (fresh || now - hand.nextBodyProbe >= 155) {
                hand.nextBodyProbe = now;
                const auto actor = FindBody(db, root, pose, fresh || !sceneActorCount, side);
                const bool grabbed = GrabBody(db, actor, pose, side, targets.recenter, now);
                if (fresh && releaseLog)
                    LogRelease(++releaseLogSequence, "body_grip_probe side=%u actor=0x%08lx grabbed=%u", side,
                               static_cast<unsigned long>(actor), static_cast<unsigned>(grabbed));
                if (grabbed) {
                    hand.grip.Pause(false);
                    pickupHints[side] = {};
                    mask |= bit;
                    continue;
                }
            }
        } else
            hand.nextBodyProbe = 0;
        const bool ownHold =
            hand.item.reference && hands[side].active && hands[side].reference == hand.item.reference;
        if (!ownHold || hand.shoulder >= NoHolster)
            hand.notifiedSlot = NoHolster;
        else if (!busy && raw.grip > .25f && hand.notifiedSlot != hand.shoulder) {
            if (CanStoreInHolster(player, hand.item.reference, side)) {
                hand.notifiedSlot = hand.shoulder;
                HolsterReady(hand.shoulder);
            }
        }
        if (ownHold && raw.grip >= .65f) {
            // A held reference already establishes ownership. Resume its
            // physical hold after menu/firing transitions without demanding a
            // second squeeze while the controller is still closed.
            if (hand.releasedAt)
                ClearRelease(hand);
            hand.grip.down = true;
        }
        if (ownHold && hand.grip.down && !hand.releasedAt) {
            const auto* rotation = raw.pose.rotation;
            hand.motion.Track(raw.pose.tick, {{from(rotation + 6), from(rotation + 3), from(rotation)},
                                              from(raw.pose.position)});
            if (raw.grip <= .25f) {
                hand.releasedAt = now;
                hand.releaseSample = raw.pose.tick;
                hand.releaseSlot = hand.shoulder;
                hand.releasePose = pose;
                hand.release = Estimate(hand.motion, raw.pose.tick, targets.trackingBase,
                                        Conjugate(targets.trackingReference));
            }
        }
        if (busy) {
            hand.grip.Pause(ownHold && raw.grip > .25f);
            continue;
        }
        const auto event = hand.grip.Update(raw.grip);
        if (hand.releasedAt && ownHold && raw.grip <= .25f && raw.pose.tick - hand.releaseSample >= 18) {
            if (hands[1 - side].reference != hand.item.reference) {
                if (hand.releaseSlot < NoHolster) {
                    const auto slot = hand.releaseSlot;
                    const auto reference = hand.item.reference;
                    const auto release = hand.releasePose.position;
                    const auto stored = Store(db, player, side, slot, hands, hand.item, pose, now);
                    if (releaseLog)
                        LogRelease(++releaseLogSequence,
                                   "grip_holster side=%s slot=%u stored=%u ref=0x%08x wrist=(%.2f,%.2f,%.2f)",
                                   side ? "right" : "left", slot, static_cast<unsigned>(stored), reference,
                                   release.x, release.y, release.z);
                    if (stored) {
                        hands[side] = {};
                        mask |= bit;
                    }
                } else {
                    // A prolonged native animation can finish a gentle
                    // release, but its previous gesture no longer supplies velocity.
                    const bool fresh = now - hand.releasedAt <= 150;
                    if (Drop(db, player, side, hand.item, fresh ? hand.releasePose : pose,
                             fresh ? hand.release : Impulse{}, now, now - hand.releasedAt)) {
                        hand.item = {};
                        hands[side] = {};
                        mask |= bit;
                    }
                }
            }
            ClearRelease(hand);
            continue;
        }
        if (actionsOpen)
            continue;
        if (event == GripEdge::Event::Press && hands[side].active && !ownHold) {
            const Item item{hands[side].reference, Resolve(db, hands[side].reference)};
            std::uintptr_t table = 0;
            if (hands[1 - side].reference != item.reference && Owned(db, player, item, table))
                hand.item = item;
        } else if (event == GripEdge::Event::Press && !foreEnd && !hands[side].active &&
                   targets.trigger[side] < .2f) {
            const auto candidate = pickupHints[side].item;
            const bool aimedFloor =
                candidate.object && pickupShapes[side].floor && pose.basis.right.y < -.18f;
            if ((candidate.object || (pickupAttempt & bit)) && (!nearStoredWeapon || aimedFloor)) {
                mask |= bit;
                H2HandLayout::Hand other;
                if (candidate.object && H2HandLayout::ReadHand(image, player, 1 - side, reader, other))
                    hand.item = Pickup(db, player, side, candidate, pose, !other.active, targets.recenter);
                if (hand.item.reference || hand.supply.item.reference) {
                    for (auto& hint : pickupHints)
                        if (hint.item == candidate)
                            hint = {};
                    H2HandLayout::ReadHand(image, player, side, reader, hands[side]);
                } else {
                    // A failed pickup leaves the grip available for an
                    // actual limb as soon as the player points at it.
                    hand.objectGrip = false;
                    hand.nextBodyProbe = 0;
                }
                continue;
            }
            const auto slot = hand.shoulder;
            const auto item = slot < NoHolster ? ShoulderTop(slot) : Item{};
            if (item.reference) {
                if (Equip(db, player, side, hands, item)) {
                    hand.item = item;
                    ClearRelease(hand);
                    ForgetShoulderItem(item.reference);
                    mask |= bit;
                    hand.notifiedSlot = slot;
                    ItemJournal::MoveItem(db, item, "draw", ItemJournal::Shoulder(slot),
                                          ItemJournal::Hand(side));
                    ++holsterDraws[slot];
                    NativeReloadAudio::Play(nullptr, NativeReloadAudio::Cue::Draw, slot);
                    H2HandLayout::ReadHand(image, player, side, reader, hands[side]);
                }
            }
        }
    }
    AcquireSRWLockExclusive(&pickupLock);
    for (unsigned side = 0; side < 2; ++side) {
        const auto& hint = pickupHints[side];
        auto& caption = pickupCaptions[side];
        if (pickupPlayer != player || hint.item.object != caption.object ||
            hint.item.reference != pickupCaptionRefs[side]) {
            caption = {};
            caption.object = hint.item.object;
            pickupCaptionRefs[side] = hint.item.reference;
            pickupCaptionSince[side] = now;
            if (hint.item.object)
                ItemCaption(db, hint.item.object, caption.name);
        }
        caption.position = hint.position;
    }
    pickupPlayer = player;
    pickupTick = now;
    ReleaseSRWLockExclusive(&pickupLock);
    return mask;
}
unsigned BodyGripMask() {
    return (draggedBodies[0].load(std::memory_order_relaxed) ? 1u : 0u) |
           (draggedBodies[1].load(std::memory_order_relaxed) ? 2u : 0u);
}
unsigned SupplyGripMask() {
    return (held[0].supply.item.reference ? 1u : 0u) | (held[1].supply.item.reference ? 2u : 0u);
}
unsigned HeldVisualPropMask() {
    return SupplyGripMask() | (opticMounts[0].mounted ? 1u : 0u) | (opticMounts[1].mounted ? 2u : 0u);
}
bool ReadHeldVisualProp(unsigned side, HeldVisualProp& out) {
    if (side > 1)
        return false;
    const auto& supply = held[side].supply;
    const auto db = Database();
    std::uintptr_t table = 0;
    if (!db)
        return false;
    if (supply.item.reference && FreeSupply(db, supply, table)) {
        out = {supply.item.object, playerOwner, supply.center, supply.palmClearance, units, true};
        return true;
    }
    const auto& mount = opticMounts[side];
    H2HandLayout::Hand hands[2];
    if (!mount.mounted || !NativeHandsOf(playerOwner, hands) || !hands[side].active ||
        hands[side].reference != mount.item.reference || !Owned(db, playerOwner, mount.item, table))
        return false;
    out = {mount.item.object, playerOwner, mount.center, 0.f, units, false, mount.binocular};
    return true;
}
bool NpcHasFirearm(std::uintptr_t actor) {
    const auto db = Database();
    std::uintptr_t inventory = 0;
    if (!db || !Npc(actor) || !Read(actor + 0x40f, inventory) || !inventory)
        return false;
    H2HandLayout::Hand hands[2];
    if (NativeHandsOf(actor, hands)) {
        for (const auto& hand : hands)
            if (hand.active && NativeWeaponMath::WeaponClass(Resolve(db, hand.reference), reader))
                return true;
    }
    bool armed = false;
    const auto list = nativeInventoryList ? H2InventoryAccess::List(image, inventoryProfile, actor, reader)
                                          : inventory + H2InventoryAccess::listOffset;
    if (!list)
        return false;
    VisitOwnedItems(db, actor, list, [&](Item item) {
        armed = OwnedWeaponClass(item.object);
        return !armed;
    });
    return armed;
}
std::uintptr_t HeldBodyActor(unsigned side) {
    return side < 2 ? draggedActors[side].load() : 0;
}
static std::uintptr_t SceneAmmoGeometry(std::uintptr_t geometry) {
    const auto db = Database();
    std::uintptr_t root = 0, owner = 0, base = 0;
    if (!geometry || !db || !Read(db + 0xAD8, root) || !root || root != shotgunShellScene.load() ||
        !Read(geometry + 0x54, owner) || !owner || !Read(owner + 8, base) || base != geometry)
        return 0;
    return geometry;
}
std::uintptr_t ShotgunShellGeometry() {
    auto cached = shotgunShellGeometry.load();
    if (!cached)
        return 0;
    const auto geometry = SceneAmmoGeometry(cached);
    std::uintptr_t owner = 0;
    if (geometry && Read(geometry + 0x54, owner) && owner && ShotgunShellModel(owner, geometry))
        return geometry;
    shotgunShellGeometry.compare_exchange_strong(cached, 0);
    return 0;
}
std::uintptr_t MachineGunAmmoGeometry() {
    return SceneAmmoGeometry(machineGunAmmoGeometry.load());
}
bool CreateLooseRoundReserve(std::uintptr_t player, std::uintptr_t ammoTemplate, int rounds) {
    const auto db = Database();
    std::uintptr_t root = 0, playerGeometry = 0, parentGeometry = 0, parent = 0, table = 0, classMethod = 0,
                   registry = 0;
    unsigned available = 0;
    // Authored ammo templates only. A world prop or another consumable
    // cannot supply the reserve object even if its name starts with Ammo.
    static constexpr const char* types[] = {"AmmoShotgun", "AmmoMagnum", "AmmoPistol", "AmmoSMG",
                                            "Ammo45ACP",   "Ammo556",    "Ammo762",    "AmmoCal22",
                                            "AmmoCal50",   "AmmoMG",     "AmmoSniper"};
    const auto matches = [&](const char* name) { return H2PairEquipGuard::Name(ammoTemplate, name, reader); };
    if (rounds <= 0 || !db || !Read(db + 0xAD8, root) || !root || !Read(player + 8, playerGeometry) ||
        !Read(playerGeometry + 0x50, parentGeometry) || !Read(parentGeometry + 0x54, parent) || !parent ||
        !ammoTemplate || std::none_of(std::begin(types), std::end(types), matches) ||
        !Read(ammoTemplate, table) || !Method(table, 0x2A8, 0x72CF0) ||
        !(classMethod = CodeMethod(table, 0x2AC)))
        return false;
    constexpr unsigned char returnRegistry = 0xb8, returnOpcode = 0xc3;
    constexpr char ammoClass[] = "ZItemAmmo";
    char className[sizeof ammoClass]{};
    unsigned char first = 0, last = 0;
    if (!Read(classMethod, first) || first != returnRegistry || !Read(classMethod + 1, registry) ||
        !Read(classMethod + 5, last) || last != returnOpcode || !Read(registry, className) ||
        std::memcmp(ammoClass, className, sizeof className) ||
        !H2PairEquipGuard::Pool(image, db, 0x1007D8, reader, available) || !available)
        return false;
    const auto owner = Reference(db, player);
    if (!owner)
        return false;
    using Create = std::uintptr_t(__thiscall*)(void*, void*);
    const auto ammo =
        Native<Create>(0x72CF0)(reinterpret_cast<void*>(ammoTemplate), reinterpret_cast<void*>(root));
    if (!ammo || !Read(ammo, table))
        return false;
    using SetCount = void(__thiscall*)(void*, int);
    using Delete = void(__thiscall*)(void*, unsigned);
    const auto set = reinterpret_cast<SetCount>(CodeMethod(table, 0x300));
    const auto remove = reinterpret_cast<Delete>(CodeMethod(table, 0x1FC));
    if (set && ItemMethods(table) && ItemState(ammo, table, nativeAmmoReserve)) {
        set(reinterpret_cast<void*>(ammo), rounds);
        SetOwner(ammo, owner, parent);
        if (Owned(db, player, {Reference(db, ammo), ammo}, table))
            return true;
    }
    if (remove)
        remove(reinterpret_cast<void*>(ammo), 1);
    return false;
}
bool IsNpc(std::uintptr_t actor) {
    return actor && Npc(actor);
}
void ObserveKnockout(std::uintptr_t actor, std::uint32_t reference) {
    const auto db = Database();
    std::uintptr_t method = 0, table = 0;
    if (!bodyPhysics || !db || !reference || Resolve(db, reference) != actor || !Read(actor, table) ||
        !BodyCandidate(actor, method))
        return;
    RememberActor(db, actor, table);
    for (const auto& known : bodyHolds)
        if (known.actor.reference == reference)
            return;
    const auto now = GetTickCount();
    auto entry = std::find_if(releasedBodyColliders.begin(), releasedBodyColliders.end(),
                              [&](const auto& recent) { return recent.actor.reference == reference; });
    if (entry == releasedBodyColliders.end())
        entry = releasedBodyColliders.begin() + bodyColliderCursor++ % releasedBodyColliders.size();
    *entry = {{reference, actor}, 0, now};
    entry->fromKnockout = true;
    BodyHold hold;
    if (BodyObjects(actor, hold)) {
        entry->solver = hold.solver;
        RememberReleasedPose(*entry, hold, now);
    }
}
bool AlignBodyGripWrist(std::uintptr_t player, unsigned side, std::uint64_t pair, CameraPose& wrist) {
    if (side > 1)
        return false;
    struct PairContact {
        std::uintptr_t player = 0;
        std::uint64_t pair = 0;
        HeldContact contact;
    };
    thread_local PairContact latched[2]{};
    auto& sample = latched[side];
    if (!pair || sample.player != player || sample.pair != pair) {
        sample = {player, pair, {}};
        if (HeldBodyActor(side)) {
            AcquireSRWLockShared(&gripContactLock);
            const auto contact = gripContacts[side];
            ReleaseSRWLockShared(&gripContactLock);
            if (contact.player == player && GetTickCount() - contact.tick <= 125)
                sample.contact = contact;
        }
    }
    const auto& contact = sample.contact;
    if (contact.player != player)
        return false;
    const auto delta = Subtract(contact.point, BodyPalm(wrist));
    const auto distance = Length(delta);
    if (!std::isfinite(distance))
        return false;
    if (distance > .001f)
        wrist.position = Add(wrist.position, Scale(delta, std::min(distance, .34f * units) / distance));
    return true;
}
BodyContactPoints HeldBodyContactPoints(unsigned side) {
    BodyContactPoints contact;
    if (side > 1 || !bodyHolds[side].actor.reference)
        return contact;
    const auto& hold = bodyHolds[side];
    const auto db = Database();
    if (!db || !BodyPinOwned(db, hold))
        return contact;
    contact.actor = hold.actor.object;
    for (unsigned i = 0; i < contact.points.size(); ++i) {
        Vec3 point;
        if (BodyParticle(hold, i, point))
            contact.points[contact.count++] = point;
    }
    return contact;
}
bool ImpactBody(std::uintptr_t actor, Vec3 point, Vec3 direction, float speed) {
    constexpr unsigned char entry[] = {0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x49,
                                       0x6C, 0x89, 0x44, 0x24, 0x0C, 0xE9};
    std::uintptr_t activate = 0, table = 0, impact = 0;
    if (!bodyPhysics || !Finite(point) || !Finite(direction) || !std::isfinite(speed) || speed <= 0.f ||
        !BodyCandidate(actor, activate) || !Read(actor, table) || !Read(table + 0x330, impact) ||
        impact < image + H2ExeProfile::CodeBeginRva() || impact >= image + H2ExeProfile::CodeEndRva() ||
        (!H2ExeProfile::IsSteam() && impact != image + 0x70780) || !MatchBytes(impact, entry))
        return false;
    BodyHold body;
    if (!BodyObjects(actor, body)) {
        using Activate = bool(__thiscall*)(void*, bool, bool, bool);
        if (!reinterpret_cast<Activate>(activate)(reinterpret_cast<void*>(actor), true, false, true) ||
            !BodyObjects(actor, body))
            return false;
    }
    // The stock damage receiver uses this positional impulse on the QBody.
    // The solver retains the existing controller pins during the impact.
    using Impact = void(__thiscall*)(void*, const Vec3*, const Vec3*, float);
    reinterpret_cast<Impact>(impact)(reinterpret_cast<void*>(actor), &point, &direction,
                                     std::clamp(.035f * speed, .05f, .45f));
    return true;
}
Stats Snapshot() {
    Stats result;
    result.boundaryExclusions = boundaryExclusions.load(std::memory_order_relaxed);
    result.indexedPickups = worldIndexHooks;
    result.indexedItems = indexedItems.load(std::memory_order_relaxed);
    result.indexRebuilds = indexRebuilds.load(std::memory_order_relaxed);
    result.pickupQueries = pickupQueries.load(std::memory_order_relaxed);
    result.pickupQueryMicros = pickupQueryMicros.load(std::memory_order_relaxed);
    result.inventoryListVerified = nativeInventoryList;
    result.directInventoryReads = directInventoryReads.load(std::memory_order_relaxed);
    result.messageInventoryReads = messageInventoryReads.load(std::memory_order_relaxed);
    for (unsigned side = 0; side < 2; ++side) {
        result.holsters[side] = publishedHolsters[side].load(std::memory_order_relaxed);
        result.stored[side] = holsterStores[side].load(std::memory_order_relaxed);
        result.drawn[side] = holsterDraws[side].load(std::memory_order_relaxed);
        result.released[side] = releaseCount[side].load(std::memory_order_relaxed);
        result.releaseMetresPerSecond[side] = releaseSpeed[side].load(std::memory_order_relaxed);
        result.draggedBodies[side] = draggedBodies[side].load(std::memory_order_relaxed);
        result.draggedLimbs[side] = draggedLimbs[side].load(std::memory_order_relaxed);
        result.bodyGrabs[side] = bodyGrabs[side].load(std::memory_order_relaxed);
        result.bodyReleases[side] = bodyReleases[side].load(std::memory_order_relaxed);
    }
    return result;
}
} // namespace NativeWorldItems
