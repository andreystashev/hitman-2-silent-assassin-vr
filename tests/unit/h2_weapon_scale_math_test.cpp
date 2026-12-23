#include "game/interaction/h2_weapon_scale_math.hpp"
#include "game/interaction/h2_firearm_grip.hpp"
#include "game/interaction/h2_item_motion.hpp"
#include "game/player/native_rig_math.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace NativeCameraMath;
using namespace H2WeaponScaleMath;
unsigned checks = 0;
void Check(bool ok, const char* label) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
bool Near(Vec3 a, Vec3 b, float eps = 0.0002f) {
    return std::fabs(a.x - b.x) < eps && std::fabs(a.y - b.y) < eps && std::fabs(a.z - b.z) < eps;
}
bool NearBasis(const Basis& a, const Basis& b) {
    return Near(a.forward, b.forward) && Near(a.up, b.up) && Near(a.right, b.right);
}
Vec3 Point(const CameraPose& p, Vec3 v) {
    return Add(p.position, Transform(p.basis, v));
}
CameraPose Compose(const CameraPose& a, const CameraPose& b) {
    return {{Transform(a.basis, b.basis.forward), Transform(a.basis, b.basis.up),
             Transform(a.basis, b.basis.right)},
            Point(a, b.position)};
}
int main() {
    const Basis identity{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    for (float eye : {-3.2f, 3.2f}) {
        const CameraPose nativeView{identity, {eye - 12.f, -4.f, 63.f}};
        const CameraPose heldView{identity, {eye - 10.f, -6.f, 63.4f}};
        const CameraPose barrel{{{0, 1, 0}, {-1, 0, 0}, {0, 0, -1}}, {0, 0, -18.f}};
        auto stock = Compose(nativeView, barrel);
        stock.position.x += 4.f;
        CameraPose fitted;
        Check(FitBreechDraw(stock, barrel, nativeView, heldView, 100.f, fitted) &&
                  Near(fitted.position, Compose(heldView, barrel).position) &&
                  NearBasis(fitted.basis, barrel.basis),
              "left barrels use the cartridge mount in each eye even before the chassis draw");
        stock.position.z += 4900.f;
        Check(!FitBreechDraw(stock, barrel, nativeView, heldView, 100.f, fitted),
              "a secondary view of the same barrel keeps its own transform");
    }
    Vec3 p{};
    Check(ScalePoint({1, 2, 3}, {3, 4, 5}, 1.5f, p) && Near(p, {4, 5, 6}),
          "point is scaled around selected pivot");
    Check(ScaleLocal({2, -4, 8}, 1.5f, p) && Near(p, {3, -6, 12}), "local support offset scales uniformly");
    p = {9, 8, 7};
    Check(!ScalePoint({}, {}, -1, p) && Near(p, {9, 8, 7}), "negative scale leaves output unchanged");
    Check(!ScaleLocal({std::numeric_limits<float>::quiet_NaN(), 0, 0}, 1.5f, p) && Near(p, {9, 8, 7}),
          "NaN is rejected atomically");
    const CameraPose child1{{{0, .2f, .7f}, {.2f, 1.2f, 0}, {2, 0, 0}}, {3, -4, 5}};
    const CameraPose child2{{{0, 0, -1}, {0, .8f, .1f}, {-1, .1f, 0}}, {-5, 3, 8}};
    const CameraPose world{{{1, 0, 0}, {0, 1, 0}, {0, 0, -1}}, {80, 70, 60}};
    const Vec3 marker{1, 2, 3}, vertex{4, 5, 6};
    const auto draw1 = Compose(world, child1), draw2 = Compose(world, child2);
    CameraPose scaled1, scaled2, unchanged;
    Check(ScaleDraw(draw1, child1, marker, 1.f, unchanged) && Near(unchanged.position, draw1.position) &&
              NearBasis(unchanged.basis, draw1.basis),
          "scale 1 is exact affine identity");
    Check(ScaleDraw(draw1, child1, marker, 1.5f, scaled1) && ScaleDraw(draw2, child2, marker, 1.5f, scaled2),
          "two nonorthogonal or mirrored children accepted");
    Vec3 expected;
    Check(ScalePoint(Point(world, marker), Point(draw1, vertex), 1.5f, expected) &&
              Near(Point(scaled1, vertex), expected),
          "child one vertices scale around common pivot");
    Check(ScalePoint(Point(world, marker), Point(draw2, vertex), 1.5f, expected) &&
              Near(Point(scaled2, vertex), expected),
          "child two uses the same weapon pivot");
    Vec3 cp1, cp2;
    Check(Inverse(child1.basis, Subtract(marker, child1.position), cp1) &&
              Inverse(child2.basis, Subtract(marker, child2.position), cp2),
          "invert shear and sign flips");
    Check(Near(Point(scaled1, cp1), Point(world, marker)) && Near(Point(scaled2, cp2), Point(world, marker)),
          "pivot remains fixed across different child transforms");
    Check(Near(Subtract(Point(scaled1, {1, 0, 0}), scaled1.position), Scale(draw1.basis.right, 1.5f)),
          "geometry dimension becomes 1.5x");
    const CameraPose secondWorld{{{0, 0, -1}, {0, 1, 0}, {-1, 0, 0}}, {-100, 20, 30}};
    const auto secondDraw = Compose(secondWorld, child1);
    CameraPose secondScaled;
    Check(ScaleDraw(secondDraw, child1, marker, 1.5f, secondScaled) &&
              ScalePoint(Point(secondWorld, marker), Point(secondDraw, vertex), 1.5f, expected) &&
              Near(Point(secondScaled, vertex), expected),
          "shared weapon's second draw keeps its own hand pivot");
    const CameraPose camera{{{1, 0, 0}, {0, 0, 1}, {0, -1, 0}}, {12, 33, -20}};
    CameraPose cameraScaled;
    const auto cameraDraw = Compose(camera, draw1), expectedCamera = Compose(camera, scaled1);
    Check(ScaleDraw(cameraDraw, child1, marker, 1.5f, cameraScaled) &&
              Near(cameraScaled.position, expectedCamera.position) &&
              NearBasis(cameraScaled.basis, expectedCamera.basis),
          "scaling commutes with camera transform");
    CameraPose replaced;
    const auto expectedChild = Compose(camera, draw2);
    Check(ReplaceChildPose(cameraDraw, child1, child2, replaced) &&
              Near(replaced.position, expectedChild.position) &&
              NearBasis(replaced.basis, expectedChild.basis),
          "replacing an animated part keeps the evaluated weapon transform in that eye");
    CameraPose bad = child1, sentinel{identity, {11, 22, 33}}, saved = sentinel;
    bad.basis.forward = bad.basis.right;
    Check(!ScaleDraw(draw1, bad, marker, 1.5f, sentinel) && Near(sentinel.position, saved.position) &&
              NearBasis(sentinel.basis, saved.basis),
          "singular child fails atomically");
    bad = draw1;
    bad.basis.up = {0, 0, 0};
    Check(!ScaleDraw(bad, child1, marker, 1.5f, sentinel), "singular draw rejected");
    bad = child1;
    bad.basis.up.x = std::numeric_limits<float>::infinity();
    Check(!ScaleDraw(draw1, bad, marker, 1.5f, sentinel), "nonfinite basis rejected");
    Check(!ScaleDraw(draw1, child1, marker, std::numeric_limits<float>::quiet_NaN(), sentinel),
          "nonfinite scale rejected");
    Check(Near(sentinel.position, saved.position) && NearBasis(sentinel.basis, saved.basis),
          "all failures preserve output");
    const Vec3 clip{-2.715f, -1.439f, 10.525f};
    H2FirearmGrip::Model pistol, rifle;
    Check(H2FirearmGrip::ReadModel({-1.023f, .02f, 1.963f}, {-2.744f, 7.743f, 36.203f}, 100.f, &clip, nullptr,
                                   pistol) &&
              Near(pistol.contact, clip),
          "Silverballer uses its actual magazine transform for grip contact");
    Check(H2FirearmGrip::ReadModel({0, 0, 0}, {.064f, 9.75f, 62.2f}, 100.f, nullptr, nullptr, rifle) &&
              Near(rifle.axes.forward, {0, 0, 1}),
          "AKSU muzzle establishes a forward axis with its native metre scale");
    H2FirearmGrip::Model beretta;
    Check(H2FirearmGrip::ReadModel({-.598f, 1.474f, .21f}, {-2.302f, 9.395f, 26.072f}, 100.f, nullptr,
                                   nullptr, beretta) &&
              std::fabs(beretta.contact.x + 2.302f) < .0002f &&
              std::fabs(beretta.trigger.x + 2.302f) < .0002f,
          "baked trigger and grip with an offset wrist marker use the measured receiver centreline");
    Check(!H2FirearmGrip::ReadModel({}, {16, 1, 17}, 100.f, nullptr, nullptr, rifle),
          "ambiguous muzzle is rejected instead of rotating the model sideways");
    const CameraPose wrist{identity, {5, 12, 7}};
    CameraPose digits[5][3]{};
    const auto palm = H2FirearmGrip::Palm(wrist, 100.f, digits, false);
    for (unsigned side = 0; side < 2; ++side) {
        const auto mounted = H2FirearmGrip::Mounted(pistol, wrist, palm, side, 1.24f);
        const auto stock = H2FirearmGrip::Mounted(rifle, wrist, palm, side, 1.f);
        Check(ValidatePose(mounted) && ValidatePose(stock) &&
                  Near(mounted.basis.forward, wrist.basis.right) &&
                  Near(stock.basis.forward, wrist.basis.right),
              "pistol and rifle point along the finger axis of each hand");
        Check(Near(Point(mounted, Scale(clip, 1.24f)), palm) && Near(Point(stock, rifle.contact), palm),
              "both hands preserve the exact contact across native and enlarged dimensions");
        CameraPose part;
        Check(RemountDraw(Compose(world, {identity, clip}), world, mounted, 1.24f, part) &&
                  Near(part.position, palm) && Near(part.basis.right, Scale(mounted.basis.right, 1.24f)),
              "a component follows the same grip and scale as the frame");
        const CameraPose rotated{{{0, 1, 0}, {0, 0, -1}, {1, 0, 0}}, Add(clip, {0, -.3f, .2f})};
        Check(RemountDraw(Compose(world, rotated), world, mounted, 1.24f, part) &&
                  Near(part.position, Point(mounted, Scale(rotated.position, 1.24f))) &&
                  Near(part.basis.forward, Scale(mounted.basis.up, 1.24f)),
              "the evaluated trigger rotation and travel survive the shared root change");
    }
    const auto heldAmmo = H2ItemMotion::SupplyHandPose(world, {2, 3, 4}, 3.f, 100.f, 0);
    for (float eyeOffset : {-3.2f, 3.2f}) {
        CameraPose eye{{{1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {12, 33, -20}};
        eye.position = Add(eye.position, Scale(eye.basis.right, eyeOffset));
        const auto rendered = NativeRigMath::ToModel(eye, draw1);
        const auto mounted = NativeRigMath::ToModel(eye, heldAmmo);
        CameraPose root, ammo;
        Check(DrawRoot(rendered, child1, root) && RemountDraw(rendered, root, mounted, 1.f, ammo),
              "ammo child is remounted in each native eye space");
        const auto restored = Compose(eye, ammo);
        const auto expectedAmmo = Compose(heldAmmo, child1);
        Check(Near(restored.position, expectedAmmo.position) && NearBasis(restored.basis, expectedAmmo.basis),
              "both eyes reconstruct the same rigid ammo mesh on the tracked palm");
    }
    std::printf("H2 affine weapon scaling: %u checks passed.\n", checks);
}
