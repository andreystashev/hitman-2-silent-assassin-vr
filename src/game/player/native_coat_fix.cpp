#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include <bcrypt.h>
#include "MinHook.h"
#include "native_coat_fix.hpp"
#include "native_skin.hpp"
#include "native_camera.hpp"
#include "h2_coat_stream.hpp"
#include "h2_coat_rebind_math.hpp"
#include "shared/profile.hpp"
#include "shared/h2_renderer_profile.hpp"
#include <array>
#include <atomic>
#include <cstring>
#include <vector>

static_assert(sizeof(void*) == 4, "H2 coat draw hooks require x86");
extern "C" {
void* H2CoatBeforeTrampoline = nullptr;
void* H2CoatAfterTrampoline = nullptr;
void __cdecl H2CoatBefore(const std::uint32_t* saved);
void __cdecl H2CoatAfter(const std::uint32_t* saved);
}
namespace {
using H2CoatRebind::Segment;
constexpr std::size_t kCount = 789, kBytes = kCount * H2CoatRebind::Stride;
constexpr char kBodyHash[] = "ef7d85013a16d783c2ef261520cfd82b42d5266cec38994f2c92b7f918822ed4";
constexpr char kHeadHash[] = "bf6682f792a89fcc8889a6006b2bfba2ab57a1f96b572d61680c1c7c636bf2e7";
constexpr Segment kSegments[] = {{60, 12}, {12, 84}, {48, 276}, {48, 504}, {96, 732}};
// The front chest seam contains HEAD+SPINE_1 points as well as the known
// back collar. 140/786 and 158/164 share position and skinning across UV seams.
// Other nearby HEAD+JAW points remain hidden; weight mixtures alone cannot
// establish that those records are clothing rather than the throat/face.
constexpr unsigned kCoatCloth[] = {140, 158, 164, 221, 223, 225, 227, 229, 238, 240, 786};
constexpr Segment kSuitSegments[] = {{60, 12}, {12, 96}, {36, 276}, {36, 504}, {24, 732}, {24, 780}};
// 199/202 are byte-identical in position and skin weights/indices to
// 104/100: preserve both sides of these mesh seams together.
constexpr unsigned kSuitCollar[] = {100, 102, 104, 199, 202};
struct ProfileSpec {
    unsigned vertices, indices, headVertices;
    const char* bodyHash;
    const char* headHash;
    const Segment* segments;
    unsigned segmentCount;
    const unsigned* selected;
    unsigned selectedCount;
    bool headImmediatelyBefore;
};
constexpr ProfileSpec kCoat = {
    789, 1666, 243, kBodyHash, kHeadHash, kSegments, std::size(kSegments), kCoatCloth, std::size(kCoatCloth),
    true};
constexpr ProfileSpec kSuit = {612,
                               1218,
                               181,
                               "496e6327cb738252d5647801284ff1e362abdbde2d4ce266582c06bff1f69810",
                               "927d650a50398b301f03a0a771380da12bb820b28033932cca02dddd55f528e5",
                               kSuitSegments,
                               std::size(kSuitSegments),
                               kSuitCollar,
                               std::size(kSuitCollar),
                               false};
const ProfileSpec* FindProfile(unsigned vertices, unsigned indices) {
    for (const auto* profile : {&kCoat, &kSuit})
        if (profile->vertices == vertices && profile->indices == indices)
            return profile;
    return nullptr;
}
std::uintptr_t renderer = 0;
NativeCoatFix::Log logger = nullptr;
bool rebindCoat = false;
H2RendererProfile::Build rendererBuild = H2RendererProfile::Build::Unknown;
std::uintptr_t RenderAt(std::uintptr_t rva) {
    const auto mapped = H2RendererProfile::Rva(rendererBuild, rva);
    return mapped ? renderer + mapped : 0;
}
std::atomic<bool> installed{false};
std::atomic<std::uint64_t> candidates{0}, applied{0}, rejected{0}, restoreFailures{0};
std::atomic<std::uint64_t> drawCalls{0}, indexCountMatches{0}, layoutMatches{0}, paletteUnavailable{0};
std::atomic<std::uint64_t> profileRejected{0}, gpuMismatch{0};
std::atomic<std::uint64_t> gripDepthDraws{0}, gripDepthReplays{0}, gripDepthRecords{0};
std::atomic<std::uint64_t> limbDraws{0}, gripLimbReplays{0};
using Lease = H2CoatStream::Lease<IDirect3DDevice8, IDirect3DVertexBuffer8, IDirect3DIndexBuffer8>;
thread_local Lease lease;
struct DepthScope {
    static constexpr D3DRENDERSTATETYPE states[]{D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC, D3DRS_ZBIAS};
    IDirect3DDevice8* device = nullptr;
    DWORD old[std::size(states)]{};
    D3DVIEWPORT8 viewport{};
    bool viewportChanged = false;
    void End() {
        if (!device)
            return;
        if (viewportChanged)
            device->SetViewport(&viewport);
        for (unsigned i = 0; i < std::size(states); ++i)
            device->SetRenderState(states[i], old[i]);
        device = nullptr;
        viewportChanged = false;
    }
    void Begin(IDirect3DDevice8* target) {
        if (FAILED(target->GetViewport(&viewport)))
            return;
        for (unsigned i = 0; i < std::size(states); ++i)
            if (FAILED(target->GetRenderState(states[i], &old[i])))
                return;
        device = target;
        constexpr DWORD world[]{D3DZB_TRUE, TRUE, D3DCMP_LESSEQUAL, 0};
        for (unsigned i = 0; i < std::size(states); ++i)
            if (old[i] != world[i] && FAILED(target->SetRenderState(states[i], world[i]))) {
                End();
                return;
            }
        if (viewport.MinZ != 0.f || viewport.MaxZ != 1.f) {
            auto worldViewport = viewport;
            worldViewport.MinZ = 0.f;
            worldViewport.MaxZ = 1.f;
            viewportChanged = SUCCEEDED(target->SetViewport(&worldViewport));
        }
    }
};
thread_local DepthScope gripDepth;
struct DrawState {
    IDirect3DDevice8* device;
    IDirect3DVertexBuffer8* stream = nullptr;
    IDirect3DIndexBuffer8* index = nullptr;
    UINT stride = 0, base = 0;
    DWORD state = 0;
    D3DVIEWPORT8 viewport{};
    bool saved = false;
    bool Capture() {
        saved = SUCCEEDED(device->GetViewport(&viewport)) &&
                SUCCEEDED(device->GetStreamSource(0, &stream, &stride)) &&
                SUCCEEDED(device->GetIndices(&index, &base)) &&
                SUCCEEDED(device->CreateStateBlock(D3DSBT_ALL, &state));
        return saved;
    }
    bool Restore() const {
        if (!saved)
            return false;
        const auto states = device->ApplyStateBlock(state);
        const auto vertices = device->SetStreamSource(0, stream, stride);
        const auto indices = device->SetIndices(index, base);
        const auto view = device->SetViewport(&viewport);
        return SUCCEEDED(states) && SUCCEEDED(vertices) && SUCCEEDED(indices) && SUCCEEDED(view);
    }
    void Release() {
        if (saved)
            device->DeleteStateBlock(state);
        if (stream)
            stream->Release();
        if (index)
            index->Release();
        stream = nullptr;
        index = nullptr;
        saved = false;
    }
};
struct BodyDepthReplay {
    struct Draw {
        DrawState pipeline{};
        IDirect3DVertexBuffer8* privateVertices = nullptr;
        IDirect3DIndexBuffer8* privateIndices = nullptr;
        UINT minIndex = 0, vertices = 0, start = 0, triangles = 0, vertexCapacity = 0, indexCapacity = 0;
        bool copiedVertices = false, copiedIndices = false;
        struct MeshKey {
            std::uintptr_t geometry = 0;
            std::uint32_t resource = 0;
            UINT minIndex = 0, vertices = 0, indices = 0, stride = 0;
            D3DPRIMITIVETYPE type = D3DPT_TRIANGLESTRIP;
            bool operator==(const MeshKey& other) const {
                return geometry == other.geometry && resource == other.resource &&
                       minIndex == other.minIndex && vertices == other.vertices && indices == other.indices &&
                       stride == other.stride && type == other.type;
            }
        } cachedMesh;
        D3DPRIMITIVETYPE type = D3DPT_TRIANGLESTRIP;
        void ReleaseDraw() {
            pipeline.Release();
            pipeline = {};
            copiedVertices = copiedIndices = false;
        }
        void Reset() {
            ReleaseDraw();
            if (privateVertices)
                privateVertices->Release();
            if (privateIndices)
                privateIndices->Release();
            privateVertices = nullptr;
            privateIndices = nullptr;
            vertexCapacity = indexCapacity = 0;
            cachedMesh = {};
        }
        template <class Buffer> static bool CopyRange(Buffer* input, Buffer* output, UINT offset, UINT size) {
            BYTE* from = nullptr;
            BYTE* to = nullptr;
            if (FAILED(input->Lock(offset, size, &from, D3DLOCK_READONLY)))
                return false;
            const auto result = output->Lock(0, size, &to, D3DLOCK_DISCARD);
            const bool copied = SUCCEEDED(result) && from && to;
            if (copied)
                std::memcpy(to, from, size);
            const bool written = FAILED(result) || SUCCEEDED(output->Unlock());
            return SUCCEEDED(input->Unlock()) && copied && written;
        }
        bool FreezeDynamic(IDirect3DDevice8* device, const D3DVERTEXBUFFER_DESC& vb,
                           const D3DINDEXBUFFER_DESC& ib, UINT indices, std::uintptr_t geometry = 0,
                           std::uint32_t resource = 0) {
            const MeshKey mesh{geometry, resource, minIndex, vertices, indices, pipeline.stride, type};
            // Ammo uses a rigid stock mesh. Only the eye transform changes.
            // Reuse the protected local vertices and indices from that draw.
            if (geometry && cachedMesh == mesh) {
                copiedVertices = (vb.Usage & D3DUSAGE_DYNAMIC) && privateVertices;
                copiedIndices = (ib.Usage & D3DUSAGE_DYNAMIC) && privateIndices;
                if (!(vb.Usage & D3DUSAGE_DYNAMIC) || copiedVertices)
                    if (!(ib.Usage & D3DUSAGE_DYNAMIC) || copiedIndices)
                        return true;
            }
            cachedMesh = {};
            if (vb.Usage & D3DUSAGE_DYNAMIC) {
                const auto bytes = (minIndex + vertices) * pipeline.stride;
                if (bytes > 1024 * 1024)
                    return false;
                if (bytes > vertexCapacity) {
                    IDirect3DVertexBuffer8* next = nullptr;
                    if (FAILED(device->CreateVertexBuffer(bytes, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0,
                                                          D3DPOOL_DEFAULT, &next)))
                        return false;
                    if (privateVertices)
                        privateVertices->Release();
                    privateVertices = next;
                    vertexCapacity = bytes;
                }
                if (!CopyRange(pipeline.stream, privateVertices, pipeline.base * pipeline.stride, bytes))
                    return false;
                copiedVertices = true;
            }
            if (ib.Usage & D3DUSAGE_DYNAMIC) {
                const UINT bytes = indices * 2;
                if (bytes > indexCapacity) {
                    IDirect3DIndexBuffer8* next = nullptr;
                    if (FAILED(device->CreateIndexBuffer(bytes, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
                                                         D3DFMT_INDEX16, D3DPOOL_DEFAULT, &next)))
                        return false;
                    if (privateIndices)
                        privateIndices->Release();
                    privateIndices = next;
                    indexCapacity = bytes;
                }
                if (!CopyRange(pipeline.index, privateIndices, start * 2, bytes))
                    return false;
                copiedIndices = true;
            }
            cachedMesh = mesh;
            return true;
        }
        bool Replay(IDirect3DDevice8* device, bool depthOnly, bool opaque = false) const {
            return pipeline.Restore() &&
                   (!copiedVertices ||
                    SUCCEEDED(device->SetStreamSource(0, privateVertices, pipeline.stride))) &&
                   (!(copiedVertices || copiedIndices) ||
                    SUCCEEDED(device->SetIndices(copiedIndices ? privateIndices : pipeline.index,
                                                 copiedVertices ? 0 : pipeline.base))) &&
                   SUCCEEDED(device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE)) &&
                   SUCCEEDED(device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL)) &&
                   SUCCEEDED(device->SetRenderState(D3DRS_ZBIAS, 0)) &&
                   (!depthOnly || SUCCEEDED(device->SetRenderState(D3DRS_COLORWRITEENABLE, 0))) &&
                   // The full player mesh is deferred during a grab. Its torso,
                   // legs and sleeves must also occlude one another in this pass.
                   SUCCEEDED(device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE)) &&
                   (!opaque || SUCCEEDED(device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE))) &&
                   SUCCEEDED(device->DrawIndexedPrimitive(type, minIndex, vertices, copiedIndices ? 0 : start,
                                                          triangles));
        }
    };
    std::array<Draw, 2 * 12> draws{}; // Allow a full set of draws per held actor.
    std::array<Draw, 8> limbs{};
    std::array<Draw, 4> supplies{};
    IDirect3DDevice8* device = nullptr;
    IDirect3DDevice8* bufferDevice = nullptr;
    IDirect3DSurface8* depth = nullptr;
    std::uint64_t pair = 0;
    unsigned eye = 0, count = 0, replayed = 0, limbCount = 0, supplyCount = 0;
    void Clear() {
        for (unsigned i = 0; i < count; ++i)
            draws[i].ReleaseDraw();
        for (unsigned i = 0; i < limbCount; ++i)
            limbs[i].ReleaseDraw();
        for (unsigned i = 0; i < supplyCount; ++i)
            supplies[i].ReleaseDraw();
        if (depth)
            depth->Release();
        depth = nullptr;
        device = nullptr;
        count = replayed = limbCount = supplyCount = 0;
    }
    void Reset() {
        Clear();
        for (auto& draw : draws)
            draw.Reset();
        for (auto& draw : limbs)
            draw.Reset();
        for (auto& draw : supplies)
            draw.Reset();
        bufferDevice = nullptr;
    }
    bool Prepare(IDirect3DDevice8* next, const NativeSkin::GripDepthFrame& frame) {
        if (bufferDevice != next) {
            Reset();
            bufferDevice = next;
        }
        if (device != next || pair != frame.pair || eye != frame.eye)
            Clear();
        IDirect3DSurface8* surface = nullptr;
        if (FAILED(next->GetDepthStencilSurface(&surface)) || !surface)
            return false;
        if (depth == surface) {
            surface->Release();
            return true;
        }
        Clear();
        device = next;
        depth = surface;
        pair = frame.pair;
        eye = frame.eye;
        return true;
    }
    bool Record(Draw& draw, UINT vertices, UINT start, UINT indices, D3DPRIMITIVETYPE type, UINT minIndex = 0,
                std::uintptr_t geometry = 0, std::uint32_t resource = 0) {
        if (vertices < 3 || vertices > 65535 || minIndex > 65535 || indices < 3 || indices > 65535)
            return false;
        draw.ReleaseDraw();
        draw.pipeline.device = device;
        D3DVERTEXBUFFER_DESC vb{};
        D3DINDEXBUFFER_DESC ib{};
        if (!draw.pipeline.Capture() || !draw.pipeline.stream || !draw.pipeline.index ||
            !draw.pipeline.stride || FAILED(draw.pipeline.stream->GetDesc(&vb)) ||
            FAILED(draw.pipeline.index->GetDesc(&ib)) || ib.Format != D3DFMT_INDEX16 ||
            (static_cast<std::uint64_t>(draw.pipeline.base) + minIndex + vertices) * draw.pipeline.stride >
                vb.Size ||
            start > ib.Size / 2 || indices > ib.Size / 2 - start) {
            draw.ReleaseDraw();
            return false;
        }
        draw.minIndex = minIndex;
        draw.vertices = vertices;
        draw.start = start;
        draw.type = type;
        draw.triangles = type == D3DPT_TRIANGLELIST ? indices / 3 : indices - 2;
        if (!draw.FreezeDynamic(device, vb, ib, indices, geometry, resource)) {
            draw.ReleaseDraw();
            return false;
        }
        return true;
    }
    void RecordBody(UINT vertices, UINT start, UINT indices) {
        if (count < draws.size() && Record(draws[count], vertices, start, indices, D3DPT_TRIANGLESTRIP)) {
            ++count;
            ++gripDepthRecords;
        }
    }
    bool RecordLimb(UINT vertices, UINT start, UINT indices, D3DPRIMITIVETYPE type) {
        if (limbCount == limbs.size() || !Record(limbs[limbCount], vertices, start, indices, type))
            return false;
        ++limbCount;
        return true;
    }
    void RecordSupply(std::uintptr_t geometry, std::uint32_t resource, UINT minIndex, UINT vertices,
                      UINT start, UINT indices, D3DPRIMITIVETYPE type) {
        if (supplyCount < supplies.size() &&
            Record(supplies[supplyCount], vertices, start, indices, type, minIndex, geometry, resource))
            ++supplyCount;
    }
    void DropLastLimb() {
        if (limbCount)
            limbs[--limbCount].ReleaseDraw();
    }
    void Replay(bool finish = false) {
        if (finish ? (!limbCount && !supplyCount && replayed == count) : (!count || replayed == count))
            return;
        DrawState original{device};
        if (original.Capture()) {
            for (unsigned i = finish ? 0 : replayed; i < count; ++i)
                if (draws[i].Replay(device, true))
                    ++gripDepthReplays;
            if (finish)
                for (unsigned i = 0; i < supplyCount; ++i)
                    supplies[i].Replay(device, false, true);
            // NPC geometry can be submitted after the player. Draw the
            // deferred hands only after the final held-body depth is ready.
            if (finish)
                for (unsigned i = 0; i < limbCount; ++i)
                    if (limbs[i].Replay(device, false))
                        ++gripLimbReplays;
            if (!original.Restore())
                ++restoreFailures;
            replayed = count;
        }
        original.Release();
    }
};
thread_local BodyDepthReplay bodyDepth;
thread_local IDirect3DVertexBuffer8* privateBuffer = nullptr;
thread_local IDirect3DDevice8* privateDevice = nullptr;
thread_local NativeSkin::CoatPalette cachedPalette{};
thread_local bool cached = false;
thread_local const ProfileSpec* bufferProfile = nullptr;
struct ProfileCache {
    std::uintptr_t resources = 0, primitive = 0, mesh = 0, head = 0;
    const ProfileSpec* profile = nullptr;
    std::vector<unsigned char> body, headBytes;
};
thread_local ProfileCache profileCache;
template <class T> bool Read(std::uintptr_t address, T& out) {
    SIZE_T n = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), &out, sizeof out, &n) &&
           n == sizeof out;
}
bool Bytes(std::uintptr_t address, void* out, std::size_t size) {
    SIZE_T n = 0;
    return address &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), out, size, &n) &&
           n == size;
}
bool Match(std::uintptr_t address, const unsigned char* wanted, std::size_t size) {
    unsigned char bytes[16]{};
    return size <= sizeof bytes && Bytes(address, bytes, size) && !std::memcmp(bytes, wanted, size);
}
bool Hash(const void* data, std::size_t length, const char* expected) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectSize = 0, resultSize = 0;
    unsigned char digest[32]{};
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return false;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize), sizeof objectSize,
                          &resultSize, 0) >= 0 &&
        objectSize && objectSize < 1024 * 1024) {
        std::vector<unsigned char> object(objectSize);
        if (BCryptCreateHash(alg, &hash, object.data(), objectSize, nullptr, 0, 0) >= 0 &&
            length <= ULONG_MAX &&
            BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(length),
                           0) >= 0 &&
            BCryptFinishHash(hash, digest, sizeof digest, 0) >= 0) {
            static const char hex[] = "0123456789abcdef";
            char text[65]{};
            for (unsigned i = 0; i < 32; ++i) {
                text[i * 2] = hex[digest[i] >> 4];
                text[i * 2 + 1] = hex[digest[i] & 15];
            }
            ok = !std::strcmp(text, expected);
        }
    }
    if (hash)
        BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}
bool Mesh(std::uintptr_t mesh, std::uintptr_t resources, unsigned wanted, std::vector<unsigned char>& bytes) {
    std::uint16_t count = 0;
    std::uint32_t offset = 0;
    if (!Read(mesh + 0x16, count) || count != wanted || !Read(mesh + 0x1c, offset) || !offset ||
        resources + offset < resources)
        return false;
    bytes.resize(static_cast<std::size_t>(count) * H2CoatRebind::Stride);
    return Bytes(resources + offset, bytes.data(), bytes.size());
}
struct LimbStrip {
    std::uintptr_t player = 0, resources = 0, mesh = 0;
    IDirect3DIndexBuffer8* original = nullptr;
    IDirect3DIndexBuffer8* selected = nullptr;
    UINT vertices = 0, start = 0, indices = 0, triangles = 0;
    bool suppress = false;
    void Clear() {
        if (selected)
            selected->Release();
        *this = {};
    }
};
thread_local std::array<LimbStrip, 16> limbStrips{};
thread_local unsigned nextLimbStrip = 0;
thread_local IDirect3DDevice8* limbDevice = nullptr;
struct NativeDrawMask {
    IDirect3DDevice8* device = nullptr;
    DWORD color = 0, depth = 0;
    bool Begin(IDirect3DDevice8* next) {
        if (FAILED(next->GetRenderState(D3DRS_COLORWRITEENABLE, &color)) ||
            FAILED(next->GetRenderState(D3DRS_ZWRITEENABLE, &depth)))
            return false;
        device = next;
        if (SUCCEEDED(next->SetRenderState(D3DRS_COLORWRITEENABLE, 0)) &&
            SUCCEEDED(next->SetRenderState(D3DRS_ZWRITEENABLE, FALSE)))
            return true;
        End();
        return false;
    }
    void End() {
        if (!device)
            return;
        const auto colorResult = device->SetRenderState(D3DRS_COLORWRITEENABLE, color);
        const auto depthResult = device->SetRenderState(D3DRS_ZWRITEENABLE, depth);
        if (FAILED(colorResult) || FAILED(depthResult))
            ++restoreFailures;
        device = nullptr;
    }
};
thread_local NativeDrawMask nativeDrawMask;
void ClearLimbStrips() {
    for (auto& entry : limbStrips)
        entry.Clear();
    limbDevice = nullptr;
    nextLimbStrip = 0;
}
bool LimbVertex(const unsigned char* vertex, const NativeSkin::LimbSkin& skin, const Segment* segments,
                unsigned count, unsigned char& keep) {
    float weight[4];
    std::memcpy(weight, vertex + H2CoatRebind::WeightOffset, 3 * sizeof(float));
    weight[3] = 1.f - weight[0] - weight[1] - weight[2];
    float influence = 0.f;
    for (unsigned i = 0; i < 4; ++i) {
        if (!std::isfinite(weight[i]) || weight[i] < -.001f || weight[i] > 1.001f)
            return false;
        if (weight[i] < .001f)
            continue;
        unsigned bone = 0;
        if (!H2CoatRebind::RegisterBone(segments, count, vertex[H2CoatRebind::IndexOffset + i], skin.count,
                                        bone))
            return false;
        if (skin.limb[bone])
            influence += weight[i];
    }
    keep = influence > .51f;
    return true;
}
bool SelectLimbs(IDirect3DDevice8* device, const NativeSkin::LimbSkin& skin, LimbStrip& mesh) {
    if (mesh.vertices < 3 || mesh.vertices > 10000 || mesh.indices < 3 || mesh.indices > 30000)
        return false;
    unsigned count = 0, offset = 0;
    std::array<Segment, 64> segments{};
    thread_local std::vector<unsigned char> bytes, limbVertices;
    if (!Read(mesh.mesh + 0xA0, count) || !count || count > segments.size() ||
        !Read(mesh.mesh + 0xA4, offset) || !offset || skin.resources + offset < skin.resources ||
        !Bytes(skin.resources + offset, segments.data(), count * sizeof(Segment)) ||
        !H2CoatRebind::ValidSegments(segments.data(), count, skin.count) ||
        !Mesh(mesh.mesh, skin.resources, mesh.vertices, bytes))
        return false;
    limbVertices.resize(mesh.vertices);
    for (unsigned i = 0; i < mesh.vertices; ++i) {
        if (!LimbVertex(bytes.data() + H2CoatRebind::Stride * i, skin, segments.data(), count,
                        limbVertices[i]))
            return false;
    }
    D3DINDEXBUFFER_DESC desc{};
    if (FAILED(mesh.original->GetDesc(&desc)) || desc.Format != D3DFMT_INDEX16 ||
        mesh.start > desc.Size / 2 || mesh.indices > desc.Size / 2 - mesh.start)
        return false;
    thread_local std::vector<WORD> original, selected;
    original.resize(mesh.indices);
    selected.clear();
    selected.reserve(mesh.indices * 3);
    BYTE* indices = nullptr;
    if (FAILED(mesh.original->Lock(mesh.start * 2, mesh.indices * 2, &indices, D3DLOCK_READONLY)))
        return false;
    if (indices)
        std::memcpy(original.data(), indices, mesh.indices * 2);
    if (FAILED(mesh.original->Unlock()) || !indices)
        return false;
    unsigned nativeTriangles = 0;
    for (unsigned i = 0; i + 2 < mesh.indices; ++i) {
        const WORD a = original[i], b = original[i + 1], c = original[i + 2];
        if (a >= mesh.vertices || b >= mesh.vertices || c >= mesh.vertices)
            return false;
        if (a == b || a == c || b == c)
            continue;
        ++nativeTriangles;
        if (!limbVertices[a] || !limbVertices[b] || !limbVertices[c])
            continue;
        selected.push_back(i % 2 ? b : a);
        selected.push_back(i % 2 ? a : b);
        selected.push_back(c);
    }
    mesh.triangles = static_cast<UINT>(selected.size() / 3);
    mesh.suppress = mesh.triangles != nativeTriangles;
    if (!mesh.suppress || selected.empty())
        return true;
    const auto size = static_cast<UINT>(selected.size() * sizeof(WORD));
    if (FAILED(device->CreateIndexBuffer(size, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED,
                                         &mesh.selected)))
        return false;
    BYTE* destination = nullptr;
    if (FAILED(mesh.selected->Lock(0, size, &destination, 0)))
        return false;
    if (destination)
        std::memcpy(destination, selected.data(), size);
    return SUCCEEDED(mesh.selected->Unlock()) && destination;
}
void DrawLimbs(const std::uint32_t* saved, std::uintptr_t scene, std::uintptr_t stack) {
    std::uintptr_t node = 0, draw = 0, mesh = 0, offsets = 0, deviceAddress = 0;
    if (!Read(stack + 0x1c, node) || !Read(node + 4, draw) || !Read(scene + 0x1366, deviceAddress) ||
        !deviceAddress)
        return;
    auto* device = reinterpret_cast<IDirect3DDevice8*>(deviceAddress);
    NativeSkin::LimbSkin skin;
    if (!NativeSkin::PlayerLimbSkin(device, draw, skin) || !Read(node + 0xc, offsets) ||
        !Read(stack + 0x4c, mesh) || offsets != mesh)
        return;
    UINT vertices = 0, start = 0, stride = 0, base = 0;
    if (!Read(stack + 0x14, vertices) || !Read(stack + 0x20, start))
        return;
    IDirect3DVertexBuffer8* stream = nullptr;
    const auto streamResult = device->GetStreamSource(0, &stream, &stride);
    if (stream)
        stream->Release();
    if (FAILED(streamResult) || !stream || stride != H2CoatRebind::Stride)
        return;
    IDirect3DIndexBuffer8* index = nullptr;
    if (FAILED(device->GetIndices(&index, &base)) || !index)
        return;
    struct IndexReference {
        IDirect3DIndexBuffer8* buffer;
        ~IndexReference() { buffer->Release(); }
    } indexReference{index};
    if (limbDevice != device) {
        ClearLimbStrips();
        limbDevice = device;
    }
    const auto found = std::find_if(limbStrips.begin(), limbStrips.end(), [&](const LimbStrip& entry) {
        return entry.player == skin.player && entry.resources == skin.resources && entry.mesh == mesh &&
               entry.original == index && entry.vertices == vertices && entry.start == start &&
               entry.indices == saved[4];
    });
    auto& entry = found != limbStrips.end() ? *found : limbStrips[nextLimbStrip++ % limbStrips.size()];
    if (found == limbStrips.end()) {
        entry.Clear();
        entry = {skin.player, skin.resources, mesh, index, nullptr, vertices, start, saved[4]};
        // Cache a verified strip once for the outfit, including unchanged draws.
        if (!SelectLimbs(device, skin, entry)) {
            entry.Clear();
            return;
        }
    }
    if (NativeSkin::HoldingBody() && (!entry.suppress || entry.triangles) &&
        bodyDepth.Prepare(device, {skin.pair, skin.eye, NativeSkin::GripDepthRole::Player})) {
        const bool filtered = entry.suppress;
        bool queued = false;
        if (!filtered || SUCCEEDED(device->SetIndices(entry.selected, base))) {
            queued = bodyDepth.RecordLimb(vertices, filtered ? 0 : start,
                                          filtered ? entry.triangles * 3 : saved[4],
                                          filtered ? D3DPT_TRIANGLELIST : D3DPT_TRIANGLESTRIP);
            if (filtered && FAILED(device->SetIndices(index, base)))
                ++restoreFailures;
        }
        if (queued) {
            if (nativeDrawMask.Begin(device)) {
                ++limbDraws;
                return;
            }
            bodyDepth.DropLastLimb();
        }
    }
    if (!entry.suppress)
        return;
    if (entry.triangles) {
        if (FAILED(device->SetIndices(entry.selected, base)))
            return;
        const auto drawResult =
            device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, vertices, 0, entry.triangles);
        if (FAILED(device->SetIndices(index, base))) {
            ++restoreFailures;
            return;
        }
        if (FAILED(drawResult))
            return;
    }
    if (nativeDrawMask.Begin(device))
        ++limbDraws;
}
bool Profile(const NativeSkin::CoatPalette& p, std::uintptr_t mesh, const ProfileSpec& spec,
             std::vector<unsigned char>& body) {
    if (p.count != 69 || p.head != 5 || p.neck != 4)
        return false;
    std::uint32_t next = 0;
    auto current = p.primitive;
    std::uintptr_t head = 0;
    // Both body and independently hashed head must belong to the same native
    // primitive chain. The coat additionally requires its observed adjacency.
    for (unsigned i = 0; i < 64 && current; ++i) {
        std::uint16_t n = 0;
        if (!Read(current + 0x16, n) || !Read(current + 8, next))
            return false;
        if (n == spec.headVertices && (!spec.headImmediatelyBefore || (next && p.resources + next == mesh))) {
            if (head)
                return false;
            head = current;
        }
        if (!next) {
            current = 0;
            break;
        }
        if (p.resources + next < p.resources)
            return false;
        current = p.resources + next;
    }
    if (current || !head)
        return false;
    bool foundMesh = false;
    current = p.primitive;
    for (unsigned i = 0; i < 64 && current; ++i) {
        if (current == mesh) {
            foundMesh = true;
            break;
        }
        if (!Read(current + 8, next) || !next || p.resources + next < p.resources)
            return false;
        current = p.resources + next;
    }
    if (!foundMesh)
        return false;
    thread_local std::vector<unsigned char> headBytes;
    if (!Mesh(head, p.resources, spec.headVertices, headBytes) ||
        !Mesh(mesh, p.resources, spec.vertices, body))
        return false;
    std::uint32_t count = 0, offset = 0;
    if (!Read(mesh + 0xa0, count) || count != spec.segmentCount || !Read(mesh + 0xa4, offset) || !offset ||
        p.resources + offset < p.resources)
        return false;
    std::array<Segment, 6> segments{};
    if (count > segments.size() || !Bytes(p.resources + offset, segments.data(), count * sizeof(Segment)) ||
        std::memcmp(segments.data(), spec.segments, count * sizeof(Segment)))
        return false;
    const bool same = profileCache.resources == p.resources && profileCache.primitive == p.primitive &&
                      profileCache.mesh == mesh && profileCache.head == head &&
                      profileCache.profile == &spec && profileCache.body == body &&
                      profileCache.headBytes == headBytes;
    if (same)
        return true;
    if (!Hash(headBytes.data(), headBytes.size(), spec.headHash) ||
        !Hash(body.data(), body.size(), spec.bodyHash))
        return false;
    profileCache = {p.resources, p.primitive, mesh, head, &spec, body, headBytes};
    return true;
}
bool PaletteIsBound(IDirect3DDevice8* device, const NativeSkin::CoatPalette& p, const ProfileSpec& spec) {
    std::array<float, 96 * 4> actual{};
    unsigned registerIndex = 17;
    const auto* expected = reinterpret_cast<const unsigned char*>(p.filtered);
    for (unsigned i = 0; i < spec.segmentCount; ++i) {
        const auto& segment = spec.segments[i];
        if (segment.words % 4 || segment.globalWords + segment.words > p.count * 12 ||
            registerIndex + segment.words / 4 > 96)
            return false;
        if (FAILED(device->GetVertexShaderConstant(registerIndex, actual.data(), segment.words / 4)) ||
            std::memcmp(actual.data(), expected + segment.globalWords * sizeof(float),
                        segment.words * sizeof(float)))
            return false;
        registerIndex += segment.words / 4;
    }
    return true;
}
bool BuildVertices(const NativeSkin::CoatPalette& p, const ProfileSpec& spec,
                   const std::vector<unsigned char>& body, std::vector<unsigned char>& fixed) {
    if (body.size() != spec.vertices * H2CoatRebind::Stride || p.count != 69 || p.head != 5 || p.neck != 4)
        return false;
    fixed = body;
    unsigned changed = 0;
    for (unsigned selected = 0; selected < spec.selectedCount; ++selected) {
        const auto i = spec.selected[selected];
        std::uint8_t vertex[H2CoatRebind::Stride]{};
        bool touched = false;
        if (!H2CoatRebind::CompensateVertex(body.data() + i * H2CoatRebind::Stride, H2CoatRebind::Stride,
                                            true, spec.segments, spec.segmentCount, p.count, p.head, p.neck,
                                            reinterpret_cast<const H2CoatRebind::Matrix*>(p.original),
                                            reinterpret_cast<const H2CoatRebind::Matrix*>(p.filtered), vertex,
                                            touched))
            return false;
        std::memcpy(fixed.data() + i * H2CoatRebind::Stride, vertex, sizeof vertex);
        changed += touched ? 1 : 0;
    }
    return changed == spec.selectedCount;
}
bool UpdatedBuffer(IDirect3DDevice8* device, const NativeSkin::CoatPalette& p, const ProfileSpec& spec,
                   const std::vector<unsigned char>& body) {
    if (privateDevice != device) {
        if (privateBuffer)
            privateBuffer->Release();
        if (privateDevice)
            privateDevice->Release();
        privateBuffer = nullptr;
        privateDevice = device;
        privateDevice->AddRef();
        cached = false;
    }
    if (bufferProfile != &spec) {
        if (privateBuffer)
            privateBuffer->Release();
        privateBuffer = nullptr;
        bufferProfile = &spec;
        cached = false;
    }
    const auto bytes = spec.vertices * H2CoatRebind::Stride;
    const bool same = cached && cachedPalette.count == p.count && cachedPalette.player == p.player &&
                      cachedPalette.primitive == p.primitive &&
                      !std::memcmp(cachedPalette.original, p.original, p.count * 48) &&
                      !std::memcmp(cachedPalette.filtered, p.filtered, p.count * 48);
    if (same && privateBuffer)
        return true;
    thread_local std::vector<unsigned char> fixed;
    if (!BuildVertices(p, spec, body, fixed))
        return false;
    if (!privateBuffer) {
        D3DDEVICE_CREATION_PARAMETERS params{};
        if (FAILED(device->GetCreationParameters(&params)))
            return false;
        const DWORD usage =
            D3DUSAGE_WRITEONLY |
            ((params.BehaviorFlags & (D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MIXED_VERTEXPROCESSING))
                 ? D3DUSAGE_SOFTWAREPROCESSING
                 : 0);
        if (FAILED(device->CreateVertexBuffer(static_cast<UINT>(bytes), usage, 0, D3DPOOL_MANAGED,
                                              &privateBuffer)) ||
            !privateBuffer)
            return false;
    }
    BYTE* target = nullptr;
    if (FAILED(privateBuffer->Lock(0, static_cast<UINT>(bytes), &target, 0)))
        return false;
    if (!target) {
        privateBuffer->Unlock();
        return false;
    }
    std::memcpy(target, fixed.data(), bytes);
    if (FAILED(privateBuffer->Unlock())) {
        privateBuffer->Release();
        privateBuffer = nullptr;
        cached = false;
        return false;
    }
    cachedPalette = p;
    cached = true;
    return true;
}
__attribute__((naked)) void BeforeHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $528,%esp\n\tandl $-16,%esp\n\tfxsave (%esp)\n\tmovl "
        "%eax,512(%esp)\n\tpushl %eax\n\tcall _H2CoatBefore\n\taddl $4,%esp\n\tfxrstor (%esp)\n\tmovl "
        "512(%esp),%esp\n\tpopal\n\tpopfl\n\tjmp *_H2CoatBeforeTrampoline\n\t");
}
__attribute__((naked)) void AfterHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $528,%esp\n\tandl $-16,%esp\n\tfxsave (%esp)\n\tmovl "
        "%eax,512(%esp)\n\tpushl %eax\n\tcall _H2CoatAfter\n\taddl $4,%esp\n\tfxrstor (%esp)\n\tmovl "
        "512(%esp),%esp\n\tpopal\n\tpopfl\n\tjmp *_H2CoatAfterTrampoline\n\t");
}
} // namespace
#ifdef H2_COAT_FIXTURE
extern "C" void* H2CoatFixtureBefore() {
    return reinterpret_cast<void*>(&BeforeHook);
}
extern "C" void* H2CoatFixtureAfter() {
    return reinterpret_cast<void*>(&AfterHook);
}
extern "C" bool H2CoatFixtureProfile(std::uintptr_t resources, std::uintptr_t primitive,
                                     std::uintptr_t mesh) {
    NativeSkin::CoatPalette p;
    p.resources = resources;
    p.primitive = primitive;
    p.count = 69;
    p.head = 5;
    p.neck = 4;
    std::uint16_t count = 0;
    if (!Read(mesh + 0x16, count))
        return false;
    const auto* spec = FindProfile(count, count == 789 ? 1666 : 1218);
    std::vector<unsigned char> body;
    return spec && Profile(p, mesh, *spec, body);
}
extern "C" bool H2CoatFixtureVertices(const NativeSkin::CoatPalette* p, const unsigned char* body,
                                      unsigned char* output) {
    if (!p || !body || !output)
        return false;
    const std::vector<unsigned char> original(body, body + kBytes);
    std::vector<unsigned char> fixed;
    if (!BuildVertices(*p, kCoat, original, fixed))
        return false;
    std::memcpy(output, fixed.data(), kBytes);
    return true;
}
extern "C" bool H2CoatFixtureVerticesFor(const NativeSkin::CoatPalette* p, const unsigned char* body,
                                         unsigned char* output, unsigned count) {
    if (!p || !body || !output)
        return false;
    const auto* spec = FindProfile(count, count == 789 ? 1666 : 1218);
    if (!spec)
        return false;
    const auto bytes = spec->vertices * H2CoatRebind::Stride;
    const std::vector<unsigned char> original(body, body + bytes);
    std::vector<unsigned char> fixed;
    if (!BuildVertices(*p, *spec, original, fixed))
        return false;
    std::memcpy(output, fixed.data(), bytes);
    return true;
}
#endif
void CoatBefore(const std::uint32_t* saved) {
    ++drawCalls;
    nativeDrawMask.End();
    gripDepth.End();
    if (lease.device && !lease.End()) {
        ++restoreFailures;
        return;
    }
    const auto stack = reinterpret_cast<std::uintptr_t>(saved) + 36,
               scene = static_cast<std::uintptr_t>(saved[2]);
    std::uintptr_t gripNode = 0, gripDraw = 0, gripDevice = 0;
    if (NativeSkin::GripDepthActive() && Read(stack + 0x1c, gripNode) && Read(gripNode + 4, gripDraw) &&
        Read(scene + 0x1366, gripDevice) && gripDevice) {
        auto* device = reinterpret_cast<IDirect3DDevice8*>(gripDevice);
        const auto frame = NativeSkin::GripDepthDraw(device, gripDraw);
        if (frame.role != NativeSkin::GripDepthRole::None) {
            // Normalise the arm depth while carrying ammo. Only the
            // ragdoll path needs to defer the animated limb draw itself.
            const bool haveDepth = NativeSkin::HoldingBody() && bodyDepth.Prepare(device, frame);
            gripDepth.Begin(device);
            if (gripDepth.device) {
                ++gripDepthDraws;
                UINT vertices = 0, start = 0;
                if (haveDepth && Read(stack + 0x14, vertices) && Read(stack + 0x20, start)) {
                    if (frame.role == NativeSkin::GripDepthRole::HeldBody)
                        bodyDepth.RecordBody(vertices, start, saved[4]);
                    else if (!frame.hideTorso &&
                             bodyDepth.RecordLimb(vertices, start, saved[4], D3DPT_TRIANGLESTRIP)) {
                        if (!nativeDrawMask.Begin(device))
                            bodyDepth.DropLastLimb();
                    }
                }
            }
            if (haveDepth && frame.role == NativeSkin::GripDepthRole::Player && !nativeDrawMask.device)
                bodyDepth.Replay();
        }
    }
    DrawLimbs(saved, scene, stack);
    if (nativeDrawMask.device)
        return;
    if (!rebindCoat || (saved[4] != kCoat.indices && saved[4] != kSuit.indices))
        return;
    ++indexCountMatches;
    std::uintptr_t mesh = 0, node = 0, draw = 0, deviceAddress = 0, streamOwner = 0, expectedBuffer = 0,
                   cacheBuffer = 0, offsets = 0;
    std::uint16_t part = 0;
    std::uint32_t vertices = 0, startIndex = 0;
    if (!Read(stack + 0x4c, mesh) || !Read(stack + 0x1c, node) || !Read(node + 4, draw) ||
        !Read(node + 0xc, offsets) || offsets != mesh || !Read(scene + 0x1366, deviceAddress) ||
        !deviceAddress || !Read(scene + 0x13d4, streamOwner) || !Read(streamOwner + 0x2c, expectedBuffer) ||
        !Read(mesh + 6, part) || !Read(stack + 0x14, vertices) || !Read(stack + 0x20, startIndex))
        return;
    const auto* spec = FindProfile(vertices, saved[4]);
    if (!spec)
        return;
    ++layoutMatches;
    auto* device = reinterpret_cast<IDirect3DDevice8*>(deviceAddress);
    NativeSkin::CoatPalette p;
    if (!NativeSkin::CurrentCoatPalette(device, draw, p)) {
        ++paletteUnavailable;
        return;
    }
    ++candidates;
    thread_local std::vector<unsigned char> body;
    if (!Profile(p, mesh, *spec, body)) {
        ++profileRejected;
        ++rejected;
        return;
    }
    if (!PaletteIsBound(device, p, *spec)) {
        ++gpuMismatch;
        ++rejected;
        return;
    }
    if (!Read(p.cache + 8, cacheBuffer) || !Read(cacheBuffer + 0x14, offsets) ||
        !Read(offsets + part * 4, cacheBuffer)) {
        ++rejected;
        return;
    }
    IDirect3DVertexBuffer8* stream = nullptr;
    IDirect3DIndexBuffer8* index = nullptr;
    UINT stride = 0, base = 0;
    D3DINDEXBUFFER_DESC desc{};
    const bool okay = SUCCEEDED(device->GetStreamSource(0, &stream, &stride)) && stream &&
                      reinterpret_cast<std::uintptr_t>(stream) == expectedBuffer &&
                      stride == H2CoatRebind::Stride && SUCCEEDED(device->GetIndices(&index, &base)) &&
                      index && base == cacheBuffer && SUCCEEDED(index->GetDesc(&desc)) &&
                      desc.Format == D3DFMT_INDEX16 && startIndex <= desc.Size / 2 &&
                      saved[4] <= desc.Size / 2 - startIndex;
    if (stream)
        stream->Release();
    if (index)
        index->Release();
    if (!okay || !UpdatedBuffer(device, p, *spec, body) ||
        !lease.Begin(device, privateBuffer, H2CoatRebind::Stride)) {
        ++rejected;
        return;
    }
    ++applied;
}
extern "C" void __cdecl H2CoatBefore(const std::uint32_t* saved) {
#ifdef H2_COAT_FIXTURE
    __asm__ __volatile__("fninit\n\tpxor %%xmm0,%%xmm0" ::: "xmm0");
#endif
    try {
        CoatBefore(saved);
    } catch (...) {
        ++rejected;
        nativeDrawMask.End();
        gripDepth.End();
        if (lease.device && !lease.End())
            ++restoreFailures;
    }
}
extern "C" void __cdecl H2CoatAfter(const std::uint32_t*) {
#ifdef H2_COAT_FIXTURE
    __asm__ __volatile__("fninit\n\tpxor %%xmm0,%%xmm0" ::: "xmm0");
#endif
    nativeDrawMask.End();
    gripDepth.End();
    if (lease.device && !lease.End()) {
        ++restoreFailures;
        if (logger)
            logger("H2 coat stream restoration failed; will retry before the next draw.");
    }
}
namespace NativeCoatFix {
void FinishGripDepth() {
    bodyDepth.Clear();
}
void ResetDevice() {
    bodyDepth.Reset();
    ClearLimbStrips();
}
void RecordAmmoDepth(IDirect3DDevice8* device, std::uintptr_t geometry, unsigned type, unsigned minIndex,
                     unsigned vertices, unsigned start, unsigned primitives) {
    DWORD colour = 0;
    std::uint32_t resource = 0;
    if (!Read(geometry + 0x68, resource) || !resource || !primitives || primitives > 65533 ||
        FAILED(device->GetRenderState(D3DRS_COLORWRITEENABLE, &colour)) || !(colour & 7))
        return;
    const bool strip = type == D3DPT_TRIANGLESTRIP;
    if (!strip && (type != D3DPT_TRIANGLELIST || primitives > 21845))
        return;
    const auto frame = NativeCamera::CurrentFrame();
    if (frame.cameraApplied && frame.pair && bodyDepth.Prepare(device, {frame.pair, frame.eye})) {
        DepthScope depth;
        depth.Begin(device);
        if (depth.device)
            bodyDepth.RecordSupply(geometry, resource, minIndex, vertices, start,
                                   strip ? primitives + 2 : primitives * 3,
                                   static_cast<D3DPRIMITIVETYPE>(type));
        depth.End();
    }
}
void RestoreGripDepth(IDirect3DDevice8* device) {
    if (bodyDepth.device != device ||
        (!bodyDepth.limbCount && !bodyDepth.supplyCount && bodyDepth.replayed == bodyDepth.count))
        return;
    IDirect3DSurface8* depth = nullptr;
    if (FAILED(device->GetDepthStencilSurface(&depth)) || !depth)
        return;
    const bool same = depth == bodyDepth.depth;
    depth->Release();
    if (!same)
        return;
    const auto begin = device->BeginScene();
    if (SUCCEEDED(begin) || begin == D3DERR_INVALIDCALL)
        bodyDepth.Replay(true);
    if (SUCCEEDED(begin))
        device->EndScene();
}
bool Install(Log log, bool rebind) {
    if (installed)
        return true;
    logger = log;
    rebindCoat = rebind;
    renderer = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"RenderD3D.dll"));
    const unsigned char before[] = {0x8B, 0x85, 0x66, 0x13, 0, 0};
    const unsigned char after[] = {0x8B, 0x4D, 0x40, 0x8B, 0x44, 0x24, 0x18};
    rendererBuild = H2RendererProfile::Identify(reinterpret_cast<HMODULE>(renderer));
    if ((rendererBuild != H2RendererProfile::Build::GogD3D &&
         rendererBuild != H2RendererProfile::Build::SteamD3D) ||
        !Match(RenderAt(0xBE0C), before, sizeof before) || !Match(RenderAt(0xBE2D), after, sizeof after))
        return false;
    auto* first = reinterpret_cast<void*>(RenderAt(0xBE0C));
    auto* second = reinterpret_cast<void*>(RenderAt(0xBE2D));
    if (MH_CreateHook(first, reinterpret_cast<void*>(&BeforeHook), &H2CoatBeforeTrampoline) != MH_OK)
        return false;
    if (MH_CreateHook(second, reinterpret_cast<void*>(&AfterHook), &H2CoatAfterTrampoline) != MH_OK) {
        MH_RemoveHook(first);
        return false;
    }
    if (MH_QueueEnableHook(first) != MH_OK || MH_QueueEnableHook(second) != MH_OK ||
        MH_ApplyQueued() != MH_OK) {
        MH_QueueDisableHook(first);
        MH_QueueDisableHook(second);
        MH_ApplyQueued();
        MH_RemoveHook(second);
        MH_RemoveHook(first);
        return false;
    }
    installed = true;
    if (log)
        log("H2 D3D main skin draw hooks installed for tracked body-grip depth and optional coat "
            "correction.");
    return true;
}
Stats Snapshot() {
    return {
        installed.load(),          candidates.load(),       applied.load(),           rejected.load(),
        restoreFailures.load(),    drawCalls.load(),        indexCountMatches.load(), layoutMatches.load(),
        paletteUnavailable.load(), profileRejected.load(),  gpuMismatch.load(),       gripDepthDraws.load(),
        gripDepthReplays.load(),   gripDepthRecords.load(), limbDraws.load(),         gripLimbReplays.load()};
}
} // namespace NativeCoatFix
