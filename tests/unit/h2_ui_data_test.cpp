#include "game/ui/h2_ui_data.hpp"
#include "game/player/h2_view_policy.hpp"
#include "shared/controller_input.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
namespace {
unsigned checks = 0;
void Check(bool ok, const char* message) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
constexpr std::uintptr_t image = 0x400000, display = 0x10000;
struct Memory {
    unsigned char bytes[0x2800]{};
    template <class T> bool Read(std::uintptr_t at, T& v) {
        if (at < display || at - display + sizeof v > sizeof bytes)
            return false;
        std::memcpy(&v, bytes + at - display, sizeof v);
        return true;
    }
    template <class T> bool Write(std::uintptr_t at, const T& v) {
        if (at < display || at - display + sizeof v > sizeof bytes)
            return false;
        std::memcpy(bytes + at - display, &v, sizeof v);
        return true;
    }
};
void ActionLifecycle() {
    Memory mem;
    auto read = [&](auto at, auto& v) { return mem.Read(at, v); };
    auto write = [&](auto at, const auto& v) { return mem.Write(at, v); };
    mem.Write(display, std::uint32_t(image + H2UIData::Vtable));
    mem.Write(display + H2UIData::Count, std::uint32_t(2));
    H2UIData::Entry native, cancel;
    native.command = 47;
    cancel.command = 48;
    std::strcpy(native.caption, "Pick lock");
    std::strcpy(cancel.caption, "Take disguise");
    mem.Write(display + H2UIData::Entries, native);
    mem.Write(display + H2UIData::Entries + sizeof native, cancel);
    const auto original = mem;
    mem.Write(display + H2UIData::Selected, std::uint32_t(1));
    Check(H2UIData::Extend(image, display, read, write, true), "opens the extended list on the main action");
    H2UIData::State state;
    Check(H2UIData::Header(image, display, read, state) && state.count == 6,
          "four appended entries fit real H2 count");
    Check(state.selected == 1,
          "the first contextual action starts selected even with a prior native selection");
    mem.Write(display + H2UIData::ActionSlots, std::uint32_t{3});
    auto viewport = [&](std::uint32_t selected, std::uint32_t first, std::uint32_t expectedFirst,
                        std::uint32_t expectedRow) {
        mem.Write(display + H2UIData::Selected, selected);
        mem.Write(display + H2UIData::ActionFirst, first);
        mem.Write(display + H2UIData::ActionWindow + 12, std::uint32_t{1});
        H2UIData::State live;
        std::array<std::uint32_t, 4> actual;
        return H2UIData::Header(image, display, read, live) &&
               H2UIData::KeepSelectedActionVisible(display, live, read, write) &&
               mem.Read(display + H2UIData::ActionWindow, actual) &&
               actual == std::array<std::uint32_t, 4>{expectedRow, expectedFirst, selected, 0};
    };
    Check(viewport(0, 5, 0, 0), "first inventory row cannot reveal a wrapped briefing above it");
    Check(viewport(2, 0, 0, 2), "contextual navigation stays on the first page until it needs to scroll");
    Check(viewport(3, 0, 1, 2), "scrolling down makes room for the next action");
    Check(viewport(5, 5, 3, 2), "the briefing row ends the last page without wrapping to inventory");
    Check(viewport(2, 3, 2, 0), "scrolling up moves the page only when needed");
    Check(H2UIData::Extend(image, display, read, write, true) &&
              mem.Read(display + H2UIData::ActionFirst, state.selected) && state.selected == 0,
          "reopening a retained list restores inventory to the top of the viewport");
    Check(H2UIData::Extend(image, display, read, write) && H2UIData::Header(image, display, read, state) &&
              state.count == 6,
          "repeated frame cannot duplicate extensions");
    Check(!std::memcmp(original.bytes + H2UIData::Entries, mem.bytes + H2UIData::Entries + sizeof native,
                       2 * sizeof native),
          "all native entries preserved byte for byte");
    mem.Write(display + H2UIData::Selected, std::uint32_t(5));
    NativeUIIPC::Actions snapshot;
    auto convert = [](const char* source, wchar_t* out, unsigned n) {
        unsigned i = 0;
        for (; source[i] && i + 1 < n; ++i)
            out[i] = source[i];
        out[i] = 0;
        return i > 0;
    };
    Check(H2UIData::Capture(image, display, read, convert, snapshot) && NativeUIIPC::ValidActions(snapshot) &&
              snapshot.selected == 5,
          "exports actual selected briefing row and native captions");
    Check(!wcscmp(snapshot.caption[0], L"Inventory") && !wcscmp(snapshot.caption[1], L"Pick lock") &&
              !wcscmp(snapshot.caption[2], L"Take disguise") && !wcscmp(snapshot.caption[3], L"Cancel") &&
              !wcscmp(snapshot.caption[4], L"Map") && !wcscmp(snapshot.caption[5], L"Mission briefing"),
          "inventory is above contextual actions, with Cancel, Map and Briefing below them");
    Check(!H2UIData::InventorySelected(display, snapshot, read),
          "Briefing cannot open the inventory preview");
    mem.Write(display + H2UIData::Selected, std::uint32_t(0));
    Check(H2UIData::Capture(image, display, read, convert, snapshot) &&
              H2UIData::InventorySelected(display, snapshot, read),
          "the actual selected Inventory command enables preview");
    const auto serial = snapshot.serial;
    mem.Write(display + H2UIData::Selected, std::uint32_t(2));
    Check(H2UIData::Capture(image, display, read, convert, snapshot) && snapshot.serial == serial,
          "navigation does not invalidate list identity");
    Check(H2UIData::Strip(image, display, read, write) && H2UIData::Header(image, display, read, state) &&
              state.selected == 1 &&
              !std::memcmp(original.bytes + H2UIData::Entries, mem.bytes + H2UIData::Entries,
                           2 * sizeof native),
          "stripping the panel restores the native selection and bytes");
    Check(H2UIData::Extend(image, display, read, write) && H2UIData::Header(image, display, read, state) &&
              state.selected == 2,
          "a refresh preserves selection of the second native action");
    mem.Write(display + H2UIData::Selected, std::uint32_t(4));
    Check(H2UIData::Strip(image, display, read, write) && H2UIData::Header(image, display, read, state) &&
              state.count == 2 && state.selected == 0,
          "strip bounds virtual selection before native insertion/commit");
    Check(!H2UIData::Strip(image, display, read, write), "native-only list cannot be stripped");
    mem.Write(display + H2UIData::Count, std::uint32_t(0));
    mem.Write(display + H2UIData::Selected, std::uint32_t(29));
    Check(H2UIData::Extend(image, display, read, write) &&
              H2UIData::Capture(image, display, read, convert, snapshot) && snapshot.total == 4 &&
              snapshot.selected == 1,
          "an empty native list opens on Cancel, below Inventory");
    Check(H2UIData::Strip(image, display, read, write) && H2UIData::Header(image, display, read, state) &&
              state.count == 0,
          "synthetic Cancel removed with the two VR rows before native collection resumes");
    mem.Write(display + H2UIData::Selected, std::uint32_t(2));
    Check(H2UIData::Extend(image, display, read, write) &&
              H2UIData::Capture(image, display, read, convert, snapshot) && snapshot.selected == 1,
          "a stale index matching the Briefing row cannot activate it on release");
    Check(H2UIData::Strip(image, display, read, write), "empty list fixture can be restored again");
    mem.Write(display + H2UIData::Count, std::uint32_t(4));
    for (unsigned i = 0; i < 4; ++i) {
        native.command = 47 + i;
        mem.Write(display + H2UIData::Entries + i * sizeof native, native);
    }
    mem.Write(display + H2UIData::Selected, std::uint32_t(0));
    Check(H2UIData::Extend(image, display, read, write),
          "appends the four panel entries to a four-action list");
    mem.Write(display + H2UIData::Selected, std::uint32_t(7));
    Check(H2UIData::Capture(image, display, read, convert, snapshot) && snapshot.count == 7 &&
              snapshot.total == 8 && snapshot.first == 1 && !wcscmp(snapshot.caption[4], L"Cancel") &&
              !wcscmp(snapshot.caption[5], L"Map") && !wcscmp(snapshot.caption[6], L"Mission briefing"),
          "long action list scrolls to keep the selected inventory, map and briefing entries reachable");
    Check(H2UIData::Strip(image, display, read, write) && H2UIData::Header(image, display, read, state) &&
              state.count == 4,
          "body-list footer is removed without losing any of its four native actions");
    const auto removeDrag = [](const H2UIData::Entry& entry) { return entry.command == 48; };
    mem.Write(display + H2UIData::Selected, std::uint32_t(2));
    Check(H2UIData::RemoveActions(image, display, read, write, removeDrag) &&
              H2UIData::Header(image, display, read, state) && state.count == 3 && state.selected == 1,
          "an already populated list drops the drag row and keeps the selected contextual action");
    H2UIData::Entry kept;
    Check(read(display + H2UIData::Entries + sizeof kept, kept) && kept.command == 49 &&
              !H2UIData::RemoveActions(image, display, read, write, removeDrag),
          "filtering keeps native order and does not change the list again");
    mem.Write(display + H2UIData::Count, std::uint32_t(3));
    mem.Write(display + H2UIData::Selected, std::uint32_t(0));
    H2UIData::Entry legacy, map, briefing;
    legacy.command = H2UIData::InventoryId;
    map.command = H2UIData::MapId;
    briefing.command = H2UIData::BriefingId;
    mem.Write(display + H2UIData::Entries, legacy);
    mem.Write(display + H2UIData::Entries + sizeof legacy, map);
    mem.Write(display + H2UIData::Entries + 2 * sizeof legacy, briefing);
    Check(H2UIData::Strip(image, display, read, write) && H2UIData::Header(image, display, read, state) &&
              state.count == 0,
          "legacy three-row tail is removed safely");
    mem.Write(display + H2UIData::Count, std::uint32_t(127));
    const auto full = mem;
    Check(!H2UIData::Extend(image, display, read, write) && !std::memcmp(&mem, &full, sizeof mem),
          "capacity127 retains all native actions without writes");
    mem.Write(display + H2UIData::Count, std::uint32_t(129));
    Check(!H2UIData::Header(image, display, read, state), "corrupt capacity rejected");
    mem.Write(display, std::uint32_t(image + 0x325668));
    Check(!H2UIData::Header(image, display, read, state), "Contracts layout cannot be used on H2");
}
void CameraPolicy() {
    Check(!H2ViewPolicy::CutSequence(0) && H2ViewPolicy::CutSequence(1) && H2ViewPolicy::CutSequence(2) &&
              !H2ViewPolicy::CutSequence(0xffffffffu),
          "only bounded active native CutSequence counters select cinematic panels");
    Check(!H2ViewPolicy::InventoryPanel(1) && !H2ViewPolicy::InventoryPanel(8) &&
              !H2ViewPolicy::InventoryPanel(9),
          "native action list and quick holster stay separate from the inventory panel");
    Check(H2ViewPolicy::InventoryPanel(2) && H2ViewPolicy::InventoryPanel(4),
          "real native inventory panels still route their UI");
    Check(H2ViewPolicy::TrackedPlayerCamera(1) && H2ViewPolicy::TrackedPlayerCamera(3),
          "lockpick third-person camera retains tracked stereo");
    Check(!H2ViewPolicy::TrackedPlayerCamera(0) && !H2ViewPolicy::TrackedPlayerCamera(2),
          "unverified camera modes not overwritten");
    Check(H2ViewPolicy::AnimatedCamera(1, true) && H2ViewPolicy::AnimatedCamera(3, false) &&
              !H2ViewPolicy::AnimatedCamera(1, false),
          "authored action heading isolated from ordinary body follow");
}
void MapFloors() {
    constexpr std::uintptr_t map = 0x10000, table = image + H2UIData::MapVtable;
    std::uint32_t actualTable = table, method = image + H2UIData::MapCommand;
    std::uint8_t flags = 0;
    auto read = [&](std::uintptr_t at, auto& out) {
        if (at == map && sizeof(out) == sizeof(actualTable)) {
            std::memcpy(&out, &actualTable, sizeof actualTable);
            return true;
        }
        if (at == table + 0x8C && sizeof(out) == sizeof(method)) {
            std::memcpy(&out, &method, sizeof method);
            return true;
        }
        if (at == map + H2UIData::MapFlags && sizeof(out) == sizeof(flags)) {
            std::memcpy(&out, &flags, sizeof flags);
            return true;
        }
        return false;
    };
    Check(H2UIData::CanOpenMapFloors(image, map, read), "exact H2 map and closed native floor list accepted");
    flags = 1;
    Check(!H2UIData::CanOpenMapFloors(image, map, read), "already open floor picker cannot be reopened");
    flags = 0;
    actualTable++;
    Check(!H2UIData::CanOpenMapFloors(image, map, read), "unexpected map vtable rejected");
    actualTable = table;
    method++;
    Check(!H2UIData::CanOpenMapFloors(image, map, read), "unexpected native floor method rejected");
    method = image + H2UIData::MapCommand;
    Check(!H2UIData::CanOpenMapFloors(image, 0, read), "missing map rejected");
    H2UIData::NeutralPressEdge edge;
    Check(!edge.Update(true, true), "held button on entry cannot open picker");
    Check(!edge.Update(true, false) && edge.Update(true, true), "neutral then Y opens picker once");
    Check(!edge.Update(true, true), "held Y never repeats");
    edge.Reset();
    Check(!edge.Update(true, true), "stale transport requires neutral before fresh input");
    Check(!edge.Update(true, false) && edge.Update(true, true), "fresh neutral rearms after stale transport");
    Check(!edge.Update(false, false) && !edge.Update(true, true), "leaving map revokes the old press");
}
void InventoryAxes() {
    Check(H2UIData::InventoryDirection(0, 0, 1, 0, 0, true) == 2 &&
              H2UIData::InventoryDirection(0, 0, -1, 0, 0, true) == -2 &&
              H2UIData::InventoryDirection(-1, 0, 0, 0, 0, true) == -2,
          "either stick can rotate the carousel in the same direction");
    Check(H2UIData::InventoryRingIndex(0, -1, 6) == 5 && H2UIData::InventoryRingIndex(5, 1, 6) == 0 &&
              H2UIData::InventoryRingIndex(2, 1, 6) == 3 && H2UIData::InventoryRingIndex(0, 1, 0) == 0,
          "one selection wraps in both directions");
    Check(H2UIData::InventoryDirection(0, 1, 0, 0, 0) == 2, "left stick moves inventory up");
    Check(H2UIData::InventoryDirection(0, 0, 0, -1, 0) == -2, "right stick moves inventory down");
    Check(H2UIData::InventoryDirection(0, 0, .61f, 0, 0, true) == 0 &&
              H2UIData::InventoryDirection(0, 0, .62f, 0, 0, true) == 2 &&
              H2UIData::InventoryDirection(0, 0, .35f, 0, 2, true) == 2 &&
              H2UIData::InventoryDirection(0, 0, .33f, 0, 2, true) == 0,
          "carousel scroll engagement and release follow the wrist wheel dead zones");
    Check(H2UIData::InventoryDirection(0, 1, 0, 1, 0, true) == 0,
          "vertical movements do not change the wrist wheel selection");
    Check(H2UIData::InventoryDirection(-1, 0, 0, .5f, 0) == -1, "stronger left stick selects category");
    Check(H2UIData::InventoryDirection(0, .3f, 1, 0, 0) == 1, "stronger right stick selects category");
    Check(H2UIData::InventoryDirection(0, .19f, 0, 0, 2) == 0 &&
              H2UIData::InventoryDirection(0, .21f, 0, 0, 2) == 2,
          "selection threshold has a neutral band and repeat hysteresis");
    for (unsigned side = 0; side < 2; ++side) {
        H2UIData::InventoryRawGate gate;
        H2UIData::InventoryRawSample input;
        input.valid[side] = true;
        gate.Update(0x20000, input);
        for (int sign : {1, -1}) {
            input.stick[side][1] = static_cast<float>(sign);
            const auto raw = gate.Update(0x20000, input);
            const int step = H2UIData::InventoryDirection(raw.x, raw.y, raw.rx, raw.ry, 0);
            const unsigned expected = sign > 0 ? 0xC8E : 0xC92, opposite = sign > 0 ? 0xC92 : 0xC8E;
            Check(H2UIData::InventoryHandle(expected, step, true) &&
                      !H2UIData::InventoryHandle(opposite, step, true),
                  "both sticks drive the intended native inventory scroll branch");
            Check(!H2UIData::InventoryHandle(0xC86, step, true) &&
                      !H2UIData::InventoryHandle(0xC8A, step, true),
                  "native arrow aliases do not cause duplicate scrolling");
            input.stick[side][1] = 0;
            gate.Update(0x20000, input);
        }
    }
    Check(H2UIData::InventoryHandle(0xC96, 1, false) && H2UIData::InventoryHandle(0xC96, -1, false) &&
              !H2UIData::InventoryHandle(0xC96, 1, true) && !H2UIData::InventoryHandle(0xC96, 2, false),
          "horizontal native column fallback is unchanged and ignores vertical input");
    H2UIData::NeutralPressEdge equip;
    Check(!H2UIData::InventoryEquip(equip, true, false, 0), "held equip cannot fire on inventory entry");
    Check(!H2UIData::InventoryEquip(equip, false, false, 0) &&
              H2UIData::InventoryEquip(equip, true, false, 0),
          "fresh equip activates the selected item once");
    Check(!H2UIData::InventoryEquip(equip, true, false, 0), "held equip does not repeat");
    H2UIData::InventoryEquip(equip, false, false, 0);
    Check(!H2UIData::InventoryEquip(equip, true, false, 2) &&
              !H2UIData::InventoryEquip(equip, true, false, 0),
          "simultaneous navigation and equip cannot select a newly scrolled item");
    H2UIData::InventoryEquip(equip, false, false, 0);
    Check(!H2UIData::InventoryEquip(equip, true, true, 0), "back takes precedence over equip");
}
void InventoryColumns() {
    constexpr std::uintptr_t cui = 0x20000;
    std::map<std::uintptr_t, unsigned char> bytes;
    auto put = [&](std::uintptr_t at, auto value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i)
            bytes[at + i] = p[i];
    };
    auto read = [&](std::uintptr_t at, auto& value) {
        auto* p = reinterpret_cast<unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i) {
            auto it = bytes.find(at + i);
            if (it == bytes.end())
                return false;
            p[i] = it->second;
        }
        return true;
    };
    put(cui, std::uint32_t(image + 0x25AB00));
    put(cui + 0xBFC, std::uint32_t(71));
    put(cui + 0xC04, std::uint32_t(72));
    put(cui + 0xC00, std::uint32_t(3));
    put(cui + 0xC08, std::uint32_t(2));
    put(cui + 0xBF8, std::uint32_t(72));
    put(cui + 0xD69, std::uint8_t(4));
    Check(H2UIData::SwitchInventoryColumn(image, cui, -1, read),
          "left selects the real Items column from Weapons");
    Check(!H2UIData::SwitchInventoryColumn(image, cui, 1, read),
          "holding right in Weapons cannot toggle back into Items");
    put(cui + 0xBF8, std::uint32_t(71));
    put(cui + 0xD69, std::uint8_t(2));
    Check(!H2UIData::SwitchInventoryColumn(image, cui, -1, read),
          "holding left in Items cannot bounce back into Weapons");
    Check(H2UIData::SwitchInventoryColumn(image, cui, 1, read),
          "right selects the real Weapons column from Items");
    Check(!H2UIData::SwitchInventoryColumn(image, cui, 2, read) &&
              !H2UIData::SwitchInventoryColumn(image, cui, 0, read),
          "vertical navigation and neutral never change columns");
    put(cui + 0xD69, std::uint8_t(6));
    Check(!H2UIData::SwitchInventoryColumn(image, cui, 1, read),
          "ambiguous native inventory state cannot toggle");
    put(cui + 0xD69, std::uint8_t(2));
    put(cui + 0xC08, std::uint32_t(0));
    Check(!H2UIData::SwitchInventoryColumn(image, cui, 1, read),
          "an empty target column remains inaccessible as in the native game");
    put(cui + 0xC08, std::uint32_t(2));
    put(cui + 0xBF8, std::uint32_t(73));
    Check(!H2UIData::SwitchInventoryColumn(image, cui, 1, read),
          "unrelated focus rejects the native transition");
    put(cui + 0xBF8, std::uint32_t(71));
    put(cui, std::uint32_t(image + 0x25AB01));
    Check(!H2UIData::SwitchInventoryColumn(image, cui, 1, read), "unverified CUI cannot select another list");
}
void InventoryIngress() {
    constexpr std::uintptr_t cui = 0x20000;
    std::map<std::uintptr_t, unsigned char> bytes;
    auto put = [&](std::uintptr_t at, auto value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i)
            bytes[at + i] = p[i];
    };
    auto read = [&](std::uintptr_t at, auto& value) {
        auto* p = reinterpret_cast<unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i) {
            auto it = bytes.find(at + i);
            if (it == bytes.end())
                return false;
            p[i] = it->second;
        }
        return true;
    };
    put(cui, std::uint32_t(image + 0x25AB00));
    put(cui + 0xBFC, std::uint32_t(71));
    put(cui + 0xC04, std::uint32_t(72));
    put(cui + 0xC00, std::uint32_t(3));
    put(cui + 0xC08, std::uint32_t(2));
    put(cui + 0xBF8, std::uint32_t(72));
    put(cui + 0xD69, std::uint8_t(4));
    const bool panel = H2UIData::InventoryOpen(image, cui, read);
    Check(panel && H2UIData::InventoryContext(false, false, panel),
          "native inventory remains active even when its own game pause is set");
    Check(!H2UIData::InventoryContext(true, false, panel) && !H2UIData::InventoryContext(false, true, panel),
          "loading and confirmed death preempt inventory");
    NativeUIIPC::Shared transport;
    NativeUIIPC::Frame published, received;
    published.tick = 90;
    published.enabled = 1 | NativeUIIPC::InventoryOpen;
    NativeUIIPC::Publish(&transport, published);
    Check(NativeUIIPC::Read(&transport, received) && NativeUIIPC::Fresh(received, 100) &&
              ControllerInput::VerifiedInventory(ControllerInput::Context::Menu,
                                                 (received.enabled & NativeUIIPC::InventoryOpen) != 0) ==
                  ControllerInput::Context::Inventory,
          "fresh validated inventory IPC redirects the host from generic menu to Inventory");
    Check(ControllerInput::VerifiedInventory(ControllerInput::Context::Suspended, true) ==
                  ControllerInput::Context::Suspended &&
              ControllerInput::VerifiedInventory(ControllerInput::Context::Menu, false) ==
                  ControllerInput::Context::Menu,
          "loading and unverified or stale panel cannot claim host inventory controls");
    H2UIData::InventoryRawGate gate;
    H2UIData::InventoryRawSample sample;
    sample.valid[0] = sample.valid[1] = true;
    sample.stick[0][0] = -1;
    sample.buttons[1] = 1;
    auto raw = gate.Update(cui, sample);
    Check(raw.x == 0 && !raw.held, "held stick and select cannot activate upon entry");
    sample.stick[0][0] = 0;
    sample.buttons[1] = 0;
    gate.Update(cui, sample);
    sample.stick[0][0] = -1;
    raw = gate.Update(cui, sample);
    ControllerInput::RepeatingDirection repeat;
    const int step = H2UIData::InventoryDirection(raw.x, raw.y, raw.rx, raw.ry, 0);
    unsigned invocations = 0;
    if (repeat.Event(step, 100) && H2UIData::SwitchInventoryColumn(image, cui, step, read)) {
        ++invocations;
        put(cui + 0xBF8, std::uint32_t(71));
        put(cui + 0xD69, std::uint8_t(2));
    }
    Check(step == -1 && invocations == 1 && H2UIData::InventoryOpen(image, cui, read),
          "neutral then left routes through input to native Items consumer");
    if (repeat.Event(step, 600) && H2UIData::SwitchInventoryColumn(image, cui, step, read))
        ++invocations;
    Check(invocations == 1, "held left cannot bounce the native list back to Weapons");
    sample.stick[0][0] = 0;
    gate.Update(cui, sample);
    repeat.Event(0, 610);
    sample.stick[0][0] = 1;
    raw = gate.Update(cui, sample);
    const int reverse = H2UIData::InventoryDirection(raw.x, raw.y, raw.rx, raw.ry, 0);
    Check(repeat.Event(reverse, 620) && H2UIData::SwitchInventoryColumn(image, cui, reverse, read),
          "right reaches the native Weapons consumer");
    sample.buttons[1] = 1;
    raw = gate.Update(cui, sample);
    Check(raw.held & NativeUIIPC::Select, "fresh A reaches selected-item control");
    sample.valid[0] = sample.valid[1] = false;
    gate.Update(cui, sample);
    sample.valid[0] = sample.valid[1] = true;
    sample.stick[0][0] = 1;
    raw = gate.Update(cui, sample);
    Check(raw.x == 0 && !(raw.held & NativeUIIPC::Select), "stale tracking requires neutral before rearming");
    sample.buttons[1] = 0;
    sample.grip[0] = sample.grip[1] = 1.f;
    Check(!(gate.Update(cui + 1, sample).held & NativeUIIPC::Select), "held grips cannot equip on entry");
    H2UIData::NeutralPressEdge equip;
    for (unsigned side = 0; side < 2; ++side) {
        sample.grip[side] = 0.f;
        const auto neutral = gate.Update(cui + 1, sample).held;
        Check(!H2UIData::InventoryEquip(equip, (neutral & NativeUIIPC::Select) != 0, false, 0),
              "grip neutral rearms native equip");
        sample.grip[side] = .8f;
        const auto pressed = gate.Update(cui + 1, sample).held;
        Check(H2UIData::InventoryEquip(equip, (pressed & NativeUIIPC::Select) != 0, false, 0),
              "either grip selects the current native item");
        sample.grip[side] = .45f;
        const auto held = gate.Update(cui + 1, sample).held;
        Check((held & NativeUIIPC::Select) && !H2UIData::InventoryEquip(equip, true, false, 0),
              "remaining above grip release does not equip again");
        sample.grip[side] = 0.f;
    }
    H2UIData::InventoryRawGate wristGrip;
    H2UIData::InventoryRawSample gripSample;
    gripSample.valid[0] = gripSample.valid[1] = true;
    wristGrip.Update(cui, gripSample, 1000);
    Check(!wristGrip.Update(cui, {}, 1020).gripMask, "a missing frame cannot take or release an item");
    gripSample.grip[1] = .85f;
    Check(wristGrip.Update(cui, gripSample, 1040).gripMask == 2,
          "right grip still selects after a brief tracking gap");
    Check(!wristGrip.Update(cui, {}, 1250).gripMask && !wristGrip.Update(cui, gripSample, 1280).gripMask,
          "a longer tracking gap requires neutral before either wrist grip can select");
    H2UIData::WristInventoryInput wrist;
    constexpr unsigned select = NativeUIIPC::Select, back = NativeUIIPC::Back;
    wrist.Update(cui, false);
    Check(wrist.FilterHeld(cui, select, 1) == select, "flat inventory keeps grip confirmation");
    wrist.Update(cui, true);
    Check(wrist.Owns(cui) && wrist.FilterHeld(cui, select | back, 1) == back,
          "wrist grip cannot equip a stock row while its preview is still attaching");
    wrist.Update(cui, false);
    Check(wrist.Owns(cui) && wrist.FilterHeld(cui, select, 2) == 0 &&
              wrist.FilterHeld(cui, select, 0) == select,
          "pending wrist panel close still consumes either grip and preserves explicit confirm");
    wrist.Update(0, false);
    wrist.Update(cui, false);
    Check(!wrist.Owns(cui) && wrist.FilterHeld(cui, select, 2) == select,
          "stock grip confirmation resumes when the same panel reopens flat");
    wrist.Update(cui, true);
    wrist.Update(cui + 1, false);
    Check(!wrist.Owns(cui) && !wrist.Owns(cui + 1), "wrist input cannot leak into a replacement panel");
    put(cui + 0xBF8, std::uint32_t(73));
    Check(!H2UIData::InventoryOpen(image, cui, read), "unrelated native focus cannot claim inventory");
}
void FullActionList() {
    Memory mem;
    constexpr unsigned count = 13;
    mem.Write(display, std::uint32_t(image + H2UIData::Vtable));
    mem.Write(display + H2UIData::Count, std::uint32_t(count));
    mem.Write(display + H2UIData::Selected, std::uint32_t(count - 2));
    for (unsigned n = 0; n < count; ++n) {
        H2UIData::Entry row;
        row.command = 40 + n;
        std::snprintf(row.caption, sizeof row.caption, "Action %u", n + 1);
        mem.Write(display + H2UIData::Entries + n * sizeof row, row);
    }
    auto read = [&](auto at, auto& v) { return mem.Read(at, v); };
    H2UIData::ActionList list;
    Check(H2UIData::ReadActionList(image, display, read, list) && list.state.count == count &&
              list.state.selected == count - 2 && !std::strcmp(list.entries.front().caption, "Action 1") &&
              !std::strcmp(list.entries[count - 1].caption, "Action 13"),
          "wrist rendering sees every native entry beyond the fixed viewport and host wire window");
}
void PickerOwnership() {
    constexpr std::uintptr_t map = 0x20000, manager = 0x30000, focus = 0x40000, geometry = 0x50000,
                             block = 0x60000;
    std::map<std::uintptr_t, unsigned char> bytes;
    auto put = [&](std::uintptr_t at, auto value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i)
            bytes[at + i] = p[i];
    };
    auto read = [&](std::uintptr_t at, auto& value) {
        auto* p = reinterpret_cast<unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i) {
            auto it = bytes.find(at + i);
            if (it == bytes.end())
                return false;
            p[i] = it->second;
        }
        return true;
    };
    auto resolve = [](std::uint32_t ref) -> std::uintptr_t { return ref == 73 ? focus : 0; };
    put(map, std::uint32_t(image + H2UIData::MapVtable));
    put(map + H2UIData::MapFlags, std::uint8_t(1));
    put(manager, std::uint32_t(image + H2UIData::WindowsVtable));
    put(manager + 0x64, std::uint32_t(focus));
    put(focus + 0x5C, std::uint32_t(manager));
    put(focus + 8, std::uint32_t(geometry));
    put(geometry + 0x3C, std::uint32_t(0));
    const auto rows = map + H2UIData::MapFloorRows;
    put(rows, std::uint32_t(image + H2UIData::FloorRowsVtable));
    put(rows + 4, std::uint32_t(block));
    put(rows + 0xC, std::uint32_t(32));
    put(rows + 0x14, std::uint32_t(1));
    put(rows + 0x18, std::uint32_t(1));
    put(block + 0x10, std::uint32_t(73));
    Check(H2UIData::MapPickerFocus(image, map, manager, read, resolve),
          "live picker focus must be one of the native floor controls");
    put(block + 0x10, std::uint32_t(74));
    Check(!H2UIData::MapPickerFocus(image, map, manager, read, resolve),
          "unrelated window focus is rejected");
    put(block + 0x10, std::uint32_t(73));
    put(geometry + 0x3C, std::uint32_t(0x800));
    Check(!H2UIData::MapPickerFocus(image, map, manager, read, resolve), "hidden focus is rejected");
    put(geometry + 0x3C, std::uint32_t(0));
    put(rows + 0x14, std::uint32_t(33));
    Check(!H2UIData::MapPickerFocus(image, map, manager, read, resolve),
          "oversized row collection is rejected");
    put(rows + 0x14, std::uint32_t(1));
    put(map + H2UIData::MapFlags, std::uint8_t(0));
    Check(!H2UIData::MapPickerFocus(image, map, manager, read, resolve), "closed picker cannot own input");
    H2UIData::PickerGate gate;
    auto v = gate.Update(map, manager, 0, 1, 0, 0, true, true);
    Check(!v.up && !v.select && !v.back, "held input on entry is blocked");
    gate.Update(map, manager, 0, 0, 0, 0, false, false);
    v = gate.Update(map, manager, 0, 0, 0, 1, false, false);
    Check(v.up && !v.select, "right stick drives native focus up");
    v = gate.Update(map, manager, 0, -1, 0, 0, true, false);
    Check(v.select && !v.down, "confirmation takes priority over navigation");
    v = gate.Update(map, manager, 0, 1, 0, 0, true, true);
    Check(v.back && !v.up && !v.select, "back takes priority over selection");
    gate.Reset();
    v = gate.Update(map, manager, 0, 1, 0, 0, true, false);
    Check(!v.up && !v.select, "stale lease requires fresh neutral");
}
} // namespace
int main() {
    ActionLifecycle();
    CameraPolicy();
    MapFloors();
    InventoryAxes();
    InventoryColumns();
    InventoryIngress();
    FullActionList();
    PickerOwnership();
    std::printf("H2 UI data/camera policy: %u checks passed.\n", checks);
}
