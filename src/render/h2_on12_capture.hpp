#pragma once
#include "shared/vr_ipc.hpp"
struct IUnknown;
namespace D3D8GPU {
enum class Result { Fallback, Busy, Published };
struct Stats {
    bool enabled = false, deviceOn12 = false, deviceDxvk = false;
    std::uint64_t copies = 0, normalizedCopies = 0, busy = 0, failures = 0;
    std::uint32_t presentationInterval = 0, width = 0, height = 0;
    const char* reason = "disabled";
};
void Configure(bool enabled, bool dxvk = false);
Result Try(IUnknown* device, unsigned eye, VRIPC::EyeMetadata& metadata);
void CpuPublished(unsigned mask);
void Reset();
Stats Snapshot();
} // namespace D3D8GPU
