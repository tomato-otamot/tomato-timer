#pragma once

#include "activities.h"

namespace tomato {
class FocusTimer {
public:
    enum class State { Ready, Focus, ShortBreak, LongBreak, FocusStopped, BreakComplete };

    State state() const { return state_; }
    bool onBreak() const { return state_ == State::ShortBreak || state_ == State::LongBreak; }
    bool active() const { return state_ == State::Focus || onBreak(); }
    bool paused() const { return paused_; }
    uint32_t actualSeconds() const { return actualSeconds_; }
    uint32_t completedTomatoes() const { return completedTomatoes_; }
    const Activities::Activity &activity() const { return activity_; }

    void setActivity(const Activities::Activity &activity) {
        if (active()) return;
        if (activity_.id != activity.id || activity_.allGold != activity.allGold) completedTomatoes_ = 0;
        activity_ = activity;
        state_ = State::Ready;
    }

    void startPauseOrResume(uint32_t now) {
        if (active()) {
            if (paused_) startedAt_ += now - pausedAt_;
            else pausedAt_ = now;
            paused_ = !paused_;
        } else if (activity().tomatoTime > 0) {
            startedAt_ = now;
            actualSeconds_ = 0;
            state_ = State::Focus;
        }
    }

    void stop(uint32_t now) {
        if (state_ == State::Focus) finishFocus(now);
        else if (onBreak()) finishBreak();
        paused_ = false;
    }

    uint32_t phaseDuration() const {
        if (state_ == State::ShortBreak) return activity().shortBreak;
        if (state_ == State::LongBreak) return activity().longBreak;
        return activity().tomatoTime;
    }

    uint32_t remaining(uint32_t now) const {
        const uint32_t duration = phaseDuration();
        if (!active()) return duration;
        const uint32_t elapsed = ((paused_ ? pausedAt_ : now) - startedAt_) / 1000;
        return elapsed < duration ? duration - elapsed : 0;
    }

    void tick(uint32_t now) {
        if (active() && !paused_ && remaining(now) == 0) stop(now);
    }

private:
    void finishFocus(uint32_t now) {
        const auto left = remaining(now);
        actualSeconds_ = activity().tomatoTime - left;
        if (left > 0) {
            state_ = State::FocusStopped;
            return;
        }
        ++completedTomatoes_;
        state_ = completedTomatoes_ >= activity().allGold ? State::LongBreak : State::ShortBreak;
        startedAt_ = now;
    }

    void finishBreak() {
        if (state_ == State::LongBreak) completedTomatoes_ = 0;
        state_ = State::BreakComplete;
    }

    uint32_t startedAt_ = 0, pausedAt_ = 0, actualSeconds_ = 0, completedTomatoes_ = 0;
    bool paused_ = false;
    Activities::Activity activity_;
    State state_ = State::Ready;
};
}
