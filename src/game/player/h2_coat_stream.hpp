#pragma once

// Scoped D3D8 stream-0 and base-index substitution. The device API is kept
// generic so the exact failure/restore behavior can be exercised offline.
namespace H2CoatStream {
template <class Device, class VertexBuffer, class IndexBuffer> struct Lease {
    Device* device = nullptr;
    VertexBuffer* original = nullptr;
    IndexBuffer* indices = nullptr;
    unsigned stride = 0, base = 0;
    bool streamChanged = false, indexChanged = false;
    bool Restore() {
        bool ok = true;
        if (device && indexChanged) {
            if (device->SetIndices(indices, base) < 0)
                ok = false;
            else
                indexChanged = false;
        }
        if (device && streamChanged) {
            if (device->SetStreamSource(0, original, stride) < 0)
                ok = false;
            else
                streamChanged = false;
        }
        return ok;
    }
    void Release() {
        if (original) {
            original->Release();
            original = nullptr;
        }
        if (indices) {
            indices->Release();
            indices = nullptr;
        }
        device = nullptr;
    }
    bool Begin(Device* d, VertexBuffer* replacement, unsigned requiredStride) {
        if (device || !d || !replacement)
            return false;
        device = d;
        if (d->GetStreamSource(0, &original, &stride) < 0 || !original || stride != requiredStride ||
            d->GetIndices(&indices, &base) < 0 || !indices) {
            Release();
            return false;
        }
        if (d->SetStreamSource(0, replacement, stride) < 0) {
            Release();
            return false;
        }
        streamChanged = true;
        if (d->SetIndices(indices, 0) < 0) {
            Restore();
            if (!streamChanged && !indexChanged)
                Release();
            return false;
        }
        indexChanged = true;
        return true;
    }
    bool End() {
        const bool ok = Restore();
        if (ok)
            Release();
        return ok;
    }
};
} // namespace H2CoatStream
