#pragma once
#include <windows.h>
#include <cstdint>

namespace H2RendererBackend {
// Common OpenGL hook RVAs in both verified builds, never process addresses.
struct Descriptor {
    const char* sha256;
    std::uintptr_t projection, bones, bonesCaller;
};
inline constexpr Descriptor OpenGL = {"42b9fa076a22c53b6dbad592e7c4b035d672209a7df5f0dbfaf2b2c56447df4c",
                                      0x3360, 0x1CBF0, 0x19241};
// Hashes the backing file and checks relocation-independent loaded code bytes.
bool VerifyOpenGL(HMODULE renderer);
} // namespace H2RendererBackend
