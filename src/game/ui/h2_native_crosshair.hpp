#pragma once
#include "game/player/h2_view_policy.hpp"
#include <array>
#include <cstring>

namespace H2NativeCrosshair {
// Native GEOMTEX sprite, EXE+1621F9 and +162630: xyz, UV rectangle,
// camera-plane width/height and colour. Preserve the game's UV/colour.
struct Sprite {
    float values[9]{};
    std::uint32_t color = 0;
};
static_assert(sizeof(Sprite) == 40, "native crosshair sprite stride");
struct Ray {
    NativeCameraMath::Vec3 muzzle{}, direction{};
    std::uintptr_t player = 0, weapon = 0;
    bool active = false;
};
inline bool AimCameraPoint(const NativeCameraMath::CameraPose& camera, const Ray& ray, std::uintptr_t player,
                           float units, NativeCameraMath::Vec3& output) {
    using namespace NativeCameraMath;
    if (!player || !ray.active || ray.player != player || !ray.weapon || !ValidatePose(camera) ||
        !Finite(ray.muzzle) || !Finite(ray.direction) || !std::isfinite(units) || units <= 0)
        return false;
    const float length = std::sqrt(Dot(ray.direction, ray.direction));
    if (!std::isfinite(length) || length < .9f || length > 1.1f)
        return false;
    const auto relative =
        Subtract(Add(ray.muzzle, Scale(ray.direction, 5.f * units / length)), camera.position);
    const Vec3 next{Dot(relative, camera.basis.right), Dot(relative, camera.basis.up),
                    Dot(relative, camera.basis.forward)};
    if (!Finite(next) || next.z < .1f * units)
        return false;
    output = next;
    return true;
}
inline bool ProjectAim(const NativeCameraMath::CameraPose& eye, const float* fov, const Ray& ray,
                       std::uintptr_t player, float units, float (&output)[2]) {
    return player && ray.active && ray.player == player && ray.weapon &&
           H2ViewPolicy::ProjectNativeAim(eye, fov, ray.muzzle, ray.direction, units, output);
}
struct Geometry {
    std::uint32_t count = 1;
    Sprite* vertices = nullptr;
};
struct QueuedSprite {
    std::uint64_t pair = 0;
    bool submitted = false;
    Sprite sprite;
    Geometry geometry;
    NativeCameraMath::Vec3 position{};
};
// Native draw queues retain GEOMTEX and sprite pointers. Reserve an independent
// permanent object for each eye AND actual firearm hand; a left muzzle cannot
// overwrite the right sprite while either native draw is still pending.
class Queue {
    std::array<std::array<QueuedSprite, 2>, 2> slots{};

  public:
    Queue() = default;
    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;
    QueuedSprite* Prepare(unsigned eye, unsigned hand, std::uint64_t pair, const Sprite& sprite,
                          NativeCameraMath::Vec3 position) {
        if (eye >= slots.size() || hand >= slots[0].size() || !NativeCameraMath::Finite(position))
            return nullptr;
        auto& slot = slots[eye][hand];
        if (slot.submitted && slot.pair == pair)
            return nullptr;
        slot.sprite = sprite;
        slot.position = position;
        slot.geometry = {1, &slot.sprite};
        slot.pair = pair;
        slot.submitted = true;
        return &slot;
    }
};
inline bool Layout(const Sprite& native, const float* fov, float depth, int pixelWidth, int pixelHeight,
                   float viewportWidth, float viewportHeight, Sprite& output) {
    if (!NativeCameraMath::ValidFov(fov) || !std::isfinite(depth) || depth <= 0 || pixelWidth <= 0 ||
        pixelHeight <= 0 || !std::isfinite(viewportWidth) || !std::isfinite(viewportHeight) ||
        viewportWidth <= 0 || viewportHeight <= 0 || pixelWidth > viewportWidth ||
        pixelHeight > viewportHeight)
        return false;
    for (float value : native.values)
        if (!std::isfinite(value))
            return false;
    auto next = native;
    // A size is a ray difference; using Unproject(size) alone would add the
    // asymmetric eye's optical-centre offset to the sprite dimensions.
    next.values[7] = depth * (fov[0] + fov[1]) * pixelWidth / viewportWidth;
    next.values[8] = depth * (fov[2] + fov[3]) * pixelHeight / viewportHeight;
    if (!std::isfinite(next.values[7]) || !std::isfinite(next.values[8]) || next.values[7] <= 0 ||
        next.values[8] <= 0)
        return false;
    output = next;
    return true;
}
// GL replays the native camera-space GEOMTEX with each eye's IPD. Keeping the
// sprite on the original near HUD plane makes its parallax much larger than
// the firearm's five-metre reference target. Move the complete native sprite
// homogeneously to that target plane, retaining its angular size and artwork.
inline bool PlaceReplayAtAim(Sprite& sprite, NativeCameraMath::Vec3& position, float nativeDepth,
                             NativeCameraMath::Vec3 aim) {
    using namespace NativeCameraMath;
    if (!Finite(position) || !Finite(aim) || !std::isfinite(nativeDepth) || nativeDepth <= 0 || aim.z <= 0 ||
        std::fabs(position.z - nativeDepth) > std::fmax(.001f, nativeDepth * .001f))
        return false;
    const float scale = aim.z / nativeDepth;
    if (!std::isfinite(scale) || scale <= 0)
        return false;
    auto next = sprite;
    const auto at = Scale(position, scale);
    for (unsigned i : {0u, 1u, 2u, 7u, 8u}) {
        next.values[i] *= scale;
        if (!std::isfinite(next.values[i]))
            return false;
    }
    if (!Finite(at) || next.values[7] <= 0 || next.values[8] <= 0)
        return false;
    // Locate and the same eye's Project/Unproject should describe this ray.
    // Decline inconsistent native layout instead of silently aiming elsewhere.
    const float tolerance = std::fmax(.01f, aim.z * .001f);
    if (std::fabs(at.x - aim.x) > tolerance || std::fabs(at.y - aim.y) > tolerance)
        return false;
    sprite = next;
    position = at;
    return true;
}
inline constexpr std::uint32_t DrawFlags(bool openGlReplay) {
    // RenderOpenGL+5521: 40000 disables depth writes; +5550: 20000 selects
    // GL_ALWAYS. The marker remains a visible HUD direction aid at its real
    // stereo target depth, rather than becoming an occlusion/collision query.
    return openGlReplay ? 0x501702F9u : 0x501502F9u;
}
} // namespace H2NativeCrosshair
