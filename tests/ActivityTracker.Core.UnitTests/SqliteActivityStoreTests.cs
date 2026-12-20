using ActivityTracker.Core;
using ActivityTracker.Data;
using Xunit;

namespace ActivityTracker.Core.UnitTests;

public sealed class SqliteActivityStoreTests
{
    [Fact]
    public async Task Persists_segments_and_settings_across_store_instances()
    {
        var folder = Path.Combine(Path.GetTempPath(), "ActivityTrackerTests", Guid.NewGuid().ToString("N"));
        var database = Path.Combine(folder, "activity.db");
        var start = new DateTime(2026, 12, 20, 10, 0, 0, DateTimeKind.Local);
        try
        {
            await using (var store = new SqliteActivityStore(database))
            {
                await store.InitializeAsync();
                await store.SaveSegmentsAsync([
                    new ActivitySegment(start, start.AddMinutes(25), ActivityState.Active, "editor", "Project")
                ]);
                await store.SetSettingAsync("theme", "neon-glass");
            }

            await using (var reopened = new SqliteActivityStore(database))
            {
                var segments = await reopened.LoadSegmentsAsync(start.AddMinutes(-1), start.AddMinutes(30));
                Assert.Single(segments);
                Assert.Equal("editor", segments[0].ProcessName);
                Assert.Equal("Project", segments[0].Title);
                Assert.Equal(TimeSpan.FromMinutes(25), segments[0].Duration);
                Assert.Equal("neon-glass", await reopened.GetSettingAsync("theme"));
            }
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        }
    }

    [Fact]
    public async Task Rejects_invalid_query_period()
    {
        var folder = Path.Combine(Path.GetTempPath(), "ActivityTrackerTests", Guid.NewGuid().ToString("N"));
        try
        {
            await using var store = new SqliteActivityStore(Path.Combine(folder, "activity.db"));
            await Assert.ThrowsAsync<ArgumentOutOfRangeException>(() =>
                store.LoadSegmentsAsync(DateTime.UtcNow, DateTime.UtcNow.AddMinutes(-1)));
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        }
    }
}