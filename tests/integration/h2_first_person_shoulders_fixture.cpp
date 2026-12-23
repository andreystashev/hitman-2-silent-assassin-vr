// Production cumulative-hook path on private fake H2 memory. No game is run.
#include "game/player/native_rig.cpp"

namespace NativeInventory {
bool HoldingFirearm(unsigned) {
    return false;
}
bool HeldGrip(unsigned, H2FirearmGrip::Model&, float&) {
    return false;
}
} // namespace NativeInventory
namespace NativeWeapon {
bool HoldingSpareMagazine(std::uintptr_t, unsigned) {
    return false;
}
bool SeatedMagazineWrist(std::uintptr_t, unsigned, NativeCameraMath::CameraPose&) {
    return false;
}
} // namespace NativeWeapon
namespace NativeMelee {
void ConstrainWrist(std::uintptr_t, unsigned, NativeCameraMath::Vec3, NativeCameraMath::CameraPose&) {
}
} // namespace NativeMelee
#include <cstdio>
#include <cstdlib>
#include <vector>
namespace Fixture {
unsigned checks = 0, nativeCalls = 0, trackingReads = 0;
bool ready = true, extra = false, revoke = false;
NativeCamera::Frame frame;
NativeCamera::Stats camera;
NativeHands::VisualTargets hands;
std::uintptr_t expectedModifier = 0, expectedPlayer = 0;
Bone* expectedBones = nullptr;
unsigned expectedPrimitive = 0;
std::uintptr_t npc = 0;
void* volatile nativeEntry = nullptr;
void* volatile hookEntry = nullptr;
void Check(bool v, const char* name) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t at, T value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
std::uintptr_t Address(std::vector<unsigned char>& v) {
    return reinterpret_cast<std::uintptr_t>(v.data());
}
void __fastcall Native(void* self, void*, Bone* bones, std::uint32_t primitive, void* owner) {
    Check(reinterpret_cast<std::uintptr_t>(self) == expectedModifier && bones == expectedBones &&
              primitive == expectedPrimitive && reinterpret_cast<std::uintptr_t>(owner) == expectedPlayer,
          "native receives exact thiscall arguments");
    ++nativeCalls;
    bones[6].position.z += 10;
    bones[11].position.z += 10;
    if (extra)
        bones[3].position.x += 1;
    if (revoke)
        ready = false;
}
__attribute__((naked)) void InvokeMisaligned(FinishBones, void*, Bone*, std::uint32_t, void*) {
    __asm__ __volatile__(
        "pushl %ebp\n\tmovl %esp,%ebp\n\tandl $-16,%esp\n\tsubl $8,%esp\n\t"
        "pushl 24(%ebp)\n\tpushl 20(%ebp)\n\tpushl 16(%ebp)\n\tmovl 12(%ebp),%ecx\n\tcall *8(%ebp)\n\t"
        "movl %ebp,%esp\n\tpopl %ebp\n\tret\n\t");
}
} // namespace Fixture
namespace NativeCamera {
Frame CurrentFrame() {
    return Fixture::frame;
}
Stats Snapshot() {
    return Fixture::camera;
}
std::uintptr_t GameplayPlayer() {
    return Fixture::camera.player;
}
long InputContext() {
    return VRIPC::kInputGame;
}
} // namespace NativeCamera
namespace NativeWorldItems {
bool IsNpc(std::uintptr_t actor) {
    return actor && actor == Fixture::npc;
}
} // namespace NativeWorldItems
namespace NativeHands {
bool GetVisualTargets(VisualTargets& out) {
    out = Fixture::hands;
    return ++Fixture::trackingReads <= 2;
}
} // namespace NativeHands
namespace NativeGrip {
bool IsPistolOwned(std::uintptr_t, unsigned) {
    return false;
}
bool IsFirearmOwned(std::uintptr_t, unsigned) {
    return false;
}
bool IsMeleeOwned(std::uintptr_t, unsigned) {
    return false;
}
bool IsScopedFirearmOwned(std::uintptr_t, unsigned) {
    return false;
}
float UnitsPerMetre() {
    return 100;
}
void Constrain(std::uintptr_t, const NativeCameraMath::CameraPose&, const H2Skeleton::Metadata&,
               const NativeRigMath::Bone*, NativeHands::VisualTargets&) {
}
bool SupportSocket(std::uintptr_t, NativeCameraMath::CameraPose&, unsigned*) {
    return false;
}
} // namespace NativeGrip
namespace H2NativeAimPose {
bool Install(bool, Log) {
    return false;
}
void ObserveBody(std::uintptr_t, const H2Skeleton::Metadata&, const NativeRigMath::Bone*,
                 const NativeCameraMath::CameraPose&) {
}
} // namespace H2NativeAimPose
namespace VRBridge {
bool Ready() {
    return Fixture::ready;
}
long RecenterAck() {
    return 14;
}
} // namespace VRBridge
int main(int argc, char** argv) {
    using namespace Fixture;
    if (argc == 3)
        for (unsigned gl = 0; gl < 2; ++gl) {
            const auto module = LoadLibraryExA(argv[gl + 1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
            Check(module != nullptr, "real renderer mapped privately without initialization");
            const auto finish =
                reinterpret_cast<std::uintptr_t>(module) +
                H2RendererProfile::Rva(H2RendererProfile::Identify(module), gl ? 0x1cbf0u : 0x1e9c0u);
            Check(VerifyShoulderShim(finish),
                  "real native first-person lookup indices, stores and 10-unit constant verified");
            Check(VerifyNpcHistory(reinterpret_cast<std::uintptr_t>(module),
                                   H2RendererProfile::Identify(module), gl != 0),
                  "real renderer stores transition history after cumulative bones");
            DWORD protect = 0;
            Check(VirtualProtect(reinterpret_cast<void*>(finish + 0x8b), 1, PAGE_EXECUTE_READWRITE,
                                 &protect) != FALSE,
                  "private signature made writable");
            auto* index = reinterpret_cast<unsigned char*>(finish + 0x8b);
            const auto old = *index;
            *index = 0x0f;
            Check(!VerifyShoulderShim(finish), "changed native target bone is rejected");
            *index = old;
            DWORD ignored = 0;
            VirtualProtect(index, 1, protect, &ignored);
            FreeLibrary(module);
        }
    std::vector<unsigned char> imageData(0x2b0000), playerData(0x2000), modifierData(0x300),
        systemData(0x2000), renderData(0x100), mainData(0x200), managerData(0x3000), resourceData(0x6000),
        baseData(0x100);
    image = Address(imageData);
    const auto player = Address(playerData), modifier = Address(modifierData), system = Address(systemData),
               render = Address(renderData), main = Address(mainData), manager = Address(managerData),
               resources = Address(resourceData), base = Address(baseData);
    std::array<Bone, H2Skeleton::MaximumBones> bones{}, authored{};
    Put(player, image + 0x258b60);
    Put(player + 8, base);
    Put(player + 0x6c, modifier);
    Put(player + 0x5c, std::uintptr_t(0x7000));
    Put(player + 0x11f0, 1u);
    Put(modifier + 9, 16u);
    Put(image + 0x2a8c64, system);
    Put(system + 0x18a0, render);
    Put(system + 0x170c, main);
    Put(render + 0x20, resources);
    Put(main + 0xb1, manager);
    Put(base + 0x68, 0x100u);
    Put(base + 0x5a, std::uint16_t(1));
    Put(manager + 0x2034, base);
    Put(manager + 0x2034 + 0x18, reinterpret_cast<std::uintptr_t>(bones.data()));
    Put(resources + 0x100 + 0x84, 16u);
    Put(resources + 0x100 + 0x98, 0x1000u);
    Put(resources + 0x100 + 0x9c, 0x2000u);
    Put(resources + 0x100 + 0x90, 0x3000u);
    const char* names[] = {"GROUND",      "PELVIS",         "SPINE",           "SPINE_1",       "NECK",
                           "HEAD",        "LEFT_CLAVICLE",  "LEFT_UPPER_ARM",  "LEFT_FOREARM",  "LEFT_HAND",
                           "LEFT_FINGER", "RIGHT_CLAVICLE", "RIGHT_UPPER_ARM", "RIGHT_FOREARM", "RIGHT_HAND",
                           "RIGHT_FINGER"};
    const unsigned parents[] = {0, 0, 1, 2, 3, 4, 4, 6, 7, 8, 9, 4, 11, 12, 13, 14};
    for (unsigned i = 0; i < 16; ++i) {
        H2Skeleton::Definition d{};
        d.parent = parents[i];
        std::strcpy(d.name, names[i]);
        Put(resources + 0x1000 + i * 48, d);
        bones[i].position = {float(i), float(i + 100), float(i) - 5.f};
    }
    Put(resources + 0x2000 + 0x0e, std::uint8_t(6));
    Put(resources + 0x2000 + 0x12, std::uint8_t(11));
    for (unsigned side = 0; side < 2; ++side) {
        const auto hand = player + (side ? 0x374u : 0x30cu);
        Put(hand, image + 0x24adec);
        Put(hand + 0x51, side ? 12u : 13u);
        Put(hand + 0x55, std::uint8_t(1));
        Put(hand + 0x56, side ? 21u : 17u);
    }
    frame.cameraApplied = true;
    frame.pair = 7;
    camera.player = player;
    hands.player = player;
    hands.stereoPair = 7;
    hands.active[0] = hands.active[1] = true;
    shoulderShimVerified = true;
    nativeEntry = reinterpret_cast<void*>(&Native);
    hookEntry = reinterpret_cast<void*>(&FinishHook);
    originalFinish = reinterpret_cast<FinishBones>(nativeEntry);
    const auto invoke = reinterpret_cast<FinishBones>(hookEntry);
    expectedModifier = modifier;
    expectedPlayer = player;
    expectedBones = bones.data();
    expectedPrimitive = 0x100;
    authored = bones;
    auto arm = [&]() {
        bones = authored;
        trackingReads = 0;
        ready = true;
        extra = revoke = false;
    };
    auto run = [&]() {
        const auto n = nativeCalls;
        invoke(reinterpret_cast<void*>(modifier), bones.data(), 0x100, reinterpret_cast<void*>(player));
        Check(nativeCalls == n + 1, "production wrapper calls native exactly once");
    };
    arm();
    run();
    Check(firstPersonShoulderFixes == 1 && !std::memcmp(authored.data(), bones.data(), sizeof bones),
          "production removes only the late native +10 clavicle offsets");
    const auto fixed = firstPersonShoulderFixes.load();
    arm();
    extra = true;
    run();
    Check(firstPersonShoulderFixes == fixed && bones[6].position.z == authored[6].position.z + 10 &&
              bones[3].position.x == authored[3].position.x + 1,
          "unexpected native pose output is kept intact");
    arm();
    revoke = true;
    run();
    Check(firstPersonShoulderFixes == fixed && bones[6].position.z == authored[6].position.z + 10,
          "VR revocation inside native call keeps native pose");
    arm();
    Put(player + 0x11e0, std::uint8_t(1));
    run();
    Check(firstPersonShoulderFixes == fixed && bones[6].position.z == authored[6].position.z + 10,
          "native action remains untouched");
    Put(player + 0x11e0, std::uint8_t(0));
    arm();
    hands.stereoPair++;
    run();
    Check(firstPersonShoulderFixes == fixed, "foreign stereo tracking cannot borrow a pose");
    hands.stereoPair--;
    arm();
    Put(resources + 0x2000 + 0x0e, std::uint8_t(7));
    run();
    Check(firstPersonShoulderFixes == fixed, "unexpected lookup bone cannot be modified");
    Put(resources + 0x2000 + 0x0e, std::uint8_t(6));
    arm();
    InvokeMisaligned(invoke, reinterpret_cast<void*>(modifier), bones.data(), 0x100,
                     reinterpret_cast<void*>(player));
    Check(firstPersonShoulderFixes == fixed + 1 && !std::memcmp(authored.data(), bones.data(), sizeof bones),
          "engine-like unaligned stack preserves exact corrected pose");
    alignas(16) unsigned char before[512]{}, after[512]{};
    arm();
    __asm__ __volatile__("fninit\n\tfld1\n\tfldpi\n\tfldl2e\n\tfxsave %0" : "=m"(before));
    run();
    __asm__ __volatile__("fxsave %0\n\tfninit" : "=m"(after));
    Check(before[0] == after[0] && before[1] == after[1] && before[4] == after[4] &&
              ((before[3] ^ after[3]) & 0x38) == 0,
          "x87 control word and stack depth preserved");
    for (unsigned i = 0; i < 3; ++i) {
        bool same = true;
        const volatile unsigned char* a = before + 32 + i * 16;
        const volatile unsigned char* b = after + 32 + i * 16;
        for (unsigned j = 0; j < 10; ++j)
            if (a[j] != b[j])
                same = false;
        Check(same, "live x87 stack value preserved");
    }
    std::vector<unsigned char> npcData(0x100);
    npc = Address(npcData);
    Put(npc + 8, base);
    Put(npc + 0x6c, modifier);
    npcHistoryVerified = true;
    bones = authored;
    const auto history = reinterpret_cast<std::uintptr_t>(bones.data() + 16);
    H2StereoFrameClock::current = {9, H2StereoFrameClock::Eye::Left};
    SynchronizeNpcPose(npc, modifier, bones.data(), 0x100);
    // The resource handle differs by 64, giving both meshes the same bucket.
    Put(resources + 0x140 + 0x84, 16u);
    Put(history, 77u);
    SynchronizeNpcPose(npc, modifier, bones.data(), 0x140);
    H2StereoFrameClock::current.eye = H2StereoFrameClock::Eye::Right;
    bones[3].position.x += 5.f;
    Put(history, 125u);
    SynchronizeNpcPose(npc, modifier, bones.data(), 0x100);
    Check(!std::memcmp(authored.data(), bones.data(), sizeof bones),
          "right eye restores pose and the first evaluation's blend history");
    SynchronizeNpcPose(npc, modifier, bones.data(), 0x140);
    unsigned blend = 0;
    Read(history, blend);
    Check(blend == 77, "same-pair cache collision retains the other animation sample");
    H2StereoFrameClock::current.pair++;
    bones[3].position.x += 5.f;
    Put(history, 32u);
    SynchronizeNpcPose(npc, modifier, bones.data(), 0x100);
    Read(history, blend);
    Check(bones[3].position.x == authored[3].position.x + 5.f && blend == 32,
          "another update cannot reuse the NPC pose or history");
    H2StereoFrameClock::current = {9, H2StereoFrameClock::Eye::Right};
    Put(manager + 0x2034 + 0x18, std::uintptr_t(0));
    SynchronizeNpcPose(npc, modifier, bones.data(), 0x100);
    Read(history, blend);
    Check(blend == 32, "a cache slot reassigned by the renderer cannot reuse the NPC history");
    Put(manager + 0x2034 + 0x18, reinterpret_cast<std::uintptr_t>(bones.data()));
    H2StereoFrameClock::current = {9, H2StereoFrameClock::Eye::Right};
    Put(npc + 8, base + 4);
    SynchronizeNpcPose(npc, modifier, bones.data(), 0x100);
    Check(bones[3].position.x == authored[3].position.x + 5.f,
          "replacement geometry cannot reuse the NPC pose");
    std::printf("H2 production cumulative shoulder hook: %u checks PASS\n", checks);
}
