#include "../core/ActivityCore.hpp"
#include "../core/Categorizer.hpp"
#include "../core/CsvExporter.hpp"
#include "../core/ActivityDatabase.hpp"
#include "../core/Analytics.hpp"

#include <chrono>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <stdexcept>
#include <sqlite3.h>
#include <vector>

using namespace std::chrono_literals;

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error("CHECK failed: " #condition); } while (false)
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
        CHECK(out.size() == 1);
        CHECK(out[0].duration() == 10min);
    });

    test("same-process title metadata refreshes without splitting duration", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("chrome", "First title"));
        tracker.foregroundChanged(app("chrome", "Latest title"), at(5));
        tracker.flush(at(8));
        tracker.stop(at(10));
        CHECK(out.size() == 2);
        CHECK(out[0].start == at(0) && out[0].end == at(8));
        CHECK(out[0].title == "Latest title");
        CHECK(out[1].start == at(8) && out[1].end == at(10));
    });

    test("starting an already running tracker closes the previous segment", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("first"));
        tracker.start(at(5), app("second"));
        tracker.stop(at(9));
        CHECK(out.size() == 2);
        CHECK(out[0].processName == "first" && out[0].end == at(5));
        CHECK(out[1].processName == "second" && out[1].start == at(5));
    });

    test("switching process splits segment", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("chrome"));
        tracker.foregroundChanged(app("code"), at(5));
        tracker.stop(at(8));
        CHECK(out.size() == 2);
        CHECK(out[0].processName == "chrome");
        CHECK(out[1].processName == "code");
        CHECK(out[1].start == at(5));
    });

    test("idle threshold is applied at last input plus threshold", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.tick(at(3), 1min);
        tracker.tick(at(8), 6min);
        tracker.tick(at(20), 0min);
        tracker.stop(at(25));
        CHECK(out.size() == 3);
        CHECK(out[0].state == State::Active && out[0].end == at(7));
        CHECK(out[1].state == State::Idle && out[1].start == at(7) && out[1].end == at(20));
        CHECK(out[2].state == State::Active && out[2].processName == "code");
    });

    test("lock and unlock transitions", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.locked(at(3));
        tracker.unlocked(at(10));
        tracker.stop(at(12));
        CHECK(out.size() == 3);
        CHECK(out[1].state == State::Locked && out[1].start == at(3) && out[1].end == at(10));
    });

    test("sleep and resume transitions", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.suspending(at(5));
        tracker.resumed(at(60));
        tracker.stop(at(65));
        CHECK(out.size() == 3);
        CHECK(out[1].state == State::Sleep && out[1].duration() == 55min);
        CHECK(out[2].state == State::Active);
    });

    test("pause excludes paused time", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.pause(at(4));
        tracker.resumeTracking(at(10));
        tracker.stop(at(12));
        CHECK(out.size() == 2);
        CHECK(out[0].end == at(4));
        CHECK(out[1].start == at(10));
    });

    test("backward clock movement is clamped", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("first"));
        tracker.foregroundChanged(app("second"), at(-1));
        tracker.stop(at(5));
        CHECK(out.size() == 1);
        CHECK(out[0].processName == "second");
        CHECK(out[0].duration() == 5min);
    });

    test("flush emits partial segment and continues", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("code"));
        tracker.flush(at(5));
        tracker.stop(at(8));
        CHECK(out.size() == 2);
        CHECK(out[0].end == at(5));
        CHECK(out[1].start == at(5) && out[1].end == at(8));
    });

    test("starting a new run resets lock, sleep and pause state", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("first"));
        tracker.locked(at(1));
        tracker.stop(at(2));
        tracker.start(at(10), app("second"));
        tracker.stop(at(12));
        CHECK(out.size() == 3);
        CHECK(out[1].state == State::Locked);
        CHECK(out[2].state == State::Active && out[2].processName == "second");
        CHECK(out[2].start == at(10) && out[2].end == at(12));
    });

    test("process comparison is case insensitive", [] {
        std::vector<Segment> out;
        SessionTracker tracker(5min, [&](const Segment& s) { out.push_back(s); });
        tracker.start(at(0), app("Chrome.exe"));
        tracker.foregroundChanged(app("chrome.exe"), at(5));
        tracker.stop(at(10));
        CHECK(out.size() == 1);
    });

    test("invalid threshold is rejected", [] {
        bool thrown = false;
        try {
            SessionTracker tracker(0min, [](const Segment&) {});
        } catch (const std::invalid_argument&) {
            thrown = true;
        }
        CHECK(thrown);
    });

    test("builtin categorization and process normalization", [] {
        activity::Categorizer c;
        CHECK(c.categorize(std::string("Chrome.exe"), std::nullopt) == activity::Categories::Browsers);
        CHECK(c.categorize(std::string("code"), std::nullopt) == activity::Categories::Programming);
        CHECK(c.categorize(std::string("unknown-app"), std::nullopt) == activity::Categories::Other);
    });

    test("manual category overrides user rules and builtins", [] {
        std::vector<activity::CategoryRule> rules{
            {std::string("chrome"), std::string("youtube"), activity::Categories::Entertainment, 5}
        };
        activity::Categorizer fromRules(rules);
        CHECK(fromRules.categorize(std::string("chrome"), std::string("Cats - YouTube")) == activity::Categories::Entertainment);
        CHECK(fromRules.categorize(std::string("chrome"), std::string("Docs")) == activity::Categories::Browsers);

        std::unordered_map<std::string, std::string> manual{{"chrome.exe", activity::Categories::Work}};
        activity::Categorizer withManual(rules, manual);
        CHECK(withManual.categorize(std::string("chrome"), std::string("Cats - YouTube")) == activity::Categories::Work);
    });

    test("CSV escapes separators and quotes", [] {
        CHECK(activity::CsvExporter::escape("a;b") == "\"a;b\"");
        CHECK(activity::CsvExporter::escape("say \"hi\"") == "\"say \"\"hi\"\"\"");
    });

    test("CSV formula injection guard handles leading whitespace", [] {
        CHECK(activity::CsvExporter::escape("=cmd") == "'=cmd");
        CHECK(activity::CsvExporter::escape("  =cmd") == "  '=cmd");
        CHECK(activity::CsvExporter::escape("\t+SUM(A1)") == "\t'+SUM(A1)");
    });

    test("SQLite persistence, range query and retention", [] {
        const auto path = std::filesystem::temp_directory_path() / "activity_tracker_native_core_test.sqlite";
        std::error_code ec;
        std::filesystem::remove(path, ec);
        std::filesystem::remove(path.string() + "-wal", ec);
        std::filesystem::remove(path.string() + "-shm", ec);
        {
            activity::ActivityDatabase db(path);
            std::vector<Segment> batch{
                Segment{at(0), at(3), State::Active, std::string("code"), std::string("editor")},
                Segment{at(3), at(5), State::Idle, std::nullopt, std::nullopt}
            };
            db.appendBatch(batch);
            CHECK(db.integrityCheck() == "ok");
            auto loaded = db.load(at(1), at(4));
            CHECK(loaded.size() == 2);
            CHECK(loaded[0].processName == "code");
            CHECK(loaded[1].state == State::Idle);

            bool rejected = false;
            try {
                db.appendBatch({
                    Segment{at(5), at(6), State::Active, std::string("code"), std::nullopt},
                    Segment{at(8), at(8), State::Active, std::string("broken"), std::nullopt}
                });
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            CHECK(rejected);
            CHECK(db.load(at(0), at(10)).size() == 2); // transaction rolled back

            CHECK(db.deleteBefore(at(3)) == 1);
            CHECK(db.load(at(0), at(10)).size() == 1);
            CHECK(db.segmentCount() == 1);
            CHECK(!db.getSetting("retentionDays").has_value());
            db.setSetting("retentionDays", "90");
            CHECK(db.getSetting("retentionDays") == std::optional<std::string>("90"));
            db.setSetting("retentionDays", "30");
            CHECK(db.getSetting("retentionDays") == std::optional<std::string>("30"));
            CHECK(db.clearAll() == 1);
            CHECK(db.segmentCount() == 0);
            CHECK(db.getSetting("retentionDays") == std::optional<std::string>("30"));
        }
        std::filesystem::remove(path, ec);
        std::filesystem::remove(path.string() + "-wal", ec);
        std::filesystem::remove(path.string() + "-shm", ec);
    });

    test("SQLite backup and restore preserve data and settings", [] {
        const auto root = std::filesystem::temp_directory_path();
        const auto livePath = root / "activity_tracker_backup_live.sqlite";
        const auto backupPath = root / "activity_tracker_backup_copy.sqlite";
        const auto corruptPath = root / "activity_tracker_backup_corrupt.sqlite";
        std::error_code ec;
        for (const auto& path : {livePath, backupPath, corruptPath}) {
            std::filesystem::remove(path, ec);
            std::filesystem::remove(path.string() + "-wal", ec);
            std::filesystem::remove(path.string() + "-shm", ec);
        }
        {
            activity::ActivityDatabase live(livePath);
            live.append(Segment{at(0), at(15), State::Active, std::string("code"), std::string("Project")});
            live.setSetting("retentionDays", "90");
            live.setSetting("excludedProcesses", "[\"game.exe\"]");
            { std::ofstream previousBackup(backupPath, std::ios::binary); previousBackup << "old incomplete backup"; }
            live.backupTo(backupPath);
            CHECK(std::filesystem::exists(backupPath));

            live.clearAll();
            live.setSetting("retentionDays", "30");
            CHECK(live.segmentCount() == 0);
            live.restoreFrom(backupPath);
            CHECK(live.integrityCheck() == "ok");
            CHECK(live.segmentCount() == 1);
            CHECK(live.load(at(0), at(20)).front().processName == "code");
            CHECK(live.getSetting("retentionDays") == std::optional<std::string>("90"));
            CHECK(live.getSetting("excludedProcesses") == std::optional<std::string>("[\"game.exe\"]"));

            bool sameFileRejected = false;
            try { live.restoreFrom(livePath); }
            catch (const std::invalid_argument&) { sameFileRejected = true; }
            CHECK(sameFileRejected);
        }
        {
            std::ofstream corrupt(corruptPath, std::ios::binary);
            corrupt << "not a SQLite database";
        }
        {
            activity::ActivityDatabase live(livePath);
            bool corruptRejected = false;
            try { live.restoreFrom(corruptPath); }
            catch (const std::runtime_error&) { corruptRejected = true; }
            CHECK(corruptRejected);
            CHECK(live.segmentCount() == 1);
            CHECK(live.getSetting("retentionDays") == std::optional<std::string>("90"));
        }
        for (const auto& path : {livePath, backupPath, corruptPath}) {
            std::filesystem::remove(path, ec);
            std::filesystem::remove(path.string() + "-wal", ec);
            std::filesystem::remove(path.string() + "-shm", ec);
        }
    });

    test("newer SQLite schema is rejected without downgrade", [] {
        const auto path = std::filesystem::temp_directory_path() / "activity_tracker_future_schema_test.sqlite";
        std::error_code ec;
        std::filesystem::remove(path, ec);
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(path.string().c_str(), &raw) == SQLITE_OK);
        CHECK(sqlite3_exec(raw, "PRAGMA user_version=3;", nullptr, nullptr, nullptr) == SQLITE_OK);
        CHECK(sqlite3_close(raw) == SQLITE_OK);

        bool rejected = false;
        try {
            activity::ActivityDatabase db(path);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        CHECK(rejected);

        CHECK(sqlite3_open(path.string().c_str(), &raw) == SQLITE_OK);
        sqlite3_stmt* statement = nullptr;
        CHECK(sqlite3_prepare_v2(raw, "PRAGMA user_version;", -1, &statement, nullptr) == SQLITE_OK);
        CHECK(sqlite3_step(statement) == SQLITE_ROW);
        CHECK(sqlite3_column_int(statement, 0) == 3);
        sqlite3_finalize(statement);
        CHECK(sqlite3_close(raw) == SQLITE_OK);
        std::filesystem::remove(path, ec);
    });

    test("analytics clips ranges, excludes processes and aggregates sessions", [] {
        std::vector<Segment> segments{
            Segment{at(0), at(60), State::Active, std::string("Chrome.exe"), std::string("Docs")},
            Segment{at(60), at(90), State::Active, std::string("chrome"), std::string("Mail")},
            Segment{at(90), at(120), State::Active, std::string("game.exe"), std::string("Game")},
            Segment{at(120), at(150), State::Idle, std::nullopt, std::nullopt}
        };
        activity::AnalyticsOptions options;
        options.countIdleAsWork = true;
        options.excludedProcesses.insert("GAME");
        const auto stats = activity::AnalyticsCalculator::compute(segments, at(30), at(150), options);
        CHECK(stats.active == 60min);
        CHECK(stats.idle == 30min);
        CHECK(stats.work == 90min);
        CHECK(stats.appCount == 1);
        CHECK(stats.sessionCount == 1);
        CHECK(stats.averageSession == 60min);
        CHECK(stats.topApp.has_value() && activity::Categorizer::normalize(*stats.topApp) == "chrome");
        CHECK(stats.topAppTime == 60min);
        CHECK(stats.byCategory.at(activity::Categories::Browsers) == 60min);
        CHECK(stats.peakHour.has_value());
        std::chrono::milliseconds hourlyTotal{};
        for (const auto value : stats.byHour) hourlyTotal += value;
        CHECK(hourlyTotal == 60min);
        std::chrono::milliseconds heatmapTotal{};
        for (const auto& day : stats.heatmap)
            for (const auto value : day) heatmapTotal += value;
        CHECK(heatmapTotal == 60min);
    });

    test("analytics applies title rules and case-insensitive manual categories", [] {
        std::vector<Segment> segments{
            Segment{at(0), at(10), State::Active, std::string("chrome.exe"), std::string("YouTube - music")}
        };
        activity::AnalyticsOptions options;
        options.categoryRules.push_back({std::string("chrome"), std::string("youtube"),
            activity::Categories::Entertainment, 10});
        const auto ruled = activity::AnalyticsCalculator::compute(segments, at(0), at(10), options);
        CHECK(ruled.byCategory.at(activity::Categories::Entertainment) == 10min);
        options.manualCategories.emplace("CHROME.EXE", activity::Categories::Work);
        const auto manual = activity::AnalyticsCalculator::compute(segments, at(0), at(10), options);
        CHECK(manual.byCategory.at(activity::Categories::Work) == 10min);
        CHECK(manual.productive == 10min);
    });

    test("analytics percent change handles zero baseline", [] {
        CHECK(!activity::AnalyticsCalculator::percentChange(10min, 0min).has_value());
        const auto change = activity::AnalyticsCalculator::percentChange(15min, 10min);
        CHECK(change.has_value() && *change == 50.0);
    });

    std::cout << passed << " native core tests passed\n";
    return 0;
}
