#pragma once
#include "render/wgc_frame_ipc.hpp"
#include <d3d11_4.h>
#include <dxgi.h>
#include <roapi.h>
#include <winstring.h>
#include <atomic>
#include <memory>
#include <new>
#include <utility>
// The SDK header supplied by llvm-mingw aliases WinRT Boolean to BYTE.
#ifndef ____FIReference_1_boolean_INTERFACE_DEFINED__
#define ____FIReference_1_boolean_INTERFACE_DEFINED__
#endif
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

namespace H2Wgc {
namespace CaptureApi = ABI::Windows::Graphics::Capture;
namespace WinD3D = ABI::Windows::Graphics::DirectX::Direct3D11;
using H2On12::Object;
using Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;

template <class T, class S> HRESULT QueryInterface(S* object, Object<T>& out) {
    return object->QueryInterface(__uuidof(T), reinterpret_cast<void**>(out.Put()));
}

class Runtime {
    HMODULE module = nullptr;
    bool initialized = false;
    decltype(&RoGetActivationFactory) activate = nullptr;
    decltype(&RoUninitialize) uninitialize = nullptr;
    decltype(&WindowsCreateString) makeString = nullptr;
    decltype(&WindowsDeleteString) freeString = nullptr;

  public:
    ~Runtime() {
        if (initialized)
            uninitialize();
        if (module)
            FreeLibrary(module);
    }
    HRESULT Initialize() {
        if (initialized)
            return S_OK;
        if (!module)
            module = LoadLibraryExW(L"combase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module)
            return HRESULT_FROM_WIN32(GetLastError());
        const auto initialize =
            reinterpret_cast<decltype(&RoInitialize)>(GetProcAddress(module, "RoInitialize"));
        uninitialize = reinterpret_cast<decltype(uninitialize)>(GetProcAddress(module, "RoUninitialize"));
        activate = reinterpret_cast<decltype(activate)>(GetProcAddress(module, "RoGetActivationFactory"));
        makeString = reinterpret_cast<decltype(makeString)>(GetProcAddress(module, "WindowsCreateString"));
        freeString = reinterpret_cast<decltype(freeString)>(GetProcAddress(module, "WindowsDeleteString"));
        if (!initialize || !uninitialize || !activate || !makeString || !freeString)
            return E_NOTIMPL;
        auto hr = initialize(RO_INIT_MULTITHREADED);
        if (hr == RPC_E_CHANGED_MODE)
            hr = initialize(RO_INIT_SINGLETHREADED);
        initialized = SUCCEEDED(hr);
        return hr;
    }
    template <class T> HRESULT Factory(const wchar_t* name, Object<T>& value) {
        HSTRING string = nullptr;
        HRESULT hr = makeString(name, static_cast<UINT32>(std::wcslen(name)), &string);
        if (FAILED(hr))
            return hr;
        hr = activate(string, __uuidof(T), reinterpret_cast<void**>(value.Put()));
        freeString(string);
        return hr;
    }
};

inline void ConfigureSession(CaptureApi::IGraphicsCaptureSession* session) {
    Object<CaptureApi::IGraphicsCaptureSession2> cursor;
    if (SUCCEEDED(QueryInterface(session, cursor)))
        cursor->put_IsCursorCaptureEnabled(false);

    // GraphicsCaptureSession5.MinUpdateInterval was added in Windows 11 24H2.
    // This is the public WinRT ABI, missing from the version of the SDK we build with.
    struct Interval : IInspectable {
        virtual HRESULT STDMETHODCALLTYPE Get(ABI::Windows::Foundation::TimeSpan*) = 0;
        virtual HRESULT STDMETHODCALLTYPE Put(ABI::Windows::Foundation::TimeSpan) = 0;
    };
    constexpr GUID iid{0x67c0ea62, 0x1f85, 0x5061, {0x92, 0x5a, 0x23, 0x9b, 0xe0, 0xac, 0x09, 0xcb}};
    Object<Interval> interval;
    if (SUCCEEDED(session->QueryInterface(iid, reinterpret_cast<void**>(interval.Put()))))
        interval->Put({});
}

// WinRT session setup and teardown can wait for the Windows compositor.
// Keep both on the worker. The free-threaded pools are agile, so the host
// can poll and copy their frames on its own D3D11 render thread.
struct CaptureWorker {
    enum class State { Opening, Ready, Failed };
    static constexpr unsigned PendingFrames = 3;
    struct Stream {
        Object<CaptureApi::IDirect3D11CaptureFramePool> pool;
        Object<CaptureApi::IGraphicsCaptureSession> session;
        void Close() {
            Object<ABI::Windows::Foundation::IClosable> close;
            if (session.p && SUCCEEDED(QueryInterface(session.p, close)))
                close->Close();
            close.Reset();
            session.Reset();
            if (pool.p && SUCCEEDED(QueryInterface(pool.p, close)))
                close->Close();
            pool.Reset();
        }
    };
    H2On12::Handle stop;
    Object<ID3D11Device> device;
    DWORD pid = 0;
    WindowOffer offer{};
    Stream streams[2];
    std::atomic<State> state{State::Opening};
    Fault fault = Fault::CaptureApi;
    HRESULT result = E_FAIL;

  private:
    bool Reject(Fault reason, HRESULT hr) {
        fault = reason;
        result = hr;
        return false;
    }
    bool Check(HRESULT hr, Fault reason) { return SUCCEEDED(hr) || Reject(reason, hr); }
    HWND VerifiedWindow(unsigned side) {
        if (!offer.handles[side] || offer.handles[side] > UINT32_MAX)
            return nullptr;
        const auto target = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(offer.handles[side]));
        DWORD owner = 0;
        wchar_t name[64]{};
        GetWindowThreadProcessId(target, &owner);
        if (owner != pid || !IsWindowVisible(target) || GetClassNameW(target, name, std::size(name)) <= 0 ||
            std::wcscmp(name, WindowClass) ||
            reinterpret_cast<std::uintptr_t>(GetPropW(target, WindowGeneration)) != offer.generation)
            return nullptr;
        // Win32 client coordinates can be virtualized for a host on a
        // different DPI context. The capture item supplies physical pixels.
        return target;
    }
    bool Open(Runtime& runtime) {
        if (!ValidSize(offer.width, offer.height) || offer.handles[0] == offer.handles[1])
            return Reject(Fault::CaptureWindow, E_INVALIDARG);
        const HWND windows[2]{VerifiedWindow(0), VerifiedWindow(1)};
        if (!windows[0] || (!offer.Packed() && !windows[1]))
            return Reject(Fault::CaptureWindow, E_HANDLE);
        if (!Check(runtime.Initialize(), Fault::CaptureApi))
            return false;
        Object<CaptureApi::IGraphicsCaptureSessionStatics> api;
        boolean supported = false;
        if (!Check(runtime.Factory(L"Windows.Graphics.Capture.GraphicsCaptureSession", api),
                   Fault::CaptureApi) ||
            !Check(api->IsSupported(&supported), Fault::CaptureApi))
            return false;
        if (!supported)
            return Reject(Fault::CaptureApi, E_NOTIMPL);

        Object<IDXGIDevice> dxgi;
        if (!Check(QueryInterface(device.p, dxgi), Fault::CaptureApi))
            return false;
        using Wrap = HRESULT(WINAPI*)(IDXGIDevice*, IInspectable**);
        const auto wrap = reinterpret_cast<Wrap>(
            GetProcAddress(GetModuleHandleW(L"d3d11.dll"), "CreateDirect3D11DeviceFromDXGIDevice"));
        if (!wrap)
            return Reject(Fault::CaptureApi, E_NOTIMPL);
        Object<IInspectable> wrapper;
        Object<WinD3D::IDirect3DDevice> wrappedDevice;
        if (!Check(wrap(dxgi.p, wrapper.Put()), Fault::CaptureApi) ||
            !Check(QueryInterface(wrapper.p, wrappedDevice), Fault::CaptureApi))
            return false;
        Object<IGraphicsCaptureItemInterop> interop;
        Object<CaptureApi::IDirect3D11CaptureFramePoolStatics2> poolFactory;
        if (!Check(runtime.Factory(L"Windows.Graphics.Capture.GraphicsCaptureItem", interop),
                   Fault::CaptureApi) ||
            !Check(runtime.Factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", poolFactory),
                   Fault::CaptureApi))
            return false;
        // A free-threaded capture worker can finish unwinding after Close.
        // Keep its code resident through host shutdown.
        HMODULE captureRuntime = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"GraphicsCapture.dll", &captureRuntime);
        using PixelFormat = ABI::Windows::Graphics::DirectX::DirectXPixelFormat;
        for (unsigned side = 0; side < offer.Streams(); ++side) {
            auto& eye = streams[side];
            Object<CaptureApi::IGraphicsCaptureItem> item;
            if (!Check(interop->CreateForWindow(windows[side], __uuidof(CaptureApi::IGraphicsCaptureItem),
                                                reinterpret_cast<void**>(item.Put())),
                       Fault::CaptureWindow))
                return false;
            ABI::Windows::Graphics::SizeInt32 size{};
            if (!Check(item->get_Size(&size), Fault::CaptureWindow))
                return false;
            if (size.Width != int(offer.CaptureWidth()) || size.Height != int(offer.height))
                return Reject(Fault::CaptureWindow, E_INVALIDARG);
            if (!Check(poolFactory->CreateFreeThreaded(wrappedDevice.p,
                                                       static_cast<PixelFormat>(DXGI_FORMAT_B8G8R8A8_UNORM),
                                                       PendingFrames + 1, size, eye.pool.Put()),
                       Fault::CaptureApi) ||
                !Check(eye.pool->CreateCaptureSession(item.p, eye.session.Put()), Fault::CaptureApi))
                return false;
            ConfigureSession(eye.session.p);
        }
        for (unsigned side = 0; side < offer.Streams(); ++side)
            if (!Check(streams[side].session->StartCapture(), Fault::CaptureWindow))
                return false;
        return true;
    }

  public:
    static DWORD WINAPI Run(void* value) {
        std::unique_ptr<std::shared_ptr<CaptureWorker>> owner(
            static_cast<std::shared_ptr<CaptureWorker>*>(value));
        auto& worker = **owner;
        Runtime runtime;
        if (worker.Open(runtime)) {
            worker.state = State::Ready;
            WaitForSingleObject(worker.stop.p, INFINITE);
        } else
            worker.state = State::Failed;
        for (auto& stream : worker.streams)
            stream.Close();
        return 0;
    }
};

class Consumer {
    struct Sample {
        Object<CaptureApi::IDirect3D11CaptureFrame> frame;
        Object<ID3D11Texture2D> texture, marker;
        Frame metadata{};
        DWORD queued = 0;
        void Release() {
            texture.Reset();
            frame.Reset();
            metadata = {};
            queued = 0;
        }
    };
    struct Eye {
        Sample samples[CaptureWorker::PendingFrames];
        Object<ID3D11Texture2D> images[2];
        void Close() {
            for (auto& s : samples) {
                s.Release();
                s.marker.Reset();
            }
            for (auto& image : images)
                image.Reset();
        }
    };
    Mapping mapping;
    WindowOffer offer{};
    Eye eyes[2];
    DWORD pid = 0, lastConnect = 0;
    std::uint64_t creation = 0, lastSeen = 0;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    bool protectedContext = false, ready = false, rejected = false;
    std::shared_ptr<CaptureWorker> worker;
    H2On12::Handle thread;
    H2On12::Handle retiring[2];

    void Close() {
        for (auto& eye : eyes)
            eye.Close();
        if (worker) {
            SetEvent(worker->stop.p);
            worker.reset();
            for (auto& previous : retiring)
                if (!previous.p) {
                    previous.p = std::exchange(thread.p, nullptr);
                    break;
                }
        }
        rejected = ready = false;
    }
    bool Reject(Fault reason, HRESULT hr) {
        if (mapping.view && offer.generation)
            Write(mapping.view->receiver, Receiver{offer.generation, 0, reason, hr});
        rejected = true;
        return false;
    }
    bool Check(HRESULT hr, Fault reason) { return SUCCEEDED(hr) || Reject(reason, hr); }
    bool Connect(DWORD gamePid, ID3D11Device* d, ID3D11DeviceContext* c, DWORD now) {
        if (pid != gamePid || device != d || context != c) {
            Close();
            mapping.Close();
            pid = gamePid;
            device = d;
            context = c;
            offer = {};
            lastSeen = 0;
            lastConnect = 0;
            protectedContext = false;
            H2On12::Handle process;
            process.p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            creation = process.p ? ProcessCreation(process.p) : 0;
        }
        if (mapping.view)
            return true;
        if (lastConnect && DWORD(now - lastConnect) < 250)
            return false;
        lastConnect = now;
        return mapping.Open(pid, creation, false);
    }
    bool Start() {
        // Reserve a slot for this worker's eventual retirement. Keep the
        // number of threads bounded if multiple WinRT calls are stalled.
        bool canRetire = false;
        for (auto& previous : retiring) {
            if (previous.p && WaitForSingleObject(previous.p, 0) == WAIT_OBJECT_0)
                previous.Reset();
            if (!previous.p)
                canRetire = true;
        }
        if (!canRetire)
            return false;
        if (!protectedContext) {
            Object<ID3D11Multithread> threading;
            if (!Check(QueryInterface(context, threading), Fault::CaptureApi))
                return false;
            threading->SetMultithreadProtected(TRUE);
            protectedContext = true;
        }
        std::shared_ptr<CaptureWorker> next;
        try {
            next = std::make_shared<CaptureWorker>();
        } catch (const std::bad_alloc&) {
            return Reject(Fault::CaptureApi, E_OUTOFMEMORY);
        }
        next->stop.p = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!next->stop.p)
            return Reject(Fault::CaptureApi, HRESULT_FROM_WIN32(GetLastError()));
        device->AddRef();
        next->device.p = device;
        next->pid = pid;
        next->offer = offer;
        const auto input = new (std::nothrow) std::shared_ptr<CaptureWorker>(next);
        if (!input)
            return Reject(Fault::CaptureApi, E_OUTOFMEMORY);
        thread.p = CreateThread(nullptr, 0, CaptureWorker::Run, input, 0, nullptr);
        if (!thread.p) {
            const auto hr = HRESULT_FROM_WIN32(GetLastError());
            delete input;
            return Reject(Fault::CaptureApi, hr);
        }
        worker = std::move(next);
        return true;
    }
    bool CreateMarkers() {
        D3D11_TEXTURE2D_DESC staging{};
        staging.Width = MarkerWidth * MarkerCount;
        staging.Height = staging.ArraySize = staging.MipLevels = staging.SampleDesc.Count = 1;
        staging.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        staging.Usage = D3D11_USAGE_STAGING;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (unsigned side = 0; side < offer.Streams(); ++side)
            for (auto& sample : eyes[side].samples)
                if (!Check(device->CreateTexture2D(&staging, nullptr, sample.marker.Put()),
                           Fault::CaptureTexture))
                    return false;
        ready = true;
        return true;
    }
    bool Decode(Eye& eye, unsigned side, DWORD now) {
        for (auto& sample : eye.samples) {
            if (!sample.frame.p)
                continue;
            const DWORD tick = sample.metadata.serial ? sample.metadata.eyes[0].tick : sample.queued;
            if (DWORD(now - tick) > MaxAgeMs) {
                sample.Release();
                continue;
            }
            if (sample.metadata.serial)
                continue;
            D3D11_MAPPED_SUBRESOURCE bits{};
            const auto hr =
                context->Map(sample.marker.p, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &bits);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
                continue;
            if (!Check(hr, Fault::CaptureTexture))
                return false;
            const auto id = DecodeMarker(bits.pData, offer.generation, side);
            context->Unmap(sample.marker.p, 0);
            Frame metadata;
            if (!ReadFrame(*mapping.view, offer.generation, id, metadata) || !PairMetadata(metadata, offer) ||
                metadata.eyes[0].frameId <= lastSeen || DWORD(now - metadata.eyes[0].tick) > MaxAgeMs) {
                sample.Release();
                continue;
            }
            sample.metadata = metadata;
        }
        return true;
    }
    bool Queue(unsigned side, DWORD now, bool& pending) {
        auto& eye = eyes[side];
        Object<CaptureApi::IDirect3D11CaptureFrame> frame;
        if (!Check(worker->streams[side].pool->TryGetNextFrame(frame.Put()), Fault::CaptureWindow))
            return false;
        if (!frame.p)
            return true;
        ABI::Windows::Graphics::SizeInt32 size{};
        if (!Check(frame->get_ContentSize(&size), Fault::CaptureWindow))
            return false;
        if (size.Width != int(offer.CaptureWidth()) || size.Height != int(offer.height))
            return Reject(Fault::CaptureWindow, E_INVALIDARG);

        Sample* slot = &eye.samples[0];
        for (auto& candidate : eye.samples) {
            if (!candidate.frame.p) {
                slot = &candidate;
                break;
            }
            if (DWORD(now - candidate.queued) > DWORD(now - slot->queued))
                slot = &candidate;
        }
        slot->Release();
        Object<WinD3D::IDirect3DSurface> surface;
        Object<IDirect3DDxgiInterfaceAccess> access;
        if (!Check(frame->get_Surface(surface.Put()), Fault::CaptureTexture) ||
            !Check(QueryInterface(surface.p, access), Fault::CaptureTexture) ||
            !Check(access->GetInterface(__uuidof(ID3D11Texture2D),
                                        reinterpret_cast<void**>(slot->texture.Put())),
                   Fault::CaptureTexture))
            return false;
        D3D11_TEXTURE2D_DESC desc{};
        slot->texture->GetDesc(&desc);
        if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.Width != offer.CaptureWidth() ||
            desc.Height != offer.height)
            return Reject(Fault::CaptureTexture, E_INVALIDARG);
        for (unsigned corner = 0; corner < MarkerCount; ++corner) {
            const auto x = MarkerX(offer.width, corner), y = MarkerY(offer.height, corner);
            const D3D11_BOX source{x, y, 0, x + MarkerWidth, y + 1, 1};
            context->CopySubresourceRegion(slot->marker.p, 0, corner * MarkerWidth, 0, 0, slot->texture.p, 0,
                                           &source);
        }
        slot->frame.p = frame.p;
        frame.p = nullptr;
        slot->queued = now;
        pending = true;
        return true;
    }
    ID3D11Texture2D* Output(Eye& eye, ID3D11Texture2D* preserve) {
        for (auto& image : eye.images) {
            if (image.p && image.p == preserve)
                continue;
            if (!image.p) {
                D3D11_TEXTURE2D_DESC info{};
                info.Width = offer.width;
                info.Height = offer.height;
                info.MipLevels = info.ArraySize = info.SampleDesc.Count = 1;
                info.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                info.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (!Check(device->CreateTexture2D(&info, nullptr, image.Put()), Fault::CaptureTexture))
                    return nullptr;
            }
            return image.p;
        }
        return nullptr;
    }
    void CopyEye(unsigned side, ID3D11Texture2D* output, ID3D11Texture2D* source) {
        if (offer.Packed()) {
            const D3D11_BOX eye{side * offer.width, 0, 0, (side + 1) * offer.width, offer.height, 1};
            context->CopySubresourceRegion(output, 0, 0, 0, 0, source, 0, &eye);
            if (side == 1)
                return; // The packed window carries its stamp in the left half.
        } else
            context->CopyResource(output, source);
        // Replace only the transport stamp pixels using the neighbouring row.
        for (unsigned corner = 0; corner < MarkerCount; ++corner) {
            const auto x = MarkerX(offer.width, corner), y = MarkerY(offer.height, corner);
            const D3D11_BOX clean{x, y - 1, 0, x + MarkerWidth, y, 1};
            context->CopySubresourceRegion(output, 0, x, y, 0, source, 0, &clean);
        }
    }

  public:
    ~Consumer() { Close(); }
    void InvalidMetadata() { Reject(Fault::Marker, E_INVALIDARG); }
    void InvalidTexture() { Reject(Fault::CaptureTexture, E_FAIL); }
    bool ReadPair(DWORD gamePid, ID3D11Device* d, ID3D11DeviceContext* c, bool gameplay,
                  const DWORD minimum[2], VRIPC::EyeMetadata meta[2], ID3D11Texture2D* output[2],
                  ID3D11Texture2D* const preserve[2]) {
        const auto now = GetTickCount();
        if (!Connect(gamePid, d, c, now))
            return false;
        WindowOffer latest;
        if (!Read(mapping.view->windows, latest))
            return false;
        if (latest.generation != offer.generation) {
            Close();
            offer = latest;
        }
        if (!offer.generation || rejected || (!worker && !Start()))
            return false;
        const auto state = worker->state.load();
        if (state == CaptureWorker::State::Failed)
            return Reject(worker->fault, worker->result);
        if (state != CaptureWorker::State::Ready || (!ready && !CreateMarkers()))
            return false;
        bool pending = false;
        for (unsigned side = 0; side < offer.Streams(); ++side) {
            if (!Decode(eyes[side], side, now) || !Queue(side, now, pending))
                return false;
        }
        if (pending)
            context->Flush();
        if (!gameplay)
            return false;

        Sample* selected[2]{};
        auto newest = lastSeen;
        for (auto& left : eyes[0].samples) {
            if (!left.metadata.serial || left.metadata.eyes[0].frameId <= newest)
                continue;
            if (offer.Packed()) {
                newest = left.metadata.eyes[0].frameId;
                selected[0] = selected[1] = &left;
                continue;
            }
            for (auto& right : eyes[1].samples) {
                if (right.metadata.serial != left.metadata.serial)
                    continue;
                newest = left.metadata.eyes[0].frameId;
                selected[0] = &left;
                selected[1] = &right;
                break;
            }
        }
        if (!selected[0])
            return false;
        const Frame pair = selected[0]->metadata;
        const bool timely = static_cast<LONG>(pair.eyes[0].tick - minimum[0]) >= 0 &&
                            static_cast<LONG>(pair.eyes[1].tick - minimum[1]) >= 0;
        if (timely) {
            for (unsigned side = 0; side < 2; ++side) {
                output[side] = Output(eyes[side], preserve[side]);
                if (!output[side])
                    return false;
            }
            for (unsigned side = 0; side < 2; ++side) {
                CopyEye(side, output[side], selected[side]->texture.p);
                meta[side] = pair.eyes[side];
            }
        }
        // A matched pair qualifies the path even while CPU is still ahead.
        Write(mapping.view->receiver, Receiver{offer.generation, now, Fault::None, S_OK});
        lastSeen = newest;
        for (auto& eye : eyes)
            for (auto& sample : eye.samples)
                if (sample.metadata.serial && sample.metadata.eyes[0].frameId <= lastSeen)
                    sample.Release();
        return timely;
    }
};
} // namespace H2Wgc
