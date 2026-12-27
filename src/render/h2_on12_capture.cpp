#define WIN32_LEAN_AND_MEAN
#include "h2_on12_capture.hpp"
#include "on12_frame_producer.hpp"
#include <atomic>

namespace {
H2On12::Producer producer;
SRWLOCK gate = SRWLOCK_INIT;
std::atomic<bool> enabled{false};
bool deviceOn12 = false, deviceDxvk = false;
std::uint32_t presentationInterval = 0;
IUnknown* knownSource = nullptr;
H2On12::Object<IDirect3DDevice9> knownDevice;

template <class T> bool Read(const void* address, T& value) {
    SIZE_T bytes = 0;
    return ReadProcessMemory(GetCurrentProcess(), address, &value, sizeof(value), &bytes) &&
           bytes == sizeof(value);
}
bool DxvkDevice(IUnknown* source, IDirect3DDevice9** out) {
    // The pinned DXVK 3.1.1 x86 D3D8 wrapper exposes D3D9 inside its
    // GetCreationParameters forwarding thunk, but does not forward QI.
    // Verify that thunk and the D3D9 vtable's owning module before use.
    const auto d3d8 = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"d3d8.dll"));
    const std::uintptr_t* table = nullptr;
    std::uintptr_t method = 0;
    constexpr unsigned char signature[] = {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x40, 0x0C, 0x8B,
                                           0x10, 0x89, 0x44, 0x24, 0x04, 0xFF, 0x62, 0x24};
    unsigned char code[sizeof(signature)]{};
    if (!d3d8 || !Read(source, table) || !table || !Read(table + 9, method) || method != d3d8 + 0x1630 ||
        !Read(reinterpret_cast<const void*>(method), code) || std::memcmp(code, signature, sizeof(code)))
        return false;
    IUnknown* inner = nullptr;
    return Read(reinterpret_cast<const char*>(source) + 0x0C, inner) && inner &&
           SUCCEEDED(H2Dxvk::QueryDevice(inner, __uuidof(IDirect3DDevice9), reinterpret_cast<void**>(out)));
}
} // namespace
namespace D3D8GPU {
void Configure(bool value, bool dxvk) {
    producer.dxvkEnabled = dxvk;
    if (value && !producer.Open(GetCurrentProcessId()))
        value = false;
    enabled = value;
}
void CpuPublished(unsigned mask) {
    if (!enabled || !producer.shared)
        return;
    for (unsigned eye = 0; eye < 2; ++eye)
        if (mask & (1u << eye))
            InterlockedIncrement(&producer.shared->cpuEpoch[eye]);
}
void Reset() {
    AcquireSRWLockExclusive(&gate);
    producer.BeforeReset();
    knownSource = nullptr;
    knownDevice.Reset();
    deviceOn12 = deviceDxvk = false;
    presentationInterval = 0;
    ReleaseSRWLockExclusive(&gate);
}
Result Try(IUnknown* source, unsigned eye, VRIPC::EyeMetadata& metadata) {
    if (!enabled || !source || eye > 1)
        return Result::Fallback;
    if (H2On12::PanelKind(metadata.poseValid) &&
        (eye != 0 || !producer.shared || !H2On12::Atomic(producer.shared->consumerPid) ||
         H2On12::Atomic(producer.shared->consumerPanelPid) != H2On12::Atomic(producer.shared->consumerPid)))
        return Result::Fallback;
    AcquireSRWLockExclusive(&gate);
    const auto run = [&]() {
        if (knownSource != source) {
            knownSource = source;
            const bool standard = SUCCEEDED(source->QueryInterface(
                __uuidof(IDirect3DDevice9), reinterpret_cast<void**>(knownDevice.Put())));
            deviceDxvk = !standard && producer.dxvkEnabled && DxvkDevice(source, knownDevice.Put());
            H2On12::Object<Device9On12> bridge;
            deviceOn12 =
                standard &&
                SUCCEEDED(knownDevice->QueryInterface(iid9on12, reinterpret_cast<void**>(bridge.Put())));
            if (knownDevice.p) {
                H2On12::Object<IDirect3DSwapChain9> swap;
                D3DPRESENT_PARAMETERS parameters{};
                if (SUCCEEDED(knownDevice->GetSwapChain(0, swap.Put())) &&
                    SUCCEEDED(swap->GetPresentParameters(&parameters)))
                    presentationInterval = parameters.PresentationInterval;
            }
        }
        if (!deviceOn12 && !deviceDxvk) {
            producer.reason =
                producer.dxvkEnabled ? "source_has_no_verified_dxvk_d3d9_bridge" : "source_is_not_d3d9on12";
            return Result::Fallback;
        }
        H2On12::Object<IDirect3DSurface9> back;
        D3DSURFACE_DESC desc{};
        if (FAILED(knownDevice->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, back.Put())) ||
            FAILED(back->GetDesc(&desc))) {
            producer.reason = "backbuffer_unavailable";
            return Result::Fallback;
        }
        metadata.width = desc.Width;
        metadata.height = desc.Height;
        metadata.stride = desc.Width * 4;
        const auto epoch = H2On12::Atomic(producer.shared->cpuEpoch[eye]);
        unsigned slot = 0;
        const auto result = producer.Try(knownDevice.p, back.p, 1u << eye, metadata,
                                         static_cast<unsigned>(epoch), slot, &desc);
        return result == H2On12::PublishResult::Published ? Result::Published
               : result == H2On12::PublishResult::Busy    ? Result::Busy
                                                          : Result::Fallback;
    };
    const auto result = run();
    ReleaseSRWLockExclusive(&gate);
    return result;
}
Stats Snapshot() {
    AcquireSRWLockShared(&gate);
    Stats result{enabled.load(),
                 deviceOn12,
                 deviceDxvk,
                 producer.copies,
                 producer.normalizedCopies,
                 producer.busy,
                 producer.failures,
                 presentationInterval,
                 producer.active ? producer.active->width : 0,
                 producer.active ? producer.active->height : 0,
                 producer.reason};
    ReleaseSRWLockShared(&gate);
    return result;
}
} // namespace D3D8GPU
