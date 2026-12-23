#include "host/theater_panel.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
unsigned checks = 0;
void Check(bool value, const char* message) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
bool Close(float a, float b) {
    return std::fabs(a - b) < .0001f;
}
} // namespace
int main() {
    using namespace TheaterPanel;
    constexpr int mapContext = 5, inventoryContext = 4;
    Anchor anchor;
    Pose head, screen;
    head.position[0] = .3f;
    head.position[1] = 1.7f;
    Check(!anchor.Locate(2.2f, screen), "no invented world pose before tracking");
    anchor.Update(head, true, 0, mapContext);
    Check(anchor.Locate(2.2f, screen) && Close(screen.position[0], .3f) && Close(screen.position[1], 1.7f) &&
              Close(screen.position[2], -2.2f),
          "screen starts ahead at eye height");
    const Pose initial = screen;
    head.orientation[1] = std::sin(.6f);
    head.orientation[3] = std::cos(.6f);
    head.position[0] = .8f;
    anchor.Update(head, true, 0, mapContext);
    anchor.Locate(2.2f, screen);
    Check(Close(screen.position[0], initial.position[0]) && Close(screen.position[2], initial.position[2]) &&
              Close(screen.orientation[1], 0),
          "head turn and translation leave open map fixed");
    anchor.Update(head, false, 0, mapContext);
    Check(anchor.Locate(2.2f, screen) && Close(screen.position[0], initial.position[0]),
          "tracking loss preserves existing screen");
    anchor.Update(head, true, 1, mapContext);
    anchor.Locate(2.2f, screen);
    Check(Close(screen.position[0], .8f - std::sin(1.2f) * 2.2f) &&
              Close(screen.orientation[1], std::sin(.6f)),
          "recenter places screen using the new origin");
    head = {};
    head.position[1] = 1.5f;
    anchor.Update(head, true, 1, inventoryContext);
    anchor.Locate(2.2f, screen);
    Check(Close(screen.position[0], 0) && Close(screen.position[1], 1.5f) && Close(screen.orientation[1], 0),
          "new native panel opens in front of current gaze");
    anchor.Reset();
    head.orientation[0] = std::sin(.2f);
    head.orientation[3] = std::cos(.2f);
    anchor.Update(head, true, 1, inventoryContext);
    anchor.Locate(2.2f, screen);
    Check(Close(screen.orientation[0], 0) && Close(screen.orientation[2], 0) &&
              Close(screen.position[1], 1.5f),
          "inventory fallback remains upright");
    anchor.Reset();
    head.orientation[0] = std::sqrt(.5f);
    head.orientation[3] = std::sqrt(.5f);
    anchor.Update(head, true, 1, inventoryContext);
    Check(!anchor.Locate(2.2f, screen), "vertical gaze defers a new screen");
    head = {};
    head.position[0] = std::numeric_limits<float>::quiet_NaN();
    anchor.Update(head, true, 1, inventoryContext);
    Check(!anchor.Locate(2.2f, screen), "invalid tracked position cannot anchor");
    head = {};
    head.orientation[3] = 10;
    anchor.Update(head, true, 1, inventoryContext);
    Check(!anchor.Locate(2.2f, screen), "invalid quaternion cannot anchor");
    Check(!anchor.Locate(-1, screen), "invalid panel distance rejected");
    Pose wrist;
    head = {};
    head.position[1] = 1.65f;
    const float left[3] = {-.27f, 1.24f, -.50f};
    Check(InventoryWrist(left, head, wrist) && Close(wrist.position[0], left[0]) &&
              Close(wrist.position[1], 1.40f),
          "inventory follows the left hand in tracking space");
    const float moved[3] = {-.44f, 1.18f, -.53f};
    Check(InventoryWrist(moved, head, wrist) && Close(wrist.position[0], moved[0]),
          "inventory follows the hand while its own native pane is open");
    const float atEye[3] = {0.f, 1.49f, 0.f};
    Check(!InventoryWrist(atEye, head, wrist),
          "inventory cannot cover the eye when the controller is too close");
    std::printf("Map and inventory anchoring: %u checks passed.\n", checks);
}
