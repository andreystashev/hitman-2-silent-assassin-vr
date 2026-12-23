#pragma once
#include <windows.h>
#include "gl_capture.hpp"

// Adapter for Hitman 2's native OpenGL renderer.
namespace H2GLCapture {
using Log = void (*)(const char*);
using ContextChanged = void (*)(LONG);
struct Settings {
    float unitsPerMetre = 100.f, nearMetres = .05f, renderFovScale = 1.18f;
    bool stereo = true;
    // Must be supplied by a separately verified camera backend which writes
    // the headset-centred pose without either eye offset once per game frame.
    bool verifiedCenteredCamera = false;
    ContextChanged contextChanged = nullptr;
};
// Checks the file SHA-256 and loaded code signatures of the known H2 renderer.
bool SupportedRenderer(HMODULE renderer);
// Returns false unless centered camera, renderer and all imports are verified.
bool Install(HMODULE renderer, const Settings& settings, Log log);
void SetEnabled(bool enabled);
OpenGLCapture::Stats Snapshot();
} // namespace H2GLCapture
