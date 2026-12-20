using ActivityTracker.Core;
using ActivityTracker.Data;
using Xunit;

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
}
