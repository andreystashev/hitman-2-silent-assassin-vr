#include "game/player/h2_animation_state.hpp"
#include <cstdio>
#include <cstdlib>
#include <map>
namespace {
unsigned checks = 0;
void Check(bool value, const char* message) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
} // namespace
int main() {
    constexpr std::uintptr_t image = 0x400000, player = 0x10000, controller = 0x20000, action = 0x30000;
    std::map<std::uintptr_t, std::uintptr_t> memory{{player, image + 0x258B60},
                                                    {player + 0x1F5, controller},
                                                    {controller, action},
                                                    {action, image + 0x24B430},
                                                    {action + 4, 0xD},
                                                    {action + 8, player},
                                                    {action + 0xC, player + 0x374}};
    auto read = [&](auto at, auto& value) {
        const auto i = memory.find(at);
        if (i == memory.end())
            return false;
        value = static_cast<decltype(value + 0)>(i->second);
        return true;
    };
    H2AnimationState::Ownership out{};
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3 && out.kind == 0xD,
          "right reload preserves both native authored arms");
    Check(H2AnimationState::IndependentRightReload(out, true, 100, true, 101, true),
          "two distinct firearms give native right reload ownership to the right arm only");
    Check(!H2AnimationState::IndependentRightReload(out, true, 100, true, 100, true) &&
              !H2AnimationState::IndependentRightReload(out, true, 100, false, 101, true) &&
              !H2AnimationState::IndependentRightReload(out, true, 100, true, 101, false) &&
              !H2AnimationState::IndependentRightReload({3, 0xC, false}, true, 100, true, 101, true) &&
              !H2AnimationState::IndependentRightReload({3, 0xD, true}, true, 100, true, 101, true),
          "same item, missing hand, nonfirearm, wrong kind and dual action retain native ownership");
    Check(H2AnimationState::NativeScopedReload(out, true) &&
              !H2AnimationState::NativeScopedReload(out, false) &&
              !H2AnimationState::NativeScopedReload({3, 0xC, false}, true) &&
              !H2AnimationState::NativeScopedReload({3, 0xD, true}, true),
          "verified right scoped firearm uses the complete original reload clip only");
    memory[action + 4] = 0xC;
    memory[action + 0xC] = player + 0x30C;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3,
          "left reload preserves supporting arm animation");
    Check(H2AnimationState::IndependentLeftReload(out, true, 100, true, 101, true),
          "native left reload can leave a distinct right firearm tracked");
    Check(!H2AnimationState::IndependentLeftReload(out, true, 100, true, 100, true) &&
              !H2AnimationState::IndependentLeftReload(out, true, 100, true, 101, false) &&
              !H2AnimationState::IndependentLeftReload({3, 0xD, false}, true, 100, true, 101, true),
          "same item, nonfirearm and right reload retain their native ownership");
    memory[action] = image + 0x25932C;
    memory[action + 4] = 0xC;
    memory[action + 0xC] = player + 0x30C;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3 && out.dualReload,
          "H2 dual-reload left action retains both native arms");
    Check(!H2AnimationState::IndependentLeftReload(out, true, 100, true, 101, true),
          "the derived two-hand native clip is never split");
    memory[action + 4] = 0xD;
    memory[action + 0xC] = player + 0x374;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3 && out.dualReload,
          "H2 dual-reload right action retains both native arms");
    memory[action + 4] = 0x1000000A;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3 && out.dualReload,
          "H2 paired-pistol reload kind owns its complete clip");
    memory[action + 0xC] = player + 0x30C;
    Check(!H2AnimationState::Capture(image, player, read, out),
          "paired-pistol right-hand action rejects the opposite hand");
    memory[action] = image + 0x24B460;
    memory[action + 4] = 0xE;
    memory[action + 0xC] = player + 0x374;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 2,
          "right chamber yields the right hand only");
    Check(H2AnimationState::TrackChamberWrist(out, 1, true) &&
              !H2AnimationState::TrackChamberWrist(out, 0, true) &&
              !H2AnimationState::TrackChamberWrist(out, 1, false),
          "right firearm stays tracked during chamber only");
    memory[action + 4] = 0xF;
    memory[action + 0xC] = player + 0x30C;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 1,
          "left chamber yields the left hand only");
    Check(H2AnimationState::TrackChamberWrist(out, 0, true) &&
              !H2AnimationState::TrackChamberWrist({3, 0xC, false}, 0, true),
          "left chamber tracks only its owned firearm; reload stays native");
    const auto saved = out;
    memory[action + 0xC] = player + 0x374;
    Check(!H2AnimationState::Capture(image, player, read, out) && out.hands == saved.hands,
          "wrong native hand is rejected without changing output");
    memory[action + 0xC] = player + 0x30C;
    memory[action + 8] = player + 4;
    Check(!H2AnimationState::Capture(image, player, read, out),
          "foreign actor action cannot own the player's arms");
    memory[action + 8] = player;
    memory[action] = image + 0x24B430;
    Check(!H2AnimationState::Capture(image, player, read, out), "reload class cannot masquerade as chamber");
    memory[action] = image + 0x24B460;
    memory[player] = 0;
    Check(!H2AnimationState::Capture(image, player, read, out), "foreign player type rejected");
    memory[player] = image + 0x258B60;
    memory[controller] = 0;
    Check(!H2AnimationState::Capture(image, player, read, out),
          "idle controller preserves normal tracked arms");
    memory[controller] = action;
    memory[action] = image + 0x259274;
    memory[action + 4] = 0x10000007;
    memory[action + 0x10] = player;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3,
          "native first-person knife action owns both arms");
    memory[action + 0x10] = player + 4;
    Check(!H2AnimationState::Capture(image, player, read, out), "knife action must belong to this player");
    memory[action] = image + 0x259580;
    memory[action + 4] = 0x10000017;
    memory[action + 8] = player;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3,
          "native fist action owns both arms");
    memory[action] = image + 0x2595C0;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3,
          "native club swing owns both arms");
    memory[action + 4] = 0x10000018;
    Check(!H2AnimationState::Capture(image, player, read, out),
          "unrelated action kind cannot own arms by class alone");
    constexpr std::uintptr_t gunClip = 0x71000, rifleClip = 0x72000, closeClip = 0x73000, fistClip = 0x74000;
    memory[player + 0xDD8] = gunClip;
    memory[player + 0xDDC] = rifleClip;
    memory[player + 0xDE4] = closeClip;
    memory[player + 0xDD4] = fistClip;
    memory[action] = image + 0x2591F0;
    memory[action + 4] = 0x10000001;
    memory[action + 0xC] = player;
    for (auto clip : {gunClip, rifleClip, closeClip}) {
        memory[action + 0x10] = clip;
        Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3 && out.kind == 0x10000001,
              "native gun/rifle strike action owns both arms while the action runs");
    }
    memory[action + 0x10] = rifleClip + 8;
    Check(!H2AnimationState::Capture(image, player, read, out),
          "unknown clip cannot turn generic kind-1 action into a weapon strike");
    memory[action + 0x10] = rifleClip;
    memory[action + 0xC] = player + 4;
    Check(!H2AnimationState::Capture(image, player, read, out),
          "another actor's rifle strike cannot own player arms");
    memory[action + 0xC] = player;
    unsigned strikeReads = 0;
    auto changingStrike = [&](auto at, auto& value) {
        if (at == action + 0x10 && ++strikeReads == 2) {
            value = gunClip;
            return true;
        }
        return read(at, value);
    };
    Check(!H2AnimationState::Capture(image, player, changingStrike, out),
          "changing rifle clip cannot acquire ownership");
    memory[action] = image + 0x2591C8;
    memory[action + 8] = player;
    memory[action + 0xC] = fistClip;
    Check(H2AnimationState::Capture(image, player, read, out) && out.hands == 3,
          "native unarmed strike also keeps its authored arms");
    memory[action + 0xC] = gunClip;
    Check(!H2AnimationState::Capture(image, player, read, out), "unarmed action rejects gun animation");
    memory[action] = image + 0x24B430;
    memory[action + 4] = 0xD;
    memory[action + 8] = player;
    memory[action + 0xC] = player + 0x374;
    unsigned kindReads = 0;
    const auto unstable = [&](auto at, auto& value) {
        if (at == action + 4 && ++kindReads == 2) {
            value = 0;
            return true;
        }
        return read(at, value);
    };
    const auto prior = out;
    Check(!H2AnimationState::Capture(image, player, unstable, out) && out.hands == prior.hands &&
              out.kind == prior.kind,
          "an action changing during capture cannot overwrite the output");
    // Exact H2 animation-list layout with a strike that survives its action.
    constexpr std::uintptr_t list = 0x50000, playback = 0x60000, node = playback + 120, clip = 0x70000;
    memory[controller] = 0;
    memory[player + 0x18] = list;
    memory[list] = image + 0x23B4B0;
    memory[list + 0x18] = 33;
    memory[list + 0x1C] = node;
    memory[node + 4] = 0;
    memory[playback + 0x74] = player;
    memory[playback + 0x70] = clip;
    memory[playback + 0x44] = 1;
    for (auto off : {0xDC0, 0xDC4, 0xDD4, 0xDD8, 0xDDC, 0xDE4, 0xE54, 0xE64, 0xE6C})
        memory[player + off] = 0;
    memory[player + 0xDC4] = clip;
    Check(H2AnimationState::CaptureMeleeTail(image, player, read, out) && out.hands == 3,
          "native knife playback tail owns arms after action completion");
    memory[player + 0xDC4] = 0;
    for (auto offset : {0xDD8, 0xDDC, 0xDE4}) {
        memory[player + offset] = clip;
        Check(H2AnimationState::CaptureMeleeTail(image, player, read, out) && out.hands == 3,
              "gun or rifle playback tail preserves native arms after action ends");
        memory[player + offset] = 0;
    }
    memory[player + 0xDC4] = clip;
    memory[playback + 0x44] = 0;
    Check(!H2AnimationState::CaptureMeleeTail(image, player, read, out),
          "zero active playback channels does not own arms");
    memory[playback + 0x44] = 0xFFFFFFFEu;
    Check(!H2AnimationState::CaptureMeleeTail(image, player, read, out),
          "negative two non-playing state does not own arms");
    memory[playback + 0x44] = 0xFFFFFFFFu;
    Check(!H2AnimationState::CaptureMeleeTail(image, player, read, out), "finished playback returns arms");
    memory[playback + 0x44] = 1;
    memory[playback + 0x74] = player + 4;
    Check(!H2AnimationState::CaptureMeleeTail(image, player, read, out), "foreign playback cannot own arms");
    memory[playback + 0x74] = player;
    memory[playback + 0x70] = clip + 4;
    Check(!H2AnimationState::CaptureMeleeTail(image, player, read, out),
          "unrelated animation clip is ignored");
    memory[playback + 0x70] = clip;
    memory[list + 0x18] = 32;
    Check(!H2AnimationState::CaptureMeleeTail(image, player, read, out),
          "unverified list geometry is rejected");
    memory[list + 0x18] = 33;
    memory[controller] = action;
    Check(!H2AnimationState::CaptureMeleeTail(image, player, read, out),
          "active unknown action is never replaced by tail ownership");
    memory[controller] = 0;
    unsigned playbackReads = 0;
    auto changing = [&](auto at, auto& value) {
        if (at == playback + 0x44 && ++playbackReads == 2) {
            value = 0xFFFFFFFFu;
            return true;
        }
        return read(at, value);
    };
    Check(!H2AnimationState::CaptureMeleeTail(image, player, changing, out),
          "changing playback is rejected before ownership");
    using namespace NativeCameraMath;
    CameraPose weapon{}, support{}, tracked{}, rebased{};
    weapon.position = {10, 20, 30};
    support.position = {40, 25, 32};
    tracked.position = {100, 120, 130};
    Check(H2AnimationState::RebaseSupport(weapon, tracked, support, rebased) &&
              std::fabs(rebased.position.x - 130) < .001f && std::fabs(rebased.position.y - 125) < .001f &&
              std::fabs(rebased.position.z - 132) < .001f,
          "reload support keeps the native clip offset when the firearm wrist translates");
    Quat turn{0, std::sin(.5f), 0, std::cos(.5f)};
    tracked.basis = {Rotate(turn, weapon.basis.forward), Rotate(turn, weapon.basis.up),
                     Rotate(turn, weapon.basis.right)};
    Check(H2AnimationState::RebaseSupport(weapon, tracked, support, rebased),
          "reload support follows a rotated firearm wrist");
    const auto expected = Add(tracked.position, Rotate(turn, Subtract(support.position, weapon.position)));
    const auto delta = Subtract(rebased.position, expected);
    Check(Dot(delta, delta) < .00001f,
          "support movement is relative to the firearm, not fixed in world space");
    const auto priorPose = rebased;
    tracked.basis.right = {0, 0, 0};
    Check(!H2AnimationState::RebaseSupport(weapon, tracked, support, rebased) &&
              rebased.position.x == priorPose.position.x,
          "invalid tracking leaves the native reload result untouched");
    Check(H2AnimationState::SingleReloadItem(1, false, 0, true, 123) &&
              H2AnimationState::SingleReloadItem(0, true, 123, false, 0),
          "one verified firearm allows the matching reload hand");
    Check(!H2AnimationState::SingleReloadItem(0, false, 0, true, 123) &&
              !H2AnimationState::SingleReloadItem(1, true, 456, true, 123),
          "wrong hand or a second distinct item keeps the native dual-item clip");
    Check(H2AnimationState::SingleReloadItem(1, true, 123, true, 123) &&
              !H2AnimationState::SingleReloadItem(1, false, 0, true, 0),
          "two hands on the same item are one weapon, but empty references are not");
    using NativeRigMath::Bone;
    const std::uint32_t parents[9] = {0, 0, 1, 2, 0, 4, 5, 3, 6};
    Bone authored[9]{}, solved[9]{};
    authored[1].position = {-15, 150, 0};
    authored[2].position = {-15, 130, 10};
    authored[3].position = {-15, 110, 0};
    authored[4].position = {15, 150, 0};
    authored[5].position = {15, 130, 10};
    authored[6].position = {15, 110, 0};
    authored[7].position = {-15, 110, -3};
    authored[8].position = {15, 110, -3};
    const H2AnimationState::Arm arms[2] = {{1, 2, 3}, {4, 5, 6}};
    CameraPose rightTarget{authored[6].basis, {15, 112, 2}};
    Check(H2AnimationState::SolveReload(authored, parents, 9, arms, 1, rightTarget, solved),
          "single right-hand firearm follows its controller while preserving native left reload");
    CameraPose actualRight{solved[6].basis, solved[6].position},
        nativeRight{authored[6].basis, authored[6].position},
        nativeLeft{authored[3].basis, authored[3].position}, expectedLeft;
    Check(H2AnimationState::RebaseSupport(nativeRight, actualRight, nativeLeft, expectedLeft) &&
              NativeArmMath::Length(Subtract(solved[3].position, expectedLeft.position)) < .02f,
          "left support follows the solved actual right wrist");
    const auto originalLeftFinger =
        NativeRigMath::Inverse(authored[3].basis, Subtract(authored[7].position, authored[3].position));
    const auto solvedLeftFinger =
        NativeRigMath::Inverse(solved[3].basis, Subtract(solved[7].position, solved[3].position));
    Check(NativeArmMath::Length(Subtract(originalLeftFinger, solvedLeftFinger)) < .001f,
          "support-hand fingers keep their native reload pose");
    CameraPose leftTarget{authored[3].basis, {-15, 112, 2}};
    Check(H2AnimationState::SolveReload(authored, parents, 9, arms, 0, leftTarget, solved),
          "single left-hand firearm follows its controller while preserving native right reload");
    Bone unchanged[9]{};
    std::memcpy(unchanged, authored, sizeof authored);
    leftTarget.basis.right = {0, 0, 0};
    Check(!H2AnimationState::SolveReload(authored, parents, 9, arms, 0, leftTarget, unchanged) &&
              !std::memcmp(unchanged, authored, sizeof authored),
          "untracked weapon hand cannot partially modify the original reload clip");
    std::printf("H2 authored animation ownership: %u checks passed.\n", checks);
}
