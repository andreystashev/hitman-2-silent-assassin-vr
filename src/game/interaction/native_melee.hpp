#pragma once
#include <cstdint>
#include "game/player/native_camera_math.hpp"
#include "game/player/native_head_contact.hpp"

namespace NativeMelee {
using Log = void (*)(const char*);
bool Install(float units, Log log);
bool ReachClear(std::uintptr_t player, std::uintptr_t target, NativeCameraMath::Vec3 from,
                NativeCameraMath::Vec3 to, bool floorPickup = false, std::uintptr_t otherBody = 0);
bool ReachContact(std::uintptr_t player, std::uintptr_t excluded, NativeCameraMath::Vec3 from,
                  NativeCameraMath::Vec3 to, float& fraction, std::uintptr_t otherBody = 0);
bool ConstrainHead(std::uintptr_t player, NativeCameraMath::Vec3 origin, NativeCameraMath::Vec3 travel,
                   const NativeHeadContact::Volume& volume, float& fraction);
void ConstrainWrist(std::uintptr_t player, unsigned side, NativeCameraMath::Vec3 shoulder,
                    NativeCameraMath::CameraPose& wrist);
void TrackThrow(std::uintptr_t item, std::uint32_t reference, NativeCameraMath::Vec3 origin,
                std::uint32_t tick);
void Tick(std::uintptr_t player, bool gameplay, unsigned reservedGrip);
void MissionRestarted();
struct Stats {
    bool installed = false;
    unsigned long swings[2]{}, contacts[2]{}, hits[2]{};
    std::uint32_t lastWeapon = 0, lastTarget = 0;
    unsigned long suppressedAttacks = 0;
    unsigned long fistHits[2]{};
    unsigned long fistKnockouts = 0;
    unsigned long throwKnockouts = 0;
    unsigned long knockoutAnimations = 0;
    unsigned long throwAnimations = 0;
    bool pointBlankInstalled = false;
    unsigned long pointBlankRedirects = 0;
};
Stats Snapshot();
} // namespace NativeMelee
