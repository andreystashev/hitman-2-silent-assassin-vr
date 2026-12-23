#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <cstdint>
#include <cstring>

// The Wine export is an internal ABI. Accept only the two binaries inspected
// and exercised by the isolated fixture, with the matching live IAT target and
// relocation-free function prologue. Other Wine versions retain normal D3D8.
namespace D3D8WinePresent {
inline constexpr std::array<std::uint8_t, 32> kD3D8Hash = {
    0xe2, 0xd6, 0xb2, 0xac, 0xc9, 0x48, 0xf7, 0x7c, 0x93, 0x14, 0x45, 0xe7, 0x34, 0xdd, 0xff, 0x8f,
    0x58, 0xed, 0x2e, 0x5d, 0x26, 0xe1, 0x92, 0x80, 0x8c, 0x43, 0x82, 0x1f, 0x61, 0x4d, 0x45, 0xea};
inline constexpr std::array<std::uint8_t, 32> kWineHash = {
    0xe1, 0x86, 0x1d, 0xf7, 0x85, 0x9f, 0x9c, 0x20, 0x68, 0xfd, 0x26, 0x45, 0x3c, 0x3d, 0x4c, 0x3f,
    0x1c, 0x89, 0x16, 0xe0, 0x5f, 0x63, 0xc3, 0x09, 0xfe, 0xa5, 0x4c, 0xda, 0x85, 0x52, 0xf5, 0x78};
inline constexpr std::uint8_t kPrologue[] = {0x8d, 0x4c, 0x24, 0x04, 0x83, 0xe4, 0xf0, 0xff, 0x71, 0xfc, 0x89,
                                             0xc8, 0x55, 0x89, 0xe5, 0x57, 0x56, 0x53, 0x51, 0x83, 0xec, 0x68,
                                             0x8b, 0x51, 0x0c, 0x8b, 0x39, 0x8b, 0x71, 0x04, 0x8b, 0x59};

inline bool MatchesFile(HMODULE module, std::uint64_t expectedSize,
                        const std::array<std::uint8_t, 32>& expected) {
    wchar_t path[32768]{};
    const DWORD length = GetModuleFileNameW(module, path, 32768);
    if (!length || length >= 32768)
        return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && static_cast<std::uint64_t>(size.QuadPart) == expectedSize;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (ok)
        ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (ok)
        ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    std::array<std::uint8_t, 16384> bytes{};
    DWORD count = 0;
    std::uint64_t total = 0;
    while (ok) {
        if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr)) {
            ok = false;
            break;
        }
        if (!count)
            break;
        total += count;
        ok = BCryptHashData(hash, bytes.data(), count, 0) >= 0;
    }
    std::array<std::uint8_t, 32> actual{};
    if (ok)
        ok = total == expectedSize &&
             BCryptFinishHash(hash, actual.data(), static_cast<ULONG>(actual.size()), 0) >= 0 &&
             actual == expected;
    if (hash)
        BCryptDestroyHash(hash);
    if (algorithm)
        BCryptCloseAlgorithmProvider(algorithm, 0);
    CloseHandle(file);
    return ok;
}

inline const IMAGE_NT_HEADERS32* Image(HMODULE module) {
    if (!module)
        return nullptr;
    const auto* base = reinterpret_cast<const std::uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < static_cast<LONG>(sizeof(*dos)) ||
        dos->e_lfanew > 65536)
        return nullptr;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return nullptr;
    return nt;
}

inline void* ImportedPresent(HMODULE module) {
    const auto* nt = Image(module);
    if (!nt)
        return nullptr;
    const auto* base = reinterpret_cast<const std::uint8_t*>(module);
    const auto size = nt->OptionalHeader.SizeOfImage;
    const auto inside = [&](std::uint32_t offset, std::size_t bytes) {
        return offset < size && bytes <= size - offset;
    };
    const auto string = [&](std::uint32_t offset) -> const char* {
        return inside(offset, 1) && std::memchr(base + offset, 0, size - offset)
                   ? reinterpret_cast<const char*>(base + offset)
                   : nullptr;
    };
    const auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!inside(dir.VirtualAddress, dir.Size))
        return nullptr;
    for (std::size_t i = 0; i + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= dir.Size;
         i += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
        const auto* import = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress + i);
        if (!import->Name)
            break;
        const auto* name = string(import->Name);
        if (!name || _stricmp(name, "wined3d.dll"))
            continue;
        if (!import->OriginalFirstThunk)
            return nullptr;
        for (std::uint32_t j = 0;; j += sizeof(IMAGE_THUNK_DATA32)) {
            if (j > size || !inside(import->OriginalFirstThunk, j + sizeof(IMAGE_THUNK_DATA32)) ||
                !inside(import->FirstThunk, j + sizeof(IMAGE_THUNK_DATA32)))
                return nullptr;
            const auto value =
                reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + import->OriginalFirstThunk + j)
                    ->u1.AddressOfData;
            if (!value)
                break;
            if (IMAGE_SNAP_BY_ORDINAL32(value) || value > size - sizeof(WORD))
                continue;
            const auto* symbol = string(value + sizeof(WORD));
            if (symbol && !std::strcmp(symbol, "wined3d_swapchain_present"))
                return reinterpret_cast<void*>(
                    reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + import->FirstThunk + j)->u1.Function);
        }
    }
    return nullptr;
}

inline void* VerifiedTarget(HMODULE d3d8) {
    void* imported = ImportedPresent(d3d8);
    if (!imported)
        return nullptr;
    HMODULE wine = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<const wchar_t*>(imported), &wine))
        return nullptr;
    const auto* image = Image(wine);
    if (!image || image->OptionalHeader.SizeOfImage != 0x2d0000 ||
        imported != reinterpret_cast<const std::uint8_t*>(wine) + 0xf6d10 ||
        imported != reinterpret_cast<void*>(GetProcAddress(wine, "wined3d_swapchain_present")) ||
        std::memcmp(imported, kPrologue, sizeof(kPrologue)))
        return nullptr;
    if (!MatchesFile(d3d8, 289136, kD3D8Hash) || !MatchesFile(wine, 3239497, kWineHash))
        return nullptr;
    return imported;
}
} // namespace D3D8WinePresent
