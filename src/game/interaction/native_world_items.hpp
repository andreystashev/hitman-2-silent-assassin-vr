#pragma once
#include <array>
#include <cstdint>
#include "game/player/native_camera_math.hpp"
namespace Hands {
struct TrackingFrame;
}

namespace NativeWorldItems {
using Log = void (*)(const char*);
bool Initialize(bool enabled, float unitsPerMetre, Log log, const wchar_t* releaseLogPath = nullptr);
void MissionRestarted(std::uintptr_t player);
std::uint32_t MissionGeneration();
void InventorySelection(std::uintptr_t player, unsigned gripMask);
bool UseWithHeldItem(std::uintptr_t player, std::uint32_t reference);
enum class InventoryEquip { Native, Equipped, Blocked };
InventoryEquip EquipFromInventory(std::uintptr_t player, std::uint32_t reference, unsigned side,
                                  std::uint32_t* wheelPrevious = nullptr);
bool StowInInventory(std::uintptr_t player, std::uint32_t reference, unsigned side);
bool ReturnWheelPreview(std::uintptr_t player, std::uint32_t reference, unsigned side);
bool PrepareWheelSlots(std::uintptr_t player);
std::uint32_t ShoulderRevision();
unsigned HolsterTarget(const Hands::TrackingFrame& frame, unsigned hand, unsigned previous,
                       std::uint32_t now);
bool CanStoreInHolster(std::uintptr_t player, std::uint32_t reference, unsigned hand);
void HolsterReady(unsigned slot);
bool StoreInHolster(std::uintptr_t player, std::uint32_t reference, unsigned hand, unsigned slot);
bool SplitInventoryPair(std::uintptr_t player, std::uint32_t reference, std::uint32_t& firstPistol);
bool LocalizedName(std::uintptr_t item, std::array<char, 64>& caption);
bool IsGripAction(std::uintptr_t player, const char* caption, std::size_t capacity);
struct PickupCaption {
    std::uintptr_t object = 0;
    NativeCameraMath::Vec3 position{};
    std::array<char, 64> name{};
};
bool FocusedPickup(std::uintptr_t player, unsigned side, PickupCaption& out);
bool IsDragAction(const char* caption, std::size_t capacity);
unsigned PreparePickupFocus(std::uintptr_t player, bool gameplay, unsigned occupiedGrip);
unsigned BodyGripMask();
unsigned SupplyGripMask();
unsigned HeldVisualPropMask();
struct HeldVisualProp {
    std::uintptr_t object = 0, player = 0;
    NativeCameraMath::Vec3 center{};
    float palmClearance = 0.f, units = 100.f;
    bool opaque = false, binocular = false;
};
bool ReadHeldVisualProp(unsigned side, HeldVisualProp& out);
std::uintptr_t HeldBodyActor(unsigned side);
void ObserveKnockout(std::uintptr_t actor, std::uint32_t reference);
void ObserveThrownImpact(std::uintptr_t object, std::uint32_t reference,
                         const NativeCameraMath::CameraPose& pose, std::uint32_t now);
bool IsNpc(std::uintptr_t actor);
bool NpcHasFirearm(std::uintptr_t actor);
std::uintptr_t ShotgunShellGeometry();
std::uintptr_t MachineGunAmmoGeometry();
bool CreateLooseRoundReserve(std::uintptr_t player, std::uintptr_t ammoTemplate, int rounds);
bool AlignBodyGripWrist(std::uintptr_t player, unsigned side, std::uint64_t pair,
                        NativeCameraMath::CameraPose& wrist);
struct BodyContactPoints {
    std::uintptr_t actor = 0;
    std::array<NativeCameraMath::Vec3, 16> points{};
    unsigned count = 0;
};
BodyContactPoints HeldBodyContactPoints(unsigned side);
bool ImpactBody(std::uintptr_t actor, NativeCameraMath::Vec3 point, NativeCameraMath::Vec3 direction,
                float speed);
// Game thread, before ordinary hand transfer. The return value reserves the
// corresponding grip edges for an accepted pickup or a held body limb.
unsigned Tick(std::uintptr_t player, bool gameplay, unsigned reservedGrip, bool actionsOpen,
              bool wheel = false);
void BeginOpticalGrips(std::uintptr_t player, const Hands::TrackingFrame& tracking);
unsigned ObserveOpticalGrips(std::uintptr_t player, const Hands::TrackingFrame& tracking, unsigned opticSide);
struct Stats {
    std::uint32_t holsters[2]{}, stored[2]{}, drawn[2]{}, released[2]{};
    float releaseMetresPerSecond[2]{};
    std::uint32_t draggedBodies[2]{}, draggedLimbs[2]{}, bodyGrabs[2]{}, bodyReleases[2]{};
    std::uint32_t boundaryExclusions = 0;
    bool indexedPickups = false;
    std::uint32_t indexedItems = 0, indexRebuilds = 0, pickupQueries = 0;
    std::uint64_t pickupQueryMicros = 0;
    bool inventoryListVerified = false;
    std::uint32_t directInventoryReads = 0, messageInventoryReads = 0;
};
Stats Snapshot();
} // namespace NativeWorldItems
