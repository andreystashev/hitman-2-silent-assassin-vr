#include "game/ui/h2_wrist_hud.hpp"
#include "game/ui/h2_weapon_hud_data.hpp"
#include "game/ui/h2_main_menu_layout.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
unsigned checks = 0;
void Check(bool pass, const char* message) {
    ++checks;
    if (!pass) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
bool Close(float a, float b) {
    return std::fabs(a - b) < .0001f;
}
} // namespace

int main() {
    using namespace H2WristHud;
    const auto run = Rect::Centered(-3.8f, -2.6f, 1.95f, .145f);
    const auto subtitle = ReadingPanel(run, 6.f, -.032f, true, 0);
    const auto opposite = ReadingPanel(run, 6.f, .032f, true, 0);
    const auto notice = ReadingPanel(run, 6.f, 0.f, false, 0);
    Check(OwnsPageSprite(0x2000, 3, 0x2010) && !OwnsPageSprite(0x2000, 3, 0x1010) &&
              !OwnsPageSprite(0x2000, 3, 0x2004) && !OwnsPageSprite(0x2000, 3, 0x2018),
          "capture every native text page from its own descriptor allocation");
    Check(Close(subtitle.MidX(), -opposite.MidX()) && subtitle.Height() > run.Height() &&
              subtitle.Height() <= .0485f * 6.f && subtitle.top < 0.f,
          "subtitle layers share a compact binocular reading plane below the forward ray");
    Check(notice.bottom > ReadingPanel(run, 6.f, 0.f, false, 1).top && notice.bottom > 0.f &&
              Close(notice.MidX(), 0.f),
          "stack native mission notifications above the forward ray");
    Check(notice.Height() <= .0255f * 6.f && ReadingPanel(run, 6.f, 0.f, false, 3).bottom > 0.f,
          "all four alert rows stay in the upper half at less than half the previous size");
    Check(!ReadingPanel({}, 6.f, 0.f, true, 0).Size(), "ignore invalid caption geometry");
    const float fov[4] = {.9f, 1.1f, 1.0f, .92f};
    const CameraPose rightEye{{}, {0, 0, -3.2f}}, leftEye{{}, {0, 0, 3.2f}};
    const CameraPose wrist{{}, {52, -31, 23}};
    Vec3 healthL, healthR, actions, ammunition, weapon, alert;
    Check(Hand(Panel::Health) == 0 && Hand(Panel::Actions) == 0 && Hand(Panel::Stress) == 0 &&
              Hand(Panel::Weapon) == 1 && Hand(Panel::Ammunition) == 1,
          "native groups have independent hand owners");
    Check(Anchor(Panel::Health, leftEye, wrist, fov, 100, healthL) &&
              Anchor(Panel::Health, rightEye, wrist, fov, 100, healthR),
          "the same tracked wrist is visible in both eyes");
    Check(Close(healthL.x - healthR.x, 6.4f) && Close(healthL.y, healthR.y) && Close(healthL.z, healthR.z),
          "wrist grouping keeps native 64 mm stereo disparity");
    Check(Anchor(Panel::Actions, leftEye, wrist, fov, 100, actions) &&
              Anchor(Panel::Stress, leftEye, wrist, fov, 100, alert),
          "left-hand panels are visible");
    const auto health = VitalsStrip(healthL, Rect::Centered(0, 0, 7, 2), 0);
    const auto stress = VitalsStrip(alert, Rect::Centered(0, 0, 9, 1), 1);
    Check(actions.x > std::max(health.right, stress.right) && Close(actions.y, health.MidY()),
          "actions are beside the vitals and share the first row");
    Check(Close(health.left, stress.left) && Close(healthL.z, alert.z) && health.bottom > stress.top,
          "health and alert share a left edge, with alert underneath");
    Check(Close(health.Width() / health.Height(), 3.5f) && Close(stress.Width() / stress.Height(), 9.f),
          "each bar retains the native aspect ratio even when its width is capped");
    Check(Anchor(Panel::Weapon, leftEye, wrist, fov, 100, weapon) &&
              Anchor(Panel::Ammunition, leftEye, wrist, fov, 100, ammunition) && weapon.y > ammunition.y,
          "weapon information has its own space above ammo sprites");

    const Matrix nativeBasis{{{.24f, 0, 0}, {0, -.3f, 0}, {0, 0, .5f}}};
    Placement left, right;
    Matrix resultL{}, resultR{};
    Vec3 a, b;
    Check(left.Apply(nativeBasis, {3.1f, -1.8f, 6.f}, healthL, 100.f, Panel::Health, resultL, a) &&
              right.Apply(nativeBasis, {3.1f, -1.8f, 6.f}, healthR, 100.f, Panel::Health, resultR, b),
          "the first authored sprite establishes each render pass origin");
    Check(Close(a.x, healthL.x) && Close(b.x, healthR.x) && Close(resultL[0].x, resultR[0].x),
          "both eyes use the same physical text scale");
    const float scale = resultL[0].x / nativeBasis[0].x;
    Check(left.Apply(nativeBasis, {3.4f, -1.55f, 6.0f}, healthL, 100.f, Panel::Health, resultL, a) &&
              Close(a.x - healthL.x, .3f * scale) && Close(a.y - healthL.y, .25f * scale) &&
              resultL[1].y < 0.f,
          "native per-widget offsets and orientation survive relocation");
    auto behind = wrist;
    behind.position.x = -10.f;
    Check(!Anchor(Panel::Health, leftEye, behind, fov, 100.f, a),
          "a behind-the-head hand has no visible wrist anchor");
    Check(!left.Apply(nativeBasis, {0, 0, 0}, healthL, 100.f, Panel::Health, resultL, a),
          "invalid sprite positions pass through unchanged");

    const Matrix plane{{{0, 0, 1}, {0, -.5f, 0}, {.5f, 0, 0}}};
    const auto artwork = Billboard(plane, {4, 6, 8}, {3, 1, 0}, 4, 2);
    Check(artwork.Size() && Close(artwork.Width(), 2) && Close(artwork.MidX(), 5.5f) &&
              Close(artwork.MidY(), 5.5f),
          "bounds include the native local sprite offsets and axis sizes");
    ActionLayout actionsLayout;
    Check(actionsLayout.Configure(actions, fov, .6f, 3.f),
          "visible native text provides measured action row dimensions");
    Check(VisibleActionIndex(0, 1, 4) == 1 && VisibleActionIndex(3, 0, 4) == 1 &&
              VisibleActionIndex(4, 0, 4) == 128,
          "the strip follows the expected glyph in the cyclic native action window");
    const auto first = actionsLayout.Strip(actions, 0), second = actionsLayout.Strip(actions, 1);
    const auto caption = actionsLayout.Caption(second, artwork);
    Check(Close(first.bottom, second.top) && Close(first.left, actions.x) && Close(first.MidY(), healthL.y) &&
              Close(caption.MidY(), second.MidY()) && caption.left > second.left &&
              caption.right < second.right,
          "selected and ordinary rows share the same centered glyph fit");
    FullActionLayout all;
    Check(all.Configure(actions, fov, 13) && all.X(0) == all.badgeWidth + all.badgeGap &&
              all.bounds.left >= -.94f * fov[0] * actions.z &&
              all.bounds.bottom >= -.9401f * fov[3] * actions.z && all.X(12) + all.columnWidth <= all.width &&
              all.Y(12) + all.rowHeight <= all.height,
          "all contextual rows fit inside the eye view and leave room for the Y badge");
    Check(FitBillboards(plane, {4, 6, 8}, artwork, second, actions.z, resultL, a),
          "native strip can fit a measured action row");
    const auto fitted = Billboard(resultL, a, {3, 1, 0}, 4, 2);
    Check(Close(fitted.left, second.left) && Close(fitted.right, second.right) &&
              Close(fitted.bottom, second.bottom) && Close(fitted.top, second.top),
          "artwork follows all edges of the row, including its local offset");
    Vec3 leftGun, rightGun;
    Check(WeaponAnchor(leftEye, wrist, fov, 100, 0, leftGun) &&
              WeaponAnchor(leftEye, wrist, fov, 100, 1, rightGun) && rightGun.x > leftGun.x &&
              Close(leftGun.y, rightGun.y),
          "weapon cards follow either wrist on a shared eye plane");
    const Vec3 floorItem{180, -150, 25};
    Check(PickupAnchor(leftEye, floorItem, fov, 100, a) && PickupAnchor(rightEye, floorItem, fov, 100, b) &&
              Close(a.x - b.x, 6.4f) && Close(a.z, 180) && Close(b.z, 180) && Close(a.y, -150 + .072f * 180),
          "a floor pickup beyond wrist HUD range keeps its world depth and stereo disparity");
    Check(!PickupAnchor(leftEye, {-20, 0, 0}, fov, 100, a) &&
              !PickupAnchor(leftEye, {180, 0, 370}, fov, 100, a),
          "pickup captions are hidden for items behind the viewer and off to the side");
    WeaponCard game, inventory, far;
    const auto title = WeaponCard::TitleWidth;
    Check(title == 264, "the shared title art is three quarters of its previous width");
    Check(game.Configure(rightGun, fov, ActionRowHeight, title, true) && game.name.right < game.total.left &&
              Close(game.name.MidY(), game.total.MidY()) && Close(game.total.MidX(), game.loaded.MidX()) &&
              game.icon.top < game.loaded.bottom,
          "held firearm title and right ammunition column follow the stock card design");
    const auto farther = Scale(rightGun, 1.5f);
    Check(far.Configure(farther, fov, ActionRowHeight, title, true) &&
              Close(game.name.Height() / rightGun.z, far.name.Height() / farther.z) &&
              Close(game.name.Width() / rightGun.z, far.name.Width() / farther.z),
          "weapon cards maintain angular width and height when the hand moves");
    Check(inventory.Configure(leftGun, fov, ActionRowHeight, title, true) &&
              inventory.name.right < inventory.total.left &&
              Close(inventory.name.MidY(), inventory.total.MidY()) &&
              Close(inventory.total.MidX(), inventory.loaded.MidX()) &&
              inventory.icon.top < inventory.loaded.bottom,
          "the wheel uses the same right ammunition column and single cartridge");
    Check(Close(inventory.name.Width() / inventory.name.Height(), game.name.Width() / game.name.Height()) &&
              Close(inventory.name.Height() / leftGun.z, game.name.Height() / rightGun.z),
          "wheel cards and either wrist share the same angular size and proportions");
    auto leftCard = inventory;
    const float menuLeft = leftCard.total.MidX();
    leftCard.PlaceBefore(menuLeft, -.94f * fov[0] * leftGun.z);
    Check(Close(leftCard.total.right, menuLeft) && Close(leftCard.name.Width(), inventory.name.Width()) &&
              Close(leftCard.loaded.MidY(), inventory.loaded.MidY()),
          "the left held gun card clears the action menu while keeping its stock geometry");
    H2WeaponHud::Caption captionAmmo;
    captionAmmo.loaded = 8;
    captionAmmo.reserve = 0;
    Check(captionAmmo.HasAmmo() && !H2WeaponHud::Caption{}.HasAmmo(),
          "a loaded firearm still shows the empty reserve, while a name-only prop has no ammunition column");
    struct PanelImage {
        std::uint32_t width, height, stride;
    };
    std::vector<std::uint8_t> pixels(3840u * 2160u * 4u);
    for (auto panel : {PanelImage{1920, 1080, 1920 * 4}, PanelImage{3840, 2160, 3840 * 4}}) {
        const auto source = panel;
        const auto* image = pixels.data();
        H2MainMenuLayout::Frame(panel, image, source.stride);
        const auto expectedOffset =
            std::size_t((source.height - 720) / 2) * source.stride + (source.width - 1280) / 2 * 4;
        Check(panel.width == 1280 && panel.height == 720 && panel.stride == 1280 * 4 &&
                  image == pixels.data() + expectedOffset,
              "1080p and 4K frame the same centered native menu at a constant headset size");
    }
    using namespace H2MainMenuLayout;
    Check(RowGroup("HiddenLn1Available") == Group::Available &&
              RowGroup("HiddenLn5Equipped") == Group::Equipped && RowGroup("HiddenLn5") == Group::Other &&
              RowGroup("2Continue") == Group::Other && RowGroup("MainWin") == Group::Other,
          "only native equipment row names identify the mission loadout");
    Check(Control("HiddenLn5Available") == Group::Available &&
              Control("HiddenLn1Equipped") == Group::Equipped &&
              Control("HiddenLnEquippedDown") == Group::Equipped &&
              Control("AvailableList") == Group::Available && Control("1Missions") == Group::Navigation &&
              Control("Text") == Group::Other,
          "native loadout controls and list arrows");
    for (const auto width : {1280.f, 1920.f, 3840.f}) {
        const float height = width * 9.f / 16.f;
        const auto a = Place(Group::Available, width, height), b = Place(Group::Equipped, width, height);
        const auto bar = Place(Group::Navigation, width, height);
        const auto cursor = Place(Group::Pointer, width, height, width * .75f, height * .25f);
        Check(Close(cursor.X(width * .25f), width * .25f) &&
                  Close(cursor.Y(-height * .25f), -height * .25f) && Control("ArrowDown") == Group::Arrow,
              "scaled pointer keeps its tip over the list and arrows");
        const float x = 96 - width / 2, y = 42 - height / 2;
        Check(Close(a.LocalX(a.X(x)), x) && Close(a.LocalY(a.Y(y)), y) && Close(b.LocalX(b.X(-x)), -x),
              "cursor round trip for both list columns");
        Check(Close(a.X(x) / width, -.29f) && Close(b.X(-x) / width, .29f) &&
                  a.X(250 - width / 2) < b.X(width / 2 - 250),
              "symmetric lists maintain fixed apparent size and a clear center");
        Check(Close(bar.X(width / 2 - 352), 0) && bar.X(width / 2 - 638) > -width / 2 &&
                  bar.X(width / 2 - 66) < width / 2 && a.Y(110 - height / 2) < bar.Y(height / 2 - 62),
              "loadout navigation stays centered clear of the columns");
    }
    PanelImage smallPanel{640, 480, 640 * 4};
    const auto* image = pixels.data();
    H2MainMenuLayout::Frame(smallPanel, image, smallPanel.stride);
    Check(smallPanel.width == 640 && smallPanel.height == 480 && image == pixels.data(),
          "small panels keep their full image");
    std::printf("H2 native wrist HUD layout: %u checks passed.\n", checks);
}
