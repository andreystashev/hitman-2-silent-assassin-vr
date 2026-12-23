#pragma once
#include "game/player/native_camera_math.hpp"
#include "h2_firearm_grip.hpp"
#include "game/ui/h2_weapon_hud_data.hpp"
#include <cstdint>
namespace NativeInventory {
bool Install(void (*log)(const char*));
void BeforeUpdate();
void Update(std::uintptr_t cui, bool requested);
bool Active();
void Scroll(std::uintptr_t cui, int direction);
bool SetTaken(unsigned side, std::uint32_t reference, bool inWorld = false);
bool HoldingFirearm(unsigned side);
bool HeldGrip(unsigned side, H2FirearmGrip::Model& model, float& scale);
std::uint32_t SelectedReference();
bool PrepareNativeConfirm(std::uintptr_t cui);
bool IsPreviewCamera(std::uintptr_t camera);
bool Place(std::uintptr_t camera, const NativeCameraMath::CameraPose& eye, float units, std::uint64_t pair);
void EndViewerLighting();
void BeginViewerLighting(std::uintptr_t renderer);
void UseAuthoredShellColour(std::uintptr_t renderer, std::uintptr_t geometry);
bool IsLabel(std::uintptr_t widget);
bool LabelPosition(const NativeCameraMath::CameraPose& eye, const float* fov, float units,
                   NativeCameraMath::Vec3& position, NativeCameraMath::Vec3* cameraAnchor = nullptr);
bool LabelCaption(H2WeaponHud::Caption& caption, std::uintptr_t& hud);
void CaptureWeaponHud(std::uintptr_t player, bool gameplay);
bool HeldCaption(std::uintptr_t player, unsigned side, H2WeaponHud::Caption& caption);
} // namespace NativeInventory
