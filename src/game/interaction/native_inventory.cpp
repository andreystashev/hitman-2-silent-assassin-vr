#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "MinHook.h"
#include "shared/h2_exe_profile.hpp"
#include "game/player/h2_camera_math.hpp"
#include "game/player/h2_hand_layout.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "game/ui/h2_ui_data.hpp"
#include "game/player/native_arm_math.hpp"
#include "game/player/native_body.hpp"
#include "native_grip.hpp"
#include "game/player/native_hands.hpp"
#include "native_inventory.hpp"
#include "game/player/native_rig.hpp"
#include "game/ui/native_ui.hpp"
#include "native_weapon.hpp"
#include "native_weapon_math.hpp"
#include "native_world_items.hpp"
#include "native_weapon_scale.hpp"
#include "h2_weapon_scale_policy.hpp"
#include "h2_weapon_scale_ownership.hpp"
#include "game/vr_bridge.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
using namespace NativeCameraMath;
using Method = void(__thiscall*)(void*);
using Select = void(__thiscall*)(void*, void*);
using Resolve = std::uintptr_t(__thiscall*)(void*, std::uint32_t);
using Getter = std::uintptr_t(__thiscall*)(void*);
using Clone = std::uintptr_t(__thiscall*)(void*, void*);
using Class = bool(__thiscall*)(void*, unsigned);
using SetPose = void(__thiscall*)(void*, const Basis*, const Vec3*);
using Delete = void(__thiscall*)(void*, int);
using SetText = void(__thiscall*)(void*, const char*);
using Dispatch = std::uintptr_t(__thiscall*)(void*, std::uint32_t, unsigned, void*);

std::uintptr_t image = 0, collectionReturn = 0, confirmQueryReturn = 0, confirmDispatch = 0;
Method originalCollect = nullptr, originalClose = nullptr;
Method enterClone = nullptr, leaveClone = nullptr, enterGeometry = nullptr, leaveGeometry = nullptr,
       finishGeometry = nullptr;
Select originalSelect = nullptr;
Resolve originalResolve = nullptr;
Dispatch originalDispatch = nullptr;
void (*diagnostic)(const char*) = nullptr;
std::atomic<bool> active{false};
std::atomic<DWORD> liveTick{0};
std::uintptr_t cuiOwner = 0, previewOwner = 0, selected = 0, sceneOwner = 0;
thread_local bool collecting = false;
bool shouldersPrepared = false;
std::uint32_t listedShoulders = 0;
struct FlashlightParts {
    std::uintptr_t mesh = 0, light = 0;
};
struct Entry {
    std::uint32_t reference = 0;
    std::uintptr_t source = 0, model = 0;
    bool weapon = false, visible = false;
    float phase = 0;
    bool drawVisible = false, drawFocused = false;
    int drawHand = -1;
    float drawPhase = 0;
    float lift = 0, drawLift = 0;
    float previewScale = 4.3f;
    bool previewSizeKnown = false;
    bool pairPickup = false;
    bool pistol = false;
    bool firearm = false, twoHand = false;
    CameraPose gripLocal{{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {}};
    FlashlightParts flashlight;
    CameraPose flashlightLocal;
    H2FirearmGrip::Model firearmGrip;
    bool hasFirearmGrip = false, hasStockGrip = false;
};
std::array<Entry, 128> entries;
std::array<std::uint32_t, 2> taken{};
std::array<bool, 2> takenInWorld{};
constexpr float focusLiftMetres = .032f;
int HoldingHand(std::uint32_t reference) {
    if (reference && taken[0] == reference)
        return 0;
    if (reference && taken[1] == reference)
        return 1;
    return -1;
}
bool Taken(std::uint32_t reference) {
    return HoldingHand(reference) >= 0;
}
bool TakenInWorld(std::uint32_t reference) {
    const int side = HoldingHand(reference);
    return side >= 0 && takenInWorld[side];
}
unsigned count = 0;
std::array<unsigned, 128> order{};
unsigned focus = 0;
unsigned weaponCount = 0;
bool ringOrderStarted = false, pairsChecked = false;
struct ConfirmSelection {
    std::uintptr_t receiver = 0;
    std::uint32_t list = 0, reference = 0;
    DWORD tick = 0;
} confirm;
struct SelectionRow {
    std::uint32_t reference = 0;
    char nativeName[8]{};
};
thread_local SelectionRow confirmRow;
DWORD layoutTick = 0;
DWORD emptyListTick = 0;
std::uintptr_t modelParent = 0, previewCamera = 0;
std::uintptr_t backgroundCamera = 0;
std::uintptr_t stockModel = 0;
struct LightFalloff {
    float nearRange = 0, farRange = 0, inverseSpan = 0;
};
struct ViewerLight {
    std::uintptr_t object = 0, resource = 0;
    CameraPose authored;
    LightFalloff falloff;
};
std::array<ViewerLight, 3> viewerLights;
bool meshLightingChecked = false;
thread_local bool viewerLightingPass = false;
struct ShellColour {
    std::uintptr_t renderer = 0, geometry = 0, draw = 0;
    std::uint16_t id = 0;
};
thread_local std::array<ShellColour, NativeWeapon::ReloadCartridges{}.size()> shellColours;
std::uint64_t layoutPair = 0;
float spin = 0.f, ringRadius = 0.f;
unsigned shown = 0;
std::uintptr_t titleWidget = 0;
std::array<char, 128> stockTitle{};
unsigned labelLength = 0;
H2WeaponHud::Caption selectedCaption;
struct HeldHud {
    std::uintptr_t player = 0;
    DWORD tick = 0;
    std::array<H2WeaponHud::Caption, 2> sides{};
};
SRWLOCK heldHudLock = SRWLOCK_INIT;
HeldHud heldHud;
struct HiddenWidget {
    std::uintptr_t base = 0, object = 0;
};
std::array<HiddenWidget, 96> hidden;
unsigned hiddenCount = 0;
constexpr float pi = 3.14159265358979323846f;
constexpr std::uint32_t hiddenFlag = 0x800u;

template <class T> bool Read(std::uintptr_t address, T& value) {
    SIZE_T got = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value,
                             sizeof(value), &got) &&
           got == sizeof(value);
}
const auto reader = [](auto at, auto& value) { return Read(at, value); };

bool Code(std::uintptr_t address) {
    return address >= image + H2ExeProfile::CodeBeginRva() && address < image + H2ExeProfile::CodeEndRva();
}
template <class T> T Virtual(std::uintptr_t owner, unsigned offset) {
    std::uintptr_t table = 0, address = 0;
    if (!Read(owner, table) || table < image + H2ExeProfile::RdataBeginRva() ||
        table >= image + H2ExeProfile::RdataEndRva() || !Read(table + offset, address) || !Code(address))
        return nullptr;
    return reinterpret_cast<T>(address);
}
extern "C" {
void* H2ViewerColourTrampoline = nullptr;
void* H2ViewerAuthoredColour = nullptr;
}
extern "C" bool __cdecl H2ViewerUsesAuthoredColour(const std::uint32_t* saved) {
    if (!viewerLightingPass && !shellColours[0].draw)
        return false;
    const std::uintptr_t renderer = saved[1], stack = saved[3] + 4;
    std::uintptr_t packet = 0, draw = 0, manager = 0, base = 0, viewerRoot = 0;
    std::uint16_t drawId = 0;
    if (!Read(stack + 0x40, packet) || !Read(packet + 4, draw))
        return false;
    const auto shell =
        std::find_if(shellColours.begin(), shellColours.end(), [&](const ShellColour& candidate) {
            return draw && draw == candidate.draw && renderer == candidate.renderer;
        });
    if ((shell == shellColours.end() && !viewerLightingPass) || !Read(draw + 0x44, drawId) ||
        !(drawId & 0x7fffu) || !Read(renderer + 0xb1, manager) || !manager ||
        !Read(manager + 0x1ff8u + (drawId & 0x7fffu) * 0x3cu, base))
        return false;
    if (shell != shellColours.end() && shell->geometry == base && shell->id == (drawId & 0x7fffu))
        return true;
    if (!viewerLightingPass || !Read(modelParent + 8, viewerRoot) || !viewerRoot)
        return false;
    for (unsigned depth = 0; depth < 12 && base; ++depth) {
        std::uintptr_t parent = 0;
        if (!Read(base + 0x50, parent) || parent == base)
            return false;
        if (parent == viewerRoot) {
            std::uintptr_t item = 0;
            if (!Read(base + 0x54, item) || !item)
                return false;
            return std::any_of(entries.begin(), entries.begin() + count, [item](const Entry& entry) {
                return entry.drawVisible && (item == entry.model || item == entry.flashlight.mesh);
            });
        }
        base = parent;
    }
    return false;
}
__attribute__((naked)) void ViewerColourHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"
        "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tsubl $12,%esp\n\tpushl %eax\n\t"
        "call _H2ViewerUsesAuthoredColour\n\taddl $16,%esp\n\tfxrstor (%esp)\n\tmovl 512(%esp),%esp\n\t"
        "testb %al,%al\n\tjz 1f\n\tpopal\n\tpopfl\n\tjmp *_H2ViewerAuthoredColour\n\t"
        "1: popal\n\tpopfl\n\tjmp *_H2ViewerColourTrampoline\n\t");
}
void InstallMeshLighting(std::uintptr_t scene) {
    meshLightingChecked = true;
    const auto module = GetModuleHandleW(L"RenderD3D.dll");
    const auto profile = H2RendererProfile::Identify(module);
    if (profile != H2RendererProfile::Build::GogD3D && profile != H2RendererProfile::Build::SteamD3D)
        return;
    const auto renderer = reinterpret_cast<std::uintptr_t>(module);
    const auto branch = renderer + (profile == H2RendererProfile::Build::SteamD3D ? 0x9205u : 0x92f5u);
    constexpr unsigned char cached[] = {0x0F, 0x84, 0x02, 0x04, 0,    0,    0x8B, 0x4B, 0x34,
                                        0x85, 0xC9, 0x0F, 0x84, 0xF7, 0x03, 0,    0};
    constexpr unsigned char authored[] = {0x8B, 0x8E, 0xCC, 0x13, 0, 0, 0x8B, 0x01};
    unsigned char found[sizeof cached]{}, destination[sizeof authored]{};
    std::uintptr_t sceneTable = 0, transform = 0;
    if (!Read(scene, sceneTable) || !Read(sceneTable + 0x120, transform) ||
        transform != renderer + H2RendererProfile::Rva(profile, 0x3500) || !Read(branch, found) ||
        std::memcmp(found, cached, sizeof cached) || !Read(branch + 6 + 0x402, destination) ||
        std::memcmp(destination, authored, sizeof authored))
        return;
    // The renderer already has a branch which copies the original PRM
    // vertex colours into the draw buffer when no lit cache is available.
    // The relocated viewer cache can supply black instead of that palette.
    auto* target = reinterpret_cast<void*>(branch);
    H2ViewerAuthoredColour = reinterpret_cast<void*>(branch + 6 + 0x402);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&ViewerColourHook), &H2ViewerColourTrampoline) != MH_OK)
        return;
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        H2ViewerColourTrampoline = nullptr;
    }
}
std::uintptr_t Database() {
    std::uintptr_t engine = 0, db = 0;
    return Read(image + H2ExeProfile::Rva(0x2A8C64), engine) && Read(engine + 0x98, db) ? db : 0;
}
std::uintptr_t Scene() {
    std::uintptr_t engine = 0, scene = 0;
    return Read(image + H2ExeProfile::Rva(0x2A8C64), engine) && Read(engine + 0x170C, scene) ? scene : 0;
}
bool Geometry(std::uintptr_t model, std::uintptr_t parent, std::uintptr_t& out) {
    std::uintptr_t geometry = 0, owner = 0, link = 0, base = 0;
    return Read(model + 8, geometry) && Read(geometry + 0x54, owner) && owner == model &&
           Read(parent + 8, base) && base && Read(geometry + 0x50, link) && link == base && (out = geometry);
}
template <std::size_t N> bool Named(std::uintptr_t object, const char (&name)[N]) {
    std::uintptr_t text = 0;
    char value[N]{};
    return Read(object + 4, text) && Read(text, value) && !std::memcmp(value, name, N);
}
FlashlightParts PreviewFlashlightParts(std::uintptr_t root, FlashlightParts skip = {}) {
    std::uintptr_t base = 0, node = 0, itemTable = 0;
    FlashlightParts parts;
    if (!Read(root, itemTable) || !Read(modelParent + 8, base) || !Read(modelParent + 0x50, node))
        return parts;
    for (unsigned n = 0; node && n < 64; ++n) {
        std::uintptr_t object = 0, parent = 0, next = 0, table = 0, geometry = 0;
        if (!Read(node + 0x50, parent) || parent != base || !Read(node + 0x54, object) ||
            !Read(node + 0x60, next) || next == node)
            break;
        if (object && object != root && Read(object, table) && table != itemTable &&
            Read(object + 8, geometry) && geometry == node) {
            if (object != skip.mesh && Named(object, "Flashlight"))
                parts.mesh = object;
            if (object != skip.light && Named(object, "Fspot01"))
                parts.light = object;
        }
        node = next;
    }
    return parts;
}
bool Move(std::uintptr_t model, const CameraPose& pose) {
    const auto set = Virtual<SetPose>(model, 0x78);
    if (!set)
        return false;
    set(reinterpret_cast<void*>(model), &pose.basis, &pose.position);
    return true;
}
std::uintptr_t LightFalloffAddress(std::uintptr_t base) {
    std::uintptr_t engine = 0, renderer = 0, resources = 0;
    std::uint32_t handle = 0, format = 0;
    if (!Read(image + H2ExeProfile::Rva(0x2A8C64), engine) || !Read(engine + 0x18A0, renderer) ||
        !Read(renderer + 0x20, resources) || !Read(base + 0x68, handle) || !handle ||
        !Read(resources + handle, format) || format != 0x00060000)
        return 0;
    return resources + handle + 0x20;
}
bool WriteFalloff(std::uintptr_t resource, const LightFalloff& falloff) {
    SIZE_T count = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(resource), &falloff,
                              sizeof falloff, &count) &&
           count == sizeof falloff;
}
void RestoreViewerLights(bool sceneLive) {
    for (auto& light : viewerLights) {
        std::uintptr_t geometry = 0;
        if (sceneLive && Geometry(light.object, modelParent, geometry) &&
            LightFalloffAddress(geometry) == light.resource) {
            WriteFalloff(light.resource, light.falloff);
            Move(light.object, light.authored);
            if (const auto refresh = Virtual<Method>(light.object, 0))
                refresh(reinterpret_cast<void*>(light.object));
        }
        light = {};
    }
}
void FindViewerLights() {
    std::uintptr_t node = 0;
    if (!Read(modelParent + 0x50, node))
        return;
    for (unsigned i = 0; i < 180 && node; ++i) {
        std::uintptr_t object = 0, geometry = 0, next = 0;
        if (!Read(node + 0x54, object) || !Read(node + 0x60, next) || next == node)
            break;
        unsigned slot = static_cast<unsigned>(viewerLights.size());
        if (Named(object, "Omni Front_01"))
            slot = 0;
        else if (Named(object, "Omni Front_02"))
            slot = 1;
        else if (Named(object, "Omni Back_01"))
            slot = 2;
        CameraPose pose;
        LightFalloff falloff;
        if (slot < viewerLights.size() && Geometry(object, modelParent, geometry) && Read(geometry, pose) &&
            ValidatePose(pose, .05f)) {
            const auto resource = LightFalloffAddress(geometry);
            if (Read(resource, falloff) && falloff.nearRange > 0.f && falloff.farRange < 500.f &&
                falloff.farRange > falloff.nearRange &&
                std::abs((falloff.farRange - falloff.nearRange) * falloff.inverseSpan - 1.f) < .015f)
                viewerLights[slot] = {object, resource, pose, falloff};
        }
        node = next;
    }
}
void PlaceViewerLights(Vec3 low, Vec3 high) {
    if (low.x > high.x || low.y > high.y || low.z > high.z)
        return;
    const auto centre = Scale(Add(low, high), .5f);
    const auto extent = Subtract(high, centre);
    const auto radius = std::sqrt(Dot(extent, extent));
    // Move the stock studio rig with the preview models. Its original lamps
    // reach only 126–200 units, while the small models can sit much deeper.
    const auto scale = std::clamp(1.f + radius / 130.f, 1.f, 11.f);
    for (const auto& light : viewerLights) {
        std::uintptr_t geometry = 0;
        if (!Geometry(light.object, modelParent, geometry) || LightFalloffAddress(geometry) != light.resource)
            continue;
        const auto& range = light.falloff;
        if (WriteFalloff(light.resource,
                         {range.nearRange * scale, range.farRange * scale, range.inverseSpan / scale})) {
            auto pose = light.authored;
            pose.position = Add(centre, Scale(pose.position, scale));
            Move(light.object, pose);
            // ZOmniLight caches its culling sphere separately from the primitive.
            if (const auto refresh = Virtual<Method>(light.object, 0))
                refresh(reinterpret_cast<void*>(light.object));
        }
    }
}
bool WriteFlags(std::uintptr_t base, std::uint32_t flags) {
    SIZE_T wrote = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(base + 0x3c), &flags,
                              sizeof(flags), &wrote) &&
           wrote == sizeof(flags);
}
void RestoreWidgets() {
    for (unsigned i = 0; i < hiddenCount; ++i) {
        const auto& widget = hidden[i];
        std::uintptr_t object = 0, base = 0;
        std::uint32_t flags = 0;
        if (Read(widget.base + 0x54, object) && object == widget.object && Read(object + 8, base) &&
            base == widget.base && Read(base + 0x3c, flags))
            WriteFlags(base, flags & ~hiddenFlag);
    }
    hiddenCount = 0;
}
void HideWidget(std::uintptr_t object, unsigned children) {
    std::uintptr_t base = 0, owner = 0;
    if (hiddenCount == hidden.size() || !Read(object + 8, base) || !Read(base + 0x54, owner) ||
        owner != object)
        return;
    std::uint32_t flags = 0;
    if (Read(base + 0x3c, flags) && !(flags & hiddenFlag) && WriteFlags(base, flags | hiddenFlag))
        hidden[hiddenCount++] = {base, object};
    if (!children)
        return;
    std::uintptr_t child = 0;
    Read(object + 0x50, child);
    for (unsigned i = 0; child && i < 32; ++i) {
        std::uintptr_t next = 0, parent = 0, childObject = 0;
        if (!Read(child + 0x50, parent) || parent != base || !Read(child + 0x60, next) || next == child ||
            !Read(child + 0x54, childObject))
            break;
        HideWidget(childObject, children - 1);
        child = next;
    }
}
void HideNativePanel(std::uintptr_t db) {
    for (const unsigned offset : {0xbfcu, 0xc04u}) {
        std::uint32_t reference = 0;
        if (Read(cuiOwner + offset, reference) && reference)
            HideWidget(originalResolve(reinterpret_cast<void*>(db), reference), 2);
    }
    for (unsigned offset = titleWidget ? 0x24 : 0x20; offset <= 0x54; offset += 4) {
        std::uintptr_t text = 0;
        if (Read(previewOwner + offset, text) && text)
            HideWidget(text, 0);
    }
    HideWidget(stockModel, 4);
    FlashlightParts preview;
    for (unsigned i = 0; i < count; ++i)
        if (entries[i].flashlight.mesh) {
            preview = entries[i].flashlight;
            HideWidget(preview.light, 0);
            break;
        }
    if (Named(stockModel, "Flashlight")) {
        const auto stock = PreviewFlashlightParts(stockModel, preview);
        HideWidget(stock.mesh, 0);
        HideWidget(stock.light, 0);
    }
}
void RestoreTitle() {
    titleWidget = 0;
    stockTitle = {};
    labelLength = 0;
    selectedCaption = {};
}
void ReadAmmunition(std::uintptr_t player, std::uintptr_t item, H2WeaponHud::Caption& caption) {
    caption.loaded = caption.reserve = -1;
    int loaded = 0, reserve = 0;
    if (NativeWeapon::LoadedRounds(item, loaded) && NativeWeapon::AmmoReserve(player, item, reserve) &&
        loaded >= 0 && loaded <= 1000 && reserve >= 0 && reserve <= 1000000) {
        caption.loaded = loaded;
        caption.reserve = reserve;
        if (caption.cartridge >= 22) {
            // The stock HUD dispatches this weapon's ammo template using the
            // first of each of its two authored cartridge textures.
            using Category = int(__thiscall*)(void*);
            const auto ammo = Virtual<Getter>(item, 0x300);
            const auto type = ammo ? ammo(reinterpret_cast<void*>(item)) : 0;
            const auto readCategory = Virtual<Category>(type, 0x310);
            const int category = readCategory ? readCategory(reinterpret_cast<void*>(type)) : 0;
            constexpr unsigned slots[] = {22, 18, 2, 6, 8, 10, 14, 4, 12, 16, 14, 0, 20};
            if (category > 0 && category < static_cast<int>(std::size(slots)))
                caption.cartridge = slots[category];
            const auto weaponType = Virtual<Getter>(item, 0x2c4);
            if (weaponType && Named(weaponType(reinterpret_cast<void*>(item)), "RifleM60"))
                caption.cartridge = slots[5];
        }
    }
}
void UpdateTitle(std::uintptr_t cui) {
    if (titleWidget)
        return;
    std::uintptr_t candidate = 0, textPointer = 0;
    if (!Read(previewOwner + 0x20, candidate) || !Read(candidate + 0x9c, textPointer) ||
        !Read(textPointer, stockTitle) || !stockTitle[0] ||
        !std::memchr(stockTitle.data(), 0, stockTitle.size()))
        return;
    if (!Virtual<SetText>(candidate, 0x254))
        return;
    titleWidget = candidate;
    for (auto& ch : stockTitle)
        if (ch == '\n' || ch == '\r') {
            ch = 0;
            break;
        }
    labelLength = std::strlen(stockTitle.data());
    selectedCaption.name = stockTitle;
    std::uintptr_t player = 0;
    if (focus < count) {
        const auto& entry = entries[order[focus]];
        selectedCaption.reference = entry.reference;
        std::array<char, 64> shortName{};
        if (NativeWorldItems::LocalizedName(entry.source, shortName))
            std::copy(shortName.begin(), shortName.end(), selectedCaption.name.begin());
        if (entry.firearm && Read(cui + 0x14c, player) && player)
            ReadAmmunition(player, entry.source, selectedCaption);
    }
}
void Destroy(Entry& entry) {
    std::uintptr_t geometry = 0;
    if (entry.model && Geometry(entry.model, modelParent, geometry)) {
        if (const auto destroy = Virtual<Delete>(entry.model, 0x1fc))
            destroy(reinterpret_cast<void*>(entry.model), 1);
    }
    entry.model = 0;
    entry.flashlight = {};
    entry.visible = entry.drawVisible = false;
}
void ClearVisuals(bool sceneLive, bool restoreBackdrop = true) {
    active = false;
    viewerLightingPass = false;
    RestoreViewerLights(sceneLive);
    if (sceneLive) {
        RestoreWidgets();
        RestoreTitle();
        if (restoreBackdrop && backgroundCamera) {
            std::uintptr_t current = 0;
            if (Read(cuiOwner + 0xc1c, current) && current == backgroundCamera)
                if (const auto show = Virtual<Method>(current, 0x234))
                    show(reinterpret_cast<void*>(current));
        }
        for (unsigned i = 0; i < count; ++i)
            Destroy(entries[i]);
    }
    RestoreTitle();
    for (auto& entry : entries) {
        entry.model = 0;
        entry.flashlight = {};
        entry.visible = entry.drawVisible = false;
    }
    stockModel = 0;
    modelParent = previewCamera = backgroundCamera = 0;
    layoutTick = 0;
    layoutPair = 0;
    hiddenCount = 0;
}
void Reset(bool restoreBackdrop = true) {
    ClearVisuals(sceneOwner && sceneOwner == Scene(), restoreBackdrop);
    entries = {};
    count = focus = weaponCount = 0;
    cuiOwner = previewOwner = selected = sceneOwner = 0;
    ringOrderStarted = pairsChecked = false;
    confirm = {};
    taken = {};
    takenInWorld = {};
    shouldersPrepared = false;
    listedShoulders = 0;
    emptyListTick = 0;
}
void CollectEntries(void* cui) {
    entries = {};
    count = 0;
    std::uint32_t player = 0;
    shouldersPrepared = NativeUI::CarouselRequested() &&
                        Read(reinterpret_cast<std::uintptr_t>(cui) + 0x14C, player) &&
                        NativeWorldItems::PrepareWheelSlots(player);
    listedShoulders = NativeWorldItems::ShoulderRevision();
    collecting = true;
    originalCollect(cui);
    collecting = false;
}
void OrderEntries() {
    unsigned slot = 0;
    for (unsigned i = 0; i < count; ++i)
        if (entries[i].weapon)
            order[slot++] = i;
    weaponCount = slot;
    for (unsigned i = 0; i < count; ++i)
        if (!entries[i].weapon)
            order[slot++] = i;
}
bool SplitPairs(std::uint32_t& replacement) {
    std::uint32_t player = 0;
    pairsChecked = true;
    if (!Read(cuiOwner + 0x14C, player))
        return false;
    bool changed = false;
    auto resultingCount = count;
    for (unsigned i = 0; i < count && resultingCount < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (!entry.pairPickup)
            continue;
        std::uint32_t first = 0;
        if (!NativeWorldItems::SplitInventoryPair(player, entry.reference, first))
            continue;
        if (entry.source == selected)
            replacement = first;
        ++resultingCount;
        changed = true;
    }
    return changed;
}
void __fastcall CollectHook(void* cui, void*) {
    Reset();
    cuiOwner = reinterpret_cast<std::uintptr_t>(cui);
    sceneOwner = Scene();
    CollectEntries(cui);
    std::uint32_t replacement = 0;
    if (NativeUI::CarouselRequested() && SplitPairs(replacement))
        CollectEntries(cui);
    OrderEntries();
}
std::uintptr_t __fastcall ResolveHook(void* database, void*, std::uint32_t reference) {
    const auto source = originalResolve(database, reference);
    // Use only the resolve call inside CUI's native list-building loop.
    // The same resolver runs throughout the game for unrelated entities.
    if (!collecting || !source || !reference || count >= entries.size() ||
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) != collectionReturn)
        return source;
    const auto classify = Virtual<Class>(source, 0x1cc);
    const auto getType = Virtual<Getter>(source, 0x2c4);
    if (!classify || !getType || !classify(reinterpret_cast<void*>(source), 0x1007d1))
        return source;
    const bool weapon = classify(reinterpret_cast<void*>(source), 0x1007d2);
    if (!weapon && classify(reinterpret_cast<void*>(source), 0x1007d8))
        return source;
    const auto type = getType(reinterpret_cast<void*>(source));
    std::uintptr_t name = 0;
    std::array<char, 32> label{};
    if (Read(type + 4, name))
        Read(name, label);
    auto& entry = entries[count++];
    entry = {};
    entry.reference = reference;
    entry.source = source;
    entry.weapon = weapon;
    entry.pairPickup =
        !std::strncmp(label.data(), "GunHardballer_PICKUP", sizeof("GunHardballer_PICKUP")) ||
        !std::strncmp(label.data(), "GunHardballerSilenced_PICKUP", sizeof("GunHardballerSilenced_PICKUP"));
    char lower[32]{};
    for (unsigned i = 0; i + 1 < sizeof lower && label[i]; ++i) {
        const char ch = label[i];
        lower[i] = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
    }
    const bool oversized = std::strstr(lower, "tray") || std::strstr(lower, "duster") ||
                           std::strstr(lower, "dustbrush") || std::strstr(lower, "choco") ||
                           std::strstr(lower, "candy") || std::strstr(lower, "praline");
    const bool exempt = std::strstr(lower, "lockpick") || std::strstr(lower, "binocular");
    if (weapon) {
        entry.pistol = !std::strncmp(label.data(), "Gun", 3) && label[3] >= 'A' && label[3] <= 'Z';
        const bool longGun =
            !std::strncmp(label.data(), "Rifle", 5) || !std::strncmp(label.data(), "Shotgun", 7);
        const bool submachineGun = !std::strncmp(label.data(), "Smg", 3);
        entry.firearm = entry.pistol || longGun || submachineGun;
        std::uint32_t hands = 0;
        entry.twoHand =
            entry.pairPickup || ((longGun || submachineGun) && Read(type + 0x5c, hands) && hands == 2);
        entry.previewScale = longGun ? 18.f : submachineGun ? 13.f : 9.7f;
    }
    if (!exempt) {
        if (oversized)
            entry.previewScale /= 0.75f;
        else if (weapon)
            entry.previewScale /= 1.25f;
    }
    entry.previewSizeKnown = weapon || oversized || exempt;
    return source;
}
void __fastcall SelectHook(void* owner, void*, void* item) {
    if (reinterpret_cast<std::uintptr_t>(owner) == cuiOwner + 0xcda) {
        if (active && selected != reinterpret_cast<std::uintptr_t>(item))
            return;
        RestoreTitle();
        previewOwner = reinterpret_cast<std::uintptr_t>(owner);
        selected = reinterpret_cast<std::uintptr_t>(item);
        stockModel = 0;
    }
    originalSelect(owner, item);
}
bool GripInModel(std::uintptr_t item, CameraPose& grip) {
    const auto getGrip = Virtual<Getter>(item, 0x2b8);
    const auto marker = getGrip ? getGrip(reinterpret_cast<void*>(item)) : 0;
    std::uintptr_t geometry = 0, owner = 0;
    // CItem's held transform reads the grip marker's local matrix, even
    // when the renderer keeps the marker outside the item's geometry chain.
    return marker && Read(marker + 8, geometry) && Read(geometry + 0x54, owner) && owner == marker &&
           Read(geometry, grip) && ValidatePose(grip, .05f);
}
std::uintptr_t __fastcall DispatchHook(void* self, void*, std::uint32_t target, unsigned message,
                                       void* output) {
    const auto result = originalDispatch(self, target, message, output);
    // Only IS_Equip's selected-row query consumes this synthetic row. H2
    // resolves the reference and obtains the real template for normal items.
    if (reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) == confirmQueryReturn &&
        reinterpret_cast<std::uintptr_t>(self) == confirm.receiver && target == confirm.list && output &&
        confirm.reference && GetTickCount() - confirm.tick <= 120) {
        confirmRow = {confirm.reference, {}};
        *static_cast<SelectionRow**>(output) = &confirmRow;
        confirm = {};
    }
    return result;
}
void __fastcall CloseHook(void* owner, void*) {
    if (reinterpret_cast<std::uintptr_t>(owner) == previewOwner)
        Reset(false);
    originalClose(owner);
}
bool Create(Entry& entry, std::uintptr_t db) {
    if (entry.model)
        return true;
    const auto item = originalResolve(reinterpret_cast<void*>(db), entry.reference);
    if (item != entry.source)
        return false;
    const auto getType = Virtual<Getter>(item, 0x2c4);
    const auto type = getType ? getType(reinterpret_cast<void*>(item)) : 0;
    const auto create = Virtual<Clone>(type, 0x2a8);
    if (!create)
        return false;
    const bool flashlight = Named(item, "Flashlight");
    const auto oldParts = flashlight ? PreviewFlashlightParts(item) : FlashlightParts{};
    // The stock ItemViewer builds its preview in this database scope.
    // Owned gameplay objects stay in the inventory and are never moved.
    auto* nativeDb = reinterpret_cast<void*>(db);
    enterClone(nativeDb);
    entry.model = create(reinterpret_cast<void*>(type), reinterpret_cast<void*>(modelParent));
    leaveClone(nativeDb);
    std::uintptr_t geometry = 0;
    if (!Geometry(entry.model, modelParent, geometry)) {
        if (const auto destroy = Virtual<Delete>(entry.model, 0x1fc))
            destroy(reinterpret_cast<void*>(entry.model), 1);
        entry.model = 0;
        return false;
    }
    enterGeometry(nativeDb);
    finishGeometry(reinterpret_cast<void*>(geometry));
    leaveGeometry(nativeDb);
    if (!entry.previewSizeKnown) {
        entry.previewSizeKnown = true;
        std::uintptr_t system = 0, render = 0, resources = 0;
        std::array<std::uintptr_t, 65> bases{};
        unsigned parts = 0;
        Vec3 low, high;
        const float units = NativeGrip::UnitsPerMetre();
        if (Read(image + H2ExeProfile::Rva(0x2a8c64), system) && Read(system + 0x18a0, render) &&
            Read(render + 0x20, resources) &&
            H2WeaponScaleOwner::Enumerate(image, entry.model, reader, bases, parts) &&
            H2WeaponScaleOwner::ModelBounds(bases, parts, resources, units, reader, low, high)) {
            const auto span = Subtract(high, low);
            if (std::max({span.x, span.y, span.z}) > .30f * units)
                entry.previewScale /= 0.75f;
        }
    }
    // The inventory source owns the same marker used after native equip.
    CameraPose grip;
    entry.hasStockGrip = GripInModel(entry.source, grip) || GripInModel(entry.model, grip);
    if (entry.hasStockGrip)
        entry.gripLocal = grip;
    else if (entry.firearm)
        entry.gripLocal.basis = {{0, 0, 1}, {-1, 0, 0}, {0, 1, 0}};
    if (H2WeaponScalePolicy::CustomAdjustments && entry.firearm)
        entry.hasFirearmGrip =
            NativeWeaponScale::GripModel(entry.source, NativeGrip::UnitsPerMetre(), entry.firearmGrip);
    if (flashlight) {
        // The template spawns its shell and spotlight as siblings of the
        // inventory item. Moving the item alone leaves its shell at the camera.
        entry.flashlight = PreviewFlashlightParts(entry.model, oldParts);
        std::uintptr_t shell = 0;
        CameraPose root, part;
        if (Geometry(entry.flashlight.mesh, modelParent, shell) && Read(shell, part) &&
            Read(geometry, root) && ValidatePose(root, .05f) && ValidatePose(part, .05f)) {
            const auto local = [&](Vec3 v) {
                return Vec3{Dot(v, root.basis.right), Dot(v, root.basis.up), Dot(v, root.basis.forward)};
            };
            entry.flashlightLocal = {
                {local(part.basis.forward), local(part.basis.up), local(part.basis.right)},
                local(Subtract(part.position, root.position))};
        } else
            entry.flashlight = {};
    }
    return true;
}
Vec3 Map(const CameraPose& eye, const CameraPose& preview, Vec3 world) {
    return NativeBody::Transform(preview.basis, {Dot(world, eye.basis.right), Dot(world, eye.basis.up),
                                                 Dot(world, eye.basis.forward)});
}
struct RingView {
    Vec3 center{}, across{}, ahead{}, normal{};
};
bool WristPose(unsigned side, CameraPose& wrist, NativeRig::ArmPose* arm = nullptr) {
    NativeHands::VisualTargets hands;
    if (!NativeHands::GetVisualTargets(hands) || !hands.active[side])
        return false;
    wrist = hands.pose[side];
    NativeRig::VisualFrame rig;
    if (NativeRig::VisualSnapshot(rig) && rig.player == hands.player && rig.arm[side].active) {
        wrist = rig.arm[side].wrist;
        if (arm)
            *arm = rig.arm[side];
    }
    return ValidatePose(wrist, .05f);
}
bool WristView(float units, RingView& view) {
    CameraPose wrist;
    if (!WristPose(0, wrist))
        return false;
    view.normal = wrist.basis.forward;
    view.across = Scale(wrist.basis.up, -1.f);
    view.ahead = Scale(wrist.basis.right, -1.f);
    view.center =
        Add(wrist.position, Add(Scale(wrist.basis.right, .065f * units), Scale(view.normal, .115f * units)));
    return true;
}
Vec3 SlotOffset(const RingView& ring, float phase, float radius, float lift) {
    return Add(Add(Scale(ring.across, std::sin(phase) * radius), Scale(ring.ahead, std::cos(phase) * radius)),
               Scale(ring.normal, lift));
}
bool Match(std::uintptr_t address, const unsigned char* code, std::size_t length) {
    unsigned char actual[24]{};
    SIZE_T got = 0;
    return length <= sizeof(actual) &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), actual, length, &got) &&
           got == length && !std::memcmp(actual, code, length);
}
std::uintptr_t RelativeCall(std::uintptr_t at) {
    std::uint8_t opcode = 0;
    std::int32_t displacement = 0;
    if (!Read(at, opcode) || opcode != 0xe8 || !Read(at + 1, displacement))
        return 0;
    const auto result = at + 5 + displacement;
    return Code(result) ? result : 0;
}
} // namespace

namespace NativeInventory {
bool Install(void (*log)(const char*)) {
    diagnostic = log;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const bool steam = H2ExeProfile::IsSteam();
    const auto collect = image + (steam ? 0x138f60 : 0x13a870);
    const auto select = image + (steam ? 0x1443b0 : 0x145ba0);
    const auto close = image + (steam ? 0x144b00 : 0x1462f0);
    collectionReturn = image + (steam ? 0x13909f : 0x13a9af);
    const unsigned char collectStart[] = {0x6a, 0xff, 0x68};
    const unsigned char collectBody[] = {0x64, 0xa1, 0, 0, 0, 0,    0x50, 0x64, 0x89,
                                         0x25, 0,    0, 0, 0, 0x81, 0xec, 0x08, 0x02};
    const unsigned char returnCode[] = {0x3b, 0xc7, 0x89, 0x44, 0x24, 0x14, 0x0f, 0x84};
    const unsigned char selectStart[] = {0x83, 0xec, 0x5c, 0x56, 0x8b, 0xf1,
                                         0x8b, 0x4e, 0x63, 0x85, 0xc9, 0x57};
    const unsigned char closeStart[] = {0x56, 0x8b, 0xf1, 0x8b, 0x46, 0x5b, 0x85, 0xc0, 0x74};
    const auto query = image + (steam ? 0x135ba9 : 0x1374b9);
    const unsigned char queryCode[] = {0x8b, 0x4d, 0x6e, 0x50, 0x8b, 0x85, 0xf8, 0x0b, 0,    0, 0x50, 0xff,
                                       0x96, 0x1c, 1,    0,    0,    0xf6, 0x85, 0x69, 0x0d, 0, 0,    2};
    if (Match(query, queryCode, sizeof(queryCode)))
        confirmQueryReturn = query + 17;
    if (!Match(collect, collectStart, sizeof(collectStart)) ||
        !Match(collect + 7, collectBody, sizeof(collectBody)) ||
        !Match(collectionReturn, returnCode, sizeof(returnCode)) ||
        !Match(select, selectStart, sizeof(selectStart)) || !Match(close, closeStart, sizeof(closeStart)))
        return false;
    enterClone = reinterpret_cast<Method>(RelativeCall(select + 0xdf));
    leaveClone = reinterpret_cast<Method>(RelativeCall(select + 0x101));
    enterGeometry = reinterpret_cast<Method>(RelativeCall(select + 0x112));
    finishGeometry = reinterpret_cast<Method>(RelativeCall(select + 0x11d));
    leaveGeometry = reinterpret_cast<Method>(RelativeCall(select + 0x12e));
    if (!enterClone || !leaveClone || !enterGeometry || !finishGeometry || !leaveGeometry)
        return false;
    const auto resolve = image + H2ExeProfile::Rva(0x24330);
    struct Hook {
        std::uintptr_t address;
        void* replacement;
        void** original;
    };
    const Hook hooks[] = {
        {collect, reinterpret_cast<void*>(&CollectHook), reinterpret_cast<void**>(&originalCollect)},
        {select, reinterpret_cast<void*>(&SelectHook), reinterpret_cast<void**>(&originalSelect)},
        {close, reinterpret_cast<void*>(&CloseHook), reinterpret_cast<void**>(&originalClose)},
        {resolve, reinterpret_cast<void*>(&ResolveHook), reinterpret_cast<void**>(&originalResolve)}};
    unsigned created = 0;
    for (const auto& hook : hooks) {
        if (MH_CreateHook(reinterpret_cast<void*>(hook.address), hook.replacement, hook.original) != MH_OK)
            break;
        ++created;
    }
    bool ready = created == std::size(hooks);
    if (ready)
        for (const auto& hook : hooks)
            if (MH_EnableHook(reinterpret_cast<void*>(hook.address)) != MH_OK) {
                ready = false;
                break;
            }
    if (!ready) {
        while (created)
            MH_RemoveHook(reinterpret_cast<void*>(hooks[--created].address));
        return false;
    }
    if (log)
        log("H2 native 3D inventory carousel hooks installed.");
    return true;
}
void BeforeUpdate() {
    if (!hiddenCount)
        return;
    if (Scene() == sceneOwner)
        RestoreWidgets();
    else
        hiddenCount = 0;
}
void Update(std::uintptr_t cui, bool requested) {
    const bool wristPanel = requested && VRBridge::Ready() && H2UIData::InventoryOpen(image, cui, reader);
    if (!cuiOwner) {
        // A retained native panel can open without running CollectHook again.
        if (!wristPanel || !Scene() || !originalCollect)
            return;
        CollectHook(reinterpret_cast<void*>(cui), nullptr);
    }
    if (cui != cuiOwner || Scene() != sceneOwner) {
        Reset();
        return;
    }
    if (!wristPanel) {
        if (modelParent)
            ClearVisuals(true);
        return;
    }
    if (listedShoulders != NativeWorldItems::ShoulderRevision()) {
        ClearVisuals(true);
        CollectEntries(reinterpret_cast<void*>(cui));
        OrderEntries();
        ringOrderStarted = false;
    }
    if (!count) {
        const auto now = GetTickCount();
        if (!emptyListTick || now - emptyListTick >= 250) {
            emptyListTick = now;
            CollectEntries(reinterpret_cast<void*>(cui));
            OrderEntries();
        }
        if (!count)
            return;
    }
    Hands::TrackingFrame tracked;
    const auto now = GetTickCount();
    if (!NativeHands::ReadTracking(tracked) || !tracked.present || !tracked.mounted ||
        !Hands::Fresh(tracked.head, now) || !Hands::Fresh(tracked.hands[0].pose, now)) {
        return;
    }
    if (!pairsChecked && previewOwner == cui + 0xcda) {
        std::uint32_t replacement = 0;
        if (SplitPairs(replacement) || !shouldersPrepared) {
            // The host request can arrive after the native list was built.
            // Refresh the native rows and reselect the first replacement if
            // the selected pickup was among the retired references.
            CollectEntries(reinterpret_cast<void*>(cui));
            OrderEntries();
            if (replacement) {
                const auto next =
                    std::find_if(entries.begin(), entries.begin() + count, [replacement](const Entry& entry) {
                        return entry.reference == replacement;
                    });
                if (next != entries.begin() + count)
                    selected = next->source;
                else
                    selected = count ? entries[order[0]].source : 0;
                if (selected)
                    originalSelect(reinterpret_cast<void*>(previewOwner), reinterpret_cast<void*>(selected));
            }
        }
    }
    std::uintptr_t parent = 0, camera = 0, stock = 0, geometry = 0;
    const auto viewer = cui + 0xcda;
    if (!Read(viewer + 0x5b, parent) || !Read(viewer + 0x5f, camera) || !Geometry(camera, parent, geometry))
        return;
    previewOwner = viewer;
    auto current = std::find_if(order.begin(), order.begin() + count,
                                [](unsigned index) { return entries[index].source == selected; });
    if (current == order.begin() + count) {
        // The stock viewer can open with an empty or stale selection before
        // the first axis event. Select from the already validated native rows.
        current = order.begin();
        RestoreTitle();
        selected = entries[*current].source;
        originalSelect(reinterpret_cast<void*>(previewOwner), reinterpret_cast<void*>(selected));
    }
    Read(previewOwner + 0x63, stock);
    if (!Geometry(stock, parent, geometry))
        stock = 0;
    if (!ringOrderStarted) {
        if (current < order.begin() + weaponCount) {
            // In the usual weapon-first opening, the first right step enters
            // the tools and the first left step traverses the remaining guns.
            std::rotate(order.begin(), current + 1, order.begin() + weaponCount);
            current = order.begin() + weaponCount - 1;
        }
        ringOrderStarted = true;
    }
    focus = static_cast<unsigned>(current - order.begin());
    if (modelParent && (parent != modelParent || camera != previewCamera))
        ClearVisuals(true);
    const auto db = Database();
    if (!db)
        return;
    const bool newViewer = modelParent != parent;
    modelParent = parent;
    previewCamera = camera;
    if (newViewer)
        FindViewerLights();
    stockModel = stock;
    for (auto& entry : entries)
        entry.visible = false;
    const unsigned displayed = std::min(count, 7u);
    shown = displayed;
    const float blend = layoutTick ? 1.f - std::exp(-static_cast<float>(now - layoutTick) / 55.f) : 1.f;
    layoutTick = now;
    bool anyVisible = false;
    for (unsigned n = 0; n < displayed; ++n) {
        const int centered = int(n) - int(displayed / 2);
        const auto offset = H2UIData::InventoryRingIndex(focus, centered, count);
        auto& entry = entries[order[offset]];
        if (Taken(entry.reference))
            continue;
        const float target = 2.f * pi * float(centered) / float(displayed);
        if (!entry.model) {
            entry.phase = target;
            entry.lift = 0.f;
        }
        entry.visible = Create(entry, db);
        anyVisible |= entry.visible;
        entry.phase += std::remainder(target - entry.phase, 2.f * pi) * blend;
        entry.lift += ((centered == 0 ? 1.f : 0.f) - entry.lift) * blend;
    }
    for (unsigned i = 0; i < count; ++i)
        if (Taken(entries[i].reference) && !TakenInWorld(entries[i].reference)) {
            entries[i].visible = Create(entries[i], db);
            anyVisible |= entries[i].visible;
        }
    if (!anyVisible && !takenInWorld[0] && !takenInWorld[1]) {
        ClearVisuals(true);
        return;
    }
    for (unsigned i = 0; i < count; ++i)
        if (entries[i].model && !entries[i].visible)
            Destroy(entries[i]);
    if (!backgroundCamera) {
        std::uintptr_t backdrop = 0;
        if (Read(cui + 0xc1c, backdrop) && backdrop != camera)
            if (const auto hide = Virtual<Method>(backdrop, 0x238)) {
                hide(reinterpret_cast<void*>(backdrop));
                backgroundCamera = backdrop;
            }
    }
    UpdateTitle(cui);
    HideNativePanel(db);
    std::uint32_t player = 0;
    if ((taken[0] || taken[1]) && Read(cui + 0x14c, player)) {
        for (unsigned side = 0; side < taken.size(); ++side) {
            H2HandLayout::Hand hand;
            if (taken[side] && !takenInWorld[side] &&
                H2HandLayout::ReadHand(image, player, side, reader, hand) && hand.active)
                HideWidget(originalResolve(reinterpret_cast<void*>(db), hand.reference), 4);
        }
    }
    if (!active && diagnostic)
        diagnostic("H2 native preview models attached to the tracked inventory carousel.");
    liveTick = now;
    active = true;
}
bool Active() {
    return active && GetTickCount() - liveTick <= 150;
}
bool SetTaken(unsigned side, std::uint32_t reference, bool inWorld) {
    if (side >= taken.size())
        return false;
    if (reference) {
        const auto end = entries.begin() + count;
        const auto selected = std::find_if(
            entries.begin(), end, [reference](const Entry& entry) { return entry.reference == reference; });
        const auto otherRef = taken[1 - side];
        if (selected == end || otherRef == reference)
            return false;
        if (otherRef) {
            const auto other = std::find_if(
                entries.begin(), end, [otherRef](const Entry& entry) { return entry.reference == otherRef; });
            const bool independent = selected->firearm && !selected->pairPickup && other != end &&
                                     other->firearm && !other->pairPickup;
            if (!independent && (selected->twoHand || (other != end && other->twoHand)))
                return false;
        }
    }
    taken[side] = reference;
    takenInWorld[side] = reference && inWorld;
    return true;
}
bool HoldingFirearm(unsigned side) {
    if (side >= taken.size() || !taken[side] || !Active())
        return false;
    return std::any_of(entries.begin(), entries.begin() + count, [side](const Entry& entry) {
        return entry.reference == taken[side] && entry.firearm;
    });
}
bool HeldGrip(unsigned side, H2FirearmGrip::Model& model, float& scale) {
    if (side >= taken.size() || !taken[side] || !Active())
        return false;
    const auto last = entries.begin() + count;
    const auto entry =
        std::find_if(entries.begin(), last, [side](const Entry& e) { return e.reference == taken[side]; });
    if (entry == last || !entry->hasFirearmGrip)
        return false;
    model = entry->firearmGrip;
    scale = NativeWeaponScale::ModelFactor(entry->source);
    return true;
}
void Scroll(std::uintptr_t cui, int direction) {
    if (!Active() || cui != cuiOwner || Scene() != sceneOwner || !direction || count < 2)
        return;
    auto index = focus;
    do {
        index = H2UIData::InventoryRingIndex(index, direction, count);
    } while (index != focus && Taken(entries[order[index]].reference));
    if (index == focus)
        return;
    const auto& entry = entries[order[index]];
    const auto db = Database();
    if (!db || originalResolve(reinterpret_cast<void*>(db), entry.reference) != entry.source)
        return;
    RestoreTitle();
    focus = index;
    selected = entry.source;
    stockModel = 0;
    originalSelect(reinterpret_cast<void*>(previewOwner), reinterpret_cast<void*>(selected));
}
std::uint32_t SelectedReference() {
    if (!Active())
        return 0;
    for (unsigned i = 0; i < count; ++i)
        if (entries[i].source == selected && !Taken(entries[i].reference))
            return entries[i].reference;
    return 0;
}
bool PrepareNativeConfirm(std::uintptr_t cui) {
    const auto reference = SelectedReference();
    std::uintptr_t receiver = 0, table = 0, dispatch = 0;
    std::uint32_t list = 0;
    if (!confirmQueryReturn || !reference || cui != cuiOwner || Scene() != sceneOwner ||
        !Read(cui + 0x6e, receiver) || !Read(receiver, table) || !Read(table + 0x11c, dispatch) ||
        !Code(dispatch) || !Read(cui + 0xbf8, list) || !list)
        return false;
    if (!confirmDispatch) {
        auto* method = reinterpret_cast<void*>(dispatch);
        if (MH_CreateHook(method, reinterpret_cast<void*>(&DispatchHook),
                          reinterpret_cast<void**>(&originalDispatch)) != MH_OK)
            return false;
        if (MH_EnableHook(method) != MH_OK) {
            MH_RemoveHook(method);
            return false;
        }
        confirmDispatch = dispatch;
    }
    if (dispatch != confirmDispatch)
        return false;
    confirm = {receiver, list, reference, GetTickCount()};
    return true;
}
bool IsLabel(std::uintptr_t widget) {
    return Active() && titleWidget && widget == titleWidget;
}
bool LabelPosition(const CameraPose& eye, const float* fov, float units, Vec3& position, Vec3* cameraAnchor) {
    RingView ring;
    if (!WristView(units, ring))
        return false;
    const auto focus = std::find_if(entries.begin(), entries.begin() + count,
                                    [](const Entry& entry) { return entry.drawFocused; });
    if (focus == entries.begin() + count)
        return false;
    const auto slot =
        SlotOffset(ring, focus->drawPhase, ringRadius * units, focus->drawLift * focusLiftMetres * units);
    const auto where = Add(Add(ring.center, slot), Scale(eye.basis.up, -.044f * units));
    const auto delta = Subtract(where, eye.position);
    const float ray[] = {Dot(delta, eye.basis.right), Dot(delta, eye.basis.up),
                         Dot(delta, eye.basis.forward)};
    float screen[2]{};
    int width = 0, height = 0;
    std::uintptr_t engine = 0;
    if (ray[2] <= .15f * units || !H2CameraMath::ProjectPoint(fov, ray, screen) ||
        std::abs(screen[0]) > .6f || std::abs(screen[1]) > .6f ||
        !Read(image + H2ExeProfile::Rva(0x2A8C64), engine) || !Read(engine + 0x64, width) ||
        !Read(engine + 0x68, height) || width < 64 || height < 64)
        return false;
    const float halfWidth = std::min(labelLength * width * .0015f, width * .46f);
    const float x = std::clamp((screen[0] + .5f) * width - halfWidth, 2.f, width - 2.f * halfWidth - 2.f);
    const float y = std::clamp((screen[1] + .5f) * height, 3.f, height * .95f);
    position = {x, y, 0.f};
    if (cameraAnchor)
        *cameraAnchor = {ray[0], ray[1], ray[2]};
    return true;
}
bool LabelCaption(H2WeaponHud::Caption& caption, std::uintptr_t& hud) {
    if (!Active() || !titleWidget || !selectedCaption.name[0] || !Read(cuiOwner + 0xc28, hud) || !hud)
        return false;
    caption = selectedCaption;
    return true;
}
void CaptureWeaponHud(std::uintptr_t player, bool gameplay) {
    const auto now = GetTickCount();
    HeldHud previous;
    AcquireSRWLockShared(&heldHudLock);
    previous = heldHud;
    ReleaseSRWLockShared(&heldHudLock);
    const auto db = gameplay && player && originalResolve ? Database() : 0;
    HeldHud next;
    if (db) {
        next.player = player;
        next.tick = now;
        H2HandLayout::Hand hands[2];
        for (unsigned side = 0; side < 2; ++side)
            H2HandLayout::ReadHand(image, player, side, reader, hands[side]);
        bool refresh = player != previous.player || now - previous.tick >= 75;
        for (unsigned side = 0; side < 2; ++side) {
            const auto reference = hands[side].active ? hands[side].reference : 0;
            if (!reference || (side == 0 && hands[1].active && hands[1].reference == reference))
                continue;
            const auto item = originalResolve(reinterpret_cast<void*>(db), reference);
            auto& caption = next.sides[side];
            if (!item || !NativeWeaponMath::WeaponClass(item, reader))
                continue;
            if (player == previous.player && previous.sides[side].reference == reference)
                caption = previous.sides[side];
            if (!caption.name[0]) {
                std::array<char, 64> name{};
                if (!NativeWorldItems::LocalizedName(item, name))
                    continue;
                std::copy_n(name.data(), name.size(), caption.name.data());
                caption.reference = reference;
            }
            const bool firearm = NativeGrip::IsFirearmOwned(player, side);
            if (!firearm) {
                caption.loaded = caption.reserve = -1;
                caption.cartridge = 22;
            } else if (refresh || !caption.HasAmmo())
                ReadAmmunition(player, item, caption);
            else {
                int loaded = 0;
                if (NativeWeapon::LoadedRounds(item, loaded) && loaded != caption.loaded)
                    ReadAmmunition(player, item, caption);
            }
        }
        if (!refresh)
            next.tick = previous.tick;
    }
    AcquireSRWLockExclusive(&heldHudLock);
    heldHud = next;
    ReleaseSRWLockExclusive(&heldHudLock);
}
bool HeldCaption(std::uintptr_t player, unsigned side, H2WeaponHud::Caption& caption) {
    if (side >= 2 || !player)
        return false;
    AcquireSRWLockShared(&heldHudLock);
    const bool valid =
        heldHud.player == player && GetTickCount() - heldHud.tick <= 250 && heldHud.sides[side].name[0];
    if (valid)
        caption = heldHud.sides[side];
    ReleaseSRWLockShared(&heldHudLock);
    H2HandLayout::Hand live;
    return valid && H2HandLayout::ReadHand(image, player, side, reader, live) && live.active &&
           live.reference == caption.reference;
}
void EndViewerLighting() {
    viewerLightingPass = false;
}
void BeginViewerLighting(std::uintptr_t renderer) {
    if (!meshLightingChecked)
        InstallMeshLighting(renderer);
    viewerLightingPass = H2ViewerColourTrampoline != nullptr;
}
void UseAuthoredShellColour(std::uintptr_t renderer, std::uintptr_t geometry) {
    if (!geometry) {
        shellColours = {};
        return;
    }
    const auto slot = std::find_if(shellColours.begin(), shellColours.end(),
                                   [](const ShellColour& entry) { return !entry.draw; });
    if (slot == shellColours.end())
        return;
    // The template is outside the lit world. Use the same original PRM
    // colours as the weapon viewer, restricted to this queued shell mesh.
    if (!meshLightingChecked)
        InstallMeshLighting(renderer);
    std::uintptr_t manager = 0, base = 0, draw = 0;
    std::uint16_t id = 0;
    if (!H2ViewerColourTrampoline || !Read(geometry + 0x5A, id) || !(id &= 0x7fffu) ||
        !Read(renderer + 0xB1, manager) || !manager)
        return;
    const auto entry = manager + 0x1FF8u + id * 0x3cu;
    if (Read(entry, base) && base == geometry && Read(entry + 0x14, draw) && draw)
        *slot = {renderer, geometry, draw, id};
}
bool IsPreviewCamera(std::uintptr_t camera) {
    return camera && camera == previewCamera && Active();
}
bool Place(std::uintptr_t camera, const CameraPose& eye, float units, std::uint64_t pair) {
    if (!IsPreviewCamera(camera) || Scene() != sceneOwner || !ValidatePose(eye, .05f))
        return false;
    RingView ring;
    CameraPose preview;
    std::uintptr_t cameraGeometry = 0;
    if (!WristView(units, ring) || !Geometry(camera, modelParent, cameraGeometry) ||
        !Read(cameraGeometry, preview) || !ValidatePose(preview, .05f))
        return false;
    const auto across = Map(eye, preview, eye.basis.right);
    const auto up = Map(eye, preview, eye.basis.up);
    const auto forward = Map(eye, preview, eye.basis.forward);
    if (!pair || layoutPair != pair) {
        layoutPair = pair;
        spin = float(GetTickCount() % 6000u) * (2 * pi / 6000.f);
        ringRadius = shown < 2 ? 0.f : std::clamp(.045f + .010f * shown, .065f, .115f);
        for (unsigned i = 0; i < count; ++i) {
            auto& entry = entries[i];
            entry.drawVisible = entry.visible && !TakenInWorld(entry.reference);
            entry.drawHand = HoldingHand(entry.reference);
            entry.drawFocused = entry.visible && entry.source == selected && entry.drawHand < 0;
            entry.drawPhase = entry.phase;
            entry.drawLift = entry.lift;
        }
    }
    const float radius = ringRadius * units;
    auto centerFromEye = Subtract(ring.center, eye.position);
    const float centerDepth = Dot(centerFromEye, eye.basis.forward);
    if (centerDepth > -.05f * units) {
        const float depthRadius =
            radius * std::hypot(Dot(ring.across, eye.basis.forward), Dot(ring.ahead, eye.basis.forward));
        const float minDepth = depthRadius + (.09f + focusLiftMetres) * units;
        if (centerDepth < minDepth)
            centerFromEye = Add(centerFromEye, Scale(eye.basis.forward, minDepth - centerDepth));
    }
    const auto center = Map(eye, preview, centerFromEye);
    Vec3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    for (unsigned i = 0; i < count; ++i) {
        const auto& entry = entries[i];
        std::uintptr_t geometry = 0;
        if (!entry.model || !Geometry(entry.model, modelParent, geometry))
            continue;
        if (!entry.drawVisible) {
            HideWidget(entry.model, 4);
            continue;
        }
        Vec3 position;
        Basis basis;
        if (entry.drawHand >= 0) {
            const auto side = static_cast<unsigned>(entry.drawHand);
            CameraPose wrist;
            NativeRig::ArmPose arm;
            if (!WristPose(side, wrist, &arm)) {
                HideWidget(entry.model, 4);
                continue;
            }
            const auto delta = Subtract(wrist.position, eye.position);
            if (Dot(delta, eye.basis.forward) < .12f * units) {
                HideWidget(entry.model, 4);
                continue;
            }
            const float scale = NativeWeaponScale::ModelFactor(entry.source);
            const auto& grip = entry.gripLocal;
            // ZIKHAND puts the authored item marker on the wrist's right
            // axis. Its two mirrored sockets rotate about that same axis.
            const float mirror = side ? 1.f : -1.f;
            const Basis socket = (entry.hasStockGrip || entry.firearm)
                                     ? Basis{wrist.basis.right, Scale(wrist.basis.forward, mirror),
                                             Scale(wrist.basis.up, mirror)}
                                     : wrist.basis;
            const auto axis = [&](Vec3 v) {
                const Vec3 local{Dot(v, grip.basis.right), Dot(v, grip.basis.up), Dot(v, grip.basis.forward)};
                return Map(eye, preview, NativeBody::Transform(socket, local));
            };
            basis = {axis({0, 0, 1}), axis({0, 1, 0}), axis({1, 0, 0})};
            if (H2WeaponScalePolicy::CustomAdjustments && entry.hasFirearmGrip) {
                const auto palm = H2FirearmGrip::Palm(wrist, units, arm.fingers, arm.fingersValid);
                const auto held = H2FirearmGrip::Mounted(entry.firearmGrip, wrist, palm, side, scale);
                basis = {Map(eye, preview, held.basis.forward), Map(eye, preview, held.basis.up),
                         Map(eye, preview, held.basis.right)};
                // Match ItemViewer's grip to the first-person camera's held
                // attachment, in mirrored hand space and before perspective.
                const auto height = Scale(wrist.basis.up, (side == 0 ? -.034f : .062f) * units);
                const auto back = Scale(wrist.basis.right, -.022f * units);
                const auto display = Add(held.position, Add(height, back));
                position = Add(preview.position,
                               Scale(Map(eye, preview, Subtract(display, eye.position)), 1.f / scale));
            } else if (H2WeaponScalePolicy::CustomAdjustments && entry.firearm) {
                // The standard H2 weapon meshes face along model +Z. Use
                // the authored marker even if a separate muzzle node is absent.
                const auto barrel = Map(eye, preview, wrist.basis.right);
                const auto top = Map(eye, preview, Scale(wrist.basis.up, side == 0 ? -1.f : 1.f));
                basis = {barrel, top, Cross(top, barrel)};
                position = Subtract(Add(preview.position, Scale(Map(eye, preview, delta), 1.f / scale)),
                                    NativeBody::Transform(basis, grip.position));
            } else {
                position = Subtract(Add(preview.position, Map(eye, preview, delta)),
                                    NativeBody::Transform(basis, grip.position));
            }
        } else {
            const auto offset =
                Map(eye, preview,
                    SlotOffset(ring, entry.drawPhase, radius, entry.drawLift * focusLiftMetres * units));
            // Scale the eye-to-slot vector for the small display models.
            const float scale = entry.previewScale / (1.f + .25f * entry.drawLift);
            position = Add(preview.position, Scale(Add(center, offset), scale));
            const float turn = entry.drawFocused ? spin : entry.drawPhase * .3f + .65f;
            const auto face = Add(Scale(forward, std::cos(turn)), Scale(across, std::sin(turn)));
            basis = {face, up, Cross(up, face)};
        }
        if (!Move(entry.model, {basis, position}))
            continue;
        low = {std::min(low.x, position.x), std::min(low.y, position.y), std::min(low.z, position.z)};
        high = {std::max(high.x, position.x), std::max(high.y, position.y), std::max(high.z, position.z)};
        if (entry.flashlight.mesh && Geometry(entry.flashlight.mesh, modelParent, geometry)) {
            const auto& local = entry.flashlightLocal;
            const auto transform = [&](Vec3 v) { return NativeBody::Transform(basis, v); };
            Move(entry.flashlight.mesh,
                 {{transform(local.basis.forward), transform(local.basis.up), transform(local.basis.right)},
                  Add(position, transform(local.position))});
        }
    }
    PlaceViewerLights(low, high);
    return true;
}
} // namespace NativeInventory
