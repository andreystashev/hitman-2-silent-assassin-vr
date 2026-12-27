#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "native_ui.hpp"
#include "shared/native_ui_ipc.hpp"
#include "h2_ui_data.hpp"
#include "game/interaction/h2_drag_state.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "game/interaction/h2_item_motion.hpp"
#include "game/interaction/native_weapon.hpp"
#include "game/player/native_camera.hpp"
#include "game/interaction/native_grip.hpp"
#include "game/interaction/native_world_items.hpp"
#include "game/interaction/native_melee.hpp"
#include "game/interaction/native_inventory.hpp"
#include "game/player/native_hands.hpp"
#include "game/interaction/native_optic.hpp"
#include "game/vr_bridge.hpp"
#include "shared/controller_input.hpp"
#include <cstring>
#include <atomic>
#include <algorithm>
#include <cmath>
namespace {
std::uintptr_t image = 0, currentCui = 0, currentPlayer = 0, currentDisplay = 0, currentHud = 0;
HANDLE mapping = nullptr;
NativeUIIPC::Shared* shared = nullptr;
std::atomic<bool> installed{false};
bool dragLayoutVerified = false;
bool inventoryColumnVerified = false;
NativeUIIPC::Frame latest;
using Add = void(__thiscall*)(void*, const H2UIData::Entry*);
using Commit = H2UIData::Entry*(__thiscall*)(void*);
using Draw = void(__thiscall*)(void*, void*, void*, const void*, const void*);
using Method = void(__thiscall*)(void*);
using Resolve = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
using Axis = float(__thiscall*)(void*, const char*, bool);
using Button = bool(__thiscall*)(void*, const char*, bool);
Axis originalAxis = nullptr;
Button originalButton = nullptr;
using HandleButton = bool(__thiscall*)(void*, unsigned, bool);
HandleButton originalHandleButton = nullptr;
using HandleAxis = float(__thiscall*)(void*, unsigned, bool);
HandleAxis originalHandleAxis = nullptr;
ControllerInput::RepeatingDirection inventoryRepeat;
H2UIData::NeutralPressEdge floorEdge, inventoryEquipEdge;
H2UIData::InventoryRawGate inventoryRaw;
H2UIData::WristInventoryInput wristInventoryInput;
int inventoryDirection = 0;
std::uintptr_t wheelCui = 0;
std::uintptr_t wheelPlayer = 0;
std::array<std::uint32_t, 2> wheelHeld{};
std::array<std::uint32_t, 2> wheelStow{};
std::array<std::uint32_t, 2> wheelPrevious{};
std::array<bool, 2> wheelAttached{};
constexpr auto noHolster = H2ItemMotion::NoHolster;
std::array<unsigned, 2> wheelShoulder{noHolster, noHolster};
std::array<unsigned, 2> wheelNotified{noHolster, noHolster};
DWORD wheelCloseTick = 0;
Method originalMap = nullptr;
Method originalWindowsUpdate = nullptr;
Method originalActionRefresh = nullptr;
using PauseScene = void(__thiscall*)(void*, bool);
PauseScene originalPauseScene = nullptr;
std::uintptr_t inventoryPauseReturn = 0;
std::atomic<std::uintptr_t> observedMap{0};
std::atomic<DWORD> observedMapTick{0}, pickerOwnerTick{0};
H2UIData::PickerGate pickerGate;
thread_local bool pickerScope = false;
thread_local H2UIData::PickerLevels pickerLevels;
struct Control {
    float x = 0, y = 0, rx = 0, ry = 0;
    unsigned held = 0, pressed = 0;
    bool map = false, optic = false, inventory = false;
    int inventoryStep = 0;
} control;
unsigned previousControl = 0;
std::atomic<std::uint64_t> mapUpdates{0}, controlReads{0}, axisOverrides{0}, buttonOverrides{0};
Add originalAdd = nullptr;
Commit originalCommit = nullptr;
Draw originalDraw = nullptr, originalWeaponDraw = nullptr;
template <class T> bool Read(std::uintptr_t at, T& v) {
    SIZE_T n = 0;
    return at && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &v, sizeof v, &n) &&
           n == sizeof v;
}
template <class T> bool Write(std::uintptr_t at, const T& v) {
    SIZE_T n = 0;
    return at && WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &v, sizeof v, &n) &&
           n == sizeof v;
}
auto reader = [](auto at, auto& v) { return Read(at, v); };
auto writer = [](auto at, const auto& v) { return Write(at, v); };
bool FinishWheelGrip(std::uintptr_t player, unsigned hand, bool keep, unsigned slot = noHolster) {
    const auto reference = wheelHeld[hand];
    if (!reference)
        return true;
    using Result = NativeWorldItems::InventoryEquip;
    if (keep) {
        if (NativeWorldItems::EquipFromInventory(player, reference, hand) == Result::Blocked)
            return false;
    } else {
        const bool stored =
            slot < noHolster && NativeWorldItems::StoreInHolster(player, reference, hand, slot);
        if (wheelAttached[hand] && !stored &&
            !NativeWorldItems::ReturnWheelPreview(player, reference, hand)) {
            H2HandLayout::Hand current;
            if (!H2HandLayout::ReadHand(image, player, hand, reader, current) ||
                current.reference == reference)
                return false;
        }
        if (wheelPrevious[hand])
            NativeWorldItems::EquipFromInventory(player, wheelPrevious[hand], hand);
    }
    NativeInventory::SetTaken(hand, 0);
    wheelHeld[hand] = wheelStow[hand] = wheelPrevious[hand] = 0;
    wheelAttached[hand] = false;
    wheelShoulder[hand] = wheelNotified[hand] = noHolster;
    return true;
}
void FinishWheelStow(std::uintptr_t player, unsigned side, unsigned slot = noHolster) {
    const auto reference = wheelStow[side];
    H2HandLayout::Hand hand;
    if (!reference || !H2HandLayout::ReadHand(image, player, side, reader, hand))
        return;
    if (!hand.active || hand.reference != reference ||
        (slot < noHolster && NativeWorldItems::StoreInHolster(player, reference, side, slot)) ||
        NativeWorldItems::StowInInventory(player, reference, side)) {
        wheelStow[side] = 0;
        wheelNotified[side] = noHolster;
    }
}
void ResetWheel() {
    wheelHeld = {};
    wheelStow = {};
    wheelPrevious = {};
    wheelAttached = {};
    wheelShoulder = wheelNotified = {noHolster, noHolster};
    wheelCui = wheelPlayer = 0;
    wheelCloseTick = 0;
}
bool Match(std::uintptr_t rva, const unsigned char* s, std::size_t n) {
    unsigned char b[48]{};
    SIZE_T got = 0;
    return n <= sizeof b &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(image + H2ExeProfile::Rva(rva)), b,
                             n, &got) &&
           got == n && H2ExeProfile::Matches(rva, b, s, n);
}
std::uintptr_t ResolveRef(std::uint32_t ref) {
    std::uintptr_t engine = 0, db = 0, locator = 0;
    if (!ref || !Read(image + H2ExeProfile::Rva(0x2A8C64), engine) || !Read(engine + 0x98, db) ||
        !Read(db + 4, locator) || !locator)
        return 0;
    return reinterpret_cast<Resolve>(image + H2ExeProfile::Rva(0x24330))(reinterpret_cast<void*>(db), ref);
}
bool Active() {
    return installed && VRBridge::Ready() && NativeCamera::InputContext() == VRIPC::kInputGame;
}
void __fastcall PauseSceneHook(void* database, void*, bool pause) {
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    if (pause && caller == inventoryPauseReturn && VRBridge::Ready() && NativeUI::CarouselRequested())
        return;
    originalPauseScene(database, pause);
}
bool InstallInventoryPause() {
    const auto target = image + (H2ExeProfile::IsSteam() ? 0x1B890 : 0x1D0A0);
    const auto call = image + (H2ExeProfile::IsSteam() ? 0x1394E7 : 0x13ADF7);
    constexpr unsigned char prefix[] = {0x8A, 0x81, 0x9C, 0x0B, 0, 0, 0x53, 0x8A, 0x5C, 0x24, 8, 0x3A, 0xC3};
    unsigned char actual[sizeof prefix]{}, site[11]{};
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(target), actual, sizeof actual,
                           &got) ||
        got != sizeof actual || std::memcmp(actual, prefix, sizeof prefix) ||
        !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(call - 2), site, sizeof site, &got) ||
        got != sizeof site || site[0] != 0x6A || site[1] != 1 || site[2] != 0xE8 || site[7] != 0x8B ||
        site[8] != 0x4E || site[9] != 0x6E || site[10] != 0xA1)
        return false;
    std::int32_t relative = 0;
    std::memcpy(&relative, site + 3, sizeof relative);
    inventoryPauseReturn = call + 5;
    if (inventoryPauseReturn + relative != target)
        return false;
    auto* address = reinterpret_cast<void*>(target);
    if (MH_CreateHook(address, reinterpret_cast<void*>(&PauseSceneHook),
                      reinterpret_cast<void**>(&originalPauseScene)) != MH_OK)
        return false;
    if (MH_EnableHook(address) == MH_OK)
        return true;
    MH_RemoveHook(address);
    return false;
}
bool Widen(const char* text, wchar_t* out, unsigned n) {
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, n);
    if (!count)
        count = MultiByteToWideChar(CP_ACP, 0, text, -1, out, n);
    return count > 1;
}
void __fastcall MapHook(void* self, void*) {
    ++mapUpdates;
    const bool active = NativeCamera::InputContext() == VRIPC::kInputMap;
    if (active)
        NativeUI::RefreshControls();
    const auto input = control;
    // On PC, H2 routes map pan/zoom through keyboard/device activity flags.
    // Touch input is already sampled; drive its own bounded viewport method
    // after native pointer/selection processing, independent of those flags.
    control.map = false;
    originalMap(self);
    static DWORD previousTick = 0;
    const auto now = GetTickCount();
    if (active) {
        observedMap = reinterpret_cast<std::uintptr_t>(self);
        observedMapTick = now;
    } else {
        observedMap = 0;
        observedMapTick = 0;
        pickerOwnerTick = 0;
    }
    const float dt = previousTick ? std::clamp((now - previousTick) * .001f, 0.f, .05f) : 0.f;
    previousTick = now;
    if (!active || !input.map)
        return;
    const auto map = reinterpret_cast<std::uintptr_t>(self);
    float x = 0, y = 0, scale = 0;
    // The floor chooser owns the controls while it is open.
    if (H2UIData::MapPickerOpen(image, map, reader))
        return;
    if (Read(map + 0x25E, x) && Read(map + 0x262, y) && Read(map + 0x2D2, scale) && std::isfinite(x) &&
        std::isfinite(y) && std::isfinite(scale) && scale > 0 && scale < 10000000.f) {
        float zoom = scale;
        if (input.pressed & NativeUIIPC::ZoomIn)
            zoom *= .5f;
        if (input.pressed & NativeUIIPC::ZoomOut)
            zoom *= 2.f;
        if (input.x || input.y || zoom != scale) {
            using Viewport = void(__thiscall*)(void*, float, float, float, bool);
            reinterpret_cast<Viewport>(image + H2ExeProfile::Rva(0x141DF0))(
                self, x + input.x * scale * .65f * dt, y + input.y * scale * .65f * dt, zoom, true);
            ++axisOverrides;
        }
    }
    if (input.pressed & NativeUIIPC::Legend) {
        std::uintptr_t table = 0, method = 0;
        if (Read(map, table) && Read(table + 0x8C, method) && method > image + H2ExeProfile::CodeBeginRva() &&
            method < image + H2ExeProfile::CodeEndRva()) {
            using Toggle = void(__thiscall*)(void*, unsigned);
            reinterpret_cast<Toggle>(method)(self, 2);
            ++buttonOverrides;
        }
    }
    // Unlike MapSelect, this command must work on PC even when native device
    // activity flags select the mouse branch. Preserve the game's own picker,
    // and allow its cursor/A click to choose an actual level.
    if ((input.pressed & NativeUIIPC::FloorMenu) && NativeCamera::InputContext() == VRIPC::kInputMap) {
        const unsigned char signature[] = {0x83, 0xEC, 0x10, 0x53, 0x55, 0x8B,
                                           0x6C, 0x24, 0x1C, 0x56, 0x8B, 0xF1};
        if (H2UIData::CanOpenMapFloors(image, map, reader) &&
            Match(H2UIData::MapCommand, signature, sizeof signature)) {
            using Toggle = void(__thiscall*)(void*, unsigned);
            reinterpret_cast<Toggle>(image + H2ExeProfile::Rva(H2UIData::MapCommand))(self, 1);
            ++buttonOverrides;
        }
    }
}
void __fastcall WindowsUpdateHook(void* self, void*) {
    const auto now = GetTickCount();
    const auto map = observedMap.load();
    const auto manager = reinterpret_cast<std::uintptr_t>(self);
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    const auto tick = observedMapTick.load();
    bool ready = installed && shared && tick && now - tick <= 250 && foreground == GetCurrentProcessId() &&
                 VRBridge::Ready() && NativeCamera::InputContext() == VRIPC::kInputMap &&
                 H2UIData::MapPickerFocus(image, map, manager, reader,
                                          [](std::uint32_t ref) { return ResolveRef(ref); });
    LONG sequence = 0, x = 0, y = 0, rx = 0, ry = 0, buttons = 0;
    if (ready) {
        sequence = InterlockedCompareExchange(&shared->controlSequence, 0, 0);
        ready = !(sequence & 1) && shared->controlTick && shared->hostTick &&
                now - static_cast<DWORD>(shared->controlTick) <= 100 &&
                now - static_cast<DWORD>(shared->hostTick) <= 250;
        if (ready) {
            MemoryBarrier();
            x = shared->leftX;
            y = shared->leftY;
            rx = shared->rightX;
            ry = shared->rightY;
            buttons = shared->buttons;
            MemoryBarrier();
            ready = sequence == InterlockedCompareExchange(&shared->controlSequence, 0, 0);
        }
    }
    if (ready) {
        pickerLevels =
            pickerGate.Update(map, manager, x / 1000.f, y / 1000.f, rx / 1000.f, ry / 1000.f,
                              (buttons & NativeUIIPC::Select) != 0, (buttons & NativeUIIPC::Back) != 0);
        pickerOwnerTick = now;
        pickerScope = true;
    } else {
        pickerGate.Reset();
        pickerOwnerTick = 0;
    }
    originalWindowsUpdate(self);
    pickerScope = false;
}
bool AxisValue(const char* name, float& value) {
    if (!name)
        return false;
    if (control.optic) {
        if (!std::strcmp(name, "SniperZoomIn") || !std::strcmp(name, "BinocularsZoomIn"))
            value = std::max(0.f, control.ry);
        else if (!std::strcmp(name, "SniperZoomOut") || !std::strcmp(name, "BinocularsZoomOut"))
            value = std::max(0.f, -control.ry);
        else if (!std::strcmp(name, "ScopeUp") || !std::strcmp(name, "ScopeDown") ||
                 !std::strcmp(name, "ScopeLeft") || !std::strcmp(name, "ScopeRight"))
            value = 0;
        else
            return false;
        return true;
    }
    if (control.map) {
        if (!std::strcmp(name, "MapCameraLeft"))
            value = std::max(0.f, -control.x);
        else if (!std::strcmp(name, "MapCameraRight"))
            value = std::max(0.f, control.x);
        else if (!std::strcmp(name, "MapCameraUp"))
            value = std::max(0.f, control.y);
        else if (!std::strcmp(name, "MapCameraDown"))
            value = std::max(0.f, -control.y);
        else if (!std::strcmp(name, "MapMoveUp"))
            value = (control.held & NativeUIIPC::ZoomIn) ? 1.f : 0.f;
        else if (!std::strcmp(name, "MapMoveDown"))
            value = (control.held & NativeUIIPC::ZoomOut) ? 1.f : 0.f;
        else
            return false;
        return true;
    }
    return false;
}
float __fastcall AxisHook(void* self, void*, const char* name, bool raw) {
    float value = 0;
    if (AxisValue(name, value)) {
        ++axisOverrides;
        return value;
    }
    return originalAxis(self, name, raw);
}
bool __fastcall ButtonHook(void* self, void*, const char* name, bool raw) {
    if (name && pickerScope) {
        if (!std::strcmp(name, "ZW_UP"))
            return pickerLevels.up;
        if (!std::strcmp(name, "ZW_DOWN"))
            return pickerLevels.down;
        if (!std::strcmp(name, "ZW_LEFT") || !std::strcmp(name, "ZW_RIGHT"))
            return false;
        if (!std::strcmp(name, "ZW_SELECT"))
            return pickerLevels.select;
        if (!std::strcmp(name, "ZW_CANCEL"))
            return pickerLevels.back;
    }
    if (name && control.optic && !std::strcmp(name, "ScopeExit"))
        return (control.pressed & NativeUIIPC::Back) != 0;
    if (name && control.optic) {
        if (!std::strcmp(name, "SniperZoomIn") || !std::strcmp(name, "BinocularsZoomIn"))
            return (control.pressed & NativeUIIPC::ZoomIn) != 0;
        if (!std::strcmp(name, "SniperZoomOut") || !std::strcmp(name, "BinocularsZoomOut"))
            return (control.pressed & NativeUIIPC::ZoomOut) != 0;
    }
    if (name && control.map) {
        unsigned bit = 0;
        if (!std::strcmp(name, "MapMoveUp"))
            bit = NativeUIIPC::ZoomIn;
        else if (!std::strcmp(name, "MapMoveDown"))
            bit = NativeUIIPC::ZoomOut;
        else if (!std::strcmp(name, "MapSelect"))
            bit = NativeUIIPC::Select;
        else if (!std::strcmp(name, "MapLegend"))
            bit = NativeUIIPC::Legend;
        if (bit) {
            ++buttonOverrides;
            return (control.pressed & bit) != 0;
        }
    }
    return originalButton(self, name, raw);
}
unsigned OpticMovementBit(unsigned handle) {
    if (!control.optic || !handle || !currentPlayer)
        return 0;
    constexpr unsigned offsets[] = {0xcbc, 0xcc0, 0xcc4, 0xcc8, 0xcd8};
    constexpr unsigned bits[] = {NativeUIIPC::OpticForward, NativeUIIPC::OpticBack, NativeUIIPC::OpticLeft,
                                 NativeUIIPC::OpticRight, NativeUIIPC::OpticRun};
    for (unsigned i = 0; i < 5; ++i) {
        unsigned native = 0;
        if (!(control.held & bits[i]) || !Read(currentPlayer + offsets[i], native) || native != handle)
            continue;
        const auto mode = NativeOptic::Current(currentPlayer);
        return mode == NativeOptic::Mode::Rifle || mode == NativeOptic::Mode::Binocular ? bits[i] : 0;
    }
    return 0;
}
float __fastcall HandleAxisHook(void* self, void*, unsigned handle, bool raw) {
    const auto bit = OpticMovementBit(handle);
    if (bit && (control.held & bit)) {
        ++axisOverrides;
        return 1.f;
    }
    return originalHandleAxis(self, handle, raw);
}
bool __fastcall HandleButtonHook(void* self, void*, unsigned handle, bool raw) {
    if (const auto bit = OpticMovementBit(handle); bit && (control.held & bit)) {
        ++buttonOverrides;
        return true;
    }
    if (control.inventory && currentCui) {
        // Native CUI checks IS_CloseSelection / IS_CloseSelection2 at
        // 137D86..137DB8, then executes its full inventory close lifecycle.
        for (unsigned offset : {0xCBEu, 0xCC2u}) {
            unsigned close = 0;
            if (Read(currentCui + offset, close) && close == handle &&
                (control.pressed & NativeUIIPC::Back)) {
                ++buttonOverrides;
                return offset == 0xCBE;
            }
        }
        // IS_Equip is consumed by the inventory update itself, so it acts on
        // the selected item regardless of the native mouse cursor position.
        unsigned equip = 0;
        if (Read(currentCui + 0xCCA, equip) && equip == handle) {
            ++buttonOverrides;
            return (control.pressed & NativeUIIPC::Select) != 0;
        }
        // CUI caches these exact native handle registrations at13C80B..13C892.
        // Up/down also have KeyArrow aliases; provide one event through the
        // SelectBackward/Forward slots so an OR query never advances twice.
        for (unsigned offset : {0xC86u, 0xC8Au, 0xC8Eu, 0xC92u, 0xC96u, 0xC9Au}) {
            unsigned native = 0;
            if (Read(currentCui + offset, native) && native == handle) {
                ++buttonOverrides;
                return H2UIData::InventoryHandle(offset, control.inventoryStep, inventoryColumnVerified);
            }
        }
    }
    return originalHandleButton(self, handle, raw);
}
bool Own(std::uintptr_t display) {
    std::uint32_t vt = 0, player = 0, owned = 0;
    return display == currentDisplay && Read(currentCui, vt) && vt == image + H2ExeProfile::Rva(0x25AB00) &&
           Read(currentCui + 0x14C, player) && player == currentPlayer && Read(player, vt) &&
           vt == image + H2ExeProfile::Rva(0x258B60) && Read(currentCui + 0xC20, owned) && owned == display;
}
bool GripRow(const H2UIData::Entry& entry) {
    return NativeWorldItems::IsGripAction(currentPlayer, entry.caption, sizeof entry.caption);
}
bool RemoveGripRows(std::uintptr_t display) {
    return Own(display) && H2UIData::RemoveActions(image, display, reader, writer, GripRow);
}
void __fastcall ActionRefreshHook(void* self, void*) {
    const auto display = reinterpret_cast<std::uintptr_t>(self);
    if (Active())
        RemoveGripRows(display);
    std::uint8_t flags = 0;
    H2UIData::State state;
    if (Active() && Own(display) && Read(currentCui + 0xD69, flags) && (flags & 1u) &&
        H2UIData::Header(image, display, reader, state) && H2UIData::Tail(display, state, reader))
        H2UIData::KeepSelectedActionVisible(display, state, reader, writer);
    originalActionRefresh(self);
}
void __fastcall AddHook(void* self, void*, const H2UIData::Entry* entry) {
    const auto display = reinterpret_cast<std::uintptr_t>(self);
    if (Own(display)) {
        if (entry && Active() &&
            NativeWorldItems::IsGripAction(currentPlayer, entry->caption, sizeof entry->caption))
            return;
        H2UIData::Strip(image, display, reader, writer);
    }
    originalAdd(self, entry);
}
H2UIData::Entry* __fastcall CommitHook(void* self, void*) {
    auto* result = originalCommit(self);
    H2UIData::Entry entry;
    if (!result || !Read(reinterpret_cast<std::uintptr_t>(result), entry))
        return result;
    const auto display = reinterpret_cast<std::uintptr_t>(self);
    if (Active() && Own(display) && GripRow(entry)) {
        RemoveGripRows(display);
        return nullptr;
    }
    const DWORD now = GetTickCount();
    if (shared && Own(display) &&
        NativeUIIPC::FreshCommand(shared->hostPid, shared->hostTick, shared->controlTick, now) &&
        (InterlockedCompareExchange(&shared->buttons, 0, 0) & NativeUIIPC::PreviewInventory) &&
        entry.command != H2UIData::InventoryId) {
        // A highlight may change between the host snapshot and E release.
        // An inventory preview must never commit a different native action.
        H2UIData::Strip(image, display, reader, writer);
        return nullptr;
    }
    if (!H2UIData::Reserved(entry.command))
        return result;
    // Private VR rows never reach CUI's native action executor. Its null-entry
    // branch closes E normally; the host opens the requested panel afterwards.
    if (Own(display) && Active() && entry.command != H2UIData::CancelId) {
        latest.request = static_cast<unsigned>(
            entry.command == H2UIData::MapId         ? NativeUIIPC::PanelRequest::Map
            : entry.command == H2UIData::InventoryId ? NativeUIIPC::PanelRequest::Inventory
                                                     : NativeUIIPC::PanelRequest::Briefing);
        ++latest.requestSerial;
        if (!latest.requestSerial)
            ++latest.requestSerial;
        latest.requestTick = GetTickCount();
    }
    H2UIData::Strip(image, display, reader, writer);
    return nullptr;
}
void __fastcall DrawHook(void* self, void*, void* a, void* b, const void* c, const void* d) {
    const auto display = reinterpret_cast<std::uintptr_t>(self);
    if (!Own(display) || !Active()) {
        originalDraw(self, a, b, c, d);
        return;
    }
    // H2 hides the list when no world action is available. The held list can
    // still contain Inventory and the other VR entries added after its update.
    // Expose the stock render path for this draw without changing input state.
    auto& hidden = *reinterpret_cast<unsigned char*>(display + 0x2768);
    const auto wasHidden = hidden;
    if (latest.actions.valid)
        hidden = 0;
    NativeCamera::DrawWristPanel(H2WristHud::Panel::Actions, originalDraw, self, a, b, c, d);
    hidden = wasHidden;
}
void __fastcall WeaponDrawHook(void* self, void*, void* a, void* b, const void* c, const void* d) {
    std::uint32_t owner = 0;
    if (currentHud && Read(currentHud + 0x621, owner) && owner == reinterpret_cast<std::uintptr_t>(self) &&
        Active())
        NativeCamera::DrawWristPanel(H2WristHud::Panel::Weapon, originalWeaponDraw, self, a, b, c, d);
    else
        originalWeaponDraw(self, a, b, c, d);
}
} // namespace
namespace NativeUI {
bool Initialize(Log log) {
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const unsigned char dragRelease[] = {0x8B, 0x8E, 0x3C, 0x04, 0,    0,    0x25, 0xFF, 0xE7,
                                         0xFF, 0xFF, 0x89, 0x86, 0x40, 0x04, 0,    0};
    dragLayoutVerified = Match(0x5C53B, dragRelease, sizeof dragRelease);
    const unsigned char inventorySwitch[] = {0x56, 0x8B, 0xF1, 0x8B, 0x86, 0x08, 0x0C, 0, 0,
                                             0x85, 0xC0, 0x0F, 0x86, 0xE6, 0,    0,    0};
    inventoryColumnVerified = Match(0x13AE70, inventorySwitch, sizeof inventorySwitch);
    const unsigned char add[] = {0x83, 0xEC, 0x4C, 0x55, 0x56, 0x8B, 0x74, 0x24, 0x58};
    const unsigned char commit[] = {0x8B, 0x91, 0xAA, 0x26, 0, 0, 0x8B, 1,
                                    0x52, 0xFF, 0x90, 0xC8, 0, 0, 0,    0xC3};
    const unsigned char draw[] = {0x83, 0xEC, 0x24, 0x53, 0x55, 0x56, 0x8B,
                                  0xF1, 0x8A, 0x86, 0x68, 0x27, 0,    0};
    const unsigned char next[] = {0x56, 0x8B, 0xF1, 0x8B, 0x86, 0x96, 0, 0, 0, 0x83, 0xF8, 2};
    const unsigned char previous[] = {0x56, 0x8B, 0xF1, 0x83, 0xBE, 0x96, 0, 0, 0, 2};
    const unsigned char refresh[] = {0x83, 0xEC, 0x10, 0x53, 0x55, 0x56, 0x8B,
                                     0xF1, 0x8A, 0x86, 0x62, 0x27, 0,    0};
    const unsigned char weaponDraw[] = {0x83, 0xEC, 0x24, 0x53, 0x55, 0x56, 0x8B,
                                        0xF1, 0x8A, 0x86, 0x1D, 1,    0,    0};
    const unsigned char axis[] = {0x56, 0x8B, 0xF1, 0x8B, 0x4C, 0x24, 0x0C, 0x8B, 6, 0x57};
    const unsigned char button[] = {0x56, 0x8B, 0xF1, 0x8B, 0x4C, 0x24, 8, 0x8B, 6, 0x51};
    const unsigned char handleButton[] = {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x8B,
                                          0x4D, 8,    0x32, 0xC0, 0x85, 0xC9};
    const unsigned char map[] = {0xA1, 0x64, 0x8C, 0x6A, 0, 0x83, 0xEC, 0x58, 0x56, 0x8B, 0xF1};
    const unsigned char viewport[] = {0x83, 0xEC, 0x38, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x7E};
    if (!Match(0x15B640, add, sizeof add) || !Match(0x15B7E0, commit, sizeof commit) ||
        !Match(0x15C530, draw, sizeof draw) || !Match(0x15BE70, next, sizeof next) ||
        !Match(0x15BED0, previous, sizeof previous) || !Match(0x15BF30, refresh, sizeof refresh) ||
        !Match(0x161240, weaponDraw, sizeof weaponDraw) || !Match(0x9240, axis, sizeof axis) ||
        !Match(0x92E0, button, sizeof button) || !Match(0x93A0, handleButton, sizeof handleButton) ||
        !Match(0x13FDD0, map, sizeof map) || !Match(0x141DF0, viewport, sizeof viewport)) {
        if (log)
            log("H2 wrist UI signatures differ; original actions/HUD retained.");
        return false;
    }
    wchar_t name[100];
    NativeUIIPC::Name(name, 100, GetCurrentProcessId());
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                 sizeof(NativeUIIPC::Shared), name);
    if (!mapping)
        return false;
    shared = static_cast<NativeUIIPC::Shared*>(
        MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(NativeUIIPC::Shared)));
    if (!shared)
        return false;
    *shared = NativeUIIPC::Shared{};
    shared->gamePid = GetCurrentProcessId();
    void* targets[] = {reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x15B640)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x15B7E0)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x15C530)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x161240)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x9240)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x92E0)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x13FDD0)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x93A0)),
                       reinterpret_cast<void*>(image + H2ExeProfile::Rva(0x15BF30))};
    void* hooks[] = {reinterpret_cast<void*>(&AddHook),          reinterpret_cast<void*>(&CommitHook),
                     reinterpret_cast<void*>(&DrawHook),         reinterpret_cast<void*>(&WeaponDrawHook),
                     reinterpret_cast<void*>(&AxisHook),         reinterpret_cast<void*>(&ButtonHook),
                     reinterpret_cast<void*>(&MapHook),          reinterpret_cast<void*>(&HandleButtonHook),
                     reinterpret_cast<void*>(&ActionRefreshHook)};
    void** originals[] = {
        reinterpret_cast<void**>(&originalAdd),          reinterpret_cast<void**>(&originalCommit),
        reinterpret_cast<void**>(&originalDraw),         reinterpret_cast<void**>(&originalWeaponDraw),
        reinterpret_cast<void**>(&originalAxis),         reinterpret_cast<void**>(&originalButton),
        reinterpret_cast<void**>(&originalMap),          reinterpret_cast<void**>(&originalHandleButton),
        reinterpret_cast<void**>(&originalActionRefresh)};
    constexpr unsigned hookCount = sizeof(targets) / sizeof(targets[0]);
    unsigned count = 0;
    bool ok = true;
    for (; count < hookCount; ++count)
        if (MH_CreateHook(targets[count], hooks[count], originals[count]) != MH_OK) {
            ok = false;
            break;
        }
    if (ok)
        for (unsigned n = 0; n < hookCount; ++n)
            if (MH_QueueEnableHook(targets[n]) != MH_OK) {
                ok = false;
                break;
            }
    if (ok)
        ok = MH_ApplyQueued() == MH_OK;
    if (!ok) {
        for (unsigned n = 0; n < count; ++n) {
            MH_DisableHook(targets[n]);
            MH_RemoveHook(targets[n]);
        }
        return false;
    }
    constexpr unsigned char handleAxis[] = {0x56, 0x8b, 0xf1, 0x8b, 0x4c, 0x24, 0x0c, 0x8b, 0x06, 0x57, 0x8b,
                                            0x7c, 0x24, 0x0c, 0x51, 0x57, 0x8b, 0xce, 0xff, 0x50, 0x2c};
    const auto handleAxisAt = image + (H2ExeProfile::IsSteam() ? 0x9120u : 0x9290u);
    unsigned char axisBytes[sizeof handleAxis]{};
    if (Read(handleAxisAt, axisBytes) && !std::memcmp(axisBytes, handleAxis, sizeof handleAxis)) {
        auto* target = reinterpret_cast<void*>(handleAxisAt);
        if (MH_CreateHook(target, reinterpret_cast<void*>(&HandleAxisHook),
                          reinterpret_cast<void**>(&originalHandleAxis)) == MH_OK) {
            if (MH_EnableHook(target) != MH_OK) {
                MH_RemoveHook(target);
                originalHandleAxis = nullptr;
            }
        }
    }
    if (log)
        log(originalHandleAxis ? "H2 cached optical movement axes verified."
                               : "H2 cached optical movement axes unavailable.");
    installed = true;
    const bool liveInventory = InstallInventoryPause();
    if (log)
        log(liveInventory ? "H2 wrist inventory can open without pausing the scene."
                          : "H2 inventory pause call differs; using native pause behavior.");
    const unsigned char windowsUpdate[] = {0x83, 0xEC, 0x0C, 0xA1, 0x64, 0x8C, 0x6A,
                                           0,    0x53, 0x55, 0x56, 0x8B, 0xF1};
    bool pickerReady = false;
    if (Match(0xBD670, windowsUpdate, sizeof windowsUpdate) &&
        MH_CreateHook(reinterpret_cast<void*>(image + H2ExeProfile::Rva(0xBD670)),
                      reinterpret_cast<void*>(&WindowsUpdateHook),
                      reinterpret_cast<void**>(&originalWindowsUpdate)) == MH_OK) {
        pickerReady = MH_EnableHook(reinterpret_cast<void*>(image + H2ExeProfile::Rva(0xBD670))) == MH_OK;
        if (!pickerReady)
            MH_RemoveHook(reinterpret_cast<void*>(image + H2ExeProfile::Rva(0xBD670)));
    }
    if (log)
        log(pickerReady
                ? "H2 held-Y UI: Inventory, Map, Briefing and native floor-picker navigation ready."
                : "H2 held-Y UI: Inventory, Map and Briefing ready; floor-picker navigation unavailable.");
    return true;
}
void BeginControl(std::uintptr_t cui, bool inventoryOwner, bool wristRequested = false) {
    control = {};
    if (!installed || !shared) {
        floorEdge.Reset();
        inventoryEquipEdge.Reset();
        return;
    }
    std::uint32_t vt = 0;
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    if (!Read(cui, vt) || vt != image + H2ExeProfile::Rva(0x25AB00) || foreground != GetCurrentProcessId() ||
        !VRBridge::Ready()) {
        previousControl = 0;
        inventoryRepeat.Reset();
        inventoryDirection = 0;
        floorEdge.Reset();
        inventoryEquipEdge.Reset();
        return;
    }
    const auto now = GetTickCount();
    const LONG sequence = InterlockedCompareExchange(&shared->controlSequence, 0, 0);
    bool ipcReady = !(sequence & 1) && shared->controlTick && shared->hostTick &&
                    now - static_cast<DWORD>(shared->controlTick) <= 100 &&
                    now - static_cast<DWORD>(shared->hostTick) <= 250;
    Control next;
    if (ipcReady) {
        MemoryBarrier();
        next.x = shared->leftX / 1000.f;
        next.y = shared->leftY / 1000.f;
        next.rx = shared->rightX / 1000.f;
        next.ry = shared->rightY / 1000.f;
        next.held = shared->buttons;
        MemoryBarrier();
        ipcReady = sequence == InterlockedCompareExchange(&shared->controlSequence, 0, 0);
        if (!ipcReady)
            next = {};
    }
    bool rawReady = false;
    unsigned inventoryGrip = 0, releasedGrip = 0, pressedGrip = 0, validGrip = 0;
    const bool wristInventory = wristInventoryInput.Owns(cui);
    Hands::TrackingFrame frame;
    if (inventoryOwner) {
        H2UIData::InventoryRawSample sample;
        rawReady = NativeHands::ReadTracking(frame) && frame.present && frame.mounted && frame.tick &&
                   static_cast<LONG>(now - frame.tick) >= 0 && now - frame.tick <= 100;
        if (rawReady) {
            for (unsigned side = 0; side < 2; ++side) {
                sample.valid[side] = frame.hands[side].inputValid;
                sample.stick[side][0] = frame.hands[side].stick[0];
                sample.stick[side][1] = frame.hands[side].stick[1];
                sample.grip[side] = frame.hands[side].grip;
                sample.buttons[side] = frame.hands[side].buttons;
            }
            rawReady = sample.valid[0] || sample.valid[1];
        }
        if (rawReady) {
            const auto raw = inventoryRaw.Update(cui, sample, wristInventory ? now : 0);
            next.x = raw.x;
            next.y = raw.y;
            next.rx = raw.rx;
            next.ry = raw.ry;
            next.held |= raw.held;
            inventoryGrip = raw.gripMask;
            for (unsigned side = 0; side < 2; ++side) {
                const auto bit = 1u << side;
                const float grip = sample.grip[side];
                if (!sample.valid[side] || !Hands::Fresh(frame.hands[side].pose, now) ||
                    !std::isfinite(grip) || grip < 0.f || grip > 1.01f)
                    continue;
                validGrip |= bit;
                if (grip <= .25f)
                    releasedGrip |= bit;
                if (grip >= .65f)
                    pressedGrip |= bit;
            }
        } else if (wristInventory)
            inventoryRaw.Update(cui, {}, now);
        else
            inventoryRaw.Reset();
    } else if (NativeCamera::InputContext() != VRIPC::kInputInventory)
        inventoryRaw.Reset();
    if (!ipcReady && !rawReady) {
        previousControl = 0;
        inventoryRepeat.Reset();
        inventoryDirection = 0;
        floorEdge.Reset();
        inventoryEquipEdge.Reset();
        return;
    }
    // H2's live map owns player+D45; CUI+D6A stays zero in this panel.
    // Use the same validated context as the capture/input dispatcher.
    next.map = NativeCamera::InputContext() == VRIPC::kInputMap;
    next.optic = NativeOptic::Current() != NativeOptic::Mode::None && !next.map;
    next.inventory = inventoryOwner || NativeCamera::InputContext() == VRIPC::kInputInventory;
    const bool carousel = inventoryOwner && wristRequested && NativeInventory::Active();
    const bool navigate = next.inventory && (!wristInventory || carousel);
    inventoryDirection = navigate ? H2UIData::InventoryDirection(next.x, next.y, next.rx, next.ry,
                                                                 inventoryDirection, wristInventory)
                                  : 0;
    if (inventoryRepeat.Event(inventoryDirection, now, wristInventory ? 300u : 350u,
                              wristInventory ? 115u : 160u))
        next.inventoryStep = inventoryDirection;
    bool useSelected = false;
    if (inventoryOwner && wristInventory) {
        std::uint32_t player = 0;
        if (Read(cui + 0x14C, player)) {
            if (wheelPlayer != player || wheelCui != cui) {
                if (wheelPlayer == player)
                    for (unsigned side = 0; side < 2; ++side)
                        FinishWheelGrip(player, side, false);
                ResetWheel();
                wheelCui = cui;
                wheelPlayer = player;
            }
            const auto supplyGrip = NativeWorldItems::SupplyGripMask();
            for (unsigned side = 0; side < 2; ++side) {
                const auto bit = 1u << side;
                if (supplyGrip & bit)
                    continue;
                H2HandLayout::Hand hand;
                const bool valid = (validGrip & bit) != 0;
                const auto previous = wheelShoulder[side];
                const auto slot =
                    valid ? NativeWorldItems::HolsterTarget(frame, side, previous, now) : noHolster;
                wheelShoulder[side] = slot;
                const bool equipped =
                    valid && H2HandLayout::ReadHand(image, player, side, reader, hand) && hand.active;
                const auto held = wheelHeld[side] ? wheelHeld[side] : equipped ? hand.reference : 0;
                if (slot == noHolster || !held)
                    wheelNotified[side] = noHolster;
                else if (!(releasedGrip & bit) && wheelNotified[side] != slot &&
                         NativeWorldItems::CanStoreInHolster(player, held, side)) {
                    wheelNotified[side] = slot;
                    NativeWorldItems::HolsterReady(slot);
                }
                if ((releasedGrip & bit) && wheelHeld[side]) {
                    FinishWheelGrip(player, side, false, slot);
                    continue;
                }
                if (!valid)
                    continue;
                if (equipped && !wheelHeld[side]) {
                    if ((inventoryGrip | releasedGrip) & bit)
                        wheelStow[side] = hand.reference;
                    if (releasedGrip & bit)
                        FinishWheelStow(player, side, wheelNotified[side] == slot ? slot : noHolster);
                    continue;
                }
                if (!equipped)
                    wheelStow[side] = 0;
                // The raw gate already requires a neutral grip after panel
                // entry. Holding it through a scroll step or a missing
                // preview still permits the take on the next drawable row.
                if (carousel && (inventoryGrip & bit) && !wheelHeld[side] && !wheelStow[side] &&
                    !next.inventoryStep) {
                    const auto reference = NativeInventory::SelectedReference();
                    // Confirm combinations through CUI while the glass is
                    // still equipped. A preview would equip a second prop
                    // without running the game's use-item handler.
                    if (NativeWorldItems::UseWithHeldItem(player, reference)) {
                        useSelected = true;
                        continue;
                    }
                    if (!reference || !NativeInventory::SetTaken(side, reference))
                        continue;
                    const auto result =
                        NativeWorldItems::EquipFromInventory(player, reference, side, &wheelPrevious[side]);
                    if (result == NativeWorldItems::InventoryEquip::Blocked) {
                        NativeInventory::SetTaken(side, 0);
                        continue;
                    }
                    wheelHeld[side] = reference;
                    wheelAttached[side] = result == NativeWorldItems::InventoryEquip::Equipped;
                    if (wheelAttached[side])
                        NativeInventory::SetTaken(side, reference, true);
                }
            }
        }
    }
    next.held = wristInventoryInput.FilterHeld(cui, next.held, inventoryGrip);
    if (useSelected)
        next.held |= NativeUIIPC::Select;
    next.pressed = next.held & ~previousControl;
    if (next.inventory) {
        next.pressed &= ~NativeUIIPC::Select;
        if (H2UIData::InventoryEquip(inventoryEquipEdge, (next.held & NativeUIIPC::Select) != 0,
                                     (next.held & NativeUIIPC::Back) != 0, next.inventoryStep)) {
            std::uint32_t player = 0;
            const bool hand = inventoryGrip == 1 || inventoryGrip == 2;
            if (hand)
                Read(cui + 0x14C, player);
            if (!wristInventory || (carousel && NativeInventory::PrepareNativeConfirm(cui))) {
                next.pressed |= NativeUIIPC::Select;
                if (hand && player && !useSelected)
                    NativeWorldItems::InventorySelection(player, inventoryGrip);
            }
        }
    } else
        inventoryEquipEdge.Reset();
    next.pressed &= ~NativeUIIPC::FloorMenu;
    if (floorEdge.Update(next.map, (next.held & NativeUIIPC::FloorMenu) != 0))
        next.pressed |= NativeUIIPC::FloorMenu;
    if (wristInventory) {
        if (carousel)
            NativeInventory::Scroll(cui, next.inventoryStep / 2);
        next.inventoryStep = 0;
    } else if (next.inventory && inventoryColumnVerified &&
               H2UIData::SwitchInventoryColumn(image, cui, next.inventoryStep, reader)) {
        reinterpret_cast<Method>(image + H2ExeProfile::Rva(0x13AE70))(reinterpret_cast<void*>(cui));
        ++buttonOverrides;
    }
    previousControl = next.held;
    control = next;
    ++controlReads;
}
void BeginUpdate(std::uintptr_t cui) {
    BeginControl(cui, false);
}
void BeginInventoryUpdate(std::uintptr_t cui) {
    NativeInventory::BeforeUpdate();
    std::uint32_t player = 0, table = 0, hud = 0;
    int health = 100;
    if (!H2UIData::InventoryOpen(image, cui, reader) || !Read(cui + 0x14C, player) || !Read(player, table) ||
        table != image + H2ExeProfile::Rva(0x258B60) || player != NativeCamera::Snapshot().player ||
        NativeCamera::InputContext() == VRIPC::kInputSuspended ||
        (Read(cui + 0xC28, hud) && Read(hud, table) && table == image + H2ExeProfile::Rva(0x25D340) &&
         Read(hud + 0x671, health) && health == 0)) {
        inventoryRaw.Reset();
        wristInventoryInput.Update(0, false);
        return;
    }
    // A missing preview or a released wrist button can precede native panel closure.
    // Grip must keep its wheel semantics until that panel closes.
    const bool wristRequested = CarouselRequested();
    wristInventoryInput.Update(cui, wristRequested);
    NativeWeapon::InventoryInput(player, true);
    currentCui = cui;
    currentPlayer = player;
    BeginControl(cui, true, wristRequested);
}
void RefreshControls() {
    BeginUpdate(currentCui);
    // Keyhole's native update does not query ScopeExit. Send the same owned
    // ScopeCamera A4 exit message when the controller's Back edge arrives.
    if (control.optic && (control.pressed & NativeUIIPC::Back))
        NativeOptic::ExitKeyhole(currentPlayer);
}
bool CarouselRequested() {
    return shared &&
           GetTickCount() - static_cast<DWORD>(InterlockedCompareExchange(&shared->controlTick, 0, 0)) <=
               250 &&
           (InterlockedCompareExchange(&shared->buttons, 0, 0) & NativeUIIPC::WristInventory);
}
bool ActionsExpanded() {
    std::uint8_t flags = 0;
    return Active() && currentDisplay && Own(currentDisplay) && Read(currentCui + 0xD69, flags) &&
           (flags & 1u);
}
bool WristHudVisible() {
    if (!shared || !VRBridge::Ready())
        return false;
    const auto now = GetTickCount();
    const auto buttons = InterlockedCompareExchange(&shared->buttons, 0, 0);
    if (NativeUIIPC::FreshCommand(shared->hostPid, shared->hostTick, shared->controlTick, now) &&
        (buttons & (NativeUIIPC::WristHud | NativeUIIPC::WristInventory)))
        return true;
    // The same view is available to the original held action-list key.
    std::uint8_t options = 0;
    return Active() && currentDisplay && Own(currentDisplay) && Read(currentCui + 0xD69, options) &&
           (options & 1u);
}
void Update(std::uintptr_t cui) {
    NativeInventory::Update(cui, CarouselRequested());
    if (!installed || !shared)
        return;
    std::uint32_t vt = 0, player = 0, hud = 0, display = 0;
    unsigned char flags = 0;
    if (!Read(cui, vt) || vt != image + H2ExeProfile::Rva(0x25AB00) || !Read(cui + 0x14C, player) ||
        !Read(player, vt) || vt != image + H2ExeProfile::Rva(0x258B60))
        return;
    if (currentPlayer != player) {
        latest.request = 0;
        latest.requestTick = 0;
    }
    currentCui = cui;
    currentPlayer = player;
    if (Read(cui + 0xC28, hud) && Read(hud, vt) && vt == image + H2ExeProfile::Rva(0x25D340))
        currentHud = hud;
    else
        currentHud = 0;
    if (Read(cui + 0xC20, display) && Read(display, vt) && vt == image + H2ExeProfile::Rva(H2UIData::Vtable))
        currentDisplay = display;
    else
        currentDisplay = 0;
    const bool active = Active();
    Read(cui + 0xD69, flags);
    const auto context = NativeCamera::InputContext();
    unsigned pendingWheelGrip = 0;
    if (wheelCui) {
        const auto tick = GetTickCount();
        if (player != wheelPlayer)
            ResetWheel();
        else if (cui != wheelCui) {
            for (unsigned side = 0; side < 2; ++side)
                FinishWheelGrip(player, side, false);
            if (!wheelHeld[0] && !wheelHeld[1])
                ResetWheel();
        } else if (!H2UIData::InventoryOpen(image, cui, reader)) {
            // The native panel can be gone a tick ahead of the gameplay
            // camera. Keep the reservation through that short transition.
            if (!wheelCloseTick)
                wheelCloseTick = tick;
            Hands::TrackingFrame tracking;
            if (active && NativeHands::ReadTracking(tracking) && tracking.present && tracking.mounted) {
                for (unsigned side = 0; side < 2; ++side) {
                    const auto& hand = tracking.hands[side];
                    if ((!wheelHeld[side] && !wheelStow[side]) || !hand.inputValid ||
                        !Hands::Fresh(hand.pose, tick) || !std::isfinite(hand.grip) || hand.grip < 0.f ||
                        hand.grip > 1.01f)
                        continue;
                    if (wheelHeld[side])
                        FinishWheelGrip(player, side, hand.grip > .25f);
                    else if (hand.grip <= .25f)
                        FinishWheelStow(player, side);
                    else
                        wheelStow[side] = 0;
                }
            }
            if (tick - wheelCloseTick > 500)
                for (unsigned side = 0; side < 2; ++side) {
                    FinishWheelGrip(player, side, false);
                    wheelStow[side] = 0;
                }
            for (unsigned side = 0; side < 2; ++side)
                if (wheelHeld[side] || wheelStow[side])
                    pendingWheelGrip |= 1u << side;
        } else
            wheelCloseTick = 0;
        if ((cui != wheelCui || player != wheelPlayer || wheelCloseTick) && !wheelHeld[0] && !wheelHeld[1] &&
            !pendingWheelGrip) {
            ResetWheel();
        }
    }
    if (context != VRIPC::kInputMap)
        floorEdge.Reset();
    if (context != VRIPC::kInputInventory)
        inventoryEquipEdge.Reset();
    if (context != VRIPC::kInputMap && !VRIPC::OpticalContext(context) && context != VRIPC::kInputInventory) {
        control = {};
        previousControl = 0;
        inventoryRepeat.Reset();
        inventoryDirection = 0;
    }
    const bool allowGrip = active && !(flags & 1u);
    NativeWeapon::InventoryInput(player, context == VRIPC::kInputInventory || (flags & 1u) ||
                                             CarouselRequested() || pendingWheelGrip);
    const auto occupiedGrip =
        pendingWheelGrip | NativeWorldItems::BodyGripMask() | NativeWorldItems::SupplyGripMask();
    const auto floorFocus = NativeWorldItems::PreparePickupFocus(
        player, allowGrip, occupiedGrip | NativeWeapon::ReloadGripMask(player));
    auto reservedGrip =
        NativeWeapon::PhysicalGrip(player, allowGrip, occupiedGrip, floorFocus) | pendingWheelGrip;
    if (!VRIPC::OpticalContext(context))
        reservedGrip |= NativeOptic::Tick(player, allowGrip, reservedGrip | occupiedGrip | floorFocus);
    const bool wheel = context == VRIPC::kInputInventory && H2UIData::InventoryOpen(image, cui, reader) &&
                       NativeInventory::Active();
    const auto worldGrip =
        NativeWorldItems::Tick(player, active, reservedGrip, active && (flags & 1u), wheel);
    NativeGrip::Tick(player, allowGrip, reservedGrip | worldGrip);
    // A carried ammo box may strike with the hand, but reload and body
    // reservations still protect their own gestures.
    NativeMelee::Tick(player, allowGrip && !CarouselRequested(),
                      reservedGrip | (worldGrip & ~NativeWorldItems::SupplyGripMask()) | floorFocus);
    if (context != VRIPC::kInputOptic)
        NativeWeapon::Tick(player);
    NativeInventory::CaptureWeaponHud(player, WristHudVisible() && (active || NativeInventory::Active()));
    if (currentDisplay) {
        bool redraw = active && RemoveGripRows(currentDisplay);
        if (active && (flags & 1u)) {
            const bool opening = !latest.actions.valid;
            H2UIData::State before;
            if (H2UIData::Header(image, currentDisplay, reader, before) &&
                (opening || !H2UIData::Tail(currentDisplay, before, reader)))
                redraw = H2UIData::Extend(image, currentDisplay, reader, writer, opening) || redraw;
        } else
            redraw = H2UIData::Strip(image, currentDisplay, reader, writer) || redraw;
        if (redraw)
            reinterpret_cast<Method>(image +
                                     H2ExeProfile::Rva(0x15BF30))(reinterpret_cast<void*>(currentDisplay));
    }
    NativeUIIPC::Frame state;
    state.tick = GetTickCount();
    state.enabled = VRBridge::Ready();
    state.gameplay = active;
    if (state.enabled) {
        if (NativeWeapon::PhysicalReloadEnabled())
            state.enabled |= NativeUIIPC::PhysicalReload;
        if (allowGrip && (NativeGrip::IsFirearmOwned(player, 0) || NativeGrip::IsPistolOwned(player, 0)))
            state.enabled |= NativeUIIPC::LeftMagazineRelease;
    }
    if (state.enabled && context == VRIPC::kInputInventory && H2UIData::InventoryOpen(image, cui, reader))
        state.enabled |= NativeUIIPC::InventoryOpen;
    if ((state.enabled & NativeUIIPC::InventoryOpen) && NativeInventory::Active())
        state.enabled |= NativeUIIPC::InventoryCarousel;
    if (state.enabled && active &&
        (NativeWorldItems::BodyGripMask() ||
         (dragLayoutVerified && H2DragState::Active(image, player, reader, ResolveRef))))
        state.enabled |= NativeUIIPC::Dragging;
    const auto map = observedMap.load();
    const auto pickerTick = pickerOwnerTick.load();
    if (state.enabled && context == VRIPC::kInputMap && pickerTick && state.tick - pickerTick <= 100 &&
        H2UIData::MapPickerOpen(image, map, reader))
        state.enabled |= NativeUIIPC::FloorPicker;
    state.request = latest.request;
    state.requestSerial = latest.requestSerial;
    state.requestTick = latest.requestTick;
    int hp = 0;
    if (currentHud && Read(currentHud + 0x671, hp) && hp >= 0 && hp <= 100) {
        state.health = hp;
        state.vitalsValid = 1;
    }
    if (active && (flags & 1u))
        H2UIData::Capture(image, currentDisplay, reader, Widen, state.actions);
    const LONG command = InterlockedExchange(&shared->command, 0);
    const DWORD now = GetTickCount();
    if (command && active && (flags & 1u) && NativeUIIPC::ValidActions(state.actions) &&
        NativeUIIPC::FreshCommand(static_cast<DWORD>(shared->hostPid), static_cast<DWORD>(shared->hostTick),
                                  static_cast<DWORD>(shared->commandTick), now) &&
        state.actions.serial == static_cast<unsigned>(shared->actionPanelSerial) &&
        state.actions.selected == static_cast<unsigned>(shared->actionPanelSelected)) {
        const int direction = NativeUIIPC::ActionDirection(static_cast<NativeUIIPC::Command>(command));
        const bool hasRow = direction < 0 ? state.actions.selected > 0
                                          : direction > 0 && state.actions.selected + 1 < state.actions.total;
        if (hasRow) {
            reinterpret_cast<Method>(image + H2ExeProfile::Rva(direction < 0 ? 0x15BED0 : 0x15BE70))(
                reinterpret_cast<void*>(currentDisplay));
            H2UIData::Capture(image, currentDisplay, reader, Widen, state.actions);
        }
    }
    if (command)
        InterlockedIncrement(&shared->commandAck);
    if (H2UIData::InventorySelected(currentDisplay, state.actions, reader))
        state.enabled |= NativeUIIPC::InventorySelected;
    latest = state;
    NativeUIIPC::Publish(shared, state);
}
Stats Snapshot() {
    return {mapUpdates.load(), controlReads.load(), axisOverrides.load(), buttonOverrides.load()};
}
} // namespace NativeUI
