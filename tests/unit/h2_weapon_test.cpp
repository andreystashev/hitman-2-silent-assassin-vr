#include "game/player/h2_hand_layout.hpp"
#include "game/interaction/native_weapon_math.hpp"
#include "game/interaction/h2_physical_reload.hpp"
#include "game/interaction/h2_break_action.hpp"
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace NativeCameraMath;
struct Memory {
    std::map<std::uintptr_t, unsigned char> bytes;
    template <class T> void Put(std::uintptr_t at, const T& value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i)
            bytes[at + i] = p[i];
    }
    template <class T> bool Read(std::uintptr_t at, T& out) {
        T next{};
        auto* p = reinterpret_cast<unsigned char*>(&next);
        for (unsigned i = 0; i < sizeof next; ++i) {
            auto it = bytes.find(at + i);
            if (it == bytes.end())
                return false;
            p[i] = it->second;
        }
        out = next;
        return true;
    }
};
unsigned checks = 0;
void Check(bool ok, const char* msg) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
}
int main() {
    Memory m;
    constexpr std::uintptr_t image = 0x400000, player = 0x10000;
    auto read = [&](auto at, auto& value) { return m.Read(at, value); };
    auto resolve = [](std::uint32_t ref) -> std::uintptr_t {
        return ref == 100 ? 0x20000 : ref == 101 ? 0x21000 : 0;
    };
    for (unsigned side = 0; side < 2; ++side) {
        const auto h = player + (side ? 0x374 : 0x30C);
        m.Put(h, std::uint32_t(image + 0x24ADEC));
        m.Put(h + 0x56, std::uint32_t(side ? 21 : 17));
        m.Put(h + 0x55, std::uint8_t(1));
        m.Put(h + 0x51, std::uint32_t(side ? 101 : 100));
    }
    Check(H2HandLayout::OwnedHand(image, player, 0x20000, read, resolve) == 0,
          "left H2 embedded hand owns its exact item");
    Check(H2HandLayout::OwnedHand(image, player, 0x21000, read, resolve) == 1,
          "right H2 embedded hand owns its exact item");
    Check(H2HandLayout::OwnedHand(image, player, 0x22000, read, resolve) == -1,
          "unowned item cannot receive controller aim");
    m.Put(player + 0x374 + 0x51, std::uint32_t(100));
    Check(H2HandLayout::OwnedHand(image, player, 0x20000, read, resolve) == 1,
          "shared two-hand item prefers the right controller");
    m.Put(player + 0x374 + 0x55, std::uint8_t(0));
    Check(H2HandLayout::OwnedHand(image, player, 0x20000, read, resolve) == 0,
          "inactive hand cannot claim an equipped item");
    m.Put(player + 0x30C + 0x56, std::uint32_t(21));
    Check(H2HandLayout::OwnedHand(image, player, 0x20000, read, resolve) == -1,
          "wrong wrist ID rejects the subobject");
    H2HandLayout::Hand untouched{88, true};
    Check(!H2HandLayout::ReadHand(image, player, 2, read, untouched) && untouched.reference == 88,
          "invalid hand index preserves output");
    using namespace NativeWeaponMath;
    namespace Break = H2BreakAction;
    Check(Break::Weapon("RifleShotgun") && Break::Weapon("GunSawnOffShotgun") &&
              !Break::Weapon("RifleSPAS12"),
          "only the original two break-action guns use the break-action reload");
    const Basis closedBarrels{{0, 1, 0}, {-1, 0, 0}, {0, 0, -1}};
    const auto longBarrels = Break::OpenPart({closedBarrels, {-.03149f, .010627f, -32.69827f}}, 1.f);
    const auto shortBarrels = Break::OpenPart({closedBarrels, {-.0315f, .010627f, -18.586f}}, 1.f);
    const auto longError = Subtract(longBarrels.position, {-.03149f, -25.329f, -20.819f});
    const auto shortError = Subtract(shortBarrels.position, {-.0315f, -13.495f, -13.134f});
    Check(Dot(longError, longError) < .0001f && Dot(shortError, shortError) < .0001f,
          "both barrel positions match their sampled fully open stock reload poses");
    Break::State breech;
    breech.Observe(2);
    breech.Observe(1);
    Check(breech.chambers[0] == Break::Load::Empty && breech.chambers[1] == Break::Load::Live,
          "firing one barrel clears its case and preserves the other round");
    breech.SetOpen(true, 100);
    auto shells = Break::Ready({1, 3, 2, true, false});
    Check(breech.Opening(150) > 0.f && breech.Opening(150) < 1.f && breech.BlocksShot(250) && shells.chamber,
          "opening gates the shot without clearing native readiness or starting a chamber animation");
    Check(Break::Seat(shells) && !Break::Seat(shells) && shells.loaded == 2 && shells.reserve == 2 &&
              !shells.chamber,
          "a seated shell occupies exactly one barrel and takes one reserve round");
    Check(Break::Extract(shells) && shells.loaded == 1 && shells.reserve == 3,
          "removing a live shell transfers one round back without losing the other");
    breech.Observe(0);
    Check(Break::Reloadable(breech.chambers[1]) && !Break::Reloadable(Break::Load::Live),
          "a fired case can be replaced directly while a live chamber remains protected");
    H2PhysicalReload::Ammo pair{0, 5, 2, false, false}, oneLeft{0, 1, 2, false, false};
    Check(Break::Seat(pair, 2) == 2 && pair.loaded == 2 && pair.reserve == 3 && Break::Seat(pair, 2) == 0,
          "one gesture takes two reserve shells and cannot overfill either barrel");
    Check(Break::Seat(oneLeft, 2) == 1 && oneLeft.loaded == 1 && oneLeft.reserve == 0,
          "the final reserve cartridge still loads on its own");
    Check(Break::Seat(shells, 2) == 1 && shells.loaded == 2 && shells.reserve == 2,
          "replacing a fired cartridge beside a live round consumes exactly one spare");
    breech.SetOpen(false, 300);
    Check(Break::Ready(shells).chamber && breech.BlocksShot(400) && !breech.BlocksShot(435),
          "closing the breech enables fire directly without a separate rack");
    Break::State cylinder;
    cylinder.capacity = 6;
    cylinder.Observe(6);
    cylinder.Observe(4);
    cylinder.SetOpen(true, 500);
    H2PhysicalReload::Ammo colt{4, 3, 6, true, false};
    Check(Break::Revolver("GunColtPython") && !Break::Revolver("GunDesertEagle") && cylinder.Loaded() == 4 &&
              cylinder.chambers[1] == Break::Load::Spent && cylinder.BlocksShot(900),
          "the Colt has six chambers and retains unfired rounds when the cylinder opens");
    Check(Break::Seat(colt, 2, cylinder.capacity) == 2 && colt.loaded == 6 && colt.reserve == 1 &&
              Break::Seat(colt, 2, cylinder.capacity) == 0,
          "one pair fills only the Colt's two spent chambers");
    const Vec3 axle{-2.7124f, 9.0958f, 16.8489f};
    const CameraPose closedCylinder{{{0, 1, 0}, {0, 0, -1}, {1, 0, 0}}, axle};
    const auto openCylinder = Break::OpenCylinder(closedCylinder, 1.f);
    const auto openSeat = Break::CylinderSeat(closedCylinder, 0, 1.f);
    Check(openCylinder.position.x < axle.x - 2.f && std::fabs(openCylinder.position.z - axle.z) < .001f &&
              std::fabs(openSeat.position.z - axle.z + 2.5855f) < .001f && ValidatePose(openSeat, .05f),
          "the cylinder swings out sideways and carries the original cartridge position with it");
    for (unsigned hand = 0; hand < 2; ++hand) {
        const auto round = Break::InHand(hand, 100.f, true);
        const auto tip = Add(round.position, Scale(round.basis.right, Break::TipOffset(true, 100.f)));
        Check(ValidatePose(round) && tip.x > round.position.x &&
                  round.basis.right.x == openSeat.basis.right.z,
              "the Colt tip points along the fingers and the rim faces the cylinder entry on both hands");
    }
    Check(!Break::Visible(Break::Load::Spent) && !Break::Visible(Break::Load::Empty) &&
              Break::Visible(Break::Load::Live),
          "only unfired rounds are visible when the weapon opens");
    for (const unsigned capacity : {2u, 6u}) {
        Break::State guide;
        guide.capacity = capacity;
        guide.Observe(static_cast<int>(capacity) - 1);
        const int vacant = static_cast<int>(capacity) - 1;
        std::array<Vec3, 6> mouths{};
        mouths[vacant] = {2, 0, 0};
        const Vec3 away{40, 0, 0}, touch{0, 0, 0}, withdraw{16, 0, 0};
        Check(guide.Receiver(mouths, withdraw, away, 100, 50) == -1,
              "the withdrawal zone cannot start an insertion");
        guide.receiver = guide.Receiver(mouths, away, touch, 100, 100);
        Check(guide.receiver == vacant, "a rolled wrist at the breech finds the last vacant seat");
        Check(guide.Receiver(mouths, withdraw, away, 100, 310) == vacant &&
                  guide.Receiver(mouths, away, away, 100, 320) == -1 &&
                  guide.Receiver(mouths, withdraw, away, 100, 380) == -1,
              "a short withdrawal keeps the pair, taking it away or waiting cancels");
        guide.chambers[vacant] = Break::Load::Live;
        Check(guide.Receiver(mouths, touch, touch, 100, 400) == -1, "a full weapon refuses another pair");
        guide.CancelGrip();
        Check(guide.receiver == -1 && !guide.lastContact, "releasing Grip resets the guide");
    }
    const auto closedSeat = Break::CylinderSeat(closedCylinder, 0, 0.f);
    const auto adjacent = Break::CylinderSeat(closedCylinder, 1, 0.f);
    Check(std::fabs(closedSeat.position.y - axle.y - 1.2103f) < .001f &&
              std::fabs(Dot(Subtract(adjacent.position, closedSeat.position),
                            Subtract(adjacent.position, closedSeat.position)) -
                        1.4648f) < .001f,
          "the native Colt mesh sets the radial spacing for both visible cartridges and accepting chambers");
    Check(ReloadItem(0x20000, 0x21000) == 0x20000 && ReloadItem(0, 0x21000) == 0x21000 &&
              ReloadItem(0, 0) == 0,
          "H2 native null reload resolves only the supplied right-hand item");
    Check(!AllowNativeReload(0, 0, 0) && !AllowNativeReload(0, 0, 1),
          "empty magazines do not reload without a native request");
    Check(AllowNativeReload(0, 1, 1) && AllowNativeReload(0, 2, 0),
          "native R/A request enables exactly its own empty magazine");
    Check(!AllowNativeReload(0, 1, 0) && !AllowNativeReload(0, 2, 1),
          "one hand request cannot reload the other");
    Check(!AllowNativeReload(0, 2, 1) && AllowNativeReload(0, 1, 1),
          "null right-hand reload needs the right request, even with a left pending");
    Check(AllowNativeReload(4, 0, 0) && AllowNativeReload(4, 0, 1),
          "part-filled weapons preserve the original native routine");
    Check((0x81u | ReloadBit(0)) == 0x83u, "fallback adds left request without erasing other native flags");
    Check(NeedLeftReloadFallback(true, false) && !NeedLeftReloadFallback(true, true) &&
              !NeedLeftReloadFallback(false, false),
          "left fallback only when native R cannot queue it");
    Check(ReloadPressed(true, false) && ReloadPressed(false, true) && !ReloadPressed(false, false),
          "controller A and keyboard R share reload fallback");
    Check(CanRequestReload(1, false) && CanRequestReload(0, true) && !CanRequestReload(0, false),
          "native reserve or native infinite-ammo state controls dispatch; empty reserve cannot retain a "
          "request");
    namespace Physical = H2PhysicalReload;
    const Physical::Ammo old{5, 15, 7, true, false};
    const auto ejected = Physical::Eject(old);
    Check(ejected.loaded == 1 && ejected.chamber && ejected.reserve == 19,
          "eject retains the chamber and returns the rest to reserve");
    Physical::Ammo inserted;
    Check(Physical::Insert(ejected, inserted) && inserted.loaded == 8 && inserted.reserve == 12 &&
              inserted.chamber,
          "tactical insertion retains chamber and transfers exactly one magazine");
    const auto racked = Physical::Rack(inserted);
    Check(racked.loaded == 7 && racked.chamber && racked.reserve == 12,
          "racking a loaded chamber ejects one round");
    const Physical::Ammo pooled{14, 0, 7, false, false};
    const auto pooledEject = Physical::Eject(pooled);
    Check(Physical::Ejectable(pooled, "GunHardballer") &&
              Physical::Ejectable({10, 0, 7, true, false}, "GunHardballerSilenced") &&
              pooledEject.reserve == 14 && Physical::Insert(pooledEject, inserted) && inserted.loaded == 7 &&
              inserted.reserve == 7,
          "a stock combined Silverballer load can eject, preserving exactly fourteen rounds");
    Check(!Physical::Ejectable(pooled, "GunBeretta92") &&
              !Physical::Ejectable({15, 0, 7, true, false}, "GunHardballer"),
          "combined counts are bounded to two known pistol magazines");
    const auto emptyChamber = Physical::Eject({5, 0, 7, false, false});
    Check(emptyChamber.loaded == 0 && emptyChamber.reserve == 5 && Physical::Eject(emptyChamber).reserve == 5,
          "eject returns a partial magazine to an empty reserve exactly once");
    Check(Physical::Eject({5, 0, 7, true, true}).reserve == 0,
          "unlimited ammo keeps the native reserve unchanged");
    Check(Physical::Insert({0, 2, 7, false, false}, inserted) && inserted.loaded == 2 &&
              inserted.reserve == 0 && !inserted.chamber && Physical::Rack(inserted).loaded == 2 &&
              Physical::Rack(inserted).chamber,
          "partial magazine seats before its first round is chambered");
    Check(!Physical::Insert({0, 0, 7, false, false}, inserted) &&
              Physical::Insert({0, 0, 7, false, true}, inserted) && inserted.loaded == 7,
          "only infinite ammo can provide a spare from an empty reserve");
    Physical::Ammo tube{1, 4, 4, true, false};
    Check(Physical::LoadLoose(tube, 2, false) == 2 && tube.loaded == 3 && tube.reserve == 2 && tube.chamber &&
              Physical::LoadLoose(tube, 2, false) == 1 && tube.loaded == 4 && tube.reserve == 1,
          "tube reload takes up to two shells and preserves the live chamber and remaining reserve");
    Physical::Ammo crossbow{0, 1, 1, false, false};
    Check(Physical::LoadLoose(crossbow, 1, true) == 1 && crossbow.chamber && crossbow.reserve == 0 &&
              Physical::LoadLoose(crossbow, 1, true) == 0,
          "seating one crossbow bolt makes it ready without a firearm rack");
    Physical::State loose;
    loose.Step({900, 0.f, 0.f, 3.f, true, false, false, true, true});
    Check(loose.Step({910, 1.f, 0.f, 3.f, true, false, false, true, true}).tookMagazine &&
              loose.Step({920, 0.f, 0.f, 3.f, false, true, false, false, true}).command ==
                  Physical::Command::Insert,
          "a fixed receiver allows pouch loading without a magazine eject");
    Physical::State gesture;
    gesture.Step({1000, 0.f, 0.f, 3.f, true, false, false, true});
    Check(!gesture.Step({1010, 1.f, 0.f, 3.f, true, false, false, true}).tookMagazine,
          "the pouch cannot bypass the eject button");
    gesture.Ejected();
    gesture.Step({1015, 0.f, 0.f, 3.f, false, false, false, true});
    Check(!gesture.Step({1020, 1.f, 0.f, 3.f, false, false, false, true}).claimed &&
              !gesture.Step({1025, 1.f, 0.f, 3.f, true, false, false, true}).claimed,
          "walking an already pressed grip into the pouch cannot steal it from another interaction");
    gesture.Step({1030, 0.f, 0.f, 3.f, true, false, false, true});
    Check(gesture.Step({1040, 1.f, 0.f, 3.f, true, false, false, true}).tookMagazine,
          "grip takes a spare from the pouch after ejecting");
    Check(gesture.TrackingGap(1120) && gesture.Step({1130, 1.f, 0.f, 3.f, false, true, false, true}).claimed,
          "brief tracking loss preserves a magazine in the free hand");
    Check(gesture.Step({1150, 0.f, 0.f, 3.f, false, true, false, true}).command == Physical::Command::Insert,
          "releasing the grip in the receiver is the only insert command");
    gesture.Inserted(false);
    Check(gesture.ActionRequired() && !gesture.Detached(),
          "an empty chamber still requires the action after seating");
    gesture.Step({1160, 1.f, 0.f, 3.f, false, false, true, false});
    gesture.Step({1170, 1.f, -1.f, 3.f, false, false, false, false});
    Check(gesture.Step({1180, 0.f, -1.f, 3.f, false, false, false, false}).command == Physical::Command::None,
          "a short slide travel does not chamber a round");
    gesture.Step({1190, 1.f, 0.f, 3.f, false, false, true, false});
    gesture.Step({1200, 1.f, -3.f, 3.f, false, false, false, false});
    Check(gesture.Step({1210, 0.f, -3.f, 3.f, false, false, false, false}).command == Physical::Command::Rack,
          "a full rearward pull and release chambers the round");
    gesture.Racked();
    Check(!gesture.ActionRequired(), "rack allows fire again");
    gesture.Step({1240, 0.f, 0.f, 3.f, false, false, true, false});
    gesture.Step({1250, 1.f, 0.f, 3.f, false, false, true, false});
    Check(gesture.Step({1260, 0.f, -3.f, 3.f, false, false, false, false}).command == Physical::Command::Rack,
          "a quick rack can reach its rear stop on the same sample that releases Grip");
    gesture.Ejected();
    gesture.Step({2000, 0.f, 0.f, 3.f, true, false, false, true});
    gesture.Step({2010, 1.f, 0.f, 3.f, true, false, false, true});
    Check(gesture.TrackingGap(2700) && !gesture.TrackingGap(3000),
          "a render hitch preserves the carried magazine, but longer loss cancels it safely");
    Check(!gesture.Step({3010, 1.f, 0.f, 3.f, true, false, false, true}).claimed,
          "returning with Grip already pressed cannot take another spare");
    gesture.Step({3020, 0.f, 0.f, 3.f, true, false, false, true});
    Check(gesture.Step({3030, 1.f, 0.f, 3.f, true, false, false, true}).tookMagazine &&
              gesture.Step({3040, 1.f, 0.f, 3.f, false, true, false, true}).claimed &&
              gesture.Step({3050, 0.f, 0.f, 3.f, false, false, false, false}).command ==
                  Physical::Command::None &&
              gesture.Detached(),
          "pulling a spare well clear of the guide cancels insertion");
    const auto withdrawal = [](unsigned age, bool touch, bool cancel, bool looseFeed = false) {
        Physical::State s;
        s.Ejected();
        s.Step({10, 0.f});
        s.Step({20, 1.f, 0, 0, true, false, false, true, looseFeed});
        s.Step({30, 1.f, 0, 0, false, touch, false, false, looseFeed, true});
        s.Step({60, .6f, 0, 0, false, false, false, false, looseFeed, true});
        if (cancel)
            s.CancelGrip();
        const auto released = s.Step({30 + age, 0, 0, 0, false, false, false, false, looseFeed, true});
        Check(!s.Docked() && s.Step({31 + age, 0}).command == Physical::Command::None,
              "release consumes a dock only once");
        return released.command == Physical::Command::Insert;
    };
    Check(withdrawal(220, true, false) && !withdrawal(300, true, false),
          "withdrawal after seating has a bounded Grip release window");
    Check(!withdrawal(80, false, false) && !withdrawal(80, true, true) && !withdrawal(80, true, false, true),
          "no magnetic pickup from a near miss, cancelled hand or loose round");
    Check(ScopedLeftFactory(true, 0xC, 10, 10, 20, 20, true, 100, true, 101, true),
          "leased H2 left item with a native clip selects the original one-hand factory");
    Check(!ScopedLeftFactory(true, 0xD, 10, 10, 20, 20, true, 100, true, 101, true) &&
              !ScopedLeftFactory(true, 0xC, 11, 10, 20, 20, true, 100, true, 101, true) &&
              !ScopedLeftFactory(true, 0xC, 10, 10, 20, 21, true, 100, true, 101, true),
          "right action, other actor and swapped left item never use the lease");
    Check(!ScopedLeftFactory(true, 0xC, 10, 10, 20, 20, true, 100, true, 100, true) &&
              !ScopedLeftFactory(true, 0xC, 10, 10, 20, 20, true, 100, true, 101, false) &&
              !ScopedLeftFactory(false, 0xC, 10, 10, 20, 20, true, 100, true, 101, true),
          "shared item, missing native clip or unavailable hook leaves factory unchanged");
    Check(ScopedRightFactory(true, 0xD, 10, 10, 20, 20, true, 100, true, 101, true),
          "owned right firearm with two distinct items selects its original native right reload action");
    Check(
        ScopedRightFactory(true, 0xD, 10, 10, 20, 20, true, 100, true, 100, true, true),
        "validated shared pistol item selects the right native reload action instead of instant dual action");
    Check(!ScopedRightFactory(true, 0xD, 10, 10, 20, 20, true, 100, true, 100, true, false) &&
              !ScopedRightFactory(true, 0xD, 10, 10, 20, 21, true, 100, true, 100, true, true) &&
              !ScopedRightFactory(true, 0xD, 10, 10, 20, 20, true, 100, true, 100, false, true) &&
              !ScopedRightFactory(true, 0xC, 10, 10, 20, 20, true, 100, true, 100, true, true),
          "shared non-pistol, changed item, absent clip, and wrong hand never select right reload");
    Check(!ScopedRightFactory(true, 0xC, 10, 10, 20, 20, true, 100, true, 101, true) &&
              !ScopedRightFactory(true, 0xD, 11, 10, 20, 20, true, 100, true, 101, true) &&
              !ScopedRightFactory(true, 0xD, 10, 10, 20, 21, true, 100, true, 101, true) &&
              !ScopedRightFactory(true, 0xD, 10, 10, 20, 20, true, 100, true, 100, true) &&
              !ScopedRightFactory(true, 0xD, 10, 10, 20, 20, false, 100, true, 101, true) &&
              !ScopedRightFactory(true, 0xD, 10, 10, 20, 20, true, 100, true, 101, false) &&
              !ScopedRightFactory(false, 0xD, 10, 10, 20, 20, true, 100, true, 101, true),
          "wrong kind, actor, item, ownership, clip or unavailable hook never override the native factory");
    PendingLeftReload pending;
    pending.Enqueue(10, 20, 100, 101, 1000, true);
    Check(pending.Matches(true, 10, 20, 100, 101) && !pending.Ready(1100, false, false),
          "different left firearm waits for the right native request to start");
    Check(!pending.Ready(1120, true, true) && !pending.Ready(2200, true, false),
          "left request survives throughout the native right reload");
    Check(pending.Ready(2210, false, false), "left processor runs after the right action ends");
    pending.Enqueue(10, 20, 100, 101, 2300, true);
    Check(pending.start == 1000, "held/repeated automatic intent does not restart the pending timer");
    Check(!pending.Matches(false, 10, 20, 100, 101) && !pending.Matches(true, 10, 20, 102, 101) &&
              !pending.Matches(true, 10, 20, 100, 103) && !pending.Matches(true, 11, 20, 100, 101),
          "loss of tracking, item swap, transfer or player change invalidates the queued request");
    pending.Reset();
    pending.Enqueue(10, 20, 100, 101, 0xfffffff0u, true);
    Check(!pending.Ready(0x20u, false, false) && pending.Ready(0x100u, false, false),
          "right-start grace remains correct across tick wrap");
    pending.Reset();
    pending.Enqueue(10, 20, 100, 101, 1000, false);
    Check(pending.Ready(1000, false, false),
          "a full or unavailable right gun does not delay the left reload");
    pending.Reset();
    pending.Enqueue(10, 20, 100, 101, 1000, true);
    Check(!pending.Ready(1700, false, true) && pending.Ready(3000, false, true),
          "a stale right-request bit cannot block left forever");
    ReloadButton button;
    Check(!button.Step(true, true), "held A on entry cannot trigger reload");
    Check(!button.Step(true, false) && button.Step(true, true) && !button.Step(true, true),
          "one A edge produces one request");
    Check(!button.Step(false, true) && !button.Step(true, true),
          "tracking loss blocks a held A after reconnection");
    button = {};
    Check(!button.Step(true, true), "weapon or scene change blocks a held A until released");
    Check(!LeftFireAllowed(false, true, false) && !LeftFireAllowed(true, true, true) &&
              LeftFireAllowed(true, true, false),
          "held trigger cannot restart while reloading or before rearming");
    CameraPose wrist{{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {10, 100, 20}};
    Vec3 target{}, direction{}, muzzle{20, 100, 20};
    Check(NativeWeaponMath::ControllerAim(wrist, muzzle, 10000, 150, target, &direction) &&
              direction.x == 1 && target.x == 10020,
          "ballistics uses the controller finger axis");
    const auto before = target;
    Check(!NativeWeaponMath::ControllerAim(wrist, {1000, 100, 20}, 10000, 150, target) &&
              target.x == before.x,
          "detached muzzle rejects aim without output mutation");
    Check(!NativeWeaponMath::ControllerAim(wrist, muzzle, 0, 150, target),
          "invalid range cannot create a native target");
    Check(NativeWeaponMath::MuzzlePoint(wrist, {1, 2, 3}, target) && target.x == 11 && target.y == 102 &&
              target.z == 23,
          "native muzzle alignment uses H2 R/U/F coordinates");
    std::printf("H2 weapon ownership and aiming: %u checks passed.\n", checks);
}
