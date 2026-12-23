#pragma once

#ifdef _WIN32

#include "../../core/ActivityCore.hpp"

#include <chrono>
#include <optional>

namespace activity::windows {

struct SystemSample {
    std::optional<WindowInfo> foreground;
    std::chrono::milliseconds idleDuration{0};
};

/// Read-only Windows sampler. It does not install hooks, capture keystrokes,
/// inspect clipboard contents, or collect screenshots.
class WindowsActivityCollector {
public:
    // Window titles can contain private document or message text. Collection is opt-in.
    explicit WindowsActivityCollector(bool collectWindowTitles = false) noexcept
        : collectWindowTitles_(collectWindowTitles) {}

    [[nodiscard]] SystemSample sample() const;
    [[nodiscard]] static std::chrono::milliseconds idleDuration();
    [[nodiscard]] static std::optional<WindowInfo> foregroundWindow(bool includeTitle = false);

private:
    bool collectWindowTitles_{false};
};

} // namespace activity::windows

#endif // _WIN32
