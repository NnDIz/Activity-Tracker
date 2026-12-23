#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <string>

namespace activity {

using Clock = std::chrono::system_clock;
using TimePoint = Clock::time_point;
using Duration = Clock::duration;

enum class State { Active, Idle, Locked, Sleep };

struct WindowInfo {
    std::string processName;
    std::string title;
};

struct Segment {
    TimePoint start;
    TimePoint end;
    State state;
    std::optional<std::string> processName;
    std::optional<std::string> title;

    [[nodiscard]] Duration duration() const noexcept { return end - start; }
};

class SessionTracker {
public:
    using Sink = std::function<void(const Segment&)>;

    explicit SessionTracker(Duration idleThreshold, Sink sink);

    [[nodiscard]] bool isPaused() const noexcept { return paused_; }

    void start(TimePoint now, std::optional<WindowInfo> window);
    void stop(TimePoint now);
    void foregroundChanged(std::optional<WindowInfo> window, TimePoint now);
    void tick(TimePoint now, Duration idleDuration);
    void locked(TimePoint now);
    void unlocked(TimePoint now);
    void suspending(TimePoint now);
    void resumed(TimePoint now);
    void pause(TimePoint now);
    void resumeTracking(TimePoint now);
    void flush(TimePoint now);

private:
    TimePoint normalize(TimePoint at);
    [[nodiscard]] State currentState() const noexcept;
    void apply(TimePoint at);
    void closeAt(TimePoint at);

    Sink sink_;
    Duration idleThreshold_;
    bool started_{false};
    bool paused_{false};
    bool locked_{false};
    bool suspended_{false};
    bool idleExceeded_{false};
    bool open_{false};
    std::optional<WindowInfo> window_;
    TimePoint segmentStart_{};
    TimePoint lastAt_{};
    State currentState_{State::Active};
    std::optional<std::string> currentProcess_;
    std::optional<std::string> currentTitle_;
};

} // namespace activity
