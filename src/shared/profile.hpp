#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <cstdio>
#include <cstring>
// Exact on-disk identities. Runtime hook signatures are checked separately.
constexpr const char* kSteamSha256 = "f85765f1b36734165fc22122050ca39ca1b8873f9b2d430b50a8271cde5d5136";
constexpr const char* kSupportedSha256 = "d885070dca88972a31e0c3eea298ae5c51a6e597350832a7dca2d1b2bbd1a621";
inline bool IsSupportedExeHash(const char* hash) {
    return hash && (!std::strcmp(hash, kSteamSha256) || !std::strcmp(hash, kSupportedSha256));
}
inline const char* SupportedExeBuildName(const char* hash) {
    if (hash && !std::strcmp(hash, kSteamSha256))
        return "Steam";
    if (hash && !std::strcmp(hash, kSupportedSha256))
        return "GOG";
    return "Unknown";
}
inline bool HashFile(const wchar_t* path, char out[65]) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (ok)
        ok = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    unsigned char buf[65536], digest[32];
    DWORD n = 0;
    while (ok) {
        if (!ReadFile(f, buf, sizeof(buf), &n, nullptr)) {
            ok = false;
            break;
        }
        if (!n)
            break;
        ok = BCryptHashData(hash, buf, n, 0) >= 0;
    }
    if (ok)
        ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash)
        BCryptDestroyHash(hash);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    if (ok)
        for (int i = 0; i < 32; ++i)
            std::sprintf(out + i * 2, "%02x", digest[i]);
    return ok;
}
