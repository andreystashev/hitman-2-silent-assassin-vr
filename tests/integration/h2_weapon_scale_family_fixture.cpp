// Exercises the production family gate, owned draw path and applied-scale
// lease on private memory. No game, renderer or headset is started.
#include "game/interaction/native_weapon_scale.cpp"
namespace NativeVisibility {
bool SelectCartridgeDraw(std::uintptr_t, std::uintptr_t) {
    return false;
}
void MarkMagazineDraw() {
}
void MarkOpaqueAmmoDraw(std::uintptr_t) {
}
} // namespace NativeVisibility
namespace NativeWorldItems {
unsigned SupplyGripMask() {
    return 0;
}
unsigned HeldVisualPropMask() {
    return 0;
}
bool ReadHeldVisualProp(unsigned, HeldVisualProp&) {
    return false;
}
} // namespace NativeWorldItems
namespace NativeHands {
bool GetVisualTargets(VisualTargets&) {
    return false;
}
} // namespace NativeHands
#include "game/interaction/native_grip.hpp"
#include <cstdio>
#include <cstdlib>

namespace Fixture {
unsigned checks = 0, hookCreates = 0;
std::uintptr_t player = 0, item = 0, type = 0, markerEntity = 0, muzzleEntity = 0;
bool ready = true, rigActive = false;
bool melee = false, foregripActive = false;
std::uintptr_t movingPart = 0;
NativeWeapon::PhysicalPart motion;
NativeCamera::Frame frame;
NativeRig::VisualFrame gripRig;
NativeCameraMath::CameraPose nativeRootPose;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
std::uintptr_t __fastcall Resolve(void*, void*, std::uint32_t ref) {
    return ref == 10 ? item : ref == 20 ? markerEntity : ref == 30 ? type : ref == 40 ? muzzleEntity : 0;
}
void __thiscall Held(void*, NativeCameraMath::Basis* basis, NativeCameraMath::Vec3* position) {
    *basis = nativeRootPose.basis;
    *position = nativeRootPose.position;
}
void Jump(std::uintptr_t at, void* target) {
    *reinterpret_cast<unsigned char*>(at) = 0xE9;
    Put(at + 1, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(target) - at - 5));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 5);
}
bool Near(float a, float b) {
    return std::fabs(a - b) < .0002f;
}
} // namespace Fixture
namespace NativeCamera {
long InputContext() {
    return VRIPC::kInputGame;
}
Stats Snapshot() {
    Stats s;
    s.player = Fixture::player;
    return s;
}
Frame CurrentFrame() {
    return Fixture::frame;
}
} // namespace NativeCamera
namespace NativeInventory {
bool Active() {
    return false;
}
} // namespace NativeInventory
namespace NativeRig {
bool VisualSnapshot(VisualFrame& out) {
    out = Fixture::gripRig;
    return Fixture::rigActive;
}
} // namespace NativeRig
namespace NativeGrip {
float UnitsPerMetre() {
    return 100.f;
}
bool SupportSocket(std::uintptr_t, NativeCameraMath::CameraPose&, unsigned* primary) {
    if (primary)
        *primary = 0;
    return Fixture::foregripActive;
}
bool IsMeleeOwned(std::uintptr_t, unsigned) {
    return Fixture::melee;
}
} // namespace NativeGrip
namespace NativeWeapon {
bool PhysicalPartsActive() {
    return Fixture::movingPart != 0;
}
bool PhysicalPartPose(std::uintptr_t item, std::uintptr_t entity, PhysicalPart& output) {
    if (item != Fixture::item || !Fixture::movingPart || entity != Fixture::movingPart)
        return false;
    output = Fixture::motion;
    return true;
}
} // namespace NativeWeapon
namespace VRBridge {
bool Ready() {
    return Fixture::ready;
}
LONG RecenterAck() {
    return 7;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) {
    ++Fixture::hookCreates;
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}

int main() {
    using namespace Fixture;
    Check(NativeWeaponScale::Install(1.f, false, nullptr) && !NativeWeaponScale::Snapshot().installed &&
              !H2WeaponScalePolicy::CustomAdjustments && NativeWeaponScale::Factor() == 1.f &&
              hookCreates == 0 && originalSetter == nullptr && image == 0,
          "stock scale remains available without a renderer module or an installed grip hook");
    Vec3 noMarker{1, 2, 3};
    Check(!NativeWeaponScale::Marker(1, noMarker) && noMarker.x == 1 && noMarker.y == 2 && noMarker.z == 3 &&
              NativeWeaponScale::AppliedFactor(1) == 1.f,
          "stock bypass never reads a weapon pivot or changes muzzle/foregrip scale");
    const auto memory = VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    Check(memory != nullptr, "private engine layout allocation");
    image = reinterpret_cast<std::uintptr_t>(memory);
    player = image + 0x10000;
    item = image + 0x14000;
    type = image + 0x18000;
    markerEntity = image + 0x1C000;
    const auto itemTable = image + 0x20000, metadata = image + 0x24000, text = image + 0x28000;
    const auto root = image + 0x30000, child = image + 0x31000, childEntity = image + 0x32000,
               marker = image + 0x33000;
    const auto scene = image + 0x40000, sceneTable = image + 0x41000, manager = image + 0x44000;
    const auto system = image + 0x50000, db = image + 0x52000;
    renderer = image + 0x80000;
    installed = true;
    factor = 1.1f;
    glBackend = false;
    H2WeaponScalePolicy::CustomAdjustments = true;
    rendererBuild = H2RendererProfile::Build::GogD3D;
    Put(image + 0x2A8C64, system);
    Put(system + 0x98, db);
    Put(db + 4, db);
    Jump(image + 0x24330, reinterpret_cast<void*>(&Fixture::Resolve));
    Put(system + 0x170C, scene);
    Put(scene, sceneTable);
    Put(scene + 0xB1, manager);
    Put(sceneTable + 0x120, renderer + 0x3500);
    Put(player, image + 0x258B60);
    Put(player + 0x11F0, 1u);
    const auto hand = player + 0x374;
    Put(hand, std::uint32_t(image + 0x24ADEC));
    Put(hand + 0x56, 21u);
    Put(hand + 0x55, std::uint8_t(1));
    Put(hand + 0x51, 10u);
    Put(item, itemTable);
    Put(item + 8, root);
    Put(item + 0xC, metadata);
    Put(metadata + 0x23, 0x1007D2u);
    Put(item + 0x60, 30u);
    Put(type + 4, text);
    Put(item + 0x68, 20u);
    Put(itemTable + 0x240, image + 0x410E0);
    Put(itemTable + 0x2B8, image + 0x74350);
    Put(markerEntity + 8, marker);
    Put(marker + 0x54, markerEntity);
    CameraPose markerPose;
    markerPose.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    markerPose.position = {2, 4, 6};
    Put(marker, markerPose);
    CameraPose rootPose = markerPose;
    rootPose.position = {10, 20, 30};
    Put(root, rootPose);
    Put(root + 0x54, item);
    Put(root + 0x5A, std::uint16_t(1));
    Put(root + 0x68, 1000u);
    CameraPose childPose = markerPose;
    childPose.position = {3, 0, 5};
    Put(child, childPose);
    Put(child + 0x50, root);
    Put(child + 0x54, childEntity);
    Put(child + 0x5A, std::uint16_t(2));
    Put(child + 0x68, 1001u);
    Put(item + 0x50, child);
    Put(childEntity, itemTable);
    Put(childEntity + 8, child);
    Put(manager + 0x1FF8 + 0x3C, root);
    Put(manager + 0x1FF8 + 2 * 0x3C, child);
    frame.cameraApplied = true;
    frame.pair = 1;
    frame.eye = 0;
    std::array<unsigned char, 0x60> drawBytes{};
    const auto draw = reinterpret_cast<std::uintptr_t>(drawBytes.data());
    const auto setName = [&](const char* name) {
        std::memset(reinterpret_cast<void*>(text), 0, 64);
        std::memcpy(reinterpret_cast<void*>(text), name, std::strlen(name));
        ++frame.pair;
    };
    bool syncRigPair = true;
    const auto transform = [&](unsigned id, const CameraPose& source) {
        if (syncRigPair)
            gripRig.stereoPair = frame.pair;
        Put(draw, source);
        Put(draw + 0x44, static_cast<std::uint16_t>(id));
        Put(draw + 0x40, id == 1 ? 1000u : 1001u);
        std::uint32_t args[] = {static_cast<std::uint32_t>(draw), static_cast<std::uint32_t>(draw + 0x24)};
        PreArguments(draw, scene, sceneTable, args);
        return args[0] != draw;
    };
    setName("GunHardballer");
    factor = 1.f;
    Check(
        !transform(1, rootPose) && !pending.valid && NativeWeaponScale::AppliedFactor(item) == 1.f,
        "stock pistol leaves actual draw arguments unchanged even with a prior initialized scale subsystem");
    CameraPose stockPose;
    std::memcpy(&stockPose, drawBytes.data(), sizeof stockPose);
    Check(!std::memcmp(&stockPose, &rootPose, sizeof stockPose),
          "stock pistol pose remains byte-identical to the native draw");
    factor = 1.1f;
    Check(Near(ItemFactor(item), 1.1f), "pistol template opts into 110 percent");
    Check(transform(1, rootPose) && pending.valid && Near(pending.pose.basis.right.x, 1.1f),
          "owned pistol body receives 110 percent in actual draw path");
    const auto savedRoot = rootPose;
    Check(!std::memcmp(reinterpret_cast<void*>(root), &savedRoot, sizeof savedRoot),
          "original shared item transform is untouched");
    H2WeaponScalePost();
    Check(Near(NativeWeaponScale::AppliedFactor(item), 1.1f),
          "pistol muzzle uses the exact scale that was rendered");
    const auto acknowledged = leases;
    Lease leftLease = leases[1], rightLease = leases[1];
    leftLease.hand = 0;
    leftLease.item = 0x123;
    rightLease.hand = 1;
    rightLease.item = 0x124;
    Publish(leftLease);
    Publish(rightLease);
    Check(leases[0].item == leftLease.item && leases[1].item == rightLease.item,
          "both physical hands retain their own current draw acknowledgement");
    leftLease.item = 0x125;
    rightLease.item = 0x126;
    Publish(leftLease);
    Publish(rightLease);
    Publish(leftLease);
    Check(leases[0].item == leftLease.item && leases[1].item == rightLease.item,
          "swapping both pistols cannot strand a stale first-item lease or overwrite the other hand");
    leases = acknowledged;
    CameraPose childDraw = rootPose;
    childDraw.position = Add(rootPose.position, childPose.position);
    Check(transform(2, childDraw) && pending.valid && Near(pending.pose.basis.right.x, 1.1f) &&
              Near(pending.lease.scale, 1.1f),
          "pistol slide/child receives same exact family scale");
    const auto pivot = Add(rootPose.position, markerPose.position);
    const auto originalPoint = childDraw.position;
    Vec3 expected;
    Check(H2WeaponScaleMath::ScalePoint(pivot, originalPoint, 1.1f, expected) &&
              Near(pending.pose.position.x, expected.x) && Near(pending.pose.position.y, expected.y) &&
              Near(pending.pose.position.z, expected.z),
          "pistol body and child share their native grip pivot");
    H2WeaponScalePost();
    const auto muzzle = image + 0x34000, partName = image + 0x2a000;
    muzzleEntity = image + 0x35000;
    Put(item + 0xab, 40u);
    Put(muzzleEntity + 8, muzzle);
    Put(muzzle + 0x54, muzzleEntity);
    Put(muzzle + 0x24, Vec3{2, 7, 32});
    Put(childEntity + 4, partName);
    const std::array<char, 24> partText{"Clip"};
    Put(partName, partText);
    Vec3 seat;
    Check(NativeWeaponScale::MagazineSeat(item, seat) && Near(seat.x, 3) && Near(seat.z, 5),
          "reload obtains the exact local position of the owned magazine");
    const auto geometryServer = image + 0x60000, resources = image + 0x68000;
    Put(system + 0x18a0, geometryServer);
    Put(geometryServer + 0x20, resources);
    Put(resources + 1001u + 0x18, 1001u - 0x3cu);
    Put(resources + 1001u - 0x3cu + 0x24, std::array<Vec3, 2>{{{1.4f, 5.f, 3.9f}, {-1.4f, -9.f, -2.9f}}});
    auto gripContact = seat;
    H2FirearmGrip::Fit fit;
    FitFromMagazine(child, childPose, rootPose.basis, 100, gripContact, fit);
    Check(
        Near(gripContact.y, -2.98f) && Near(gripContact.z, 5.5f) && Near(fit.halfWidth, .018f) &&
            Near(fit.front, .037f),
        "verified clip mesh bounds infer distinct grip contact without moving the mechanical magazine seat");
    nativeHeldRoot = &Fixture::Held;
    nativeRootPose = rootPose;
    gripRig.player = player;
    gripRig.tick = GetTickCount();
    gripRig.arm[1].active = gripRig.arm[1].holding = true;
    gripRig.arm[1].wrist = rootPose;
    rigActive = true;
    ++frame.pair;
    CameraPose triggerDraw = childDraw;
    triggerDraw.position.y -= .7f;
    triggerDraw.basis = {{0, 1, 0}, {0, 0, -1}, {1, 0, 0}};
    Check(transform(2, triggerDraw) && pending.valid && pending.lease.contacted,
          "an owned animated part uses the real held root");
    const auto& heldRoot = pending.lease.mounted;
    const auto expectedPart =
        Add(heldRoot.position, H2FirearmGrip::Transform(heldRoot.basis, Scale({3, -.7f, 5}, 1.1f)));
    Check(Near(pending.pose.position.y, expectedPart.y) && Near(pending.pose.position.z, expectedPart.z) &&
              Near(pending.pose.basis.forward.y, heldRoot.basis.up.y * 1.1f),
          "the rendered trigger delta is preserved across tracked grip and model sizing");
    H2WeaponScalePost();
    const std::array<char, 24> bodyText{"Hardballer"};
    Put(partName, bodyText);
    const CameraPose cameraRoot{markerPose.basis, {21, 74, 654}};
    CameraPose cameraBody = cameraRoot;
    cameraBody.position = Add(cameraRoot.position, childPose.position);
    ++frame.pair;
    Check(transform(2, cameraBody) && pending.lease.contacted,
          "first-person renderer root is recovered from the owned chassis");
    const auto desiredRoot = pending.lease.mounted;
    H2WeaponScalePost();
    Put(partName, partText);
    CameraPose cameraTrigger = triggerDraw;
    cameraTrigger.position = Add(cameraRoot.position, {3, -.7f, 5});
    Check(transform(2, cameraTrigger) && pending.lease.contacted,
          "animated part uses the same camera-space root as the chassis");
    Check(Near(pending.pose.position.y,
               cameraRoot.position.y + desiredRoot.position.y - rootPose.position.y - 1.1f * .7f) &&
              Near(pending.pose.basis.forward.y, desiredRoot.basis.up.y * 1.1f),
          "first-person correction preserves the evaluated trigger pose");
    auto poseWithPart = pending.pose;
    const auto& rootInView = frameCache.items[1];
    NativeWeapon::PhysicalPart released;
    released.mode = NativeWeapon::PhysicalPartMode::Placement;
    released.placement = {rootPose.basis, Add(rootPose.position, {10, -12, 3})};
    Check(PlacePhysicalPart(rootInView, true, released, childPose, poseWithPart) &&
              Near(poseWithPart.position.x, cameraRoot.position.x + 10) &&
              Near(poseWithPart.position.y, cameraRoot.position.y - 12) &&
              Near(poseWithPart.basis.right.x, 1.1f),
          "detached magazine world position projects into the held weapon view with one model scale");
    released.placement.basis.right = Scale(released.placement.basis.right, -1.f);
    Check(PlacePhysicalPart(rootInView, true, released, childPose, poseWithPart) &&
              Near(poseWithPart.basis.right.x, -1.1f),
          "a mirrored native magazine retains its authored reflection through the view transform");
    released.mode = NativeWeapon::PhysicalPartMode::Travel;
    released.offset = {2, -1, 0};
    Check(PlacePhysicalPart(rootInView, true, released, childPose, poseWithPart) &&
              Near(poseWithPart.position.x, cameraRoot.position.x + 12) &&
              Near(poseWithPart.position.y, cameraRoot.position.y - 13),
          "bolt displacement converts as a vector with no camera origin");
    released.mode = NativeWeapon::PhysicalPartMode::Hidden;
    Check(PlacePhysicalPart(rootInView, true, released, childPose, poseWithPart) &&
              poseWithPart.position.z < 0,
          "missing magazine clips behind the native view");
    H2WeaponScalePost();
    cameraBody.position.z += 5000;
    Check(transform(2, cameraBody) && !pending.lease.contacted, "distant secondary pass keeps its own space");
    H2WeaponScalePost();
    Check(leases[1].contacted, "secondary pass leaves the current primary grip acknowledgement in place");
    rigActive = false;
    for (const char* name : {"CloseCombatKnife", "CloseCombatKatana", "CloseCombatGolfClub", "SmgMP5SD6",
                             "RifleAKSU", "RifleM4", "ShotgunSpas12"}) {
        setName(name);
        Check(ItemFactor(item) == 1.f && !transform(1, rootPose) && !pending.valid,
              "cold weapon and long gun keep exact native draw");
        Check(NativeWeaponScale::AppliedFactor(item) == 1.f,
              "old pistol lease cannot enlarge a stock-family muzzle or foregrip");
    }
    CameraPose authoredSupport;
    authoredSupport.position = {25.2733f, 3.9324f, 7.5021f};
    CameraPose support;
    bool valid = false;
    const auto longGunFactor = NativeWeaponScale::AppliedFactor(item);
    Check(NativeGrip::UpdateAuthoredSupport(support, valid, authoredSupport, 100, false, longGunFactor) &&
              valid && !std::memcmp(&support, &authoredSupport, sizeof support),
          "stock long-gun foregrip retains measured authored socket instead of 150 percent air hold");
    NativeTwoHandMath::Gesture grip;
    NativeTwoHandMath::Sample sample;
    sample.player = player;
    sample.weapon = item;
    sample.allowed = true;
    sample.support = support;
    sample.supportValid = true;
    sample.hand[1].position = {10, 140, 30};
    sample.hand[0].position =
        Add(sample.hand[1].position, NativeTwoHandMath::Transform(sample.hand[1].basis, support.position));
    sample.grip = 0;
    grip.Tick({100, .30f, .20f, longGunFactor}, sample);
    sample.grip = 1;
    const auto held = grip.Tick({100, .30f, .20f, longGunFactor}, sample);
    Check(held.active && Near(held.hand[0].position.x, sample.hand[0].position.x) &&
              Near(held.hand[0].position.y, sample.hand[0].position.y) &&
              Near(held.hand[0].position.z, sample.hand[0].position.z),
          "capturing stock foregrip leaves the hand on authored weapon instead of pulling it away");
    setName("GunHardballer");
    Check(transform(1, rootPose), "pistol can draw again after family swap");
    H2WeaponScalePost();
    const auto leftHand = player + 0x30C;
    Put(leftHand, std::uint32_t(image + 0x24ADEC));
    Put(leftHand + 0x56, 17u);
    Put(leftHand + 0x51, 10u);
    Put(leftHand + 0x55, std::uint8_t(1));
    Put(hand + 0x55, std::uint8_t(0));
    ++frame.pair;
    Check(transform(1, rootPose), "transferred left pistol gets a current owned draw");
    H2WeaponScalePost();
    Check(Near(NativeWeaponScale::AppliedFactor(item), 1.1f),
          "left transfer uses its current physical hand acknowledgement");
    leases[0].tick = GetTickCount() - 251;
    Put(leftHand + 0x55, std::uint8_t(0));
    Put(hand + 0x55, std::uint8_t(1));
    ++frame.pair;
    Check(transform(1, rootPose), "transferred right pistol gets a new owned draw");
    H2WeaponScalePost();
    Check(Near(NativeWeaponScale::AppliedFactor(item), 1.1f),
          "stale old-left slot cannot hide a fresh right-hand muzzle scale");
    Put(hand + 0x55, std::uint8_t(0));
    Check(NativeWeaponScale::AppliedFactor(item) == 1.f, "holstering revokes an applied pistol lease");
    Put(hand + 0x55, std::uint8_t(1));
    H2WeaponScalePolicy::CustomAdjustments = false;
    rigActive = true;
    ++frame.pair;
    Check(NativeWeaponScale::Factor() == 1.f && NativeWeaponScale::ModelFactor(item) == 1.f &&
              NativeWeaponScale::AppliedFactor(item) == 1.f && !transform(1, rootPose),
          "the stock mode bypasses pistol scaling and held remount even with a non-stock preference and a "
          "tracked arm");
    CameraPose noMount;
    float noScale = 0;
    Check(!NativeWeaponScale::RenderedGrip(item, noMount, noScale),
          "an old adjusted lease cannot change the stock projectile origin");
    Check(!frameCache.includesRight && !frameCache.items[1].count,
          "ordinary stock right-hand draws skip the unused item graph");
    movingPart = childEntity;
    motion.mode = NativeWeapon::PhysicalPartMode::Placement;
    motion.placement = {rootPose.basis, Add(rootPose.position, {10, -12, 3})};
    Check(!transform(1, rootPose) && frameCache.includesRight && frameCache.items[1].count,
          "a late physical reload expands the same eye's cache without remounting the stock chassis");
    Check(transform(2, childDraw) && pending.lease.scale == 1.f && !pending.lease.contacted &&
              !std::memcmp(&pending.pose, &motion.placement, sizeof pending.pose),
          "the owned physical magazine still moves with its authored scale in stock mode");
    cameraBody.position = Add(cameraRoot.position, childPose.position);
    Put(partName, bodyText);
    ++frame.pair;
    movingPart = markerEntity;
    Check(!transform(2, cameraBody) && frameCache.items[1].haveViewRoot,
          "the native first-person chassis supplies only the reload view transform");
    Put(partName, partText);
    movingPart = childEntity;
    Check(transform(2, cameraTrigger) && !pending.lease.contacted &&
              Near(pending.pose.position.x, cameraRoot.position.x + 10) &&
              Near(pending.pose.position.y, cameraRoot.position.y - 12) &&
              Near(pending.pose.basis.right.x, 1.f),
          "the detached magazine remains visible in the stock first-person view");
    movingPart = 0;
    Put(hand + 0x55, std::uint8_t(0));
    Put(leftHand + 0x55, std::uint8_t(1));
    gripRig.arm[0] = gripRig.arm[1];
    gripRig.arm[0].wrist.position.z += 8.f;
    gripRig.tick = GetTickCount();
    ++frame.pair;
    Check(transform(1, rootPose) && pending.lease.leftStock && pending.lease.contacted &&
              Near(pending.pose.position.x, rootPose.position.x) &&
              std::fabs(pending.pose.position.y - rootPose.position.y) <= 2.601f &&
              !Near(pending.pose.position.z, rootPose.position.z) &&
              std::fabs(pending.pose.position.z - rootPose.position.z) <= 6.501f &&
              !std::memcmp(&pending.pose.basis, &rootPose.basis, sizeof(Basis)),
          "the stock left grip shifts the weapon only across the palm and keeps its scale and rotation");
    H2WeaponScalePost();
    Check(NativeWeaponScale::RenderedGrip(item, noMount, noScale) && Near(noScale, 1.f),
          "only the current stock left-hand correction is shared with held-weapon interaction");
    setName("RifleAKSU");
    foregripActive = true;
    ++frame.pair;
    Check(!NativeWeaponScale::RenderedGrip(item, noMount, noScale),
          "capturing the right support hand immediately retires a stale left one-hand mount");
    Check(!transform(1, rootPose) && !pending.valid,
          "a two-handed stock rifle keeps the same native root as the solved support wrist");
    frame.eye = 1;
    Check(!transform(1, rootPose) && !pending.valid, "the opposite eye keeps the same supported stock mount");
    frame.eye = 0;
    foregripActive = false;
    ++frame.pair;
    Check(transform(1, rootPose) && pending.lease.leftStock,
          "releasing the right support hand restores the one-handed left grip fit");
    H2WeaponScalePost();
    setName("GunHardballer");
    syncRigPair = false;
    ++frame.pair;
    gripRig.arm[0].wrist.position.z -= 14.f;
    Check(!transform(3, rootPose), "a world draw can prepare ownership before the tracked rig runs");
    Check(!transform(1, rootPose) && !pending.valid, "an owned draw cannot use the previous pair's wrist");
    gripRig.stereoPair = frame.pair;
    gripRig.arm[0].wrist.position.z += 14.f;
    Check(transform(1, rootPose) && pending.lease.leftStock && pending.lease.contacted,
          "the left eye fits to the current wrist after the late rig solve");
    const auto leftEyePose = pending.pose;
    H2WeaponScalePost();
    frame.eye = 1;
    Check(transform(1, rootPose) && pending.lease.contacted &&
              !std::memcmp(&pending.pose, &leftEyePose, sizeof leftEyePose),
          "both eyes submit the same fitted weapon pose from the same tracked wrist");
    Put(partName, bodyText);
    ++frame.pair;
    gripRig.stereoPair = frame.pair;
    frame.renderCamera = scene + 0x100;
    CameraPose mainBody = cameraBody;
    mainBody.position = {21, 20, 142};
    frame.eye = 0;
    Put(scene + 0x2f, frame.renderCamera);
    Check(transform(2, mainBody) && pending.lease.contacted,
          "the left projected view fits the owned chassis");
    const auto projectedLeft = pending.pose;
    frame.eye = 1;
    Put(scene + 0x2f, std::uintptr_t(0));
    cameraBody.position = Add(cameraRoot.position, childPose.position);
    Check(transform(2, cameraBody) && pending.lease.contacted,
          "the earlier right draw can initialize a secondary view root");
    Put(scene + 0x2f, frame.renderCamera);
    Check(transform(2, mainBody) && pending.lease.contacted &&
              !std::memcmp(&pending.pose, &projectedLeft, sizeof projectedLeft),
          "the right projected view recovers its own chassis root after the secondary draw");
    H2WeaponScalePost();
    melee = true;
    syncRigPair = true;
    frame.eye = 0;
    gripRig.arm[0].wrist = rootPose;
    struct Blade {
        const char* name;
        Vec3 wristMarker, handle;
    };
    const Blade knives[] = {{"CloseCombatKitchenKnife", {3.21f, 5.77f, -15.05f}, {-.14f, .52f, -14.2f}},
                            {"CloseCombatKnifePentagon", {1.83f, 7.07f, -11.97f}, {.13f, .09f, -9.46f}},
                            {"CloseCombatScalpel", {3.93f, 6.66f, 1.12f}, {.31f, -.32f, .01f}}};
    for (const auto& blade : knives) {
        setName(blade.name);
        markerPose.position = blade.wristMarker;
        Put(marker, markerPose);
        nativeRootPose.basis = {{.34202f, -.939693f, 0}, {-.939693f, -.34202f, 0}, {0, 0, 1}};
        if (!std::strcmp(blade.name, "CloseCombatScalpel"))
            nativeRootPose.basis = {{0, 0, 1}, {-.939693f, -.34202f, 0}, {-.34202f, .939693f, 0}};
        nativeRootPose.position =
            Subtract(rootPose.position, H2FirearmGrip::Transform(nativeRootPose.basis, blade.wristMarker));
        gripRig.tick = GetTickCount();
        Check(transform(1, nativeRootPose) && pending.lease.leftStock && pending.lease.contacted,
              "the owned left blade has a tracked mount");
        const auto center =
            Add(pending.pose.position, H2FirearmGrip::Transform(pending.pose.basis, blade.handle));
        const auto delta = Subtract(center, rootPose.position);
        Check(delta.x > 9.f && delta.x < 11.f && std::fabs(delta.y) < .2f && std::fabs(delta.z) < .2f &&
                  !std::memcmp(&nativeRootPose.basis, &pending.lease.mounted.basis, sizeof(Basis)),
              "the knife handle is inside the curled fingers and keeps the native blade rotation");
        H2WeaponScalePost();
    }
    Put(leftHand + 0x55, std::uint8_t(0));
    Put(hand + 0x55, std::uint8_t(1));
    ++frame.pair;
    Check(!transform(1, nativeRootPose),
          "passing a blade to the right hand clears the left handle correction");
    ready = false;
    Check(NativeWeaponScale::AppliedFactor(item) == 1.f, "lost VR context cannot leave a scaled muzzle");
    VirtualFree(memory, 0, MEM_RELEASE);
    std::printf("H2 weapon family draw and foregrip production fixture: %u checks PASS\n", checks);
}
