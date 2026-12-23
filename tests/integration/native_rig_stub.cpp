// H2 placeholder for the Contracts native skeleton hook. The rig API is kept
// verbatim (native_rig.hpp) so hands/mesh code ports unchanged; until H2's
// cumulative-bone stage is reverse engineered, every call is a safe no-op and
// VisualSnapshot reports no rig (the hand mesh then renders tracked fallback
// hands from NativeHands::GetVisualTargets).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "game/player/native_rig.hpp"

namespace NativeRig {
bool Install(bool, Log) {
    return false;
}
void Suspend() {
}
bool VisualSnapshot(VisualFrame&) {
    return false;
}
Stats Snapshot() {
    return {};
}
} // namespace NativeRig
