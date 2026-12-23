#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

// H2 policy only: decoding is read-only and independent of Windows, native game
// objects, hooks and rendering. Reader supplies Integer(section,key,fallback)
// with Win32 UINT semantics, and Text(section,key,fallback).
namespace H2RuntimeSettings {
struct Output {
    bool autoStart = false;
    bool stereoMode = false;
    bool captureWithoutHost = false;
    bool fallbackHands = false;
    std::uint32_t cameraForwardMm = 0;
    std::uint32_t nearPlaneMm = 0;
    std::uint32_t headPositionMm = 0;
    std::uint32_t panelWidthMm = 0;
    std::uint32_t panelDistanceMm = 0;
    float worldUnitsPerMetre = 0.f;
};

struct Camera {
    bool enabled = false;
    bool autoFirstPerson = false;
    bool levelHorizon = false;
    bool headBoneAnchor = false;
    bool stabilizeEyeXZ = false;
    bool stabilizeGait = true;
    bool bodyYawFollow = false;
    bool nativeCrosshair = false;
    bool nativeWristHud = true;
    bool openGlReplay = false;
    float manualTurnDeadzone = 0.f;
    float unitsPerMetre = 0.f;
    float nearMetres = 0.f;
    float maxLeanMetres = .35f;
    float eyeForwardMetres = 0.f;
    float eyeHeightMetres = 0.f;
    float renderFovScale = 0.f;
    float cullingFovScale = 0.f;
};

struct Hands {
    bool enabled = false;
    bool nativeGrip = false;
    float unitsPerMetre = 0.f;
    float maximumReachMetres = 0.f;
};

struct Weapons {
    bool enabled = false;
    bool physicalReload = false;
    bool directFire = false;
    float unitsPerMetre = 0.f;
    float modelScale = 0.f;
};

// Decoded snapshot; use Decode(reader) to obtain the released INI defaults.
struct Settings {
    Output output;
    Camera camera;
    Hands hands;
    Weapons weapons;
    bool experimentalBodySkin = false;
    bool experimentalGLHeadSkin = false;
    bool showCrosshair = false;
    bool openGlRequested = false;
};

inline bool IsOpenGL(const std::wstring& value) {
    constexpr wchar_t expected[] = L"OpenGL";
    if (value.size() != 6)
        return false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? wchar_t(c + (L'a' - L'A')) : c; };
        if (lower(value[i]) != lower(expected[i]))
            return false;
    }
    return true;
}

// Do not merge these policies with host-side controls/panel settings. The
// released DLL clamps values; the host deliberately falls back for some
// out-of-range values. Unsigned reads also preserve existing negative-value
// behavior. Only the two eye offsets were interpreted as signed integers.
template <class Reader> Settings Decode(const Reader& reader) {
    Settings result;
    auto vr = [&](const wchar_t* key, int fallback) { return reader.Integer(L"VR", key, fallback); };
    auto& output = result.output;
    auto& camera = result.camera;
    auto& hands = result.hands;
    auto& weapons = result.weapons;

    output.autoStart = true; // RC1: VR always starts, including old AutoStart=0 profiles.
    result.openGlRequested = IsOpenGL(reader.Text(L"Renderer", L"Mode", L"D3D8"));
    output.stereoMode = vr(L"StereoMode", 2) != 0;
    output.captureWithoutHost = vr(L"CaptureWithoutHost", 0) != 0;
    result.experimentalBodySkin = vr(L"ExperimentalBodySkin", 1) != 0;
    result.experimentalGLHeadSkin = vr(L"ExperimentalGLHeadSkin", 1) != 0;

    output.cameraForwardMm = std::clamp(vr(L"CameraForwardMm", 1500), 0u, 4000u);
    output.nearPlaneMm = std::clamp(vr(L"NearPlaneMm", 50), 10u, 1000u);
    output.headPositionMm = std::clamp(vr(L"HeadPositionMm", 0), 0u, 1500u);
    output.panelWidthMm = std::clamp(vr(L"PanelWidthMm", 2900), 1500u, 6000u);
    output.panelDistanceMm = std::clamp(vr(L"PanelDistanceMm", 2200), 750u, 4000u);
    output.worldUnitsPerMetre = std::clamp(vr(L"WorldUnitsPerMetre", 100), 1u, 1000u);

    camera.enabled = output.stereoMode;
    camera.openGlReplay = result.openGlRequested;
    camera.autoFirstPerson = vr(L"AutoFirstPerson", 1) != 0;
    camera.levelHorizon = vr(L"LevelHorizon", 1) != 0;
    camera.unitsPerMetre = output.worldUnitsPerMetre;
    camera.nearMetres = output.nearPlaneMm / 1000.f;
    // Existing H2 profiles set the legacy free-position option to zero.
    // Sideways peeking has its own limit and never enables depth travel.
    camera.maxLeanMetres = std::min(vr(L"SideLeanMm", 350), 500u) / 1000.f;
    camera.headBoneAnchor = vr(L"HeadBoneAnchor", 1) != 0;
    camera.stabilizeEyeXZ = vr(L"StabilizeEyeXZ", 0) != 0;
    camera.stabilizeGait = vr(L"StabilizeGait", 1) != 0;
    camera.bodyYawFollow = vr(L"BodyYawFollow", 1) != 0;
    camera.manualTurnDeadzone =
        std::clamp(reader.Integer(L"Controls", L"DeadzonePercent", 35), 0u, 90u) / 100.f;
    camera.eyeForwardMetres =
        std::clamp(static_cast<std::int32_t>(vr(L"EyeForwardMm", 0)), -250, 250) / 1000.f;
    camera.eyeHeightMetres = std::clamp(static_cast<std::int32_t>(vr(L"EyeHeightMm", 0)), -250, 250) / 1000.f;
    camera.renderFovScale = std::clamp(vr(L"RenderFovPercent", 118), 100u, 150u) / 100.f;
    camera.cullingFovScale = std::clamp(vr(L"CullingFovPercent", 110), 100u, 150u) / 100.f;

    hands.enabled = reader.Integer(L"Hands", L"Enabled", 1) != 0;
    hands.nativeGrip = reader.Integer(L"Hands", L"NativeGrips", 1) != 0;
    output.fallbackHands = reader.Integer(L"Hands", L"DrawFallbackHands", 0) != 0;
    hands.unitsPerMetre = output.worldUnitsPerMetre;
    hands.maximumReachMetres =
        std::clamp(reader.Integer(L"Hands", L"MaximumReachCm", 125), 20u, 200u) / 100.f;

    result.showCrosshair = reader.Integer(L"Weapons", L"Crosshair", 0) != 0;
    camera.nativeCrosshair = result.showCrosshair;
    camera.nativeWristHud = reader.Integer(L"UI", L"WristMenu", 1) != 0;
    weapons.enabled = reader.Integer(L"Weapons", L"ControllerAim", 1) != 0;
    weapons.physicalReload = reader.Integer(L"Weapons", L"PhysicalReload", 0) != 0;
    weapons.modelScale = std::clamp(reader.Integer(L"Weapons", L"ModelScalePercent", 124), 50u, 200u) / 100.f;
    weapons.directFire = false;
    weapons.unitsPerMetre = output.worldUnitsPerMetre;
    return result;
}
} // namespace H2RuntimeSettings
