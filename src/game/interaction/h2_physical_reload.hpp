#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace H2PhysicalReload {
constexpr int MaxReserve = 1000000;
struct Ammo {
    int loaded = 0, reserve = 0, capacity = 0;
    bool chamber = false, infinite = false;
};
// A stock Silverballer may still report the combined load of two
// magazines after pickup. Only ejection may transfer this surplus.
inline bool Ejectable(const Ammo& a, std::string_view model) {
    if (a.loaded < 0 || a.capacity < 1 || a.capacity > 2048)
        return false;
    if (a.loaded <= a.capacity + 1)
        return true;
    return a.capacity == 7 && a.loaded <= 2 * a.capacity &&
           (model == "GunHardballer" || model == "GunHardballerSilenced");
}
inline Ammo Eject(Ammo before) {
    const int chamber = before.chamber ? 1 : 0;
    if (!before.infinite)
        before.reserve += std::max(0, before.loaded - chamber);
    before.loaded = chamber;
    return before;
}
inline bool Insert(Ammo before, Ammo& after) {
    if (before.loaded != (before.chamber ? 1 : 0) || (!before.infinite && before.reserve <= 0) ||
        before.capacity < 1)
        return false;
    const int transfer = before.infinite ? before.capacity : std::min(before.capacity, before.reserve);
    after = before;
    after.loaded += transfer;
    if (!before.infinite)
        after.reserve -= transfer;
    return true;
}
inline Ammo Rack(Ammo before) {
    if (before.chamber && before.loaded > 0)
        --before.loaded;
    before.chamber = before.loaded > 0;
    return before;
}
inline int LoadLoose(Ammo& ammo, int limit, bool ready) {
    const int rounds =
        std::max(0, std::min({limit, ammo.capacity - ammo.loaded, ammo.infinite ? limit : ammo.reserve}));
    ammo.loaded += rounds;
    if (!ammo.infinite)
        ammo.reserve -= rounds;
    if (rounds && ready)
        ammo.chamber = true;
    return rounds;
}

enum class Gesture { Idle, Magazine, Action };
enum class Command { None, Insert, Rack };
struct Input {
    std::uint32_t tick = 0;
    float grip = 0, actionProjection = 0, actionTravel = 0;
    bool atPouch = false, atReceiver = false, atAction = false, haveReserve = false;
    bool loose = false, nearReceiver = false;
};
struct Result {
    Command command = Command::None;
    bool claimed = false, tookMagazine = false;
};

class State {
  public:
    void Ejected() {
        detached_ = true;
        CancelGrip();
    }
    void Inserted(bool chamber) {
        detached_ = false;
        actionRequired_ = !chamber;
    }
    void Racked() { actionRequired_ = false; }
    bool Detached() const { return detached_; }
    bool ActionRequired() const { return actionRequired_; }
    Gesture Holding() const { return holding_; }
    float Pull() const { return pull_; }

    // A positive dock survives the small withdrawal between feeling the
    // snap and releasing Grip. A missed approach never starts this timer.
    bool Docked() const { return docked_; }
    void CancelGrip() {
        docked_ = false;
        holding_ = Gesture::Idle;
        armed_ = false;
        endReached_ = false;
        pull_ = 0.f;
    }
    bool TrackingGap(std::uint32_t tick) {
        if (tick - sample_ > 900u)
            CancelGrip();
        return holding_ != Gesture::Idle;
    }

    Result Step(const Input& in) {
        sample_ = in.tick;
        if (!std::isfinite(in.grip) || in.grip < 0.f || in.grip > 1.01f) {
            CancelGrip();
            return {};
        }
        if (holding_ == Gesture::Magazine) {
            if (in.atReceiver) {
                docked_ = true;
                lastDock_ = in.tick;
            } else if (in.loose || !in.nearReceiver || in.tick - lastDock_ > 260u)
                docked_ = false;
        }
        if (in.grip <= .25f) {
            Command command = Command::None;
            if (holding_ == Gesture::Magazine && docked_)
                command = Command::Insert;
            if (holding_ == Gesture::Action &&
                (endReached_ ||
                 (validAction(in) && actionStart_ - in.actionProjection >= .91f * in.actionTravel)))
                command = Command::Rack;
            CancelGrip();
            armed_ = true;
            return {command, command != Command::None, false};
        }
        if (holding_ == Gesture::Action) {
            if (!validAction(in)) {
                CancelGrip();
                return {};
            }
            pull_ = std::clamp(actionStart_ - in.actionProjection, 0.f, in.actionTravel);
            endReached_ |= pull_ >= .91f * in.actionTravel;
            if (endReached_ && pull_ < .18f * in.actionTravel) {
                CancelGrip();
                return {Command::Rack, true, false};
            }
            return {Command::None, true, false};
        }
        if (holding_ == Gesture::Magazine)
            return {Command::None, true, false};
        if (!armed_ || in.grip < .65f)
            return {};
        armed_ = false;
        if ((detached_ || in.loose) && in.atPouch && in.haveReserve) {
            holding_ = Gesture::Magazine;
            return {Command::None, true, true};
        }
        if (in.atAction && validAction(in)) {
            holding_ = Gesture::Action;
            actionStart_ = in.actionProjection;
            return {Command::None, true, false};
        }
        return {};
    }

  private:
    static bool validAction(const Input& in) {
        return std::isfinite(in.actionProjection) && std::isfinite(in.actionTravel) && in.actionTravel > 0.f;
    }
    Gesture holding_ = Gesture::Idle;
    std::uint32_t sample_ = 0, lastDock_ = 0;
    bool docked_ = false;
    float actionStart_ = 0.f, pull_ = 0.f;
    bool armed_ = false, detached_ = false, actionRequired_ = false, endReached_ = false;
};
} // namespace H2PhysicalReload
