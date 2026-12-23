#pragma once
#include <windows.h>
#include <cstdint>
#include <iterator>
#include "profile.hpp"

namespace H2RendererProfile {
enum class Build { Unknown, GogD3D, SteamD3D, GogOpenGL, SteamOpenGL };
inline constexpr const char* GogD3DSha256 =
    "94e9cb9ec5b61852848e383155e2c78cbf73a8965e0bbcbbdf90c4962d0b72b8";
inline constexpr const char* SteamD3DSha256 =
    "e9aff44931aa6c361fdcc49d1f5969d19777923c8f6c2c2e18e439bfd53c871d";
inline constexpr const char* GogOpenGLSha256 =
    "42b9fa076a22c53b6dbad592e7c4b035d672209a7df5f0dbfaf2b2c56447df4c";
inline constexpr const char* SteamOpenGLSha256 =
    "d81d5bc9802ca9252d0ca93d080179bdfc0a1058306eeb3524082837e9c65688";
inline Build FromHash(const char* hash) {
    if (!hash)
        return Build::Unknown;
    if (!std::strcmp(hash, GogD3DSha256))
        return Build::GogD3D;
    if (!std::strcmp(hash, SteamD3DSha256))
        return Build::SteamD3D;
    if (!std::strcmp(hash, GogOpenGLSha256))
        return Build::GogOpenGL;
    if (!std::strcmp(hash, SteamOpenGLSha256))
        return Build::SteamOpenGL;
    return Build::Unknown;
}
inline bool OpenGL(Build build) {
    return build == Build::GogOpenGL || build == Build::SteamOpenGL;
}
inline const char* Name(Build build) {
    switch (build) {
    case Build::GogD3D:
        return "GOG D3D";
    case Build::SteamD3D:
        return "Steam D3D";
    case Build::GogOpenGL:
        return "GOG OpenGL";
    case Build::SteamOpenGL:
        return "Steam OpenGL";
    default:
        return "Unknown";
    }
}
struct Address {
    std::uintptr_t gog, steam;
};
// These are the renderer addresses consumed by the native VR hooks, including
// their caller/return seams and read-only globals. The Steam D3D build has
// several independent code shifts; a uniform base adjustment is incorrect.
inline constexpr Address D3DAddresses[] = {
    {0x3490, 0x3380},   {0x3500, 0x33F0},   {0x3970, 0x3860},   {0x13720, 0x136F0}, {0x1BD7B, 0x1BD4B},
    {0x1BEA2, 0x1BE72}, {0x13820, 0x137F0}, {0x17ABB, 0x17A8B}, {0x1BB53, 0x1BB23}, {0x1BC1B, 0x1BBEB},
    {0xBE0C, 0xBD1C},   {0xBE2D, 0xBD3D},   {0x1E9C0, 0x1E990}, {0x1CC81, 0x1CC51}, {0x1F8F0, 0x1F8C0},
    {0x1FACE, 0x1FA9E}, {0x1FAA4, 0x1FA74}, {0x2ECD0, 0x2ECA0}, {0x2EDC6, 0x2ED96}, {0x42168, 0x42168},
    {0x42690, 0x42690}, {0x1E000, 0x1DFD0}, {0x1CA46, 0x1CA16}, {0x1E98F, 0x1E95F}, {0x1EFD2, 0x1EFA2},
    {0x1F6E1, 0x1F6B1}, {0x1CA1D, 0x1C9ED}, {0xAE32, 0xAD42},   {0xAE71, 0xAD81},   {0xAE6C, 0xAD7C},
    {0xB887, 0xB797},   {0xB88D, 0xB79D},   {0x15CF0, 0x15CC0}, {0xB7A1, 0xB6B1},   {0x8EBB, 0x8DCB},
    {0x135FC, 0x135CC}, {0x135B1, 0x13581}, {0x1EA80, 0x1EA50}, {0x17600, 0x175D0}, {0x12A60, 0x12A30},
    {0x15E20, 0x15DF0},
};
inline constexpr std::uintptr_t Rva(Build build, std::uintptr_t gogRva) {
    if (build == Build::Unknown)
        return 0;
    if (build != Build::SteamD3D)
        return gogRva;
    for (const auto& entry : D3DAddresses)
        if (entry.gog == gogRva)
            return entry.steam;
    return 0; // An unaudited Steam seam must not become an implicit hook target.
}
namespace Detail {
struct Identity {
    DWORD stamp = 0, size = 0;
    bool operator==(const Identity& other) const { return stamp == other.stamp && size == other.size; }
};
inline bool LoadedIdentity(HMODULE module, Identity& identity) {
    const auto base = reinterpret_cast<std::uintptr_t>(module);
    IMAGE_DOS_HEADER dos{};
    SIZE_T read = 0;
    if (!module || !ReadProcessMemory(GetCurrentProcess(), module, &dos, sizeof dos, &read) ||
        read != sizeof dos || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        dos.e_lfanew > 0x100000)
        return false;
    IMAGE_NT_HEADERS32 nt{};
    if (!ReadProcessMemory(GetCurrentProcess(),
                           reinterpret_cast<const void*>(base + static_cast<unsigned>(dos.e_lfanew)), &nt,
                           sizeof nt, &read) ||
        read != sizeof nt || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return false;
    identity = {nt.FileHeader.TimeDateStamp, nt.OptionalHeader.SizeOfImage};
    return true;
}
inline bool Matches(Build build, const Identity& identity) {
    switch (build) {
    case Build::GogD3D:
        return identity.stamp == 0x3DAC32AF && identity.size == 0x1D2000;
    case Build::SteamD3D:
        return identity.stamp == 0x3EF85A48 && identity.size == 0x1D2000;
    case Build::GogOpenGL:
        return identity.stamp == 0x3DAC32B3 && identity.size == 0x13F000;
    case Build::SteamOpenGL:
        return identity.stamp == 0x3EF85A4F && identity.size == 0x13F000;
    default:
        return false;
    }
}
} // namespace Detail
inline Build Identify(HMODULE module) {
    Detail::Identity identity;
    if (!Detail::LoadedIdentity(module, identity))
        return Build::Unknown;
    // Callers use the mapping while drawing, so hash each module once per
    // thread. A changed/reloaded PE identity invalidates that cache entry.
    struct Cache {
        HMODULE module = nullptr;
        Detail::Identity identity;
        Build build = Build::Unknown;
    };
    thread_local Cache cache[2];
    for (const auto& entry : cache)
        if (entry.module == module && entry.identity == identity)
            return entry.build;
    wchar_t path[32768]{};
    const DWORD length = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    char hash[65]{};
    Build build =
        length && length < std::size(path) && HashFile(path, hash) ? FromHash(hash) : Build::Unknown;
    if (!Detail::Matches(build, identity))
        build = Build::Unknown;
    cache[1] = cache[0];
    cache[0] = {module, identity, build};
    return build;
}
inline std::uintptr_t RendererRva(HMODULE module, std::uintptr_t gogRva) {
    return Rva(Identify(module), gogRva);
}
inline std::uintptr_t RendererRva(std::uintptr_t base, std::uintptr_t gogRva) {
    return RendererRva(reinterpret_cast<HMODULE>(base), gogRva);
}
} // namespace H2RendererProfile
