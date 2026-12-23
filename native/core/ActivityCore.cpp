#include "ActivityCore.hpp"

#include <stdexcept>
#include <cctype>
#include <utility>

namespace activity {

SessionTracker::SessionTracker(Duration idleThreshold, Sink sink)
    : sink_(std::move(sink)), idleThreshold_(idleThreshold) {
    if (idleThreshold_ <= Duration::zero()) {
        throw std::invalid_argument("idle threshold must be positive");
    }
    if (!sink_) {
        throw std::invalid_argument("segment sink must be callable");
    }
}

TimePoint SessionTracker::normalize(TimePoint at) {
    if (at < lastAt_) return lastAt_;
    lastAt_ = at;
    return at;
}

State SessionTracker::currentState() const noexcept {
    if (suspended_) return State::Sleep;
    if (locked_) return State::Locked;
    if (idleExceeded_) return State::Idle;
    return State::Active;
}

void SessionTracker::start(TimePoint now, std::optional<WindowInfo> window) {
    if (started_ && open_) {
        now = normalize(now);
        closeAt(now);
    }
    lastAt_ = now;
    // A new run must not inherit transient state from a previous run.
    started_ = true;
    paused_ = false;
    locked_ = false;
    suspended_ = false;
    idleExceeded_ = false;
    open_ = false;
    window_ = std::move(window);
    segmentStart_ = now;
    apply(now);
}

void SessionTracker::stop(TimePoint now) {
    now = normalize(now);
    closeAt(now);
    started_ = false;
}

void SessionTracker::foregroundChanged(std::optional<WindowInfo> window, TimePoint now) {
    now = normalize(now);
    window_ = std::move(window);
    apply(now);
}

void SessionTracker::tick(TimePoint now, Duration idleDuration) {
    now = normalize(now);
    if (!started_ || paused_) return;

    const bool exceeded = idleDuration >= idleThreshold_;
    if (exceeded == idleExceeded_) return;

    idleExceeded_ = exceeded;
    // Idle begins at last input + threshold; it ends at the last input time.
    TimePoint at = exceeded ? now - idleDuration + idleThreshold_ : now - idleDuration;
    if (open_ && at < segmentStart_) at = segmentStart_;
    if (at > now) at = now;
    apply(at);
}

void SessionTracker::locked(TimePoint now) {
    now = normalize(now);
    locked_ = true;
    apply(now);
}

void SessionTracker::unlocked(TimePoint now) {
    now = normalize(now);
    locked_ = false;
    idleExceeded_ = false;
    apply(now);
}

void SessionTracker::suspending(TimePoint now) {
    now = normalize(now);
    suspended_ = true;
    apply(now);
}

void SessionTracker::resumed(TimePoint now) {
    now = normalize(now);
    suspended_ = false;
    idleExceeded_ = false;
    apply(now);
}

void SessionTracker::pause(TimePoint now) {
    now = normalize(now);
    closeAt(now);
    paused_ = true;
}

void SessionTracker::resumeTracking(TimePoint now) {
    now = normalize(now);
    if (!started_) return;
    paused_ = false;
    idleExceeded_ = false;
    apply(now);
}

void SessionTracker::flush(TimePoint now) {
    now = normalize(now);
    if (!open_ || now <= segmentStart_) return;
    sink_(Segment{segmentStart_, now, currentState_, currentProcess_, currentTitle_});
    segmentStart_ = now;
}

void SessionTracker::apply(TimePoint at) {
    if (!started_ || paused_) return;

    const State nextState = currentState();
    const std::optional<std::string> process =
        nextState == State::Active && window_ ? std::optional<std::string>(window_->processName) : std::nullopt;

    if (open_) {
        const auto sameProcess = [&]() {
            if (!process || !currentProcess_) return process.has_value() == currentProcess_.has_value();
            if (process->size() != currentProcess_->size()) return false;
            for (std::size_t i = 0; i < process->size(); ++i) {
                const auto a = static_cast<unsigned char>((*process)[i]);
                const auto b = static_cast<unsigned char>((*currentProcess_)[i]);
                if (std::tolower(a) != std::tolower(b)) return false;
            }
            return true;
        }();
        if (nextState == currentState_ && sameProcess) {
            // Keep one duration segment per process/state, but refresh optional metadata.
            // A later flush then persists the latest title instead of a stale first title.
            currentTitle_ = nextState == State::Active && window_
                ? std::optional<std::string>(window_->title)
                : std::nullopt;
            return;
        }
        closeAt(at);
    }

    if (at < segmentStart_) at = segmentStart_;
    segmentStart_ = at;
    currentState_ = nextState;
    currentProcess_ = process;
    currentTitle_ = nextState == State::Active && window_
        ? std::optional<std::string>(window_->title)
        : std::nullopt;
    open_ = true;
}

void SessionTracker::closeAt(TimePoint at) {
    if (!open_) return;
    if (at < segmentStart_) at = segmentStart_;
    if (at > segmentStart_) {
        sink_(Segment{segmentStart_, at, currentState_, currentProcess_, currentTitle_});
    }
    segmentStart_ = at;
    open_ = false;
}

} // namespace activity
