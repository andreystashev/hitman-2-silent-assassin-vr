#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <utility>
#include "MinHook.h"
#include "shared/h2_exe_profile.hpp"
#include "native_vr_settings.hpp"
#include "game/interaction/native_weapon.hpp"

namespace {
using NativeCamera::NativePanelDraw;
using NativeCameraMath::Vec3;
using Event = bool(__thiscall*)(void*, const void*);
using Dispatch = bool(__thiscall*)(void*, unsigned);
using WindowEvent = bool(__thiscall*)(void*, unsigned, unsigned, unsigned, void*);
using Rebuild = bool(__thiscall*)(void*);
using Release = void(__thiscall*)(void*);
using MenuManager = std::uintptr_t(__thiscall*)(void*);
using PlaySound = void(__thiscall*)(void*, unsigned);
using SetFocus = void(__thiscall*)(void*, std::uintptr_t);
Event originalEvent = nullptr;
WindowEvent originalWindowEvent = nullptr;
Dispatch stockCommand = nullptr;
Rebuild rebuild = nullptr;
Release release = nullptr;
std::uintptr_t image = 0, optionsTable = 0, fontDraw = 0, renderSystem = 0, focusMethod = 0;
std::wstring ini;
bool physicalReload = true, crosshair = false;
NativeCamera::Log logger = nullptr;
NativePanelDraw originalSprite = nullptr;

struct Caption {
    // Native ZText uses 0x128 bytes. Text and generated draw buffers below
    // belong to this copy. The source widget supplies only the font and style.
    alignas(4) std::array<unsigned char, 0x128> object{};
    std::array<std::uintptr_t, 0x260 / 4> table{};
    std::uintptr_t font = 0;
    std::array<char, 64> label{};
    bool focused = false, ready = false;
};
// Each label/style gets its own native allocation. RenderD3D queues references
// to these buffers until the end of the panel, including stereo capture.
enum class Label { Title, OptionsRow, Cancel, OnSight, OffSight, OnReload, OffReload, Back, Count };
// Frontend and pause options can use separate stock font instances.
std::array<std::array<Caption, 4>, static_cast<unsigned>(Label::Count)> captions;
std::uintptr_t renderResources = 0;
struct Options {
    std::uintptr_t owner = 0, group = 0, backButton = 0, previousButton = 0;
    Vec3 back{};
    float above = 0.f, pitch = 0.f;
    unsigned selection = 0;
    std::uint32_t normalColour = 0xff000000u, focusColour = 0xffffffffu;
    DWORD lastDraw = 0, lastInput = 0;
    unsigned lastKey = 0;
    bool open = false, extra = false, drawn = false;
    int hover = -1;
} options;
bool dispatchingDirection = false;

template <class T> bool Read(std::uintptr_t address, T& value) {
    SIZE_T bytes = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value,
                             sizeof(value), &bytes) &&
           bytes == sizeof(value);
}
template <class T, std::size_t N>
void Set(std::array<unsigned char, N>& buffer, unsigned at, const T& value) {
    std::memcpy(buffer.data() + at, &value, sizeof(value));
}
bool Named(std::uintptr_t object, const char* name) {
    std::uintptr_t address = 0;
    std::array<char, 64> text{};
    return Read(object + 4, address) && Read(address, text) && std::memchr(text.data(), 0, text.size()) &&
           lstrcmpiA(text.data(), name) == 0;
}
bool Class(std::uintptr_t object, unsigned id) {
    std::uintptr_t info = 0;
    if (!Read(object + 0xc, info))
        return false;
    for (unsigned depth = 0; depth < 20 && info; ++depth) {
        unsigned type = 0;
        if (!Read(info + 0x23, type))
            return false;
        if (type == id)
            return true;
        if (!Read(info + 0xc, info))
            return false;
    }
    return false;
}
bool StockOptions(std::uintptr_t owner, std::uintptr_t& group) {
    std::uintptr_t table = 0;
    return Read(owner, table) && table == optionsTable && Read(owner + 0x6e, group) && group;
}
void ClearSelection() {
    options.open = false;
    options.selection = 0;
    options.hover = -1;
    options.extra = false;
}
std::uintptr_t Manager() {
    std::uintptr_t method = 0;
    std::uintptr_t group = 0;
    if (!StockOptions(options.owner, group) || group != options.group || !Read(optionsTable + 0x84, method) ||
        method < image + H2ExeProfile::CodeBeginRva() || method >= image + H2ExeProfile::CodeEndRva())
        return 0;
    return reinterpret_cast<MenuManager>(method)(reinterpret_cast<void*>(options.owner));
}
std::uintptr_t FocusedButton() {
    std::uintptr_t focus = 0;
    const auto manager = Manager();
    return manager && Read(manager + 0x64, focus) ? focus : 0;
}
bool FocusButton(std::uintptr_t button) {
    const auto manager = Manager();
    std::uintptr_t table = 0, method = 0;
    if (!button || !Read(manager, table) || !Read(table + 0x2d0, method) ||
        method < image + H2ExeProfile::CodeBeginRva() || method >= image + H2ExeProfile::CodeEndRva())
        return false;
    if (FocusedButton() != button)
        reinterpret_cast<SetFocus>(method)(reinterpret_cast<void*>(manager), button);
    return FocusedButton() == button;
}
void Cue(unsigned offset) {
    std::uintptr_t buttonTable = 0, method = 0;
    unsigned cue = 0;
    if (!options.backButton || !Read(options.backButton, buttonTable) || !Read(buttonTable + 0x348, method) ||
        method != focusMethod || !Read(options.backButton + offset, cue) || !cue)
        return;
    reinterpret_cast<PlaySound>(method)(reinterpret_cast<void*>(options.backButton), cue);
}
void Open() {
    options.open = true;
    options.selection = 0;
    options.extra = false;
    options.hover = -1;
    if (logger)
        logger("H2 VR Settings opened.");
}
void Close() {
    ClearSelection();
    options.extra = true;
}
void Select(unsigned row) {
    const bool reload = row == 1;
    bool& value = reload ? physicalReload : crosshair;
    if (row == 2) {
        Close();
        return;
    }
    if (!WritePrivateProfileStringW(L"Weapons", reload ? L"PhysicalReload" : L"Crosshair",
                                    value ? L"0" : L"1", ini.c_str()))
        return;
    value = !value;
    if (reload)
        NativeWeapon::SetPhysicalReload(value);
    else
        NativeCamera::SetCrosshair(value);
}
struct NativeEvent {
    unsigned sender, type, arg, extra;
};

float MenuPitch() {
    return options.pitch > 0.f ? options.pitch : 24.f;
}
float FirstRow() {
    return options.above > 0.f ? options.above : options.back.y - 3.f * MenuPitch();
}
int Hover(Vec3 point) {
    const auto pitch = MenuPitch();
    if (point.x < options.back.x - 140.f || point.x > options.back.x + 200.f)
        return -1;
    const float start = options.open ? FirstRow() : options.back.y;
    const int row = static_cast<int>(std::floor((point.y - start + pitch * .48f) / pitch));
    return row >= 0 && row < (options.open ? 3 : 2) ? row : -1;
}
constexpr unsigned Down = 0x100, Up = 0x101, Left = 0x102, Right = 0x103, Confirm = 0x104, Cancel = 0x105;
unsigned MenuKey(unsigned code) {
    switch (code) {
    case VK_DOWN:
        return Down;
    case VK_UP:
        return Up;
    case VK_LEFT:
        return Left;
    case VK_RIGHT:
        return Right;
    case VK_RETURN:
    case VK_SPACE:
    case VK_LBUTTON:
        return Confirm;
    case VK_ESCAPE:
        return Cancel;
    default:
        return code;
    }
}
bool Input(unsigned code) {
    const auto key = MenuKey(code);
    if (key < Down || key > Cancel)
        return false;
    // The raw arrow arrives before the stock 0x100/0x101 binding. Only the
    // latter moves a stock button, so extend that same route at its boundary.
    if (code == VK_UP || code == VK_DOWN)
        return false;
    const auto now = GetTickCount();
    // H2 can deliver the raw key and the matching ZW binding in the
    // same update. Consume the second event even after Back closes the page.
    if (key == options.lastKey && now - options.lastInput < 110)
        return true;
    const auto handled = [&]() {
        options.lastKey = key;
        options.lastInput = now;
        return true;
    };
    if (options.open) {
        if (key == Cancel) {
            Close();
            return handled();
        }
        if (key == Up || key == Down) {
            options.selection = (options.selection + (key == Up ? 2u : 1u)) % 3u;
            Cue(0xac);
            return handled();
        }
        if (code != VK_LBUTTON || options.hover >= 0) {
            Cue(0xb0);
            Select(options.selection);
        }
        return handled();
    }
    if (options.extra) {
        if (key == Up || key == Down) {
            if (!FocusButton(key == Up ? options.previousButton : options.backButton))
                return false;
            options.extra = false;
            options.hover = -1;
            Cue(0xac);
            return handled();
        }
        if (key == Confirm) {
            Cue(0xb0);
            Open();
            return handled();
        }
    } else {
        const auto focused = FocusedButton();
        if ((key == Up && focused && focused == options.backButton) ||
            (key == Down && focused && focused == options.previousButton)) {
            if (!FocusButton(options.backButton))
                return false;
            options.extra = true;
            options.hover = -1;
            Cue(0xac);
            return handled();
        }
        if (key == Confirm && options.hover == 1) {
            Cue(0xb0);
            options.hover = -1;
            stockCommand(reinterpret_cast<void*>(options.owner), 0);
            return handled();
        }
        if (key == Up || key == Down)
            options.hover = -1;
    }
    return false;
}
bool OptionsFocus(std::uintptr_t manager) {
    return options.drawn && options.lastDraw && GetTickCount() - options.lastDraw < 120 &&
           manager == Manager();
}
bool __fastcall WindowEventHook(void* self, void*, unsigned type, unsigned arg, unsigned extra,
                                void* recipient) {
    if (!dispatchingDirection && OptionsFocus(reinterpret_cast<std::uintptr_t>(self))) {
        // H2 dispatches to the focused button before the Options window.
        // Take the extra row before the stock directional link wraps.
        if (type == 4 && Input(arg))
            return true;
        if (type == 4 && (arg == Up || arg == Down)) {
            // After moving native focus, the same dispatch can reach the
            // Options callback. It must not also move from that new row.
            dispatchingDirection = true;
            const bool result = originalWindowEvent(self, type, arg, extra, recipient);
            dispatchingDirection = false;
            return result;
        }
        if (type == 8 && ((options.open || options.extra) && arg >= Down && arg <= Cancel))
            return true;
    }
    return originalWindowEvent(self, type, arg, extra, recipient);
}
bool __fastcall EventHook(void* self, void*, const void* message) {
    const auto owner = reinterpret_cast<std::uintptr_t>(self);
    std::uintptr_t group = 0;
    if (!StockOptions(owner, group))
        return originalEvent(self, message);
    if (options.owner != owner || options.group != group) {
        options = {};
        options.owner = owner;
        options.group = group;
    }
    NativeEvent event{};
    if (!options.drawn || !Read(reinterpret_cast<std::uintptr_t>(message), event))
        return originalEvent(self, message);
    if (event.type == 2) {
        Vec3 cursor{};
        std::memcpy(&cursor.x, &event.arg, 4);
        std::memcpy(&cursor.y, &event.extra, 4);
        if (std::isfinite(cursor.x) && std::isfinite(cursor.y) && std::fabs(cursor.x) < 8192.f &&
            std::fabs(cursor.y) < 8192.f) {
            const auto hover = Hover(cursor);
            if (hover != options.hover) {
                if (hover >= 0 && (options.open || FocusedButton() == options.backButton))
                    Cue(0xac);
                options.hover = hover;
                if (options.open && hover >= 0)
                    options.selection = static_cast<unsigned>(hover);
                if (!options.open) {
                    options.extra = hover == 0;
                    if (hover >= 0)
                        FocusButton(options.backButton);
                }
            }
        }
    }
    if (event.type == 4 && !dispatchingDirection && Input(event.arg))
        return true;
    if (event.type == 1) {
        if (options.lastKey == Confirm && GetTickCount() - options.lastInput < 110)
            return true;
        if (options.open || options.extra || options.hover == 1)
            return Input(Confirm);
        ClearSelection();
    }
    return originalEvent(self, message);
}
void __fastcall NoGeometryUpdate(void*, void*) {
}
bool FontContext(std::uintptr_t widget, std::uintptr_t& font, std::uintptr_t& resources,
                 std::uintptr_t& table) {
    std::uintptr_t system = 0, render = 0, draw = 0, free = 0;
    return Read(widget, table) && Read(table + 0xdc, draw) && draw == fontDraw && Read(table + 0x214, free) &&
           free == reinterpret_cast<std::uintptr_t>(release) && Read(widget + 0x120, font) && font &&
           Read(renderSystem, system) && Read(system + 0x18a0, render) && Read(render + 0x18, resources) &&
           resources;
}
Caption* SetCaption(Label label, bool focused, std::uintptr_t widget, std::uint32_t colour,
                    const char* text) {
    std::uintptr_t font = 0, resources = 0, table = 0;
    if (!FontContext(widget, font, resources, table))
        return nullptr;
    if (resources != renderResources) {
        captions = {};
        renderResources = resources;
    }
    auto& pool = captions[static_cast<unsigned>(label)];
    Caption* available = nullptr;
    for (auto& candidate : pool) {
        if (candidate.ready) {
            if (candidate.font == font && candidate.focused == focused &&
                !std::strcmp(candidate.label.data(), text))
                return &candidate;
        } else if (!available)
            available = &candidate;
    }
    if (!available || std::strlen(text) >= available->label.size())
        return nullptr;
    auto& caption = *available;
    caption = {};
    std::memcpy(caption.label.data(), text, std::strlen(text) + 1);
    if (!Read(widget, caption.object) || !Read(table, caption.table))
        return nullptr;
    caption.table[0x20c / 4] = reinterpret_cast<std::uintptr_t>(&NoGeometryUpdate);
    Set(caption.object, 0, reinterpret_cast<std::uintptr_t>(caption.table.data()));
    for (unsigned at = 0x30; at <= 0x40; at += 4)
        Set(caption.object, at, std::uint32_t{0});
    Set(caption.object, 0x95, std::uint8_t{1});
    Set(caption.object, 0x96, std::uint8_t{0});
    Set(caption.object, 0x9c, reinterpret_cast<std::uintptr_t>(caption.label.data()));
    Set(caption.object, 0x18, colour);
    caption.font = font;
    caption.focused = focused;
    caption.ready = rebuild(caption.object.data());
    if (!caption.ready) {
        release(caption.object.data());
        caption = {};
        return nullptr;
    }
    return &caption;
}
bool FindOptionOwner(std::uintptr_t widget, std::uintptr_t& button) {
    std::uintptr_t root = 0, node = 0, rootGroup = 0;
    if (!StockOptions(options.owner, rootGroup) || rootGroup != options.group || !Read(rootGroup + 8, root) ||
        !Read(widget + 8, node))
        return 0;
    for (unsigned depth = 0; depth < 12 && node; ++depth) {
        if (node == root)
            return true;
        std::uintptr_t object = 0, parent = 0;
        if (!Read(node + 0x54, object) || !Read(node + 0x50, parent) || parent == node)
            return 0;
        if (!button && Class(object, 0x100033))
            button = object;
        node = parent;
    }
    return 0;
}
void __fastcall SpriteHook(void* object, void*, void* renderer, void* camera, const void* basis,
                           const void* position) {
    const auto widget = reinterpret_cast<std::uintptr_t>(object);
    std::uintptr_t button = 0;
    Vec3 at;
    if (options.drawn && GetTickCount() - options.lastDraw < 140 &&
        Read(reinterpret_cast<std::uintptr_t>(position), at) && NativeCameraMath::Finite(at) &&
        FindOptionOwner(widget, button)) {
        if (!button && (Named(widget, "Border") || Named(widget, "BackLight"))) {
            float halfHeight = 0.f;
            if (Read(widget + 0x48, halfHeight) && std::isfinite(halfHeight) && halfHeight > 0.f &&
                halfHeight < 350.f) {
                const float shift = MenuPitch() * (options.open ? -.5f : .5f);
                at.y += shift;
                NativeCamera::DrawMenuSprite(originalSprite, object, renderer, camera, basis, at,
                                             (halfHeight + shift) / halfHeight);
                return;
            }
        }
        if (button && button == options.backButton && Named(widget, "SelectionBar")) {
            if (options.open)
                at.y += FirstRow() + options.selection * MenuPitch() - options.back.y;
            else if (!options.extra)
                at.y += MenuPitch();
            originalSprite(object, renderer, camera, basis, &at);
            return;
        }
    }
    originalSprite(object, renderer, camera, basis, position);
}
bool Draw(NativePanelDraw draw, void* object, void* renderer, void* camera, const void* basis,
          const void* position) {
    if (!options.owner || !position)
        return false;
    // Read the actual caption and parent button. The same widget renderer is
    // used in missions, inventory, and every other frontend page.
    const auto widget = reinterpret_cast<std::uintptr_t>(object);
    std::uintptr_t text = 0, font = 0, resources = 0, table = 0;
    std::array<char, 64> stockLabel{};
    if (!FontContext(widget, font, resources, table))
        return false;
    std::uintptr_t button = 0;
    if (!FindOptionOwner(widget, button))
        return false;
    Vec3 at{};
    if (!Read(reinterpret_cast<std::uintptr_t>(position), at) || !NativeCameraMath::Finite(at))
        return false;
    const bool back = Named(button, "Back") || Named(button, "0Back") || Named(button, "3Back") ||
                      Named(button, "4Back") || Named(button, "Cancel");
    bool englishBack = false, englishTitle = false;
    if (Read(widget + 0x9c, text) && Read(text, stockLabel) &&
        std::memchr(stockLabel.data(), 0, stockLabel.size())) {
        englishBack = lstrcmpiA(stockLabel.data(), "Back") == 0;
        englishTitle = lstrcmpiA(stockLabel.data(), "Options") == 0;
    } else
        stockLabel = {};
    std::uint32_t stockColour = 0;
    if (!Read(widget + 0x18, stockColour))
        return false;
    const auto render = [&](Label slot, bool focused, const char* label, Vec3 place, std::uint32_t colour) {
        auto* caption = SetCaption(slot, focused, widget, colour, label);
        if (!caption)
            return false;
        std::uintptr_t geometry = 0;
        if (!Read(widget + 8, geometry))
            return false;
        Set(caption->object, 8, geometry);
        draw(caption->object.data(), renderer, camera, basis, &place);
        return true;
    };
    if (!button)
        return options.open && englishTitle && render(Label::Title, false, "VR Settings", at, stockColour);
    if (FocusedButton() == button)
        options.focusColour = stockColour;
    else
        options.normalColour = stockColour;
    if (!back && !englishBack) {
        if (at.y > 0.f && (!options.above || at.y < options.above))
            options.above = at.y;
        if (Named(button, "2Controls"))
            options.previousButton = button;
        const auto gap = options.back.y - at.y;
        if (gap >= 12.f && gap <= 55.f && (!options.pitch || gap < options.pitch))
            options.pitch = gap;
        return options.open;
    }
    options.back = at;
    options.backButton = button;
    options.lastDraw = GetTickCount();
    const auto colour = [&](bool focused) { return focused ? options.focusColour : options.normalColour; };
    if (!options.open) {
        auto cancel = at;
        cancel.y += MenuPitch();
        const bool drawn = render(Label::OptionsRow, options.extra, "VR Settings", at, colour(options.extra));
        if (drawn && !options.drawn && logger)
            logger("H2 VR Settings row using stock Options text.");
        options.drawn = drawn;
        if (!drawn)
            return false;
        if (options.extra && stockLabel[0] &&
            render(Label::Cancel, false, stockLabel.data(), cancel, options.normalColour))
            return true;
        draw(object, renderer, camera, basis, &cancel);
        return true;
    }
    Vec3 row = at;
    row.y = FirstRow();
    const bool sight =
        render(crosshair ? Label::OnSight : Label::OffSight, options.selection == 0,
               crosshair ? "Crosshair     On" : "Crosshair     Off", row, colour(options.selection == 0));
    row.y += MenuPitch();
    const bool reload = render(physicalReload ? Label::OnReload : Label::OffReload, options.selection == 1,
                               physicalReload ? "Physical reload     On" : "Physical reload     Off", row,
                               colour(options.selection == 1));
    row.y += MenuPitch();
    const bool exit =
        render(Label::Back, options.selection == 2, "Back", row, colour(options.selection == 2));
    return sight && reload && exit;
}
} // namespace

namespace NativeVRSettings {
void ResetRenderResources() {
    // The game owns the native resource pool across device reconstruction.
    // Captions from its previous allocation namespace cannot be drawn again.
    captions = {};
    renderResources = 0;
}

bool Install(std::wstring path, bool reload, bool sight, NativeCamera::Log log) {
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    logger = log;
    const bool steam = H2ExeProfile::IsSteam();
    optionsTable = image + (steam ? 0x25a1f0 : 0x25c248);
    fontDraw = image + H2ExeProfile::Rva(0xba910);
    renderSystem = image + H2ExeProfile::Rva(0x2a8c64);
    rebuild = reinterpret_cast<Rebuild>(image + (steam ? 0xb9950 : 0xbb3e0));
    release = reinterpret_cast<Release>(image + (steam ? 0xb8210 : 0xb9ca0));
    stockCommand = reinterpret_cast<Dispatch>(image + (steam ? 0x14daf0 : 0x14f2e0));
    const auto target = image + (steam ? 0x14a810 : 0x14c000);
    const auto buttonTable = image + (steam ? 0x24dfa8 : 0x250000);
    const auto windowEvent = image + (steam ? 0xbb770 : 0xbd200);
    const auto spriteDraw = image + (steam ? 0xbf570 : 0xc1050);
    Read(buttonTable + 0x348, focusMethod);
    const auto matches = [](std::uintptr_t address, const auto& expected) {
        std::remove_const_t<std::remove_reference_t<decltype(expected)>> bytes{};
        return Read(address, bytes) && std::memcmp(bytes, expected, sizeof expected) == 0;
    };
    constexpr unsigned char dispatchBytes[]{0x8b, 0x44, 0x24, 4, 0x83, 0xf8, 3, 0x56, 0x8b, 0xf1};
    constexpr unsigned char eventBytes[]{0x83, 0xec, 8,    0x53, 0x56, 0x57, 0x8b, 0x7c,
                                         0x24, 0x18, 0x8b, 0x47, 4,    0x83, 0xf8, 0x40};
    constexpr unsigned char textBytes[]{0xb8, 0x64, 0x9c, 0, 0, 0xe8};
    constexpr unsigned char spriteGog[]{0xe9, 0xbb, 0x98, 0xff, 0xff};
    constexpr unsigned char spriteSteam[]{0xe9, 0x0b, 0x99, 0xff, 0xff};
    std::uintptr_t method = 0;
    if (!Read(optionsTable + 0x8c, method) || method != reinterpret_cast<std::uintptr_t>(stockCommand) ||
        !matches(method, dispatchBytes) || !Read(optionsTable + 0x88, method) || method != target ||
        !matches(target, eventBytes) || !matches(reinterpret_cast<std::uintptr_t>(rebuild), textBytes))
        return false;
    ini = std::move(path);
    physicalReload = reload;
    crosshair = sight;
    if (MH_CreateHook(reinterpret_cast<void*>(target), reinterpret_cast<void*>(&EventHook),
                      reinterpret_cast<void**>(&originalEvent)) != MH_OK)
        return false;
    constexpr unsigned char windowBytes[]{0x83, 0xec, 0x14, 0x8b, 0x44, 0x24, 0x1c, 0x56, 0x8b, 0xf1};
    auto* dispatch = reinterpret_cast<void*>(windowEvent);
    auto* event = reinterpret_cast<void*>(target);
    auto* sprite = reinterpret_cast<void*>(spriteDraw);
    if (!matches(windowEvent, windowBytes) ||
        !(steam ? matches(spriteDraw, spriteSteam) : matches(spriteDraw, spriteGog)) ||
        MH_CreateHook(dispatch, reinterpret_cast<void*>(&WindowEventHook),
                      reinterpret_cast<void**>(&originalWindowEvent)) != MH_OK ||
        MH_CreateHook(sprite, reinterpret_cast<void*>(&SpriteHook),
                      reinterpret_cast<void**>(&originalSprite)) != MH_OK ||
        MH_QueueEnableHook(event) != MH_OK || MH_QueueEnableHook(dispatch) != MH_OK ||
        MH_QueueEnableHook(sprite) != MH_OK || MH_ApplyQueued() != MH_OK) {
        MH_RemoveHook(event);
        MH_RemoveHook(dispatch);
        MH_RemoveHook(sprite);
        return false;
    }
    NativeCamera::SetOptionsDraw(&Draw);
    return true;
}
} // namespace NativeVRSettings
