#pragma once
// Read-only package preflight and the existing renderer-helper process lifecycle.
#include "model.hpp"
#include "context.hpp"
#include "shared/profile.hpp"
#include "shared/h2_connection.hpp"
#include "shared/h2_renderer_selection.hpp"
#include <shellapi.h>
#include "launcher/h2_launch_connection.hpp"
#include "host/meta_runtime.hpp"

namespace Hitman2SettingsAdapter {
inline bool Preflight(const Context &context, const Model &model, Hitman2Connection::Choice &choice,
                      std::wstring &error) {
    char hash[65]{};
    if (!HashFile(model.Get(L"game").value.c_str(), hash) || !IsSupportedExeHash(hash)) {
        error = L"Select the supported hitman2.exe. This executable does not match the supported build.";
        return false;
    }
    // Use the same runtime and x64 host/loader checks as the RC1 CLI, while
    // inspecting the unsaved UI snapshot without touching vr.ini.
    if (!Hitman2Connection::Resolve(Hitman2Connection::Parse(model.Get(L"connection").value),
                                    model.Get(L"runtime").value, MetaRuntime::Installed(true), choice,
                                    error))
        return false;
    if (choice.mode == Hitman2Connection::Mode::Meta && !MetaRuntime::Installed(true)) {
        error = L"The installed x64 Meta PC runtime was not found. Choose an installed connection.";
        return false;
    }
    const auto host =
        context.folder +
        (Hitman2Connection::IsOpenXR(choice.mode) ? L"Hitman2OpenXRHost.exe" : L"Hitman2VRHost.exe");
    if (!H2LaunchConnection::X64Image(host, false) ||
        (Hitman2Connection::IsOpenXR(choice.mode) &&
         !H2LaunchConnection::X64Image(context.folder + L"openxr_loader.dll", true))) {
        error =
            L"The selected x64 VR host or loader is missing or invalid. Reinstall the complete package.";
        return false;
    }
    return true;
}
inline bool Launch(const Context &context, const Model &model, std::wstring &error,
                   std::function<void(const std::wstring &)> progress) {
    Hitman2Connection::Choice choice;
    if (!Preflight(context, model, choice, error))
        return false;
    const auto mode = H2RendererSelection::Parse(model.Get(L"renderer").value.c_str());
    if (mode == H2RendererSelection::Mode::Invalid) {
        error = L"Choose a game renderer.";
        return false;
    }
    const auto launcher = context.folder + H2RendererSelection::Launcher(mode);
    if (GetFileAttributesW(launcher.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = L"The renderer launch helper is missing. Extract the complete package.";
        return false;
    }
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    request.lpFile = launcher.c_str();
    request.lpDirectory = context.folder.c_str();
    request.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&request)) {
        error = L"Could not start the renderer launch helper.";
        return false;
    }
    progress(L"The checked game launcher is running. Follow any headset or Steam prompts on the PC.");
    if (request.hProcess) {
        WaitForSingleObject(request.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(request.hProcess, &code);
        CloseHandle(request.hProcess);
        if (code) {
            error = L"The game launcher reported a failure. Check the local logs.";
            return false;
        }
    }
    error = L"The game launch helper has finished.";
    return true;
}
} // namespace Hitman2SettingsAdapter
