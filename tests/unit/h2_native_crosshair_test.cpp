#include "game/ui/h2_native_crosshair.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace H2NativeCrosshair;
unsigned checks = 0;
void Check(bool v, const char* text) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
int main() {
    Sprite source{{0, 0, 0, .25f, .5f, 0, .5f, 0, 0}, 0xffffffff}, out;
    const float symmetric[] = {1, 1, 1, 1}, left[] = {.8f, 1.2f, .9f, 1.1f}, right[] = {1.2f, .8f, 1.1f, .9f};
    Check(Layout(source, symmetric, 10, 16, 12, 640, 480, out) && std::fabs(out.values[7] - .5f) < 1e-6f &&
              std::fabs(out.values[8] - .5f) < 1e-6f,
          "uninitialised sprite extents rebuilt from native pixel dimensions");
    Sprite a, b;
    Check(Layout(source, left, 10, 16, 12, 640, 480, a) && Layout(source, right, 10, 16, 12, 640, 480, b) &&
              std::fabs(a.values[7] - b.values[7]) < 1e-6f && std::fabs(a.values[8] - b.values[8]) < 1e-6f,
          "asymmetric eyes retain equal native sprite size");
    Check(!std::memcmp(source.values, out.values, 7 * sizeof(float)) && source.color == out.color &&
              source.values[7] == 0,
          "native sprite position UV colour and source are preserved");
    const auto previous = out;
    Check(!Layout(source, left, 10, 0, 12, 640, 480, out) && !std::memcmp(&out, &previous, sizeof out),
          "invalid size fails atomically");
    Check(!Layout(source, left, 10, 1000, 12, 640, 480, out) &&
              !Layout(source, left, 0, 16, 12, 640, 480, out),
          "invalid dimensions and depth rejected");
    source.values[0] = std::numeric_limits<float>::quiet_NaN();
    Check(!Layout(source, left, 10, 16, 12, 640, 480, out), "corrupt native geometry rejected");
    NativeCameraMath::CameraPose eye;
    eye.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    const Ray leftGun{{-10, 0, 0}, {-.4f, 0, .91651514f}, 7, 100, true};
    const Ray rightGun{{10, 0, 0}, {.4f, 0, .91651514f}, 7, 101, true};
    float l[2]{}, r[2]{};
    Check(ProjectAim(eye, symmetric, leftGun, 7, 100, l) && ProjectAim(eye, symmetric, rightGun, 7, 100, r) &&
              l[0] < 0 && r[0] > 0 && std::fabs(l[0] + r[0]) < 1e-6f && std::fabs(l[1] - r[1]) < 1e-6f,
          "two mirrored firearms project to independent opposite reticles");
    auto moved = leftGun;
    moved.direction = {0, 0, 1};
    float ml[2]{}, unchanged[2]{};
    Check(ProjectAim(eye, symmetric, moved, 7, 100, ml) &&
              ProjectAim(eye, symmetric, rightGun, 7, 100, unchanged) && std::fabs(ml[0] - l[0]) > .1f &&
              !std::memcmp(r, unchanged, sizeof r),
          "moving left firearm cannot replace right aim direction");
    auto inactive = leftGun;
    inactive.active = false;
    Check(!ProjectAim(eye, symmetric, inactive, 7, 100, l) && ProjectAim(eye, symmetric, rightGun, 7, 100, r),
          "one actual firearm produces one reticle, no tracked support-hand reticle");
    auto foreign = rightGun;
    foreign.player = 8;
    Check(!ProjectAim(eye, symmetric, foreign, 7, 100, l), "foreign actor ray is rejected");
    auto absent = rightGun;
    absent.weapon = 0;
    Check(!ProjectAim(eye, symmetric, absent, 7, 100, l), "missing weapon cannot create a reticle");
    auto backwards = rightGun;
    backwards.direction = {0, 0, -1};
    Check(!ProjectAim(eye, symmetric, backwards, 7, 100, l),
          "gun behind the eye does not leave a forward reticle");
    NativeCameraMath::Vec3 aimPoint;
    Check(AimCameraPoint(eye, rightGun, 7, 100, aimPoint) && aimPoint.z > 400 && aimPoint.x > 200,
          "GL reticle uses the same owned firearm five-metre camera-space aim point");
    auto replaySprite = a;
    NativeCameraMath::Vec3 nativePosition{aimPoint.x * 10 / aimPoint.z, aimPoint.y * 10 / aimPoint.z, 10};
    const auto originalReplaySprite = replaySprite;
    Check(PlaceReplayAtAim(replaySprite, nativePosition, 10, aimPoint) &&
              std::fabs(nativePosition.x - aimPoint.x) < .001f &&
              std::fabs(nativePosition.z - aimPoint.z) < .001f &&
              std::fabs(replaySprite.values[7] / nativePosition.z - originalReplaySprite.values[7] / 10) <
                  .00001f,
          "GL sprite leaves the near HUD plane while preserving its intended aim ray and angular size");
    Check(!std::memcmp(replaySprite.values + 3, originalReplaySprite.values + 3, 4 * sizeof(float)) &&
              replaySprite.color == originalReplaySprite.color,
          "GL reticle retains native UVs and colour at the corrected stereo depth");
    const auto beforeReplay = replaySprite;
    const auto beforePosition = nativePosition;
    Check(!PlaceReplayAtAim(replaySprite, nativePosition, 10, aimPoint) &&
              !std::memcmp(&beforeReplay, &replaySprite, sizeof replaySprite) &&
              nativePosition.x == beforePosition.x && nativePosition.z == beforePosition.z,
          "inconsistent native depth fails atomically");
    Check(DrawFlags(false) == 0x501502F9u && DrawFlags(true) == (DrawFlags(false) | 0x20000u),
          "D3D reticle flags stay native; GL retains no depth writes and draws marker on top at real target "
          "depth");
    // One shared paired-pistol item still has two distinct physical muzzle
    // rays; do not deduplicate by item pointer or accidentally pick the right.
    auto sharedLeft = leftGun;
    sharedLeft.weapon = rightGun.weapon;
    Check(ProjectAim(eye, symmetric, sharedLeft, 7, 100, l) &&
              ProjectAim(eye, symmetric, rightGun, 7, 100, r) && l[0] < r[0],
          "paired Silverballer item retains both independently published rays");
    Queue queue;
    auto* e0l = queue.Prepare(0, 0, 91, a, {-1, 0, 10});
    auto* e0r = queue.Prepare(0, 1, 91, a, {1, 0, 10});
    auto* e1l = queue.Prepare(1, 0, 91, b, {-2, 0, 10});
    auto* e1r = queue.Prepare(1, 1, 91, b, {2, 0, 10});
    Check(e0l && e0r && e1l && e1r && e0l != e0r && e0l != e1l && e0r != e1r && e1l != e1r,
          "four persistent queue records separate both hands and eyes");
    Check(e0l->geometry.count == 1 && e0r->geometry.count == 1 && e1l->geometry.count == 1 &&
              e1r->geometry.count == 1 && e0l->geometry.vertices == &e0l->sprite &&
              e0r->geometry.vertices == &e0r->sprite && e1l->geometry.vertices == &e1l->sprite &&
              e1r->geometry.vertices == &e1r->sprite,
          "each deferred GEOMTEX points to its own persistent native sprite");
    const auto savedLeft = e0l->sprite;
    const auto savedRight = e0r->sprite;
    auto changed = a;
    changed.values[7] *= 2;
    Check(!queue.Prepare(0, 0, 91, changed, {20, 0, 10}) &&
              !std::memcmp(&e0l->sprite, &savedLeft, sizeof savedLeft) && e0l->position.x == -1,
          "repeated draw in same eye pair cannot overwrite queued left sprite");
    auto* next = queue.Prepare(0, 0, 92, changed, {-3, 0, 10});
    Check(next == e0l && next->geometry.vertices == &next->sprite &&
              next->sprite.values[7] == changed.values[7] &&
              !std::memcmp(&e0r->sprite, &savedRight, sizeof savedRight) && e0r->position.x == 1 &&
              e1l->position.x == -2 && e1r->position.x == 2,
          "next pair reuses stable slot without changing other hand or eye");
    Check(!queue.Prepare(2, 0, 93, a, {}) && !queue.Prepare(0, 2, 93, a, {}) &&
              !queue.Prepare(0, 0, 93, a, {std::numeric_limits<float>::quiet_NaN(), 0, 0}) && e0l->pair == 92,
          "invalid eye hand or position cannot alias an existing queue slot");
    Check(!std::memcmp(e0l->sprite.values, a.values, 7 * sizeof(float)) && e0l->sprite.color == a.color &&
              !std::memcmp(e0r->sprite.values, a.values, 7 * sizeof(float)) && e0r->sprite.color == a.color,
          "both hands preserve identical native artwork UV colour and local position");
    std::printf("Native crosshair geometry and independent hand queues: %u checks PASS\n", checks);
}
