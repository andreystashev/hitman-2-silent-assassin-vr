// Runs the production rig Solve and separately linked production NativeGrip.
// A private native bone lookup also witnesses the attached weapon transform.
#include "game/player/native_rig.cpp"
#include "game/interaction/native_optic.hpp"
#include "game/interaction/native_weapon_scale.hpp"
#include "game/interaction/h2_foregrip_reach.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
extern "C" void H2ForegripFixtureImage(std::uintptr_t);
namespace Fixture {
unsigned checks = 0;
bool foreground = true;
std::uintptr_t player = 0, item = 0, type = 0, muzzle = 0;
NativeHands::VisualTargets targets;
NativeCamera::Frame frame;
NativeCamera::Stats camera;
bool nativeClaviclesAvailable = false, nativePoseCorrected = false;
CameraPose nativeClavicles[2]{};
void Check(bool value, const char* why) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
std::uintptr_t __fastcall Resolve(void*, void*, std::uint32_t ref) {
    return ref == 10 ? item : ref == 20 ? type : ref == 30 ? muzzle : 0;
}
bool Near(Vec3 a, Vec3 b) {
    const auto d = Subtract(a, b);
    return Dot(d, d) < .000001f;
}
bool Near(const CameraPose& a, const CameraPose& b) {
    return Near(a.position, b.position) && Near(a.basis.forward, b.basis.forward) &&
           Near(a.basis.up, b.basis.up) && Near(a.basis.right, b.basis.right);
}
CameraPose Pose(Vec3 position, float yaw = 0, float roll = 0) {
    const auto rotation = Multiply(Quat{0, std::sin(yaw * .5f), 0, std::cos(yaw * .5f)},
                                   Quat{0, 0, std::sin(roll * .5f), std::cos(roll * .5f)});
    return {{Rotate(rotation, {0, 0, 1}), Rotate(rotation, {0, 1, 0}), Rotate(rotation, {1, 0, 0})},
            position};
}
} // namespace Fixture
extern "C" HWND WINAPI H2ForegripForeground() {
    return reinterpret_cast<HWND>(1);
}
extern "C" DWORD WINAPI H2ForegripWindowProcess(HWND, DWORD* process) {
    *process = Fixture::foreground ? GetCurrentProcessId() : 0;
    return 1;
}
namespace NativeCamera {
Frame CurrentFrame() {
    return Fixture::frame;
}
Stats Snapshot() {
    return Fixture::camera;
}
std::uintptr_t GameplayPlayer() {
    return Fixture::player;
}
long InputContext() {
    return VRIPC::kInputGame;
}
} // namespace NativeCamera
namespace NativeWorldItems {
bool IsNpc(std::uintptr_t) {
    return false;
}
} // namespace NativeWorldItems
namespace NativeHands {
bool GetVisualTargets(VisualTargets& output) {
    output = Fixture::targets;
    return true;
}
bool ReadTracking(Hands::TrackingFrame&) {
    return false;
}
} // namespace NativeHands
namespace NativeOptic {
Mode Current(std::uintptr_t) {
    return Mode::None;
}
} // namespace NativeOptic
namespace NativeWeapon {
bool ForegripAction(std::uintptr_t, unsigned, Vec3&) {
    return false;
}
bool HoldingSpareMagazine(std::uintptr_t, unsigned) {
    return false;
}
bool SeatedMagazineWrist(std::uintptr_t, unsigned, CameraPose&) {
    return false;
}
} // namespace NativeWeapon
namespace NativeMelee {
void ConstrainWrist(std::uintptr_t, unsigned, Vec3, CameraPose&) {
}
} // namespace NativeMelee
namespace NativeWeaponScale {
float AppliedFactor(std::uintptr_t) {
    return 1.f;
}
bool Marker(std::uintptr_t, Vec3&) {
    return false;
}
bool HeldGrip(std::uintptr_t, unsigned, std::uint32_t, float, H2FirearmGrip::Model&, float&) {
    return false;
}
} // namespace NativeWeaponScale
namespace NativeInventory {
bool HoldingFirearm(unsigned) {
    return false;
}
bool HeldGrip(unsigned, H2FirearmGrip::Model&, float&) {
    return false;
}
} // namespace NativeInventory
namespace H2NativeAimPose {
bool Install(bool, Log) {
    return false;
}
void ObserveBody(std::uintptr_t, const H2Skeleton::Metadata&, const NativeRigMath::Bone*, const CameraPose&) {
}
bool GetNativeClavicles(std::uintptr_t who, const H2Skeleton::Metadata& metadata, std::uint64_t pair,
                        CameraPose (&output)[2], bool* corrected) {
    if (corrected)
        *corrected = Fixture::nativePoseCorrected;
    if (!Fixture::nativeClaviclesAvailable || who != Fixture::player || metadata.count != 16 ||
        pair != Fixture::frame.pair)
        return false;
    output[0] = Fixture::nativeClavicles[0];
    output[1] = Fixture::nativeClavicles[1];
    return true;
}
} // namespace H2NativeAimPose
namespace VRBridge {
bool Ready() {
    return true;
}
long RecenterAck() {
    return 1;
}
} // namespace VRBridge
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) {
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
    const auto allocation = VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    Check(allocation != nullptr, "private H2 image allocated");
    image = reinterpret_cast<std::uintptr_t>(allocation);
    H2ForegripFixtureImage(image);
    player = image + 0x10000;
    item = image + 0x14000;
    type = image + 0x18000;
    const auto typeInfo = image + 0x1c000, typeTable = image + 0x20000, text = image + 0x22000,
               system = image + 0x24000, db = image + 0x26000;
    const auto render = image + 0x28000, resources = image + 0x30000, base = image + 0x40000,
               modifier = image + 0x42000;
    Put(image + 0x2a8c64, system);
    Put(system + 0x98, db);
    Put(system + 0x18a0, render);
    Put(render + 0x20, resources);
    *reinterpret_cast<unsigned char*>(image + 0x24330) = 0xe9;
    Put(image + 0x24331,
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&Fixture::Resolve) - (image + 0x24335)));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(image + 0x24330), 5);
    Put(player, image + 0x258b60);
    Put(player + 8, base);
    Put(player + 0x6c, modifier);
    Put(player + 0x11f0, 1u);
    const CameraPose localRoot{{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {}};
    CameraPose root = localRoot;
    Put(base, root);
    Put(base + 0x68, 0x100u);
    Put(resources + 0x100 + 0x84, 7u);
    Put(resources + 0x100 + 0x98, 0x1000u);
    Put(resources + 0x100 + 0x9c, 0x2000u);
    Put(resources + 0x100 + 0x90, 0x3000u);
    const char* names[] = {"GROUND",          "LEFT_UPPER_ARM", "LEFT_FOREARM", "LEFT_HAND",
                           "RIGHT_UPPER_ARM", "RIGHT_FOREARM",  "RIGHT_HAND"};
    const unsigned parent[] = {0, 0, 1, 2, 0, 4, 5};
    for (unsigned i = 0; i < 7; ++i) {
        H2Skeleton::Definition definition{};
        definition.parent = parent[i];
        std::strcpy(definition.name, names[i]);
        Put(resources + 0x1000 + i * 48, definition);
    }
    Put(resources + 0x2000 + 0x15, std::uint8_t(6));
    Put(item + 0xc, typeInfo);
    Put(typeInfo + 0x23, 0x1007d2u);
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
    std::array<Bone, 7> authored{}, bones{};
    for (auto& bone : authored)
        bone.basis = localRoot.basis;
    authored[1].position = {-15, 150, 0};
    authored[2].position = {-20, 130, 30};
    authored[3].position = {0, 130, 50};
    authored[4].position = {15, 150, 0};
    authored[5].position = {25, 130, 15};
    authored[6].position = {0, 130, 20};
    authored[6].basis = {{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const auto socket = NativeRigMath::ToModel({authored[6].basis, authored[6].position},
                                               {authored[3].basis, authored[3].position});
    const auto run = [&]() {
        bones = authored;
        targets.tick = GetTickCount();
        Solve(modifier, bones.data(), 0x100, player);
    };
    const auto attachment = [&]() {
        // ZIKHAND's native bone id is resolved through the same outfit lookup
        // used by weapon attachment. Test the completed bone, never raw input.
        const auto id = *reinterpret_cast<std::uint32_t*>(player + 0x374 + 0x56);
        const auto wrist = *reinterpret_cast<std::uint8_t*>(resources + 0x2000 + id);
        return NativeRigMath::ToWorld({bones[wrist].basis, bones[wrist].position},
                                      {socket.basis, socket.position});
    };
    Put(text, "RifleAKSU");
    NativeGrip::Configure(true, 100);
    targets = {};
    targets.player = player;
    targets.active[0] = targets.active[1] = true;
    targets.pose[0] = {authored[3].basis, Add(authored[3].position, {4, 6, -5})};
    targets.pose[1] = {authored[6].basis, authored[6].position};
    targets.grip[0] = 0;
    run();
    targets.grip[0] = 1;
    run();
    NativeRig::VisualFrame stock;
    Check(NativeGrip::Snapshot().support && NativeRig::VisualSnapshot(stock) && stock.arm[1].holding &&
              Near(stock.arm[0].wrist.position, attachment().position),
          "stock mode attaches the support wrist to the rifle");
    Put(player + 0x374 + 0x51, 0u);
    Put(player + 0x374 + 0x55, std::uint8_t{0});
    Put(player + 0x30c + 0x51, 10u);
    Put(player + 0x30c + 0x55, std::uint8_t{1});
    NativeGrip::Configure(true, 100);
    targets.pose[0] = {{{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {-5, 130, 25}};
    targets.pose[1] = {{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {-5, 132, 54}};
    targets.grip[0] = 1;
    targets.grip[1] = 0;
    run();
    targets.grip[1] = 1;
    run();
    CameraPose leftSocket;
    unsigned primary = 1;
    Check(NativeGrip::SupportSocket(player, leftSocket, &primary) && primary == 0 &&
              Near(bones[6].position, NativeRigMath::ToWorld({bones[3].basis, bones[3].position},
                                                             {leftSocket.basis, leftSocket.position})
                                          .position),
          "right support wrist follows the attached left-hand weapon in stock mode");
    Put(player + 0x374 + 0x51, 10u);
    Put(player + 0x374 + 0x55, std::uint8_t{1});
    Put(player + 0x30c + 0x51, 0u);
    Put(player + 0x30c + 0x55, std::uint8_t{0});
    H2WeaponScalePolicy::CustomAdjustments = true;
    for (const char* weapon : {"SmgMP5SD6", "RifleAKSU"}) {
        std::memset(reinterpret_cast<void*>(text), 0, 64);
        std::memcpy(reinterpret_cast<void*>(text), weapon, std::strlen(weapon));
        for (const Vec3 origin : {Vec3{200, -40, 80}, Vec3{-5000, -800, -12000}, Vec3{50000, 0, -75000}}) {
            for (const float yaw : {0.f, .8f, -1.2f}) {
                root.basis = {
                    {std::sin(yaw), 0, std::cos(yaw)}, {0, 1, 0}, {std::cos(yaw), 0, -std::sin(yaw)}};
                root.position = origin;
                Put(base, root);
                for (const Vec3 request :
                     {Vec3{0, 130, 20}, Vec3{20, 150, 100}, Vec3{-50, 170, 60}, Vec3{50, 80, 90}}) {
                    NativeGrip::Configure(true, 100);
                    targets = {};
                    targets.player = player;
                    targets.active[0] = targets.active[1] = true;
                    targets.pose[1] = NativeRigMath::ToWorld(root, {authored[6].basis, request});
                    targets.pose[0] =
                        NativeRigMath::ToWorld(root, {authored[3].basis, Add(request, {6, 4, 35})});
                    targets.grip[0] = 0;
                    run();
                    targets.grip[0] = 1;
                    run();
                    if (!NativeGrip::Snapshot().support)
                        std::fprintf(stderr, "origin %.0f %.0f %.0f yaw %.2f request %.0f %.0f %.0f\n",
                                     origin.x, origin.y, origin.z, yaw, request.x, request.y, request.z);
                    Check(NativeGrip::Snapshot().support,
                          "production rig captures the actual native MP5/AK support");
                    NativeRig::VisualFrame rendered;
                    Check(NativeRig::VisualSnapshot(rendered) && rendered.arm[0].active &&
                              rendered.arm[1].active,
                          "both final solved arms are published");
                    const auto support = attachment();
                    Check(Near(bones[3].position, support.position),
                          "final visible left wrist lies on the weapon's FINAL right-bone attachment socket "
                          "after both IK clamps");
                    const auto worldSupport = NativeRigMath::ToWorld(root, {support.basis, support.position});
                    Check(Near(rendered.arm[0].wrist.position, worldSupport.position) &&
                              Near(rendered.arm[1].wrist.position,
                                   NativeRigMath::ToWorld(root, bones[6]).position),
                          "aim/rig witnesses match the exact bones used for attached weapon rendering");
                    const auto raw = NativeRigMath::Inverse(
                        root.basis, Subtract(targets.pose[0].position, targets.pose[1].position));
                    const auto held = Subtract(bones[3].position, bones[6].position);
                    Check(std::fabs(NativeArmMath::Length(held) - NativeArmMath::Length(socket.position)) <
                                  .001f &&
                              NativeArmMath::Length(Subtract(raw, held)) > 1,
                          "capture uses authored mesh contact distance instead of latching the off-mesh "
                          "physical hand");
                    if (request.z > 90)
                        Check(NativeArmMath::Length(Subtract(bones[6].position, request)) > 1,
                              "unreachable physical weapon wrist moves both attached contacts together");
                    targets.grip[0] = 0;
                    run();
                    Check(!NativeGrip::Snapshot().support,
                          "releasing support immediately restores independent native arm targets");
                }
            }
        }
    }
    NativeArmMath::Joints impossible[2] = {{{-100, 0, 0}, {-99, 0, 0}, {-98, 0, 0}},
                                           {{100, 0, 0}, {101, 0, 0}, {102, 0, 0}}};
    CameraPose noContact[2] = {{localRoot.basis, {0, 0, 30}}, {localRoot.basis, {0, 0, 0}}};
    const auto savedLeft = noContact[0], savedRight = noContact[1];
    Check(!H2ForegripReach::Constrain(impossible, noContact) &&
              !std::memcmp(&noContact[0], &savedLeft, sizeof(CameraPose)) &&
              !std::memcmp(&noContact[1], &savedRight, sizeof(CameraPose)),
          "impossible arm intersection refuses the rigid hold atomically instead of stretching a hand into "
          "air");
    impossible[0].elbow = impossible[0].shoulder;
    Check(!H2ForegripReach::Constrain(impossible, noContact),
          "invalid zero-length arm cannot authorize held weapon correction");
    NativeGrip::Configure(true, 100);
    targets.grip[0] = 0;
    authored[4].basis.right.x = std::numeric_limits<float>::quiet_NaN();
    run();
    targets.grip[0] = 1;
    run();
    NativeRig::VisualFrame failed;
    Check(!NativeRig::VisualSnapshot(failed),
          "a failed weapon-arm solve cannot publish a support wrist derived from the previous frame");
    Check(!std::memcmp(&bones[3], &authored[3], sizeof(Bone)),
          "failed weapon-arm IK leaves the native left arm untouched instead of following a stale weapon "
          "wrist");
    // D3D's body fix changes individual clavicle locals, while the weapon's
    // native hand relation still belongs to the original AIM animation. The
    // reference contact below comes from that original pose, independently of
    // the corrected pose consumed by the production rig.
    H2Skeleton::Metadata complete;
    complete.count = 16;
    const char* completeNames[] = {
        "GROUND",          "PELVIS",         "SPINE",        "SPINE_1",     "NECK",        "HEAD",
        "LEFT_CLAVICLE",   "LEFT_UPPER_ARM", "LEFT_FOREARM", "LEFT_HAND",   "LEFT_FINGER", "RIGHT_CLAVICLE",
        "RIGHT_UPPER_ARM", "RIGHT_FOREARM",  "RIGHT_HAND",   "RIGHT_FINGER"};
    const unsigned completeParents[] = {0, 0, 1, 2, 3, 4, 4, 6, 7, 8, 9, 4, 11, 12, 13, 14};
    Put(resources + 0x100 + 0x84, 16u);
    for (unsigned i = 0; i < 16; ++i) {
        complete.definition[i].parent = completeParents[i];
        std::strcpy(complete.definition[i].name, completeNames[i]);
        Put(resources + 0x1000 + i * 48, complete.definition[i]);
    }
    Put(resources + 0x2000 + 0x15, std::uint8_t(14));
    std::array<Bone, 16> original{}, bodyCorrected{}, completeBones{};
    for (auto& bone : original)
        bone.basis = localRoot.basis;
    original[1].position = {0, 80, 0};
    original[2].position = {0, 105, 0};
    original[3].position = {0, 130, 0};
    original[4].position = {0, 145, 0};
    original[5].position = {0, 168, 0};
    original[6].position = {-5, 145, 0};
    original[7].position = {-15, 145, 0};
    original[8].position = {-20, 130, 30};
    original[9].position = {0, 130, 50};
    original[11].position = {5, 145, 0};
    original[12].position = {15, 145, 0};
    original[13].position = {25, 130, 15};
    original[14].position = {0, 130, 20};
    original[14].basis = {{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    original[10] = original[9];
    original[10].position.z += 5;
    original[15] = original[14];
    original[15].position.z += 5;
    bodyCorrected = original;
    const CameraPose neck{original[4].basis, original[4].position};
    for (unsigned side = 0; side < 2; ++side) {
        const unsigned clavicle = side ? 11 : 6;
        const CameraPose nativeClavicle{original[clavicle].basis, original[clavicle].position};
        nativeClavicles[side] = NativeRigMath::ToModel(neck, nativeClavicle);
        const auto fixedLocal =
            Pose(side ? Vec3{3, 0, -4} : Vec3{-3, 0, 8}, side ? -.15f : .3f, side ? -.18f : .1f);
        const auto fixedClavicle = NativeRigMath::ToWorld(neck, {fixedLocal.basis, fixedLocal.position});
        for (unsigned i = clavicle; i < 16; ++i) {
            unsigned ancestor = i;
            while (ancestor > clavicle)
                ancestor = completeParents[ancestor];
            if (ancestor != clavicle)
                continue;
            const auto chain =
                NativeRigMath::ToModel(nativeClavicle, {original[i].basis, original[i].position});
            const auto transformed = NativeRigMath::ToWorld(fixedClavicle, {chain.basis, chain.position});
            bodyCorrected[i] = {transformed.basis, transformed.position};
        }
    }
    const auto originalSocket = NativeRigMath::ToModel({original[14].basis, original[14].position},
                                                       {original[9].basis, original[9].position});
    const auto wrongSocket = NativeRigMath::ToModel({bodyCorrected[14].basis, bodyCorrected[14].position},
                                                    {bodyCorrected[9].basis, bodyCorrected[9].position});
    Check(NativeArmMath::Length(Subtract(originalSocket.position, wrongSocket.position)) > 5,
          "individual D3D body corrections create a visible offset from the ORIGINAL weapon contact");
    root = Pose({200, -40, 80}, .8f);
    Put(base, root);
    frame.cameraApplied = true;
    frame.pair = 7;
    camera.player = player;
    const auto physicalTargets = [&]() {
        NativeHands::VisualTargets value;
        value.player = player;
        value.stereoPair = frame.pair;
        value.active[0] = value.active[1] = true;
        value.pose[1] = NativeRigMath::ToWorld(root, original[14]);
        value.pose[0] = NativeRigMath::ToWorld(root, {original[9].basis, {4, 132, 55}});
        return value;
    };
    const auto completeRun = [&](const std::array<Bone, 16>& source) {
        completeBones = source;
        targets.tick = GetTickCount();
        Solve(modifier, completeBones.data(), 0x100, player);
    };
    CameraPose glFinal[2];
    for (unsigned backend = 0; backend < 2; ++backend) {
        nativePoseCorrected = backend != 0;
        nativeClaviclesAvailable = backend != 0;
        const auto& source = backend ? bodyCorrected : original;
        NativeGrip::Configure(true, 100);
        targets = physicalTargets();
        targets.grip[0] = 0;
        completeRun(source);
        targets = physicalTargets();
        targets.grip[0] = 1;
        completeRun(source);
        Check(NativeGrip::Snapshot().support,
              "both uncorrected GL and corrected D3D capture the original native weapon socket");
        CameraPose appliedSocket;
        Check(NativeGrip::SupportSocket(player, appliedSocket) && Near(appliedSocket, originalSocket),
              "production SupportSocket matches ORIGINAL animation contact rather than corrected hand "
              "separation");
        const CameraPose finalWeapon{completeBones[14].basis, completeBones[14].position};
        const auto expectedContact =
            NativeRigMath::ToWorld(finalWeapon, {originalSocket.basis, originalSocket.position});
        Check(Near(CameraPose{completeBones[9].basis, completeBones[9].position}, expectedContact),
              "final solved D3D/GL support wrist lands on the ORIGINAL weapon attachment contact");
        for (unsigned i : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 11u})
            Check(!std::memcmp(&completeBones[i], &source[i], sizeof(Bone)),
                  "the actual rig preserves corrected torso/head/clavicle bones byte-for-byte");
        const CameraPose finalHands[2] = {{completeBones[9].basis, completeBones[9].position}, finalWeapon};
        if (!backend) {
            glFinal[0] = finalHands[0];
            glFinal[1] = finalHands[1];
        } else
            Check(Near(finalHands[0], glFinal[0]) && Near(finalHands[1], glFinal[1]),
                  "corrected D3D and uncorrected GL retain equivalent visible hand contacts");
    }
    nativePoseCorrected = true;
    nativeClaviclesAvailable = false;
    NativeGrip::Configure(true, 100);
    targets = physicalTargets();
    targets.grip[0] = 0;
    completeRun(bodyCorrected);
    targets = physicalTargets();
    targets.grip[0] = 1;
    completeRun(bodyCorrected);
    CameraPose fallback, expected;
    Check(NativeTwoHandMath::StockSupport("RifleAKSU", 1, 100, expected) &&
              NativeGrip::SupportSocket(player, fallback) && Near(fallback, expected) &&
              !Near(fallback, wrongSocket),
          "missing native animation selects the model grip, never the body-corrected wrist");
    nativeClaviclesAvailable = true;
    NativeGrip::Configure(true, 100);
    targets = physicalTargets();
    targets.grip[0] = 0;
    completeRun(bodyCorrected);
    targets = physicalTargets();
    targets.grip[0] = 1;
    completeRun(bodyCorrected);
    Check(NativeGrip::Snapshot().support, "valid native provenance permits capture again");
    nativeClaviclesAvailable = false;
    targets = physicalTargets();
    targets.grip[0] = 1;
    completeRun(bodyCorrected);
    CameraPose retainedSocket;
    Check(!NativeGrip::Snapshot().support ||
              (NativeGrip::SupportSocket(player, retainedSocket) && Near(retainedSocket, originalSocket)),
          "temporary raw-source loss either releases or retains the last verified ORIGINAL contact");

    H2WeaponScalePolicy::CustomAdjustments = false;
    NativeGrip::Configure(true, 100);
    muzzle = image + 0x45000;
    const auto weaponTable = image + 0x46000;
    Put(item, weaponTable);
    Put(item + 0xab, 30u);
    Put(muzzle + 8, base);
    Put(weaponTable + 0x304, image + 0x76fa0);
    Put(weaponTable + 0x338, image + 0x76f10);
    Put(text, "GunDesertEagle");
    Put(type + 0x5c, 1u);
    std::array<Bone, 31> open{};
    std::copy(original.begin(), original.end(), open.begin());
    std::strcpy(complete.definition[15].name, "SLEEVE");
    Put(resources + 0x1000 + 15 * sizeof(H2Skeleton::Definition), complete.definition[15]);
    for (unsigned finger = 0; finger < 5; ++finger)
        for (unsigned joint = 0; joint < 3; ++joint) {
            const unsigned index = 16 + 3 * finger + joint;
            H2Skeleton::Definition definition{};
            definition.parent = joint ? index - 1 : 14;
            std::snprintf(definition.name, sizeof definition.name, "RIGHT_FINGER_%u%s", finger,
                          joint == 0   ? ""
                          : joint == 1 ? "_1"
                                       : "_2");
            Put(resources + 0x1000 + index * sizeof definition, definition);
            const auto wrist = CameraPose{open[14].basis, open[14].position};
            open[index] = {wrist.basis, Add(wrist.position,
                                            NativeRigMath::Transform(
                                                wrist.basis, {4.f + 3.f * joint, 2.f * finger - 5.f, -2.f}))};
        }
    Put(resources + 0x100 + 0x84, static_cast<unsigned>(open.size()));
    targets = physicalTargets();
    targets.active[0] = false;
    targets.grip[1] = 1.f;
    targets.tick = GetTickCount();
    Check(NativeGrip::IsPistolOwned(player, 1), "fixture owns a stock right-hand pistol");
    const auto gripFrames = gripFingerFrames.load();
    Solve(modifier, open.data(), 0x100, player);
    H2Skeleton::Metadata gripMetadata;
    H2WeaponGripFingers::Cache observed;
    const auto readBoneMetadata = [](auto at, auto& value) { return Read(at, value); };
    Check(gripFingerFrames == gripFrames + 1 &&
              H2Skeleton::Load(image, player, readBoneMetadata, gripMetadata) &&
              H2WeaponGripFingers::Observe(observed, player, open.data(), gripMetadata, 100),
          "stock right-hand firearm curls an open idle pose into a valid grasp");
    VirtualFree(allocation, 0, MEM_RELEASE);
    std::printf("H2 production foregrip and final weapon attachment: %u checks PASS\n", checks);
}
