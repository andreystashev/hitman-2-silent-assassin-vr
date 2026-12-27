#pragma once
#include "shared/d3d9_on12_api.hpp"
#include "h2_dxvk_gpu_bridge.hpp"
#include "on12_frame_ipc.hpp"
#include "on12_frame_objects.hpp"
#include <memory>
#include <vector>

namespace H2On12 {
enum class PublishResult { Fallback, Busy, Published };
struct Producer {
    struct Generation {
        Object<Device9On12> bridge;
        Object<IDirect3DSurface9> conversion[SlotCount];
        D3DFORMAT sourceFormat = D3DFMT_UNKNOWN;
        DXGI_FORMAT relayFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
        Object<ID3D12Device> device;
        Object<ID3D12CommandQueue> queue;
        Object<ID3D12Fence> ready, done[SlotCount];
        Object<ID3D12Fence> dxvkReady, dxvkDone[SlotCount];
        Object<ID3D12Resource> texture[SlotCount], source[SlotCount];
        Object<ID3D12CommandAllocator> allocator[SlotCount];
        Object<ID3D12GraphicsCommandList> list[SlotCount];
        Handle readyHandle, textureHandle[SlotCount], doneHandle[SlotCount];
        Handle dxvkReadyHandle, dxvkTextureHandle[SlotCount], dxvkDoneHandle[SlotCount];
        std::unique_ptr<H2Dxvk::Bridge> dxvk;
        std::uint64_t dxvkValue = 0;
        std::uint64_t next = 0, value[SlotCount]{};
        IDirect3DDevice9* identity = nullptr;
        unsigned width = 0, height = 0;
        D3DMULTISAMPLE_TYPE samples = D3DMULTISAMPLE_NONE;
        bool unfenced = false;
        bool Finished() const {
            if (dxvkReady.p && dxvkReady->GetCompletedValue() < dxvkValue)
                return false;
            return !ready.p ||
                   (unfenced ? FAILED(device->GetDeviceRemovedReason()) : ready->GetCompletedValue() >= next);
        }
    };
    Handle mapping;
    Shared* shared = nullptr;
    std::unique_ptr<Generation> active;
    std::vector<std::unique_ptr<Generation>> retired;
    IDirect3DDevice9 *rejected = nullptr, *normalizeXrgb = nullptr;
    std::uint32_t generation = 0;
    LONG host = 0;
    bool dxvkEnabled = false;
    const char* reason = "disabled";
    std::uint64_t copies = 0, normalizedCopies = 0, busy = 0, failures = 0;
    DWORD busySince[2]{}, lastBusyTick[2]{};
    bool busyPending[2]{};
    // Each eye has its own pair of slots. Progress in the other eye must not
    // hide a stalled pair. Discontinuous attempts (pause/minimize/suspend) start
    // a fresh interval rather than disabling a healthy transport on resume.
    bool RingStalled(unsigned ring, DWORD now) {
        if (!busyPending[ring] || DWORD(now - lastBusyTick[ring]) > 500) {
            busyPending[ring] = true;
            busySince[ring] = now;
        }
        lastBusyTick[ring] = now;
        return DWORD(now - busySince[ring]) >= 2000;
    }
    // The bridge owns this object for the lifetime of the game; Open/Tick do
    // not call D3D9. Invalidate/Try run only on the presentation thread.
    bool Open(DWORD pid) {
        if (shared)
            return Compatible(shared, pid);
        wchar_t name[100];
        Name(name, 100, pid);
        mapping.p =
            CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name);
        if (!mapping.p || GetLastError() == ERROR_ALREADY_EXISTS) {
            mapping.Reset();
            reason = "gpu_mapping_unavailable";
            return false;
        }
        shared = static_cast<Shared*>(MapViewOfFile(mapping.p, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
        if (!shared) {
            mapping.Reset();
            reason = "gpu_mapping_failed";
            return false;
        }
        std::memset(shared, 0, sizeof(*shared));
        shared->version = Version;
        shared->bytes = sizeof(*shared);
        shared->gamePid = pid;
        MemoryBarrier();
        shared->magic = Magic;
        reason = "waiting_for_gpu_consumer";
        return true;
    }
    void Collect() {
        for (auto i = retired.begin(); i != retired.end();)
            if ((*i)->Finished())
                i = retired.erase(i);
            else
                ++i;
    }
    void Invalidate() {
        busyPending[0] = busyPending[1] = false;
        if (shared) {
            InterlockedExchange(&shared->acceptedGeneration, 0);
            InterlockedIncrement(&shared->headerSequence);
            shared->generation = 0;
            MemoryBarrier();
            InterlockedIncrement(&shared->headerSequence);
        }
        if (active) {
            for (auto& surface : active->conversion)
                surface.Reset();
            retired.push_back(std::move(active));
        }
        rejected = nullptr;
        Collect();
        reason = "gpu_source_reset";
    }
    void BeforeReset() {
        if (active && active->dxvk) {
            auto& g = *active;
            // A reset can release the backbuffer D3D8 owns. Give only pending
            // Vulkan input copies a bounded chance to finish before releasing it.
            if (g.dxvkReady->GetCompletedValue() < g.dxvkValue) {
                Handle event;
                event.p = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (event.p && SUCCEEDED(g.dxvkReady->SetEventOnCompletion(g.dxvkValue, event.p)))
                    WaitForSingleObject(event.p, 100);
            }
            if (g.dxvkReady->GetCompletedValue() >= g.dxvkValue)
                for (auto& slot : g.dxvk->slots)
                    slot.source.Reset();
        } else if (active && active->relayFormat == DXGI_FORMAT_B8G8R8X8_UNORM) {
            auto& g = *active;
            if (g.ready->GetCompletedValue() < g.next) {
                Handle event;
                event.p = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (event.p && SUCCEEDED(g.ready->SetEventOnCompletion(g.next, event.p)))
                    WaitForSingleObject(event.p, 100);
            }
            if (g.Finished())
                for (auto& source : g.source)
                    source.Reset();
        }
        normalizeXrgb = nullptr;
        Invalidate();
    }
    DWORD generationStarted = 0;
    bool HostReady() const {
        return shared && Atomic(shared->consumerEnabled) && Atomic(shared->consumerPid) &&
               GetTickCount() - DWORD(Atomic(shared->consumerTick)) < 1000 && !Atomic(shared->cpuRequested);
    }
    bool Create(IDirect3DDevice9* source, IDirect3DSurface9* back, const D3DSURFACE_DESC& desc,
                bool nativeXrgb) {
        auto g = std::make_unique<Generation>();
        g->identity = source;
        g->width = desc.Width;
        g->height = desc.Height;
        g->sourceFormat = desc.Format;
        g->samples = desc.MultiSampleType;
        HRESULT hr = dxvkEnabled
                         ? E_NOINTERFACE
                         : source->QueryInterface(iid9on12, reinterpret_cast<void**>(g->bridge.Put()));
        if (SUCCEEDED(hr)) {
            hr = g->bridge->GetD3D12Device(__uuidof(ID3D12Device), reinterpret_cast<void**>(g->device.Put()));
        } else if (dxvkEnabled) {
            g->dxvk = std::make_unique<H2Dxvk::Bridge>();
            if (!g->dxvk->Open(source)) {
                reason = g->dxvk->reason;
                return false;
            }
            hr = g->dxvk->CreateD3D12Device(g->device.Put());
        } else {
            reason = "source_is_not_d3d9on12";
            return false;
        }
        if (FAILED(hr)) {
            reason = "d3d12_device_unavailable";
            return false;
        }
        // Share the native BGRX format when the consumer can sample it. DXVK
        // already exposes XRGB as a BGRA VkImage on the verified path.
        if (nativeXrgb)
            g->relayFormat = DXGI_FORMAT_B8G8R8X8_UNORM;
        const bool normalize = desc.MultiSampleType != D3DMULTISAMPLE_NONE ||
                               (g->dxvk ? !g->dxvk->CanCopyBackbuffer(back, desc.Width, desc.Height)
                                        : desc.Format == D3DFMT_X8R8G8B8 && !nativeXrgb);
        if (normalize) {
            // Each relay slot has its own normalized surface. A copy of the left
            // eye can finish on the relay queue while D3D9 draws the right eye.
            for (auto& surface : g->conversion) {
                hr = source->CreateRenderTarget(desc.Width, desc.Height, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE,
                                                0, FALSE, surface.Put(), nullptr);
                if (FAILED(hr)) {
                    reason = "gpu_xrgb_conversion_unavailable";
                    ++failures;
                    return false;
                }
            }
        }
        D3D12_COMMAND_QUEUE_DESC q{};
        // The relay only copies textures. A copy queue can overlap that work
        // with scene draws on the graphics queue, including at native 4K.
        q.Type = D3D12_COMMAND_LIST_TYPE_COPY;
        hr = g->device->CreateCommandQueue(&q, __uuidof(ID3D12CommandQueue),
                                           reinterpret_cast<void**>(g->queue.Put()));
        if (FAILED(hr)) {
            q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            hr = g->device->CreateCommandQueue(&q, __uuidof(ID3D12CommandQueue),
                                               reinterpret_cast<void**>(g->queue.Put()));
        }
        if (SUCCEEDED(hr))
            hr = g->device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence),
                                        reinterpret_cast<void**>(g->ready.Put()));
        if (SUCCEEDED(hr))
            hr = g->device->CreateSharedHandle(g->ready.p, nullptr, GENERIC_ALL, nullptr, &g->readyHandle.p);
        if (SUCCEEDED(hr) && g->dxvk) {
            hr = g->device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence),
                                        reinterpret_cast<void**>(g->dxvkReady.Put()));
            if (SUCCEEDED(hr))
                hr = g->device->CreateSharedHandle(g->dxvkReady.p, nullptr, GENERIC_ALL, nullptr,
                                                   &g->dxvkReadyHandle.p);
        }
        D3D12_RESOURCE_DESC image{};
        image.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        image.Width = desc.Width;
        image.Height = desc.Height;
        image.DepthOrArraySize = image.MipLevels = image.SampleDesc.Count = 1;
        image.Format = g->relayFormat;
        image.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        for (unsigned i = 0; i < SlotCount && SUCCEEDED(hr); ++i) {
            hr = g->device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_SHARED, &image, D3D12_RESOURCE_STATE_COMMON, nullptr,
                __uuidof(ID3D12Resource), reinterpret_cast<void**>(g->texture[i].Put()));
            if (SUCCEEDED(hr))
                hr = g->device->CreateSharedHandle(g->texture[i].p, nullptr, GENERIC_ALL, nullptr,
                                                   &g->textureHandle[i].p);
            if (SUCCEEDED(hr))
                hr = g->device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence),
                                            reinterpret_cast<void**>(g->done[i].Put()));
            if (SUCCEEDED(hr))
                hr = g->device->CreateSharedHandle(g->done[i].p, nullptr, GENERIC_ALL, nullptr,
                                                   &g->doneHandle[i].p);
            if (SUCCEEDED(hr))
                hr = g->device->CreateCommandAllocator(q.Type, __uuidof(ID3D12CommandAllocator),
                                                       reinterpret_cast<void**>(g->allocator[i].Put()));
            if (SUCCEEDED(hr))
                hr = g->device->CreateCommandList(0, q.Type, g->allocator[i].p, nullptr,
                                                  __uuidof(ID3D12GraphicsCommandList),
                                                  reinterpret_cast<void**>(g->list[i].Put()));
            if (SUCCEEDED(hr))
                hr = g->list[i]->Close();
            if (SUCCEEDED(hr) && g->dxvk) {
                // Keep Vulkan imports private. The host shares the D3D12 relay
                // output, so it never races Vulkan for ownership of the same image.
                hr = g->device->CreateCommittedResource(
                    &heap, D3D12_HEAP_FLAG_SHARED, &image, D3D12_RESOURCE_STATE_COMMON, nullptr,
                    __uuidof(ID3D12Resource), reinterpret_cast<void**>(g->source[i].Put()));
                if (SUCCEEDED(hr))
                    hr = g->device->CreateSharedHandle(g->source[i].p, nullptr, GENERIC_ALL, nullptr,
                                                       &g->dxvkTextureHandle[i].p);
                if (SUCCEEDED(hr))
                    hr = g->device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence),
                                                reinterpret_cast<void**>(g->dxvkDone[i].Put()));
                if (SUCCEEDED(hr))
                    hr = g->device->CreateSharedHandle(g->dxvkDone[i].p, nullptr, GENERIC_ALL, nullptr,
                                                       &g->dxvkDoneHandle[i].p);
            }
        }
        if (FAILED(hr)) {
            reason = "gpu_resource_creation_failed";
            ++failures;
            return false;
        }
        if (g->dxvk) {
            bool imported = g->dxvk->ImportFence(g->dxvkReadyHandle.p, g->dxvk->ready);
            for (unsigned i = 0; imported && i < SlotCount; ++i)
                imported = g->dxvk->Import(i, g->dxvkTextureHandle[i].p, g->dxvkDoneHandle[i].p, desc.Width,
                                           desc.Height);
            if (!imported) {
                reason = g->dxvk->reason;
                ++failures;
                return false;
            }
        }
        active = std::move(g);
        ++generation;
        if (!generation)
            ++generation;
        InterlockedExchange(&shared->acceptedGeneration, 0);
        InterlockedIncrement(&shared->headerSequence);
        shared->generation = generation;
        shared->width = desc.Width;
        shared->height = desc.Height;
        shared->format = active->relayFormat;
        shared->adapter = active->device->GetAdapterLuid();
        shared->backend = active->dxvk ? Backend::Dxvk : Backend::On12;
        shared->readyHandle = reinterpret_cast<std::uintptr_t>(active->readyHandle.p);
        for (unsigned i = 0; i < SlotCount; ++i) {
            shared->textureHandle[i] = reinterpret_cast<std::uintptr_t>(active->textureHandle[i].p);
            shared->doneHandle[i] = reinterpret_cast<std::uintptr_t>(active->doneHandle[i].p);
            InterlockedExchange(&shared->slots[i].state, Free);
        }
        MemoryBarrier();
        InterlockedIncrement(&shared->headerSequence);
        generationStarted = GetTickCount();
        reason = "waiting_for_gpu_generation_ack";
        return true;
    }
    PublishResult Try(IDirect3DDevice9* device, IDirect3DSurface9* back, unsigned mask,
                      const VRIPC::EyeMetadata& meta, unsigned epoch, unsigned& selected,
                      const D3DSURFACE_DESC* knownDesc = nullptr) {
        Collect();
        if (!HostReady()) {
            busyPending[0] = busyPending[1] = false;
            reason = "cpu_requested_or_gpu_consumer_unavailable";
            return PublishResult::Fallback;
        }
        const auto pid = Atomic(shared->consumerPid);
        if (host != pid) {
            Invalidate();
            host = pid;
            normalizeXrgb = nullptr;
        }
        D3DSURFACE_DESC desc{};
        if (knownDesc)
            desc = *knownDesc;
        else if (FAILED(back->GetDesc(&desc))) {
            reason = "backbuffer_unavailable";
            return PublishResult::Fallback;
        }
        if (desc.Width != meta.width || desc.Height != meta.height ||
            (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8) ||
            (desc.MultiSampleType != D3DMULTISAMPLE_NONE && !dxvkEnabled) || desc.Width > VRIPC::kMaxWidth ||
            desc.Height > VRIPC::kMaxHeight) {
            reason = "source_requires_cpu_compatibility_path";
            return PublishResult::Fallback;
        }
        const bool consumerBgrx = Atomic(shared->consumerBgrxPid) == host;
        if (active &&
            (active->identity != device || active->width != desc.Width || active->height != desc.Height ||
             active->sourceFormat != desc.Format || active->samples != desc.MultiSampleType ||
             (active->relayFormat == DXGI_FORMAT_B8G8R8X8_UNORM && !consumerBgrx)))
            Invalidate();
        if (rejected == device)
            return PublishResult::Fallback;
        if (!active) {
            const bool nativeXrgb =
                !dxvkEnabled && desc.Format == D3DFMT_X8R8G8B8 && consumerBgrx && normalizeXrgb != device;
            if (!Create(device, back, desc, nativeXrgb) &&
                (!nativeXrgb || !Create(device, back, desc, false))) {
                rejected = device;
                return PublishResult::Fallback;
            }
        }
        if (Atomic(shared->acceptedGeneration) != LONG(generation)) {
            reason = "waiting_for_gpu_generation_ack";
            // The panel-capable consumer can retain its previous image while it
            // opens the new shared resource, avoiding a synchronization on startup.
            if (PanelKind(meta.poseValid) && GetTickCount() - generationStarted < 250)
                return PublishResult::Busy;
            return PublishResult::Fallback;
        }
        auto& g = *active;
        selected = SlotCount;
        const unsigned first = mask == 2 ? 2 : 0;
        for (LONG state : {LONG(Free), LONG(Ready)}) {
            // When both slots are ready, keep the newest eye available for its
            // matching partner while the producer starts the next pair.
            const unsigned oldest = state == Ready && g.value[first] > g.value[first + 1] ? 1u : 0u;
            for (unsigned n = 0; n < 2 && selected == SlotCount; ++n) {
                const unsigned i = first + ((oldest + n) & 1u);
                if (g.ready->GetCompletedValue() == UINT64_MAX ||
                    g.done[i]->GetCompletedValue() == UINT64_MAX) {
                    reason = "gpu_device_removed";
                    ++failures;
                    Invalidate();
                    return PublishResult::Fallback;
                }
                if (g.ready->GetCompletedValue() < g.value[i] ||
                    (state == Free && g.done[i]->GetCompletedValue() < g.value[i]))
                    continue;
                if (InterlockedCompareExchange(&shared->slots[i].state, Writing, state) == state)
                    selected = i;
            }
        }
        if (selected == SlotCount) {
            ++busy;
            if (RingStalled(first / 2, GetTickCount())) {
                ++failures;
                Invalidate();
                // Keep resources alive until their submitted copies finish, but stop
                // retrying this device every frame. Reset or a new host permits retry.
                rejected = device;
                reason = "gpu_ring_stalled_cpu_fallback";
                return PublishResult::Fallback;
            }
            return PublishResult::Busy;
        }
        busyPending[first / 2] = false;
        const auto i = selected;
        auto& slot = shared->slots[i];
        IDirect3DSurface9* copySource = back;
        HRESULT hr = S_OK;
        if (g.conversion[i].p) {
            hr = device->StretchRect(back, nullptr, g.conversion[i].p, nullptr, D3DTEXF_NONE);
            if (SUCCEEDED(hr))
                ++normalizedCopies;
            copySource = g.conversion[i].p;
        }
        bool checked = false;
        const char* failure = "gpu_capture_failed";
        if (SUCCEEDED(hr) && g.dxvk) {
            const auto next = g.next + 1;
            if (g.dxvk->Copy(i, copySource, g.value[i], next)) {
                g.dxvkValue = next;
                hr = g.queue->Wait(g.dxvkReady.p, next);
            } else {
                failure = g.dxvk->reason;
                hr = E_FAIL;
            }
        } else if (SUCCEEDED(hr)) {
            hr = g.bridge->UnwrapUnderlyingResource(copySource, g.queue.p, __uuidof(ID3D12Resource),
                                                    reinterpret_cast<void**>(g.source[i].Put()));
            checked = SUCCEEDED(hr);
            if (checked && g.relayFormat == DXGI_FORMAT_B8G8R8X8_UNORM &&
                g.source[i]->GetDesc().Format != g.relayFormat)
                hr = E_INVALIDARG;
        }
        if (SUCCEEDED(hr))
            hr = g.allocator[i]->Reset();
        if (SUCCEEDED(hr))
            hr = g.list[i]->Reset(g.allocator[i].p, nullptr);
        if (SUCCEEDED(hr)) {
            D3D12_RESOURCE_BARRIER b[2]{};
            for (auto& v : b) {
                v.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                v.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                v.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            }
            b[0].Transition.pResource = g.source[i].p;
            b[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            b[1].Transition.pResource = g.texture[i].p;
            b[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            g.list[i]->ResourceBarrier(2, b);
            g.list[i]->CopyResource(g.texture[i].p, g.source[i].p);
            for (auto& v : b) {
                v.Transition.StateBefore = v.Transition.StateAfter;
                v.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
            }
            g.list[i]->ResourceBarrier(2, b);
            hr = g.list[i]->Close();
        }
        bool queued = false;
        UINT64 value = 0;
        if (SUCCEEDED(hr)) {
            ID3D12CommandList* lists[]{g.list[i].p};
            g.queue->ExecuteCommandLists(1, lists);
            value = ++g.next;
            if (g.dxvk)
                hr = g.queue->Signal(g.dxvkDone[i].p, value);
            if (SUCCEEDED(hr))
                hr = g.queue->Signal(g.ready.p, value);
            queued = SUCCEEDED(hr);
            if (queued)
                g.value[i] = value;
            else
                g.unfenced = true;
        }
        if (checked) {
            ID3D12Fence* fences[]{g.ready.p};
            const auto returned = g.bridge->ReturnUnderlyingResource(
                copySource, queued ? 1 : 0, queued ? &value : nullptr, queued ? fences : nullptr);
            if (SUCCEEDED(hr))
                hr = returned;
        }
        if (FAILED(hr)) {
            ++failures;
            const bool retryBgra = g.relayFormat == DXGI_FORMAT_B8G8R8X8_UNORM;
            Invalidate();
            if (retryBgra) {
                normalizeXrgb = device;
                reason = "retrying_gpu_with_bgra";
                return PublishResult::Busy;
            }
            reason = failure;
            rejected = device;
            return PublishResult::Fallback;
        }
        slot.generation = generation;
        slot.transportEpoch = epoch;
        slot.eyeMask = mask;
        slot.value = value;
        slot.metadata = meta;
        MemoryBarrier();
        InterlockedExchange(&slot.state, Ready);
        ++copies;
        reason = g.dxvk ? "gpu_active_dxvk_d3d12_copy" : "gpu_active";
        return PublishResult::Published;
    }
};
} // namespace H2On12
