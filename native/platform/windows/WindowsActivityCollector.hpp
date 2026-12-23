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
    [[nodiscard]] SystemSample sample() const;
    [[nodiscard]] static std::chrono::milliseconds idleDuration();
    [[nodiscard]] static std::optional<WindowInfo> foregroundWindow();
};

} // namespace activity::windows

#endif // _WIN32
