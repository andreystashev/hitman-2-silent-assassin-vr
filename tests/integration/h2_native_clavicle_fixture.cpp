// Executes the real relocated D3D/GL evaluator and quaternion conversion on
// private records. No renderer initialization or game process is involved.
#include "game/player/h2_native_aim_pose.cpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
namespace Fixture {
unsigned checks = 0, samples = 0;
NativeCamera::Frame frame;
NativeCamera::Stats camera;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
struct Sample {
    NativeCameraMath::Quat rotation;
    NativeCameraMath::Vec3 position;
};
struct Source {
    std::uintptr_t* table;
    std::uint32_t guard[11];
};
void __fastcall SampleClip(void*, void*, const Sample* clip, unsigned loop, NativeCameraMath::Vec3* position,
                           NativeCameraMath::Quat* rotation, float time) {
    Check(!loop && std::isfinite(time),
          "native evaluator passes nonlooping sample time and private output pointers");
    ++samples;
    *rotation = clip->rotation;
    *position = clip->position;
}
template <class T> void Put(Descriptor& d, unsigned offset, const T& value) {
    std::memcpy(d.bytes + offset, &value, sizeof value);
}
template <class T> void Memory(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
float Distance(NativeCameraMath::Vec3 a, NativeCameraMath::Vec3 b) {
    return H2LocalBodyPose::Distance(a, b);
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
bool GetVisualTargets(VisualTargets&) {
    return false;
}
} // namespace NativeHands
namespace NativeGrip {
bool IsLongGunOwned(std::uintptr_t) {
    return false;
}
bool IsPistolOwned(std::uintptr_t, unsigned) {
    return false;
}
} // namespace NativeGrip
namespace VRBridge {
bool Ready() {
    return true;
}
long RecenterAck() {
    return 0;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return true;
}
} // namespace H2RendererBackend
int main(int argc, char** argv) {
    using namespace Fixture;
    using namespace NativeCameraMath;
    Check(argc == 2 || argc == 3, "requires an installed renderer path and optional --opengl");
    const bool gl = argc == 3 && !std::strcmp(argv[2], "--opengl");
    const auto module = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    Check(module != nullptr, "actual renderer privately mapped without initialization");
    renderer = reinterpret_cast<std::uintptr_t>(module);
    evaluation = EvaluationFor(H2RendererProfile::Identify(module), gl);
    Check(VerifiedEvaluationAbi(renderer, gl),
          "actual relocated evaluator, caller, ret16 and quaternion ABI signatures match");
    evaluateLocal = reinterpret_cast<EvaluateLocal>(renderer + evaluation.evaluate);
    quaternionBasis = reinterpret_cast<QuaternionBasis>(renderer + evaluation.quaternion);
    // The evaluator only reads current tick through this engine global.
    std::array<std::uint32_t, 16> system{};
    system[0x38 / 4] = 2000;
    std::uintptr_t systemPointer = reinterpret_cast<std::uintptr_t>(system.data());
    DWORD protect = 0;
    auto* global = reinterpret_cast<std::uintptr_t*>(renderer + evaluation.system);
    Check(VirtualProtect(global, sizeof(*global), PAGE_READWRITE, &protect) != 0,
          "private renderer engine global writable");
    const auto oldGlobal = *global;
    *global = reinterpret_cast<std::uintptr_t>(&systemPointer);
    std::uintptr_t table[4]{};
    table[3] = reinterpret_cast<std::uintptr_t>(&SampleClip);
    Source source{table, {}};
    for (unsigned i = 0; i < 11; ++i)
        source.guard[i] = 0x842000u + i;
    const auto sourceBefore = source;
    AnimationHistory history{{0, 0, 0, 1}, {2, 3, 4}, 0, 0};
    const auto liveBefore = history;
    Descriptor descriptor;
    CameraPose result;
    Check(EvaluateCopiedLocal(history, &source, descriptor, result),
          "zero descriptor evaluates native history fallback");
    Check(samples == 0 && Distance(result.position, history.position) < 1e-6f,
          "fallback uses copied history and does not sample source");
    Check(Distance(result.basis.forward, {0, 0, 1}) < 1e-6f && Distance(result.basis.up, {0, 1, 0}) < 1e-6f &&
              Distance(result.basis.right, {1, 0, 0}) < 1e-6f,
          "native identity quaternion produces exact negative-determinant F/U/R basis");
    Sample first{{0, 0, .38268343f, .92387953f}, {10, 20, 30}},
        second{{0, 0, .38268343f, .92387953f}, {30, 40, 50}};
    Put(descriptor, 0, reinterpret_cast<std::uintptr_t>(&first));
    Put(descriptor, 4, 12.f);
    Check(EvaluateCopiedLocal(history, &source, descriptor, result),
          "primary descriptor executes actual native sample and conversion");
    Check(samples == 1 && Distance(result.position, first.position) < 1e-6f,
          "first clip with empty history has no transition lag");
    Basis expected{{0, 0, 1}, {-.70710678f, .70710678f, 0}, {.70710678f, .70710678f, 0}};
    Check(Distance(result.basis.forward, expected.forward) < 1e-5f &&
              Distance(result.basis.up, expected.up) < 1e-5f &&
              Distance(result.basis.right, expected.right) < 1e-5f,
          "native quaternion rotation agrees with F/U/R row convention");
    Put(descriptor, 12, reinterpret_cast<std::uintptr_t>(&second));
    Put(descriptor, 16, .25f);
    Put(descriptor, 20, 17.f);
    Check(EvaluateCopiedLocal(history, &source, descriptor, result),
          "secondary descriptor executes native quaternion and position interpolation");
    Check(samples == 3 && Distance(result.position, {15, 25, 35}) < 1e-5f,
          "native secondary blend follows descriptor weight");
    Sample additive{{0, 0, 0, 1}, {1, 2, 3}};
    Put(descriptor, 24, reinterpret_cast<std::uintptr_t>(&additive));
    Check(EvaluateCopiedLocal(history, &source, descriptor, result) &&
              Distance(result.position, {16, 27, 38}) < 1e-5f,
          "native additive descriptor composes quaternion and translates private output");
    // A changed clip with nonempty history starts transition at t=0. This
    // proves the private evaluation retains the game's native timing rule.
    AnimationHistory previous{{0, 0, 0, 1}, {70, 80, 90}, 123, 1};
    const auto previousBefore = previous;
    Put(descriptor, 8, .5f);
    Check(EvaluateCopiedLocal(previous, &source, descriptor, result) &&
              Distance(result.position, previous.position) < 1e-5f,
          "native history transition uses old pose at a newly started clip");
    AnimationHistory continuity;
    float tickSeconds = 0;
    Read(renderer + evaluation.tickSeconds, tickSeconds);
    Check(EvaluateCopiedLocal(previous, &source, descriptor, result, &continuity) &&
              !HistorySettled(continuity, descriptor, 2000, tickSeconds),
          "new raw clip starts private native history without publishing transitional grip");
    Check(std::fabs(tickSeconds - 1.f / 1024.f) < 1e-10f,
          "native animation time uses engine ticks at 1024Hz");
    system[0x38 / 4] = 2256;
    const bool middle = EvaluateCopiedLocal(continuity, &source, descriptor, result, &continuity);
    Check(middle && Distance(result.position, {56.5f, 66.75f, 77.f}) < 1e-4f,
          "sequential private native history advances through squared half-time blend despite unchanged live "
          "corrected history");
    Check(!HistorySettled(continuity, descriptor, 2256, tickSeconds),
          "half-finished native transition cannot publish grip");
    system[0x38 / 4] = 2512;
    Check(EvaluateCopiedLocal(continuity, &source, descriptor, result, &continuity) &&
              Distance(result.position, {16, 27, 38}) < 1e-4f &&
              HistorySettled(continuity, descriptor, 2512, tickSeconds),
          "completed private native history reaches raw AIM pose and publishes stable grip");
    Key owner;
    owner.player = 3;
    owner.modifier = 5;
    owner.source = 7;
    owner.primitive = 9;
    owner.itemRef = 11;
    owner.recenter = 13;
    auto transient = owner;
    transient.stack = 123;
    transient.descriptors = 456;
    Check(SameHistoryOwner(owner, transient),
          "transient stack and descriptor storage do not restart private native history");
    ++transient.itemRef;
    Check(!SameHistoryOwner(owner, transient),
          "equipped weapon identity change restarts private native history");
    Check(!std::memcmp(&previous, &previousBefore, sizeof previous) &&
              !std::memcmp(&history, &liveBefore, sizeof history),
          "all live 36-byte history records remain byte identical including clip and transition tick");
    Check(!std::memcmp(&source, &sourceBefore, sizeof source), "sample source object remains byte identical");
    const auto samplesBefore = samples;
    std::uintptr_t stackBefore = 0, stackAfter = 0;
    __asm__ __volatile__("movl %%esp,%0" : "=r"(stackBefore));
    for (unsigned n = 0; n < 100; ++n)
        EvaluateCopiedLocal(history, &source, descriptor, result);
    __asm__ __volatile__("movl %%esp,%0" : "=r"(stackAfter));
    Check(stackBefore == stackAfter && samples == samplesBefore + 200,
          "actual native evaluator ABI balances repeated two-sample calls");
    // Exercise the publication contract independently of renderer stack
    // storage, using the same persistent ownership checks as production.
    std::vector<unsigned char> imageData(0x2b0000), playerData(0x500), systemData(0x1800), mainData(0x200),
        managerData(0x3000), baseData(0x100);
    image = reinterpret_cast<std::uintptr_t>(imageData.data());
    const auto player = reinterpret_cast<std::uintptr_t>(playerData.data());
    const auto engineSystem = reinterpret_cast<std::uintptr_t>(systemData.data()),
               main = reinterpret_cast<std::uintptr_t>(mainData.data());
    const auto manager = reinterpret_cast<std::uintptr_t>(managerData.data()),
               base = reinterpret_cast<std::uintptr_t>(baseData.data());
    std::array<LocalRecord, 12> bones{};
    const auto bonePointer = reinterpret_cast<std::uintptr_t>(bones.data());
    Memory(image + 0x2a8c64, engineSystem);
    Memory(engineSystem + 0x170c, main);
    Memory(main + 0xb1, manager);
    Memory(base + 0x5a, std::uint16_t(1));
    Memory(manager + 0x2034, base);
    Memory(manager + 0x2034 + 0x18, bonePointer);
    Memory(player + 0x6c, std::uintptr_t(123));
    Memory(player + 0x5c, reinterpret_cast<std::uintptr_t>(&source));
    for (unsigned side = 0; side < 2; ++side) {
        const auto hand = player + (side ? 0x374u : 0x30cu);
        Memory(hand, image + 0x24adec);
        Memory(hand + 0x56, side ? 21u : 17u);
        Memory(hand + 0x55, std::uint8_t(1));
        Memory(hand + 0x51, 37u);
    }
    H2Skeleton::Metadata metadata;
    metadata.base = base;
    metadata.resources = 17;
    metadata.primitive = 21;
    metadata.definitions = 25;
    metadata.lookup = 29;
    metadata.count = 12;
    nativeClavicles = {};
    nativeClavicles.valid = nativeClavicles.completed = true;
    nativeClavicles.tick = GetTickCount();
    nativeClavicles.pair = 91;
    auto& key = nativeClavicles.key;
    key.player = player;
    key.modifier = 123;
    key.source = reinterpret_cast<std::uintptr_t>(&source);
    key.bones = bonePointer;
    key.base = base;
    key.resources = 17;
    key.primitive = 21;
    key.definitions = 25;
    key.lookup = 29;
    key.count = 12;
    key.itemRef = key.otherItemRef = 37;
    nativeClavicles.local[0] = result;
    nativeClavicles.local[1] = result;
    installed = true;
    CameraPose output[2];
    bool corrected = false;
    Check(H2NativeAimPose::GetNativeClavicles(player, metadata, 91, output, &corrected) && corrected,
          "fresh completed owned pose publishes both native clavicles");
    nativeClavicles.valid = false;
    corrected = false;
    Check(
        !H2NativeAimPose::GetNativeClavicles(player, metadata, 91, output, &corrected) && corrected,
        "corrected body with unsettled or failed raw capture reports corrected without a fabricated socket");
    nativeClavicles.valid = true;
    corrected = true;
    Check(!H2NativeAimPose::GetNativeClavicles(player, metadata, 92, output, &corrected) && !corrected,
          "wrong stereo pair cannot reuse publication");
    ++key.recenter;
    corrected = true;
    Check(!H2NativeAimPose::GetNativeClavicles(player, metadata, 91, output, &corrected) && !corrected,
          "recenter invalidates publication");
    --key.recenter;
    Memory(player + 0x374 + 0x51, 38u);
    corrected = true;
    Check(!H2NativeAimPose::GetNativeClavicles(player, metadata, 91, output, &corrected) && !corrected,
          "equip change invalidates old raw pose");
    Memory(player + 0x374 + 0x51, 37u);
    auto otherModel = metadata;
    ++otherModel.primitive;
    corrected = true;
    Check(!H2NativeAimPose::GetNativeClavicles(player, otherModel, 91, output, &corrected) && !corrected,
          "model change invalidates old raw pose");
    nativeClavicles.tick -= 51;
    corrected = true;
    Check(!H2NativeAimPose::GetNativeClavicles(player, metadata, 91, output, &corrected) && !corrected,
          "expired publication cannot repair a later pose");
    *global = oldGlobal;
    DWORD ignored = 0;
    VirtualProtect(global, sizeof(*global), protect, &ignored);
    FreeLibrary(module);
    std::printf("H2 actual %s original-clavicle evaluation and copied histories: %u checks PASS\n",
                gl ? "OpenGL" : "D3D", checks);
}
