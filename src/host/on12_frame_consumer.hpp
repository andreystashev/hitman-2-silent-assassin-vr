#pragma once
#include "render/on12_frame_ipc.hpp"
#include "render/on12_frame_objects.hpp"
#include "shared/stereo_pair.hpp"
#include "opaque_mono.hpp"
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <string>
#include <memory>

namespace H2On12 {
inline bool CopyTo(ID3D11DeviceContext* context, ID3D11Texture2D* target, ID3D11Texture2D* source) {
    if (!context || !target || !source)
        return false;
    D3D11_TEXTURE2D_DESC a{}, b{};
    target->GetDesc(&a);
    source->GetDesc(&b);
    if (a.Width != b.Width || a.Height != b.Height || a.MipLevels != 1 || b.MipLevels != 1 ||
        a.ArraySize != 1 || b.ArraySize != 1 || a.SampleDesc.Count != 1 || b.SampleDesc.Count != 1 ||
        b.Format != DXGI_FORMAT_B8G8R8A8_UNORM ||
        (a.Format != DXGI_FORMAT_B8G8R8A8_TYPELESS && a.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
         a.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB))
        return false;
    context->CopyResource(target, source);
    return true;
}
// The copy shader preserves BGRA bytes and makes alpha opaque, matching CPU
// publication. It uses Load at integer pixel coordinates: no scaling/filtering.
struct OpaqueCopy {
    Object<ID3D11DeviceContext> deferred;
    Object<ID3D11VertexShader> vs;
    Object<ID3D11PixelShader> ps;
    Object<ID3D11Buffer> cropConstants;
    bool Create(ID3D11Device* device) {
        if (vs.p && ps.p && cropConstants.p && deferred.p)
            return true;
        wchar_t system[MAX_PATH]{};
        if (!GetSystemDirectoryW(system, MAX_PATH))
            return false;
        const auto path = std::wstring(system) + L"\\d3dcompiler_47.dll";
        HMODULE dll = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll)
            return false;
        auto compile = reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dll, "D3DCompile"));
        constexpr char text[] =
            "Texture2D<float4> image:register(t0);cbuffer Crop:register(b0){int4 source;int4 fit;};float4 "
            "VS(uint "
            "id:SV_VertexID):SV_POSITION{float2 p=float2((id<<1)&2,id&2);return "
            "float4(p*float2(2,-2)+float2(-1,1),0,1);}float4 PS(float4 "
            "p:SV_POSITION):SV_Target{"
            "int2 q=int2(p.xy)-fit.xy;if(any(q<0)||any(q>=fit.zw))return float4(0,0,0,1);"
            "[branch] if(all(source.zw==fit.zw))return float4(image.Load(int3(source.xy+q,0)).rgb,1);"
            "return float4(image.Load(int3(source.xy+q*source.zw/fit.zw,0)).rgb,1);}";
        Object<ID3DBlob> vertex, pixel, errors;
        HRESULT hr = compile ? compile(text, sizeof(text) - 1, nullptr, nullptr, nullptr, "VS", "vs_4_0",
                                       D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, vertex.Put(), errors.Put())
                             : E_FAIL;
        if (SUCCEEDED(hr))
            hr = compile(text, sizeof(text) - 1, nullptr, nullptr, nullptr, "PS", "ps_4_0",
                         D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, pixel.Put(), errors.Put());
        if (SUCCEEDED(hr))
            hr = device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr,
                                            vs.Put());
        if (SUCCEEDED(hr))
            hr = device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr,
                                           ps.Put());
        if (SUCCEEDED(hr)) {
            D3D11_BUFFER_DESC constants{};
            constants.ByteWidth = 32;
            constants.Usage = D3D11_USAGE_DEFAULT;
            constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            hr = device->CreateBuffer(&constants, nullptr, cropConstants.Put());
        }
        if (SUCCEEDED(hr))
            hr = device->CreateDeferredContext(0, deferred.Put());
        // Release compiler-owned blobs before unloading their implementation.
        errors.Reset();
        pixel.Reset();
        vertex.Reset();
        FreeLibrary(dll);
        return SUCCEEDED(hr);
    }
    bool Draw(ID3D11DeviceContext* immediate, ID3D11ShaderResourceView* source,
              ID3D11RenderTargetView* target, unsigned width, unsigned height, unsigned x = 0, unsigned y = 0,
              OpaqueMono::Rect fit = {}) {
        auto* context = deferred.p;
        context->ClearState();
        if (!fit.width || !fit.height)
            fit = {0, 0, width, height};
        const std::uint32_t crop[8] = {x, y, width, height, fit.x, fit.y, fit.width, fit.height};
        context->UpdateSubresource(cropConstants.p, 0, nullptr, crop, 0, 0);
        context->PSSetConstantBuffers(0, 1, &cropConstants.p);
        D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
        context->RSSetViewports(1, &viewport);
        context->RSSetState(nullptr);
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->OMSetDepthStencilState(nullptr, 0);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.p, nullptr, 0);
        context->PSSetShader(ps.p, nullptr, 0);
        context->PSSetShaderResources(0, 1, &source);
        context->OMSetRenderTargets(1, &target, nullptr);
        context->Draw(3, 0);
        ID3D11ShaderResourceView* empty = nullptr;
        context->PSSetShaderResources(0, 1, &empty);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        Object<ID3D11CommandList> list;
        if (FAILED(context->FinishCommandList(FALSE, list.Put())))
            return false;
        immediate->ExecuteCommandList(list.p, TRUE);
        return true;
    }
};
struct Section {
    Handle mapping;
    Shared* shared = nullptr;
    ~Section() {
        if (shared)
            UnmapViewOfFile(shared);
    }
};
// Keep the shared slot claimed until the last GPU read has been queued. A
// lease owns its handles/context/view independently of Consumer generations.
struct ImageLease {
    std::shared_ptr<Section> section;
    std::shared_ptr<OpaqueCopy> opaque;
    Object<ID3D11Texture2D> texture;
    Object<ID3D11ShaderResourceView> srv;
    Object<ID3D11Fence> done;
    Object<ID3D11DeviceContext4> context;
    unsigned slotIndex = 0, generation = 0;
    std::uint64_t value = 0;
    bool used = false;
    // State+generation occupy the first aligned eight bytes. Compare both in
    // one operation: releasing an old lease must never free a new generation's
    // Reading slot, even when Reset races this destructor.
    static bool ChangeSlot(Slot& slot, unsigned generation, LONG from, LONG to) {
        static_assert(offsetof(Slot, state) == 0 && offsetof(Slot, generation) == 4, "atomic slot identity");
        const auto identity = std::uint64_t(generation) << 32;
        const auto expected = LONG64(identity | std::uint32_t(from));
        return InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(&slot),
                                            LONG64(identity | std::uint32_t(to)), expected) == expected;
    }
    static void ReleaseSlot(Slot& slot, unsigned generation, LONG state) {
        ChangeSlot(slot, generation, Reading, state);
    }
    ~ImageLease() {
        HRESULT hr = S_OK;
        if (used) {
            hr = context->Signal(done.p, value);
            context->Flush();
        }
        if (FAILED(hr)) {
            auto& s = *section->shared;
            if (s.generation == generation && Atomic(s.consumerPid) == LONG(GetCurrentProcessId()))
                InterlockedExchange(&s.cpuRequested, 1);
            return; // An unfenced read cannot make the slot reusable.
        }
        ReleaseSlot(section->shared->slots[slotIndex], generation, used ? Free : Ready);
    }
    bool Draw(ID3D11RenderTargetView* target, unsigned width, unsigned height, unsigned x = 0, unsigned y = 0,
              OpaqueMono::Rect fit = {}) {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (x > desc.Width || y > desc.Height || width > desc.Width - x || height > desc.Height - y)
            return false;
        if (fit.width &&
            (fit.x > width || fit.y > height || fit.width > width - fit.x || fit.height > height - fit.y))
            return false;
        const bool drawn = opaque->Draw(context.p, srv.p, target, width, height, x, y, fit);
        used |= drawn;
        return drawn;
    }
};
struct UploadTarget {
    Object<ID3D11RenderTargetView> rtv;
    Object<ID3D11Texture2D> intermediate;
    bool Create(ID3D11Device* device, ID3D11Texture2D* target) {
        D3D11_TEXTURE2D_DESC desc{};
        target->GetDesc(&desc);
        if (desc.ArraySize != 1 || desc.MipLevels != 1 || desc.SampleDesc.Count != 1 ||
            (desc.Format != DXGI_FORMAT_B8G8R8A8_TYPELESS && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
             desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB))
            return false;
        // Source RGB already contains the game's display-encoded bytes. An UNORM
        // view prevents a second sRGB encode when the runtime uses an sRGB chain.
        D3D11_RENDER_TARGET_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        if (SUCCEEDED(device->CreateRenderTargetView(target, &view, rtv.Put())))
            return true;
        // Retain the two-pass path if a runtime disallows the required view.
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        desc.CPUAccessFlags = desc.MiscFlags = 0;
        return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, intermediate.Put())) &&
               SUCCEEDED(device->CreateRenderTargetView(intermediate.p, &view, rtv.Put()));
    }
};
struct Consumer {
    Handle process;
    std::shared_ptr<Section> section;
    Shared* shared = nullptr;
    DWORD pid = 0;
    Object<ID3D11Device1> device1;
    Object<ID3D11Device5> device5;
    Object<ID3D11DeviceContext4> context4;
    Object<ID3D11Fence> ready, done[SlotCount];
    Object<ID3D11Texture2D> texture[SlotCount], image[4];
    Object<ID3D11ShaderResourceView> srv[SlotCount];
    Object<ID3D11RenderTargetView> rtv[4];
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    LUID adapter{};
    std::shared_ptr<OpaqueCopy> opaque = std::make_shared<OpaqueCopy>();
    std::uint32_t generation = 0, rejected = 0;
    Backend backend = Backend::On12;
    bool capable = false, direct = false;
    const char* reason = "disabled";
    std::uint64_t copies = 0, bytesAvoided = 0, rejections = 0, directReads = 0;
    DWORD lastOpen = 0;
    bool attempted = false;
    std::uint64_t seenFrame[2]{};
    DWORD seenTick[2]{};
    bool Poll(DWORD gamePid, ID3D11Device* d, ID3D11DeviceContext* c, bool directUpload = false,
              bool panels = false) {
        const auto now = GetTickCount();
        if (!shared && (!attempted || now - lastOpen >= 250)) {
            attempted = true;
            lastOpen = now;
            Open(gamePid, d, c, true, directUpload);
        }
        const LONG own = LONG(GetCurrentProcessId());
        if (shared && direct && capable && panels && Atomic(shared->consumerPid) == own &&
            Atomic(shared->consumerPanelPid) != own)
            InterlockedExchange(&shared->consumerPanelPid, own);
        return Tick();
    }
    ~Consumer() {
        if (shared && Atomic(shared->consumerPid) == LONG(GetCurrentProcessId())) {
            InterlockedExchange(&shared->consumerEnabled, 0);
            InterlockedCompareExchange(&shared->consumerPanelPid, 0, GetCurrentProcessId());
            InterlockedCompareExchange(&shared->consumerPid, 0, GetCurrentProcessId());
        }
    }
    bool Open(DWORD gamePid, ID3D11Device* d, ID3D11DeviceContext* c, bool enabled,
              bool directUpload = false) {
        direct = directUpload;
        if (!enabled) {
            reason = "disabled";
            return false;
        }
        device = d;
        context = c;
        pid = gamePid;
        wchar_t name[100];
        Name(name, 100, pid);
        section = std::make_shared<Section>();
        section->mapping.p = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
        if (!section->mapping.p) {
            reason = "gpu_source_not_enabled";
            return false;
        }
        shared = static_cast<Shared*>(
            MapViewOfFile(section->mapping.p, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
        section->shared = shared;
        if (!Compatible(shared, pid)) {
            reason = "gpu_protocol_mismatch";
            shared = nullptr;
            section.reset();
            return false;
        }
        const LONG own = LONG(GetCurrentProcessId()), previous = Atomic(shared->consumerPid);
        if (previous && previous != own) {
            Handle prior;
            prior.p = OpenProcess(SYNCHRONIZE, FALSE, DWORD(previous));
            const bool dead = prior.p ? WaitForSingleObject(prior.p, 0) == WAIT_OBJECT_0
                                      : GetLastError() == ERROR_INVALID_PARAMETER;
            if (!dead) {
                reason = "gpu_consumer_already_owned";
                return false;
            }
        }
        if (InterlockedCompareExchange(&shared->consumerPid, own, previous) != previous) {
            reason = "gpu_consumer_claim_failed";
            return false;
        }
        InterlockedExchange(&shared->consumerPanelPid, 0);
        process.p = OpenProcess(PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, pid);
        if (!process.p) {
            reason = "gpu_source_process_unavailable";
            return false;
        }
        Object<IDXGIDevice> dxgi;
        Object<IDXGIAdapter> gpu;
        DXGI_ADAPTER_DESC desc{};
        HRESULT hr = d->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgi.Put()));
        if (SUCCEEDED(hr))
            hr = dxgi->GetAdapter(gpu.Put());
        if (SUCCEEDED(hr))
            hr = gpu->GetDesc(&desc);
        adapter = desc.AdapterLuid;
        if (SUCCEEDED(hr))
            hr = d->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(device1.Put()));
        if (SUCCEEDED(hr))
            hr = d->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(device5.Put()));
        if (SUCCEEDED(hr))
            hr = c->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(context4.Put()));
        capable = SUCCEEDED(hr) && opaque->Create(d);
        shared->consumerAdapter = adapter;
        UINT support = 0;
        constexpr UINT required = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_LOAD;
        const bool bgrx = capable && SUCCEEDED(d->CheckFormatSupport(DXGI_FORMAT_B8G8R8X8_UNORM, &support)) &&
                          (support & required) == required;
        InterlockedExchange(&shared->consumerBgrxPid, bgrx ? own : 0);
        reason = capable ? "waiting_for_gpu_source" : "gpu_fence_or_copy_shader_unavailable";
        Tick();
        return capable;
    }
    void RequestCPU(const char* why) {
        reason = why;
        ++rejections;
        if (shared)
            InterlockedExchange(&shared->cpuRequested, 1);
    }
    bool Duplicate(std::uint64_t remote, Handle& local) {
        return remote && DuplicateHandle(process.p, reinterpret_cast<HANDLE>(std::uintptr_t(remote)),
                                         GetCurrentProcess(), &local.p, 0, FALSE, DUPLICATE_SAME_ACCESS);
    }
    void ClearImages() {
        ready.Reset();
        for (unsigned i = 0; i < SlotCount; ++i) {
            srv[i].Reset();
            texture[i].Reset();
            done[i].Reset();
            rtv[i].Reset();
            image[i].Reset();
        }
        generation = 0;
    }
    bool Tick() {
        if (!shared || Atomic(shared->consumerPid) != LONG(GetCurrentProcessId()))
            return false;
        InterlockedExchange(&shared->consumerTick, GetTickCount());
        Header h{};
        const bool headerValid = ReadHeader(*shared, h);
        if (!headerValid || !h.generation) {
            if (headerValid && !h.generation) {
                rejected = 0;
                InterlockedExchange(&shared->cpuRequested, 0);
            }
            InterlockedExchange(&shared->consumerEnabled, capable);
            return false;
        }
        InterlockedExchange(&shared->consumerEnabled, capable && rejected != h.generation);
        if (!capable || rejected == h.generation)
            return false;
        if (generation == h.generation)
            return true;
        ClearImages();
        if (!ValidHeader(h) || !SameAdapter(h.adapter, adapter)) {
            rejected = h.generation;
            RequestCPU("gpu_adapter_or_description_mismatch");
            return false;
        }
        Handle handle;
        HRESULT hr = Duplicate(h.readyHandle, handle)
                         ? device5->OpenSharedFence(handle.p, __uuidof(ID3D11Fence),
                                                    reinterpret_cast<void**>(ready.Put()))
                         : E_FAIL;
        for (unsigned i = 0; i < SlotCount && SUCCEEDED(hr); ++i) {
            handle.Reset();
            if (!Duplicate(h.textureHandle[i], handle)) {
                hr = E_FAIL;
                break;
            }
            hr = device1->OpenSharedResource1(handle.p, __uuidof(ID3D11Texture2D),
                                              reinterpret_cast<void**>(texture[i].Put()));
            D3D11_TEXTURE2D_DESC desc{};
            if (SUCCEEDED(hr)) {
                texture[i]->GetDesc(&desc);
                if (desc.Width != h.width || desc.Height != h.height || desc.Format != h.format ||
                    desc.MipLevels != 1 || desc.ArraySize != 1 || desc.SampleDesc.Count != 1)
                    hr = E_INVALIDARG;
            }
            if (SUCCEEDED(hr))
                hr = device->CreateShaderResourceView(texture[i].p, nullptr, srv[i].Put());
            handle.Reset();
            if (SUCCEEDED(hr) && !Duplicate(h.doneHandle[i], handle))
                hr = E_FAIL;
            if (SUCCEEDED(hr))
                hr = device5->OpenSharedFence(handle.p, __uuidof(ID3D11Fence),
                                              reinterpret_cast<void**>(done[i].Put()));
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = h.width;
        desc.Height = h.height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        for (unsigned i = 0; !direct && i < 4 && SUCCEEDED(hr); ++i) {
            hr = device->CreateTexture2D(&desc, nullptr, image[i].Put());
            if (SUCCEEDED(hr))
                hr = device->CreateRenderTargetView(image[i].p, nullptr, rtv[i].Put());
        }
        Header verified{};
        if (FAILED(hr) || !ReadHeader(*shared, verified) || verified.generation != h.generation) {
            ClearImages();
            if (FAILED(hr) && h.format == Bgrx8) {
                InterlockedExchange(&shared->consumerBgrxPid, 0);
                reason = "retrying_gpu_with_bgra";
                return false;
            }
            rejected = h.generation;
            RequestCPU("gpu_resource_open_failed");
            return false;
        }
        generation = h.generation;
        backend = h.backend;
        InterlockedExchange(&shared->cpuRequested, 0);
        MemoryBarrier();
        InterlockedExchange(&shared->acceptedGeneration, generation);
        reason = "gpu_resources_ready";
        return true;
    }
    bool Read(unsigned eye, unsigned slotIndex, unsigned epoch, const VRIPC::EyeMetadata& expected,
              ID3D11Texture2D*& output, ID3D11Texture2D* preserve = nullptr,
              std::shared_ptr<ImageLease>* lease = nullptr, bool waitOnGPU = false) {
        output = nullptr;
        if (lease)
            lease->reset();
        if (direct && !lease)
            return false;
        if (eye > 1 || slotIndex >= SlotCount || !Tick())
            return false;
        auto& slot = shared->slots[slotIndex];
        if (!ImageLease::ChangeSlot(slot, generation, Ready, Reading))
            return false;
        const auto ownGeneration = generation;
        const auto release = [&](LONG state) { ImageLease::ReleaseSlot(slot, ownGeneration, state); };
        if (slot.generation != generation || slot.transportEpoch != epoch || !(slot.eyeMask & (1u << eye)) ||
            std::memcmp(&slot.metadata, &expected, sizeof(expected))) {
            release(Ready);
            return false;
        }
        const auto value = slot.value;
        const auto complete = ready->GetCompletedValue();
        if (complete == UINT64_MAX) {
            release(Free);
            RequestCPU("gpu_source_device_removed");
            return false;
        }
        if (complete < value && !waitOnGPU) {
            release(Ready);
            return false;
        }
        if (direct) {
            std::shared_ptr<ImageLease> held;
            try {
                held = std::make_shared<ImageLease>();
            } catch (...) {
                release(Ready);
                RequestCPU("gpu_lease_allocation_failed");
                return false;
            }
            held->section = section;
            held->opaque = opaque;
            held->slotIndex = slotIndex;
            held->generation = generation;
            held->value = value;
            held->texture.p = texture[slotIndex].p;
            held->texture->AddRef();
            held->srv.p = srv[slotIndex].p;
            held->srv->AddRef();
            held->done.p = done[slotIndex].p;
            held->done->AddRef();
            held->context.p = context4.p;
            held->context->AddRef();
            output = held->texture.p;
            *lease = std::move(held);
            ++directReads;
            ++copies;
            bytesAvoided += std::uint64_t(expected.stride) * expected.height;
            reason = "gpu_direct_ready";
            return true;
        }
        const auto target = eye * 2 + (image[eye * 2].p == preserve ? 1 : 0);
        if (!opaque->Draw(context, srv[slotIndex].p, rtv[target].p, expected.width, expected.height)) {
            release(Ready);
            RequestCPU("gpu_copy_shader_failed");
            return false;
        }
        HRESULT hr = context4->Signal(done[slotIndex].p, value);
        context->Flush();
        if (FAILED(hr) || FAILED(device->GetDeviceRemovedReason())) {
            release(Free);
            RequestCPU("gpu_consumer_copy_failed");
            return false;
        }
        MemoryBarrier();
        release(Free);
        output = image[target].p;
        ++copies;
        bytesAvoided += std::uint64_t(expected.stride) * expected.height;
        reason = "gpu_active";
        return true;
    }
    bool ReadLatest(unsigned eye, DWORD minimumTick, VRIPC::EyeMetadata& metadata, ID3D11Texture2D*& output,
                    ID3D11Texture2D* preserve = nullptr) {
        if (eye > 1 || !Tick())
            return false;
        const unsigned epoch = static_cast<unsigned>(Atomic(shared->cpuEpoch[eye]));
        unsigned selected = SlotCount;
        VRIPC::EyeMetadata expected{};
        for (unsigned i = eye * 2; i < eye * 2 + 2; ++i) {
            auto& slot = shared->slots[i];
            if (Atomic(slot.state) != Ready || slot.generation != generation || slot.transportEpoch != epoch)
                continue;
            const auto meta = slot.metadata;
            std::size_t bytes = 0;
            if (!(slot.eyeMask & (1u << eye)) || meta.poseValid != VRIPC::kSceneFrame || !meta.frameId ||
                meta.width != shared->width || meta.height != shared->height ||
                !VRIPC::ImageBytes(meta.width, meta.height, meta.stride, bytes) ||
                static_cast<LONG>(meta.tick - minimumTick) < 0 ||
                (meta.frameId == seenFrame[eye] && meta.tick == seenTick[eye]))
                continue;
            if (selected == SlotCount || static_cast<LONG>(meta.tick - expected.tick) > 0 ||
                (meta.tick == expected.tick && meta.frameId > expected.frameId)) {
                selected = i;
                expected = meta;
            }
        }
        if (selected == SlotCount || !Read(eye, selected, epoch, expected, output, preserve))
            return false;
        if (epoch != static_cast<unsigned>(Atomic(shared->cpuEpoch[eye])))
            return false;
        seenFrame[eye] = expected.frameId;
        seenTick[eye] = expected.tick;
        metadata = expected;
        return true;
    }

    struct Panel {
        VRIPC::EyeMetadata meta{};
        ID3D11Texture2D* texture = nullptr;
        std::shared_ptr<ImageLease> lease;
    };
    bool ReadLatestPanel(DWORD minimumTick, Panel& out) {
        if (!direct || !Tick())
            return false;
        const unsigned epoch = unsigned(Atomic(shared->cpuEpoch[0]));
        const auto complete = ready->GetCompletedValue();
        if (complete == UINT64_MAX) {
            RequestCPU("gpu_source_device_removed");
            return false;
        }
        unsigned selected = SlotCount;
        VRIPC::EyeMetadata expected{};
        for (unsigned i = 0; i < 2; ++i) {
            auto& slot = shared->slots[i];
            if (Atomic(slot.state) != Ready || slot.generation != generation ||
                slot.transportEpoch != epoch || slot.eyeMask != 1u)
                continue;
            const auto meta = slot.metadata;
            std::size_t bytes = 0;
            if (!PanelKind(meta.poseValid) || !meta.frameId || meta.width != shared->width ||
                meta.height != shared->height ||
                !VRIPC::ImageBytes(meta.width, meta.height, meta.stride, bytes) ||
                static_cast<LONG>(meta.tick - minimumTick) < 0 ||
                (meta.frameId == seenFrame[0] && meta.tick == seenTick[0]))
                continue;
            if (selected == SlotCount || static_cast<LONG>(meta.tick - expected.tick) > 0 ||
                (meta.tick == expected.tick && meta.frameId > expected.frameId)) {
                selected = i;
                expected = meta;
            }
        }
        Panel panel;
        if (selected == SlotCount ||
            !Read(0, selected, epoch, expected, panel.texture, nullptr, &panel.lease, true) ||
            panel.lease->generation != generation || epoch != unsigned(Atomic(shared->cpuEpoch[0])))
            return false;
        if (complete < panel.lease->value && FAILED(context4->Wait(ready.p, panel.lease->value))) {
            RequestCPU("gpu_panel_wait_failed");
            return false;
        }
        seenFrame[0] = expected.frameId;
        seenTick[0] = expected.tick;
        panel.meta = expected;
        out = std::move(panel);
        return true;
    }

    struct Pair {
        VRIPC::EyeMetadata meta[2]{};
        ID3D11Texture2D* texture[2]{};
        std::shared_ptr<ImageLease> lease[2];
    };
    bool ReadLatestPair(const DWORD (&minimumTick)[2], Pair& out) {
        if (!direct || !Tick())
            return false;
        const unsigned epoch[2] = {unsigned(Atomic(shared->cpuEpoch[0])),
                                   unsigned(Atomic(shared->cpuEpoch[1]))};
        const auto complete = ready->GetCompletedValue();
        if (complete == UINT64_MAX) {
            RequestCPU("gpu_source_device_removed");
            return false;
        }
        VRIPC::EyeMetadata candidates[SlotCount]{};
        for (unsigned i = 0; i < SlotCount; ++i) {
            const unsigned eye = i / 2;
            auto& slot = shared->slots[i];
            if (Atomic(slot.state) != Ready || slot.generation != generation ||
                slot.transportEpoch != epoch[eye] || !(slot.eyeMask & (1u << eye)))
                continue;
            const auto meta = slot.metadata;
            std::size_t bytes = 0;
            if (meta.width != shared->width || meta.height != shared->height ||
                !VRIPC::ImageBytes(meta.width, meta.height, meta.stride, bytes) ||
                static_cast<LONG>(meta.tick - minimumTick[eye]) < 0 ||
                (meta.frameId == seenFrame[eye] && meta.tick == seenTick[eye]))
                continue;
            candidates[i] = meta;
        }
        unsigned selected[2] = {SlotCount, SlotCount};
        for (unsigned left = 0; left < 2; ++left)
            for (unsigned right = 2; right < 4; ++right) {
                if (StereoPair::Matches(candidates[left], candidates[right], VRIPC::kSceneFrame) &&
                    (selected[0] == SlotCount ||
                     candidates[left].frameId > candidates[selected[0]].frameId)) {
                    selected[0] = left;
                    selected[1] = right;
                }
            }
        if (selected[0] == SlotCount)
            return false;
        Pair pair;
        for (unsigned eye = 0; eye < 2; ++eye) {
            pair.meta[eye] = candidates[selected[eye]];
            if (!Read(eye, selected[eye], epoch[eye], pair.meta[eye], pair.texture[eye], nullptr,
                      &pair.lease[eye], true))
                return false;
        }
        for (unsigned eye = 0; eye < 2; ++eye)
            if (pair.lease[eye]->generation != generation ||
                epoch[eye] != unsigned(Atomic(shared->cpuEpoch[eye])))
                return false;
        // A queued pair is already stable once both slots are claimed. Wait on
        // the common producer fence in the GPU queue so a slow copy cannot cause
        // the CPU to miss the short overlap between the two ready rings.
        const auto value = std::max(pair.lease[0]->value, pair.lease[1]->value);
        if (complete < value && FAILED(context4->Wait(ready.p, value))) {
            RequestCPU("gpu_pair_wait_failed");
            return false;
        }
        for (unsigned eye = 0; eye < 2; ++eye) {
            seenFrame[eye] = pair.meta[eye].frameId;
            seenTick[eye] = pair.meta[eye].tick;
        }
        out = std::move(pair);
        return true;
    }
};
} // namespace H2On12
