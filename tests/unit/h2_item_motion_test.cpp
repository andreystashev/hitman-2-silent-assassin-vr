#include "game/interaction/h2_item_motion.hpp"
#include "game/interaction/h2_weapon_sight.hpp"
#include "game/interaction/h2_truck_bed.hpp"
#include "game/interaction/h2_melee_motion.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <type_traits>

namespace {
unsigned checks = 0;
void Check(bool ok, const char* message) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

// Item classes and stock size bits observed across the 22 scenes and
// the shared template list. Names are fixtures, never a runtime allowlist.
void ItemCatalogue() {
    using namespace H2WeaponSight;
    struct Group {
        bool weapon, large;
        std::initializer_list<const char*> names;
    };
    const Group groups[] = {
        {false,
         false,
         {
             "Ammo45ACP",
             "Ammo556",
             "Ammo762",
             "AmmoBolts",
             "AmmoCal22",
             "AmmoCal50",
             "AmmoChloroform",
             "AmmoKnife",
             "AmmoMG",
             "AmmoMagnum",
             "AmmoPistol",
             "AmmoSMG",
             "AmmoShotgun",
             "AmmoSniper",
             "AmmoSniperFake",
             "Binoculars",
             "BombCar",
             "BombRemote",
             "BombRemoteControl",
             "BombRemoteSmall",
             "Cheque",
             "ChocolateBox",
             "Cigar",
             "DollarBills",
             "DrinkingGlassChampagne",
             "DrinkingGlassWater",
             "DustBroom",
             "FishFuguPoisonPiece",
             "GpsTransmitterMicro",
             "GuidanceSystem",
             "HackingDevice",
             "KeyCarFerrari",
             "KeyCard",
             "KeyCardSpecial",
             "KeyChurchSecret",
             "KeyDoor",
             "KeyRoom",
             "KeyWarheads",
             "LockPick",
             "MapNukeLocation",
             "NightvisionGoggles",
             "Pager",
             "PartyInvitation",
             "PhoneMobile",
             "PillGlassPoison",
             "SafeCombination",
             "SmokeBomb",
             "Statue",
             "Stone",
             "Whiskey",
             "WoodenSpoon_01",
         }},
        {false,
         true,
         {
             "FlowerBuket_01",
             "Pizza",
         }},
        {true,
         false,
         {
             "CloseCombatChloroform",
             "CloseCombatFiberWire",
             "CloseCombatKitchenKnife",
             "CloseCombatKnifePentagon",
             "CloseCombatScalpel",
             "GunBeretta92",
             "GunBeretta92Silenced",
             "GunColtPython",
             "GunDesertEagle",
             "GunHardballer",
             "GunHardballerSilenced",
             "GunHardballerSilenced_PICKUP",
             "GunHardballer_PICKUP",
             "GunPSM",
             "GunRuger22Silenced",
             "GunSawnOffShotgun",
             "SmgMP5",
             "SmgUzi",
         }},
        {true,
         true,
         {
             "CloseCombatAxe",
             "CloseCombatGolfClub",
             "CloseCombatSword",
             "RifleAKSU",
             "RifleFranchiSpas12",
             "RifleM4A1",
             "RifleM60",
             "RifleShotgun",
             "RifleSniperBarrettM95",
             "RifleSniperCrossbow",
             "RifleSniperDragunov",
             "RifleSniperDragunovFakeAmmo",
             "RifleSniperR93",
             "RifleSniperWaltherCustom",
             "RifleSniperWaltherWA2000",
             "SmgMP5SD6",
         }},
    };
    unsigned checked = 0;
    for (const auto& group : groups)
        for (const auto name : group.names) {
            const auto large = H2ItemMotion::UsesLargeShoulder(group.large, name);
            const auto size = large ? StorageSize::Large : StorageSize::Small;
            const auto denied = [](std::uintptr_t) { return false; };
            for (bool hand : {false, true}) {
                Carry sight;
                sight.verifiedHands = true;
                if (VisibleCandidate(group.weapon, hand, size))
                    sight.Include(hand, !hand, large, Category(name), 1, denied);
                const bool exposed = group.weapon && (hand || group.large);
                Check((sight.VisibleType(3) != 0) == exposed, name);
                Check(sight.MatchesDisguise(false) == !exposed, name);
                Check((sight.VisibleType(0) != 0) == exposed, name);
                Check(sight.MatchesDisguise(true) == !exposed, name);
            }
            ++checked;
        }
    Check(checked == 87, "all observed models covered");
    Check(EndWeaponAim(true, false, 1, 1) && EndWeaponAim(true, false, 1, 0) &&
              EndWeaponAim(true, false, 0, 1),
          "the last weapon release clears both active and cached aiming");
    Check(!EndWeaponAim(false, false, 1, 1) && !EndWeaponAim(true, true, 1, 1) &&
              !EndWeaponAim(true, false, 2, 1) && !EndWeaponAim(true, false, 0, 0),
          "props, an occupied gun hand, invalid flags and idle actors are untouched");
    Carry released;
    released.verifiedHands = true;
    released.Include(false, false, true, 3, 42, [](std::uintptr_t) { return false; });
    Check(!released.VisibleType(3) && released.MatchesDisguise(false),
          "released SVD cannot survive as a stale native result");
    released.Include(false, true, true, 3, 17, [](std::uintptr_t id) { return id == 17; });
    Check(released.VisibleType(4) == 3 && released.MatchesDisguise(false),
          "allowed shoulder rifle replaces stale hand results");
}

void WeaponSight() {
    ItemCatalogue();
    using namespace H2WeaponSight;
    constexpr std::uintptr_t ak = 17, svd = 42, pistol = 4;
    const auto uniform = [](std::uintptr_t model) { return model == ak; };
    constexpr auto small = StorageSize::Small, large = StorageSize::Large;
    Check(HideOnEntry(small, 0, false) && HideOnEntry(small, 1, false) && HideOnEntry(small, 2, false),
          "concealable mission weapons normalize loose, hidden and reserve states");
    Check(!HideOnEntry(small, 0, true) && !HideOnEntry(small, 3, false) && !HideOnEntry(large, 2, false) &&
              !HideOnEntry(StorageSize::Unknown, 2, false),
          "preserve active hands, large weapons and unknown states");
    Check(!PendingStow(small, false, false) && !PendingStow(large, true, false) &&
              !PendingStow(StorageSize::Unknown, true, false),
          "only confirmed small items are hidden during startup");
    for (const char* name : {"CloseCombatKnifePentagon", "CloseCombatKitchenKnife", "CloseCombatScalpel",
                             "CloseCombatChloroform"}) {
        Carry pending;
        pending.Include(true, PendingStow(small, true, false), false, Category(name), 73, uniform);
        Check(!pending.VisibleType(1) && pending.MatchesDisguise(false),
              "loadout hand stays concealed before first stow");
        pending.Include(false, true, true, Category("RifleSniperSVD"), svd, uniform);
        Check(pending.VisibleType(1) == 3 && !pending.MatchesDisguise(false),
              "hidden item cannot mask a visible rifle");
        Carry drawn;
        drawn.Include(true, PendingStow(small, true, true), false, Category(name), 73, uniform);
        Check(drawn.VisibleType(0) == 1 && !drawn.MatchesDisguise(true),
              "confirmed grip is visible even during startup");
    }
    Carry sight;
    sight.Include(false, true, false, Category("GunBeretta92"), pistol, uniform);
    sight.Include(false, true, false, Category("SmgMP5"), 18, uniform);
    Check(!sight.VisibleType(0) && sight.MatchesDisguise(true),
          "concealed inventory does not affect disguise");
    sight.Include(false, true, true, Category("RifleAK"), ak, uniform);
    sight.Include(false, true, false, Category("GunBeretta92"), pistol, uniform);
    Check(sight.VisibleType(0) == 3 && sight.MatchesDisguise(true),
          "allowed rifle underneath a holstered pistol");
    sight.Include(false, true, true, Category("RifleSniperSVD"), svd, uniform);
    Check(sight.VisibleType(0) == 3 && !sight.MatchesDisguise(true),
          "a second rifle of the same category has a different template");
    sight = {};
    sight.Include(true, true, false, Category("GunBeretta92"), pistol, uniform);
    Check(!sight.VisibleType(2) && sight.MatchesDisguise(false),
          "wheel preview does not expose a concealed weapon");
    sight.Include(true, false, false, Category("GunBeretta92"), pistol, uniform);
    Check(sight.VisibleType(2) == 2 && !sight.MatchesDisguise(false),
          "other held weapon still counts during preview");
    sight = {};
    sight.Include(false, false, true, 3, svd, uniform);
    Check(!sight.VisibleType(0) && sight.MatchesDisguise(true),
          "dropped weapon does not belong to the carrier");
    sight.Include(false, true, true, Category("CloseCombatAxe"), 48, uniform);
    Check(sight.VisibleType(0) == 1 && sight.VisibleType(4) == 4,
          "large melee and higher native categories remain visible");
    Check(!Carry{}.MatchesDisguise(false), "unmodified hands preserve native mismatch");
}

void TruckCargo() {
    using namespace H2TruckBed;
    Bed truck;
    Check(FromBox({{}, {0, 100, 0}}, {120, 100, 190}, truck) && truck.Passenger({32, 1, -8}),
          "military truck recognizes feet on the cargo floor");
    Check(!truck.Passenger({200, 1, 0}) && !truck.Passenger({0, -85, 0}) && !truck.Passenger({0, 206, 0}),
          "the street, cab and roof do not trigger passenger controls");
    Check(truck.Passenger({-23, 56, -101}) && truck.Passenger({-23, 120, -101}) &&
              !truck.Passenger({-23, 185, -101}),
          "the raised ride origin stays on board while the upper volume does not board");
    CameraPose authored;
    Vec3 half;
    Check(
        MilitaryVolume({129.67f, 196.78f, 397.47f}, authored, half) &&
            !MilitaryVolume({263.f, 234.f, 411.f}, authored, half),
        "the cargo-only template is reused for the matching military vehicle, excluding wide scenery groups");
    Bed military;
    const auto volume = VolumeWorld({{}, {1000, 0, 300}}, authored);
    Check(FromBox(volume, half, military) && military.Passenger(Add(military.floor.position, {0, 48, 0})),
          "a military vehicle without a separate mission cargo box still has its native bed");
    CameraPose covered;
    Vec3 coveredHalf;
    Bed snowTruck;
    Check(CoveredVolume({140.36f, 173.05f, 422.73f}, covered, coveredHalf) &&
              FromBox(VolumeWorld({{}, {}}, covered), coveredHalf, snowTruck) &&
              snowTruck.Passenger(Add(snowTruck.floor.position, {0, 48, 0})),
          "the parked covered model inherits the same cargo volume as the moving truck");
    Drop item;
    const CameraPose wrist{{}, {23, 85, 16}};
    Check(Place(truck, wrist, {}, {-3, -4, -6}, {3, 4, 6}, item), "released cargo can settle on the bed");
    Check(!Place(truck, wrist, {0, 0, 2}, {}, {}, item) &&
              !Place(truck, {{}, {187, 100, 0}}, {1, 0, 0}, {}, {}, item),
          "intentional throws and tailgate releases stay in the world");
    const auto landed = item.Pose(truck, 1.f);
    Check(std::fabs(landed.position.y - 4.6f) < .001f, "cargo uses the mesh bottom on the truck floor");
    const Basis rotated{{0, 1, 0}, {0, 0, -1}, {1, 0, 0}};
    Check(FromBox({rotated, {1000, 120, -380}}, {120, 300, 120}, truck) && truck.Passenger({1000, 0, -500}),
          "covered truck uses vertical Z and follows the moving floor");
    const auto moved = item.Pose(truck, 2.f);
    Check(ValidatePose(moved) &&
              H2ItemMotion::Length(Subtract(truck.Local(moved.position), item.end)) < .001f,
          "cargo keeps its local position as the vehicle turns");
}
void TrackedMelee() {
    using namespace H2MeleeMotion;
    const auto sample = [](unsigned tick, Vec3 hands, Vec3 camera = Vec3{}) {
        const Edge tracking{hands, Add(hands, {0, 0, -.65f})};
        return Sample{
            tick, {Add(Scale(tracking.base, 100), camera), Add(Scale(tracking.tip, 100), camera)}, tracking};
    };
    Check(Weapon("CloseCombatSword") == Tool::Sword && Weapon("CloseCombatAxe") == Tool::Axe &&
              Weapon("CloseCombatGolfClub") == Tool::Club &&
              Weapon("CloseCombatKitchenKnife") == Tool::Knife &&
              Weapon("CloseCombatPentagonKnife") == Tool::Knife &&
              Weapon("CloseCombatScalpel") == Tool::Knife && Weapon("CloseCombatFiberWire") == Tool::None,
          "only supported handheld impact props use contact damage");
    Check(StaggerAction(1, 0xc0020048u, 0) && StaggerAction(1, 0xc0020040u, 31),
          "a guard hit and its immediate turn both use the full-body stagger");
    Check(!StaggerAction(1, 0xc0020028u, 15) && !StaggerAction(5, 0xc0020040u, 15) &&
              !StaggerAction(1, 0xc0020040u, NativeStaggerMs),
          "facial playback, looping states and post-knockout actions stay native");
    Check(!NeedsStaggerClip(true, false, false, 63) && NeedsStaggerClip(true, false, false, 64) &&
              !NeedsStaggerClip(true, true, false, 100) && !NeedsStaggerClip(true, false, true, 100) &&
              !NeedsStaggerClip(false, false, false, 100) &&
              NeedsStaggerClip(true, false, false, StaggerDuration(true, false) - 1),
          "only a guard missing the first native hit needs one deferred clip before sleep");
    Check(StaggerDuration(true, true) == StaggerDuration(false, false) &&
              StaggerDuration(true, false) < StaggerDuration(true, true),
          "a verified armed reaction gets the civilian interval with a short fallback for missing clips");
    unsigned nativeTicks = 0;
    AdvanceStaggerClock(100, 100, true, nativeTicks);
    AdvanceStaggerClock(100, 612, true, nativeTicks);
    AdvanceStaggerClock(612, 900, false, nativeTicks);
    AdvanceStaggerClock(900, 1412, true, nativeTicks);
    Check(StaggerMilliseconds(nativeTicks) == 1000,
          "scaled native clock excludes paused and duplicate eye updates");
    AdvanceStaggerClock(1412, 10, true, nativeTicks);
    Check(StaggerMilliseconds(nativeTicks) == 1000, "clock reset does not complete a pending stagger");
    AdvanceStaggerClock(0xfffffff0u, 0x10u, true, nativeTicks);
    Check(nativeTicks == 1056, "native clock wrap advances normally");
    struct RecordMemory {
        std::uintptr_t owner = 0x2000, clip = 0x3000;
        unsigned state = 1, id = 7;
        bool Read(std::uintptr_t at, std::uintptr_t& v) const {
            if (at == 0x1074) {
                v = owner;
                return true;
            }
            if (at == 0x1070) {
                v = clip;
                return true;
            }
            if (at == 0x1044) {
                v = state;
                return true;
            }
            if (at == 0x1048) {
                v = id;
                return true;
            }
            return false;
        }
    } record;
    const auto playback = [&](auto at, auto& v) {
        std::uintptr_t value = 0;
        if (!record.Read(at, value))
            return false;
        v = static_cast<std::remove_reference_t<decltype(v)>>(value);
        return true;
    };
    Check(LiveStaggerRecord(0x1000, 0x2000, 0x3000, 7, playback), "native active record can be reused");
    record.owner = 0x4000;
    Check(!LiveStaggerRecord(0x1000, 0x2000, 0x3000, 7, playback),
          "recycled record owned by another NPC is refused");
    record.owner = 0x2000;
    record.state = 0xffffffffu;
    Check(!LiveStaggerRecord(0x1000, 0x2000, 0x3000, 7, playback), "expired native record is refused");
    record.state = 1;
    record.id = 8;
    Check(!LiveStaggerRecord(0x1000, 0x2000, 0x3000, 7, playback), "replaced native animation ID is refused");
    Gesture motion;
    Stroke stroke;
    for (const Vec3 direction :
         {Vec3{.084f, 0, 0}, Vec3{0, -.084f, 0}, Vec3{-.058f, -.058f, 0}, Vec3{0, 0, -.084f}}) {
        motion.Reset();
        Check(!motion.Step(sample(100, {}), 100, stroke) &&
                  motion.Step(sample(134, direction), 100, stroke) &&
                  Length(Subtract(stroke.to.tip, stroke.from.tip)) > 8.f,
              "horizontal, vertical, diagonal and thrust gestures use their swept edges");
    }
    motion.Reset();
    motion.Step(sample(100, {}), 100, stroke);
    Check(!motion.Step(sample(134, {}, {20, -18, 13}), 100, stroke),
          "camera and gait offsets alone cannot cause melee damage");
    motion.Hit();
    Check(!motion.Step(sample(166, {.1f, 0, 0}), 100, stroke) &&
              !motion.Step(sample(193, {.02f, 0, 0}), 100, stroke) &&
              !motion.Step(sample(220, {.12f, 0, 0}), 100, stroke) &&
              !motion.Step(sample(247, {}, {}), 100, stroke),
          "after contact, pulling the weapon back and rocking it cannot start another strike");
    Check(!motion.Step(sample(342, {.18f, 0, 0}), 100, stroke), "bad tracking gaps discard the sweep");
    Check(!motion.Step(sample(372, {.65f, 0, 0}), 100, stroke), "controller jumps cannot cause damage");
    Check(!motion.Step(sample(430, {.65f, 0, 0}), 100, stroke) &&
              !motion.Step(sample(489, {.65f, 0, 0}), 100, stroke) &&
              !motion.Step(sample(550, {.65f, 0, 0}), 100, stroke) &&
              motion.Step(sample(594, {.76f, 0, 0}), 100, stroke),
          "a settled hand can make a new strike");
    Swish sound;
    const auto swing = [&](unsigned time, float translation, float turn) {
        const Vec3 hand{translation, 0, 0};
        return sound.Step(time, {hand, Add(hand, {std::sin(turn), 0, -std::cos(turn)})}, hand);
    };
    bool shakySound = false;
    for (unsigned i = 0; i < 20; ++i)
        shakySound = swing(100 + i * 12, i % 2 ? .016f : 0.f, i % 2 ? .055f : 0.f) || shakySound;
    Check(!shakySound, "short movements and quick wrist rocking with a long weapon are silent");
    sound.Reset();
    Check(!swing(400, 0, 0) && !swing(414, .09f, 0) && !swing(428, .18f, 0) && swing(442, .36f, 0) &&
              !swing(456, .45f, 0) && !swing(470, .32f, 0) && !swing(484, .23f, 0) && !swing(498, .14f, 0) &&
              !swing(512, .05f, 0),
          "one committed swing sounds once through the immediate return motion");
    sound.Reset();
    Check(!swing(410, 0, 0) && !swing(430, .12f, 0) && !swing(440, .12f, 0) && !swing(460, .24f, 0) &&
              !swing(470, .24f, 0) && swing(490, .36f, 0) && !swing(500, .36f, 0) && !swing(520, .48f, 0),
          "duplicate poses between meaningful samples neither swallow nor repeat a swish");
    sound.Reset();
    bool rocked = false;
    for (unsigned i = 0; i < 20; ++i)
        rocked = swing(250 + i * 16, i % 2 ? .075f : -.075f, i % 2 ? .21f : -.21f) || rocked;
    Check(!rocked, "a short back-and-forth sweep with a long weapon never sustains a swish");
    sound.Reset();
    Check(!swing(510, 0, 0) && !swing(524, 0, .25f) && !swing(538, 0, .50f) && swing(552, 0, .78f),
          "a large intentional wrist swing qualifies while the handle stays put");
    motion.Reset();
    Check(!motion.Step(sample(700, {}), 100, stroke, Tool::Fist) &&
              !motion.Step(sample(720, {.018f, 0, 0}), 100, stroke, Tool::Fist) &&
              motion.Step(sample(740, {.063f, 0, 0}), 100, stroke, Tool::Fist) && stroke.from.base.x == 0.f &&
              motion.Step(sample(760, {.108f, 0, 0}), 100, stroke, Tool::Fist) && stroke.from.base.x > 4.f,
          "a deliberate short punch includes its start once and never repeats the old segment");
    motion.Reset();
    Check(!motion.Step(sample(700, {}), 100, stroke, Tool::Fist) &&
              !motion.Step(sample(717, {.017f, 0, 0}), 100, stroke, Tool::Fist) &&
              !motion.Step(sample(734, {.035f, 0, 0}), 100, stroke, Tool::Fist) &&
              !motion.Step(sample(751, {.063f, 0, 0}), 100, stroke, Tool::Fist),
          "a slow reach past a guard to pick up an item is not a punch");
    motion.Reset();
    Check(!motion.Step(sample(700, {}), 100, stroke, Tool::Fist) &&
              !motion.Step(sample(708, {.047f, 0, 0}), 100, stroke, Tool::Fist) &&
              !motion.Step(sample(716, {.002f, 0, 0}), 100, stroke, Tool::Fist),
          "a transient sub-frame jump while closing the grip cannot knock someone out");
    motion.Reset();
    Check(!motion.Step(sample(700, {}), 100, stroke, Tool::Fist) &&
              motion.Step(sample(723, {.052f, 0, 0}), 100, stroke, Tool::Fist) && stroke.from.base.x == 0.f,
          "a compact forward punch registers before the wrist passes the contact");
    motion.Reset();
    Check(!motion.Step(sample(700, {}), 100, stroke, Tool::Firearm) &&
              motion.Step(sample(735, {.044f, 0, 0}), 100, stroke, Tool::Firearm) &&
              Length(Subtract(stroke.to.tip, stroke.from.tip)) > 4.f,
          "short deliberate muzzle strikes sweep the muzzle");
    motion.Reset();
    Check(HandContact(Tool::Prop) && Blunt(Tool::Prop) && !Cutting(Tool::Prop) && !Bare(Tool::Prop),
          "held mission props use the nonlethal hand contact route");
    Check(!motion.Step(sample(700, {}), 100, stroke, Tool::Prop) &&
              !motion.Step(sample(730, {.020f, 0, 0}), 100, stroke, Tool::Prop) &&
              motion.Step(sample(756, {.062f, 0, 0}), 100, stroke, Tool::Prop) && stroke.from.base.x == 0.f,
          "a held prop needs a deliberate swing and retains the initial hand sweep");
    motion.Reset();
    Check(!motion.Step(sample(700, {}), 100, stroke, Tool::Palm) &&
              !motion.Step(sample(730, {.020f, 0, 0}), 100, stroke, Tool::Palm) &&
              motion.Step(sample(760, {.055f, 0, 0}), 100, stroke, Tool::Palm),
          "a short deliberate open palm gesture needs less speed than a punch");
    const auto impact = sample(820, {});
    const Vec3 shaftContact{0, 0, -40};
    const auto withdrawn = sample(950, {0, 0, .19f});
    Check(DistanceToEdge(shaftContact, withdrawn.world) < .001f &&
              WeaponClearedImpact(impact, withdrawn, shaftContact, 100),
          "a real withdrawal rearms a long club even when the old impact is still somewhere along its shaft");
    Check(!WeaponClearedImpact(impact, sample(860, {0, 0, .19f}), shaftContact, 100) &&
              !WeaponClearedImpact(impact, sample(950, {.01f, 0, 0}, {30, 0, 0}), shaftContact, 100),
          "immediate rebound and locomotion cannot rearm the same swing");
    for (const auto tool : {Tool::Club, Tool::Sword, Tool::Knife, Tool::Axe}) {
        motion.Reset();
        Check(!motion.Step(withdrawn, 100, stroke, tool) &&
                  motion.Step(sample(990, {0, 0, .11f}), 100, stroke, tool),
              "the next deliberate swing starts from the withdrawn position without changing hands");
    }
    Edge edge;
    Check(EdgeFromModel({-90, -3, -4}, {8, 4, 3}, {4, 0, 0}, 100, Tool::Club, edge) && edge.tip.x == -90 &&
              edge.base.x == 8,
          "the full rigid model is swept even when its tip lies on its negative authored axis");
    Check(EdgeFromModel({-6, -8, -39}, {6, 8, 82}, {0, 0, 3}, 100, Tool::Firearm, edge) && edge.tip.z == 82 &&
              edge.base.z == -39,
          "the model's rifle stock and muzzle both belong to the swept weapon");
    Check(DistanceToEdge({0, 5, -35}, edge) == 5.f && DistanceToEdge({0, 0, -52}, edge) == 13.f,
          "the contact stays latched along the entire barrel and stock until the weapon is withdrawn");
    const Edge rifle{{-48, 4, 5}, {87, 4, 5}};
    Check(FirearmEdge({0, 4, 5}, {85, 4, 5}, &rifle, 100, edge) && edge.base.x == -48.f && edge.tip.x == 87.f,
          "the authored muzzle selects the axis for the complete rifle model");
    const Edge unrelated{{0, 4, -60}, {0, 4, 90}};
    Check(FirearmEdge({0, 4, 5}, {85, 4, 5}, &unrelated, 100, edge) && edge.tip.x == 85.f &&
              edge.tip.z == 5.f,
          "an unrelated model axis does not shorten or extend the muzzle");
}
} // namespace

int main() {
    using H2ItemMotion::PickupIndexFresh;
    const H2ItemMotion::EntityReference oldPickup{100, 0x12000}, newPickup{200, 0x12000};
    const auto resolvePickup = [](std::uint32_t reference) -> std::uintptr_t {
        return reference == 200 ? 0x12000 : 0;
    };
    Check(!oldPickup.Live(resolvePickup) && newPickup.Live(resolvePickup) && !(oldPickup == newPickup),
          "a recycled native address cannot inherit the previous grip candidate or caption");
    Check(PickupIndexFresh(true, 1000, 1119, 8, 8, true) && !PickupIndexFresh(true, 1000, 1120, 8, 8, true),
          "a grip uses a recently reconciled index and rescans when necessary");
    Check(PickupIndexFresh(true, 1000, 2499, 8, 8, false) && !PickupIndexFresh(true, 1000, 2500, 8, 8, false),
          "periodic reconciliation catches changes outside the native attachment path");
    Check(!PickupIndexFresh(true, 1000, 1001, 8, 9, false) &&
              !PickupIndexFresh(false, 1000, 1001, 8, 8, false) &&
              !PickupIndexFresh(true, 0, 1001, 8, 8, false),
          "mutation, unsupported profile and mission reset require a fresh walk");
    Check(PickupIndexFresh(true, 0xfffffff0u, 20, 8, 8, true),
          "index age survives the system tick wraparound");
    using namespace H2ItemMotion;
    WeaponSight();
    TruckCargo();
    TrackedMelee();
    Vec3 bounce;
    Check(!SoftenRigidImpact({3, -2, 0}, {3, -2.3f, 0}, 100, bounce),
          "native gravity remains in control in open flight");
    Check(SoftenRigidImpact({1, -2, 0}, {1, 13, 0}, 100, bounce) && bounce.y > 0.f && bounce.y < 1.f &&
              bounce.x < 1.f,
          "a surface cannot launch a gently dropped gun back into the air");
    Check(SoftenRigidImpact({-8, 1, 0}, {9, 1, 0}, 100, bounce) && bounce.x < 3.f && bounce.x > 0.f,
          "a glancing impact still deflects but does not preserve full rebound speed");
    Check(Length(DragStep({}, {.35f, 0, 0}, 100, .016f)) == 0.f &&
              Length(DragStep({}, {60, 0, 0}, 100, .016f)) <= 4.81f,
          "the drag target ignores sub-centimetre tracking jitter and limits sudden movement");
    Check(QuietRigidMotion({0, -.40f, 0}, {.26f, .09f, .42f}, .55f, 100) &&
              !QuietRigidMotion({0, -2.7f, 0}, {0, .3f, 0}, .1f, 100) &&
              !QuietRigidMotion({0, 0, 0}, {0, 0, 0}, 1.2f, 100),
          "settling never treats a substantial impact or spin as residual jitter");
    Check(H2MeleeMotion::Cutting(H2MeleeMotion::Tool::Knife) &&
              H2MeleeMotion::Cutting(H2MeleeMotion::Tool::Axe) &&
              !H2MeleeMotion::Cutting(H2MeleeMotion::Tool::Club) &&
              !H2MeleeMotion::Cutting(H2MeleeMotion::Tool::Firearm),
          "blades and axes keep the lethal damage path and blunt implements stagger");
    const CameraPose victim{{{1, 0, 0}, {0, 1, 0}, {0, 0, -1}}, {13018.f, 291.f, 2952.f}};
    Vec3 localHit, localTravel;
    Check(H2MeleeMotion::LocalImpact(victim, {13030, 416, 2957}, {0, 0, 3}, localHit, localTravel) &&
              Length(Subtract(localHit, {-5, 125, 12})) < .01f &&
              Length(Subtract(localTravel, {-1, 0, 0})) < .01f,
          "a blade sweep or throw produces a victim-local contact and unit direction");
    Check(!H2MeleeMotion::LocalImpact(victim, victim.position, {}, localHit, localTravel),
          "a stationary blade cannot supply a valid spray vector");
    const Vec3 actor{13018.f, 291.f, 2952.f}, viewer{12900.f, 277.f, 2952.f};
    const Vec3 inviteLow{48.8f, 5.7f, -25.f}, inviteHigh{53.5f, 10.4f, -20.3f};
    const Basis tilted{{1, 0, 0}, {0, 0, -1}, {0, -1, 0}};
    const CameraPose invitation{tilted, PropOnGround(tilted, inviteLow, inviteHigh, actor, 100)};
    const auto center = PropCenter(invitation, inviteLow, inviteHigh);
    Check(!AtFloor((invitation.position.y - actor.y) / 100) && AtFloor((center.y - actor.y) / 100) &&
              Length(Subtract(center, actor)) < 3.1f,
          "the invitation rests and qualifies for standing pickup at its visible mesh despite a high pivot");
    const auto ground = [](Vec3 a, Vec3 b, float& fraction) {
        if (b.y >= a.y)
            return false;
        fraction = (a.y - 277.f) / (a.y - b.y);
        return true;
    };
    const auto firstDrop = NpcDropPoint(actor, viewer, 0, 100, ground);
    const auto nextDrop = NpcDropPoint(actor, viewer, 1, 100, ground);
    Check(firstDrop.supported && std::abs(firstDrop.point.y - 277.f) < .01f && firstDrop.point.x < actor.x &&
              Length(Subtract(actor, firstDrop.point)) < 65.f,
          "hidden NPC inventory lands on the ground beside the body in world coordinates");
    Check(nextDrop.supported && Length(Subtract(firstDrop.point, nextDrop.point)) > 35.f,
          "different NPC possessions have distinct pickup positions");
    const auto edge = NpcDropPoint(actor, viewer, 0, 100, [&](Vec3 a, Vec3 b, float& t) {
        return b.x > actor.x - 50.f && ground(a, b, t);
    });
    Check(edge.supported && edge.point.x > actor.x - 50.f, "skip a drop over the edge of a pier");
    const auto blocked = NpcDropPoint(actor, actor, 0, 100, [](Vec3, Vec3, float&) { return true; });
    Check(!blocked.supported && Length(Subtract(blocked.point, actor)) < 15.f,
          "a blocked search retains gravity and starts at the actor");
    using Event = GripEdge::Event;
    GripEdge grip;
    Check(grip.Update(.9f) == Event::None, "already held Grip cannot pick up after entering gameplay");
    Check(grip.Update(.1f) == Event::None && grip.Update(.75f) == Event::Press,
          "neutral then squeeze produces a single press");
    Check(grip.Update(.5f) == Event::None && grip.Update(.7f) == Event::None,
          "grip hysteresis ignores jitter");
    Check(grip.Update(.2f) == Event::Release && grip.Update(0) == Event::None,
          "release is reported only once");
    grip.Update(.8f);
    grip.Update(std::numeric_limits<float>::quiet_NaN());
    Check(grip.Update(0) == Event::None, "tracking loss does not drop an item");
    grip.Update(.8f);
    grip.Pause(true);
    Check(grip.Update(.2f) == Event::Release, "a continuously tracked grip survives Y closing the inventory");
    grip.Update(.8f);
    grip.Pause(false);
    Check(grip.Update(.2f) == Event::None, "letting go inside the menu cannot throw after it closes");
    Check(ShoulderPocket({0, 1.7f, 0}, {.24f, 1.55f, .28f}, {0, 0, 1}, 1) &&
              ShoulderPocket({0, 1.7f, 0}, {-.24f, 1.55f, .28f}, {0, 0, 1}, 0),
          "each hand reaches its own shoulder pocket behind the head");
    Check(!ShoulderPocket({0, 1.7f, 0}, {.24f, 1.55f, -.28f}, {0, 0, 1}, 1) &&
              !ShoulderPocket({0, 1.7f, 0}, {-.24f, 1.55f, .28f}, {0, 0, 1}, 1),
          "the front and the opposite shoulder cannot stow the item");
    Check(ShoulderPocket({0, 1.7f, 0}, {.28f, 1.55f, -.24f}, {.9f, .43f, 0}, 1),
          "head yaw rotates the pocket while pitch leaves its height unchanged");
    Check(!ShoulderPocket({0, 1.7f, 0}, {.24f, 1.55f, .036f}, {0, 0, 1}, 1) &&
              ShoulderPocket({0, 1.7f, 0}, {.24f, 1.55f, .036f}, {0, 0, 1}, 1, true),
          "a hand that reached its shoulder can release at the edge of the slot");
    Check(ShoulderSlot({0, 1.7f, 0}, {.22f, 1.65f, .24f}, {0, 0, 1}, 0) == 1 &&
              ShoulderSlot({0, 1.7f, 0}, {-.22f, 1.65f, .24f}, {0, 0, 1}, 1) == 0 &&
              ShoulderSlot({0, 1.7f, 0}, {0, 1.65f, .24f}, {0, 0, 1}) == NoHolster,
          "the holster is selected by physical position across the shoulders");
    Check(!UsesLargeShoulder(true, "GunBeretta92") &&
              !UsesLargeShoulder(true, "GunHardballerSilenced_PICKUP") &&
              !UsesLargeShoulder(true, "GunColtPython") && UsesLargeShoulder(true, "RifleShotgun") &&
              UsesLargeShoulder(true, "GunSawnOffShotgun") && !UsesLargeShoulder(false, "SmgMP5"),
          "compact handguns cannot replace a shoulder rifle even when the stock size marks them large");

    CameraPose wrist;
    wrist.position = {2400.f, 140.f, -1290.f};
    const Vec3 boxCenter{3.f, 2.f, -4.f};
    Check(!PropNearWrist(true, {}, wrist.position, 100.f) && !PropNearWrist(false, {}, {}, 100.f) &&
              !PropNearWrist(true, {2410, 140, -1340}, wrist.position, 100.f),
          "an inventory transform or stale room position cannot launch a dropped lockpick");
    Check(PropNearWrist(true, {2410, 140, -1290}, wrist.position, 100.f) &&
              PropNearWrist(true, {}, {0, 0, 2}, 100.f),
          "a nearby native prop attachment remains valid even near the level origin");
    Check(ReturnedToPickup({250, 10, 0}, {1, 0, 0}, {}, 100.f, 17, 350),
          "a jump back to the pickup marker is distinguishable from physics");
    Check(!ReturnedToPickup({20, 0, 0}, {1, 0, 0}, {}, 100.f, 17, 350) &&
              !ReturnedToPickup({250, -260, 0}, {1, 0, 0}, {}, 100.f, 17, 350) &&
              !ReturnedToPickup({250, 10, 0}, {50, 0, 0}, {}, 100.f, 17, 350),
          "ordinary travel, recovery from below the floor and other destinations stay native");
    Check(JumpedAfterImpact({250, 10, 0}, {1, 0, 0}, 100.f, 16) &&
              JumpedAfterImpact({250, 10, 0}, {80, 20, 0}, 100.f, 0),
          "An abrupt reset after contact can be detected without a pickup marker");
    Check(!JumpedAfterImpact({250, 10, 0}, {239, 5, 0}, 100.f, 16) &&
              !JumpedAfterImpact({250, -260, 0}, {1, 0, 0}, 100.f, 16) &&
              !JumpedAfterImpact({250, 10, 0}, {1, 0, 0}, 100.f, 200),
          "Flight, out-of-level recovery and missed updates do not imply a reset");
    for (unsigned side = 0; side < 2; ++side) {
        const auto supply = SupplyHandPose(wrist, boxCenter, 2.f, 100.f, side);
        Check(ValidatePose(supply, .05f) &&
                  Length(Subtract(PickupWorld(supply, boxCenter), PickupWorld(wrist, {10.8f, 0.f, 4.2f}))) <
                      .001f &&
                  Dot(supply.basis.up, wrist.basis.up) == (side ? 1.f : -1.f),
              "stock supply mesh clears palm depth and follows either wrist with a mirrored thumb axis");
        const auto optic = OpticHandPose(wrist, boxCenter, 100.f, side);
        Check(ValidatePose(optic, .05f) &&
                  Length(Subtract(PickupWorld(optic, boxCenter),
                                  PickupWorld(wrist, {13.3f, side ? 3.f : -3.f, 2.2f}))) < .001f,
              "optical mesh stays near the fingertips and the mirrored thumb rather than the cuff");
    }
    CameraPose leftNative = wrist;
    leftNative.position = PickupWorld(wrist, {7.76f, .20f, -4.41f});
    const auto fixedBino = BinocularHandPose(wrist, leftNative, 100.f, 0);
    Check(Length(Subtract(fixedBino.position, PickupWorld(wrist, {7.76f, .20f, 4.41f}))) < .001f &&
              Dot(fixedBino.basis.forward, leftNative.basis.forward) > .999f,
          "mirror the native left binocular palm depth while preserving its authored orientation");
    Check(Length(Subtract(BinocularHandPose(wrist, leftNative, 100.f, 1).position, leftNative.position)) <
              .001f,
          "leave the stock right binocular attachment untouched");
    wrist = {};
    Motion motion;
    const CameraPose item{{}, {115.f, 120.f, -16.f}};
    motion.Track(100, wrist);
    motion.Track(124, wrist);
    motion.Track(148, wrist);
    const auto sample = [&](unsigned tick) { return Estimate(motion, tick, {}, {}); };
    const auto stationary = Release(sample(148), item, 100.f);
    Check(stationary.previousOrigin.x == item.position.x && stationary.origin.y == item.position.y,
          "open a still hand to drop without an impulse");
    motion = {};
    motion.Track(200, wrist);
    wrist.position = {0, .045f, -.12f};
    motion.Track(222, wrist);
    wrist.position = {0, .09f, -.24f};
    motion.Track(248, wrist);
    const auto thrown = Release(sample(250), item, 100.f);
    Check(thrown.previousOrigin.x < item.position.x - 9.f && thrown.previousOrigin.y < item.position.y &&
              thrown.origin.z == item.position.z,
          "a physical forward toss maps to native world displacement at the correct scale");
    const auto stale = Release(sample(400), item, 100.f);
    Check(stale.previousOrigin.x == item.position.x, "stale samples cannot apply a throw impulse");
    Motion flick;
    for (const auto& point : std::array<Sample, 5>{{{800, {{}, {0, 0, 0}}},
                                                    {823, {{}, {0, 0, -.075f}}},
                                                    {847, {{}, {0, 0, -.165f}}},
                                                    {866, {{}, {0, 0, -.165f}}},
                                                    {884, {{}, {0, 0, -.165f}}}}})
        flick.Track(point.tick, point.pose);
    const auto forward = Estimate(flick, 884, {}, {});
    Check(forward.velocity.x > 3.f && forward.velocity.y > .15f,
          "a braked forward throw keeps speed and a small arc");
    wrist.position = {900.f, 0.f, 0.f};
    motion.Track(378, wrist);
    Check(motion.count == 1 && Length(sample(379).velocity) == 0.f,
          "a tracking gap cannot produce teleport speed");
    motion = {};
    wrist = {};
    motion.Track(400, wrist);
    wrist.position = {0, 0, -.60f};
    motion.Track(450, wrist);
    Check(std::fabs(Length(sample(450).velocity) - 9.5f) < .01f, "valid fast throws have a bounded speed");
    wrist.position = {8.f, 0, 0};
    motion.Track(475, wrist);
    Check(motion.count == 1 && Length(sample(475).velocity) == 0.f,
          "single-sample tracking jumps cannot turn into throws");
    motion = {};
    wrist = {};
    motion.Track(490, wrist);
    wrist.position.y = .018f;
    motion.Track(519, wrist);
    wrist.position.y = .035f;
    motion.Track(549, wrist);
    Check(sample(549).velocity.y > .9f && sample(549).velocity.y < 1.45f,
          "a short vertical toss gains enough lift without becoming a hard throw");
    motion = {};
    wrist = {};
    motion.Track(700, wrist);
    wrist.position = {.027f, .058f, 0};
    motion.Track(722, wrist);
    wrist.position = {.057f, .095f, 0};
    motion.Track(744, wrist);
    wrist.position = {.065f, .069f, 0};
    motion.Track(766, wrist);
    const auto loft = sample(766).velocity;
    Check(loft.y > 2.8f && loft.y <= 3.6f && std::hypot(loft.x, loft.z) > .55f,
          "an upward toss retains lift through braking and keeps its sideways movement");
    wrist.position = {.065f, .012f, 0};
    motion.Track(789, wrist);
    Check(sample(789).velocity.y <= 0.f,
          "lowering the hand after an upswing does not launch the weapon upward");
    motion = {};
    wrist = {};
    motion.Track(560, wrist);
    motion.Track(578, wrist);
    wrist.position.y = .13f;
    motion.Track(584, wrist);
    wrist.position.y = .18f;
    motion.Track(597, wrist);
    Check(motion.count == 4 && sample(597).velocity.y > 2.f,
          "a repeated host pose before the next sensor update does not discard a valid toss");
    motion = {};
    wrist = {};
    motion.Track(600, wrist);
    wrist.position.x = .005f;
    motion.Track(620, wrist);
    wrist.position.x = .001f;
    motion.Track(644, wrist);
    Check(Length(sample(644).velocity) == 0.f,
          "low-amplitude controller jitter lets the item fall under gravity");
    motion = {};
    wrist = {};
    motion.Track(660, wrist);
    const Quat spin{0, std::sin(.23f), 0, std::cos(.23f)};
    wrist.basis = {Rotate(spin, wrist.basis.forward), Rotate(spin, wrist.basis.up),
                   Rotate(spin, wrist.basis.right)};
    motion.Track(710, wrist);
    const auto spun = Release(sample(710), item, 100.f);
    Check(Length(sample(710).spin) > 4.f && spun.origin.x == spun.previousOrigin.x &&
              std::fabs(Dot(spun.previous.forward, spun.present.right)) > .05f &&
              ValidateBasis(spun.previous),
          "turning the wrist produces bounded angular velocity on the rigid body");
    wrist = {};
    Check(ReachScore(wrist, {0.f, 1.f, -14.f}, 100.f) < ReachScore(wrist, {0.f, 1.f, 14.f}, 100.f),
          "the controller points to the pickup in front of its grip");
    Check(PickupScore(wrist, {0.f, 5.f, -13.f}, 100.f) < PickupScore(wrist, {1.f, -7.f, -95.f}, 100.f),
          "an item within hand reach wins over a farther item under the grip aim");
    Check(PickupScore(wrist, {31.f, -6.f, -110.f}, 100.f) < PickupMiss &&
              PickupScore(wrist, {44.f, 0.f, -95.f}, 100.f) == PickupMiss &&
              PickupScore(wrist, {0.f, 0.f, -174.f}, 100.f) < PickupMiss &&
              PickupScore(wrist, {0.f, 0.f, -176.f}, 100.f) == PickupMiss,
          "floor pickup uses an expanding cone and at most 1.75 metres");
    Check(PickupScore(wrist, {2.f, -2.f, -126.f}, 100.f) < PickupScore(wrist, {13.f, 0.f, -34.f}, 100.f),
          "where several items overlap, the weapon closest to the pointing ray wins");
    Vec3 target{};
    Check(PickupSegment(wrist, {-49.f, 0.f, -75.f}, {48.f, 0.f, -78.f}, 100.f, target) < 2.f &&
              std::fabs(target.x) < 1.f,
          "a rifle can be targeted by its body even when the pivot and muzzle both miss the ray");
    Check(PickupSegment(wrist, {-49.f, 0.f, -75.f}, {800.f, 0.f, -78.f}, 100.f, target) == 2.f &&
              target.x == -49.f,
          "an unrelated or corrupt marker cannot extend physical pickup reach");
    Check(AtFloor(.28f) && !AtFloor(.285f) && !AtFloor(-.60f) && !AtFloor(NAN),
          "only objects close to the tracked player's floor use long-distance focus");
    CameraPose raised{{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {55.f, 20.f, -3.f}};
    Check(PickupBox(wrist, raised, {-43.f, -3.f, -5.f}, {43.f, 3.f, 5.f}, 100.f, false, target) < .24f &&
              std::fabs(target.x - 12.f) < .001f,
          "a raised rifle is reachable at the closest mesh edge from below");
    wrist.position = {15.f, 48.f, 20.f};
    Check(PickupBox(wrist, raised, {-43.f, -3.f, -5.f}, {43.f, 3.f, 5.f}, 100.f, false, target) < .35f,
          "the same raised mesh is reachable from above or the side");
    wrist = {};
    raised.position = {0.f, 0.f, -65.f};
    Check(
        PickupBox(wrist, raised, {-20.f, -3.f, -5.f}, {20.f, 3.f, 5.f}, 100.f, false, target) == PickupMiss &&
            PickupBox(wrist, raised, {-20.f, -3.f, -5.f}, {20.f, 3.f, 5.f}, 100.f, true, target) < PickupMiss,
        "aim extension accepts the same distant weapon only beside the floor");
    const float bodyReach = 23.f * 23.f;
    BodyChoice choice(bodyReach);
    Check(!choice.Selected(), "no eligible limb leaves the hand empty");
    choice.For(true) = {1, 1.f};
    Check(choice.Selected() == 1, "both hands can still hold the only reachable body");
    choice.For(false) = {2, 22.f};
    Check(choice.Selected() == 2, "a different reachable body wins over the opposite hand's own limb");
    Check(BodyReachScore({6.f, -140.f, 0.f}, {}, {0, -1, 0}, 100.f) < bodyReach &&
              BodyReachScore({6.f, -140.f, 0.f}, {}, {0, 0, -1}, 100.f) < bodyReach &&
              BodyReachScore({6.f, -140.f, 0.f}, {}, {0, 1, 0}, 100.f) > bodyReach &&
              !std::isfinite(BodyReachScore({0.f, -200.f, 0.f}, {}, {0, -1, 0}, 100.f)),
          "standing body pickup reaches a limb below the palm or along the downward aim");
    Check(!std::isfinite(BodyReachScore({40.f, -140.f, 0.f}, {}, {0, -1, 0}, 100.f)) &&
              !std::isfinite(BodyReachScore({33.f, -140.f, 0.f}, {}, {0, 0, -1}, 100.f)),
          "pointing at the middle of a body cannot pull in an endpoint off to the side");
    Check(BodyReachScore({28.f, -140.f, 0.f}, {}, {0, -1, 0}, 100.f) < bodyReach &&
              !std::isfinite(BodyReachScore({28.f, -140.f, 0.f}, {}, {0, 0, -1}, 100.f)),
          "a controller pointing down reaches an offset limb from standing height");
    Check(StorageShoulder(0, true, false) == 1 && StorageShoulder(1, false, true) == 0 &&
              StorageShoulder(0, true, true) == 0 && StorageShoulder(1, false, false) == 1,
          "wheel storage fills the empty shoulder before replacing a weapon");
    std::printf("H2 tracked item motion: %u checks passed.\n", checks);
}
