// Production callback replay on private GOG/Steam actor records and bounded native stack helpers.
// No live process, game state, tracking runtime or GPU is opened.
// Exercise the production camera's native-memory reload classification.
// This private actor never opens a game process or requests real tracking.
#include "game/player/native_camera.cpp"
#include <cstdio>
#include <cstdlib>

namespace H2NightvisionPass {
bool Active() {
    return false;
}
} // namespace H2NightvisionPass

namespace Fixture {
unsigned checks = 0;
std::uintptr_t actor = 0, operation = 0, controller = 0;
bool firearms[2] = {true, true}, swapRef = false;
unsigned handApplies = 0, handSuspends = 0;
template <class T> void Put(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
void Check(bool value, const char* text) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
void Hand(unsigned side, unsigned ref, bool active = true) {
    const auto at = actor + (side ? 0x374 : 0x30c);
    Put(at, std::uint32_t(image + 0x24adec));
    Put(at + 0x51, std::uint32_t(ref));
    Put(at + 0x55, std::uint8_t(active));
    Put(at + 0x56, side ? 21u : 17u);
}
void Reload(unsigned side, bool dual = false) {
    Put(controller, operation);
    Put(operation, image + (dual ? 0x25932cu : 0x24b430u));
    Put(operation + 4, side ? 0xdu : 0xcu);
    Put(operation + 8, actor);
    Put(operation + 0xc, actor + (side ? 0x374 : 0x30c));
}
void CheckNative(unsigned mode, unsigned action, const char* text) {
    Check(CameraAction(actor, mode, action) == action, text);
}
} // namespace Fixture
namespace NativeGrip {
bool IsFirearmOwned(std::uintptr_t player, unsigned side) {
    if (Fixture::swapRef && side == 1)
        Fixture::Hand(0, 101);
    return player == Fixture::actor && side < 2 && Fixture::firearms[side];
}
} // namespace NativeGrip
namespace VRBridge {
bool Ready() {
    return true;
}
bool Requested() {
    return true;
}
void SetMovementYaw(float, float) {
}
long RecenterAck() {
    return 1;
}
Tracking HeadPose() {
    Tracking out{};
    out.valid = true;
    out.orientation[3] = 1;
    out.tick = GetTickCount();
    return out;
}
bool EyeConfig(int side, float* offset, float* fov) {
    offset[0] = side ? .032f : -.032f;
    offset[1] = offset[2] = 0;
    for (unsigned n = 0; n < 4; ++n)
        fov[n] = 1;
    return true;
}
} // namespace VRBridge
namespace NativeMelee {
bool ConstrainHead(std::uintptr_t, NativeCameraMath::Vec3, NativeCameraMath::Vec3,
                   const NativeHeadContact::Volume&, float&) {
    return false;
}
} // namespace NativeMelee
namespace NativeHands {
bool GetVisualTargets(VisualTargets&) {
    return false;
}
void Suspend(bool) {
    ++Fixture::handSuspends;
}
bool ReadRightStick(float& value) {
    value = 0;
    return true;
}
void Apply(std::uintptr_t, const NativeCameraMath::CameraPose&, const NativeCameraMath::CameraPose&,
           NativeCameraMath::Quat, std::uint32_t, const NativeCameraMath::Vec3*, std::uint64_t,
           const NativeCameraMath::Vec3*) {
    ++Fixture::handApplies;
}
} // namespace NativeHands
namespace NativeOptic {
bool Apply(std::uintptr_t, NativeCameraMath::CameraPose&, std::uintptr_t&) {
    return false;
}
Mode Current(std::uintptr_t) {
    return Mode::None;
}
} // namespace NativeOptic
namespace NativeUI {
void BeginInventoryUpdate(std::uintptr_t) {
}
void Update(std::uintptr_t) {
}
bool WristHudVisible() {
    return false;
}
bool ActionsExpanded() {
    return false;
}
} // namespace NativeUI
namespace NativeWorldItems {
unsigned restarts = 0;
void MissionRestarted(std::uintptr_t player) {
    if (player == Fixture::actor)
        ++restarts;
}
std::uint32_t MissionGeneration() {
    return restarts;
}
unsigned bodyGrip = 0;
unsigned BodyGripMask() {
    return bodyGrip;
}
bool FocusedPickup(std::uintptr_t, unsigned, PickupCaption&) {
    return false;
}
} // namespace NativeWorldItems
namespace NativeInventory {
bool Active() {
    return false;
}
bool Place(std::uintptr_t, const NativeCameraMath::CameraPose&, float, std::uint64_t) {
    return false;
}
} // namespace NativeInventory
namespace NativeInventory {
bool IsLabel(std::uintptr_t) {
    return false;
}
bool LabelPosition(const NativeCameraMath::CameraPose&, const float*, float, NativeCameraMath::Vec3&,
                   NativeCameraMath::Vec3*) {
    return false;
}
bool LabelCaption(H2WeaponHud::Caption&, std::uintptr_t&) {
    return false;
}
bool HeldCaption(std::uintptr_t, unsigned, H2WeaponHud::Caption&) {
    return false;
}
} // namespace NativeInventory
namespace NativeWeapon {
bool SnapshotTargets(AimFrame&) {
    return false;
}
} // namespace NativeWeapon
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_QueueEnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_ApplyQueued() {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_DisableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}

namespace Fixture {
void __thiscall RecordHit(void*, void* result, const Vec3* delta, const void*) {
    *static_cast<Vec3*>(result) = *delta;
}
void LoadoutControls() {
    const auto engine = image + 0x700, owner = image + 0xa00, node = image + 0xc00;
    const auto binding = image + H2ExeProfile::Rva(0x2a8c64);
    Put(binding, engine);
    Put(owner + 8, node);
    Put(node + 0x54, owner);
    listTest = RecordHit;
    navigationTest = RecordHit;
    loadoutLayoutReady = true;
    loadoutPanel = true;
    for (int height : {1080, 2160}) {
        const int width = height * 16 / 9;
        Put(engine + 0x64, width);
        Put(engine + 0x68, height);
        const float scale = height / 540.f;
        std::array<char, 40> name{};
        Put(owner + 4, reinterpret_cast<std::uintptr_t>(name.data()));
        Vec3 result{};
        const Vec3 row{width * .39f - 80 * scale, height * .415f - 41 * scale, 2.f};
        std::strcpy(name.data(), "HiddenLn2Available");
        LoadoutHit<false>(reinterpret_cast<void*>(owner), nullptr, &result, &row, nullptr);
        Check(std::abs(result.x - width * .5f + 80) < .001f &&
                  std::abs(result.y - height * .5f + 41) < .001f && result.z == 2,
              "list tests receive native pixels for the same displayed weapon");
        std::strcpy(name.data(), "3Back");
        const Vec3 back{0, -.38f * height, 1.f};
        LoadoutHit<true>(reinterpret_cast<void*>(owner + 0xb4), nullptr, &result, &back, nullptr);
        Check(std::abs(result.x + width * .5f - 352) < .001f &&
                  std::abs(result.y + height * .5f - 50) < .001f,
              "navigation hit test uses the parent window from the native button subobject");
        loadoutPanel = false;
        LoadoutHit<true>(reinterpret_cast<void*>(owner + 0xb4), nullptr, &result, &back, nullptr);
        Check(result.x == back.x && result.y == back.y,
              "the same Back button remains unchanged outside equipment selection");
        loadoutPanel = true;
    }
    Put(binding, std::uintptr_t{0});
    listTest = navigationTest = nullptr;
    loadoutLayoutReady = loadoutPanel = false;
}
void Hex(std::uintptr_t at, const char* hex) {
    for (unsigned n = 0; hex[n]; n += 2) {
        unsigned v = 0;
        Check(std::sscanf(hex + n, "%2x", &v) == 1, "native helper byte");
        *reinterpret_cast<unsigned char*>(at + n / 2) = static_cast<unsigned char>(v);
    }
}
using Push = void(__thiscall*)(void*, unsigned);
std::array<std::uint32_t, 5> Stack() {
    std::array<std::uint32_t, 5> out{};
    Check(Read(actor + 0x11f0, out), "private stack readable");
    return out;
}
void Mode(const std::array<std::uint32_t, 5>& value, unsigned action, unsigned forced) {
    Put(actor + 0x11f0, value);
    Put(actor + 0x11e0, std::uint8_t(action));
    Put(actor + 0x11ef, std::uint8_t(forced));
}
} // namespace Fixture
int main() {
    using namespace Fixture;
    const auto allocation = VirtualAlloc(nullptr, 0x300000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    Check(allocation != nullptr, "private native image allocation");
    image = reinterpret_cast<std::uintptr_t>(allocation);
    std::array<unsigned char, 0x1500> actorBytes{};
    actor = reinterpret_cast<std::uintptr_t>(actorBytes.data());
    std::array<unsigned char, 0xe00> uiBytes{};
    std::array<unsigned char, 0x700> hudBytes{};
    std::array<unsigned char, 0x200> sourceBytes{}, savedBytes{};
    std::array<unsigned char, 32> activeBytes{}, operationBytes{};
    const auto ui = reinterpret_cast<std::uintptr_t>(uiBytes.data()),
               hud = reinterpret_cast<std::uintptr_t>(hudBytes.data());
    const auto source = reinterpret_cast<std::uintptr_t>(sourceBytes.data());
    auto* saved = reinterpret_cast<std::uint32_t*>(savedBytes.data());
    const auto callStack = reinterpret_cast<std::uintptr_t>(saved) + 36;
    controller = reinterpret_cast<std::uintptr_t>(activeBytes.data());
    operation = reinterpret_cast<std::uintptr_t>(operationBytes.data());
    for (auto build : {H2ExeProfile::Build::Legacy, H2ExeProfile::Build::Steam}) {
        H2ExeProfile::selectedBuild = build;
        LoadoutControls();
        // The exact bounded native helpers contain no external calls except
        // Force/Release's relative calls to Push/Pop in this same block.
        std::memcpy(reinterpret_cast<void*>(image + H2ExeProfile::Rva(kForceRva)), kForceSignature,
                    sizeof kForceSignature);
        Hex(image + H2ExeProfile::Rva(kActionReleaseRva), "8a81ef11000084c0740cc681ef11000000e93a000000c3");
        Hex(image + H2ExeProfile::Rva(kForceRva) + 0x100,
            "8d8100120000ba04000000568d6424008b70fc893083c0fc4a75f58b4424088981f01100005ec20400");
        Hex(image + H2ExeProfile::Rva(kPopRva),
            "8b81f01100008d91f011000081c1f4110000568b3189328b71048b4908897204894a085ec3");
        FlushInstructionCache(GetCurrentProcess(), allocation, 0x300000);
        const auto nativePush = reinterpret_cast<Push>(image + H2ExeProfile::Rva(kForceRva) + 0x100);
        const auto nativePop = reinterpret_cast<CameraMode>(image + H2ExeProfile::Rva(kPopRva));
        Put(actor, image + H2ExeProfile::Rva(kPlayerVtableRva));
        Put(source, image + H2ExeProfile::Rva(kSourceVtableRva));
        Put(source + 0x19a, actor);
        Put(ui, image + H2ExeProfile::Rva(0x25ab00));
        Put(ui + 0x14c, actor);
        Put(ui + 0xc28, hud);
        Put(hud, image + H2ExeProfile::Rva(0x25d340));
        Put(hud + 0x671, 100);
        uiObject = ui;
        lastPlayer = actor;
        saved[2] = source;
        saved[6] = 0x123400;
        settings = {};
        settings.headBoneAnchor = false;
        settings.bodyYawFollow = false;
        carryPoseReturn = image + H2ExeProfile::Rva(0x5ec46) + 6;
        const auto hold = actor + 0x300, apply = actor + 0x320, tighten = actor + 0x340;
        Put(actor + 0xe18, hold);
        Put(actor + 0xe14, apply);
        Put(actor + 0xe1c, tighten);
        Check(!TrackedCarryPose(actor, hold, carryPoseReturn),
              "idle anesthetic pose yields to tracked hands");
        Check(TrackedCarryPose(actor, apply, carryPoseReturn) == apply &&
                  TrackedCarryPose(actor, tighten, carryPoseReturn) == tighten,
              "anesthetic activation and use retain native clips");
        Check(TrackedCarryPose(actor, hold, carryPoseReturn + 1) == hold &&
                  TrackedCarryPose(actor + 4, hold, carryPoseReturn) == hold,
              "only the local idle selector changes");
        settings.enabled = false;
        Check(TrackedCarryPose(actor, hold, carryPoseReturn) == hold, "flat carry pose is unchanged");
        settings.enabled = true;
        auto callback = [&]() {
            const Basis identity{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
            Put(callStack + 0x30, identity);
            Put(callStack + 0x14, Vec3{0, 168, 0});
            uiTick = GetTickCount();
            Hitman2CameraApply(saved);
        };
        auto reset = [&]() {
            completedActionCamera.Reset();
            actionLifecycle.Reset();
            operationObserver.Reset();
            staleLeaseWatch.Reset();
            pair = {};
            frame = {};
            referenceValid = false;
            bodyFollow = {};
            actionViewActive = false;
            ownedFirstPerson = actor;
            ownedStackValid = true;
            ownedOriginalStack = {3, 0, 0};
            Put(actor + 0x1f1, std::uintptr_t(0));
            Put(actor + 0x1f5, std::uintptr_t(0));
            Put(hud + 0x671, 100);
        };
        // Place the live eyes off the standing axis to expose a mode change
        // when either hand picks up a limb. Use the actual camera callback.
        {
            const auto root = image + 0x10000, engine = image + 0x12000, render = image + 0x14000,
                       resource = image + 0x15000;
            const auto control = image + 0x19000, manager = image + 0x1a000, bones = image + 0x1d000;
            const auto cache = manager + 0x1ff8 + 0x3c, system = image + H2ExeProfile::Rva(0x2a8c64);
            Put(actor + 8, root);
            Put(root, Basis{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}});
            Put(system, engine);
            Put(engine + 0x18a0, render);
            Put(render + 0x20, resource);
            Put(root + 0x68, 0x100u);
            Put(resource + 0x19c, 0x1000u);
            Put(resource + 0x190, 0x2000u);
            Put(resource + 0x198, 0x3000u);
            Put(resource + 0x184, 4u);
            const char* names[] = {"GROUND", "HEAD", "LEFT_EYE", "RIGHT_EYE"};
            for (unsigned i = 0; i < 4; ++i) {
                H2Skeleton::Definition d{};
                d.parent = i > 1 ? 1 : 0;
                std::strcpy(d.name, names[i]);
                Put(resource + 0x3000 + i * 48, d);
            }
            Put(engine + 0x170c, control);
            Put(control + 0xb1, manager);
            Put(root + 0x5a, std::uint16_t(1));
            Put(cache, root);
            Put(cache + 0x18, bones);
            for (const auto at : {bones, resource + 0x2000}) {
                const auto shift = at == bones ? Vec3{6, -35, -12} : Vec3{};
                Put(at + 48 + 36, Add(shift, {0, 157, 1}));
                Put(at + 96 + 36, Add(shift, {3, 167, -8}));
                Put(at + 144 + 36, Add(shift, {-3, 167, -8}));
            }
            reset();
            Mode({1, 3, 0, 0, 0}, 0, 0);
            settings.headBoneAnchor = true;
            settings.stabilizeEyeXZ = false;
            for (unsigned mask : {0u, 1u, 3u, 2u, 0u}) {
                NativeWorldItems::bodyGrip = mask;
                anchorWitness = {};
                callback();
                Check(anchorWitness.valid && anchorWitness.anchor.x == 0 && anchorWitness.anchor.z == -20,
                      "both grips and releases keep the same stabilized lateral eye and live depth, including a missing skeleton frame");
                Put(cache, mask == 1 ? 0u : root);
            }
            settings.headBoneAnchor = false;
            Put(actor + 8, 0u);
            Put(system, 0u);
            actionEyes.Reset();
        }
        // Replay the observed action entry, early exit, three-slot native pop
        // and duplicated FP tail. The old callback pushed a new mode1 here.
        for (unsigned forced : {0u, 1u}) {
            reset();
            Mode({3, 3, 3, 1, 3}, 1, 1);
            callback();
            Check(completedActionCamera.observed && actionViewActive, "nested ladder observes action owner");
            Put(actor + 0x11e0, std::uint8_t(0));
            Put(actor + 0x11ef, std::uint8_t(forced));
            nativePop(reinterpret_cast<void*>(actor));
            Check(Stack() == std::array<std::uint32_t, 5>{{3, 3, 1, 1, 3}},
                  "real native pop reproduces Tunnel Rat duplicate tail");
            const auto requests = fpRequests.load(), pops = cameraReturnPops.load();
            callback();
            Check(fpRequests == requests && Stack()[0] == 3 && actionViewActive,
                  "early exit keeps observer without duplicate FP force");
            completedActionCamera.stable.since = GetTickCount() - 1001;
            callback();
            Check(Stack()[0] == 1 && cameraReturnPops == pops + 2 && fpRequests == requests,
                  "actual callback pops both settled entries to FP using native helpers");
            Check(!actionViewActive && ownedStackValid, "recovery exits observer and rebases lease");
        }
        reset();
        Mode({3, 3, 1, 3, 3}, 1, 1);
        callback();
        for (unsigned n = 0; n < 5; ++n)
            nativePush(reinterpret_cast<void*>(actor), 3);
        Put(actor + 0x11e0, std::uint8_t(0));
        Put(actor + 0x11ef, std::uint8_t(1));
        callback();
        Check(Stack() == std::array<std::uint32_t, 5>{{3, 3, 3, 3, 3}},
              "real native pushes evict the old FP entry");
        const auto requests = fpRequests.load(), reacquired = cameraReturnReacquisitions.load();
        completedActionCamera.stable.since = GetTickCount() - 1001;
        callback();
        Check(Stack()[0] == 1 && fpRequests == requests + 1 && cameraReturnReacquisitions == reacquired + 1,
              "witnessed idle eviction reacquires exactly once");
        for (unsigned n = 0; n < 20; ++n)
            callback();
        Check(fpRequests == requests + 1, "ordinary following frames never push another FP entry");
        for (unsigned cycle = 0; cycle < 8; ++cycle) {
            nativePush(reinterpret_cast<void*>(actor), 3);
            Put(actor + 0x11e0, std::uint8_t(1));
            Put(actor + 0x11ef, std::uint8_t(1));
            callback();
            Put(actor + 0x11e0, std::uint8_t(0));
            callback();
            completedActionCamera.stable.since = GetTickCount() - 1001;
            callback();
            Check(Stack()[0] == 1 && fpRequests == requests + 1,
                  "repeated actions restore FP without growing mod-owned pushes");
        }
        reset();
        Mode({3, 3, 1, 3, 3}, 1, 1);
        callback();
        Put(actor + 0x11e0, std::uint8_t(0));
        Put(actor + 0x1f5, controller);
        Put(controller, operation);
        callback();
        completedActionCamera.stable.since = GetTickCount() - 1001;
        callback();
        Check(Stack()[0] == 3, "an active native operation blocks camera mutation");
        Put(controller, std::uintptr_t(0));
        callback();
        Check(Stack()[0] == 3, "operation completion must settle afresh");
        completedActionCamera.stable.since = GetTickCount() - 1001;
        callback();
        Check(Stack()[0] == 1, "idle operation completion finally returns to FP");
        reset();
        ownedOriginalStack = {3, 3, 3};
        Mode({3, 0, 0, 0, 0}, 0, 0);
        const auto beforeRestart = fpRequests.load();
        const auto oldCount = NativeWorldItems::restarts;
        callback();
        callback();
        Check(NativeWorldItems::restarts == oldCount + 1, "recheck mission inventory once on actor reuse");
        Check(Stack()[0] == 1 && fpRequests == beforeRestart + 1 && ownedFirstPerson == actor &&
                  ownedOriginalStack[1] == 0,
              "restart reusing the actor address discards the old lease and restores controls once");
        reset();
        Mode({3, 3, 3, 3, 3}, 0, 0);
        const auto beforeNativeLoad = fpRequests.load();
        NativeWorldItems::MissionRestarted(actor);
        const auto nativeLoadCount = NativeWorldItems::restarts;
        callback();
        callback();
        Check(Stack()[0] == 1 && fpRequests == beforeNativeLoad + 1 &&
                  NativeWorldItems::restarts == nativeLoadCount,
              "native load invalidates reused camera lease even with a nonempty camera stack");
        reset();
        ownedFirstPerson = 0;
        ownedStackValid = false;
        Mode({3, 3, 3, 3, 3}, 0, 1);
        callback();
        completedActionCamera.stable.since = GetTickCount() - 1001;
        callback();
        Check(Stack()[0] == 3, "foreign forced camera remains untouched");
    }
    VirtualFree(allocation, 0, MEM_RELEASE);
    std::printf("H2 production Tunnel Rat camera return, GOG/Steam: %u checks PASS\n", checks);
}
