#pragma once
#include <windows.h>
#include <string>

// A hidden launcher child owns only H2's per-application audio preference.
// Start before resuming a new game's primary thread; it restores on game exit.
namespace AudioGuard {
bool Start(DWORD gamePid, const std::wstring& folder);
int Run(DWORD gamePid, const std::wstring& folder, HANDLE verifiedGame);
} // namespace AudioGuard
