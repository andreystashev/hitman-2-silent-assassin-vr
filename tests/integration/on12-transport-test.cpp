// Real x86 D3D8 renderer -> production GPU producer -> x64 host reader.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cassert>
#include <cstdio>
#include <string>
#include "shared/vr_ipc.hpp"
#include "render/on12_frame_ipc.hpp"
struct Control {
    volatile LONG ready, stage, ack, failed, finish, eye;
};
void Name(wchar_t* out, DWORD pid) {
    swprintf(out, 100, L"Local\\Hitman2VR-On12-Fixture-%lu", pid);
}
DWORD Color(unsigned stage, unsigned area) {
    return 0x2b000000u | ((stage * 31 + area * 53) % 256 << 16) | ((stage * 17 + area * 41) % 256 << 8) |
           ((stage * 47 + area * 29) % 256);
}

#ifdef _WIN64
#define wmain UnusedProductionHostEntry
#include "host/hitman2_vr_host.cpp"
#undef wmain
void HostCPUTransition() {
    // GPU acceptance advances a host-local sequence independently of the CPU wire.
    // Equal numeric sequences must not hide the first CPU/menu fallback frame.
    auto* wire = static_cast<VRIPC::EyeFrame*>(
        VirtualAlloc(nullptr, sizeof(VRIPC::EyeFrame), MEM_RESERVE, PAGE_READWRITE));
    assert(wire);
    assert(VRIPC::CommitRange(wire, offsetof(VRIPC::EyeFrame, pixels) + 16 * 16 * 4));
    wire->metadata = {};
    auto& m = wire->metadata;
    m.width = m.height = 16;
    m.stride = 64;
    m.tick = GetTickCount();
    m.frameId = 20;
    m.poseValid = VRIPC::kUiFrame;
    std::memset(wire->pixels, 0x57, 16 * 16 * 4);
    InterlockedExchange(&wire->sequence, 2);
    CapturedEye eye;
    eye.sequence = 2;
    eye.on12Transport = true;
    assert(ReadEye(*wire, eye, 0) && !eye.on12Transport && eye.cpuSequence == 2 &&
           eye.metadata.frameId == 20 && eye.pixels[0] == 0x57);
    assert(!ReadEye(*wire, eye, 0));
    eye.on12Transport = true;
    eye.sequence = 4;
    InterlockedIncrement(&wire->sequence);
    m.frameId = 21;
    InterlockedIncrement(&wire->sequence);
    assert(ReadEye(*wire, eye, 0) && !eye.on12Transport && eye.metadata.frameId == 21);
    // Monoscopic GPU panel IDs use a different clock from scene pair IDs.
    eye.on12Transport = true;
    eye.metadata.poseValid = VRIPC::kUiFrame;
    eye.metadata.frameId = 1000000;
    InterlockedIncrement(&wire->sequence);
    m.poseValid = VRIPC::kSceneFrame;
    m.frameId = 22;
    m.tick = eye.metadata.tick + 1;
    m.headOrientation[3] = 1;
    for (float& f : m.fov)
        f = 1;
    InterlockedIncrement(&wire->sequence);
    assert(ReadEye(*wire, eye, 0) && !eye.on12Transport && eye.metadata.frameId == 22);
    VirtualFree(wire, 0, MEM_RELEASE);
}
int wmain(int argc, wchar_t** argv) {
    HostCPUTransition();
    {
        Renderer scope;
        scope.width = 3840;
        scope.height = 2160;
        scope.hmd.DefaultEyeFov[0] = {1.f, 1.f, 1.5f, 1.5f};
        scope.hmd.DefaultEyeFov[1] = scope.hmd.DefaultEyeFov[0];
        float aspect = 0;
        assert(scope.PrepareOpaqueMono(aspect) && aspect == 1.5f &&
               (scope.layer.Header.Flags & ovrLayerFlag_HeadLocked) &&
               scope.layer.ColorTexture[0] == scope.layer.ColorTexture[1] &&
               scope.layer.Viewport[0].Size.w == 3840 && scope.layer.Viewport[1].Size.h == 2160);
    }
    if (argc != 2)
        return 2;
    const DWORD pid = wcstoul(argv[1], nullptr, 10);
    wchar_t name[100];
    Name(name, pid);
    HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!mapping)
        return 3;
    auto* control = static_cast<Control*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Control)));
    assert(control);
    H2On12::Object<ID3D11Device> device;
    H2On12::Object<ID3D11DeviceContext> context;
    assert(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                       device.Put(), nullptr, context.Put())));
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, pid);
    assert(parent);
    H2On12::Consumer consumer;
    CapturedEye eyes[2];
    unsigned checked = 0;
    const DWORD begin = GetTickCount();
    InterlockedExchange(&control->ready, 1);
    while (!control->finish && WaitForSingleObject(parent, 0) == WAIT_TIMEOUT &&
           GetTickCount() - begin < 30000) {
        consumer.Poll(pid, device.p, context.p);
        const unsigned stage = static_cast<unsigned>(control->stage);
        if (stage == 7 && checked != 7 && consumer.shared) {
            consumer.RequestCPU("fixture_requests_cpu");
            checked = 7;
            InterlockedExchange(&control->ack, 7);
        }
        if (!stage || stage == 7 || stage == checked) {
            Sleep(1);
            continue;
        }
        const bool pair = stage == 9 || stage == 13;
        const bool panel = stage >= 10 && stage <= 12;
        if (pair) {
            consumer.direct = true;
            if (!ReadGPUPair(consumer, eyes, begin, pid, device.p, context.p)) {
                Sleep(1);
                continue;
            }
            const auto expected = stage == 9 ? 20u : 40u;
            if (eyes[0].metadata.frameId != expected || eyes[1].metadata.frameId != expected + 1) {
                for (auto& eye : eyes)
                    eye.gpuLease.reset();
                continue;
            }
        }
        const unsigned eye = panel ? 0 : stage & 1;
        if (panel) {
            if (!ReadGPUPanel(consumer, eyes, begin, pid, device.p, context.p)) {
                Sleep(1);
                continue;
            }
            if (eyes[0].metadata.frameId != 100 + stage) {
                eyes[0].gpuLease.reset();
                continue;
            }
            assert(eyes[0].gpuLease &&
                   eyes[0].metadata.poseValid == (stage == 12 ? VRIPC::kScopeFrame : VRIPC::kUiFrame));
            if (stage == 11) {
                assert(eyes[0].metadata.width == 960 && eyes[0].metadata.height == 720 &&
                       eyes[0].cropX == 160 && eyes[0].cropY == 120);
            } else
                assert(!eyes[0].cropX && !eyes[0].cropY);
        }
        if (!pair && !panel) {
            if (!ReadEyeOn12(consumer, eyes[eye], eye, begin, pid, device.p, context.p)) {
                Sleep(1);
                continue;
            }
            if (eyes[eye].metadata.frameId != stage + 1)
                continue;
        }
        const unsigned first = pair ? 0 : eye, last = pair ? 1 : eye;
        for (unsigned side = first; side <= last; ++side) {
            auto& frame = eyes[side];
            const auto& meta = frame.metadata;
            const unsigned pattern = pair ? stage + side : stage;
            assert(frame.on12Transport && frame.pixels.empty() && frame.readScratch.empty());
            D3D11_TEXTURE2D_DESC desc{};
            (frame.gpuLease ? frame.gpuLease->texture.p : frame.gpuTexture.p)->GetDesc(&desc);
            const auto sourceWidth = desc.Width, sourceHeight = desc.Height;
            desc.Width = meta.width;
            desc.Height = meta.height;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.BindFlags = desc.MiscFlags = 0;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; // Read back the compositor target.
            H2On12::Object<ID3D11Texture2D> target, staging;
            auto targetDesc = desc;
            targetDesc.Usage = D3D11_USAGE_DEFAULT;
            targetDesc.CPUAccessFlags = 0;
            targetDesc.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;
            if (frame.gpuLease)
                targetDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
            assert(SUCCEEDED(device->CreateTexture2D(&targetDesc, nullptr, target.Put())));
            const auto fit =
                stage == 12 ? OpaqueMono::Fit(meta.width, meta.height, 1.f, float(meta.width) / meta.height)
                            : OpaqueMono::Rect{0, 0, meta.width, meta.height};
            if (frame.gpuLease) {
                H2On12::UploadTarget upload;
                assert(upload.Create(device.p, target.p) && !upload.intermediate.p);
                assert(frame.gpuLease->Draw(upload.rtv.p, meta.width, meta.height, frame.cropX, frame.cropY,
                                            fit));
            } else
                assert(H2On12::CopyTo(context.p, target.p, frame.gpuTexture.p));
            assert(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, staging.Put())));
            context->CopyResource(staging.p, target.p);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            assert(SUCCEEDED(context->Map(staging.p, 0, D3D11_MAP_READ, 0, &mapped)));
            for (unsigned y = 0; y < meta.height; ++y)
                for (unsigned x = 0; x < meta.width; ++x) {
                    const bool outside =
                        x < fit.x || y < fit.y || x >= fit.x + fit.width || y >= fit.y + fit.height;
                    const unsigned sx = outside ? 0 : frame.cropX + (x - fit.x) * meta.width / fit.width;
                    const unsigned sy = outside ? 0 : frame.cropY + (y - fit.y) * meta.height / fit.height;
                    const unsigned area =
                        sy < sourceHeight / 4 ? 1 : (sy >= sourceHeight / 2 && sx >= sourceWidth / 2 ? 2 : 0);
                    const auto expected = outside ? 0xff000000u : (Color(pattern, area) | 0xff000000u);
                    DWORD pixel = 0;
                    std::memcpy(&pixel,
                                static_cast<unsigned char*>(mapped.pData) + y * mapped.RowPitch + x * 4, 4);
                    if (pixel != expected) {
                        std::fprintf(stderr, "Pixel mismatch stage=%u xy=%u,%u actual=%08lx expected=%08lx\n",
                                     stage, x, y, pixel, expected);
                        InterlockedExchange(&control->failed, 1);
                        return 5;
                    }
                }
            context->Unmap(staging.p, 0);
            frame.gpuLease.reset();
        }
        checked = stage;
        InterlockedExchange(&control->ack, stage);
    }
    const bool ok = checked == 13 && !control->failed;
    UnmapViewOfFile(control);
    CloseHandle(mapping);
    CloseHandle(parent);
    return ok ? 0 : 6;
}
#else
#include <d3d8.h>
#include "MinHook.h"
#include "render/d3d8_capture.hpp"
#include "render/h2_on12_capture.hpp"
#include "render/d3d8_capture.cpp"
Control* control = nullptr;
bool CPU(const std::uint8_t*, bool, std::uint32_t, std::uint32_t, std::uint32_t, std::uint64_t, std::uint32_t,
         void*) {
    D3D8GPU::CpuPublished(3);
    return true;
}
bool GPU(IDirect3DDevice8* device, D3D8Timing::Sample&, void*) {
    const unsigned stage = static_cast<unsigned>(control->stage);
    if (!stage || stage == 7)
        return false;
    const bool panel = stage >= 10 && stage <= 12, pair = stage == 9 || stage == 13;
    const unsigned side = panel ? 0 : pair ? static_cast<unsigned>(control->eye) : (stage & 1);
    VRIPC::EyeMetadata meta{};
    meta.frameId = panel ? 100 + stage : pair ? (stage == 9 ? 20 : 40) + side : stage + 1;
    meta.tick = GetTickCount();
    meta.poseValid = stage == 11   ? VRIPC::kGpuStockMenuFrame
                     : stage == 12 ? VRIPC::kScopeFrame
                     : panel       ? VRIPC::kUiFrame
                                   : VRIPC::kSceneFrame;
    meta.headOrientation[3] = 1;
    for (float& f : meta.fov)
        f = 1;
    return D3D8GPU::Try(reinterpret_cast<IUnknown*>(device), side, meta) != D3D8GPU::Result::Fallback;
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4)
        return 2;
    const bool dxvk = argc == 4 && !std::wcscmp(argv[3], L"DXVK");
    if (dxvk) {
        const std::wstring path = argv[2];
        const auto separator = path.find_last_of(L"\\/");
        assert(separator != std::wstring::npos && SetDllDirectoryW(path.substr(0, separator).c_str()));
    }
    assert(MH_Initialize() == MH_OK);
    wchar_t name[100];
    Name(name, GetCurrentProcessId());
    HANDLE mapping =
        CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Control), name);
    assert(mapping);
    control = static_cast<Control*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Control)));
    assert(control);
    // Kill the fixture host on any producer failure, including assertions.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    assert(job);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    assert(SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit)));
    std::wstring line = L"\"" + std::wstring(argv[1]) + L"\" " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    assert(CreateProcessW(argv[1], line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr,
                          &startup, &child));
    assert(AssignProcessToJobObject(job, child.hProcess));
    ResumeThread(child.hThread);
    CloseHandle(child.hThread);
    D3D8GPU::Configure(true, dxvk);
    D3D8Capture::SetTransportCallbacks(GPU, D3D8GPU::Reset);
    assert(D3D8Capture::Install(CPU, nullptr, nullptr, nullptr, nullptr, argv[2]));
    D3D8Capture::SetEnabled(true);
    HMODULE renderer = LoadLibraryW(argv[2]);
    assert(renderer);
    assert(dxvk || GetProcAddress(renderer, "H2On12RendererVersion"));
    auto create = reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(renderer, "Direct3DCreate8"));
    assert(create);
    IDirect3D8* d3d = create(D3D_SDK_VERSION);
    assert(d3d);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"H2On12Fixture";
    assert(RegisterClassW(&wc));
    HWND window = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 32, 32, nullptr, nullptr,
                                wc.hInstance, nullptr);
    assert(window);
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE;
    parameters.hDeviceWindow = window;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.BackBufferWidth = 96;
    parameters.BackBufferHeight = 80;
    parameters.BackBufferFormat = D3DFMT_A8R8G8B8;
    IDirect3DDevice8* device = nullptr;
    assert(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                       &parameters, &device)));
    const auto draw = [&](unsigned stage) {
        assert(SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET, Color(stage, 0), 1, 0)));
        D3DRECT top{0, 0, static_cast<LONG>(parameters.BackBufferWidth),
                    static_cast<LONG>(parameters.BackBufferHeight / 4)};
        D3DRECT bottom{static_cast<LONG>(parameters.BackBufferWidth / 2),
                       static_cast<LONG>(parameters.BackBufferHeight / 2),
                       static_cast<LONG>(parameters.BackBufferWidth),
                       static_cast<LONG>(parameters.BackBufferHeight)};
        assert(SUCCEEDED(device->Clear(1, &top, D3DCLEAR_TARGET, Color(stage, 1), 1, 0)));
        assert(SUCCEEDED(device->Clear(1, &bottom, D3DCLEAR_TARGET, Color(stage, 2), 1, 0)));
        assert(SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr)));
    };
    for (unsigned stage : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u}) {
        if (stage == 3) {
            parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
            parameters.BackBufferWidth = 128;
            parameters.BackBufferHeight = 96;
            assert(SUCCEEDED(device->Reset(&parameters)));
        }
        if (stage == 5) {
            InterlockedExchange(&control->stage, 0);
            D3D8GPU::Configure(false);
            const auto before = D3D8Capture::Snapshot().captured;
            for (unsigned i = 0; i < 5; ++i)
                draw(0);
            assert(D3D8Capture::Snapshot().captured >= before + 5);
            D3D8GPU::Configure(true, dxvk);
        }
        InterlockedExchange(&control->stage, stage);
        const DWORD start = GetTickCount();
        if (stage == 7) {
            while (control->ack != 7 && GetTickCount() - start < 5000) {
                draw(7);
                Sleep(1);
            }
            assert(control->ack == 7);
            const auto before = D3D8Capture::Snapshot().captured;
            for (unsigned i = 0; i < 5; ++i)
                draw(7);
            assert(D3D8Capture::Snapshot().captured >= before + 5);
            parameters.BackBufferFormat = D3DFMT_A8R8G8B8;
            assert(SUCCEEDED(device->Reset(&parameters)));
            continue;
        }
        while (control->ack != static_cast<LONG>(stage) && !control->failed &&
               GetTickCount() - start < 5000) {
            draw(stage);
            Sleep(1);
        }
        assert(!control->failed && control->ack == static_cast<LONG>(stage));
    }
    const auto state = D3D8GPU::Snapshot();
    assert((dxvk ? state.deviceDxvk
                 : state.deviceOn12 && state.presentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE) &&
           state.copies >= 7 && !state.failures);
    const auto before = D3D8Capture::Snapshot().captured;
    for (unsigned i = 0; i < 8; ++i)
        draw(8);
    assert(D3D8Capture::Snapshot().captured == before); // No CPU capture after GPU acceptance.
    VRIPC::EyeMetadata unsupportedPanel{};
    unsupportedPanel.tick = GetTickCount();
    unsupportedPanel.frameId = 50;
    unsupportedPanel.poseValid = VRIPC::kUiFrame;
    assert(D3D8GPU::Try(reinterpret_cast<IUnknown*>(device), 0, unsupportedPanel) ==
           D3D8GPU::Result::Fallback);
    if (!dxvk) {
        parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
        assert(SUCCEEDED(device->Reset(&parameters)));
    }
    InterlockedExchange(&control->stage, 9);
    for (unsigned i = 0; i < 5; ++i) {
        draw(9);
        Sleep(1);
    }
    assert(control->ack == 8); // A new left eye alone must never advance the pair.
    const DWORD pairStart = GetTickCount();
    while (control->ack != 9 && !control->failed && GetTickCount() - pairStart < 5000) {
        InterlockedExchange(&control->eye, 0);
        draw(9);
        InterlockedExchange(&control->eye, 1);
        draw(10);
        Sleep(1);
    }
    assert(!control->failed && control->ack == 9);
    for (unsigned stage : {10u, 11u, 12u}) {
        if (stage == 11) {
            parameters.BackBufferWidth = 1280;
            parameters.BackBufferHeight = 960;
            assert(SUCCEEDED(device->Reset(&parameters)));
        }
        InterlockedExchange(&control->stage, stage);
        const DWORD start = GetTickCount();
        while (control->ack != static_cast<LONG>(stage) && !control->failed &&
               GetTickCount() - start < 5000) {
            draw(stage);
            Sleep(1);
        }
        assert(!control->failed && control->ack == static_cast<LONG>(stage));
        const auto beforePanel = D3D8Capture::Snapshot().captured;
        for (unsigned i = 0; i < 5; ++i)
            draw(stage);
        assert(D3D8Capture::Snapshot().captured == beforePanel);
    }
    parameters.BackBufferWidth = 128;
    parameters.BackBufferHeight = 96;
    assert(SUCCEEDED(device->Reset(&parameters)));
    InterlockedExchange(&control->eye, 0);
    InterlockedExchange(&control->stage, 13);
    for (unsigned i = 0; i < 5; ++i) {
        draw(13);
        Sleep(1);
    }
    assert(control->ack == 12);
    const auto resume = GetTickCount();
    while (control->ack != 13 && !control->failed && GetTickCount() - resume < 5000) {
        InterlockedExchange(&control->eye, 0);
        draw(13);
        InterlockedExchange(&control->eye, 1);
        draw(14);
        Sleep(1);
    }
    assert(!control->failed && control->ack == 13);
    InterlockedExchange(&control->finish, 1);
    assert(WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0);
    DWORD code = 1;
    assert(GetExitCodeProcess(child.hProcess, &code) && code == 0);
    CloseHandle(child.hProcess);
    CloseHandle(job);
    D3D8Capture::SetEnabled(false);
    device->Release();
    d3d->Release();
    DestroyWindow(window);
    MH_Uninitialize();
    std::printf("%s x86 D3D8 -> x64 host: exact pixels, GPU panels and crop, complete stereo pair, direct "
                "GPU upload, resize/Reset and CPU fallback/recovery passed.\n",
                dxvk ? "DXVK" : "On12");
    UnmapViewOfFile(control);
    CloseHandle(mapping);
    return 0;
}
#endif
