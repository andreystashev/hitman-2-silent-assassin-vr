// Dedicated measurement host, never shipped as a player compositor. Uses the
// production IPC readers and GPU copy, with fixed synthetic tracking and no HMD.
#define wmain H2PerformanceUnusedEntry
#include "host/hitman2_vr_host.cpp"
#undef wmain

namespace MissionPerformance {
float yaw = 0;
bool fire = false;
bool Dump(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture,
          const std::wstring& file) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    H2On12::Object<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, staging.Put())))
        return false;
    context->CopyResource(staging.p, texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging.p, 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
    FILE* out = _wfopen(file.c_str(), L"wb");
    bool ok = out != nullptr;
    if (out) {
        BITMAPFILEHEADER header{};
        BITMAPINFOHEADER info{};
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header) + sizeof(info);
        header.bfSize = header.bfOffBits + desc.Width * desc.Height * 4;
        info.biSize = sizeof(info);
        info.biWidth = desc.Width;
        info.biHeight = -static_cast<LONG>(desc.Height);
        info.biPlanes = 1;
        info.biBitCount = 32;
        ok = std::fwrite(&header, sizeof(header), 1, out) == 1 &&
             std::fwrite(&info, sizeof(info), 1, out) == 1;
        for (unsigned y = 0; ok && y < desc.Height; ++y)
            ok = std::fwrite(static_cast<unsigned char*>(mapped.pData) + y * mapped.RowPitch, desc.Width * 4,
                             1, out) == 1;
        ok = std::fclose(out) == 0 && ok;
    }
    context->Unmap(staging.p, 0);
    return ok;
}
void Tracking(VRIPC::SharedFrames& shared) {
    InterlockedIncrement(&shared.trackingSequence);
    shared.trackingOrientation[0] = shared.trackingOrientation[2] = 0;
    shared.trackingOrientation[1] = std::sin(yaw * .00872664626f);
    shared.trackingOrientation[3] = std::cos(yaw * .00872664626f);
    shared.trackingPosition[0] = shared.trackingPosition[2] = 0;
    shared.trackingPosition[1] = 1.7f;
    InterlockedExchange(&shared.trackingTick, static_cast<LONG>(GetTickCount()));
    InterlockedIncrement(&shared.trackingSequence);
    if (InterlockedExchange(&shared.recenterRequest, 0))
        InterlockedIncrement(&shared.recenterAck);
    InterlockedExchange(&shared.hostHeartbeatTick, static_cast<LONG>(GetTickCount()));
}
void Hands(Source& source) {
    if (!source.hands)
        return;
    Hands::TrackingFrame frame{};
    frame.present = frame.mounted = true;
    frame.tick = GetTickCount();
    const float orientation[] = {0, std::sin(yaw * .00872664626f), 0, std::cos(yaw * .00872664626f)};
    const auto pose = [&](Hands::Pose& p, float x, float y, float z) {
        Hands::RotationFromQuat(orientation, p.rotation);
        p.position[0] = x;
        p.position[1] = y;
        p.position[2] = z;
        p.orientationValid = p.positionValid = true;
        p.tick = frame.tick;
        p.sensorTime = GetTickCount64() * .001;
    };
    pose(frame.head, 0, 1.7f, 0);
    for (unsigned side = 0; side < 2; ++side) {
        pose(frame.hands[side].pose, side ? .22f : -.22f, 1.35f, -.45f);
        frame.hands[side].inputValid = true;
        frame.hands[side].trigger = side && fire ? 1.f : 0.f;
    }
    InterlockedExchange(&source.hands->connected, 1);
    HandsIPC::PublishFrame(source.hands, frame);
}
int Main(int argc, wchar_t** argv) {
    DWORD gamePid = 0;
    for (int i = 1; i + 1 < argc; ++i)
        if (!wcscmp(argv[i], L"--pid"))
            gamePid = wcstoul(argv[++i], nullptr, 10);
    if (!gamePid)
        return 2;
    Source source;
    if (!source.Open(gamePid, true))
        return 3;
    H2On12::Object<ID3D11Device> device;
    H2On12::Object<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 nullptr, 0, D3D11_SDK_VERSION, device.Put(), nullptr, context.Put())))
        return 4;
    for (unsigned eye = 0; eye < 2; ++eye) {
        source.shared->eyeOffset[eye][0] = eye ? .032f : -.032f;
        for (float& f : source.shared->eyeFov[eye])
            f = 1.f;
        source.shared->recommendedWidth[eye] = 1600;
        source.shared->recommendedHeight[eye] = 1200;
    }
    InterlockedExchange(&source.shared->hostVisible, 1);
    InterlockedExchange(&source.shared->hostHmdPresent, 1);
    Tracking(*source.shared);
    InterlockedExchange(&source.shared->hostReady, 1);
    wchar_t path[32768];
    GetModuleFileNameW(nullptr, path, 32768);
    std::wstring folder = path;
    folder.resize(folder.find_last_of(L"\\/") + 1);
    FILE* out = _wfopen((folder + L"host-frame-times.jsonl").c_str(), L"wb");
    if (!out)
        return 5;
    std::setvbuf(out, nullptr, _IOFBF, 128 * 1024);
    CapturedEye eyes[2];
    H2On12::Consumer on12Consumer;
    H2Wgc::Consumer wgcConsumer;
    H2On12::Object<ID3D11Texture2D> target[2];
    std::unique_ptr<H2On12::UploadTarget> upload[2];
    unsigned widths[2]{}, heights[2]{};
    DWORD lastFlush = GetTickCount(), lastCommand = 0;
    const auto start = GetTickCount();
    FramePollTimer pollTimer;
    int dumpSerial = 0, lastDump[2]{};
    bool suspendWgc = false;
    while (source.Running() && GetTickCount() - start < 30 * 60 * 1000) {
        Tracking(*source.shared);
        if (GetTickCount() - lastCommand > 100) {
            if (FILE* commands = _wfopen((folder + L"headless-command.txt").c_str(), L"r")) {
                int firing = 0, serial = 0, suspend = 0;
                float angle = 0;
                if (std::fscanf(commands, "%f %d %d %d", &angle, &firing, &serial, &suspend) >= 2 &&
                    std::isfinite(angle)) {
                    yaw = angle;
                    fire = firing != 0;
                    dumpSerial = serial;
                    suspendWgc = suspend != 0;
                }
                std::fclose(commands);
            }
            lastCommand = GetTickCount();
        }
        Hands(source);
        bool changed[2] = {};
        std::uint64_t readUs[2] = {};
        for (unsigned eye = 0; eye < 2; ++eye) {
            const auto startRead = FrameMetrics::Counter();
            changed[eye] = ReadEye(source.shared->eyes[eye], eyes[eye], start);
            readUs[eye] = FrameMetrics::Microseconds(startRead);
        }
        const auto startPair = FrameMetrics::Counter();
        if (ReadGPUPair(on12Consumer, eyes, start, source.pid, device.p, context.p) ||
            (!suspendWgc && ReadWGCPair(wgcConsumer, eyes, start, source.pid, device.p, context.p, true))) {
            changed[0] = changed[1] = true;
            const auto share = FrameMetrics::Microseconds(startPair) / 2;
            for (auto& time : readUs)
                time += share;
        }
        for (unsigned eye = 0; eye < 2; ++eye) {
            if (!changed[eye])
                continue;
            const auto startUpload = FrameMetrics::Counter();
            const auto& meta = eyes[eye].metadata;
            if (widths[eye] != meta.width || heights[eye] != meta.height) {
                D3D11_TEXTURE2D_DESC d{};
                d.Width = meta.width;
                d.Height = meta.height;
                d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
                d.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;
                d.BindFlags = D3D11_BIND_RENDER_TARGET;
                upload[eye].reset();
                if (FAILED(device->CreateTexture2D(&d, nullptr, target[eye].Put()))) {
                    std::fclose(out);
                    return 6;
                }
                widths[eye] = d.Width;
                heights[eye] = d.Height;
            }
            const auto& lease = eyes[eye].gpuLease;
            if (lease) {
                if (!upload[eye]) {
                    auto next = std::make_unique<H2On12::UploadTarget>();
                    if (!next->Create(device.p, target[eye].p)) {
                        std::fclose(out);
                        return 7;
                    }
                    upload[eye] = std::move(next);
                }
                if (!lease->Draw(upload[eye]->rtv.p, meta.width, meta.height) ||
                    (upload[eye]->intermediate.p &&
                     !H2On12::CopyTo(context.p, target[eye].p, upload[eye]->intermediate.p))) {
                    std::fclose(out);
                    return 7;
                }
            } else if (eyes[eye].wgcTransport) {
                if (!H2On12::CopyTo(context.p, target[eye].p, eyes[eye].gpuTexture.p)) {
                    std::fclose(out);
                    return 7;
                }
            } else
                context->UpdateSubresource(target[eye].p, 0, nullptr, eyes[eye].pixels.data(), meta.stride,
                                           0);
            std::fprintf(
                out,
                "{\"tick\":%lu,\"eye\":%u,\"frameId\":%llu,\"kind\":%u,\"width\":%u,\"height\":%u,\"direct\":"
                "%s,\"on12\":%s,\"dxvk\":%s,\"wgc\":%s,\"openGL\":%s,\"readAndUploadUs\":%llu}\n",
                GetTickCount(), eye, static_cast<unsigned long long>(meta.frameId), meta.poseValid,
                meta.width, meta.height, lease && !upload[eye]->intermediate.p ? "true" : "false",
                lease && eyes[eye].gpuBackend == H2On12::Backend::On12 ? "true" : "false",
                lease && eyes[eye].gpuBackend == H2On12::Backend::Dxvk ? "true" : "false",
                eyes[eye].wgcTransport ? "true" : "false",
                lease && eyes[eye].gpuBackend == H2On12::Backend::OpenGL ? "true" : "false",
                static_cast<unsigned long long>(readUs[eye] + FrameMetrics::Microseconds(startUpload)));
            InterlockedIncrement(&source.shared->hostSubmittedFrames);
            // Explicit one-shot diagnostic only. Never enabled during timings.
            if (dumpSerial && lastDump[eye] != dumpSerial && meta.poseValid == VRIPC::kSceneFrame) {
                Dump(device.p, context.p, target[eye].p,
                     folder + L"sample-eye-" + std::to_wstring(eye) + L".bmp");
                lastDump[eye] = dumpSerial;
            }
        }
        for (auto& eye : eyes)
            eye.gpuLease.reset();
        if (changed[0] || changed[1])
            context->Flush();
        if (GetTickCount() - lastFlush > 500) {
            std::fflush(out);
            lastFlush = GetTickCount();
        }
        pollTimer.Wait();
    }
    std::fclose(out);
    return 0;
}
} // namespace MissionPerformance
int wmain(int argc, wchar_t** argv) {
    return MissionPerformance::Main(argc, argv);
}
