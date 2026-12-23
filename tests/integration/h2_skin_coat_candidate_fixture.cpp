// Tests the actual native_skin.cpp candidate path in its own process.
// No renderer or game is started, and no shader constants are uploaded.
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include "game/player/native_skin.hpp"
#include "game/interaction/native_world_items.hpp"

namespace NativeGrip {
float UnitsPerMetre() {
    return 100.f;
}
} // namespace NativeGrip
namespace NativeWorldItems {
unsigned SupplyGripMask() {
    return 0;
}
} // namespace NativeWorldItems
#include "game/player/native_camera.hpp"
#include "game/player/h2_skeleton.hpp"
#include "render/h2_renderer_backend.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace {
unsigned checks = 0;
bool ready = true, color = true, sameTarget = true, sameIdentity = false, identityReadable = true;
long context = VRIPC::kInputGame;
bool stateReadable = true, targetReadable = true, backReadable = true, targetAvailable = true,
     backAvailable = true;
NativeCamera::Frame frame;
IDirect3DSurface8 surface{}, other{}, identity{}, differentIdentity{};
unsigned identityReferences = 0, identityReleases = 0;
unsigned surfaceReferences = 0, surfaceReleases = 0;
void Check(bool v, const char* name) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        std::exit(1);
    }
}
ULONG STDMETHODCALLTYPE Release(IDirect3DSurface8* self) {
    if (self == &identity || self == &differentIdentity)
        ++identityReleases;
    else
        ++surfaceReleases;
    return 1;
}
HRESULT STDMETHODCALLTYPE Query(IDirect3DSurface8* self, REFIID, void** result) {
    *result = nullptr;
    if (!identityReadable)
        return E_NOINTERFACE;
    *result = self == &other && !sameIdentity ? &differentIdentity : &identity;
    ++identityReferences;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE State(IDirect3DDevice8*, D3DRENDERSTATETYPE kind, DWORD* value) {
    if (kind != D3DRS_COLORWRITEENABLE || !stateReadable)
        return E_FAIL;
    *value = color ? 7 : 0;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Target(IDirect3DDevice8*, IDirect3DSurface8** result) {
    *result = nullptr;
    if (!targetReadable)
        return E_FAIL;
    if (targetAvailable) {
        *result = &surface;
        ++surfaceReferences;
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Back(IDirect3DDevice8*, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface8** result) {
    *result = nullptr;
    if (!backReadable)
        return E_FAIL;
    if (backAvailable) {
        *result = sameTarget ? &surface : &other;
        ++surfaceReferences;
    }
    return S_OK;
}
template <class T> void Store(unsigned char* memory, unsigned offset, T value) {
    std::memcpy(memory + offset, &value, sizeof value);
}
} // namespace
namespace NativeCamera {
Frame CurrentFrame() {
    return frame;
}
long InputContext() {
    return context;
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return ready;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
extern "C" bool H2SkinCoatFixtureSeed(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                                      std::uintptr_t, const H2Skeleton::Metadata*, unsigned, bool);
int main() {
    using NativeCameraMath::CameraPose;
    using NativeHeadSkinMath::Matrix;
    IDirect3DSurface8Vtbl surfaceTable{};
    surfaceTable.Release = &Release;
    surfaceTable.QueryInterface = &Query;
    surface.lpVtbl = &surfaceTable;
    other.lpVtbl = &surfaceTable;
    identity.lpVtbl = &surfaceTable;
    differentIdentity.lpVtbl = &surfaceTable;
    IDirect3DDevice8Vtbl deviceTable{};
    deviceTable.GetRenderState = &State;
    deviceTable.GetRenderTarget = &Target;
    deviceTable.GetBackBuffer = &Back;
    IDirect3DDevice8 device{&deviceTable};
    std::array<unsigned char, 0x1200> player{};
    std::array<unsigned char, 0x80> base{}, cache{}, draw{};
    std::array<CameraPose, 8> posed{}, bind{};
    std::array<Matrix, 8> source{};
    H2Skeleton::Metadata metadata;
    metadata.base = reinterpret_cast<std::uintptr_t>(base.data());
    metadata.resources = 0x100000;
    metadata.primitive = metadata.resources + 0x100;
    metadata.count = 8;
    metadata.standing = reinterpret_cast<std::uintptr_t>(bind.data());
    const char* names[] = {"ROOT", "PELVIS", "SPINE", "SPINE_1", "NECK", "HEAD", "LEFT_HAND", "RIGHT_HAND"};
    for (unsigned i = 0; i < 8; ++i) {
        auto& d = metadata.definition[i];
        d.parent = i ? i - 1 : 0;
        std::strcpy(d.name, names[i]);
        bind[i].position = {0, float(i * 10 + 100), 0};
        posed[i] = bind[i];
        source[i].values[0] = source[i].values[5] = source[i].values[10] = 1;
    }
    metadata.definition[6].parent = metadata.definition[7].parent = 3;
    Store(cache.data(), 0, metadata.base);
    Store(cache.data(), 0x18, reinterpret_cast<std::uintptr_t>(posed.data()));
    Store(draw.data(), 0x40, std::uint32_t(0x100));
    Store(draw.data(), 0x50, reinterpret_cast<std::uintptr_t>(source.data()));
    Store(player.data(), 0x11f0, unsigned(1));
    frame.cameraApplied = true;
    frame.pair = 20;
    frame.eye = 0;
    const auto seed = [&](unsigned age = 0, bool reset = false) {
        return H2SkinCoatFixtureSeed(
            reinterpret_cast<std::uintptr_t>(player.data()), reinterpret_cast<std::uintptr_t>(cache.data()),
            reinterpret_cast<std::uintptr_t>(posed.data()), reinterpret_cast<std::uintptr_t>(source.data()),
            reinterpret_cast<std::uintptr_t>(draw.data()), &metadata, age, reset);
    };
    const auto get = [&](NativeSkin::CoatPalette& out) {
        return NativeSkin::CurrentCoatPalette(&device, reinterpret_cast<std::uintptr_t>(draw.data()), out);
    };
    const auto balanced = [&]() {
        return identityReferences == identityReleases && surfaceReferences == surfaceReleases;
    };
    Check(seed(0, true), "observer evidence seeded");
    NativeSkin::CoatPalette out{};
    const auto original = source;
    Check(get(out), "a proven draw reconstructs its expected palette without a preceding shader upload");
    Check(!std::memcmp(source.data(), original.data(), sizeof source), "raw palette remains unchanged");
    const float collarTarget = posed[4].position.y - 1.8f;
    Check(out.filtered[5][0] == 0 && std::fabs(out.filtered[5][7] - collarTarget) < .001f &&
              out.filtered[4][5] == 1 && std::fabs(out.filtered[4][7]) < .001f && out.filtered[6][0] == 1,
          "the hidden head uses the posed neck target and the standing collar and hand retain their bases");
    Check(seed() && get(out), "new observation serial can reuse the same owned current source");
    const auto stats = NativeSkin::Snapshot();
    Check(stats.coatReadiness.reconstructed == 2 && stats.coatReadiness.uploadMissing == 2,
          "reconstruction is distinguished from an accepted shader upload");
    const auto unchanged = out;
    const auto reject = [&](std::uint32_t reason, const char* name) {
        Check(!get(out) && NativeSkin::Snapshot().coatReadiness.lastMask == 16 &&
                  NativeSkin::Snapshot().coatColor.lastReason == reason &&
                  !std::memcmp(&out, &unchanged, sizeof out) && balanced(),
              name);
    };
    Store(cache.data(), 0, std::uintptr_t(1));
    Check(!get(out) && !std::memcmp(&out, &unchanged, sizeof out), "changed owner fails atomically");
    Store(cache.data(), 0, metadata.base);
    source[5].values[3] = 10;
    Check(seed() && !get(out), "changed native source inconsistent with actual bones cannot reconstruct");
    source = original;
    Check(seed(101) && !get(out) && NativeSkin::Snapshot().coatReadiness.lastMask == 2,
          "expired observer evidence fails with a precise reason");
    Check(seed(), "current evidence restored");
    context = VRIPC::kInputInventory;
    Check(!get(out) && NativeSkin::Snapshot().coatReadiness.lastMask == 8,
          "inventory view cannot borrow the gameplay palette");
    context = VRIPC::kInputGame;
    color = false;
    reject(2, "depth-only pass fails atomically and releases both surfaces");
    color = true;
    stateReadable = false;
    reject(1, "failed color state read fails atomically");
    Check(NativeSkin::Snapshot().coatColor.lastStateResult == E_FAIL,
          "native state failure HRESULT retained");
    stateReadable = true;
    targetReadable = false;
    reject(4, "failed render-target query rejects and releases the backbuffer");
    Check(NativeSkin::Snapshot().coatColor.lastTargetResult == E_FAIL,
          "native target failure HRESULT retained");
    targetReadable = true;
    backReadable = false;
    reject(8, "failed backbuffer query rejects and releases the render target");
    Check(NativeSkin::Snapshot().coatColor.lastBackResult == E_FAIL,
          "native backbuffer failure HRESULT retained");
    backReadable = true;
    targetAvailable = false;
    reject(4, "successful null render-target query cannot qualify");
    targetAvailable = true;
    backAvailable = false;
    reject(8, "successful null backbuffer query cannot qualify");
    backAvailable = true;
    stateReadable = targetReadable = backReadable = false;
    reject(13, "independent color-query failures retain every reason bit");
    stateReadable = targetReadable = backReadable = true;
    sameTarget = false;
    reject(32, "same-shaped auxiliary color target is rejected by canonical identity");
    sameTarget = true;
    sameTarget = false;
    sameIdentity = true;
    Check(get(out) && NativeSkin::Snapshot().coatColor.lastReason == 0 &&
              NativeSkin::Snapshot().coatColor.canonical == 1,
          "separate surface interface pointers with the same canonical IUnknown identify the backbuffer");
    Check(balanced(), "all surface and QueryInterface references are released on success");
    const auto canonical = NativeSkin::Snapshot().coatColor;
    Check(canonical.lastTarget != canonical.lastBack &&
              canonical.lastTargetIdentity == canonical.lastBackIdentity &&
              canonical.lastDevice == reinterpret_cast<std::uintptr_t>(&device),
          "canonical witness preserves distinct surface and shared identity addresses");
    identityReadable = false;
    reject(16, "unprovable canonical identity fails atomically without leaking surfaces");
    identityReadable = true;
    sameIdentity = false;
    sameTarget = true;
    ready = false;
    Check(!get(out) && NativeSkin::Snapshot().coatReadiness.lastMask == 4, "lost VR readiness is diagnosed");
    ready = true;
    frame.cameraApplied = false;
    Check(!get(out) && !std::memcmp(&out, &unchanged, sizeof out),
          "native third-person frame cannot reconstruct");
    frame.cameraApplied = true;
    frame.eye = 2;
    Check(!get(out) && !std::memcmp(&out, &unchanged, sizeof out), "invalid stereo eye cannot reconstruct");
    frame.eye = 0;
    frame.pair = 0;
    Check(!get(out) && !std::memcmp(&out, &unchanged, sizeof out), "missing stereo pair cannot reconstruct");
    frame.pair = 20;
    Store(draw.data(), 0x40, std::uint32_t(0x200));
    Check(!get(out) && !std::memcmp(&out, &unchanged, sizeof out),
          "another outfit primitive cannot reuse a cached palette");
    Store(draw.data(), 0x40, std::uint32_t(0x100));
    Store(player.data(), 0x11e0, static_cast<unsigned char>(1));
    Check(!get(out) && !std::memcmp(&out, &unchanged, sizeof out),
          "native action camera cannot borrow the gameplay candidate");
    Store(player.data(), 0x11e0, static_cast<unsigned char>(0));
    Store(player.data(), 0x11f0, unsigned(0));
    Check(!get(out) && !std::memcmp(&out, &unchanged, sizeof out),
          "third-person player mode cannot borrow the gameplay candidate");
    Store(player.data(), 0x11f0, unsigned(1));
    Check(seed() && get(out) && balanced(),
          "restored current gameplay candidate succeeds without leaking device references");
    std::printf("H2 coat candidate production path: %u checks passed.\n", checks);
}
