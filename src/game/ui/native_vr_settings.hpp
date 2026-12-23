#pragma once
#include <string>
#include "game/player/native_camera.hpp"

namespace NativeVRSettings {
void ResetRenderResources();
bool Install(std::wstring iniPath, bool reload, bool crosshair, NativeCamera::Log log);
} // namespace NativeVRSettings
