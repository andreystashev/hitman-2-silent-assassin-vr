// H2 placeholder for the Contracts native weapon-target module. Aim rays and
// per-weapon crosshairs activate once H2 weapon structures are ported; until
// then SnapshotTargets reports no targets and the hand mesh skips both.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "game/interaction/native_weapon.hpp"

namespace NativeWeapon {
bool SnapshotTargets(AimFrame&) {
    return false;
}
} // namespace NativeWeapon
