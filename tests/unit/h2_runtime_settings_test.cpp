#include "shared/h2_runtime_settings.hpp"
#ifdef _WIN32
#include "shared/h2_ini_reader.hpp"
#endif
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <limits>
#include <map>
#include <string>

namespace {
unsigned checks = 0;
void Check(bool okay, const char* message) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

struct MemoryReader {
    using Key = std::pair<std::wstring, std::wstring>;
    std::map<Key, std::uint32_t> integers;
    std::wstring renderer = L"D3D8";
    std::uint32_t Integer(const wchar_t* section, const wchar_t* key, int fallback) const {
        const auto found = integers.find({section, key});
        return found == integers.end() ? static_cast<std::uint32_t>(fallback) : found->second;
    }
    std::wstring Text(const wchar_t*, const wchar_t*, const wchar_t*) const { return renderer; }
};
bool CaseEqual(const wchar_t* left, const wchar_t* right) {
#ifdef _WIN32
    return _wcsicmp(left, right) == 0;
#else
    return wcscasecmp(left, right) == 0;
#endif
}

// Frozen copy of the released LoadSettings normalization at c1616e8.
// Only I/O and destination names have been substituted. Keep this oracle
// independent of Decode: it catches changed defaults, signedness and mappings.
template <class Reader> H2RuntimeSettings::Settings LegacyDecode(const Reader& reader) {
    H2RuntimeSettings::Settings result;
    auto integer = [&](const wchar_t* key, int fallback) { return reader.Integer(L"VR", key, fallback); };
    result.output.autoStart = true;
    const auto rendererMode = reader.Text(L"Renderer", L"Mode", L"D3D8");
    result.openGlRequested = CaseEqual(rendererMode.c_str(), L"OpenGL");
    result.camera.openGlReplay = result.openGlRequested;
    result.output.stereoMode = integer(L"StereoMode", 2) != 0;
    result.output.captureWithoutHost = integer(L"CaptureWithoutHost", 0) != 0;
    result.experimentalBodySkin = integer(L"ExperimentalBodySkin", 1) != 0;
    result.experimentalGLHeadSkin = integer(L"ExperimentalGLHeadSkin", 1) != 0;
    result.output.cameraForwardMm = std::clamp(integer(L"CameraForwardMm", 1500), 0u, 4000u);
    result.output.nearPlaneMm = std::clamp(integer(L"NearPlaneMm", 50), 10u, 1000u);
    result.output.headPositionMm = std::clamp(integer(L"HeadPositionMm", 0), 0u, 1500u);
    result.output.panelWidthMm = std::clamp(integer(L"PanelWidthMm", 2900), 1500u, 6000u);
    result.output.panelDistanceMm = std::clamp(integer(L"PanelDistanceMm", 2200), 750u, 4000u);
    result.output.worldUnitsPerMetre = std::clamp(integer(L"WorldUnitsPerMetre", 100), 1u, 1000u);
    result.camera.enabled = result.output.stereoMode != 0;
    result.camera.autoFirstPerson = integer(L"AutoFirstPerson", 1) != 0;
    result.camera.levelHorizon = integer(L"LevelHorizon", 1) != 0;
    result.camera.unitsPerMetre = result.output.worldUnitsPerMetre;
    result.camera.nearMetres = result.output.nearPlaneMm / 1000.f;
    result.camera.maxLeanMetres = std::min(integer(L"SideLeanMm", 350), 500u) / 1000.f;
    result.camera.headBoneAnchor = integer(L"HeadBoneAnchor", 1) != 0;
    result.camera.stabilizeEyeXZ = integer(L"StabilizeEyeXZ", 0) != 0;
    result.camera.stabilizeGait = integer(L"StabilizeGait", 1) != 0;
    result.camera.bodyYawFollow = integer(L"BodyYawFollow", 1) != 0;
    result.camera.manualTurnDeadzone =
        std::clamp(reader.Integer(L"Controls", L"DeadzonePercent", 35), 0u, 90u) / 100.f;
    result.camera.eyeForwardMetres =
        std::clamp(static_cast<int>(integer(L"EyeForwardMm", 0)), -250, 250) / 1000.f;
    result.camera.eyeHeightMetres =
        std::clamp(static_cast<int>(integer(L"EyeHeightMm", 0)), -250, 250) / 1000.f;
    result.camera.renderFovScale = std::clamp(integer(L"RenderFovPercent", 118), 100u, 150u) / 100.f;
    result.camera.cullingFovScale = std::clamp(integer(L"CullingFovPercent", 110), 100u, 150u) / 100.f;
    // Native H2 bones supply the visible outfit; debug gloves are opt-in.
    result.hands.enabled = reader.Integer(L"Hands", L"Enabled", 1) != 0;
    result.hands.nativeGrip = reader.Integer(L"Hands", L"NativeGrips", 1) != 0;
    result.output.fallbackHands = reader.Integer(L"Hands", L"DrawFallbackHands", 0) != 0;
    result.showCrosshair = reader.Integer(L"Weapons", L"Crosshair", 0) != 0;
    result.camera.nativeCrosshair = result.showCrosshair;
    result.camera.nativeWristHud = reader.Integer(L"UI", L"WristMenu", 1) != 0;
    result.weapons.enabled = reader.Integer(L"Weapons", L"ControllerAim", 1) != 0;
    result.weapons.modelScale =
        std::clamp(reader.Integer(L"Weapons", L"ModelScalePercent", 124), 50u, 200u) / 100.f;
    result.weapons.directFire = false;
    result.weapons.unitsPerMetre = result.output.worldUnitsPerMetre;
    result.hands.unitsPerMetre = result.output.worldUnitsPerMetre;
    result.hands.maximumReachMetres =
        std::clamp(reader.Integer(L"Hands", L"MaximumReachCm", 125), 20u, 200u) / 100.f;
    return result;
}

void Equal(const H2RuntimeSettings::Settings& actual, const H2RuntimeSettings::Settings& expected) {
#define SAME(field) Check(actual.field == expected.field, #field " retains released behavior")
    SAME(output.autoStart);
    SAME(output.stereoMode);
    SAME(output.captureWithoutHost);
    SAME(output.fallbackHands);
    SAME(output.cameraForwardMm);
    SAME(output.nearPlaneMm);
    SAME(output.headPositionMm);
    SAME(output.panelWidthMm);
    SAME(output.panelDistanceMm);
    SAME(output.worldUnitsPerMetre);
    SAME(camera.enabled);
    SAME(camera.autoFirstPerson);
    SAME(camera.levelHorizon);
    SAME(camera.headBoneAnchor);
    SAME(camera.stabilizeEyeXZ);
    SAME(camera.bodyYawFollow);
    SAME(camera.stabilizeGait);
    SAME(camera.nativeCrosshair);
    SAME(camera.nativeWristHud);
    SAME(camera.openGlReplay);
    SAME(camera.manualTurnDeadzone);
    SAME(camera.unitsPerMetre);
    SAME(camera.nearMetres);
    SAME(camera.maxLeanMetres);
    SAME(camera.eyeForwardMetres);
    SAME(camera.eyeHeightMetres);
    SAME(camera.renderFovScale);
    SAME(camera.cullingFovScale);
    SAME(hands.enabled);
    SAME(hands.nativeGrip);
    SAME(hands.unitsPerMetre);
    SAME(hands.maximumReachMetres);
    SAME(weapons.enabled);
    SAME(weapons.directFire);
    SAME(weapons.unitsPerMetre);
    SAME(weapons.modelScale);
    SAME(experimentalBodySkin);
    SAME(experimentalGLHeadSkin);
    SAME(showCrosshair);
    SAME(openGlRequested);
#undef SAME
}

template <class Reader> void Compare(const Reader& reader) {
    Equal(H2RuntimeSettings::Decode(reader), LegacyDecode(reader));
}

void PolicyMatrix() {
    using Key = MemoryReader::Key;
    const Key keys[] = {{L"VR", L"AutoStart"},
                        {L"VR", L"StereoMode"},
                        {L"VR", L"CaptureWithoutHost"},
                        {L"VR", L"ExperimentalBodySkin"},
                        {L"VR", L"ExperimentalGLHeadSkin"},
                        {L"VR", L"CameraForwardMm"},
                        {L"VR", L"NearPlaneMm"},
                        {L"VR", L"HeadPositionMm"},
                        {L"VR", L"PanelWidthMm"},
                        {L"VR", L"PanelDistanceMm"},
                        {L"VR", L"WorldUnitsPerMetre"},
                        {L"VR", L"AutoFirstPerson"},
                        {L"VR", L"LevelHorizon"},
                        {L"VR", L"HeadBoneAnchor"},
                        {L"VR", L"StabilizeEyeXZ"},
                        {L"VR", L"BodyYawFollow"},
                        {L"Controls", L"DeadzonePercent"},
                        {L"VR", L"EyeForwardMm"},
                        {L"VR", L"EyeHeightMm"},
                        {L"VR", L"RenderFovPercent"},
                        {L"VR", L"CullingFovPercent"},
                        {L"Hands", L"Enabled"},
                        {L"Hands", L"NativeGrips"},
                        {L"Hands", L"DrawFallbackHands"},
                        {L"Hands", L"MaximumReachCm"},
                        {L"UI", L"WristMenu"},
                        {L"Weapons", L"Crosshair"},
                        {L"Weapons", L"ControllerAim"},
                        {L"Weapons", L"AutoReload"},
                        {L"Weapons", L"ModelScalePercent"}};
    const std::int32_t values[] = {std::numeric_limits<std::int32_t>::min(),
                                   -1001,
                                   -251,
                                   -250,
                                   -1,
                                   0,
                                   1,
                                   9,
                                   10,
                                   19,
                                   20,
                                   34,
                                   35,
                                   49,
                                   50,
                                   89,
                                   90,
                                   99,
                                   100,
                                   118,
                                   125,
                                   149,
                                   150,
                                   199,
                                   200,
                                   249,
                                   250,
                                   251,
                                   749,
                                   750,
                                   999,
                                   1000,
                                   1001,
                                   1499,
                                   1500,
                                   2200,
                                   2600,
                                   3999,
                                   4000,
                                   4001,
                                   5999,
                                   6000,
                                   6001,
                                   std::numeric_limits<std::int32_t>::max()};
    MemoryReader defaults;
    Compare(defaults);
    const auto d = H2RuntimeSettings::Decode(defaults);
    Check(d.output.autoStart && d.output.stereoMode && !d.output.captureWithoutHost, "startup defaults");
    Check(d.output.panelWidthMm == 2900 && d.output.panelDistanceMm == 2200,
          "released theater panel defaults");
    Check(d.output.headPositionMm == 0 && d.camera.maxLeanMetres == .35f,
          "side lean works with old zero-position profiles");
    MemoryReader peek;
    peek.integers[{L"VR", L"SideLeanMm"}] = 0;
    Check(H2RuntimeSettings::Decode(peek).camera.maxLeanMetres == 0.f, "side lean can be disabled");
    peek.integers[{L"VR", L"SideLeanMm"}] = 800;
    Check(H2RuntimeSettings::Decode(peek).camera.maxLeanMetres == .5f, "side lean has a hard ceiling");
    Check(d.experimentalGLHeadSkin && d.experimentalBodySkin, "released renderer skin defaults");
    Check(d.hands.enabled && d.hands.nativeGrip && d.hands.maximumReachMetres == 1.25f,
          "released hand defaults");
    Check(d.weapons.enabled && !d.weapons.directFire && d.weapons.modelScale == 1.24f, "firearm defaults");
    Check(!d.weapons.physicalReload, "older profiles do not change reload mode");
    MemoryReader physical;
    physical.integers[{L"Weapons", L"PhysicalReload"}] = 1;
    Check(H2RuntimeSettings::Decode(physical).weapons.physicalReload, "physical reload is opt-in");
    for (const auto& key : keys)
        for (const auto value : values) {
            MemoryReader reader;
            reader.integers[key] = static_cast<std::uint32_t>(value);
            Compare(reader);
        }
    // Mixed settings catch accidental section/key substitutions and coupled values.
    std::uint32_t state = 0x4D485632u;
    for (unsigned sample = 0; sample < 128; ++sample) {
        MemoryReader reader;
        for (const auto& key : keys) {
            state = state * 1664525u + 1013904223u;
            reader.integers[key] =
                sample & 1 ? state : static_cast<std::uint32_t>(values[state % std::size(values)]);
        }
        reader.renderer = sample & 1 ? L"OpenGL" : L"D3D8";
        Compare(reader);
    }
    for (const auto* mode : {L"OpenGL", L"opengl", L"OpEnGl", L"D3D8", L"", L"OpenGL-extra", L" OpenGL"}) {
        MemoryReader reader;
        reader.renderer = mode;
        Compare(reader);
    }
    MemoryReader negative;
    negative.integers[{L"VR", L"HeadPositionMm"}] = std::uint32_t(-1);
    negative.integers[{L"VR", L"EyeHeightMm"}] = std::uint32_t(-1);
    const auto n = H2RuntimeSettings::Decode(negative);
    Check(n.output.headPositionMm == 1500 && n.camera.eyeHeightMetres == -.001f,
          "unsigned values retain UINT wrapping; signed eye offset remains negative");
}

#ifdef _WIN32
void ProfileCompatibility() {
    wchar_t parent[MAX_PATH]{}, path[MAX_PATH]{};
    Check(GetTempPathW(MAX_PATH, parent) != 0, "temporary profile parent");
    Check(GetTempFileNameW(parent, L"h2r", 0, path) != 0, "private profile fixture");
    const char* profiles[] = {
        "",
        "[Renderer]\r\nMode=oPeNgL\r\n",
        "[VR]\r\nEyeForwardMm=-251\r\nEyeHeightMm=-1\r\nHeadPositionMm=-1\r\nNearPlaneMm=0\r\n",
        "[VR]\nAutoStart=bad\nStereoMode=\nWorldUnitsPerMetre=999999\nPanelWidthMm=6001\n",
        "[Hands]\nEnabled=0\nMaximumReachCm=-1\n[Weapons]\nModelScalePercent=50\nAutoReload=1\nCrosshair=1\n",
        "[VR]\nEyeHeightMm=4294967295\nRenderFovPercent=150\nCullingFovPercent=99\n[Controls]"
        "\nDeadzonePercent=-1\n",
        "[VR]\nAutoStart=1\nAutoStart=0\n[Renderer]\nMode=OpenGL-suffix-that-exceeds-the-original-"
        "capacity\n"};
    for (const auto* bytes : profiles) {
        const auto file =
            CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(file != INVALID_HANDLE_VALUE, "open private profile");
        DWORD written = 0;
        const auto count = static_cast<DWORD>(std::char_traits<char>::length(bytes));
        Check(WriteFile(file, bytes, count, &written, nullptr) && written == count, "write private profile");
        CloseHandle(file);
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, path);
        const H2IniReader::Profile reader(path);
        Compare(reader);
        Check(reader.Integer(L"VR", L"EyeHeightMm", 7) ==
                  GetPrivateProfileIntW(L"VR", L"EyeHeightMm", 7, path),
              "reader preserves raw Win32 UINT conversion");
        wchar_t renderer[32]{};
        GetPrivateProfileStringW(L"Renderer", L"Mode", L"D3D8", renderer, 32, path);
        Check(reader.Text(L"Renderer", L"Mode", L"D3D8") == renderer,
              "reader preserves raw renderer text and original capacity");
    }
    Check(DeleteFileW(path) != FALSE, "remove only private profile fixture");
}
#endif
} // namespace

int main() {
    PolicyMatrix();
#ifdef _WIN32
    ProfileCompatibility();
#endif
    std::printf("H2 runtime settings: %u compatibility checks passed.\n", checks);
}
