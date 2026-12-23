// Exercises the actual NativeGrip::Constrain path on private H2-layout memory.
// Foreground queries are isolated stubs; no windows or game inputs are changed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
namespace Fixture {
bool foreground = true;
HWND Foreground() {
    return reinterpret_cast<HWND>(1);
}
DWORD WindowProcess(HWND, DWORD* process) {
    *process = foreground ? GetCurrentProcessId() : 0;
    return 1;
}
} // namespace Fixture
#define GetForegroundWindow Fixture::Foreground
#define GetWindowThreadProcessId Fixture::WindowProcess
#include "game/interaction/native_grip.cpp"
#include "game/interaction/native_scope_math.hpp"
#include "game/player/native_camera.hpp"
#include "game/player/h2_native_aim_pose.hpp"
#undef GetForegroundWindow
#undef GetWindowThreadProcessId
#include <cstdio>
#include <cstdlib>

namespace Fixture {
unsigned checks = 0;
std::uintptr_t player = 0, item = 0, type = 0;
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
    return ref == 10 ? item : ref == 20 ? type : 0;
}
bool Same(const CameraPose& a, const CameraPose& b) {
    return !std::memcmp(&a, &b, sizeof a);
}
bool Near(Vec3 a, Vec3 b) {
    const auto delta = Subtract(a, b);
    return Dot(delta, delta) < 1e-6f;
}
} // namespace Fixture
namespace NativeOptic {
Mode Current(std::uintptr_t) {
    return Mode::None;
}
} // namespace NativeOptic
namespace NativeWeapon {
bool ForegripAction(std::uintptr_t, unsigned, Vec3&) {
    return false;
}
} // namespace NativeWeapon
namespace NativeHands {
Hands::TrackingFrame liveTracking{};
bool GetVisualTargets(VisualTargets&) {
    return false;
}
bool ReadTracking(Hands::TrackingFrame& out) {
    out = liveTracking;
    return out.present;
}
} // namespace NativeHands
namespace NativeWeaponScale {
float AppliedFactor(std::uintptr_t) {
    return 1.f;
}
bool Marker(std::uintptr_t, Vec3&) {
    return false;
}
} // namespace NativeWeaponScale
namespace NativeCamera {
Frame CurrentFrame() {
    return {};
}
long InputContext() {
    return VRIPC::kInputGame;
}
Stats Snapshot() {
    Stats out;
    out.player = Fixture::player;
    return out;
}
} // namespace NativeCamera
namespace H2NativeAimPose {
bool GetNativeClavicles(std::uintptr_t, const H2Skeleton::Metadata&, std::uint64_t, CameraPose (&)[2],
                        bool* corrected) {
    if (corrected)
        *corrected = false;
    return false;
}
} // namespace H2NativeAimPose

int main() {
    using namespace Fixture;
    const auto memory = VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    Check(memory != nullptr, "private engine layout allocation");
    image = reinterpret_cast<std::uintptr_t>(memory);
    player = image + 0x10000;
    item = image + 0x14000;
    type = image + 0x18000;
    const auto metadata = image + 0x1c000, typeTable = image + 0x20000, text = image + 0x24000,
               engine = image + 0x28000, db = image + 0x2c000;
    Put(image + 0x2a8c64, engine);
    Put(engine + 0x98, db);
    *reinterpret_cast<unsigned char*>(image + 0x24330) = 0xe9;
    Put(image + 0x24331,
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&Fixture::Resolve) - (image + 0x24335)));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(image + 0x24330), 5);
    Put(item + 0xC, metadata);
    Put(metadata + 0x23, 0x1007d2u);
    Put(item + 0x60, 20u);
    Put(type, typeTable);
    Put(typeTable + 0x2e4, image + 0x73470);
    Put(type + 0x5c, 2u);
    Put(type + 4, text);
    for (unsigned side = 0; side < 2; ++side) {
        const auto hand = player + (side ? 0x374u : 0x30cu);
        Put(hand, image + 0x24adec);
        Put(hand + 0x56, side ? 21u : 17u);
        Put(hand + 0x51, side ? 10u : 0u);
        Put(hand + 0x55, std::uint8_t(side ? 1 : 0));
    }
    H2Skeleton::Metadata skeleton;
    skeleton.count = 7;
    const char* names[] = {"GROUND",          "LEFT_UPPER_ARM", "LEFT_FOREARM", "LEFT_HAND",
                           "RIGHT_UPPER_ARM", "RIGHT_FOREARM",  "RIGHT_HAND"};
    for (unsigned i = 0; i < 7; ++i)
        std::strcpy(skeleton.definition[i].name, names[i]);
    const CameraPose root{{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {}};
    NativeRigMath::Bone authored[7];
    authored[6] = {{{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {10, 140, 30}};
    authored[3] = {{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {10, 140, 60}};
    authored[1].position = {-15, 160, 0};
    authored[2].position = {-20, 140, 35};
    authored[4].position = {15, 160, 0};
    authored[5].position = {25, 140, 15};
    for (const char* name : {"SmgMP5SD6", "RifleAKSU"}) {
        std::memset(reinterpret_cast<void*>(text), 0, 64);
        std::memcpy(reinterpret_cast<void*>(text), name, std::strlen(name));
        NativeGrip::Configure(true, 100);
        NativeHands::VisualTargets targets;
        targets.player = player;
        targets.active[0] = targets.active[1] = true;
        targets.pose[1] = {authored[6].basis, authored[6].position};
        targets.pose[0] = {{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {18, 145, 66}};
        targets.grip[0] = 0;
        NativeGrip::Constrain(player, root, skeleton, authored, targets);
        Check(supportValid && !NativeGrip::Snapshot().support,
              "actual native animation establishes the bounded long-gun capture region");
        const auto physical = targets;
        const auto authoredAnchor = supportPose;
        targets.grip[0] = 1;
        NativeGrip::Constrain(player, root, skeleton, authored, targets);
        Check(NativeGrip::Snapshot().support &&
                  Near(targets.pose[0].position,
                       Add(targets.pose[1].position,
                           NativeTwoHandMath::Transform(targets.pose[1].basis, authoredAnchor.position))),
              "actual MP5/AK capture places the support wrist on the original authored weapon socket");
        Check(Same(support.capturedSupport, authoredAnchor),
              "actual capture cannot turn an off-mesh physical hand into a permanent air grip");
        const auto contact = support.capturedSupport;
        targets.pose[0].position = Add(targets.pose[0].position, {7, 0, 3});
        const auto movedPhysical = targets;
        NativeGrip::Constrain(player, root, skeleton, authored, targets);
        const auto held = Subtract(targets.pose[0].position, targets.pose[1].position);
        const auto desired = Subtract(movedPhysical.pose[0].position, movedPhysical.pose[1].position);
        Check(NativeGrip::Snapshot().support &&
                  Near(Scale(held, 1 / std::sqrt(Dot(held, held))),
                       Scale(desired, 1 / std::sqrt(Dot(desired, desired)))) &&
                  std::fabs(std::sqrt(Dot(held, held)) - std::sqrt(Dot(contact.position, contact.position))) <
                      .001f,
              "held native grip follows the two physical controllers and retains the captured contact "
              "distance");
        authored[3].position = Add(authored[3].position, {2, 1, 3});
        targets = movedPhysical;
        NativeGrip::Constrain(player, root, skeleton, authored, targets);
        CameraPose refreshed;
        const auto nativeSocket = NativeRigMath::ToModel({authored[6].basis, authored[6].position},
                                                         {authored[3].basis, authored[3].position});
        Check(NativeGrip::Snapshot().support && NativeGrip::SupportSocket(player, refreshed) &&
                  Same(refreshed, nativeSocket) && Same(support.capturedSupport, nativeSocket) &&
                  !Same(refreshed, contact),
              "actual Constrain refreshes held native animation contact and publishes the fresh socket to "
              "the rig");
        Check(Near(targets.pose[0].position,
                   Add(targets.pose[1].position,
                       NativeTwoHandMath::Transform(targets.pose[1].basis, refreshed.position))),
              "held support target follows the new native contact instead of the original equip pose");
        targets = movedPhysical;
        targets.grip[0] = 0;
        const auto released = targets;
        NativeGrip::Constrain(player, root, skeleton, authored, targets);
        Check(!NativeGrip::Snapshot().support && Same(targets.pose[0], released.pose[0]) &&
                  Same(targets.pose[1], released.pose[1]),
              "actual grip release restores independent physical wrists immediately");
        targets = physical;
        targets.grip[0] = 0;
        NativeGrip::Constrain(player, root, skeleton, authored, targets);
        targets.grip[0] = 1;
        targets.pose[0].position = {55, 140, 60};
        const auto remote = targets;
        NativeGrip::Constrain(player, root, skeleton, authored, targets);
        Check(!NativeGrip::Snapshot().support && Same(targets.pose[0], remote.pose[0]) &&
                  Same(targets.pose[1], remote.pose[1]),
              "a hand outside the authored capture region cannot grab a long gun remotely");
        NativeGrip::Suspend();
    }
    for (unsigned primary : {0u, 1u}) {
        const auto free = 1 - primary;
        std::memset(reinterpret_cast<void*>(text), 0, 64);
        Put(text, "RifleSniperDragunov");
        for (unsigned i = 0; i < 2; i++) {
            const auto hand = player + (i ? 0x374u : 0x30cu);
            Put(hand + 0x51, i == primary ? 10u : 0u);
            Put(hand + 0x55, std::uint8_t(i == primary));
        }
        NativeGrip::Configure(true, 100);
        Hands::TrackingFrame frame{};
        frame.present = frame.mounted = true;
        NativeHands::VisualTargets target;
        target.active[0] = target.active[1] = true;
        target.player = player;
        for (unsigned i = 0; i < 2; i++) {
            auto& raw = frame.hands[i];
            raw.inputValid = raw.pose.orientationValid = raw.pose.positionValid = true;
            raw.pose.tick = GetTickCount();
            raw.pose.rotation[0] = raw.pose.rotation[4] = raw.pose.rotation[8] = 1;
            raw.pose.position[1] = -.21f;
            raw.pose.position[2] = i == primary ? -.27f : -.67f;
            Check(NativeHandsMath::ControllerTarget({}, {}, {}, raw.pose.rotation,
                                                    {0, -.21f, raw.pose.position[2]}, {}, i, 100, 2,
                                                    target.pose[i]),
                  "both SVD controllers have a valid wrist");
            target.pose[i].position.y += 161;
        }
        auto neutral = target;
        NativeGrip::Constrain(player, root, skeleton, authored, neutral);
        target.grip[free] = frame.hands[free].grip = 1;
        NativeGrip::Constrain(player, root, skeleton, authored, target);
        bool supported = false, changed = false;
        float rows[9]{}, before[9]{};
        const auto readScope = [&] {
            return NativeGrip::ControllerRotation(player, item, frame, rows, before, &changed, true, primary,
                                                  &supported);
        };
        Check(readScope() && supported && NativeScopeMath::Orientation::Device(rows),
              "SVD supports either trigger hand in scope");
        const auto close = NativeScopeMath::RifleProximity(frame.hands[primary].pose.rotation, {}, rows,
                                                           {0, -.21f, -.27f}, supported);
        NativeScopeMath::Gesture entry;
        Check(entry.Tick(player, item, false, true, true, false, close, 100) ==
                      NativeScopeMath::Command::None &&
                  entry.Tick(player, item, false, true, true, false, close, 230) ==
                      NativeScopeMath::Command::Enter,
              "a shouldered SVD opens after the normal dwell");
        NativeGrip::Suspend();
        Check(NativeGrip::Snapshot().support,
              "switching away from the normal rig preserves the committed optical grip");
        NativeHands::liveTracking = frame;
        scopeGripTick = GetTickCount() - 875;
        NativeGrip::Suspend();
        Check(NativeGrip::Snapshot().support, "a long scope transition retains a physically held fore-end");
        const float x = rows[6];
        frame.hands[free].pose.position[0] = .11f;
        Check(readScope() && supported && std::fabs(rows[6] - x) > .10f,
              "both support hands steer the scoped barrel");
        frame.hands[free].grip = 0;
        Check(readScope() && !supported && changed && NativeScopeMath::Orientation::Device(before),
              "opening the support hand releases without breaking the sight");
    }
    Put(player + 0x374 + 0x51, 10u);
    Put(player + 0x374 + 0x55, std::uint8_t(1));
    Put(player + 0x30c + 0x51, 0u);
    Put(player + 0x30c + 0x55, std::uint8_t(0));
    Put(player, image + 0x258b60);
    for (const char* name :
         {"CloseCombatKitchenKnife", "CloseCombatKnifePentagon", "CloseCombatAxe", "CloseCombatSword",
          "CloseCombatGolfClub", "CloseCombatScalpel", "CloseCombatFiberWire", "CloseCombatChloroform"}) {
        std::memset(reinterpret_cast<void*>(text), 0, 64);
        std::memcpy(reinterpret_cast<void*>(text), name, std::strlen(name));
        for (unsigned side = 0; side < 2; ++side) {
            for (unsigned h = 0; h < 2; ++h) {
                const auto at = player + (h ? 0x374u : 0x30cu);
                Put(at + 0x51, h == side ? 10u : 0u);
                Put(at + 0x55, std::uint8_t(h == side));
            }
            Check(NativeGrip::IsMeleeOwned(player, side) && !NativeGrip::IsMeleeOwned(player, 1 - side),
                  "every original cold-weapon family selects its exact active hand for finger closure");
        }
    }
    for (const char* name : {"GunHardballer", "CloseCombat", "CloseCombatlower", "ItemBinoculars"}) {
        std::memset(reinterpret_cast<void*>(text), 0, 64);
        std::memcpy(reinterpret_cast<void*>(text), name, std::strlen(name));
        Check(!NativeGrip::IsMeleeOwned(player, 1),
              "firearms, tools and malformed names cannot request a melee grasp");
    }
    std::memset(reinterpret_cast<void*>(text), 0, 64);
    std::memcpy(reinterpret_cast<void*>(text), "CloseCombatKnifePentagon", 23);
    Put(metadata + 0x23, 0u);
    Check(!NativeGrip::IsMeleeOwned(player, 1), "name alone cannot authorize an unrelated item class");
    VirtualFree(memory, 0, MEM_RELEASE);
    std::printf("H2 actual native MP5/AK authored foregrip contact: %u checks PASS\n", checks);
}
