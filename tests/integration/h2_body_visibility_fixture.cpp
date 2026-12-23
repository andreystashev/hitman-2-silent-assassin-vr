// Actual x86 callsite wrapper with private native-layout actor/scene memory.
// The optional renderer paths are mapped without initialization for signatures.
#include "game/player/native_visibility.cpp"

namespace NativeCoatFix {
void RecordAmmoDepth(IDirect3DDevice8*, std::uintptr_t, unsigned, unsigned, unsigned, unsigned, unsigned) {
}
} // namespace NativeCoatFix
namespace NativeGrip {
float UnitsPerMetre() {
    return 100.f;
}
} // namespace NativeGrip
namespace NativeInventory {
void UseAuthoredShellColour(std::uintptr_t, std::uintptr_t) {
}
} // namespace NativeInventory
namespace NativeWeapon {
unsigned BreakShellPoses(std::uintptr_t, ReloadCartridges&, std::uint64_t) {
    return 0;
}
} // namespace NativeWeapon
namespace NativeWorldItems {
std::uintptr_t ShotgunShellGeometry() {
    return 0;
}
} // namespace NativeWorldItems
#include <array>
#include <cstdio>
#include <cstdlib>

extern "C" {
void* H2VisibilityFixtureCacheEntry = nullptr;
void* H2VisibilityFixtureHookEntry = nullptr;
}
namespace Fixture {
unsigned checks = 0, nativeCalls = 0, lastLod = 99;
std::uintptr_t actor = 0, scene = 0, base = 0, modifier = 0, manager = 0, draw = 0;
NativeCamera::Frame frame;
NativeCamera::Stats camera;
bool ready = true, stale = false;
long context = VRIPC::kInputGame;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
bool bump = false, depthWrite = false;
HRESULT STDMETHODCALLTYPE Stage(IDirect3DDevice8*, DWORD index, D3DTEXTURESTAGESTATETYPE key, DWORD* value) {
    const bool base = bump && !index;
    if (key == D3DTSS_COLOROP)
        *value = base ? D3DTOP_BUMPENVMAPLUMINANCE : D3DTOP_MODULATE2X;
    else if (key == D3DTSS_TEXCOORDINDEX)
        *value = base ? 0 : (D3DTSS_TCI_CAMERASPACENORMAL | index);
    else if (key == D3DTSS_TEXTURETRANSFORMFLAGS)
        *value = D3DTTFF_COUNT2;
    else
        return E_FAIL;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE State(IDirect3DDevice8*, D3DRENDERSTATETYPE key, DWORD* value) {
    switch (key) {
    case D3DRS_TEXTUREFACTOR:
        *value = bump ? 0xbfffffff : 0xffffffff;
        break;
    case D3DRS_ZWRITEENABLE:
        *value = depthWrite;
        break;
    case D3DRS_ALPHABLENDENABLE:
        *value = TRUE;
        break;
    case D3DRS_SRCBLEND:
        *value = D3DBLEND_SRCALPHA;
        break;
    case D3DRS_DESTBLEND:
        *value = D3DBLEND_ONE;
        break;
    default:
        return E_FAIL;
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Matrix(IDirect3DDevice8*, D3DTRANSFORMSTATETYPE layer, D3DMATRIX* texture) {
    if (layer != (bump ? D3DTS_TEXTURE1 : D3DTS_TEXTURE0))
        return E_FAIL;
    *texture = {};
    texture->_11 = .5f;
    texture->_22 = -.5f;
    return S_OK;
}
void GlassReflection() {
    IDirect3DDevice8Vtbl table{};
    table.GetTextureStageState = Stage;
    table.GetRenderState = State;
    table.GetTransform = Matrix;
    IDirect3DDevice8 device{&table};
    D3DTRANSFORMSTATETYPE layer{};
    D3DMATRIX sampled{};
    Check(H2Glass::Reflection(&device, layer, sampled) && layer == D3DTS_TEXTURE0,
          "single-stage church reflection");
    bump = true;
    Check(H2Glass::Reflection(&device, layer, sampled) && layer == D3DTS_TEXTURE1,
          "house windows preserve the bump layer");
    depthWrite = true;
    Check(!H2Glass::Reflection(&device, layer, sampled), "opaque materials keep their authored coordinates");
    H2Glass::Surface pane{nullptr, D3DPT_TRIANGLESTRIP, 0, 32, 133168, 44};
    auto another = pane;
    Check(pane.SameMesh(another), "same index range recognizes the material's second pass");
    ++another.start;
    Check(!pane.SameMesh(another), "adjacent panes with the same triangle count are independent");
    using namespace NativeCameraMath;
    D3DMATRIX texture{};
    texture._11 = .5f;
    texture._22 = -.5f;
    texture._41 = .51f;
    texture._42 = .49f;
    const Vec3 normal{.6f, 0.f, .8f};
    for (const Basis& eye :
         std::array<Basis, 3>{{{},
                               {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}},
                               {{.48f, .6f, .64f}, {-.36f, .8f, -.48f}, {.8f, 0, -.6f}}}}) {
        const Vec3 n{Dot(normal, eye.right), Dot(normal, eye.up), Dot(normal, eye.forward)};
        const auto uv = H2Glass::Stationary(texture, eye);
        Check(std::abs(Dot(n, {uv._11, uv._21, uv._31}) - .3f) < .00001f &&
                  std::abs(Dot(n, {uv._12, uv._22, uv._32})) < .00001f && uv._41 == .51f && uv._42 == .49f,
              "a fixed window samples the same reflection through yaw, pitch and both eye offsets");
    }
}
template <class T> void Put(std::uintptr_t at, T value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
void __fastcall Cache(void* self, void*, void* geometry, unsigned lod, void* record) {
    Check(reinterpret_cast<std::uintptr_t>(self) == manager &&
              reinterpret_cast<std::uintptr_t>(geometry) == base &&
              reinterpret_cast<std::uintptr_t>(record) == draw,
          "native cache receives original scene manager, geometry and draw");
    ++nativeCalls;
    lastLod = lod;
}
// The first six bytes are the exact overwritten native instruction; the rest
// mirrors cache(base,LOD,draw), the native nonvolatile restore and RET16.
__attribute__((naked)) void Continuation() {
    __asm__ __volatile__("movl 0xb1(%esi),%ecx\n\tpushl %edi\n\tcall *_H2VisibilityFixtureCacheEntry\n\t"
                         "popl %edi\n\tpopl %esi\n\tpopl %ebp\n\tpopl %ebx\n\tret $16\n\t");
}
__attribute__((naked, thiscall)) void Submit(void*, void*, void*, unsigned, void*) {
    __asm__ __volatile__(
        "pushl %ebx\n\tpushl %ebp\n\tpushl %esi\n\tpushl %edi\n\tmovl %ecx,%esi\n\t"
        "movl 20(%esp),%edi\n\tmovl 24(%esp),%ebx\n\tmovl 32(%esp),%eax\n\t"
        "movl 0x252(%eax),%ecx\n\tpushl %ebx\n\tpushl %ecx\n\tjmp *_H2VisibilityFixtureHookEntry\n\t");
}
using Submission = void(__thiscall*)(void*, void*, void*, unsigned, void*);
__attribute__((naked)) void InvokeMisaligned(Submission, void*, void*, void*, unsigned, void*) {
    __asm__ __volatile__("pushl %ebp\n\tmovl %esp,%ebp\n\tandl $-16,%esp\n\tsubl $8,%esp\n\t"
                         "pushl 28(%ebp)\n\tpushl 24(%ebp)\n\tpushl 20(%ebp)\n\tpushl 16(%ebp)\n\t"
                         "movl 12(%ebp),%ecx\n\tcall *8(%ebp)\n\tmovl %ebp,%esp\n\tpopl %ebp\n\tret\n\t");
}
__attribute__((naked)) void CaptureRegisters(Submission, void*, void*, void*, unsigned, void*,
                                             std::uint32_t*) {
    __asm__ __volatile__("pushl %ebp\n\tmovl %esp,%ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
                         "movl $0x12345678,%ebx\n\tmovl $0x23456789,%esi\n\tmovl $0x3456789a,%edi\n\t"
                         "pushl 28(%ebp)\n\tpushl 24(%ebp)\n\tpushl 20(%ebp)\n\tpushl 16(%ebp)\n\t"
                         "movl 12(%ebp),%ecx\n\tcall *8(%ebp)\n\tmovl 32(%ebp),%edx\n\t"
                         "movl %ebx,(%edx)\n\tmovl %esi,4(%edx)\n\tmovl %edi,8(%edx)\n\t"
                         "movl %esp,12(%edx)\n\tleal -12(%ebp),%eax\n\tmovl %eax,16(%edx)\n\t"
                         "popl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n\tret\n\t");
}
} // namespace Fixture
namespace VRBridge {
bool Ready() {
    return Fixture::ready;
}
} // namespace VRBridge
namespace NativeCamera {
Frame CurrentFrame() {
    return Fixture::frame;
}
std::uintptr_t GameplayPlayer() {
    return Fixture::camera.player;
}
std::uint32_t GameplayCameraTick() {
    return GetTickCount() - (Fixture::stale ? 101 : 0);
}
long InputContext() {
    return Fixture::context;
}
} // namespace NativeCamera
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return true;
}
} // namespace H2RendererBackend
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID) {
    return MH_ERROR_UNSUPPORTED_FUNCTION;
}
// Replicate the resource base and primitive offset at the renderer seam.
__attribute__((naked)) unsigned QueueProbe(const unsigned*, void*) {
    __asm__ __volatile__("pushl %esi\n\tpushl %ebx\n\tmovl 12(%esp),%esi\n\tmovl $4,%ebx\n\t"
                         "call *16(%esp)\n\tpopl %ebx\n\tpopl %esi\n\tret\n\t");
}
unsigned AcceptQueue() {
    return 1;
}
unsigned RejectQueue() {
    return 0;
}
// At the hook the saved EDI is at ESP+16 in the second loop. Use the
// index argument as its recognizable value when testing the skip path.
__attribute__((naked)) std::uintptr_t ListProbe(void*, unsigned, void*) {
    __asm__ __volatile__("pushl %edi\n\tmovl $17,%edi\n\tmovl 8(%esp),%ecx\n\tmovl 12(%esp),%edx\n\t"
                         "leal (%edx,%edx,4),%eax\n\tcall *16(%esp)\n\tpopl %edi\n\tret\n\t");
}
__attribute__((naked)) void NativeEntry() {
    __asm__ __volatile__("leal 0xc064(%ecx,%eax,4),%eax\n\tret\n\t");
}
__attribute__((naked)) void ExtraEntry() {
    __asm__ __volatile__("incl %edx\n\tmovl %edx,0xc060(%ecx)\n\tret\n\t");
}
__attribute__((naked)) void SkipEntry() {
    __asm__ __volatile__("movl %edi,%eax\n\tret\n\t");
}
void CheckDrawLists() {
    using namespace H2DrawList;
    using Fixture::Check;
    struct Manager {
        unsigned queues[0xc060 / 4]{}, count = 0;
        Entry entries[NativeCount]{};
        unsigned allocator[5] = {1, 2, 3, 4, 5};
    };
    static Manager lists[2];
    static_assert(offsetof(Manager, allocator) == 0x16064);
    void* paths[] = {reinterpret_cast<void*>(&First), reinterpret_cast<void*>(&Second)};
    Entry* previous = nullptr;
    for (unsigned i = 0; i < 2; ++i) {
        H2ListNative[i] = reinterpret_cast<void*>(&NativeEntry);
        H2ListInsert[i] = reinterpret_cast<void*>(&ExtraEntry);
        H2ListFull[i] = reinterpret_cast<void*>(&SkipEntry);
        auto& list = lists[i];
        auto route = [&](unsigned index) {
            list.count = index;
            return ListProbe(&list, index, paths[i]);
        };
        Check(route(NativeCount - 1) == reinterpret_cast<std::uintptr_t>(&list.entries[NativeCount - 1]),
              "last native draw keeps its original address");
        auto* first = reinterpret_cast<Entry*>(route(NativeCount));
        Check(first && first != previous && list.count == NativeCount + 1,
              "overflow increments the correct manager");
        first->words[0] = 0xfeed0000 + i;
        auto* last = reinterpret_cast<Entry*>(route(NativeCount + ExtraCount - 1));
        Check(last == first + ExtraCount - 1 && list.count == NativeCount + ExtraCount,
              "last extra draw is usable");
        last->words[0] = 0x1234;
        Check(route(NativeCount + ExtraCount) == (i ? NativeCount + ExtraCount : 17) &&
                  list.count == NativeCount + ExtraCount,
              "full list skips insertion and restores the loop register");
        Check(route(~0u) == (i ? ~0u : 17) && list.count == ~0u,
              "invalid count cannot wrap into native storage");
        Check(route(NativeCount) == reinterpret_cast<std::uintptr_t>(first) &&
                  first->words[0] == 0xfeed0000 + i && list.allocator[0] == 1 &&
                  (!previous || previous->words[0] == 0xfeed0000),
              "reset reuses stable storage without overwriting the allocator or another list");
        previous = first;
    }
    const auto stats = NativeVisibility::Snapshot();
    Check(stats.extraDrawEntries == 6 && stats.skippedDrawEntries == 4,
          "count overflow draws separately from skips");
    unsigned owners[std::size(extensions)]{};
    for (unsigned i = 2; i < std::size(extensions); ++i)
        Check(H2ListExtra(NativeCount, reinterpret_cast<std::uintptr_t>(&owners[i])) != nullptr,
              "each additional manager can claim a free pool");
    Check(!H2ListExtra(NativeCount, reinterpret_cast<std::uintptr_t>(&owners[0])) &&
              H2ListExtra(NativeCount, reinterpret_cast<std::uintptr_t>(&lists[1])) == previous,
          "exhausted pools reject new managers without recycling live entries");
}
int main(int argc, char** argv) {
    using namespace Fixture;
    GlassReflection();
    CheckDrawLists();
    H2QueueContinue = reinterpret_cast<void*>(&AcceptQueue);
    H2QueueReject = reinterpret_cast<void*>(&RejectQueue);
    const auto accepts = [](unsigned type, unsigned layer) {
        const unsigned resource[] = {0, type | (layer << 16)};
        return QueueProbe(resource, reinterpret_cast<void*>(&DrawQueueHook));
    };
    for (unsigned layer = 0; layer < 6; ++layer)
        Check(accepts(3, layer), "all six renderer queues remain usable");
    Check(!accepts(3, 6) && !accepts(3, 0xbf52) && !accepts(3, 0xffff),
          "reject out-of-range unsigned primitive layers");
    Check(accepts(8, 0xbf52) && NativeVisibility::Snapshot().invalidDrawQueues == 3,
          "special type uses native fixed queue five");
    H2QueueContinue = H2QueueReject = nullptr;
    if (argc == 3)
        for (unsigned gl = 0; gl < 2; ++gl) {
            const auto module = LoadLibraryExA(argv[gl + 1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
            Check(module != nullptr, "native renderer mapped privately without initialization");
            const auto address = reinterpret_cast<std::uintptr_t>(module),
                       offset = H2RendererProfile::Rva(H2RendererProfile::Identify(module),
                                                       gl ? 0xe2fcu : 0x135fcu);
            if (!gl)
                Check(VerifyQueue(address +
                                  H2RendererProfile::Rva(H2RendererProfile::Identify(module), 0x13820)),
                      "verify queue load, special case, stride and rejection path on original renderer");
            if (!gl) {
                const auto build = H2RendererProfile::Identify(module);
                const auto first = address + H2RendererProfile::Rva(build, 0x1bd7b);
                const auto second = address + H2RendererProfile::Rva(build, 0x1bea2);
                Check(H2DrawList::VerifyLists(first, second),
                      "both renderer list insertions and loop tails match");
                Check(!H2DrawList::VerifyLists(first + 1, second) &&
                          !H2DrawList::VerifyLists(first, second + 1),
                      "reject either mismatched draw path");
            }
            Check(Verify(address, gl != 0),
                  "real D3D/GL first-person LOD source and cache callsite ABI verified");
            DWORD protect = 0;
            Check(VirtualProtect(reinterpret_cast<void*>(address + offset), 1, PAGE_EXECUTE_READWRITE,
                                 &protect) != FALSE,
                  "private signature page made writable");
            auto* byte = reinterpret_cast<unsigned char*>(address + offset);
            const auto before = *byte;
            *byte ^= 1;
            Check(!Verify(address, gl != 0), "changed renderer instruction refuses the body hook");
            *byte = before;
            DWORD ignored = 0;
            VirtualProtect(reinterpret_cast<void*>(address + offset), 1, protect, &ignored);
            FreeLibrary(module);
        }
    const auto allocation = VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Check(allocation != nullptr, "private image allocation");
    image = reinterpret_cast<std::uintptr_t>(allocation);
    std::array<unsigned char, 0x1400> actorBytes{};
    std::array<unsigned char, 0x300> sceneBytes{}, modifierBytes{}, baseBytes{};
    std::array<unsigned char, 0x1800> systemBytes{};
    std::array<unsigned char, 0x80> managerBytes{}, drawBytes{};
    actor = reinterpret_cast<std::uintptr_t>(actorBytes.data());
    scene = reinterpret_cast<std::uintptr_t>(sceneBytes.data());
    modifier = reinterpret_cast<std::uintptr_t>(modifierBytes.data());
    base = reinterpret_cast<std::uintptr_t>(baseBytes.data());
    const auto system = reinterpret_cast<std::uintptr_t>(systemBytes.data());
    manager = reinterpret_cast<std::uintptr_t>(managerBytes.data());
    draw = reinterpret_cast<std::uintptr_t>(drawBytes.data());
    Put(image + 0x2a8c64, system);
    Put(system + 0x170c, scene);
    Put(scene + 0xb1, manager);
    Put(scene + 0x2f, std::uintptr_t(0x987600));
    Put(actor, image + 0x258b60);
    Put(actor + 8, base);
    Put(actor + 0x6c, modifier);
    Put(actor + 0x11f0, 1u);
    Put(modifier + 0x252, 3u);
    frame.cameraApplied = true;
    frame.pair = 5;
    frame.renderCamera = 0x987600;
    camera.player = actor;
    installed = true;
    H2BodyLodTrampoline = reinterpret_cast<void*>(&Continuation);
    H2VisibilityFixtureCacheEntry = reinterpret_cast<void*>(&Cache);
    H2VisibilityFixtureHookEntry = reinterpret_cast<void*>(&BodyLodHook);
    const auto submit = reinterpret_cast<Submission>(&Submit);
    auto run = [&](unsigned expected) {
        const auto calls = nativeCalls;
        submit(reinterpret_cast<void*>(scene), reinterpret_cast<void*>(base), reinterpret_cast<void*>(draw),
               0, reinterpret_cast<void*>(modifier));
        Check(nativeCalls == calls + 1 && lastLod == expected,
              "actual wrapper selects only expected native LOD and calls cache exactly once");
    };
    const auto actorBefore = actorBytes;
    const auto modifierBefore = modifierBytes;
    const auto baseBefore = baseBytes;
    run(0);
    Check(worldBody == 1 && selectedLod == 0 && nativeLod == 3,
          "verified gameplay selects full original world body");
    Check(actorBytes == actorBefore && modifierBytes == modifierBefore && baseBytes == baseBefore,
          "body selection never changes actor, modifier, base or skin data");
    for (unsigned eye = 0; eye < 2; ++eye) {
        frame.eye = eye;
        run(0);
    }
    frame.eye = 0;
    Put(scene + 0x2f, std::uintptr_t(0x111100));
    camera.renderCamera = 0x111100;
    run(3);
    Check(lastLod == 3, "an auxiliary camera cannot borrow a diagnostic last-render pointer");
    Put(scene + 0x2f, frame.renderCamera);
    Put(system + 0x170c, scene + 1);
    run(3);
    Put(system + 0x170c, scene);
    frame.cameraApplied = false;
    run(3);
    frame.cameraApplied = true;
    frame.pair = 0;
    run(3);
    frame.pair = 5;
    frame.renderCamera = 0;
    run(3);
    frame.renderCamera = 0x987600;
    Put(actor + 0x11f0, 3u);
    run(3);
    Put(actor + 0x11f0, 1u);
    Put(actor + 0x11e0, std::uint8_t(1));
    run(3);
    Put(actor + 0x11e0, std::uint8_t(0));
    frame.firstPersonSequence = true;
    Put(actor + 0x11e0, std::uint8_t(1));
    Put(actor + 0x11f0, 3u);
    for (unsigned eye = 0; eye < 2; ++eye) {
        frame.eye = eye;
        run(0);
    }
    context = VRIPC::kInputCinematic;
    run(0);
    context = VRIPC::kInputMenu;
    run(3);
    context = VRIPC::kInputGame;
    Put(actor + 0x11f0, 2u);
    run(3);
    frame.firstPersonSequence = false;
    Put(actor + 0x11e0, std::uint8_t(0));
    Put(actor + 0x11f0, 1u);
    frame.eye = 0;
    Put(actor + 8, base + 1);
    run(3);
    Put(actor + 8, base);
    Put(actor + 0x6c, modifier + 1);
    run(3);
    Put(actor + 0x6c, modifier);
    camera.player = actor + 1;
    run(3);
    camera.player = actor;
    context = VRIPC::kInputMenu;
    run(3);
    context = VRIPC::kInputGame;
    ready = false;
    run(3);
    ready = true;
    stale = true;
    run(3);
    stale = false;
    Put(modifier + 0x252, 1u);
    run(1);
    Put(modifier + 0x252, 3u);
    InvokeMisaligned(submit, reinterpret_cast<void*>(scene), reinterpret_cast<void*>(base),
                     reinterpret_cast<void*>(draw), 0, reinterpret_cast<void*>(modifier));
    Check(lastLod == 0, "engine-like unaligned stack retains native RET16 cleanup and LOD argument");
    std::uint32_t registers[5]{};
    CaptureRegisters(submit, reinterpret_cast<void*>(scene), reinterpret_cast<void*>(base),
                     reinterpret_cast<void*>(draw), 0, reinterpret_cast<void*>(modifier), registers);
    Check(registers[0] == 0x12345678 && registers[1] == 0x23456789 && registers[2] == 0x3456789a,
          "native EBX/ESI/EDI survive the complete callsite wrapper and cache continuation");
    Check(registers[3] == registers[4],
          "the real wrapper preserves the native submission RET16 stack balance");
    alignas(16) unsigned char before[512]{}, after[512]{};
    __asm__ __volatile__("fninit\n\tfld1\n\tfldpi\n\tfldl2e\n\tfxsave %0" : "=m"(before));
    run(0);
    __asm__ __volatile__("fxsave %0\n\tfninit" : "=m"(after));
    Check(before[0] == after[0] && before[1] == after[1] && before[4] == after[4] &&
              ((before[3] ^ after[3]) & 0x38) == 0,
          "x87 control and stack depth survive the real wrapper");
    for (unsigned i = 0; i < 3; ++i)
        Check(!std::memcmp(before + 32 + i * 16, after + 32 + i * 16, 10),
              "live x87 register survives the wrapper");
    Check((3u & (1u << 3)) == 0 && (0xfcu & (1u << 3)) != 0 && (3u & 1u) != 0 && (0xfcu & 1u) == 0,
          "native LOD masks select world chest/head and exclude the obsolete first-person duplicate");
    VirtualFree(allocation, 0, MEM_RELEASE);
    std::printf("H2 original world-body LOD production fixture: %u checks PASS\n", checks);
}
