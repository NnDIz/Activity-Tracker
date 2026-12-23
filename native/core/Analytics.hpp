#pragma once

#include "ActivityCore.hpp"
#include "Categorizer.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace activity {

struct AnalyticsOptions {
    bool countIdleAsWork{false};
    std::unordered_set<std::string> excludedProcesses;
    std::vector<CategoryRule> categoryRules;
    std::unordered_map<std::string, std::string> manualCategories;
};

struct AppAnalytics {
    std::string process;
    std::string category;
    std::chrono::milliseconds duration{};
};

struct PeriodAnalytics {
    std::chrono::milliseconds active{}, idle{}, locked{}, sleep{}, work{}, productive{};
    std::size_t appCount{0}, sessionCount{0};
    std::optional<std::string> topApp;
    std::chrono::milliseconds topAppTime{}, averageSession{};
    std::optional<int> peakHour;
    std::array<std::chrono::milliseconds, 24> byHour{};
    std::array<std::array<std::chrono::milliseconds, 24>, 7> heatmap{};
    std::map<std::string, std::chrono::milliseconds> byCategory;
    std::vector<AppAnalytics> apps;
};

class AnalyticsCalculator {
public:
    [[nodiscard]] static PeriodAnalytics compute(
        const std::vector<Segment>& segments, TimePoint from, TimePoint to,
        const AnalyticsOptions& options = {});
    [[nodiscard]] static std::optional<double> percentChange(
        std::chrono::milliseconds current, std::chrono::milliseconds previous) noexcept;
};

} // namespace activity
