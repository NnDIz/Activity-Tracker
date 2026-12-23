#include "../core/ActivityCore.hpp"
#include "../core/Categorizer.hpp"
#include "../core/CsvExporter.hpp"

#include <cassert>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace std::chrono_literals;
using activity::Segment;
using activity::SessionTracker;
using activity::State;
using activity::TimePoint;
using activity::WindowInfo;

static TimePoint at(int minutes) {
    return TimePoint{} + std::chrono::minutes(minutes);
}

static WindowInfo app(const char* process, const char* title = "") {
    return {process, title};
}

int main() {
    int passed = 0;
    auto test = [&](const char* name, auto fn) {
        try {
            fn();
            ++passed;
            std::cout << "PASS " << name << '\n';
        } catch (...) {
            std::cerr << "FAIL " << name << '\n';
            throw;
        }
    };

    test("title changes do not split process segment", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("chrome", "A"));
        tracker.foregroundChanged(app("chrome", "B"), at(5));
        tracker.stop(at(10));
        assert(out.size() == 1);
        assert(out[0].duration() == 10min);
    });

    test("switching process splits segment", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("chrome"));
        tracker.foregroundChanged(app("code"), at(5));
        tracker.stop(at(8));
        assert(out.size() == 2);
        assert(out[0].processName == "chrome");
        assert(out[1].processName == "code");
        assert(out[1].start == at(5));
    });

    test("idle threshold is applied at last input plus threshold", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.tick(at(3), 1min);
        tracker.tick(at(8), 6min);
        tracker.tick(at(20), 0min);
        tracker.stop(at(25));
        assert(out.size() == 3);
        assert(out[0].state == State::Active && out[0].end == at(7));
        assert(out[1].state == State::Idle && out[1].start == at(7) && out[1].end == at(20));
        assert(out[2].state == State::Active && out[2].processName == "code");
    });

    test("lock and unlock transitions", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.locked(at(3));
        tracker.unlocked(at(10));
        tracker.stop(at(12));
        assert(out.size() == 3);
        assert(out[1].state == State::Locked && out[1].start == at(3) && out[1].end == at(10));
    });

    test("sleep and resume transitions", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.suspending(at(5));
        tracker.resumed(at(60));
        tracker.stop(at(65));
        assert(out.size() == 3);
        assert(out[1].state == State::Sleep && out[1].duration() == 55min);
        assert(out[2].state == State::Active);
    });

    test("pause excludes paused time", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.pause(at(4));
        tracker.resumeTracking(at(10));
        tracker.stop(at(12));
        assert(out.size() == 2);
        assert(out[0].end == at(4));
        assert(out[1].start == at(10));
    });

    test("backward clock movement is clamped", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("first"));
        tracker.foregroundChanged(app("second"), at(-1));
        tracker.stop(at(5));
        assert(out.size() == 1);
        assert(out[0].processName == "second");
        assert(out[0].duration() == 5min);
    });

    test("flush emits partial segment and continues", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.flush(at(5));
        tracker.stop(at(8));
        assert(out.size() == 2);
        assert(out[0].end == at(5));
        assert(out[1].start == at(5) && out[1].end == at(8));
    });

    test("starting a new run resets lock, sleep and pause state", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("first"));
        tracker.locked(at(1));
        tracker.stop(at(2));
        tracker.start(at(10), app("second"));
        tracker.stop(at(12));
        assert(out.size() == 3);
        assert(out[1].state == State::Locked);
        assert(out[2].state == State::Active && out[2].processName == "second");
        assert(out[2].start == at(10) && out[2].end == at(12));
    });

    test("process comparison is case insensitive", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("Chrome.exe"));
        tracker.foregroundChanged(app("chrome.exe"), at(5));
        tracker.stop(at(10));
        assert(out.size() == 1);
    });

    test("invalid threshold is rejected", [] {
        bool thrown = false;
        try {
            SessionTracker tracker(0min, [](const Segment&) {});
        } catch (const std::invalid_argument&) {
            thrown = true;
        }
        assert(thrown);
    });

    test("builtin categorization and process normalization", [] {
        activity::Categorizer c;
        assert(c.categorize(std::string("Chrome.exe"), std::nullopt) == activity::Categories::Browsers);
        assert(c.categorize(std::string("code"), std::nullopt) == activity::Categories::Programming);
        assert(c.categorize(std::string("unknown-app"), std::nullopt) == activity::Categories::Other);
    });

    test("manual category overrides user rules and builtins", [] {
        std::vector<activity::CategoryRule> rules{
            {std::string("chrome"), std::string("youtube"), activity::Categories::Entertainment, 5}
        };
        activity::Categorizer fromRules(rules);
        assert(fromRules.categorize(std::string("chrome"), std::string("Cats - YouTube")) == activity::Categories::Entertainment);
        assert(fromRules.categorize(std::string("chrome"), std::string("Docs")) == activity::Categories::Browsers);

        std::unordered_map<std::string, std::string> manual{{"chrome.exe", activity::Categories::Work}};
        activity::Categorizer withManual(rules, manual);
        assert(withManual.categorize(std::string("chrome"), std::string("Cats - YouTube")) == activity::Categories::Work);
    });

    test("CSV escapes separators and quotes", [] {
        assert(activity::CsvExporter::escape("a;b") == "\"a;b\"");
        assert(activity::CsvExporter::escape("say \"hi\"") == "\"say \"\"hi\"\"\"");
    });

    test("CSV formula injection guard handles leading whitespace", [] {
        assert(activity::CsvExporter::escape("=cmd") == "'=cmd");
        assert(activity::CsvExporter::escape("  =cmd") == "  '=cmd");
        assert(activity::CsvExporter::escape("\t+SUM(A1)") == "\t'+SUM(A1)");
    });

    std::cout << passed << " native core tests passed\n";
    return 0;
}
