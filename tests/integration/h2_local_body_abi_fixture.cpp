// Runs the production wrapper against private memory and a native ABI stub.
// Optional renderer paths are mapped with DONT_RESOLVE_DLL_REFERENCES only.
#include "game/player/h2_native_aim_pose.cpp"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace Fixture {
unsigned checks = 0, calls = 0;
bool ready = true, tracking = true, firearm = true, revoke = false;
NativeCamera::Frame frame;
NativeCamera::Stats camera;
NativeHands::VisualTargets hands;
std::uintptr_t expectedModifier = 0, expectedPlayer = 0;
LocalRecord* expectedBones = nullptr;
unsigned expectedPrimitive = 0;
void* volatile nativeEntry = nullptr;
void* volatile hookEntry = nullptr;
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
void __fastcall Native(void* self, void*, LocalRecord* bones, std::uint32_t primitive, void* owner) {
    Check(reinterpret_cast<std::uintptr_t>(self) == expectedModifier && bones == expectedBones &&
              primitive == expectedPrimitive && reinterpret_cast<std::uintptr_t>(owner) == expectedPlayer,
          "thiscall native receives exact modifier, local pointer, primitive and owner");
    ++calls;
    for (unsigned i = 0; i < 16; ++i) {
        bones[i].rotation = {0, .3f, 0, .9539392f};
        bones[i].position.z += 11;
    }
    if (revoke)
        tracking = false;
}
std::uintptr_t Address(std::vector<unsigned char>& v) {
    return reinterpret_cast<std::uintptr_t>(v.data());
}
// Deliberately supplies an engine-like stack which is not 16-byte aligned.
__attribute__((naked)) void InvokeMisaligned(LocalConstraints, void*, LocalRecord*, std::uint32_t, void*,
                                             std::uintptr_t*) {
    __asm__ __volatile__(
        "pushl %ebp\n\tmovl %esp,%ebp\n\tandl $-16,%esp\n\tsubl $8,%esp\n\t"
        "movl 28(%ebp),%edx\n\tleal 1f,%eax\n\tmovl %eax,(%edx)\n\t"
        "pushl 24(%ebp)\n\tpushl 20(%ebp)\n\tpushl 16(%ebp)\n\tmovl 12(%ebp),%ecx\n\tcall *8(%ebp)\n\t"
        "1: movl %ebp,%esp\n\tpopl %ebp\n\tret\n\t");
}
} // namespace Fixture
namespace NativeCamera {
Frame CurrentFrame() {
    return Fixture::frame;
}
Stats Snapshot() {
    return Fixture::camera;
}
long InputContext() {
    return VRIPC::kInputGame;
}
} // namespace NativeCamera
namespace NativeHands {
bool GetVisualTargets(VisualTargets& out) {
    out = Fixture::hands;
    return Fixture::tracking;
}
} // namespace NativeHands
namespace NativeGrip {
bool IsLongGunOwned(std::uintptr_t) {
    return Fixture::firearm;
}
bool IsPistolOwned(std::uintptr_t, unsigned) {
    return false;
}
} // namespace NativeGrip
namespace VRBridge {
bool Ready() {
    return Fixture::ready;
}
long RecenterAck() {
    return 14;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return true;
}
} // namespace H2RendererBackend

int main(int argc, char** argv) {
    using namespace Fixture;
    if (argc == 3)
        for (unsigned gl = 0; gl < 2; ++gl) {
            const auto module = LoadLibraryExA(argv[gl + 1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
            Check(module != nullptr,
                  "real renderer mapped without resolving dependencies or initializing it");
            std::uintptr_t caller = 0;
            Check(VerifiedLocalAbi(reinterpret_cast<std::uintptr_t>(module), gl != 0, caller),
                  "real relocated renderer matches local constraints entry, thiscall caller and ret 0x0C");
            const auto entry =
                reinterpret_cast<std::uintptr_t>(module) +
                H2RendererProfile::Rva(H2RendererProfile::Identify(module), gl ? 0x1c230u : 0x1e000u);
            DWORD protect = 0;
            Check(VirtualProtect(reinterpret_cast<void*>(entry), 1, PAGE_EXECUTE_READWRITE, &protect) != 0,
                  "private mapped renderer signature made writable");
            auto* opcode = reinterpret_cast<unsigned char*>(entry);
            const auto old = *opcode;
            *opcode = 0x90;
            Check(!VerifiedLocalAbi(reinterpret_cast<std::uintptr_t>(module), gl != 0, caller),
                  "modified renderer ABI refused");
            *opcode = old;
            DWORD ignored = 0;
            VirtualProtect(reinterpret_cast<void*>(entry), 1, protect, &ignored);
            FreeLibrary(module);
        }
    std::vector<unsigned char> imageData(0x2b0000), playerData(0x2000), modifierData(0x300),
        systemData(0x2000), renderData(0x100), mainData(0x200), managerData(0x3000), resourceData(0x6000),
        baseData(0x100);
    image = Address(imageData);
    const auto player = Address(playerData), modifier = Address(modifierData), system = Address(systemData),
               render = Address(renderData), main = Address(mainData), manager = Address(managerData),
               resources = Address(resourceData), base = Address(baseData);
    std::array<LocalRecord, Max> bones{}, evaluated{};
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
        bones[i].position = {float(i), float(i + 10), float(i + 20)};
    }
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
    hands.tick = GetTickCount();
    hands.active[0] = hands.active[1] = true;
    nativeEntry = reinterpret_cast<void*>(&Native);
    hookEntry = reinterpret_cast<void*>(&LocalHook);
    installed = true;
    originalLocal = reinterpret_cast<LocalConstraints>(nativeEntry);
    expectedModifier = modifier;
    expectedPlayer = player;
    expectedBones = bones.data();
    expectedPrimitive = 0x100;
    H2Skeleton::Metadata metadata;
    Check(H2Skeleton::Load(image, player, H2Skeleton::ProcessReader{}, metadata),
          "private supported player and outfit layout loads");
    H2LocalBodyPose::Ticket ticket;
    ticket.valid = true;
    ticket.tick = GetTickCount();
    ticket.pair = 7;
    ticket.key = {1,
                  player,
                  modifier,
                  reinterpret_cast<std::uintptr_t>(bones.data()),
                  5,
                  0x7000,
                  base,
                  resources,
                  resources + 0x100,
                  resources + 0x1000,
                  resources + 0x2000,
                  16,
                  12,
                  13,
                  14};
    Check(BodyMask(metadata, ticket.body), "private outfit has required verified hierarchy");
    auto arm = [&](bool issue = true) {
        bones = evaluated;
        tracking = ready = firearm = true;
        revoke = false;
        hands.tick = GetTickCount();
        ticket.tick = GetTickCount();
        localTicket = ticket;
        localTicket.valid = issue;
    };
    evaluated = bones;
    arm();
    alignas(16) unsigned char before[512]{}, after[512]{};
    __asm__ __volatile__("fninit\n\tfld1\n\tfldpi\n\tfldl2e\n\tfxsave %0" : "=m"(before));
    RunLocal(reinterpret_cast<void*>(modifier), bones.data(), 0x100, reinterpret_cast<void*>(player), true);
    __asm__ __volatile__("fxsave %0\n\tfninit" : "=m"(after));
    Check(calls == 1 && localRestored == 1 && !localTicket.valid,
          "production local wrapper calls native exactly once and consumes ticket");
    for (unsigned i = 0; i < 16; ++i)
        Check(ticket.body[i] ? !std::memcmp(&bones[i], &evaluated[i], sizeof(LocalRecord))
                             : bones[i].position.z == evaluated[i].position.z + 11,
              "production wrapper restores fresh body and keeps native arm output");
    Check(before[0] == after[0] && before[1] == after[1] && before[4] == after[4] &&
              ((before[3] ^ after[3]) & 0x38) == 0,
          "production wrapper preserves x87 control word and stack depth");
    for (unsigned i = 0; i < 3; ++i) {
        bool same = true;
        const volatile unsigned char* a = before + 32 + i * 16;
        const volatile unsigned char* b = after + 32 + i * 16;
        for (unsigned j = 0; j < 10; ++j)
            if (a[j] != b[j])
                same = false;
        Check(same, "production wrapper preserves pre-existing x87 stack values");
    }
    const auto restoredCount = localRestored.load();
    auto rejected = [&](const char* why, bool correctCaller = true) {
        const auto n = calls;
        RunLocal(reinterpret_cast<void*>(modifier), bones.data(), 0x100, reinterpret_cast<void*>(player),
                 correctCaller);
        Check(calls == n + 1 && localRestored == restoredCount && !localTicket.valid &&
                  bones[3].position.z == evaluated[3].position.z + 11,
              why);
    };
    arm(false);
    rejected("missing successful descriptor ticket retains native output");
    arm();
    Put(player + 0x11e0, std::uint8_t(1));
    rejected("active action revokes body override");
    Put(player + 0x11e0, std::uint8_t(0));
    arm();
    tracking = false;
    rejected("lost controller tracking revokes body override");
    arm();
    firearm = false;
    rejected("unarmed/tool pose revokes body override");
    arm();
    localTicket.key.recenter++;
    rejected("recenter mismatch revokes body override");
    arm();
    localTicket.key.source++;
    rejected("animation source mismatch revokes body override");
    arm();
    localTicket.tick -= 51;
    rejected("stale ticket cannot affect later animation");
    arm();
    rejected("unexpected renderer caller cannot affect body", false);
    arm();
    revoke = true;
    rejected("tracking revoked inside native call preserves its entire output");
    // Enter the actual fastcall replacement through the engine's thiscall ABI.
    const auto entry = reinterpret_cast<LocalConstraints>(hookEntry);
    std::uintptr_t stackBefore = 0, stackAfter = 0;
    __asm__ __volatile__("movl %%esp,%0" : "=r"(stackBefore));
    const auto beforeCalls = calls;
    for (unsigned i = 0; i < 100; ++i) {
        arm(false);
        entry(reinterpret_cast<void*>(modifier), bones.data(), 0x100, reinterpret_cast<void*>(player));
    }
    __asm__ __volatile__("movl %%esp,%0" : "=r"(stackAfter));
    Check(stackBefore == stackAfter && calls == beforeCalls + 100,
          "actual production replacement balances ret 0x0C ABI across repeated calls");
    arm();
    const auto misalignedCalls = calls;
    const auto misalignedRestores = localRestored.load();
    InvokeMisaligned(entry, reinterpret_cast<void*>(modifier), bones.data(), 0x100,
                     reinterpret_cast<void*>(player), &localReturn);
    Check(calls == misalignedCalls + 1 && localRestored == misalignedRestores + 1 && !localTicket.valid,
          "actual production wrapper accepts verified ownership through a misaligned native caller");
    Check(bones[3].position.z == evaluated[3].position.z &&
              bones[7].position.z == evaluated[7].position.z + 11,
          "misaligned native ABI restores body and retains native arm output");
    std::printf("H2 production evaluated-local wrapper ABI/ownership: %u checks PASS\n", checks);
}
