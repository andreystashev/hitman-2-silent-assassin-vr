#pragma once
#include "shared/vr_ipc.hpp"

namespace VRBridge {
using LogCallback = void (*)(const char*);
struct Stats {
    bool requested, running, ready;
    LONG error, submitted, visible, hmdPresent;
    std::uint32_t leftSequence, rightSequence;
    float ipdMeters;
};
// Live tracking sample published by the host (LibOVR space: x right, y up,
// z backward; forward is -z). Valid for 250 ms after trackingTick.
struct Tracking {
    bool valid;
    float orientation[4]; // x,y,z,w
    float position[3];    // metres from the recentered floor origin
    DWORD tick;
};
void Initialize(const wchar_t* folder, LogCallback log);
bool Requested();
void Request(bool enable);
void Tick();
void SetPanelSize(unsigned widthMm, unsigned distanceMm);
void SetInputContext(LONG context);
void SetMovementYaw(float radians, float bodyTurn = 0);
bool Ready();
// Copies the host-published per-eye offset (metres) and FOV tangents.
bool EyeConfig(int eye, float* offset, float* fov);
// Latest host tracking sample; valid=false while the host is silent.
Tracking HeadPose();
// Asks the host to ovr_RecenterTrackingOrigin; ack increments on completion.
void RequestRecenter();
long RecenterAck();
void SetCPUPublished(void (*notify)(unsigned));
bool Publish(unsigned eye, const VRIPC::EyeMetadata& metadata, const std::uint8_t* pixels,
             std::uint32_t sourceStride = 0, bool forceOpaque = false);
bool PublishPair(const VRIPC::EyeMetadata& left, const std::uint8_t* leftPixels,
                 const VRIPC::EyeMetadata& right, const std::uint8_t* rightPixels, std::uint32_t rightStride,
                 bool rightOpaque, bool leftOpaque = false, std::uint32_t leftStride = 0);
Stats Snapshot();
} // namespace VRBridge
