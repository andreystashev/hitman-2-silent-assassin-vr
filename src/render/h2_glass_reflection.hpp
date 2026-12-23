#pragma once

#include <d3d8.h>
#include "game/player/native_camera_math.hpp"

// The window material draws a second, full-strength reflection on the
// opaque mesh. Keep the reflection in world space when the headset turns.
// The renderer has already transformed vertex normals into camera space.
namespace H2Glass {
struct Surface {
    IDirect3DDevice8* device = nullptr;
    D3DPRIMITIVETYPE type{};
    UINT minimum = 0, vertices = 0, start = 0, count = 0;

    bool SameMesh(const Surface& other) const {
        return device == other.device && type == other.type && minimum == other.minimum &&
               vertices == other.vertices && start == other.start && count == other.count;
    }
};

// The environment lookup follows the bump stage on some building
// materials. The base texture still uses the original mesh coordinates.
inline bool Reflection(IDirect3DDevice8* device, D3DTRANSFORMSTATETYPE& layer, D3DMATRIX& texture) {
    auto* api = device->lpVtbl;
    const auto stage = [&](DWORD index, D3DTEXTURESTAGESTATETYPE key, DWORD expected) {
        DWORD value = 0;
        return SUCCEEDED(api->GetTextureStageState(device, index, key, &value)) && value == expected;
    };
    const auto render = [&](D3DRENDERSTATETYPE key, DWORD expected) {
        DWORD value = 0;
        return SUCCEEDED(api->GetRenderState(device, key, &value)) && value == expected;
    };
    DWORD op = 0;
    if (FAILED(api->GetTextureStageState(device, 0, D3DTSS_COLOROP, &op)))
        return false;
    const bool bumped = op == D3DTOP_BUMPENVMAPLUMINANCE || op == D3DTOP_BUMPENVMAP;
    if (bumped) {
        if (!stage(0, D3DTSS_TEXCOORDINDEX, 0) || !stage(1, D3DTSS_COLOROP, D3DTOP_MODULATE2X) ||
            !render(D3DRS_TEXTUREFACTOR, 0xbfffffffu))
            return false;
    } else if (op != D3DTOP_MODULATE2X || !render(D3DRS_TEXTUREFACTOR, 0xffffffffu))
        return false;
    const DWORD index = bumped ? 1 : 0;
    layer = bumped ? D3DTS_TEXTURE1 : D3DTS_TEXTURE0;
    return stage(index, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACENORMAL | index) &&
           stage(index, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2) && render(D3DRS_ZWRITEENABLE, FALSE) &&
           render(D3DRS_ALPHABLENDENABLE, TRUE) && render(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA) &&
           render(D3DRS_DESTBLEND, D3DBLEND_ONE) && SUCCEEDED(api->GetTransform(device, layer, &texture)) &&
           texture._11 == .5f && texture._22 == -.5f && texture._12 == 0 && texture._21 == 0 &&
           texture._31 == 0 && texture._32 == 0;
}

inline D3DMATRIX Stationary(D3DMATRIX texture, const NativeCameraMath::Basis& eye) {
    // Project onto world X/Y. Preserve the texture's scale, half-texel
    // offsets and all unused components of the original fixed-function stage.
    const float u = texture._11, v = texture._22;
    texture._11 = u * eye.right.x;
    texture._21 = u * eye.up.x;
    texture._31 = u * eye.forward.x;
    texture._12 = v * eye.right.y;
    texture._22 = v * eye.up.y;
    texture._32 = v * eye.forward.y;
    return texture;
}
} // namespace H2Glass
