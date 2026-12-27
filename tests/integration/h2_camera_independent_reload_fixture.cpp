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
DWORD WINAPI PublishCameraFrame(void* value) {
    Save(*static_cast<NativeCamera::Frame*>(value));
    return 0;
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
void MissionRestarted(std::uintptr_t) {
}
std::uint32_t MissionGeneration() {
    return 0;
}
unsigned BodyGripMask() {
    return 0;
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
int main() {
    {
        NativeCamera::Frame sample;
        sample.pair = 123;
        sample.cameraApplied = true;
        sample.eyePose.position = {1, 2, 3};
        Save(sample);
        Fixture::Check(NativeCamera::CurrentFrame().pair == 123 && NativeCamera::CurrentFrame().eye == 0,
                       "repeated geometry readers share the published left-eye frame");
        sample.eye = 1;
        sample.eyePose.position.x = 4;
        sample.projectionApplied = true;
        const auto publisher = CreateThread(nullptr, 0, &Fixture::PublishCameraFrame, &sample, 0, nullptr);
        Fixture::Check(publisher && WaitForSingleObject(publisher, 5000) == WAIT_OBJECT_0,
                       "another thread publishes the updated eye and projection");
        CloseHandle(publisher);
        const auto updated = NativeCamera::CurrentFrame();
        Fixture::Check(updated.eye == 1 && updated.projectionApplied && updated.eyePose.position.x == 4,
                       "a published revision invalidates a cached snapshot across threads");
        Save({});
        Fixture::Check(!NativeCamera::CurrentFrame().cameraApplied && NativeCamera::CurrentFrame().pair == 0,
                       "reset clears the cached camera frame before the next scene");
    }
    using namespace Fixture;
    image = 0x400000;
    std::array<unsigned char, 0x1500> playerBytes{};
    std::array<unsigned char, 32> controllerBytes{}, actionBytes{};
    actor = reinterpret_cast<std::uintptr_t>(playerBytes.data());
    controller = reinterpret_cast<std::uintptr_t>(controllerBytes.data());
    operation = reinterpret_cast<std::uintptr_t>(actionBytes.data());
    Put(actor, std::uint32_t(image + 0x258b60));
    Put(actor + 0x1f5, controller);
    Put(actor + 0x11f0, 1u);
    Put(actor + 0x11e0, std::uint8_t(1));
    Put(actor + 0x11ef, std::uint8_t(0));
    Hand(0, 100);
    Hand(1, 101);
    for (unsigned side = 0; side < 2; ++side) {
        Reload(side);
        const auto cameraAction = CameraAction(actor, 1, 1);
        Check(cameraAction == 0, "a proven distinct-firearm one-hand reload keeps the gameplay camera");
        H2ViewPolicy::ActionLifecycle lifecycle;
        const auto decision = lifecycle.Tick(actor, 1, cameraAction, 1, 3, true, 100);
        const bool animated = H2ViewPolicy::AnimatedCamera(1, cameraAction != 0);
        Check(!decision.observer && !decision.recover && !animated,
              "production classification does not select an action observer or the hand-suspending animated "
              "path");
        Check(!lifecycle.observed, "single-hand reload cannot leave false action-camera recovery evidence");
        // Run the actual camera callback, including the final Apply/Suspend
        // dispatch, from a private native stack and first-person source.
        std::array<unsigned char, 0x200> sourceBytes{}, savedBytes{};
        const auto source = reinterpret_cast<std::uintptr_t>(sourceBytes.data());
        auto* saved = reinterpret_cast<std::uint32_t*>(savedBytes.data());
        const auto stack = reinterpret_cast<std::uintptr_t>(saved) + 36;
        Put(source, std::uint32_t(image + 0x253fa8));
        Put(source + 0x19a, actor);
        saved[2] = source;
        saved[6] = 0x123400;
        const Basis identity{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
        Put(stack + 0x30, identity);
        Put(stack + 0x14, Vec3{0, 168, 0});
        pair = {};
        frame = {};
        referenceValid = false;
        lastPlayer = actor;
        actionLifecycle.Reset();
        actionViewActive = false;
        bodyFollow = {};
        settings = {};
        settings.headBoneAnchor = false;
        settings.bodyYawFollow = false;
        const auto beforeApply = handApplies, beforeSuspend = handSuspends;
        Hitman2CameraApply(saved);
        Check(handApplies == beforeApply + 1 && handSuspends == beforeSuspend &&
                  NativeCamera::CurrentFrame().cameraApplied,
              "the actual camera callback publishes the gameplay frame and reapplies hand targets during "
              "either one-hand reload");
        Check(!actionViewActive && !actionLifecycle.observed,
              "the actual callback cannot enter observer mode for the independent reload");
        Check(NativeCamera::Snapshot().diagnosticAction == 1,
              "the raw native action byte remains visible in camera diagnostics");
        Reload(side, true);
        Put(stack + 0x30, identity);
        Put(stack + 0x14, Vec3{0, 168, 0});
        const auto beforeNativeApply = handApplies, beforeNativeSuspend = handSuspends;
        Hitman2CameraApply(saved);
        Check(handApplies == beforeNativeApply && handSuspends == beforeNativeSuspend + 1 && actionViewActive,
              "the actual native dual-reload callback still selects the action observer and suspends both "
              "targets");
        Reload(side);
        CheckNative(3, 1, "mode3 retains its native action camera even for a base reload");
        CheckNative(1, 0, "clear raw action retains ordinary gameplay");
        CheckNative(1, 2, "a corrupt raw action flag cannot bypass native handling");
        Reload(side, true);
        CheckNative(1, 1, "the native dual reload retains both-hand animation ownership");
        Reload(side);
        Hand(0, 101);
        CheckNative(1, 1, "a shared paired weapon retains native camera handling");
        Hand(0, 100);
        Hand(1, 101, false);
        CheckNative(1, 1, "an inactive other hand cannot authorize a camera exception");
        Hand(1, 101);
        for (unsigned hand = 0; hand < 2; ++hand) {
            firearms[hand] = false;
            CheckNative(1, 1, "both independently held items must be validated native firearms");
            firearms[hand] = true;
        }
        Put(operation + 8, actor + 1);
        CheckNative(1, 1, "a foreign reload owner cannot authorize a camera exception");
        Reload(side);
        Put(operation + 0xc, actor + (side ? 0x30c : 0x374));
        CheckNative(1, 1, "a mismatched reload hand retains native handling");
        Reload(side);
        Put(operation, std::uint32_t(image + 0x24b460));
        Put(operation + 4, side ? 0xeu : 0xfu);
        CheckNative(1, 1, "chamber animation is not classified as an independent reload");
        Reload(side);
        swapRef = true;
        CheckNative(1, 1, "a weapon reference changed during firearm validation fails closed");
        swapRef = false;
        Hand(0, 100);
        Put(controller, std::uintptr_t(0));
        CheckNative(1, 1, "an absent active reload cannot override the action camera");
        Put(actor + 0x440, 1u);
        Put(actor + 0x11d3, std::uint8_t(1));
        Check(CameraAction(actor, 1, 1) == 0,
              "ordinary movement with a verified empty action queue keeps tracked hands");
        Put(actor + 0x440, 0u);
        Put(actor + 0x11d3, std::uint8_t(0));
        Reload(side);
        Put(operation, std::uint32_t(image + 0x24b434));
        CheckNative(1, 1, "an unfamiliar operation vtable cannot override the action camera");
    }
    std::printf("H2 production independent-reload camera: %u checks PASS\n", checks);
}
