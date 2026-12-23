#include "game/player/native_head_skin_torso.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace NativeHeadSkinTorso;
namespace {
unsigned checks = 0;
void Check(bool ok, const char* text) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
Vec3 Point(const Matrix& matrix, Vec3 point) {
    return Add(Transform(matrix, point), {matrix.values[3], matrix.values[7], matrix.values[11]});
}
bool Near(Vec3 a, Vec3 b) {
    const auto d = Subtract(a, b);
    return Dot(d, d) < 1e-5f;
}
} // namespace
int main() {
    std::array<Definition, 72> definitions{};
    definitions[4].parent = 3;
    std::memcpy(definitions[3].name, "SPINE_1", 8);
    std::memcpy(definitions[4].name, "NECK", 5);
    for (float pitch : {-.5f, -.17f, 0.f, .17f, .5f})
        for (float yaw : {-.8f, 0.f, .8f}) {
            std::array<Matrix, 72> palette;
            const float cp = std::cos(pitch), sp = std::sin(pitch), cy = std::cos(yaw), sy = std::sin(yaw);
            const Matrix source = {{cy, sy * sp, sy * cp, 0, 0, cp, -sp, 0, -sy, cy * sp, cy * cp, 0}};
            for (auto& matrix : palette)
                matrix = source;
            const auto before = palette;
            const Vec3 pivot = {2, 150, -4};
            float angle = -1;
            Check(Upright(palette.data(), 72, definitions.data(), 3, 4, pivot, angle),
                  "native spine pitch removed while retaining model-space yaw");
            Check(std::fabs(angle - std::fabs(pitch)) < .001f, "correction measures only upper torso tilt");
            Check(Near(Transform(palette[3], {0, 1, 0}), {0, 1, 0}),
                  "upper spine no longer follows independent native mouse pitch");
            for (unsigned i = 0; i < 72; ++i)
                if (i != 3 && i != 4)
                    Check(!std::memcmp(&palette[i], &before[i], sizeof(Matrix)),
                          "hand/finger/clavicle/leg palettes stay byte-identical");
            const Vec3 atNeck = {cy * pivot.x - sy * pivot.z,
                                 sy * sp * pivot.x + cp * pivot.y + cy * sp * pivot.z,
                                 sy * cp * pivot.x - sp * pivot.y + cy * cp * pivot.z};
            Check(Near(Point(palette[4], atNeck), pivot),
                  "torso correction is anchored at original posed neck");
            const Vec3 a = {1, 155, -5}, b = {-3, 157, 6};
            const Vec3 oldA = Point(before[3], a), oldB = Point(before[4], b);
            const Vec3 newA = Point(palette[3], a), newB = Point(palette[4], b);
            const auto oldDelta = Subtract(oldA, oldB), newDelta = Subtract(newA, newB);
            Check(std::fabs(Dot(oldDelta, oldDelta) - Dot(newDelta, newDelta)) < .01f,
                  "shared rigid transform preserves collar distances across upper-spine/neck weights");
            const Basis identity{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
            const Basis posed{Transform(source, identity.forward), Transform(source, identity.up),
                              Transform(source, identity.right)};
            CameraPose tie;
            const Vec3 clothPoint = {0, 140, -2};
            const auto transformCloth = [&](Vec3 v) {
                return Add(Add(Scale(tie.basis.right, v.x), Scale(tie.basis.up, v.y)),
                           Scale(tie.basis.forward, v.z));
            };
            Check(AttachmentCorrection({identity, {}}, {posed, {}}, pivot, tie) &&
                      Near(Add(tie.position, transformCloth(pivot)), pivot) &&
                      Near(Add(tie.position, transformCloth(Point(before[3], clothPoint))),
                           Point(palette[3], clothPoint)) &&
                      Near(transformCloth(posed.forward), Transform(palette[3], identity.forward)),
                  "the native tie follows the exact corrected chest rotation at the fixed collar pivot");
        }
    std::array<Matrix, 72> real{};
    real[3] = {{.99854f, .01839f, .05076f, -1.41937f, -.02688f, .98470f, .17219f, 1.7045f, -.04682f, -.17330f,
                .98376f, 21.03989f}};
    real[4] = {{.99854f, .02665f, .04695f, -2.66238f, -.02688f, .99963f, .00434f, -.42139f, -.04682f,
                -.00559f, .99889f, -4.25068f}};
    float angle = 0;
    const Vec3 neck = {1.38973f, 150.2592f, -4.35211f};
    Check(Upright(real.data(), 72, definitions.data(), 3, 4, neck, angle) && angle > .15f && angle < .2f,
          "actual captured FPS chest loses ten degrees of tilt without moving arm transforms");
    const auto original = real;
    auto wrong = definitions;
    wrong[4].parent = 2;
    for (const auto stance : {Vec3{-4, -3, -18}, Vec3{-7, -14, 27}, Vec3{8, 0, 0}}) {
        const auto posed = Add(neck, {0, stance.y, stance.z - 3});
        const auto correction = CollarOffset(posed, neck, stance, 100, {});
        Check(Near(Subtract(Add(posed, correction), stance), neck),
              "shirt and tie remain on the tracked shoulder line during braking and a side peek");
    }
    const auto slip = NeckRetraction({18, 150, 0}, {0, 150, 0}, {8, 165, 0}, {0, 165, 0}, 100.f);
    Check(
        slip.x < -10.f && slip.x > -14.f && slip.y == 0.f && slip.z == 0.f &&
            Near(NeckRetraction({3, 150, 0}, {0, 150, 0}, {8, 165, 0}, {0, 165, 0}, 100.f), {}),
        "equip lunge is reduced along the character's forward axis while ordinary neck motion stays intact");
    const auto stop = NeckRetraction({26, 140, 2}, {0, 150, 0}, {8, 165, 0}, {0, 165, 0}, 100.f);
    Check(stop.x <= -19.f && stop.x >= -20.f && stop.y == 0.f && stop.z == 0.f,
          "sprint-stop pitch cancels its forward displacement without changing crouch height or sideways "
          "motion");
    Check(!Upright(real.data(), 72, wrong.data(), 3, 4, neck, angle) &&
              !std::memcmp(real.data(), original.data(), sizeof(real)),
          "foreign hierarchy rejected atomically");
    wrong = definitions;
    wrong[3].name[0] = 'X';
    Check(!Upright(real.data(), 72, wrong.data(), 3, 4, neck, angle),
          "lookup alone cannot select an unrelated outfit bone");
    real[3].values[0] = std::numeric_limits<float>::quiet_NaN();
    Check(!Upright(real.data(), 72, definitions.data(), 3, 4, neck, angle),
          "invalid skin palette never normalized into visible geometry");
    std::array<Matrix, 72> previous{};
    for (float pitch : {.609f, .61f, .611f, .8f, 1.2f}) {
        std::array<Matrix, 72> current{};
        for (auto& m : current)
            m = {{1, 0, 0, 0, 0, std::cos(pitch), -std::sin(pitch), 0, 0, std::sin(pitch), std::cos(pitch),
                  0}};
        const auto native = current;
        Check(Upright(current.data(), 72, definitions.data(), 3, 4, neck, angle) && angle <= .61001f,
              "large hit-reaction bends saturate correction instead of switching chest geometry off");
        if (pitch == .611f) {
            const Vec3 a = Point(previous[3], {0, 140, -15}), b = Point(current[3], {0, 140, -15});
            const auto d = Subtract(a, b);
            Check(Dot(d, d) < .02f,
                  "crossing the old35-degree threshold cannot jump the collar by centimetres");
        }
        for (unsigned i = 5; i < 64; ++i)
            Check(!std::memcmp(&current[i], &native[i], sizeof(Matrix)),
                  "saturated torso correction still preserves original arm/finger matrices exactly");
        previous = current;
    }
    SuitTieVertices cloth{
        {{-.676f, 3.043f, 17.886f},   {-.619f, -2.639f, 17.883f},  {-5.714f, 3.067f, 18.127f},
         {-5.652f, -2.827f, 18.124f}, {-9.575f, .071f, 18.312f},   {-.676f, 3.043f, 17.886f},
         {6.387f, 2.845f, 17.547f},   {-.619f, -2.639f, 17.883f},  {6.437f, -2.508f, 17.545f},
         {19.176f, 2.246f, 16.934f},  {19.228f, -2.114f, 16.931f}, {27.466f, 1.283f, 12.544f},
         {27.494f, -1.356f, 12.526f}, {32.441f, .962f, 8.071f},    {32.572f, .906f, 8.263f},
         {31.559f, .76f, 9.017f},     {32.958f, .463f, 8.829f},    {31.654f, .091f, 8.581f},
         {32.958f, .065f, 8.829f},    {32.958f, -.442f, 8.829f},   {32.572f, -.908f, 8.263f},
         {31.559f, -.761f, 9.017f},   {32.441f, -.964f, 8.071f}}};
    const auto originalCloth = cloth;
    Check(FitSuitTie(cloth) && cloth[4].z < originalCloth[4].z && cloth[10].z > originalCloth[10].z,
          "the wide end tucks toward the shirt and the middle clears its folds");
    Check(!std::memcmp(cloth.data() + 13, originalCloth.data() + 13, 10 * sizeof(Vec3)),
          "the stock collar pins stay byte-identical");
    for (unsigned i = 0; i < 13; ++i)
        Check(cloth[i].x == originalCloth[i].x && cloth[i].y == originalCloth[i].y,
              "fitting the cloth preserves its length and the native lateral drape");
    cloth.back().z = std::numeric_limits<float>::infinity();
    const auto invalidCloth = cloth;
    Check(!FitSuitTie(cloth) && !std::memcmp(cloth.data(), invalidCloth.data(), sizeof cloth),
          "invalid cloth data is left alone");
    std::printf("Native torso GPU correction: %u checks passed.\n", checks);
}
