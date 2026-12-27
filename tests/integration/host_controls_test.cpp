// Exercise the real x64 host integration without a headset, game, or global
// keyboard/mouse injection. Include Windows first so only host calls, rather
// than the SDK declarations, are redirected to the recording SendInput stub.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>
#include <new>

namespace HostAllocationProbe {
bool rejectLarge = false;
}
void* operator new(std::size_t bytes) {
    if (HostAllocationProbe::rejectLarge && bytes >= 65536)
        throw std::bad_alloc();
    if (void* p = std::malloc(bytes ? bytes : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) {
    return ::operator new(bytes);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}

namespace HostInputProbe {
std::vector<INPUT> events;
bool reject = false;
UINT WINAPI Send(UINT count, LPINPUT inputs, int) {
    if (reject)
        return 0;
    events.insert(events.end(), inputs, inputs + count);
    return count;
}
} // namespace HostInputProbe
#define SendInput HostInputProbe::Send
#define wmain UnusedHostEntryPoint
#include "host/hitman2_vr_host.cpp"
#undef wmain
#undef SendInput

namespace {
unsigned checks = 0;
ovrInputState controller{};
ovrResult inputResult = ovrSuccess;
ovrResult OVR_CDECL Input(ovrSession, ovrControllerType, ovrInputState* output) {
    *output = controller;
    return inputResult;
}
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
unsigned MouseEvents(DWORD flag) {
    unsigned count = 0;
    for (const auto& event : HostInputProbe::events)
        if (event.type == INPUT_MOUSE && (event.mi.dwFlags & flag))
            ++count;
    return count;
}
bool IsKey(const INPUT& event, WORD scan, bool down) {
    return event.type == INPUT_KEYBOARD && event.ki.wScan == scan &&
           (event.ki.dwFlags & KEYEVENTF_SCANCODE) != 0 &&
           (((event.ki.dwFlags & KEYEVENTF_KEYUP) == 0) == down);
}
unsigned KeyEvents(WORD scan, bool down) {
    unsigned count = 0;
    for (const auto& event : HostInputProbe::events)
        if (IsKey(event, scan, down))
            ++count;
    return count;
}
struct Fixture {
    Renderer renderer;
    Source source;
    Controls controls;
    ovrSessionStatus status{};
    TouchControls touch;
    struct ReservedFrames {
        void operator()(VRIPC::SharedFrames* p) const {
            if (p)
                VirtualFree(p, 0, MEM_RELEASE);
        }
    };
    std::unique_ptr<VRIPC::SharedFrames, ReservedFrames> shared;
    DWORD tick = 1000;
    explicit Fixture(ControllerInput::Context context = ControllerInput::Context::Game) {
        controller = {};
        controller.ControllerType = ovrControllerType_Touch;
        HostInputProbe::reject = false;
        inputResult = ovrSuccess;
        renderer.getInput = Input;
        shared.reset(static_cast<VRIPC::SharedFrames*>(
            VirtualAlloc(nullptr, sizeof(VRIPC::SharedFrames), MEM_RESERVE, PAGE_READWRITE)));
        Check(shared && VRIPC::CommitHeaders(shared.get()),
              "reserve native-size transport and commit only its headers");
        source.shared = shared.get();
        controls.movementHeadRelative = false;
        status.IsVisible = status.HmdPresent = status.HmdMounted = ovrTrue;
        Poll(context);
        HostInputProbe::events.clear();
    }
    ~Fixture() {
        HostInputProbe::reject = false;
        touch.Suspend(&source);
        source.shared = nullptr;
    }
    void Poll(ControllerInput::Context context = ControllerInput::Context::Game, DWORD elapsed = 17) {
        tick += elapsed;
        touch.Poll(renderer, controls, tick, source, context, status);
    }
    void OpenWrist() {
        controls.handMenu = true;
        controller.Buttons = ovrButton_Enter;
        Poll();
        Check(touch.WristOpen(), "Menu opens the actual host wrist state");
        controller.Buttons = 0;
        Poll();
    }
    void SelectWrist(unsigned row) {
        OpenWrist();
        for (unsigned n = 0; n < row; ++n) {
            controller.Thumbstick[1].y = -1;
            Poll();
            controller.Thumbstick[1].y = 0;
            Poll();
        }
        HostInputProbe::events.clear();
        controller.Buttons = ovrButton_A;
        Poll();
    }
};
void MouseLevelsAndPulses() {
    Fixture f;
    controller.IndexTrigger[1] = 1;
    f.Poll();
    f.Poll();
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 1 && MouseEvents(MOUSEEVENTF_LEFTUP) == 0,
          "held RT produces one sustained native fire press across polls");
    controller.IndexTrigger[1] = 0;
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTUP) == 1, "RT release releases fire once");
    HostInputProbe::events.clear();
    controller.IndexTrigger[0] = 1;
    f.Poll();
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_RIGHTDOWN) == 0 && MouseEvents(MOUSEEVENTF_LEFTDOWN) == 0,
          "unmapped H2 left trigger cannot open inventory or fire");

    Fixture inventory(ControllerInput::Context::Inventory);
    controller.Buttons = ovrButton_A;
    inventory.Poll(ControllerInput::Context::Inventory);
    inventory.Poll(ControllerInput::Context::Inventory);
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 1 && MouseEvents(MOUSEEVENTF_LEFTUP) == 0,
          "inventory confirmation retains its timed mouse pulse across polls");
    inventory.Poll(ControllerInput::Context::Inventory, 60);
    Check(MouseEvents(MOUSEEVENTF_LEFTUP) == 1, "inventory confirmation releases at its deadline");

    Fixture thumb;
    controller.Buttons = ovrButton_RThumb;
    thumb.Poll();
    controller.Buttons = 0;
    thumb.Poll();
    thumb.Poll();
    Check(MouseEvents(MOUSEEVENTF_RIGHTDOWN) == 0 && MouseEvents(MOUSEEVENTF_RIGHTUP) == 0,
          "short RThumb gesture sends no inventory input");
}
void NativeActionLifecycle() {
    for (bool grip : {false, true}) {
        Fixture f;
        if (grip)
            controller.HandTrigger[1] = 1;
        else
            controller.Buttons = ovrButton_Y;
        controller.Thumbstick[1].y = 1;
        f.Poll();
        std::size_t keyIndex = HostInputProbe::events.size(), wheelIndex = keyIndex;
        for (std::size_t n = 0; n < HostInputProbe::events.size(); ++n) {
            const auto& event = HostInputProbe::events[n];
            if (IsKey(event, 0x12, true))
                keyIndex = n; // E
            if (event.type == INPUT_MOUSE && (event.mi.dwFlags & MOUSEEVENTF_WHEEL))
                wheelIndex = n;
        }
        Check(keyIndex < wheelIndex, "native E is pressed before the first action-selection wheel event");
        f.Poll(ControllerInput::Context::Inventory);
        f.Poll(ControllerInput::Context::Inventory, 350);
        Check(KeyEvents(0x12, true) == 1 && KeyEvents(0x12, false) == 0,
              "H2 Game-to-Inventory context keeps controller-owned E held");
        Check(MouseEvents(MOUSEEVENTF_WHEEL) == 2,
              "held action stick repeats while H2 reports its list as Inventory");
        controller.Buttons = 0;
        controller.HandTrigger[1] = 0;
        f.Poll(ControllerInput::Context::Inventory);
        Check(KeyEvents(0x12, false) == 1, "releasing either action control commits native E once");
        f.Poll(ControllerInput::Context::Game);
        Check(KeyEvents(0x11, true) == 0 && MouseEvents(MOUSEEVENTF_MOVE) == 0,
              "held selection stick cannot move or turn after action commit");
        controller.Thumbstick[1].y = 0;
        f.Poll();
        controller.Thumbstick[1].x = 1;
        f.Poll();
        Check(MouseEvents(MOUSEEVENTF_MOVE) > 0, "neutral rearms the selection stick for native turning");
    }
    {
        Fixture f;
        auto ui = std::make_unique<NativeUIIPC::Shared>();
        f.source.pid = 42;
        ui->gamePid = 42;
        f.source.ui = ui.get();
        controller.Buttons = ovrButton_Y;
        controller.Thumbstick[0].x = -1;
        f.Poll();
        Check(KeyEvents(0x12, true) == 1, "held Y starts the native action list before inventory opens");
        f.source.uiFrame.tick = f.tick;
        f.source.uiFrame.enabled = 1 | NativeUIIPC::InventoryOpen;
        HostInputProbe::events.clear();
        f.Poll(ControllerInput::Context::Menu);
        Check(KeyEvents(0x12, false) == 1, "verified native inventory releases the held action list");
        Check(MouseEvents(MOUSEEVENTF_WHEEL) == 0 && MouseEvents(MOUSEEVENTF_MOVE) == 0 &&
                  MouseEvents(MOUSEEVENTF_LEFTDOWN) == 0,
              "verified inventory suppresses mouse and wheel navigation while Y remains held");
        Check(ui->controlTick != 0 && ui->leftX == 0,
              "inventory IPC accepts controls but blocks a stick held on entry");
        controller.Thumbstick[0].x = 0;
        f.source.uiFrame.tick = f.tick;
        f.Poll(ControllerInput::Context::Menu);
        controller.Thumbstick[0].x = -1;
        f.source.uiFrame.tick = f.tick;
        f.Poll(ControllerInput::Context::Menu);
        Check(ui->leftX == -1000 && KeyEvents(0x4b, true) == 0 && MouseEvents(MOUSEEVENTF_MOVE) == 0,
              "after neutral, left stick reaches inventory IPC without duplicate arrow or mouse input");
        f.source.ui = nullptr;
    }
    Fixture paused;
    controller.Buttons = ovrButton_Y;
    paused.Poll();
    paused.Poll(ControllerInput::Context::Menu);
    Check(KeyEvents(0x12, false) == 1, "native pause cancels the controller-owned action list");
    paused.Poll(ControllerInput::Context::Game);
    Check(KeyEvents(0x12, true) == 1, "held Y cannot reopen the list when returning from pause");
}
void H2NativeBindings() {
    Fixture f;
    controller.Buttons = ovrButton_B;
    f.Poll();
    f.Poll(ControllerInput::Context::Game, 500);
    Check(KeyEvents(0x1d, true) == 1, "B hold latches H2 Ctrl crouch");
    controller.Buttons = 0;
    f.Poll();
    Check(KeyEvents(0x1d, false) == 0, "latched crouch survives B release");
    controller.Buttons = ovrButton_B;
    f.Poll();
    Check(KeyEvents(0x1d, false) == 1, "next B press exits crouch");
    controller.Buttons = 0;
    f.Poll();
    HostInputProbe::events.clear();
    controller.Buttons = ovrButton_X;
    f.Poll();
    f.Poll(ControllerInput::Context::Game, 70);
    Check(KeyEvents(0x22, true) == 0 && KeyEvents(0x10, true) == 0, "X waits for tap or deliberate hold");
    controller.Buttons = 0;
    f.Poll();
    f.Poll(ControllerInput::Context::Game, 130);
    Check(KeyEvents(0x10, true) == 1 && KeyEvents(0x10, false) == 1, "X tap holsters through native Q");
    HostInputProbe::events.clear();
    controller.Buttons = ovrButton_X;
    f.Poll();
    f.Poll(ControllerInput::Context::Game, 650);
    f.Poll(ControllerInput::Context::Game, 130);
    Check(KeyEvents(0x22, true) == 1 && KeyEvents(0x22, false) == 1 && KeyEvents(0x10, true) == 0,
          "X hold drops once through native G");
    controller.Buttons = 0;
    f.Poll();
    HostInputProbe::events.clear();
    controller.Buttons = ovrButton_LThumb;
    f.Poll();
    controller.Buttons = 0;
    f.Poll();
    Check(KeyEvents(0x2a, true) == 1 && KeyEvents(0x2a, false) == 0, "LThumb toggles persistent native run");
    controller.Buttons = ovrButton_LThumb;
    f.Poll();
    controller.Buttons = 0;
    f.Poll();
    Check(KeyEvents(0x2a, false) == 1, "next LThumb exits run");
    controller.HandTrigger[0] = 1;
    f.Poll();
    controller.HandTrigger[0] = 0;
    f.Poll();
    Check(KeyEvents(0x2a, true) == 2 && KeyEvents(0x2a, false) == 2, "left grip retains held run alias");
}

void NativePauseAndSuspension() {
    Fixture f;
    f.controls.handMenu = true;
    controller.Buttons = ovrButton_Enter | ovrButton_A | ovrButton_B | ovrButton_Y;
    controller.IndexTrigger[1] = 1;
    controller.Thumbstick[0].y = 1;
    f.Poll();
    Check(KeyEvents(0x01, true) == 1 && !f.touch.WristOpen(), "Menu opens native pause, as in Contracts");
    Check(!MouseEvents(MOUSEEVENTF_LEFTDOWN) && !KeyEvents(0x13, true) && !KeyEvents(0x11, true),
          "pause consumes simultaneous fire reload and walk");
    f.Poll(ControllerInput::Context::Game, 80);
    Check(KeyEvents(0x01, true) == 1, "held Menu cannot repeat pause");
    f.status.IsVisible = ovrFalse;
    f.Poll();
    Check(!f.touch.WristOpen(), "visibility loss clears controller state");
    f.status.IsVisible = ovrTrue;
    f.Poll();
    Check(KeyEvents(0x01, true) == 1, "held Menu after session recovery requires neutral");
}
void MenuNavigationAndFocusIntent() {
    Fixture f(ControllerInput::Context::Menu);
    controller.Thumbstick[0].y = 1;
    f.Poll(ControllerInput::Context::Menu);
    Check(KeyEvents(0x48, true) == 1 && KeyEvents(0x11, true) == 0,
          "H2 menu LS uses extended Up, never gameplay W");
    bool extended = false;
    for (const auto& event : HostInputProbe::events)
        if (IsKey(event, 0x48, true))
            extended = (event.ki.dwFlags & KEYEVENTF_EXTENDEDKEY) != 0;
    Check(extended, "menu arrow is extended E0 Up, not NumPad8");
    controller = {};
    controller.ControllerType = ovrControllerType_Touch;
    f.Poll(ControllerInput::Context::Menu, 80);
    HostInputProbe::events.clear();
    controller.Thumbstick[1].x = 1;
    f.Poll(ControllerInput::Context::Menu);
    Check(MouseEvents(MOUSEEVENTF_MOVE) > 0 && !KeyEvents(0x4d, true),
          "menu RS moves native cursor without arrow duplication");
    controller.Thumbstick[1].x = 0;
    f.Poll(ControllerInput::Context::Menu);

    controller.IndexTrigger[1] = 1;
    f.Poll(ControllerInput::Context::Menu);
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 1, "menu RT clicks native cursor");
    f.touch.Release();
    Check(!f.touch.FocusIntent(f.renderer), "held trigger cannot steal focus before neutral");
    controller.IndexTrigger[1] = 0;
    Check(!f.touch.FocusIntent(f.renderer), "neutral arms focus gesture");
    controller.Buttons = ovrButton_A;
    Check(f.touch.FocusIntent(f.renderer), "fresh controller A can request game focus");
    Check(!f.touch.FocusIntent(f.renderer), "held A requests focus only once");
    controller.Buttons = 0;
    f.touch.FocusIntent(f.renderer);
    controller.HandTrigger[0] = 1;
    Check(!f.touch.FocusIntent(f.renderer), "resting grip does not steal desktop focus");
}
void TrackedFireLoss() {
    for (const auto context : {ControllerInput::Context::Game, ControllerInput::Context::Optic}) {
        Fixture f(context);
        f.controls.trackedFire = true;
        f.shared->inputContext =
            context == ControllerInput::Context::Optic ? VRIPC::kInputOptic : VRIPC::kInputGame;
        f.source.lastHands.present = f.source.lastHands.mounted = true;
        auto pose = [&](bool valid, bool head = true) {
            auto& p = f.source.lastHands.hands[1].pose;
            p.tick = f.tick + 17;
            p.positionValid = p.orientationValid = valid;
            auto& h = f.source.lastHands.head;
            h.tick = f.tick + 17;
            h.positionValid = h.orientationValid = head;
        };
        pose(true);
        f.Poll(context);
        controller.IndexTrigger[1] = 1;
        pose(true);
        f.Poll(context);
        Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 1, "fresh tracked trigger starts native fire");
        pose(false);
        f.Poll(context);
        Check(MouseEvents(MOUSEEVENTF_LEFTUP) == 1, "hand tracking loss releases native fire");
        pose(true);
        f.Poll(context);
        Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 1,
              "tracking recovery with held trigger cannot restart fire");
        controller.IndexTrigger[1] = 0;
        pose(true);
        f.Poll(context);
        controller.IndexTrigger[1] = 1;
        pose(true);
        f.Poll(context);
        Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 2,
              "neutral rearms fire after controller tracking recovery");
        pose(true, false);
        f.Poll(context);
        Check(MouseEvents(MOUSEEVENTF_LEFTUP) == 2, "head tracking loss also stops game and optical firing");
        pose(true);
        f.Poll(context);
        Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 2, "recovering head tracking cannot fire a held trigger");
    }
}
void ControllerRecoveryAndInputFailures() {
    Fixture f;
    controller.IndexTrigger[1] = 1;
    controller.Buttons = ovrButton_B;
    f.Poll();
    f.Poll(ControllerInput::Context::Game, 500);
    inputResult = ovrError_InvalidParameter;
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTUP) == 1 && KeyEvents(0x1d, false) == 1,
          "runtime input failure releases native fire and crouch");
    inputResult = ovrSuccess;
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 1 && KeyEvents(0x1d, true) == 1,
          "held controls remain blocked after runtime input recovers");
    controller = {};
    controller.ControllerType = ovrControllerType_Touch;
    f.Poll();
    controller.IndexTrigger[1] = 1;
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 2, "physical neutral rearms fire after input failure");
    controller.ControllerType = ovrControllerType_LTouch;
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTUP) == 2, "right controller loss releases its native trigger");
    controller.ControllerType = ovrControllerType_Touch;
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 2,
          "reconnected held trigger must return to neutral before firing");
    controller.IndexTrigger[1] = 0;
    f.Poll();
    controller.IndexTrigger[1] = 1;
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 3, "reconnected trigger rearms after neutral");

    Fixture rejected;
    HostInputProbe::reject = true;
    controller.IndexTrigger[1] = 1;
    rejected.Poll();
    Check(HostInputProbe::events.empty(), "failed SendInput is not recorded as an applied state");
    HostInputProbe::reject = false;
    rejected.Poll();
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 1, "host retries an unaccepted native button press");
}
void NativeActionQueue() {
    Fixture f;
    NativeUIIPC::Shared wire;
    wire.gamePid = f.source.pid;
    f.source.ui = &wire;
    auto& frame = f.source.uiFrame;
    frame.tick = f.tick;
    frame.enabled = frame.gameplay = 1;
    auto& actions = frame.actions;
    actions.valid = actions.open = 1;
    actions.serial = 47;
    actions.total = actions.count = 3;
    for (unsigned n = 0; n < 3; ++n)
        wcscpy(actions.caption[n], L"Action");
    controller.Buttons = ovrButton_Y;
    f.Poll();
    controller.Thumbstick[1].y = -1;
    f.Poll();
    Check(wire.command == static_cast<LONG>(NativeUIIPC::Command::ActionNext) && wire.actionPanelSerial == 47,
          "stick action selection queues native H2 navigation against displayed list identity");
    Check(MouseEvents(MOUSEEVENTF_WHEEL) == 0, "native action queue cannot also scroll inventory wheel");
    controller.Buttons = 0;
    controller.Thumbstick[1].y = 0;
    f.Poll();
    Check(KeyEvents(0x12, false) == 0, "E release waits for queued native selection");
    InterlockedExchange(&wire.command, 0);
    f.Poll();
    Check(KeyEvents(0x12, false) == 1, "native selection acknowledgment releases E exactly once");
    frame.tick = f.tick + 17;
    frame.requestTick = f.tick + 17;
    frame.requestSerial = 1;
    frame.request = static_cast<unsigned>(NativeUIIPC::PanelRequest::Map);
    f.Poll();
    Check(KeyEvents(0x32, true) == 1, "native final Map row sends one actual H2 map opener");
    f.Poll();
    Check(KeyEvents(0x32, true) == 1, "repeated UI snapshot cannot open Map twice");
    f.source.ui = nullptr;
}
void HeldInventory() {
    Fixture f;
    NativeUIIPC::Shared wire;
    wire.gamePid = f.source.pid;
    f.source.ui = &wire;
    auto& frame = f.source.uiFrame;
    frame.tick = f.tick;
    frame.enabled = frame.gameplay = 1;
    controller.Buttons = ovrButton_Y;
    f.Poll();
    Check(KeyEvents(0x12, true) == 1 && (wire.buttons & NativeUIIPC::WristHud),
          "Y opens the action list and shows the equipment HUD");
    frame.enabled |= NativeUIIPC::InventorySelected;
    f.Poll();
    Check(KeyEvents(0x12, false) == 1 && (wire.buttons & NativeUIIPC::PreviewInventory),
          "selecting Inventory releases E with the safe preview flag");
    Check(MouseEvents(MOUSEEVENTF_RIGHTDOWN) == 0, "inventory waits for native action acknowledgement");
    frame.enabled = 1;
    frame.requestTick = frame.tick = f.tick + 17;
    frame.requestSerial = 1;
    frame.request = static_cast<unsigned>(NativeUIIPC::PanelRequest::Inventory);
    f.Poll();
    Check(MouseEvents(MOUSEEVENTF_RIGHTDOWN) == 1, "inventory opens while Y stays held without confirmation");
    frame.enabled |= NativeUIIPC::InventoryOpen;
    f.Poll(ControllerInput::Context::Inventory);
    Check(!(wire.buttons & NativeUIIPC::Back) && (wire.buttons & NativeUIIPC::WristHud),
          "the inventory and equipment HUD stay visible while Y is held");
    controller.Buttons = 0;
    f.Poll(ControllerInput::Context::Inventory);
    Check((wire.buttons & NativeUIIPC::Back) && !(wire.buttons & NativeUIIPC::WristHud),
          "releasing Y closes the preview and hides the equipment HUD");
    frame.enabled = 1;
    f.Poll();
    Check(KeyEvents(0x12, true) == 1 && MouseEvents(MOUSEEVENTF_RIGHTDOWN) == 1,
          "old native preview acknowledgement cannot reopen the menu");
    f.source.ui = nullptr;
}
void ReturnFromHeldInventory() {
    Fixture f;
    NativeUIIPC::Shared wire;
    wire.gamePid = f.source.pid;
    f.source.ui = &wire;
    auto& frame = f.source.uiFrame;
    frame.tick = f.tick;
    frame.enabled = frame.gameplay = 1;
    controller.Buttons = ovrButton_Y;
    f.Poll();
    frame.enabled |= NativeUIIPC::InventorySelected;
    f.Poll();
    frame.enabled = 1;
    frame.requestTick = frame.tick = f.tick + 17;
    frame.requestSerial = 1;
    frame.request = static_cast<unsigned>(NativeUIIPC::PanelRequest::Inventory);
    f.Poll();
    frame.enabled |= NativeUIIPC::InventoryOpen;
    controller.Thumbstick[1].y = -1;
    f.Poll(ControllerInput::Context::Inventory);
    Check(!(wire.buttons & NativeUIIPC::Back), "a carried stick does not immediately close the preview");
    controller.Thumbstick[1].y = 0;
    f.Poll(ControllerInput::Context::Inventory);
    controller.Thumbstick[1] = {1, -.8f};
    f.Poll(ControllerInput::Context::Inventory);
    Check(!(wire.buttons & NativeUIIPC::Back), "diagonal carousel movement does not exit");
    controller.Thumbstick[1] = {0, -1};
    f.Poll(ControllerInput::Context::Inventory);
    Check(wire.buttons & NativeUIIPC::Back, "a deliberate down gesture returns to actions");
    frame.enabled = 1;
    f.Poll(ControllerInput::Context::Inventory);
    f.Poll();
    f.Poll();
    Check(KeyEvents(0x12, true) == 2 && KeyEvents(0x12, false) == 1,
          "the main action list reopens while the same Y press is held");
    Check(MouseEvents(MOUSEEVENTF_WHEEL) == 0,
          "the exit deflection does not skip a row in the reopened actions");
    auto& actions = frame.actions;
    actions.valid = actions.open = 1;
    actions.serial = 89;
    actions.total = actions.count = 4;
    actions.selected = 1;
    for (auto& caption : actions.caption)
        wcscpy(caption, L"Action");
    controller.Thumbstick[1].y = 0;
    f.Poll();
    controller.Thumbstick[1].y = -1;
    f.Poll();
    Check(wire.command == static_cast<LONG>(NativeUIIPC::Command::ActionNext) &&
              wire.actionPanelSelected == 1,
          "after neutral, down can navigate from the main action toward Map");
    f.source.ui = nullptr;
}
void NativeMapAndOptics() {
    Fixture f(ControllerInput::Context::Map);
    NativeUIIPC::Shared wire;
    wire.gamePid = f.source.pid;
    f.source.ui = &wire;
    f.source.uiFrame.tick = f.tick;
    f.source.uiFrame.enabled = 1;
    controller.Thumbstick[0] = {1, -1};
    controller.IndexTrigger[1] = 1;
    f.Poll(ControllerInput::Context::Map);
    Check(wire.leftX == 1000 && wire.leftY == -1000 && (wire.buttons & NativeUIIPC::ZoomIn),
          "native map receives analog pan and RT zoom together");
    Check(MouseEvents(MOUSEEVENTF_LEFTDOWN) == 0 && MouseEvents(MOUSEEVENTF_WHEEL) == 0 &&
              KeyEvents(0x148, true) == 0,
          "native map transport prevents duplicate clicks, wheel and arrow navigation");
    controller.Buttons = ovrButton_Y;
    f.Poll(ControllerInput::Context::Map);
    Check((wire.buttons & NativeUIIPC::FloorMenu) != 0,
          "Y reaches the native map floor selector independently of legend and zoom");
    controller.Buttons = 0;
    f.Poll(ControllerInput::Context::Map);
    controller.Thumbstick[0] = {};
    controller.IndexTrigger[1] = 0;
    f.Poll(ControllerInput::Context::Optic);
    f.shared->inputContext = VRIPC::kInputOptic;
    controller.IndexTrigger[1] = 1;
    controller.Thumbstick[1].y = 1;
    f.Poll(ControllerInput::Context::Optic);
    Check((wire.buttons & NativeUIIPC::ZoomIn) && MouseEvents(MOUSEEVENTF_WHEEL) == 0 &&
              MouseEvents(MOUSEEVENTF_LEFTDOWN) == 1,
          "rifle RT fires while RS zoom travels through the native optics channel");
    controller.IndexTrigger[1] = 0;
    controller.Thumbstick[1].y = 0;
    controller.Buttons = 0;
    f.Poll(ControllerInput::Context::Optic);
    f.shared->inputContext = VRIPC::kInputBinocular;
    controller.IndexTrigger[1] = 1;
    f.Poll(ControllerInput::Context::Optic);
    Check(!f.source.fireAllowed[1], "binocular context cannot fire a hidden rifle");
    controller.Thumbstick[0].y = 1;
    f.Poll(ControllerInput::Context::Optic);
    Check(wire.buttons & NativeUIIPC::OpticForward,
          "binocular walking reaches the cached native movement input");
    f.shared->inputContext = VRIPC::kInputKeyhole;
    f.Poll(ControllerInput::Context::Optic);
    Check(!(wire.buttons & NativeUIIPC::OpticForward), "keyholes retain stock stationary controls");
    controller.Thumbstick[0].y = 0;
    f.shared->inputContext = VRIPC::kInputBinocular;
    f.Poll(ControllerInput::Context::Optic);
    controller.Buttons = ovrButton_B;
    f.Poll(ControllerInput::Context::Optic);
    Check(wire.buttons & NativeUIIPC::Back, "B reaches ScopeExit without opening inventory");
    f.touch.Suspend(&f.source);
    Check(wire.controlTick == 0, "focus/tracking suspension revokes native map/optic commands");
    f.Poll(ControllerInput::Context::Optic);
    Check(!wire.buttons, "held optical Back is blocked on focus recovery");
    controller.Buttons = 0;
    controller.IndexTrigger[1] = 0;
    f.Poll(ControllerInput::Context::Optic);
    controller.Buttons = ovrButton_B;
    f.Poll(ControllerInput::Context::Optic);
    Check(wire.buttons & NativeUIIPC::Back, "optical Back rearms after actual neutral");
    f.source.ui = nullptr;
    std::vector<std::uint32_t> pixels;
    const unsigned char source[] = {1, 2, 3, 0, 4, 5, 6, 0, 7, 8, 9, 0, 10, 11, 12, 0};
    Check(OpaqueMono::Compose(source, 2, 2, 8, 2, pixels) && pixels.size() == 4 && pixels[0] == 0xff030201u &&
              pixels[1] == 0xff000000u,
          "native optic image preserves aspect and covers unused eye area with opaque black");
    VRIPC::EyeMetadata frame{};
    frame.width = frame.height = 16;
    frame.stride = 64;
    frame.frameId = 1;
    frame.poseValid = VRIPC::kScopeFrame;
    Check(ValidMetadata(frame, false) && !ValidMetadata(frame, true),
          "scope transport admits mono and rejects stereo pairing");
}
void NativeInventory() {
    Fixture f(ControllerInput::Context::Inventory);
    NativeUIIPC::Shared wire;
    wire.gamePid = f.source.pid;
    f.source.ui = &wire;
    f.source.uiFrame.tick = f.tick;
    f.source.uiFrame.enabled = 1;
    controller.Thumbstick[0].x = -1;
    controller.Thumbstick[1].x = 1;
    f.Poll(ControllerInput::Context::Inventory);
    Check(wire.leftX == -1000, "inventory stick reaches native SelectLeft/Right handle routing");
    Check(MouseEvents(MOUSEEVENTF_MOVE) == 0 && KeyEvents(0x14b, true) == 0 &&
              MouseEvents(MOUSEEVENTF_WHEEL) == 0,
          "native inventory navigation cannot also rotate the preview or emit unmatched arrow keys");
    controller.Thumbstick[0] = {};
    controller.Thumbstick[1] = {};
    controller.Buttons = ovrButton_A;
    f.Poll(ControllerInput::Context::Inventory);
    Check((wire.buttons & NativeUIIPC::Select) && MouseEvents(MOUSEEVENTF_LEFTDOWN) == 0,
          "A equips the native selected inventory item without an unrelated mouse click");
    controller.Buttons = 0;
    f.Poll(ControllerInput::Context::Inventory);
    controller.IndexTrigger[1] = 1;
    f.Poll(ControllerInput::Context::Inventory);
    Check((wire.buttons & NativeUIIPC::Select) && MouseEvents(MOUSEEVENTF_LEFTDOWN) == 0,
          "RT confirms the selected inventory item through the same native equip action");
    controller.IndexTrigger[1] = 0;
    f.Poll(ControllerInput::Context::Inventory);
    f.touch.Suspend(&f.source);
    Check(!wire.controlTick, "inventory transport is revoked on focus loss");
    controller.Thumbstick[0].y = 1;
    f.Poll(ControllerInput::Context::Inventory);
    Check(!wire.leftY, "held inventory stick cannot select an item on focus recovery");
    controller.Thumbstick[0] = {};
    controller.Buttons = 0;
    f.Poll(ControllerInput::Context::Inventory);
    controller.Thumbstick[0].y = -1;
    f.Poll(ControllerInput::Context::Inventory);
    Check(wire.leftY == -1000, "inventory movement rearms after stick neutral");
    f.source.ui = nullptr;
}
void NativeFloorPicker() {
    Fixture f(ControllerInput::Context::Map);
    NativeUIIPC::Shared wire;
    wire.gamePid = f.source.pid;
    f.source.ui = &wire;
    f.source.uiFrame.tick = f.tick;
    f.source.uiFrame.enabled = 1;
    f.Poll(ControllerInput::Context::Map);
    f.source.uiFrame.enabled |= NativeUIIPC::FloorPicker;
    controller.Thumbstick[1].y = 1;
    f.Poll(ControllerInput::Context::Map);
    Check(!wire.rightY, "held stick is neutralized when native floor picker takes ownership");
    controller.Thumbstick[1] = {};
    f.Poll(ControllerInput::Context::Map);
    HostInputProbe::events.clear();
    controller.Thumbstick[1].y = -1;
    controller.Buttons = ovrButton_A;
    f.Poll(ControllerInput::Context::Map);
    Check(wire.rightY == -1000 && (wire.buttons & NativeUIIPC::Select),
          "stick and A reach the native floor picker after neutral");
    Check(MouseEvents(MOUSEEVENTF_MOVE) == 0 && MouseEvents(MOUSEEVENTF_LEFTDOWN) == 0 &&
              KeyEvents(0x150, true) == 0,
          "native floor selection does not also move the mouse or send duplicate navigation");
    controller.Buttons = ovrButton_B;
    f.Poll(ControllerInput::Context::Map);
    Check((wire.buttons & NativeUIIPC::Back) && KeyEvents(0x32, true) == 0,
          "B cancels the native floor chooser without toggling the whole map");
    f.source.uiFrame.enabled = 1;
    controller.Thumbstick[0].y = 1;
    f.Poll(ControllerInput::Context::Map);
    Check(!wire.leftY && !(wire.buttons & NativeUIIPC::Back),
          "closing the floor picker requires neutral before map pan/back can resume");
    f.source.ui = nullptr;
}
void NativeBodyDrag() {
    Fixture f;
    NativeUIIPC::Shared wire;
    wire.gamePid = f.source.pid;
    f.source.ui = &wire;
    f.source.uiFrame.tick = f.tick;
    f.source.uiFrame.enabled = f.source.uiFrame.gameplay = 1;
    controller.Buttons = ovrButton_LThumb;
    f.Poll();
    controller.Buttons = 0;
    f.Poll();
    Check(KeyEvents(0x2A, true) == 1, "drag fixture begins with an actual latched Shift press");
    f.source.uiFrame.enabled |= NativeUIIPC::Dragging;
    f.Poll();
    Check(KeyEvents(0x2A, false) == 1, "fresh native drag signal releases Shift on the real host path");
    controller.Buttons = ovrButton_LThumb;
    f.Poll();
    f.source.uiFrame.enabled = 1;
    f.Poll();
    Check(KeyEvents(0x2A, true) == 1, "holding sprint through body release cannot rearm running");
    controller.Buttons = 0;
    f.Poll();
    controller.Buttons = ovrButton_LThumb;
    f.Poll();
    Check(KeyEvents(0x2A, true) == 2,
          "running rearms only after a new physical press once the body is released");
    f.source.uiFrame.tick = f.tick;
    f.source.uiFrame.enabled = 1 | NativeUIIPC::TruckPassenger | NativeUIIPC::TruckLocked;
    controller.Buttons = 0;
    controller.Thumbstick[0].y = 1;
    f.Poll();
    Check(KeyEvents(0x1D, true) == 0 && KeyEvents(0x2A, false) == 1 && KeyEvents(0x11, true) == 1,
          "retired passenger flags leave normal sprint and movement input alone");
    f.source.uiFrame.tick = f.tick;
    f.source.uiFrame.enabled = 1;
    controller.Thumbstick[0] = {};
    f.Poll();
    Check(KeyEvents(0x1D, false) == 0 && KeyEvents(0x11, false) == 1,
          "no forced posture persists when the old passenger flags disappear");
    f.source.ui = nullptr;
}
void CalibratedBodyTurning() {
    Fixture f;
    f.controls.bodyFollowCountsPerRadian = H2BodyTurn::CountsPerRadian(.8f);
    const auto publish = [&](float error) {
        f.shared->movementSequence += 2;
        f.shared->movementTick = f.tick;
        f.shared->movementYaw = .7f;
        f.shared->bodyTurn = error;
    };
    const auto horizontal = []() {
        LONG total = 0;
        for (const auto& event : HostInputProbe::events) {
            if (event.type == INPUT_MOUSE && (event.mi.dwFlags & MOUSEEVENTF_MOVE))
                total += event.mi.dx;
        }
        return total;
    };
    publish(1.5707963f);
    f.Poll();
    Check(horizontal() > 300 && horizontal() < 450,
          "calibrated native mouse gain reaches the actual host output");
    HostInputProbe::events.clear();
    f.Poll(ControllerInput::Context::Game, 51);
    Check(horizontal() == 0, "stale automatic turn stops before the legacy movement sample expires");
    float yaw = 0, turn = 1;
    Check(ReadMovementYaw(f.shared.get(), f.tick, yaw, turn) && yaw == .7f && turn == 0,
          "walking retains its validated heading while stale body-turn motion is independently revoked");
    HostInputProbe::events.clear();
    publish(0);
    f.Poll();
    Check(horizontal() == 0, "automatic mouse fractions cannot leak after stale feedback or alignment");
    HostInputProbe::events.clear();
    publish(1.5707963f);
    controller.Thumbstick[1].x = -1;
    f.Poll();
    Check(horizontal() < 0 && horizontal() > -100,
          "manual stick retains priority and its previous sensitivity");
    controller.Thumbstick[1] = {};
    HostInputProbe::events.clear();
    publish(1.5707963f);
    f.Poll(ControllerInput::Context::Menu);
    Check(horizontal() == 0, "native menu context cannot send automatic turn events");
    f.Poll(ControllerInput::Context::Game);
    HostInputProbe::events.clear();
    publish(3.1415926f);
    for (unsigned i = 0; i < 100; ++i)
        f.Poll(ControllerInput::Context::Game, 1);
    Check(horizontal() <= LONG(std::ceil(.6f * f.controls.bodyFollowCountsPerRadian)) + 1,
          "one frozen feedback sequence has a finite angular mouse budget");
    Fixture blocked(ControllerInput::Context::Menu);
    blocked.controls.bodyFollowCountsPerRadian = H2BodyTurn::CountsPerRadian(.8f);
    blocked.shared->movementSequence = 2;
    blocked.shared->movementTick = blocked.tick;
    blocked.shared->bodyTurn = 1.57f;
    controller.Thumbstick[1].x = 1;
    HostInputProbe::events.clear();
    blocked.Poll();
    blocked.Poll();
    Check(horizontal() == 0,
          "a physically held blocked stick cannot reset and re-spend the automatic turn budget");
    controller.Thumbstick[1] = {};
    controller.Buttons = ovrButton_Y;
    blocked.Poll(ControllerInput::Context::Menu);
    blocked.shared->movementSequence = 4;
    blocked.shared->movementTick = blocked.tick;
    HostInputProbe::events.clear();
    blocked.Poll();
    blocked.Poll();
    Check(horizontal() == 0, "a blocked physical Y cannot restart automatic following behind an action list");
}

unsigned requestedChainWidth = 0, requestedChainHeight = 0, createdChains = 0, destroyedChains = 0;
ovrResult OVR_CDECL FakeChain(ovrSession, IUnknown*, const ovrTextureSwapChainDesc* desc,
                              ovrTextureSwapChain* output) {
    requestedChainWidth = desc->Width;
    requestedChainHeight = desc->Height;
    *output = reinterpret_cast<ovrTextureSwapChain>(std::uintptr_t(++createdChains));
    return ovrSuccess;
}
ovrResult OVR_CDECL FakeLength(ovrSession, ovrTextureSwapChain, int* count) {
    *count = 1;
    return ovrSuccess;
}
ovrResult OVR_CDECL FakeBuffer(ovrSession, ovrTextureSwapChain, int, IID, void** output) {
    *output = nullptr;
    return ovrSuccess;
}
void OVR_CDECL FakeDestroy(ovrSession, ovrTextureSwapChain) {
    ++destroyedChains;
}
void NativeResolutionFrames() {
    Fixture f;
    auto& wire = f.shared->eyes[0];
    CapturedEye captured;
    std::size_t committedBytes = 0;
    const auto publish = [&](unsigned w, unsigned h, std::uint64_t id) {
        std::size_t bytes = 0;
        Check(VRIPC::ImageBytes(w, h, w * 4, bytes), "native frame byte count is bounded without cropping");
        Check(VRIPC::CommitEyePixels(wire, bytes, committedBytes), "commit the actual source pixels only");
        ++wire.sequence;
        wire.metadata = {};
        wire.metadata.width = w;
        wire.metadata.height = h;
        wire.metadata.stride = w * 4;
        wire.metadata.tick = GetTickCount();
        wire.metadata.frameId = id;
        wire.metadata.poseValid = VRIPC::kSceneFrame;
        wire.metadata.headOrientation[3] = 1;
        wire.metadata.sensorTime = 1.25;
        for (auto& tangent : wire.metadata.fov)
            tangent = 1;
        for (std::size_t n = 0; n < bytes; ++n)
            wire.pixels[n] = static_cast<unsigned char>((n * 13 + (n / (w * 4)) * 7 + id) % 251);
        ++wire.sequence;
        return bytes;
    };
    for (const auto& size :
         std::array<std::array<unsigned, 2>, 3>{{{3840, 2160}, {5120, 1440}, {2160, 3840}}}) {
        const auto bytes = publish(size[0], size[1], 2);
        Check(ReadEye(wire, captured, 0), "actual host reader accepts original 4K, wide and portrait frames");
        Check(captured.pixels.size() == bytes && captured.metadata.width == size[0] &&
                  captured.metadata.height == size[1],
              "host retains full source dimensions and stride");
        Check(std::memcmp(captured.pixels.data(), wire.pixels, bytes) == 0,
              "host copies the complete high-resolution image including the final row");
    }
    auto right = captured.metadata;
    right.frameId = 3;
    CommittedFrames committed;
    Check(committed.CommitStereo(captured.metadata, right, 2, 2, VRIPC::kSceneFrame),
          "commit a complete high-resolution eye pair");
    const auto previous = committed;
    right.width = 5120;
    right.height = 1440;
    right.stride = right.width * 4;
    Check(!committed.CommitStereo(captured.metadata, right, 4, 4, VRIPC::kSceneFrame),
          "same pair id cannot mix different resolutions across an F9/resolution transition");
    Check(committed.sequence[0] == previous.sequence[0] &&
              committed.metadata[1].width == previous.metadata[1].width &&
              committed.metadata[0].sensorTime == previous.metadata[0].sensorTime,
          "rejected half-pair retains both committed pixel/pose metadata tuples");
    Check(ValidMetadata(
              VRIPC::EyeMetadata{
                  8192, 8192, 32768, 0, 2, 0, {0, 0, 0, 1}, {}, {1, 1, 1, 1}, VRIPC::kSceneFrame},
              true),
          "actual host validation accepts the full 8192-square transport capacity");
    auto invalid = captured.metadata;
    invalid.width = 8193;
    invalid.stride = 8193 * 4;
    Check(!ValidMetadata(invalid, false), "host rejects over-capacity dimensions");
    invalid = captured.metadata;
    invalid.stride = 0xffffffffu;
    Check(!ValidMetadata(invalid, false), "host rejects a forged/overflowing source pitch before allocation");
    CapturedEye preserved;
    publish(64, 64, 4);
    Check(ReadEye(wire, preserved, 0), "seed a complete host image before allocation failure");
    const auto savedPixels = preserved.pixels;
    const auto savedMetadata = preserved.metadata;
    const auto savedSequence = preserved.sequence;
    publish(3840, 2160, 6);
    HostAllocationProbe::rejectLarge = true;
    const bool accepted = ReadEye(wire, preserved, 0);
    HostAllocationProbe::rejectLarge = false;
    Check(!accepted && preserved.allocationFailed,
          "actual host reader catches high-resolution allocation failure");
    Check(preserved.sequence == savedSequence && preserved.metadata.frameId == savedMetadata.frameId &&
              preserved.pixels == savedPixels,
          "allocation failure keeps the last complete host image and its pose unchanged");
    Renderer renderer;
    renderer.session = reinterpret_cast<ovrSession>(std::uintptr_t(1));
    renderer.createChain = FakeChain;
    renderer.chainLength = FakeLength;
    renderer.chainBuffer = FakeBuffer;
    renderer.destroyChain = FakeDestroy;
    Check(renderer.EnsureChains(3840, 2160) && requestedChainWidth == 3840 && requestedChainHeight == 2160,
          "real host requests exact 4K eye swapchain dimensions");
    Check(renderer.EnsureChains(8192, 8192) && requestedChainWidth == 8192 && requestedChainHeight == 8192,
          "real host forwards 8192-square dimensions without hidden downscale");
    Check(!renderer.EnsureChains(8193, 16) && renderer.width == 8192,
          "over-capacity swapchains fail without changing an existing complete pair");
    renderer.CloseChains();
    Check(destroyedChains == createdChains,
          "resizing and releasing large source chains frees every old eye chain");
}

void OldProtocolRejected() {
    wchar_t name[100];
    VRIPC::MappingName(name, 100, GetCurrentProcessId());
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 192, name);
    Check(mapping && GetLastError() != ERROR_ALREADY_EXISTS, "isolated old transport mapping");
    auto* header = static_cast<VRIPC::SharedFrames*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 192));
    Check(header != nullptr, "map only the legacy transport header");
    header->magic = VRIPC::kMagic;
    header->version = 7;
    header->bytes = 25166272;
    header->gamePid = GetCurrentProcessId();
    header->hostReady = 123;
    {
        Source source;
        Check(!source.Open(GetCurrentProcessId(), false) && !source.shared,
              "host explicitly rejects old IPC before mapping its larger frame view");
    }
    Check(header->hostReady == 123, "rejecting an older protocol does not modify its control words");
    UnmapViewOfFile(header);
    CloseHandle(mapping);
}

} // namespace
int main() {
    NativeResolutionFrames();
    OldProtocolRejected();
    MouseLevelsAndPulses();
    NativeActionLifecycle();
    H2NativeBindings();
    NativePauseAndSuspension();
    MenuNavigationAndFocusIntent();
    TrackedFireLoss();
    ControllerRecoveryAndInputFailures();
    NativeActionQueue();
    HeldInventory();
    ReturnFromHeldInventory();
    NativeMapAndOptics();
    NativeInventory();
    NativeFloorPicker();
    NativeBodyDrag();
    CalibratedBodyTurning();
    std::printf("Host controls integration: %u checks passed.\n", checks);
}
