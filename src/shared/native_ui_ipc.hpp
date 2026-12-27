#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cwchar>

// Independent small x86/x64 UI bridge. No changes to the stereo-frame ABI.
namespace NativeUIIPC {
constexpr std::uint32_t Magic = 0x49554348, Version = 4;
// Additional state bit in Frame.enabled; bit 0 remains VR readiness.
constexpr std::uint32_t FloorPicker = 0x100;
constexpr std::uint32_t Dragging = 0x200;
constexpr std::uint32_t InventoryOpen = 0x400;
constexpr std::uint32_t InventorySelected = 0x800;
constexpr std::uint32_t InventoryCarousel = 0x1000;
constexpr std::uint32_t LeftMagazineRelease = 0x2000;
constexpr std::uint32_t PhysicalReload = 0x4000;
// Retired passenger posture flags. Reserved for compatibility with older peers.
constexpr std::uint32_t TruckPassenger = 0x8000;
constexpr std::uint32_t TruckLocked = 0x10000;
constexpr unsigned ActionRows = 7, ActionCaptionLength = 160;
struct Actions {
    std::uint32_t valid = 0, open = 0, serial = 0, total = 0, selected = 0, first = 0, count = 0;
    wchar_t caption[ActionRows][ActionCaptionLength]{};
};
inline bool ValidActions(const Actions& a) {
    if (!a.valid || !a.open || !a.serial || !a.total || a.total > 128 || a.selected >= a.total || !a.count ||
        a.count > ActionRows || a.first + a.count > a.total || a.selected < a.first ||
        a.selected >= a.first + a.count)
        return false;
    for (unsigned i = 0; i < a.count; ++i)
        if (!a.caption[i][0] || !std::wmemchr(a.caption[i], 0, ActionCaptionLength))
            return false;
    return true;
}
enum class Command : std::uint32_t {
    None,
    Briefing,
    OpenBriefing,
    CloseBriefing,
    ActionPrevious,
    ActionNext,
    MenuUp,
    MenuDown,
    MenuLeft,
    MenuRight,
    MenuConfirm,
    MenuBack,
    MenuTabPrevious,
    MenuTabNext,
    BriefingUp = MenuUp,
    BriefingDown = MenuDown,
    BriefingLeft = MenuLeft,
    BriefingRight = MenuRight,
    BriefingSelect = MenuConfirm
};
inline int ActionDirection(Command command) {
    return command == Command::ActionPrevious ? -1 : command == Command::ActionNext ? 1 : 0;
}
constexpr unsigned BriefingNavigationCode(Command command) {
    switch (command) {
    case Command::BriefingUp:
        return 0x101;
    case Command::BriefingDown:
        return 0x100;
    case Command::BriefingLeft:
        return 0x102;
    case Command::BriefingRight:
        return 0x103;
    case Command::BriefingSelect:
        return 0x104;
    default:
        return 0;
    }
}
constexpr unsigned MenuNavigationCode(Command command) {
    if (const auto code = BriefingNavigationCode(command))
        return code;
    return command == Command::MenuBack          ? 0x105
           : command == Command::MenuTabPrevious ? 0x106
           : command == Command::MenuTabNext     ? 0x107
                                                 : 0;
}
inline bool FreshCommand(std::uint32_t host, std::uint32_t hostTick, std::uint32_t commandTick, DWORD now) {
    return host && hostTick && commandTick && now - hostTick <= 250 && now - commandTick <= 250;
}
enum class BriefingAction { Reject, Keep, Toggle };
inline BriefingAction DecideBriefing(Command command, bool gameplay, bool briefing) {
    if (!gameplay && !briefing)
        return BriefingAction::Reject;
    if (command == Command::Briefing)
        return BriefingAction::Toggle; // Diagnostic/native toggle compatibility.
    if (command == Command::OpenBriefing)
        return briefing ? BriefingAction::Keep : BriefingAction::Toggle;
    if (command == Command::CloseBriefing)
        return briefing ? BriefingAction::Toggle : BriefingAction::Keep;
    return BriefingAction::Reject;
}
struct Ammunition {
    std::uint32_t valid = 0, reference = 0;
    std::int32_t magazine = 0, reserve = -1;
};
inline bool ValidAmmo(const Ammunition& a) {
    return a.valid && a.reference && a.magazine >= 0 && a.magazine <= 1000000 && a.reserve >= -1 &&
           a.reserve <= 1000000;
}
enum class PanelRequest : std::uint32_t { None, Map, Briefing, Inventory };
struct Frame {
    std::uint32_t tick = 0, enabled = 0, gameplay = 0, briefing = 0, vitalsValid = 0;
    std::int32_t health = 0;
    float alarm = 0;
    Actions actions{};
    Ammunition ammo[2]{};
    std::uint32_t request = 0, requestSerial = 0, requestTick = 0;
};
struct Shared {
    std::uint32_t magic = Magic, version = Version, bytes = sizeof(Shared), gamePid = 0;
    volatile LONG sequence = 0;
    Frame frame{};
    volatile LONG hostPid = 0, hostTick = 0, panelTick = 0;
    volatile LONG actionPanelTick = 0, actionPanelSerial = 0, actionPanelSelected = 0;
    volatile LONG command = 0, commandTick = 0, commandAck = 0;
    volatile LONG controlSequence = 0, controlTick = 0, leftX = 0, leftY = 0, rightX = 0, rightY = 0,
                  buttons = 0;
};
enum ControlBits : unsigned {
    ZoomIn = 1,
    ZoomOut = 2,
    Select = 4,
    Legend = 8,
    Back = 16,
    FloorMenu = 32,
    PreviewInventory = 64,
    WristInventory = 128,
    WristHud = 256,
    OpticForward = 512,
    OpticBack = 1024,
    OpticLeft = 2048,
    OpticRight = 4096,
    OpticRun = 8192
};
static_assert(sizeof(Actions) == 2268 && sizeof(Frame) == 2340 && sizeof(Shared) == 2424,
              "Native UI wire layout");
inline bool Compatible(const Shared* s, DWORD pid) {
    return s && s->magic == Magic && s->version == Version && s->bytes == sizeof(Shared) && s->gamePid == pid;
}
inline void Name(wchar_t* out, std::size_t count, DWORD pid) {
    swprintf(out, count, L"Local\\Hitman2VR-UI-%lu", pid);
}
inline void Publish(Shared* s, const Frame& f) {
    InterlockedIncrement(&s->sequence);
    MemoryBarrier();
    s->frame = f;
    MemoryBarrier();
    InterlockedIncrement(&s->sequence);
}
inline bool Read(const Shared* s, Frame& f) {
    if (!s || s->magic != Magic || s->version != Version || s->bytes != sizeof(Shared))
        return false;
    for (unsigned retry = 0; retry < 3; ++retry) {
        const LONG before = InterlockedCompareExchange(const_cast<volatile LONG*>(&s->sequence), 0, 0);
        if (before & 1)
            continue;
        MemoryBarrier();
        const auto copy = s->frame;
        MemoryBarrier();
        if (before == InterlockedCompareExchange(const_cast<volatile LONG*>(&s->sequence), 0, 0)) {
            f = copy;
            return true;
        }
    }
    return false;
}
inline bool Fresh(const Frame& f, DWORD now) {
    return f.tick && now - f.tick <= 250 && f.enabled;
}
} // namespace NativeUIIPC
