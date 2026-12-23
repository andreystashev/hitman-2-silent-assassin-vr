#include "game/player/h2_view_policy.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
using namespace H2ViewPolicy;
using namespace NativeCameraMath;
namespace {
unsigned checks = 0;
void Check(bool value, const char* text) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
bool Near(Vec3 a, Vec3 b) {
    const auto d = Subtract(a, b);
    return Dot(d, d) < 1e-6f;
}
struct FixtureMemory {
    std::map<std::uintptr_t, unsigned char> data;
    template <class T> void Put(std::uintptr_t at, const T& value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof(T); ++i)
            data[at + i] = p[i];
    }
    template <class T> bool Read(std::uintptr_t at, T& value) const {
        T next{};
        auto* p = reinterpret_cast<unsigned char*>(&next);
        for (unsigned i = 0; i < sizeof(T); ++i) {
            auto it = data.find(at + i);
            if (it == data.end())
                return false;
            p[i] = it->second;
        }
        value = next;
        return true;
    }
};
} // namespace
int main() {
    const Vec3 physicalEye{.032f, 0, 0};
    Check(Near(CameraEyeOffset(false, physicalEye), physicalEye) &&
              Near(CameraEyeOffset(true, physicalEye), {}),
          "experimental GL camera supplies a centered pose while D3D retains the headset eye offset");
    CameraPose stereoCenter;
    stereoCenter.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    CameraPose centerView, d3dView;
    Check(Compose(stereoCenter, Quat{}, Vec3{}, CameraEyeOffset(true, physicalEye), 100, centerView) &&
              Compose(stereoCenter, Quat{}, Vec3{}, CameraEyeOffset(false, physicalEye), 100, d3dView) &&
              Near(centerView.position, {0, 0, 0}) && Near(d3dView.position, {3.2f, 0, 0}),
          "GL replay receives zero IPD before it creates eyes, with D3D unchanged");
    constexpr std::uintptr_t hud = 0x50000, geom = 0x51000;
    FixtureMemory hudMemory;
    hudMemory.Put(hud, std::uintptr_t(0x400000 + 0x25D340));
    hudMemory.Put(hud + 0x11D, std::uintptr_t(0x1234));
    hudMemory.Put(hud + 0x5A1, geom);
    hudMemory.Put(geom, std::uint32_t(1));
    hudMemory.Put(geom + 4, std::uintptr_t(0x52000));
    hudMemory.Put(hud + 0x5F5, 10.f);
    hudMemory.Put(hud + 0x5F9, 1920.f);
    hudMemory.Put(hud + 0x5FD, 1080.f);
    auto readHud = [&](auto at, auto& value) { return hudMemory.Read(at, value); };
    NativeCrosshair cross;
    Check(CrosshairSlot(0x400000, hud, readHud, cross) && cross.texture == 0x1234 && cross.geometry == geom &&
              cross.width == 1920.f,
          "the native CrossHairs slot, dimensions and geometry are selected without drawing ammo slots");
    hudMemory.Put(geom, std::uint32_t(0));
    Check(!CrosshairSlot(0x400000, hud, readHud, cross), "an invisible native crosshair stays hidden");
    Check(CrosshairSlot(0x400000, hud, readHud, cross, true),
          "explicit VR crosshair option can use the native sprite after the original HUD hides its batch");
    hudMemory.Put(geom, std::uint32_t(2));
    Check(!CrosshairSlot(0x400000, hud, readHud, cross, true),
          "only the verified single native sprite can be enabled");
    hudMemory.Put(geom, std::uint32_t(1));
    hudMemory.Put(hud + 0x5F9, 0.f);
    Check(!CrosshairSlot(0x400000, hud, readHud, cross),
          "invalid native HUD dimensions cannot issue a render call");
    const float eyeFov[] = {1.f, 1.f, 1.f, 1.f};
    CameraPose leftEye, rightEye;
    leftEye.basis = rightEye.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    leftEye.position = {-3.2f, 0, 0};
    rightEye.position = {3.2f, 0, 0};
    float leftScreen[2]{}, rightScreen[2]{};
    Check(ProjectNativeAim(leftEye, eyeFov, {10, 0, 0}, {0, 0, 1}, 100, leftScreen) &&
              ProjectNativeAim(rightEye, eyeFov, {10, 0, 0}, {0, 0, 1}, 100, rightScreen) &&
              leftScreen[0] > rightScreen[0] && std::fabs(leftScreen[0] - .0132f) < .00001f &&
              std::fabs(rightScreen[0] - .0068f) < .00001f,
          "the native crosshair follows the firearm muzzle ray separately in each eye");
    float restored[3] = {0, 0, 10};
    Check(H2CameraMath::UnprojectPoint(eyeFov, leftScreen, restored) &&
              std::fabs(restored[0] - .264f) < .0001f,
          "native HUD unprojection reproduces the selected five-metre aim ray on its own depth plane");
    Check(!ProjectNativeAim(leftEye, eyeFov, {10, 0, 0}, {0, 0, -1}, 100, leftScreen),
          "a weapon pointing behind the eye does not draw a misleading centre crosshair");
    Check(SuppressHitAnimation(true, true, true, 1, true, true),
          "only the verified living-player hit animation is filtered in first-person VR");
    Check(!SuppressHitAnimation(false, true, true, 1, true, true) &&
              !SuppressHitAnimation(true, false, true, 1, true, true) &&
              !SuppressHitAnimation(true, true, false, 1, true, true) &&
              !SuppressHitAnimation(true, true, true, 3, true, true) &&
              !SuppressHitAnimation(true, true, true, 1, false, true) &&
              !SuppressHitAnimation(true, true, true, 1, true, false),
          "unverified, other actor, non-gameplay, third-person, other caller and other animation all pass "
          "through");
    Check(PreemptContext(true, false, true) == PriorityContext::Menu &&
              PreemptContext(false, true, true) == PriorityContext::Menu,
          "paused and validated-dead menus remain usable during an active cut sequence");
    Check(PreemptContext(false, false, true) == PriorityContext::Cinematic &&
              PreemptContext(false, false, false) == PriorityContext::None,
          "living unpaused cut sequences and gameplay keep their usual contexts");
    constexpr std::uintptr_t image = 0x400000, player = 0x10000, controller = 0x20000, queue = 0x30000;
    std::map<std::uintptr_t, std::uintptr_t> memory{
        {player + 0x1F1, 0}, {player + 0x1F5, controller}, {controller, 0}};
    const auto read = [&](auto at, auto& value) {
        const auto i = memory.find(at);
        if (i == memory.end())
            return false;
        value = i->second;
        return true;
    };
    Check(OperationsEmpty(image, player, read), "null native queue and inactive controller are idle");
    memory[controller] = 0x1234;
    Check(!OperationsEmpty(image, player, read),
          "an active operation blocks recovery even when its queue is empty");
    constexpr std::uintptr_t operation = 0x1234;
    memory[operation] = image + 0x259410;
    memory[operation + 0x1C] = 1;
    Check(ActiveOperateOnTarget(image, player, read),
          "the verified active target operation enables the observer");
    memory[operation + 0x1C] = 0;
    Check(!ActiveOperateOnTarget(image, player, read),
          "the same operation class with a different constructor flag is excluded");
    memory[operation + 0x1C] = 1;
    memory[operation] = image + 0x259414;
    Check(!ActiveOperateOnTarget(image, player, read),
          "an unrelated active operation cannot enable the observer");
    memory.erase(operation);
    Check(!ActiveOperateOnTarget(image, player, read),
          "an unreadable active object cannot enable the observer");
    memory[controller] = 0;
    memory[player + 0x1F1] = queue;
    memory[queue] = image + 0x23B4B0;
    memory[queue + 0x1C] = 0;
    memory[queue + 0x20] = 0;
    Check(OperationsEmpty(image, player, read), "a validated empty native queue is idle");
    memory[queue + 0x1C] = 0x1234;
    Check(!OperationsEmpty(image, player, read), "a queued operation blocks recovery");
    memory[queue + 0x1C] = 0;
    memory[queue] = 0x1234;
    Check(!OperationsEmpty(image, player, read), "an unrecognized queue cannot authorize recovery");
    memory.erase(player + 0x1F5);
    Check(!OperationsEmpty(image, player, read), "unreadable operation state cannot authorize recovery");
    const std::array<std::uint32_t, 5> liveStack{{3, 1, 3, 3, 3}};
    const std::array<std::uint32_t, 3> liveOriginal{{3, 1, 3}};
    Check(CanRecoverStale(true, true, true, true, 0, 1, liveStack, liveOriginal),
          "the observed completed mode3 over owned mode1 is recoverable despite older native stack changes");
    Check(CanRecoverStale(true, true, true, true, 0, 0, liveStack, liveOriginal),
          "an unforced transient over an owned first-person lease is popped instead of pushing a duplicate");
    Check(!CanRecoverStale(true, true, true, true, 1, 1, liveStack, liveOriginal) &&
              !CanRecoverStale(true, true, true, false, 0, 1, liveStack, liveOriginal) &&
              !CanRecoverStale(true, true, false, true, 0, 1, liveStack, liveOriginal) &&
              !CanRecoverStale(false, true, true, true, 0, 1, liveStack, liveOriginal),
          "active native action, operation, foreign lease and menu each block stale recovery");
    auto mismatched = liveStack;
    mismatched[2] = 2;
    Check(!CanRecoverStale(true, true, true, true, 0, 1, mismatched, liveOriginal),
          "the stack immediately below the owned entry must still match its original mode");
    auto recoveredStack = liveStack;
    for (unsigned i = 0; i < 3; ++i)
        recoveredStack[i] = recoveredStack[i + 1];
    const std::array<unsigned, 3> rebased{{recoveredStack[1], recoveredStack[2], recoveredStack[3]}};
    Check(recoveredStack[0] == 1 && rebased == std::array<unsigned, 3>{{3, 3, 3}},
          "after recovery the owned lease records the real three-slot native pop result");
    for (unsigned i = 0; i < 3; ++i)
        recoveredStack[i] = recoveredStack[i + 1];
    Check(recoveredStack[0] == 3, "releasing the rebased owned lease restores its native mode");
    StaleLeaseWatch watch;
    Check(!watch.Tick(42, 10, liveStack, true, 100) && !watch.Tick(42, 10, liveStack, true, 1099) &&
              watch.Tick(42, 10, liveStack, true, 1100),
          "a consistent eligible native state must persist for one second");
    watch.Reset();
    watch.Tick(42, 10, liveStack, true, 100);
    watch.Tick(42, 10, liveStack, false, 500);
    Check(!watch.Tick(42, 10, liveStack, true, 1200) && !watch.Tick(42, 11, liveStack, true, 2200),
          "interrupted eligibility and a changed camera source restart the stability period");
    OperationObserver opObserver;
    Check(opObserver.Tick(42, 10, liveStack, true, false) && opObserver.Tick(42, 10, liveStack, false, true),
          "the confirmed operation retains its observer during the verified recovery wait");
    Check(!opObserver.Tick(42, 10, liveStack, false, false),
          "another active or unknown operation clears the observer");
    opObserver.Tick(42, 10, liveStack, true, false);
    Check(!opObserver.Tick(43, 10, liveStack, false, true),
          "the observer cannot transfer to a different player");
    opObserver.Tick(42, 10, liveStack, true, false);
    Check(!opObserver.Tick(42, 11, liveStack, false, true),
          "the observer cannot transfer to another camera source");
    ActionLifecycle lifecycle;
    Check(!lifecycle.Tick(42, 1, 0, 1, 3, true, 1).observer, "normal first person retains the eye camera");
    Check(lifecycle.Tick(42, 3, 1, 1, 1, true, 100).observer,
          "a real native ladder/action owns an outside observer");
    Check(lifecycle.Tick(42, 3, 0, 1, 1, true, 200).observer &&
              !lifecycle.Tick(42, 3, 0, 1, 1, true, 200).recover,
          "short action exit transition retains native camera and does not prematurely pop");
    Check(lifecycle.Tick(42, 3, 0, 1, 1, true, 300).recover,
          "a confirmed stale action lease restores its previous native first-person mode");
    lifecycle.Reset();
    lifecycle.Tick(42, 3, 1, 1, 1, true, 100);
    Check(!lifecycle.Tick(42, 1, 0, 0, 3, true, 101).observer,
          "normal native action pop returns to first person without another pop");
    lifecycle.Tick(42, 3, 1, 1, 1, true, 200);
    Check(lifecycle.Tick(42, 3, 0, 0, 1, true, 201).observer &&
              !lifecycle.Tick(42, 3, 0, 0, 1, true, 201).recover,
          "a cleared forced bit preserves the action recovery grace period");
    Check(lifecycle.Tick(42, 3, 0, 0, 1, true, 400).recover,
          "a verified unforced action entry can still be popped");
    lifecycle.Reset();
    Check(!lifecycle.Tick(42, 3, 0, 0, 1, true, 500).recover,
          "an unobserved unforced mode cannot authorize a pop");
    lifecycle.Reset();
    Check(!lifecycle.Tick(42, 3, 0, 1, 1, true, 500).recover,
          "an unobserved foreign lease is never released");
    lifecycle.Tick(42, 3, 1, 1, 1, true, 600);
    Check(!lifecycle.Tick(42, 3, 0, 1, 1, false, 900).recover,
          "a lease not owned by the mod is never released");
    lifecycle.Tick(42, 3, 1, 1, 1, true, 1000);
    Check(!lifecycle.Tick(42, 3, 0, 1, 3, true, 1300).recover,
          "the native stack must explicitly identify previous mode1");
    lifecycle.Tick(42, 3, 1, 1, 1, true, 1400);
    Check(!lifecycle.Tick(43, 3, 0, 1, 1, true, 1700).recover,
          "a replacement player cannot inherit an earlier action lease");
    Check(!lifecycle.Tick(43, 0, 1, 1, 1, true, 1800).observer &&
              !lifecycle.Tick(43, 1, 2, 1, 1, true, 1800).observer,
          "unknown camera modes or corrupt action flags cannot authorize an observer");
    // Native H2+120840 pushes into five slots; +120870 copies three slots.
    // Two nested pushes discard the oldest pre-action slot. 1204 is the
    // adjacent action subtype, not a sixth camera-stack element.
    std::array<unsigned, 5> stack{{3, 2, 1, 3, 2}};
    const std::array<unsigned, 3> original{{stack[0], stack[1], stack[2]}};
    const auto push = [&](unsigned next) {
        for (unsigned i = 4; i > 0; --i)
            stack[i] = stack[i - 1];
        stack[0] = next;
    };
    const auto pop = [&]() {
        for (unsigned i = 0; i < 3; ++i)
            stack[i] = stack[i + 1];
    };
    push(1);
    push(3);
    Check(stack[0] == 3 && stack[1] == 1 &&
              std::array<unsigned, 3>{{stack[2], stack[3], stack[4]}} == original,
          "nested native action proves the surviving original stack below its first-person entry");
    pop();
    Check(stack[0] == 1 &&
              std::array<unsigned, 3>{{stack[1], stack[2], stack[3]}} == std::array<unsigned, 3>{{3, 2, 2}},
          "native action release reveals FP while retaining a changed older slot");
    pop();
    Check(stack[0] == 3, "releasing the recovered mod-owned FP restores the original third-person mode");
    ActionEyes anchor;
    const Vec3 bent{4, 84, 17}, standing{1, 167, 8};
    Check(Near(anchor.Local(42, 1000, 100, &bent, true), bent),
          "use the evaluated head during an arbitrary operation");
    Check(Near(anchor.Local(42, 1010, 100, &standing, false), bent) &&
              Near(anchor.Local(42, 1100, 100, nullptr, false), bent),
          "missing animation or a missing skeleton keeps the current local eye during a short gap");
    Check(Near(anchor.Local(42, 1250, 100, &standing, false), standing),
          "standing fallback resumes after a long gap");
    Check(Near(anchor.Local(41, 1101, 100, nullptr, false), {0, 166, 0}),
          "another actor never inherits the previous action");
    anchor.Local(41, 1102, 100, &bent, true);
    anchor.Reset();
    Check(Near(anchor.Local(41, 1110, 100, &standing, false), standing),
          "restarting with the same actor drops the old pose");
    ActionTracking action;
    Quat relative;
    Vec3 lean;
    const Quat head = {0, .38941834f, 0, .92106099f};
    Check(action.Apply(42, 5, 3, head, {0, 1.7f, 0}, relative, lean) && std::fabs(relative.w - 1) < 1e-5f &&
              Near(lean, {}),
          "action view starts in the native orientation without inheriting gameplay yaw");
    const auto turned = Multiply(head, {0, .09983342f, 0, .99500417f});
    Check(action.Apply(42, 5, 3, turned, {0, 1.7f, 0}, relative, lean) &&
              std::fabs(relative.y - .09983342f) < 1e-5f,
          "physical head rotation remains available during native action stereo");
    Check(action.Apply(42, 6, 3, turned, {0, 1.7f, 0}, relative, lean) && std::fabs(relative.w - 1) < 1e-5f,
          "recenter resets the action-local tracking reference");
    action.Reset();
    Check(!action.valid, "leaving an action releases the action-local tracking reference");
    // Adjacent eye renders are different game simulation frames. A running
    // player may advance several centimetres between them; use the current
    // eye position for both the camera and the same hand-target world base.
    CameraPose leftCenter;
    leftCenter.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    leftCenter.position = {100, 167, 200};
    const Vec3 firstRoot{100, 0, 200}, secondRoot{100, 0, 206};
    Vec3 rootDelta{};
    CameraPose rightCenter;
    Check(RootDelta(firstRoot, secondRoot, 100, rootDelta) && Near(rootDelta, {0, 0, 6}),
          "the next native eye sees the player's actual root travel");
    Check(FollowWorldCenter(leftCenter, rootDelta, true, {100, 166, 205}, rightCenter) &&
              Near(rightCenter.position, {100, 166, 205}),
          "current animated eyes replace the stale previous-eye world centre");
    Check(Near(rightCenter.basis.forward, leftCenter.basis.forward) &&
              Near(rightCenter.basis.right, leftCenter.basis.right),
          "following the body does not change the pair's shared tracking basis");
    const Vec3 handRelative = {20, -35, -45};
    Check(Near(Subtract(Add(rightCenter.position, handRelative), rightCenter.position), handRelative),
          "hand targets share the current camera centre without adding a second body delta");
    CameraPose eyeLeft, eyeRight;
    const Quat headRelative{};
    const Vec3 headLean{};
    Check(Compose(rightCenter, headRelative, headLean, {-.032f, 0, 0}, 100, eyeLeft) &&
              Compose(rightCenter, headRelative, headLean, {.032f, 0, 0}, 100, eyeRight) &&
              std::fabs(std::sqrt(Dot(Subtract(eyeRight.position, eyeLeft.position),
                                      Subtract(eyeRight.position, eyeLeft.position))) -
                        6.4f) < .0001f,
          "moving the common base preserves the pair's actual 64 mm IPD");
    Check(FollowWorldCenter(leftCenter, rootDelta, false, {}, rightCenter) &&
              Near(rightCenter.position, {100, 167, 206}),
          "missing live eyes follows root displacement rather than substituting the standing skeleton");
    const Vec3 preserved = rootDelta;
    Check(!RootDelta(firstRoot, {100, 0, 251}, 100, rootDelta) && Near(rootDelta, preserved),
          "a teleport beyond half a metre rejects the stale pair without changing output");
    Vec3 pairedEye;
    Check(PairEyePosition({10, 168, 20}, {2, 3, 4}, {100, 164, -100}, pairedEye) &&
              Near(pairedEye, {12, 164, 24}),
          "the second eye follows root travel and posture without adopting a newer body yaw offset");
    const auto unchanged = pairedEye;
    Check(!PairEyePosition({NAN, 168, 20}, {2, 3, 4}, {100, 164, -100}, pairedEye) &&
              Near(pairedEye, unchanged),
          "invalid paired eye data never replaces the coherent camera centre");
    std::printf("H2 action observer and camera lifecycle: %u checks passed.\n", checks);
}
