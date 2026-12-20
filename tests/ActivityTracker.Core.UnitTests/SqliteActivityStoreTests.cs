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

    [Fact]
    public async Task Rejects_zero_or_negative_segments_instead_of_silently_dropping_them()
    {
        var folder = Path.Combine(Path.GetTempPath(), "ActivityTrackerTests", Guid.NewGuid().ToString("N"));
        var at = DateTime.UtcNow;
        try
        {
            await using var store = new SqliteActivityStore(Path.Combine(folder, "activity.db"));
            await Assert.ThrowsAsync<ArgumentException>(() => store.SaveSegmentsAsync([
                new ActivitySegment(at, at, ActivityState.Active, "editor", null)
            ]));
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        }
    }

    [Fact]
    public async Task Creates_consistent_backup_and_applies_retention_cutoff()
    {
        var folder = Path.Combine(Path.GetTempPath(), "ActivityTrackerTests", Guid.NewGuid().ToString("N"));
        var database = Path.Combine(folder, "activity.db");
        var backup = Path.Combine(folder, "backup.db");
        var start = DateTime.UtcNow.Date.AddHours(8);
        try
        {
            await using (var store = new SqliteActivityStore(database))
            {
                await store.SaveSegmentsAsync([
                    new ActivitySegment(start, start.AddMinutes(10), ActivityState.Active, "old-app", null),
                    new ActivitySegment(start.AddHours(1), start.AddHours(1).AddMinutes(10), ActivityState.Active, "new-app", null)
                ]);
                await store.DeleteSegmentsBeforeAsync(start.AddMinutes(11));
                await store.BackupToAsync(backup);
            }

            await using var restored = new SqliteActivityStore(backup);
            var segments = await restored.LoadSegmentsAsync(start.AddDays(-1), start.AddDays(1));
            Assert.Single(segments);
            Assert.Equal("new-app", segments[0].ProcessName);
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        }
    }
}