#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "h2_renderer_backend.hpp"
#include "shared/h2_renderer_profile.hpp"
#include "shared/profile.hpp"
#include <cstring>
#include <iterator>

namespace H2RendererBackend {
namespace {
bool Matches(std::uintptr_t at, const unsigned char* expected, std::size_t count) {
    unsigned char bytes[32]{};
    SIZE_T read = 0;
    return count <= sizeof bytes &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), bytes, count, &read) &&
           read == count && !std::memcmp(bytes, expected, count);
}
} // namespace
bool VerifyOpenGL(HMODULE renderer) {
    if (!H2RendererProfile::OpenGL(H2RendererProfile::Identify(renderer)))
        return false;
    const auto base = reinterpret_cast<std::uintptr_t>(renderer);
    // The following absolute IAT address is relocatable, so compare only the prefix.
    const unsigned char projection[] = {0x68, 0x01, 0x17, 0, 0, 0xFF, 0x15};
    const unsigned char bones[] = {0x56, 0xE8, 0x5A, 0xF1, 0xFF, 0xFF, 0x84, 0xC0,
                                   0x75, 0x1C, 0x8B, 0x89, 0x64, 0x02, 0,    0};
    const unsigned char caller[] = {0x8B, 0xCB, 0xE8, 0xA8, 0x39, 0, 0, 0x8B, 0x56, 0x54};
    return Matches(base + OpenGL.projection, projection, sizeof projection) &&
           Matches(base + OpenGL.bones, bones, sizeof bones) &&
           Matches(base + OpenGL.bonesCaller, caller, sizeof caller);
}
} // namespace H2RendererBackend
