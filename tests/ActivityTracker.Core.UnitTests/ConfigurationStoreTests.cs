using ActivityTracker.Core;
using ActivityTracker.Data;
using Xunit;
using Microsoft.Data.Sqlite;

namespace ActivityTracker.Core.UnitTests;

public sealed class ConfigurationStoreTests
{
    [Fact]
    public async Task Persists_user_categories_rules_manual_mappings_and_goals()
    {
        var folder = Path.Combine(Path.GetTempPath(), "ActivityTrackerTests", Guid.NewGuid().ToString("N"));
        var database = Path.Combine(folder, "activity.db");
        try
        {
            await using (var store = new SqliteActivityStore(database))
            {
                await store.SaveCategoryConfigurationAsync(new CategoryConfiguration(
                    ["Creative"],
                    [new CategoryRule("code", null, "Программирование", 20),
                     new CategoryRule(null, "YouTube", "Развлечения", 10)],
                    new Dictionary<string, string> { ["myapp.exe"] = "Creative" }));
                await store.SaveGoalsAsync([
                    new ActivityGoal("Focus", "ActiveTime", "", 7200, "Daily"),
                    new ActivityGoal("Coding", "ApplicationTime", "code", 3600, "Weekly")
                ]);
            }

            await using var reopened = new SqliteActivityStore(database);
            var config = await reopened.LoadCategoryConfigurationAsync();
            Assert.Equal(["Creative"], config.UserCategories);
            Assert.Equal(2, config.Rules.Count);
            Assert.Equal("Программирование", config.Rules[0].Category);
            Assert.Equal("Creative", config.ManualCategories["myapp"]);
            var goals = await reopened.LoadGoalsAsync();
            Assert.Equal(2, goals.Count);
            Assert.Equal("Focus", goals[0].Name);
            Assert.Equal("code", goals[1].TargetName);
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        }
    }

    [Fact]
    public async Task Rejects_rules_that_reference_unknown_categories()
    {
        var folder = Path.Combine(Path.GetTempPath(), "ActivityTrackerTests", Guid.NewGuid().ToString("N"));
        try
        {
            await using var store = new SqliteActivityStore(Path.Combine(folder, "activity.db"));
            await Assert.ThrowsAsync<ArgumentException>(() => store.SaveCategoryConfigurationAsync(
                new CategoryConfiguration([], [new CategoryRule("app", null, "Missing", 1)],
                    new Dictionary<string, string>())));
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        }
    }

    [Fact]
    public async Task Rejects_invalid_goals()
    {
        var folder = Path.Combine(Path.GetTempPath(), "ActivityTrackerTests", Guid.NewGuid().ToString("N"));
        try
        {
            await using var store = new SqliteActivityStore(Path.Combine(folder, "activity.db"));
            await Assert.ThrowsAsync<ArgumentException>(() => store.SaveGoalsAsync([
                new ActivityGoal("Bad", "ActiveTime", "", 0, "Daily")
            ]));
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        }
    }
    [Fact]
    public async Task Migrates_existing_version_one_database_without_losing_activity()
    {
        var folder = Path.Combine(Path.GetTempPath(), "ActivityTrackerTests", Guid.NewGuid().ToString("N"));
        var database = Path.Combine(folder, "activity.db");
        Directory.CreateDirectory(folder);
        try
        {
            await using (var connection = new SqliteConnection(new SqliteConnectionStringBuilder
            {
                DataSource = database,
                Mode = SqliteOpenMode.ReadWriteCreate,
                Pooling = false
            }.ToString()))
            {
                await connection.OpenAsync();
                await using var command = connection.CreateCommand();
                command.CommandText = """
                    CREATE TABLE ActivitySegments (
                        Id INTEGER PRIMARY KEY AUTOINCREMENT,
                        StartUtc TEXT NOT NULL,
                        EndUtc TEXT NOT NULL,
                        State INTEGER NOT NULL CHECK (State BETWEEN 0 AND 3),
                        ProcessName TEXT NULL,
                        WindowTitle TEXT NULL,
                        CHECK (EndUtc > StartUtc)
                    );
                    CREATE INDEX IX_ActivitySegments_StartUtc ON ActivitySegments(StartUtc);
                    CREATE INDEX IX_ActivitySegments_EndUtc ON ActivitySegments(EndUtc);
                    CREATE TABLE AppSettings (Key TEXT PRIMARY KEY, Value TEXT NOT NULL, UpdatedUtc TEXT NOT NULL);
                    INSERT INTO ActivitySegments(StartUtc, EndUtc, State, ProcessName, WindowTitle)
                    VALUES ('2026-12-20T08:00:00.0000000Z', '2026-12-20T08:30:00.0000000Z', 0, 'editor', NULL);
                    PRAGMA user_version=1;
                    """;
                await command.ExecuteNonQueryAsync();
            }

            await using (var store = new SqliteActivityStore(database))
            {
                await store.InitializeAsync();
                var config = await store.LoadCategoryConfigurationAsync();
                Assert.Empty(config.UserCategories);
                var segments = await store.LoadSegmentsAsync(
                    new DateTime(2026, 12, 20, 7, 0, 0, DateTimeKind.Utc),
                    new DateTime(2026, 12, 20, 9, 0, 0, DateTimeKind.Utc));
                Assert.Single(segments);
                Assert.Equal("editor", segments[0].ProcessName);
                await store.SaveGoalsAsync([new ActivityGoal("Focus", "ActiveTime", "", 3600, "Daily")]);
                Assert.Single(await store.LoadGoalsAsync());
            }
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        }
    }
}
