#include "shared/stereo_pair.hpp"
#include <cstdio>

namespace {
struct Metadata {
    std::uint32_t width = 1600, height = 1200, stride = 6400, tick = 100, poseValid = 1;
    std::uint64_t frameId = 0;
    double sensorTime = 1;
};
bool Check(bool condition, const char* message) {
    if (!condition)
        std::fprintf(stderr, "Stereo pair test failed: %s\n", message);
    return condition;
}
} // namespace

int main() {
    Metadata left, right;
    left.frameId = 2;
    right.frameId = 3;
    right.tick = 110;
    right.sensorTime = 1.01;
    StereoPair::CommittedFrames<Metadata> committed;
    if (!Check(committed.CommitStereo(left, right, 2, 2, 1), "accept complete pair") ||
        !Check(committed.SensorTime() == 1, "retain render sample timestamp"))
        return 1;

    left.frameId = 4;
    left.tick = 120;
    left.sensorTime = 1.02;
    if (!Check(!committed.CommitStereo(left, right, 4, 2, 1), "reject next left with previous right") ||
        !Check(committed.metadata[0].frameId == 2 && committed.metadata[1].frameId == 3 &&
                   committed.sequence[0] == 2 && committed.SensorTime() == 1,
               "partial update preserves complete layer"))
        return 1;
    right.frameId = 5;
    right.tick = 130;
    right.sensorTime = 1.03;
    if (!Check(committed.CommitStereo(left, right, 4, 4, 1), "advance when both eyes arrive") ||
        !Check(committed.SameStereo(left, right, 4, 4), "recognize already uploaded pair"))
        return 1;

    auto bad = right;
    bad.frameId = 7;
    if (!Check(!StereoPair::Matches(left, bad, 1), "reject nearby frames from different pairs"))
        return 1;
    bad = right;
    bad.frameId = 4;
    if (!Check(!StereoPair::Matches(left, bad, 1), "reject wrong eye parity"))
        return 1;
    bad = right;
    bad.width = 1920;
    if (!Check(!StereoPair::Matches(left, bad, 1), "reject resolution transition"))
        return 1;
    bad = right;
    bad.poseValid = 2;
    if (!Check(!StereoPair::Matches(left, bad, 1), "reject scene and panel mixture"))
        return 1;
    bad = right;
    bad.tick = left.tick + 101;
    if (!Check(!StereoPair::Matches(left, bad, 1), "reject delayed partner"))
        return 1;
    left.tick = 0xfffffff8u;
    right.tick = 8;
    if (!Check(StereoPair::Matches(left, right, 1), "accept tick counter rollover"))
        return 1;

    Metadata panel;
    panel.poseValid = 2;
    panel.frameId = 6;
    committed.CommitPanel(panel, 6);
    if (!Check(committed.IsPanel() && committed.metadata[1].frameId == 0 && committed.sequence[1] == 0,
               "panel clears second eye upload state"))
        return 1;
    panel.frameId = 7;
    if (!Check(!committed.SamePanel(panel, 6), "same sequence in other source slot is a new panel"))
        return 1;
    committed.Reset();
    if (!Check(!committed.IsStereo() && !committed.IsPanel() && committed.sequence[0] == 0,
               "swapchain resize clears uploaded state"))
        return 1;
    std::puts("Stereo pair tests passed.");
    return 0;
}
