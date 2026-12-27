#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include "game/ui/wrist_menu.hpp"
#include "controller_posture.hpp"
#include "game/player/h2_body_turn_math.hpp"

// Platform-independent Touch mapping. The host supplies only controller data
// and applies the resulting desired key/button state through SendInput.
namespace ControllerInput {
enum class Context { Suspended, Menu, Game, Actions, Inventory, Map, Briefing, Cinematic, Optic };
inline Context VerifiedInventory(Context context, bool inventoryOpen) {
    return inventoryOpen &&
                   (context == Context::Game || context == Context::Menu || context == Context::Inventory)
               ? Context::Inventory
               : context;
}
enum Button : std::uint32_t {
    A = 1u << 0,
    B = 1u << 1,
    X = 1u << 2,
    Y = 1u << 3,
    LThumb = 1u << 4,
    RThumb = 1u << 5,
    Menu = 1u << 6
};
constexpr auto ActionButton = Y, ItemButton = X;
enum Key : unsigned {
    Tab = 0x09,
    Enter = 0x0d,
    Shift = 0x10,
    Control = 0x11,
    Escape = 0x1b,
    Space = 0x20,
    Left = 0x25,
    Up = 0x26,
    Right = 0x27,
    Down = 0x28
};
struct Input {
    float leftX = 0, leftY = 0, rightX = 0, rightY = 0;
    float leftTrigger = 0, rightTrigger = 0, leftGrip = 0, rightGrip = 0;
    std::uint32_t buttons = 0;
    // Game publishes the actual horizontal view relative to its input camera.
    // Positive yaw points toward the game's native right direction.
    float movementYaw = 0;
    float bodyTurn = 0; // Fresh native body/head heading error, radians toward right.
    bool movementYawValid = false;
    bool postureValid = false, sneaking = false, crouching = false;
    bool dragging = false;                             // Fresh, validated native body-drag state.
    std::uint32_t nativeUiRoot = 0, nativeUiState = 0; // Native window/panel identity, not hovered focus.
    bool opticalRifle = false, opticalMobile = false;
    bool leftMagazineRelease = false;
    std::uint32_t bodyTurnTick = 0, bodyTurnSequence = 0;
};
struct Settings {
    float deadzone = 0.35f, trigger = 0.55f, mouseSensitivity = 14.f;
    float rightStickTurnScale = 2.5f, bodyFollowSpeed = 2.f;
    float menuThreshold = 0.55f, menuMouseSensitivity = 10.f;
    bool rightStickPitch = false, menuWasd = true, menuMouse = false, movementHeadRelative = true,
         inventoryWheel = false;
    bool handMenu = false;      // Legacy setting ignored: Menu always opens native pause.
    bool immersiveGrip = false; // Native hand interaction owns grips when enabled.
    bool nativeMenus = false;   // Host enables with the matching native UI channel.
    bool nativeReload = false;  // Native queue owns raw A; do not also send R.
    float bodyFollowCountsPerRadian =
        0; // Verified H2 native mouse calibration; zero keeps the legacy mapping.
};
inline float BodyFollowSpeed(float error, float maximum = 2.f) {
    if (!std::isfinite(error) || !std::isfinite(maximum) || maximum <= 0)
        return 0;
    // Small errors settle gently; large physical turns must catch the body
    // up promptly, instead of spending seconds looking through its shoulders.
    return std::clamp(error * 4.f, -maximum, maximum);
}
struct Output {
    std::array<bool, 256> keys{};
    bool leftMouse = false, rightMouse = false, recenter = false;
    bool fire[2]{}; // Independent, context-armed native firearm levels.
    bool actionList = false;
    int actionStep = 0;   // One native selection event: -1 previous, +1 next.
    int briefingStep = 0; // One native focus event: -2 up,+2 down,-1 left,+1 right.
    bool briefingConfirm = false;
    int menuStep = 0, menuTab = 0, menuZoom = 0; // Zoom +1 in/-1 out; focus directions match briefingStep.
    bool menuConfirm = false, menuBack = false;
    int menuPan = 0; // Map LS viewport pan; RS retains native focus navigation.
    bool opticExit = false;
    bool handMenuOpen = false, briefingBack = false;
    unsigned handMenuSelected = 0;
    WristMenu::Command handMenuCommand = WristMenu::Command::None;
    int wheel = 0; // Native list selection, one signed wheel detent per event.
    float mouseX = 0, mouseY = 0;
    float bodyMouseX = 0;
    bool bodyTurnActive = false;
};

class RepeatingDirection {
  public:
    // Deliberate press/release pulses also work in menus using DirectInput
    // state edges, which do not receive Windows keyboard auto-repeat.
    bool Step(int direction, std::uint32_t now) {
        if (!direction) {
            Reset();
            return false;
        }
        if (direction != direction_) {
            direction_ = direction;
            pulseStart_ = now;
            nextPulse_ = now + 350;
        } else if (static_cast<std::int32_t>(now - nextPulse_) >= 0) {
            pulseStart_ = now;
            nextPulse_ = now + 160;
        }
        return now - pulseStart_ < 60;
    }
    bool Event(int direction, std::uint32_t now, std::uint32_t initialDelay = 350,
               std::uint32_t interval = 160) {
        if (!direction) {
            Reset();
            return false;
        }
        if (direction != direction_) {
            direction_ = direction;
            nextPulse_ = now + initialDelay;
            return true;
        }
        if (static_cast<std::int32_t>(now - nextPulse_) >= 0) {
            nextPulse_ = now + interval;
            return true;
        }
        return false;
    }
    void Reset() {
        direction_ = 0;
        pulseStart_ = nextPulse_ = 0;
    }

  private:
    int direction_ = 0;
    std::uint32_t pulseStart_ = 0, nextPulse_ = 0;
};

class PressPulse {
  public:
    bool Step(bool pressed, std::uint32_t now, std::uint32_t duration = 60) {
        if (pressed && !pressed_) {
            start_ = now;
            running_ = true;
        }
        pressed_ = pressed;
        if (running_ && now - start_ >= duration)
            running_ = false;
        return running_;
    }
    void Reset() {
        pressed_ = running_ = false;
        start_ = 0;
    }

  private:
    bool pressed_ = false, running_ = false;
    std::uint32_t start_ = 0;
};

class Mapper {
  public:
    Output Step(const Input& raw, const Settings& settings, Context context, std::uint32_t now,
                bool active = true) {
        Output result{};
        const bool automaticTurnAllowed =
            context == Context::Game && raw.movementYawValid && !(raw.buttons & (Menu | ActionButton)) &&
            std::isfinite(raw.rightX) && std::fabs(raw.rightX) <= settings.deadzone;
        if (!automaticTurnAllowed)
            bodyServo_.Reset();
        if (!active || context == Context::Suspended) {
            Reset();
            return result;
        }
        const float dt = initialized_ ? std::min(50.f, float(now - lastTick_)) : 0.f;
        const bool listTransition = initialized_ && GameList(context_) && GameList(context);
        const bool mobileOptic = context == Context::Optic && (raw.opticalMobile || raw.opticalRifle);
        const bool continuousMovement =
            initialized_ && ((context_ == Context::Game && mobileOptic) ||
                             (opticMobile_ && (context == Context::Game || mobileOptic)));
        const bool interfaceChanged = initialized_ && !GameList(context) &&
                                      (raw.nativeUiRoot != uiRoot_ || raw.nativeUiState != uiState_ ||
                                       settings.nativeMenus != nativeMenus_);
        if (!initialized_ || (context_ != context && !listTransition) || interfaceChanged) {
            blockedButtons_ = raw.buttons;
            blockedAnalog_ = AnalogButtons(raw, settings.trigger);
            if (!continuousMovement)
                leftBlocked_ = std::hypot(raw.leftX, raw.leftY) > settings.deadzone;
            rightBlocked_ = std::hypot(raw.rightX, raw.rightY) > settings.deadzone;
            vertical_.Reset();
            horizontal_.Reset();
            actionRepeat_.Reset();
            menuDirection_ = 0;
            actionDirection_ = 0;
            confirm_.Reset();
            back_.Reset();
            reload_.Reset();
            crouch_.Reset();
            drop_.Reset();
            holster_.Reset();
            nextScreen_.Reset();
            menuGroup_.Reset();
            zoomOut_.Reset();
            skip_.Reset();
            thumbDown_ = thumbConsumed_ = false;
            sprintButton_ = false;
            actionListHeld_ = false;
            briefingConfirmHeld_ = false;
            menuBackHeld_ = menuZoomHeld_ = menuZoomInHeld_ = false;
            menuTabHeld_ = 0;
            // Preserve the sprint preference through native lists/menus; a
            // focus/session reset still clears it and all desired outputs.
            context_ = context;
            initialized_ = true;
            posture_.CancelPress();
            itemGesture_.Reset();
            panRepeat_.Reset();
            panDirection_ = 0;
            bodyServo_.Reset();
        }
        if (settings.nativeReload != nativeReload_) {
            // A backend change cannot reinterpret an already held A as a
            // fresh keyboard reload or extend an old R pulse.
            reload_.Reset();
            blockedButtons_ |= raw.buttons & A;
        }
        nativeReload_ = settings.nativeReload;
        uiRoot_ = raw.nativeUiRoot;
        uiState_ = raw.nativeUiState;
        nativeMenus_ = settings.nativeMenus;
        context_ = context;
        opticMobile_ = mobileOptic;
        lastTick_ = now;
        blockedButtons_ &= raw.buttons;
        const auto analog = AnalogButtons(raw, settings.trigger);
        blockedAnalog_ &= analog;
        const bool nativeRunBlocked = raw.dragging || (raw.postureValid && (raw.sneaking || raw.crouching));
        if (nativeRunBlocked) {
            sprintLatched_ = false;
            // A held sprint control cannot become a new run request when the
            // body is released or a native/script posture change ends.
            blockedButtons_ |= raw.buttons & LThumb;
            blockedAnalog_ |= analog & 4u;
        }
        if (std::hypot(raw.leftX, raw.leftY) <= settings.deadzone)
            leftBlocked_ = false;
        if (std::hypot(raw.rightX, raw.rightY) <= settings.deadzone)
            rightBlocked_ = false;
        Input input = raw;
        input.buttons &= ~blockedButtons_;
        if (leftBlocked_)
            input.leftX = input.leftY = 0;
        if (rightBlocked_)
            input.rightX = input.rightY = 0;
        const auto available = analog & ~blockedAnalog_;
        const bool leftTrigger = (available & 1) != 0, rightTrigger = (available & 2) != 0;
        const bool leftGrip = (available & 4) != 0, rightGrip = (available & 8) != 0;
        const auto immersiveGrips = settings.immersiveGrip && GameList(context) ? available & 12u : 0u;
        const bool immersiveGripPressed = (immersiveGrips & ~immersiveGrips_) != 0;
        immersiveGrips_ = immersiveGrips;
        if (immersiveGripPressed) {
            // The native grab may start dragging before its posture reaches
            // the next UI frame. Release run on the physical grab edge.
            sprintLatched_ = false;
            blockedButtons_ |= raw.buttons & LThumb;
            input.buttons &= ~LThumb;
        }
        if (context == Context::Cinematic) {
            wristMenu_.Reset();
            // Native movie/cut-sequence consumers use Escape (and their own
            // permission/neutral latches). Keep the pulse across a quick tap
            // long enough for slow movie frames, without repeatedly skipping
            // on a held controller or touching an underlying menu/game.
            result.keys[Escape] = skip_.Step((input.buttons & (A | B | Menu)) != 0 || rightTrigger, now, 120);
            return result;
        }
        if (context == Context::Optic) {
            wristMenu_.Reset();
            const bool exit = (input.buttons & (B | Menu)) != 0;
            result.opticExit = exit && !menuBackHeld_;
            menuBackHeld_ = exit;
            menuDirection_ = MenuDirection(0, input.rightY, settings.menuThreshold, menuDirection_);
            if (vertical_.Event(menuDirection_, now))
                result.wheel = menuDirection_ == 2 ? 1 : -1;
            if (mobileOptic) {
                Movement(input, settings, result);
                const bool sprint = (input.buttons & LThumb) != 0;
                if (!nativeRunBlocked && sprint && !sprintButton_)
                    sprintLatched_ = !sprintLatched_;
                sprintButton_ = sprint;
                result.keys[Shift] = !nativeRunBlocked && sprintLatched_;
            }
            if (input.opticalRifle) {
                result.keys['R'] = !settings.nativeReload && reload_.Step((input.buttons & A) != 0, now);
                result.fire[1] = rightTrigger && !exit;
            }
            if (result.opticExit) {
                result.wheel = 0;
                result.keys['R'] = false;
                result.fire[1] = false;
            }
            return result;
        }
        // Menu always opens the game's own pause. No custom hand menu
        // intercepts its edge, stick input, or confirmation buttons.
        if (GameList(context) && (input.buttons & Menu)) {
            result.keys[Escape] = back_.Step(true, now);
            posture_.CancelPress();
            itemGesture_.Reset();
            reload_.Reset();
            drop_.Reset();
            holster_.Reset();
            blockedButtons_ |= raw.buttons & ~Menu;
            blockedAnalog_ |= analog;
            leftBlocked_ = std::hypot(raw.leftX, raw.leftY) > settings.deadzone;
            rightBlocked_ = std::hypot(raw.rightX, raw.rightY) > settings.deadzone;
            actionListHeld_ = false;
            thumbDown_ = thumbConsumed_ = false;
            sprintButton_ = false;
            return result;
        }
        const bool thumb = (input.buttons & RThumb) != 0;
        if (thumb && !thumbDown_) {
            thumbStarted_ = now;
            thumbConsumed_ = false;
        }
        if (thumb && now - thumbStarted_ >= 650 && !thumbConsumed_) {
            result.recenter = true;
            thumbConsumed_ = true;
        }
        // A polling gap can cross the hold deadline and end at release.
        if (!thumb && thumbDown_ && !thumbConsumed_ && now - thumbStarted_ >= 650)
            result.recenter = true;
        thumbDown_ = thumb;
        if (!thumb)
            thumbConsumed_ = false;
        const bool menuButton = (input.buttons & Menu) != 0;
        const bool gameList = GameList(context);
        result.actionList = gameList &&
                            ((input.buttons & ActionButton) != 0 || (!settings.immersiveGrip && rightGrip)) &&
                            !menuButton;
        if (actionListHeld_ && !result.actionList) {
            // A native grab can test Run before the resulting drag state
            // reaches the host. Commit interactions at walking speed.
            sprintLatched_ = false;
            blockedButtons_ |= raw.buttons & LThumb;
            input.buttons &= ~LThumb;
            // Release E commits the selected native action. A stick used to
            // select it must return to neutral before walking/turning, and
            // must not send another selection edge during deferred commit.
            leftBlocked_ = std::hypot(raw.leftX, raw.leftY) > settings.deadzone;
            rightBlocked_ = std::hypot(raw.rightX, raw.rightY) > settings.deadzone;
            if (leftBlocked_)
                input.leftX = input.leftY = 0;
            if (rightBlocked_)
                input.rightX = input.rightY = 0;
            actionRepeat_.Reset();
            actionDirection_ = 0;
        }
        actionListHeld_ = result.actionList;
        if (gameList) {
            result.keys[Escape] = back_.Step(menuButton, now);
            result.keys['E'] = result.actionList; // Release commits native E selection.
            const bool sprint = (input.buttons & LThumb) != 0;
            const bool sprintPressed = sprint && !sprintButton_;
            sprintButton_ = sprint;

            if (result.actionList || context == Context::Actions) {
                posture_.CancelPress();
                itemGesture_.Reset();
                drop_.Reset();
                holster_.Reset();
                blockedButtons_ |= raw.buttons & (A | B | ItemButton | LThumb);
                const float y =
                    std::fabs(input.rightY) >= std::fabs(input.leftY) ? input.rightY : input.leftY;
                actionDirection_ = MenuDirection(0, y, settings.menuThreshold, actionDirection_);
                if (actionRepeat_.Event(actionDirection_, now))
                    result.actionStep = actionDirection_ == 2 ? -1 : 1;
                // Triggers held while opening E must return to neutral before
                // they can fire after the list commits, even without an OSD change.
                blockedAnalog_ |= analog & 3u;
            } else {
                actionRepeat_.Reset();
                actionDirection_ = 0;
                if (!menuButton)
                    Movement(input, settings, result);
                result.keys['R'] = !settings.nativeReload && reload_.Step((input.buttons & A) != 0, now);
                const auto posture = posture_.Step((input.buttons & B) != 0, now, input.postureValid,
                                                   input.sneaking, input.crouching);
                result.keys[Space] = posture.sneakTap;
                result.keys[Control] = posture.crouchHold;
                const bool runBlocked = nativeRunBlocked || posture.preventsRun || immersiveGripPressed;
                if (runBlocked) {
                    sprintLatched_ = false;
                    blockedButtons_ |= raw.buttons & LThumb;
                    blockedAnalog_ |= analog & 4u;
                } else if (context == Context::Game && sprintPressed)
                    sprintLatched_ = !sprintLatched_;
                result.keys[Shift] =
                    !runBlocked && (sprintLatched_ || (!settings.immersiveGrip && leftGrip)) && !menuButton;
                if (input.leftMagazineRelease)
                    itemGesture_.Reset();
                const bool itemPressed = !input.leftMagazineRelease && (input.buttons & ItemButton) != 0;
                const auto item = itemGesture_.Step(itemPressed, now);
                const bool dropPulse = drop_.Step(item.drop, now, 120),
                           holsterPulse = holster_.Step(item.holster, now, 120);
                result.keys['G'] = dropPulse;
                result.keys['Q'] = holsterPulse; // Native QI_OpenQuickInv / HolsterUnholster.
                result.fire[0] = leftTrigger && !menuButton && !itemPressed && !dropPulse && !holsterPulse;
                result.fire[1] = rightTrigger && !menuButton && !itemPressed && !dropPulse && !holsterPulse;
                if (!menuButton)
                    result.mouseX = StickSpeed(input.rightX, settings.deadzone) * settings.mouseSensitivity *
                                    settings.rightStickTurnScale * (dt / 16.6f);
                if (automaticTurnAllowed && !menuButton && std::fabs(input.rightX) <= settings.deadzone &&
                    std::isfinite(input.bodyTurn)) {
                    if (settings.bodyFollowCountsPerRadian > 0) {
                        const auto command =
                            bodyServo_.Step(input.bodyTurn, input.bodyTurnTick, input.bodyTurnSequence, now,
                                            dt, settings.bodyFollowCountsPerRadian, settings.bodyFollowSpeed);
                        result.bodyMouseX = command.mouse;
                        result.bodyTurnActive =
                            command.fresh && std::fabs(input.bodyTurn) >
                                                 std::max(.018f, .55f / settings.bodyFollowCountsPerRadian);
                    } else
                        result.mouseX += BodyFollowSpeed(input.bodyTurn, settings.bodyFollowSpeed) *
                                         settings.mouseSensitivity * (dt / 16.6f);
                } else
                    bodyServo_.Reset();
                if (settings.rightStickPitch && !menuButton)
                    result.mouseY = -StickSpeed(input.rightY, settings.deadzone) * settings.mouseSensitivity *
                                    settings.rightStickTurnScale * (dt / 16.6f);
            }
        } else {
            if (settings.nativeMenus && context != Context::Inventory) {
                const bool mapCanvas = context == Context::Map && !(input.nativeUiState & 0x300u);
                float x = mapCanvas ? input.rightX : input.leftX, y = mapCanvas ? input.rightY : input.leftY;
                if (!mapCanvas && std::hypot(input.rightX, input.rightY) > std::hypot(x, y)) {
                    x = input.rightX;
                    y = input.rightY;
                }
                menuDirection_ = MenuDirection(x, y, settings.menuThreshold, menuDirection_);
                if (vertical_.Event(menuDirection_, now))
                    result.menuStep = std::abs(menuDirection_) == 2 ? -menuDirection_ : menuDirection_;
                if (mapCanvas) {
                    panDirection_ =
                        MenuDirection(input.leftX, input.leftY, settings.menuThreshold, panDirection_);
                    if (panRepeat_.Event(panDirection_, now))
                        result.menuPan = std::abs(panDirection_) == 2 ? -panDirection_ : panDirection_;
                }
                const bool confirm = (input.buttons & A) != 0 || (context != Context::Map && rightTrigger);
                const bool back = (input.buttons & B) != 0 || menuButton;
                result.menuConfirm = confirm && !briefingConfirmHeld_;
                briefingConfirmHeld_ = confirm;
                if (context == Context::Map && !result.menuConfirm) {
                    if (rightTrigger && !menuZoomInHeld_)
                        result.menuZoom = 1;
                    if (leftTrigger && !menuZoomHeld_) {
                        result.menuZoom = -1;
                        result.menuConfirm = false;
                    }
                }
                menuZoomInHeld_ = rightTrigger;
                menuZoomHeld_ = leftTrigger;
                result.menuBack = back && !menuBackHeld_;
                menuBackHeld_ = back;
                const auto tabs = input.buttons & (X | Y), rising = tabs & ~menuTabHeld_;
                menuTabHeld_ = tabs;
                if (tabs != (X | Y))
                    result.menuTab = (rising & X) ? 1 : (rising & Y) ? -1 : 0;
                // One command per sample preserves order in the native IPC
                // mailbox. Back/confirm cannot also navigate another item.
                if (result.menuBack) {
                    result.menuStep = result.menuTab = result.menuZoom = result.menuPan = 0;
                    result.menuConfirm = false;
                } else if (result.menuConfirm || result.menuZoom)
                    result.menuStep = result.menuTab = result.menuPan = 0;
                else if (result.menuTab)
                    result.menuStep = result.menuPan = 0;
                else if (result.menuStep)
                    result.menuPan = 0;
                return result;
            }
            // Either stick navigates native entries; the right stick never
            // also turns the camera while an inventory/menu owns selection.
            // Briefing uses game-thread native widget commands, bypassing
            // keyboard alias conflicts and its incomplete Objectives links.
            const bool menuMouse = settings.menuMouse && context != Context::Briefing;
            const bool menuWasd = settings.menuWasd && context != Context::Briefing;
            float x = input.leftX, y = input.leftY;
            if (!menuMouse && std::hypot(input.rightX, input.rightY) > std::hypot(x, y)) {
                x = input.rightX;
                y = input.rightY;
            }
            menuDirection_ = MenuDirection(x, y, settings.menuThreshold, menuDirection_);
            const bool briefing = context == Context::Briefing;
            const bool inventoryWheel = context == Context::Inventory && settings.inventoryWheel;
            const bool wheel = inventoryWheel ? vertical_.Event(menuDirection_, now) : false;
            const bool vp = !briefing && !inventoryWheel &&
                            vertical_.Step(std::abs(menuDirection_) == 2 ? menuDirection_ : 0, now);
            const bool hp =
                !briefing && horizontal_.Step(std::abs(menuDirection_) == 1 ? menuDirection_ : 0, now);
            if (briefing && vertical_.Event(menuDirection_, now))
                result.briefingStep = std::abs(menuDirection_) == 2 ? -menuDirection_ : menuDirection_;
            result.keys[menuWasd ? 'W' : Up] = vp && menuDirection_ == 2;
            result.keys[menuWasd ? 'S' : Down] = vp && menuDirection_ == -2;
            result.keys[menuWasd ? 'A' : Left] = !inventoryWheel && hp && menuDirection_ == -1;
            result.keys[menuWasd ? 'D' : Right] = !inventoryWheel && hp && menuDirection_ == 1;
            if (wheel)
                result.wheel = menuDirection_ == 2 || menuDirection_ == -1 ? 1 : -1;
            const bool confirm = confirm_.Step((input.buttons & A) != 0 || (!menuMouse && rightTrigger), now);
            const bool back = back_.Step(menuButton || (input.buttons & B) != 0, now);
            if (context == Context::Inventory) {
                result.leftMouse = confirm;
                result.rightMouse = back; // H2 retains its verified native RMB inventory binding.
            } else if (context == Context::Map) {
                result.leftMouse = confirm;
                result.rightMouse = zoomOut_.Step(leftTrigger, now);
                result.keys['M'] = back;
            } else if (context == Context::Briefing) {
                const bool pressed = (input.buttons & A) != 0 || rightTrigger;
                result.briefingConfirm = pressed && !briefingConfirmHeld_;
                briefingConfirmHeld_ = pressed;
                result.briefingBack = back;
            } else {
                result.keys[Enter] = confirm;
                result.keys[Escape] = back;
            }
            if (context == Context::Menu) {
                result.keys[Right] = result.keys[Right] || nextScreen_.Step((input.buttons & X) != 0, now);
                // H2 Load/Save keeps save rows and the bottom buttons in
                // separate focus groups. Native Tab switches groups even
                // when Down has reached the end of the scrolling row pool.
                result.keys[Tab] = menuGroup_.Step((input.buttons & Y) != 0, now);
            }
            if (menuMouse) {
                result.leftMouse = result.leftMouse || rightTrigger;
                result.mouseX = StickSpeed(input.rightX, settings.deadzone) * settings.menuMouseSensitivity *
                                (dt / 16.6f);
                result.mouseY = -StickSpeed(input.rightY, settings.deadzone) * settings.menuMouseSensitivity *
                                (dt / 16.6f);
            }
        }
        return result;
    }
    void Reset() {
        bodyServo_.Reset();
        initialized_ = false;
        lastTick_ = blockedButtons_ = blockedAnalog_ = thumbStarted_ = immersiveGrips_ = 0;
        leftBlocked_ = rightBlocked_ = thumbDown_ = thumbConsumed_ = sprintButton_ = sprintLatched_ = false;
        actionListHeld_ = false;
        opticMobile_ = false;
        briefingConfirmHeld_ = false;
        menuBackHeld_ = menuZoomHeld_ = menuZoomInHeld_ = false;
        menuTabHeld_ = 0;
        menuDirection_ = actionDirection_ = 0;
        context_ = Context::Suspended;
        uiRoot_ = uiState_ = 0;
        nativeMenus_ = nativeReload_ = false;
        panDirection_ = 0;
        panRepeat_.Reset();
        vertical_.Reset();
        horizontal_.Reset();
        actionRepeat_.Reset();
        wristMenu_.Reset();
        posture_.Reset();
        itemGesture_.Reset();
        confirm_.Reset();
        back_.Reset();
        reload_.Reset();
        crouch_.Reset();
        drop_.Reset();
        holster_.Reset();
        nextScreen_.Reset();
        menuGroup_.Reset();
        zoomOut_.Reset();
        skip_.Reset();
    }

  private:
    H2BodyTurn::Servo bodyServo_;
    static bool GameList(Context context) { return context == Context::Game || context == Context::Actions; }
    static void Movement(const Input& input, const Settings& settings, Output& result) {
        float x = input.leftX, y = input.leftY;
        const bool ready =
            !settings.movementHeadRelative || (input.movementYawValid && std::isfinite(input.movementYaw));
        if (!ready || std::hypot(x, y) <= settings.deadzone)
            return;
        if (settings.movementHeadRelative) {
            const float sine = std::sin(input.movementYaw), cosine = std::cos(input.movementYaw);
            const float bodyX = x * cosine + y * sine;
            y = y * cosine - x * sine;
            x = bodyX;
        }
        const float edge = std::hypot(x, y) * .38268343f;
        result.keys['W'] = y > edge;
        result.keys['S'] = y < -edge;
        result.keys['A'] = x < -edge;
        result.keys['D'] = x > edge;
    }
    static std::uint32_t AnalogButtons(const Input& input, float threshold) {
        return (input.leftTrigger > threshold ? 1u : 0u) | (input.rightTrigger > threshold ? 2u : 0u) |
               (input.leftGrip > threshold ? 4u : 0u) | (input.rightGrip > threshold ? 8u : 0u);
    }
    static float StickSpeed(float value, float deadzone) {
        if (!std::isfinite(value) || std::fabs(value) <= deadzone)
            return 0;
        return std::copysign((std::min(1.f, std::fabs(value)) - deadzone) / (1.f - deadzone), value);
    }
    static int MenuDirection(float x, float y, float threshold, int current) {
        const bool vertical = std::fabs(y) >= std::fabs(x);
        const float magnitude = vertical ? std::fabs(y) : std::fabs(x);
        const int candidate = vertical ? (y > 0 ? 2 : -2) : (x > 0 ? 1 : -1);
        if (magnitude >= threshold)
            return candidate;
        if (candidate == current && magnitude >= threshold * .65f)
            return current;
        return 0;
    }
    bool initialized_ = false, leftBlocked_ = false, rightBlocked_ = false;
    bool thumbDown_ = false, thumbConsumed_ = false, sprintButton_ = false, sprintLatched_ = false;
    bool actionListHeld_ = false, opticMobile_ = false;
    bool briefingConfirmHeld_ = false;
    bool menuBackHeld_ = false, menuZoomHeld_ = false, menuZoomInHeld_ = false;
    std::uint32_t menuTabHeld_ = 0;
    Context context_ = Context::Suspended;
    std::uint32_t lastTick_ = 0, blockedButtons_ = 0, blockedAnalog_ = 0, thumbStarted_ = 0,
                  immersiveGrips_ = 0;
    int menuDirection_ = 0, actionDirection_ = 0;
    std::uint32_t uiRoot_ = 0, uiState_ = 0;
    bool nativeMenus_ = false, nativeReload_ = false;
    int panDirection_ = 0;
    RepeatingDirection panRepeat_;
    RepeatingDirection vertical_, horizontal_, actionRepeat_;
    WristMenu::State wristMenu_;
    ControllerPosture::State posture_;
    ControllerPosture::ItemGesture itemGesture_;
    PressPulse confirm_, back_, reload_, crouch_, drop_, holster_, nextScreen_, menuGroup_, zoomOut_, skip_;
};
} // namespace ControllerInput
