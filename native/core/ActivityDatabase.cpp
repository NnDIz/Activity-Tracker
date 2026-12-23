#include "ActivityDatabase.hpp"

#include <sqlite3.h>

#include <chrono>
#include <stdexcept>
#include <string>
#include <utility>

namespace activity {
namespace {

[[noreturn]] void fail(sqlite3* db, const char* operation, int code) {
    const char* detail = db ? sqlite3_errmsg(db) : "database handle unavailable";
    throw std::runtime_error(std::string(operation) + " failed (" + std::to_string(code) + "): " + detail);
}

void execute(sqlite3* db, const char* sql) {
    char* error = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &error);
    if (rc != SQLITE_OK) {
        const std::string detail = error ? error : sqlite3_errmsg(db);
        sqlite3_free(error);
        throw std::runtime_error(std::string("SQLite statement failed: ") + detail);
    }
}

std::int64_t toMilliseconds(TimePoint value) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(value.time_since_epoch()).count();
}

TimePoint fromMilliseconds(std::int64_t value) {
    return TimePoint(std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(value)));
}

const char* stateName(State state) {
    switch (state) {
        case State::Active: return "active";
        case State::Idle: return "idle";
        case State::Locked: return "locked";
        case State::Sleep: return "sleep";
    }
    throw std::invalid_argument("unknown activity state");
}

State parseState(const unsigned char* value) {
    if (!value) throw std::runtime_error("database contains a null activity state");
    const std::string state(reinterpret_cast<const char*>(value));
    if (state == "active") return State::Active;
    if (state == "idle") return State::Idle;
    if (state == "locked") return State::Locked;
    if (state == "sleep") return State::Sleep;
    throw std::runtime_error("database contains an unknown activity state");
}

class Statement {
public:
    Statement(sqlite3* db, const char* sql) : db_(db) {
        const int rc = sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr);
        if (rc != SQLITE_OK) fail(db, "prepare", rc);
    }
    ~Statement() { if (stmt_) sqlite3_finalize(stmt_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    sqlite3_stmt* get() const noexcept { return stmt_; }
private:
    sqlite3* db_{};
    sqlite3_stmt* stmt_{};
};

void bindText(sqlite3* db, sqlite3_stmt* stmt, int index, const std::optional<std::string>& value) {
    const int rc = value
        ? sqlite3_bind_text(stmt, index, value->c_str(), static_cast<int>(value->size()), SQLITE_TRANSIENT)
        : sqlite3_bind_null(stmt, index);
    if (rc != SQLITE_OK) fail(db, "bind text", rc);
}

} // namespace

struct ActivityDatabase::Impl {
    sqlite3* db{nullptr};

    explicit Impl(const std::filesystem::path& filePath) {
        std::filesystem::create_directories(filePath.parent_path().empty()
            ? std::filesystem::current_path() : filePath.parent_path());
        const auto nativePath = filePath.u8string();
        const int rc = sqlite3_open_v2(nativePath.c_str(), &db,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
        if (rc != SQLITE_OK) {
            const std::string message = db ? sqlite3_errmsg(db) : "unable to allocate SQLite handle";
            if (db) sqlite3_close(db);
            db = nullptr;
            throw std::runtime_error("Unable to open activity database: " + message);
        }
        try {
            const int timeoutRc = sqlite3_busy_timeout(db, 5000);
            if (timeoutRc != SQLITE_OK) fail(db, "set busy timeout", timeoutRc);
            execute(db, "PRAGMA foreign_keys=ON;");
            execute(db, "PRAGMA journal_mode=WAL;");
            execute(db, "PRAGMA synchronous=NORMAL;");

            int schemaVersion = 0;
            {
                Statement versionQuery(db, "PRAGMA user_version;");
                const int versionRc = sqlite3_step(versionQuery.get());
                if (versionRc != SQLITE_ROW) fail(db, "read schema version", versionRc);
                schemaVersion = sqlite3_column_int(versionQuery.get(), 0);
            }
            if (schemaVersion > 2) {
                throw std::runtime_error("Activity database was created by a newer application version");
            }

            execute(db, "BEGIN IMMEDIATE;");
            try {
                execute(db,
                    "CREATE TABLE IF NOT EXISTS activity_segments ("
                    "id INTEGER PRIMARY KEY,"
                    "start_ms INTEGER NOT NULL,"
                    "end_ms INTEGER NOT NULL CHECK(end_ms > start_ms),"
                    "state TEXT NOT NULL CHECK(state IN ('active','idle','locked','sleep')),"
                    "process_name TEXT NULL,"
                    "window_title TEXT NULL"
                    ");"
                    "CREATE INDEX IF NOT EXISTS idx_activity_segments_start ON activity_segments(start_ms);"
                    "CREATE INDEX IF NOT EXISTS idx_activity_segments_end ON activity_segments(end_ms);"
                    "CREATE INDEX IF NOT EXISTS idx_activity_segments_process ON activity_segments(process_name,start_ms);"
                );
                execute(db,
                    "CREATE TABLE IF NOT EXISTS app_settings ("
                    "key TEXT PRIMARY KEY NOT NULL,"
                    "value TEXT NOT NULL"
                    ");");
                if (schemaVersion < 2) execute(db, "PRAGMA user_version=2;");
                execute(db, "COMMIT;");
            } catch (...) {
                try { execute(db, "ROLLBACK;"); } catch (...) {}
                throw;
            }
        } catch (...) {
            if (db) sqlite3_close(db);
            db = nullptr;
            throw;
        }
    }

    ~Impl() { if (db) sqlite3_close(db); }
};

ActivityDatabase::ActivityDatabase(const std::filesystem::path& filePath)
    : impl_(std::make_unique<Impl>(filePath)) {}
ActivityDatabase::~ActivityDatabase() = default;
ActivityDatabase::ActivityDatabase(ActivityDatabase&&) noexcept = default;
ActivityDatabase& ActivityDatabase::operator=(ActivityDatabase&&) noexcept = default;

void ActivityDatabase::append(const Segment& segment) {
    appendBatch({segment});
}

void ActivityDatabase::appendBatch(const std::vector<Segment>& segments) {
    if (segments.empty()) return;
    execute(impl_->db, "BEGIN IMMEDIATE;");
    try {
        Statement statement(impl_->db,
            "INSERT INTO activity_segments(start_ms,end_ms,state,process_name,window_title)"
            " VALUES(?,?,?,?,?);");
        auto* stmt = statement.get();
        for (const auto& segment : segments) {
            if (segment.end <= segment.start) throw std::invalid_argument("activity segment end must be after start");
            int bindRc = sqlite3_bind_int64(stmt, 1, toMilliseconds(segment.start));
            if (bindRc != SQLITE_OK) fail(impl_->db, "bind segment start", bindRc);
            bindRc = sqlite3_bind_int64(stmt, 2, toMilliseconds(segment.end));
            if (bindRc != SQLITE_OK) fail(impl_->db, "bind segment end", bindRc);
            bindRc = sqlite3_bind_text(stmt, 3, stateName(segment.state), -1, SQLITE_STATIC);
            if (bindRc != SQLITE_OK) fail(impl_->db, "bind segment state", bindRc);
            bindText(impl_->db, stmt, 4, segment.processName);
            bindText(impl_->db, stmt, 5, segment.title);
            const int rc = sqlite3_step(stmt);
            if (rc != SQLITE_DONE) fail(impl_->db, "insert activity segment", rc);
            const int resetRc = sqlite3_reset(stmt);
            if (resetRc != SQLITE_OK) fail(impl_->db, "reset insert statement", resetRc);
            const int clearRc = sqlite3_clear_bindings(stmt);
            if (clearRc != SQLITE_OK) fail(impl_->db, "clear insert bindings", clearRc);
        }
        execute(impl_->db, "COMMIT;");
    } catch (...) {
        try { execute(impl_->db, "ROLLBACK;"); } catch (...) {}
        throw;
    }
}

std::vector<Segment> ActivityDatabase::load(TimePoint from, TimePoint to) const {
    if (to <= from) throw std::invalid_argument("load range end must be after start");
    Statement statement(impl_->db,
        "SELECT start_ms,end_ms,state,process_name,window_title FROM activity_segments "
        "WHERE end_ms>? AND start_ms<? ORDER BY start_ms,id;");
    auto* stmt = statement.get();
    int bindRc = sqlite3_bind_int64(stmt, 1, toMilliseconds(from));
    if (bindRc != SQLITE_OK) fail(impl_->db, "bind range start", bindRc);
    bindRc = sqlite3_bind_int64(stmt, 2, toMilliseconds(to));
    if (bindRc != SQLITE_OK) fail(impl_->db, "bind range end", bindRc);

    std::vector<Segment> result;
    for (;;) {
        const int rc = sqlite3_step(stmt);
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) fail(impl_->db, "read activity segments", rc);
        const auto* process = sqlite3_column_text(stmt, 3);
        const auto* title = sqlite3_column_text(stmt, 4);
        result.push_back(Segment{
            fromMilliseconds(sqlite3_column_int64(stmt, 0)),
            fromMilliseconds(sqlite3_column_int64(stmt, 1)),
            parseState(sqlite3_column_text(stmt, 2)),
            process ? std::optional<std::string>(reinterpret_cast<const char*>(process)) : std::nullopt,
            title ? std::optional<std::string>(reinterpret_cast<const char*>(title)) : std::nullopt
        });
    }
    return result;
}

std::size_t ActivityDatabase::deleteBefore(TimePoint cutoff) {
    Statement statement(impl_->db, "DELETE FROM activity_segments WHERE end_ms<=?;");
    const int bindRc = sqlite3_bind_int64(statement.get(), 1, toMilliseconds(cutoff));
    if (bindRc != SQLITE_OK) fail(impl_->db, "bind retention cutoff", bindRc);
    const int rc = sqlite3_step(statement.get());
    if (rc != SQLITE_DONE) fail(impl_->db, "delete old activity segments", rc);
    return static_cast<std::size_t>(sqlite3_changes(impl_->db));
}


std::size_t ActivityDatabase::clearAll() {
    execute(impl_->db, "BEGIN IMMEDIATE;");
    try {
        execute(impl_->db, "DELETE FROM activity_segments;");
        const auto count = static_cast<std::size_t>(sqlite3_changes(impl_->db));
        execute(impl_->db, "COMMIT;");
        return count;
    } catch (...) {
        try { execute(impl_->db, "ROLLBACK;"); } catch (...) {}
        throw;
    }
}

std::size_t ActivityDatabase::segmentCount() const {
    Statement statement(impl_->db, "SELECT COUNT(*) FROM activity_segments;");
    const int rc = sqlite3_step(statement.get());
    if (rc != SQLITE_ROW) fail(impl_->db, "count activity segments", rc);
    return static_cast<std::size_t>(sqlite3_column_int64(statement.get(), 0));
}

std::optional<std::string> ActivityDatabase::getSetting(const std::string& key) const {
    Statement statement(impl_->db, "SELECT value FROM app_settings WHERE key=?;");
    const int bindRc = sqlite3_bind_text(statement.get(), 1, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    if (bindRc != SQLITE_OK) fail(impl_->db, "bind setting key", bindRc);
    const int rc = sqlite3_step(statement.get());
    if (rc == SQLITE_DONE) return std::nullopt;
    if (rc != SQLITE_ROW) fail(impl_->db, "read setting", rc);
    const auto* value = sqlite3_column_text(statement.get(), 0);
    return value ? std::optional<std::string>(reinterpret_cast<const char*>(value)) : std::nullopt;
}

void ActivityDatabase::setSetting(const std::string& key, const std::string& value) {
    if (key.empty() || key.size() > 128 || value.size() > 4096)
        throw std::invalid_argument("invalid setting key or value size");
    Statement statement(impl_->db,
        "INSERT INTO app_settings(key,value) VALUES(?,?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value;");
    int rc = sqlite3_bind_text(statement.get(), 1, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    if (rc != SQLITE_OK) fail(impl_->db, "bind setting key", rc);
    rc = sqlite3_bind_text(statement.get(), 2, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
    if (rc != SQLITE_OK) fail(impl_->db, "bind setting value", rc);
    rc = sqlite3_step(statement.get());
    if (rc != SQLITE_DONE) fail(impl_->db, "write setting", rc);
}

std::string ActivityDatabase::integrityCheck() const {
    Statement statement(impl_->db, "PRAGMA integrity_check;");
    const int rc = sqlite3_step(statement.get());
    if (rc != SQLITE_ROW) fail(impl_->db, "database integrity check", rc);
    const auto* result = sqlite3_column_text(statement.get(), 0);
    return result ? reinterpret_cast<const char*>(result) : std::string{};
}

} // namespace activity
