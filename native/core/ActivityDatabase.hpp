#pragma once

#include "ActivityCore.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace activity {

/// Local SQLite store. The database is user data and must never be committed to source control.
class ActivityDatabase {
public:
    explicit ActivityDatabase(const std::filesystem::path& filePath);
    ~ActivityDatabase();

    ActivityDatabase(const ActivityDatabase&) = delete;
    ActivityDatabase& operator=(const ActivityDatabase&) = delete;
    ActivityDatabase(ActivityDatabase&&) noexcept;
    ActivityDatabase& operator=(ActivityDatabase&&) noexcept;

    void append(const Segment& segment);
    void appendBatch(const std::vector<Segment>& segments);
    [[nodiscard]] std::vector<Segment> load(TimePoint from, TimePoint to) const;
    std::size_t deleteBefore(TimePoint cutoff);
    std::size_t clearAll();
    [[nodiscard]] std::size_t segmentCount() const;
    [[nodiscard]] std::optional<std::string> getSetting(const std::string& key) const;
    void setSetting(const std::string& key, const std::string& value);
    [[nodiscard]] std::string integrityCheck() const;
    void backupTo(const std::filesystem::path& destination) const;
    void restoreFrom(const std::filesystem::path& source);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace activity
