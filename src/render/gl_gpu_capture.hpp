#pragma once
#include "gl_capture.hpp"

namespace GLGPUCapture {
struct Stats {
    std::uint64_t pairs = 0, busy = 0, failures = 0;
    const char* reason = "disabled";
};
bool Configure();
void CpuPublished(unsigned eyeMask);
OpenGLCapture::GPUResult Publish(const unsigned (&framebuffers)[2], const VRIPC::EyeMetadata (&eyes)[2],
                                 const std::uint32_t* rgbaRamp);
Stats Snapshot();
} // namespace GLGPUCapture
