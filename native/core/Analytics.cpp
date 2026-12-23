#include "Analytics.hpp"

#include <algorithm>
#include <ctime>
#include <numeric>
#include <tuple>

namespace activity {
namespace {

std::tm localParts(TimePoint point) {
    const auto value = Clock::to_time_t(point);
    std::tm parts{};
#if defined(_WIN32)
    localtime_s(&parts, &value);
#else
    if (const auto* result = std::localtime(&value)) parts = *result;
#endif
    return parts;
}

std::string normalizeExcluded(const std::string& value) {
    return Categorizer::normalize(value);
}

template <typename Callback>
void forEachLocalHour(TimePoint start, TimePoint end, Callback callback) {
    auto cursor = start;
    while (cursor < end) {
        auto parts = localParts(cursor);
        const int hour = parts.tm_hour;
        parts.tm_min = 0;
        parts.tm_sec = 0;
        // Keep tm_isdst from localtime: this preserves the repeated hour at the autumn DST transition.
        parts.tm_hour += 1;
        auto next = Clock::from_time_t(std::mktime(&parts));
        if (next <= cursor) next = cursor + std::chrono::hours(1);
        const auto pieceEnd = std::min(end, next);
        if (pieceEnd <= cursor) break;
        callback(cursor, pieceEnd, localParts(cursor));
        cursor = pieceEnd;
        (void)hour;
    }
}

} // namespace

PeriodAnalytics AnalyticsCalculator::compute(
    const std::vector<Segment>& segments, TimePoint from, TimePoint to,
    const AnalyticsOptions& options) {
    PeriodAnalytics result;
    if (to <= from) return result;

    std::unordered_set<std::string> excluded;
    for (const auto& process : options.excludedProcesses)
        excluded.insert(normalizeExcluded(process));
    Categorizer categorizer(options.categoryRules, options.manualCategories);

    std::vector<Segment> ordered;
    ordered.reserve(segments.size());
    for (const auto& segment : segments) {
        const auto start = std::max(segment.start, from);
        const auto end = std::min(segment.end, to);
        if (end <= start) continue;
        if (segment.state == State::Active && segment.processName &&
            excluded.contains(normalizeExcluded(*segment.processName))) continue;
        auto clipped = segment;
        clipped.start = start;
        clipped.end = end;
        ordered.push_back(std::move(clipped));
    }
    std::stable_sort(ordered.begin(), ordered.end(), [](const Segment& a, const Segment& b) {
        return a.start < b.start;
    });

    std::map<std::string, AppAnalytics> apps;
    std::optional<std::string> sessionProcess;
    TimePoint sessionEnd{};
    std::chrono::milliseconds sessionDuration{};
    std::chrono::milliseconds sessionTotal{};

    const auto flushSession = [&]() mutable {
        if (sessionProcess) {
            ++result.sessionCount;
            sessionTotal += sessionDuration;
        }
        sessionProcess.reset();
        sessionDuration = std::chrono::milliseconds{0};
    };

    for (const auto& segment : ordered) {
        const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(segment.end - segment.start);
        switch (segment.state) {
        case State::Idle:
            result.idle += duration;
            flushSession();
            continue;
        case State::Locked:
            result.locked += duration;
            flushSession();
            continue;
        case State::Sleep:
            result.sleep += duration;
            flushSession();
            continue;
        case State::Active:
            result.active += duration;
            break;
        }

        forEachLocalHour(segment.start, segment.end,
            [&](TimePoint, TimePoint pieceEnd, const std::tm& parts) {
                const auto pieceStart = std::max(segment.start,
                    Clock::from_time_t(std::mktime(const_cast<std::tm*>(&parts))));
                (void)pieceStart;
                const auto pieceDuration = std::chrono::duration_cast<std::chrono::milliseconds>(
                    pieceEnd - std::max(segment.start, segment.start));
                result.byHour[static_cast<std::size_t>(parts.tm_hour)] += pieceDuration;
                result.heatmap[static_cast<std::size_t>(parts.tm_wday)][static_cast<std::size_t>(parts.tm_hour)] += pieceDuration;
            });

        if (!segment.processName || segment.processName->empty()) {
            flushSession();
            continue;
        }

        const auto key = Categorizer::normalize(*segment.processName);
        const auto category = categorizer.categorize(segment.processName, segment.title);
        auto& app = apps[key];
        if (app.process.empty()) {
            app.process = *segment.processName;
            app.category = category;
        }
        app.duration += duration;
        result.byCategory[category] += duration;
        if (category == Categories::Work || category == Categories::Study || category == Categories::Programming)
            result.productive += duration;

        if (sessionProcess && Categorizer::normalize(*sessionProcess) == key && segment.start == sessionEnd) {
            sessionDuration += duration;
        } else {
            flushSession();
            sessionProcess = *segment.processName;
            sessionDuration = duration;
        }
        sessionEnd = segment.end;
    }
    flushSession();

    result.work = options.countIdleAsWork ? result.active + result.idle : result.active;
    result.appCount = apps.size();
    if (result.sessionCount > 0)
        result.averageSession = sessionTotal / static_cast<std::int64_t>(result.sessionCount);

    result.apps.reserve(apps.size());
    for (auto& [key, app] : apps) {
        (void)key;
        result.apps.push_back(std::move(app));
    }
    std::sort(result.apps.begin(), result.apps.end(), [](const AppAnalytics& a, const AppAnalytics& b) {
        if (a.duration != b.duration) return a.duration > b.duration;
        return a.process < b.process;
    });
    if (!result.apps.empty()) {
        result.topApp = result.apps.front().process;
        result.topAppTime = result.apps.front().duration;
    }

    std::chrono::milliseconds peak{};
    for (int hour = 0; hour < 24; ++hour) {
        const auto value = result.byHour[static_cast<std::size_t>(hour)];
        if (value > peak) {
            peak = value;
            result.peakHour = hour;
        }
    }
    return result;
}

std::optional<double> AnalyticsCalculator::percentChange(
    std::chrono::milliseconds current, std::chrono::milliseconds previous) noexcept {
    if (previous <= std::chrono::milliseconds::zero()) return std::nullopt;
    return (static_cast<double>(current.count()) - static_cast<double>(previous.count())) /
        static_cast<double>(previous.count()) * 100.0;
}

} // namespace activity
