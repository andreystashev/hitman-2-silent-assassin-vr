#define WIN32_LEAN_AND_MEAN
#include "gl_gpu_capture.hpp"
#include "on12_frame_ipc.hpp"
#include "on12_frame_objects.hpp"
#include "shared/stereo_pair.hpp"
#include <GL/gl.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <array>
#include <atomic>
#include <memory>
#include <new>

namespace GLGPUCapture {
namespace {
using namespace H2On12;
using Result = OpenGLCapture::GPUResult;
constexpr GLenum ReadFramebuffer = 0x8ca8, DrawFramebuffer = 0x8ca9, Renderbuffer = 0x8d41, Color = 0x8ce0;

template <class T> T Wgl(const char* name) {
    const auto value = wglGetProcAddress(name);
    const auto address = reinterpret_cast<std::uintptr_t>(value);
    return address > 3 && address != ~std::uintptr_t{} ? reinterpret_cast<T>(value) : nullptr;
}
template <class T> T SystemExport(const wchar_t* library, const char* name) {
    const auto module = LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module ? reinterpret_cast<T>(GetProcAddress(module, name)) : nullptr;
}
template <class T, class U> HRESULT Query(U* from, Object<T>& to) {
    return from->QueryInterface(__uuidof(T), reinterpret_cast<void**>(to.Put()));
}

Object<ID3DBlob> vertexCode, pixelCode;
void CompileShaders() {
    const auto compile = SystemExport<decltype(&D3DCompile)>(L"d3dcompiler_47.dll", "D3DCompile");
    if (!compile)
        return;
    constexpr char source[] = R"(
Texture2D<float4> eye : register(t0);
Texture1D<float4> ramp : register(t1);
float4 vertex(uint id : SV_VertexID) : SV_POSITION {
    float2 corner=float2((id<<1)&2,id&2);
    return float4(corner*float2(2,-2)+float2(-1,1),0,1);
}
float4 pixel(float4 position : SV_POSITION) : SV_Target {
    int3 rgb=int3(eye.Load(int3(int2(position.xy),0)).rgb*255.0+0.5);
    return float4(ramp.Load(int2(rgb.r,0)).r,ramp.Load(int2(rgb.g,0)).g,ramp.Load(int2(rgb.b,0)).b,1);
})";
    if (SUCCEEDED(compile(source, sizeof source - 1, nullptr, nullptr, nullptr, "vertex", "vs_4_0", 0, 0,
                          vertexCode.Put(), nullptr)))
        compile(source, sizeof source - 1, nullptr, nullptr, nullptr, "pixel", "ps_4_0", 0, 0,
                pixelCode.Put(), nullptr);
}

struct Interop {
    using Gen = void(APIENTRY*)(GLsizei, GLuint*);
    using Delete = void(APIENTRY*)(GLsizei, const GLuint*);
    using Bind = void(APIENTRY*)(GLenum, GLuint);
    using Attach = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint);
    using Check = GLenum(APIENTRY*)(GLenum);
    using Blit = void(APIENTRY*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
    using Open = HANDLE(WINAPI*)(void*);
    using Close = BOOL(WINAPI*)(HANDLE);
    using Register = HANDLE(WINAPI*)(HANDLE, void*, GLuint, GLenum, GLenum);
    using Unregister = BOOL(WINAPI*)(HANDLE, HANDLE);
    using Lock = BOOL(WINAPI*)(HANDLE, GLint, HANDLE*);
    Gen genFbo = Wgl<Gen>("glGenFramebuffers"), genRbo = Wgl<Gen>("glGenRenderbuffers");
    Delete deleteFbo = Wgl<Delete>("glDeleteFramebuffers"), deleteRbo = Wgl<Delete>("glDeleteRenderbuffers");
    Bind bind = Wgl<Bind>("glBindFramebuffer");
    Attach attach = Wgl<Attach>("glFramebufferRenderbuffer");
    Check check = Wgl<Check>("glCheckFramebufferStatus");
    Blit blit = Wgl<Blit>("glBlitFramebuffer");
    Open open = Wgl<Open>("wglDXOpenDeviceNV");
    Close close = Wgl<Close>("wglDXCloseDeviceNV");
    Register reg = Wgl<Register>("wglDXRegisterObjectNV");
    Unregister unreg = Wgl<Unregister>("wglDXUnregisterObjectNV");
    Lock lock = Wgl<Lock>("wglDXLockObjectsNV"), unlock = Wgl<Lock>("wglDXUnlockObjectsNV");
    bool Valid() const {
        return genFbo && genRbo && deleteFbo && deleteRbo && bind && attach && check && blit && open &&
               close && reg && unreg && lock && unlock;
    }
};

struct Texture {
    Object<ID3D11Texture2D> local, output;
    Object<ID3D11ShaderResourceView> input;
    Object<ID3D11RenderTargetView> target;
    Object<ID3D11Fence> done;
    Handle imageHandle, doneHandle;
    std::uint64_t value = 0;
};
struct Generation {
    HGLRC owner = wglGetCurrentContext();
    Interop gl;
    HANDLE interop = nullptr, objects[SlotCount]{};
    GLuint fbo[SlotCount]{}, rbo[SlotCount]{};
    bool attached[SlotCount]{};
    Object<ID3D11Device> device;
    Object<ID3D11DeviceContext4> context;
    Object<ID3D11Fence> ready;
    Handle readyHandle;
    Texture images[SlotCount];
    Object<ID3D11VertexShader> vertex;
    Object<ID3D11PixelShader> pixel;
    Object<ID3D11Texture1D> ramp;
    Object<ID3D11ShaderResourceView> rampView;
    std::array<std::uint32_t, 256> uploadedRamp{};
    std::uint64_t next = 0;
    unsigned width = 0, height = 0;
    LUID adapter{};
    const char* failure = "opengl_gpu_extensions_unavailable";

    ~Generation() {
        if (!interop || owner != wglGetCurrentContext())
            return;
        for (auto object : objects)
            if (object)
                gl.unreg(interop, object);
        gl.deleteFbo(SlotCount, fbo);
        gl.deleteRbo(SlotCount, rbo);
        gl.close(interop);
    }

    bool CreateShader() {
        if (!vertexCode.p || !pixelCode.p ||
            FAILED(device->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(),
                                              nullptr, vertex.Put())) ||
            FAILED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(),
                                             nullptr, pixel.Put())))
            return false;
        D3D11_TEXTURE1D_DESC description{};
        description.Width = 256;
        description.MipLevels = description.ArraySize = 1;
        description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(device->CreateTexture1D(&description, nullptr, ramp.Put())) &&
               SUCCEEDED(device->CreateShaderResourceView(ramp.p, nullptr, rampView.Put()));
    }

    bool CreateResources(const LUID& expected, unsigned w, unsigned h) {
        static const auto makeFactory =
            SystemExport<decltype(&CreateDXGIFactory1)>(L"dxgi.dll", "CreateDXGIFactory1");
        static const auto create11 =
            SystemExport<decltype(&D3D11CreateDevice)>(L"d3d11.dll", "D3D11CreateDevice");
        static const auto create12 =
            SystemExport<decltype(&D3D12CreateDevice)>(L"d3d12.dll", "D3D12CreateDevice");
        if (!owner || !gl.Valid() || !makeFactory || !create11 || !create12)
            return false;
        auto extensions = Wgl<const char*(WINAPI*)(HDC)>("wglGetExtensionsStringARB");
        const char* list = extensions ? extensions(wglGetCurrentDC()) : nullptr;
        if (!list || !std::strstr(list, "WGL_NV_DX_interop2"))
            return false;
        failure = "opengl_gpu_adapter_unavailable";
        Object<IDXGIFactory1> factory;
        Object<IDXGIAdapter1> gpu;
        if (FAILED(makeFactory(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.Put()))))
            return false;
        bool found = false;
        for (unsigned i = 0; factory->EnumAdapters1(i, gpu.Put()) == S_OK; ++i) {
            DXGI_ADAPTER_DESC1 description{};
            if (SUCCEEDED(gpu->GetDesc1(&description)) && SameAdapter(description.AdapterLuid, expected)) {
                found = true;
                break;
            }
        }
        if (!found)
            return false;
        failure = "opengl_gpu_device_unavailable";
        Object<ID3D11DeviceContext> immediate;
        Object<ID3D11Device1> sharedAccess;
        Object<ID3D11Device5> fences;
        Object<ID3D12Device> allocator;
        if (FAILED(create11(gpu.p, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                            nullptr, 0, D3D11_SDK_VERSION, device.Put(), nullptr, immediate.Put())) ||
            FAILED(Query(device.p, sharedAccess)) || FAILED(Query(device.p, fences)) ||
            FAILED(Query(immediate.p, context)) ||
            FAILED(create12(gpu.p, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device),
                            reinterpret_cast<void**>(allocator.Put()))))
            return false;
        width = w;
        height = h;
        adapter = expected;
        const auto fence = [&](Object<ID3D11Fence>& value, Handle& handle) {
            return SUCCEEDED(fences->CreateFence(0, D3D11_FENCE_FLAG_SHARED, __uuidof(ID3D11Fence),
                                                 reinterpret_cast<void**>(value.Put()))) &&
                   SUCCEEDED(value->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &handle.p));
        };
        failure = "opengl_gpu_fence_unavailable";
        if (!fence(ready, readyHandle))
            return false;
        failure = "opengl_gpu_shader_unavailable";
        if (!CreateShader())
            return false;
        failure = "opengl_gpu_interop_device_rejected";
        interop = gl.open(device.p);
        if (!interop)
            return false;
        gl.genFbo(SlotCount, fbo);
        gl.genRbo(SlotCount, rbo);
        D3D11_TEXTURE2D_DESC local{};
        local.Width = w;
        local.Height = h;
        local.MipLevels = local.ArraySize = local.SampleDesc.Count = 1;
        local.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        local.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        D3D12_RESOURCE_DESC output{};
        output.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        output.Width = w;
        output.Height = h;
        output.DepthOrArraySize = output.MipLevels = output.SampleDesc.Count = 1;
        output.Format = local.Format;
        output.Flags =
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        for (unsigned index = 0; index < SlotCount; ++index) {
            auto& image = images[index];
            Object<ID3D12Resource> resource;
            failure = "opengl_gpu_shared_texture_unavailable";
            if (FAILED(device->CreateTexture2D(&local, nullptr, image.local.Put())) ||
                FAILED(device->CreateShaderResourceView(image.local.p, nullptr, image.input.Put())) ||
                FAILED(allocator->CreateCommittedResource(
                    &heap, D3D12_HEAP_FLAG_SHARED, &output, D3D12_RESOURCE_STATE_COMMON, nullptr,
                    __uuidof(ID3D12Resource), reinterpret_cast<void**>(resource.Put()))) ||
                FAILED(allocator->CreateSharedHandle(resource.p, nullptr, GENERIC_ALL, nullptr,
                                                     &image.imageHandle.p)) ||
                FAILED(sharedAccess->OpenSharedResource1(image.imageHandle.p, __uuidof(ID3D11Texture2D),
                                                         reinterpret_cast<void**>(image.output.Put()))) ||
                FAILED(device->CreateRenderTargetView(image.output.p, nullptr, image.target.Put())) ||
                !fence(image.done, image.doneHandle))
                return false;
            failure = "opengl_gpu_texture_registration_failed";
            objects[index] = gl.reg(interop, image.local.p, rbo[index], Renderbuffer, 0x0002);
            if (!objects[index])
                return false;
        }
        return true;
    }

    void CopyWithGamma(unsigned index, const std::uint32_t* rgba) {
        if (std::memcmp(uploadedRamp.data(), rgba, sizeof uploadedRamp)) {
            std::memcpy(uploadedRamp.data(), rgba, sizeof uploadedRamp);
            context->UpdateSubresource(ramp.p, 0, nullptr, rgba, sizeof uploadedRamp, 0);
        }
        const D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
        context->RSSetViewports(1, &viewport);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex.p, nullptr, 0);
        context->PSSetShader(pixel.p, nullptr, 0);
        for (unsigned eye = 0; eye < 2; ++eye) {
            auto& image = images[index + 2 * eye];
            ID3D11ShaderResourceView* inputs[]{image.input.p, rampView.p};
            context->PSSetShaderResources(0, 2, inputs);
            context->OMSetRenderTargets(1, &image.target.p, nullptr);
            context->Draw(3, 0);
        }
        ID3D11ShaderResourceView* clear[2]{};
        context->PSSetShaderResources(0, 2, clear);
        context->OMSetRenderTargets(0, nullptr, nullptr);
    }

    bool CopyPair(const unsigned (&source)[2], unsigned index, const std::uint32_t* rgba) {
        HANDLE locks[]{objects[index], objects[index + 2]};
        if (!gl.lock(interop, 2, locks))
            return false;
        GLint previousRead = 0, previousDraw = 0;
        glGetIntegerv(0x8caa, &previousRead);
        glGetIntegerv(0x8ca6, &previousDraw);
        const bool scissor = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
        if (scissor)
            glDisable(GL_SCISSOR_TEST);
        bool complete = true;
        for (unsigned eye = 0; eye < 2; ++eye) {
            const auto slot = index + 2 * eye;
            gl.bind(ReadFramebuffer, source[eye]);
            if (!source[eye])
                glReadBuffer(GL_BACK);
            gl.bind(DrawFramebuffer, fbo[slot]);
            if (!attached[slot]) {
                glDrawBuffer(Color);
                gl.attach(DrawFramebuffer, Color, Renderbuffer, rbo[slot]);
                if (gl.check(DrawFramebuffer) != 0x8cd5) {
                    complete = false;
                    break;
                }
                attached[slot] = true;
            }
            // GL's source rows are bottom-up. The shared D3D texture is
            // top-down and needs no transform on the host.
            gl.blit(0, 0, width, height, 0, height, width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        gl.bind(ReadFramebuffer, previousRead);
        gl.bind(DrawFramebuffer, previousDraw);
        if (scissor)
            glEnable(GL_SCISSOR_TEST);
        if (!gl.unlock(interop, 2, locks) || !complete)
            return false;

        static constexpr auto neutral = []() {
            std::array<std::uint32_t, 256> values{};
            for (unsigned i = 0; i < values.size(); ++i)
                values[i] = 0xff000000u | i * 0x010101u;
            return values;
        }();
        if (std::memcmp(neutral.data(), rgba, sizeof neutral) == 0) {
            // The GL blit already flipped the rows. The host supplies opaque
            // alpha, so an identity gamma ramp only needs a GPU texture copy.
            context->CopyResource(images[index].output.p, images[index].local.p);
            context->CopyResource(images[index + 2].output.p, images[index + 2].local.p);
        } else
            CopyWithGamma(index, rgba);
        if (FAILED(context->Signal(ready.p, ++next)))
            return false;
        context->Flush();
        return true;
    }
};

Handle mapping;
Shared* shared = nullptr;
std::unique_ptr<Generation> active;
std::array<std::unique_ptr<Generation>, 2> previousContexts;
DWORD host = 0;
HGLRC rejected = nullptr;
unsigned rejectedWidth = 0, rejectedHeight = 0, generation = 0;
DWORD busyAt = 0, lastBusy = 0;
std::atomic<std::uint64_t> pairs{0}, busy{0}, failures{0};
std::atomic<const char*> reason{"disabled"};

void WriteHeader(const Generation* value) {
    InterlockedExchange(&shared->acceptedGeneration, 0);
    InterlockedIncrement(&shared->headerSequence);
    shared->generation = value ? generation : 0;
    if (value) {
        shared->width = value->width;
        shared->height = value->height;
        shared->format = DXGI_FORMAT_B8G8R8A8_UNORM;
        shared->backend = Backend::OpenGL;
        shared->adapter = value->adapter;
        shared->readyHandle = reinterpret_cast<std::uintptr_t>(value->readyHandle.p);
        for (unsigned i = 0; i < SlotCount; ++i) {
            shared->textureHandle[i] = reinterpret_cast<std::uintptr_t>(value->images[i].imageHandle.p);
            shared->doneHandle[i] = reinterpret_cast<std::uintptr_t>(value->images[i].doneHandle.p);
            auto& slot = shared->slots[i];
            InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&slot.state), std::uint64_t(generation)
                                                                                       << 32);
        }
    }
    InterlockedIncrement(&shared->headerSequence);
}
bool Retire() {
    WriteHeader(nullptr);
    if (!active)
        return true;
    if (active->owner == wglGetCurrentContext()) {
        active.reset();
        return true;
    }
    // Never unregister names in a different GL context. Bound the number of
    // contexts retained if the game repeatedly recreates its renderer.
    for (auto& old : previousContexts)
        if (!old) {
            old = std::move(active);
            return true;
        }
    return false;
}
void Reject(HGLRC current, unsigned width, unsigned height, const char* why) {
    rejected = current;
    rejectedWidth = width;
    rejectedHeight = height;
    reason = why;
    ++failures;
}
bool Claim(unsigned index, LONG (&previous)[2]) {
    const auto completed = active->ready->GetCompletedValue();
    if (completed == UINT64_MAX)
        return false;
    for (unsigned eye = 0; eye < 2; ++eye) {
        const auto i = index + 2 * eye;
        auto& image = active->images[i];
        const auto state = Atomic(shared->slots[i].state);
        if ((state != Free && state != Ready) || completed < image.value ||
            (state == Free && image.done->GetCompletedValue() < image.value))
            return false;
        previous[eye] = state;
    }
    auto& left = shared->slots[index];
    auto& right = shared->slots[index + 2];
    if (InterlockedCompareExchange(&left.state, Writing, previous[0]) != previous[0])
        return false;
    if (InterlockedCompareExchange(&right.state, Writing, previous[1]) == previous[1])
        return true;
    InterlockedExchange(&left.state, previous[0]);
    return false;
}
} // namespace

bool Configure() {
    if (shared)
        return true;
    CompileShaders();
    wchar_t name[100];
    Name(name, std::size(name), GetCurrentProcessId());
    mapping.p = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name);
    if (!mapping.p || GetLastError() == ERROR_ALREADY_EXISTS) {
        mapping.Reset();
        return false;
    }
    shared = static_cast<Shared*>(MapViewOfFile(mapping.p, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    if (!shared) {
        mapping.Reset();
        return false;
    }
    std::memset(shared, 0, sizeof(Shared));
    shared->version = Version;
    shared->bytes = sizeof(Shared);
    shared->gamePid = GetCurrentProcessId();
    MemoryBarrier();
    shared->magic = Magic;
    reason = "waiting_for_gpu_consumer";
    return true;
}
void CpuPublished(unsigned mask) {
    if (shared)
        for (unsigned eye = 0; eye < 2; ++eye)
            if (mask & (1u << eye))
                InterlockedIncrement(&shared->cpuEpoch[eye]);
}
Result Publish(const unsigned (&framebuffers)[2], const VRIPC::EyeMetadata (&eyes)[2],
               const std::uint32_t* rgba) {
    const auto now = GetTickCount();
    const DWORD consumer = shared ? DWORD(Atomic(shared->consumerPid)) : 0;
    if (!consumer || now - DWORD(Atomic(shared->consumerTick)) > 1000 || !Atomic(shared->consumerEnabled) ||
        Atomic(shared->cpuRequested))
        return Result::Fallback;
    const auto width = eyes[0].width, height = eyes[0].height;
    const auto current = wglGetCurrentContext();
    std::size_t bytes = 0;
    if (!current || !rgba || !StereoPair::Matches(eyes[0], eyes[1], VRIPC::kSceneFrame) ||
        !VRIPC::ImageBytes(width, height, eyes[0].stride, bytes))
        return Result::Fallback;
    const auto adapter = shared->consumerAdapter;
    if (host != consumer ||
        (active && (active->owner != current || active->width != width || active->height != height ||
                    !SameAdapter(active->adapter, adapter)))) {
        if (!Retire())
            return Result::Fallback;
        host = consumer;
        rejected = nullptr;
        busyAt = lastBusy = 0;
    }
    if (rejected == current && rejectedWidth == width && rejectedHeight == height)
        return Result::Fallback;
    if (!active) {
        auto next = std::unique_ptr<Generation>(new (std::nothrow) Generation);
        if (!next || !next->CreateResources(adapter, width, height)) {
            Reject(current, width, height, next ? next->failure : "opengl_gpu_allocation_failed");
            return Result::Fallback;
        }
        active = std::move(next);
        if (!++generation)
            ++generation;
        WriteHeader(active.get());
        reason = "waiting_for_gpu_generation_ack";
        return Result::Fallback;
    }
    if (Atomic(shared->acceptedGeneration) != LONG(generation))
        return Result::Fallback;
    LONG previous[2]{};
    const auto oldest = active->images[0].value <= active->images[1].value ? 0u : 1u;
    unsigned index = oldest;
    if (!Claim(index, previous)) {
        index = 1 - oldest;
        if (!Claim(index, previous)) {
            ++busy;
            if (!busyAt || now - lastBusy > 500)
                busyAt = now;
            lastBusy = now;
            if (now - busyAt < 2000)
                return Result::Busy;
            WriteHeader(nullptr);
            Reject(current, width, height, "opengl_gpu_ring_stalled");
            return Result::Fallback;
        }
    }
    busyAt = 0;
    if (!active->CopyPair(framebuffers, index, rgba)) {
        WriteHeader(nullptr);
        Reject(current, width, height, "opengl_gpu_copy_failed");
        return Result::Fallback;
    }
    for (unsigned eye = 0; eye < 2; ++eye) {
        const auto i = index + 2 * eye;
        auto& slot = shared->slots[i];
        slot.generation = generation;
        slot.eyeMask = 1u << eye;
        slot.metadata = eyes[eye];
        slot.transportEpoch = static_cast<unsigned>(Atomic(shared->cpuEpoch[eye]));
        slot.value = active->images[i].value = active->next;
    }
    MemoryBarrier();
    InterlockedExchange(&shared->slots[index].state, Ready);
    InterlockedExchange(&shared->slots[index + 2].state, Ready);
    ++pairs;
    reason = "gpu_shared_opengl";
    return Result::Published;
}
Stats Snapshot() {
    return {pairs.load(), busy.load(), failures.load(), reason.load()};
}
} // namespace GLGPUCapture
