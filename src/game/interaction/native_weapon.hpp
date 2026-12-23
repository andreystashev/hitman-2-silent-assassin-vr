#pragma once
#include "native_reload_audio.hpp"
#include <cstdint>
#include "game/player/native_camera_math.hpp"
#include "h2_weapon_geometry_diagnostics.hpp"

namespace NativeWeapon {
struct Settings {
    bool enabled = true;
    bool directFire = true;
    bool physicalReload = false;
    float unitsPerMetre = 100.f;
    float aimRangeMetres = 100.f;
    float maximumMuzzleDistanceMetres = 1.5f;
};
enum class PointFailure : std::uint32_t {
    None,
    Hand,
    TrackingOwner,
    RawSample,
    RawInactive,
    RawStale,
    RigSample,
    RigOwner,
    RigInactive,
    RigStale,
    WristPose,
    MuzzleReference,
    MuzzleGeometry,
    RootPose,
    MuzzleDistance,
    AimRay,
    PreviousTarget,
    TriggerReleased,
    TriggerInvalid,
    DirectControl
};
struct Rejection {
    PointFailure reason = PointFailure::None;
    std::uint32_t tick = 0;
    std::uintptr_t player = 0, weapon = 0, caller = 0, rawPlayer = 0, rigPlayer = 0;
    int hand = -1;
    std::int32_t rawAgeMs = -1, rigAgeMs = -1;
    float muzzleDistanceUnits = -1.f;
    float trigger = 0.f;
    bool rawActive = false, rigActive = false, atStart = false, ammoPreserved = false;
};
struct AimTarget {
    NativeCameraMath::Vec3 muzzle{}, direction{};
    std::uint32_t tick = 0;
    std::uintptr_t player = 0, weapon = 0;
    bool active = false;
};
struct AimFrame {
    AimTarget hand[2]{};
};
struct ShotHit {
    std::uintptr_t reference = 0, entity = 0;
    NativeCameraMath::Vec3 position{};
    float distanceUnits = 0.f;
    char name[64]{};
};
struct ShotTrace {
    std::uint64_t serial = 0;
    std::uintptr_t player = 0, weapon = 0, projectile = 0;
    std::uint32_t tick = 0, projectiles = 0, hitCount = 0;
    int hand = -1;
    bool nativeCaptured = false, penetrated = false;
    NativeCameraMath::Vec3 expectedMuzzle{}, expectedDirection{}, nativeMuzzle{}, nativeDirection{},
        nativeTarget{};
    float nativePrecision = 0.f, muzzleErrorUnits = 0.f, directionErrorDegrees = 0.f, targetErrorUnits = 0.f;
    ShotHit firstHit{}, lastHit{};
    char weaponName[64]{};
};
struct TraceEvent {
    enum class Kind { Shot, Projectile, Impact };
    Kind kind = Kind::Shot;
    std::uint32_t tick = 0;
    ShotTrace shot{};
};
// Passive snapshot taken immediately before native Start for a left scoped
// firearm. Method pointers and IK callback words are read, never invoked.
struct LeftScopedStart {
    std::uint32_t tick = 0, validFields = 0;
    std::uintptr_t player = 0, item = 0, table = 0, type = 0;
    std::uint32_t reference = 0, typeReference = 0;
    std::uintptr_t target = 0, start = 0, stop = 0, fire = 0;
    char typeName[64]{};
    std::uintptr_t rightItem = 0, rightTable = 0, rightType = 0, rightTarget = 0;
    std::uint32_t rightReference = 0, rightTypeReference = 0;
    bool rightActive = false;
    char rightTypeName[64]{};
    std::uint32_t ikCallback[4]{}, ikDurationBits = 0, ikTargetReference = 0;
    std::int32_t ikSignedClock = 0;
    std::uint8_t ikActive = 0;
};
struct Stats {
    bool scaleMuzzleInstalled = false;
    std::uint64_t scaleMuzzleApplied = 0, scaleMuzzleRejected = 0;
    bool enabled = false, installed = false, active = false;
    std::uintptr_t player = 0, weapon = 0;
    std::uint64_t targets = 0, shots = 0, starts = 0, rejected = 0, passthrough = 0;
    std::uint64_t handTargets[2]{}, handShots[2]{};
    std::uint64_t independentReloadFireStarts[2]{};
    std::uint64_t reloadPouchGrasps = 0, reloadGestureAttempts = 0, gestureReloads[2]{};
    std::uint64_t reloadEjects[2]{}, reloadRacks[2]{};
    unsigned reloadGunSide = 2;
    NativeCameraMath::Vec3 reloadPouch{}, reloadSeat{}, reloadAction{}, reloadBarrel{}, reloadPalm{};
    unsigned reloadPhase = 0;
    std::uint64_t rejectedStarts = 0, rejectedShots = 0, ammoPreserved = 0, ammoPreserveFailed = 0;
    std::uint64_t gatedStarts = 0, gatedShots = 0;
    bool directFireInstalled = false;
    std::uint64_t directUpdates = 0, directStarts[2]{}, directStops[2]{}, nativeStartsBlocked = 0,
                  nativeStopsSuppressed = 0;
    bool directArmed[2]{}, directRunning[2]{};
    bool fireRootInstalled = false;
    std::uint64_t matchedRoots[2]{}, rootPassthrough = 0, rootRejected = 0;
    float rootCorrectionUnits[2]{};
    bool leftSocketInstalled = false;
    std::uint64_t leftSocketRendered = 0, leftSocketRoots = 0, leftSocketRejected = 0;
    float leftSocketShiftUnits = 0.f;
    bool shotTraceInstalled = false;
    std::uint64_t tracedProjectiles = 0, traceImpacts = 0, traceRejected = 0, traceEventsDropped = 0;
    ShotTrace latestShot{};
    H2WeaponGeometry::Snapshot geometry[2]{};
    std::uint32_t geometryTick = 0;
    Rejection rejection{};
    Rejection gate{};
    LeftScopedStart leftScopedStart{};
    int hand = -1;
    NativeCameraMath::Vec3 muzzle{}, direction{};
    std::uint32_t tick = 0;
};
using Log = void (*)(const char*);
// Install after MinHook and NativeHands/NativeRig. Source poses come from
// the actual native wrist after anatomical reach clamping. Gameplay owns
// trigger cadence, ammo, recoil, hit effects and projectile creation.
// Each equipped firearm uses its corresponding left/right wrist. Native
// firing roots include the exact renderer attachment before PosBox_Hand;
// the verified 473820 return-value hook also corrects native projectiles.
// Direct mode reads filtered HandsIPC intent on the native player-update
// thread and starts/stops each firearm independently. It consumes no mouse
// input and leaves native burst cadence, chambering and ammo updates intact.
bool Install(Settings settings, Log log);
// H2's native loaded count includes a chambered round. During a manual
// reload it includes only rounds actually seated in the gun.
bool LoadedRounds(std::uintptr_t item, int& loaded);
// Native reserve in rounds. The query doesn't update the display cache.
bool AmmoReserve(std::uintptr_t player, std::uintptr_t item, int& reserve);
bool SalvageRounds(std::uintptr_t player, std::uintptr_t retained, int rounds, int& before, int& after);
void UndoSalvagedRounds(std::uintptr_t player, std::uintptr_t retained, int before, int after);
unsigned ReloadGripMask(std::uintptr_t player);
enum class PhysicalPartMode { Hidden, Placement, Travel, LocalPlacement };
struct PhysicalPart {
    PhysicalPartMode mode = PhysicalPartMode::Hidden;
    NativeCameraMath::CameraPose placement{};
    NativeCameraMath::Vec3 offset{};
    unsigned wrist = 2;
    NativeCameraMath::CameraPose inHand{};
};
// Fresh renderer snapshot of an exact owned native magazine/action entity.
bool PhysicalPartsActive();
bool PhysicalPartPose(std::uintptr_t item, std::uintptr_t entity, PhysicalPart& output);
struct ShownCartridge {
    NativeCameraMath::CameraPose pose{};
    std::uintptr_t cylinderClip = 0, model = 0;
    unsigned wrist = 2;                     // With a wrist owner, pose is local to that solved hand.
    bool receiver = false, ejected = false; // Follow the gun hand, including its holding pose.
    std::uintptr_t weapon = 0;
    NativeCameraMath::CameraPose socket{}; // Receiver-local, before the left grip adjustment.
};
using ReloadCartridges = std::array<ShownCartridge, 14>;
unsigned BreakShellPoses(std::uintptr_t player, ReloadCartridges& rounds, std::uint64_t pair = 0);
unsigned PhysicalGrip(std::uintptr_t player, bool allowed, unsigned occupiedGrip, unsigned pickupFocus = 0);
// Invalidate scene-owned parts even if the engine recycled both object handles.
void MissionRestarted();
bool PhysicalReloadEnabled();
void SetPhysicalReload(bool enabled);
bool HoldingSpareMagazine(std::uintptr_t player, unsigned side);
bool ForegripAction(std::uintptr_t player, unsigned primary, NativeCameraMath::Vec3& point);
bool SeatedMagazineWrist(std::uintptr_t player, unsigned side, NativeCameraMath::CameraPose& output);
void SetReloadSound(NativeReloadAudio::PlayCue sound);
void Tick(std::uintptr_t player);
void InventoryInput(std::uintptr_t player, bool blocked);
Stats Snapshot();
// Copies durable diagnostic events in FIFO order; file IO belongs to the
// worker, never the native firing/collision thread. Bounded to256 events;
// overflow evicts the oldest event and increments Stats.traceEventsDropped.
bool PopTraceEvent(TraceEvent& output);
// Game camera/render thread only. Reads current equipped-item references and
// the checked native muzzle-transform getter, using one tracking/rig snapshot.
// Does not retarget/fire a weapon. Rays are directions, not collision hits.
// Shared paired-pistol left models retain only a fresh already-published left
// muzzle until their second native root is verified. Missing tracking, menus,
// unequipped hands or stale samples return no ray.
bool SnapshotTargets(AimFrame& output);
} // namespace NativeWeapon
