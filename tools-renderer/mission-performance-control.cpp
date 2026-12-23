// Private benchmark-only live A/B selector for a known lease-aware publisher.
// No OS input or renderer modification. Both paths use production readers.
#include "shared/vr_ipc.hpp"
#include "render/on12_frame_ipc.hpp"
#include <cstdio>
#include <cstdlib>
int wmain(int argc, wchar_t** argv) {
    if (argc != 3)
        return 2;
    const DWORD pid = std::wcstoul(argv[1], nullptr, 10);
    if (!std::wcscmp(argv[2], L"on12-cpu") || !std::wcscmp(argv[2], L"on12-auto")) {
        wchar_t name[100];
        H2On12::Name(name, 100, pid);
        HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
        if (!map)
            return 3;
        auto* shared = static_cast<H2On12::Shared*>(
            MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(H2On12::Shared)));
        if (!H2On12::Compatible(shared, pid)) {
            if (shared)
                UnmapViewOfFile(shared);
            CloseHandle(map);
            return 4;
        }
        InterlockedExchange(&shared->cpuRequested, !std::wcscmp(argv[2], L"on12-cpu"));
        std::printf("{\"tick\":%lu,\"pid\":%lu,\"on12CPU\":%s}\n", GetTickCount(), pid,
                    !std::wcscmp(argv[2], L"on12-cpu") ? "true" : "false");
        UnmapViewOfFile(shared);
        CloseHandle(map);
        return 0;
    }
    return 2;
}
