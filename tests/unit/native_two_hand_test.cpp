#include "game/player/native_two_hand_math.hpp"
#include "game/interaction/native_scope_math.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace NativeTwoHandMath;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* label) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}
bool Near(Vec3 a, Vec3 b) {
    const auto d = Subtract(a, b);
    return Dot(d, d) < 1e-7f;
}
Sample Ready() {
    Sample s;
    s.player = 1;
    s.weapon = 2;
    s.allowed = true;
    s.hand[1].basis = {{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    s.hand[1].position = {10, 140, 30};
    s.hand[0].basis = {{1, 0, 0}, {0, -1, 0}, {0, 0, 1}};
    s.hand[0].position = {10, 140, 60};
    s.supportValid = true;
    s.support.position = {30, 0, 0};
    s.support.basis = {{0, 0, -1}, {0, -1, 0}, {1, 0, 0}};
    return s;
}
} // namespace
int main() {
    for (const char* name :
         {"RifleAKSU", "RifleSniperDragunov", "SmgMP5SD6", "ShotgunSpas12", "Rifle_AK47_01",
          "Rifle_Sniper_Dragunov_01", "Smg_SteyrAug_01", "Shotgun_Spas12_01"})
        Check(LongGun(true, true, 2, name, std::strlen(name) + 1),
              "real two-hand long-gun template is eligible");
    for (const char* name :
         {"GunHardballer_PICKUP", "GunHardballerSilenced_PICKUP", "CloseCombatFiberWire", "Hardballer_PICKUP",
          "Gun_Hardballer_PICKUP", "Item_Binoculars_01", "Rifle_", "not_Rifle_AK47_01", "rifle_AK47_01"})
        Check(!LongGun(true, true, 2, name, std::strlen(name) + 1),
              "paired pistols, tools, fake prefixes and empty names remain excluded");
    Check(!LongGun(false, true, 2, "Rifle_AK47_01", 14) && !LongGun(true, false, 2, "Rifle_AK47_01", 14) &&
              !LongGun(true, true, 1, "Rifle_AK47_01", 14),
          "class, valid projectile and actual native hands2 are independent requirements");
    char unterminated[64];
    std::memset(unterminated, 'A', sizeof(unterminated));
    std::memcpy(unterminated, "Rifle_", 6);
    Check(!LongGun(true, true, 2, unterminated, sizeof(unterminated)),
          "bounded template names require an actual terminator");
    for (const char* model :
         {"RifleAKSU", "RifleM4A1", "RifleM60", "RifleShotgun", "RifleFranchiSpas12", "SmgMP5", "SmgMP5SD6",
          "SmgUzi", "RifleSniperDragunov", "RifleSniperDragunovFakeAmmo", "RifleSniperR93",
          "RifleSniperBarrettM95", "RifleSniperCrossbow", "RifleSniperWaltherCustom",
          "RifleSniperWaltherWA2000"}) {
        for (unsigned side : {0u, 1u}) {
            Sample stock = Ready();
            Check(StockSupport(model, side, 100, stock.support) && ValidSupport(stock.support, 100), model);
            const auto hold = stock.support.position;
            const auto palm = Add(hold, Transform(stock.support.basis, {9.6f, 0, 2.6f}));
            Check(palm.x > 26 && palm.x < 51 && std::fabs(palm.z) < 5 && palm.y * (side ? 1.f : -1.f) > 4,
                  "both supporting palms meet the fore-end");
            Check((palm.y - hold.y) * (side ? 1.f : -1.f) > 3.f, "supporting wrist stays below the fore-end");
            const auto sideways = Add(hold, {0, 16, 0});
            CameraPose invalid = stock.support;
            invalid.position = sideways;
            Check(!MatchesStock(invalid, stock.support, 100),
                  "an off-stock animation cannot drag the grip away");
            stock.hand[0].position = Add(stock.hand[1].position, Transform(stock.hand[1].basis, hold));
            stock.approach = ClearAction(stock.support, stock.hand[1], stock.hand[0].position, 100).position;
            stock.useApproach = true;
            Gesture grasp;
            grasp.Tick({}, stock);
            stock.grip = 1;
            const auto result = grasp.Tick({}, stock);
            Check(result.captured && Near(grasp.capturedSupport.position, hold),
                  "bolt clearance moves only the approach");
            Check(OnChargingHandle(Add(hold, {7, 8, 0}), hold, {1, 0, 0}, 100, true, true),
                  "required action wins the overlap");
            Check(!OnChargingHandle(Add(hold, {7, 8, 0}), hold, {1, 0, 0}, 100, false, true),
                  "ready weapon gives fore-end room");
            Check(OnChargingHandle(Add(hold, {1, 2, 0}), hold, {1, 0, 0}, 100, false, true),
                  "a deliberate manual rack remains possible");
        }
    }
    {
        Gesture reach;
        auto sample = Ready();
        const auto centre = sample.hand[0].position;
        Settings bounds;
        bounds.capture = CaptureRadius;
        sample.tick = 100;
        reach.Tick(bounds, sample);
        sample.grip = 1;
        sample.tick = 120;
        sample.hand[0].position = Add(centre, {24, 0, 0});
        Check(!reach.Tick(bounds, sample).active, "an early grip cannot pull a distant rifle sideways");
        sample.tick = 255;
        sample.hand[0].position = Add(centre, {18, 0, -8});
        Check(reach.Tick(bounds, sample).captured, "the hand can finish reaching after squeezing Grip");
        sample.grip = 0;
        reach.Tick(bounds, sample);
        sample.grip = 1;
        sample.tick = 300;
        sample.hand[0].position = Add(centre, {24, 0, 0});
        reach.Tick(bounds, sample);
        sample.tick = 550;
        sample.hand[0].position = centre;
        Check(!reach.Tick(bounds, sample).active, "an expired squeeze cannot claim the weapon later");
        Check(!OnChargingHandle({0, 5, 0}, {}, {1, 0, 0}, 100, false, true) &&
                  OnChargingHandle({0, 5, 0}, {}, {1, 0, 0}, 100, true, true),
              "only a required rack can catch the supporting hand five centimetres off the handle");
    }
    CameraPose absent;
    Check(!StockSupport("GunHardballer", 0, 100, absent), "no synthetic second grip for pistols");
    auto s = Ready();
    const auto action = Add(s.hand[1].position, Transform(s.hand[1].basis, {29, 0, 0}));
    const auto clear = ClearAction(s.support, s.hand[1], action, 100);
    Check(Near(clear.position, {36.5f, 0, 0}),
          "support next to a charging handle moves toward the muzzle within the allowed range");
    Check(Near(ClearAction(s.support, s.hand[1], Add(action, {45, 0, 0}), 100).position, s.support.position),
          "an independent action leaves the authored support socket in place");
    s.support.position.y = 5;
    const auto mirrored = MirrorSupport(s.support);
    Check(Near(mirrored.position, {30, -5, 0}) && ValidatePose(mirrored) &&
              Near(MirrorSupport(mirrored).position, s.support.position),
          "mirroring the support socket keeps a valid wrist basis");
    Gesture g;
    Settings settings;
    s = Ready();
    s.grip = .8f;
    Check(!g.Tick(settings, s).active && !g.armed, "already held grip cannot capture after startup");
    s.grip = 0;
    Check(!g.Tick(settings, s).active && g.armed, "physical neutral arms the next support edge");
    s.grip = .8f;
    auto out = g.Tick(settings, s);
    Check(out.active && out.captured, "fresh near-foregrip left-grip edge captures support");
    Check(!std::memcmp(&out.hand[1].position, &s.hand[1].position, sizeof(Vec3)),
          "support never translates the right weapon wrist");
    Check(Near(out.hand[1].basis.right, {0, 0, 1}) && Near(out.hand[0].position, {10, 140, 60}),
          "native wrist retains authored support distance");
    Check(Near(out.hand[0].basis.up, Transform(out.hand[1].basis, s.support.basis.up)),
          "support uses the native weapon hold wrist rotation");
    s.hand[0].position = {30, 150, 60};
    out = g.Tick(settings, s);
    const auto line = Subtract(s.hand[0].position, s.hand[1].position);
    const auto direction = Scale(line, 1 / std::sqrt(Dot(line, line)));
    Check(out.active && !out.captured && Near(out.hand[1].basis.right, direction),
          "moving the support hand rotates the held rifle toward the real hand line");
    Check(Near(out.hand[0].position, Add(s.hand[1].position, Scale(direction, 30))),
          "support stays at the bounded weapon-relative anchor");
    Gesture optical;
    auto scopeSample = Ready();
    float rawRows[9];
    Check(DeviceRows(scopeSample.hand[1], rawRows), "scope uses validated raw wrist rows");
    RotationTransition edge;
    scopeSample.grip = 0;
    Check(TrackingRotation(optical, settings, scopeSample, rawRows, true, edge) && !edge.changed &&
              optical.armed,
          "neutral grip arms foregrip while viewing the optic");
    NativeScopeMath::Orientation optic;
    Basis aimBefore, aimAfter;
    Check(optic.Capture(rawRows, {0, 0, 1}, {0, 1, 0}),
          "scope stores the prior world aim before support capture");
    scopeSample.hand[0].position = {20, 150, 60};
    scopeSample.grip = .8f;
    Check(TrackingRotation(optical, settings, scopeSample, rawRows, false, edge) && edge.changed &&
              edge.result.active && !optical.active && optical.armed,
          "a proximity probe observes capture without consuming the edge");
    Check(TrackingRotation(optical, settings, scopeSample, rawRows, true, edge) && edge.changed &&
              edge.result.captured && optical.active &&
              std::memcmp(edge.before, edge.after, sizeof(edge.before)) != 0,
          "capture aligns the authored weapon socket with the hand line and reports the changed source rows");
    Check(optic.Apply(edge.before, aimBefore) && optic.Rebase(edge.before, edge.after) &&
              optic.Apply(edge.after, aimAfter) && Near(aimBefore.forward, aimAfter.forward),
          "real foregrip capture changes source without moving scope aim");
    scopeSample.hand[0].position = {25, 150, 60};
    Check(TrackingRotation(optical, settings, scopeSample, rawRows, true, edge) && !edge.changed &&
              edge.result.active,
          "moving the held support hand updates the constrained scope rows");
    Check(optic.Apply(edge.after, aimAfter) && !Near(aimBefore.forward, aimAfter.forward),
          "scope still follows later two-hand movement");
    scopeSample.grip = 0;
    Check(TrackingRotation(optical, settings, scopeSample, rawRows, true, edge) && edge.changed &&
              edge.result.released && !optical.active &&
              std::memcmp(edge.before, edge.after, sizeof(edge.before)) != 0,
          "release reports held and raw rows at the same hand position");
    Check(optic.Apply(edge.before, aimBefore) && optic.Rebase(edge.before, edge.after) &&
              optic.Apply(edge.after, aimAfter) && Near(aimBefore.forward, aimAfter.forward),
          "real foregrip release changes source without moving scope aim");
    g.Reset();
    s = Ready();
    s.support.position = {24, -4, 7};
    s.hand[0].position = Add(s.hand[1].position, Transform(s.hand[1].basis, s.support.position));
    s.grip = 0;
    g.Tick(settings, s);
    s.grip = 1;
    out = g.Tick(settings, s);
    Check(out.active && Near(out.hand[0].position, s.hand[0].position),
          "off-axis authored foregrip fits actual native weapon rather than a universal30cm point");
    Check(Near(out.hand[1].basis.right, s.hand[1].basis.right),
          "native on-socket grip does not bias barrel direction toward the offset wrist line");
    s.hand[0].position = Add(s.hand[1].position, {10, 14, 26});
    out = g.Tick(settings, s);
    const auto actual = Subtract(out.hand[0].position, out.hand[1].position),
               physical = Subtract(s.hand[0].position, s.hand[1].position);
    const auto actualUnit = Scale(actual, 1 / std::sqrt(Dot(actual, actual))),
               physicalUnit = Scale(physical, 1 / std::sqrt(Dot(physical, physical)));
    Check(out.active && Near(actualUnit, physicalUnit) &&
              std::fabs(std::sqrt(Dot(actual, actual)) -
                        std::sqrt(Dot(s.support.position, s.support.position))) < 1e-5f,
          "bimanual rotation preserves native foregrip height/lateral offset and length while following both "
          "controllers");
    s = Ready();
    s.grip = 0;
    g.Reset();
    g.Tick(settings, s);
    s.grip = 1;
    g.Tick(settings, s);
    s.grip = .4f;
    Check(g.Tick(settings, s).active, "grip hysteresis tolerates normal analog jitter");
    s.grip = .2f;
    out = g.Tick(settings, s);
    Check(!out.active && out.released && g.armed,
          "physical release immediately drops only foregrip support and rearms a fresh grab");
    s.grip = .8f;
    out = g.Tick(settings, s);
    Check(out.active && out.captured && !g.armed,
          "a second physical grip press grabs the nearby foregrip again");
    Check(g.Tick(settings, s).active, "holding grip retains support without toggling it off");
    s.grip = 0;
    g.Tick(settings, s);
    s = Ready();
    s.grip = .8f;
    s.hand[0].position = {80, 140, 60};
    out = g.Tick(settings, s);
    Check(!out.active && out.rejected, "press away from the foregrip cannot capture a long gun remotely");
    s.hand[0].position = Ready().hand[0].position;
    Check(!g.Tick(settings, s).active, "moving a held grip into range is not a new rising edge");
    s.grip = 0;
    g.Tick(settings, s);
    s.grip = .8f;
    Check(g.Tick(settings, s).active, "release and a fresh near press can capture again");
    s.weapon = 3;
    out = g.Tick(settings, s);
    Check(out.released && !out.active && !g.armed, "weapon swaps cancel support and require neutral");
    s.grip = 0;
    g.Tick(settings, s);
    s.grip = .8f;
    g.Tick(settings, s);
    s.allowed = false;
    out = g.Tick(settings, s);
    Check(out.released && !out.active && !g.armed, "focus, menu or tracking loss releases support");
    s.allowed = true;
    Check(!g.Tick(settings, s).active, "returning from a menu while grip is held cannot recapture");
    s.grip = 0;
    g.Tick(settings, s);
    s.grip = .8f;
    g.Tick(settings, s);
    s.hand[0].position = {10, 140, 111};
    Check(g.Tick(settings, s).released, "support outside80cm breaks the latch");
    for (float separation : {.01f, .119f, .801f, 2.f}) {
        g.Reset();
        s = Ready();
        s.hand[0].position = Add(s.hand[1].position, {0, 0, separation * 100});
        s.grip = 0;
        g.Tick(settings, s);
        s.grip = 1;
        Check(!g.Tick(settings, s).active,
              "degenerate or excessively wide hand separation cannot constrain a gun");
    }
    for (Vec3 d : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, -1}, Vec3{-1, -2, 3}, Vec3{.001f, 0, -1}}) {
        CameraPose result;
        const auto source = Ready().hand[1];
        Check(AimAlong(source, d, result) && ValidatePose(result),
              "proper direction rotation preserves reflected native F/U/R handedness");
        const auto normalized = Scale(d, 1 / std::sqrt(Dot(d, d)));
        Check(Near(result.basis.right, normalized) && Near(result.position, source.position),
              "vertical/backward support does not invert the gun or move its socket");
    }
    g.Reset();
    s = Ready();
    s.grip = 0;
    g.Tick(settings, s);
    s.grip = 1;
    s.hand[0].position.x = std::numeric_limits<float>::quiet_NaN();
    Check(!g.Tick(settings, s).active && !g.armed, "corrupt tracking cannot retain a support latch");
    Check(!Valid({100, .01f, .2f}) && !Valid({100, .3f, 2}) && !Valid({0, .3f, .2f}),
          "unsafe foregrip/radius/world scale is rejected");
    Gesture enlarged;
    auto enlargedSample = Ready();
    Settings enlargedSettings{100, .30f, .20f, 1.5f};
    enlargedSample.support.position = {45, 0, 0};
    enlargedSample.hand[0].position = {10, 140, 75};
    enlargedSample.grip = 0;
    enlarged.Tick(enlargedSettings, enlargedSample);
    enlargedSample.grip = 1;
    const auto enlargedResult = enlarged.Tick(enlargedSettings, enlargedSample);
    Check(enlargedResult.active && Near(enlargedResult.hand[0].position, enlargedSample.hand[0].position) &&
              Near(enlargedResult.hand[1].position, enlargedSample.hand[1].position),
          "scaled foregrip follows the socket without scaling physical wrist positions");
    Check(Near(enlargedResult.hand[1].basis.right, enlargedSample.hand[1].basis.right),
          "scaled on-socket hold keeps original aim direction");
    Gesture enlargedOptical;
    float enlargedRows[9];
    RotationTransition enlargedEdge;
    Check(DeviceRows(enlargedSample.hand[1], enlargedRows), "scaled scope retains physical controller rows");
    enlargedSample.grip = 0;
    Check(TrackingRotation(enlargedOptical, enlargedSettings, enlargedSample, enlargedRows, true,
                           enlargedEdge) &&
              enlargedOptical.armed,
          "scaled scope support arms after neutral");
    enlargedSample.grip = 1;
    Check(TrackingRotation(enlargedOptical, enlargedSettings, enlargedSample, enlargedRows, true,
                           enlargedEdge) &&
              enlargedEdge.result.active &&
              Near(enlargedEdge.result.hand[0].position, enlargedSample.hand[0].position),
          "scope uses the same scaled support socket as gameplay");
    enlargedSample.supportValid = false;
    Check(TrackingRotation(enlargedOptical, enlargedSettings, enlargedSample, enlargedRows, true,
                           enlargedEdge) &&
              !enlargedEdge.result.active && enlargedEdge.result.released,
          "lost render confirmation releases scaled support");
    auto tooLarge = enlargedSample.support;
    tooLarge.position = {151, 0, 0};
    Check(!ValidScaledSupport(tooLarge, 100, 1.5f), "scaled authoring bound remains at most 1.5m");
    auto invalidOriginal = enlargedSample.support;
    invalidOriginal.position = {135, 0, 0};
    Check(!ValidScaledSupport(invalidOriginal, 100, 1.5f), "overlong unscaled source is still rejected");
    Check(!Valid({100, .3f, .2f, std::numeric_limits<float>::infinity()}),
          "nonfinite support scaling rejected");
    for (Vec3 anchor : {Vec3{0, -30, 0}, Vec3{-30, 0, 0}, Vec3{30, 40, 0}, Vec3{90, 0, 0}}) {
        s = Ready();
        s.support.position = anchor;
        s.grip = 0;
        g.Reset();
        g.Tick(settings, s);
        s.grip = 1;
        Check(!g.Tick(settings, s).active,
              "resting/backward/implausible original arm pose cannot become a fake foregrip");
    }
    s = Ready();
    s.supportValid = false;
    s.grip = 0;
    g.Reset();
    g.Tick(settings, s);
    s.grip = 1;
    Check(!g.Tick(settings, s).active,
          "missing native authored socket has no guessed fixed-distance fallback");
    // The capture radius is a grab tolerance, never an arbitrary new contact
    // on the weapon. A near miss must snap to its authored native socket.
    Gesture physicalGrip;
    auto contact = Ready();
    contact.hand[0].position = {18, 145, 66};
    contact.hand[0].basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    contact.grip = 0;
    physicalGrip.Tick(settings, contact);
    contact.grip = 1;
    const auto grabbed = physicalGrip.Tick(settings, contact);
    Check(grabbed.active && grabbed.captured &&
              Near(grabbed.hand[0].position,
                   Add(grabbed.hand[1].position, Transform(grabbed.hand[1].basis, contact.support.position))),
          "a nearby physical grab puts the visible support wrist on the authored weapon socket");
    Check(Near(physicalGrip.capturedSupport.position, contact.support.position),
          "captured contact retains the native weapon socket instead of the user's off-mesh physical offset");
    const float contactLength = std::sqrt(Dot(contact.support.position, contact.support.position));
    contact.hand[0].position = Add(contact.hand[0].position, {7, 0, 3});
    const auto moved = physicalGrip.Tick(settings, contact);
    const auto heldLine = Subtract(moved.hand[0].position, moved.hand[1].position);
    const auto physicalLine = Subtract(contact.hand[0].position, contact.hand[1].position);
    Check(moved.active && std::fabs(std::sqrt(Dot(heldLine, heldLine)) - contactLength) < .0001f &&
              Near(Scale(heldLine, 1 / std::sqrt(Dot(heldLine, heldLine))),
                   Scale(physicalLine, 1 / std::sqrt(Dot(physicalLine, physicalLine)))),
          "later bimanual movement follows the controller line while retaining the authored weapon contact "
          "distance");
    contact.support.position = {60, -10, 0};
    const auto sway = physicalGrip.Tick(settings, contact);
    Check(sway.active && !sway.captured &&
              Near(physicalGrip.capturedSupport.position, contact.support.position) &&
              Near(sway.hand[0].position,
                   Add(sway.hand[1].position, Transform(sway.hand[1].basis, contact.support.position))) &&
              !Near(sway.hand[0].position, moved.hand[0].position),
          "held grip follows a fresh native equip/aim socket without another physical press");
    contact.grip = 0;
    const auto dropped = physicalGrip.Tick(settings, contact);
    Check(dropped.released && !dropped.active && physicalGrip.armed,
          "release returns to independent physical wrists without retaining a contact latch");
    std::printf("Native two-hand support math: %u checks passed.\n", checks);
}
