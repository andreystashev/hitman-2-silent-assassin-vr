#pragma once
#include "wgc_frame_ipc.hpp"

struct IDirect3DDevice8;

namespace H2Wgc {
struct ProducerStats {
    std::uint64_t submitted = 0, failed = 0, fallbacks = 0;
    bool active = false;
    Fault fault = Fault::Inactive;
    HRESULT result = S_OK;
    bool packed = false;
};
bool IsSystemD3D8();
enum class CaptureResult { Cpu, Gpu, Drop };
CaptureResult Capture(IDirect3DDevice8* device, unsigned eye, const VRIPC::EyeMetadata& metadata);
void Idle();
void Reset();
ProducerStats ProducerSnapshot();
} // namespace H2Wgc
