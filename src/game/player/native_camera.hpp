#pragma once
#include <cstdint>
#include "native_camera_math.hpp"
#include "game/ui/h2_wrist_hud.hpp"
#include "game/vr_bridge.hpp"
struct IDirect3DDevice8;

namespace NativeCamera {
struct Settings {
    bool enabled = true, autoFirstPerson = true, levelHorizon = true;
    bool headBoneAnchor = true, bodyYawFollow = true, nativeCrosshair = false, openGlReplay = false;
    bool nativeWristHud = true;
    bool stabilizeEyeXZ = false;
    bool stabilizeGait = true;
    float manualTurnDeadzone = .35f;
    float unitsPerMetre = 100.f, nearMetres = .05f, maxLeanMetres = .35f;
    float eyeForwardMetres = 0.f, eyeHeightMetres = 0.f;
    float renderFovScale = 1.18f, cullingFovScale = 1.1f;
};
struct Frame {
    bool cameraApplied = false, projectionApplied = false;
    bool firstPersonSequence = false, hideTorso = false;
    unsigned eye = 0;
    std::uint64_t pair = 0;
    std::uintptr_t renderCamera = 0;
    VRBridge::Tracking tracking{};
    float fov[4]{};
    // The exact tracked eye camera written to the engine this frame and the
    // LH projection built from the engine frustum: the hand mesh transforms
    // world-space targets with these before the frame readback.
    NativeCameraMath::CameraPose eyePose{};
    float projection[16]{};
    NativeCameraMath::Vec3 upperBodyOffset{};
    bool upperBodyValid = false;
};
struct AnchorWitness {
    std::uint32_t tick = 0;
    std::uint64_t pair = 0;
    std::uintptr_t player = 0;
    bool valid = false, stabilized = false;
    NativeCameraMath::Vec3 nativeEye{}, anchor{}, head{}, trackingOffset{};
};
struct Stats {
    bool installed = false, centeredReplay = false;
    std::uint64_t calls = 0, applied = 0, projections = 0, clipUpdates = 0, firstPersonRequests = 0,
                  rejected = 0;
    std::uint64_t nightvisionProjections = 0;
    std::uint64_t nightvisionProjectionRejected = 0, nightvisionEyeProjections[2]{};
    std::uint64_t headAnchors = 0;
    std::uint64_t headAnchorStandingFallbacks = 0, headAnchorMissing = 0;
    std::uint64_t bodyRootFollowFrames = 0, bodyRootPairResets = 0;
    std::uint64_t stableBodyAnchorFrames = 0;
    float nativeEyeHorizontalOffset[2]{};
    std::uint64_t bodyEyeCompensations = 0;
    float bodyYawConsumed = 0, bodyYawError = 0, bodyYawRequest = 0;
    bool bodyFacingValid = false;
    float bodyFacingYaw = 0, nativeViewYaw = 0, trackedViewYaw = 0;
    std::uint64_t cameraReturnPops = 0, cameraReturnReacquisitions = 0;
    std::uint64_t staleLeaseRecovered = 0, staleLeaseActionBlocked = 0, staleLeaseOperationBlocked = 0,
                  staleLeaseOwnershipBlocked = 0;
    bool hitAnimationHookInstalled = false;
    std::uint64_t hitAnimationSuppressions = 0;
    bool nativeCrosshairReady = false;
    std::uint64_t nativeCrosshairDraws = 0;
    std::uint64_t nativeCrosshairQueued = 0, nativeCrosshairGeometryRejected = 0,
                  nativeCrosshairQueueRejected = 0;
    std::uint64_t nativeCrosshairHandQueued[2]{};
    bool diagnosticPlayerValid = false, diagnosticUiValid = false, diagnosticHealthValid = false,
         diagnosticCutValid = false;
    bool dialogCameraInstalled = false, dialogCameraActive = false, dialogCameraLifecycleOwned = false;
    std::uint64_t dialogCameraUpdates = 0, dialogCameraActiveUpdates = 0;
    std::uintptr_t dialogCameraRoutine = 0, dialogCameraOwner = 0, dialogCameraScene = 0;
    std::uint32_t dialogCameraTick = 0;
    unsigned dialogCameraEnabled = 0, dialogCameraSpeaking = 0;
    unsigned diagnosticAction = 0, diagnosticForced = 0, diagnosticStack[5]{}, diagnosticUiD69 = 0,
             diagnosticUiD6A = 0, diagnosticUiD7F = 0;
    int diagnosticHealth = 0;
    std::uint32_t diagnosticCutCount = 0;
    std::uint64_t cpuProjects = 0, cpuUnprojects = 0;
    std::uint64_t hudLayouts = 0, hudWidgets = 0;
    std::uintptr_t source = 0, sourceVtable = 0, renderCamera = 0, player = 0;
    unsigned playerMode = 0;
    std::uint32_t gameplayTick = 0;
    AnchorWitness anchor;
};
using Log = void (*)(const char*);
// Signature-checked H2 pose, native visibility-frustum and RenderD3D
// projection hooks. The genuine first-person camera supplies the eye anchor.
bool Install(Settings settings, Log log);
void SetCrosshair(bool enabled);
void Boundary();
bool StockMenuPanel();
Frame CurrentFrame();
bool PrepareRightEye(const Frame& left, Frame& right);
bool PrepareOpenGLEyes(const Frame& center, const float (&offsets)[2][3],
                       const VRIPC::EyeMetadata (&metadata)[2], Frame (&frames)[2]);
void SetRenderEye(const Frame& frame);
void RestoreRenderCamera(const Frame& left);
void DrawWeaponOverlay(IDirect3DDevice8* device, const Frame& finished);
void DropWeaponOverlayDevice();
using NativePanelDraw = void(__thiscall*)(void*, void*, void*, const void*, const void*);
using NativeMenuDraw = bool (*)(NativePanelDraw, void*, void*, void*, const void*, const void*);
void SetOptionsDraw(NativeMenuDraw draw);
void DrawMenuSprite(NativePanelDraw draw, void* object, void* renderer, void* camera, const void* basis,
                    const NativeCameraMath::Vec3& position, float verticalScale);
void DrawWristPanel(H2WristHud::Panel panel, NativePanelDraw draw, void* object, void* renderer, void* camera,
                    const void* basis, const void* position);
// Last verified player-owned camera call, even when headset tracking failed.
std::uintptr_t GameplayPlayer();
std::uint32_t GameplayCameraTick();
// Most recent tracked first-person basis and the matching physical HMD axes.
// Allows an optic selected from inventory to retain the previous world gaze.
bool LastGameplayView(std::uintptr_t player, std::uint32_t recenter, NativeCameraMath::CameraPose& pose,
                      float (&headRows)[9]);
void Published();
Stats Snapshot();
// Only call on the game's camera/render thread.
bool MenuActive();
long InputContext();
bool CinematicActive();
// Reserved diagnostic tick; no polling of guessed camera structures.
void ResearchTick();
} // namespace NativeCamera
