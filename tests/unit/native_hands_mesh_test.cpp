// Execute the actual overlay implementation against COM ABI fixtures. No
// game, graphics driver, window, input injection or headset is involved.
#include "game/player/native_hands_mesh.cpp"
#include "game/player/h2_camera_math.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>

namespace {
unsigned checks = 0;
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        std::exit(1);
    }
}
bool Near(float a, float b) {
    return std::fabs(a - b) < .0001f;
}
NativeHands::VisualTargets targets;
bool targetsAvailable = true;

// COM interfaces use stdcall and a leading vtable on both Win32 and Win64.
// The slots below are the published IDirect3DDevice8/Surface8 ABI. Leave all
// unused slots null so an unexpected graphics call fails this fixture.
struct Surface {
    std::array<void*, 11> table{};
    void** vtable = table.data();
    D3DSURFACE_DESC description{};
    unsigned references = 0;
};
// The interface pointer must point at the vtable, not at the preceding table.
Surface* AsSurface(void* self) {
    return reinterpret_cast<Surface*>(static_cast<char*>(self) - offsetof(Surface, vtable));
}
ULONG STDMETHODCALLTYPE SurfaceRelease(void* self) {
    return --AsSurface(self)->references;
}
HRESULT STDMETHODCALLTYPE SurfaceDescription(void* self, D3DSURFACE_DESC* output) {
    *output = AsSurface(self)->description;
    return S_OK;
}
IDirect3DSurface8* Interface(Surface& surface) {
    return reinterpret_cast<IDirect3DSurface8*>(&surface.vtable);
}
void InitSurface(Surface& surface) {
    surface.table[2] = reinterpret_cast<void*>(&SurfaceRelease);
    surface.table[8] = reinterpret_cast<void*>(&SurfaceDescription);
    surface.description.Width = 1280;
    surface.description.Height = 960;
    surface.description.MultiSampleType = D3DMULTISAMPLE_NONE;
}
struct DeviceState {
    D3DMATRIX matrices[3]{};
    DWORD vertexShader = 321, pixelShader = 654;
    std::array<DWORD, 256> render{};
    std::uintptr_t stream = 0x1234;
};
struct Device {
    std::array<void*, 97> table{};
    void** vtable = table.data();
    Surface backbuffer, originalTarget, depth;
    IDirect3DSurface8 *target = nullptr, *depthTarget = nullptr;
    D3DVIEWPORT8 viewport{7, 11, 1000, 700, .05f, .95f};
    DeviceState state{}, saved{};
    D3DMATRIX submittedProjection{};
    Vertex firstVertex{};
    unsigned begins = 0, ends = 0, draws = 0, applies = 0, deletes = 0, targetChanges = 0, vertices = 0;
    bool scene = false, missingDepth = false, failTargetOnce = false, failDraw = false;
    HRESULT beginFailure = S_OK;
};
Device* AsDevice(void* self) {
    return reinterpret_cast<Device*>(static_cast<char*>(self) - offsetof(Device, vtable));
}
IDirect3DDevice8* Interface(Device& device) {
    return reinterpret_cast<IDirect3DDevice8*>(&device.vtable);
}
HRESULT STDMETHODCALLTYPE GetBack(void* self, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface8** output) {
    auto& d = *AsDevice(self);
    ++d.backbuffer.references;
    *output = Interface(d.backbuffer);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE GetTarget(void* self, IDirect3DSurface8** output) {
    auto& d = *AsDevice(self);
    ++AsSurface(d.target)->references;
    *output = d.target;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE GetDepth(void* self, IDirect3DSurface8** output) {
    auto& d = *AsDevice(self);
    if (d.missingDepth) {
        *output = nullptr;
        return D3DERR_NOTFOUND;
    }
    ++AsSurface(d.depthTarget)->references;
    *output = d.depthTarget;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SetTarget(void* self, IDirect3DSurface8* target, IDirect3DSurface8* depth) {
    auto& d = *AsDevice(self);
    ++d.targetChanges;
    if (d.failTargetOnce) {
        d.failTargetOnce = false;
        return D3DERR_INVALIDCALL;
    }
    d.target = target;
    d.depthTarget = depth;
    const auto& desc = AsSurface(target)->description;
    d.viewport = {0, 0, desc.Width, desc.Height, 0.f, 1.f};
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Begin(void* self) {
    auto& d = *AsDevice(self);
    ++d.begins;
    if (FAILED(d.beginFailure))
        return d.beginFailure;
    if (d.scene)
        return D3DERR_INVALIDCALL;
    d.scene = true;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE End(void* self) {
    auto& d = *AsDevice(self);
    ++d.ends;
    d.scene = false;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SetMatrix(void* self, D3DTRANSFORMSTATETYPE kind, const D3DMATRIX* matrix) {
    auto& d = *AsDevice(self);
    const unsigned index = kind == D3DTS_WORLD ? 0 : kind == D3DTS_VIEW ? 1 : 2;
    d.state.matrices[index] = *matrix;
    if (kind == D3DTS_PROJECTION)
        d.submittedProjection = *matrix;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SetViewport(void* self, const D3DVIEWPORT8* value) {
    AsDevice(self)->viewport = *value;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE GetViewport(void* self, D3DVIEWPORT8* value) {
    *value = AsDevice(self)->viewport;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SetRender(void* self, D3DRENDERSTATETYPE kind, DWORD value) {
    AsDevice(self)->state.render[kind] = value;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Apply(void* self, DWORD) {
    auto& d = *AsDevice(self);
    ++d.applies;
    d.state = d.saved;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Delete(void* self, DWORD) {
    ++AsDevice(self)->deletes;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Create(void* self, D3DSTATEBLOCKTYPE, DWORD* token) {
    auto& d = *AsDevice(self);
    d.saved = d.state;
    *token = 1;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Texture(void*, DWORD, IDirect3DBaseTexture8*) {
    return S_OK;
}
HRESULT STDMETHODCALLTYPE TextureStage(void*, DWORD, D3DTEXTURESTAGESTATETYPE, DWORD) {
    return S_OK;
}
HRESULT STDMETHODCALLTYPE VertexShader(void* self, DWORD value) {
    AsDevice(self)->state.vertexShader = value;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE PixelShader(void* self, DWORD value) {
    AsDevice(self)->state.pixelShader = value;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Draw(void* self, D3DPRIMITIVETYPE kind, UINT count, const void* data, UINT stride) {
    auto& d = *AsDevice(self);
    ++d.draws;
    Check(d.scene && kind == D3DPT_TRIANGLELIST && stride == sizeof(Vertex),
          "overlay draws triangles inside a valid scene");
    Check(d.target == Interface(d.backbuffer) && d.depthTarget == Interface(d.depth),
          "hand draw uses the captured backbuffer and scene depth");
    Check(d.viewport.X == 0 && d.viewport.Y == 0 && d.viewport.Width == 1280 && d.viewport.Height == 960,
          "draw uses the full captured viewport");
    d.vertices = count * 3;
    d.firstVertex = *static_cast<const Vertex*>(data);
    for (unsigned i = 0; i < d.vertices; ++i) {
        const auto& v = static_cast<const Vertex*>(data)[i];
        Check(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z),
              "all generated hand vertices are finite");
    }
    d.state.stream = 0; // DrawPrimitiveUP resets stream zero in the real API.
    return d.failDraw ? E_FAIL : S_OK;
}
void Init(Device& d, bool boundToBackbuffer = false) {
    InitSurface(d.backbuffer);
    InitSurface(d.originalTarget);
    InitSurface(d.depth);
    d.target = Interface(boundToBackbuffer ? d.backbuffer : d.originalTarget);
    d.depthTarget = Interface(d.depth);
    d.state.render[D3DRS_CULLMODE] = D3DCULL_CCW;
    d.state.render[D3DRS_ZWRITEENABLE] = TRUE;
    for (unsigned i = 0; i < 3; ++i)
        d.state.matrices[i]._11 = static_cast<float>(i + 2);
    d.table[16] = reinterpret_cast<void*>(&GetBack);
    d.table[31] = reinterpret_cast<void*>(&SetTarget);
    d.table[32] = reinterpret_cast<void*>(&GetTarget);
    d.table[33] = reinterpret_cast<void*>(&GetDepth);
    d.table[34] = reinterpret_cast<void*>(&Begin);
    d.table[35] = reinterpret_cast<void*>(&End);
    d.table[37] = reinterpret_cast<void*>(&SetMatrix);
    d.table[40] = reinterpret_cast<void*>(&SetViewport);
    d.table[41] = reinterpret_cast<void*>(&GetViewport);
    d.table[50] = reinterpret_cast<void*>(&SetRender);
    d.table[54] = reinterpret_cast<void*>(&Apply);
    d.table[56] = reinterpret_cast<void*>(&Delete);
    d.table[57] = reinterpret_cast<void*>(&Create);
    d.table[61] = reinterpret_cast<void*>(&Texture);
    d.table[63] = reinterpret_cast<void*>(&TextureStage);
    d.table[72] = reinterpret_cast<void*>(&Draw);
    d.table[76] = reinterpret_cast<void*>(&VertexShader);
    d.table[88] = reinterpret_cast<void*>(&PixelShader);
}
void Restored(const Device& d, const DeviceState& original, const D3DVIEWPORT8& viewport,
              bool backbuffer = false) {
    Check(std::memcmp(&d.state, &original, sizeof(original)) == 0,
          "all captured graphics state and DrawPrimitiveUP stream binding are restored");
    Check(std::memcmp(&d.viewport, &viewport, sizeof(viewport)) == 0,
          "viewport restores after SetRenderTarget resets it");
    Check(d.target == Interface(const_cast<Surface&>(backbuffer ? d.backbuffer : d.originalTarget)) &&
              d.depthTarget == Interface(const_cast<Surface&>(d.depth)),
          "original render/depth targets are restored");
    Check(!d.backbuffer.references && !d.originalTarget.references && !d.depth.references,
          "all borrowed COM surface references are released");
}
} // namespace

namespace NativeHands {
bool GetVisualTargets(VisualTargets& output) {
    output = targets;
    return targetsAvailable;
}
} // namespace NativeHands
namespace NativeRig {
bool VisualSnapshot(VisualFrame&) {
    return false;
}
} // namespace NativeRig
namespace NativeWeapon {
bool SnapshotTargets(AimFrame&) {
    return false;
}
} // namespace NativeWeapon

int main() {
    CameraPose eye;
    targets.active[0] = targets.active[1] = true;
    targets.player = 1;
    targets.pose[0].position = {45, -25, 20};
    targets.pose[1].position = {45, -25, -20};
    const float fov[4] = {1.1f, .9f, 1.2f, .8f};
    H2CameraMath::ProjectionFrustum frustum;
    float projection[16];
    Check(H2CameraMath::BuildEyeFrustum(fov, 5, 40000, frustum) &&
              H2CameraMath::BuildEyeProjectionMatrix(frustum, projection),
          "asymmetric H2 projection fixture builds");
    Device d;
    Init(d);
    const auto original = d.state;
    const auto viewport = d.viewport;
    const auto before = NativeHandsMesh::Snapshot();
    Check(NativeHandsMesh::Draw(Interface(d), eye, projection, 100),
          "fallback hands render through the actual mesh implementation");
    Check(d.draws == 1 && d.vertices > 6000 && d.begins == 1 && d.ends == 1 && !d.scene,
          "both gloves draw and a new scene is ended exactly once");
    Check(std::memcmp(&d.submittedProjection, projection, sizeof(d.submittedProjection)) == 0 &&
              Near(d.submittedProjection._31, .1f) && Near(d.submittedProjection._32, -.2f),
          "mesh passes the exact asymmetric engine projection without changing skew signs");
    Check(d.targetChanges == 2 && d.applies == 1 && d.deletes == 1,
          "offscreen target rebound restores its state block exactly once");
    Restored(d, original, viewport);
    const auto after = NativeHandsMesh::Snapshot();
    Check(after.frames == before.frames + 1 && after.hands == before.hands + 2 &&
              after.fallbackHands == before.fallbackHands + 2,
          "successful draw counters describe rendered fallback hands");
    Device otherEye;
    Init(otherEye, true);
    const auto originalOther = otherEye.state;
    const auto viewportOther = otherEye.viewport;
    otherEye.scene = true;
    eye.position = Scale(eye.basis.right, 6.4f);
    Check(NativeHandsMesh::Draw(Interface(otherEye), eye, projection, 100),
          "hands render inside a scene already owned by the game");
    Check(otherEye.scene && otherEye.ends == 0 && otherEye.targetChanges == 0,
          "an existing scene and already-bound backbuffer remain owned by the game");
    Check(Near(otherEye.firstVertex.x - d.firstVertex.x, -6.4f) &&
              Near(otherEye.firstVertex.y, d.firstVertex.y) && Near(otherEye.firstVertex.z, d.firstVertex.z),
          "eye translation changes only camera-space hand disparity by the exact IPD");
    Restored(otherEye, originalOther, viewportOther, true);
    for (unsigned failure = 0; failure < 3; ++failure) {
        Device broken;
        Init(broken);
        const auto saved = broken.state;
        const auto vp = broken.viewport;
        broken.failTargetOnce = failure == 0;
        broken.failDraw = failure == 1;
        if (failure == 2)
            broken.beginFailure = D3DERR_DEVICELOST;
        Check(!NativeHandsMesh::Draw(Interface(broken), eye, projection, 100),
              "render-target, draw and lost-device failures return false");
        Check(!broken.scene && broken.ends == (failure == 2 ? 0u : 1u),
              "failure paths close only scenes acquired by the overlay");
        Restored(broken, saved, vp);
    }
    Device noDepthDevice;
    Init(noDepthDevice);
    noDepthDevice.missingDepth = true;
    Check(!NativeHandsMesh::Draw(Interface(noDepthDevice), eye, projection, 100) &&
              noDepthDevice.draws == 0 && noDepthDevice.begins == 0,
          "hands never draw through walls when no scene depth is available");
    targetsAvailable = false;
    Device absent;
    Init(absent);
    Check(!NativeHandsMesh::Draw(Interface(absent), eye, projection, 100) && absent.begins == 0,
          "missing tracked hands do not alter device state");
    std::printf("Native hands mesh: %u checks passed.\n", checks);
}
