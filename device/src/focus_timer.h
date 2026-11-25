#pragma once

#include "activities.h"

namespace tomato {
class FocusTimer {
public:
    enum class State { Ready, Running, Completed, Stopped };

    State state() const { return state_; }
    uint32_t actualSeconds() const { return actualSeconds_; }
    const Activities::Activity &activity() const { return activity_; }

    void setActivity(const Activities::Activity &activity) {
        if (state_ == State::Running) return;
        activity_ = activity;
        state_ = State::Ready;
    }

    void startOrStop(uint32_t now) {
        if (state_ == State::Running) {
            finish(now);
        } else if (activity().seconds > 0) {
            startedAt_ = now;
            actualSeconds_ = 0;
            state_ = State::Running;
        }
    }

    uint32_t remaining(uint32_t now) const {
        if (state_ == State::Completed) return 0;
        if (state_ != State::Running) return activity().seconds;
        const uint32_t elapsed = (now - startedAt_) / 1000;
        return elapsed < activity().seconds ? activity().seconds - elapsed : 0;
    }

    void tick(uint32_t now) {
        if (state_ == State::Running && remaining(now) == 0) finish(now);
    }

private:
    void finish(uint32_t now) {
        const auto left = remaining(now);
        actualSeconds_ = activity().seconds - left;
        state_ = left == 0 ? State::Completed : State::Stopped;
    }

    uint32_t startedAt_ = 0, actualSeconds_ = 0;
    Activities::Activity activity_;
    State state_ = State::Ready;
};
}
