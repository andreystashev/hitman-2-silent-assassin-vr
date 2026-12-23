#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/h2_exe_profile.hpp"
#include <d3d8.h>
#include <GL/gl.h>
#include "MinHook.h"
#include "native_skin.hpp"
#include "native_camera.hpp"
#include "native_rig_math.hpp"
#include "native_head_skin_math.hpp"
#include "h2_head_skin_policy.hpp"
#include "native_head_skin_pair.hpp"
#include "native_head_skin_torso.hpp"
#include "native_skin_upload.hpp"
#include "h2_skeleton.hpp"
#include "render/h2_renderer_backend.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "render/h2_gl_skin_palette.hpp"
#include "render/h2_gl_skin_view.hpp"
#include "h2_skin_registry.hpp"
#include "native_body.hpp"
#include "game/interaction/native_grip.hpp"
#include "game/interaction/native_world_items.hpp"
#include <atomic>
#include <array>
#include <bcrypt.h>
#include <cstring>
extern "C" {
void* H2SkinTrampoline = nullptr;
void* H2SkinEpochTrampoline = nullptr;
void* H2GLSkinObserveTrampoline = nullptr;
void* H2GLSkinFilterTrampoline = nullptr;
void __cdecl H2SkinEpoch();
void __cdecl H2SkinObserve(const std::uint32_t* saved);
void __cdecl H2GLSkinObserve(const std::uint32_t* saved);
void __cdecl H2GLSkinFilter(const std::uint32_t* saved);
}
namespace {
using namespace NativeHeadSkinMath;
std::uintptr_t image = 0, renderer = 0;
H2RendererProfile::Build rendererBuild = H2RendererProfile::Build::Unknown;
std::uintptr_t RenderAt(std::uintptr_t rva) {
    const auto mapped = H2RendererProfile::Rva(rendererBuild, rva);
    return mapped ? renderer + mapped : 0;
}
std::atomic<bool> installed{false};
std::atomic<std::uint64_t> observed{0}, matched{0}, applied{0}, rejected{0}, auxiliary{0}, torso{0};
std::atomic<std::uint64_t> coatNoRecord{0}, coatNotReady{0}, coatFrame{0}, coatIdentity{0}, coatOwner{0},
    coatSource{0}, coatExact{0}, coatReused{0};
std::atomic<std::uint64_t> coatUnavailable{0}, coatStale{0}, coatVr{0}, coatContext{0}, coatColorPass{0},
    coatUploadMissing{0}, coatUploadRejected{0}, coatReconstructed{0}, coatBuildRejected{0};
std::atomic<std::uint32_t> coatLastMask{0}, coatLastAge{0};
std::atomic<long> coatLastContext{0};
SRWLOCK colorWitnessLock = SRWLOCK_INIT;
NativeSkin::ColorPassReasons coatColor, filterColor;
SRWLOCK torsoWitnessLock = SRWLOCK_INIT;
H2TorsoDiagnostics::Witness torsoWitness;
struct Palette {
    std::uintptr_t player = 0, cache = 0, bones = 0, data = 0, draw = 0, scene = 0;
    std::size_t bytes = 0;
    std::uint64_t serial = 0;
    DWORD tick = 0;
    H2Skeleton::Metadata metadata;
};
thread_local H2SkinRegistry::Registry<Palette, 32> palettes;
thread_local std::uint64_t recordSerial = 0;
thread_local NativeSkinUpload::Batch uploadBatch;
// A draw candidate must not replace the batch currently supplying segmented
// shader uploads. It is read-only evidence until the caller checks the GPU.
thread_local NativeSkinUpload::Batch coatBatch;
thread_local NativeHeadSkinPair::Correction pairCorrection;
struct GLRecord {
    std::uintptr_t player = 0, cache = 0, bones = 0, data = 0, draw = 0, scene = 0;
    DWORD tick = 0;
    H2Skeleton::Metadata metadata;
};
thread_local GLRecord glRecord;
template <class T> bool Read(std::uintptr_t at, T& value) {
    SIZE_T n = 0;
    return at &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), &value, sizeof value, &n) &&
           n == sizeof value;
}
bool Match(std::uintptr_t at, const unsigned char* wanted, std::size_t size) {
    unsigned char b[24]{};
    SIZE_T n = 0;
    return size <= sizeof b &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), b, size, &n) && n == size &&
           !std::memcmp(b, wanted, size);
}
Vec3 Transform(const Matrix& m, Vec3 v) {
    const auto* a = m.values;
    return {a[0] * v.x + a[1] * v.y + a[2] * v.z + a[3], a[4] * v.x + a[5] * v.y + a[6] * v.z + a[7],
            a[8] * v.x + a[9] * v.y + a[10] * v.z + a[11]};
}
bool TorsoHash(const void* data, ULONG length, unsigned vertices) {
    constexpr unsigned char suit[32] = {0x49, 0x6e, 0x63, 0x27, 0xcb, 0x73, 0x82, 0x52, 0xd5, 0x64, 0x78,
                                        0x01, 0x28, 0x4f, 0xf1, 0xe3, 0x62, 0xab, 0xdb, 0xde, 0x2d, 0x4c,
                                        0xe2, 0x66, 0x58, 0x2c, 0x06, 0xbf, 0xf1, 0xf6, 0x98, 0x10};
    constexpr unsigned char coat[32] = {0xef, 0x7d, 0x85, 0x01, 0x3a, 0x16, 0xd7, 0x83, 0xc2, 0xef, 0x26,
                                        0x15, 0x20, 0xcf, 0xd8, 0x2b, 0x42, 0xd5, 0x26, 0x6c, 0xec, 0x38,
                                        0x99, 0x4f, 0x2c, 0x92, 0xb7, 0xf9, 0x18, 0x82, 0x2e, 0xd4};
    if (vertices != 612 && vertices != 789)
        return false;
    const auto& expected = vertices == 789 ? coat : suit;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD size = 0, got = 0;
    unsigned char digest[32]{};
    std::array<unsigned char, 4096> storage{};
    bool okay = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return false;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&size), sizeof size, &got, 0) >=
            0 &&
        size && size <= storage.size() &&
        BCryptCreateHash(alg, &hash, storage.data(), size, nullptr, 0, 0) >= 0 &&
        BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(data)), length, 0) >= 0 &&
        BCryptFinishHash(hash, digest, sizeof digest, 0) >= 0)
        okay = !std::memcmp(digest, expected, sizeof digest);
    if (hash)
        BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    return okay;
}
void CaptureTorsoWitness(const Palette& p, const NativeSkinUpload::Batch& batch) {
    static thread_local DWORD previous = 0;
    const auto now = GetTickCount();
    if (previous && DWORD(now - previous) < 1000)
        return;
    previous = now;
    H2TorsoDiagnostics::Witness next;
    next.tick = now;
    const auto& m = p.metadata;
    if (m.count == 69 && m.Find("SPINE_1") == 3 && m.Find("NECK") == 4 && m.Find("HEAD") == 5) {
        std::uintptr_t mesh = m.primitive, match = 0;
        std::array<std::uintptr_t, 32> seen{};
        unsigned visited = 0, vertexCount = 0;
        while (mesh && visited < seen.size()) {
            bool duplicate = false;
            for (unsigned i = 0; i < visited; ++i)
                if (seen[i] == mesh)
                    duplicate = true;
            if (duplicate) {
                match = 0;
                break;
            }
            seen[visited++] = mesh;
            std::uint16_t count = 0;
            std::uint32_t offset = 0;
            if (!Read(mesh + 0x16, count) || !Read(mesh + 8, offset)) {
                match = 0;
                break;
            }
            if (count == 612 || count == 789) {
                if (match) {
                    match = 0;
                    break;
                }
                match = mesh;
                vertexCount = count;
            }
            if (offset && m.resources + offset < m.resources) {
                match = 0;
                break;
            }
            mesh = offset ? m.resources + offset : 0;
        }
        // An incomplete chain cannot establish unique mesh identity.
        if (mesh)
            match = 0;
        constexpr H2CoatRebind::Segment suit[] = {{60, 12},  {12, 96},  {36, 276},
                                                  {36, 504}, {24, 732}, {24, 780}};
        constexpr H2CoatRebind::Segment coat[] = {{60, 12}, {12, 84}, {48, 276}, {48, 504}, {96, 732}};
        const auto* expected = vertexCount == 789 ? coat : suit;
        const unsigned expectedCount = vertexCount == 789 ? 5u : 6u;
        std::uint32_t vertexOffset = 0, segmentCount = 0, segmentOffset = 0;
        std::array<H2CoatRebind::Segment, 6> segments{};
        static thread_local std::array<std::uint8_t, 789 * H2CoatRebind::Stride> vertices{};
        const auto vertexBytes = vertexCount * H2CoatRebind::Stride;
        SIZE_T got = 0;
        if (match && Read(match + 0x1c, vertexOffset) && vertexOffset &&
            m.resources + vertexOffset >= m.resources && Read(match + 0xa0, segmentCount) &&
            segmentCount == expectedCount && Read(match + 0xa4, segmentOffset) && segmentOffset &&
            m.resources + segmentOffset >= m.resources &&
            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(m.resources + segmentOffset),
                              segments.data(), expectedCount * sizeof(segments[0]), &got) &&
            got == expectedCount * sizeof(segments[0]) &&
            !std::memcmp(segments.data(), expected, expectedCount * sizeof(segments[0])) &&
            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(m.resources + vertexOffset),
                              vertices.data(), vertexBytes, &got) &&
            got == vertexBytes && TorsoHash(vertices.data(), static_cast<ULONG>(vertexBytes), vertexCount)) {
            H2TorsoDiagnostics::Witness sample;
            if (H2TorsoDiagnostics::Calculate(vertices.data(), vertexBytes, segments.data(), expectedCount,
                                              batch.original.data(), batch.matrices.data(), m.count,
                                              sample)) {
                sample.tick = now;
                next = sample;
            }
        }
    }
    AcquireSRWLockExclusive(&torsoWitnessLock);
    torsoWitness = next;
    ReleaseSRWLockExclusive(&torsoWitnessLock);
}
template <class Record>
bool BuildPalette(const Record& p, const NativeCamera::Frame& frame, const Matrix* native, Matrix* filtered) {
    const auto size = p.metadata.count * sizeof(Matrix);
    const auto& m = p.metadata;
    const unsigned head = m.Find("HEAD"), neck = m.Find("NECK"), upper = m.Find("SPINE_1");
    std::array<Definition, MaximumBones> definitions{};
    std::memcpy(definitions.data(), m.definition.data(), m.count * sizeof(Definition));
    bool mask[MaximumBones]{};
    CameraPose headPose, neckPose;
    if (!H2HeadSkinPolicy::Mask(definitions.data(), m.count, head, neck, mask, frame.firstPersonSequence) ||
        !Read(p.bones + head * sizeof(CameraPose), headPose) ||
        !Read(p.bones + neck * sizeof(CameraPose), neckPose)) {
        return false;
    }
    Vec3 target;
    if (!NeckTarget(definitions.data(), m.count, head, neck, headPose, neckPose, target)) {
        return false;
    }
    target.y -= 1.8f;
    Vec3 retraction{};
    if (!frame.firstPersonSequence) {
        const unsigned left = m.Find("LEFT_EYE"), right = m.Find("RIGHT_EYE");
        CameraPose standingHead, standingNeck, leftEye, rightEye;
        if (left < m.count && right < m.count && left != right && definitions[left].parent == head &&
            definitions[right].parent == head && Read(m.standing + head * sizeof(CameraPose), standingHead) &&
            Read(m.standing + neck * sizeof(CameraPose), standingNeck) &&
            Read(m.standing + left * sizeof(CameraPose), leftEye) &&
            Read(m.standing + right * sizeof(CameraPose), rightEye)) {
            const auto face =
                Subtract(Scale(Add(leftEye.position, rightEye.position), .5f), standingHead.position);
            const auto length = std::hypot(face.x, face.z);
            const auto separation = Subtract(leftEye.position, rightEye.position);
            const auto width = Dot(separation, separation);
            if (Finite(face) && length > .5f && length < 30.f && width >= 4.f && width <= 100.f &&
                Finite(standingNeck.position)) {
                const Vec3 forward{face.x / length, 0.f, face.z / length};
                const float advance = Dot(Subtract(neckPose.position, standingNeck.position), forward);
                target = Subtract(target, Scale(forward, 3.f + std::clamp(advance, 0.f, 6.f)));
                retraction =
                    NativeHeadSkinTorso::NeckRetraction(neckPose.position, standingNeck.position,
                                                        Scale(Add(leftEye.position, rightEye.position), .5f),
                                                        standingHead.position, NativeGrip::UnitsPerMetre());
                if (frame.upperBodyValid)
                    retraction = NativeHeadSkinTorso::CollarOffset(neckPose.position, standingNeck.position,
                                                                   frame.upperBodyOffset,
                                                                   NativeGrip::UnitsPerMetre(), retraction);
                target = Add(target, retraction);
                target.y -= 3.f;
            }
        }
    }
    constexpr float collar = 0.f;
    // Prove the H2 3x4 row layout and bind correction against THIS outfit and
    // actual cumulative bones. Similar-looking shader constants cannot qualify.
    for (unsigned index : {head, neck, upper, m.Find("LEFT_HAND"), m.Find("RIGHT_HAND")}) {
        CameraPose bind, posed;
        if (index >= m.count || !Read(m.standing + index * sizeof(CameraPose), bind) ||
            !Read(p.bones + index * sizeof(CameraPose), posed)) {
            return false;
        }
        const auto delta = Subtract(Transform(native[index], bind.position), posed.position);
        if (!Finite(delta) || Dot(delta, delta) > .01f) {
            return false;
        }
    }
    // A private upload copy preserves native eyes, hit skeleton, attachments,
    // shadow maps, other people and inventory/cinematic render views.
    std::memcpy(filtered, native, size);
    NativeHeadSkinPair::Key correctionKey = {frame.pair, p.player, p.cache, p.data, m.primitive,
                                             m.count,    upper,    neck,    target};
    correctionKey.upperSource = native[upper];
    correctionKey.neckSource = native[neck];
    correctionKey.collar = collar;
    bool upright = false;
    if (pairCorrection.Apply(correctionKey, filtered))
        upright = pairCorrection.torso;
    else {
        unsigned hidden = 0;
        if (!CopyWithoutHead(native, m.count, mask, target, filtered, hidden, neck, collar))
            return false;
        float correction = 0.f;
        upright = !frame.firstPersonSequence &&
                  NativeHeadSkinTorso::Upright(filtered, m.count, definitions.data(), upper, neck,
                                               neckPose.position, correction, .61f, retraction);
        pairCorrection.Capture(correctionKey, filtered, mask, upright, correction);
    }
    if (upright)
        ++torso;
    return true;
}
bool ColorPass(IDirect3DDevice8* device, bool coat = false) {
    NativeSkin::ColorPassReasons probe;
    probe.lastDevice = reinterpret_cast<std::uintptr_t>(device);
    if (!device)
        return false;
    DWORD mask = 0;
    const auto state = device->GetRenderState(D3DRS_COLORWRITEENABLE, &mask);
    IDirect3DSurface8* target = nullptr;
    IDirect3DSurface8* back = nullptr;
    const auto targetResult = device->GetRenderTarget(&target),
               backResult = device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back);
    probe.lastColorWrite = mask;
    probe.lastStateResult = state;
    probe.lastTargetResult = targetResult;
    probe.lastBackResult = backResult;
    probe.lastTarget = reinterpret_cast<std::uintptr_t>(target);
    probe.lastBack = reinterpret_cast<std::uintptr_t>(back);
    unsigned reason = 0;
    bool same = false;
    if (FAILED(state))
        reason |= 1;
    else if (!(mask & 7))
        reason |= 2;
    if (FAILED(targetResult) || !target)
        reason |= 4;
    if (FAILED(backResult) || !back)
        reason |= 8;
    if (!(reason & 12)) {
        same = target == back;
        if (same)
            probe.direct = 1;
        else {
            // COM permits distinct pointers for the same non-IUnknown
            // interface. Only canonical IUnknown identity proves that two
            // wrappers refer to the same actual backbuffer; size/format do not.
            constexpr GUID unknown = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
            IUnknown *targetIdentity = nullptr, *backIdentity = nullptr;
            const auto a = target->QueryInterface(unknown, reinterpret_cast<void**>(&targetIdentity));
            const auto b = back->QueryInterface(unknown, reinterpret_cast<void**>(&backIdentity));
            probe.lastTargetIdentityResult = a;
            probe.lastBackIdentityResult = b;
            probe.lastTargetIdentity = reinterpret_cast<std::uintptr_t>(targetIdentity);
            probe.lastBackIdentity = reinterpret_cast<std::uintptr_t>(backIdentity);
            if (FAILED(a) || FAILED(b) || !targetIdentity || !backIdentity)
                reason |= 16;
            else if (targetIdentity != backIdentity)
                reason |= 32;
            else {
                same = true;
                probe.canonical = 1;
            }
            if (targetIdentity)
                targetIdentity->Release();
            if (backIdentity)
                backIdentity->Release();
        }
    }
    if (target)
        target->Release();
    if (back)
        back->Release();
    probe.lastReason = reason;
    AcquireSRWLockExclusive(&colorWitnessLock);
    auto& totals = coat ? coatColor : filterColor;
    probe.direct += totals.direct;
    probe.canonical += totals.canonical;
    probe.stateFailed = totals.stateFailed + bool(reason & 1);
    probe.colorDisabled = totals.colorDisabled + bool(reason & 2);
    probe.targetFailed = totals.targetFailed + bool(reason & 4);
    probe.backFailed = totals.backFailed + bool(reason & 8);
    probe.identityFailed = totals.identityFailed + bool(reason & 16);
    probe.differentTarget = totals.differentTarget + bool(reason & 32);
    totals = probe;
    ReleaseSRWLockExclusive(&colorWitnessLock);
    return !reason && same;
}
__attribute__((naked)) void ObserveHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $528,%esp\n\tandl $-16,%esp\n\tfxsave (%esp)\n\tmovl "
        "%eax,512(%esp)\n\tpushl %eax\n\tcall _H2SkinObserve\n\taddl $4,%esp\n\tfxrstor (%esp)\n\tmovl "
        "512(%esp),%esp\n\tpopal\n\tpopfl\n\tjmp *_H2SkinTrampoline\n\t");
}
__attribute__((naked)) void EpochHook() {
    __asm__ __volatile__("pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $528,%esp\n\tandl $-16,%esp\n\tfxsave "
                         "(%esp)\n\tmovl %eax,512(%esp)\n\tcall _H2SkinEpoch\n\tfxrstor (%esp)\n\tmovl "
                         "512(%esp),%esp\n\tpopal\n\tpopfl\n\tjmp *_H2SkinEpochTrampoline\n\t");
}
__attribute__((naked)) void GLObserveHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $528,%esp\n\tandl $-16,%esp\n\tfxsave (%esp)\n\tmovl "
        "%eax,512(%esp)\n\tpushl %eax\n\tcall _H2GLSkinObserve\n\taddl $4,%esp\n\tfxrstor (%esp)\n\tmovl "
        "512(%esp),%esp\n\tpopal\n\tpopfl\n\tjmp *_H2GLSkinObserveTrampoline\n\t");
}
__attribute__((naked)) void GLFilterHook() {
    __asm__ __volatile__(
        "pushfl\n\tpushal\n\tmovl %esp,%eax\n\tsubl $528,%esp\n\tandl $-16,%esp\n\tfxsave (%esp)\n\tmovl "
        "%eax,512(%esp)\n\tpushl %eax\n\tcall _H2GLSkinFilter\n\taddl $4,%esp\n\tfxrstor (%esp)\n\tmovl "
        "512(%esp),%esp\n\tpopal\n\tpopfl\n\tjmp *_H2GLSkinFilterTrampoline\n\t");
}
} // namespace
#ifdef H2_GL_SKIN_FIXTURE
extern "C" void* H2GLFixtureObserveHook() {
    return reinterpret_cast<void*>(&GLObserveHook);
}
extern "C" void* H2GLFixtureFilterHook() {
    return reinterpret_cast<void*>(&GLFilterHook);
}
#endif
#ifdef H2_SKIN_COAT_FIXTURE
extern "C" bool H2SkinColorFixture(IDirect3DDevice8* device) {
    return ColorPass(device, true);
}
// Seeds observer evidence only in an isolated test executable. The production
// DLL obtains these records exclusively from the signature-checked observer.
extern "C" bool H2SkinCoatFixtureSeed(std::uintptr_t player, std::uintptr_t cache, std::uintptr_t bones,
                                      std::uintptr_t data, std::uintptr_t draw,
                                      const H2Skeleton::Metadata* metadata, unsigned age, bool reset) {
    if (!metadata)
        return false;
    installed = true;
    palettes.Clear();
    if (reset) {
        uploadBatch = {};
        coatBatch = {};
        pairCorrection = {};
    }
    Palette p;
    p.player = player;
    p.cache = cache;
    p.bones = bones;
    p.data = data;
    p.draw = draw;
    p.metadata = *metadata;
    p.bytes = metadata->count * sizeof(Matrix);
    p.serial = ++recordSerial;
    p.tick = GetTickCount() - age;
    return palettes.Add(p);
}
#endif
namespace {
std::uintptr_t (*heldBodyQuery)(unsigned) = nullptr;
struct GripDepthOwner {
    std::uintptr_t draw = 0, actor = 0, scene = 0;
    bool player = false;
};
thread_local std::array<GripDepthOwner, 48> gripDepthDraws{};
thread_local unsigned gripDepthCount = 0;
} // namespace
extern "C" void __cdecl H2SkinEpoch() {
    palettes.Clear();
    gripDepthCount = 0;
}
extern "C" void __cdecl H2SkinObserve(const std::uint32_t* saved) {
    // RenderD3D+AE71 is immediately AFTER its native bone-cache lookup.
    // EAX=cache, EBP=scene, ESI=primitive; [ESP+10] points at the draw record.
    // Observe provenance only. Neither animation nor the original palette is written.
    const auto cache = static_cast<std::uintptr_t>(saved[7]);
    const auto scene = static_cast<std::uintptr_t>(saved[2]);
    const auto primitive = static_cast<std::uintptr_t>(saved[1]);
    const auto stack = reinterpret_cast<std::uintptr_t>(saved) + 36;
    std::uintptr_t system = 0, main = 0, owner = 0, player = 0, table = 0, iterator = 0, draw = 0, data = 0,
                   bones = 0;
    unsigned index = 0, count = 0;
    // The original loop index is zero at the start of each batch. Read every
    // actor's allocation before considering ownership, so reused ranges revoke
    // player records and unreadable inputs revoke the entire batch.
    if (!Read(stack + 0x14, index) || !Read(stack + 0x10, iterator) || !Read(iterator, draw) ||
        !Read(draw + 0x50, data) || !Read(primitive + 0x84, count) || count > 1024) {
        palettes.Clear();
        return;
    }
    if (!count) {
        palettes.Observe(index, data, 0, true);
        return;
    }
    const auto bytes = std::size_t(count) * sizeof(Matrix);
    if (!H2SkinRegistry::Registry<Palette, 32>::Range(data, bytes)) {
        palettes.Clear();
        return;
    }
    palettes.Observe(index, data, bytes, true);
    if (!Read(image + H2ExeProfile::Rva(0x2A8C64), system) || !Read(system + 0x170C, main) || scene != main ||
        !Read(cache, owner) || !Read(owner + 0x54, player) || !Read(player, table))
        return;
    const bool playerModel = table == image + H2ExeProfile::Rva(0x258B60);
    if (heldBodyQuery && gripDepthCount < gripDepthDraws.size()) {
        const auto left = heldBodyQuery(0), right = heldBodyQuery(1);
        if (((left || right) && (playerModel || player == left || player == right)) ||
            (playerModel && NativeWorldItems::SupplyGripMask()))
            gripDepthDraws[gripDepthCount++] = {draw, player, scene, playerModel};
    }
    if (!playerModel || !Read(cache + 0x18, bones) || !bones)
        return;
    H2Skeleton::Metadata metadata;
    if (!H2Skeleton::Load(
            image, player, [](auto at, auto& v) { return Read(at, v); }, metadata) ||
        metadata.base != owner || metadata.primitive != primitive || metadata.count != count)
        return;
    if (!++recordSerial)
        ++recordSerial;
    Palette p;
    p.player = player;
    p.cache = cache;
    p.bones = bones;
    p.data = data;
    p.draw = draw;
    p.scene = scene;
    p.bytes = bytes;
    p.serial = recordSerial;
    p.tick = GetTickCount();
    p.metadata = metadata;
    if (palettes.Add(p))
        ++observed;
}
extern "C" void __cdecl H2GLSkinObserve(const std::uint32_t* saved) {
#ifdef H2_GL_SKIN_FIXTURE
    __asm__ __volatile__("fninit\n\tpxor %%xmm0,%%xmm0" ::: "xmm0");
#endif
    glRecord = {};
    // +8D15: EAX is the just-queried bone cache, ESI the current draw
    // record, EBP the scene. Always revoke stale records, including NPCs.
    const auto cache = static_cast<std::uintptr_t>(saved[7]), draw = static_cast<std::uintptr_t>(saved[1]),
               scene = static_cast<std::uintptr_t>(saved[2]);
    std::uintptr_t system = 0, main = 0, owner = 0, player = 0, table = 0, bones = 0, data = 0;
    std::uint32_t primitiveOffset = 0;
    if (!Read(image + H2ExeProfile::Rva(0x2A8C64), system) || !Read(system + 0x170C, main) || scene != main ||
        !Read(cache, owner) || !Read(owner + 0x54, player) || !Read(player, table) ||
        table != image + H2ExeProfile::Rva(0x258B60) || !Read(cache + 0x18, bones) || !bones ||
        !Read(draw + 0x50, data) || !data || !Read(draw + 0x40, primitiveOffset))
        return;
    H2Skeleton::Metadata metadata;
    if (!H2Skeleton::Load(
            image, player, [](auto at, auto& value) { return Read(at, value); }, metadata) ||
        metadata.base != owner || metadata.primitive - metadata.resources != primitiveOffset)
        return;
    ++observed;
    glRecord = {player, cache, bones, data, draw, scene, GetTickCount(), metadata};
}
extern "C" void __cdecl H2GLSkinFilter(const std::uint32_t* saved) {
#ifdef H2_GL_SKIN_FIXTURE
    __asm__ __volatile__("fninit\n\tpxor %%xmm0,%%xmm0" ::: "xmm0");
#endif
    const auto p = glRecord;
    glRecord = {};
    const auto frame = NativeCamera::CurrentFrame();
    if (!p.tick || GetTickCount() - p.tick > 100 || !VRBridge::Ready() || !frame.cameraApplied ||
        !wglGetCurrentContext() ||
        (!frame.firstPersonSequence && NativeCamera::InputContext() != VRIPC::kInputGame))
        return;
    const auto stack = reinterpret_cast<std::uintptr_t>(saved) + 36,
               mesh = static_cast<std::uintptr_t>(saved[0]);
    std::uintptr_t node = 0, draw = 0, resources = 0, owner = 0, bones = 0, data = 0;
    unsigned char action = 1;
    unsigned mode = 0, count = 0, offset = 0;
    if (!Read(stack + 0x14, node) || !Read(node + 4, draw) || draw != p.draw ||
        !Read(stack + 0x24, resources) || resources != p.metadata.resources || !Read(p.cache, owner) ||
        owner != p.metadata.base || !Read(p.cache + 0x18, bones) || bones != p.bones ||
        !Read(draw + 0x50, data) || data != p.data ||
        (!frame.firstPersonSequence &&
         (!Read(p.player + 0x11E0, action) || action || !Read(p.player + 0x11F0, mode) || mode != 1)) ||
        !Read(mesh + 0xA0, count) || !count || count > 256 || !Read(mesh + 0xA4, offset) || !offset)
        return;
    GLint buffer = 0, viewport[4]{};
    GLboolean mask[4]{};
    GLfloat projection[16]{}, modelview[16]{};
    glGetIntegerv(GL_DRAW_BUFFER, &buffer);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glGetFloatv(GL_PROJECTION_MATRIX, projection);
    glGetFloatv(GL_MODELVIEW_MATRIX, modelview);
    RECT client{};
    const auto dc = wglGetCurrentDC();
    CameraPose root;
    if (!frame.cameraApplied || buffer != GL_BACK || !mask[0] || !mask[1] || !mask[2] ||
        !std::isfinite(projection[11]) || !std::isfinite(projection[15]) ||
        std::fabs(projection[11]) < .0001f || std::fabs(projection[15]) > .0001f ||
        !glIsEnabled(GL_DEPTH_TEST) || glIsEnabled(GL_STENCIL_TEST) || glIsEnabled(GL_POLYGON_OFFSET_FILL) ||
        !dc || !GetClientRect(WindowFromDC(dc), &client) || viewport[0] || viewport[1] ||
        viewport[2] != client.right || viewport[3] != client.bottom ||
        !NativeBody::WorldRoot(
            p.player, [](auto at, auto& value) { return Read(at, value); }, root) ||
        !H2GLSkinView::MainView(modelview, frame.eyePose, root)) {
        ++auxiliary;
        return;
    }
    ++matched;
    std::array<H2GLSkinPalette::Segment, 256> segments{};
    const auto segmentAddress = resources + offset;
    if (segmentAddress < resources) {
        ++rejected;
        return;
    }
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(segmentAddress), segments.data(),
                           count * sizeof(segments[0]), &got) ||
        got != count * sizeof(segments[0])) {
        ++rejected;
        return;
    }
    // The stack table occupies [ESP+88, ESP+568), before the renderer's
    // separately allocated complete-palette buffer.
    constexpr std::size_t maxWords = (0x568 - 0x88) / 4;
    std::array<std::uint32_t, maxWords> local{};
    std::size_t words = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (segments[i].words > maxWords - words) {
            ++rejected;
            return;
        }
        words += segments[i].words;
    }
    if (!words ||
        !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(stack + 0x88), local.data(),
                           words * 4, &got) ||
        got != words * 4) {
        ++rejected;
        return;
    }
    std::array<Matrix, MaximumBones> native{}, filtered{};
    const auto size = p.metadata.count * sizeof(Matrix);
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(p.data), native.data(), size, &got) ||
        got != size) {
        ++rejected;
        return;
    }
    if (!BuildPalette(p, frame, native.data(), filtered.data()) ||
        !H2GLSkinPalette::Apply(true, true, native.data(), filtered.data(), p.metadata.count, segments.data(),
                                count, local.data(), words)) {
        ++rejected;
        return;
    }
    MEMORY_BASIC_INFORMATION info{};
    const auto destination = stack + 0x88;
    if (!VirtualQuery(reinterpret_cast<void*>(destination), &info, sizeof info) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        ((info.Protect & 0xff) != PAGE_READWRITE && (info.Protect & 0xff) != PAGE_WRITECOPY) ||
        destination + words * 4 < destination ||
        destination + words * 4 > reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize) {
        ++rejected;
        return;
    }
    std::memcpy(reinterpret_cast<void*>(destination), local.data(), words * 4);
    ++applied;
}
namespace NativeSkin {
void SetHeldBodyQuery(std::uintptr_t (*query)(unsigned)) {
    heldBodyQuery = query;
}
bool HoldingBody() {
    return heldBodyQuery && (heldBodyQuery(0) || heldBodyQuery(1));
}
bool GripDepthActive() {
    return gripDepthCount && (HoldingBody() || NativeWorldItems::SupplyGripMask());
}
GripDepthFrame GripDepthDraw(IDirect3DDevice8* device, std::uintptr_t draw) {
    if (!draw || !GripDepthActive() || !VRBridge::Ready())
        return {};
    const auto frame = NativeCamera::CurrentFrame();
    if (!frame.cameraApplied || !frame.renderCamera || frame.firstPersonSequence)
        return {};
    for (unsigned i = gripDepthCount; i > 0; --i) {
        const auto& owner = gripDepthDraws[i - 1];
        if (owner.draw != draw)
            continue;
        std::uintptr_t view = 0;
        if (!Read(owner.scene + 0x2F, view) || view != frame.renderCamera || !ColorPass(device))
            return {};
        const auto body = owner.actor && (owner.actor == heldBodyQuery(0) || owner.actor == heldBodyQuery(1));
        if (body || owner.player)
            return {frame.pair, frame.eye, body ? GripDepthRole::HeldBody : GripDepthRole::Player,
                    frame.hideTorso};
        return {};
    }
    return {};
}
bool PlayerLimbSkin(IDirect3DDevice8* device, std::uintptr_t draw, LimbSkin& result) {
    const auto* p = draw ? palettes.FindDraw(draw) : nullptr;
    if (!p || !p->tick || GetTickCount() - p->tick > 100 || !VRBridge::Ready())
        return false;
    const auto frame = NativeCamera::CurrentFrame();
    if (!frame.hideTorso || !frame.cameraApplied || !frame.renderCamera)
        return false;
    const auto& metadata = p->metadata;
    LimbSkin next;
    next.player = p->player;
    next.resources = metadata.resources;
    next.count = metadata.count;
    next.pair = frame.pair;
    next.eye = frame.eye;
    std::uintptr_t view = 0;
    if (!next.count || next.count > next.limb.size() || !Read(p->scene + 0x2F, view) ||
        view != frame.renderCamera || !ColorPass(device))
        return false;
    const unsigned left = metadata.Find("LEFT_UPPER_ARM"), right = metadata.Find("RIGHT_UPPER_ARM");
    if (left >= next.count || right >= next.count || left == right)
        return false;
    const unsigned leftLeg = metadata.Find("LEFT_THIGH"), rightLeg = metadata.Find("RIGHT_THIGH");
    for (unsigned i = 0; i < next.count; ++i) {
        unsigned bone = i;
        for (unsigned depth = 0; bone < next.count && depth < next.count; ++depth) {
            if (bone == left || bone == right || bone == leftLeg || bone == rightLeg) {
                next.limb[i] = true;
                break;
            }
            const auto parent = metadata.definition[bone].parent;
            if (parent == bone)
                break;
            bone = parent;
        }
    }
    result = next;
    return true;
}
bool CurrentCoatPalette(IDirect3DDevice8* device, std::uintptr_t draw, CoatPalette& result) {
    const auto* found = palettes.FindDraw(draw);
    if (!found) {
        ++coatNoRecord;
        return false;
    }
    const auto p = *found;
    const auto age = DWORD(GetTickCount() - p.tick);
    const auto context = NativeCamera::InputContext();
    unsigned mask = 0;
    if (!installed || !device || !draw) {
        mask |= 1;
        ++coatUnavailable;
    }
    if (!p.tick || age > 100) {
        mask |= 2;
        ++coatStale;
    }
    if (!VRBridge::Ready()) {
        mask |= 4;
        ++coatVr;
    }
    if (context != VRIPC::kInputGame) {
        mask |= 8;
        ++coatContext;
    }
    if (device && !ColorPass(device, true)) {
        mask |= 16;
        ++coatColorPass;
    }
    coatLastMask = mask;
    coatLastAge = age;
    coatLastContext = context;
    if (mask) {
        ++coatNotReady;
        return false;
    }
    const auto frame = NativeCamera::CurrentFrame();
    std::uintptr_t data = 0, owner = 0, bones = 0;
    std::uint32_t primitive = 0;
    unsigned char action = 1;
    unsigned mode = 0;
    if (!frame.cameraApplied || !frame.pair || frame.eye > 1) {
        ++coatFrame;
        return false;
    }
    const NativeSkinUpload::Key current = {p.serial,         frame.pair, p.player,
                                           p.cache,          p.data,     p.bones,
                                           p.metadata.count, frame.eye,  p.metadata.primitive};
    if (!current.Valid()) {
        ++coatIdentity;
        return false;
    }
    if (!Read(draw + 0x50, data) || data != p.data || !Read(draw + 0x40, primitive) ||
        p.metadata.primitive - p.metadata.resources != primitive || !Read(p.cache, owner) ||
        owner != p.metadata.base || !Read(p.cache + 0x18, bones) || bones != p.bones ||
        !Read(p.player + 0x11E0, action) || action || !Read(p.player + 0x11F0, mode) || mode != 1) {
        ++coatOwner;
        return false;
    }
    std::array<Matrix, MaximumBones> currentSource{};
    SIZE_T got = 0;
    const auto size = p.metadata.count * sizeof(Matrix);
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(p.data), currentSource.data(), size,
                           &got) ||
        got != size) {
        ++coatSource;
        return false;
    }
    const NativeSkinUpload::Batch* candidate = &uploadBatch;
    if (!uploadBatch.Reusable(current, currentSource.data())) {
        if (!uploadBatch.attempted)
            ++coatUploadMissing;
        else if (!uploadBatch.accepted)
            ++coatUploadRejected;
        // D3D can keep shader registers bound without issuing a new upload.
        // Reconstruct only this proven draw's expected palette. This neither
        // uploads constants nor changes the upload batch; the coat caller must
        // still compare every used GPU register byte-for-byte before binding.
        if (!coatBatch.Reusable(current, currentSource.data()) &&
            !coatBatch.Prepare(current, currentSource.data(), [&](Matrix* filtered) {
                return BuildPalette(p, frame, currentSource.data(), filtered);
            })) {
            ++coatBuildRejected;
            return false;
        }
        candidate = &coatBatch;
        ++coatReconstructed;
    }
    CoatPalette out;
    out.player = p.player;
    out.primitive = p.metadata.primitive;
    out.resources = p.metadata.resources;
    out.data = p.data;
    out.cache = p.cache;
    out.count = p.metadata.count;
    out.head = p.metadata.Find("HEAD");
    out.neck = p.metadata.Find("NECK");
    if (out.count > 96 || out.head >= out.count || out.neck >= out.count)
        return false;
    std::memcpy(out.original, candidate->original.data(), out.count * sizeof(Matrix));
    std::memcpy(out.filtered, candidate->matrices.data(), out.count * sizeof(Matrix));
    result = out;
    if (candidate->key.record == p.serial)
        ++coatExact;
    else
        ++coatReused;
    CaptureTorsoWitness(p, *candidate);
    // A caller must prove every used GPU register is still exactly out.filtered
    // before using this candidate. NativeCoatFix::PaletteIsBound enforces it.
    return true;
}
bool Install(Log log, bool openGlReplay) {
    if (installed)
        return true;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto module = GetModuleHandleW(openGlReplay ? L"RenderOpenGL.dll" : L"RenderD3D.dll");
    renderer = reinterpret_cast<std::uintptr_t>(module);
    rendererBuild = H2RendererProfile::Identify(module);
    if (rendererBuild == H2RendererProfile::Build::Unknown)
        return false;
    if (openGlReplay) {
        const unsigned char observe[] = {0xF6, 0x85, 0x34, 0x11, 0x00, 0x00, 0x04};
        const unsigned char filter[] = {0x0F, 0xB7, 0x47, 0x16, 0x8B, 0x0D};
        if (!H2RendererBackend::VerifyOpenGL(module) || !Match(RenderAt(0x8D15), observe, sizeof observe) ||
            !Match(RenderAt(0x8DC3), filter, sizeof filter))
            return false;
        auto* first = reinterpret_cast<void*>(RenderAt(0x8D15));
        auto* second = reinterpret_cast<void*>(RenderAt(0x8DC3));
        if (MH_CreateHook(first, reinterpret_cast<void*>(&GLObserveHook), &H2GLSkinObserveTrampoline) !=
            MH_OK)
            return false;
        if (MH_CreateHook(second, reinterpret_cast<void*>(&GLFilterHook), &H2GLSkinFilterTrampoline) !=
            MH_OK) {
            MH_RemoveHook(first);
            return false;
        }
        if (MH_EnableHook(first) != MH_OK) {
            MH_RemoveHook(second);
            MH_RemoveHook(first);
            return false;
        }
        if (MH_EnableHook(second) != MH_OK) {
            MH_DisableHook(first);
            MH_RemoveHook(second);
            MH_RemoveHook(first);
            return false;
        }
        installed = true;
        if (log)
            log("H2 experimental GL private skin: player-provenanced draw-local software palette hooks "
                "installed.");
        return true;
    }
    const unsigned char at[] = {0x8B, 0x78, 0x18, 0x8B, 0x9E, 0x90, 0, 0, 0};
    const unsigned char upload[] = {0xFF, 0x92, 0x3C, 1, 0, 0};
    const unsigned char epoch[] = {0xC7, 0x44, 0x24, 0x14, 0, 0, 0, 0};
    unsigned char call = 0;
    std::int32_t displacement = 0;
    const auto caller = RenderAt(0xAE6C);
    if (!renderer || !Match(RenderAt(0xAE32), epoch, sizeof epoch) ||
        !Match(RenderAt(0xAE71), at, sizeof at) || !Read(caller, call) || call != 0xE8 ||
        !Read(caller + 1, displacement) || caller + 5 + displacement != RenderAt(0x15CF0) ||
        !Match(RenderAt(0xB887), upload, sizeof upload))
        return false;
    auto* target = reinterpret_cast<void*>(RenderAt(0xAE71));
    auto* boundary = reinterpret_cast<void*>(RenderAt(0xAE32));
    if (MH_CreateHook(boundary, reinterpret_cast<void*>(&EpochHook), &H2SkinEpochTrampoline) != MH_OK)
        return false;
    if (MH_CreateHook(target, reinterpret_cast<void*>(&ObserveHook), &H2SkinTrampoline) != MH_OK) {
        MH_RemoveHook(boundary);
        return false;
    }
    if (MH_QueueEnableHook(boundary) != MH_OK || MH_QueueEnableHook(target) != MH_OK ||
        MH_ApplyQueued() != MH_OK) {
        MH_QueueDisableHook(boundary);
        MH_QueueDisableHook(target);
        MH_ApplyQueued();
        MH_RemoveHook(target);
        MH_RemoveHook(boundary);
        return false;
    }
    installed = true;
    if (log)
        log("H2 private GPU skin: batch-scoped player palette provenance at RenderD3D+AE32/AE71 verified.");
    return true;
}
bool Filter(IDirect3DDevice8* device, std::uintptr_t caller, unsigned reg, const void* source, float* copy,
            unsigned count, void*) {
    const auto frame = NativeCamera::CurrentFrame();
    if (!installed || caller != RenderAt(0xB88D) || reg < 17 || !source || !copy || !count ||
        !VRBridge::Ready() || !frame.cameraApplied ||
        (!frame.firstPersonSequence && NativeCamera::InputContext() != VRIPC::kInputGame))
        return false;
    const auto begin = reinterpret_cast<std::uintptr_t>(source), bytes = std::size_t(count) * 16;
    const auto* found = palettes.FindRange(begin, bytes);
    if (!found)
        return false;
    const auto p = *found;
    if (!p.tick || GetTickCount() - p.tick > 100 || (begin - p.data) % 16)
        return false;
    ++matched;
    std::uintptr_t owner = 0, bones = 0;
    unsigned char action = 1;
    unsigned mode = 0;
    if (!Read(p.cache, owner) || owner != p.metadata.base || !Read(p.cache + 0x18, bones) ||
        bones != p.bones ||
        (!frame.firstPersonSequence &&
         (!Read(p.player + 0x11E0, action) || action || !Read(p.player + 0x11F0, mode) || mode != 1)))
        return false;
    if (!ColorPass(device)) {
        ++auxiliary;
        return false;
    }
    const NativeSkinUpload::Key uploadKey = {p.serial,         frame.pair, p.player,
                                             p.cache,          p.data,     p.bones,
                                             p.metadata.count, frame.eye,  p.metadata.primitive};
    std::array<Matrix, MaximumBones> native{};
    SIZE_T got = 0;
    const auto size = p.metadata.count * sizeof(Matrix);
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(p.data), native.data(), size, &got) ||
        got != size) {
        ++rejected;
        return false;
    }
    if (!uploadBatch.Prepare(uploadKey, native.data(), [&](Matrix* filtered) {
            if (BuildPalette(p, frame, native.data(), filtered))
                return true;
            ++rejected;
            return false;
        }))
        return false;
    if (!uploadBatch.Copy(begin - p.data, bytes, copy))
        return false;
    CaptureTorsoWitness(p, uploadBatch);
    ++applied;
    return true;
}
Stats Snapshot() {
    Stats result{installed.load(), observed.load(),  matched.load(), applied.load(),
                 rejected.load(),  auxiliary.load(), torso.load()};
    AcquireSRWLockShared(&colorWitnessLock);
    result.coatColor = coatColor;
    result.filterColor = filterColor;
    ReleaseSRWLockShared(&colorWitnessLock);
    AcquireSRWLockShared(&torsoWitnessLock);
    result.torsoWitness = torsoWitness;
    ReleaseSRWLockShared(&torsoWitnessLock);
    result.coatPalette = {coatNoRecord.load(), coatNotReady.load(), coatFrame.load(), coatIdentity.load(),
                          coatOwner.load(),    coatSource.load(),   coatExact.load(), coatReused.load()};
    result.coatReadiness = {coatUnavailable.load(),    coatStale.load(),         coatVr.load(),
                            coatContext.load(),        coatColorPass.load(),     coatUploadMissing.load(),
                            coatUploadRejected.load(), coatReconstructed.load(), coatBuildRejected.load(),
                            coatLastMask.load(),       coatLastAge.load(),       coatLastContext.load()};
    return result;
}
} // namespace NativeSkin
