// Exercise the actual hands setup with a stubbed native-rig installer.
#include "game/player/native_hands.cpp"
#include <cassert>
namespace Fixture {
unsigned calls = 0;
bool gl = false;
} // namespace Fixture
namespace NativeRig {
bool Install(bool, Log, bool openGlReplay) {
    ++Fixture::calls;
    Fixture::gl = openGlReplay;
    return true;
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
namespace NativeGrip {
void Suspend() {
}
void Configure(bool, float) {
}
} // namespace NativeGrip
int main() {
    NativeHands::Settings value;
    assert(NativeHands::Configure(value, nullptr, true) && Fixture::calls == 1 && Fixture::gl);
    installed = false;
    Fixture::calls = 0;
    Fixture::gl = true;
    assert(NativeHands::Configure(value, nullptr) && Fixture::calls == 1 && !Fixture::gl);
}
