#include "shared/h2_audio_ipc.hpp"
#include <cassert>
#include <cstdio>
int main() {
    H2AudioIPC::Shared s;
    s.gamePid = 47;
    H2AudioIPC::Frame in, out;
    in.hostPid = 1;
    in.tick = 1000;
    in.kind = 2;
    std::wcscpy(in.guid, L"{01234567-89AB-CDEF-0123-456789ABCDEF}");
    std::wcscpy(in.runtime, L"SteamVR");
    H2AudioIPC::Publish(&s, in);
    assert(H2AudioIPC::Read(&s, 47, 2000, out) && !std::wcscmp(out.guid, in.guid));
    assert(!H2AudioIPC::Read(&s, 48, 2000, out) && !H2AudioIPC::Read(&s, 47, 4001, out));
    s.frame.kind = 3;
    assert(!H2AudioIPC::Read(&s, 47, 2000, out));
    s.frame.kind = 2;
    InterlockedIncrement(&s.sequence);
    assert(!H2AudioIPC::Read(&s, 47, 2000, out));
    InterlockedIncrement(&s.sequence);
    s.frame.guid[127] = L'x';
    for (unsigned n = 0; n < 127; ++n)
        s.frame.guid[n] = L'x';
    assert(!H2AudioIPC::Read(&s, 47, 2000, out));
    std::puts("H2 audio hint IPC: ABI, freshness, ownership and torn payload checks passed.");
}
