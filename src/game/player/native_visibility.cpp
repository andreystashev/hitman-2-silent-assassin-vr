#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#include <windows.h>
#include <d3d8.h>
#include "shared/h2_exe_profile.hpp"
#include "MinHook.h"
#include "native_visibility.hpp"
#include "native_coat_fix.hpp"
#include "native_camera.hpp"
#include "game/interaction/native_grip.hpp"
#include "native_head_skin_torso.hpp"
#include "game/interaction/native_inventory.hpp"
#include "native_rig_math.hpp"
#include "game/interaction/native_weapon.hpp"
#include "game/interaction/h2_weapon_scale_math.hpp"
#include "game/interaction/native_world_items.hpp"
#include "render/h2_renderer_backend.hpp"
#include "render/h2_glass_reflection.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "h2_skeleton.hpp"
#include "game/vr_bridge.hpp"
#include <atomic>
#include <array>
#include <cstring>

static_assert(sizeof(void*) == 4, "H2 body primitive visibility requires x86");
extern "C" {
void* H2BodyLodTrampoline = nullptr;
void* H2QueueContinue = nullptr;
void* H2QueueReject = nullptr;
volatile LONG H2InvalidDrawQueues = 0;
void* H2TiePositionsTrampoline = nullptr;
void __cdecl H2BodyLodSelect(const std::uint32_t*);
void __cdecl H2SuitTiePositions(std::uint32_t*);
}
namespace {
std::uintptr_t image = 0, renderer = 0;
std::uintptr_t shellSubmit = 0;
std::atomic<bool> installed{false};
std::atomic<std::uint64_t> candidates{0}, worldBody{0}, rejected{0};
std::atomic<std::uintptr_t> lastPlayer{0};
std::atomic<unsigned> nativeLod{0}, selectedLod{0};
std::atomic<std::uint64_t> tieDraws{0}, shellDraws{0};
struct BodySubmission {
    std::uint64_t pair = 0;
    std::uintptr_t player = 0, scene = 0;
    unsigned eye = 0;
};
thread_local BodySubmission bodySubmission;
thread_local std::uintptr_t submittedTie = 0;
using IndexedDraw = decltype(IDirect3DDevice8Vtbl::DrawIndexedPrimitive);
IndexedDraw originalCartridgeDraw = nullptr;
bool openGlCartridges = false;
struct CartridgeDraws {
    std::uint64_t pair = 0;
    unsigned eye = 0, count = 0;
    std::uintptr_t scene = 0;
    struct Entry {
        std::uintptr_t draw = 0;
        bool trim = false;
    };
    std::array<Entry, 14> entries{};
    bool selected = false, trim = false;
};
thread_local CartridgeDraws cartridgeDraws;
thread_local std::uintptr_t opaqueAmmoGeometry = 0;
thread_local bool detachedMagazine = false;
template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T got = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), &value, sizeof value,
                             &got) &&
           got == sizeof value;
}
struct SkeletonReader {
    template <class T> bool operator()(std::uintptr_t at, T& value) const { return Read(at, value); }
    bool ReadDefinitions(std::uintptr_t at, H2Skeleton::Definition* definitions, unsigned count) const {
        const auto size = count * sizeof(*definitions);
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), definitions, size,
                                 &got) &&
               got == size;
    }
};
bool Match(std::uintptr_t at, const unsigned char* expected, std::size_t size) {
    unsigned char bytes[32]{};
    SIZE_T got = 0;
    return size <= sizeof bytes &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), bytes, size, &got) &&
           got == size && !std::memcmp(bytes, expected, size);
}
// Both D3D submission paths chain 20-byte entries into buckets. The native
// array ends immediately before the draw block allocator. Entry 2048 would
// overwrite its block count, cursor and first pointer. Buckets hold pointers
// until the pass ends, so extra entries must never move or alias another
// manager. Native reset clears the count and the bucket heads for reuse.
namespace H2DrawList {
constexpr unsigned NativeCount = 2048, ExtraCount = 6144;
struct Entry {
    std::uint32_t words[5];
};
static_assert(0xc064 + sizeof(Entry) * NativeCount == 0x16064);
struct Extension {
    std::atomic<std::uintptr_t> owner{0};
    Entry entries[ExtraCount]{};
};
static Extension extensions[8];
static std::atomic<unsigned> extended{0}, skipped{0};
static std::atomic<bool> installed{false};
extern "C" {
void* H2ListNative[2]{};
void* H2ListInsert[2]{};
void* H2ListFull[2]{};
__attribute__((used, force_align_arg_pointer)) Entry* __cdecl H2ListExtra(unsigned index,
                                                                          std::uintptr_t manager) {
    const unsigned slot = index - NativeCount;
    if (manager && slot < ExtraCount) {
        for (auto& pool : extensions) {
            auto owner = pool.owner.load(std::memory_order_relaxed);
            if (!owner && pool.owner.compare_exchange_strong(owner, manager))
                owner = manager;
            if (owner != manager)
                continue;
            extended.fetch_add(1, std::memory_order_relaxed);
            return &pool.entries[slot];
        }
    }
    skipped.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
}
}
// At LEA, ECX is the manager, EDX the index, EAX the index times five.
// Keep ECX and EDX for the increment/link sequence, replacing only the
// destination in EAX when the native array is full. The second
// loop also restores EDI from its stack before advancing to the next entry.
#define H2_LIST_ROUTE(offset, restore)                                                                       \
    "cmpl $2048,%edx\n\tjae 1f\n\tjmp *_H2ListNative" offset "\n\t"                                          \
    "1: pushl %ecx\n\tpushl %edx\n\tcall _H2ListExtra\n\tpopl %edx\n\tpopl %ecx\n\t"                         \
    "testl %eax,%eax\n\tjz 2f\n\tjmp *_H2ListInsert" offset "\n\t"                                           \
    "2: " restore "jmp *_H2ListFull" offset "\n\t"
__attribute__((naked)) void First() {
    __asm__ __volatile__(H2_LIST_ROUTE("", ""));
}
__attribute__((naked)) void Second() {
    __asm__ __volatile__(H2_LIST_ROUTE("+4", "movl 0x10(%esp),%edi\n\t"));
}
#undef H2_LIST_ROUTE
bool VerifyLists(std::uintptr_t first, std::uintptr_t second) {
    constexpr unsigned char insert[] = {0x8b, 0x91, 0x60, 0xc0, 0,    0,    0x8d, 4,    0x92, 0x8d, 0x84,
                                        0x81, 0x64, 0xc0, 0,    0,    0x42, 0x89, 0x91, 0x60, 0xc0, 0,
                                        0,    0x8b, 0x4d, 8,    0x8b, 0x14, 0xb9, 0x89, 0x10};
    constexpr unsigned char tail1[] = {0x8b, 0x4d, 8,    0x8b, 0x54, 0x24, 0x18, 0x89, 4,    0xb9,
                                       0x8b, 0x4c, 0x24, 0x10, 0x89, 0x70, 0xc,  0x89, 0x50, 4,
                                       0x89, 0x48, 0x10, 0x8b, 0x53, 0x4c, 0x8b, 0x46, 8};
    constexpr unsigned char tail2[] = {0x8b, 0x4d, 8,    0x8b, 0x54, 0x24, 0x1c, 0x89, 4,    0xb9, 0x8b,
                                       0x4c, 0x24, 0x20, 0x8b, 0x7c, 0x24, 0x10, 0x89, 0x70, 0xc,  0x89,
                                       0x50, 4,    0x89, 0x48, 0x10, 0xff, 0x4c, 0x24, 0x30};
    return Match(first, insert, sizeof insert) && Match(second, insert, sizeof insert) &&
           Match(first + sizeof insert, tail1, sizeof tail1) &&
           Match(second + sizeof insert, tail2, sizeof tail2);
}
bool Install(std::uintptr_t base, H2RendererProfile::Build build) {
    if (build != H2RendererProfile::Build::GogD3D && build != H2RendererProfile::Build::SteamD3D)
        return false;
    const auto first = H2RendererProfile::Rva(build, 0x1bd7b),
               second = H2RendererProfile::Rva(build, 0x1bea2);
    if (!first || !second || !VerifyLists(base + first, base + second))
        return false;
    void* sites[] = {reinterpret_cast<void*>(base + first + 9), reinterpret_cast<void*>(base + second + 9)};
    H2ListInsert[0] = reinterpret_cast<void*>(base + first + 16);
    H2ListInsert[1] = reinterpret_cast<void*>(base + second + 16);
    // Resume at the next primitive (first loop) or the remaining-count
    // decrement (second loop), without linking or incrementing the list.
    H2ListFull[0] = reinterpret_cast<void*>(base + first + 54);
    H2ListFull[1] = reinterpret_cast<void*>(base + second + 58);
    if (MH_CreateHook(sites[0], reinterpret_cast<void*>(&First), &H2ListNative[0]) != MH_OK)
        return false;
    if (MH_CreateHook(sites[1], reinterpret_cast<void*>(&Second), &H2ListNative[1]) != MH_OK) {
        MH_RemoveHook(sites[0]);
        return false;
    }
    if (MH_EnableHook(sites[0]) == MH_OK && MH_EnableHook(sites[1]) == MH_OK) {
        installed = true;
        return true;
    }
    MH_RemoveHook(sites[1]);
    MH_RemoveHook(sites[0]);
    return false;
}
} // namespace H2DrawList

// RenderD3D creates six queues of 0x2010 bytes. Type 8 is explicitly
// routed to queue 5 regardless of its layer. Every other draw indexes the
// queue array with the second word of the primitive. Check it before any
// allocation and use the renderer's own null-result path for invalid data.
__attribute__((naked)) void DrawQueueHook() {
    __asm__ __volatile__("cmpw $5,2(%esi,%ebx)\n\tjbe 1f\n\t"
                         "cmpw $8,(%esi,%ebx)\n\tje 1f\n\t"
                         "lock incl _H2InvalidDrawQueues\n\tjmp *_H2QueueReject\n\t"
                         "1: jmp *_H2QueueContinue\n\t");
}
bool VerifyQueue(std::uintptr_t entry) {
    constexpr unsigned char load[] = {0x66, 0x83, 0x7c, 0x1e, 2,    0,    0x8d,
                                      0x44, 0x1e, 2,    0x89, 0x44, 0x24, 0x1c};
    constexpr unsigned char type[] = {0x66, 0x83, 0x3c, 0x1e, 8, 0x75, 0x0d, 0x8b, 0x85,
                                      0xa1, 0,    0,    0,    5, 0x50, 0xa0, 0,    0};
    constexpr unsigned char index[] = {0x69, 0xc0, 0x10, 0x20, 0, 0, 0x03, 0xc1,
                                       0x81, 0x78, 0x0c, 0,    8, 0, 0};
    constexpr unsigned char reject[] = {0x5f, 0x5e, 0x5d, 0x33, 0xc0, 0x5b, 0x83, 0xc4, 0x2c, 0xc2, 0x14, 0};
    return entry && Match(entry + 0x2d, load, sizeof load) && Match(entry + 0x2f4, type, sizeof type) &&
           Match(entry + 0x315, index, sizeof index) && Match(entry + 0x3bf, reject, sizeof reject);
}
bool InstallQueueGuard(H2RendererProfile::Build build) {
    const auto rva = H2RendererProfile::Rva(build, 0x13820);
    const auto entry = renderer + rva;
    if (!rva || !VerifyQueue(entry))
        return false;
    auto* site = reinterpret_cast<void*>(entry + 0x2d);
    H2QueueReject = reinterpret_cast<void*>(entry + 0x3bf);
    if (MH_CreateHook(site, reinterpret_cast<void*>(&DrawQueueHook), &H2QueueContinue) != MH_OK)
        return false;
    if (MH_EnableHook(site) == MH_OK)
        return true;
    MH_RemoveHook(site);
    H2QueueContinue = nullptr;
    return false;
}
bool Verify(std::uintptr_t base, bool gl) {
    const auto rva = H2RendererProfile::Rva(H2RendererProfile::Identify(reinterpret_cast<HMODULE>(base)),
                                            gl ? 0xe2fcu : 0x135fcu);
    if (!rva)
        return false;
    const auto site = base + rva;
    // Both supported renderers have exactly the same submission ABI. At this
    // seam [ESP]=LOD,[ESP+4]=draw, ESI=scene, EDI=base and [ESP+28h]=modifier.
    const unsigned char submission[] = {0x8b, 0x8e, 0xb1, 0, 0, 0, 0x57, 0xe8, 0x08, 0x27, 0, 0};
    const unsigned char lodSource[] = {0x8b, 0x44, 0x24, 0x20, 0x8b, 0x88, 0x52, 2, 0, 0,    0x85, 0xc9, 0x7c,
                                       0x0c, 0x33, 0xc9, 0x8a, 0x88, 0x52, 2,    0, 0, 0x53, 0x51, 0xeb};
    return Match(site, submission, sizeof submission) && Match(site - 0x4b, lodSource, sizeof lodSource);
}
__attribute__((naked)) void BodyLodHook() {
    __asm__ __volatile__("pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"
                         "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tsubl $12,%esp\n\tpushl %eax\n\t"
                         "call _H2BodyLodSelect\n\taddl $16,%esp\n\tfxrstor (%esp)\n\tmovl 512(%esp),%esp\n\t"
                         "popal\n\tpopfl\n\tjmp *_H2BodyLodTrampoline\n\t");
}
__attribute__((naked)) void TiePositionsHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $544,%esp\n\tandl $-16,%esp\n\t"
        "fxsave (%esp)\n\tmovl %eax,512(%esp)\n\tfninit\n\tsubl $12,%esp\n\tpushl %eax\n\t"
        "call _H2SuitTiePositions\n\taddl $16,%esp\n\tfxrstor (%esp)\n\tmovl 512(%esp),%esp\n\t"
        "popal\n\tpopfl\n\tjmp *_H2TiePositionsTrampoline\n\t");
}
bool InstallTiePositions() {
    // ZCloth is in ESI. The native vertex attribute call copies the position stream from EAX.
    constexpr unsigned char submit[] = {0x8b, 0x00, 0x51, 0x8b, 0x4e, 0x78, 0x8b, 0x09,
                                        0x8d, 0x04, 0x81, 0x8b, 0x4d, 0xc8, 0x50, 0x6a,
                                        0x01, 0x51, 0x8b, 0x4d, 0x0c, 0xff, 0x52, 0x48};
    const auto entry = image + (H2ExeProfile::IsSteam() ? 0x360afu : 0x3792fu);
    if (!Match(entry, submit, sizeof submit))
        return false;
    auto* site = reinterpret_cast<void*>(entry + 14);
    if (MH_CreateHook(site, reinterpret_cast<void*>(&TiePositionsHook), &H2TiePositionsTrampoline) != MH_OK)
        return false;
    if (MH_EnableHook(site) == MH_OK)
        return true;
    MH_RemoveHook(site);
    H2TiePositionsTrampoline = nullptr;
    return false;
}
struct Attachment {
    unsigned reference = 0, bone = 0;
    std::array<float, 12> transform{};
};
static_assert(sizeof(Attachment) == 0x38);
using RenderAttachments = void(__thiscall*)(void*, void*, void*, void*, void*, const void*, const void*,
                                            unsigned, unsigned);
RenderAttachments renderAttachments = nullptr;
using GeometryReference = unsigned(__thiscall*)(void*, void*);
GeometryReference geometryReference = nullptr;
bool ColtCartridgeMesh(std::uintptr_t geometry) {
    std::uintptr_t system = 0, render = 0, resources = 0;
    std::uint32_t mesh = 0, indexStream = 0, count = 0;
    std::uint16_t vertices = 0;
    std::array<std::uint16_t, 42> strip{};
    return Read(image + H2ExeProfile::Rva(0x2a8c64), system) && Read(system + 0x18a0, render) &&
           Read(render + 0x20, resources) && Read(geometry + 0x68, mesh) && mesh &&
           Read(resources + mesh + 0x16, vertices) && vertices == 144 &&
           Read(resources + mesh + 0x48, count) && count == 240 &&
           Read(resources + mesh + 0x44, indexStream) && indexStream &&
           Read(resources + indexStream, strip) && strip[0] == 1 && strip[1] == 238 && strip[41] == 24 &&
           std::all_of(strip.begin() + 2, strip.begin() + 41, [](unsigned index) { return index < 24; });
}
void MarkCartridgeDraw(std::uintptr_t scene, std::uintptr_t geometry, bool trim) {
    std::uint16_t id = 0;
    std::uintptr_t manager = 0, base = 0, draw = 0;
    if (cartridgeDraws.count == cartridgeDraws.entries.size() || !Read(geometry + 0x5a, id) ||
        !(id &= 0x7fffu) || !Read(scene + 0xb1, manager) || !manager)
        return;
    const auto cache = manager + 0x1ff8u + id * 0x3cu;
    if (Read(cache, base) && base == geometry && Read(cache + 0x14, draw) && draw)
        cartridgeDraws.entries[cartridgeDraws.count++] = {draw, trim};
}
HRESULT STDMETHODCALLTYPE CartridgeDrawHook(IDirect3DDevice8* device, D3DPRIMITIVETYPE type, UINT minIndex,
                                            UINT vertices, UINT start, UINT primitives) {
    static thread_local H2Glass::Surface previous;
    const H2Glass::Surface mesh{device, type, minIndex, vertices, start, primitives};
    const bool repeat = mesh.SameMesh(previous);
    previous = mesh;
    const auto ammoGeometry = opaqueAmmoGeometry;
    opaqueAmmoGeometry = 0;
    if (ammoGeometry) {
        auto* api = device->lpVtbl;
        DWORD blend = 0, write = 0;
        const bool saved = SUCCEEDED(api->GetRenderState(device, D3DRS_ALPHABLENDENABLE, &blend)) &&
                           SUCCEEDED(api->GetRenderState(device, D3DRS_ZWRITEENABLE, &write));
        if (saved) {
            api->SetRenderState(device, D3DRS_ALPHABLENDENABLE, FALSE);
            api->SetRenderState(device, D3DRS_ZWRITEENABLE, TRUE);
            NativeCoatFix::RecordAmmoDepth(device, ammoGeometry, type, minIndex, vertices, start, primitives);
        }
        const auto result = originalCartridgeDraw(device, type, minIndex, vertices, start, primitives);
        if (saved) {
            api->SetRenderState(device, D3DRS_ALPHABLENDENABLE, blend);
            api->SetRenderState(device, D3DRS_ZWRITEENABLE, write);
        }
        return result;
    }
    if (detachedMagazine) {
        // The stock light probe still points into the magazine well.
        // Give the displaced clip a minimum of ambient light. Keep the
        // game's diffuse texture, reflection pass and UVs intact.
        auto* api = device->lpVtbl;
        DWORD lit = 0, ambient = 0;
        if (SUCCEEDED(api->GetRenderState(device, D3DRS_LIGHTING, &lit)) && lit &&
            SUCCEEDED(api->GetRenderState(device, D3DRS_AMBIENT, &ambient)) && !(ambient & 0x00ffffffu) &&
            SUCCEEDED(api->SetRenderState(device, D3DRS_AMBIENT, 0xff808080u))) {
            const auto result = originalCartridgeDraw(device, type, minIndex, vertices, start, primitives);
            api->SetRenderState(device, D3DRS_AMBIENT, ambient);
            return result;
        }
    }
    if (!cartridgeDraws.selected) {
        D3DMATRIX texture;
        D3DTRANSFORMSTATETYPE layer{};
        if (repeat && !detachedMagazine && H2Glass::Reflection(device, layer, texture)) {
            const auto frame = NativeCamera::CurrentFrame();
            if (frame.cameraApplied && NativeCameraMath::ValidateBasis(frame.eyePose.basis)) {
                const auto fixed = H2Glass::Stationary(texture, frame.eyePose.basis);
                auto* api = device->lpVtbl;
                if (SUCCEEDED(api->SetTransform(device, layer, &fixed))) {
                    const auto result =
                        originalCartridgeDraw(device, type, minIndex, vertices, start, primitives);
                    api->SetTransform(device, layer, &texture);
                    return result;
                }
            }
        }
        return originalCartridgeDraw(device, type, minIndex, vertices, start, primitives);
    }
    cartridgeDraws.selected = false;
    // Borrowed magazines and bolts retain the stock material stages.
    if (!cartridgeDraws.trim)
        return originalCartridgeDraw(device, type, minIndex, vertices, start, primitives);
    if (type != D3DPT_TRIANGLESTRIP || primitives != 236)
        return D3D_OK;
    primitives = 37;
    ++shellDraws;
    // This original Clip is submitted outside the world light cache. Its
    // cached diffuse factor is black. Use its bound cartridge texture for this
    // draw and restore the native stages before the next mesh.
    auto* api = device->lpVtbl;
    IDirect3DBaseTexture8* texture = nullptr;
    DWORD operation = 0, argument = 0, nextStage = 0, pixelShader = 0;
    const bool unlit = SUCCEEDED(api->GetPixelShader(device, &pixelShader)) && !pixelShader &&
                       SUCCEEDED(api->GetTextureStageState(device, 0, D3DTSS_COLOROP, &operation)) &&
                       SUCCEEDED(api->GetTextureStageState(device, 0, D3DTSS_COLORARG1, &argument)) &&
                       SUCCEEDED(api->GetTextureStageState(device, 1, D3DTSS_COLOROP, &nextStage)) &&
                       SUCCEEDED(api->GetTexture(device, 0, &texture)) && texture;
    if (texture)
        texture->lpVtbl->Release(texture);
    if (unlit) {
        api->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        api->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        api->SetTextureStageState(device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    }
    const auto result = originalCartridgeDraw(device, type, minIndex, vertices, start, primitives);
    if (unlit) {
        api->SetTextureStageState(device, 0, D3DTSS_COLORARG1, argument);
        api->SetTextureStageState(device, 0, D3DTSS_COLOROP, operation);
        api->SetTextureStageState(device, 1, D3DTSS_COLOROP, nextStage);
    }
    return result;
}
void DrawShell(void* scene, std::uintptr_t player, const NativeCamera::Frame& frame) {
    using namespace NativeCameraMath;
    if (!shellSubmit)
        return;
    // Sample once after the native skeleton solve. Only the camera-space
    // projection changes between the two submissions, even on a grip edge.
    struct ReloadPair {
        std::uint64_t pair = 0;
        std::uintptr_t actor = 0;
        unsigned count = 0;
        NativeWeapon::ReloadCartridges parts{};
    };
    thread_local ReloadPair cached;
    if (cached.pair != frame.pair || cached.actor != player) {
        cached.pair = frame.pair;
        cached.actor = player;
        cached.count = NativeWeapon::BreakShellPoses(player, cached.parts, frame.pair);
    }
    const auto& shells = cached.parts;
    const auto count = cached.count;
    std::uintptr_t table = 0, method = 0;
    if (!count || !Read(reinterpret_cast<std::uintptr_t>(scene), table) || !Read(table + 0x174, method) ||
        method != shellSubmit)
        return;
    struct Drawn {
        std::uint64_t pair = 0;
        unsigned eye = 0;
    };
    thread_local Drawn last;
    if (last.pair == frame.pair && last.eye == frame.eye)
        return;
    last = {frame.pair, frame.eye};
    cartridgeDraws = {};
    cartridgeDraws.pair = frame.pair;
    cartridgeDraws.eye = frame.eye;
    cartridgeDraws.scene = reinterpret_cast<std::uintptr_t>(scene);
    const auto local = [&](Vec3 vector) {
        return Vec3{Dot(vector, frame.eyePose.basis.right), Dot(vector, frame.eyePose.basis.up),
                    Dot(vector, frame.eyePose.basis.forward)};
    };
    using Submit = void(__thiscall*)(void*, void*, const Basis*, const Vec3*);
    std::uintptr_t lastClip = 0;
    bool clipValid = false;
    for (unsigned i = 0; i < count; ++i) {
        const auto& world = shells[i].pose;
        const auto clip = shells[i].cylinderClip;
        const auto geometry = clip              ? clip
                              : shells[i].model ? shells[i].model
                                                : NativeWorldItems::ShotgunShellGeometry();
        if (!geometry)
            continue;
        if (clip && clip != lastClip) {
            lastClip = clip;
            clipValid = (originalCartridgeDraw || openGlCartridges) && ColtCartridgeMesh(clip);
        }
        if (clip && !clipValid)
            continue;
        Basis basis{local(world.basis.forward), local(world.basis.up), local(world.basis.right)};
        auto position = local(Subtract(world.position, frame.eyePose.position));
        if (clip) {
            // The strip starts with the top cartridge. Move its own centre
            // to the grip or chamber and retain the Colt material and UVs.
            const auto right = basis.up, up = basis.right;
            basis = {Cross(right, up), up, right};
            position = Subtract(position, Add(Scale(basis.up, 2.5855f), Scale(basis.forward, 1.2106f)));
        } else if (!shells[i].model) {
            // The shotgun shell's authored origin is at its rim.
            position = Add(position, Scale(basis.right, 2.83f));
        }
        const bool valid =
            shells[i].model ? H2WeaponScaleMath::ValidBasis(basis) : ValidateBasis(basis, .05f);
        if (!valid || !Finite(position) || position.z <= 0.f)
            continue;
        reinterpret_cast<Submit>(method)(scene, reinterpret_cast<void*>(geometry), &basis, &position);
        // A loose shotgun shell also owns this pose. Do not let the
        // general weapon setter remount it to an inventory or gun mesh.
        MarkCartridgeDraw(reinterpret_cast<std::uintptr_t>(scene), geometry, clip != 0);
        NativeInventory::UseAuthoredShellColour(reinterpret_cast<std::uintptr_t>(scene), geometry);
        if (!clip)
            ++shellDraws;
    }
}
unsigned TieReference(std::uintptr_t player, std::uintptr_t& cloth) {
    std::uintptr_t outfit = 0, name = 0, system = 0, db = 0;
    char outfitName[8]{}, clothName[4]{};
    unsigned vertices = 0;
    if (!Read(player + 0x1148, outfit) || !Read(outfit + 4, name) || !Read(name, outfitName) ||
        std::memcmp(outfitName, "Hitman2", sizeof outfitName) || !Read(player + 0x114c, cloth) ||
        !Read(cloth + 4, name) || !Read(name, clothName) || std::memcmp(clothName, "Tie", sizeof clothName) ||
        !Read(cloth + 0x40, vertices) || vertices != NativeHeadSkinTorso::SuitTieVertices{}.size() ||
        !Read(image + H2ExeProfile::Rva(0x2a8c64), system) || !Read(system + 0x98, db) || !db)
        return 0;
    return geometryReference(reinterpret_cast<void*>(db), reinterpret_cast<void*>(cloth));
}
bool FollowChest(std::uintptr_t player, const NativeCamera::Frame& frame,
                 NativeCameraMath::CameraPose& root) {
    using namespace NativeCameraMath;
    if (frame.firstPersonSequence || !ValidatePose(root, .05f))
        return false;
    struct Sample {
        std::uint64_t pair = 0;
        std::uintptr_t player = 0;
        CameraPose correction{};
        bool valid = false;
    };
    static thread_local Sample sample;
    if (sample.pair != frame.pair || sample.player != player) {
        sample = {};
        sample.pair = frame.pair;
        sample.player = player;
        const SkeletonReader read;
        H2Skeleton::Metadata skeleton;
        std::uintptr_t posed = 0;
        if (!H2Skeleton::Load(image, player, read, skeleton) ||
            !H2Skeleton::Animated(image, skeleton, read, posed))
            return false;
        const auto chest = skeleton.Find("SPINE_1"), neck = skeleton.Find("NECK");
        if (chest >= skeleton.count || neck >= skeleton.count || skeleton.definition[neck].parent != chest)
            return false;
        CameraPose standingChest, posedChest;
        Vec3 pivot;
        if (!Read(skeleton.standing + chest * sizeof(CameraPose), standingChest) ||
            !Read(posed + chest * sizeof(CameraPose), posedChest) ||
            !Read(posed + neck * sizeof(CameraPose) + offsetof(CameraPose, position), pivot))
            return false;
        Vec3 retraction{}, standingNeck, standingHead, leftEye, rightEye;
        const auto head = skeleton.Find("HEAD"), left = skeleton.Find("LEFT_EYE"),
                   right = skeleton.Find("RIGHT_EYE");
        const auto standing = [&](unsigned bone, Vec3& position) {
            return bone < skeleton.count &&
                   Read(skeleton.standing + bone * sizeof(CameraPose) + offsetof(CameraPose, position),
                        position);
        };
        if (standing(neck, standingNeck) && standing(head, standingHead) && standing(left, leftEye) &&
            standing(right, rightEye)) {
            retraction =
                NativeHeadSkinTorso::NeckRetraction(pivot, standingNeck, Scale(Add(leftEye, rightEye), .5f),
                                                    standingHead, NativeGrip::UnitsPerMetre());
            if (frame.upperBodyValid)
                retraction = NativeHeadSkinTorso::CollarOffset(pivot, standingNeck, frame.upperBodyOffset,
                                                               NativeGrip::UnitsPerMetre(), retraction);
        }
        sample.valid = NativeHeadSkinTorso::AttachmentCorrection(standingChest, posedChest, pivot,
                                                                 sample.correction, retraction);
    }
    if (!sample.valid)
        return false;
    root = NativeRigMath::ToWorld(root, {sample.correction.basis, sample.correction.position});
    return true;
}
unsigned FindSuitTie(std::uintptr_t modifier, std::uintptr_t player, unsigned& count, std::uintptr_t& cloth) {
    std::uintptr_t ownedModifier = 0, table = 0;
    unsigned mode = 0, lod = 0;
    if (!Read(player, table) || table != image + H2ExeProfile::Rva(0x258b60) ||
        !Read(player + 0x6c, ownedModifier) || ownedModifier != modifier || !Read(player + 0x11f0, mode) ||
        mode != 1 || !Read(modifier + 0x252, lod) || lod != 3 || !Read(modifier + 0x221, count) || count >= 8)
        return 0;
    const auto reference = TieReference(player, cloth);
    if (!reference)
        return 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned current = 0;
        if (!Read(modifier + 0x61 + i * sizeof(Attachment), current) || current == reference)
            return 0;
    }
    return reference;
}
void __fastcall RenderAttachmentsHook(void* self, void*, void* actor, void* scene, void* camera, void* pose,
                                      const void* basis, const void* position, unsigned primitive,
                                      unsigned token) {
    const auto frame = NativeCamera::CurrentFrame();
    const auto modifier = reinterpret_cast<std::uintptr_t>(self);
    const auto player = reinterpret_cast<std::uintptr_t>(actor);
    unsigned count = 0;
    std::uintptr_t cloth = 0;
    const bool playerView =
        frame.cameraApplied && frame.pair && frame.pair == bodySubmission.pair &&
        frame.eye == bodySubmission.eye && frame.renderCamera == reinterpret_cast<std::uintptr_t>(camera) &&
        player == bodySubmission.player && reinterpret_cast<std::uintptr_t>(scene) == bodySubmission.scene;
    renderAttachments(self, actor, scene, camera, pose, basis, position, primitive, token);
    if (playerView)
        DrawShell(scene, player, frame);
    const auto reference = playerView ? FindSuitTie(modifier, player, count, cloth) : 0;
    if (!reference)
        return;
    const auto slot = modifier + 0x61;
    Attachment previous;
    if (!Read(slot, previous))
        return;
    // Keep the native bind transform. Apply the torso correction to the draw's
    // root so both the attachment's position and its axes move with the shirt.
    NativeCameraMath::CameraPose root;
    const bool corrected = Read(reinterpret_cast<std::uintptr_t>(basis), root.basis) &&
                           Read(reinterpret_cast<std::uintptr_t>(position), root.position) &&
                           FollowChest(player, frame, root);
    const Attachment tie{reference, 12, {0, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0}};
    const unsigned active = 1;
    std::memcpy(reinterpret_cast<void*>(slot), &tie, sizeof tie);
    std::memcpy(reinterpret_cast<void*>(modifier + 0x221), &active, sizeof active);
    const auto parentTie = submittedTie;
    submittedTie = corrected ? cloth : 0;
    renderAttachments(self, actor, scene, camera, pose, corrected ? &root.basis : basis,
                      corrected ? &root.position : position, primitive, token);
    submittedTie = parentTie;
    unsigned after = 0, atSlot = 0;
    if (Read(modifier + 0x221, after) && Read(slot, atSlot) && atSlot == reference &&
        (after == 0 || after == 1)) {
        std::memcpy(reinterpret_cast<void*>(slot), &previous, sizeof previous);
        std::memcpy(reinterpret_cast<void*>(modifier + 0x221), &count, sizeof count);
    }
    ++tieDraws;
}
bool InstallTie(H2RendererProfile::Build build, bool openGl) {
    const auto reference = H2ExeProfile::Rva(0x24310);
    constexpr unsigned char referenceEntry[] = {0x8b, 0x49, 4, 0xe9};
    if (!reference || !Match(image + reference, referenceEntry, sizeof referenceEntry))
        return false;
    geometryReference = reinterpret_cast<GeometryReference>(image + reference);
    const auto rva = H2RendererProfile::Rva(build, openGl ? 0x1ccb0 : 0x1ea80);
    if (!rva || !geometryReference)
        return false;
    const auto address = renderer + rva;
    constexpr unsigned char entry[] = {0x81, 0xec, 0x88, 0, 0, 0,    0x8b, 0x84,
                                       0x24, 0x8c, 0,    0, 0, 0x8b, 0x15};
    if (!Match(address, entry, sizeof entry))
        return false;
    auto* site = reinterpret_cast<void*>(address);
    if (MH_CreateHook(site, reinterpret_cast<void*>(&RenderAttachmentsHook),
                      reinterpret_cast<void**>(&renderAttachments)) != MH_OK)
        return false;
    if (MH_EnableHook(site) == MH_OK)
        return true;
    MH_RemoveHook(site);
    renderAttachments = nullptr;
    return false;
}

} // namespace

extern "C" void __cdecl H2SuitTiePositions(std::uint32_t* saved) {
    if (!submittedTie || saved[1] != submittedTie)
        return;
    std::uintptr_t instance = 0, positions = 0;
    if (!Read(submittedTie + 0x78, instance) || !Read(instance, positions) || positions != saved[7])
        return;
    static thread_local NativeHeadSkinTorso::SuitTieVertices copy;
    if (Read(positions, copy) && NativeHeadSkinTorso::FitSuitTie(copy))
        saved[7] = reinterpret_cast<std::uintptr_t>(copy.data());
}
extern "C" void __cdecl H2BodyLodSelect(const std::uint32_t* saved) {
    if (!saved || !installed || !VRBridge::Ready())
        return;
    const auto stack = reinterpret_cast<std::uintptr_t>(saved) + 36;
    unsigned lod = 0;
    if (!Read(stack, lod) || lod != 3)
        return;
    const auto frame = NativeCamera::CurrentFrame();
    const auto context = NativeCamera::InputContext();
    if (context != VRIPC::kInputGame && !(context == VRIPC::kInputCinematic && frame.firstPersonSequence))
        return;
    ++candidates;
    nativeLod = selectedLod = lod;
    const auto scene = static_cast<std::uintptr_t>(saved[1]), base = static_cast<std::uintptr_t>(saved[0]);
    std::uintptr_t system = 0, main = 0, view = 0, table = 0, ownedBase = 0, modifier = 0, ownedModifier = 0;
    unsigned mode = 0, modifierLod = 0;
    std::uint8_t action = 1;
    const auto player = NativeCamera::GameplayPlayer();
    const auto tick = NativeCamera::GameplayCameraTick();
    const auto now = GetTickCount();
    const bool okay =
        frame.cameraApplied && frame.pair && frame.eye < 2 && tick && now - tick <= 100 &&
        frame.renderCamera && Read(image + H2ExeProfile::Rva(0x2a8c64), system) &&
        Read(system + 0x170c, main) && main == scene && Read(scene + 0x2f, view) &&
        view == frame.renderCamera && Read(player, table) && table == image + H2ExeProfile::Rva(0x258b60) &&
        Read(player + 8, ownedBase) && ownedBase == base && Read(player + 0x6c, ownedModifier) &&
        Read(stack + 0x28, modifier) && modifier && modifier == ownedModifier &&
        Read(player + 0x11f0, mode) && Read(player + 0x11e0, action) &&
        ((mode == 1 && !action) || (frame.firstPersonSequence && (mode == 1 || mode == 3) && action <= 1)) &&
        Read(modifier + 0x252, modifierLod) && modifierLod == 3;
    if (!okay) {
        ++rejected;
        return;
    }
    // Change only the pending native argument, not modifier+252 or any mesh
    // mask. Every other player's/view's submission retains its native LOD.
    const std::uint32_t worldLod = 0;
    std::memcpy(reinterpret_cast<void*>(stack), &worldLod, sizeof worldLod);
    selectedLod = worldLod;
    lastPlayer = player;
    ++worldBody;
    if (bodySubmission.pair != frame.pair || bodySubmission.eye != frame.eye)
        NativeInventory::UseAuthoredShellColour(scene, 0);
    bodySubmission = {frame.pair, player, scene, frame.eye};
    if (!renderAttachments)
        DrawShell(reinterpret_cast<void*>(scene), player, frame);
}
namespace NativeVisibility {
void MarkMagazineDraw() {
    detachedMagazine = true;
}
void MarkOpaqueAmmoDraw(std::uintptr_t geometry) {
    opaqueAmmoGeometry = geometry;
}
bool TakeOpaqueAmmoDraw() {
    const bool marked = opaqueAmmoGeometry != 0;
    opaqueAmmoGeometry = 0;
    return marked;
}
bool SelectCartridgeDraw(std::uintptr_t scene, std::uintptr_t draw) {
    detachedMagazine = false;
    opaqueAmmoGeometry = 0;
    cartridgeDraws.selected = false;
    if (!draw || scene != cartridgeDraws.scene || !cartridgeDraws.count)
        return false;
    const auto frame = NativeCamera::CurrentFrame();
    if (frame.pair != cartridgeDraws.pair || frame.eye != cartridgeDraws.eye)
        return false;
    const auto end = cartridgeDraws.entries.begin() + cartridgeDraws.count;
    const auto found = std::find_if(cartridgeDraws.entries.begin(), end,
                                    [&](const auto& entry) { return entry.draw == draw; });
    if (found == end)
        return false;
    cartridgeDraws.selected = true;
    cartridgeDraws.trim = found->trim;
    return true;
}
int CartridgeStripIndices(int count, bool triangleStrip) {
    if (!cartridgeDraws.selected)
        return count;
    cartridgeDraws.selected = false;
    if (!cartridgeDraws.trim)
        return count;
    if (!triangleStrip || count != 238)
        return 0;
    ++shellDraws;
    return 39;
}
void InstallCartridgeDraw(IDirect3DDevice8* device) {
    if (originalCartridgeDraw || !device)
        return;
    auto* site = reinterpret_cast<void*>(device->lpVtbl->DrawIndexedPrimitive);
    if (MH_CreateHook(site, reinterpret_cast<void*>(&CartridgeDrawHook),
                      reinterpret_cast<void**>(&originalCartridgeDraw)) != MH_OK)
        return;
    if (MH_EnableHook(site) != MH_OK) {
        MH_RemoveHook(site);
        originalCartridgeDraw = nullptr;
    }
}
bool Install(bool openGlReplay, Log log) {
    if (installed)
        return true;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto module = GetModuleHandleW(openGlReplay ? L"RenderOpenGL.dll" : L"RenderD3D.dll");
    renderer = reinterpret_cast<std::uintptr_t>(module);
    if (!renderer || (openGlReplay && !H2RendererBackend::VerifyOpenGL(module)) ||
        !Verify(renderer, openGlReplay))
        return false;
    openGlCartridges = openGlReplay;
    const auto build = H2RendererProfile::Identify(module);
    const auto shellRva = H2RendererProfile::Rva(build, openGlReplay ? 0x13bf0 : 0x17600);
    constexpr unsigned char shellEntry[] = {0x8b, 0x81, 0xda, 0x11, 0,    0,    0x85,
                                            0xc0, 0x74, 0x2d, 0x56, 0x8b, 0x70, 0x0c};
    if (shellRva && Match(renderer + shellRva, shellEntry, sizeof shellEntry))
        shellSubmit = renderer + shellRva;
    const auto rva = H2RendererProfile::Rva(build, openGlReplay ? 0xe2fc : 0x135fc);
    auto* site = reinterpret_cast<void*>(renderer + rva);
    if (MH_CreateHook(site, reinterpret_cast<void*>(&BodyLodHook), &H2BodyLodTrampoline) != MH_OK)
        return false;
    installed = true;
    if (MH_EnableHook(site) != MH_OK) {
        installed = false;
        MH_RemoveHook(site);
        H2BodyLodTrampoline = nullptr;
        return false;
    }
    if (!openGlReplay) {
        const bool extended = H2DrawList::Install(renderer, build);
        if (log)
            log(extended ? "H2 D3D draw list extension active on both paths."
                         : "H2 D3D draw list extension unavailable.");
        const bool guarded = InstallQueueGuard(build);
        if (log)
            log(guarded ? "H2 D3D draw queue bounds verified." : "H2 D3D draw queue guard unavailable.");
    }
    const bool tie = InstallTie(build, openGlReplay);
    const bool tieDrape = tie && InstallTiePositions();
    if (log)
        log(tie ? "H2 stock tie attachment restored for first-person rendering."
                : "H2 stock tie attachment unavailable for this renderer profile.");
    if (log && tieDrape)
        log("H2 first-person suit tie drape uses the native cloth stream.");
    if (log && !shellSubmit)
        log("H2 held shotgun shell rendering unavailable for this renderer profile.");
    if (log)
        log("H2 main VR body: original world primitive LOD selected instead of the cut-down native "
            "first-person set.");
    return true;
}
Stats Snapshot() {
    Stats out;
    out.installed = installed;
    out.drawListExtended = H2DrawList::installed;
    out.extraDrawEntries = H2DrawList::extended.load();
    out.skippedDrawEntries = H2DrawList::skipped.load();
    out.invalidDrawQueues = static_cast<unsigned>(InterlockedCompareExchange(&H2InvalidDrawQueues, 0, 0));
    out.candidates = candidates;
    out.worldBody = worldBody;
    out.rejected = rejected;
    out.player = lastPlayer;
    out.nativeLod = nativeLod;
    out.selectedLod = selectedLod;
    out.tieDraws = tieDraws;
    out.shellDraws = shellDraws;
    return out;
}
} // namespace NativeVisibility
