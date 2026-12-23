#pragma once
#include <algorithm>
#include <cstdint>

// Frame ids describe one tracked-pose pair: even = left, next odd = right.
// Keep incoming transport snapshots separate from the frames already committed
// to the compositor. Reading the next left eye must not advance half a layer.
namespace StereoPair {
inline std::uint32_t TickGap(std::uint32_t left, std::uint32_t right) {
    return std::min(left - right, right - left);
}

template <class Metadata> bool Matches(const Metadata& left, const Metadata& right, std::uint32_t sceneKind) {
    return left.poseValid == sceneKind && right.poseValid == sceneKind && left.frameId != 0 &&
           (left.frameId & 1) == 0 && (right.frameId & 1) == 1 && left.frameId / 2 == right.frameId / 2 &&
           left.width == right.width && left.height == right.height && left.stride == right.stride &&
           TickGap(left.tick, right.tick) <= 100;
}

template <class Metadata> struct CommittedFrames {
    enum class Mode { Empty, Scene, Panel };
    Mode mode = Mode::Empty;
    Metadata metadata[2]{};
    std::int32_t sequence[2]{};

    void Reset() { *this = {}; }
    bool IsStereo() const { return mode == Mode::Scene; }
    bool IsPanel() const { return mode == Mode::Panel; }
    bool SameStereo(const Metadata& left, const Metadata& right, std::int32_t leftSequence,
                    std::int32_t rightSequence) const {
        return IsStereo() && sequence[0] == leftSequence && sequence[1] == rightSequence &&
               metadata[0].frameId == left.frameId && metadata[1].frameId == right.frameId;
    }
    bool SamePanel(const Metadata& panel, std::int32_t panelSequence) const {
        return IsPanel() && sequence[0] == panelSequence && metadata[0].frameId == panel.frameId;
    }
    bool CommitStereo(const Metadata& left, const Metadata& right, std::int32_t leftSequence,
                      std::int32_t rightSequence, std::uint32_t sceneKind) {
        if (!Matches(left, right, sceneKind))
            return false;
        metadata[0] = left;
        metadata[1] = right;
        sequence[0] = leftSequence;
        sequence[1] = rightSequence;
        mode = Mode::Scene;
        return true;
    }
    void CommitPanel(const Metadata& panel, std::int32_t panelSequence) {
        Reset();
        metadata[0] = panel;
        sequence[0] = panelSequence;
        mode = Mode::Panel;
    }
    double SensorTime() const {
        return IsStereo() ? std::min(metadata[0].sensorTime, metadata[1].sensorTime) : 0;
    }
};
} // namespace StereoPair
