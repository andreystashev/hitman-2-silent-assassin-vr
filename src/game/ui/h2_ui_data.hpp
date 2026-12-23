#pragma once
#include "shared/h2_exe_profile.hpp"
#include "shared/native_ui_ipc.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>
namespace H2UIData {
// H2 SelectListDraw, independently derived from its constructor/vtable.
// Contracts ActionDisplay offsets cannot be used here.
constexpr std::uintptr_t Vtable = 0x25CE10, Count = 0x96, Entries = 0x9A, Selected = 0x26AA;
constexpr std::uintptr_t ActionWindow = 0x26A2, ActionFirst = 0x26A6, ActionSlots = 0x275A;
constexpr std::uint32_t MapId = 0x7F470001, BriefingId = 0x7F470002, CancelId = 0x7F470003,
                        InventoryId = 0x7F470004;
// H2's map method 0x1416B0 opens the real floor picker for command 1.
// Its bit 0 is set while the picker is open. Never reopen over a selection.
constexpr std::uintptr_t MapVtable = 0x25B0B0, MapCommand = 0x1416B0, MapFlags = 0x2EE;
constexpr std::uintptr_t WindowsVtable = 0x24FC00, MapFloorRows = 0xBA, FloorRowsVtable = 0x23B438;
template <class Read> bool MapPickerOpen(std::uintptr_t image, std::uintptr_t map, Read read) {
    std::uint32_t table = 0;
    std::uint8_t flags = 0;
    return image && map && read(map, table) && table == image + H2ExeProfile::Rva(MapVtable) &&
           read(map + MapFlags, flags) && (flags & 1u);
}
// The native floor-picker rows at map+BA are a ZREF array: constructor
// 0x13EF7E uses 32-entry blocks of one DWORD; indexed getter 0x1AE180 reads
// block+10+4*index. Never select through an unrelated window's focus.
template <class Read, class Resolve>
bool MapPickerFocus(std::uintptr_t image, std::uintptr_t map, std::uintptr_t manager, Read read,
                    Resolve resolve) {
    std::uint32_t table = 0, focus = 0, owner = 0, geometry = 0, flags = 0, block = 0, capacity = 0,
                  count = 0, stride = 0;
    const auto rows = map + MapFloorRows;
    if (!MapPickerOpen(image, map, read) || !read(manager, table) ||
        table != image + H2ExeProfile::Rva(WindowsVtable) || !read(manager + 0x64, focus) || !focus ||
        !read(focus + 0x5C, owner) || (owner && owner != manager) || !read(focus + 8, geometry) ||
        !geometry || !read(geometry + 0x3C, flags) || (flags & 0x800) || !read(rows, table) ||
        table != image + H2ExeProfile::Rva(FloorRowsVtable) || !read(rows + 4, block) || !block ||
        !read(rows + 0xC, capacity) || (capacity & 0x7FFFFFFFu) != 32 || !read(rows + 0x14, count) ||
        !count || count > 32 || !read(rows + 0x18, stride) || stride != 1)
        return false;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t reference = 0;
        if (!read(block + 0x10 + i * 4, reference))
            return false;
        if (reference && resolve(reference) == focus)
            return true;
    }
    return false;
}
template <class Read> bool CanOpenMapFloors(std::uintptr_t image, std::uintptr_t map, Read read) {
    std::uint32_t table = 0, method = 0;
    std::uint8_t flags = 0;
    return image && map && read(map, table) && table == image + H2ExeProfile::Rva(MapVtable) &&
           read(table + 0x8C, method) && method == image + H2ExeProfile::Rva(MapCommand) &&
           read(map + MapFlags, flags) && !(flags & 1u);
}
class NeutralPressEdge {
  public:
    bool Update(bool map, bool held) {
        if (!map) {
            Reset();
            return false;
        }
        if (!held) {
            ready_ = true;
            return false;
        }
        if (!ready_)
            return false;
        ready_ = false;
        return true;
    }
    void Reset() { ready_ = false; }

  private:
    bool ready_ = false;
};
struct PickerLevels {
    bool up = false, down = false, select = false, back = false;
};
class PickerGate {
  public:
    PickerLevels Update(std::uintptr_t map, std::uintptr_t manager, float lx, float ly, float rx, float ry,
                        bool select, bool back) {
        if (!map || !manager) {
            Reset();
            return {};
        }
        if (map != map_ || manager != manager_) {
            Reset();
            map_ = map;
            manager_ = manager;
        }
        if (std::hypot(lx, ly) < .2f && std::hypot(rx, ry) < .2f)
            axisReady_ = true;
        if (!select)
            selectReady_ = true;
        if (!back)
            backReady_ = true;
        if (back && backReady_)
            return {false, false, false, true};
        if (select && selectReady_)
            return {false, false, true, false};
        const float y = std::fabs(ly) >= std::fabs(ry) ? ly : ry;
        return {axisReady_ && y > .3f, axisReady_ && y < -.3f, false, false};
    }
    void Reset() {
        map_ = manager_ = 0;
        axisReady_ = selectReady_ = backReady_ = false;
    }

  private:
    std::uintptr_t map_ = 0, manager_ = 0;
    bool axisReady_ = false, selectReady_ = false, backReady_ = false;
};
inline bool InventoryEquip(NeutralPressEdge& edge, bool select, bool back, int step) {
    const bool pressed = edge.Update(true, select);
    return pressed && !back && !step;
}
inline int InventoryDirection(float x, float y, float rx, float ry, int current, bool carousel = false) {
    if (carousel) {
        const auto horizontal = [current](float x, float y) {
            const int direction = x > 0.f ? 2 : -2;
            return std::fabs(x) >= std::fabs(y) && std::fabs(x) >= (current == direction ? .34f : .62f)
                       ? direction
                       : 0;
        };
        const int right = horizontal(rx, ry);
        return right ? right : horizontal(x, y);
    }
    if (rx * rx + ry * ry > x * x + y * y) {
        x = rx;
        y = ry;
    }
    const bool vertical = std::fabs(y) >= std::fabs(x);
    const float magnitude = vertical ? std::fabs(y) : std::fabs(x);
    const int candidate = vertical ? (y > 0 ? 2 : -2) : (x > 0 ? 1 : -1);
    return magnitude >= .3f || (candidate == current && magnitude >= .2f) ? candidate : 0;
}
inline unsigned InventoryRingIndex(unsigned focus, int step, unsigned count) {
    if (!count)
        return 0;
    const int size = static_cast<int>(count);
    return static_cast<unsigned>((static_cast<int>(focus) + step % size + size) % size);
}
// Native CUI inventory branches at 1370C6 and 1372BF consume C92 and C8E.
// Positive controller Y is up; H2's visible scroll order requires the C8E
// branch for up and C92 for down. KeyArrow aliases stay suppressed.
constexpr bool InventoryHandle(unsigned offset, int step, bool columnVerified) {
    return (offset == 0xC8E && step == 2) || (offset == 0xC92 && step == -2) ||
           (!columnVerified && offset == 0xC96 && (step == 1 || step == -1));
}
// 13ABF0 selects exactly one native inventory list before pausing the
// engine. Validate the live CUI and selected list, not only the pause flag.
template <class Read> bool InventoryOpen(std::uintptr_t image, std::uintptr_t cui, Read read) {
    std::uint32_t table = 0, selected = 0, list = 0, count = 0;
    std::uint8_t flags = 0;
    if (!image || !cui || !read(cui, table) || table != image + H2ExeProfile::Rva(0x25AB00) ||
        !read(cui + 0xD69, flags) || !read(cui + 0xBF8, selected) || !selected)
        return false;
    const unsigned column = flags & 6u;
    if (column != 2u && column != 4u)
        return false;
    const auto offset = column == 2u ? 0xBFCu : 0xC04u;
    return read(cui + offset, list) && list == selected && read(cui + offset + 4, count) && count > 0 &&
           count <= 128;
}
constexpr bool InventoryContext(bool loading, bool dead, bool verifiedPanel) {
    return !loading && !dead && verifiedPanel;
}
class WristInventoryInput {
  public:
    void Update(std::uintptr_t panel, bool requested) {
        if (panel != panel_)
            panel_ = 0;
        if (requested)
            panel_ = panel;
    }
    bool Owns(std::uintptr_t panel) const { return panel && panel == panel_; }
    unsigned FilterHeld(std::uintptr_t panel, unsigned held, unsigned gripMask) const {
        return Owns(panel) && gripMask ? held & ~NativeUIIPC::Select : held;
    }

  private:
    std::uintptr_t panel_ = 0;
};
struct InventoryRawSample {
    bool valid[2]{};
    float stick[2][2]{}, grip[2]{};
    std::uint32_t buttons[2]{};
};
struct InventoryRawControls {
    float x = 0, y = 0, rx = 0, ry = 0;
    unsigned held = 0, gripMask = 0;
};
class InventoryRawGate {
  public:
    InventoryRawControls Update(std::uintptr_t panel, const InventoryRawSample& input,
                                std::uint32_t wristTick = 0) {
        if (!panel || (!wristTick && !input.valid[0] && !input.valid[1])) {
            Reset();
            return {};
        }
        if (panel_ != panel) {
            Reset();
            panel_ = panel;
        }
        InventoryRawControls out;
        for (unsigned side = 0; side < 2; ++side) {
            const float x = input.stick[side][0], y = input.stick[side][1];
            if (!input.valid[side]) {
                armed_[side] = false;
                if (!wristTick || !gripTick_[side] || wristTick - gripTick_[side] > 150)
                    gripArmed_[side] = gripHeld_[side] = false;
                continue;
            }
            gripTick_[side] = wristTick;
            const float grip = input.grip[side];
            if (!std::isfinite(grip) || grip < 0.f || grip > 1.01f)
                gripArmed_[side] = gripHeld_[side] = false;
            else if (grip <= .25f) {
                gripArmed_[side] = true;
                gripHeld_[side] = false;
            } else if (grip >= .65f && gripArmed_[side])
                gripHeld_[side] = true;
            if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 1.01f || std::fabs(y) > 1.01f) {
                armed_[side] = false;
                continue;
            }
            if (std::hypot(x, y) < .2f)
                armed_[side] = true;
            if (armed_[side]) {
                if (side == 0) {
                    out.x = x;
                    out.y = y;
                } else {
                    out.rx = x;
                    out.ry = y;
                }
            }
        }
        const bool select = input.valid[1] && (input.buttons[1] & 1u);
        const bool back =
            (input.valid[1] && (input.buttons[1] & 2u)) || (input.valid[0] && (input.buttons[0] & 0x100000u));
        if (!input.valid[0] && !input.valid[1])
            selectArmed_ = backArmed_ = false;
        else {
            if (!select)
                selectArmed_ = true;
            if (!back)
                backArmed_ = true;
        }
        out.gripMask =
            (input.valid[0] && gripHeld_[0] ? 1u : 0u) | (input.valid[1] && gripHeld_[1] ? 2u : 0u);
        if ((select && selectArmed_) || out.gripMask)
            out.held |= NativeUIIPC::Select;
        if (back && backArmed_)
            out.held |= NativeUIIPC::Back;
        return out;
    }
    void Reset() { *this = {}; }

  private:
    std::uintptr_t panel_ = 0;
    std::uint32_t gripTick_[2]{};
    bool armed_[2]{}, gripArmed_[2]{}, gripHeld_[2]{}, selectArmed_ = false, backArmed_ = false;
};
// H2's SelectRight/SelectLeft both TOGGLE the two lists (137399 -> 13AE70).
// Repeating that command while a stick is held bounces back to Weapons.
// Select a column instead: Items is the left BFC list (D69 bit 2), Weapons
// the right C04 list (bit 4). 13AAAD checks weapon kind1007D2 before adding
// to C04/C08; all non-ammo tools are added to BFC/C00.
template <class Read>
bool SwitchInventoryColumn(std::uintptr_t image, std::uintptr_t cui, int step, Read read) {
    if (step != -1 && step != 1)
        return false;
    std::uint32_t table = 0, items = 0, weapons = 0, itemCount = 0, weaponCount = 0, selected = 0;
    std::uint8_t flags = 0;
    if (!cui || !read(cui, table) || table != image + H2ExeProfile::Rva(0x25AB00) ||
        !read(cui + 0xD69, flags) || !read(cui + 0xBFC, items) || !items || !read(cui + 0xC04, weapons) ||
        !weapons || items == weapons || !read(cui + 0xC00, itemCount) || !itemCount || itemCount > 128 ||
        !read(cui + 0xC08, weaponCount) || !weaponCount || weaponCount > 128 || !read(cui + 0xBF8, selected))
        return false;
    const unsigned column = flags & 6u;
    return step < 0 ? (column == 4 && selected == weapons) : (column == 2 && selected == items);
}
struct Entry {
    std::uint32_t command = 0;
    char caption[64]{};
    std::uint32_t priority = 0;
};
static_assert(sizeof(Entry) == 72);
struct State {
    std::uint32_t count = 0, selected = 0;
};
template <class Read> bool Header(std::uintptr_t image, std::uintptr_t display, Read read, State& output) {
    std::uint32_t vt = 0;
    State s;
    if (!display || !read(display, vt) || vt != image + H2ExeProfile::Rva(Vtable) ||
        !read(display + Count, s.count) || s.count > 128 || !read(display + Selected, s.selected) ||
        (s.count && s.selected >= s.count))
        return false;
    output = s;
    return true;
}
inline bool Reserved(std::uint32_t id) {
    return id == MapId || id == BriefingId || id == CancelId || id == InventoryId;
}
template <class Read> bool Tail(std::uintptr_t display, State s, Read read) {
    Entry map, briefing;
    return s.count >= 2 && read(display + Entries + (s.count - 2) * sizeof(Entry), map) &&
           read(display + Entries + (s.count - 1) * sizeof(Entry), briefing) && map.command == MapId &&
           briefing.command == BriefingId;
}
template <class Read, class Write>
bool KeepSelectedActionVisible(std::uintptr_t display, State s, Read read, Write write) {
    struct Window {
        std::uint32_t selectedRow, first, selected, pendingStep;
    };
    static_assert(sizeof(Window) == 16);
    std::uint32_t slots = 0, first = 0;
    if (!s.count || s.selected >= s.count || !read(display + ActionSlots, slots) || !slots || slots > 5 ||
        !read(display + ActionFirst, first))
        return false;
    const auto rows = std::min(slots, s.count);
    const auto earliest = s.selected >= rows ? s.selected - rows + 1 : 0;
    const auto latest = std::min(s.selected, s.count - rows);
    first = std::clamp(first, earliest, latest);
    // Next/previous already updated the selection. Replace the pending
    // cyclic scroll with its bounded viewport before native text/arrow refresh.
    return write(display + ActionWindow, Window{s.selected - first, first, s.selected, 0});
}
template <class Read, class Write>
bool Strip(std::uintptr_t image, std::uintptr_t display, Read read, Write write) {
    State s;
    if (!Header(image, display, read, s) || !Tail(display, s, read))
        return false;
    Entry first, footer;
    if (s.count >= 4 && read(display + Entries, first) && first.command == InventoryId &&
        read(display + Entries + (s.count - 3) * sizeof(Entry), footer) && footer.command == CancelId) {
        const std::uint32_t count = s.count - 4;
        for (unsigned i = 0; i < count; ++i) {
            Entry native;
            if (!read(display + Entries + (i + 1) * sizeof(Entry), native) ||
                !write(display + Entries + i * sizeof(Entry), native))
                return false;
        }
        const std::uint32_t selected = s.selected > 0 && s.selected <= count ? s.selected - 1 : 0;
        return write(display + Selected, selected) && write(display + Count, count);
    }
    Entry legacy;
    const bool third = s.count >= 3 && read(display + Entries + (s.count - 3) * sizeof(Entry), legacy) &&
                       (legacy.command == InventoryId || legacy.command == CancelId);
    Entry cancel;
    const bool fourth = third && legacy.command == InventoryId && s.count >= 4 &&
                        read(display + Entries + (s.count - 4) * sizeof(Entry), cancel) &&
                        cancel.command == CancelId;
    const unsigned extra = fourth ? 4 : third ? 3 : 2;
    const std::uint32_t count = s.count - extra, selected = s.selected < count ? s.selected : 0;
    return write(display + Selected, selected) && write(display + Count, count);
}
template <class Read, class Write, class Skip>
bool RemoveActions(std::uintptr_t image, std::uintptr_t display, Read read, Write write, Skip skip) {
    State state;
    if (!Header(image, display, read, state) || !state.count)
        return false;
    std::array<Entry, 128> rows{};
    if (!read(display + Entries, rows))
        return false;
    unsigned count = 0, selected = 0;
    for (unsigned i = 0; i < state.count; ++i) {
        if (i == state.selected)
            selected = count;
        if (!skip(rows[i]))
            rows[count++] = rows[i];
    }
    if (count == state.count)
        return false;
    for (unsigned i = 0; i < count; ++i)
        if (!write(display + Entries + i * sizeof(Entry), rows[i]))
            return false;
    const std::uint32_t index = count ? std::min(selected, count - 1) : 0;
    return write(display + Selected, index) && write(display + Count, std::uint32_t{count});
}
template <class Read, class Write>
bool Extend(std::uintptr_t image, std::uintptr_t display, Read read, Write write,
            bool resetSelection = false) {
    State s;
    if (!Header(image, display, read, s))
        return false;
    if (Tail(display, s, read))
        return !resetSelection || (write(display + ActionFirst, std::uint32_t{0}) &&
                                   write(display + Selected, std::uint32_t{1}));
    if (s.count > 124)
        return false;
    // H2 draws increasing indices from top to bottom. Inventory sits above
    // the first contextual action, with navigation below that action group.
    Entry cancel, inventory, map, briefing;
    cancel.command = CancelId;
    inventory.command = InventoryId;
    map.command = MapId;
    briefing.command = BriefingId;
    std::strcpy(cancel.caption, "Cancel");
    std::strcpy(inventory.caption, "Inventory");
    std::strcpy(map.caption, "Map");
    std::strcpy(briefing.caption, "Mission briefing");
    for (unsigned i = s.count; i > 0; --i) {
        Entry native;
        if (!read(display + Entries + (i - 1) * sizeof(Entry), native) ||
            !write(display + Entries + i * sizeof(Entry), native))
            return false;
    }
    const std::uint32_t selected = resetSelection || !s.count ? 1 : s.selected + 1;
    const std::uint32_t count = s.count + 4;
    return write(display + Entries, inventory) &&
           write(display + Entries + (s.count + 1) * sizeof(Entry), cancel) &&
           write(display + Entries + (s.count + 2) * sizeof(Entry), map) &&
           write(display + Entries + (s.count + 3) * sizeof(Entry), briefing) &&
           (!resetSelection || write(display + ActionFirst, std::uint32_t{0})) &&
           write(display + Selected, selected) && write(display + Count, count);
}
template <class Read>
bool InventorySelected(std::uintptr_t display, const NativeUIIPC::Actions& state, Read read) {
    Entry entry;
    return NativeUIIPC::ValidActions(state) &&
           read(display + Entries + state.selected * sizeof(Entry), entry) && entry.command == InventoryId;
}
struct ActionList {
    State state;
    std::uint32_t serial = 0;
    std::array<Entry, 128> entries;
};
template <class Read>
bool ReadActionList(std::uintptr_t image, std::uintptr_t display, Read read, ActionList& list) {
    State s, after;
    if (!Header(image, display, read, s) || !s.count || !read(display + Entries, list.entries))
        return false;
    std::uint32_t hash = (2166136261u ^ static_cast<std::uint32_t>(display)) * 16777619u;
    for (unsigned n = 0; n < s.count; ++n) {
        const auto& entry = list.entries[n];
        if (!entry.caption[0] || !std::memchr(entry.caption, 0, sizeof entry.caption))
            return false;
        hash = (hash ^ entry.command) * 16777619u;
        for (const char* c = entry.caption; *c; ++c)
            hash = (hash ^ static_cast<unsigned char>(*c)) * 16777619u;
    }
    if (!Header(image, display, read, after) || after.count != s.count || after.selected != s.selected)
        return false;
    list.state = s;
    list.serial = hash ? hash : 1;
    return true;
}
template <class Read, class Convert>
bool Capture(std::uintptr_t image, std::uintptr_t display, Read read, Convert convert,
             NativeUIIPC::Actions& output) {
    ActionList list;
    if (!ReadActionList(image, display, read, list))
        return false;
    const auto s = list.state;
    NativeUIIPC::Actions result;
    result.valid = result.open = 1;
    result.total = s.count;
    result.selected = s.selected;
    result.serial = list.serial;
    result.count = std::min(s.count, NativeUIIPC::ActionRows);
    result.first = s.selected >= result.count ? s.selected - result.count / 2 : 0;
    result.first = std::min(result.first, s.count - result.count);
    for (unsigned n = 0; n < result.count; ++n) {
        const auto& entry = list.entries[result.first + n];
        if (entry.command == CancelId)
            std::wcscpy(result.caption[n], L"Cancel");
        else if (entry.command == InventoryId)
            std::wcscpy(result.caption[n], L"Inventory");
        else if (entry.command == MapId)
            std::wcscpy(result.caption[n], L"Map");
        else if (entry.command == BriefingId)
            std::wcscpy(result.caption[n], L"Mission briefing");
        else if (!convert(entry.caption, result.caption[n], NativeUIIPC::ActionCaptionLength))
            return false;
    }
    if (!NativeUIIPC::ValidActions(result))
        return false;
    output = result;
    return true;
}
} // namespace H2UIData
